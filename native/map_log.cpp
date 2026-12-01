// Copyright 2026 GT4Recomp contributors. Licensed under the MIT License (see LICENSE).
// P1 step 0: per-screen map of VU1 programs and GS draw kinds (see map_log.hpp for the format and the threads).
#include "map_log.hpp"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gt4::map_log {

bool g_enabled = false;

namespace {

// A window closes after this many guest VBlanks (10 s at 60 Hz) even without a screen mark, so a crash loses little.
constexpr std::uint64_t kWindowVblanks = 600;
// A per-thread run of one GS draw kind is added to the shared table at least every this many primitives.
constexpr std::uint32_t kRunCommitLimit = 4096;

struct ProgramId {
  std::uint64_t key = 0;
  std::uint32_t entry = 0;
  bool operator==(const ProgramId &) const = default;
};

struct ProgramIdHash {
  std::size_t operator()(const ProgramId &id) const {
    return static_cast<std::size_t>(id.key ^ (static_cast<std::uint64_t>(id.entry) * 0x9E3779B97F4A7C15ull));
  }
};

struct DrawCounts {
  std::uint64_t primitives = 0;
  std::uint64_t runs = 0;
};

struct TransferCounts {
  std::uint64_t count = 0;
  std::uint64_t pixels = 0;
};

// Packed GS draw kind. Fields that do not apply are zero (texture fields without TME, blend without ABE, alpha
// test fields without ATE, palette format for a format without a palette), so equal draws share one key.
struct DrawKindLayout {
  static constexpr int path = 0, prim = 2, tme = 5, fst = 6, abe = 7, fge = 8, iip = 9, ctxt = 10, tpsm = 11, cpsm = 17,
                       tfx = 21, tcc = 23, alpha = 24, ate = 32, atst = 33, afail = 36, date = 38, zte = 39, ztst = 40,
                       zmsk = 42, fpsm = 43, zpsm = 49, fbmsk = 53, aa1 = 54;
};

// Transfer key: direction (0 upload, 1 read-back, 2 local copy), source and destination formats, GIF path.
struct TransferKeyLayout {
  static constexpr int dir = 0, spsm = 2, dpsm = 8, path = 14;
};

std::uint64_t field(std::uint64_t value, int shift, int bits) { return (value >> shift) & ((1ull << bits) - 1ull); }

bool palettized(std::uint64_t psm) {
  // PSMT8, PSMT4, PSMT8H, PSMT4HL, PSMT4HH.
  return psm == 0x13 || psm == 0x14 || psm == 0x1B || psm == 0x24 || psm == 0x2C;
}

std::mutex g_file_mutex;  // the file, the labels, the screen index and the window start
std::FILE *g_file = nullptr;
std::vector<std::string> g_labels;
int g_screen = 0;  // 0 = before the first mark
std::atomic<std::uint64_t> g_vblank{0};
std::uint64_t g_window_start = 0;

std::mutex g_program_mutex;
std::unordered_map<ProgramId, std::uint64_t, ProgramIdHash> g_programs;

std::mutex g_draw_mutex;
std::unordered_map<std::uint64_t, DrawCounts> g_draws;
std::unordered_map<std::uint64_t, TransferCounts> g_transfers;

// GT4_MAP_MARKS: (VBlank, screen) of an earlier run's marks, applied again in order (input replay).
std::vector<std::pair<std::uint64_t, int>> g_replay_marks;
std::size_t g_next_replay_mark = 0;

thread_local int t_gif_path = 0;
thread_local std::uint64_t t_run_kind = ~0ull;
thread_local std::uint32_t t_run_pending = 0;

std::string json_string(const std::string &text) {
  std::string out = "\"";
  for (const char raw : text) {
    const auto c = static_cast<unsigned char>(raw);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += raw;
    } else if (c < 0x20) {
      char escaped[8];
      std::snprintf(escaped, sizeof escaped, "\\u%04X", c);
      out += escaped;
    } else {
      out += raw;
    }
  }
  return out + "\"";
}

