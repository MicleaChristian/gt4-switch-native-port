// NX-2026-12-01-FM: call census. Measurement only, for the native renderer work (docs/switch/PRIORITIES.md,
// P1 step 4): which guest functions run on a screen, how often, who calls them, and which of them end in
// data sent to the PS2 graphics hardware (DMA channels 0, 1 and 2: VIF0, VIF1, GIF).
//
// Off unless an empty file `census.on` sits next to the program. Then one census of 1,200 guest VBlanks is
// taken: on a bench replay over the measured window, otherwise each time both sticks are pressed together
// (L3 + R3). Each census is written to census_<n>.txt next to the program:
//   # GT4 census 1 build=<id> first_vblank=<v> vblanks=<n>
//   C <target> <calls>                         every guest function called (entry address, hex)
//   E <caller> <target> <calls>                the same per calling function
//   D <channel> <sends> <qwords> <f0> <f1> <f2> <f3>   DMA sends by the four innermost functions, f0 innermost
// tools/emu-debug/census_report.py turns a file into tables with names from gt4-decomp.
//
// The translated code makes every guest call through ps2::call (runtime dispatch.cpp), so that is where
// calls are counted. A table of the function active at each call depth gives the caller and the senders.
// Guest threads share the table: a thread switch in the middle of a call chain can attribute a few calls
// or sends to the wrong caller. All of this runs on the main thread.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
int gt4_census_on = 0;  // read by ps2::call and the DMA transfer: 1 while a census is being taken
void gt4_census_call(std::uint32_t target, std::uint32_t depth);
void gt4_census_return(std::uint32_t depth);
void gt4_census_dma(int channel, std::uint32_t qwords);
}

namespace {

constexpr std::uint32_t kWindow = 1200;
constexpr std::uint32_t kDepths = 256;
constexpr std::uint32_t kCallSlots = 1u << 16;
constexpr std::uint32_t kEdgeSlots = 1u << 18;
constexpr std::uint32_t kSendSlots = 1u << 12;

struct CallSlot {
  std::uint32_t target, calls;
};
struct EdgeSlot {
  std::uint32_t caller, target, calls;
};
struct SendSlot {
  std::uint32_t frames[4];
  std::uint32_t channel, sends;
  std::uint64_t qwords;
};

CallSlot *g_calls = nullptr;
EdgeSlot *g_edges = nullptr;
SendSlot *g_sends = nullptr;
std::uint32_t g_stack[kDepths];
std::uint32_t g_top = 0;  // depth of the innermost active call + 1; 0 = none
std::uint64_t g_dropped = 0;
bool g_enabled = false;
std::string g_dir, g_build;
std::uint64_t g_first = 0;
unsigned g_serial = 0;
bool g_trigger_before = false;

inline std::uint32_t mix(std::uint64_t x) {
  x *= 0x9E3779B97F4A7C15ull;
  return static_cast<std::uint32_t>(x >> 32);
}

void begin(std::uint64_t vblank) {
  if (!g_calls) {
    g_calls = new CallSlot[kCallSlots];
    g_edges = new EdgeSlot[kEdgeSlots];
    g_sends = new SendSlot[kSendSlots];
  }
  std::memset(g_calls, 0, sizeof(CallSlot) * kCallSlots);
  std::memset(g_edges, 0, sizeof(EdgeSlot) * kEdgeSlots);
  std::memset(g_sends, 0, sizeof(SendSlot) * kSendSlots);
  std::memset(g_stack, 0, sizeof g_stack);
  g_top = 0;
  g_dropped = 0;
  g_first = vblank;
  gt4_census_on = 1;
  std::fprintf(stderr, "[census] started at VBlank %llu\n", static_cast<unsigned long long>(vblank));
}

void end(std::uint64_t vblank) {
  gt4_census_on = 0;
  char name[64];
  std::snprintf(name, sizeof name, "/census_%u.txt", ++g_serial);
  const std::string path = g_dir + name;
  std::FILE *f = std::fopen(path.c_str(), "w");
  if (!f) {
    std::fprintf(stderr, "[census] cannot write %s\n", path.c_str());
    return;
  }
  std::fprintf(f, "# GT4 census 1 build=%s first_vblank=%llu vblanks=%llu dropped=%llu\n", g_build.c_str(),
               static_cast<unsigned long long>(g_first), static_cast<unsigned long long>(vblank - g_first),
               static_cast<unsigned long long>(g_dropped));
  unsigned functions = 0, edges = 0, sends = 0;
  for (std::uint32_t i = 0; i < kCallSlots; ++i) {
    if (!g_calls[i].calls) continue;
    std::fprintf(f, "C %08X %u\n", g_calls[i].target, g_calls[i].calls);
    ++functions;
  }
  for (std::uint32_t i = 0; i < kEdgeSlots; ++i) {
    if (!g_edges[i].calls) continue;
    std::fprintf(f, "E %08X %08X %u\n", g_edges[i].caller, g_edges[i].target, g_edges[i].calls);
    ++edges;
  }
  for (std::uint32_t i = 0; i < kSendSlots; ++i) {
    const SendSlot &s = g_sends[i];
    if (!s.sends) continue;
    std::fprintf(f, "D %u %u %llu %08X %08X %08X %08X\n", s.channel, s.sends, static_cast<unsigned long long>(s.qwords),
                 s.frames[0], s.frames[1], s.frames[2], s.frames[3]);
    ++sends;
  }
  std::fclose(f);
  std::fprintf(stderr, "[census] wrote %s: %u functions, %u caller pairs, %u send chains, %llu not counted\n", path.c_str(),
               functions, edges, sends, static_cast<unsigned long long>(g_dropped));
}

}  // namespace

