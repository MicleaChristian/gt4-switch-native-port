// Native 3D path, slice G5 (docs/switch/NATIVE-3D.md): the seam at the game's shape draw.
//
// The game draws a 3D shape through guest 0x0049D308, which jumps on into 0x0049D328 with the graphics-layer state
// (scratchpad 0x70002000) as second argument. For every piece of the shape that function puts one DMA REF tag into
// the draw list. The tag points at VIF data kept in the model: unpack commands for positions, texture coordinates,
// colours and strip records. The VIF codes in the tag's upper half set ITOP and start a VU1 program.
//
// NX-2026-12-01-GH, measurement only: a hook at the entry of 0x0049D308 (put into unit_00E7.cpp by
// tools/switch_pgl_native_patch.py) reads what a shape draw carries and lets the game's code run. It answers what
// the native shape path has to hold: how many shapes and pieces a frame, how much VIF data, whether a piece's data
// stays the same from frame to frame (so that it can live in a GPU vertex buffer), which unpack formats and VIF
// commands it uses, and which VU1 program state the draw selects. `shapecensus.off` next to the program turns the
// hook off. Log, every 600 guest frames: `[shape]` lines.
//
// NX-2026-12-02-GO, native shape draw, step 1: with an empty file `shapecap.on` next to the program every piece
// is written once, when first met, to `shapecap.bin`: its VIF data as it lies in guest memory, with the draw's
// state. The native vertex decoder is written and checked on the PC from that file (the disc image is not on the
// PC). File, little endian: "SHPCAP01"; then records: u32 0x43454950 ("PIEC"), u32 guest address, u32
// quadwords, u32 the state's VU1 entry value (+0x14), u32 flag | bits << 8 | event << 16, the float the command
// asks of the state, then the quadwords. The file stops growing at 24 MiB.
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" {
int gt4_shape_census = 1;  // 0 with `shapecensus.off`
}

namespace {
std::FILE *g_capture = nullptr;  // NX-2026-12-02-GO: shapecap.bin, or null
std::size_t g_capture_bytes = 0;
std::uint32_t g_capture_pieces = 0;
std::uint32_t g_capture_context[3] = {0, 0, 0};  // of the draw being read: VU1 entry value, flag | bits << 8, value
}  // namespace

// Main thread, at start, when `shapecap.on` exists.
extern "C" void gt4_shape_capture(const char *path) {
  g_capture = std::fopen(path, "wb");
  if (g_capture) std::fwrite("SHPCAP01", 1, 8, g_capture);
  std::fprintf(stderr, "[shape] shapecap.on found: pieces are written to %s %s\n", path, g_capture ? "" : "(could not be opened)");
}