std::string label_of(int screen) {
  if (screen <= 0) return "(before first mark)";
  if (static_cast<std::size_t>(screen) <= g_labels.size()) return g_labels[static_cast<std::size_t>(screen) - 1];
  return "screen " + std::to_string(screen);
}

void write_line(const std::string &line) {
  if (!g_file) return;
  std::fputs(line.c_str(), g_file);
  std::fputc('\n', g_file);
  std::fflush(g_file);
}

std::string draw_json(std::uint64_t kind, const DrawCounts &counts) {
  using L = DrawKindLayout;
  char text[512];
  std::snprintf(text, sizeof text,
                "{\"path\":%llu,\"prim\":%llu,\"tme\":%llu,\"tpsm\":%llu,\"cpsm\":%llu,\"tfx\":%llu,\"tcc\":%llu,"
                "\"fst\":%llu,\"abe\":%llu,\"alpha\":%llu,\"fge\":%llu,\"iip\":%llu,\"aa1\":%llu,\"ctxt\":%llu,"
                "\"ate\":%llu,\"atst\":%llu,\"afail\":%llu,\"date\":%llu,\"zte\":%llu,\"ztst\":%llu,\"zmsk\":%llu,"
                "\"fpsm\":%llu,\"zpsm\":%llu,\"fbmsk\":%llu,\"prims\":%llu,\"runs\":%llu}",
                static_cast<unsigned long long>(field(kind, L::path, 2)),
                static_cast<unsigned long long>(field(kind, L::prim, 3)),
                static_cast<unsigned long long>(field(kind, L::tme, 1)),
                static_cast<unsigned long long>(field(kind, L::tpsm, 6)),
                static_cast<unsigned long long>(field(kind, L::cpsm, 4)),
                static_cast<unsigned long long>(field(kind, L::tfx, 2)),
                static_cast<unsigned long long>(field(kind, L::tcc, 1)),
                static_cast<unsigned long long>(field(kind, L::fst, 1)),
                static_cast<unsigned long long>(field(kind, L::abe, 1)),
                static_cast<unsigned long long>(field(kind, L::alpha, 8)),
                static_cast<unsigned long long>(field(kind, L::fge, 1)),
                static_cast<unsigned long long>(field(kind, L::iip, 1)),
                static_cast<unsigned long long>(field(kind, L::aa1, 1)),
                static_cast<unsigned long long>(field(kind, L::ctxt, 1)),
                static_cast<unsigned long long>(field(kind, L::ate, 1)),
                static_cast<unsigned long long>(field(kind, L::atst, 3)),
                static_cast<unsigned long long>(field(kind, L::afail, 2)),
                static_cast<unsigned long long>(field(kind, L::date, 1)),
                static_cast<unsigned long long>(field(kind, L::zte, 1)),
                static_cast<unsigned long long>(field(kind, L::ztst, 2)),
                static_cast<unsigned long long>(field(kind, L::zmsk, 1)),
                static_cast<unsigned long long>(field(kind, L::fpsm, 6)),
                static_cast<unsigned long long>(field(kind, L::zpsm, 4)),
                static_cast<unsigned long long>(field(kind, L::fbmsk, 1)),
                static_cast<unsigned long long>(counts.primitives), static_cast<unsigned long long>(counts.runs));
  return text;
}

std::string transfer_json(std::uint64_t key, const TransferCounts &counts) {
  using L = TransferKeyLayout;
  char text[192];
  std::snprintf(text, sizeof text, "{\"dir\":%llu,\"spsm\":%llu,\"dpsm\":%llu,\"path\":%llu,\"count\":%llu,\"pixels\":%llu}",
                static_cast<unsigned long long>(field(key, L::dir, 2)),
                static_cast<unsigned long long>(field(key, L::spsm, 6)),
                static_cast<unsigned long long>(field(key, L::dpsm, 6)),
                static_cast<unsigned long long>(field(key, L::path, 2)),
                static_cast<unsigned long long>(counts.count), static_cast<unsigned long long>(counts.pixels));
  return text;
}

