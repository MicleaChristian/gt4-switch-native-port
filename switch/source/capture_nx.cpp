// Capture mode of the Switch port: reference data for the native work, recorded while the game is played.
//
// With an empty file `capture.on` next to the program, a double tap on the touch screen (or both sticks pressed
// together) makes a mark. A mark has a number and records the two frames after it:
//   - marks.txt        one line per mark: number, guest frame, scan-out, seconds since start, bytes;
//   - shapelists.bin   every 3D shape draw (guest 0x0049D328): its command block, the graphics-layer state, what
//                      the function appended to the draw list, and once per mark the texture and material tables;
//   - gsframes.bin     everything the GS thread executes: GIF pieces with their bytes, privileged register writes,
//                      presents. Two whole frames, for replay through the GS front end on the PC;
//   - the texture trace of the renderer ([tt] lines in the stderr log, see writeback_dk.cpp).
// The status line shows "CAPTURE 12 .." while a mark is recorded and written and "CAPTURE 12 SAVED" for three
// seconds when its files are on the card. Besides the marks, capture mode writes every model piece once to
// shapecap.bin (pgl_shape_nx.cpp). docs/switch/CAPTURE-ROADMAP.md lists the screens to mark.
//
// NX-2026-12-02-GS: nothing is written to the card by the game's threads. Build GR wrote the records with fwrite
// from the GS thread and the main thread; the first mark (car select, 3.6 MiB of GS data) held the GS thread for
// so long that the draw list was overtaken: `[vif1] unknown command`, every texture garbage, 2 fps until the
// game was closed. The records now go into memory (a copy, a few milliseconds) and a thread of its own writes
// them to the card afterwards. A new mark is refused until the last one is saved.
//
// File formats, little endian.
// shapelists.bin: "SHPLST01", then records. u32 0x4C504853 ("SHPL"), u32 mark, u32 guest frame, u32 command address,
//   u32 command bytes, u32 state bytes, u32 list bytes, u32 list start address, then the three byte runs.
//   u32 0x4C424154 ("TABL"), u32 mark, u32 which (0, 1: texture tables, 40 bytes an entry; 2, 3: material tables, 80
//   bytes an entry), u32 address, u32 bytes, u32 index offset in use (0x00624C7C or 0x00624C80 for 1 and 3), then
//   the bytes.
// gsframes.bin: "GSFRAM01", then records. u32 0x45435047 ("GPCE"), u32 mark, u32 kind (1 GIF piece, 2 privileged
//   write, 3 present), u32 arg, u64 value, u32 bytes, then the bytes.
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <switch.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" {
int gt4_capture_on = 0;                  // 1 with `capture.on`
int gt4_capture_shape_frames = 0;        // main thread: guest frames of shape lists still to record
extern unsigned gt4_tt_first;            // native/hw_gs/backend_dk/writeback_dk.cpp: first scan-out of the texture trace
extern unsigned gt4_tt_scanouts;
void gt4_shape_capture(const char *path);  // pgl_shape_nx.cpp: every piece once
}

