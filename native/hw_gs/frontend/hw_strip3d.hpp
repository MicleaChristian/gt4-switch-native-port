// Copyright 2026 GT4Recomp contributors. Licensed under the MIT License (see LICENSE).
//
// NX-2026-12-01-FT, native 3D path, slice G1: triangle strips that the GPU transforms.
//
// The game's VU1 strip programs (entry 0x2058 and the entries that lead into its loop, see
// tools/vu_recomp/src/vu1_native_2058.hpp) take object-space vertices from VU memory, transform each one on the
// CPU and send the screen-space result to the GS as a GIF packet. With this path the VU thread sends the program's
// input instead (a Record), and the GS backend draws it with a vertex shader that does the program's arithmetic.
//
// This file is the record and the same arithmetic in C++. The C++ form is used (a) to check the arithmetic against
// the program's own output, on the PC (tools/emu-debug/vu1replay with VU1STRIP3D=1) and on the console, and (b) as
// the drawing path for a strip the GPU path does not take (the front end then feeds the result to its ordinary
// strip code).
//
// The program, per vertex (position v, texture coordinate st, colour c):
//     p   = M0 * v.x + M1 * v.y + M2 * v.z + M3
//     Q   = 1 / p.w
//     s   = min(p, limit) * Q
//     XYZ = trunc((s * scale + offset) * 16)        x and y: 12.4 window coordinates, z and w: see below
//     STQ = (st.x * Q, st.y * Q, Q)
// A triangle is drawn when it faces the viewer: the z of the cross product of its two edges in `s` is positive,
// with the edge order alternating along the strip. The first two vertices of a strip draw nothing.
//
// NX-2026-12-01-FU: the third register of the packet's tag says how the GS reads z and w. XYZ2: Z is the 32 bits
// of z. XYZF2 (what the race uses; run FT read it as XYZ2 and every depth was 16 times too large): Z is bits 4 to
// 27 of z, the fog value F is bits 4 to 11 of w. In both, bit 15 of w is the "no drawing" bit.
#pragma once

#include <cstdint>
#include <cstring>

