// Native graphics layer of the Switch port. See docs/switch/PGL-MAP.md, "Native layer: design".
//
// The game draws through its own library, PGL, which writes display lists during the frame; the GS thread
// executes them later. Native code here replaces PGL functions one at a time.
//
// NX-2026-12-01-FO, slice N1: the order channel. A native command must take effect at the same point of the list
// as the packet it replaces. So the command is kept on the side (g_records) and a marker goes into the list at
// that point: one A+D write to the GS's NOP register (0x7F), which a GS ignores, with our signature and the
// command's number as data. The GS front end (FrontEnd::WriteRegister) hands NOP writes to
// gt4_gs_native_marker_hook, on the GS thread, in list order. Run FO: 52,468 markers sent and seen, in order.
//
// NX-2026-12-01-FP, slice N3: the small animated pictures of the menus (128x128, the UI's MStream class). The game
// sends each one every frame as 64 uploads of 16x16 pixels through its uploader at guest 0x004A4F48, 832 uploads a
// frame on the heaviest GT mode menu screen. The hook at that function's entry (put into unit_00E9.cpp by
// tools/switch_pgl_native_patch.py) now does the function's work for such an upload: instead of the game's block
// (upload registers, an IMAGE tag and a reference to 1024 bytes of pixels) it writes a marker, and the command
// says which tile of which GS memory area shows which bytes of guest memory. The GS thread keeps that as a "guest
// image" and builds the texture from guest memory when the picture is drawn (gt4_guest_img in
// native/hw_gs/backend_dk/writeback_dk.cpp). Any other upload through 0x004A4F48 runs the game's own code.
//
// NX-2026-12-01-FQ, slice N2: the images of texture sets. Binding a set (guest 0x00499728) calls the uploader at
// 0x00499508, which writes one block of eight quadwords per image into the texture list: a CNT tag with the four
// upload registers and an IMAGE tag, then a REF tag to the pixels. The game's code is left to write the blocks;
// a hook at its entry notes the set and the place, and a second hook where the caller continues (0x00499788)
// rewrites the block of every 8-bit image in place: the six quadwords become one A+D packet of five NOP writes,
// the first of them a marker, and the REF tag becomes a CNT tag without data. The block keeps its size, so the
// rest of the list is untouched, and neither the upload registers nor the pixels reach the GS. The command says
// which GS memory the image would have gone to, its size, and where its bytes are in guest memory
// (gt4_guest_image_whole). Palettes and images of other formats are uploaded as before.
//
// NX-2026-12-02-GK, native 3D path, slice G5c step 1 (docs/switch/NATIVE-3D.md): every other image of a texture
// set. In a race the sets' images are raw 32-bit strips of GS memory, 64 pixels wide, that hold the models'
// 8-bit and 4-bit textures and their palettes; about 147 a frame went to the GS as uploads, most of them without
// a content number (the runtime's queue numbers only large payloads), so the renderer hashed the textures inside
// them. For such an image the block keeps its four upload registers; the IMAGE tag becomes a marker and the REF
// tag a CNT tag without data. The command holds where the bytes are in guest memory and a number made from all
// of them (blob_id). On the GS thread the marker hands the bytes to the transfer the registers armed, straight
// from guest memory, with that number as the upload's content number: the renderer keys the textures inside by
// it (slice T1) and keeps the bytes out of GS memory (slice T2). The bytes no longer pass through the GS queue.
// `setids.off` next to the program leaves these images as plain uploads.
//
// `pglnative.off` next to the program turns all of it off (every upload runs the game's code). Log, every 600
// guest frames: `[pgl-native]` with the counters of the channel and of the guest images.
//
// The texture list (read from the game's code at 0x004A4F48 and 0x004A1FA8): a DMA chain that grows downwards
// from the cursor at scratchpad 0x700021FC. Each block is linked from the address field of the tag before it,
// whose location is kept at 0x70002208, and ends in a NEXT tag whose address field becomes the new link. The
// game adds each upload's pixel quadwords to a total at 0x70003030.
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unordered_set>

