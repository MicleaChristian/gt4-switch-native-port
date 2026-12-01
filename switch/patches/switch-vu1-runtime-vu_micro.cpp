// Measurement-only MIT donor derivation; see native/THIRD_PARTY.md.
#include "perf_probe.hpp"
#include "vu_micro.hpp"

#include "gs/gif.hpp"
#include "gs/queue.hpp"
#include "vu_jit_web.hpp"
#include "hw.hpp"
#include "ps2/fpu.hpp"
#include "ps2/system.hpp"
#include "ps2/vu.hpp"
#include "ps2/vu_ops.hpp"
#include "vu_recomp_contract.hpp"
#include "program_identity.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

// NX-2026-11-29-EU: VU0 AOT on the Switch (scripts/vu0_aot_overlay.inc, slice 160, with the changes marked
// NX-2026-11-29-EU below). gt4_vu0_aot: 0 with `vu0aot.off`; gt4_vu0_verify_every: N with
// `vu0verify.on` (every Nth compiled call is checked against the exact interpreter, whose result
// stands). Both are defined in switch/source/coregs_nx.cpp.
extern "C" int gt4_vu0_aot, gt4_vu0_verify_every;

namespace gt4::vugen::vu0 {
extern const ProgramEntry kPrograms[];
extern const std::uint32_t kProgramCount;
}
#include "vu_recomp_contract.hpp"
#include "vu1_native_2058.hpp"  // NX-2026-11-28-DO
#include "vu1_native_27a8.hpp"  // NX-2026-11-28-EA
#include "vu1_native_clip.hpp"  // NX-2026-11-29-EI
#include "vu1_native_loops.hpp"  // NX-2026-11-29-ER
#include "vu0_native_programs.hpp"  // NX-2026-11-29-EX
#include "program_identity.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#if defined(__SWITCH__)
// NX-2026-11-27-DN: frame skip, see switch/source/coregs_nx.cpp (g_fs_gs_frame).
extern "C" {
extern int gt4_frameskip_n;
extern int gt4_vu_native;  // NX-2026-11-28-DO: switch/source/coregs_nx.cpp
extern int gt4_vu_native_27a8;  // NX-2026-11-28-EA: switch/source/coregs_nx.cpp
extern int gt4_vu_native_top;  // NX-2026-11-28-EC: switch/source/coregs_nx.cpp
extern unsigned long long gt4_native_top_calls[2], gt4_native_top_done[2];  // NX-2026-11-28-EC: defined below
extern unsigned long long gt4_native_kick_calls[2], gt4_native_kick_done[2];  // NX-2026-11-29-EP: defined below
extern unsigned gt4_fs_vu_frame;
extern unsigned long long gt4_fs_vu_skipped;
}
#endif

namespace gt4::vugen::generated {
extern const ProgramEntry kPrograms[];
extern const std::uint32_t kProgramCount;
}

#include "ps2/state.hpp"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace ps2::vu {

namespace {

struct Unit {
    Vu0Regs *regs;
    std::uint8_t *code;
    std::uint8_t *data;
    std::uint32_t code_mask;
    std::uint32_t data_qwords;
    std::uint32_t tpc;
    vuops::FlagPipe *pipe = nullptr;
};

Vu0Regs g_vu1;
// XGKICK bytes are captured here during VU1 verification. While a sink is set, the
// real GIF transfer is suppressed and the caller replays the interpreter's chunks.
struct KickChunk {
    std::vector<std::uint8_t> bytes;
    std::uint32_t qwc;
};
std::vector<KickChunk> *g_kick_sink = nullptr;
std::uint32_t g_top = 0, g_itop = 0;
std::uint64_t g_reported = 0;

Unit unit_of(int n) {
    if (n == 0) return Unit{&g_cpu.vu0, g_vu0_code, g_vu0_mem, 4095u, 256u, g_cpu.vu0.tpc};
    return Unit{&g_vu1, g_vu1_code, g_vu1_mem, 16383u, 1024u, g_vu1.tpc};
}

struct UpperOut {
    int target = -1;
    Reg128 value{};
    unsigned dest = 0;
    bool flags = false;
    bool has_clip = false;
    std::uint32_t clip = 0;
};

constexpr int kAcc = 32;

std::uint32_t mac_flags(const Reg128 &v, unsigned dest) {
    std::uint32_t mac = 0;
    for (int i = 0; i < 4; ++i) {
        if (!(dest & (8u >> i))) continue;
        const std::uint32_t bit = 3u - static_cast<std::uint32_t>(i);
        const std::uint32_t x = v.w[i];
        if (!(x & 0x7F800000u)) mac |= 1u << bit;
        if (x & 0x80000000u) mac |= 1u << (bit + 4);
        if ((x & 0x7FFFFFFFu) == 0x7FFFFFFFu) mac |= 1u << (bit + 12);
    }
    return mac;
}

void set_flags(Vu0Regs &r, const Reg128 &v, unsigned dest) {
    const std::uint32_t mac = mac_flags(v, dest);
    r.mac = mac;
    std::uint32_t status = r.status & 0xFF0u;
    if (mac & 0x000Fu) status |= 0x1u;
    if (mac & 0x00F0u) status |= 0x2u;
    if (mac & 0x0F00u) status |= 0x4u;
    if (mac & 0xF000u) status |= 0x8u;
    status |= (status & 0xFu) << 6;
    r.status = (status & ~0x30u) | (r.status & 0x30u);
}

template <typename F>
UpperOut lanes(int target, unsigned dest, bool flags, F f) {
    UpperOut o;
    o.target = target;
    o.dest = dest;
    o.flags = flags;
    for (int i = 0; i < 4; ++i)
        if (dest & (8u >> i)) o.value.w[i] = f(i);
    return o;
}

UpperOut upper(Vu0Regs &r, std::uint32_t w) {
    const unsigned dest = (w >> 21) & 15u, ft = (w >> 16) & 31u, fs = (w >> 11) & 31u, fd = (w >> 6) & 31u, bc = w & 3u;
    const Reg128 s = r.vf[fs], t = r.vf[ft], acc = r.acc;
    const std::uint32_t b = t.w[bc];
    const unsigned funct = w & 63u;
    if (funct < 0x3C) {
        switch (funct) {
        case 0x00: case 0x01: case 0x02: case 0x03: return lanes(fd, dest, true, [&](int i) { return fp::add(s.w[i], b); });
        case 0x04: case 0x05: case 0x06: case 0x07: return lanes(fd, dest, true, [&](int i) { return fp::sub(s.w[i], b); });
        case 0x08: case 0x09: case 0x0A: case 0x0B: return lanes(fd, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], b)); });
        case 0x0C: case 0x0D: case 0x0E: case 0x0F: return lanes(fd, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], b)); });
        case 0x10: case 0x11: case 0x12: case 0x13: return lanes(fd, dest, false, [&](int i) { return fp::max(s.w[i], b); });
        case 0x14: case 0x15: case 0x16: case 0x17: return lanes(fd, dest, false, [&](int i) { return fp::min(s.w[i], b); });
        case 0x18: case 0x19: case 0x1A: case 0x1B: return lanes(fd, dest, true, [&](int i) { return fp::mul(s.w[i], b); });
        case 0x1C: return lanes(fd, dest, true, [&](int i) { return fp::mul(s.w[i], r.q); });
        case 0x1D: return lanes(fd, dest, false, [&](int i) { return fp::max(s.w[i], r.i); });
        case 0x1E: return lanes(fd, dest, true, [&](int i) { return fp::mul(s.w[i], r.i); });
        case 0x1F: return lanes(fd, dest, false, [&](int i) { return fp::min(s.w[i], r.i); });
        case 0x20: return lanes(fd, dest, true, [&](int i) { return fp::add(s.w[i], r.q); });
        case 0x21: return lanes(fd, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], r.q)); });
        case 0x22: return lanes(fd, dest, true, [&](int i) { return fp::add(s.w[i], r.i); });
        case 0x23: return lanes(fd, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], r.i)); });
        case 0x24: return lanes(fd, dest, true, [&](int i) { return fp::sub(s.w[i], r.q); });
        case 0x25: return lanes(fd, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], r.q)); });
        case 0x26: return lanes(fd, dest, true, [&](int i) { return fp::sub(s.w[i], r.i); });
        case 0x27: return lanes(fd, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], r.i)); });
        case 0x28: return lanes(fd, dest, true, [&](int i) { return fp::add(s.w[i], t.w[i]); });
        case 0x29: return lanes(fd, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], t.w[i])); });
        case 0x2A: return lanes(fd, dest, true, [&](int i) { return fp::mul(s.w[i], t.w[i]); });
        case 0x2B: return lanes(fd, dest, false, [&](int i) { return fp::max(s.w[i], t.w[i]); });
        case 0x2C: return lanes(fd, dest, true, [&](int i) { return fp::sub(s.w[i], t.w[i]); });
        case 0x2D: return lanes(fd, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], t.w[i])); });
        case 0x2E: {
            UpperOut o;
            o.target = static_cast<int>(fd);
            o.dest = 0xEu;
            o.flags = true;
            o.value.w[0] = fp::sub(acc.w[0], fp::mul(s.w[1], t.w[2]));
            o.value.w[1] = fp::sub(acc.w[1], fp::mul(s.w[2], t.w[0]));
            o.value.w[2] = fp::sub(acc.w[2], fp::mul(s.w[0], t.w[1]));
            return o;
        }
        case 0x2F: return lanes(fd, dest, false, [&](int i) { return fp::min(s.w[i], t.w[i]); });
        default: return UpperOut{};
        }
    }
    const unsigned index = ((w >> 6) & 31u) * 4u + (funct & 3u);
    switch (index) {
    case 0x00: case 0x01: case 0x02: case 0x03: return lanes(kAcc, dest, true, [&](int i) { return fp::add(s.w[i], b); });
    case 0x04: case 0x05: case 0x06: case 0x07: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(s.w[i], b); });
    case 0x08: case 0x09: case 0x0A: case 0x0B: return lanes(kAcc, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], b)); });
    case 0x0C: case 0x0D: case 0x0E: case 0x0F: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], b)); });
    case 0x10: case 0x11: case 0x12: case 0x13: {
        static const int kFrac[4] = {0, 4, 12, 15};
        return lanes(ft, dest, false, [&](int i) { return fp::from_fixed(s.sw[i], kFrac[index & 3u]); });
    }
    case 0x14: case 0x15: case 0x16: case 0x17: {
        static const int kFrac[4] = {0, 4, 12, 15};
        return lanes(ft, dest, false, [&](int i) { return fp::to_fixed(s.w[i], kFrac[index & 3u]); });
    }
    case 0x18: case 0x19: case 0x1A: case 0x1B: return lanes(kAcc, dest, true, [&](int i) { return fp::mul(s.w[i], b); });
    case 0x1C: return lanes(kAcc, dest, true, [&](int i) { return fp::mul(s.w[i], r.q); });
    case 0x1D: return lanes(ft, dest, false, [&](int i) { return s.w[i] & fp::kAbs; });
    case 0x1E: return lanes(kAcc, dest, true, [&](int i) { return fp::mul(s.w[i], r.i); });
    case 0x1F: {
        UpperOut o;
        o.has_clip = true;
        o.clip = vuops::clip_value(r, s, t.w[3]);
        return o;
    }
    case 0x20: return lanes(kAcc, dest, true, [&](int i) { return fp::add(s.w[i], r.q); });
    case 0x21: return lanes(kAcc, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], r.q)); });
    case 0x22: return lanes(kAcc, dest, true, [&](int i) { return fp::add(s.w[i], r.i); });
    case 0x23: return lanes(kAcc, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], r.i)); });
    case 0x24: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(s.w[i], r.q); });
    case 0x25: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], r.q)); });
    case 0x26: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(s.w[i], r.i); });
    case 0x27: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], r.i)); });
    case 0x28: return lanes(kAcc, dest, true, [&](int i) { return fp::add(s.w[i], t.w[i]); });
    case 0x29: return lanes(kAcc, dest, true, [&](int i) { return fp::add(acc.w[i], fp::mul(s.w[i], t.w[i])); });
    case 0x2A: return lanes(kAcc, dest, true, [&](int i) { return fp::mul(s.w[i], t.w[i]); });
    case 0x2C: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(s.w[i], t.w[i]); });
    case 0x2D: return lanes(kAcc, dest, true, [&](int i) { return fp::sub(acc.w[i], fp::mul(s.w[i], t.w[i])); });
    case 0x2E: {
        UpperOut o;
        o.target = kAcc;
        o.dest = 0xEu;
        o.flags = true;
        o.value.w[0] = fp::mul(s.w[1], t.w[2]);
        o.value.w[1] = fp::mul(s.w[2], t.w[0]);
        o.value.w[2] = fp::mul(s.w[0], t.w[1]);
        return o;
    }
    default: return UpperOut{};
    }
}

