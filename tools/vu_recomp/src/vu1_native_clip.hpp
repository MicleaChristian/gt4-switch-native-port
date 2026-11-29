// NX-2026-11-29-EI: hand-written clipper of the strip program 0x27a8.
//
// Program 0x27a8 (vu1_native_27a8.hpp) sends a triangle that crosses a clip plane to its clipper:
// the strip loop sets VI15 to its return address (0x2908 or 0x2978, as instruction numbers 1313
// and 1327) and branches to 0x2E08. The clipper ends with JR VI15. The translated programs end
// at every JR: the runtime looks the target up and starts another translated program there
// (0x2F78, then 0x2908 or 0x2978), each with its own prologue. Run EH, race: 0x2908, 0x2978 and
// the calls of 0x27a8 that need the clipper took 9.3% of the VU thread, the thread that limits
// the frame. A captured race call needed about 10 such jumps.
//
// What the clipper does (instruction addresses in brackets; p0..p2 are the triangle's vertices
// transformed again from mem[VI2 - 5 .. VI2 - 3], s0..s2 the same times VF23, the guard band):
//   [2E08] p0..p2 and s0..s2, CLIP of s0..s2. No flag set: the triangle fits in the guard band,
//          the strip draws it (ACC = VF26 for the loop's next vertex) [2ED0].
//   [2EE0] facing test on (x, y, w) of s0 and the edges; a triangle that faces away is dropped
//          (ACC = VF27, the "no drawing kick" offset) [2F98].
//   [2FA8] otherwise a subroutine: VI2..VI5 and VI8..VI12 saved in qwords 871..873; the three
//          vertices become records of five qwords at 933, 938, 943 (position, ST and flags,
//          colour, distances to the - planes, distances to the + planes; word 3 of the last two
//          links them); six passes cut the polygon at the planes -z, +z, -y, +y, -x, +x
//          (Sutherland-Hodgman, new records from 948 on); the polygon is written as a strip to
//          one of two packets (qwords 878 and 903, chosen through word 1 of qword 870) after the
//          previous one is kicked (VI14); the registers are restored [3CF8], and [2F78] restores
//          VI15 and VF16..VF18 from qwords 873..876 before it returns.
//
// This function is that code with the same operations in the same order (the translated
// program's vaddn, vmuln, vmaddn, vmin, vftoi, vitof, fp::div, clip_result and mac_of_result,
// so every value is the translated program's value bit for bit), but with the registers in local
// variables, no flag pipeline bookkeeping (each flag read in the clipper is four instructions
// after the write it reads), and no jumps through the runtime. It leaves registers and memory as
// the translated chain leaves them when it reaches the return address, and returns that address
// in bytes. The caller (the translated program, patched by tools/switch_vu1_clip_patch.py)
// reloads its locals and goes on at that address as the program found there would.
// Checked against the translated chain on captured calls with tools/emu-debug/vu1replay
// (VU1CHAIN=1).
#pragma once

#include "vu1_native_2058.hpp"  // NX-2026-11-29-EJ: was vu1_native_27a8.hpp, which now includes this file

extern "C" int gt4_vu_native;      // switch/source/coregs_nx.cpp (vu1replay defines its own)
extern "C" int gt4_vu_native_clip;  // NX-2026-11-29-EI: 0 with `vuclip.off`

