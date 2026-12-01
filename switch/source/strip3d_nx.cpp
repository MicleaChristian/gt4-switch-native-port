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
  std::memcpy(g_taken.data, slot.data, static_cast<std::size_t>(g_taken.vertices) * 48u);
  if (__atomic_load_n(&slot.number, __ATOMIC_ACQUIRE) != number || g_taken.number != number) {
    g_lost.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
  }
  return &g_taken;
}

}  // namespace

extern "C" {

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
               "[strip3d] f=%llu check calls=%llu vertices=%llu "
               "xy same=%llu one=%llu more=%llu worst=%u z same=%llu near=%llu more=%llu worst=%u facing=%llu q=%llu colour=%llu fog=%llu xyzf=%llu\n",
               frame, k.calls, k.vertices, k.xy_same,
               k.xy_one, k.xy_more, k.worst_xy, k.z_same, k.z_near, k.z_more, k.worst_z, k.facing_differs, k.q_differs,
               k.colour_differs, k.fog_differs, k.xyzf_calls);
}

}  // extern "C"
