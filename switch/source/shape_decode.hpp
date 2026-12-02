// Native shape draw, step S1 (docs/switch/NATIVE-3D.md): the vertex arrays of a model piece from its VIF data,
// without the VIF unit and without VU1.
//
// A piece is the VIF data behind one REF tag of a shape draw (guest 0x0049D328). For a piece of data variant 4
// (bits 5 to 7 of the command's byte at +8) the codes are, relative to TOPS: one V3-32 at 192 (the first three
// words of the strip packet's GIF tag), V3-16 positions at 0 (often as differences: STMOD 2 with a STROW before),
// V4-8 colours at 128, V2-16 texture coordinates at 64, and a masked S-8 at 64 that writes word 3 only (the strip
// records). The game then starts VU1 at a stub that reaches program 0x0080 with ITOP 16, which turns x, y, z of the
// position rows into floats (itof0) and x, y of the texture coordinate rows into floats (itof12), and after it a
// strip loop. This file does the unpack by the rules of the runtime's VIF (ps2-web-recomp runtime/src/vif.cpp)
// and those two conversions. The result is what the strip loop reads from VU memory, bit for bit.
//
// Checked on the PC: tools/emu-debug/shape_decode.py (the reference, itself compared with VU memory captured on
// the console) and tools/emu-debug/shape_decode_test.sh (this file against the reference on every piece of a
// capture).
#pragma once

#include <cstdint>
#include <cstring>

namespace gt4::shape {

constexpr std::uint32_t kMaxVertices = 64;  // the strip loops' buffers hold 64
constexpr std::uint32_t kMaxStrips = 20;

struct Decoded {
    std::uint32_t vertices = 0;
    std::uint32_t strips = 0;
    std::uint16_t count[kMaxStrips] = {};        // vertices of each strip
    std::uint32_t tag[4] = {};                   // row 192: the strip packet's GIF tag
    // Rows as the strip loop reads them, 16 bytes each: positions (floats x, y, z; word 3 as unpacked), texture
    // coordinates (floats x, y; words 2 and 3 as unpacked), colours (four integers).
    std::uint32_t positions[kMaxVertices][4] = {};
    std::uint32_t coordinates[kMaxVertices][4] = {};
    std::uint32_t colours[kMaxVertices][4] = {};
};

namespace detail {

inline std::uint32_t float_bits(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, 4);
    return bits;
}

}  // namespace detail