namespace gt4::vunative {

struct StatsClip {
    // inside: fits in the guard band; culled: faces away; clipped: written by the clipper;
    // gone: nothing left after the planes; vertices: polygon vertices written.
    unsigned long long calls = 0, inside = 0, culled = 0, clipped = 0, gone = 0, vertices = 0;
};
inline StatsClip g_stats_clip;

namespace detailclip {

using ps2::Reg128;
using ps2::Vu0Regs;
using namespace ps2::vuops;

inline std::uint8_t *qw(std::uint8_t *mem, std::uint32_t index) { return mem + (index & 1023u) * 16u; }
inline v4u ld(std::uint8_t *mem, std::uint32_t index) {
    v4u v;
    std::memcpy(&v, qw(mem, index), 16);
    return v;
}
inline void st(std::uint8_t *mem, std::uint32_t index, v4u v) { std::memcpy(qw(mem, index), &v, 16); }
inline void st_mask(std::uint8_t *mem, std::uint32_t index, v4u v, v4u mask) { st(mem, index, vsel(ld(mem, index), v, mask)); }
// ILW: the low half of one word. ISW: the 16-bit value as a whole word.
inline std::uint16_t ldvi(std::uint8_t *mem, std::uint32_t index, int word) {
    std::uint16_t v;
    std::memcpy(&v, qw(mem, index) + 4 * word, 2);
    return v;
}
inline void stvi(std::uint8_t *mem, std::uint32_t index, int word, std::uint16_t value) {
    const std::uint32_t v = value;
    std::memcpy(qw(mem, index) + 4 * word, &v, 4);
}
inline v4u lane(v4u v, int i) { return vsplat(v[i]); }
inline v4u yzx(v4u v) { return __builtin_shufflevector(v, v, 1, 2, 0, 3); }
inline v4u zxy(v4u v) { return __builtin_shufflevector(v, v, 2, 0, 1, 3); }
inline std::uint32_t clip_of(std::uint32_t chain, v4u v) {
    Reg128 t;
    vstore(t, v);
    return gt4::vugen::clip_result(chain, t, t.w[3]);
}
inline std::uint32_t mac_of(v4u v, unsigned dest) {
    Reg128 t;
    vstore(t, v);
    return gt4::vugen::mac_of_result(t, dest);
}

constexpr v4u kXY = {0xFFFFFFFFu, 0xFFFFFFFFu, 0u, 0u};
constexpr v4u kXYZ = {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0u};
constexpr v4u kZ = {0u, 0u, 0xFFFFFFFFu, 0u};
constexpr v4u kYZW = {0u, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
constexpr v4u kVf0 = {0u, 0u, 0u, 0x3F800000u};  // VF0 as the translated program writes it
constexpr std::uint32_t kOne = 0x3F800000u;

// The six planes in the order of the passes: CLIP flag, record qword (+3: x + w, y + w, z + w;
// +4: x - w, y - w, z - w) and lane.
struct Plane {
    std::uint16_t flag;
    std::uint32_t record;
    int lane;
};
constexpr Plane kPlanes[6] = {{32, 3, 2}, {16, 4, 2}, {8, 3, 1}, {4, 4, 1}, {2, 3, 0}, {1, 4, 0}};

}  // namespace detailclip

// NX-2026-11-29-EJ: `path` (when given) receives what happened to the triangle:
// 0 inside the guard band, 1 faces away, 2 clipped and written, 3 nothing left after the planes.
inline std::uint32_t clip_2e08(ps2::Vu0Regs &r, std::uint8_t *mem, int *path = nullptr) {
    using namespace detailclip;
    StatsClip &stats = g_stats_clip;
    ++stats.calls;
    std::uint16_t i1 = r.vi[1], i2 = r.vi[2], i3 = r.vi[3], i4 = r.vi[4], i5 = r.vi[5], i7 = r.vi[7], i8 = r.vi[8], i9 = r.vi[9],
                  i10 = r.vi[10], i11 = r.vi[11], i12 = r.vi[12], i13 = r.vi[13], i14 = r.vi[14], i15 = r.vi[15];
    std::uint32_t clip = r.clip, mac = r.mac;
    const v4u f23 = vfix(vload(r.vf[23])), f25 = vfix(vload(r.vf[25])), f26 = vfix(vload(r.vf[26])), f27 = vfix(vload(r.vf[27])),
              f28 = vfix(vload(r.vf[28])), f29 = vfix(vload(r.vf[29])), f30 = vfix(vload(r.vf[30])), f31 = vfix(vload(r.vf[31]));
    const v4u raw22 = vload(r.vf[22]), raw24 = vload(r.vf[24]);
    const std::uint32_t one = r.vf[0].w[3];  // DIV's numerator, VF0.w
    v4u acc = vload(r.acc);
    v4u vf1 = vload(r.vf[1]);

    // [2E08] The three vertices of the triangle.
    v4u vf12 = ld(mem, i2 - 5u);
    v4u f12 = vfix(vf12);
    acc = vmuln(f28, lane(f12, 0));
    v4u vf13 = ld(mem, i2 - 4u);
    v4u f13 = vfix(vf13);
    acc = vmaddn(acc, f29, lane(f12, 1));
    acc = vmaddn(acc, f30, lane(f12, 2));
    const v4u p0 = vaddn(acc, f31);
    acc = vmuln(f28, lane(f13, 0));
    v4u vf14 = ld(mem, i2 - 3u);
    v4u f14 = vfix(vf14);
    acc = vmaddn(acc, f29, lane(f13, 1));
    acc = vmaddn(acc, f30, lane(f13, 2));
    const v4u p1 = vaddn(acc, f31);
    acc = vmuln(f28, lane(f14, 0));
    acc = vmaddn(acc, f29, lane(f14, 1));
    acc = vmaddn(acc, f30, lane(f14, 2));
    const v4u p2 = vaddn(acc, f31);
    v4u vf19 = p0;
    vf12 = vmuln(p0, f23);
    vf13 = vmuln(p1, f23);
    vf14 = vmuln(p2, f23);
    clip = clip_of(clip, vf12);
    clip = clip_of(clip, vf13);
    i7 = static_cast<std::uint16_t>(i15 - 1313u);
    clip = clip_of(clip, vf14);
    i1 = static_cast<std::uint16_t>(i15 - 1429u);
    // [2EA0] Edges from p0 and (x, y, w, w) of the vertices for the facing test.
    vf13 = vsubn(p1, p0);
    i7 = static_cast<std::uint16_t>(i7 & i1);
    vf14 = vsubn(p2, p0);
    vf12 = vsel(vf12, p0, kXY);
    acc = f26;
    vf12 = vsel(vf12, vaddn(kVf0, lane(vf12, 3)), kZ);
    i1 = (clip & 0x3FFFFu) ? 1u : 0u;
    vf13 = vsel(vf13, vaddn(kVf0, lane(vf13, 3)), kZ);
    vf14 = vsel(vf14, vaddn(kVf0, lane(vf14, 3)), kZ);
    mac = mac_of(vf14, 2u);

    const auto commit_common = [&]() {
        r.vi[1] = i1;
        r.vi[2] = i2;
        r.vi[3] = i3;
        r.vi[4] = i4;
        r.vi[5] = i5;
        r.vi[7] = i7;
        r.vi[8] = i8;
        r.vi[9] = i9;
        r.vi[10] = i10;
        r.vi[11] = i11;
        r.vi[12] = i12;
        r.vi[13] = i13;
        r.vi[14] = i14;
        r.vi[15] = i15;
        r.mac = mac;
        r.clip = clip;
        vstore(r.acc, acc);
        vstore(r.vf[12], vf12);
        vstore(r.vf[13], vf13);
        vstore(r.vf[14], vf14);
        vstore(r.vf[19], vf19);
        vstore(r.vf[20], p1);
        vstore(r.vf[21], p2);
    };

    if (i1 == 0u) {
        // [2ED0] JR VI15 with CLIP of p1 and p2 in the jump and its delay slot.
        clip = clip_of(clip, p1);
        clip = clip_of(clip, p2);
        i7 = 34;
        commit_common();
        ++stats.inside;
        if (path) *path = 0;
        return (static_cast<std::uint32_t>(i15) * 8u) & 16383u;
    }

    // [2EE0] Normal of the triangle: VF13 x VF14 for return address 1313, VF14 x VF13 otherwise.
    if (i7 == 0u) {
        acc = vsel(acc, vmul(yzx(vf13), zxy(vf14)), kXYZ);
        vf13 = vsel(vf13, vmsub(acc, yzx(vf14), zxy(vf13)), kXYZ);
    } else {
        acc = vsel(acc, vmul(yzx(vf14), zxy(vf13)), kXYZ);
        vf13 = vsel(vf13, vmsub(acc, yzx(vf13), zxy(vf14)), kXYZ);
    }
    vf1 = vaddn(kVf0, vsplat(kOne));
    vf14 = vmuln(vf12, vf13);
    acc = vmuln(vf12, vf13);
    acc = vmaddn(acc, vf1, lane(vf14, 0));
    const std::uint32_t facing = mac_of(vmaddn(acc, vf1, lane(vf14, 1)), 15u);
    i7 = 34;
    stvi(mem, 873u, 3, i15);
    st(mem, 874u, vload(r.vf[16]));
    vf12 = vmuln(p0, f23);
    i1 = static_cast<std::uint16_t>(facing & i7);
    vf13 = vmuln(p1, f23);
    vf14 = vmuln(p2, f23);
    st(mem, 875u, vload(r.vf[17]));
    if (i1 != 0u) {
        // [2F98] JR VI15; ACC = VF27 in the delay slot.
        acc = f27;
        i7 = 34;
        mac = mac_of(f27, 15u);
        commit_common();
        vstore(r.vf[1], vf1);
        ++stats.culled;
        if (path) *path = 1;
        return (static_cast<std::uint32_t>(i15) * 8u) & 16383u;
    }
    i15 = 1519;  // BAL to 0x2FA8, return to 0x2F78
    st(mem, 876u, vload(r.vf[18]));

    // [2FA8] The subroutine. VF15..VF18 are its scratch registers (VF16..VF18 come back from
    // memory at the end).
    v4u vf15 = vload(r.vf[15]), vf16 = vload(r.vf[16]), vf17 = vload(r.vf[17]), vf18 = vload(r.vf[18]);
    v4u f15, f16, f17, f18, f19;
    stvi(mem, 871u, 0, i2);
    stvi(mem, 871u, 1, i3);
    stvi(mem, 871u, 2, i4);
    stvi(mem, 871u, 3, i5);
    stvi(mem, 872u, 2, i8);
    stvi(mem, 872u, 3, i9);
    stvi(mem, 873u, 0, i10);
    clip = clip_of(clip, vf12);
    stvi(mem, 873u, 1, i11);
    stvi(mem, 873u, 2, i12);
    {
        // Records 933, 938, 943 from s0, s1, s2. The flags word of a record is the CLIP word's
        // low 12 bits read four instructions after its CLIP: this vertex's flags and, above
        // them, the flags of the CLIP before.
        const v4u s[3] = {vf12, vf13, vf14};
        const v4u p[3] = {p0, p1, p2};
        for (std::uint32_t v = 0; v < 3; ++v) {
            const std::uint32_t rec = 933u + 5u * v;
            vf15 = vaddn(s[v], lane(s[v], 3));
            vf18 = ld(mem, i4 - 3u + v);
            vf16 = vsubn(s[v], lane(s[v], 3));
            vf17 = ld(mem, i3 - 3u + v);
            const std::uint16_t flags = static_cast<std::uint16_t>(clip & 0xFFFu);
            if (v == 0u) {
                i10 = flags;
            } else {
                i1 = flags;
                i10 = static_cast<std::uint16_t>(i10 | i1);
            }
            st(mem, rec, p[v]);
            const v4u colour = vitof(vf18, 0);
            st_mask(mem, rec + 3u, vf15, kXYZ);
            vf18 = colour;
            st_mask(mem, rec + 4u, vf16, kXYZ);
            st_mask(mem, rec + 1u, vf17, kXY);
            if (v < 2u) clip = clip_of(clip, s[v + 1u]);
            stvi(mem, rec + 1u, 3, v == 0u ? i10 : i1);
            st(mem, rec + 2u, vf18);
        }
    }
    i1 = 933;
    stvi(mem, 931u, 3, i1);
    stvi(mem, 946u, 3, i1);
    i1 = 938;
    stvi(mem, 936u, 3, i1);
    i1 = 943;
    stvi(mem, 941u, 3, i1);
    const bool any = i10 != 0u;
    i13 = 948;
    bool gone = false;
    if (!any) {
        // [3120] No vertex outside the guard band: the back links, and the polygon as it is.
        i1 = 933;
        stvi(mem, 942u, 3, i1);
        i1 = 938;
        stvi(mem, 947u, 3, i1);
        i1 = 943;
        stvi(mem, 937u, 3, i1);
        stvi(mem, 932u, 3, i1);
        i9 = 0;
    } else {
        for (const Plane &plane : kPlanes) {
            // [3168] One pass. Records are linked forward through word 3 of qword +3 (the list
            // head is word 3 of qword 931, the sentinel record 928's +3) and backward through
            // word 3 of qword +4. VI9 counts the vertices kept minus 3.
            const int c = plane.lane;
            i11 = plane.flag;
            i1 = static_cast<std::uint16_t>(i10 & i11);
            i4 = ldvi(mem, 931u, 3);
            i12 = 928;
            if (i1 == 0u) continue;
            i9 = static_cast<std::uint16_t>(0u - 3u);
            i10 = 0;
            i5 = ldvi(mem, i4 + 3u, 3);
            i2 = ldvi(mem, i4 + 1u, 3);
            vf18 = ld(mem, i4 + plane.record);
            f18 = vfix(vf18);
            vf12 = ld(mem, i4);
            f12 = vfix(vf12);
            i8 = i4;
            i2 = static_cast<std::uint16_t>(i2 & i11);
            bool more = true;
            while (more) {
                i3 = ldvi(mem, i5 + 1u, 3);
                vf19 = ld(mem, i5 + plane.record);
                f19 = vfix(vf19);
                vf13 = ld(mem, i5);
                f13 = vfix(vf13);
                const bool outside = i2 != 0u;
                i3 = static_cast<std::uint16_t>(i3 & i11);
                if (!outside) {
                    // [31F8] The vertex stays: linked after the last one kept.
                    i1 = ldvi(mem, i4 + 1u, 3);
                    stvi(mem, i12 + 3u, 3, i4);
                    stvi(mem, i4 + 4u, 3, i12);
                    i12 = i4;
                    i9 = static_cast<std::uint16_t>(i9 + 1u);
                    i10 = static_cast<std::uint16_t>(i10 | i1);
                }
                // [3228] The edge to the next vertex.
                vf1 = vsubn(f18, f19);
                vf15 = ld(mem, i5 + 1u);
                f15 = vfix(vf15);
                acc = vmuln(f13, lane(f18, c));
                const bool same_side = i3 == i2;
                vf12 = vmsubn(acc, f12, lane(f19, c));
                f12 = vf12;
                vf14 = ld(mem, i4 + 1u);
                f14 = vfix(vf14);
                if (!same_side) {
                    // [3240] The edge crosses the plane: a new vertex at the crossing.
                    vf17 = ld(mem, i5 + 2u);
                    f17 = vfix(vf17);
                    ps2::vu::div(r, one, vf1[c]);
                    vf1 = vmuln(f12, f23);
                    vf16 = ld(mem, i4 + 2u);
                    f16 = vfix(vf16);
                    acc = vmuln(f15, lane(f18, c));
                    vf14 = vmsubn(acc, f14, lane(f19, c));
                    acc = vmuln(f17, lane(f18, c));
                    vf16 = vmsubn(acc, f16, lane(f19, c));
                    const v4u q = vfix(vsplat(r.q));
                    vf1 = vmuln(vf1, q);
                    stvi(mem, i12 + 3u, 3, i13);
                    vf12 = vmuln(vf12, q);
                    f12 = vf12;
                    stvi(mem, i13 + 4u, 3, i12);
                    vf14 = vmuln(vf14, q);
                    i12 = i13;
                    vf16 = vmuln(vf16, q);
                    i13 = static_cast<std::uint16_t>(i13 + 5u);
                    clip = clip_of(clip, vf1);
                    i9 = static_cast<std::uint16_t>(i9 + 1u);
                    vf15 = vaddn(vf1, lane(vf1, 3));
                    st(mem, i12, vf12);
                    vf17 = vsubn(vf1, lane(vf1, 3));
                    st_mask(mem, i12 + 1u, vf14, kXY);
                    st(mem, i12 + 2u, vf16);
                    i1 = static_cast<std::uint16_t>(clip & 0xFFFu);
                    st_mask(mem, i12 + 3u, vf15, kXYZ);
                    st_mask(mem, i12 + 4u, vf17, kXYZ);
                    i10 = static_cast<std::uint16_t>(i10 | i1);
                    stvi(mem, i12 + 1u, 3, i1);
                }
                // [32E0] On to the next edge.
                vf18 = f19;
                f18 = f19;
                i4 = i5;
                vf12 = f13;
                f12 = f13;
                i5 = ldvi(mem, i5 + 3u, 3);
                mac = mac_of(vf12, 15u);
                i1 = ldvi(mem, 931u, 3);
                more = i8 != i4;
                i2 = i3;
            }
            stvi(mem, 932u, 3, i12);
            if (static_cast<std::int16_t>(i9) < 0) {
                gone = true;
                break;
            }
            stvi(mem, i12 + 3u, 3, i1);
        }
    }

    if (!gone) {
        // [3BB8] The polygon as a strip: vertices taken alternately from the head forward and
        // from the tail backward. The first one gets VF27 (no drawing kick), the others VF26.
        if (i14 != 0u) ps2::vu::kick(1, i14);
        i4 = ldvi(mem, 931u, 3);
        vf14 = vsubn(kVf0, kVf0);
        i14 = ldvi(mem, 870u, 1);
        vf15 = vsubn(kVf0, kVf0);
        i9 = static_cast<std::uint16_t>(i9 - 32765u);
        r.i = 0x3F000000u;  // 0.5: colours are rounded by ftoi0 of colour + 0.5
        const v4u half = vfix(vsplat(r.i));
        vf12 = ld(mem, i4);
        i1 = 25;
        vf14 = vsel(vf14, vaddn(vf14, vsplat(kOne)), kZ);
        i14 = static_cast<std::uint16_t>(i1 - i14);
        vf15 = vsel(vf15, vaddn(vf15, vsplat(kOne)), kZ);
        stvi(mem, 870u, 1, i14);
        {
            const v4u m = vmin(vf12, raw24);
            ps2::vu::div(r, one, vf12[3]);
            vf12 = m;
            f12 = vfix(vf12);
        }
        i1 = ldvi(mem, 932u, 3);
        vf14 = vsel(vf14, ld(mem, i4 + 1u), kXY);
        f14 = vfix(vf14);
        vf16 = ld(mem, i4 + 2u);
        f16 = vfix(vf16);
        i14 = static_cast<std::uint16_t>(i14 + 878u);
        acc = f27;
        vf13 = ld(mem, i1);
        f13 = vfix(vf13);
        v4u q = vfix(vsplat(r.q));
        vf12 = vmuln(f12, q);
        f12 = vf12;
        i13 = i14;
        vf18 = vmuln(f14, q);
        stvi(mem, i13, 0, i9);
        vf16 = vaddn(f16, half);
        f16 = vf16;
        st_mask(mem, i13, raw22, kYZW);
        i13 = static_cast<std::uint16_t>(i13 + 1u);
        std::uint32_t written = 0;
        for (;;) {
            // [3C58] A vertex from the tail side, then [3CA8] one from the head side.
            {
                const v4u m = vmin(vf13, raw24);
                ps2::vu::div(r, one, vf13[3]);
                vf13 = m;
                f13 = vfix(vf13);
            }
            vf12 = vmaddn(acc, f12, f25);
            i5 = i1;
            i1 = ldvi(mem, i4 + 3u, 3);
            {
                const v4u t = vftoi(vf16, 0);
                vf15 = vsel(vf15, ld(mem, i5 + 1u), kXY);
                vf16 = t;
                f15 = vfix(vf15);
            }
            vf17 = ld(mem, i5 + 2u);
            f17 = vfix(vf17);
            vf1 = vftoi(vf12, 4);
            st(mem, i13, vf18);
            i13 = static_cast<std::uint16_t>(i13 + 1u);
            acc = f26;
            vf12 = ld(mem, i1);
            f12 = vfix(vf12);
            q = vfix(vsplat(r.q));
            vf13 = vmuln(f13, q);
            f13 = vf13;
            st(mem, i13, vf16);
            i13 = static_cast<std::uint16_t>(i13 + 1u);
            vf19 = vmuln(f15, q);
            const bool met = i5 == i4;
            vf17 = vaddn(f17, half);
            f17 = vf17;
            st(mem, i13, vf1);
            i13 = static_cast<std::uint16_t>(i13 + 1u);
            ++written;
            if (met) break;
            {
                const v4u m = vmin(vf12, raw24);
                ps2::vu::div(r, one, vf12[3]);
                vf12 = m;
                f12 = vfix(vf12);
            }
            vf13 = vmaddn(acc, f13, f25);
            i4 = i1;
            i1 = ldvi(mem, i5 + 4u, 3);
            {
                const v4u t = vftoi(vf17, 0);
                vf14 = vsel(vf14, ld(mem, i4 + 1u), kXY);
                vf17 = t;
                f14 = vfix(vf14);
            }
            vf16 = ld(mem, i4 + 2u);
            f16 = vfix(vf16);
            vf1 = vftoi(vf13, 4);
            st(mem, i13, vf19);
            i13 = static_cast<std::uint16_t>(i13 + 1u);
            acc = f26;
            vf13 = ld(mem, i1);
            f13 = vfix(vf13);
            q = vfix(vsplat(r.q));
            vf12 = vmuln(f12, q);
            f12 = vf12;
            st(mem, i13, vf17);
            i13 = static_cast<std::uint16_t>(i13 + 1u);
            vf18 = vmuln(f14, q);
            const bool more = i5 != i4;
            vf16 = vaddn(f16, half);
            f16 = vf16;
            st(mem, i13, vf1);
            i13 = static_cast<std::uint16_t>(i13 + 1u);
            mac = mac_of(vf16, 15u);
            ++written;
            if (!more) break;
        }
        ++stats.clipped;
        if (path) *path = 2;
        stats.vertices += written;
    } else {
        ++stats.gone;
        if (path) *path = 3;
    }

    // [3CF8] Registers back, CLIP of p1 and p2, JR VI15 (to 0x2F78) with ACC = VF27 and VI13 = 63.
    i2 = ldvi(mem, 871u, 0);
    i3 = ldvi(mem, 871u, 1);
    i4 = ldvi(mem, 871u, 2);
    i5 = ldvi(mem, 871u, 3);
    i8 = ldvi(mem, 872u, 2);
    i9 = ldvi(mem, 872u, 3);
    i10 = ldvi(mem, 873u, 0);
    i11 = ldvi(mem, 873u, 1);
    clip = clip_of(clip, p1);
    i12 = ldvi(mem, 873u, 2);
    clip = clip_of(clip, p2);
    acc = f27;
    i13 = 63;
    mac = mac_of(f27, 15u);
    // [2F78] VI15 and VF16..VF18 back, JR VI15 with ACC = VF27 and VI7 = 34.
    i15 = ldvi(mem, 873u, 3);
    vf16 = ld(mem, 874u);
    vf17 = ld(mem, 875u);
    vf18 = ld(mem, 876u);
    acc = f27;
    i7 = 34;
    mac = mac_of(f27, 15u);
    commit_common();
    vstore(r.vf[1], vf1);
    vstore(r.vf[15], vf15);
    vstore(r.vf[16], vf16);
    vstore(r.vf[17], vf17);
    vstore(r.vf[18], vf18);
    return (static_cast<std::uint32_t>(i15) * 8u) & 16383u;
}

}  // namespace gt4::vunative