// Writes the open window as one line and starts the next one. Caller holds g_file_mutex.
void write_window_locked() {
  std::unordered_map<ProgramId, std::uint64_t, ProgramIdHash> programs;
  std::unordered_map<std::uint64_t, DrawCounts> draws;
  std::unordered_map<std::uint64_t, TransferCounts> transfers;
  {
    std::lock_guard lock(g_program_mutex);
    programs.swap(g_programs);
  }
  {
    std::lock_guard lock(g_draw_mutex);
    draws.swap(g_draws);
    transfers.swap(g_transfers);
  }
  const std::uint64_t end = g_vblank.load(std::memory_order_relaxed);
  const std::uint64_t start = g_window_start;
  g_window_start = end;
  if (!g_file) return;
  if (end == start && programs.empty() && draws.empty() && transfers.empty()) return;

  std::vector<std::pair<ProgramId, std::uint64_t>> program_list(programs.begin(), programs.end());
  std::sort(program_list.begin(), program_list.end(), [](const auto &a, const auto &b) {
    if (a.second != b.second) return a.second > b.second;
    if (a.first.key != b.first.key) return a.first.key < b.first.key;
    return a.first.entry < b.first.entry;
  });
  std::vector<std::pair<std::uint64_t, DrawCounts>> draw_list(draws.begin(), draws.end());
  std::sort(draw_list.begin(), draw_list.end(), [](const auto &a, const auto &b) {
    if (a.second.primitives != b.second.primitives) return a.second.primitives > b.second.primitives;
    return a.first < b.first;
  });
  std::vector<std::pair<std::uint64_t, TransferCounts>> transfer_list(transfers.begin(), transfers.end());
  std::sort(transfer_list.begin(), transfer_list.end(), [](const auto &a, const auto &b) { return a.first < b.first; });

  std::string line = "{\"type\":\"window\",\"screen\":" + std::to_string(g_screen) + ",\"label\":" +
                     json_string(label_of(g_screen)) + ",\"vblank_start\":" + std::to_string(start) +
                     ",\"vblank_end\":" + std::to_string(end) + ",\"vu1\":[";
  for (std::size_t i = 0; i < program_list.size(); ++i) {
    char item[96];
    std::snprintf(item, sizeof item, "%s{\"key\":\"%016llX\",\"entry\":\"%04X\",\"calls\":%llu}", i ? "," : "",
                  static_cast<unsigned long long>(program_list[i].first.key), program_list[i].first.entry,
                  static_cast<unsigned long long>(program_list[i].second));
    line += item;
  }
  line += "],\"draws\":[";
  for (std::size_t i = 0; i < draw_list.size(); ++i) {
    if (i) line += ',';
    line += draw_json(draw_list[i].first, draw_list[i].second);
  }
  line += "],\"transfers\":[";
  for (std::size_t i = 0; i < transfer_list.size(); ++i) {
    if (i) line += ',';
    line += transfer_json(transfer_list[i].first, transfer_list[i].second);
  }
  line += "]}";
  write_line(line);
}

// Reads the "mark" lines of a map log written by this file (one JSON object per line, fields in the order written).
std::vector<std::pair<std::uint64_t, int>> read_marks(const char *path) {
  std::vector<std::pair<std::uint64_t, int>> marks;
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    std::fprintf(stderr, "[map] cannot read GT4_MAP_MARKS file %s; no marks are replayed\n", path);
    return marks;
  }
  std::string line;
  while (std::getline(input, line)) {
    if (line.find("\"type\":\"mark\"") == std::string::npos) continue;
    const std::size_t vblank = line.find("\"vblank\":"), screen = line.find("\"screen\":");
    if (vblank == std::string::npos || screen == std::string::npos) continue;
    const std::uint64_t at = std::strtoull(line.c_str() + vblank + 9, nullptr, 10);
    const int to = std::atoi(line.c_str() + screen + 9);
    if (at == 0) continue;  // the start mark; this run starts on screen 1 itself
    marks.emplace_back(at, to);
  }
  std::stable_sort(marks.begin(), marks.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  return marks;
}

