// NX-2026-11-29-ER: hand-written replacements of the small VU1 vertex loops (the batch after the
// strip programs of vu1_native_2058.hpp and vu1_native_27a8.hpp). Same method as there: the file
// states what the program does per vertex and does only that, with flush-to-zero arithmetic and a
// finiteness check in place of the PS2 clamp after every operation; a call it cannot take
// (shape, constants, a value that is not finite) goes to the translated program, untouched.
// Every program here is checked against the translated one on calls captured on the console
// (tools/emu-debug/vu1replay, VU1NATIVE=1; capture vu1cap_eq_newyork.bin has 58 to 70 calls of each).
#pragma once

#include "vu1_native_2058.hpp"  // detail2058::FlushToZero, normal_or_zero, load_q, store_q

#include "ps2/fpu.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>

extern "C" int gt4_vu_native;        // switch/source/coregs_nx.cpp (vu1replay defines its own)
extern "C" int gt4_vu_native_loops;  // NX-2026-11-29-ER: 0 with `vunativeloops.off`

namespace gt4::vunative {

struct StatsLoop {
    // calls: calls that reached the routine; native: taken; shape, consts, values: handed to the
    // translated program (unusual layout, a constant that is not a normal number, a result that
    // was not finite or an input too small for the flush-to-zero arithmetic); vertices: done here.
    unsigned long long calls = 0, native = 0, shape = 0, consts = 0, values = 0, vertices = 0;
};

namespace detailloops {

using ps2::Reg128;
using ps2::Vu0Regs;
using namespace ps2::vuops;
using detail2058::FlushToZero;
using detail2058::normal_or_zero;

constexpr v4u kX = {0xFFFFFFFFu, 0u, 0u, 0u};
constexpr v4u kY = {0u, 0xFFFFFFFFu, 0u, 0u};
constexpr v4u kZ = {0u, 0u, 0xFFFFFFFFu, 0u};
constexpr v4u kXY = {0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u};
constexpr std::uint32_t kOne = 0x3F800000u, kHalf = 0x3F000000u;

inline v4u qload(const std::uint8_t *mem, std::uint32_t index) {
    v4u v;
    std::memcpy(&v, mem + (index & 1023u) * 16u, 16);
    return v;
}
inline void qstore(std::uint8_t *mem, std::uint32_t index, v4u v) { std::memcpy(mem + (index & 1023u) * 16u, &v, 16); }
inline std::uint16_t ilw_x(const std::uint8_t *mem, std::uint32_t index) {
    std::uint16_t v;
    std::memcpy(&v, mem + (index & 1023u) * 16u, 2);
    return v;
}
inline bool normal_or_zero_v(v4u v) {
    return normal_or_zero(v[0]) && normal_or_zero(v[1]) && normal_or_zero(v[2]) && normal_or_zero(v[3]);
}

// EFU ERSADD (efu index 0x73 of ps2/vu_ops.hpp) of x, y, z: 1 / sqrt(x*x + y*y + z*z), 3.4e38 for 0.
inline std::uint32_t ersadd(v4u v) {
    const float x = u2f(v[0]), y = u2f(v[1]), z = u2f(v[2]);
    const float sum = x * x + y * y + z * z;
    return f2u(sum != 0.0f ? 1.0f / std::sqrt(sum) : 3.4e38f);
}
// True when x*x of a lane x, y or z could be a denormal number: nonzero below 2^-63. The translated
// program squares those with denormals kept; the flush-to-zero loop would flush them.
inline bool tiny_square(v4u v) {
    for (int i = 0; i < 3; ++i) {
        const std::uint32_t a = v[i] & 0x7FFFFFFFu;
        if (a != 0u && a < 0x20000000u) return true;
    }
    return false;
}

}  // namespace detailloops

// ---------------------------------------------------------------------------------------------
// Program key 6cd954479a2a5d0e, entry 0x10a8: per-vertex lighting and reflection mapping of a
// vertex list, the most expensive translated program on New York (run EP: 6.2% of the VU thread,
// about 58 vertices a call). Reads and writes only VU memory; no XGKICK; ends with JR VI15.
//
// B is VI2 at entry, k the vertex count (mem[B + 192] word 0 low 15 bits, a GIF tag's NLOOP).
//   input   P[j] = mem[B + j] position, N[j] = mem[B + 64 + j] normal, C[j] = mem[B + 128 + j]
//           colour (integers); L = mem[B + 204]; M = mem[B + 201 .. 203] (rows), A = mem[B + 205],
//           D = mem[B + 206]
//   per vertex (each operation is the translated program's, clamps included):
//     d = P - L;  e = d * N;  dot = (e.x + e.y) + e.z
//     r = ERSADD(d)                                  1 / |d|
//     ref = (d - N * dot) - N * dot                  reflection of d at the normal
//     m = M[0] * ref.x + M[1] * ref.y + M[2] * ref.z
//     s = m * r, then s.z + 1
//     ss = (s.x^2 + s.y^2) + s.z^2;  q = RSQRT(0.5, ss)   (in double, cut to single precision)
//     uv = (s.x * q + 0.5, 0.5 - s.y * q)            written to mem[B + 64 + j] x, y
//     lit = A + D * (min(dot, 0) * r)
//     colour = ftoi0(itof0(C) * lit)                 written to mem[B + 128 + j]
// The program keeps three vertices in flight; the registers it leaves behind hold the values of
// vertices k, k + 1 and k + 2 (whatever memory holds there), computed below with the translated
// program's own operations.
constexpr std::uint64_t kKey10a8 = 0x6cd954479a2a5d0eull;
constexpr std::uint32_t kEntry10a8 = 0x10a8u;
inline StatsLoop g_stats_10a8;

namespace detail10a8 {

using namespace detailloops;

// Up to 64 vertices every input of vertices 0 .. k - 1 is read before the program writes over it.
// The reads for vertices k .. k + 2 (registers left behind only) come after writes: P[64 ..] is the
// normal area, which holds uv by then, and N[64 ..] the colour area, which holds colours. They are
// therefore read after the outputs are written, as the program reads them.
constexpr std::uint32_t kMaxVertices = 64;

struct Consts {
    v4u L, M0, M1, M2, A, D, half;  // fixed (vfix) values
};

// The translated program's operations for one vertex, clamps included (the registers left behind).
// `stage` limits the work to what the caller needs: 0 d only; 1 up to m (and r); 2 everything.
struct Exact {
    v4u d, f5, ref, m, s, ss7, mn, v12;
    std::uint32_t r;
};
inline Exact exact_vertex(const Consts &c, v4u p_raw, v4u n_raw, int stage) {
    Exact x{};
    x.d = vsubn(vfix(p_raw), c.L);
    if (stage == 0) return x;
    const v4u n = vfix(n_raw);
    const v4u e = vmuln(x.d, n);
    const v4u t = vsel(e, vaddn(e, vsplat(e[1])), kX);
    x.f5 = vsel(t, vaddn(t, vsplat(t[2])), kX);
    x.r = ersadd(x.d);
    const v4u acc = vmsubn(x.d, n, vsplat(x.f5[0]));
    x.ref = vmsubn(acc, n, vsplat(x.f5[0]));
    x.m = vmaddn(vmaddn(vmuln(c.M0, vsplat(x.ref[0])), c.M1, vsplat(x.ref[1])), c.M2, vsplat(x.ref[2]));
    if (stage == 1) return x;
    const v4u r1 = vfix(vsplat(x.r));
    const v4u s6 = vmuln(x.m, r1);
    x.s = vsel(s6, vaddn(s6, vsplat(kOne)), kZ);
    const v4u sq = vmuln(x.s, x.s);
    const v4u u = vsel(sq, vaddn(sq, vsplat(sq[1])), kX);
    x.ss7 = vsel(u, vaddn(u, vsplat(u[2])), kX);
    x.mn = vmin(x.f5, vsplat(0u));
    x.v12 = vmuln(x.mn, r1);
    return x;
}

// The vertex loop (flush to zero, no clamps). Returns false when a value was not finite or an
// ERSADD input lane was too small. uv and colour of vertex j go to uv[j] and colour[j].
__attribute__((noinline)) inline bool vertices(const std::uint8_t *mem, std::uint32_t base, std::uint32_t count, const Consts &c,
                                               v4u *uv, v4u *colour, std::uint32_t *q_last, bool *q_invalid, v4u *lit_last) {
    const FlushToZero flush;
    const v4f L = (v4f)c.L, M0 = (v4f)c.M0, M1 = (v4f)c.M1, M2 = (v4f)c.M2, A = (v4f)c.A, D = (v4f)c.D;
    const float half = 0.5f;
    v4f bad = {0.0f, 0.0f, 0.0f, 0.0f};
    bool tiny = false;
    std::uint32_t q_bits = 0;
    bool invalid = false;
    for (std::uint32_t j = 0; j < count; ++j) {
        // Inputs that are not finite become clamped values in the translated program; here they
        // stay infinite and end in `bad` (every one reaches a checked value).
        const v4f p = (v4f)qload(mem, base + j), n = (v4f)qload(mem, base + 64u + j);
        const v4f d = p - L;
        const v4f e = d * n;
        const float dot = (e[0] + e[1]) + e[2];
        tiny |= tiny_square((v4u)d);
        const float r = u2f(ersadd((v4u)d));  // r is finite: 1 / sqrt of a finite sum, or 3.4e38
        const v4f nd = n * dot;
        const v4f ref = (d - nd) - nd;
        const v4f m = ((M0 * ref[0]) + (M1 * ref[1])) + (M2 * ref[2]);
        v4f s = m * r;
        s[2] = s[2] + 1.0f;
        const v4f sq = s * s;
        const float ss = (sq[0] + sq[1]) + sq[2];
        const ps2::fp::Result q = ps2::fp::rsqrt(kHalf, f2u(ss));
        const float qf = fin(q.value);
        const float sx = s[0] * qf, sy = s[1] * qf;
        const float ux = sx + half, uy = half - sy;
        const float mn = dot <= 0.0f ? dot : 0.0f;  // vmin(dot, +0): -0 and negatives stay, the rest is +0
        const v4f lit = A + D * (mn * r);
        const v4f cf = __builtin_convertvector((v4i)qload(mem, base + 128u + j), v4f);
        const v4f col = cf * lit;
        // One add into `bad` per vertex: a chain of several would bound the loop by add latency.
        bad += (ref * 0.0f + sq * 0.0f) + (col * 0.0f + v4f{ss, ux, uy, 0.0f} * 0.0f);
        uv[j] = v4u{f2u(ux), f2u(uy), 0u, 0u};
        colour[j] = vftoi((v4u)col, 0);  // the translated program's conversion (saturating on every host)
        q_bits = q.value;
        invalid = q.invalid;
        *lit_last = (v4u)lit;  // VF13 at the end: lit of the last vertex (equal to the clamped one when all is finite)
    }
    *q_last = q_bits;
    *q_invalid = invalid;
    const v4u nan = (v4u)(bad != bad);
    return !tiny && !(nan[0] | nan[1] | nan[2] | nan[3]);
}

}  // namespace detail10a8

// Runs the program natively. Returns false, with nothing changed, when the call has to go to the
// translated program instead.
inline bool run_10a8(ps2::Vu0Regs &r, std::uint8_t *mem) {
    using namespace detail10a8;
    StatsLoop &st = g_stats_10a8;
    ++st.calls;
    const std::uint32_t base = r.vi[2];
    const std::uint32_t count = ilw_x(mem, base + 192u) & 0x7FFFu;
    if (count == 0u || count > kMaxVertices) return ++st.shape, false;
    Consts c;
    const v4u raw16 = qload(mem, base + 204u), raw17 = qload(mem, base + 201u), raw18 = qload(mem, base + 202u),
              raw19 = qload(mem, base + 203u), raw21 = qload(mem, base + 205u), raw22 = qload(mem, base + 206u);
    for (const v4u &v : {raw16, raw17, raw18, raw19, raw21, raw22})
        if (!normal_or_zero_v(v)) return ++st.consts, false;
    c.L = raw16;
    c.M0 = raw17;
    c.M1 = raw18;
    c.M2 = raw19;
    c.A = raw21;
    c.D = raw22;
    // VF20 = VF0 (0, 0, 0, 1) + I (0.5): (0.5, 0.5, 0.5, 1.5); its x is RSQRT's numerator.
    const v4u vf20 = vaddn(v4u{0u, 0u, 0u, kOne}, vfix(vsplat(kHalf)));
    c.half = vf20;

    v4u uv[kMaxVertices], colour[kMaxVertices];
    std::uint32_t q_last = 0;
    bool q_invalid = false;
    v4u lit_last{};
    if (!vertices(mem, base, count, c, uv, colour, &q_last, &q_invalid, &lit_last)) return ++st.values, false;

    // The registers left behind (see the head of this program's notes), with the translated
    // program's operations: k = count. Vertices k .. k + 2 from memory after the outputs (see
    // kMaxVertices).
    const std::uint32_t k = count;
    const auto P = [&](std::uint32_t j) { return qload(mem, base + j); };
    const auto N = [&](std::uint32_t j) { return qload(mem, base + 64u + j); };
    const v4u vf2 = qload(mem, base);

    // The outputs.
    for (std::uint32_t j = 0; j < k; ++j) {
        const std::uint32_t o = base + 64u + j;
        qstore(mem, o, vsel(qload(mem, o), uv[j], kXY));
        qstore(mem, base + 128u + j, colour[j]);
    }

    const Exact xk = exact_vertex(c, P(k), N(k), 2);
    const Exact xk1 = exact_vertex(c, P(k + 1u), N(k + 1u), 1);
    const Exact xk2 = exact_vertex(c, P(k + 2u), N(k + 2u), 0);
    const v4u raw_c_k = qload(mem, base + 128u + k);
    const v4u n_k2_raw = N(k + 2u);
    const v4u acc = vmaddn(vmuln(c.M0, vsplat(xk1.ref[0])), c.M1, vsplat(xk1.ref[1]));

    vstore(r.vf[1], xk1.ref);
    vstore(r.vf[2], vf2);
    vstore(r.vf[3], xk2.d);
    vstore(r.vf[4], n_k2_raw);
    vstore(r.vf[5], xk1.f5);
    vstore(r.vf[6], xk1.m);
    vstore(r.vf[7], xk.ss7);
    vstore(r.vf[8], xk.s);
    vstore(r.vf[9], vsel(vload(r.vf[9]), uv[k - 1u], kXY));
    vstore(r.vf[10], raw_c_k);
    vstore(r.vf[11], xk.mn);
    vstore(r.vf[12], xk.v12);
    vstore(r.vf[13], lit_last);
    vstore(r.vf[16], raw16);
    vstore(r.vf[17], raw17);
    vstore(r.vf[18], raw18);
    vstore(r.vf[19], raw19);
    vstore(r.vf[20], vf20);
    vstore(r.vf[21], raw21);
    vstore(r.vf[22], raw22);
    vstore(r.acc, acc);
    r.p = xk1.r;
    r.q = q_last;
    r.status = (r.status & ~0x30u) | (q_invalid ? 0x20u : 0u);
    r.i = kHalf;
    r.mac = gt4::vugen::mac_of_result(r.vf[6], 15u);
    r.vi[2] = static_cast<std::uint16_t>(base + 1u);
    r.vi[3] = static_cast<std::uint16_t>(base + 64u + k);
    r.vi[4] = static_cast<std::uint16_t>(base + 128u + k);
    r.vi[9] = 0;
    r.vi[10] = static_cast<std::uint16_t>(base + 67u + k);
    r.vi[11] = static_cast<std::uint16_t>(base + 3u + k);
    ++st.native;
    st.vertices += k;
    // JR VI15, as the translated program's end: the runtime goes on at the target.
    ps2::vu::interpret(1, (static_cast<std::uint32_t>(r.vi[15]) * 8u) & 16383u);
    return true;
}


// ---------------------------------------------------------------------------------------------
// Shared by 0x0418, 0x0b48, 0x1508 and the conversion loops: the vertex count of a loop that
// counts VI9 = 2 * (mem[B + 192] word 0, low half) down by 2, and the clamps of the colour programs.
namespace detailloops {

// k for a loop that stops when VI9 reaches 0; 0 when the count is outside 1 .. limit.
inline std::uint32_t count_to_zero(const std::uint8_t *mem, std::uint32_t base, std::uint32_t limit) {
    const std::uint32_t twice = (2u * ilw_x(mem, base + 192u)) & 0xFFFFu;
    const std::uint32_t k = twice / 2u;
    return (k >= 1u && k <= limit) ? k : 0u;
}
// vmax(x, +0) and vmin(x, y) of the translated program for finite values: the key comparison
// keeps the first operand when the two are equal (so -0 stays against +0).
inline v4f max0(v4f x) { return (v4f)((v4u)x & (v4u)(x >= 0.0f)); }
inline v4f min_keep(v4f x, v4f y) {
    const v4u le = (v4u)(x <= y);
    return (v4f)(((v4u)x & le) | ((v4u)y & ~le));
}
inline bool any_nan(v4f bad) {
    const v4u nan = (v4u)(bad != bad);
    return (nan[0] | nan[1] | nan[2] | nan[3]) != 0u;
}

}  // namespace detailloops

// ---------------------------------------------------------------------------------------------
// Program key 8be019f2a79e69d1, entry 0x0418: diffuse and specular lighting of a vertex list
// (run EP: 3.2% of the VU thread on New York). Reads and writes VU memory only; ends with JR VI15.
//   input   N[j] = mem[B + 128 + j] normal; M = mem[B + 201 .. 203]; colour terms
//           K0 .. K4 = mem[B + 204 .. 208]; upper limit H = mem[B + 209]
//   per vertex:
//     l = (M[0] * N.x + M[1] * N.y) + M[2] * N.z;  c = max(l, 0);  w = c^16 (four squarings)
//     colour = (((K0 + K1 * c.x) + K2 * c.y) + K3 * w.z) + K4 * w.w
//     mem[B + 128 + j] = ftoi0(min(max(colour, 0), H))
// N[j] is read three iterations before colour j is written over it.
constexpr std::uint64_t kKey0418 = 0x8be019f2a79e69d1ull;
constexpr std::uint32_t kEntry0418 = 0x0418u;
inline StatsLoop g_stats_0418;

// Program key 53e3859092505b4a, entry 0x0b48: diffuse lighting of a vertex list (run EP: 1.8%).
//     l = (M[0] * N.x + M[1] * N.y) + M[2] * N.z;  c = max(l, 0)
//     colour = (((K0 + K1 * c.x) + K2 * c.y) + K3 * c.z) + K4 * c.w
//     mem[B + 128 + j] = ftoi0(min(max(colour, 0), H))
// with M = mem[B + 201 .. 203], K0 .. K4 = mem[B + 204 .. 208], H = mem[B + 209].
constexpr std::uint64_t kKey0b48 = 0x53e3859092505b4aull;
constexpr std::uint32_t kEntry0b48 = 0x0b48u;
inline StatsLoop g_stats_0b48;

namespace detaillight {

using namespace detailloops;

constexpr std::uint32_t kMaxVertices = 128;  // every input is read before it is overwritten, for any count

struct Consts {
    v4u M0, M1, M2, K0, K1, K2, K3, K4, H;  // raw = fixed (checked normal or zero)
};

// The translated program's operations (clamps included), for the registers left behind.
inline v4u exact_l(const Consts &c, v4u n_raw) {
    const v4u n = vfix(n_raw);
    return vmaddn(vmaddn(vmuln(c.M0, vsplat(n[0])), c.M1, vsplat(n[1])), c.M2, vsplat(n[2]));
}
inline v4u exact_c(v4u l) { return vmax(l, vsplat(0u)); }

// Specular: 0x0418 (w = c^16 in the third and fourth terms); otherwise 0x0b48 (c.z and c.w).
template <bool Specular>
__attribute__((noinline)) inline bool vertices(const std::uint8_t *mem, std::uint32_t base, std::uint32_t count, const Consts &c, v4u *out) {
    const FlushToZero flush;
    const v4f M0 = (v4f)c.M0, M1 = (v4f)c.M1, M2 = (v4f)c.M2, K0 = (v4f)c.K0, K1 = (v4f)c.K1, K2 = (v4f)c.K2, K3 = (v4f)c.K3,
              K4 = (v4f)c.K4, H = (v4f)c.H;
    v4f bad = {0.0f, 0.0f, 0.0f, 0.0f};
    for (std::uint32_t j = 0; j < count; ++j) {
        const v4f n = (v4f)qload(mem, base + 128u + j);
        const v4f l = ((M0 * n[0]) + (M1 * n[1])) + (M2 * n[2]);
        const v4f cl = max0(l);
        v4f t = cl, w = {0.0f, 0.0f, 0.0f, 0.0f};
        if constexpr (Specular) {
            const v4f c2 = cl * cl, c4 = c2 * c2, c8 = c4 * c4;
            w = c8 * c8;
            t = w;
        }
        const v4f col = (((K0 + K1 * cl[0]) + K2 * cl[1]) + K3 * t[2]) + K4 * t[3];
        bad += (l * 0.0f + w * 0.0f) + col * 0.0f;
        out[j] = vftoi((v4u)min_keep(max0(col), H), 0);
    }
    return !any_nan(bad);
}

template <bool Specular>
inline bool run(ps2::Vu0Regs &r, std::uint8_t *mem, StatsLoop &st) {
    ++st.calls;
    const std::uint32_t base = r.vi[2];
    const std::uint32_t count = count_to_zero(mem, base, kMaxVertices);
    if (count == 0u) return ++st.shape, false;
    // 0x0418 keeps M in VF14..VF16 and K0..K4, H in VF17..VF22; 0x0b48 uses VF10..VF12 and VF13..VF18.
    v4u raw[9];
    for (std::uint32_t i = 0; i < 9u; ++i) {
        raw[i] = qload(mem, base + 201u + i);
        if (!normal_or_zero_v(raw[i])) return ++st.consts, false;
    }
    const Consts c{raw[0], raw[1], raw[2], raw[3], raw[4], raw[5], raw[6], raw[7], raw[8]};
    v4u out[kMaxVertices];
    if (!vertices<Specular>(mem, base, count, c, out)) return ++st.values, false;

    // The registers left behind (k = count): vertex k (colour), k + 1 (light), k + 2 (normal read).
    // None of those inputs is written by the program (the outputs end at B + 127 + k).
    const std::uint32_t k = count;
    const auto N = [&](std::uint32_t j) { return qload(mem, base + 128u + j); };
    const v4u vf2 = qload(mem, base);
    const v4u n_k2 = N(k + 2u);
    const v4u c_k = exact_c(exact_l(c, N(k)));
    const v4u l_k1 = exact_l(c, N(k + 1u));
    const v4u c_k1 = exact_c(l_k1);
    for (std::uint32_t j = 0; j < k; ++j) qstore(mem, base + 128u + j, out[j]);

    r.vi[2] = static_cast<std::uint16_t>(base + 1u);
    r.vi[3] = static_cast<std::uint16_t>(base + 131u + k);
    r.vi[4] = static_cast<std::uint16_t>(base + 128u + k);
    r.vi[9] = 0;
    vstore(r.vf[2], vf2);
    vstore(r.vf[3], n_k2);
    if constexpr (Specular) {
        // 0x0418: VF4 = VF5 = c[k + 1], VF6 = c[k + 1]^2, VF7 = c[k]^16, VF8 = colour[k] (before
        // the clamps), VF9 = the last output, ACC = the colour sum of vertex k without its last term.
        const v4u c2 = vmuln(c_k, c_k), c4 = vmuln(c2, c2), c8 = vmuln(c4, c4), c16 = vmuln(c8, c8);
        const v4u acc = vmaddn(vmaddn(vmaddn(c.K0, c.K1, vsplat(c_k[0])), c.K2, vsplat(c_k[1])), c.K3, vsplat(c16[2]));
        const v4u col_k = vmaddn(acc, c.K4, vsplat(c16[3]));
        vstore(r.vf[4], c_k1);
        vstore(r.vf[5], c_k1);
        vstore(r.vf[6], vmuln(c_k1, c_k1));
        vstore(r.vf[7], c16);
        vstore(r.vf[8], col_k);
        vstore(r.vf[9], out[k - 1u]);
        for (std::uint32_t i = 0; i < 9u; ++i) vstore(r.vf[14 + i], raw[i]);
        vstore(r.acc, acc);
        r.mac = gt4::vugen::mac_of_result(r.vf[8], 15u);
    } else {
        // 0x0b48: VF4 = l[k + 1], VF5 = c[k + 1], VF6 = colour[k], VF7 = max(colour[k], 0), VF8 = the
        // last output, ACC = the light of vertex k + 2 without its z term.
        const v4u col_k =
            vmaddn(vmaddn(vmaddn(vmaddn(c.K0, c.K1, vsplat(c_k[0])), c.K2, vsplat(c_k[1])), c.K3, vsplat(c_k[2])), c.K4, vsplat(c_k[3]));
        const v4u n2 = vfix(n_k2);
        const v4u acc = vmaddn(vmuln(c.M0, vsplat(n2[0])), c.M1, vsplat(n2[1]));
        vstore(r.vf[4], l_k1);
        vstore(r.vf[5], c_k1);
        vstore(r.vf[6], col_k);
        vstore(r.vf[7], vmax(col_k, vsplat(0u)));
        vstore(r.vf[8], out[k - 1u]);
        for (std::uint32_t i = 0; i < 9u; ++i) vstore(r.vf[10 + i], raw[i]);
        vstore(r.acc, acc);
        r.mac = gt4::vugen::mac_of_result(r.acc, 15u);
    }
    ++st.native;
    st.vertices += k;
    ps2::vu::interpret(1, (static_cast<std::uint32_t>(r.vi[15]) * 8u) & 16383u);  // JR VI15
    return true;
}

}  // namespace detaillight

inline bool run_0418(ps2::Vu0Regs &r, std::uint8_t *mem) { return detaillight::run<true>(r, mem, g_stats_0418); }
inline bool run_0b48(ps2::Vu0Regs &r, std::uint8_t *mem) { return detaillight::run<false>(r, mem, g_stats_0b48); }

// ---------------------------------------------------------------------------------------------
// Program key 89b84d28372f6172, entry 0x1508: colour of a vertex list from integer colours (run EP:
// 1.0%). Reads and writes VU memory only; ends with JR VI15.
//     mem[B + 128 + j] = ftoi0(min(max(K + itof0(C[j]) * S, 0), H))
// with C[j] = mem[B + 128 + j], S = mem[B + 201], H = mem[B + 202], K = mem[B + 203] (per lane).
// The loop runs while VI9 (2 * count) stays above zero; four colours are read ahead.
constexpr std::uint64_t kKey1508 = 0x89b84d28372f6172ull;
constexpr std::uint32_t kEntry1508 = 0x1508u;
inline StatsLoop g_stats_1508;

namespace detail1508 {

using namespace detailloops;

constexpr std::uint32_t kMaxVertices = 128;

__attribute__((noinline)) inline bool vertices(const std::uint8_t *mem, std::uint32_t base, std::uint32_t count, v4u S_, v4u H_, v4u K_,
                                               v4u *out) {
    const FlushToZero flush;
    const v4f S = (v4f)S_, H = (v4f)H_, K = (v4f)K_;
    v4f bad = {0.0f, 0.0f, 0.0f, 0.0f};
    for (std::uint32_t j = 0; j < count; ++j) {
        const v4f f = (v4f)vitof(qload(mem, base + 128u + j), 0);
        const v4f g = K + f * S;
        bad += g * 0.0f;
        out[j] = vftoi((v4u)min_keep(max0(g), H), 0);
    }
    return !any_nan(bad);
}

}  // namespace detail1508

inline bool run_1508(ps2::Vu0Regs &r, std::uint8_t *mem) {
    using namespace detail1508;
    StatsLoop &st = g_stats_1508;
    ++st.calls;
    const std::uint32_t base = r.vi[2];
    // IBGTZ: the loop ends when VI9 is not above zero as a signed number.
    const std::uint32_t twice = (2u * ilw_x(mem, base + 192u)) & 0xFFFFu;
    const std::uint32_t count = twice / 2u;
    if (count == 0u || twice >= 0x8000u || count > kMaxVertices) return ++st.shape, false;
    const v4u S = qload(mem, base + 201u), H = qload(mem, base + 202u), K = qload(mem, base + 203u);
    if (!normal_or_zero_v(S) || !normal_or_zero_v(H) || !normal_or_zero_v(K)) return ++st.consts, false;
    v4u out[kMaxVertices];
    if (!vertices(mem, base, count, S, H, K, out)) return ++st.values, false;

    // Registers left behind (k = count): colours k .. k + 3 were read, k + 3 converted. None of
    // them is written by the program.
    const std::uint32_t k = count;
    const auto C = [&](std::uint32_t j) { return qload(mem, base + 128u + j); };
    const auto g_of = [&](std::uint32_t j) { return vmaddn(K, vfix(vitof(C(j), 0)), S); };
    const v4u c_k3 = C(k + 3u);
    const v4u g_k2 = g_of(k + 2u);
    const v4u h_k1 = vmax(g_of(k + 1u), vsplat(0u));
    const v4u m_k = vmin(vmax(g_of(k), vsplat(0u)), H);
    const v4u vf2 = qload(mem, base), vf13 = C(3u);
    for (std::uint32_t j = 0; j < k; ++j) qstore(mem, base + 128u + j, out[j]);
    vstore(r.vf[2], vf2);
    vstore(r.vf[3], c_k3);
    vstore(r.vf[4], vitof(c_k3, 0));
    vstore(r.vf[5], g_k2);
    vstore(r.vf[6], h_k1);
    vstore(r.vf[7], m_k);
    vstore(r.vf[8], out[k - 1u]);
    vstore(r.vf[10], S);
    vstore(r.vf[11], H);
    vstore(r.vf[12], K);
    vstore(r.vf[13], vf13);
    vstore(r.acc, K);
    r.mac = gt4::vugen::mac_of_result(r.vf[5], 15u);
    r.vi[2] = static_cast<std::uint16_t>(base + 1u);
    r.vi[4] = static_cast<std::uint16_t>(base + 132u + k);
    r.vi[6] = static_cast<std::uint16_t>(base + 128u + k);
    r.vi[9] = 0;
    ++st.native;
    st.vertices += k;
    ps2::vu::interpret(1, (static_cast<std::uint32_t>(r.vi[15]) * 8u) & 16383u);  // JR VI15
    return true;
}

// ---------------------------------------------------------------------------------------------
// Integer to float conversion of a vertex list, two loops (run EP together: 2.8% of the VU thread).
// Both are entered with a branch whose delay slot adds to VI1, and end with JR VI1 whose delay slot
// sets VI2 to VIF TOP. The translated program's own conversions are used (vitof, vmuln); there is
// nothing to fall back from except the shape.
//   0x1058 (key 19f8161fef7afdba, VI1 += 10, loop at 0x1908):
//     mem[B + j].xyz = itof0(P[j]);  mem[B + 64 + j].xyz = itof0(N[j]) * I   (I = 0x3C010204)
//   0x0b08 (key 10f5c9ea39c2c7ca) and 0x03d8 (key 752f5f48e391e2dd), VI1 += 8, loop at 0x1878:
//     mem[B + j].xyz = itof0(P[j]);  mem[B + 64 + j].xy = itof12(T[j]);  mem[B + 128 + j].xyz = itof0(C[j]) * I
// Up to 64 vertices every input is read before it is overwritten; the reads for the registers left
// behind (vertex k) come after the writes, as in the program.
constexpr std::uint64_t kKey1058 = 0x19f8161fef7afdbaull;
constexpr std::uint32_t kEntry1058 = 0x1058u;
constexpr std::uint64_t kKey0b08 = 0x10f5c9ea39c2c7caull;
constexpr std::uint32_t kEntry0b08 = 0x0b08u;
constexpr std::uint64_t kKey03d8 = 0x752f5f48e391e2ddull;
constexpr std::uint32_t kEntry03d8 = 0x03d8u;
inline StatsLoop g_stats_itof;

namespace detailitof {

using namespace detailloops;

constexpr std::uint32_t kScale = 0x3C010204u;  // the I register both loops load
constexpr v4u kXYZ = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u};

inline void store_lanes(std::uint8_t *mem, std::uint32_t index, v4u v, v4u lanes) { qstore(mem, index, vsel(qload(mem, index), v, lanes)); }

}  // namespace detailitof