enum UpperKind : std::uint8_t { kNop, kAdd, kSub, kMadd, kMsub, kMax, kMin, kMul, kAbs, kFtoi, kItof, kClip, kOpmula, kOpmsub };
enum UpperSource : std::uint8_t { kVec, kBc, kQ, kI };

struct Decoded {
    std::uint32_t lo = 0, hi = 0;
    bool valid = false;
    UpperKind kind = kNop;
    UpperSource source = kVec;
    std::uint8_t target = 0, dest = 0, fs = 0, ft = 0, bc = 0, frac = 0;
    bool flags = false;
};

Decoded g_decoded[2][2048];
bool g_flags_used[2] = {true, true};
bool g_scan[2] = {true, true};

Decoded decode_upper(std::uint32_t lo, std::uint32_t hi) {
    Decoded d;
    d.lo = lo;
    d.hi = hi;
    d.valid = true;
    d.dest = static_cast<std::uint8_t>((hi >> 21) & 15u);
    d.ft = static_cast<std::uint8_t>((hi >> 16) & 31u);
    d.fs = static_cast<std::uint8_t>((hi >> 11) & 31u);
    d.bc = static_cast<std::uint8_t>(hi & 3u);
    const std::uint8_t fd = static_cast<std::uint8_t>((hi >> 6) & 31u);
    const unsigned funct = hi & 63u;
    const auto set = [&](UpperKind k, UpperSource src, int target, bool flags) {
        d.kind = k;
        d.source = src;
        d.target = static_cast<std::uint8_t>(target);
        d.flags = flags;
    };
    if (funct < 0x3C) {
        switch (funct) {
        case 0x00: case 0x01: case 0x02: case 0x03: set(kAdd, kBc, fd, true); break;
        case 0x04: case 0x05: case 0x06: case 0x07: set(kSub, kBc, fd, true); break;
        case 0x08: case 0x09: case 0x0A: case 0x0B: set(kMadd, kBc, fd, true); break;
        case 0x0C: case 0x0D: case 0x0E: case 0x0F: set(kMsub, kBc, fd, true); break;
        case 0x10: case 0x11: case 0x12: case 0x13: set(kMax, kBc, fd, false); break;
        case 0x14: case 0x15: case 0x16: case 0x17: set(kMin, kBc, fd, false); break;
        case 0x18: case 0x19: case 0x1A: case 0x1B: set(kMul, kBc, fd, true); break;
        case 0x1C: set(kMul, kQ, fd, true); break;
        case 0x1D: set(kMax, kI, fd, false); break;
        case 0x1E: set(kMul, kI, fd, true); break;
        case 0x1F: set(kMin, kI, fd, false); break;
        case 0x20: set(kAdd, kQ, fd, true); break;
        case 0x21: set(kMadd, kQ, fd, true); break;
        case 0x22: set(kAdd, kI, fd, true); break;
        case 0x23: set(kMadd, kI, fd, true); break;
        case 0x24: set(kSub, kQ, fd, true); break;
        case 0x25: set(kMsub, kQ, fd, true); break;
        case 0x26: set(kSub, kI, fd, true); break;
        case 0x27: set(kMsub, kI, fd, true); break;
        case 0x28: set(kAdd, kVec, fd, true); break;
        case 0x29: set(kMadd, kVec, fd, true); break;
        case 0x2A: set(kMul, kVec, fd, true); break;
        case 0x2B: set(kMax, kVec, fd, false); break;
        case 0x2C: set(kSub, kVec, fd, true); break;
        case 0x2D: set(kMsub, kVec, fd, true); break;
        case 0x2E: set(kOpmsub, kVec, fd, true); d.dest = 0xE; break;
        case 0x2F: set(kMin, kVec, fd, false); break;
        default: break;
        }
        return d;
    }
    static const std::uint8_t kFrac[4] = {0, 4, 12, 15};
    const unsigned index = ((hi >> 6) & 31u) * 4u + (funct & 3u);
    switch (index) {
    case 0x00: case 0x01: case 0x02: case 0x03: set(kAdd, kBc, kAcc, true); break;
    case 0x04: case 0x05: case 0x06: case 0x07: set(kSub, kBc, kAcc, true); break;
    case 0x08: case 0x09: case 0x0A: case 0x0B: set(kMadd, kBc, kAcc, true); break;
    case 0x0C: case 0x0D: case 0x0E: case 0x0F: set(kMsub, kBc, kAcc, true); break;
    case 0x10: case 0x11: case 0x12: case 0x13: set(kItof, kVec, d.ft, false); d.frac = kFrac[index & 3u]; break;
    case 0x14: case 0x15: case 0x16: case 0x17: set(kFtoi, kVec, d.ft, false); d.frac = kFrac[index & 3u]; break;
    case 0x18: case 0x19: case 0x1A: case 0x1B: set(kMul, kBc, kAcc, true); break;
    case 0x1C: set(kMul, kQ, kAcc, true); break;
    case 0x1D: set(kAbs, kVec, d.ft, false); break;
    case 0x1E: set(kMul, kI, kAcc, true); break;
    case 0x1F: set(kClip, kVec, 0, false); break;
    case 0x20: set(kAdd, kQ, kAcc, true); break;
    case 0x21: set(kMadd, kQ, kAcc, true); break;
    case 0x22: set(kAdd, kI, kAcc, true); break;
    case 0x23: set(kMadd, kI, kAcc, true); break;
    case 0x24: set(kSub, kQ, kAcc, true); break;
    case 0x25: set(kMsub, kQ, kAcc, true); break;
    case 0x26: set(kSub, kI, kAcc, true); break;
    case 0x27: set(kMsub, kI, kAcc, true); break;
    case 0x28: set(kAdd, kVec, kAcc, true); break;
    case 0x29: set(kMadd, kVec, kAcc, true); break;
    case 0x2A: set(kMul, kVec, kAcc, true); break;
    case 0x2C: set(kSub, kVec, kAcc, true); break;
    case 0x2D: set(kMsub, kVec, kAcc, true); break;
    case 0x2E: set(kOpmula, kVec, kAcc, true); d.dest = 0xE; break;
    default: break;
    }
    return d;
}

float fin(std::uint32_t x) {
    const std::uint32_t e = x & 0x7F800000u;
    if (!e) x &= 0x80000000u;
    else if (e == 0x7F800000u) x = (x & 0x80000000u) | 0x7F7FFFFFu;
    float f;
    std::memcpy(&f, &x, 4);
    return f;
}

std::uint32_t fout(float f) {
    std::uint32_t x;
    std::memcpy(&x, &f, 4);
    const std::uint32_t e = x & 0x7F800000u;
    if (!e) return x & 0x80000000u;
    if (e == 0x7F800000u) return (x & 0x80000000u) | 0x7F7FFFFFu;
    return x;
}

float norm(float f) { return fin(fout(f)); }

void fast_upper(Vu0Regs &r, const Decoded &d, UpperOut &o) {
    o.target = -1;
    o.has_clip = false;
    if (d.kind == kNop) return;
    const Reg128 &s = r.vf[d.fs], &t = r.vf[d.ft];
    if (d.kind == kClip) {
        o.has_clip = true;
        o.clip = vuops::clip_value(r, s, t.w[3]);
        return;
    }
    o.target = d.target;
    o.dest = d.dest;
    o.flags = d.flags;
    switch (d.kind) {
    case kAbs:
        for (int i = 0; i < 4; ++i) o.value.w[i] = s.w[i] & fp::kAbs;
        return;
    case kFtoi:
        for (int i = 0; i < 4; ++i) if (d.dest & (8u >> i)) o.value.w[i] = fp::to_fixed(s.w[i], d.frac);
        return;
    case kItof:
        for (int i = 0; i < 4; ++i) if (d.dest & (8u >> i)) o.value.w[i] = fp::from_fixed(s.sw[i], d.frac);
        return;
    case kOpmula:
        o.value.w[0] = fout(norm(fin(s.w[1]) * fin(t.w[2])));
        o.value.w[1] = fout(norm(fin(s.w[2]) * fin(t.w[0])));
        o.value.w[2] = fout(norm(fin(s.w[0]) * fin(t.w[1])));
        return;
    case kOpmsub:
        o.value.w[0] = fout(fin(r.acc.w[0]) - norm(fin(s.w[1]) * fin(t.w[2])));
        o.value.w[1] = fout(fin(r.acc.w[1]) - norm(fin(s.w[2]) * fin(t.w[0])));
        o.value.w[2] = fout(fin(r.acc.w[2]) - norm(fin(s.w[0]) * fin(t.w[1])));
        return;
    default: break;
    }
    std::uint32_t b[4];
    switch (d.source) {
    case kVec: for (int i = 0; i < 4; ++i) b[i] = t.w[i]; break;
    case kBc: for (int i = 0; i < 4; ++i) b[i] = t.w[d.bc]; break;
    case kQ: for (int i = 0; i < 4; ++i) b[i] = r.q; break;
    case kI: for (int i = 0; i < 4; ++i) b[i] = r.i; break;
    }
    switch (d.kind) {
    case kAdd: for (int i = 0; i < 4; ++i) o.value.w[i] = fout(fin(s.w[i]) + fin(b[i])); break;
    case kSub: for (int i = 0; i < 4; ++i) o.value.w[i] = fout(fin(s.w[i]) - fin(b[i])); break;
    case kMul: for (int i = 0; i < 4; ++i) o.value.w[i] = fout(fin(s.w[i]) * fin(b[i])); break;
    case kMadd: for (int i = 0; i < 4; ++i) o.value.w[i] = fout(fin(r.acc.w[i]) + norm(fin(s.w[i]) * fin(b[i]))); break;
    case kMsub: for (int i = 0; i < 4; ++i) o.value.w[i] = fout(fin(r.acc.w[i]) - norm(fin(s.w[i]) * fin(b[i]))); break;
    case kMax: for (int i = 0; i < 4; ++i) o.value.w[i] = fp::max(s.w[i], b[i]); break;
    case kMin: for (int i = 0; i < 4; ++i) o.value.w[i] = fp::min(s.w[i], b[i]); break;
    default: break;
    }
}

void scan_flags(int unit, const std::uint8_t *code, std::uint32_t size) {
    bool used = false;
    for (std::uint32_t pc = 0; pc < size && !used; pc += 8) {
        std::uint32_t lo, hi;
        std::memcpy(&lo, code + pc, 4);
        std::memcpy(&hi, code + pc + 4, 4);
        if (hi & 0x80000000u) continue;
        switch (lo >> 25) {
        case 0x14: case 0x15: case 0x16: case 0x17: case 0x18: case 0x1A: case 0x1B: used = true; break;
        default: break;
        }
    }
    g_flags_used[unit] = used;
    g_scan[unit] = false;
}

void commit(Vu0Regs &r, const UpperOut &o) {
    if (o.target < 0) return;
    if (o.target > 0) {
        Reg128 &dst = o.target == kAcc ? r.acc : r.vf[o.target];
        for (int i = 0; i < 4; ++i)
            if (o.dest & (8u >> i)) dst.w[i] = o.value.w[i];
    }
    if (o.flags) set_flags(r, o.value, o.dest);
}

std::uint8_t *qword(Unit &u, std::uint32_t index) {
    return u.data + (index & (u.data_qwords - 1)) * 16;
}

void store_vi(Vu0Regs &r, unsigned index, std::uint32_t value) {
    if (index) r.vi[index] = static_cast<std::uint16_t>(value);
}

std::uint32_t f2u(float f) {
    std::uint32_t v;
    std::memcpy(&v, &f, 4);
    return v;
}

