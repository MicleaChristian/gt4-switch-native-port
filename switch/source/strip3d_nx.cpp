// Native 3D path of the Switch port, slice G1: triangle strips that the GPU transforms.
// See native/hw_gs/frontend/hw_strip3d.hpp for the record and the arithmetic, and docs/switch/NATIVE-3D.md.
//
// NX-2026-12-01-FT. The VU thread runs the game's strip program natively (tools/vu_recomp/src/vu1_native_2058.hpp).
// At the point where that program kicks its packet of transformed vertices, gt4_strip3d_put stores the program's
// input in a record and the VU thread kicks a marker instead: a GIF packet with the same PRIM field and one write
// to the GS's NOP register that carries the record's number. The GS thread meets the marker at the place in the
// stream where the packet would have been (FrontEnd::WriteRegister), fetches the record with gt4_strip3d_fetch and
// draws it.
//
// In this slice the VU thread still runs the whole program (its registers and memory stay exactly as the game
// expects); only the packet is replaced. That keeps the proof on the console: every 16th call the record is run
// through the C++ form of the arithmetic and compared with what the program wrote (`[strip3d] check`).
//
// Switch files next to the program: `strip3d.off` (the program kicks its own packet, as before), `strip3d.cpu`
// (the GS thread transforms the record on the CPU and draws through the ordinary strip code).
#include "hw_strip3d.hpp"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

extern "C" {
int gt4_strip3d = 1;  // 0 with `strip3d.off`
int gt4_strip3d_clip = 1;  // NX-2026-12-01-GB, slice G3: 0 with `strip3d.noclip` (strips with clipping stay on the VU thread)
int gt4_strip3d_skip = 1;  // NX-2026-12-01-FZ, slice G2: 0 with `strip3d.loop` (the VU thread runs the vertex loop of every call)
// native/hw_gs/frontend/hw_gs_registers.cpp
extern const void *(*gt4_gs_strip_fetch_hook)(std::uint32_t number);
extern int (*gt4_gs_strip_data_hook)(std::uint32_t number);  // NX-2026-12-01-GI
// NX-2026-12-01-GI, slice G5a (docs/switch/NATIVE-3D.md): kept pieces. Run GH: the model data behind every shape
// draw is the same from frame to frame, yet about 36,000 vertices a frame went to the GS thread as records of 48
// bytes a vertex and were copied there twice. A record's vertex data that has been seen before is now kept once,
// in three arrays in GPU memory that the renderer made (positions, texture coordinates, colours; 16 bytes a
// vertex each), and later records with the same data only name it. The VU thread writes the arrays; the GS
// thread never reads a kept piece's vertices. Data is kept at its second sighting, so vertex data that changes
// every frame (lit colours) is never kept. `pieces.off` next to the program turns it off.
int gt4_pieces = 1;
extern int gt4_shape_dry;  // NX-2026-12-02-GQ, switch/source/pgl_shape_nx.cpp
extern unsigned long long gt4_ring_byref_stats[3];     // switch/source/coregs_nx.cpp
extern unsigned long long gt4_ring_byref_vif_dropped;  // NX-2026-12-02-GT
extern unsigned char *gt4_piece_arena[3];  // made by the renderer (writeback_dk.cpp); null until then
extern unsigned gt4_piece_capacity;        // vertices each array holds
extern int gt4_gs_strip_gpu;                       // 1: the renderer transforms; 0 with `strip3d.cpu`
extern unsigned long long gt4_gs_strip_counts[4];  // records to the renderer, through the front end, batches, dropped
// native/hw_gs/backend_dk/writeback_dk.cpp
extern unsigned long long gt4_strip3d_backend[4];  // batches, records, strips, vertices drawn
extern unsigned long long gt4_z_merge_counts[3];   // NX-2026-12-01-FW: depth batches with 24-bit Z, 32-bit Z, other
extern int gt4_z_merge;
extern unsigned long long gt4_strip3d_mixed;  // NX-2026-12-01-GD, writeback_dk.cpp
extern int gt4_gs_strip_mix;                   // hw_gs_registers.cpp
extern int gt4_tex_ids;                        // NX-2026-12-01-GE, writeback_dk.cpp
extern unsigned long long gt4_tex_id_stats[4];
extern int gt4_tex_lazy;                       // NX-2026-12-01-GF, writeback_dk.cpp
extern unsigned long long gt4_tex_lazy_stats[8];
extern unsigned long long gt4_tex_lazy_cause[6];  // NX-2026-12-01-GG
extern unsigned long long gt4_tex_hash_cause[2];
extern unsigned long long gt4_tex_why[8];  // NX-2026-12-02-GL
extern int gt4_tex_images;                 // NX-2026-12-02-GM
extern unsigned long long gt4_tex_image_stats[6];
}

