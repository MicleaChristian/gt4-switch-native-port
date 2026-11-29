// TASK-174: strong Switch entry — donor boot + CoreGS BackendDk (deko3d present).
#include "runtime_link.hpp"

#include "coregs_nx.hpp"
#include "gt4_switch.hpp"
#include "perf_nx.hpp"
#include "platform/nx/deko3d_present.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"
#include "race_display.hpp"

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

void feed_guest_pad() {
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
  ps2::set_pad_buttons(buttons);

  const HidAnalogStickState left = padGetStickPos(&g_boot_pad, 0);
  const HidAnalogStickState right = padGetStickPos(&g_boot_pad, 1);
  const float lx = static_cast<float>(left.x) / 32767.f;
  const float ly = static_cast<float>(-left.y) / 32767.f;
  const float rx = static_cast<float>(right.x) / 32767.f;
  const float ry = static_cast<float>(-right.y) / 32767.f;
  ps2::set_pad_axis(0, stick_to_ps2(rx, false));
  ps2::set_pad_axis(1, stick_to_ps2(ry, true));
  ps2::set_pad_axis(2, stick_to_ps2(lx, false));
  ps2::set_pad_axis(3, stick_to_ps2(ly, true));
}

void switch_host_vblank() {
  if (!appletMainLoop()) {
    write_halt_log("host requested exit");
    ps2::halt("host requested exit");
    return;
  }
  const std::uint64_t frame = ps2::frame_count();
  feed_guest_pad();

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
  gt4::perf::on_vblank(frame, ps2::vu1_interpreted_calls(), &extras);

  // NX-2026-11-27-BF: on-screen frame rate (top left, after the build ID), refreshed twice a
  // second: guest frames per second over the last half second.
  {
    static std::uint64_t fps_tick = 0;
    static std::uint64_t fps_frame = 0;
    const std::uint64_t t = armGetSystemTick();
    if (fps_tick == 0) {
      fps_tick = t;
      fps_frame = frame;
    } else if (armTicksToNs(t - fps_tick) >= 500'000'000ull) {
      const double secs = static_cast<double>(armTicksToNs(t - fps_tick)) / 1.0e9;
      char text[32];
      std::snprintf(text, sizeof text, "FPS %.1f", static_cast<double>(frame - fps_frame) / secs);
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
    set_msg(message, message_cap, "Missing core.elf next to the NRO (copy from export/switch).");
    return 3;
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
  if (!file_readable(elf.c_str())) return 3;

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