float u2f(std::uint32_t v) {
    if (!(v & 0x7F800000u)) v &= 0x80000000u;
    if ((v & 0x7F800000u) == 0x7F800000u) v = (v & 0x80000000u) | 0x7F7FFFFFu;
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

void xgkick(Unit &u, std::uint32_t address) {
    std::uint8_t buffer[16 * 1024 + 16];
    std::uint32_t q = address & (u.data_qwords - 1), count = 0;
    bool done = false;
    while (!done && count < u.data_qwords) {
        Reg128 tag;
        std::memcpy(&tag, qword(u, q), 16);
        std::memcpy(buffer + count * 16, &tag, 16);
        ++q;
        ++count;
        const std::uint32_t nloop = static_cast<std::uint32_t>(tag.d[0]) & 0x7FFFu;
        const bool eop = (tag.d[0] >> 15) & 1u;
        const std::uint32_t flg = static_cast<std::uint32_t>(tag.d[0] >> 58) & 3u;
        std::uint32_t nreg = static_cast<std::uint32_t>(tag.d[0] >> 60) & 0xFu;
        if (!nreg) nreg = 16;
        std::uint32_t body = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
        for (std::uint32_t i = 0; i < body && count < u.data_qwords; ++i, ++q, ++count)
            std::memcpy(buffer + count * 16, qword(u, q), 16);
        done = eop;
    }
    if (g_kick_sink) g_kick_sink->push_back(KickChunk{std::vector<std::uint8_t>(buffer, buffer + count * 16u), count});
    else gif::transfer(1, buffer, count);
}

void lower(Unit &u, std::uint32_t w, std::uint32_t pc, std::uint32_t &npc, bool &branch) {
    Vu0Regs &r = *u.regs;
    const unsigned dest = (w >> 21) & 15u, it = (w >> 16) & 15u, is = (w >> 11) & 15u, id = (w >> 6) & 15u;
    const std::uint32_t ft = (w >> 16) & 31u, fs = (w >> 11) & 31u;
    const std::int32_t imm11 = static_cast<std::int32_t>(w << 21) >> 21;
    const auto clip_flags = [&]() { return u.pipe ? u.pipe->clip() : r.clip; };
    const auto status_flags = [&]() { return u.pipe ? u.pipe->status() : r.status; };
    const auto mac_flags_now = [&]() { return u.pipe ? u.pipe->mac() : r.mac; };
    const auto branch_to = [&](std::uint32_t target) {
        npc = target & u.code_mask;
        branch = true;
    };
    if ((w >> 25) == 0x40u) {
        const unsigned funct = w & 63u;
        if (funct < 0x3C) {
            switch (funct) {
            case 0x30: store_vi(r, id, r.vi[is] + r.vi[it]); break;
            case 0x31: store_vi(r, id, r.vi[is] - r.vi[it]); break;
            case 0x32: store_vi(r, it, r.vi[is] + static_cast<std::uint32_t>(static_cast<std::int32_t>(((w >> 6) & 31u) << 27) >> 27)); break;
            case 0x34: store_vi(r, id, r.vi[is] & r.vi[it]); break;
            case 0x35: store_vi(r, id, r.vi[is] | r.vi[it]); break;
            default:
                if (g_reported++ < 32) std::fprintf(stderr, "[vu] lower op 0x%08X at 0x%04X\n", w, pc);
                break;
            }
            return;
        }
        const unsigned index = ((w >> 6) & 31u) * 4u + (funct & 3u);
        const unsigned fsf = (w >> 21) & 3u, ftf = (w >> 23) & 3u;
        switch (index) {
        case 0x30: if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = r.vf[fs].w[i]; break;
        case 0x31: if (ft) { const Reg128 s = r.vf[fs]; for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = s.w[(i + 1) & 3]; } break;
        case 0x34: {
            const std::uint8_t *q = qword(u, r.vi[is]);
            if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(&r.vf[ft].w[i], q + i * 4, 4);
            store_vi(r, is, r.vi[is] + 1u);
            break;
        }
        case 0x35: {
            std::uint8_t *q = qword(u, r.vi[it]);
            for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &r.vf[fs].w[i], 4);
            store_vi(r, it, r.vi[it] + 1u);
            break;
        }
        case 0x36: {
            store_vi(r, is, r.vi[is] - 1u);
            const std::uint8_t *q = qword(u, r.vi[is]);
            if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(&r.vf[ft].w[i], q + i * 4, 4);
            break;
        }
        case 0x37: {
            store_vi(r, it, r.vi[it] - 1u);
            std::uint8_t *q = qword(u, r.vi[it]);
            for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &r.vf[fs].w[i], 4);
            break;
        }
        case 0x38: vu::div(r, r.vf[fs].w[fsf], r.vf[ft].w[ftf]); break;
        case 0x39: vu::sqrt(r, r.vf[ft].w[ftf]); break;
        case 0x3A: vu::rsqrt(r, r.vf[fs].w[fsf], r.vf[ft].w[ftf]); break;
        case 0x3B: break;
        case 0x3C: store_vi(r, it, r.vf[fs].w[fsf]); break;
        case 0x3D: if (ft) { const std::uint32_t v = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(r.vi[is]))); for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = v; } break;
        case 0x3E: {
            const std::uint8_t *q = qword(u, r.vi[is]);
            for (int i = 0; i < 4; ++i)
                if (dest & (8u >> i)) {
                    std::uint16_t v;
                    std::memcpy(&v, q + i * 4, 2);
                    store_vi(r, it, v);
                    break;
                }
            break;
        }
        case 0x3F: {
            std::uint8_t *q = qword(u, r.vi[is]);
            const std::uint32_t v = r.vi[it];
            for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &v, 4);
            break;
        }
        case 0x40:
            r.r = vu::rand_next(r.r);
            if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = r.r | fp::kOne;
            break;
        case 0x41: if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = (r.r & 0x7FFFFFu) | fp::kOne; break;
        case 0x42: r.r = r.vf[fs].w[fsf] & 0x7FFFFFu; break;
        case 0x43: r.r = (r.r ^ r.vf[fs].w[fsf]) & 0x7FFFFFu; break;
        case 0x64: if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) r.vf[ft].w[i] = r.p; break;
        case 0x68: store_vi(r, it, g_top); break;
        case 0x69: store_vi(r, it, g_itop); break;
        case 0x6C: xgkick(u, r.vi[is]); break;
        case 0x70: case 0x71: case 0x72: case 0x73: {
            const float x = u2f(r.vf[fs].w[0]), y = u2f(r.vf[fs].w[1]), z = u2f(r.vf[fs].w[2]);
            const float sum = x * x + y * y + z * z;
            float p = sum;
            if (index == 0x71) p = sum != 0.0f ? 1.0f / sum : 3.4e38f;
            if (index == 0x72) p = std::sqrt(sum);
            if (index == 0x73) p = sum != 0.0f ? 1.0f / std::sqrt(sum) : 3.4e38f;
            r.p = f2u(p);
            break;
        }
        case 0x74: r.p = f2u(std::atan2(u2f(r.vf[fs].w[1]), u2f(r.vf[fs].w[0]))); break;
        case 0x75: r.p = f2u(std::atan2(u2f(r.vf[fs].w[2]), u2f(r.vf[fs].w[0]))); break;
        case 0x76: r.p = f2u(u2f(r.vf[fs].w[0]) + u2f(r.vf[fs].w[1]) + u2f(r.vf[fs].w[2]) + u2f(r.vf[fs].w[3])); break;
        case 0x78: r.p = f2u(std::sqrt(std::fabs(u2f(r.vf[fs].w[fsf])))); break;
        case 0x79: { const float v = std::sqrt(std::fabs(u2f(r.vf[fs].w[fsf]))); r.p = f2u(v != 0.0f ? 1.0f / v : 3.4e38f); break; }
        case 0x7A: { const float v = u2f(r.vf[fs].w[fsf]); r.p = f2u(v != 0.0f ? 1.0f / v : 3.4e38f); break; }
        case 0x7B: break;
        case 0x7C: r.p = f2u(std::sin(u2f(r.vf[fs].w[fsf]))); break;
        case 0x7D: r.p = f2u(std::atan(u2f(r.vf[fs].w[fsf]))); break;
        case 0x7E: r.p = f2u(std::exp(-u2f(r.vf[fs].w[fsf]))); break;
        default:
            if (g_reported++ < 32) std::fprintf(stderr, "[vu] lower special 0x%X (0x%08X) at 0x%04X\n", index, w, pc);
            break;
        }
        return;
    }
    const std::uint32_t target = pc + 8u + static_cast<std::uint32_t>(imm11) * 8u;
    switch (w >> 25) {
    case 0x00: {
        const std::uint8_t *q = qword(u, r.vi[is] + static_cast<std::uint32_t>(imm11));
        if (ft) for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(&r.vf[ft].w[i], q + i * 4, 4);
        break;
    }
    case 0x01: {
        std::uint8_t *q = qword(u, r.vi[it] + static_cast<std::uint32_t>(imm11));
        for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &r.vf[fs].w[i], 4);
        break;
    }
    case 0x04: {
        const std::uint8_t *q = qword(u, r.vi[is] + static_cast<std::uint32_t>(imm11));
        for (int i = 0; i < 4; ++i)
            if (dest & (8u >> i)) {
                std::uint16_t v;
                std::memcpy(&v, q + i * 4, 2);
                store_vi(r, it, v);
                break;
            }
        break;
    }
    case 0x05: {
        std::uint8_t *q = qword(u, r.vi[is] + static_cast<std::uint32_t>(imm11));
        const std::uint32_t v = r.vi[it];
        for (int i = 0; i < 4; ++i) if (dest & (8u >> i)) std::memcpy(q + i * 4, &v, 4);
        break;
    }
    case 0x08: store_vi(r, it, r.vi[is] + (((w >> 10) & 0x7800u) | (w & 0x7FFu))); break;
    case 0x09: store_vi(r, it, r.vi[is] - (((w >> 10) & 0x7800u) | (w & 0x7FFu))); break;
    case 0x10: store_vi(r, 1, (clip_flags() & 0xFFFFFFu) == (w & 0xFFFFFFu) ? 1u : 0u); break;
    case 0x11:
        r.clip = w & 0xFFFFFFu;
        if (u.pipe) u.pipe->set_clip(r.clip, u.pipe->t - 4u);
        break;
    case 0x12: store_vi(r, 1, (clip_flags() & w & 0xFFFFFFu) ? 1u : 0u); break;
    case 0x13: store_vi(r, 1, ((clip_flags() | w) & 0xFFFFFFu) == 0xFFFFFFu ? 1u : 0u); break;
    case 0x14: store_vi(r, it, (status_flags() & 0xFFFu) == ((((w >> 10) & 0x800u) | (w & 0x7FFu))) ? 1u : 0u); break;
    case 0x15:
        r.status = (status_flags() & 0x3Fu) | ((((w >> 10) & 0x800u) | (w & 0x7FFu)) & 0xFC0u);
        if (u.pipe) u.pipe->force_mac(r.mac, r.status);
        break;
    case 0x16: store_vi(r, it, status_flags() & (((w >> 10) & 0x800u) | (w & 0x7FFu))); break;
    case 0x17: store_vi(r, it, ((status_flags() | (((w >> 10) & 0x800u) | (w & 0x7FFu))) & 0xFFFu) == 0xFFFu ? 1u : 0u); break;
    case 0x18: store_vi(r, it, (mac_flags_now() & 0xFFFFu) == r.vi[is] ? 1u : 0u); break;
    case 0x1A: store_vi(r, it, mac_flags_now() & r.vi[is]); break;
    case 0x1B: store_vi(r, it, ((mac_flags_now() | r.vi[is]) & 0xFFFFu) == 0xFFFFu ? 1u : 0u); break;
    case 0x1C: store_vi(r, it, clip_flags() & 0xFFFu); break;
    case 0x20: branch_to(target); break;
    case 0x21: store_vi(r, it, (pc + 16u) / 8u); branch_to(target); break;
    case 0x24: branch_to(static_cast<std::uint32_t>(r.vi[is]) * 8u); break;
    case 0x25: { const std::uint32_t t = static_cast<std::uint32_t>(r.vi[is]) * 8u; store_vi(r, it, (pc + 16u) / 8u); branch_to(t); break; }
    case 0x28: if (r.vi[is] == r.vi[it]) branch_to(target); break;
    case 0x29: if (r.vi[is] != r.vi[it]) branch_to(target); break;
    case 0x2C: if (static_cast<std::int16_t>(r.vi[is]) < 0) branch_to(target); break;
    case 0x2D: if (static_cast<std::int16_t>(r.vi[is]) > 0) branch_to(target); break;
    case 0x2E: if (static_cast<std::int16_t>(r.vi[is]) <= 0) branch_to(target); break;
    case 0x2F: if (static_cast<std::int16_t>(r.vi[is]) >= 0) branch_to(target); break;
    default:
        if (g_reported++ < 32) std::fprintf(stderr, "[vu] lower 0x%08X at 0x%04X\n", w, pc);
        break;
    }
}

}

void reset() {
    if (gs::queue::vu_active() && gs::queue::role() != gs::queue::Role::Vu) {
        gs::queue::vu().post(gs::queue::kVuReset, 0, 0, nullptr, 0);
        return;
    }
    std::memset(&g_vu1, 0, sizeof g_vu1);
    g_vu1.vf[0].w[3] = fp::kOne;
    g_top = g_itop = 0;
}