extern "C" {
extern void (*gt4_gs_native_marker_hook)(std::uint64_t data);  // native/hw_gs/frontend/hw_gs_registers.cpp
// native/hw_gs/backend_dk/writeback_dk.cpp (GS thread)
void gt4_guest_image_tile(unsigned dbp, unsigned dbw, unsigned x, unsigned y, unsigned source);
void gt4_guest_image_whole(unsigned dbp, unsigned dbw, unsigned psm, unsigned width, unsigned height, unsigned source);
void gt4_guest_image_stats(unsigned long long out[8]);
int gt4_pgl_native = 1;  // 0 with `pglnative.off`
// NX-2026-12-02-GK. NX-2026-12-02-GP: off by default, 1 with `setids.on`. Run GK: no clear gain (23.52 and 24.05
// fps against 23.45) and the hash costs the EE thread about 1.7 ms a frame.
int gt4_set_ids = 0;
extern const unsigned char *gt4_gs_marker_image;  // native/hw_gs/frontend/hw_gs_registers.cpp
extern unsigned long long gt4_gs_marker_image_qwords;
extern void (*gt4_gs_marker_image_done)();
extern unsigned long long gt4_gs_piece_id;        // native/hw_gs/backend_dk/writeback_dk.cpp, GS thread
extern const unsigned char *gt4_gs_piece_data;
extern unsigned long long gt4_gs_piece_bytes;
}