namespace {

constexpr std::uint32_t kState = 0x70002000u;
constexpr std::uint32_t kStateBytes = 0xC40u;
constexpr std::size_t kShapeBuffer = 12u << 20;  // two frames of shape draws: 276 a frame at about 4 KiB
constexpr std::size_t kGsBuffer = 40u << 20;     // two frames of GS work: up to about 6 MiB a frame seen

// A buffer one thread fills while a mark is recorded and the writer thread empties afterwards.
struct Buffer {
  std::uint8_t *bytes = nullptr;
  std::size_t capacity = 0;
  std::size_t used = 0;
  std::uint32_t records = 0;
  bool overflow = false;
  void put(const void *data, std::size_t n) {
    if (!bytes || n == 0u) return;
    if (used + n > capacity) {
      overflow = true;
      return;
    }
    std::memcpy(bytes + used, data, n);
    used += n;
  }
};
Buffer g_shape_buffer, g_gs_buffer;  // main thread, GS thread

enum : int { kIdle = 0, kRecording = 1, kWriting = 2 };
std::atomic<int> g_stage{kIdle};
std::atomic<int> g_gs_arm{0};        // main thread sets the mark's number; the GS thread takes it at its next present
std::atomic<int> g_gs_done{0};       // GS thread: its two frames are in the buffer
int g_gs_frames = 0;                 // GS thread: frames still to record
std::uint32_t g_gs_mark = 0;         // GS thread: the mark those frames belong to

std::string g_dir;
std::FILE *g_marks = nullptr, *g_shapes = nullptr, *g_gs = nullptr;  // writer thread only, after enable()
std::atomic<std::uint32_t> g_mark{0}, g_saved{0};
std::atomic<std::uint64_t> g_saved_tick{0};  // when the last mark's files were complete
std::uint64_t g_start_tick = 0, g_mark_tick = 0;
std::uint64_t g_mark_frame = 0;
std::uint32_t g_mark_scanout = 0;
std::uint32_t g_tables_mark = 0;
std::atomic<std::uint64_t> g_total_bytes{0};
std::atomic<std::uint32_t> g_overflows{0};
Thread g_writer;

// The texture and material tables the piece callback (guest 0x0049CEA0) reads, once per mark.
void record_tables(std::uint32_t mark) {
  static const std::uint32_t pointers[4] = {0x0084AF58u, 0x0084AF60u, 0x0084AF5Cu, 0x0084AF64u};
  static const std::uint32_t entry_bytes[4] = {40u, 40u, 80u, 80u};
  static const std::uint32_t entries[4] = {512u, 512u, 128u, 128u};
  static const std::uint32_t offsets[4] = {0u, 0x00624C7Cu, 0u, 0x00624C80u};
  for (std::uint32_t i = 0; i < 4u; ++i) {
    const std::uint32_t address = ps2::ld32(pointers[i]) & 0x0FFFFFFFu;
    std::uint32_t bytes = entries[i] * entry_bytes[i];
    if (address == 0u || address >= ps2::kRamSize) continue;
    if (address + bytes > ps2::kRamSize) bytes = ps2::kRamSize - address;
    const std::uint32_t head[6] = {0x4C424154u, mark, i, address, bytes, offsets[i] ? ps2::ld32(offsets[i]) : 0u};
    g_shape_buffer.put(head, sizeof head);
    g_shape_buffer.put(ps2::g_ram + address, bytes);
  }
}

void make_mark(std::uint64_t frame) {
  const std::uint32_t mark = g_mark.load(std::memory_order_relaxed) + 1u;
  g_mark.store(mark, std::memory_order_relaxed);
  g_mark_tick = armGetSystemTick();
  g_mark_frame = frame;
  g_mark_scanout = gt4_tt_scanouts;
  g_shape_buffer.used = 0;
  g_shape_buffer.records = 0;
  g_shape_buffer.overflow = false;
  g_gs_done.store(0, std::memory_order_relaxed);
  g_stage.store(kRecording, std::memory_order_release);
  std::fprintf(stderr, "[capture] mark %u at guest frame %llu, scan-out %u\n", mark, static_cast<unsigned long long>(frame),
               gt4_tt_scanouts);
  gt4_tt_first = gt4_tt_scanouts + 1u;  // the renderer's texture trace: the next two scan-outs
  gt4_capture_shape_frames = 2;
  g_gs_arm.store(static_cast<int>(mark), std::memory_order_release);
}

// The writer thread: waits for a recorded mark and writes its buffers to the card.
void writer_main(void *) {
  for (;;) {
    svcSleepThread(20'000'000ull);
    if (g_stage.load(std::memory_order_acquire) != kWriting) continue;
    const std::uint32_t mark = g_mark.load(std::memory_order_relaxed);
    std::size_t written = 0;
    if (g_shapes && g_shape_buffer.used) written += std::fwrite(g_shape_buffer.bytes, 1, g_shape_buffer.used, g_shapes);
    if (g_gs && g_gs_buffer.used) written += std::fwrite(g_gs_buffer.bytes, 1, g_gs_buffer.used, g_gs);
    if (g_shapes) std::fflush(g_shapes);
    if (g_gs) std::fflush(g_gs);
    const bool complete = written == g_shape_buffer.used + g_gs_buffer.used;
    const bool overflow = g_shape_buffer.overflow || g_gs_buffer.overflow;
    if (overflow) g_overflows.fetch_add(1, std::memory_order_relaxed);
    if (g_marks) {
      std::fprintf(g_marks, "mark %u frame %llu scanout %u seconds %.1f shape_records %u shape_bytes %llu gs_records %u gs_bytes %llu%s%s\n",
                   mark, static_cast<unsigned long long>(g_mark_frame), g_mark_scanout,
                   static_cast<double>(armTicksToNs(g_mark_tick - g_start_tick)) / 1.0e9, g_shape_buffer.records,
                   static_cast<unsigned long long>(g_shape_buffer.used), g_gs_buffer.records,
                   static_cast<unsigned long long>(g_gs_buffer.used), overflow ? " OVERFLOW" : "", complete ? "" : " WRITE-FAILED");
      std::fflush(g_marks);
    }
    g_total_bytes.fetch_add(written, std::memory_order_relaxed);
    g_saved.store(mark, std::memory_order_relaxed);
    g_saved_tick.store(armGetSystemTick(), std::memory_order_relaxed);
    g_stage.store(kIdle, std::memory_order_release);
  }
}

}  // namespace