Vu0Regs &regs(int unit) { return unit ? g_vu1 : g_cpu.vu0; }

std::uint32_t tpc(int unit) { return regs(unit).tpc; }

void set_tops(std::uint32_t top, std::uint32_t itop) {
    g_top = top;
    g_itop = itop;
}

void run_fast(int n, std::uint32_t address);

std::unordered_map<std::uint64_t, ProgramFn> g_programs;
std::uint32_t g_generation[2] = {1, 1};

struct Candidate {
    std::vector<std::uint32_t> runs;
    std::vector<std::uint8_t> code;
    ProgramFn function = nullptr;
    ProgramFn jit = nullptr;
};

struct EntryCache {
    std::uint32_t generation = 0;
    ProgramFn function = nullptr;
    ProgramFn jit = nullptr;
    std::vector<Candidate> candidates;
    std::uint32_t next = 0;
};

bool candidate_matches(const Candidate &c) {
    const std::uint8_t *code = c.code.data();
    for (std::size_t i = 0; i < c.runs.size(); i += 2) {
        if (std::memcmp(g_vu1_code + c.runs[i], code, c.runs[i + 1]) != 0) return false;
        code += c.runs[i + 1];
    }
    return true;
}

Candidate make_candidate(std::vector<std::uint32_t> pcs) {
    std::sort(pcs.begin(), pcs.end());
    Candidate c;
    for (std::uint32_t pc : pcs) {
        if (!c.runs.empty() && c.runs[c.runs.size() - 2] + c.runs.back() == pc) c.runs.back() += 8;
        else {
            c.runs.push_back(pc);
            c.runs.push_back(8);
        }
        c.code.insert(c.code.end(), g_vu1_code + pc, g_vu1_code + pc + 8);
    }
    return c;
}
std::unordered_map<std::uint64_t, ProgramFn> g_jit_programs;
std::vector<std::uint32_t> *g_kick_log = nullptr;
std::int64_t *g_capture = nullptr;

ProgramFn jit_program(std::uint64_t key, std::uint32_t address) {
    const auto it = g_jit_programs.find(key);
    if (it != g_jit_programs.end()) return it->second;
    const ProgramFn fn = jit::compile(g_vu1_code, address & 16383u);
    g_jit_programs[key] = fn;
    return fn;
}
EntryCache g_entries[2048];

void code_changed(int unit) {
    g_scan[unit & 1] = true;
    ++g_generation[unit & 1];
}

void register_programs(const Program *programs, std::uint32_t count) {
    for (std::uint32_t i = 0; i < count; ++i)
        if (programs[i].function) g_programs[programs[i].key] = programs[i].function;
}

void kick(int unit, std::uint32_t address) {
    if (g_kick_log && unit == 1) g_kick_log->push_back(address);
    Unit u = unit_of(unit);
    xgkick(u, address);
}

std::uint32_t top() { return g_top; }
std::uint32_t itop() { return g_itop; }

ProgramFn lookup(std::uint32_t address);

std::atomic<std::uint64_t> g_interpreted_calls{0};

std::uint64_t interpreted_calls() { return g_interpreted_calls.load(std::memory_order_relaxed); }

void check_jit(ProgramFn compiled, ProgramFn jit) {
    static std::uint64_t calls = 0, escapes = 0, mismatches = 0;
    static std::uint8_t before_mem[16384], jit_mem[16384];
    const Vu0Regs before = g_vu1;
    std::memcpy(before_mem, g_vu1_mem, sizeof before_mem);
    std::vector<std::uint32_t> jit_kicks, kicks;
    jit::g_dry = true;
    jit::g_escape = -1;
    jit::g_kicks = &jit_kicks;
    jit(g_vu1, g_vu1_mem);
    jit::g_dry = false;
    const std::int64_t jit_escape = jit::g_escape;
    const Vu0Regs after = g_vu1;
    std::memcpy(jit_mem, g_vu1_mem, sizeof jit_mem);
    g_vu1 = before;
    std::memcpy(g_vu1_mem, before_mem, sizeof before_mem);
    std::int64_t escape = -1;
    g_kick_log = &kicks;
    g_capture = &escape;
    compiled(g_vu1, g_vu1_mem);
    g_capture = nullptr;
    g_kick_log = nullptr;
    ++calls;
    if (escape >= 0) ++escapes;
    if (escape != jit_escape || std::memcmp(&after, &g_vu1, sizeof after) != 0 || std::memcmp(jit_mem, g_vu1_mem, sizeof jit_mem) != 0 || kicks != jit_kicks) {
        if (++mismatches <= 10) {
            int vf = -1;
            for (int i = 0; i < 32 && vf < 0; ++i)
                if (std::memcmp(&after.vf[i], &g_vu1.vf[i], 16) != 0) vf = i;
            std::fprintf(stderr, "[jit] mismatch at tpc 0x%X escape %lld/%lld: vf%d acc %d vi %d q/p/i/r %d flags %d mem %d kicks %zu/%zu\n", before.tpc, static_cast<long long>(jit_escape), static_cast<long long>(escape), vf,
                         std::memcmp(&after.acc, &g_vu1.acc, 16) != 0, std::memcmp(after.vi, g_vu1.vi, sizeof after.vi) != 0,
                         after.q != g_vu1.q || after.p != g_vu1.p || after.i != g_vu1.i || after.r != g_vu1.r,
                         after.mac != g_vu1.mac || after.status != g_vu1.status || after.clip != g_vu1.clip,
                         std::memcmp(jit_mem, g_vu1_mem, sizeof jit_mem) != 0, jit_kicks.size(), kicks.size());
        }
    }
    if (calls % 2000 == 0)
        std::fprintf(stderr, "[jit] checked %llu calls, %llu mismatches, %llu through the interpreter\n", static_cast<unsigned long long>(calls),
                     static_cast<unsigned long long>(mismatches), static_cast<unsigned long long>(escapes));
    if (escape >= 0) interpret(1, static_cast<std::uint32_t>(escape));
}

void run_entry(int unit, std::uint32_t pc);

bool g_chaining = false;
std::int64_t g_chained = -1;

void interpret(int unit, std::uint32_t pc) {
    if (unit == 1 && g_capture) {
        *g_capture = pc;
        return;
    }
    if (unit != 1) {
        run_entry(unit, pc);
        return;
    }
    if (g_chaining) {
        g_chained = pc;
        return;
    }
    g_chaining = true;
    for (;;) {
        run_entry(1, pc);
        if (g_chained < 0) break;
        pc = static_cast<std::uint32_t>(g_chained);
        g_chained = -1;
    }
    g_chaining = false;
}

// VU1 AOT overlay. A generated program replaces the interpreter only when its key,
// entry, image-wide flag bit and identity digest all match the live VU1 image.
bool g_aot_enabled = true;

namespace vu1aot {
struct Counters {
    std::uint64_t compiled = 0;
    std::uint64_t interpreted = 0;
    std::uint64_t budget_resumes = 0;
    std::uint64_t identity_rejects = 0;
    std::uint64_t verified = 0;
    std::uint64_t mismatches = 0;
};
Counters g_counters;
std::uint64_t g_verify_every = 0;
std::uint64_t g_verify_seen = 0;
bool g_verify_parsed = false;
// True while a verification runs. Nested calls (jump-register dispatch re-enters the
// runtime) run without starting another verification, which would restore state under the outer one.
bool g_in_verify = false;
struct Slot {
    std::uint32_t generation = 0;
    const gt4::vugen::ProgramEntry *program = nullptr;
};
Slot g_slots[2048];
}  // namespace vu1aot