namespace gt4::strip3d {

constexpr std::uint32_t kSignature = 0x4E585333u;  // "NXS3": upper half of a strip marker's NOP data
constexpr std::uint32_t kMaxVertices = 64;         // the program's buffers hold 64
constexpr std::uint32_t kMaxStrips = 20;

// NX-2026-12-01-GC: a record is a head and its vertex data. A batch keeps the head and only the bytes of the
// vertices the record has (run GB: whole records, 3.3 KiB each, were copied twice on the GS thread; memcpy was
// 10.8% of it).
struct Head {
    std::uint32_t number = 0;            // the marker's number
    std::uint16_t vertices = 0;
    std::uint16_t strips = 0;
    std::uint16_t count[kMaxStrips] = {};  // vertices of each strip
    std::uint32_t xyzf = 0;              // 1: the packet's vertices are XYZF2 (Z of 24 bits, fog); 0: XYZ2
    // NX-2026-12-01-GB: 1 = a strip of the program with clipping (entry 0x27a8): vertices may lie outside the view
    // or behind the viewer, and whoever draws the record clips it. transform() does not.
    std::uint32_t clip = 0;
    float matrix[16] = {};               // M0, M1, M2, M3 (VF28 to VF31), four floats each
    float limit[4] = {};                 // VF24; a lane without a limit holds the largest float
    float scale[4] = {};                 // VF25
    float offset[4] = {};                // VF26
    std::uint32_t data_at = 0;           // in a batch: where the record's vertex data starts in the batch's bytes
    // NX-2026-12-01-GI, slice G5a: a record whose vertex data is a kept piece (see switch/source/strip3d_nx.cpp).
    // `piece` is the piece's first vertex in the kept arrays plus one, 0 for a record that carries its data.
    std::uint32_t piece = 0;
    float box[6] = {};                   // the piece's positions: lowest x, y, z, then highest
    float st[4] = {};                    // its texture coordinates: s low, t low, s high, t high
};
struct Record : Head {
    // Positions (x, y, z, unused), then texture coordinates (s, t, unused, unused), then colours (four 32-bit
    // integers, the low byte of each counts), 16 bytes each, `vertices` of each kind.
    std::uint8_t data[kMaxVertices * 48u] = {};
};

struct ScreenVertex {
    std::uint32_t x = 0, y = 0;  // 16 bits each, as the XYZ2 register takes them
    std::uint32_t z = 0;
    std::uint32_t s = 0, t = 0, q = 0;  // float bits
    std::uint8_t rgba[4] = {};
    std::uint8_t fog = 0;  // XYZF2 only
    bool drawing = false;
};

inline std::int32_t trunc16(float value) {
    const float scaled = value * 16.0f;
    if (!(scaled > -2147483648.0f)) return INT32_MIN;  // also not-a-number
    if (scaled >= 2147483648.0f) return INT32_MAX;
    return static_cast<std::int32_t>(scaled);
}

// The program's arithmetic in single precision. `out` receives record.vertices entries.
inline void transform(const Head &record, const std::uint8_t *data, ScreenVertex *out) {
    const float *m = record.matrix;
    const std::uint32_t n = record.vertices;
    const std::uint8_t *positions = data;
    const std::uint8_t *coordinates = data + n * 16u;
    const std::uint8_t *colours = data + n * 32u;
    float sx[kMaxVertices], sy[kMaxVertices];
    std::uint32_t k = 0;
    for (std::uint32_t strip = 0; strip < record.strips; ++strip) {
        for (std::uint32_t j = 0; j < record.count[strip] && k < n && k < kMaxVertices; ++j, ++k) {
            float v[4], st[4];
            std::uint32_t c[4];
            std::memcpy(v, positions + k * 16u, 16);
            std::memcpy(st, coordinates + k * 16u, 16);
            std::memcpy(c, colours + k * 16u, 16);
            float p[4], s[4];
            for (int i = 0; i < 4; ++i) p[i] = ((m[i] * v[0] + m[4 + i] * v[1]) + m[8 + i] * v[2]) + m[12 + i];
            const float q = 1.0f / p[3];
            for (int i = 0; i < 4; ++i) s[i] = (p[i] <= record.limit[i] ? p[i] : record.limit[i]) * q;
            sx[k] = s[0];
            sy[k] = s[1];
            ScreenVertex &o = out[k];
            o.x = static_cast<std::uint32_t>(trunc16(s[0] * record.scale[0] + record.offset[0])) & 0xFFFFu;
            o.y = static_cast<std::uint32_t>(trunc16(s[1] * record.scale[1] + record.offset[1])) & 0xFFFFu;
            o.z = static_cast<std::uint32_t>(trunc16(s[2] * record.scale[2] + record.offset[2]));
            if (record.xyzf) {
                o.z = (o.z >> 4) & 0xFFFFFFu;
                o.fog = static_cast<std::uint8_t>(static_cast<std::uint32_t>(trunc16(s[3] * record.scale[3] + record.offset[3])) >> 4);
            }
            const float fs = st[0] * q, ft = st[1] * q;
            std::memcpy(&o.s, &fs, 4);
            std::memcpy(&o.t, &ft, 4);
            std::memcpy(&o.q, &q, 4);
            for (int i = 0; i < 4; ++i) o.rgba[i] = static_cast<std::uint8_t>(c[i]);
            o.drawing = false;
            if (j >= 2u) {
                const float older_x = sx[k - 2] - sx[k - 1], older_y = sy[k - 2] - sy[k - 1];
                const float newer_x = sx[k - 1] - sx[k], newer_y = sy[k - 1] - sy[k];
                const float a = (j & 1u) ? newer_x * older_y : older_x * newer_y;
                const float b = (j & 1u) ? older_x * newer_y : newer_x * older_y;
                const float z = a - b;
                std::uint32_t bits;
                std::memcpy(&bits, &z, 4);
                o.drawing = (bits >> 31) == 0u && (bits & 0x7F800000u) != 0u;
            }
        }
    }
}

inline void transform(const Record &record, ScreenVertex *out) { transform(record, record.data, out); }

// NX-2026-12-01-GC: a range that holds the window coordinates (1/16 pixel, before XYOFFSET) of every vertex of a
// record, and the range of its texture coordinates, from one pass over the vertices with no arithmetic but
// comparisons: the box of the positions in object space, then its eight corners through the matrix. A corner
// at or behind the viewer's plane gives no range (returns false: the caller takes the largest area); the
// vertices then may or may not be behind it. Run GB: bounds(), which transforms every vertex, and the copies
// around it were 8.5% of the GS thread. The range can be wider than the vertices', never narrower: the window
// coordinates are a projective map of the positions, which keeps the box's corners around everything in it
// while every corner is in front of the viewer.
// NX-2026-12-01-GI: the box of a record's positions in object space (lo, hi) and the range of its texture
// coordinates (s low, t low, s high, t high), from one pass over the vertices. False for a record without vertices.
inline bool scan_box(const Head &record, const std::uint8_t *data, float lo[3], float hi[3], float st[4]) {
    const std::uint32_t n = record.vertices < kMaxVertices ? record.vertices : kMaxVertices;
    if (n == 0u) return false;
    std::memcpy(lo, data, 12);
    std::memcpy(hi, data, 12);
    const std::uint8_t *coordinates = data + static_cast<std::size_t>(record.vertices) * 16u;
    std::memcpy(st, coordinates, 8);  // s low, t low
    st[2] = st[0];                    // s high
    st[3] = st[1];                    // t high
    for (std::uint32_t k = 1; k < n; ++k) {
        float v[3], c[2];
        std::memcpy(v, data + k * 16u, 12);
        std::memcpy(c, coordinates + k * 16u, 8);
        for (int i = 0; i < 3; ++i) {
            lo[i] = v[i] < lo[i] ? v[i] : lo[i];
            hi[i] = v[i] > hi[i] ? v[i] : hi[i];
        }
        st[0] = c[0] < st[0] ? c[0] : st[0];
        st[1] = c[1] < st[1] ? c[1] : st[1];
        st[2] = c[0] > st[2] ? c[0] : st[2];
        st[3] = c[1] > st[3] ? c[1] : st[3];
    }
    return true;
}

// The eight corners of a box in object space through the record's matrix: the range of window coordinates.
inline bool corner_bounds(const Head &record, const float lo[3], const float hi[3], std::int32_t &x0, std::int32_t &y0,
                          std::int32_t &x1, std::int32_t &y1) {
    const float *m = record.matrix;
    bool first = true;
    for (int corner = 0; corner < 8; ++corner) {
        const float x = (corner & 1) ? hi[0] : lo[0], y = (corner & 2) ? hi[1] : lo[1], z = (corner & 4) ? hi[2] : lo[2];
        const float pw = ((m[3] * x + m[7] * y) + m[11] * z) + m[15];
        if (!(pw > 1.0e-6f)) return false;
        float px = ((m[0] * x + m[4] * y) + m[8] * z) + m[12];
        float py = ((m[1] * x + m[5] * y) + m[9] * z) + m[13];
        if (!(px <= record.limit[0])) px = record.limit[0];
        if (!(py <= record.limit[1])) py = record.limit[1];
        const float q = 1.0f / pw;
        const float fx = (px * q * record.scale[0] + record.offset[0]) * 16.0f;
        const float fy = (py * q * record.scale[1] + record.offset[1]) * 16.0f;
        if (!(fx > -1048576.0f && fx < 1048576.0f && fy > -1048576.0f && fy < 1048576.0f)) return false;
        const std::int32_t ix = static_cast<std::int32_t>(fx), iy = static_cast<std::int32_t>(fy);
        if (first) {
            x0 = x1 = ix;
            y0 = y1 = iy;
            first = false;
        }
        if (ix < x0) x0 = ix;
        if (ix > x1) x1 = ix;
        if (iy < y0) y0 = iy;
        if (iy > y1) y1 = iy;
    }
    return true;
}

inline bool box_bounds(const Head &record, const std::uint8_t *data, std::int32_t &x0, std::int32_t &y0, std::int32_t &x1,
                       std::int32_t &y1, float st[4]) {
    float lo[3], hi[3];
    if (!scan_box(record, data, lo, hi, st)) return false;
    return corner_bounds(record, lo, hi, x0, y0, x1, y1);
}

// NX-2026-12-01-GI: the same for a record that names a kept piece: its box and range were found when the piece
// was kept, so no vertex is read.
inline bool piece_bounds(const Head &record, std::int32_t &x0, std::int32_t &y0, std::int32_t &x1, std::int32_t &y1, float st[4]) {
    std::memcpy(st, record.st, 16);
    return corner_bounds(record, record.box, record.box + 3, x0, y0, x1, y1);
}

// NX-2026-12-01-FV: the range of the window coordinates (1/16 pixel, before XYOFFSET) of a record's vertices, by
// the arithmetic of transform() for x and y only. Returns false when a value is not usable (the caller then
// takes the largest area). Run FU gave a batch of records the whole scissor rectangle as its drawn area; the
// renderer keeps that area as "pixels the GPU holds that GS memory does not", wrote all of it back to GS memory
// later, and the textures the game keeps in the same memory as its small render targets turned to noise.
inline bool bounds(const Record &record, std::int32_t &x0, std::int32_t &y0, std::int32_t &x1, std::int32_t &y1) {
    const float *m = record.matrix;
    const std::uint32_t n = record.vertices;
    bool first = true;
    for (std::uint32_t k = 0; k < n && k < kMaxVertices; ++k) {
        float v[4];
        std::memcpy(v, record.data + k * 16u, 16);
        const float pw = ((m[3] * v[0] + m[7] * v[1]) + m[11] * v[2]) + m[15];
        if (record.clip && !(pw > 1.0e-6f)) return false;  // behind the viewer: no bound from this vertex
        float px = ((m[0] * v[0] + m[4] * v[1]) + m[8] * v[2]) + m[12];
        float py = ((m[1] * v[0] + m[5] * v[1]) + m[9] * v[2]) + m[13];
        const float q = 1.0f / pw;
        if (!(px <= record.limit[0])) px = record.limit[0];
        if (!(py <= record.limit[1])) py = record.limit[1];
        const float fx = (px * q * record.scale[0] + record.offset[0]) * 16.0f;
        const float fy = (py * q * record.scale[1] + record.offset[1]) * 16.0f;
        if (!(fx > -1048576.0f && fx < 1048576.0f && fy > -1048576.0f && fy < 1048576.0f)) return false;
        const std::int32_t x = static_cast<std::int32_t>(fx), y = static_cast<std::int32_t>(fy);
        if (first) {
            x0 = x1 = x;
            y0 = y1 = y;
            first = false;
        }
        if (x < x0) x0 = x;
        if (x > x1) x1 = x;
        if (y < y0) y0 = y;
        if (y > y1) y1 = y;
    }
    return !first;
}

// Differences between transform() and what the program wrote (three quadwords a vertex: STQ, colour, XYZ with
// the "no drawing" bit in bit 15 of the fourth word).
struct Check {
    unsigned long long calls = 0, vertices = 0;
    unsigned long long xy_same = 0, xy_one = 0, xy_more = 0;  // x and y: equal, one unit (1/16 pixel) apart, more
    unsigned long long z_same = 0, z_near = 0, z_more = 0;    // z: equal, at most 256 apart, more
    unsigned long long facing_differs = 0;
    unsigned long long q_differs = 0;                         // Q more than 4 units in the last place apart
    unsigned long long colour_differs = 0;
    unsigned long long fog_differs = 0;                       // fog more than 1 apart
    unsigned long long xyzf_calls = 0;
    std::uint32_t worst_xy = 0, worst_z = 0;
};

inline std::uint32_t apart(std::uint32_t a, std::uint32_t b) { return a > b ? a - b : b - a; }

inline void check(const Record &record, const std::uint8_t *program_output, Check &result) {
    ScreenVertex mine[kMaxVertices];
    transform(record, mine);
    ++result.calls;
    if (record.xyzf) ++result.xyzf_calls;
    for (std::uint32_t k = 0; k < record.vertices; ++k) {
        std::uint32_t stq[4], colour[4], xyz[4];
        std::memcpy(stq, program_output + k * 48u, 16);
        std::memcpy(colour, program_output + k * 48u + 16u, 16);
        std::memcpy(xyz, program_output + k * 48u + 32u, 16);
        const ScreenVertex &v = mine[k];
        ++result.vertices;
        const std::uint32_t dxy = apart(v.x, xyz[0] & 0xFFFFu) > apart(v.y, xyz[1] & 0xFFFFu) ? apart(v.x, xyz[0] & 0xFFFFu)
                                                                                           : apart(v.y, xyz[1] & 0xFFFFu);
        ++(dxy == 0u ? result.xy_same : dxy == 1u ? result.xy_one : result.xy_more);
        if (dxy > result.worst_xy) result.worst_xy = dxy;
        const std::uint32_t dz = apart(v.z, record.xyzf ? (xyz[2] >> 4) & 0xFFFFFFu : xyz[2]);
        if (record.xyzf && apart(v.fog, (xyz[3] >> 4) & 0xFFu) > 1u) ++result.fog_differs;
        ++(dz == 0u ? result.z_same : dz <= 256u ? result.z_near : result.z_more);
        if (dz > result.worst_z) result.worst_z = dz;
        // (The program with clipping also holds triangles that lie outside the view: not compared.)
        if (!record.clip && v.drawing != (((xyz[3] >> 15) & 1u) == 0u)) ++result.facing_differs;
        if (apart(v.q, stq[2]) > 4u) ++result.q_differs;
        if (v.rgba[0] != (colour[0] & 0xFFu) || v.rgba[1] != (colour[1] & 0xFFu) || v.rgba[2] != (colour[2] & 0xFFu) ||
            v.rgba[3] != (colour[3] & 0xFFu))
            ++result.colour_differs;
    }
}

// NX-2026-12-02-GQ: a 128-bit number of a record's vertex data (strip lengths, positions, texture coordinates,
// colours). The VU thread keeps pieces by it (switch/source/strip3d_nx.cpp); the shape hook makes the same
// number from a piece it decoded itself (switch/source/pgl_shape_nx.cpp). `data` is vertices * 48 bytes.
inline void data_key(std::uint32_t vertices, std::uint32_t strips, const std::uint16_t *count, const std::uint8_t *data,
                     std::uint64_t &a, std::uint64_t &b) {
    const auto mix = [](std::uint64_t h) {
        h ^= h >> 33;
        h *= 0xFF51AFD7ED558CCDull;
        h ^= h >> 33;
        h *= 0xC4CEB9FE1A85EC53ull;
        return h ^ (h >> 33);
    };
    a = 0x9E3779B97F4A7C15ull ^ vertices;
    b = 0xD6E8FEB86659FD93ull ^ strips;
    for (std::uint32_t i = 0; i < strips && i < kMaxStrips; ++i) {
        a = mix(a ^ count[i]);
        b = (b ^ count[i]) * 0x9FB21C651E98DF25ull;
    }
    const std::uint8_t *p = data;
    for (std::uint32_t words = vertices * 6u; words != 0u; --words, p += 8) {
        std::uint64_t w;
        std::memcpy(&w, p, 8);
        a = (a ^ w) * 0xFF51AFD7ED558CCDull;
        a ^= a >> 29;
        b = (b + w) * 0x9FB21C651E98DF25ull;
        b ^= b >> 31;
    }
    a = mix(a);
    b = mix(b);
    if ((a | b) == 0ull) a = 1ull;
}

// A number of a few 32-bit words (a GIF tag, the constants of a draw).
inline std::uint64_t words_key(const std::uint32_t *words, std::uint32_t n, std::uint64_t seed) {
    std::uint64_t h = seed ^ 0x9E3779B97F4A7C15ull;
    for (std::uint32_t i = 0; i < n; ++i) {
        h = (h ^ words[i]) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 29;
    }
    return h | 1ull;
}

// Fills a record from the program's input. `base` is the program's VI2 at entry, `first` its VF2 (vertex 0);
// `registers` holds VF24, VF25, VF26, VF28, VF29, VF30, VF31 as the program received them, `tag` is the GIF tag
// of the program's packet.
inline void fill(Record &record, const std::uint8_t *vu_memory, std::uint32_t base, const std::uint32_t first[4],
                 std::uint32_t vertices, std::uint32_t strips, const std::uint32_t registers[7][4], const std::uint8_t *tag) {
    std::uint64_t tag_registers;
    std::memcpy(&tag_registers, tag + 8, 8);
    record.xyzf = ((tag_registers >> 8) & 0xFu) == 4u ? 1u : 0u;
    record.vertices = static_cast<std::uint16_t>(vertices);
    record.strips = static_cast<std::uint16_t>(strips);
    for (std::uint32_t i = 0; i < strips && i < kMaxStrips; ++i) {
        std::uint16_t length;
        std::memcpy(&length, vu_memory + (base + 64u + i) * 16u + 12u, 2);
        record.count[i] = static_cast<std::uint16_t>(length / 3u + 2u);
    }
    std::memcpy(record.limit, registers[0], 16);
    for (int i = 0; i < 4; ++i)
        if ((registers[0][i] & 0x7F800000u) == 0x7F800000u) record.limit[i] = 3.4028234663852886e38f;  // no limit
    std::memcpy(record.scale, registers[1], 16);
    std::memcpy(record.offset, registers[2], 16);
    std::memcpy(record.matrix, registers[3], 64);
    std::memcpy(record.data, first, 16);
    if (vertices > 1u) std::memcpy(record.data + 16u, vu_memory + base * 16u, (vertices - 1u) * 16u);
    std::memcpy(record.data + vertices * 16u, vu_memory + (base + 63u) * 16u, vertices * 16u);
    std::memcpy(record.data + vertices * 32u, vu_memory + (base + 127u) * 16u, vertices * 16u);
}

}  // namespace gt4::strip3d