extern "C" {

// Main thread, from the shape hook (pgl_shape_nx.cpp), while gt4_capture_shape_frames is above 0.
void gt4_capture_shape(std::uint32_t command, std::uint32_t start, std::uint32_t end) {
  if (g_stage.load(std::memory_order_relaxed) != kRecording) return;
  const std::uint32_t mark = g_mark.load(std::memory_order_relaxed);
  if (g_tables_mark != mark) {
    g_tables_mark = mark;
    record_tables(mark);
  }
  const std::uint8_t *block = ps2::fast<std::uint8_t>(command);
  const std::uint8_t *state = ps2::fast<std::uint8_t>(kState);
  if (!block || !state || end < start || end - start > (1u << 20)) return;
  std::uint16_t pieces;
  std::memcpy(&pieces, block + 0x0Au, 2);
  const std::uint32_t command_bytes = 0x10u + static_cast<std::uint32_t>(pieces) * 8u;
  if (static_cast<std::uint64_t>(command & 0x0FFFFFFFu) + command_bytes > ps2::kRamSize) return;
  const std::uint8_t *list = ps2::fast<std::uint8_t>(start);
  const std::uint32_t list_bytes = list ? end - start : 0u;
  const std::uint32_t head[8] = {0x4C504853u, mark, static_cast<std::uint32_t>(ps2::frame_count()), command, command_bytes,
                                 kStateBytes, list_bytes, start};
  g_shape_buffer.put(head, sizeof head);
  g_shape_buffer.put(block, command_bytes);
  g_shape_buffer.put(state, kStateBytes);
  g_shape_buffer.put(list, list_bytes);
  ++g_shape_buffer.records;
}

// GS thread, from gs_execute (coregs_nx.cpp), for every command. kind: 1 GIF piece, 2 privileged write, 3 present.
// Only copies into memory.
void gt4_capture_gs(std::uint32_t kind, std::uint32_t arg, std::uint64_t value, const std::uint8_t *payload, std::uint32_t bytes) {
  if (g_gs_frames == 0) {
    if (kind != 3u) return;
    const int armed = g_gs_arm.exchange(0, std::memory_order_acq_rel);
    if (armed == 0) return;
    g_gs_buffer.used = 0;
    g_gs_buffer.records = 0;
    g_gs_buffer.overflow = false;
    g_gs_frames = 2;  // from the frame that starts after this present
    g_gs_mark = static_cast<std::uint32_t>(armed);
    return;
  }
  const std::uint32_t head[4] = {0x45435047u, g_gs_mark, kind, arg};
  const std::uint32_t size = payload ? bytes : 0u;
  g_gs_buffer.put(head, sizeof head);
  g_gs_buffer.put(&value, 8);
  g_gs_buffer.put(&size, 4);
  g_gs_buffer.put(payload, size);
  ++g_gs_buffer.records;
  if (kind == 3u && --g_gs_frames == 0) g_gs_done.store(1, std::memory_order_release);
}

}  // extern "C"

