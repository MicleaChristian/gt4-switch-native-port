// TASK-174: strong Switch entry — donor boot + CoreGS BackendDk (deko3d present).
#include "runtime_link.hpp"

#include "coregs_nx.hpp"
#include "gt4_switch.hpp"
#include "perf_nx.hpp"
#include "platform/nx/deko3d_present.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "race_display.hpp"
#if defined(__SWITCH__)
#include "bench_run.hpp"
#include "gt4_nx_build_id.hpp"
extern int gt4_nx_bench_ended;  // main.cpp: quit the program after a bench replay
extern "C" int gt4_pgl_native;  // NX-2026-12-01-FO: switch/source/pgl_native_nx.cpp
extern "C" int gt4_set_ids;     // NX-2026-12-02-GK
extern "C" unsigned gt4_tt_first;  // NX-2026-12-02-GN, writeback_dk.cpp
extern "C" {
// NX-2026-12-01-FT: native 3D path, strips transformed by the GPU (switch/source/strip3d_nx.cpp)
extern int gt4_strip3d;
extern int gt4_strip3d_skip;  // NX-2026-12-01-FZ
extern int gt4_strip3d_clip;  // NX-2026-12-01-GB
extern int gt4_gs_strip_mix;  // NX-2026-12-01-GD, native/hw_gs/frontend/hw_gs_registers.cpp
extern int gt4_tex_ids;       // NX-2026-12-01-GE, native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_tex_lazy;      // NX-2026-12-01-GF
extern int gt4_pieces;        // NX-2026-12-01-GI, switch/source/strip3d_nx.cpp
extern int gt4_tex_images;    // NX-2026-12-02-GM, native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_strip3d_flip, gt4_strip3d_nocull;  // native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_z_merge;                           // NX-2026-12-01-FW, writeback_dk.cpp
extern int gt4_zt_state;                          // NX-2026-12-01-FX, writeback_dk.cpp: depth trace of one frame
int gt4_zt_on = 0;                                // 1 with `ztrace.on`
void gt4_strip3d_install(int gpu);
void gt4_strip3d_report(unsigned long long frame);
}
namespace gt4::pgl_native {
void start();
void vblank(std::uint64_t frame);
}
namespace gt4::capture {        // NX-2026-12-02-GR: switch/source/capture_nx.cpp
void enable(const char *dir);
void vblank(std::uint64_t frame, bool both_sticks);
bool status(char *text, std::size_t cap, double fps);
int phase();
}
namespace gt4::pgl_shape {      // NX-2026-12-01-GH: switch/source/pgl_shape_nx.cpp
void vblank(std::uint64_t frame);
}
extern "C" int gt4_shape_census;
extern "C" void gt4_shape_capture(const char *path);  // NX-2026-12-02-GO
extern "C" int gt4_shape_dry;  // NX-2026-12-02-GQ
namespace gt4::census {         // NX-2026-12-01-FM: switch/source/census_nx.cpp
void enable(const char *dir, const char *build_id);
void vblank(std::uint64_t vblank, std::uint64_t bench_first, bool trigger);
}
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#if defined(__SWITCH__)
#include <switch.h>
#endif

void register_generated_code();
void register_generated_vu();

#if defined(__SWITCH__)
// Strong when VU1 AOT overlay is linked (patch-vu-perf.py); null when stubbed.
extern "C" void gt4_vu1_aot_snapshot(std::uint64_t *, std::uint64_t *, std::uint64_t *) __attribute__((weak));
#endif

// NX-2026-11-27-CC: measuring switch of the video decoder (private/switch-ipu-runtime/ipu.cpp).
extern "C" {
extern int gt4_ipu_stub;
extern int gt4_movie_native;  // NX-2026-11-27-CF: native movie decoding, see ipu.cpp
extern int gt4_nx_single_window;  // NX-2026-11-27-CL: native/platform/nx/deko3d_present.cpp
extern int gt4_movie_gpu;         // NX-2026-11-27-CT: native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_big_write_drop;    // NX-2026-11-27-DA: native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_gpu_spin;          // NX-2026-11-27-DB: native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_page_write;        // NX-2026-11-27-DG: native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_frameskip_n, gt4_frameskip_phase;  // NX-2026-11-27-DN: switch/source/coregs_nx.cpp
extern int gt4_vu_native;         // NX-2026-11-28-DO: switch/source/coregs_nx.cpp
extern int gt4_vu_native_27a8;    // NX-2026-11-28-EA: switch/source/coregs_nx.cpp
extern int gt4_vu_native_top;     // NX-2026-11-28-EC: switch/source/coregs_nx.cpp
extern int gt4_vu_native_clip;    // NX-2026-11-29-EI: switch/source/coregs_nx.cpp
extern int gt4_vu_native_loops;   // NX-2026-11-29-ER: switch/source/coregs_nx.cpp
extern int gt4_vu0_fast;          // NX-2026-11-29-ES: switch/source/coregs_nx.cpp
extern int gt4_vu0_aot, gt4_vu0_verify_every;  // NX-2026-11-29-EU: switch/source/coregs_nx.cpp
extern int gt4_vu0_native;        // NX-2026-11-29-EX: switch/source/coregs_nx.cpp
extern int gt4_ring_zva;          // NX-2026-11-29-EY: switch/source/coregs_nx.cpp
extern int gt4_ring_dedupe;       // NX-2026-12-01-FI: switch/source/coregs_nx.cpp
extern int gt4_ring_byref;        // NX-2026-12-01-FL: switch/source/coregs_nx.cpp
extern int gt4_upload_same;       // NX-2026-11-29-EK: native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_queue_spin_us;     // NX-2026-11-28-EE: switch/source/coregs_nx.cpp
extern int gt4_log_async;         // NX-2026-11-28-EG: switch/source/perf_nx.cpp
extern int gt4_gpu_eager;         // NX-2026-11-28-DP: native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_clut_exact_read;   // NX-2026-11-28-DS: native/hw_gs/frontend/hw_front_end.cpp
extern int gt4_dirty_trim, gt4_tr_on;  // NX-2026-11-28-DS: native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_rb_early;          // NX-2026-11-28-DV: native/hw_gs/backend_dk/writeback_dk.cpp
extern int gt4_vertex_trace_full; // NX-2026-11-28-DY: native/hw_gs/frontend/hw_front_end.cpp
}

#if defined(__SWITCH__)
#include <unistd.h>
#include "vu0_macro_fast.hpp"  // NX-2026-11-29-EZ: self-test of the four-lane multiply
#endif

