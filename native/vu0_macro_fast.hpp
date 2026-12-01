// NX-2026-11-29-ES: the EE's VU0 macro operations (COP2 VADD, VMUL, VMADDA ...) over the four lanes at
// once, for the Switch build.
//
// The translated game code calls ps2::vu::maddabc, mulabc, maddbc ... (ps2/vu.hpp): each lane goes
// through a lambda to the scalar ps2::fp::add and ps2::fp::mul, the R5900 arithmetic (round toward
// zero, denormals flushed, overflow saturated) written with branches. Run ER, New York race: those
// operations were about 6% of the main thread, the thread that limits the frame with the GS thread.
// native/fp4.hpp has the same operations for four lanes, but only with SSE4.1 (the PC build); the
// Switch got its scalar fallback.
//
// Here: fp::add and fp::mul for four lanes, without branches, in GCC vector types, so one source
// gives NEON on the Switch and SSE on the PC, where tools/emu-debug/vu0_fast_test.cpp compares them
// with the scalar operations bit for bit (random and constructed inputs). Integer operations only;
// no floating point arithmetic is involved. The macro operations below are those of ps2/vu.hpp with
// the lanes computed together: every lane reads the registers as they were before the operation
// (ps2::vu::apply writes into a copy), and only the lanes in `dest` are written, as there.
// switch/tools/patch_ee_vu0_fast.py points the translated EE code at them; gt4_vu0_fast = 0
// (switch file `vu0fast.off`) sends every call back to ps2::vu.
#pragma once

#include "ps2/cpu.hpp"
#include "ps2/fpu.hpp"
#include "ps2/vu.hpp"

#include <cstdint>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

extern "C" int gt4_vu0_fast;  // switch/source/coregs_nx.cpp (the PC test defines its own)