std::vector<std::string> read_labels(const char *path) {
  std::vector<std::string> labels;
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    std::fprintf(stderr, "[map] cannot read GT4_MAP_SCREENS file %s; labels are \"screen N\"\n", path);
    return labels;
  }
  std::string line;
  while (std::getline(input, line)) {
    if (labels.empty() && line.size() >= 3 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);  // UTF-8 BOM
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
    std::size_t first = line.find_first_not_of(" \t");
    if (first == std::string::npos || line[first] == '#') continue;
    labels.push_back(line.substr(first));
  }
  return labels;
}

} // namespace

bool start_from_environment() {
  const char *output = std::getenv("GT4_MAP_LOG");
  if (!output || !*output) return false;
  std::lock_guard lock(g_file_mutex);
  if (g_file) return true;
  g_file = std::fopen(output, "wb");
  if (!g_file) {
    std::fprintf(stderr, "[map] cannot open GT4_MAP_LOG file %s; the map log stays off\n", output);
    return false;
  }
  if (const char *screens = std::getenv("GT4_MAP_SCREENS"); screens && *screens) g_labels = read_labels(screens);
  if (const char *marks = std::getenv("GT4_MAP_MARKS"); marks && *marks) {
    g_replay_marks = read_marks(marks);
    std::fprintf(stderr, "[map] replaying %zu screen marks from %s\n", g_replay_marks.size(), marks);
  }
  std::string line = "{\"type\":\"start\",\"format\":1,\"window_vblanks\":" + std::to_string(kWindowVblanks) +
                     ",\"labels\":[";
  for (std::size_t i = 0; i < g_labels.size(); ++i) line += (i ? "," : "") + json_string(g_labels[i]);
  line += "]}";
  write_line(line);
  // Recording starts on the first label, so the player presses F5 only when the screen changes.
  g_screen = 1;
  write_line("{\"type\":\"mark\",\"vblank\":0,\"screen\":1,\"label\":" + json_string(label_of(1)) + "}");
  g_enabled = true;
  std::fprintf(stderr, "[map] map log on: %s (%zu screen labels; F5 next screen, F6 previous)\n", output,
               g_labels.size());
  return true;
}

void on_vu1_program(std::uint64_t key, std::uint32_t entry) {
  std::lock_guard lock(g_program_mutex);
  ++g_programs[ProgramId{key, entry}];
}

void set_gif_path(int path) { t_gif_path = path & 3; }

void on_gs_primitive(std::uint32_t prim_type, std::uint64_t attributes, std::uint64_t tex0, std::uint64_t alpha,
                     std::uint64_t test, std::uint64_t frame, std::uint64_t zbuf) {
  using L = DrawKindLayout;
  const std::uint64_t tme = field(attributes, 4, 1), abe = field(attributes, 6, 1);
  std::uint64_t kind = static_cast<std::uint64_t>(t_gif_path) << L::path;
  kind |= static_cast<std::uint64_t>(prim_type & 7u) << L::prim;
  kind |= tme << L::tme;
  kind |= field(attributes, 8, 1) << L::fst;
  kind |= abe << L::abe;
  kind |= field(attributes, 5, 1) << L::fge;
  kind |= field(attributes, 3, 1) << L::iip;
  kind |= field(attributes, 9, 1) << L::ctxt;
  kind |= field(attributes, 7, 1) << L::aa1;
  if (tme) {
    const std::uint64_t psm = field(tex0, 20, 6);
    kind |= psm << L::tpsm;
    if (palettized(psm)) kind |= field(tex0, 51, 4) << L::cpsm;
    kind |= field(tex0, 35, 2) << L::tfx;
    kind |= field(tex0, 34, 1) << L::tcc;
  }
  if (abe) kind |= field(alpha, 0, 8) << L::alpha;
  if (field(test, 0, 1)) {
    kind |= 1ull << L::ate;
    kind |= field(test, 1, 3) << L::atst;
    kind |= field(test, 12, 2) << L::afail;
  }
  kind |= field(test, 14, 1) << L::date;
  kind |= field(test, 16, 1) << L::zte;
  kind |= field(test, 17, 2) << L::ztst;
  kind |= field(zbuf, 32, 1) << L::zmsk;
  kind |= field(zbuf, 24, 4) << L::zpsm;
  kind |= field(frame, 24, 6) << L::fpsm;
  kind |= static_cast<std::uint64_t>((frame >> 32) != 0) << L::fbmsk;

  if (kind == t_run_kind && t_run_pending < kRunCommitLimit) {
    ++t_run_pending;
    return;
  }
  std::lock_guard lock(g_draw_mutex);
  if (t_run_pending) g_draws[t_run_kind].primitives += t_run_pending;
  if (kind != t_run_kind) ++g_draws[kind].runs;
  t_run_kind = kind;
  t_run_pending = 1;
}

