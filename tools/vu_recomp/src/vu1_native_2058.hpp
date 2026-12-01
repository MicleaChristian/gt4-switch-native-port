// NX-2026-11-28-DO: hand-written replacement of one translated VU1 program, the first piece of
// the native geometry work.
//
// Program key 7c1969f9a38c9e08, entry 0x2058 (GT4 NTSC-U v2.00): the unclipped textured triangle
// strip path, the most expensive VU1 program of the car select screen. The translated form
// (private/switch-vu1-gen, vu1_7C1969F9A38C9E08) keeps the VU's pipeline: 82 instructions with
// three vertices in flight, every operation followed by the PS2 float clamp (vfix), MAC flags
// and their four-instruction delay, and every register stored as it changes. This file states
// what the program does per vertex and does only that.
//
// What the program does. B is VI2 at entry, N the number of vertices, O = B + 241.
//   input   V[0] = VF2 at entry, V[k] = mem[B + k - 1]          position (x, y, z)
//           ST[k] = mem[B + 63 + k] (x, y)                       texture coordinate
//           C[k] = mem[B + 127 + k]                              colour, copied as it is
//           mem[B + 63] word 3 = number of strips; mem[B + 64 + s] word 3 = 3 * triangles of strip s
//           mem[B + 191] = GIF tag
//   consts  VF28..VF31 matrix, VF24 upper limit, VF25 scale, VF26 offset
//   output  mem[O] = GIF tag, then per vertex three qwords: STQ, colour, XYZ
//     p = VF28 * x + VF29 * y + VF30 * z + VF31
//     Q = 1 / p.w
//     s = min(p, VF24) * Q
//     XYZ = ftoi4(s * VF25 + offset)
//     STQ = (ST.x, ST.y, 1, 0) * Q
//   offset is VF26, or VF26 with 2048 added to w (which becomes the GS "no drawing kick" bit after
//   ftoi4) for the first two vertices of a strip and for a triangle that faces away. Facing is
//   the z of the cross product of the two edges of the triangle in s; the edge order alternates
//   with the vertex's position in the strip.
//   The program ends with XGKICK of VI14 (when not zero) and of O.
//
// Exactness. The result must be the translated program's result bit for bit: packets, VU memory
// and every register (the harness tools/emu-debug/vu1replay compares all three on calls captured
// on the console). Two things make that possible without the clamps:
//   - the vertex loop runs with flush-to-zero on, and adds every arithmetic result times zero
//     into a detector that turns into NaN when any result was infinite or NaN. When every result
//     was finite, no clamp of the translated program would have changed a value. Otherwise the
//     routine reports failure before it changed any register, and the caller runs the translated
//     program (which rewrites the same output qwords);
//   - the register values the program leaves behind come from the vertices after the last one
//     (the pipeline reads ahead by three). Those few are computed with the translated program's
//     own operations, clamps included, because the data read there is not vertex data.
// Shapes the routine does not take (strip record not a multiple of 3, more than 64 vertices,
// output past the end of VU memory, constants that are not normal numbers, VF0 not (0,0,0,1))
// go to the translated program as well.
// One known difference of the loop from the clamps: a result that is the smallest normal number
// only after rounding (about 1.2e-38) is flushed to zero on the Switch's CPU and kept by the
// clamp. Screen coordinates do not come near that.
#pragma once

#include "vu_recomp_contract.hpp"

#include "ps2/fpu.hpp"

#include <cstdint>
#include <cstring>
#if defined(__SSE2__)
#include <xmmintrin.h>
#endif

