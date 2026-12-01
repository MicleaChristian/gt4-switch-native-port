// TASK-174: CoreGS writeback drawer on deko3d (1x GPU path for Switch).
//
// The GPU holds copies of the current frame buffer and Z buffer ("surfaces"), seeded from GS
// local memory (SLM). Batches the GPU path reproduces are rasterised there; the rest fall back to
// the CPU reference drawer. Ordering contract with the CPU side:
// - GPU-drawn pixels are written back before anything reads SLM: a CPU draw, the display compose
//   (colour only), a FIFO read, a texture or transfer that overlaps a surface;
// - when SLM changes behind the drawer (CPU draw, transfer), the GPU copies are re-seeded and
//   decoded textures dropped.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "dk_gpu.hpp"
#include "hw_batch.hpp"
#include "hw_clut.hpp"
#include "hw_memory.hpp"

namespace hwgs::dk {

// Why a batch went to the CPU drawer. Counted per reason for stderr.log.
enum class Reject : int {
  DepthUnavailable, // depth test or write while the start-up depth self-test failed
  ZFormat,          // Z buffer format the depth path does not handle
  AlphaFailBlend,   // alpha test fail action that needs a second pass, combined with blending
  DestAlphaTest,    // DATE
  Blend,            // blend equation not expressible with GPU blend factors, Ad coefficient, or PABE
  ColClamp,         // COLCLAMP = 0 (wrap instead of clamp)
  FramePsm,         // frame format other than CT32/CT24
  FrameMask,        // FBMSK != 0
  PrimMix,          // lines mixed with other primitives
  Texture,          // texture format or size the decoder does not handle
  Surface,          // draw area outside the 1024x1024 GPU surface
  Other,            // AA1, unsafe Q, vertex overflow
  Count
};

struct DkGpuStats {
  std::uint64_t submissions = 0;
  std::uint64_t draws = 0;
  std::uint64_t vertices = 0;
  std::uint64_t batches = 0;
  std::uint64_t clears = 0;
  std::uint64_t present_frames = 0;
  std::uint64_t upload_bytes = 0;
  std::uint64_t readback_bytes = 0;
  std::uint64_t cpu_fallback = 0;
  std::uint64_t tex_cache_hits = 0;
  std::uint64_t flushes = 0;
  std::uint64_t tex_hit_flushes = 0;    // colour written back because a texture read a dirty frame
  std::uint64_t mem_access_flushes = 0; // colour written back before IMAGE/BITBLT touched it
  std::uint64_t tex_targeted_drops = 0; // NX-2026-11-27-T: cache entries dropped by range
  std::uint64_t rtt_direct = 0;         // NX-2026-11-27-T: textures sampled straight from a GPU colour slot
  std::uint64_t waits = 0;              // NX-2026-11-27-T: submit_and_wait calls (GPU stalls)
  std::uint64_t victim_flushes = 0;    // NX-2026-11-27-AA: LRU colour slot evicted while dirty
  std::uint64_t coherence_flushes = 0; // NX-2026-11-27-AA: other slot written back before a seed
  std::uint64_t seeds = 0;
  std::uint64_t depth_batches = 0;
  std::uint64_t mip_base_level = 0; // mipmapped batches drawn from the base level (approximation)
  std::uint64_t gpu_scanouts = 0;   // display taken from the GPU colour target (no CPU compose)
  std::uint64_t direct_presents = 0; // scanouts blitted straight into the swapchain (no readback)
  std::uint64_t rejects[static_cast<int>(Reject::Count)] = {};
};

// Fixed GS working surface. Display composes from SLM after a deferred GPU flush.
constexpr int kDkSurface = 1024;

class WritebackDk {
public:
  bool init(const DkHandles &handles, std::string &error);
  void shutdown();
  bool ready() const { return ready_; }

  // Rasterise one CoreGS batch on the GPU. Approximate features beat a CPU fallback on Switch.
  // Returns false only when the batch is skipped (GPU dead / unusable); callers must not soft-draw.
  bool draw_batch(const hwgs::Batch &batch, memory::LocalMemory &local, const clut::ClutUnit &clut,
                  std::string &error);

  // Write dirty GPU pixels back into SLM: colour and depth, or colour only (display compose).
  bool flush_to_slm(memory::LocalMemory &local, std::string &error, bool colour_only = false);