#if defined(__SWITCH__)
// NX-2026-11-27-DE: first step of the native geometry work (replace the hot VU1 programs with
// native code, checked on the PC against these translated originals).
//
// 1. Time per generated program, always on: every 20 seconds one "[vu1-prog]" line for each of
//    the twelve programs with the most time (key, entry address, calls, milliseconds, share).
//    Two counter reads per call.
// 2. Capture, only with an empty file `vucap.on` next to the program: for every program, calls
//    number 1, 2, 3, 100, 1000 and 10000 are written to `vu1cap.bin` with everything needed to
//    run the same call again elsewhere and compare: the registers and the VU1 data memory before
//    and after, the microcode image, and the GIF packets the call sent (XGKICK). The packets are
//    collected and then sent on to the GS, so the picture is unchanged. The file stops growing
//    at 48 MiB. Writing happens on the VU thread and stalls it; expect hitches while capturing.
//    NX-2026-11-29-EQ: since then the limit is 192 MiB (vu1cap::kMaxBytes), and every program also
//    gets up to 64 records spread over the run (vu1cap::wanted_spread).
//
// vu1cap.bin, little endian: "VU1CAP01", u32 sizeof(Vu0Regs), u32 data bytes, u32 code bytes;
// then records: u32 0x31434552 ("REC1"), u64 key, u32 entry, u32 call number, u32 packet count,
// registers before, data before, code, registers after, data after, then per packet u32 qwords
// and the qwords.
namespace vu1cap {
constexpr std::size_t kMaxPrograms = 4096;
std::uint32_t g_calls[kMaxPrograms] = {};
std::uint32_t g_window_calls[kMaxPrograms] = {};
std::uint64_t g_window_ticks[kMaxPrograms] = {};
std::uint64_t g_window_start = 0;
int g_capture = -1;  // -1 not looked for yet, 0 off, 1 on
std::FILE *g_file = nullptr;
std::uint64_t g_file_bytes = 0;
std::uint32_t g_records = 0;

inline std::uint64_t ticks() {
    std::uint64_t t;
    __asm__ __volatile__("mrs %0, cntpct_el0" : "=r"(t));
    return t;
}

void put(const void *data, std::size_t bytes) {
    if (!g_file) return;
    std::fwrite(data, 1, bytes, g_file);
    g_file_bytes += bytes;
}

bool wanted(std::uint32_t call) { return call <= 3u || call == 100u || call == 1000u || call == 10000u; }
// NX-2026-11-28-EB: the programs the native work turns to next get many more records, spread
// over the run (every 701st call, at most 80 each): the two strip programs that read VIF TOP
// (entries 0x1c78 and 0x1b88) and the two re-entries into the 0x27a8 loop after its clipper
// (entries 0x2978 and 0x2908). Six records each were too few to check a replacement against;
// of the re-entries only one captured call ran to its end without the clipper.
std::uint32_t g_wide_records[4] = {};
bool wanted_wide(std::uint64_t key, std::uint32_t call) {
    static const std::uint64_t kWide[4] = {0x53c6fd6da077a2c8ull, 0x8173ac7bca9d4be3ull, 0xfe9d9cc37bf0d9f7ull, 0x2e09b6fb7b2f8147ull};
    for (int i = 0; i < 4; ++i) {
        if (key != kWide[i]) continue;
        if (call % 701u != 5u || g_wide_records[i] >= 80u) return false;
        ++g_wide_records[i];
        return true;
    }
    return false;
}
// NX-2026-11-29-EQ: every program gets records spread over the run, not only the four above: one
// whenever at least two seconds have passed since its last spread record, from its fifth call on,
// up to 64 per program. A program that runs all race long (0x10a8, 0x0b48, 0x0b08, 0x2300, 0x0080,
// 0x1058, 0x1cc8 ...) gets its 64 within about two minutes of play, from the places it ran in;
// one console run gives reference calls for all of them. The file limit is 192 MiB (kMaxBytes).
constexpr std::uint64_t kMaxBytes = 192ull << 20;
constexpr std::uint32_t kSpreadRecords = 64u;
constexpr std::uint64_t kSpreadTicks = 2ull * 19200000ull;  // two seconds of the 19.2 MHz counter
std::uint64_t g_spread_tick[kMaxPrograms] = {};
std::uint8_t g_spread_records[kMaxPrograms] = {};
bool wanted_spread(std::size_t index, std::uint32_t call) {
    if (call < 5u || g_spread_records[index] >= kSpreadRecords) return false;
    const std::uint64_t now = ticks();
    if (g_spread_records[index] != 0u && now - g_spread_tick[index] < kSpreadTicks) return false;
    g_spread_tick[index] = now;
    ++g_spread_records[index];
    return true;
}

void report(std::uint64_t now) {
    const double window_ticks = static_cast<double>(now - g_window_start);
    {
        // NX-2026-11-28-DO: totals since start of the hand-written program 0x2058. `shape`,
        // `consts` and `values` count calls handed to the translated program and why.
        const gt4::vunative::Stats2058 &n = gt4::vunative::g_stats_2058;
        std::fprintf(stderr, "[vu1-native] 2058: on=%d calls=%llu native=%llu shape=%llu consts=%llu values=%llu vertices=%llu loop_skipped=%llu\n",
                     gt4_vu_native, n.calls, n.native, n.shape, n.consts, n.values, n.vertices, n.skipped);
        // NX-2026-11-28-EA: `clipper` counts calls handed to the translated program because a
        // triangle crossed a clip plane.
        const gt4::vunative::Stats27a8 &m = gt4::vunative::g_stats_27a8;
        std::fprintf(stderr,
                     "[vu1-native] 27a8: on=%d calls=%llu native=%llu shape=%llu consts=%llu values=%llu clipper=%llu vertices=%llu handed_over=%llu with_clipper=%llu\n",
                     gt4_vu_native && gt4_vu_native_27a8, m.calls, m.native, m.shape, m.consts, m.values, m.clipper, m.vertices, m.skipped,
                     m.with_clipper);  // NX-2026-11-29-EJ: with_clipper: calls taken natively that ran the clipper
        // NX-2026-11-28-EC: these calls are also counted in the two lines above.
        std::fprintf(stderr, "[vu1-native] entries with prologue: on=%d 1b88 calls=%llu native=%llu | 1c78 calls=%llu native=%llu\n",
                     gt4_vu_native && gt4_vu_native_top, gt4_native_top_calls[0], gt4_native_top_done[0], gt4_native_top_calls[1],
                     gt4_native_top_done[1]);
        // NX-2026-11-29-EP: the same loops through the prologue that kicks a packet first (also counted above).
        std::fprintf(stderr, "[vu1-native] entries with packet first: 1b60 calls=%llu native=%llu | 1c50 calls=%llu native=%llu\n",
                     gt4_native_kick_calls[0], gt4_native_kick_done[0], gt4_native_kick_calls[1], gt4_native_kick_done[1]);
        // NX-2026-11-29-ER: the small vertex loops (calls that reached them, taken natively, handed
        // to the translated program because of shape, constants or values, vertices done natively).
        {
            const gt4::vunative::StatsLoop *loops[] = {&gt4::vunative::g_stats_10a8, &gt4::vunative::g_stats_0418, &gt4::vunative::g_stats_0b48,
                                                        &gt4::vunative::g_stats_1508, &gt4::vunative::g_stats_itof};
            const char *names[] = {"10a8", "0418", "0b48", "1508", "itof"};
            for (int i = 0; i < 5; ++i)
                std::fprintf(stderr, "[vu1-native] loop %s: on=%d calls=%llu native=%llu shape=%llu consts=%llu values=%llu vertices=%llu\n", names[i],
                             gt4_vu_native && gt4_vu_native_loops, loops[i]->calls, loops[i]->native, loops[i]->shape, loops[i]->consts,
                             loops[i]->values, loops[i]->vertices);
        }
        // NX-2026-11-29-EI: runs of the hand-written clipper (called from the translated programs
        // 0x27a8, 0x1c78, 0x2908 and 0x2978). inside: the triangle fits in the guard band and the
        // strip draws it; culled: it faces away; clipped: written as its own packet; gone: nothing
        // was left after the planes.
        const gt4::vunative::StatsClip &k = gt4::vunative::g_stats_clip;
        std::fprintf(stderr, "[vu1-native] clipper: on=%d calls=%llu inside=%llu culled=%llu clipped=%llu gone=%llu vertices=%llu\n",
                     gt4_vu_native && gt4_vu_native_clip, k.calls, k.inside, k.culled, k.clipped, k.gone, k.vertices);
    }
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < kMaxPrograms; ++i) total += g_window_ticks[i];
    for (int rank = 0; rank < 12; ++rank) {
        std::size_t best = kMaxPrograms;
        for (std::size_t i = 0; i < kMaxPrograms; ++i)
            if (g_window_ticks[i] != 0 && (best == kMaxPrograms || g_window_ticks[i] > g_window_ticks[best])) best = i;
        if (best == kMaxPrograms) break;
        const gt4::vugen::ProgramEntry &e = gt4::vugen::generated::kPrograms[best];
        std::fprintf(stderr,
                     "[vu1-prog] #%d key=%016llx entry=%04x calls=%u time=%.1f ms (%.1f%% of VU1 time, %.1f%% of the window) "
                     "%.1f us/call\n",
                     rank + 1, static_cast<unsigned long long>(e.key), e.entry, g_window_calls[best],
                     static_cast<double>(g_window_ticks[best]) / 19200.0,
                     total ? 100.0 * static_cast<double>(g_window_ticks[best]) / static_cast<double>(total) : 0.0,
                     window_ticks > 0 ? 100.0 * static_cast<double>(g_window_ticks[best]) / window_ticks : 0.0,
                     g_window_calls[best] ? static_cast<double>(g_window_ticks[best]) / 19.2 / g_window_calls[best] : 0.0);
        g_window_ticks[best] = 0;
    }
    std::memset(g_window_ticks, 0, sizeof g_window_ticks);
    std::memset(g_window_calls, 0, sizeof g_window_calls);
    g_window_start = now;
}
}  // namespace vu1cap
#endif

void aot_parse_environment() {
    if (vu1aot::g_verify_parsed) return;
    vu1aot::g_verify_parsed = true;
    if (const char *value = std::getenv("GT4_VU1_VERIFY")) vu1aot::g_verify_every = std::strtoull(value, nullptr, 10);
}

// Looks up the generated program for a VU1 entry. The result is cached per entry
// and per code generation, so the reachable scan and digest run once per change.
const gt4::vugen::ProgramEntry *aot_find_program(std::uint32_t entry) {
    const std::uint32_t address = entry & 16383u;
    vu1aot::Slot &slot = vu1aot::g_slots[address >> 3];
    if (slot.generation == g_generation[1]) return slot.program;
    slot.generation = g_generation[1];
    slot.program = nullptr;
    if (g_scan[1]) scan_flags(1, g_vu1_code, 16384);
    const bool flags_used = g_flags_used[1];
    const bool status_used = gt4::vurecomp::image_status_used(g_vu1_code, 16384);
    const std::vector<std::uint32_t> pcs = reachable(g_vu1_code, 16383u, address);
    const std::uint64_t key = program_key(g_vu1_code, pcs, address);
    for (std::size_t i = 0; i < gt4::vugen::generated::kProgramCount; ++i) {
        const gt4::vugen::ProgramEntry &candidate = gt4::vugen::generated::kPrograms[i];
        if (candidate.key != key || candidate.entry != address) continue;
        if (candidate.image_flags_used != flags_used || candidate.image_status_used != status_used ||
            gt4::vurecomp::program_identity_digest(g_vu1_code, pcs, address, flags_used, status_used) != candidate.identity_sha256) {
            ++vu1aot::g_counters.identity_rejects;
            continue;
        }
        slot.program = &candidate;
        break;
    }
    return slot.program;
}

void aot_run_interpreter_from(std::uint32_t pc) {
    gt4::perf::Scope scope(gt4::perf::vu_interpreter_category(1));
    run_fast(1, pc);
}

// Runs the emitted function. BudgetExhausted leaves state committed at resume_pc,
// and the interpreter continues from there (runtime contract, vu1_aot.hpp).
// NX-2026-11-28-EC: calls of the entries 0x1b88 and 0x1c78 and how many ran natively.
extern "C" {
unsigned long long gt4_native_top_calls[2] = {0, 0}, gt4_native_top_done[2] = {0, 0};
unsigned long long gt4_native_kick_calls[2] = {0, 0}, gt4_native_kick_done[2] = {0, 0};  // NX-2026-11-29-EP: 1b60, 1c50
}

#if defined(__SWITCH__)
// NX-2026-12-01-FT, native 3D path (switch/source/strip3d_nx.cpp, native/hw_gs/frontend/hw_strip3d.hpp): the strip
// program's input goes to the GS thread as a record, and a marker takes the place of its packet: a GIF packet
// with the packet's own PRE and PRIM fields and one A+D write to the NOP register that carries the record's
// number. Not while a checker or the capture collects kicks.
extern "C" std::uint32_t gt4_strip3d_put(const std::uint8_t *vu_memory, std::uint32_t base, const std::uint32_t first[4],
                                          std::uint32_t vertices, std::uint32_t strips, const std::uint32_t registers[7][4],
                                          const std::uint8_t *tag, const std::uint8_t *output, std::uint32_t kind);
// NX-2026-12-01-FZ, slice G2: the record is made before the program's vertex loop (strip3d_take), which then does
// not run; the marker is kicked where the packet would have been (strip3d_kick). Every 16th call the token asks
// for the loop all the same and its output is compared with the record's arithmetic (gt4_strip3d_check).
extern "C" void gt4_strip3d_check(std::uint32_t number, const std::uint8_t *output);
extern "C" int gt4_strip3d_skip;  // 0 with `strip3d.loop`: the vertex loop always runs (slice G1)
std::uint32_t strip3d_take(const std::uint8_t *vu_memory, std::uint32_t base, const std::uint32_t first[4], std::uint32_t vertices,
                           std::uint32_t strips, const std::uint32_t registers[7][4], const std::uint8_t *tag, std::uint32_t kind) {
    if (g_kick_sink) return 0u;
    const std::uint32_t number = gt4_strip3d_put(vu_memory, base, first, vertices, strips, registers, tag, nullptr, kind) & 0x7FFFFFFFu;
    if (number == 0u) return 0u;
    if (kind != 0u) return number;  // NX-2026-12-01-GB: the program with clipping is never run for a check
    return (!gt4_strip3d_skip || (number & 15u) == 0u) ? number | 0x80000000u : number;
}
void strip3d_kick(std::uint32_t token, const std::uint8_t *tag, const std::uint8_t *output) {
    const std::uint32_t number = token & 0x7FFFFFFFu;
    if (output && (number & 15u) == 0u) gt4_strip3d_check(number, output);
    std::uint64_t tag_low;
    std::memcpy(&tag_low, tag, 8);
    std::uint64_t packet[4];
    packet[0] = 1ull | (1ull << 15) | (tag_low & (0xFFFull << 46)) | (1ull << 60);  // 1 loop, end of packet, PRE and PRIM, 1 register
    packet[1] = 0xEull;                                                             // A+D
    packet[2] = (0x4E585333ull << 32) | number;                                     // gt4::strip3d::kSignature
    packet[3] = 0x7Full;                                                            // NOP
    gif::transfer(1, reinterpret_cast<const std::uint8_t *>(packet), 2);
}
bool strip3d_sink(const std::uint8_t *vu_memory, std::uint32_t base, const std::uint32_t first[4], std::uint32_t vertices,
                  std::uint32_t strips, const std::uint32_t registers[7][4], const std::uint8_t *tag, const std::uint8_t *output) {
    if (g_kick_sink) return false;
    const std::uint32_t number = gt4_strip3d_put(vu_memory, base, first, vertices, strips, registers, tag, output, 0u);
    if (number == 0u) return false;
    std::uint64_t tag_low;
    std::memcpy(&tag_low, tag, 8);
    std::uint64_t packet[4];
    packet[0] = 1ull | (1ull << 15) | (tag_low & (0xFFFull << 46)) | (1ull << 60);  // 1 loop, end of packet, PRE and PRIM, 1 register
    packet[1] = 0xEull;                                                             // A+D
    packet[2] = (0x4E585333ull << 32) | number;                                     // gt4::strip3d::kSignature
    packet[3] = 0x7Full;                                                            // NOP
    gif::transfer(1, reinterpret_cast<const std::uint8_t *>(packet), 2);
    return true;
}
#endif