namespace {

using gt4::strip3d::Record;

constexpr std::uint32_t kRecords = 1u << 12;  // several frames of the heaviest scene seen (about 700 strips a frame)
Record g_ring[kRecords];
Record g_taken;                               // GS thread: the record being drawn

std::atomic<std::uint32_t> g_sent{0};         // VU thread writes
std::atomic<std::uint32_t> g_seen{0};         // GS thread writes, as the next one
std::atomic<std::uint32_t> g_lost{0};
std::atomic<std::uint64_t> g_vertices{0};     // VU thread writes
std::atomic<std::uint32_t> g_clip_taken{0}, g_clip_declined{0};  // VU thread writes: strips of the program with clipping
gt4::strip3d::Check g_check;                  // VU thread writes

// NX-2026-12-02-GQ, native shape draw, step S2 as a dry run (docs/switch/NATIVE-3D.md). The shape hook on the main
// thread (pgl_shape_nx.cpp) decodes the pieces of the shapes it would take and leaves three kinds of numbers
// here: of a piece's vertex data, of a piece's GIF tag, of a draw's seven constant rows. The VU thread, which
// still does all the work, looks its own record's numbers up. Equal numbers mean the hook could have made the
// record. Nothing is drawn differently.
constexpr std::uint32_t kDrySlots = 1u << 14;
std::atomic<std::uint64_t> g_dry_keys[3][kDrySlots];
std::atomic<std::uint64_t> g_dry_found[3], g_dry_missing[3];
bool dry_has(int kind, std::uint64_t key) {
  for (std::uint32_t probe = 0; probe < 4u; ++probe)
    if (g_dry_keys[kind][(static_cast<std::uint32_t>(key) + probe) & (kDrySlots - 1u)].load(std::memory_order_relaxed) == key) return true;
  return false;
}

// VU thread only, except the counters.
struct PieceEntry {
  std::uint64_t k0 = 0, k1 = 0;  // both 0: free
  std::uint32_t piece = 0;       // 0: seen once; else first vertex in the arrays plus one
  float box[6] = {};
  float st[4] = {};
};
constexpr std::uint32_t kPieceSlots = 1u << 16;
PieceEntry g_piece_table[kPieceSlots];
std::uint32_t g_piece_used = 0;  // vertices written to the half of the arrays in use
// NX-2026-12-01-GJ: run GI filled the arrays before the race began (menus and car select keep pieces too) and
// a third of the race's records found no room. The arrays are now used as two halves. When the half in use
// is full, the table is emptied and keeping goes on in the other half; pieces are kept again at their second
// sighting. Records already sent still name the old half, which is not written again before the new half is
// full as well: far more records later than the ring of records or a frame of the GPU holds.
std::uint32_t g_piece_half = 0;  // 0 or 1
std::atomic<std::uint64_t> g_piece_turns{0};
std::atomic<std::uint64_t> g_piece_hits{0}, g_piece_first{0}, g_piece_kept{0}, g_piece_no_room{0}, g_piece_no_slot{0};
std::atomic<std::uint64_t> g_piece_hit_vertices{0};

inline std::uint64_t mix64(std::uint64_t h) {
  h ^= h >> 33;
  h *= 0xFF51AFD7ED558CCDull;
  h ^= h >> 33;
  h *= 0xC4CEB9FE1A85EC53ull;
  return h ^ (h >> 33);
}

// Names the record's vertex data as a kept piece, or notes it for the next time.
void piece_lookup(Record &slot) {
  slot.piece = 0;
  if (!gt4_pieces || !gt4_piece_arena[0] || slot.vertices == 0u) return;
  const std::uint32_t n = slot.vertices;
  std::uint64_t a, b;
  gt4::strip3d::data_key(n, slot.strips, slot.count, slot.data, a, b);  // NX-2026-12-02-GQ: shared with the shape hook
  PieceEntry *found = nullptr, *free_slot = nullptr, *once = nullptr;
  for (std::uint32_t probe = 0; probe < 8u; ++probe) {
    PieceEntry &e = g_piece_table[(static_cast<std::uint32_t>(a) + probe) & (kPieceSlots - 1u)];
    if (e.k0 == a && e.k1 == b) {
      found = &e;
      break;
    }
    if ((e.k0 | e.k1) == 0ull) {
      if (!free_slot) free_slot = &e;
    } else if (e.piece == 0u && !once) {
      once = &e;
    }
  }
  if (!found) {
    PieceEntry *target = free_slot ? free_slot : once;  // data seen once and not again gives its place up
    if (!target) {
      g_piece_no_slot.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    target->k0 = a;
    target->k1 = b;
    target->piece = 0;
    g_piece_first.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  if (found->piece == 0u) {
    const std::uint32_t half = gt4_piece_capacity / 2u;
    if (g_piece_used + n > half) {
      // The other half from here on. This record travels with its vertices; its data is noted as seen once.
      for (PieceEntry &e : g_piece_table) e = PieceEntry{};
      g_piece_half ^= 1u;
      g_piece_used = 0;
      g_piece_turns.fetch_add(1, std::memory_order_relaxed);
      g_piece_no_room.fetch_add(1, std::memory_order_relaxed);
      PieceEntry &e = g_piece_table[static_cast<std::uint32_t>(a) & (kPieceSlots - 1u)];
      e.k0 = a;
      e.k1 = b;
      return;
    }
    const std::uint32_t at = g_piece_half * half + g_piece_used;
    float lo[3], hi[3];
    if (!gt4::strip3d::scan_box(slot, slot.data, lo, hi, found->st)) return;
    std::memcpy(found->box, lo, 12);
    std::memcpy(found->box + 3, hi, 12);
    for (std::uint32_t i = 0; i < 3u; ++i)
      std::memcpy(gt4_piece_arena[i] + static_cast<std::size_t>(at) * 16u, slot.data + static_cast<std::size_t>(n) * 16u * i,
                  static_cast<std::size_t>(n) * 16u);
    found->piece = at + 1u;
    g_piece_used += n;
    g_piece_kept.fetch_add(1, std::memory_order_relaxed);
  } else {
    g_piece_hits.fetch_add(1, std::memory_order_relaxed);
    g_piece_hit_vertices.fetch_add(n, std::memory_order_relaxed);
  }
  slot.piece = found->piece;
  std::memcpy(slot.box, found->box, sizeof slot.box);
  std::memcpy(slot.st, found->st, sizeof slot.st);
}

const void *fetch(std::uint32_t number) {
  g_seen.fetch_add(1, std::memory_order_relaxed);
  const Record &slot = g_ring[number & (kRecords - 1u)];
  // The VU thread sets the number to 0 before it rewrites a slot and to the new number after.
  if (__atomic_load_n(&slot.number, __ATOMIC_ACQUIRE) != number) {
    g_lost.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
  }
  // NX-2026-12-01-GC: the head and the bytes of the record's vertices, not the whole slot.
  static_cast<gt4::strip3d::Head &>(g_taken) = slot;
  if (g_taken.vertices > gt4::strip3d::kMaxVertices) g_taken.vertices = 0;
  // NX-2026-12-01-GI: a record that names a kept piece is drawn without its vertex data.
  if (g_taken.piece == 0u) std::memcpy(g_taken.data, slot.data, static_cast<std::size_t>(g_taken.vertices) * 48u);
  if (__atomic_load_n(&slot.number, __ATOMIC_ACQUIRE) != number || g_taken.number != number) {
    g_lost.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
  }
  return &g_taken;
}

// GS thread, NX-2026-12-01-GI: the vertex data of the record just fetched, for a path that reads vertices.
int fetch_data(std::uint32_t number) {
  const Record &slot = g_ring[number & (kRecords - 1u)];
  if (g_taken.number != number || __atomic_load_n(&slot.number, __ATOMIC_ACQUIRE) != number) return 0;
  std::memcpy(g_taken.data, slot.data, static_cast<std::size_t>(g_taken.vertices) * 48u);
  return __atomic_load_n(&slot.number, __ATOMIC_ACQUIRE) == number ? 1 : 0;
}

}  // namespace

extern "C" {

// Main thread, NX-2026-12-02-GQ: a number the shape hook made (0 a piece's data, 1 its tag, 2 a draw's constants).
void gt4_shape_dry_note(int kind, unsigned long long key) {
  if (kind < 0 || kind > 2) return;
  std::uint32_t at = static_cast<std::uint32_t>(key) & (kDrySlots - 1u);
  for (std::uint32_t probe = 0; probe < 4u; ++probe) {
    const std::uint64_t have = g_dry_keys[kind][(at + probe) & (kDrySlots - 1u)].load(std::memory_order_relaxed);
    if (have == key) return;
    if (have == 0ull) {
      g_dry_keys[kind][(at + probe) & (kDrySlots - 1u)].store(key, std::memory_order_relaxed);
      return;
    }
  }
  g_dry_keys[kind][(at + (static_cast<std::uint32_t>(key >> 32) & 3u)) & (kDrySlots - 1u)].store(key, std::memory_order_relaxed);
}

// VU thread. Returns the number for the marker, or 0 when the strip is not taken.
std::uint32_t gt4_strip3d_put(const std::uint8_t *vu_memory, std::uint32_t base, const std::uint32_t first[4],
                              std::uint32_t vertices, std::uint32_t strips, const std::uint32_t registers[7][4],
                              const std::uint8_t *tag, const std::uint8_t *output, std::uint32_t kind) {
  if (!gt4_strip3d || vertices == 0u || vertices > gt4::strip3d::kMaxVertices || strips == 0u ||
      strips > gt4::strip3d::kMaxStrips)
    return 0u;
  if (kind != 0u) {
    // NX-2026-12-01-GB, slice G3: a strip of the program with clipping. Only the renderer can clip it, so it is
    // taken only when the renderer will draw it as it is: the GPU path on, the VU thread not running vertex
    // loops (slice G2 on), and a packet of smooth-shaded triangle strips with STQ coordinates and XYZF2
    // vertices (the tag's PRE, PRIM and third register).
    std::uint64_t tag_words[2];
    std::memcpy(tag_words, tag, 16);
    const std::uint32_t prim = static_cast<std::uint32_t>(tag_words[0] >> 47) & 0x7FFu;
    const bool pre = ((tag_words[0] >> 46) & 1u) != 0u;
    const bool usable = pre && (prim & 7u) == 4u && (prim & 0x008u) != 0u && (prim & 0x100u) == 0u &&
                        ((tag_words[1] >> 8) & 0xFu) == 4u;
    if (!gt4_strip3d_clip || !gt4_strip3d_skip || !gt4_gs_strip_gpu || !usable) {
      g_clip_declined.fetch_add(1, std::memory_order_relaxed);
      return 0u;
    }
    g_clip_taken.fetch_add(1, std::memory_order_relaxed);
  }
  std::uint32_t number = (g_sent.load(std::memory_order_relaxed) + 1u) & 0x7FFFFFFFu;  // bit 31 is free for the caller
  if (number == 0u) number = 1u;
  Record &slot = g_ring[number & (kRecords - 1u)];
  __atomic_store_n(&slot.number, 0u, __ATOMIC_RELEASE);
  gt4::strip3d::fill(slot, vu_memory, base, first, vertices, strips, registers, tag);
  slot.clip = kind != 0u ? 1u : 0u;
  if (gt4_shape_dry) {  // NX-2026-12-02-GQ: would the shape hook have made this record?
    std::uint64_t a, b;
    gt4::strip3d::data_key(slot.vertices, slot.strips, slot.count, slot.data, a, b);
    std::uint32_t tag_words[4];
    std::memcpy(tag_words, tag, 16);
    // The seven rows in the order of VU memory: matrix (VF28 to VF31), scale (VF25), offset (VF26), limit (VF24).
    std::uint32_t rows[28];
    std::memcpy(rows, registers[3], 64);
    std::memcpy(rows + 16, registers[1], 16);
    std::memcpy(rows + 20, registers[2], 16);
    std::memcpy(rows + 24, registers[0], 16);
    const std::uint64_t keys[3] = {a ^ (b << 1), gt4::strip3d::words_key(tag_words, 3u, a), gt4::strip3d::words_key(rows, 28u, 0u)};
    for (int i = 0; i < 3; ++i) (dry_has(i, keys[i]) ? g_dry_found[i] : g_dry_missing[i]).fetch_add(1, std::memory_order_relaxed);
  }
  piece_lookup(slot);  // NX-2026-12-01-GI
  if (output && (number & 15u) == 0u) gt4::strip3d::check(slot, output, g_check);
  __atomic_store_n(&slot.number, number, __ATOMIC_RELEASE);
  g_sent.store(number, std::memory_order_relaxed);
  g_vertices.fetch_add(vertices, std::memory_order_relaxed);
  return number;
}

// VU thread, NX-2026-12-01-FZ: the program's output for a record made a moment ago (every 16th).
void gt4_strip3d_check(std::uint32_t number, const std::uint8_t *output) {
  const Record &slot = g_ring[number & (kRecords - 1u)];
  if (slot.number == number) gt4::strip3d::check(slot, output, g_check);
}

void gt4_strip3d_install(int gpu) {
  gt4_gs_strip_fetch_hook = fetch;
  gt4_gs_strip_data_hook = fetch_data;
  gt4_gs_strip_gpu = gpu;
}

// Main thread, every 600 guest frames.
void gt4_strip3d_report(unsigned long long frame) {
  const gt4::strip3d::Check k = g_check;  // a torn read only blurs one line
  if (frame == 0 || frame % 600u != 0u) return;
  std::fprintf(stderr,
               "[strip3d] f=%llu on=%d gpu=%d skip_loop=%d clip=%d clip_taken=%u clip_declined=%u sent=%u seen=%u lost=%u vertices=%llu | front end: to_renderer=%llu own=%llu "
               "batches=%llu dropped=%llu | renderer: batches=%llu records=%llu strips=%llu vertices=%llu\n",
               frame, gt4_strip3d, gt4_gs_strip_gpu, gt4_strip3d_skip, gt4_strip3d_clip,
               g_clip_taken.load(std::memory_order_relaxed), g_clip_declined.load(std::memory_order_relaxed),
               g_sent.load(std::memory_order_relaxed),
               g_seen.load(std::memory_order_relaxed), g_lost.load(std::memory_order_relaxed),
               static_cast<unsigned long long>(g_vertices.load(std::memory_order_relaxed)), gt4_gs_strip_counts[0],
               gt4_gs_strip_counts[1], gt4_gs_strip_counts[2], gt4_gs_strip_counts[3], gt4_strip3d_backend[0],
               gt4_strip3d_backend[1], gt4_strip3d_backend[2], gt4_strip3d_backend[3]);
  std::fprintf(stderr,
               "[pieces] f=%llu on=%d records that named a kept piece=%llu (vertices=%llu) data seen for the first time=%llu "
               "pieces kept=%llu vertices kept=%u of %u (half %u, changes of half=%llu) no room=%llu no table slot=%llu\n",
               frame, gt4_pieces, static_cast<unsigned long long>(g_piece_hits.load(std::memory_order_relaxed)),
               static_cast<unsigned long long>(g_piece_hit_vertices.load(std::memory_order_relaxed)),
               static_cast<unsigned long long>(g_piece_first.load(std::memory_order_relaxed)),
               static_cast<unsigned long long>(g_piece_kept.load(std::memory_order_relaxed)), g_piece_used, gt4_piece_capacity / 2u,
               g_piece_half, static_cast<unsigned long long>(g_piece_turns.load(std::memory_order_relaxed)),
               static_cast<unsigned long long>(g_piece_no_room.load(std::memory_order_relaxed)),
               static_cast<unsigned long long>(g_piece_no_slot.load(std::memory_order_relaxed)));
  std::fprintf(stderr, "[ring-byref] f=%llu since start: references found changed=%llu, of those VIF1 data handed on as NOPs=%llu\n",
               frame, gt4_ring_byref_stats[2], gt4_ring_byref_vif_dropped);
  std::fprintf(stderr,
               "[shape-dry] f=%llu VU records whose number the shape hook also made / did not: vertex data %llu / %llu, "
               "tag %llu / %llu, constants %llu / %llu\n",
               frame, static_cast<unsigned long long>(g_dry_found[0].load()), static_cast<unsigned long long>(g_dry_missing[0].load()),
               static_cast<unsigned long long>(g_dry_found[1].load()), static_cast<unsigned long long>(g_dry_missing[1].load()),
               static_cast<unsigned long long>(g_dry_found[2].load()), static_cast<unsigned long long>(g_dry_missing[2].load()));
  std::fprintf(stderr, "[strip3d] f=%llu mix=%d batches with records and primitives=%llu\n", frame, gt4_gs_strip_mix,
               gt4_strip3d_mixed);
  std::fprintf(stderr, "[tex-ids] f=%llu on=%d uploads noted=%llu blocks noted=%llu textures by number=%llu textures hashed=%llu\n",
               frame, gt4_tex_ids, gt4_tex_id_stats[0], gt4_tex_id_stats[1], gt4_tex_id_stats[2], gt4_tex_id_stats[3]);
  std::fprintf(stderr,
               "[tex-lazy] f=%llu on=%d uploads not written=%llu blocks=%llu written on demand=%llu ended by a whole write=%llu "
               "contents kept=%llu given up=%llu MiB kept=%.1f no room=%llu\n",
               frame, gt4_tex_lazy, gt4_tex_lazy_stats[0], gt4_tex_lazy_stats[1], gt4_tex_lazy_stats[2], gt4_tex_lazy_stats[3],
               gt4_tex_lazy_stats[4], gt4_tex_lazy_stats[5], static_cast<double>(gt4_tex_lazy_stats[6]) / 1048576.0,
               gt4_tex_lazy_stats[7]);
  std::fprintf(stderr,
               "[tex-lazy] f=%llu blocks written for: reads through the hook=%llu part writes=%llu texture hash=%llu "
               "texture decode=%llu target rectangles=%llu other=%llu | textures hashed because: first block has no number=%llu "
               "a later block differs=%llu\n",
               frame, gt4_tex_lazy_cause[0], gt4_tex_lazy_cause[1], gt4_tex_lazy_cause[2], gt4_tex_lazy_cause[3],
               gt4_tex_lazy_cause[4], gt4_tex_lazy_cause[5], gt4_tex_hash_cause[0], gt4_tex_hash_cause[1]);
  std::fprintf(stderr,
               "[tex-image] f=%llu on=%d textures known by an image=%llu | not: image ended=%llu other format or width=%llu "
               "no image at the address=%llu | images noted=%llu ended by a write=%llu\n",
               frame, gt4_tex_images, gt4_tex_image_stats[0], gt4_tex_image_stats[1], gt4_tex_image_stats[2],
               gt4_tex_image_stats[3], gt4_tex_image_stats[4], gt4_tex_image_stats[5]);
  std::fprintf(stderr,
               "[tex-why] f=%llu numbered uploads noted=%llu | hashed textures whose blocks were written by: one numbered "
               "upload=%llu several numbered uploads=%llu a block never numbered=%llu a block written since=%llu | "
               "8-bit=%llu 4-bit=%llu other=%llu\n",
               frame, gt4_tex_why[7], gt4_tex_why[0], gt4_tex_why[1], gt4_tex_why[2], gt4_tex_why[3], gt4_tex_why[4],
               gt4_tex_why[5], gt4_tex_why[6]);
  std::fprintf(stderr,
               "[strip3d] f=%llu check calls=%llu vertices=%llu "
               "xy same=%llu one=%llu more=%llu worst=%u z same=%llu near=%llu more=%llu worst=%u facing=%llu q=%llu colour=%llu fog=%llu xyzf=%llu\n",
               frame, k.calls, k.vertices, k.xy_same,
               k.xy_one, k.xy_more, k.worst_xy, k.z_same, k.z_near, k.z_more, k.worst_z, k.facing_differs, k.q_differs,
               k.colour_differs, k.fog_differs, k.xyzf_calls);
}

}  // extern "C"