  // Display path: copy the GPU colour target into host RGBA8 when it matches DISPFB. Rows of the
  // read rectangle the slot does not hold yet are seeded from `local` first, after writing back any
  // other slot with unflushed draws over the same memory. Line-doubles when display_h == 2 * read_h
  // (FFMD). Returns false → caller uses CPU compose.
  bool try_scanout(std::uint32_t fbp_pages, std::uint32_t fbw, std::uint32_t psm, std::int32_t dbx,
                   std::int32_t dby, std::uint32_t read_w, std::uint32_t read_h, std::uint32_t display_w,
                   std::uint32_t display_h, std::vector<std::uint32_t> &rgba, memory::LocalMemory &local,
                   std::string &error);

  // Zero-copy display: same match rules as try_scanout, but the colour target is blitted into the
  // attached present swapchain on the GPU (no readback, no wait). False → caller tries try_scanout.
  bool try_present_direct(std::uint32_t fbp_pages, std::uint32_t fbw, std::uint32_t psm, std::int32_t dbx,
                          std::int32_t dby, std::uint32_t read_w, std::uint32_t read_h, std::uint32_t display_w,
                          std::uint32_t display_h, memory::LocalMemory &local, std::string &error);

  // A transfer is about to access [block, block + blocks). Writes GPU pixels back when the range
  // overlaps them, and forgets the GPU copies when the transfer writes over them.
  void before_memory_access(memory::LocalMemory &local, std::uint32_t block, std::uint32_t blocks, bool write);

  // NX-2026-11-29-EK: identical re-uploads (front end gt4_gs_upload_same_hook). True when this
  // complete HOST->LOCAL upload of whole 32-bit pages would store exactly the bytes local memory
  // holds (its source is the same as the last upload of that rectangle, checked by hash, and the
  // destination still holds what that upload stored) and no GPU surface has unflushed pixels in
  // those blocks; the upload can then be dropped. upload_written records a completed upload.
  // NX-2026-12-01-GF: see the definition.
  bool lazy_upload(memory::LocalMemory &local, unsigned dbp, unsigned dbw, unsigned psm, unsigned x, unsigned y, unsigned w,
                   unsigned h, const std::uint8_t *data, std::size_t bytes);
  // NX-2026-12-01-GE: see the definition.
  void note_content(unsigned dbp, unsigned dbw, unsigned psm, unsigned x, unsigned y, unsigned w, unsigned h,
                    const std::uint8_t *data, std::size_t bytes);
  bool upload_unchanged(memory::LocalMemory &local, unsigned dbp, unsigned dbw, unsigned psm, unsigned x, unsigned y,
                        unsigned w, unsigned h, const std::uint8_t *data, std::size_t bytes);
  void upload_written(memory::LocalMemory &local, unsigned dbp, unsigned dbw, unsigned psm, unsigned x, unsigned y, unsigned w,
                      unsigned h, const std::uint8_t *data, std::size_t bytes);

  // Count a batch that was not drawn on the GPU (no soft fallback).
  void note_cpu_fallback();

  void invalidate_textures();

  void report(std::FILE *out) const;

  const DkGpuStats &stats() const { return stats_; }
  int surface() const { return kDkSurface; }

  // Host switch (Switch `gpudraw.off`): when false, init() refuses and CoreGS draws on the CPU.
  static void set_allowed(bool allowed);

  struct State; // deko3d objects; defined in writeback_dk.cpp only

private:
  void memory_written();
  bool self_test(std::string &error);
  bool scanout_impl(std::uint32_t fbp_pages, std::uint32_t fbw, std::uint32_t psm, std::int32_t dbx, std::int32_t dby,
                    std::uint32_t read_w, std::uint32_t read_h, std::uint32_t display_w, std::uint32_t display_h,
                    std::vector<std::uint32_t> *rgba, memory::LocalMemory &local, std::string &error);

  DkHandles handles_{};
  bool ready_ = false;
  DkGpuStats stats_{};
  // Snapshot at last report() for per-60f deltas on stderr [hw-dk] lines.
  mutable DkGpuStats last_report_{};
  mutable bool has_last_report_ = false;
  State *state_ = nullptr;
};

} // namespace hwgs::dk