namespace gt4::fp4v {

// NX-2026-11-29-EV: every helper is inlined into its caller. Run EU, GT mode menu: add, mul and
// sel were separate calls in the generated VU0 programs (4.3% of the main thread in add and mul).
#define GT4_FP4V_INLINE inline __attribute__((always_inline))

typedef std::uint32_t U __attribute__((vector_size(16)));
typedef std::int32_t I __attribute__((vector_size(16)));

constexpr std::uint32_t kSign = 0x80000000u, kAbs = 0x7FFFFFFFu;

GT4_FP4V_INLINE U load(const ps2::Reg128 &r) {
    U v;
    std::memcpy(&v, &r, 16);
    return v;
}
GT4_FP4V_INLINE void store(ps2::Reg128 &r, U v) { std::memcpy(&r, &v, 16); }
GT4_FP4V_INLINE U splat(std::uint32_t x) { return U{x, x, x, x}; }
GT4_FP4V_INLINE U sel(U mask, U yes, U no) { return (yes & mask) | (no & ~mask); }
// Lane i is written when dest has bit 3 - i (ps2::vu::lane).
GT4_FP4V_INLINE U dest_mask(unsigned dest) {
    return U{(dest & 8u) ? 0xFFFFFFFFu : 0u, (dest & 4u) ? 0xFFFFFFFFu : 0u, (dest & 2u) ? 0xFFFFFFFFu : 0u, (dest & 1u) ? 0xFFFFFFFFu : 0u};
}

// fp::flush: a zero exponent leaves the sign only.
GT4_FP4V_INLINE U flush(U x) { return sel((U)((x & 0x7F800000u) == 0u), x & kSign, x); }
GT4_FP4V_INLINE U mantissa(U x) { return (x & 0x7FFFFFu) | 0x800000u; }
// fp::pack(sign, e, m): e above 255 saturates, e at or below 0 gives the signed zero.
GT4_FP4V_INLINE U pack(U sign, I e, U m) {
    const U over = (U)(e > 255), under = (U)(e <= 0);
    const U normal = ((U)e << 23) | (m & 0x7FFFFFu);
    return sign | sel(over, splat(kAbs), sel(under, splat(0u), normal));
}
// Leading zeros of each lane (the lanes passed are never 0).
GT4_FP4V_INLINE U clz(U x) {
#if defined(__aarch64__)
    return (U)vclzq_u32((uint32x4_t)x);
#else
    return U{static_cast<std::uint32_t>(__builtin_clz(x[0])), static_cast<std::uint32_t>(__builtin_clz(x[1])),
             static_cast<std::uint32_t>(__builtin_clz(x[2])), static_cast<std::uint32_t>(__builtin_clz(x[3]))};
#endif
}

// NX-2026-11-29-EZ: (ma * mb) >> 23 for each lane, the 48-bit product of two 24-bit mantissas
// (below 2^25 after the shift). On the Switch two NEON widening multiplies (UMULL, UMULL2) and
// narrowing shifts; the lane loop of build ES moved every lane to a general register and back
// (run EY: 48 scalar multiplies and 124 lane moves in the 3,819 instructions of the native VU0
// program 0B3B). Elsewhere (the PC test) the same value lane by lane. Checked on the console at
// start against ps2::fp::mul (switch/source/game_main_nx.cpp, `[vu0-fast] self-test`).
GT4_FP4V_INLINE U product_shr23(U ma, U mb) {
#if defined(__aarch64__)
    const uint32x4_t a = (uint32x4_t)ma, b = (uint32x4_t)mb;
    const uint32x2_t lo = vshrn_n_u64(vmull_u32(vget_low_u32(a), vget_low_u32(b)), 23);
    return (U)vshrn_high_n_u64(lo, vmull_high_u32(a, b), 23);
#else
    U m;
    for (int i = 0; i < 4; ++i) m[i] = static_cast<std::uint32_t>((static_cast<std::uint64_t>(ma[i]) * mb[i]) >> 23);
    return m;
#endif
}

// fp::mul for four lanes.
GT4_FP4V_INLINE U mul(U a, U b) {
    const U sign = (a ^ b) & kSign;
    const U ea = (a >> 23) & 0xFFu, eb = (b >> 23) & 0xFFu;
    const U no_value = (U)(ea == 0u) | (U)(eb == 0u);
    const U ma = mantissa(a), mb = mantissa(b);
    // NX-2026-11-29-EZ: was a lane loop; same values. Bit 47 of the product is bit 24 here: with
    // it, one more place down and one up in the exponent (the scalar `carry`).
    const U m23 = product_shr23(ma, mb);
    const U carry = m23 >> 24;
    const U m = m23 >> carry;
    const I e = (I)(ea + eb) - 127 + (I)carry;
    return sel(no_value, sign, pack(sign, e, m));
}

// fp::add for four lanes.
GT4_FP4V_INLINE U add(U a, U b) {
    a = flush(a);
    b = flush(b);
    const U aa = a & kAbs, ba = b & kAbs;
    const U a_zero = (U)(aa == 0u), b_zero = (U)(ba == 0u);
    // Scalar: if (!ba) return aa ? a : (a & b);  if (!aa) return b.
    const U zero_case = sel(b_zero, sel(a_zero, a & b, a), b);

    const U swapped = (U)(ba > aa);
    const U large = sel(swapped, b, a), small = sel(swapped, a, b);
    const U large_abs = sel(swapped, ba, aa), small_abs = sel(swapped, aa, ba);
    const I e = (I)(large_abs >> 23);
    const U diff = (large_abs >> 23) - (small_abs >> 23);
    const U ma = mantissa(large_abs) << 1;
    // diff > 25 gives 0 in the scalar form; a 25-bit value shifted by 26 .. 31 is 0 as well.
    const U shift_b = sel((U)(diff > 31u), splat(31u), diff);
    const U mb = (mantissa(small_abs) << 1) >> shift_b;

    const U opposite = (U)(((large ^ small) & kSign) != 0u);
    // Opposite signs: ma - mb, normalised so the leading one is bit 24 (ma > mb or equal: never negative).
    const U d = ma - mb;
    const U d_shift = clz(d | 1u) - 7u;  // d < 2^25; d = 0 is handled below
    const U d_norm = d << d_shift;
    const I e_sub = e - (I)d_shift;
    // Same signs: ma + mb, one place down on a carry into bit 25.
    const U s = ma + mb;
    const U carry = (U)((s & 0x2000000u) != 0u);
    const U s_norm = sel(carry, s >> 1, s);
    const I e_add = e + (I)(carry & 1u);

    const U m = sel(opposite, d_norm, s_norm);
    const I ex = (I)sel(opposite, (U)e_sub, (U)e_add);
    const U value = pack(large & kSign, ex, m >> 1);
    const U cancelled = opposite & (U)(d == 0u);  // exact cancellation: +0
    const U result = sel(cancelled, splat(0u), value);
    return sel(a_zero | b_zero, zero_case, result);
}

GT4_FP4V_INLINE U sub(U a, U b) { return add(a, b ^ kSign); }

}  // namespace gt4::fp4v