inline bool run_1058(ps2::Vu0Regs &r, std::uint8_t *mem) {
    using namespace detailitof;
    StatsLoop &st = g_stats_itof;
    ++st.calls;
    const std::uint32_t base = r.vi[2];
    const std::uint32_t count = count_to_zero(mem, base, 64u);
    if (count == 0u) return ++st.shape, false;
    const v4u scale = vfix(vsplat(kScale));
    v4u pos[64], nrm[64];
    for (std::uint32_t j = 0; j < count; ++j) {
        pos[j] = vitof(qload(mem, base + j), 0);
        nrm[j] = vmuln(vfix(vitof(qload(mem, base + 64u + j), 0)), scale);
    }
    for (std::uint32_t j = 0; j < count; ++j) {
        store_lanes(mem, base + j, pos[j], kXYZ);
        store_lanes(mem, base + 64u + j, nrm[j], kXYZ);
    }
    const std::uint32_t k = count;
    const v4u p_k = qload(mem, base + k), n_k = qload(mem, base + 64u + k), n_k1 = qload(mem, base + 65u + k);
    vstore(r.vf[1], p_k);
    vstore(r.vf[2], n_k1);
    vstore(r.vf[3], vitof(p_k, 0));
    vstore(r.vf[4], vitof(n_k, 0));
    vstore(r.vf[5], nrm[k - 1u]);
    r.i = kScale;
    r.mac = gt4::vugen::mac_of_result(r.vf[5], 15u);
    r.vi[1] = static_cast<std::uint16_t>(r.vi[1] + 10u);
    r.vi[3] = static_cast<std::uint16_t>(base + 64u + k);
    r.vi[9] = 0;
    r.vi[2] = static_cast<std::uint16_t>(ps2::vu::top());  // delay slot of JR VI1
    ++st.native;
    st.vertices += k;
    ps2::vu::interpret(1, (static_cast<std::uint32_t>(r.vi[1]) * 8u) & 16383u);
    return true;
}