void aot_run_compiled(const gt4::vugen::ProgramEntry &program) {
#if defined(__SWITCH__)
    if (!gt4::vunative::g_strip_take) {  // NX-2026-12-01-FZ (was g_strip_sink = strip3d_sink, slice G1)
        gt4::vunative::g_strip_kick = strip3d_kick;
        gt4::vunative::g_strip_take = strip3d_take;
    }
    // NX-2026-11-28-DO: hand-written program in place of the translated one
    // (tools/vu_recomp/src/vu1_native_2058.hpp). It returns false, with nothing changed that the
    // translated program does not rewrite, for a call it does not take. Off with `vunative.off`.
    if (gt4_vu_native && program.entry == gt4::vunative::kEntry2058 && program.key == gt4::vunative::kKey2058 &&
        gt4::vunative::run_2058(g_vu1, g_vu1_mem))
        return;
    // NX-2026-11-28-EA: the strip program with clipping (tools/vu_recomp/src/vu1_native_27a8.hpp).
    // Native only for calls in which no triangle needs the clipper; `vunative27a8.off` turns
    // this one off alone.
    if (gt4_vu_native && gt4_vu_native_27a8 && program.entry == gt4::vunative::kEntry27a8 &&
        program.key == gt4::vunative::kKey27a8 && gt4::vunative::run_27a8(g_vu1, g_vu1_mem))
        return;
    // NX-2026-11-28-EC: the same two loops entered through their four-instruction prologue
    // (VI2 = VIF TOP, first vertex, VI14 = 0), which is how the game calls them most of the time.
    // `vunativetop.off` turns these two entries off.
    if (gt4_vu_native && gt4_vu_native_top) {
        if (program.entry == gt4::vunative::kEntry1b88 && program.key == gt4::vunative::kKey1b88) {
            ++gt4_native_top_calls[0];
            if (gt4::vunative::run_1b88(g_vu1, g_vu1_mem)) {
                ++gt4_native_top_done[0];
                return;
            }
        } else if (gt4_vu_native_27a8 && program.entry == gt4::vunative::kEntry1c78 && program.key == gt4::vunative::kKey1c78) {
            ++gt4_native_top_calls[1];
            if (gt4::vunative::run_1c78(g_vu1, g_vu1_mem)) {
                ++gt4_native_top_done[1];
                return;
            }
        } else if (program.entry == gt4::vunative::kEntry1b60 && program.key == gt4::vunative::kKey1b60) {
            // NX-2026-11-29-EP: the prologue that leaves a packet to kick first (VI14 = TOP + 217).
            ++gt4_native_kick_calls[0];
            if (gt4::vunative::run_1b60(g_vu1, g_vu1_mem)) {
                ++gt4_native_kick_done[0];
                return;
            }
        } else if (gt4_vu_native_27a8 && program.entry == gt4::vunative::kEntry1c50 && program.key == gt4::vunative::kKey1c50) {
            ++gt4_native_kick_calls[1];
            if (gt4::vunative::run_1c50(g_vu1, g_vu1_mem)) {
                ++gt4_native_kick_done[1];
                return;
            }
        }
    }
    // NX-2026-11-29-ER: the small vertex loops (tools/vu_recomp/src/vu1_native_loops.hpp); each
    // ends with the program's own jump to a register, handed to interpret() as the translated
    // program does. `vunativeloops.off` turns them off.
    if (gt4_vu_native && gt4_vu_native_loops) {
        namespace vn = gt4::vunative;
        bool done = false;
        switch (program.entry) {
        case vn::kEntry10a8: done = program.key == vn::kKey10a8 && vn::run_10a8(g_vu1, g_vu1_mem); break;
        case vn::kEntry0418: done = program.key == vn::kKey0418 && vn::run_0418(g_vu1, g_vu1_mem); break;
        case vn::kEntry0b48: done = program.key == vn::kKey0b48 && vn::run_0b48(g_vu1, g_vu1_mem); break;
        case vn::kEntry1508: done = program.key == vn::kKey1508 && vn::run_1508(g_vu1, g_vu1_mem); break;
        case vn::kEntry1058: done = program.key == vn::kKey1058 && vn::run_1058(g_vu1, g_vu1_mem); break;
        case vn::kEntry0b08: done = program.key == vn::kKey0b08 && vn::run_0b08(g_vu1, g_vu1_mem); break;
        case vn::kEntry03d8: done = program.key == vn::kKey03d8 && vn::run_03d8(g_vu1, g_vu1_mem); break;
        default: break;
        }
        if (done) return;
    }
#endif
    gt4::vugen::RunContext context{gt4::vugen::kInterpreterInstructionBudget, 0};
    if (program.function(g_vu1, g_vu1_mem, context) == gt4::vugen::RunStatus::BudgetExhausted) {
        ++vu1aot::g_counters.budget_resumes;
        aot_run_interpreter_from(context.resume_pc);
    }
}

// Returns the first differing Vu0Regs field, or an empty string.
// VU1 status is compared only when the program can observe it (image_status_used).
std::string aot_first_regs_difference(const Vu0Regs &a, const Vu0Regs &b, bool compare_status) {
    for (int reg = 0; reg < 32; ++reg)
        if (std::memcmp(&a.vf[reg], &b.vf[reg], 16) != 0) return "vf" + std::to_string(reg);
    if (std::memcmp(&a.acc, &b.acc, 16) != 0) return "acc";
    if (std::memcmp(a.vi, b.vi, sizeof a.vi) != 0) return "vi";
    if (a.q != b.q) return "q";
    if (a.p != b.p) return "p";
    if (a.i != b.i) return "i";
    if (a.r != b.r) return "r";
    if (a.mac != b.mac) return "mac";
    if (compare_status && a.status != b.status) return "status";
    if (a.clip != b.clip) return "clip";
    if (a.cmsar0 != b.cmsar0) return "cmsar0";
    if (a.tpc != b.tpc) return "tpc";
    return {};
}

bool aot_same_kicks(const std::vector<KickChunk> &a, const std::vector<KickChunk> &b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (a[i].qwc != b[i].qwc || a[i].bytes != b[i].bytes) return false;
    return true;
}

// Writes the pre-call state of one mismatch: entry, Vu0Regs, VU1 memory, VU1 code image.
void aot_dump_mismatch(const Vu0Regs &before, const std::vector<std::uint8_t> &memory_before, std::uint32_t entry,
                       const Vu0Regs &compiled, const Vu0Regs &interpreted) {
    char name[64];
    std::snprintf(name, sizeof name, "vu1-mismatch-%04X.dump", entry);
    std::FILE *file = std::fopen(name, "wb");
    if (!file) return;
    const std::uint32_t header[3] = {entry, g_top, g_itop};
    std::fwrite(header, sizeof header, 1, file);
    std::fwrite(&before, sizeof before, 1, file);
    std::fwrite(&compiled, sizeof compiled, 1, file);
    std::fwrite(&interpreted, sizeof interpreted, 1, file);
    std::fwrite(memory_before.data(), 1, memory_before.size(), file);
    std::fwrite(g_vu1_code, 1, 16384, file);
    std::fclose(file);
}

// Sampled differential check: AOT first, then the interpreter from the same state.
// The interpreter result stands. Compared: all Vu0Regs fields, VU1 memory, XGKICK.
void aot_verify(const gt4::vugen::ProgramEntry &program, std::uint32_t entry) {
    // Inside an interpreter chain, interpret() only queues its target. The emitted leg must run
    // dispatch targets itself, so clear chaining for it and restore the chain afterwards.
    const bool chaining_before = g_chaining;
    const std::int64_t chained_before = g_chained;
    g_chaining = false;
    vu1aot::g_in_verify = true;
    const Vu0Regs before = g_vu1;
    const std::vector<std::uint8_t> memory_before(g_vu1_mem, g_vu1_mem + sizeof g_vu1_mem);
    std::vector<KickChunk> compiled_kicks, interpreted_kicks;

    g_kick_sink = &compiled_kicks;
    {
        gt4::perf::Scope scope(gt4::perf::Category::vu1_aot);
        aot_run_compiled(program);
    }
    g_kick_sink = nullptr;
    g_chaining = chaining_before;
    g_chained = chained_before;
    const Vu0Regs compiled_regs = g_vu1;
    const std::vector<std::uint8_t> compiled_memory(g_vu1_mem, g_vu1_mem + sizeof g_vu1_mem);

    g_vu1 = before;
    std::memcpy(g_vu1_mem, memory_before.data(), memory_before.size());
    g_kick_sink = &interpreted_kicks;
    aot_run_interpreter_from(entry);
    g_kick_sink = nullptr;

    ++vu1aot::g_counters.verified;
    std::string difference = aot_first_regs_difference(compiled_regs, g_vu1, program.image_status_used);
    if (difference.empty() && std::memcmp(compiled_memory.data(), g_vu1_mem, compiled_memory.size()) != 0) difference = "memory";
    if (difference.empty() && !aot_same_kicks(compiled_kicks, interpreted_kicks)) difference = "xgkick";
    if (!difference.empty()) {
        ++vu1aot::g_counters.mismatches;
        if (vu1aot::g_counters.mismatches <= 8)
            std::fprintf(stderr, "[vu1-verify] mismatch entry 0x%04X field %s\n", entry, difference.c_str());
    }
    // The first mismatch's pre-state goes to the working directory for offline replay.
    if (!difference.empty() && vu1aot::g_counters.mismatches == 1) aot_dump_mismatch(before, memory_before, entry, compiled_regs, g_vu1);
    for (const KickChunk &chunk : interpreted_kicks) gif::transfer(1, chunk.bytes.data(), chunk.qwc);
    vu1aot::g_in_verify = false;
}

// Test seam: when disabled, run_entry always interprets (reference runs in differential tests).
void aot_set_enabled(bool enabled) { g_aot_enabled = enabled; }

// Counter line for the performance report (native/perf_probe.cpp).
void aot_report(std::FILE *out) {
    const vu1aot::Counters &c = vu1aot::g_counters;
    std::fprintf(out, "[perf] vu1_aot compiled_calls=%llu interpreted_calls=%llu budget_resumes=%llu identity_rejects=%llu verified=%llu verify_mismatches=%llu\n",
                 static_cast<unsigned long long>(c.compiled), static_cast<unsigned long long>(c.interpreted),
                 static_cast<unsigned long long>(c.budget_resumes), static_cast<unsigned long long>(c.identity_rejects),
                 static_cast<unsigned long long>(c.verified), static_cast<unsigned long long>(c.mismatches));
}