namespace gt4::capture {

// Main thread, at start, when `capture.on` exists.
void enable(const char *dir) {
  g_dir = dir;
  g_start_tick = armGetSystemTick();
  hidInitializeTouchScreen();
  g_shape_buffer.bytes = static_cast<std::uint8_t *>(std::malloc(kShapeBuffer));
  g_shape_buffer.capacity = g_shape_buffer.bytes ? kShapeBuffer : 0u;
  g_gs_buffer.bytes = static_cast<std::uint8_t *>(std::malloc(kGsBuffer));
  g_gs_buffer.capacity = g_gs_buffer.bytes ? kGsBuffer : 0u;
  g_marks = std::fopen((g_dir + "/marks.txt").c_str(), "wb");
  g_shapes = std::fopen((g_dir + "/shapelists.bin").c_str(), "wb");
  g_gs = std::fopen((g_dir + "/gsframes.bin").c_str(), "wb");
  if (g_shapes) std::fwrite("SHPLST01", 1, 8, g_shapes);
  if (g_gs) std::fwrite("GSFRAM01", 1, 8, g_gs);
  bool ok = g_marks && g_shapes && g_gs && g_shape_buffer.bytes && g_gs_buffer.bytes;
  if (ok) ok = R_SUCCEEDED(threadCreate(&g_writer, writer_main, nullptr, nullptr, 0x10000, 0x3B, -2)) && R_SUCCEEDED(threadStart(&g_writer));
  if (ok) gt4_shape_capture((g_dir + "/shapecap.bin").c_str());
  gt4_capture_on = ok ? 1 : 0;
  std::fprintf(stderr, "[capture] capture.on found: capture mode %s (double tap the screen, or both sticks, to mark)\n",
               ok ? "on" : "off: files, memory or the writer thread could not be made");
}

// Main thread, once per guest VBlank.
void vblank(std::uint64_t frame, bool both_sticks) {
  if (!gt4_capture_on) return;
  // A double tap: two touches that begin within half a second of each other.
  static bool touching = false, sticks = false;
  static std::uint64_t last_touch = 0;
  HidTouchScreenState touch = {};
  const bool now = hidGetTouchScreenStates(&touch, 1) > 0 && touch.count > 0;
  bool mark = false;
  if (now && !touching) {
    const std::uint64_t tick = armGetSystemTick();
    if (last_touch != 0 && armTicksToNs(tick - last_touch) <= 500'000'000ull) {
      mark = true;
      last_touch = 0;
    } else {
      last_touch = tick;
    }
  }
  touching = now;
  if (both_sticks && !sticks) mark = true;
  sticks = both_sticks;
  if (gt4_capture_shape_frames > 0) --gt4_capture_shape_frames;
  const int stage = g_stage.load(std::memory_order_acquire);
  if (stage == kRecording && gt4_capture_shape_frames == 0) {
    // Both sides have their two frames, or the GS thread has not come to them within five seconds (a screen that
    // presents nothing): the mark goes to the writer with what there is.
    const bool late = armTicksToNs(armGetSystemTick() - g_mark_tick) > 5'000'000'000ull;
    if (g_gs_done.load(std::memory_order_acquire) != 0 || late) {
      if (late) g_gs_arm.store(0, std::memory_order_release);
      g_stage.store(kWriting, std::memory_order_release);
    }
  } else if (stage == kIdle && mark) {
    make_mark(frame);
  }
  if (frame != 0 && frame % 600u == 0u)
    std::fprintf(stderr, "[capture] f=%llu marks=%u saved=%u MiB written=%.1f buffer overflows=%u\n",
                 static_cast<unsigned long long>(frame), g_mark.load(std::memory_order_relaxed), g_saved.load(std::memory_order_relaxed),
                 static_cast<double>(g_total_bytes.load(std::memory_order_relaxed)) / 1048576.0, g_overflows.load(std::memory_order_relaxed));
}

// Main thread: true while a mark is being recorded or written, or was saved less than three seconds ago.
bool showing() {
  if (!gt4_capture_on) return false;
  if (g_stage.load(std::memory_order_relaxed) != kIdle) return true;
  const std::uint64_t saved = g_saved_tick.load(std::memory_order_relaxed);
  return saved != 0 && armTicksToNs(armGetSystemTick() - saved) < 3'000'000'000ull;
}

// Main thread: text for the on-screen line. Returns false when capture mode is off.
bool status(char *text, std::size_t cap, double fps) {
  if (!gt4_capture_on) return false;
  const std::uint32_t mark = g_mark.load(std::memory_order_relaxed);
  if (g_stage.load(std::memory_order_relaxed) != kIdle) std::snprintf(text, cap, "CAPTURE %u ..", mark);
  else if (showing()) std::snprintf(text, cap, "CAPTURE %u SAVED", mark);
  else std::snprintf(text, cap, "FPS %.1f  CAP %u", fps, mark);
  return true;
}

// Main thread: a number that changes whenever the on-screen line should be redrawn at once.
int phase() {
  if (!gt4_capture_on) return 0;
  return g_stage.load(std::memory_order_relaxed) != kIdle ? 1 : showing() ? 2 : 0;
}

}  // namespace gt4::capture