namespace gt4::vunative {

struct Stats2058 {
    unsigned long long calls = 0, native = 0, shape = 0, consts = 0, values = 0, vertices = 0;
    unsigned long long skipped = 0;  // NX-2026-12-01-FZ: calls whose vertex loop did not run
};
inline Stats2058 g_stats_2058;

// NX-2026-12-01-FT, native 3D path (native/hw_gs/frontend/hw_strip3d.hpp): when set, run_2058 offers the call's
// input here instead of kicking the packet it built. `first` is vertex 0 (VF2 at entry), `registers` holds
// VF24, VF25, VF26, VF28, VF29, VF30, VF31 as the program received them, `tag` is the GIF tag of the packet and
// `output` the first of the program's three quadwords a vertex. Returning true means the sink has sent the strip
// on its own way and the packet is not kicked; false leaves everything as it was.
inline bool (*g_strip_sink)(const std::uint8_t *vu_memory, std::uint32_t base, const std::uint32_t first[4],
                            std::uint32_t vertices, std::uint32_t strips, const std::uint32_t registers[7][4],
                            const std::uint8_t *tag, const std::uint8_t *output) = nullptr;

// NX-2026-12-01-FZ, native 3D path, slice G2: the strip is taken before the vertex loop runs, so the loop need
// not run at all. g_strip_take gets what g_strip_sink gets except the output, and returns 0 (not taken: the
// call goes on as without it) or a token. With a token the program's packet is not kicked; g_strip_kick is
// called in its place, after the kick of VI14. Bit 31 of the token asks for the vertex loop to run all the
// same (to check the taker's arithmetic against it); g_strip_kick then gets the program's output, else null.
// Without bit 31 only the registers the program leaves behind are computed (the last three vertices of the
// last strip); the output quadwords in VU memory are not written, and a value that is not finite in an earlier
// vertex is no longer noticed (the translated program would have clamped it).
inline std::uint32_t (*g_strip_take)(const std::uint8_t *vu_memory, std::uint32_t base, const std::uint32_t first[4],
                                     std::uint32_t vertices, std::uint32_t strips, const std::uint32_t registers[7][4],
                                     const std::uint8_t *tag, std::uint32_t kind) = nullptr;
// `kind` (NX-2026-12-01-GB): 0 = this program, 1 = the program with clipping (vu1_native_27a8.hpp), whose taker
// must clip the strip itself. For kind 1 a token never has bit 31.
inline void (*g_strip_kick)(std::uint32_t token, const std::uint8_t *tag, const std::uint8_t *output) = nullptr;

constexpr std::uint64_t kKey2058 = 0x7c1969f9a38c9e08ull;
constexpr std::uint32_t kEntry2058 = 0x2058u;

namespace detail2058 {

using ps2::Reg128;
using ps2::Vu0Regs;
using namespace ps2::vuops;

constexpr std::uint32_t kMaxVertices = 64;  // the program's buffers hold 64 (ST and colour areas)

struct FlushToZero {
#if defined(__aarch64__)
    std::uint64_t old = 0;
    FlushToZero() {
        __asm__ volatile("mrs %0, fpcr" : "=r"(old));
        const std::uint64_t now = old | (1ull << 24);
        __asm__ volatile("msr fpcr, %0" : : "r"(now));
    }
    ~FlushToZero() { __asm__ volatile("msr fpcr, %0" : : "r"(old)); }
#elif defined(__SSE2__)
    unsigned old = 0;
    FlushToZero() {
        old = _mm_getcsr();
        _mm_setcsr(old | 0x8040u);  // flush to zero, denormals are zero
    }
    ~FlushToZero() { _mm_setcsr(old); }
#endif
};

inline bool normal_or_zero(std::uint32_t x) {
    const std::uint32_t e = x & 0x7F800000u;
    return e != 0x7F800000u && (e != 0u || (x & 0x7FFFFFFFu) == 0u);
}
inline bool normal_or_zero(const Reg128 &r) {
    return normal_or_zero(r.w[0]) && normal_or_zero(r.w[1]) && normal_or_zero(r.w[2]) && normal_or_zero(r.w[3]);
}
inline std::uint16_t word3_u16(const std::uint8_t *mem, std::uint32_t index) {
    std::uint16_t v;
    std::memcpy(&v, mem + index * 16u + 12u, 2);
    return v;
}
inline v4u load_q(const std::uint8_t *mem, std::uint32_t index) {
    v4u v;
    std::memcpy(&v, mem + index * 16u, 16);
    return v;
}
inline void store_q(std::uint8_t *mem, std::uint32_t index, v4u v) { std::memcpy(mem + index * 16u, &v, 16); }

struct Consts {
    v4f m0, m1, m2, m3, limit, scale, offset_draw, offset_hold;
    v4u no_limit;  // lanes where VF24 holds the 0x7FFFFFFF pattern: the minimum is always p
    v4u st_zw;  // (-, -, VF0.w, VF0.x): the lanes of VF9 the texture coordinate does not replace
    std::uint32_t one;
};

// The vertex loop. Returns false when a result was not finite. `s` receives min(p, limit) * Q of
// every vertex, `flags_last` the MAC bits (0x20 sign of z, 0x02 z zero) of the last facing test.
__attribute__((noinline)) inline bool vertices(const Vu0Regs &r, std::uint8_t *mem, const Consts &c, std::uint32_t base,
                                              std::uint32_t strips, v4f *s, std::uint32_t &flags_last) {
    const FlushToZero flush;
    const std::uint32_t out = base + 241u;
    v4f bad = {0.0f, 0.0f, 0.0f, 0.0f};
    float bad_z = 0.0f;
    std::uint32_t k = 0;
    std::uint32_t flags = 0;
    for (std::uint32_t strip = 0; strip < strips; ++strip) {
        const std::uint32_t count = word3_u16(mem, base + 64u + strip) / 3u + 2u;
        for (std::uint32_t j = 0; j < count; ++j, ++k) {
            const v4f v = (v4f)(k == 0 ? vload(r.vf[2]) : load_q(mem, base + k - 1u));
            v4f p = c.m0 * v[0];
            p = p + c.m1 * v[1];
            p = p + c.m2 * v[2];
            p = p + c.m3;
            bad += p * 0.0f;
            const v4u le = (v4u)(p <= c.limit) | c.no_limit;
            const v4f clamped = (v4f)(((v4u)p & le) | ((v4u)c.limit & ~le));
            const float q = fin(ps2::fp::div(c.one, ((v4u)p)[3]).value);
            const v4f sk = clamped * q;
            s[k] = sk;
            const v4f t = sk * c.scale;
            bool hold = true;
            if (j >= 2u) {
                const v4f older = s[k - 2] - s[k - 1], newer = s[k - 1] - sk;
                // VF16 and VF15 of the translated program: (older, newer) at an even position,
                // (newer, older) at an odd one. z = VF16.x * VF15.y - VF15.x * VF16.y.
                const float a = (j & 1u) ? newer[0] * older[1] : older[0] * newer[1];
                const float b = (j & 1u) ? older[0] * newer[1] : newer[0] * older[1];
                const float z = a - b;
                bad_z += z * 0.0f;
                std::uint32_t zb;
                std::memcpy(&zb, &z, 4);
                flags = ((zb >> 31) ? 0x20u : 0u) | ((zb & 0x7F800000u) == 0u ? 0x02u : 0u);
                hold = flags != 0u;
            }
            const v4f u = t + (hold ? c.offset_hold : c.offset_draw);
            bad += u * 0.0f;
            const v4u st = vsel(c.st_zw, load_q(mem, base + 63u + k), v4u{0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u});
            const v4f stq = (v4f)st * q;
            bad += stq * 0.0f;
            const std::uint32_t o = out + 1u + 3u * k;
            store_q(mem, o, (v4u)stq);
            std::memcpy(mem + (o + 1u) * 16u, mem + (base + 127u + k) * 16u, 16);
            store_q(mem, o + 2u, vftoi((v4u)u, 4));
        }
    }
    flags_last = flags;
    const v4u nan = (v4u)(bad != bad);
    return !(nan[0] | nan[1] | nan[2] | nan[3]) && !(bad_z != bad_z);
}

// NX-2026-12-01-FZ: what vertices() leaves in `s` and `flags_last` for the last three vertices of the last
// strip, by the same operations, without the outputs. `first_of_last` is the index of the last strip's first
// vertex, `count_of_last` its number of vertices (at least 3), `total` the number of vertices of the call.
__attribute__((noinline)) inline bool vertices_tail(const Vu0Regs &r, const std::uint8_t *mem, const Consts &c, std::uint32_t base,
                                                   std::uint32_t first_of_last, std::uint32_t count_of_last, std::uint32_t total,
                                                   v4f *s, std::uint32_t &flags_last, v4u &last_xyz) {
    const FlushToZero flush;
    v4f bad = {0.0f, 0.0f, 0.0f, 0.0f};
    float bad_z = 0.0f;
    std::uint32_t flags = 0;
    for (std::uint32_t k = total - 3u; k < total; ++k) {
        const v4f v = (v4f)(k == 0 ? vload(r.vf[2]) : load_q(mem, base + k - 1u));
        v4f p = c.m0 * v[0];
        p = p + c.m1 * v[1];
        p = p + c.m2 * v[2];
        p = p + c.m3;
        bad += p * 0.0f;
        const v4u le = (v4u)(p <= c.limit) | c.no_limit;
        const v4f clamped = (v4f)(((v4u)p & le) | ((v4u)c.limit & ~le));
        const float q = fin(ps2::fp::div(c.one, ((v4u)p)[3]).value);
        const v4f sk = clamped * q;
        s[k] = sk;
        bad += sk * 0.0f;
    }
    {
        const std::uint32_t k = total - 1u, j = count_of_last - 1u;
        (void)first_of_last;
        const v4f older = s[k - 2] - s[k - 1], newer = s[k - 1] - s[k];
        const float a = (j & 1u) ? newer[0] * older[1] : older[0] * newer[1];
        const float b = (j & 1u) ? older[0] * newer[1] : newer[0] * older[1];
        const float z = a - b;
        bad_z += z * 0.0f;
        std::uint32_t zb;
        std::memcpy(&zb, &z, 4);
        flags = ((zb >> 31) ? 0x20u : 0u) | ((zb & 0x7F800000u) == 0u ? 0x02u : 0u);
        // The XYZ quadword the program writes for the last vertex (it reads it back into VF17).
        const v4f u = s[k] * c.scale + (flags != 0u ? c.offset_hold : c.offset_draw);
        bad += u * 0.0f;
        last_xyz = vftoi((v4u)u, 4);
    }
    flags_last = flags;
    const v4u nan = (v4u)(bad != bad);
    return !(nan[0] | nan[1] | nan[2] | nan[3]) && !(bad_z != bad_z);
}

}  // namespace detail2058

// Runs the program natively. Returns false, with no register changed, when the call has to go
// to the translated program instead.
inline bool run_2058(ps2::Vu0Regs &r, std::uint8_t *mem) {
    using namespace detail2058;
    Stats2058 &st = g_stats_2058;
    ++st.calls;
    const std::uint32_t base = r.vi[2];
    // Shape.
    if (base + 64u >= 1024u) return ++st.shape, false;
    const std::uint32_t strips = word3_u16(mem, base + 63u);
    if (strips == 0u || strips > 20u || base + 64u + strips >= 1024u) return ++st.shape, false;
    std::uint32_t total = 0, last_count = 0, last_first = 0;
    for (std::uint32_t i = 0; i < strips; ++i) {
        const std::uint32_t len = word3_u16(mem, base + 64u + i);
        if (len < 3u || len % 3u != 0u) return ++st.shape, false;
        last_first = total;
        last_count = len / 3u + 2u;
        total += last_count;
        if (total > kMaxVertices) return ++st.shape, false;
    }
    const std::uint32_t out = base + 241u;
    if (out + 1u + 3u * total > 1023u) return ++st.shape, false;
    // Constants: the clamp must leave them as they are.
    if (r.vf[0].w[0] != 0u || r.vf[0].w[1] != 0u || r.vf[0].w[2] != 0u || r.vf[0].w[3] != 0x3F800000u) return ++st.consts, false;
    for (const int i : {25, 26, 28, 29, 30, 31})
        if (!normal_or_zero(r.vf[i])) return ++st.consts, false;
    // VF24, the upper limit. The game stores 0x7FFFFFFF in the lanes it does not limit (car
    // select: x, y, z; w is limited to 100). The translated program compares as integers, where
    // that pattern is above every finite number, so the minimum is p. A positive pattern with
    // an all-ones exponent is taken as 'no limit'; a negative one goes to the translated program.
    v4u limit = vload(r.vf[24]), no_limit = v4u{0u, 0u, 0u, 0u};
    for (int i = 0; i < 4; ++i) {
        const std::uint32_t x = r.vf[24].w[i];
        if (normal_or_zero(x)) continue;
        if ((x & 0x7F800000u) != 0x7F800000u || (x & 0x80000000u)) return ++st.consts, false;
        limit[i] = 0u;
        no_limit[i] = 0xFFFFFFFFu;
    }
    const v4u n25 = vload(r.vf[25]), n26 = vload(r.vf[26]), n28 = vload(r.vf[28]), n29 = vload(r.vf[29]), n30 = vload(r.vf[30]),
              n31 = vload(r.vf[31]);
    const v4u raw24 = vload(r.vf[24]);
    // VF27 = VF26 with w + 2048 (instructions 0x2058 and 0x20E0).
    const v4u n27 = vsel(n26, vaddn(n26, vfix(vsplat(0x45000000u))), v4u{0u, 0u, 0u, 0xFFFFFFFFu});
    if (!normal_or_zero(n27[3])) return ++st.consts, false;
    const v4u zero_one = vload(r.vf[0]);
    Consts c;
    c.m0 = (v4f)n28;
    c.m1 = (v4f)n29;
    c.m2 = (v4f)n30;
    c.m3 = (v4f)n31;
    c.limit = (v4f)limit;
    c.no_limit = no_limit;
    c.scale = (v4f)n25;
    c.offset_draw = (v4f)n26;
    c.offset_hold = (v4f)n27;
    c.st_zw = v4u{0u, 0u, zero_one[3], zero_one[0]};
    c.one = r.vf[0].w[3];

    // NX-2026-12-01-FT: what the strip sink needs, taken before the registers change.
    std::uint32_t sink_first[4], sink_registers[7][4];
    std::memcpy(sink_first, r.vf[2].w, 16);
    {
        const int sources[7] = {24, 25, 26, 28, 29, 30, 31};
        for (int i = 0; i < 7; ++i) std::memcpy(sink_registers[i], r.vf[sources[i]].w, 16);
    }

    // NX-2026-12-01-FZ: offer the strip before the vertex loop.
    std::uint32_t token = 0;
    if (g_strip_take && g_strip_kick)
        token = g_strip_take(mem, base, sink_first, total, strips, sink_registers, mem + (base + 191u) * 16u, 0u);
    const bool whole_loop = token == 0u || (token & 0x80000000u) != 0u;

    v4f s[kMaxVertices];
    std::uint32_t flags_last = 0;
    v4u last_xyz = v4u{0u, 0u, 0u, 0u};
    if (whole_loop) {
        if (!vertices(r, mem, c, base, strips, s, flags_last)) return ++st.values, false;
    } else {
        if (!vertices_tail(r, mem, c, base, last_first, last_count, total, s, flags_last, last_xyz)) return ++st.values, false;
        ++st.skipped;
    }

    // The registers the program leaves behind. N = total; the pipeline had vertex N scaled,
    // vertex N + 1 transformed and vertex N + 2 loaded when it stopped. The translated program's
    // own operations are used here (see the head of the file).
    const std::uint32_t n = total;
    const auto position = [&](std::uint32_t k) { return load_q(mem, base + k - 1u); };
    const auto transform = [&](v4u raw) {
        const v4u v = vfix(raw);
        v4u acc = vmuln(n28, vsplat(v[0]));
        acc = vmaddn(acc, n29, vsplat(v[1]));
        acc = vmaddn(acc, n30, vsplat(v[2]));
        return vaddn(acc, n31);
    };
    const auto st_of = [&](std::uint32_t k) {
        return vsel(c.st_zw, load_q(mem, base + 63u + k), v4u{0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u});
    };
    const v4u p_n = transform(position(n));
    const v4u clamped_n = vmin(p_n, raw24);
    const ps2::fp::Result q_n = ps2::fp::div(c.one, p_n[3]);
    const v4u qv_n = vfix(vsplat(q_n.value));
    const v4u s_n = vmuln(vfix(clamped_n), qv_n);
    const v4u t_n = vmuln(s_n, n25);
    const v4u stq_n = vmuln(vfix(st_of(n)), qv_n);
    const v4u p_n1 = transform(position(n + 1u));
    const v4u clamped_n1 = vmin(p_n1, raw24);
    const ps2::fp::Result q_n1 = ps2::fp::div(c.one, p_n1[3]);
    const v4u v_n2 = position(n + 2u);
    const v4u acc = vmuln(n28, vsplat(vfix(v_n2)[0]));
    // In the last strip: VF5 is s of the last odd position, VF16 = s[odd - 1] - s[odd],
    // VF15 = s[even - 1] - s[even] for the last even position.
    const std::uint32_t last = last_count - 1u;
    const std::uint32_t odd = last_first + ((last & 1u) ? last : last - 1u);
    const std::uint32_t even = last_first + ((last & 1u) ? last - 1u : last);

    vstore(r.vf[2], v_n2);
    vstore(r.vf[3], p_n1);
    vstore(r.vf[4], s_n);
    vstore(r.vf[5], (v4u)s[odd]);
    vstore(r.vf[6], clamped_n1);
    vstore(r.vf[8], t_n);
    vstore(r.vf[9], st_of(n + 1u));
    vstore(r.vf[10], stq_n);
    vstore(r.vf[11], load_q(mem, base + 127u + n));
    vstore(r.vf[15], vsubn((v4u)s[even - 1u], (v4u)s[even]));
    vstore(r.vf[16], vsubn((v4u)s[odd - 1u], (v4u)s[odd]));
    vstore(r.vf[17], whole_loop ? load_q(mem, out + 3u * n) : last_xyz);
    vstore(r.vf[18], vaddn(v4u{0u, 0u, 0u, 0x3F800000u}, vfix(vsplat(0xFFFFFFFFu))));
    vstore(r.vf[22], load_q(mem, base + 191u));
    vstore(r.vf[27], n27);
    vstore(r.acc, acc);
    r.q = q_n1.value;
    r.status = (r.status & ~0x30u) | (q_n1.invalid ? 0x20u : 0u);
    r.i = 0x45000000u;
    r.mac = gt4::vugen::mac_of_result(r.acc, 15u);
    r.vi[1] = static_cast<std::uint16_t>(flags_last);
    r.vi[2] = static_cast<std::uint16_t>(base + n + 2u);
    r.vi[3] = static_cast<std::uint16_t>(base + 63u + n + 2u);
    r.vi[4] = static_cast<std::uint16_t>(base + 127u + n + 1u);
    r.vi[5] = static_cast<std::uint16_t>(base + 64u + strips);
    r.vi[6] = static_cast<std::uint16_t>(out + 1u + 3u * n);
    r.vi[7] = static_cast<std::uint16_t>(out);
    r.vi[8] = static_cast<std::uint16_t>(out + 1u + 3u * n - 4u);  // end mark of the last strip: its start + record + 2
    r.vi[9] = 0;
    r.vi[10] = 34;
    r.vi[11] = 0;
    r.tpc = 8912u;
    store_q(mem, out, load_q(mem, base + 191u));
    if (r.vi[14] != 0) ps2::vu::kick(1, r.vi[14]);
    if (token != 0u)
        g_strip_kick(token, mem + out * 16u, whole_loop ? mem + (out + 1u) * 16u : nullptr);
    else if (!(g_strip_sink && g_strip_sink(mem, base, sink_first, total, strips, sink_registers, mem + out * 16u, mem + (out + 1u) * 16u)))
        ps2::vu::kick(1, out);
    ++st.native;
    st.vertices += n;
    return true;
}

}  // namespace gt4::vunative