// Returns true when the call was handled by a generated program.
bool aot_run_if_registered(std::uint32_t entry) {
    aot_parse_environment();
    const gt4::vugen::ProgramEntry *program = aot_find_program(entry);
    if (!program) {
        ++vu1aot::g_counters.interpreted;
        return false;
    }
    ++vu1aot::g_counters.compiled;
    // Periodic counter line: every GT4_VU1_REPORT_EVERY compiled calls, or every 4096 with GT4_PERF.
    static const std::uint64_t report_every = []() -> std::uint64_t {
        const char *period = std::getenv("GT4_VU1_REPORT_EVERY");
        if (period) return static_cast<std::uint64_t>(std::strtoull(period, nullptr, 10));
        return std::getenv("GT4_PERF") ? std::uint64_t{4096} : std::uint64_t{0};
    }();
    if (report_every && vu1aot::g_counters.compiled % report_every == 0) aot_report(stderr);
    if (!vu1aot::g_in_verify && vu1aot::g_verify_every && ++vu1aot::g_verify_seen % vu1aot::g_verify_every == 0) {
        aot_verify(*program, entry & 16383u);
        return true;
    }
    gt4::perf::Scope scope(gt4::perf::Category::vu1_aot);
#if defined(__SWITCH__)
    {
        // NX-2026-11-27-DE: time per program and, with `vucap.on`, capture (see vu1cap above).
        const std::size_t index = static_cast<std::size_t>(program - gt4::vugen::generated::kPrograms);
        if (index < vu1cap::kMaxPrograms) {
            if (vu1cap::g_capture < 0) {
                vu1cap::g_capture = 0;
                if (std::FILE *flag = std::fopen("vucap.on", "rb")) {
                    std::fclose(flag);
                    vu1cap::g_file = std::fopen("vu1cap.bin", "wb");
                    if (vu1cap::g_file) {
                        vu1cap::g_capture = 1;
                        // NX-2026-11-28-EB: a capture is the reference the hand-written programs
                        // are checked against, so it must come from the translated ones.
                        gt4_vu_native = 0;
                        std::fprintf(stderr, "[vu1-prog] capture: hand-written VU1 programs are off for this run\n");
                        const std::uint32_t sizes[3] = {static_cast<std::uint32_t>(sizeof(Vu0Regs)),
                                                        static_cast<std::uint32_t>(sizeof g_vu1_mem), 16384u};
                        vu1cap::put("VU1CAP01", 8);
                        vu1cap::put(sizes, sizeof sizes);
                    }
                    std::fprintf(stderr, "[vu1-prog] vucap.on found: capture to vu1cap.bin %s\n",
                                 vu1cap::g_file ? "on" : "could not be opened");
                }
            }
            const std::uint32_t call = ++vu1cap::g_calls[index];
            // NX-2026-11-29-EQ: wanted_spread (records for every program over the run) and the
            // file limit kMaxBytes (was 96 MiB).
            const bool capture = vu1cap::g_capture == 1 && !g_kick_sink && vu1cap::g_file_bytes < vu1cap::kMaxBytes &&
                                 (vu1cap::wanted(call) || vu1cap::wanted_wide(program->key, call) || // NX-2026-11-28-EB
                                  vu1cap::wanted_spread(index, call));
            if (capture) {
                const Vu0Regs regs_before = g_vu1;
                // NX-2026-11-28-EB: VIF TOP and ITOP as the program will read them.
                const std::uint32_t top_before = (top() & 0xFFFFu) | ((itop() & 0xFFFFu) << 16);
                static std::vector<std::uint8_t> mem_before(sizeof g_vu1_mem);
                std::memcpy(mem_before.data(), g_vu1_mem, sizeof g_vu1_mem);
                std::vector<KickChunk> kicks;
                g_kick_sink = &kicks;
                aot_run_compiled(*program);
                g_kick_sink = nullptr;
                // NX-2026-11-28-EB: record tag "REC2": the tag is followed by one word, TOP in
                // the low half and ITOP in the high half ("REC1" had no such word).
                const std::uint32_t head[2] = {0x32434552u, top_before};
                const std::uint64_t key = program->key;
                const std::uint32_t tail[3] = {program->entry, call, static_cast<std::uint32_t>(kicks.size())};
                vu1cap::put(head, 8);
                vu1cap::put(&key, 8);
                vu1cap::put(tail, sizeof tail);
                vu1cap::put(&regs_before, sizeof regs_before);
                vu1cap::put(mem_before.data(), mem_before.size());
                vu1cap::put(g_vu1_code, 16384);
                vu1cap::put(&g_vu1, sizeof g_vu1);
                vu1cap::put(g_vu1_mem, sizeof g_vu1_mem);
                for (const KickChunk &k : kicks) {
                    vu1cap::put(&k.qwc, 4);
                    vu1cap::put(k.bytes.data(), k.bytes.size());
                }
                std::fflush(vu1cap::g_file);
                ++vu1cap::g_records;
                if (vu1cap::g_records % 50u == 1u)
                    std::fprintf(stderr, "[vu1-prog] capture: %u records, %.1f MiB\n", vu1cap::g_records,
                                 static_cast<double>(vu1cap::g_file_bytes) / 1048576.0);
                // The picture must not change: the packets go on to the GS now, in order.
                for (const KickChunk &k : kicks) gif::transfer(1, k.bytes.data(), k.qwc);
                return true;
            }
            const std::uint64_t t0 = vu1cap::ticks();
            aot_run_compiled(*program);
            const std::uint64_t t1 = vu1cap::ticks();
            vu1cap::g_window_ticks[index] += t1 - t0;
            ++vu1cap::g_window_calls[index];
            if (vu1cap::g_window_start == 0) vu1cap::g_window_start = t0;
            if (t1 - vu1cap::g_window_start > 20ull * 19200000ull) vu1cap::report(t1);
            return true;
        }
    }
#endif
    aot_run_compiled(*program);
    return true;
}
void run_entry(int unit, std::uint32_t pc) {
#if defined(__SWITCH__)
    // NX-2026-11-27-DN: frame skip. In a skipped frame no VU1 program runs: nothing is computed
    // and nothing is sent to the GS. Registers and VU memory keep what they had; every frame sets
    // its own data up again through VIF1.
    if (unit == 1 && gt4_frameskip_n > 1 && (gt4_fs_vu_frame % static_cast<unsigned>(gt4_frameskip_n)) != 0u) {
        ++gt4_fs_vu_skipped;
        return;
    }
#endif
    static const bool interpret_only = std::getenv("PS2_VU_INTERPRET") != nullptr;
    static const bool count = std::getenv("PS2_VU_COUNT") != nullptr;
    static std::uint64_t compiled = 0, interpreted = 0;
    static std::unordered_map<std::uint32_t, std::uint64_t> misses;
    if (unit == 1 && !interpret_only && g_aot_enabled && aot_run_if_registered(pc)) return;
    if (unit == 1 && !interpret_only) {
        if (const ProgramFn fn = lookup(pc)) {
            ++compiled;
            const ProgramFn jit = g_entries[(pc & 16383u) >> 3].jit;
            static std::uint64_t sampled = 0;
            if (jit && jit != fn && ++sampled % 32 == 0) check_jit(fn, jit);
            else fn(g_vu1, g_vu1_mem);
            return;
        }
    }
    if (unit == 1) g_interpreted_calls.fetch_add(1, std::memory_order_relaxed);
    if (count && unit == 1) {
        ++misses[pc];
        if (++interpreted % 5000 == 0) {
            std::fprintf(stderr, "[vu1] compiled %llu interpreted %llu:", static_cast<unsigned long long>(compiled), static_cast<unsigned long long>(interpreted));
            for (const auto &[a, n] : misses) std::fprintf(stderr, " %04X:%llu", a, static_cast<unsigned long long>(n));
            std::fprintf(stderr, "\n");
        }
    }
    {
        gt4::perf::Scope perf_vu(gt4::perf::vu_interpreter_category(unit));
        run_fast(unit, pc);
    }
}

ProgramFn lookup(std::uint32_t address) {
    EntryCache &e = g_entries[(address & 16383u) >> 3];
    if (e.generation == g_generation[1]) return e.function;
    e.generation = g_generation[1];
    for (const Candidate &c : e.candidates)
        if (candidate_matches(c)) {
            e.function = c.function;
            e.jit = c.jit;
            return e.function;
        }
    const std::vector<std::uint32_t> pcs = reachable(g_vu1_code, 16383u, address);
    const std::uint64_t key = program_key(g_vu1_code, pcs, address & 16383u);
    const auto it = g_programs.find(key);
    e.function = it == g_programs.end() ? nullptr : it->second;
    e.jit = nullptr;
    const int jit_mode = jit::mode();
    if (jit_mode == 2 || (jit_mode >= 1 && !e.function)) e.function = jit_program(key, address);
    else if (jit_mode == 3) e.jit = jit_program(key, address);
    Candidate c = make_candidate(pcs);
    c.function = e.function;
    c.jit = e.jit;
    if (e.candidates.size() < 8) e.candidates.push_back(std::move(c));
    else e.candidates[e.next++ % 8] = std::move(c);
    static const char *record = std::getenv("PS2_VU_RECORD");
    if (!e.function && (record || g_options.on_vu_program)) {
        char name[64];
        std::snprintf(name, sizeof name, "%016llX_%04X.bin", static_cast<unsigned long long>(key), address & 16383u);
        if (g_options.on_vu_program) {
            static std::unordered_set<std::string> reported;
            if (reported.insert(name).second) g_options.on_vu_program(name, g_vu1_code, 16384);
            return e.function;
        }
        const std::filesystem::path path = std::filesystem::path(record) / name;
        if (!std::filesystem::exists(path)) {
            std::filesystem::create_directories(record);
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(g_vu1_code), 16384);
        }
    }
    return e.function;
}

void run_fast(int n, std::uint32_t address) {
    Unit u = unit_of(n);
    Vu0Regs &r = *u.regs;
    if (g_scan[n]) scan_flags(n, u.code, u.code_mask + 1);
    const bool flags = g_flags_used[n];
    Decoded *cache = g_decoded[n];
    vuops::FlagPipe pipe;
    pipe.start(r);
    u.pipe = &pipe;
    std::uint32_t pc = address & u.code_mask, npc = (pc + 8u) & u.code_mask;
    bool ending = false;
    UpperOut out;
    static std::uint64_t total = 0, calls = 0;
    static const bool count = std::getenv("PS2_VU_COUNT") != nullptr;
    static const bool record_jumps = std::getenv("PS2_VU_RECORD") != nullptr || static_cast<bool>(g_options.on_vu_program);
    if (count && ++calls % 20000 == 0) std::fprintf(stderr, "[vu1] %llu calls, %llu instructions\n", (unsigned long long)calls, (unsigned long long)total);
    for (std::uint32_t steps = 0; steps < 1'000'000; ++steps, ++total) {
        std::uint32_t lo, hi;
        std::memcpy(&lo, u.code + pc, 4);
        std::memcpy(&hi, u.code + pc + 4, 4);
        Decoded &d = cache[pc >> 3];
        if (!d.valid || d.lo != lo || d.hi != hi) {
            d = decode_upper(lo, hi);
            if (g_scan[n]) scan_flags(n, u.code, u.code_mask + 1);
        }
        const std::uint32_t current = pc;
        pc = npc;
        npc = (npc + 8u) & u.code_mask;
        ++pipe.t;
        fast_upper(r, d, out);
        if (hi & 0x80000000u) {
            r.i = lo;
        } else {
            bool branch = false;
            std::uint32_t target = npc;
            lower(u, lo, current, target, branch);
            if (branch) npc = target;
            if (branch && record_jumps && n == 1 && ((lo >> 25) == 0x24u || (lo >> 25) == 0x25u)) lookup(target);
        }
        if (out.target > 0) {
            Reg128 &dst = out.target == kAcc ? r.acc : r.vf[out.target];
            for (int i = 0; i < 4; ++i)
                if (out.dest & (8u >> i)) dst.w[i] = out.value.w[i];
        }
        if (out.target >= 0 && out.flags && flags) {
            set_flags(r, out.value, out.dest);
            pipe.set_mac(r.mac, r.status);
        }
        if (out.has_clip) {
            r.clip = out.clip;
            pipe.set_clip(out.clip, pipe.t);
        }
        r.vf[0].d[0] = 0;
        r.vf[0].w[2] = 0;
        r.vf[0].w[3] = fp::kOne;
        r.vi[0] = 0;
        if (ending) {
            r.tpc = pc;
            return;
        }
        if (hi & 0x40000000u) ending = true;
    }
    std::fprintf(stderr, "[vu%d] program at 0x%04X did not end\n", n, address);
}

// VU0 AOT overlay (slice 160). A generated VU0 program replaces run(0, entry) only when its key,
// entry, image-wide flag and status bits and identity digest match the live VU0 code image. The
// exact path is the donor run(0, pc): it always writes MAC, status and clip, which the EE reads with
// CFC2. The interpreter hand-offs from generated code use that exact path, never run_fast.
bool g_vu0_aot_enabled = true;

namespace vu0aot {
struct Counters {
    std::uint64_t compiled = 0;
    std::uint64_t interpreted = 0;
    std::uint64_t budget_resumes = 0;
    std::uint64_t handoffs = 0;
    std::uint64_t identity_rejects = 0;
    std::uint64_t verified = 0;
    std::uint64_t mismatches = 0;
};
Counters g_counters;
std::uint64_t g_verify_every = 0;
std::uint64_t g_verify_seen = 0;
bool g_verify_parsed = false;
// True while an exact hand-off runs run(0, pc): the gate must not re-enter the table.
bool g_suppressed = false;
// True while a verification runs: nested calls do not start another verification.
bool g_in_verify = false;
struct Slot {
    std::uint32_t generation = 0;
    const gt4::vugen::ProgramEntry *program = nullptr;
};
Slot g_slots[512];
}  // namespace vu0aot

void vu0aot_parse_environment() {
    if (vu0aot::g_verify_parsed) return;
    vu0aot::g_verify_parsed = true;
    if (const char *value = std::getenv("GT4_VU0_VERIFY")) vu0aot::g_verify_every = std::strtoull(value, nullptr, 10);
    // NX-2026-11-29-EU: the Switch's switch files.
    if (gt4_vu0_verify_every > 0) vu0aot::g_verify_every = static_cast<std::uint64_t>(gt4_vu0_verify_every);
    if (!gt4_vu0_aot) g_vu0_aot_enabled = false;
    std::fprintf(stderr, "[vu0-aot] on=%d verify_every=%llu programs=%u\n", g_vu0_aot_enabled ? 1 : 0,
                 static_cast<unsigned long long>(vu0aot::g_verify_every), gt4::vugen::vu0::kProgramCount);
}

// Looks up the generated VU0 program for an entry. Cached per entry and per code generation (code_changed(0)).
const gt4::vugen::ProgramEntry *vu0aot_find_program(std::uint32_t entry) {
    const std::uint32_t address = entry & 4095u;
    vu0aot::Slot &slot = vu0aot::g_slots[address >> 3];
    if (slot.generation == g_generation[0]) return slot.program;
    slot.generation = g_generation[0];
    slot.program = nullptr;
    // VU0 exact policy: the emitter forces the flag and status bits on, so the identity uses them too.
    const std::vector<std::uint32_t> pcs = reachable(g_vu0_code, 4095u, address);
    const std::uint64_t key = program_key(g_vu0_code, pcs, address);
    for (std::size_t i = 0; i < gt4::vugen::vu0::kProgramCount; ++i) {
        const gt4::vugen::ProgramEntry &candidate = gt4::vugen::vu0::kPrograms[i];
        if (candidate.key != key || candidate.entry != address) continue;
        if (!candidate.image_flags_used || !candidate.image_status_used ||
            gt4::vurecomp::program_identity_digest(g_vu0_code, pcs, address, true, true, "GT4-VU0-PROGRAM-IDENTITY-1") != candidate.identity_sha256) {
            ++vu0aot::g_counters.identity_rejects;
            continue;
        }
        slot.program = &candidate;
        break;
    }
    return slot.program;
}