namespace {

constexpr std::uint32_t kState = 0x70002000u;  // the graphics-layer state the game passes to 0x0049D328

// One piece (the model's VIF data behind one REF tag), by its guest address.
struct Piece {
  std::uint32_t address;  // 0: free
  std::uint32_t quadwords;
  std::uint64_t hash;
  std::uint32_t frame;    // the frame of its last use
  std::uint32_t uses;
};
constexpr std::uint32_t kPieces = 1u << 15;
Piece g_pieces[kPieces];
std::uint32_t g_piece_count = 0;
std::uint64_t g_piece_bytes = 0;  // VIF data of all pieces in the table

// Counters since start; the report prints the difference to the last report as well.
struct Counters {
  std::uint64_t calls, empty, with_flag, bits80, bits40, value_changes, events;
  std::uint64_t pieces, quadwords;
  std::uint64_t piece_new, piece_same, piece_changed, piece_resized, piece_again, table_full;
  std::uint64_t first_bytes;      // VIF data of the pieces of a frame, each piece counted once a frame
  std::uint64_t hashed_bytes;
  std::uint64_t vif_unparsed;     // pieces whose VIF data the walker could not follow to its end
  std::uint64_t unpack_count[32]; // by the low five bits of the unpack command (mask flag, vn, vl)
  std::uint64_t unpack_items[32];
  std::uint64_t unpack_unsigned;
  std::uint64_t command[128];     // every VIF command seen in new or changed pieces
};
Counters g, g_last;
std::uint32_t g_frame = 0;

// The programs a draw selects: `count` of the state (+0x14) is the VU1 address the tag's MSCAL starts.
struct Program {
  std::uint32_t value;
  std::uint64_t calls;
};
Program g_programs[24];

std::uint64_t hash_bytes(const std::uint8_t *p, std::size_t n) {
  std::uint64_t h = 0x9E3779B97F4A7C15ull ^ n;
  for (; n >= 8; n -= 8, p += 8) {
    std::uint64_t w;
    std::memcpy(&w, p, 8);
    h = (h ^ w) * 0xFF51AFD7ED558CCDull;
    h ^= h >> 29;
  }
  return h;
}

// Follows the VIF codes of a piece and counts commands and unpack formats. Returns false when it meets a command
// whose length it does not know or runs past the end.
bool walk_vif(const std::uint8_t *data, std::uint32_t words) {
  std::uint32_t cl = 1, wl = 1;
  std::uint32_t at = 0;
  while (at < words) {
    std::uint32_t code;
    std::memcpy(&code, data + static_cast<std::size_t>(at) * 4u, 4);
    ++at;
    const std::uint32_t command = (code >> 24) & 0x7Fu, num = (code >> 16) & 0xFFu, imm = code & 0xFFFFu;
    ++g.command[command];
    std::uint32_t extra = 0;
    if (command >= 0x60u) {
      const std::uint32_t vn = (command >> 2) & 3u, vl = command & 3u;
      const std::uint32_t n = num ? num : 256u;
      std::uint32_t items = n;
      if (wl > cl && wl != 0u) items = cl * (n / wl) + std::min(n % wl, cl);
      const std::uint32_t bytes = (vn == 3u && vl == 3u) ? items * 2u : items * (((32u >> vl) * (vn + 1u)) / 8u);
      extra = (bytes + 3u) / 4u;
      ++g.unpack_count[command & 31u];
      g.unpack_items[command & 31u] += items;
      if (imm & 0x4000u) ++g.unpack_unsigned;
    } else if (command == 0x01u) {
      cl = imm & 0xFFu;
      wl = (imm >> 8) & 0xFFu;
    } else if (command == 0x20u) {
      extra = 1;
    } else if (command == 0x30u || command == 0x31u) {
      extra = 4;
    } else if (command == 0x4Au) {
      extra = (num ? num : 256u) * 2u;
    } else if (command == 0x50u || command == 0x51u) {
      extra = (imm ? imm : 65536u) * 4u;
    } else if (!(command <= 0x07u || command == 0x10u || command == 0x11u || command == 0x13u || command == 0x14u ||
                 command == 0x15u || command == 0x17u)) {
      return false;
    }
    if (extra > words - at) return false;
    at += extra;
  }
  return true;
}

void note_piece(std::uint32_t address, std::uint32_t quadwords, std::uint32_t event) {
  ++g.pieces;
  g.quadwords += quadwords;
  const std::uint32_t physical = address & 0x0FFFFFFFu;
  const std::size_t bytes = static_cast<std::size_t>(quadwords) * 16u;
  if (quadwords == 0u || physical == 0u || physical + bytes > ps2::kRamSize) return;
  std::uint32_t slot = (physical * 2654435761u) >> 17;  // 15 bits
  Piece *piece = nullptr;
  for (std::uint32_t probe = 0; probe < 64u; ++probe, slot = (slot + 1u) & (kPieces - 1u)) {
    if (g_pieces[slot].address == physical || g_pieces[slot].address == 0u) {
      piece = &g_pieces[slot];
      break;
    }
  }
  if (!piece) {
    ++g.table_full;
    return;
  }
  if (piece->address == physical && piece->frame == g_frame && piece->quadwords == quadwords) {
    ++g.piece_again;  // drawn more than once in a frame: its data was already compared this frame
    ++piece->uses;
    return;
  }
  const std::uint8_t *data = ps2::g_ram + physical;
  const std::uint64_t hash = hash_bytes(data, bytes);
  g.hashed_bytes += bytes;
  g.first_bytes += bytes;
  bool walk = false;
  if (piece->address == 0u) {
    ++g.piece_new;
    ++g_piece_count;
    g_piece_bytes += bytes;
    walk = true;
  } else if (piece->quadwords != quadwords) {
    ++g.piece_resized;
    g_piece_bytes += bytes;
    g_piece_bytes -= static_cast<std::uint64_t>(piece->quadwords) * 16u;
    walk = true;
  } else if (piece->hash != hash) {
    ++g.piece_changed;
    walk = true;
  } else {
    ++g.piece_same;
  }
  if (walk && !walk_vif(data, quadwords * 4u)) ++g.vif_unparsed;
  if (walk && g_capture && g_capture_bytes + bytes + 24u <= (24u << 20)) {
    const std::uint32_t head[6] = {0x43454950u, physical, quadwords, g_capture_context[0], g_capture_context[1] | (event << 16),
                                   g_capture_context[2]};
    std::fwrite(head, 1, sizeof head, g_capture);
    std::fwrite(data, 1, bytes, g_capture);
    g_capture_bytes += bytes + sizeof head;
    ++g_capture_pieces;
  }
  piece->address = physical;
  piece->quadwords = quadwords;
  piece->hash = hash;
  piece->frame = g_frame;
  ++piece->uses;
}

}  // namespace