extern "C" void gt4_census_call(std::uint32_t target, std::uint32_t depth) {
  const std::uint32_t caller = depth && depth <= kDepths ? g_stack[depth - 1] : 0u;
  if (depth < kDepths) {
    g_stack[depth] = target;
    g_top = depth + 1;
  }
  for (std::uint32_t i = mix(target), n = 0; n < 64; ++i, ++n) {
    CallSlot &s = g_calls[i & (kCallSlots - 1)];
    if (s.calls && s.target != target) continue;
    s.target = target;
    ++s.calls;
    goto edge;
  }
  ++g_dropped;
edge:
  const std::uint64_t key = (static_cast<std::uint64_t>(caller) << 32) | target;
  for (std::uint32_t i = mix(key ^ 0x5851F42D4C957F2Dull), n = 0; n < 64; ++i, ++n) {
    EdgeSlot &s = g_edges[i & (kEdgeSlots - 1)];
    if (s.calls && (s.caller != caller || s.target != target)) continue;
    s.caller = caller;
    s.target = target;
    ++s.calls;
    return;
  }
  ++g_dropped;
}

extern "C" void gt4_census_return(std::uint32_t depth) {
  if (depth < kDepths) g_top = depth;
}

extern "C" void gt4_census_dma(int channel, std::uint32_t qwords) {
  std::uint32_t frames[4] = {0, 0, 0, 0};
  for (std::uint32_t k = 0; k < 4 && k < g_top; ++k) frames[k] = g_stack[g_top - 1 - k];
  std::uint64_t key = static_cast<std::uint64_t>(channel) + 1;
  for (std::uint32_t frame : frames) key = key * 0xC2B2AE3D27D4EB4Full + frame;
  for (std::uint32_t i = mix(key), n = 0; n < 64; ++i, ++n) {
    SendSlot &s = g_sends[i & (kSendSlots - 1)];
    if (s.sends && (s.channel != static_cast<std::uint32_t>(channel) || std::memcmp(s.frames, frames, sizeof frames) != 0)) continue;
    std::memcpy(s.frames, frames, sizeof frames);
    s.channel = static_cast<std::uint32_t>(channel);
    ++s.sends;
    s.qwords += qwords;
    return;
  }
  ++g_dropped;
}

namespace gt4::census {

void enable(const char *dir, const char *build_id) {
  g_enabled = true;
  g_dir = dir ? dir : "";
  g_build = build_id ? build_id : "?";
  for (char &c : g_build)
    if (c == ' ') c = '_';
}

// Once per guest VBlank. `bench_first` is the first VBlank of a bench replay's measured window, 0 without one;
// `trigger` is the state of the manual trigger (both sticks pressed).
void vblank(std::uint64_t vblank, std::uint64_t bench_first, bool trigger) {
  if (!g_enabled) return;
  if (gt4_census_on) {
    if (vblank - g_first >= kWindow) end(vblank);
  } else if (bench_first ? vblank == bench_first : (trigger && !g_trigger_before)) {
    begin(vblank);
  }
  g_trigger_before = trigger;
}

}  // namespace gt4::census
