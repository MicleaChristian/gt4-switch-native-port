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

extern "C" {
int gt4_strip3d = 1;  // 0 with `strip3d.off`
int gt4_strip3d_skip = 1;  // NX-2026-12-01-FZ, slice G2: 0 with `strip3d.loop` (the VU thread runs the vertex loop of every call)
// native/hw_gs/frontend/hw_gs_registers.cpp
extern const void *(*gt4_gs_strip_fetch_hook)(std::uint32_t number);
extern int gt4_gs_strip_gpu;                       // 1: the renderer transforms; 0 with `strip3d.cpu`
extern unsigned long long gt4_gs_strip_counts[4];  // records to the renderer, through the front end, batches, dropped
// native/hw_gs/backend_dk/writeback_dk.cpp
extern unsigned long long gt4_strip3d_backend[4];  // batches, records, strips, vertices drawn
extern unsigned long long gt4_z_merge_counts[3];   // NX-2026-12-01-FW: depth batches with 24-bit Z, 32-bit Z, other
extern int gt4_z_merge;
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
gt4::strip3d::Check g_check;                  // VU thread writes

const void *fetch(std::uint32_t number) {
  g_seen.fetch_add(1, std::memory_order_relaxed);
  const Record &slot = g_ring[number & (kRecords - 1u)];
  // The VU thread sets the number to 0 before it rewrites a slot and to the new number after.
  if (__atomic_load_n(&slot.number, __ATOMIC_ACQUIRE) != number) {
    g_lost.fetch_add(1, std::memory_order_relaxed);
    return nullptr;
  }
  g_taken = slot;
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
                              const std::uint8_t *tag, const std::uint8_t *output) {
  if (!gt4_strip3d || vertices == 0u || vertices > gt4::strip3d::kMaxVertices || strips == 0u ||
      strips > gt4::strip3d::kMaxStrips)
    return 0u;
  std::uint32_t number = (g_sent.load(std::memory_order_relaxed) + 1u) & 0x7FFFFFFFu;  // bit 31 is free for the caller
  if (number == 0u) number = 1u;
  Record &slot = g_ring[number & (kRecords - 1u)];
  __atomic_store_n(&slot.number, 0u, __ATOMIC_RELEASE);
  gt4::strip3d::fill(slot, vu_memory, base, first, vertices, strips, registers, tag);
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
               "[strip3d] f=%llu on=%d gpu=%d skip_loop=%d sent=%u seen=%u lost=%u vertices=%llu | front end: to_renderer=%llu own=%llu "
               "batches=%llu dropped=%llu | renderer: batches=%llu records=%llu strips=%llu vertices=%llu\n",
               frame, gt4_strip3d, gt4_gs_strip_gpu, gt4_strip3d_skip, g_sent.load(std::memory_order_relaxed),
               g_seen.load(std::memory_order_relaxed), g_lost.load(std::memory_order_relaxed),
               static_cast<unsigned long long>(g_vertices.load(std::memory_order_relaxed)), gt4_gs_strip_counts[0],
               gt4_gs_strip_counts[1], gt4_gs_strip_counts[2], gt4_gs_strip_counts[3], gt4_strip3d_backend[0],
               gt4_strip3d_backend[1], gt4_strip3d_backend[2], gt4_strip3d_backend[3]);
  std::fprintf(stderr, "[zmerge] f=%llu on=%d depth batches: z24=%llu z32=%llu other=%llu\n", frame, gt4_z_merge,
               gt4_z_merge_counts[0], gt4_z_merge_counts[1], gt4_z_merge_counts[2]);
  std::fprintf(stderr,
               "[strip3d] f=%llu check calls=%llu vertices=%llu "
               "xy same=%llu one=%llu more=%llu worst=%u z same=%llu near=%llu more=%llu worst=%u facing=%llu q=%llu colour=%llu fog=%llu xyzf=%llu\n",
               frame, k.calls, k.vertices, k.xy_same,
               k.xy_one, k.xy_more, k.worst_xy, k.z_same, k.z_near, k.z_more, k.worst_z, k.facing_differs, k.q_differs,
               k.colour_differs, k.fog_differs, k.xyzf_calls);
}

}  // extern "C"