namespace {

constexpr std::uint32_t kSignature = 0x4E584734u;  // "NXG4", upper half of a marker's data
constexpr std::uint32_t kListCursor = 0x700021FCu;
constexpr std::uint32_t kListLink = 0x70002208u;
constexpr std::uint32_t kListTotal = 0x70003030u;
constexpr std::uint32_t kRecords = 1u << 14;       // about 20 frames of the heaviest screen

struct Record {
  std::uint32_t number;  // the marker's number, to tell a record that was overwritten before it was read
  std::uint32_t kind;    // 0: a 16x16 tile at x, y (slice N3); 1: a whole image of w x h pixels (slice N2);
                         // 2: the data of an upload, `x` bytes at `source`, with the content number `id`
  std::uint32_t dbp, dbw, psm, x, y, w, h, source;
  std::uint64_t id = 0;
};
Record g_records[kRecords];

std::atomic<std::uint32_t> g_sent{0};           // main thread writes
std::atomic<std::uint32_t> g_declined{0};       // main thread writes: uploads left to the game's code
std::atomic<std::uint32_t> g_set_images{0};     // main thread writes: texture-set images taken over
std::atomic<std::uint32_t> g_set_left{0};       // main thread writes: texture-set images left as uploads
std::atomic<std::uint32_t> g_seen{0};           // GS thread writes, as the three below
std::atomic<std::uint32_t> g_out_of_order{0};
std::atomic<std::uint32_t> g_foreign{0};        // NOP writes that are not ours
std::atomic<std::uint32_t> g_lost{0};           // markers whose record was gone
std::uint32_t g_expected = 1;                   // GS thread: number of the next marker
std::atomic<std::uint32_t> g_set_ids{0};        // main thread writes: texture-set images sent as marker and number
std::atomic<std::uint32_t> g_id_fed{0};         // GS thread writes: such images handed to their transfer
std::atomic<std::uint32_t> g_id_changed{0};     // GS thread writes: bytes no longer those of the number
std::atomic<std::uint64_t> g_id_bytes{0};       // main thread writes: bytes numbered

// A number for a run of whole quadwords, from every byte. Never 0.
std::uint64_t blob_id(const std::uint8_t *p, std::size_t bytes) {
  std::uint64_t a = 0x9E3779B97F4A7C15ull ^ bytes, b = 0xD6E8FEB86659FD93ull;
  for (std::size_t i = 0; i + 16u <= bytes; i += 16u) {
    std::uint64_t lo, hi;
    std::memcpy(&lo, p + i, 8);
    std::memcpy(&hi, p + i + 8u, 8);
    a = (a ^ lo) * 0xFF51AFD7ED558CCDull;
    a ^= a >> 29;
    b = (b + hi) * 0x9FB21C651E98DF25ull;
    b ^= b >> 31;
  }
  std::uint64_t h = a ^ (b << 31 | b >> 33);
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53ull;
  h ^= h >> 33;
  return h | 1ull;
}

void image_done() {
  gt4_gs_piece_id = 0;
  gt4_gs_piece_data = nullptr;
  gt4_gs_piece_bytes = 0;
}

// A block of four quadwords in the texture list: CNT tag (2 quadwords follow), GIF tag for one A+D write,
// the NOP register write, NEXT tag.
void write_marker(std::uint32_t number) {
  const std::uint32_t cursor = ps2::ld32(kListCursor);
  const std::uint32_t block = cursor - 0x40u;
  ps2::st32(ps2::ld32(kListLink), block & 0x0FFFFFFFu);  // the tag before now leads here
  ps2::st32(kListCursor, block);
  ps2::st64(block + 0x00u, 0x10000002ull);               // DMA tag: CNT, 2 quadwords
  ps2::st64(block + 0x08u, 0);
  ps2::st64(block + 0x10u, 0x1000000000008001ull);       // GIF tag: 1 loop, end of packet, packed, 1 register
  ps2::st64(block + 0x18u, 0xEull);                      // the register is A+D
  ps2::st64(block + 0x20u, (static_cast<std::uint64_t>(kSignature) << 32) | number);
  ps2::st64(block + 0x28u, 0x7Full);                     // NOP
  ps2::st64(block + 0x30u, 0x20000000ull);               // DMA tag: NEXT, address filled in by the next block
  ps2::st64(block + 0x38u, 0);
  ps2::st32(kListLink, block + 0x34u);
}

void marker_seen(std::uint64_t data) {
  if (static_cast<std::uint32_t>(data >> 32) != kSignature) {
    g_foreign.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  const std::uint32_t number = static_cast<std::uint32_t>(data);
  if (number == 0u) return;  // a filler NOP of a rewritten texture-set block
  if (number != g_expected) g_out_of_order.fetch_add(1, std::memory_order_relaxed);
  g_expected = number + 1u;
  g_seen.fetch_add(1, std::memory_order_relaxed);
  const Record record = g_records[number & (kRecords - 1u)];
  if (record.number != number) {
    g_lost.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (record.kind == 2u) {
    // The bytes are read from guest memory now, later than the number was made. A number this thread has not
    // met is checked against them once; if the game has rewritten the bytes since, they go as a plain upload.
    static std::unordered_set<std::uint64_t> known;
    const std::uint8_t *bytes = ps2::g_ram + record.source;
    std::uint64_t id = record.id;
    if (known.find(id) == known.end()) {
      if (blob_id(bytes, record.x) == id) {
        if (known.size() < 65536u) known.insert(id);
      } else {
        id = 0;
        g_id_changed.fetch_add(1, std::memory_order_relaxed);
      }
    }
    gt4_gs_piece_id = id;
    gt4_gs_piece_data = bytes;
    gt4_gs_piece_bytes = record.x;
    gt4_gs_marker_image = bytes;
    gt4_gs_marker_image_qwords = record.x / 16u;
    g_id_fed.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (record.kind == 1u) gt4_guest_image_whole(record.dbp, record.dbw, record.psm, record.w, record.h, record.source);
  else gt4_guest_image_tile(record.dbp, record.dbw, record.x, record.y, record.source);
}

}  // namespace

// Guest 0x004A4F48: one image upload into the texture list. Arguments (read from the machine code): a0 the
// destination's word address in GS memory, a1 the pixel format, a2 the buffer width in pixels, a3 and t0 the
// position, t1 and t2 the size, t3 the address of the pixels. Returns true when the upload was taken over.
bool gt4_pgl_tex_upload_hook(ps2::Cpu &c) {
  if (!gt4_pgl_native) return false;
  const std::uint32_t address = c.r[4].w[0], psm = c.r[5].w[0], width = c.r[6].w[0];
  const std::uint32_t x = c.r[7].w[0], y = c.r[8].w[0], w = c.r[9].w[0], h = c.r[10].w[0];
  const std::uint32_t pixels = c.r[11].w[0];
  const std::uint32_t source = pixels & 0x1FFFFFFFu;
  // A tile of a 128x128 32-bit picture whose pixels lie in main memory; anything else is the game's business.
  const bool tile = psm == 0u && w == 16u && h == 16u && x < 128u && y < 128u && (x | y) % 16u == 0u && (width >> 6) == 2u &&
                    (pixels & 0x70000000u) != 0x70000000u && source != 0u && source <= ps2::kRamSize - 1024u;
  if (!tile) {
    g_declined.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  const std::uint32_t number = g_sent.load(std::memory_order_relaxed) + 1u;
  g_records[number & (kRecords - 1u)] =
      Record{number, 0u, (address >> 6) & 0x3FFFu, (width >> 6) & 0xFFu, 0u, x, y, 16u, 16u, source};
  write_marker(number);
  ps2::st32(kListTotal, ps2::ld32(kListTotal) + 64u);  // the game counts the upload's 64 quadwords of pixels
  g_sent.store(number, std::memory_order_relaxed);
  c.pc = c.r[31].w[0];
  return true;
}

// Slice N2. Guest 0x00499508: upload every image of a texture set. a0 is the set: the number of images at +0x16
// and their records at +0x1C, twelve bytes each: pixel address, BITBLTBUF destination (address, width, format),
// width, height. The function takes (images * 0x80 + 0x10) bytes below the list cursor and writes one block of
// 0x80 bytes per image whose format it knows. This hook only notes where; the game's code runs.
namespace {
std::uint32_t g_set = 0, g_set_blocks = 0;

// Pixel quadwords of an image, as the game computes them at 0x004A4CF0; `known` is false for a format this
// code does not know.
std::uint32_t image_quadwords(std::uint32_t psm, std::uint32_t pixels, bool &known) {
  known = true;
  switch (psm) {
    case 0: return (pixels * 4u + 15u) >> 4;
    case 1: return (pixels * 3u + 15u) >> 4;
    case 2: case 10: return (pixels * 2u + 15u) >> 4;
    case 19: case 27: return (pixels + 15u) >> 4;
    case 20: case 36: case 44: return (pixels + 31u) >> 5;
    default: known = false; return 0;
  }
}
}  // namespace

bool gt4_pgl_texset_upload_hook(ps2::Cpu &c) {
  g_set = 0;
  if (!gt4_pgl_native) return false;
  const std::uint32_t set = c.r[4].w[0];
  const std::uint32_t images = ps2::ld16(set + 0x16u);
  if (images == 0u || images > 256u) return false;
  g_set = set;
  g_set_blocks = ps2::ld32(kListCursor) - (images << 7) - 0x10u;
  return false;
}

// Guest 0x00499788, where the caller of 0x00499508 continues: the blocks are written. Reads no guest register.
void gt4_pgl_texset_uploaded() {
  const std::uint32_t set = g_set;
  g_set = 0;
  if (set == 0u) return;
  const std::uint32_t images = ps2::ld16(set + 0x16u);
  const std::uint32_t records = ps2::ld32(set + 0x1Cu);
  std::uint32_t block = g_set_blocks;
  for (std::uint32_t i = 0; i < images; ++i) {
    const std::uint32_t record = records + i * 12u;
    const std::uint32_t pixels = ps2::ld32(record), destination = ps2::ld32(record + 4u);
    const std::uint32_t w = ps2::ld16(record + 8u), h = ps2::ld16(record + 10u);
    const std::uint32_t psm = destination >> 24;
    bool known = false;
    const std::uint32_t quadwords = image_quadwords(psm, w * h, known);
    if (!known) return;             // what the game wrote for this image is not known: leave the rest alone
    if (quadwords == 0u) continue;  // the game wrote no block for it
    // The block must be the one the game writes for this image: CNT of six quadwords, then REF to its pixels.
    const bool as_expected = ps2::ld32(block) == 0x10000006u && ps2::ld32(block + 0x70u) == (quadwords | 0x30000000u) &&
                             ps2::ld32(block + 0x74u) == (pixels & 0x0FFFFFFFu);
    if (!as_expected) return;
    const std::uint32_t source = pixels & 0x1FFFFFFFu;
    // NX-2026-12-01-FS: 4-bit images too (two pixels a byte, an even width). 32-bit images are left alone: the
    // game also uploads textures of other formats as raw 64-pixel-wide 32-bit strips of GS memory and draws from
    // inside them, and a palette is a small 32-bit image; neither can be told from a 32-bit picture here.
    const bool indexed = psm == 0x13u || (psm == 0x14u && (w & 1u) == 0u);
    const bool take = indexed && w >= 32u && h >= 32u && w <= 1024u && h <= 1024u &&
                      (pixels & 0x70000000u) != 0x70000000u && source != 0u && source + w * h <= ps2::kRamSize;
    if (take) {
      const std::uint32_t number = g_sent.load(std::memory_order_relaxed) + 1u;
      g_records[number & (kRecords - 1u)] =
          Record{number, 1u, destination & 0x3FFFu, (destination >> 16) & 0x3Fu, psm, 0u, 0u, w, h, source};
      const std::uint64_t filler = static_cast<std::uint64_t>(kSignature) << 32;
      ps2::st64(block + 0x10u, 0x1000000000008005ull);  // GIF tag: 5 loops, end of packet, packed, 1 register
      ps2::st64(block + 0x18u, 0xEull);                 // A+D
      ps2::st64(block + 0x20u, filler | number);
      ps2::st64(block + 0x28u, 0x7Full);
      for (std::uint32_t k = 0x30u; k < 0x70u; k += 0x10u) {
        ps2::st64(block + k, filler);
        ps2::st64(block + k + 8u, 0x7Full);
      }
      ps2::st32(block + 0x70u, 0x10000000u);            // DMA tag: CNT without data, in place of the REF
      ps2::st32(block + 0x74u, 0u);
      g_sent.store(number, std::memory_order_relaxed);
      g_set_images.fetch_add(1, std::memory_order_relaxed);
    } else if (gt4_set_ids && (source & 15u) == 0u && (pixels & 0x70000000u) != 0x70000000u && source != 0u &&
               static_cast<std::uint64_t>(source) + static_cast<std::uint64_t>(quadwords) * 16u <= ps2::kRamSize &&
               // the block as the game writes it: four A+D writes (BITBLTBUF, TRXPOS, TRXREG, TRXDIR), an IMAGE tag
               (ps2::ld64(block + 0x10u) & 0x7FFFull) == 4ull && ps2::ld64(block + 0x18u) == 0xEull &&
               ps2::ld8(block + 0x28u) == 0x50u && ps2::ld8(block + 0x38u) == 0x51u && ps2::ld8(block + 0x48u) == 0x52u &&
               ps2::ld8(block + 0x58u) == 0x53u && (ps2::ld64(block + 0x60u) & 0x7FFFull) == quadwords &&
               ((ps2::ld64(block + 0x60u) >> 58) & 3ull) == 2ull) {
      const std::uint32_t bytes = quadwords * 16u;
      const std::uint32_t number = g_sent.load(std::memory_order_relaxed) + 1u;
      Record record{number, 2u, destination & 0x3FFFu, (destination >> 16) & 0x3Fu, psm, bytes, 0u, w, h, source};
      record.id = blob_id(ps2::g_ram + source, bytes);
      g_records[number & (kRecords - 1u)] = record;
      ps2::st64(block + 0x10u, 0x1000000000008005ull);  // GIF tag: 5 loops, end of packet, packed, 1 register (A+D)
      ps2::st64(block + 0x60u, (static_cast<std::uint64_t>(kSignature) << 32) | number);  // in place of the IMAGE tag
      ps2::st64(block + 0x68u, 0x7Full);                // NOP
      ps2::st32(block + 0x70u, 0x10000000u);            // DMA tag: CNT without data, in place of the REF
      ps2::st32(block + 0x74u, 0u);
      g_sent.store(number, std::memory_order_relaxed);
      g_set_ids.fetch_add(1, std::memory_order_relaxed);
      g_id_bytes.fetch_add(bytes, std::memory_order_relaxed);
    } else {
      g_set_left.fetch_add(1, std::memory_order_relaxed);
    }
    block += 0x80u;
  }
}

namespace gt4::pgl_native {

void start() {
  gt4_gs_native_marker_hook = marker_seen;
  gt4_gs_marker_image_done = image_done;
}

// Once per guest VBlank, main thread.
void vblank(std::uint64_t frame) {
  if (frame == 0 || frame % 600u != 0u) return;
  unsigned long long img[8] = {0, 0, 0, 0, 0, 0, 0, 0};
  gt4_guest_image_stats(img);
  std::fprintf(stderr, "[set-ids] f=%llu on=%d images sent with a number=%u (MiB=%.1f) handed to a transfer=%u bytes changed=%u" "\n",
               static_cast<unsigned long long>(frame), gt4_set_ids, g_set_ids.load(std::memory_order_relaxed),
               static_cast<double>(g_id_bytes.load(std::memory_order_relaxed)) / 1048576.0, g_id_fed.load(std::memory_order_relaxed),
               g_id_changed.load(std::memory_order_relaxed));
  std::fprintf(stderr,
               "[pgl-native] f=%llu on=%d sent=%u declined=%u set_images=%u set_left=%u seen=%u out_of_order=%u foreign=%u lost=%u | "
               "images: tiles=%llu whole=%llu areas=%llu hashes=%llu fills=%llu removed_by_uploads=%llu binds=%llu "
               "binds_refused=%llu\n",
               static_cast<unsigned long long>(frame), gt4_pgl_native, g_sent.load(std::memory_order_relaxed),
               g_declined.load(std::memory_order_relaxed), g_set_images.load(std::memory_order_relaxed),
               g_set_left.load(std::memory_order_relaxed), g_seen.load(std::memory_order_relaxed),
               g_out_of_order.load(std::memory_order_relaxed), g_foreign.load(std::memory_order_relaxed),
               g_lost.load(std::memory_order_relaxed), img[0], img[6], img[1], img[2], img[3], img[4], img[5], img[7]);
}

}  // namespace gt4::pgl_native