namespace gt4::vu0m {

using ps2::Vu0Regs;
using fp4v::U;

// The register write of ps2::vu::apply (VF0 is never written) and apply_acc.
inline void put_vf(Vu0Regs &v, unsigned dest, unsigned fd, U value) {
    if (!fd) return;
    fp4v::store(v.vf[fd], fp4v::sel(fp4v::dest_mask(dest), value, fp4v::load(v.vf[fd])));
}
inline void put_acc(Vu0Regs &v, unsigned dest, U value) { fp4v::store(v.acc, fp4v::sel(fp4v::dest_mask(dest), value, fp4v::load(v.acc))); }

inline void add(Vu0Regs &v, unsigned dest, unsigned fd, unsigned fs, unsigned ft) {
    if (!gt4_vu0_fast) return ps2::vu::add(v, dest, fd, fs, ft);
    put_vf(v, dest, fd, fp4v::add(fp4v::load(v.vf[fs]), fp4v::load(v.vf[ft])));
}
inline void addbc(Vu0Regs &v, unsigned dest, unsigned fd, unsigned fs, std::uint32_t t) {
    if (!gt4_vu0_fast) return ps2::vu::addbc(v, dest, fd, fs, t);
    put_vf(v, dest, fd, fp4v::add(fp4v::load(v.vf[fs]), fp4v::splat(t)));
}
inline void sub(Vu0Regs &v, unsigned dest, unsigned fd, unsigned fs, unsigned ft) {
    if (!gt4_vu0_fast) return ps2::vu::sub(v, dest, fd, fs, ft);
    put_vf(v, dest, fd, fp4v::sub(fp4v::load(v.vf[fs]), fp4v::load(v.vf[ft])));
}
inline void subbc(Vu0Regs &v, unsigned dest, unsigned fd, unsigned fs, std::uint32_t t) {
    if (!gt4_vu0_fast) return ps2::vu::subbc(v, dest, fd, fs, t);
    put_vf(v, dest, fd, fp4v::sub(fp4v::load(v.vf[fs]), fp4v::splat(t)));
}
inline void mul(Vu0Regs &v, unsigned dest, unsigned fd, unsigned fs, unsigned ft) {
    if (!gt4_vu0_fast) return ps2::vu::mul(v, dest, fd, fs, ft);
    put_vf(v, dest, fd, fp4v::mul(fp4v::load(v.vf[fs]), fp4v::load(v.vf[ft])));
}
inline void mulbc(Vu0Regs &v, unsigned dest, unsigned fd, unsigned fs, std::uint32_t t) {
    if (!gt4_vu0_fast) return ps2::vu::mulbc(v, dest, fd, fs, t);
    put_vf(v, dest, fd, fp4v::mul(fp4v::load(v.vf[fs]), fp4v::splat(t)));
}
inline void madd(Vu0Regs &v, unsigned dest, unsigned fd, unsigned fs, unsigned ft) {
    if (!gt4_vu0_fast) return ps2::vu::madd(v, dest, fd, fs, ft);
    put_vf(v, dest, fd, fp4v::add(fp4v::load(v.acc), fp4v::mul(fp4v::load(v.vf[fs]), fp4v::load(v.vf[ft]))));
}
inline void maddbc(Vu0Regs &v, unsigned dest, unsigned fd, unsigned fs, std::uint32_t t) {
    if (!gt4_vu0_fast) return ps2::vu::maddbc(v, dest, fd, fs, t);
    put_vf(v, dest, fd, fp4v::add(fp4v::load(v.acc), fp4v::mul(fp4v::load(v.vf[fs]), fp4v::splat(t))));
}
inline void msubbc(Vu0Regs &v, unsigned dest, unsigned fd, unsigned fs, std::uint32_t t) {
    if (!gt4_vu0_fast) return ps2::vu::msubbc(v, dest, fd, fs, t);
    put_vf(v, dest, fd, fp4v::sub(fp4v::load(v.acc), fp4v::mul(fp4v::load(v.vf[fs]), fp4v::splat(t))));
}
inline void mulabc(Vu0Regs &v, unsigned dest, unsigned fs, std::uint32_t t) {
    if (!gt4_vu0_fast) return ps2::vu::mulabc(v, dest, fs, t);
    put_acc(v, dest, fp4v::mul(fp4v::load(v.vf[fs]), fp4v::splat(t)));
}
inline void madda(Vu0Regs &v, unsigned dest, unsigned fs, unsigned ft) {
    if (!gt4_vu0_fast) return ps2::vu::madda(v, dest, fs, ft);
    put_acc(v, dest, fp4v::add(fp4v::load(v.acc), fp4v::mul(fp4v::load(v.vf[fs]), fp4v::load(v.vf[ft]))));
}
inline void maddabc(Vu0Regs &v, unsigned dest, unsigned fs, std::uint32_t t) {
    if (!gt4_vu0_fast) return ps2::vu::maddabc(v, dest, fs, t);
    put_acc(v, dest, fp4v::add(fp4v::load(v.acc), fp4v::mul(fp4v::load(v.vf[fs]), fp4v::splat(t))));
}
inline void msubabc(Vu0Regs &v, unsigned dest, unsigned fs, std::uint32_t t) {
    if (!gt4_vu0_fast) return ps2::vu::msubabc(v, dest, fs, t);
    put_acc(v, dest, fp4v::sub(fp4v::load(v.acc), fp4v::mul(fp4v::load(v.vf[fs]), fp4v::splat(t))));
}

}  // namespace gt4::vu0m
