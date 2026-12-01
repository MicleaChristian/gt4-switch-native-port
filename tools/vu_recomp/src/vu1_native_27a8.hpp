// NX-2026-11-28-EA: hand-written fast path of a second translated VU1 program.
//
// Program key 936075ffbe07f724, entry 0x27a8 (GT4 NTSC-U v2.00): the textured triangle strip
// path with clipping, the most expensive VU1 program of a race (run DZ: 16 to 22% of the VU
// thread, which had no idle time left). It is the program of vu1_native_2058.hpp (same buffers,
// same arithmetic per vertex; read that file first) with these differences:
//   - every transformed vertex goes through CLIP against its own w (six flags: x, y, z above
//     +|w| or below -|w|). For every triangle of a strip the flags of its three vertices are
//     looked at: all zero, the triangle is drawn as it is; all three outside the same plane, its
//     third vertex gets the "no drawing kick" offset; otherwise the program enters its clipper
//     (0x2E08 on, some 400 instructions);
//   - the "no drawing kick" offset is 3072 instead of 2048 and is added to w after the sum for
//     a triangle that faces away (VF8.w + VF9.w) instead of being part of the offset;
//   - STQ.w is VF9.w * Q, where VF9.w is 0 for the first vertex of the call and 3072 after;
//   - the output address is stored in the first word of VU memory qword 870 and kicked from
//     there (the clipper chains its own packets through that word).
// This file takes a call only when no triangle needs the clipper; it finds that out while it
// computes, before any register is changed, and hands every other call to the translated
// program. Exactness is argued and checked as in vu1_native_2058.hpp.
//
// NX-2026-11-29-EJ: calls in which a triangle needs the clipper are now taken too (when the
// clipper's VU memory, qwords 870 to 1023, lies outside what the call reads and writes). When
// vertices27 reports such a triangle, its output qwords are put back and two passes run:
//   - vertices27_all: the same arithmetic for every vertex with nothing decided (positions,
//     CLIP flags, s, the facing flags, texture coordinates and colours written), and the check
//     that every value is finite (both offsets included), so that a call it rejects has changed
//     nothing but qwords that are put back;
//   - decide27: the decisions in the program's order on the program's CLIP word, which the
//     clipper changes (after a triangle that faces away it holds the clipper's guard-band flags
//     of three vertices, and the next two triangles are tested against them), the XYZ qwords,
//     and for each triangle that needs it the clipper (vu1_native_clip.hpp) with the registers
//     the program has at 0x2E08. The registers that end in VU memory there (VI2..VI5, VI8..VI12
//     in qwords 871..873, VF16..VF18 in 874..876) are the program's own values at that point.
#pragma once

#include "vu1_native_2058.hpp"
#include "vu1_native_clip.hpp"  // NX-2026-11-29-EJ