// Decodes a piece of data variant 4. `words` is the piece's VIF data. Returns false, with `out` in no particular
// state, for anything it does not handle: a VIF code other than NOP, STCYCL, STMOD, STMASK, STROW, STCOL and
// UNPACK, an unpack that is not relative to TOPS, a V4-5 unpack, a cycle that fills rows, a row outside 0 to 255,
// more than 64 vertices or 20 strips, a strip record that is not a multiple of three.
inline bool decode_variant4(const std::uint32_t *words, std::uint32_t word_count, Decoded &out) {
    static thread_local std::uint32_t rows[256][4];
    static thread_local bool written[256];
    std::memset(written, 0, sizeof written);
    std::memset(rows, 0, sizeof rows);
    const std::uint8_t *bytes = reinterpret_cast<const std::uint8_t *>(words);
    std::uint32_t cl = 1, wl = 1, mode = 0, mask = 0;
    std::uint32_t row[4] = {0, 0, 0, 0}, col[4] = {0, 0, 0, 0};
    std::uint32_t at = 0;
    while (at < word_count) {
        const std::uint32_t code = words[at++];
        const std::uint32_t command = (code >> 24) & 0x7Fu, num = (code >> 16) & 0xFFu, imm = code & 0xFFFFu;
        if (command == 0x00u) continue;
        if (command == 0x01u) {
            cl = imm & 0xFFu;
            wl = (imm >> 8) & 0xFFu;
            continue;
        }
        if (command == 0x05u) {
            mode = imm & 3u;
            continue;
        }
        if (command == 0x20u) {
            if (at + 1u > word_count) return false;
            mask = words[at++];
            continue;
        }
        if (command == 0x30u || command == 0x31u) {
            if (at + 4u > word_count) return false;
            std::memcpy(command == 0x30u ? row : col, words + at, 16);
            at += 4u;
            continue;
        }
        if (command < 0x60u) return false;
        const std::uint32_t vn = (command >> 2) & 3u, vl = command & 3u;
        const bool masked = (command & 0x10u) != 0u, usn = (imm & 0x4000u) != 0u;
        if (!(imm & 0x8000u) || wl > cl || wl == 0u || (vn == 3u && vl == 3u) || mode == 3u) return false;
        const std::uint32_t n = num ? num : 256u;
        const std::uint32_t components = vn + 1u, bits = 32u >> vl;
        const std::uint32_t payload_words = (n * components * bits + 31u) / 32u;
        if (at + payload_words > word_count) return false;
        std::uint32_t address = imm & 0x3FFu;
        std::size_t byte_at = static_cast<std::size_t>(at) * 4u;
        std::uint32_t cycle = 0;
        for (std::uint32_t k = 0; k < n; ++k) {
            std::uint32_t value[4] = {0, 0, 0, 0};
            for (std::uint32_t j = 0; j < components; ++j) {
                if (bits == 32u) {
                    std::memcpy(&value[j], bytes + byte_at, 4);
                } else if (bits == 16u) {
                    std::uint16_t h;
                    std::memcpy(&h, bytes + byte_at, 2);
                    value[j] = usn ? h : static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int16_t>(h)));
                } else {
                    const std::uint8_t b = bytes[byte_at];
                    value[j] = usn ? b : static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(b)));
                }
                byte_at += bits / 8u;
            }
            if (components == 1u) {
                value[1] = value[2] = value[3] = value[0];
            } else if (components == 2u) {
                value[2] = value[0];
                value[3] = value[1];
            }
            if (address >= 256u) return false;
            written[address] = true;
            const std::uint32_t mask_row = cycle < 3u ? cycle : 3u;
            for (std::uint32_t j = 0; j < 4u; ++j) {
                const std::uint32_t m = masked ? (mask >> ((mask_row * 4u + j) * 2u)) & 3u : 0u;
                if (m == 3u) continue;
                if (m == 1u) {
                    rows[address][j] = row[j];
                } else if (m == 2u) {
                    rows[address][j] = col[mask_row];
                } else if (mode == 1u) {
                    rows[address][j] = value[j] + row[j];
                } else if (mode == 2u) {
                    rows[address][j] = value[j] + row[j];
                    row[j] = rows[address][j];
                } else {
                    rows[address][j] = value[j];
                }
            }
            ++address;
            if (++cycle >= wl) {
                address += cl - wl;
                cycle = 0;
            }
        }
        at += payload_words;
    }

    // Strip records: row 64 word 3 is the number of strips, rows 65.. word 3 three times each strip's triangles.
    out.strips = rows[64][3] & 0xFFFFu;
    if (out.strips == 0u || out.strips > kMaxStrips || !written[192]) return false;
    out.vertices = 0;
    for (std::uint32_t s = 0; s < out.strips; ++s) {
        const std::uint32_t length = rows[65u + s][3] & 0xFFFFu;
        if (length % 3u != 0u) return false;
        out.count[s] = static_cast<std::uint16_t>(length / 3u + 2u);
        out.vertices += out.count[s];
    }
    if (out.vertices > kMaxVertices) return false;
    std::memcpy(out.tag, rows[192], 16);
    for (std::uint32_t k = 0; k < out.vertices; ++k) {
        if (!written[k] || !written[64u + k] || !written[128u + k]) return false;
        for (int j = 0; j < 3; ++j)
            out.positions[k][j] = detail::float_bits(static_cast<float>(static_cast<std::int32_t>(rows[k][j])));  // itof0
        out.positions[k][3] = rows[k][3];
        for (int j = 0; j < 2; ++j)
            out.coordinates[k][j] =
                detail::float_bits(static_cast<float>(static_cast<std::int32_t>(rows[64u + k][j])) * (1.0f / 4096.0f));  // itof12
        out.coordinates[k][2] = rows[64u + k][2];
        out.coordinates[k][3] = rows[64u + k][3];
        std::memcpy(out.colours[k], rows[128u + k], 16);
    }
    return true;
}

}  // namespace gt4::shape