inline bool run_1878(ps2::Vu0Regs &r, std::uint8_t *mem) {
    using namespace detailitof;
    StatsLoop &st = g_stats_itof;
    ++st.calls;
    const std::uint32_t base = r.vi[2];
    const std::uint32_t count = count_to_zero(mem, base, 64u);
    if (count == 0u) return ++st.shape, false;
    const v4u scale = vfix(vsplat(kScale));
    v4u pos[64], st12[64], col[64];
    for (std::uint32_t j = 0; j < count; ++j) {
        pos[j] = vitof(qload(mem, base + j), 0);
        st12[j] = vitof(qload(mem, base + 64u + j), 12);
        col[j] = vmuln(vfix(vitof(qload(mem, base + 128u + j), 0)), scale);
    }
    for (std::uint32_t j = 0; j < count; ++j) {
        store_lanes(mem, base + j, pos[j], kXYZ);
        store_lanes(mem, base + 64u + j, st12[j], kXY);
        store_lanes(mem, base + 128u + j, col[j], kXYZ);
    }
    const std::uint32_t k = count;
    const v4u p_k = qload(mem, base + k), t_k = qload(mem, base + 64u + k), c_k = qload(mem, base + 128u + k);
    vstore(r.vf[1], p_k);
    vstore(r.vf[2], t_k);
    vstore(r.vf[3], c_k);
    vstore(r.vf[4], vitof(p_k, 0));
    vstore(r.vf[5], vitof(t_k, 12));
    vstore(r.vf[6], vitof(c_k, 0));
    vstore(r.vf[7], col[k - 1u]);
    r.i = kScale;
    r.mac = gt4::vugen::mac_of_result(r.vf[7], 15u);
    r.vi[1] = static_cast<std::uint16_t>(r.vi[1] + 8u);
    r.vi[3] = static_cast<std::uint16_t>(base + 64u + k);
    r.vi[4] = static_cast<std::uint16_t>(base + 128u + k);
    r.vi[9] = 0;
    r.vi[2] = static_cast<std::uint16_t>(ps2::vu::top());  // delay slot of JR VI1
    ++st.native;
    st.vertices += k;
    ps2::vu::interpret(1, (static_cast<std::uint32_t>(r.vi[1]) * 8u) & 16383u);
    return true;
}
inline bool run_0b08(ps2::Vu0Regs &r, std::uint8_t *mem) { return run_1878(r, mem); }
inline bool run_03d8(ps2::Vu0Regs &r, std::uint8_t *mem) { return run_1878(r, mem); }

}  // namespace gt4::vunative