namespace gt4::vunative {

struct Stats27a8 {
    unsigned long long calls = 0, native = 0, shape = 0, consts = 0, values = 0, clipper = 0, vertices = 0;
    // NX-2026-11-29-EJ: calls taken with the clipper (also counted in `native`); `clipper` now
    // counts the calls that needed the clipper and still went to the translated program.
    unsigned long long with_clipper = 0;
    unsigned long long skipped = 0;  // NX-2026-12-01-GB: calls handed to a taker that clips (no vertex work here)
};
inline Stats27a8 g_stats_27a8;

constexpr std::uint64_t kKey27a8 = 0x936075ffbe07f724ull;
constexpr std::uint32_t kEntry27a8 = 0x27a8u;

namespace detail27a8 {

using namespace detail2058;

constexpr std::uint32_t kChainQword = 870u;

struct Consts27 {
    v4f m0, m1, m2, m3, limit, scale, offset_draw, offset_hold;
    v4u no_limit;
    float hold;       // 3072
    std::uint32_t st_z;  // VF0.w
    std::uint32_t one;
};

struct Tail27 {
    std::uint32_t flags_last = 0;  // MAC bits of the last facing test
    std::uint32_t clip = 0;        // CLIP history after vertex N - 1
    std::uint32_t i10 = 0, i11 = 0, i12 = 0;
};

// 1: done. 0: a value was not finite. -1: a triangle needs the clipper.
__attribute__((noinline)) inline int vertices27(const Vu0Regs &r, std::uint8_t *mem, const Consts27 &c, std::uint32_t base,
                                               std::uint32_t strips, v4f *s, Tail27 &tail) {
    const FlushToZero flush;
    const std::uint32_t out = base + 241u;
    v4f bad = {0.0f, 0.0f, 0.0f, 0.0f};
    float bad_z = 0.0f;
    std::uint32_t k = 0;
    std::uint32_t flags = 0;
    std::uint32_t clip = r.clip;
    std::uint32_t i10 = r.vi[10], i11 = r.vi[11], i12 = r.vi[12];
    std::uint32_t f_prev1 = 0, f_prev2 = 0;  // CLIP flags of the two vertices before the current one
    for (std::uint32_t strip = 0; strip < strips; ++strip) {
        const std::uint32_t count = word3_u16(mem, base + 64u + strip) / 3u + 2u;
        for (std::uint32_t j = 0; j < count; ++j, ++k) {
            const v4f v = (v4f)(k == 0 ? vload(r.vf[2]) : load_q(mem, base + k - 1u));
            v4f p = c.m0 * v[0];
            p = p + c.m1 * v[1];
            p = p + c.m2 * v[2];
            p = p + c.m3;
            bad += p * 0.0f;
            // CLIP: x, y, z against +|w| and -|w|.
            const float w = p[3] < 0.0f ? -p[3] : p[3];
            const std::uint32_t f = (p[0] > w ? 1u : 0u) | (p[0] < -w ? 2u : 0u) | (p[1] > w ? 4u : 0u) | (p[1] < -w ? 8u : 0u) |
                                    (p[2] > w ? 16u : 0u) | (p[2] < -w ? 32u : 0u);
            clip = ((clip << 6) | f) & 0xFFFFFFu;
            const std::uint32_t pair = clip & 0xFFFu;
            bool rejected = false;
            // The program's own bookkeeping of the flags (VI10, VI11, VI12), kept for the
            // registers it leaves behind; the triangle test below uses the flags directly.
            if (k == 0u) i10 = pair;
            if (j == 1u) i11 = pair;
            if (j >= 2u) {
                if ((j & 1u) == 0u) {
                    i12 = i10;
                    i10 = pair;
                } else {
                    i12 = i11;
                    i11 = pair;
                }
                if ((f | f_prev1 | f_prev2) != 0u) {
                    if ((f & f_prev1 & f_prev2) == 0u) return -1;
                    rejected = true;  // all three outside one plane: not drawn (instruction 0x2A80)
                }
            } else if (j == 0u && k != 0u) {
                i10 = pair;  // the vertex after the last one of a strip (instruction 0x29D8)
            }
            f_prev2 = f_prev1;
            f_prev1 = f;

            const v4u le = (v4u)(p <= c.limit) | c.no_limit;
            const v4f clamped = (v4f)(((v4u)p & le) | ((v4u)c.limit & ~le));
            const float q = fin(ps2::fp::div(c.one, ((v4u)p)[3]).value);
            const v4f sk = clamped * q;
            s[k] = sk;
            const v4f t = sk * c.scale;
            v4f u = ((j < 2u || rejected) ? c.offset_hold : c.offset_draw) + t;
            if (j >= 2u) {
                const v4f older = s[k - 2] - s[k - 1], newer = s[k - 1] - sk;
                // VF17 and VF16 of the translated program: (older, newer) at an even position,
                // (newer, older) at an odd one. z = VF17.x * VF16.y - VF16.x * VF17.y.
                const float a = (j & 1u) ? newer[0] * older[1] : older[0] * newer[1];
                const float b = (j & 1u) ? older[0] * newer[1] : newer[0] * older[1];
                const float z = a - b;
                bad_z += z * 0.0f;
                std::uint32_t zb;
                std::memcpy(&zb, &z, 4);
                flags = ((zb >> 31) ? 0x20u : 0u) | ((zb & 0x7F800000u) == 0u ? 0x02u : 0u);
                if (flags != 0u) u[3] = u[3] + c.hold;
            }
            bad += u * 0.0f;
            v4u st = load_q(mem, base + 63u + k);
            st[2] = c.st_z;
            v4f stf = (v4f)st;
            stf[3] = k == 0u ? 0.0f : c.hold;
            const v4f stq = stf * q;
            bad += stq * 0.0f;
            const std::uint32_t o = out + 1u + 3u * k;
            store_q(mem, o, (v4u)stq);
            std::memcpy(mem + (o + 1u) * 16u, mem + (base + 127u + k) * 16u, 16);
            store_q(mem, o + 2u, vftoi((v4u)u, 4));
        }
    }
    tail.flags_last = flags;
    tail.clip = clip;
    tail.i10 = i10;
    tail.i11 = i11;
    tail.i12 = i12;
    const v4u nan = (v4u)(bad != bad);
    return (!(nan[0] | nan[1] | nan[2] | nan[3]) && !(bad_z != bad_z)) ? 1 : 0;
}

// NX-2026-11-29-EJ: what decide27 needs of every vertex besides `s`.
struct All27 {
    v4f t[kMaxVertices];               // s * VF25
    std::uint8_t f[kMaxVertices];      // CLIP flags against the vertex's own w
    std::uint8_t back[kMaxVertices];   // the facing test of the triangle ending here set a MAC bit
};

// NX-2026-11-29-EJ: vertices27's arithmetic for every vertex, without the decisions. Writes the
// texture coordinate and colour qwords and `s`; the XYZ qwords are decide27's. Returns false when
// a value was not finite, counting the XYZ sums with either offset and with the hold added to w.
__attribute__((noinline)) inline bool vertices27_all(const Vu0Regs &r, std::uint8_t *mem, const Consts27 &c, std::uint32_t base,
                                                    std::uint32_t strips, v4f *s, All27 &a) {
    const FlushToZero flush;
    const std::uint32_t out = base + 241u;
    v4f bad = {0.0f, 0.0f, 0.0f, 0.0f};
    float bad_z = 0.0f;
    std::uint32_t k = 0;
    for (std::uint32_t strip = 0; strip < strips; ++strip) {
        const std::uint32_t count = word3_u16(mem, base + 64u + strip) / 3u + 2u;
        for (std::uint32_t j = 0; j < count; ++j, ++k) {
            const v4f v = (v4f)(k == 0 ? vload(r.vf[2]) : load_q(mem, base + k - 1u));
            v4f p = c.m0 * v[0];
            p = p + c.m1 * v[1];
            p = p + c.m2 * v[2];
            p = p + c.m3;
            bad += p * 0.0f;
            const float w = p[3] < 0.0f ? -p[3] : p[3];
            a.f[k] = static_cast<std::uint8_t>((p[0] > w ? 1u : 0u) | (p[0] < -w ? 2u : 0u) | (p[1] > w ? 4u : 0u) | (p[1] < -w ? 8u : 0u) |
                                               (p[2] > w ? 16u : 0u) | (p[2] < -w ? 32u : 0u));
            const v4u le = (v4u)(p <= c.limit) | c.no_limit;
            const v4f clamped = (v4f)(((v4u)p & le) | ((v4u)c.limit & ~le));
            const float q = fin(ps2::fp::div(c.one, ((v4u)p)[3]).value);
            const v4f sk = clamped * q;
            s[k] = sk;
            const v4f t = sk * c.scale;
            a.t[k] = t;
            const v4f ud = c.offset_draw + t, uh = c.offset_hold + t;
            bad += ud * 0.0f;
            bad += uh * 0.0f;
            bad_z += (ud[3] + c.hold) * 0.0f;
            bad_z += (uh[3] + c.hold) * 0.0f;
            a.back[k] = 0;
            if (j >= 2u) {
                const v4f older = s[k - 2] - s[k - 1], newer = s[k - 1] - sk;
                const float x = (j & 1u) ? newer[0] * older[1] : older[0] * newer[1];
                const float y = (j & 1u) ? older[0] * newer[1] : newer[0] * older[1];
                const float z = x - y;
                bad_z += z * 0.0f;
                std::uint32_t zb;
                std::memcpy(&zb, &z, 4);
                a.back[k] = ((zb >> 31) != 0u || (zb & 0x7F800000u) == 0u) ? 1 : 0;
            }
            v4u st = load_q(mem, base + 63u + k);
            st[2] = c.st_z;
            v4f stf = (v4f)st;
            stf[3] = k == 0u ? 0.0f : c.hold;
            const v4f stq = stf * q;
            bad += stq * 0.0f;
            const std::uint32_t o = out + 1u + 3u * k;
            store_q(mem, o, (v4u)stq);
            std::memcpy(mem + (o + 1u) * 16u, mem + (base + 127u + k) * 16u, 16);
        }
    }
    const v4u nan = (v4u)(bad != bad);
    return !(nan[0] | nan[1] | nan[2] | nan[3]) && !(bad_z != bad_z);
}

// NX-2026-11-29-EJ: the triangle decisions, the XYZ qwords and the clipper, in the program's
// order. The CLIP word is the program's: every vertex's CLIP goes in as the program does it, and
// a clipper run leaves its own (vu1_native_clip.hpp). A triangle (its last vertex at strip
// position j >= 2) with a flag among the last three CLIP results is dropped when its three
// vertices share a flag (VI12 & VI10 & VI11 & 63 in the program, whose low six bits are always
// the loop's own CLIPs) and goes to the clipper otherwise, with the registers of 0x2E08:
//   VI2 = B + k + 2, VI3 = B + 64 + k, VI4 = B + 128 + k (positions, texture coordinates and
//   colours read so far), VI5 = B + 65 + strip, VI8 = O + 3 * (end of strip) - 3 (the output
//   address at which the strip ends), VI9 = strips left including this one, VI10..VI12 as kept
//   below, VI13 = 63, VI15 = 1313 at an even position and 1327 at an odd one (the return
//   address), VF16 and VF17 the two edges as in run_27a8's tail, VF18 the XYZ qword of vertex
//   k - 1, VF22 the GIF tag, VF27 the offset with the hold.
// After the clipper the vertex gets the hold offset unless the triangle fitted in the guard
// band (ACC = VF26 then), and the facing test of the triangle adds the hold to w as before.
__attribute__((noinline)) inline void decide27(Vu0Regs &r, std::uint8_t *mem, const Consts27 &c, std::uint32_t base, std::uint32_t strips,
                                             const v4f *s, const All27 &a, v4u n27, Tail27 &tail) {
    const std::uint32_t out = base + 241u;
    const v4u tag = load_q(mem, base + 191u);
    std::uint32_t clip = r.clip;
    std::uint32_t i10 = r.vi[10], i11 = r.vi[11], i12 = r.vi[12];
    v4u xyz_prev = {0u, 0u, 0u, 0u};
    std::uint32_t k = 0;
    for (std::uint32_t strip = 0; strip < strips; ++strip) {
        const std::uint32_t count = word3_u16(mem, base + 64u + strip) / 3u + 2u;
        const std::uint32_t end = k + count;
        for (std::uint32_t j = 0; j < count; ++j, ++k) {
            const std::uint32_t f = a.f[k];
            clip = ((clip << 6) | f) & 0xFFFFFFu;
            const std::uint32_t pair = clip & 0xFFFu;
            if (k == 0u) i10 = pair;
            if (j == 1u) i11 = pair;
            if (j >= 2u) {
                if ((j & 1u) == 0u) {
                    i12 = i10;
                    i10 = pair;
                } else {
                    i12 = i11;
                    i11 = pair;
                }
            } else if (j == 0u && k != 0u) {
                i10 = pair;
            }
            bool hold = j < 2u;
            if (j >= 2u && (clip & 0x3FFFFu) != 0u) {
                if ((f & a.f[k - 1] & a.f[k - 2]) != 0u) {
                    hold = true;
                } else {
                    r.vi[2] = static_cast<std::uint16_t>(base + k + 2u);
                    r.vi[3] = static_cast<std::uint16_t>(base + 64u + k);
                    r.vi[4] = static_cast<std::uint16_t>(base + 128u + k);
                    r.vi[5] = static_cast<std::uint16_t>(base + 65u + strip);
                    r.vi[8] = static_cast<std::uint16_t>(out + 3u * end - 3u);
                    r.vi[9] = static_cast<std::uint16_t>(strips - strip);
                    r.vi[10] = static_cast<std::uint16_t>(i10);
                    r.vi[11] = static_cast<std::uint16_t>(i11);
                    r.vi[12] = static_cast<std::uint16_t>(i12);
                    r.vi[13] = 63;
                    r.vi[15] = (j & 1u) ? 1327u : 1313u;
                    const v4u older = vsubn((v4u)s[k - 2], (v4u)s[k - 1]), newer = vsubn((v4u)s[k - 1], (v4u)s[k]);
                    vstore(r.vf[16], (j & 1u) ? older : newer);
                    vstore(r.vf[17], (j & 1u) ? newer : older);
                    vstore(r.vf[18], xyz_prev);
                    vstore(r.vf[22], tag);
                    vstore(r.vf[27], n27);
                    r.clip = clip;
                    int path = 0;
                    clip_2e08(r, mem, &path);
                    clip = r.clip;
                    hold = path != 0;
                }
            }
            v4f u = (hold ? c.offset_hold : c.offset_draw) + a.t[k];
            if (j >= 2u && a.back[k]) u[3] = u[3] + c.hold;
            const v4u xyz = vftoi((v4u)u, 4);
            store_q(mem, out + 3u + 3u * k, xyz);
            xyz_prev = xyz;
        }
    }
    tail.clip = clip;
    tail.i10 = i10;
    tail.i11 = i11;
    tail.i12 = i12;
}

}  // namespace detail27a8

// Runs the program natively. Returns false, with no register changed, when the call has to go
// to the translated program instead.
inline bool run_27a8(ps2::Vu0Regs &r, std::uint8_t *mem) {
    using namespace detail27a8;
    Stats27a8 &st = g_stats_27a8;
    ++st.calls;
    const std::uint32_t base = r.vi[2];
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
    // Qword 870 must lie outside what the call reads and writes.
    if ((kChainQword >= base && kChainQword <= base + 191u) || (kChainQword >= out && kChainQword <= out + 3u * total))
        return ++st.shape, false;
    if (r.vf[0].w[0] != 0u || r.vf[0].w[1] != 0u || r.vf[0].w[2] != 0u || r.vf[0].w[3] != 0x3F800000u) return ++st.consts, false;
    for (const int i : {25, 26, 28, 29, 30, 31})
        if (!normal_or_zero(r.vf[i])) return ++st.consts, false;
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
    const std::uint32_t kHoldBits = 0x45400000u;  // 3072, the program's I register
    const v4u entry_vf2 = vload(r.vf[2]);         // NX-2026-12-01-GB: vertex 0, for the check at the end
    // VF27 = VF26 with w + 3072 (instructions 0x27A8 and 0x2808).
    const v4u n27 = vsel(n26, vaddn(n26, vfix(vsplat(kHoldBits))), v4u{0u, 0u, 0u, 0xFFFFFFFFu});
    if (!normal_or_zero(n27[3])) return ++st.consts, false;
    const v4u zero_one = vload(r.vf[0]);
    Consts27 c;
    c.m0 = (v4f)n28;
    c.m1 = (v4f)n29;
    c.m2 = (v4f)n30;
    c.m3 = (v4f)n31;
    c.limit = (v4f)limit;
    c.no_limit = no_limit;
    c.scale = (v4f)n25;
    c.offset_draw = (v4f)n26;
    c.offset_hold = (v4f)n27;
    c.hold = 3072.0f;
    c.st_z = zero_one[3];
    c.one = r.vf[0].w[3];

    // NX-2026-12-01-GB, native 3D path, slice G3: a taker that clips the strip itself (the GPU) gets the call's
    // input, and nothing of the program runs: no vertex loop, no CLIP, no clipper. Of the registers the program
    // leaves behind only VI2 is set. Measured with tools/emu-debug/vu1replay (VU1LIVEIN=1) on two captures, 100
    // programs: across a program start (MSCAL) the game's VU1 programs read VF23 to VF26, VF28 to VF31 and VI2
    // from whatever ran before, and nothing else; this program changes none of the VF registers named.
    if (g_strip_take && g_strip_kick) {
        std::uint32_t take_first[4], take_registers[7][4];
        std::memcpy(take_first, r.vf[2].w, 16);
        const int sources[7] = {24, 25, 26, 28, 29, 30, 31};
        for (int i = 0; i < 7; ++i) std::memcpy(take_registers[i], r.vf[sources[i]].w, 16);
        const std::uint32_t token = g_strip_take(mem, base, take_first, total, strips, take_registers, mem + (base + 191u) * 16u, 1u);
        if (token != 0u) {
            r.vi[2] = static_cast<std::uint16_t>(base + total + 2u);
            if (r.vi[14] != 0) ps2::vu::kick(1, r.vi[14]);
            g_strip_kick(token & 0x7FFFFFFFu, mem + (base + 191u) * 16u, nullptr);
            ++st.native;
            ++st.skipped;
            st.vertices += total;
            return true;
        }
    }

    v4f s[kMaxVertices];
    Tail27 tail;
    // The output qwords are put back when the call goes to the translated program after all:
    // from the triangle that needs the clipper on, that program writes elsewhere, and VU memory
    // must end up as it leaves it.
    std::uint8_t saved[(1u + 3u * kMaxVertices) * 16u];
    const std::size_t saved_bytes = static_cast<std::size_t>(1u + 3u * total) * 16u;
    std::memcpy(saved, mem + out * 16u, saved_bytes);
    int done = vertices27(r, mem, c, base, strips, s, tail);
    bool with_clipper = false;  // NX-2026-11-29-EJ
    if (done < 0 && gt4_vu_native_clip && base + 192u < 870u && out + 3u * total < 870u) {
        // NX-2026-11-29-EJ: a triangle needs the clipper and the clipper's memory (qwords 870 to
        // 1023) is clear of this call's input and output. Nothing is changed when
        // vertices27_all finds a value that is not finite but qwords put back below.
        std::memcpy(mem + out * 16u, saved, saved_bytes);
        All27 all;
        if (vertices27_all(r, mem, c, base, strips, s, all)) {
            // The program sets I and qword 870 (output address, clipper packet 0) before its
            // loop; the clipper changes both.
            r.i = kHoldBits;
            const std::uint32_t words[2] = {out, 0u};
            std::memcpy(mem + kChainQword * 16u, words, 8);
            decide27(r, mem, c, base, strips, s, all, n27, tail);
            with_clipper = true;
            done = 1;
        } else {
            done = 0;
        }
    }
    if (done <= 0) {
        std::memcpy(mem + out * 16u, saved, saved_bytes);
        return done < 0 ? (++st.clipper, false) : (++st.values, false);
    }

    // The registers the program leaves behind, with the translated program's own operations.
    const std::uint32_t n = total;
    const auto position = [&](std::uint32_t k) { return load_q(mem, base + k - 1u); };
    const auto transform = [&](v4u raw) {
        const v4u v = vfix(raw);
        v4u acc = vmuln(n28, vsplat(v[0]));
        acc = vmaddn(acc, n29, vsplat(v[1]));
        acc = vmaddn(acc, n30, vsplat(v[2]));
        return vaddn(acc, n31);
    };
    const v4u hold_w = vaddn(v4u{0u, 0u, 0u, 0u}, vfix(vsplat(kHoldBits)));  // VF9.w after 0x2830
    const auto st_of = [&](std::uint32_t k) {
        v4u q = load_q(mem, base + 63u + k);
        q[2] = zero_one[3];
        q[3] = hold_w[3];
        return q;
    };
    const v4u p_n = transform(position(n));
    ps2::Reg128 p_n_reg;
    vstore(p_n_reg, p_n);
    const std::uint32_t clip_n = gt4::vugen::clip_result(tail.clip, p_n_reg, p_n_reg.w[3]);
    const v4u clamped_n = vmin(p_n, raw24);
    const ps2::fp::Result q_n = ps2::fp::div(c.one, p_n[3]);
    const v4u qv_n = vfix(vsplat(q_n.value));
    const v4u s_n = vmuln(vfix(clamped_n), qv_n);
    const v4u t_n = vmaddn(n27, s_n, n25);
    const v4u stq_n = vmuln(vfix(st_of(n)), qv_n);
    const v4u p_n1 = transform(position(n + 1u));
    const ps2::fp::Result q_n1 = ps2::fp::div(c.one, p_n1[3]);
    const v4u v_n2 = position(n + 2u);
    const std::uint32_t last = last_count - 1u;
    const std::uint32_t odd = last_first + ((last & 1u) ? last : last - 1u);
    const std::uint32_t even = last_first + ((last & 1u) ? last - 1u : last);

    vstore(r.vf[2], v_n2);
    vstore(r.vf[3], p_n1);
    vstore(r.vf[4], s_n);
    vstore(r.vf[5], (v4u)s[odd]);
    vstore(r.vf[6], clamped_n);
    vstore(r.vf[8], t_n);
    vstore(r.vf[9], st_of(n));  // one texture coordinate load fewer than in 0x2058
    vstore(r.vf[10], stq_n);
    vstore(r.vf[11], load_q(mem, base + 127u + n));
    vstore(r.vf[16], vsubn((v4u)s[even - 1u], (v4u)s[even]));
    vstore(r.vf[17], vsubn((v4u)s[odd - 1u], (v4u)s[odd]));
    vstore(r.vf[18], load_q(mem, out + 3u * n));
    vstore(r.vf[22], load_q(mem, base + 191u));
    vstore(r.vf[27], n27);
    vstore(r.acc, n27);
    r.q = q_n1.value;
    r.status = (r.status & ~0x30u) | (q_n1.invalid ? 0x20u : 0u);
    if (!with_clipper) r.i = kHoldBits;  // NX-2026-11-29-EJ: with the clipper, as it left I (0.5 once it wrote a packet)
    r.mac = gt4::vugen::mac_of_result(r.vf[8], 15u);
    r.clip = clip_n;
    r.vi[1] = static_cast<std::uint16_t>(out);
    r.vi[2] = static_cast<std::uint16_t>(base + n + 2u);
    r.vi[3] = static_cast<std::uint16_t>(base + 63u + n + 1u);
    r.vi[4] = static_cast<std::uint16_t>(base + 127u + n + 1u);
    r.vi[5] = static_cast<std::uint16_t>(base + 64u + strips);
    r.vi[6] = static_cast<std::uint16_t>(out + 1u + 3u * n);
    r.vi[7] = 34;
    r.vi[8] = static_cast<std::uint16_t>(out + 1u + 3u * n - 4u);
    r.vi[9] = 0;
    r.vi[10] = static_cast<std::uint16_t>(clip_n & 0xFFFu);
    r.vi[11] = static_cast<std::uint16_t>(tail.i11);
    r.vi[12] = static_cast<std::uint16_t>(tail.i12);
    r.vi[13] = 63;
    r.tpc = 10792u;
    store_q(mem, out, load_q(mem, base + 191u));
    if (!with_clipper) {  // NX-2026-11-29-EJ: written before the loop then, word 1 is the clipper's
        const std::uint32_t words[2] = {out, 0u};
        std::memcpy(mem + kChainQword * 16u, words, 8);
    }
    (void)tail.flags_last;
    // NX-2026-12-01-GB: the PC check of the taker's arithmetic (g_strip_sink is set by the replay tool only),
    // on calls without the clipper: there the output is the program's own vertices, one for one.
    if (g_strip_sink && !with_clipper) {
        std::uint32_t check_registers[7][4];
        const v4u raws[7] = {raw24, n25, n26, n28, n29, n30, n31};
        for (int i = 0; i < 7; ++i) std::memcpy(check_registers[i], &raws[i], 16);
        std::uint32_t check_first[4];
        std::memcpy(check_first, &entry_vf2, 16);
        g_strip_sink(mem, base, check_first, total, strips, check_registers, mem + out * 16u, mem + (out + 1u) * 16u);
    }
    if (r.vi[14] != 0) ps2::vu::kick(1, r.vi[14]);
    ps2::vu::kick(1, out);
    ++st.native;
    if (with_clipper) ++st.with_clipper;  // NX-2026-11-29-EJ
    st.vertices += n;
    return true;
}

// NX-2026-11-28-EC: the two strip programs as the game mostly calls them. Entries 0x1b88
// (key 8173ac7bca9d4be3) and 0x1c78 (key 53c6fd6da077a2c8) are four instructions in front of
// 0x2058 and 0x27a8: VI2 = VIF TOP, VF2 = mem[VI2], VI2 + 1, VI14 = 0, then the loop. Run EA,
// race: 30% of the time in VU1 programs between them. The four instructions are done here and
// the loop's routine is called; when that one does not take the call, the three registers are
// put back and the translated program runs from its own entry.
constexpr std::uint64_t kKey1b88 = 0x8173ac7bca9d4be3ull;
constexpr std::uint32_t kEntry1b88 = 0x1b88u;
constexpr std::uint64_t kKey1c78 = 0x53c6fd6da077a2c8ull;
constexpr std::uint32_t kEntry1c78 = 0x1c78u;

template <typename Loop>
inline bool run_with_top_prologue(ps2::Vu0Regs &r, std::uint8_t *mem, Loop loop) {
    const ps2::Reg128 saved_vf2 = r.vf[2];
    const std::uint16_t saved_vi2 = r.vi[2], saved_vi14 = r.vi[14];
    const std::uint16_t top = static_cast<std::uint16_t>(ps2::vu::top());
    std::memcpy(&r.vf[2], mem + (top & 1023u) * 16u, 16);
    r.vi[2] = static_cast<std::uint16_t>(top + 1u);
    r.vi[14] = 0;
    if (loop(r, mem)) return true;
    r.vf[2] = saved_vf2;
    r.vi[2] = saved_vi2;
    r.vi[14] = saved_vi14;
    return false;
}
inline bool run_1b88(ps2::Vu0Regs &r, std::uint8_t *mem) { return run_with_top_prologue(r, mem, run_2058); }
inline bool run_1c78(ps2::Vu0Regs &r, std::uint8_t *mem) { return run_with_top_prologue(r, mem, run_27a8); }

// NX-2026-11-29-EP: entries 0x1b60 (key 7a370ac08148a5c6, into 0x2058) and 0x1c50 (key 9bd2076857599529, into
// 0x27a8): the same prologue, but VI14 = VI2 + 216 (VI2 after its increment) instead of 0. VI14 is the packet the
// loop kicks before its own (at its end, or the clipper before its first packet): here a packet the game left at
// TOP + 217, between the GIF tag (B + 191) and the output (B + 241). Run EO, New York: 0x1c50 and 0x1b60 were 9.2%
// and 8.1% of the VU1 time, and 0x1c50's clipper still went through the runtime (0x2908, 0x2F78).
// Taken when that packet ends (its EOP, walked as xgkick does) before the output and below qword 870, so nothing
// the loops write before they kick it lies in it.
constexpr std::uint64_t kKey1b60 = 0x7a370ac08148a5c6ull;
constexpr std::uint32_t kEntry1b60 = 0x1b60u;
constexpr std::uint64_t kKey1c50 = 0x9bd2076857599529ull;
constexpr std::uint32_t kEntry1c50 = 0x1c50u;

// Qwords of the GIF packet at `q` up to its EOP, or 0 when it is longer than `limit`.
inline std::uint32_t gif_packet_qwords(const std::uint8_t *mem, std::uint32_t q, std::uint32_t limit) {
    std::uint32_t count = 0;
    while (count < limit) {
        std::uint64_t tag;
        std::memcpy(&tag, mem + ((q + count) & 1023u) * 16u, 8);
        const std::uint32_t nloop = static_cast<std::uint32_t>(tag) & 0x7FFFu;
        const bool eop = (tag >> 15) & 1u;
        const std::uint32_t flg = static_cast<std::uint32_t>(tag >> 58) & 3u;
        std::uint32_t nreg = static_cast<std::uint32_t>(tag >> 60) & 0xFu;
        if (!nreg) nreg = 16;
        const std::uint32_t body = flg == 0 ? nloop * nreg : flg == 1 ? (nloop * nreg + 1) / 2 : nloop;
        count += 1u + body;
        if (eop) return count <= limit ? count : 0u;
    }
    return 0u;
}

template <typename Loop>
inline bool run_with_top_prologue_kick(ps2::Vu0Regs &r, std::uint8_t *mem, Loop loop) {
    const std::uint16_t top = static_cast<std::uint16_t>(ps2::vu::top());
    const std::uint16_t vi2 = static_cast<std::uint16_t>(top + 1u);
    const std::uint16_t pre = static_cast<std::uint16_t>(vi2 + 216u);
    const std::uint32_t out = static_cast<std::uint32_t>(vi2) + 241u;
    const std::uint32_t end = std::min<std::uint32_t>(out, 870u);
    if (pre >= end || gif_packet_qwords(mem, pre, end - pre) == 0u) return false;
    const ps2::Reg128 saved_vf2 = r.vf[2];
    const std::uint16_t saved_vi2 = r.vi[2], saved_vi14 = r.vi[14];
    std::memcpy(&r.vf[2], mem + (top & 1023u) * 16u, 16);
    r.vi[2] = vi2;
    r.vi[14] = pre;
    if (loop(r, mem)) return true;
    r.vf[2] = saved_vf2;
    r.vi[2] = saved_vi2;
    r.vi[14] = saved_vi14;
    return false;
}
inline bool run_1b60(ps2::Vu0Regs &r, std::uint8_t *mem) { return run_with_top_prologue_kick(r, mem, run_2058); }
inline bool run_1c50(ps2::Vu0Regs &r, std::uint8_t *mem) { return run_with_top_prologue_kick(r, mem, run_27a8); }

}  // namespace gt4::vunative