// Exact interpreter hand-off from generated code: run(0, pc) with the gate off, as the donor runs every VU0 call.
void vu0aot_exact_run(std::uint32_t pc) {
    ++vu0aot::g_counters.handoffs;
    const bool suppressed_before = vu0aot::g_suppressed;
    vu0aot::g_suppressed = true;
    run(0, pc);
    vu0aot::g_suppressed = suppressed_before;
}

// Runs the emitted function. BudgetExhausted resumes on the exact path at resume_pc; no instruction of
// the resumed segment has run (vu_recomp_contract.hpp).
void vu0aot_run_compiled(const gt4::vugen::ProgramEntry &program, std::uint32_t budget = gt4::vugen::kInterpreterInstructionBudget) {
    gt4::vugen::RunContext context{budget, 0, &vu0aot_exact_run};
    // NX-2026-11-29-EX: hand-written programs (tools/vu_recomp/src/vu0_native_programs.hpp) in place
    // of the generated ones; vu0aot_verify comes through here too, so `vu0verify.on` checks them.
    gt4::vugen::RunStatus status;
    if (gt4_vu0_native && program.key == gt4::vu0native::kKey0b3b && program.entry == gt4::vu0native::kEntry0b3b)
        status = gt4::vu0native::run_0b3b(g_cpu.vu0, g_vu0_mem, context, program.function);
    else
        status = program.function(g_cpu.vu0, g_vu0_mem, context);
    if (status == gt4::vugen::RunStatus::BudgetExhausted) {
        ++vu0aot::g_counters.budget_resumes;
        vu0aot_exact_run(context.resume_pc);
    }
}

// Returns the first differing Vu0Regs field, or an empty string. Every field is compared: VU0 MAC,
// status and clip are EE-visible.
std::string vu0aot_first_regs_difference(const Vu0Regs &a, const Vu0Regs &b) {
    for (int reg = 0; reg < 32; ++reg)
        if (std::memcmp(&a.vf[reg], &b.vf[reg], 16) != 0) return "vf" + std::to_string(reg);
    if (std::memcmp(&a.acc, &b.acc, 16) != 0) return "acc";
    if (std::memcmp(a.vi, b.vi, sizeof a.vi) != 0) return "vi";
    if (a.q != b.q) return "q";
    if (a.p != b.p) return "p";
    if (a.i != b.i) return "i";
    if (a.r != b.r) return "r";
    if (a.mac != b.mac) return "mac";
    if (a.status != b.status) return "status";
    if (a.clip != b.clip) return "clip";
    if (a.cmsar0 != b.cmsar0) return "cmsar0";
    if (a.tpc != b.tpc) return "tpc";
    return {};
}

// Writes the pre-call state of the first mismatch for offline replay: entry, Vu0Regs pair, VU0 memory and code.
void vu0aot_dump_mismatch(const Vu0Regs &before, const std::vector<std::uint8_t> &memory_before, std::uint32_t entry,
                          const Vu0Regs &compiled, const Vu0Regs &interpreted) {
    char name[64];
    std::snprintf(name, sizeof name, "vu0-mismatch-%04X.dump", entry);
    std::FILE *file = std::fopen(name, "wb");
    if (!file) return;
    const std::uint32_t header[1] = {entry};
    std::fwrite(header, sizeof header, 1, file);
    std::fwrite(&before, sizeof before, 1, file);
    std::fwrite(&compiled, sizeof compiled, 1, file);
    std::fwrite(&interpreted, sizeof interpreted, 1, file);
    std::fwrite(memory_before.data(), 1, memory_before.size(), file);
    std::fwrite(g_vu0_code, 1, 4096, file);
    std::fclose(file);
}

// Sampled differential check: the generated program first, then the exact interpreter from the same
// state. The interpreter result stands. Compared: all Vu0Regs fields and VU0 data memory.
void vu0aot_verify(const gt4::vugen::ProgramEntry &program, std::uint32_t entry) {
    vu0aot::g_in_verify = true;
    const Vu0Regs before = g_cpu.vu0;
    const std::vector<std::uint8_t> memory_before(g_vu0_mem, g_vu0_mem + sizeof g_vu0_mem);
    {
        gt4::perf::Scope scope(gt4::perf::Category::vu0_interpreter);
        vu0aot_run_compiled(program);
    }
    const Vu0Regs compiled_regs = g_cpu.vu0;
    const std::vector<std::uint8_t> compiled_memory(g_vu0_mem, g_vu0_mem + sizeof g_vu0_mem);
    g_cpu.vu0 = before;
    std::memcpy(g_vu0_mem, memory_before.data(), memory_before.size());
    const bool suppressed_before = vu0aot::g_suppressed;
    vu0aot::g_suppressed = true;
    run(0, entry);
    vu0aot::g_suppressed = suppressed_before;

    ++vu0aot::g_counters.verified;
    std::string difference = vu0aot_first_regs_difference(compiled_regs, g_cpu.vu0);
    if (difference.empty() && std::memcmp(compiled_memory.data(), g_vu0_mem, compiled_memory.size()) != 0) difference = "memory";
    if (!difference.empty()) {
        ++vu0aot::g_counters.mismatches;
        if (vu0aot::g_counters.mismatches <= 8) std::fprintf(stderr, "[vu0-verify] mismatch entry 0x%04X field %s\n", entry, difference.c_str());
    }
    if (!difference.empty() && vu0aot::g_counters.mismatches == 1) vu0aot_dump_mismatch(before, memory_before, entry, compiled_regs, g_cpu.vu0);
    vu0aot::g_in_verify = false;
}

// Test seam: when disabled, run(0) always interprets (reference runs in differential tests).
void vu0aot_set_enabled(bool enabled) { g_vu0_aot_enabled = enabled; }

// Named counter for the controls: "compiled", "interpreted" or "identity_rejects" (0 for other names).
std::uint64_t vu0aot_counter(const char *name) {
    const vu0aot::Counters &c = vu0aot::g_counters;
    if (std::strcmp(name, "compiled") == 0) return c.compiled;
    if (std::strcmp(name, "interpreted") == 0) return c.interpreted;
    if (std::strcmp(name, "identity_rejects") == 0) return c.identity_rejects;
    return 0;
}

// Counter line for the performance report (native/perf_probe.cpp).
void vu0_aot_report(std::FILE *out) {
    const vu0aot::Counters &c = vu0aot::g_counters;
    std::fprintf(out,
                 "[perf] vu0_aot compiled_calls=%llu interpreted_calls=%llu budget_resumes=%llu handoffs=%llu identity_rejects=%llu verified=%llu verify_mismatches=%llu\n",
                 static_cast<unsigned long long>(c.compiled), static_cast<unsigned long long>(c.interpreted),
                 static_cast<unsigned long long>(c.budget_resumes), static_cast<unsigned long long>(c.handoffs),
                 static_cast<unsigned long long>(c.identity_rejects), static_cast<unsigned long long>(c.verified),
                 static_cast<unsigned long long>(c.mismatches));
    // NX-2026-11-29-EX: the hand-written VU0 programs.
    const gt4::vu0native::Stats &s = gt4::vu0native::g_stats_0b3b;
    std::fprintf(out, "[vu0-native] on=%d 0b3b calls=%llu native=%llu budget=%llu\n", gt4_vu0_native, s.calls, s.native,
                 s.budget);
}

// Returns true when the call was handled by a generated program. Calls that the exact path must
// keep (VF0 or VI0 not in the architectural state the generated code assumes) are interpreted.
bool vu0aot_run_if_registered(std::uint32_t entry) {
    vu0aot_parse_environment();
    static const bool interpret_only = std::getenv("PS2_VU_INTERPRET") != nullptr;
    const Vu0Regs &state = g_cpu.vu0;
    const bool vf0_normal = state.vf[0].w[0] == 0 && state.vf[0].w[1] == 0 && state.vf[0].w[2] == 0 && state.vf[0].w[3] == fp::kOne;
    const gt4::vugen::ProgramEntry *program = interpret_only || !vf0_normal || state.vi[0] != 0 ? nullptr : vu0aot_find_program(entry);
    if (!program) {
        ++vu0aot::g_counters.interpreted;
        return false;
    }
    ++vu0aot::g_counters.compiled;
    // Periodic counter line: every GT4_VU0_REPORT_EVERY compiled calls, or every 4096 with GT4_PERF.
    // NX-2026-11-29-EU: the lambda's return type is std::uint64_t (unsigned long on AArch64, where
    // strtoull's unsigned long long is a different type).
    static const std::uint64_t report_every = []() -> std::uint64_t {
        const char *period = std::getenv("GT4_VU0_REPORT_EVERY");
        if (period) return std::strtoull(period, nullptr, 10);
        return std::getenv("GT4_PERF") ? std::uint64_t{4096} : std::uint64_t{0};
    }();
    if (report_every && vu0aot::g_counters.compiled % report_every == 0) vu0_aot_report(stderr);
    if (!vu0aot::g_in_verify && vu0aot::g_verify_every && ++vu0aot::g_verify_seen % vu0aot::g_verify_every == 0) {
        vu0aot_verify(*program, entry & 4095u);
        return true;
    }
    gt4::perf::Scope scope(gt4::perf::Category::vu0_interpreter);
    vu0aot_run_compiled(*program);
#if defined(__SWITCH__)
    // NX-2026-11-29-EU: the counter line every 20 seconds of compiled calls.
    {
        static std::uint64_t last = 0;
        const std::uint64_t now = vu1cap::ticks();
        if (last == 0) last = now;
        if (now - last > 20ull * 19200000ull) {
            last = now;
            vu0_aot_report(stderr);
        }
    }
#endif
    return true;
}
void run(int n, std::uint32_t address) {
    if (n == 0 && g_vu0_aot_enabled && !vu0aot::g_suppressed && vu0aot_run_if_registered(address)) return;
    static const bool exact = std::getenv("PS2_VU_EXACT") != nullptr;
    if (n == 1 && !exact) {
        interpret(n, address);
        return;
    }
    Unit u = unit_of(n);
    Vu0Regs &r = *u.regs;
    vuops::FlagPipe pipe;
    pipe.start(r);
    u.pipe = &pipe;
    std::uint32_t pc = address & u.code_mask, npc = (pc + 8u) & u.code_mask;
    bool ending = false;
    for (std::uint32_t steps = 0; steps < 1'000'000; ++steps) {
        std::uint32_t lo, hi;
        std::memcpy(&lo, u.code + pc, 4);
        std::memcpy(&hi, u.code + pc + 4, 4);
        const std::uint32_t current = pc;
        pc = npc;
        npc = (npc + 8u) & u.code_mask;
        ++pipe.t;
        UpperOut out = upper(r, hi);
        bool branch = false;
        if (hi & 0x80000000u) {
            r.i = lo;
        } else {
            std::uint32_t target = npc;
            lower(u, lo, current, target, branch);
            if (branch) npc = target;
        }
        commit(r, out);
        if (out.target >= 0 && out.flags) pipe.set_mac(r.mac, r.status);
        if (out.has_clip) {
            r.clip = out.clip;
            pipe.set_clip(out.clip, pipe.t);
        }
        r.vf[0].d[0] = 0;
        r.vf[0].w[2] = 0;
        r.vf[0].w[3] = fp::kOne;
        r.vi[0] = 0;
        if (ending) {
            r.tpc = pc;
            return;
        }
        if (hi & 0x40000000u) ending = true;
    }
    std::fprintf(stderr, "[vu%d] program at 0x%04X did not end\n", n, address);
}

}

namespace ps2 {

void vcallms(Cpu &, std::uint32_t address) { vu::run(0, address); }

}

__attribute__((weak)) void register_generated_vu() {}

namespace ps2::vu {

void state(ps2::state::Stream &s) {
    s.tag("vu");
    s.pod(g_vu1);
    s.pod(g_top);
    s.pod(g_itop);
    s.bytes(g_vu0_code, sizeof g_vu0_code);
    s.bytes(g_vu0_mem, sizeof g_vu0_mem);
    s.bytes(g_vu1_code, sizeof g_vu1_code);
    s.bytes(g_vu1_mem, sizeof g_vu1_mem);
    if (s.loading()) {
        code_changed(0);
        code_changed(1);
    }
}

}