#if defined(__SWITCH__) && defined(GT4_PGO_GENERATE)
// NX-2026-11-29-FA: training build of the profile-guided optimisation (switch/runtime.mk,
// EE_PROFILE_FLAGS). The translated EE units count their edges; GCC lists their counters in the
// section gt4_gcov_info (-fprofile-info-section) instead of writing them at exit itself, because
// the file names it would use are the build PC's paths. At the end of the run every unit's counts
// go to <app>/pgo/<object name>.gcda (ee_unit_00E4.gcda ...), the files the next build reads.
extern "C" {
#include <gcov.h>  // C declarations without extern "C" of their own
}
#include <cstdlib>
#include <sys/stat.h>
extern "C" const struct gcov_info *const __start_gt4_gcov_info[];
extern "C" const struct gcov_info *const __stop_gt4_gcov_info[];
namespace {
struct PgoFile {
  std::string dir;
  std::FILE *file = nullptr;
  unsigned long long bytes = 0;
};
void pgo_filename(const char *name, void *arg) {
  auto *out = static_cast<PgoFile *>(arg);
  const char *base = name;
  for (const char *p = name; p && *p; ++p)
    if (*p == '/' || *p == '\\') base = p + 1;
  out->file = std::fopen((out->dir + "/" + base).c_str(), "wb");
}
void pgo_dump(const void *data, unsigned bytes, void *arg) {
  auto *out = static_cast<PgoFile *>(arg);
  if (out->file && std::fwrite(data, 1, bytes, out->file) == bytes) out->bytes += bytes;
}
void *pgo_allocate(unsigned bytes, void *) { return std::malloc(bytes); }
void pgo_write(const std::string &app) {
  const std::string dir = app + "/pgo";
  mkdir(dir.c_str(), 0777);
  unsigned files = 0, failed = 0;
  unsigned long long bytes = 0;
  for (const struct gcov_info *const *info = __start_gt4_gcov_info; info < __stop_gt4_gcov_info; ++info) {
    PgoFile out;
    out.dir = dir;
    __gcov_info_to_gcda(*info, pgo_filename, pgo_dump, pgo_allocate, &out);
    if (out.file) {
      std::fclose(out.file);
      ++files;
      bytes += out.bytes;
    } else {
      ++failed;
    }
  }
  std::fprintf(stderr, "[pgo] training build: %u profile files (%llu bytes) written to %s, %u failed\n", files, bytes,
               dir.c_str(), failed);
}
}  // namespace
#endif
namespace {
// NX-2026-11-27-CK: boot stage marker. Writes one line to stderr.log and asks the file system to
// commit it, so the line survives when the host dies right after: a PC emulator that aborts keeps
// only what was committed (run CJ under Eden lost every line after the "logs:" one).
// NX-2026-11-27-CN: an empty file `bootslow` next to the program makes every marker wait 1.5 s
// after it is committed, which tells a failure tied to one stage from one that comes at a fixed
// time whatever the stage (run CM under Eden: death at the same marker with three different code
// paths behind it).
// NX-2026-11-27-CO: with `bootslow` each marker also leaves an empty file stageNN.txt next to the
// program (NN counts the markers). Run CN under Eden: the committed log still ended two markers
// before the point the timing gave, so the log alone cannot place the failure there; a created
// file is on the host disk at once.
bool g_boot_slow = false;
std::string g_boot_dir;
int g_boot_index = 0;
void boot_stage(const char *what) {
  std::fprintf(stderr, "[boot-stage] %s\n", what);
#if defined(__SWITCH__)
  if (!gt4_nx_single_window) { // NX-2026-11-27-CQ: no commit on an `autostart` run, see setvbuf below
    std::fflush(stderr);
    fsync(fileno(stderr));
  }
  if (g_boot_slow) {
    char name[32];
    std::snprintf(name, sizeof name, "/stage%02d.txt", ++g_boot_index);
    if (std::FILE *f = std::fopen((g_boot_dir + name).c_str(), "wb")) {
      std::fputs(what, f);
      std::fclose(f);
    }
    svcSleepThread(1'500'000'000ull);
  }
#endif
}
}  // namespace

namespace {

bool file_readable(const char *path) {
  if (!path || !*path) return false;
  FILE *f = std::fopen(path, "rb");
  if (!f) return false;
  std::fclose(f);
  return true;
}

void set_msg(char *message, std::size_t cap, const char *text) {
  if (!message || cap == 0) return;
  std::snprintf(message, cap, "%s", text ? text : "");
}

#if defined(__SWITCH__)
PadState g_boot_pad{};
std::vector<std::uint32_t> g_frame_rgba;
std::string g_last_app_dir;
// NX-2026-11-27-AC: "_depth_on" / "_depth_off", part of every log file name so a copied log
// says which mode produced it. Uses the same opt-in file lookup as WritebackDk.
std::string g_log_tag;
std::vector<std::uint32_t> g_held_field;
std::uint32_t g_held_w = 0;
std::uint32_t g_held_h = 0;

constexpr std::uint16_t kBtnSelect = 1u << 0;
constexpr std::uint16_t kBtnL3 = 1u << 1;
constexpr std::uint16_t kBtnR3 = 1u << 2;
constexpr std::uint16_t kBtnStart = 1u << 3;
constexpr std::uint16_t kBtnUp = 1u << 4;
constexpr std::uint16_t kBtnRight = 1u << 5;
constexpr std::uint16_t kBtnDown = 1u << 6;
constexpr std::uint16_t kBtnLeft = 1u << 7;
constexpr std::uint16_t kBtnL2 = 1u << 8;
constexpr std::uint16_t kBtnR2 = 1u << 9;
constexpr std::uint16_t kBtnL1 = 1u << 10;
constexpr std::uint16_t kBtnR1 = 1u << 11;
constexpr std::uint16_t kBtnTriangle = 1u << 12;
constexpr std::uint16_t kBtnCircle = 1u << 13;
constexpr std::uint16_t kBtnCross = 1u << 14;
constexpr std::uint16_t kBtnSquare = 1u << 15;

void write_halt_log(const char *why) {
  if (g_last_app_dir.empty() || !why) return;
  const std::string path = g_last_app_dir + "/halt" + g_log_tag + ".log";
  FILE *f = std::fopen(path.c_str(), "wb");
  if (!f) return;
  std::fprintf(f, "%s\n", why);
  std::fclose(f);
}

std::uint8_t stick_to_ps2(float v, bool invert) {
  float t = invert ? -v : v;
  if (t < -1.f) t = -1.f;
  if (t > 1.f) t = 1.f;
  return static_cast<std::uint8_t>((t * 0.5f + 0.5f) * 255.f + 0.5f);
}

// NX bench: a fixed benchmark scene (native/bench_run.hpp). With an empty file `bench.rec` the run records
// the pad per guest VBlank into bench.txt; with bench.txt and no bench.rec it replays that session, measures
// the last 1,200 VBlanks and stops. g_bench_draws is the previous VBlank's GPU draw count (scene signature).
gt4::bench::Run g_bench;
std::uint64_t g_bench_draws = 0;

void feed_guest_pad(std::uint64_t frame) {
  padUpdate(&g_boot_pad);
  const u64 down = padGetButtons(&g_boot_pad);
  std::uint16_t buttons = 0;
  if (down & HidNpadButton_Minus) buttons |= kBtnSelect;
  if (down & HidNpadButton_StickL) buttons |= kBtnL3;
  if (down & HidNpadButton_StickR) buttons |= kBtnR3;
  if (down & HidNpadButton_Plus) buttons |= kBtnStart;
  if (down & HidNpadButton_Up) buttons |= kBtnUp;
  if (down & HidNpadButton_Right) buttons |= kBtnRight;
  if (down & HidNpadButton_Down) buttons |= kBtnDown;
  if (down & HidNpadButton_Left) buttons |= kBtnLeft;
  if (down & HidNpadButton_ZL) buttons |= kBtnL2;
  if (down & HidNpadButton_ZR) buttons |= kBtnR2;
  if (down & HidNpadButton_L) buttons |= kBtnL1;
  if (down & HidNpadButton_R) buttons |= kBtnR1;
  if (down & HidNpadButton_X) buttons |= kBtnTriangle;
  if (down & HidNpadButton_A) buttons |= kBtnCircle;
  if (down & HidNpadButton_B) buttons |= kBtnCross;
  if (down & HidNpadButton_Y) buttons |= kBtnSquare;

  const HidAnalogStickState left = padGetStickPos(&g_boot_pad, 0);
  const HidAnalogStickState right = padGetStickPos(&g_boot_pad, 1);
  const float lx = static_cast<float>(left.x) / 32767.f;
  const float ly = static_cast<float>(-left.y) / 32767.f;
  const float rx = static_cast<float>(right.x) / 32767.f;
  const float ry = static_cast<float>(-right.y) / 32767.f;
  // NX-2026-12-01-FD: the vertical axes were turned over twice (here, -y, and again by
  // stick_to_ps2's invert), so pushing a stick up reached the game as down (owner: "up/down are
  // flipped on left joystick"). libnx gives +y for up, the PS2 pad 0x00 for up and 0xFF for down:
  // -y alone is that.
  gt4::pad::PadState state;
  state.buttons = buttons;
  state.axes = {stick_to_ps2(rx, false), stick_to_ps2(ry, false), stick_to_ps2(lx, false), stick_to_ps2(ly, false)};
  if (g_bench.mode() != gt4::bench::Mode::off) {
    state = g_bench.vblank(frame, state, (down & HidNpadButton_Plus) != 0, armTicksToNs(armGetSystemTick()),
                           g_bench_draws);
  }
  ps2::set_pad_buttons(state.buttons);
  for (int axis = 0; axis < 4; ++axis) ps2::set_pad_axis(axis, state.axes[static_cast<std::size_t>(axis)]);
}

void switch_host_vblank() {
  if (!appletMainLoop()) {
    write_halt_log("host requested exit");
    ps2::halt("host requested exit");
    return;
  }
  const std::uint64_t frame = ps2::frame_count();
  feed_guest_pad(frame);
  {
    // NX-2026-12-01-FM: call census, only with `census.on`: over a bench replay's measured window, or 1,200
    // VBlanks from the moment both sticks are pressed.
    const u64 held = padGetButtons(&g_boot_pad);
    gt4::census::vblank(frame, g_bench.window_first(), (held & HidNpadButton_StickL) && (held & HidNpadButton_StickR));
    // NX-2026-12-01-FX: depth trace; a new one only after the sticks were released.
    static bool zt_released = true;
    const bool both = (held & HidNpadButton_StickL) && (held & HidNpadButton_StickR);
    if (gt4_zt_on && both && zt_released && gt4_zt_state == 0) gt4_zt_state = 1;
    zt_released = !both;
    gt4::capture::vblank(frame, both);  // NX-2026-12-02-GR: marks by double tap or both sticks
  }
  gt4::pgl_native::vblank(frame);  // NX-2026-12-01-FO: the order channel's counters
  gt4::pgl_shape::vblank(frame);   // NX-2026-12-01-GH: what the shape draws carry
  gt4_strip3d_report(frame);       // NX-2026-12-01-FT
  if (g_bench.finished()) {
    gt4_nx_bench_ended = 1;
    write_halt_log("bench end");
    ps2::halt("bench end");
    return;
  }

  // Prefer progressive race index when the game exposes it (cuts 480i bob).
  static gt4::display::Force480pState force480p{};
  gt4::display::force_race_480p_at_vblank(ps2::g_ram, ps2::kRamSize, force480p);

  // Wall-clock hold, not guest frames: at ~7 FPS the old "90 frames" needed ~13s of
  // holding Plus, so it felt broken. Short taps still reach the guest as Start.
  static u64 plus_down_tick = 0;
  const u64 now_tick = armGetSystemTick();
  if (padGetButtons(&g_boot_pad) & HidNpadButton_Plus) {
    // Ignore hold during the first ~30 guest frames so boot/title can use Start.
    if (frame <= 30) {
      plus_down_tick = 0;
    } else {
      if (plus_down_tick == 0) plus_down_tick = now_tick;
      if (armTicksToNs(now_tick - plus_down_tick) >= 1'000'000'000ull) {
        write_halt_log("plus hold abort");
        ps2::halt("plus hold abort");
        return;
      }
    }
  } else {
    plus_down_tick = 0;
  }

  const bool coregs = gt4::switch_app::coregs_active();
  gt4::perf::FrameExtras extras{};
  extras.coregs = coregs;
  if (coregs) {
    gt4::switch_app::coregs_fill_perf(extras.gif_bytes, extras.gpu_draws, extras.gpu_batches,
                                      extras.cpu_fallback, extras.tex_cache_hits, extras.wb_flushes);
  }
  if (gt4_vu1_aot_snapshot) {
    gt4_vu1_aot_snapshot(&extras.vu1_aot_compiled, &extras.vu1_aot_interpreted, &extras.vu1_identity_rejects);
  }
  g_bench_draws = extras.gpu_draws;
  gt4::perf::on_vblank(frame, ps2::vu1_interpreted_calls(), &extras);

  // NX-2026-11-27-BF: on-screen frame rate (top left, after the build ID), refreshed twice a
  // second: guest frames per second over the last half second.
  {
    static std::uint64_t fps_tick = 0;
    static int capture_shown = 0;
    static std::uint64_t fps_frame = 0;
    const std::uint64_t t = armGetSystemTick();
    if (fps_tick == 0) {
      fps_tick = t;
      fps_frame = frame;
    } else if (armTicksToNs(t - fps_tick) >= 500'000'000ull || gt4::capture::phase() != capture_shown) {
      // NX-2026-12-02-GR: in capture mode the line also says the number of the last mark, and a new mark is
      // confirmed at once ("CAPTURE 12 SAVED" for three seconds).
      const double secs = std::max(static_cast<double>(armTicksToNs(t - fps_tick)) / 1.0e9, 1.0e-3);
      char text[32];
      const double fps = static_cast<double>(frame - fps_frame) / secs;
      capture_shown = gt4::capture::phase();
      if (!gt4::capture::status(text, sizeof text, fps)) std::snprintf(text, sizeof text, "FPS %.1f", fps);
      gt4::platform::nx::deko3d_present_set_status(text);
      fps_tick = t;
      fps_frame = frame;
    }
  }

  // NX-2026-11-27-BC: hard cap at the NTSC field rate (59.94 per second). A guest frame never
  // starts sooner than one period after the previous one started; a late frame is not made up
  // for, so the rate can fall below the cap but never rise above it. Screens that present
  // nothing new ran at 110 to 130 guest frames per second (game and sound at double speed).
  {
    static std::uint64_t next_tick = 0;
    const std::uint64_t period = armNsToTicks(16683333ull);
    std::uint64_t now = armGetSystemTick();
    if (next_tick != 0 && now < next_tick) {
      svcSleepThread(static_cast<s64>(armTicksToNs(next_tick - now)));
      now = armGetSystemTick();
    }
    // NX-2026-11-27-CD: the cap is now on the average, not on every single frame. The deadline
    // advances by one period per frame whatever the frame took, so the frame after a slow one
    // starts at once until the lost time is made up, up to three periods of it (50 ms); beyond
    // that the rest is dropped as before. Run CB, video menus: the game decodes one video picture
    // every second frame (about 55 ms) and the frame between costs about 5 ms, but the old rule
    // made that short frame wait a whole period after the long one: 28 to 30 frames per second
    // where the work done allows about 33. Over any stretch the rate still cannot pass 59.94.
    if (next_tick == 0) next_tick = now;
    next_tick += period;
    const std::uint64_t max_debt = period * 3u;
    if (now > next_tick + max_debt) next_tick = now - max_debt;
  }

  if (coregs) {
    gt4::perf::Scope scope(gt4::perf::kCoreGsFrame);
    if (!gt4::switch_app::coregs_vblank_present(frame)) {
      gt4::platform::nx::soft_present_heartbeat(frame);
    }
    return;
  }

  // Donor CPU GS: field-hold on odd frames (re-present last even field) to stop 480i shake.
  std::uint32_t w = 0, h = 0;
  const bool odd = (frame & 1u) != 0;
  bool fresh = false;
  if (!odd) {
    gt4::perf::Scope scope(gt4::perf::kSoftFrame);
    fresh = ps2::display_frame(g_frame_rgba, w, h) && w > 0 && h > 0;
  }
  if (fresh) {
    g_held_field.swap(g_frame_rgba);
    g_held_w = w;
    g_held_h = h;
  }
  if (!g_held_field.empty()) {
    // Odd frames re-show the held field; skip the copy when nothing new arrived.
    if (fresh || !odd) {
      gt4::platform::nx::deko3d_present_frame(reinterpret_cast<const std::uint8_t *>(g_held_field.data()),
                                              g_held_field.size() * 4u, static_cast<int>(g_held_w),
                                              static_cast<int>(g_held_h), frame);
    }
  } else {
    gt4::platform::nx::soft_present_heartbeat(frame);
  }
}
#endif

} // namespace

// NX-2026-12-02-GO: switch/source/core_elf_nx.cpp. Makes core.elf from the disc image's CORE.GT4.
extern "C" int gt4_make_core_elf(const char *iso_path, const char *elf_path, char *message, std::size_t message_cap);

extern "C" int gt4_switch_runtime_probe(const char *iso_path_utf8, const char *app_dir_utf8, char *message,
                                        std::size_t message_cap) {
  if (!iso_path_utf8 || !*iso_path_utf8) {
    set_msg(message, message_cap, "Missing ISO path.");
    return 2;
  }
  if (!file_readable(iso_path_utf8)) {
    set_msg(message, message_cap, "Cannot open ISO.");
    return 2;
  }
  const std::string app = app_dir_utf8 && *app_dir_utf8 ? app_dir_utf8 : "sdmc:/switch/gt4recomp";
  const std::string elf = app + "/core.elf";
  if (!file_readable(elf.c_str())) {
    // NX-2026-12-02-GO: first start, or the file was removed: it is made from the disc image (a few seconds).
    // On failure `message` says what went wrong.
    if (gt4_make_core_elf(iso_path_utf8, elf.c_str(), message, message_cap) != 0 || !file_readable(elf.c_str())) return 3;
  }
  set_msg(message, message_cap,
          "Runtime linked. CoreGS (deko3d GPU). Hold Plus to abort.");
  return 0;
}

extern "C" int gt4_switch_game_main_frames(const char *iso_path_utf8, const char *app_dir_utf8,
                                           std::uint64_t max_frames) {
  if (!iso_path_utf8 || !*iso_path_utf8) return 2;
  if (!file_readable(iso_path_utf8)) return 2;

  const std::string app = app_dir_utf8 && *app_dir_utf8 ? app_dir_utf8 : "sdmc:/switch/gt4recomp";
  const std::string memcard = app + "/saves/card.ps2";
  const std::string elf = app + "/core.elf";
  if (!file_readable(elf.c_str())) {  // NX-2026-12-02-GO: made from the disc image when it is not there
    char made[160] = "";
    if (gt4_make_core_elf(iso_path_utf8, elf.c_str(), made, sizeof made) != 0 || !file_readable(elf.c_str())) return 3;
  }

#if defined(__SWITCH__)
  g_last_app_dir = app;
  // stderr -> stderr.log next to the NRO (CoreGS / WritebackDk / donor diagnostics).
  {
    // NX-2026-11-29-EN: depth is on unless a `depth_off` file exists (writeback_dk.cpp).
    const std::string app_flag = app + "/depth_off";
    const char *candidates[] = {app_flag.c_str(), "depth_off", "sdmc:/switch/gt4recomp/depth_off"};
    g_log_tag = "_depth_on";
    for (const char *path : candidates) {
      if (file_readable(path)) {
        g_log_tag = "_depth_off";
        break;
      }
    }
  }
  if (std::freopen((app + "/stderr" + g_log_tag + ".log").c_str(), "wb", stderr)) {
    // Unbuffered: a crash must not take the last lines with it (stderr is not on a hot path).
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    // NX-2026-11-27-CQ: on an `autostart` run stderr is buffered (64 KiB) instead. Test for runs
    // CK to CP under Eden, which died at an ordinary stderr write after the boot markers.
    if (gt4_nx_single_window) std::setvbuf(stderr, nullptr, _IOFBF, 1u << 16);
    // NX-2026-11-28-EG: buffered, and written to the card by a thread of its own. Unbuffered,
    // every line was a write to the SD card from the thread that printed it, and each report
    // window (60 guest frames) prints about fifteen lines from the GS and main threads: run EF
    // had one frame of 90 to 140 ms in every window while the 95th percentile was 37 ms. The
    // user saw it as a periodic lag spike. The perf and sys logs were flushed per window too.
    // An empty file `logsync.on` restores the unbuffered log (for a crash: the last lines are
    // then on the card).
    if (std::filesystem::exists(std::filesystem::path(app) / "logsync.on")) {
      gt4_log_async = 0;
      std::fprintf(stderr, "[gt4-switch] logsync.on found: every log line is written to the card at once\n");
    } else {
      static char stderr_buffer[1u << 18];
      std::setvbuf(stderr, stderr_buffer, _IOFBF, sizeof stderr_buffer);
      static Thread log_thread;
      const auto log_main = [](void *) {
        for (;;) {
          svcSleepThread(1'500'000'000ull);
          std::fflush(stderr);
          gt4::perf::flush_logs();
        }
      };
      if (R_SUCCEEDED(threadCreate(&log_thread, log_main, nullptr, nullptr, 0x8000, 0x3B, -2)) &&
          R_SUCCEEDED(threadStart(&log_thread))) {
        std::fprintf(stderr, "[gt4-switch] logs are written by a background thread every 1.5 s\n");
      } else {
        gt4_log_async = 0;
        std::setvbuf(stderr, nullptr, _IONBF, 0);
      }
    }
  }
  gt4::perf::open_log(app.c_str(), g_log_tag.c_str());
  // NX-2026-11-27-CC: measuring switch for the video decoder (private/switch-ipu-runtime/ipu.cpp).
  if (std::filesystem::exists(std::filesystem::path(app) / "ipustub.on")) {
    gt4_ipu_stub = 1;
    std::fprintf(stderr, "[gt4-switch] ipustub.on found: video decoder arithmetic skipped, videos show flat grey\n");
  }
  // NX-2026-11-27-CF: movies are decoded by a native MPEG-2 decoder unless `nativemovie.off` exists.
  if (std::filesystem::exists(std::filesystem::path(app) / "nativemovie.off")) {
    gt4_movie_native = 0;
    std::fprintf(stderr, "[gt4-switch] nativemovie.off found: movies decoded by the game's own code (slow path)\n");
  } else {
    std::fprintf(stderr, "[gt4-switch] native movie decoding on (nativemovie.off turns it off)\n");
  }
  // NX-2026-11-27-CT: movie pictures go to the GPU as a texture of their own unless `moviegpu.off`
  // exists (then the game's uploads of them are emulated as before).
  if (std::filesystem::exists(std::filesystem::path(app) / "moviegpu.off")) {
    gt4_movie_gpu = 0;
    std::fprintf(stderr, "[gt4-switch] moviegpu.off found: movie pictures uploaded through GS memory (slow path)\n");
  } else {
    std::fprintf(stderr, "[gt4-switch] movie pictures straight to a GPU texture (moviegpu.off turns it off)\n");
  }
  // NX-2026-11-27-DA: `bigdrop.off` restores the write-back before a large upload over a render
  // target (native/hw_gs/backend_dk/writeback_dk.cpp, write_covers_most).
  if (std::filesystem::exists(std::filesystem::path(app) / "bigdrop.off")) {
    gt4_big_write_drop = 0;
    std::fprintf(stderr, "[gt4-switch] bigdrop.off found: write-back before large uploads over render targets kept\n");
  }
  // NX-2026-11-27-DB: `gpuspin.off` keeps the blocking wait for the GPU (writeback_dk.cpp,
  // State::submit_and_wait).
  if (std::filesystem::exists(std::filesystem::path(app) / "gpuspin.off")) {
    gt4_gpu_spin = 0;
    std::fprintf(stderr, "[gt4-switch] gpuspin.off found: blocking GPU waits\n");
  }
  // NX-2026-11-28-DS: write-back avoidance switches and the one-frame GS trace.
  if (std::filesystem::exists(std::filesystem::path(app) / "clutrange.off")) {
    gt4_clut_exact_read = 0;
    std::fprintf(stderr, "[gt4-switch] clutrange.off found: a palette load reports two pages as read\n");
  }
  if (std::filesystem::exists(std::filesystem::path(app) / "dirtytrim.off")) {
    gt4_dirty_trim = 0;
    std::fprintf(stderr, "[gt4-switch] dirtytrim.off found: uploads over part of a target write it back first\n");
  }
  // NX-2026-11-28-DY: the GS front end computes only the pixel bounds of a batch, not the whole
  // vertex trace (native/hw_gs/frontend/hw_front_end.cpp, FlushBatch). `vtrace.on` restores it.
  gt4_vertex_trace_full = 0;
  if (std::filesystem::exists(std::filesystem::path(app) / "vtrace.on")) {
    gt4_vertex_trace_full = 1;
    std::fprintf(stderr, "[gt4-switch] vtrace.on found: full vertex trace per batch\n");
  }
  // NX-2026-11-28-DV: `rbearly.off` turns the early read-back of narrow targets off
  // (writeback_dk.cpp, prefetch_narrow).
  if (std::filesystem::exists(std::filesystem::path(app) / "rbearly.off")) {
    gt4_rb_early = 0;
    std::fprintf(stderr, "[gt4-switch] rbearly.off found: no early read-back of narrow targets\n");
  }
  if (std::filesystem::exists(std::filesystem::path(app) / "gstrace.on")) {
    gt4_tr_on = 1;
    std::fprintf(stderr, "[gt4-switch] gstrace.on found: one frame of GS draws will be traced ([tr] lines)\n");
  }
  // NX-2026-11-28-DP: `gpueager.off` restores one GPU submission per wait (writeback_dk.cpp,
  // State::begin_recording).
  if (std::filesystem::exists(std::filesystem::path(app) / "gpueager.off")) {
    gt4_gpu_eager = 0;
    std::fprintf(stderr, "[gt4-switch] gpueager.off found: command lists are submitted only at waits\n");
  }
  // NX-2026-11-27-DG: `pagewrite.off` restores the write-back before a whole-page upload over a
  // render target (writeback_dk.cpp, Surface::newer_pending).
  if (std::filesystem::exists(std::filesystem::path(app) / "pagewrite.off")) {
    gt4_page_write = 0;
    std::fprintf(stderr, "[gt4-switch] pagewrite.off found: page write-through off\n");
  }
  // NX-2026-11-27-DM: off by default now (it breaks the race HUD); `pagewrite.on` turns it on.
  if (std::filesystem::exists(std::filesystem::path(app) / "pagewrite.on") &&
      !std::filesystem::exists(std::filesystem::path(app) / "pagewrite.off")) {
    gt4_page_write = 1;
    std::fprintf(stderr, "[gt4-switch] pagewrite.on found: page write-through on (race HUD known broken)\n");
  }
  // NX-2026-11-28-DO: hand-written VU1 program 0x2058 (tools/vu_recomp/src/vu1_native_2058.hpp).
  if (std::filesystem::exists(std::filesystem::path(app) / "vunative.off")) {
    gt4_vu_native = 0;
    std::fprintf(stderr, "[gt4-switch] vunative.off found: translated VU1 programs only\n");
  }
  // NX-2026-11-28-EA: hand-written VU1 program 0x27a8 alone (tools/vu_recomp/src/vu1_native_27a8.hpp).
  if (std::filesystem::exists(std::filesystem::path(app) / "vunative27a8.off")) {
    gt4_vu_native_27a8 = 0;
    std::fprintf(stderr, "[gt4-switch] vunative27a8.off found: VU1 program 0x27a8 runs translated\n");
  }
  // NX-2026-11-28-EC: hand-written VU1 entries 0x1b88 and 0x1c78 (tools/vu_recomp/src/vu1_native_27a8.hpp).
  if (std::filesystem::exists(std::filesystem::path(app) / "vunativetop.off")) {
    gt4_vu_native_top = 0;
    std::fprintf(stderr, "[gt4-switch] vunativetop.off found: VU1 entries 0x1b88 and 0x1c78 run translated\n");
  }
  // NX-2026-11-29-EI: hand-written clipper of VU1 program 0x27a8 (tools/vu_recomp/src/vu1_native_clip.hpp).
  if (std::filesystem::exists(std::filesystem::path(app) / "vuclip.off")) {
    gt4_vu_native_clip = 0;
    std::fprintf(stderr, "[gt4-switch] vuclip.off found: the clipper of VU1 program 0x27a8 runs translated\n");
  }
  // NX-2026-11-29-ER: hand-written small VU1 vertex loops 0x10a8, 0x0418, 0x0b48, 0x1508, 0x1058,
  // 0x0b08 and 0x03d8 (tools/vu_recomp/src/vu1_native_loops.hpp).
  if (std::filesystem::exists(std::filesystem::path(app) / "vunativeloops.off")) {
    gt4_vu_native_loops = 0;
    std::fprintf(stderr, "[gt4-switch] vunativeloops.off found: the small VU1 vertex loops run translated\n");
  }
  // NX-2026-11-29-ES: VU0 macro operations of the EE code four lanes at once (native/vu0_macro_fast.hpp).
  if (std::filesystem::exists(std::filesystem::path(app) / "vu0fast.off")) {
    gt4_vu0_fast = 0;
    std::fprintf(stderr, "[gt4-switch] vu0fast.off found: VU0 macro operations run lane by lane\n");
  }
  // NX-2026-11-29-EU: generated VU0 micro programs (VCALLMS), and their sampled check.
  if (std::filesystem::exists(std::filesystem::path(app) / "vu0aot.off")) {
    gt4_vu0_aot = 0;
    std::fprintf(stderr, "[gt4-switch] vu0aot.off found: VU0 micro programs run in the interpreter\n");
  }
  if (std::filesystem::exists(std::filesystem::path(app) / "vu0verify.on")) {
    gt4_vu0_verify_every = 64;
    std::fprintf(stderr, "[gt4-switch] vu0verify.on found: every 64th generated VU0 call checked against the interpreter\n");
  }
  // NX-2026-11-29-EX: hand-written VU0 programs in place of the generated ones (vu0_native_programs.hpp).
  if (std::filesystem::exists(std::filesystem::path(app) / "vu0native.off")) {
    gt4_vu0_native = 0;
    std::fprintf(stderr, "[gt4-switch] vu0native.off found: VU0 programs run as generated\n");
  }
  // NX-2026-12-01-FI: repeated payloads of the VU ring sent as replays (runtime gs/queue.cpp).
  if (std::filesystem::exists(std::filesystem::path(app) / "ringdedupe.on")) {
    gt4_ring_dedupe = 1;
    std::fprintf(stderr, "[gt4-switch] ringdedupe.on found: repeated queue payloads always replayed\n");
  } else if (std::filesystem::exists(std::filesystem::path(app) / "ringdedupe.off")) {
    gt4_ring_dedupe = 0;
    std::fprintf(stderr, "[gt4-switch] ringdedupe.off found: every queue payload sent in full\n");
  } else if (std::filesystem::exists(std::filesystem::path(app) / "ringdedupe.ab")) {
    gt4_ring_dedupe = 2;
    std::fprintf(stderr, "[gt4-switch] ringdedupe.ab found: replays on and off in turns of 600 frames\n");
  }
  // NX-2026-12-01-FO: native graphics layer (pgl_native_nx.cpp, docs/switch/PGL-MAP.md).
  if (std::filesystem::exists(std::filesystem::path(app) / "pglnative.off")) {
    gt4_pgl_native = 0;
    std::fprintf(stderr, "[gt4-switch] pglnative.off found: the native graphics layer is off\n");
  }
  if (std::filesystem::exists(std::filesystem::path(app) / "setids.on")) gt4_set_ids = 1;  // NX-2026-12-02-GP: off by default
  if (std::filesystem::exists(std::filesystem::path(app) / "textrace.on")) gt4_tt_first = 2000;  // NX-2026-12-02-GP
  gt4::pgl_native::start();
  // NX-2026-12-01-GH: measurement at the shape draw (pgl_shape_nx.cpp, docs/switch/NATIVE-3D.md, slice G5).
  if (std::filesystem::exists(std::filesystem::path(app) / "shapecensus.off")) gt4_shape_census = 0;
  if (std::filesystem::exists(std::filesystem::path(app) / "shapedry.off")) gt4_shape_dry = 0;  // NX-2026-12-02-GQ
  // NX-2026-12-02-GR: capture mode (capture_nx.cpp, docs/switch/CAPTURE-ROADMAP.md).
  if (std::filesystem::exists(std::filesystem::path(app) / "capture.on")) gt4::capture::enable(app.c_str());
  if (gt4_shape_census && std::filesystem::exists(std::filesystem::path(app) / "shapecap.on"))
    gt4_shape_capture((app + "/shapecap.bin").c_str());  // NX-2026-12-02-GO
  // NX-2026-12-01-FT: native 3D path, slice G1 (strip3d_nx.cpp, docs/switch/NATIVE-3D.md).
  {
    const std::filesystem::path dir(app);
    const bool cpu = std::filesystem::exists(dir / "strip3d.cpu");
    if (std::filesystem::exists(dir / "strip3d.off")) gt4_strip3d = 0;
    if (std::filesystem::exists(dir / "strip3d.loop")) gt4_strip3d_skip = 0;
    if (std::filesystem::exists(dir / "strip3d.noclip")) gt4_strip3d_clip = 0;
    if (std::filesystem::exists(dir / "strip3d.nomix")) gt4_gs_strip_mix = 0;
    if (std::filesystem::exists(dir / "texids.off")) gt4_tex_ids = 0;
    if (std::filesystem::exists(dir / "texlazy.off")) gt4_tex_lazy = 0;
    if (std::filesystem::exists(dir / "pieces.off")) gt4_pieces = 0;
    if (std::filesystem::exists(dir / "teximages.on")) gt4_tex_images = 1;  // NX-2026-12-02-GN: off by default
    std::fprintf(stderr, "[gt4-switch] textures: by content number=%d, uploads kept out of GS memory=%d\n", gt4_tex_ids, gt4_tex_lazy);
    if (std::filesystem::exists(dir / "strip3d.flip")) gt4_strip3d_flip = 1;
    if (std::filesystem::exists(dir / "strip3d.nocull")) gt4_strip3d_nocull = 1;
    if (std::filesystem::exists(dir / "zmerge.off")) gt4_z_merge = 0;
    if (std::filesystem::exists(dir / "ztrace.on")) {
      gt4_zt_on = 1;
      std::fprintf(stderr, "[gt4-switch] ztrace.on found: both sticks pressed traces the depth use of one frame ([zt] lines)\n");
    }
    std::fprintf(stderr, "[gt4-switch] zmerge: %d (24-bit and 32-bit Z on one buffer share a depth buffer)\n", gt4_z_merge);
    gt4_strip3d_install(cpu ? 0 : 1);
    std::fprintf(stderr, "[gt4-switch] strip3d: on=%d skip_loop=%d transform=%s flip=%d nocull=%d\n", gt4_strip3d, gt4_strip3d_skip, cpu ? "cpu" : "gpu",
                 gt4_strip3d_flip, gt4_strip3d_nocull);
  }
  // NX-2026-12-01-FM: call census for the native renderer work (census_nx.cpp); measurement only.
  if (std::filesystem::exists(std::filesystem::path(app) / "census.on")) {
    gt4::census::enable(app.c_str(), kGt4NxBuildId);
    std::fprintf(stderr, "[gt4-switch] census.on found: guest calls are counted for 1,200 VBlanks (bench window, or L3+R3)\n");
  }
  // NX-2026-12-01-FL: repeated payloads sent by reference (runtime gs/queue.cpp, "By reference").
  if (std::filesystem::exists(std::filesystem::path(app) / "ringbyref.off")) {
    gt4_ring_byref = 0;
    std::fprintf(stderr, "[gt4-switch] ringbyref.off found: repeated queue payloads are hashed by the main thread\n");
  }
  // NX-2026-11-29-EY: queue payload copy with `dc zva` (runtime gs/queue.cpp); in turns by default.
  // NX-2026-11-29-EZ: off by default since run EY (heaviest menu screen 49.5 fps with it, 51.4
  // without); `ringzva.on` turns it on, `ringzva.ab` brings back the turns.
  if (std::filesystem::exists(std::filesystem::path(app) / "ringzva.on")) {
    gt4_ring_zva = 1;
    std::fprintf(stderr, "[gt4-switch] ringzva.on found: queue copies always use dc zva\n");
  } else if (std::filesystem::exists(std::filesystem::path(app) / "ringzva.ab")) {
    gt4_ring_zva = 2;
    std::fprintf(stderr, "[gt4-switch] ringzva.ab found: queue copies with and without dc zva in turns of 600 frames\n");
  } else if (std::filesystem::exists(std::filesystem::path(app) / "ringzva.off")) {
    gt4_ring_zva = 0;
    std::fprintf(stderr, "[gt4-switch] ringzva.off found: queue copies are plain memcpy\n");
  }
  {
    // NX-2026-11-29-EZ: the four-lane multiply (gt4::fp4v::mul, NEON widening multiplies) against
    // the scalar R5900 multiply, 1,000,000 random lane pairs with every exponent, before the game
    // starts. On a difference the VU0 macro operations go back to ps2::vu and the VU0 micro
    // programs to the interpreter (both use the scalar arithmetic), and the log says so.
    std::uint64_t x = 0x9E3779B97F4A7C15ull;
    auto next = [&x]() -> std::uint32_t {
      x ^= x << 13;
      x ^= x >> 7;
      x ^= x << 17;
      return static_cast<std::uint32_t>(x >> 16);
    };
    unsigned long long differences = 0;
    std::uint32_t first_a = 0, first_b = 0;
    for (int n = 0; n < 250000; ++n) {
      gt4::fp4v::U a, b;
      for (int lane = 0; lane < 4; ++lane) {
        a[lane] = next();
        b[lane] = next();
      }
      const gt4::fp4v::U m = gt4::fp4v::mul(a, b);
      for (int lane = 0; lane < 4; ++lane) {
        if (m[lane] != ps2::fp::mul(a[lane], b[lane])) {
          if (differences++ == 0) {
            first_a = a[lane];
            first_b = b[lane];
          }
        }
      }
    }
    if (differences) {
      gt4_vu0_fast = 0;
      gt4_vu0_aot = 0;
      std::fprintf(stderr, "[vu0-fast] self-test FAILED: %llu of 1000000 multiplies differ (first %08X * %08X); "
                   "VU0 macro operations and micro programs fall back to the scalar arithmetic\n", differences, first_a, first_b);
    } else {
      std::fprintf(stderr, "[vu0-fast] self-test ok: 1000000 multiplies equal to ps2::fp::mul\n");
    }
  }
  {
    // NX-2026-12-01-FE: a measurement, nothing else. One million reads at random places of the
    // guest RAM array (32 MiB in the program's own data, ps2::g_ram), each address taken from the
    // value read before it so that the reads cannot overlap, and the same over a 32 MiB heap
    // block aligned to 2 MiB. If the heap block is clearly faster, the guest RAM pays for small
    // memory pages (address translation) and belongs in such a block; if both are alike, it does
    // not. Run FC: the guest loads and stores of the translated code were 10.8% of the main thread.
    const std::size_t bytes = std::size_t{32} << 20;
    auto walk = [](const std::uint8_t *base, std::size_t span) -> double {
      std::uint64_t x = 0x2545F4914F6CDD1Dull;
      std::uint32_t sum = 0;
      const std::uint64_t t0 = armGetSystemTick();
      for (int n = 0; n < 1000000; ++n) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        std::uint32_t v;
        std::memcpy(&v, base + ((x >> 11) % (span - 4u)), 4);
        sum += v;
        x += v;  // the next address waits for this read
      }
      const std::uint64_t t1 = armGetSystemTick();
      volatile std::uint32_t keep = sum;
      (void)keep;
      return static_cast<double>(armTicksToNs(t1 - t0)) / 1.0e6;  // ms for a million = ns per read
    };
    // NX-2026-12-01-FF: only with the file `memprobe.on` (run FE: array 225.9 ns, heap block 180.2 ns
    // per random read; the 45 ns are too little, at the menu's miss counts, to pay for reaching the
    // guest RAM through a pointer).
    auto *heap = std::filesystem::exists(std::filesystem::path(app) / "memprobe.on")
                     ? static_cast<std::uint8_t *>(std::aligned_alloc(std::size_t{2} << 20, bytes))
                     : nullptr;
    if (heap) {
      std::memset(heap, 0, bytes);
      walk(ps2::g_ram, bytes);  // first pass over each: every page touched once
      walk(heap, bytes);
      const double array_ns = walk(ps2::g_ram, bytes), heap_ns = walk(heap, bytes);
      const double array2_ns = walk(ps2::g_ram, bytes), heap2_ns = walk(heap, bytes);
      std::fprintf(stderr, "[mem-probe] random reads over 32 MiB, ns per read: guest RAM array %.1f / %.1f, heap block aligned to 2 MiB %.1f / %.1f\n",
                   array_ns, array2_ns, heap_ns, heap2_ns);
      std::free(heap);
    } else {
      std::fprintf(stderr, "[mem-probe] not measured (needs memprobe.on and a free 32 MiB heap block)\n");
    }
  }
  // NX-2026-11-29-EK: identical re-uploads into GS memory are dropped (WritebackDk::upload_unchanged).
  if (std::filesystem::exists(std::filesystem::path(app) / "upsame.off")) {
    gt4_upload_same = 0;
    std::fprintf(stderr, "[gt4-switch] upsame.off found: every upload is written to GS memory\n");
  }
  // NX-2026-11-29-EL: off by default since run EK (it cost more than it saved); `upsame.on` turns it on.
  if (std::filesystem::exists(std::filesystem::path(app) / "upsame.on") &&
      !std::filesystem::exists(std::filesystem::path(app) / "upsame.off")) {
    gt4_upload_same = 1;
    std::fprintf(stderr, "[gt4-switch] upsame.on found: identical re-uploads are dropped\n");
  }
  // NX-2026-11-28-EE: `queuespin.off`: a thread with an empty input queue sleeps at once.
  if (std::filesystem::exists(std::filesystem::path(app) / "queuespin.off")) {
    gt4_queue_spin_us = 0;
    std::fprintf(stderr, "[gt4-switch] queuespin.off found: threads sleep as soon as their queue is empty\n");
  }
  // NX-2026-11-27-DN: frame skip experiment (switch/source/coregs_nx.cpp, g_fs_gs_frame).
  for (int n = 4; n >= 2; --n) {
    if (std::filesystem::exists(std::filesystem::path(app) / ("frameskip" + std::to_string(n)))) {
      gt4_frameskip_n = n;
      break;
    }
  }
  if (std::filesystem::exists(std::filesystem::path(app) / "frameskip.phase0")) gt4_frameskip_phase = 0;
  if (gt4_frameskip_n > 1)
    std::fprintf(stderr, "[gt4-switch] frame skip: 1 guest frame in %d is drawn (phase %d)\n", gt4_frameskip_n, gt4_frameskip_phase);
  gt4::perf::prof_register("main"); // NX-2026-11-27-BZ: sampling profiler, see perf_nx.hpp
  gt4::perf::prof_start();
  std::fprintf(stderr,
               "[gt4-switch] logs: perf%s.log (CSV/60f), session_summary%s.txt (on exit), stderr%s.log, halt%s.log\n",
               g_log_tag.c_str(), g_log_tag.c_str(), g_log_tag.c_str(), g_log_tag.c_str());
#endif

  std::fprintf(stderr, "[gt4-switch] boot elf=%s disc=%s memcard=%s frames=%llu\n", elf.c_str(), iso_path_utf8,
               memcard.c_str(), static_cast<unsigned long long>(max_frames));

  g_boot_slow = std::filesystem::exists(std::filesystem::path(app) / "bootslow"); // NX-2026-11-27-CN
  g_boot_dir = app;                                                              // NX-2026-11-27-CO
  boot_stage("register generated code");
  register_generated_code();
  register_generated_vu();
  boot_stage("registered");

  ps2::g_options = ps2::Options{};
  ps2::g_options.pal = false;
  ps2::g_options.rate_forced = true;
  ps2::g_options.disc_path = iso_path_utf8;
  ps2::g_options.memcard_path = memcard;
  ps2::g_options.max_frames = max_frames;
#if defined(__SWITCH__)
  {
    std::string bench_message;
    g_bench.start(app, ps2::g_options.memcard_path, bench_message);
    std::fprintf(stderr, "[gt4-switch] %s\n", bench_message.c_str());
  }
  boot_stage("padInitializeDefault"); // NX-2026-11-27-CN
  padInitializeDefault(&g_boot_pad);
  boot_stage("pad done");
  // NX-2026-11-27-CM: not on an `autostart` run. Run CL under the Eden emulator: the emulator
  // aborted right after this call, with the window untouched. The exit lock then stays held for
  // the whole run (the matching appletLockExit calls below only take it once more).
  if (!gt4_nx_single_window) {
    boot_stage("appletUnlockExit");
    appletUnlockExit();
  }
  boot_stage("soft_present_begin");
  if (!gt4::platform::nx::soft_present_begin()) {
    std::fprintf(stderr, "[gt4-switch] soft_present_begin failed\n");
    write_halt_log("soft_present_begin failed");
    appletLockExit();
    return 5;
  }
  boot_stage("soft_present_begin done; coregs start");
  const auto settings = gt4::switch_app::load_settings(std::filesystem::path(app));
  boot_stage("settings loaded"); // NX-2026-11-27-CP
  if (!settings.coregs) {
    std::fprintf(stderr, "[gt4-switch] WARNING: coregs.off found; donor CPU GS (debug only, very slow)\n");
  } else if ((gt4::switch_app::coregs_set_threaded(!std::filesystem::exists(std::filesystem::path(app) / "gsthread.off")),
              gt4::switch_app::coregs_set_vu_threaded(!std::filesystem::exists(std::filesystem::path(app) / "vuthread.off")),
              !gt4::switch_app::coregs_start(settings.gpu_draw))) {
    std::fprintf(stderr, "[gt4-switch] ERROR: CoreGS start failed; falling back to donor CPU GS (very slow)\n");
    write_halt_log("CoreGS start failed; see stderr.log");
  }
  boot_stage("coregs block done"); // NX-2026-11-27-CP
  ps2::g_options.on_vblank = switch_host_vblank;
  ps2::set_audio_sink([](const std::int16_t *samples, std::size_t frames) {
    gt4::switch_app::audio_push(samples, frames);
  });
  boot_stage("audio sink set"); // NX-2026-11-27-CP
#endif

  boot_stage("coregs started; load_elf");
  std::uint32_t entry = 0;
  if (!ps2::load_elf(elf.c_str(), entry)) {
    std::fprintf(stderr, "[gt4-switch] load_elf failed for %s\n", elf.c_str());
#if defined(__SWITCH__)
    ps2::g_options.on_vblank = nullptr;
    ps2::set_audio_sink(nullptr);
    gt4::switch_app::coregs_stop();
    gt4::platform::nx::soft_present_end();
    write_halt_log("load_elf failed");
    appletLockExit();
#endif
    return 4;
  }
  std::vector<std::string> args{elf};
  boot_stage("ps2::boot");
  ps2::boot(entry, args);
  boot_stage("ps2::run");
  const int rc = ps2::run();
#if defined(__SWITCH__)
  ps2::g_options.on_vblank = nullptr;
  ps2::set_audio_sink(nullptr);
  gt4::switch_app::audio_report(stderr);
  char why[128];
  std::snprintf(why, sizeof why, "run returned rc=%d frames=%llu halted=%d coregs=%d", rc,
                static_cast<unsigned long long>(ps2::frame_count()), ps2::halted() ? 1 : 0,
                gt4::switch_app::coregs_active() ? 1 : 0);
  write_halt_log(why);
  gt4::perf::prof_final_dump();  // NX-2026-11-29-EW: the last window of the profile
  {
    const std::string bench_line = g_bench.finish(kGt4NxBuildId);
    if (!bench_line.empty()) std::fprintf(stderr, "[gt4-switch] %s\n", bench_line.c_str());
  }
#if defined(GT4_PGO_GENERATE)
  pgo_write(app);  // NX-2026-11-29-FA: the edge counts of the training build
#endif
  gt4::perf::close_log();
  std::fflush(stderr);
  gt4::switch_app::coregs_stop();
  gt4::platform::nx::soft_present_end();
  appletLockExit();
#endif
  return rc;
}

// Keep the thin wrapper despite -ffunction-sections/--gc-sections: runtime_bridge
// only calls _frames, so without used the strong T entry disappears from the ELF.
extern "C" __attribute__((used)) int gt4_switch_game_main(const char *iso_path_utf8,
                                                          const char *app_dir_utf8) {
  return gt4_switch_game_main_frames(iso_path_utf8, app_dir_utf8, 0);
}