void on_gs_transfer(std::uint64_t trxdir, std::uint64_t bitbltbuf, std::uint64_t trxreg) {
  using L = TransferKeyLayout;
  const std::uint64_t dir = trxdir & 3u;
  if (dir == 3) return;  // deactivated
  std::uint64_t key = dir << L::dir;
  if (dir == 1 || dir == 2) key |= field(bitbltbuf, 24, 6) << L::spsm;
  if (dir == 0 || dir == 2) key |= field(bitbltbuf, 56, 6) << L::dpsm;
  key |= static_cast<std::uint64_t>(t_gif_path) << L::path;
  const std::uint64_t pixels = field(trxreg, 0, 12) * field(trxreg, 32, 12);
  std::lock_guard lock(g_draw_mutex);
  TransferCounts &counts = g_transfers[key];
  ++counts.count;
  counts.pixels += pixels;
}

// Closes the open window and moves to `screen`. Caller holds g_file_mutex.
static void set_screen_locked(int screen) {
  if (!g_file) return;
  write_window_locked();
  g_screen = std::max(0, screen);
  const std::uint64_t vblank = g_vblank.load(std::memory_order_relaxed);
  const std::string label = label_of(g_screen);
  write_line("{\"type\":\"mark\",\"vblank\":" + std::to_string(vblank) + ",\"screen\":" + std::to_string(g_screen) +
             ",\"label\":" + json_string(label) + "}");
  std::fprintf(stderr, "[map] screen %d: %s (VBlank %llu)\n", g_screen, label.c_str(),
               static_cast<unsigned long long>(vblank));
}

bool on_vblank() {
  const std::uint64_t vblank = g_vblank.fetch_add(1, std::memory_order_relaxed) + 1;
  std::lock_guard lock(g_file_mutex);
  bool changed = false;
  while (g_next_replay_mark < g_replay_marks.size() && g_replay_marks[g_next_replay_mark].first <= vblank) {
    set_screen_locked(g_replay_marks[g_next_replay_mark].second);
    ++g_next_replay_mark;
    changed = true;
  }
  if (vblank - g_window_start >= kWindowVblanks) write_window_locked();
  return changed;
}

void mark(int step) {
  std::lock_guard lock(g_file_mutex);
  set_screen_locked(g_screen + step);
}

std::string title() {
  std::lock_guard lock(g_file_mutex);
  const std::string total = g_labels.empty() ? std::string("?") : std::to_string(g_labels.size());
  return "GT4 map [" + std::to_string(g_screen) + "/" + total + "] " + label_of(g_screen) +
         " - F5 next screen, F6 back";
}

void finish() {
  std::lock_guard lock(g_file_mutex);
  if (!g_file) return;
  write_window_locked();
  write_line("{\"type\":\"end\",\"vblank\":" + std::to_string(g_vblank.load(std::memory_order_relaxed)) + "}");
  std::fclose(g_file);
  g_file = nullptr;
  std::fputs("[map] map log closed\n", stderr);
}

} // namespace gt4::map_log