// Guest 0x0049D308: a0 is the shape's command block. +0x04 a float the state must hold, +0x08 a flag, +0x09 bits,
// +0x0A the number of pieces, +0x10 the pieces, eight bytes each: address of the VIF data, quadwords, an event
// number. Always returns false: the game's code runs.
bool gt4_pgl_shape_hook(ps2::Cpu &c) {
  if (!gt4_shape_census) return false;
  const std::uint32_t command = c.r[4].w[0];
  const std::uint8_t *block = ps2::fast<std::uint8_t>(command);
  const std::uint8_t *state = ps2::fast<std::uint8_t>(kState);
  if (!block || !state) return false;
  ++g.calls;
  std::uint16_t count;
  std::memcpy(&count, block + 0x0Au, 2);
  std::uint32_t state_count, state_value, block_value;
  std::memcpy(&state_count, state + 0x14u, 4);
  std::memcpy(&state_value, state + 0x20u, 4);
  std::memcpy(&block_value, block + 0x04u, 4);
  if (count == 0u || state_count == 0u) {
    ++g.empty;
    return false;
  }
  const std::uint8_t flag = block[8], bits = block[9];
  if (flag) ++g.with_flag;
  if (bits & 0x80u) ++g.bits80;
  if (bits & 0x40u) ++g.bits40;
  if (!state[3] || state_value != block_value) ++g.value_changes;
  for (Program &program : g_programs) {
    if (program.value == state_count || program.calls == 0u) {
      program.value = state_count;
      ++program.calls;
      break;
    }
  }
  if (static_cast<std::uint64_t>(command & 0x0FFFFFFFu) + 0x10u + static_cast<std::uint64_t>(count) * 8u > ps2::kRamSize) return false;
  for (std::uint32_t i = 0; i < count; ++i) {
    std::uint32_t address;
    std::uint16_t quadwords, event;
    std::memcpy(&address, block + 0x10u + i * 8u, 4);
    std::memcpy(&quadwords, block + 0x14u + i * 8u, 2);
    std::memcpy(&event, block + 0x16u + i * 8u, 2);
    if (event) ++g.events;
    g_capture_context[0] = state_count;
    g_capture_context[1] = static_cast<std::uint32_t>(flag) | (static_cast<std::uint32_t>(bits) << 8);
    g_capture_context[2] = block_value;
    note_piece(address, quadwords, event);
  }
  return false;
}

namespace gt4::pgl_shape {

// Once per guest VBlank, main thread.
void vblank(std::uint64_t frame) {
  g_frame = static_cast<std::uint32_t>(frame) + 1u;
  if (!gt4_shape_census || frame == 0 || frame % 600u != 0u) return;
  if (g_capture) {
    std::fflush(g_capture);
    std::fprintf(stderr, "[shape] f=%llu shapecap.bin: pieces=%u bytes=%llu\n", static_cast<unsigned long long>(frame),
                 g_capture_pieces, static_cast<unsigned long long>(g_capture_bytes));
  }
  const Counters d = [] {
    Counters out;
    const std::uint64_t *now = reinterpret_cast<const std::uint64_t *>(&g);
    const std::uint64_t *then = reinterpret_cast<const std::uint64_t *>(&g_last);
    std::uint64_t *to = reinterpret_cast<std::uint64_t *>(&out);
    for (std::size_t i = 0; i < sizeof(Counters) / 8u; ++i) to[i] = now[i] - then[i];
    return out;
  }();
  g_last = g;
  const double f = 600.0;
  std::fprintf(stderr,
               "[shape] f=%llu a frame: draws=%.1f empty=%.1f pieces=%.1f VIF KiB=%.1f (each piece once: %.1f) | pieces: new=%.2f "
               "same=%.1f changed=%.2f resized=%.2f again in the frame=%.1f | draws with flag=%.1f bits80=%.1f bits40=%.1f "
               "value set=%.1f events=%.1f | table: pieces=%u KiB=%llu full=%llu unparsed=%llu\n",
               static_cast<unsigned long long>(frame), d.calls / f, d.empty / f, d.pieces / f, d.quadwords * 16.0 / 1024.0 / f,
               d.first_bytes / 1024.0 / f, d.piece_new / f, d.piece_same / f, d.piece_changed / f, d.piece_resized / f,
               d.piece_again / f, d.with_flag / f, d.bits80 / f, d.bits40 / f, d.value_changes / f, d.events / f, g_piece_count,
               static_cast<unsigned long long>(g_piece_bytes / 1024u), static_cast<unsigned long long>(g.table_full),
               static_cast<unsigned long long>(g.vif_unparsed));
  char line[1024];
  int at = 0;
  for (const Program &program : g_programs)
    if (program.calls && at < 900) at += std::snprintf(line + at, sizeof line - at, " %04x:%llu", program.value, static_cast<unsigned long long>(program.calls));
  std::fprintf(stderr, "[shape] f=%llu programs since start (state +0x14 : draws):%s\n", static_cast<unsigned long long>(frame), line);
  at = 0;
  line[0] = 0;
  for (std::uint32_t i = 0; i < 32u; ++i)
    if (g.unpack_count[i] && at < 900)
      at += std::snprintf(line + at, sizeof line - at, " %02x:%llu/%llu", 0x60u + i, static_cast<unsigned long long>(g.unpack_count[i]),
                          static_cast<unsigned long long>(g.unpack_items[i]));
  std::fprintf(stderr, "[shape] f=%llu unpacks of new or changed pieces since start (command : unpacks/items), unsigned=%llu:%s\n",
               static_cast<unsigned long long>(frame), static_cast<unsigned long long>(g.unpack_unsigned), line);
  at = 0;
  line[0] = 0;
  for (std::uint32_t i = 0; i < 0x60u; ++i)
    if (g.command[i] && at < 900) at += std::snprintf(line + at, sizeof line - at, " %02x:%llu", i, static_cast<unsigned long long>(g.command[i]));
  std::fprintf(stderr, "[shape] f=%llu other VIF commands of new or changed pieces since start:%s\n", static_cast<unsigned long long>(frame), line);
}

}  // namespace gt4::pgl_shape
