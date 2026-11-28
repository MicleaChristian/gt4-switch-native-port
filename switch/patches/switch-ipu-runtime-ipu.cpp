#include "ipu/ipu.hpp"

#include "ipu/tables.hpp"
#include "dmac.hpp"
#include "hw.hpp"
#include "ipu_fast.hpp"

#include "ps2/state.hpp"

#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include "video/mpeg2_decoder.h"  // NX-2026-11-27-CF: native/third_party/gt3r_video (GT3 Revisited, MIT)
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

// NX-2026-11-27-BX: defined further down, with the other Switch perf counters.
extern "C" {
extern unsigned long long gt4_ipu_kind_ticks[16];  // host time in run_command by command code
extern unsigned long long gt4_ipu_csc_mb[2];       // CSC macroblocks: [0] byte-aligned stream, [1] not
// NX-2026-11-27-CC: measuring switch (file `ipustub.on`, set in game_main_nx.cpp): the inverse DCT
// and the colour conversion are skipped and every video shows flat grey. Never on by default.
extern int gt4_ipu_stub;
// NX-2026-11-27-CF: native movie decoding on (1) or off (0, file `nativemovie.off`); see the block
// "native movie path" further down. Set in game_main_nx.cpp before the game starts.
extern int gt4_movie_native;
// NX-2026-11-27-CT: movie pictures straight to a GPU texture, see native_csc. The two variables
// are defined at the end of this file.
void gt4_movie_gpu_publish_tiles(const std::uint8_t *tiles, int mbw, int mbh);
extern unsigned gt4_movie_rgba_base, gt4_movie_rgba_bytes;
}

namespace ps2::ipu {

namespace {

using namespace tables;

struct NeedData {};
struct BadCode {};

constexpr std::uint32_t kEcd = 0x4000u, kScd = 0x8000u, kReset = 0x40000000u;
constexpr std::size_t kFifoBytes = 128;

constexpr std::uint8_t kDefaultIntra[64] = {
    8,  16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37, 19, 22, 26, 27, 29, 34, 34, 38, 22, 22, 26, 27, 29, 34, 37, 40,
    22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32, 35, 40, 48, 58, 26, 27, 29, 34, 38, 46, 56, 69, 27, 29, 35, 38, 46, 56, 69, 83,
};

constexpr std::uint8_t kNonLinearScale[32] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  10, 12, 14, 16, 18, 20, 22,
                                              24, 28, 32, 36, 40, 44, 48, 52, 56, 64, 72, 80, 88, 96, 104, 112};

struct Entry {
    std::uint8_t length = 0;
    std::uint32_t value = 0;
};

struct Lookup {
    unsigned bits = 0;
    std::vector<Entry> entries;
};

struct DctEntry {
    std::uint8_t length = 0;
    std::uint8_t run = 0;
    std::int16_t level = 0;
};

struct DctLookup {
    unsigned bits = 0;
    std::vector<DctEntry> entries;
};

template <std::size_t N>
Lookup build(const Vlc (&table)[N]) {
    Lookup l;
    for (const Vlc &e : table) l.bits = std::max<unsigned>(l.bits, e.length);
    l.entries.resize(std::size_t{1} << l.bits);
    for (const Vlc &e : table) {
        const unsigned shift = l.bits - e.length;
        for (std::uint32_t i = 0; i < (1u << shift); ++i) l.entries[(static_cast<std::uint32_t>(e.code) << shift) | i] = {e.length, e.value};
    }
    return l;
}

template <std::size_t N>
DctLookup build(const Dct (&table)[N]) {
    DctLookup l;
    for (const Dct &e : table) l.bits = std::max<unsigned>(l.bits, e.length);
    l.entries.resize(std::size_t{1} << l.bits);
    for (const Dct &e : table) {
        const unsigned shift = l.bits - e.length;
        for (std::uint32_t i = 0; i < (1u << shift); ++i) l.entries[(static_cast<std::uint32_t>(e.code) << shift) | i] = {e.length, e.run, e.level};
    }
    return l;
}

struct Tables {
    Lookup mbai = build(kMbAddressIncrement), mb_i = build(kMbTypeI), mb_p = build(kMbTypeP), mb_b = build(kMbTypeB);
    Lookup motion = build(kMotionCode), dmv = build(kDmVector), dc_luma = build(kDcSizeLuma), dc_chroma = build(kDcSizeChroma);
    Lookup cbp = build(kCodedBlockPattern);
    DctLookup dct0 = build(kDctTable0), dct1 = build(kDctTable1);
    double cosines[8][8];
    double cosines_by_u[8][8];  // IN-490: cosines[x][u] as [u][x]

    Tables() {
        for (int x = 0; x < 8; ++x)
            for (int u = 0; u < 8; ++u)
                cosines_by_u[u][x] = cosines[x][u] = (u ? 0.5 : 0.5 / std::sqrt(2.0)) * std::cos((2 * x + 1) * u * 3.14159265358979323846 / 16.0);
    }
};

// IN-490: an object of this file, not a function-local static with a check on every table read.
const Tables g_tables;

inline const Tables &tables() { return g_tables; }

enum Command { kBclr, kIdec, kBdec, kVdec, kFdec, kSetiq, kSetvq, kCsc, kPack, kSetth };

std::vector<std::uint8_t> g_in;
std::size_t g_bit = 0;
std::vector<std::uint8_t> g_out;
std::size_t g_out_pos = 0;

std::uint32_t g_ctrl = 0, g_result = 0, g_command = 0;
int g_last = -1;
bool g_busy = false, g_decoding = false, g_interrupt = true, g_starved = false;
int g_phase = 0;
std::uint32_t g_qsc = 0, g_count = 0;
bool g_first = true;
std::uint8_t g_intra_iq[64], g_nonintra_iq[64];
std::uint16_t g_vqclut[16];
std::uint16_t g_th0 = 0, g_th1 = 0;
std::int16_t g_dc[3];
std::uint64_t g_commands[16], g_stalls = 0, g_out_qwords = 0;

// NX-2026-11-27-CF: native movie path, stream bookkeeping. Positions are byte offsets from the
// start of the stream (the last BCLR). g_nm_base is the offset of g_in[0]; g_nm_fed is how far
// the native decoder has been fed; g_nm_tee holds the bytes [g_nm_fed, g_nm_base) that commit()
// dropped from g_in before the decoder saw them (the headers the game parses itself).
std::vector<std::uint8_t> g_nm_tee;
std::uint64_t g_nm_base = 0, g_nm_fed = 0;
bool g_nm_wait = false;    // the game's stream feeder is being asked for data: IPU_BP reads "FIFO empty"
bool g_nm_ok = true;       // false after an error, until the next BCLR
bool g_nm_stream = false;  // pictures of the current stream are decoded natively

void nm_capture_dropped(std::size_t drop) {
    if (gt4_movie_native && g_nm_ok && drop != 0 && g_nm_fed < g_nm_base + drop) {
        const std::size_t from = g_nm_fed > g_nm_base ? static_cast<std::size_t>(g_nm_fed - g_nm_base) : 0;
        g_nm_tee.insert(g_nm_tee.end(), g_in.begin() + static_cast<std::ptrdiff_t>(from), g_in.begin() + static_cast<std::ptrdiff_t>(drop));
        if (g_nm_tee.size() > (8u << 20)) {  // nobody is taking it: not a stream for the native decoder
            g_nm_tee.clear();
            g_nm_ok = false;
        }
    }
    g_nm_base += drop;
}

void nm_stream_reset();  // defined with the native movie path

bool pull() {
    std::uint8_t q[16];
    if (!dmac::ipu_pull(q)) return false;
    g_in.insert(g_in.end(), q, q + 16);
    return true;
}

bool have(std::size_t bits) {
    // NX-2026-11-27-BW: the qwords the loop below would pull one by one, in one call.
    const std::size_t need = (g_bit + bits + 7) / 8;
    if (g_in.size() >= need) return true;
    const std::size_t want = (need - g_in.size() + 15) / 16;
    const std::size_t old = g_in.size();
    g_in.resize(old + want * 16);
    const std::size_t got = dmac::ipu_pull_n(g_in.data() + old, want);
    g_in.resize(old + got * 16);
    if (got == want) return true;
    while (g_in.size() * 8 < g_bit + bits)
        if (!pull()) return false;
    return true;
}

std::size_t available() { return g_in.size() * 8 > g_bit ? g_in.size() * 8 - g_bit : 0; }

std::uint32_t bits_at(std::size_t bit, unsigned n) { return gt4::ipu_fast::read_bits(g_in.data(), g_in.size(), bit, n); }

std::uint32_t peek(unsigned n) {
    if (!have(n)) throw NeedData{};
    return bits_at(g_bit, n);
}

std::uint32_t get(unsigned n) {
    const std::uint32_t v = peek(n);
    g_bit += n;
    return v;
}

void skip(unsigned n) {
    if (!have(n)) throw NeedData{};
    g_bit += n;
}

std::uint32_t peek_soft(unsigned n, std::size_t &avail) {
    have(n);
    avail = available();
    return bits_at(g_bit, n);
}

std::uint32_t decode(const Lookup &l) {
    std::size_t avail;
    const Entry &e = l.entries[peek_soft(l.bits, avail)];
    if (!e.length) {
        if (avail < l.bits) throw NeedData{};
        throw BadCode{};
    }
    if (e.length > avail) throw NeedData{};
    g_bit += e.length;
    return e.value;
}

std::uint32_t peek_now() {
    const unsigned n = static_cast<unsigned>(std::min<std::size_t>(32, available()));
    return n ? bits_at(g_bit, n) << (32 - n) : 0u;
}

void commit() {
    const std::size_t drop = std::min(g_bit / 128 * 16, g_in.size() / 16 * 16);
    nm_capture_dropped(drop);  // NX-2026-11-27-CF
    g_in.erase(g_in.begin(), g_in.begin() + static_cast<std::ptrdiff_t>(drop));
    g_bit -= drop * 8;
}

void top_up() {
    // NX-2026-11-27-BW: in one call (was one qword per call).
    if (g_in.size() >= kFifoBytes) return;
    const std::size_t want = (kFifoBytes - g_in.size() + 15) / 16;
    const std::size_t old = g_in.size();
    g_in.resize(old + want * 16);
    const std::size_t got = dmac::ipu_pull_n(g_in.data() + old, want);
    g_in.resize(old + got * 16);
}

unsigned dc_precision() { return (g_ctrl >> 16) & 3u; }
bool alternate_scan() { return g_ctrl & 0x100000u; }
bool intra_vlc_one() { return g_ctrl & 0x200000u; }
bool nonlinear_q() { return g_ctrl & 0x400000u; }
bool mpeg1() { return g_ctrl & 0x800000u; }
unsigned picture_type() { return (g_ctrl >> 24) & 7u; }

int read_dc_diff(int channel) {
    const unsigned size = decode(channel ? tables().dc_chroma : tables().dc_luma) & 0xFFFFu;
    if (!size) return 0;
    const int v = static_cast<int>(get(size));
    return v < (1 << (size - 1)) ? v + 1 - (1 << size) : v;
}

bool read_coefficient(const DctLookup &l, int &run, int &level) {
    std::size_t avail;
    const DctEntry &e = l.entries[peek_soft(l.bits, avail)];
    if (!e.length) {
        if (avail < l.bits) throw NeedData{};
        throw BadCode{};
    }
    if (e.length > avail) throw NeedData{};
    g_bit += e.length;
    if (e.run == kEscape) {
        run = static_cast<int>(get(6));
        if (mpeg1()) {
            int v = static_cast<int>(get(8));
            if (v == 0) v = static_cast<int>(get(8));
            else if (v == 128) v = static_cast<int>(get(8)) - 256;
            else if (v > 128) v -= 256;
            level = v;
        } else {
            const int v = static_cast<int>(get(12));
            level = v & 0x800 ? v - 0x1000 : v;
        }
        return true;
    }
    run = e.run;
    level = get(1) ? -e.level : e.level;
    return true;
}

void idct(const int *in, std::int16_t *out) { gt4::ipu_fast::idct(tables().cosines, tables().cosines_by_u, in, out); }

void decode_block(std::int16_t *out, int channel, bool intra, std::uint32_t qsc) {
    // IN-491: only the coded positions are read below, in the same rising order the loop over 64 visited them.
    int coef[64];
    std::uint8_t coded[64];
    int coded_count = 0;
    int index = 0;
    const DctLookup &table = intra && intra_vlc_one() ? tables().dct1 : tables().dct0;
    const bool table_one = &table == &tables().dct1;
    if (intra) {
        g_dc[channel] = static_cast<std::int16_t>(g_dc[channel] + read_dc_diff(channel));
        coef[0] = g_dc[channel];
        coded[coded_count++] = 0;
        index = 1;
    } else if (peek(1)) {
        coef[0] = get(2) & 1u ? -1 : 1;
        coded[coded_count++] = 0;
        index = 1;
    }
    for (;;) {
        int run = 0, level = 0;
        // IN-491: with 32 bits at hand one read answers the end of block, the code and its sign: three reads per coefficient
        // were the largest part of the decoder. Fewer bits, or an escape code, take the donor's way.
        if (available() >= 32) {
            const std::uint32_t window = bits_at(g_bit, 32);
            if (index && (table_one ? (window >> 28) == 6u : (window >> 30) == 2u)) {
                g_bit += table_one ? 4 : 2;
                break;
            }
            const DctEntry &e = table.entries[window >> (32 - table.bits)];
            if (!e.length) throw BadCode{};
            if (e.run != kEscape) {
                g_bit += e.length + 1u;
                run = e.run;
                level = (window >> (31 - e.length)) & 1u ? -e.level : e.level;
                index += run;
                if (index >= 64) throw BadCode{};
                coded[coded_count++] = static_cast<std::uint8_t>(index);
                coef[index++] = level;
                continue;
            }
        }
        if (index) {
            if (table_one ? peek(4) == 6u : peek(2) == 2u) {
                skip(table_one ? 4 : 2);
                break;
            }
        }
        read_coefficient(table, run, level);
        index += run;
        if (index >= 64) throw BadCode{};
        coded[coded_count++] = static_cast<std::uint8_t>(index);
        coef[index++] = level;
    }
    const std::uint8_t *scan = alternate_scan() ? kAlternate : kZigzag;
    const std::uint8_t *weights = intra ? g_intra_iq : g_nonintra_iq;
    const int scale = mpeg1() || !nonlinear_q() ? static_cast<int>(qsc) * 2 : kNonLinearScale[qsc & 31u];
    int f[64] = {};
    int sum = 0;
    for (int i = 0; i < coded_count; ++i) {
        const int k = coded[i];
        const int v = coef[k];
        const int r = scan[k];
        int x;
        if (intra && k == 0) {
            x = v * (8 >> dc_precision());
        } else {
            if (!v) continue;
            const int sign = v > 0 ? 1 : -1;
            x = intra ? (v * weights[r] * scale * 2) / 32 : ((2 * v + sign) * weights[r] * scale) / 32;
            if (mpeg1() && x && !(x & 1)) x -= sign;
        }
        x = std::clamp(x, -2048, 2047);
        f[r] = x;
        sum += x;
    }
    if (!mpeg1() && !(sum & 1)) f[63] += f[63] & 1 ? -1 : 1;
    if (gt4_ipu_stub) {  // NX-2026-11-27-CC: measuring switch, see the declaration
        for (int i = 0; i < 64; ++i) out[i] = 0;
        return;
    }
    idct(f, out);
}

void decode_macroblock(std::int16_t *raw, bool intra, bool field, bool dc_reset, std::uint32_t qsc) {
    const unsigned cbp = intra ? 0x3Fu : decode(tables().cbp) & 0xFFu;
    if (dc_reset) g_dc[0] = g_dc[1] = g_dc[2] = static_cast<std::int16_t>(128 << dc_precision());
    std::int16_t blocks[6][64] = {};
    for (int b = 0; b < 6; ++b)
        if (cbp & (32u >> b)) decode_block(blocks[b], b < 4 ? 0 : b - 3, intra, qsc);
    for (int i = 0; i < 8; ++i) {
        const int top = field ? 2 * i : i, bottom = field ? 2 * i + 1 : i + 8;
        std::memcpy(raw + top * 16, blocks[0] + i * 8, 16);
        std::memcpy(raw + top * 16 + 8, blocks[1] + i * 8, 16);
        std::memcpy(raw + bottom * 16, blocks[2] + i * 8, 16);
        std::memcpy(raw + bottom * 16 + 8, blocks[3] + i * 8, 16);
    }
    std::memcpy(raw + 256, blocks[4], 128);
    std::memcpy(raw + 320, blocks[5], 128);
}

void convert(const std::uint8_t *raw, bool rgb16) {
    std::uint8_t pixels[1024];
    if (gt4_ipu_stub) {  // NX-2026-11-27-CC: measuring switch, see the declaration
        const std::size_t stub_size = rgb16 ? 512u : 1024u;
        std::memset(pixels, 0x80, stub_size);
        g_out.insert(g_out.end(), pixels, pixels + stub_size);
        return;
    }
    const std::size_t size = gt4::ipu_fast::convert(raw, rgb16, g_th0, g_th1, pixels);
    g_out.insert(g_out.end(), pixels, pixels + size);
}

void emit_raw16(const std::int16_t *raw) {
    const auto *bytes = reinterpret_cast<const std::uint8_t *>(raw);
    g_out.insert(g_out.end(), bytes, bytes + 768);
}

bool start_code_follows() {
    std::size_t avail;
    const std::uint32_t next = peek_soft(8, avail);
    return avail >= 8 && next == 0;
}

template <typename F>
bool atomic(F &&body) {
    const std::size_t bit = g_bit;
    std::int16_t dc[3];
    std::memcpy(dc, g_dc, sizeof dc);
    const std::size_t out = g_out.size();
    try {
        body();
        return true;
    } catch (const NeedData &) {
        ++g_stalls;
        g_bit = bit;
        std::memcpy(g_dc, dc, sizeof dc);
        g_out.resize(out);
        return false;
    }
}

bool run_idec() {
    const bool dtd = (g_command >> 24) & 1u, rgb16 = (g_command >> 27) & 1u;
    for (;;) {
        bool ok = true;
        switch (g_phase) {
        case 0:
            ok = atomic([&] { skip(g_command & 0x3Fu); });
            if (ok) g_phase = 1;
            break;
        case 1:
            ok = atomic([&] {
                const std::uint32_t type = decode(tables().mb_i) & 0xFFFFu;
                const bool field = dtd && get(1);
                std::uint32_t qsc = g_qsc;
                if (type & 0x10u) qsc = get(5);
                std::int16_t raw[384];
                decode_macroblock(raw, true, field, g_first, qsc);
                std::uint8_t raw8[384];
                for (int i = 0; i < 384; ++i) raw8[i] = static_cast<std::uint8_t>(std::clamp<int>(raw[i], 0, 255));
                convert(raw8, rgb16);
                g_qsc = qsc;
            });
            if (ok) {
                g_first = false;
                g_phase = 2;
            }
            break;
        case 2:
            ok = atomic([&] {
                std::size_t avail;
                const std::uint32_t next = peek_soft(8, avail);
                if (avail < 8) throw NeedData{};
                if (next == 0) {
                    g_bit = (g_bit + 7) & ~std::size_t{7};
                    g_phase = 3;
                    return;
                }
                std::uint32_t v;
                do v = decode(tables().mbai) & 0xFFFFu;
                while (v == 0x22u || v == 0x23u);
                g_phase = 1;
            });
            break;
        case 3:
            ok = atomic([&] {
                for (;;) {
                    std::size_t avail;
                    const std::uint32_t code = peek_soft(24, avail);
                    if (avail < 24 || code == 1) {
                        g_phase = 4;
                        return;
                    }
                    if (code != 0) throw BadCode{};
                    g_bit += 8;
                }
            });
            break;
        default:
            g_ctrl |= kScd;
            return true;
        }
        if (!ok) return false;
        commit();
    }
}

bool run_command() {
    const std::uint32_t cmd = g_command;
    switch (cmd >> 28) {
    case kBclr:
        nm_stream_reset();  // NX-2026-11-27-CF: a new stream starts
        g_in.clear();
        g_bit = cmd & 0x7Fu;
        return true;
    case kIdec:
        return run_idec();
    case kBdec: {
        const bool ok = atomic([&] {
            skip(cmd & 0x3Fu);
            std::int16_t raw[384];
            decode_macroblock(raw, (cmd >> 27) & 1u, (cmd >> 25) & 1u, (cmd >> 26) & 1u, (cmd >> 16) & 0x1Fu);
            emit_raw16(raw);
        });
        if (!ok) return false;
        commit();
        if (start_code_follows()) {
            g_ctrl |= kScd;
            g_interrupt = false;
        }
        return true;
    }
    case kVdec: {
        // NX-2026-11-27-BL: as for FDEC, for the skipped bits.
        if (!have(cmd & 0x3Fu)) {
            ++g_stalls;
            return false;
        }
        const bool ok = atomic([&] {
            skip(cmd & 0x3Fu);
            const Lookup *table = nullptr;
            switch ((cmd >> 26) & 3u) {
            case 0: table = &tables().mbai; break;
            case 1:
                switch (picture_type()) {
                case 1: table = &tables().mb_i; break;
                case 2: table = &tables().mb_p; break;
                case 3: table = &tables().mb_b; break;
                default: throw BadCode{};
                }
                break;
            case 2: table = &tables().motion; break;
            default: table = &tables().dmv; break;
            }
            g_result = decode(*table);
        });
        if (ok) commit();
        return ok;
    }
    case kFdec: {
        // NX-2026-11-27-BL: the same stall without a C++ exception (a throw costs several
        // microseconds on the Switch). have() pulls exactly what skip() and peek() would have
        // pulled before giving up, and nothing else is changed by a stalled FDEC.
        if (!have((cmd & 0x3Fu) + 32u)) {
            ++g_stalls;
            return false;
        }
        const bool ok = atomic([&] {
            skip(cmd & 0x3Fu);
            g_result = peek(32);
        });
        if (ok) commit();
        return ok;
    }
    case kSetiq: {
        std::uint8_t *matrix = (cmd >> 27) & 1u ? g_nonintra_iq : g_intra_iq;
        std::uint8_t values[64];
        const bool ok = atomic([&] {
            skip(cmd & 0x3Fu);
            for (std::uint8_t &v : values) v = static_cast<std::uint8_t>(get(8));
        });
        if (!ok) return false;
        for (int k = 0; k < 64; ++k) matrix[kZigzag[k]] = values[k];
        commit();
        return true;
    }
    case kSetvq: {
        std::uint16_t values[16];
        const bool ok = atomic([&] {
            skip(cmd & 0x3Fu);
            for (std::uint16_t &v : values) v = static_cast<std::uint16_t>(get(16));
        });
        if (!ok) return false;
        std::memcpy(g_vqclut, values, sizeof values);
        commit();
        return true;
    }
    case kCsc:
        while (g_count) {
            std::uint8_t raw[384];
            const bool ok = atomic([&] {
                // IN-491: GT4 reassembles its pictures on the EE and sends them through CSC: 384 reads of 8 bits per
                // macroblock were half of the decoder. Bytes are bytes when the stream sits on a byte boundary.
                if ((g_bit & 7u) == 0) {
                    if (!have(384 * 8)) throw NeedData{};
                    std::memcpy(raw, g_in.data() + (g_bit >> 3), 384);
                    g_bit += 384 * 8;
                    ++gt4_ipu_csc_mb[0];
                } else {
                    // NX-2026-11-27-BX: the same 384 bytes get(8) returns, taken from byte pairs
                    // (a byte of the stream at bit offset s is the low 8 - s bits of one byte and
                    // the top s bits of the next). have() makes the last, partly used byte present.
                    if (!have(384 * 8)) throw NeedData{};
                    const std::uint8_t *p = g_in.data() + (g_bit >> 3);
                    const unsigned sh = static_cast<unsigned>(g_bit & 7u);
                    for (int i = 0; i < 384; ++i) raw[i] = static_cast<std::uint8_t>((p[i] << sh) | (p[i + 1] >> (8u - sh)));
                    g_bit += 384 * 8;
                    ++gt4_ipu_csc_mb[1];
                }
                convert(raw, (cmd >> 27) & 1u);
            });
            if (!ok) return false;
            commit();
            --g_count;
        }
        return true;
    case kSetth:
        g_th0 = static_cast<std::uint16_t>(cmd & 0x1FFu);
        g_th1 = static_cast<std::uint16_t>((cmd >> 16) & 0x1FFu);
        return true;
    default:
        std::fprintf(stderr, "[ipu] command 0x%08X is not implemented\n", cmd);
        return true;
    }
}

}  // namespace
}  // namespace ps2::ipu

// NX-2026-11-27-BL: host time inside a command write (IPU_CMD), split by step, for the Switch perf
// log. Index: 0 whole write, 1 run_command, 2 drain, 3 top_up. Calls by command code in
// gt4_ipu_cmds[16]. Run BK: 33,000 command writes per frame on the intro video at 450 ns each.
extern "C" {
unsigned long long gt4_ipu_ticks[4] = {};
unsigned long long gt4_ipu_cmds[16] = {};
unsigned long long gt4_ipu_stalls = 0;  // commands that ran out of stream (total)
unsigned long long gt4_ipu_kind_ticks[16] = {};
unsigned long long gt4_ipu_csc_mb[2] = {};
int gt4_ipu_stub = 0;
int gt4_movie_native = 1;
}

namespace ps2::ipu {
namespace {

inline unsigned long long prof_tick() {
#if defined(__aarch64__)
    unsigned long long v;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(v));
    return v;
#else
    return 0;
#endif
}

void drain() {
    // NX-2026-11-27-BW: in one call (was one qword per call).
    if (g_out_pos + 16 <= g_out.size()) {
        const std::size_t pushed = dmac::ipu_push_n(g_out.data() + g_out_pos, (g_out.size() - g_out_pos) / 16);
        g_out_pos += pushed * 16;
        g_out_qwords += pushed;
    }
    if (g_out_pos == g_out.size()) {
        g_out.clear();
        g_out_pos = 0;
    }
}

void step() {
    const unsigned long long t0 = prof_tick();
    if (g_busy && g_decoding) {
        try {
            g_starved = !run_command();
            if (!g_starved) g_decoding = false;
        } catch (const BadCode &) {
            std::fprintf(stderr, "[ipu] bad code in command 0x%08X\n", g_command);
            g_ctrl |= kEcd;
            g_decoding = false;
            g_busy = false;
        }
    }
    const unsigned long long t1 = prof_tick();
    gt4_ipu_kind_ticks[(g_command >> 28) & 15u] += t1 - t0;  // NX-2026-11-27-BX
    drain();
    if (g_busy && !g_decoding && g_out.empty()) {
        g_busy = false;
        if (g_interrupt) hw::intc_raise(8);
    }
    const unsigned long long t2 = prof_tick();
    top_up();
    const unsigned long long t3 = prof_tick();
    gt4_ipu_ticks[1] += t1 - t0;
    gt4_ipu_ticks[2] += t2 - t1;
    gt4_ipu_ticks[3] += t3 - t2;
    gt4_ipu_stalls = g_stalls;
}

}

// ------------------------------------------------------------------ native movie path (CF)
// NX-2026-11-27-CF. The game decodes its movies with a library of its own (guest 0x00562000 to
// 0x00569000) that drives the IPU macroblock by macroblock and does motion compensation in game
// code: about 55 ms of the main thread per picture on the Switch at the stock clock. Here the
// pictures are decoded by the MPEG-2 decoder of GT3 Revisited (native/third_party/gt3r_video, MIT)
// and the library keeps everything else: it still finds and parses the headers, runs its loop,
// its semaphores and its callbacks. Two places of the translated code call in here
// (tools/switch_native_movie_patch.py adds the calls to unit_0118.cpp):
//
//  - gt4_movie_skip_picture, at guest 0x00563F70, where the library would decode the slices of a
//    picture. The stream is advanced to the first start code that is not a slice, every stream
//    byte not yet seen by the native decoder (the headers before the picture, then the slices) is
//    pushed to it, and the library continues at its "picture done" step (0x00563680). When the
//    stream runs dry the library's own feeder (0x0054D888) is called, returning here.
//  - gt4_movie_native_csc, at guest 0x00562A70, where the game's picture callback converts a
//    whole picture to RGBA with the IPU. The next picture in display order is taken from the
//    native decoder and written in the layout the IPU produces (one 16x16 block of RGBA after
//    another), with the IPU's own conversion formula.
//
// The library hands pictures to its callback in display order by the usual rule (a B picture at
// once, a reference when the next reference is decoded, the last one at the end of the
// sequence), which is the order the native decoder outputs them in. `nativemovie.off` next to
// the program turns all of this off.
namespace {

gt3r::video::Mpeg2Decoder *g_nm_dec = nullptr;
gt3r::video::Frame g_nm_frame;
bool g_nm_scanning = false;
std::uint64_t g_nm_scan = 0;  // stream offset the search for the end of the slices has reached
std::uint64_t g_nm_pictures = 0, g_nm_frames_out = 0, g_nm_missing = 0, g_nm_starves = 0, g_nm_errors = 0;
unsigned long long g_nm_decode_ticks = 0, g_nm_csc_ticks = 0;
std::uint64_t g_nm_report_at = 0;

void nm_stream_reset() {
    g_nm_tee.clear();
    g_nm_base = 0;
    g_nm_fed = 0;
    g_nm_wait = false;
    g_nm_ok = true;
    g_nm_stream = false;
    g_nm_scanning = false;
    g_nm_scan = 0;
    if (g_nm_dec) {
        delete g_nm_dec;
        g_nm_dec = nullptr;
    }
}

extern "C" {
extern unsigned long long gt4_movie_feed_idles; // NX-2026-11-27-CR, defined at the end of this file
}
void nm_report() {
    if (g_nm_pictures < g_nm_report_at) return;
    g_nm_report_at = g_nm_pictures + 120;
    const double per_ms = 19200.0;  // counter ticks per millisecond on the Switch
    const double n = static_cast<double>(g_nm_pictures ? g_nm_pictures : 1);
    std::fprintf(stderr,
                 "[movie] native: pictures=%llu shown=%llu missing=%llu starves=%llu errors=%llu | decode %.2f ms/picture, colour "
                 "%.2f ms/picture | %dx%d | feed_idles=%llu\n",
                 static_cast<unsigned long long>(g_nm_pictures), static_cast<unsigned long long>(g_nm_frames_out),
                 static_cast<unsigned long long>(g_nm_missing), static_cast<unsigned long long>(g_nm_starves),
                 static_cast<unsigned long long>(g_nm_errors), static_cast<double>(g_nm_decode_ticks) / per_ms / n,
                 static_cast<double>(g_nm_csc_ticks) / per_ms / static_cast<double>(g_nm_frames_out ? g_nm_frames_out : 1),
                 g_nm_frame.width, g_nm_frame.height, gt4_movie_feed_idles);
}

}  // namespace

bool native_skip_picture(Cpu &c) {
    if (!gt4_movie_native || !g_nm_ok) return false;
    const unsigned long long t0 = prof_tick();
    if (!g_nm_scanning) {
        g_nm_scanning = true;
        g_nm_scan = g_nm_base + (g_bit + 7) / 8;
    }
    std::size_t found = ~std::size_t{0};
    for (;;) {
        std::size_t i = static_cast<std::size_t>(g_nm_scan - g_nm_base);
        const std::size_t n = g_in.size();
        while (i + 3 < n) {
            if (g_in[i + 2] > 1) {
                i += 3;
                continue;
            }
            if (g_in[i] != 0 || g_in[i + 1] != 0 || g_in[i + 2] != 1) {
                ++i;
                continue;
            }
            const std::uint8_t code = g_in[i + 3];
            if (code >= 0x01 && code <= 0xAF) {  // a slice of this picture
                i += 4;
                continue;
            }
            found = i;
            break;
        }
        g_nm_scan = g_nm_base + i;
        if (found != ~std::size_t{0}) break;
        if (g_in.size() > (4u << 20)) {  // no end in 4 MiB: not a stream this path understands
            std::fprintf(stderr, "[movie] native: no end of picture found in 4 MiB, native decoding off for this stream\n");
            g_nm_ok = false;
            g_nm_scanning = false;
            ++g_nm_errors;
            return false;  // nothing was consumed: the library decodes this picture itself
        }
        const std::size_t before = g_in.size();
        have((g_in.size() * 8 > g_bit ? g_in.size() * 8 - g_bit : 0) + 4096u * 8u);
        if (g_in.size() == before) {
            // The stream is dry: run the library's feeder and come back to this address.
            ++g_nm_starves;
            g_nm_wait = true;
            g_nm_decode_ticks += prof_tick() - t0;
            c.r[31].sd[0] = static_cast<std::int32_t>(0x00563F70u);
            c.pc = 0x0054D888u;
            return true;
        }
    }

    // Feed the decoder: what commit() dropped since the last picture, then g_in up to and including
    // the 00 00 01 of the start code found (the decoder handles a slice when it sees the next
    // start code prefix).
    try {
        if (!g_nm_dec) g_nm_dec = new gt3r::video::Mpeg2Decoder();
        if (!g_nm_tee.empty()) {
            g_nm_dec->push(g_nm_tee.data(), g_nm_tee.size());
            g_nm_tee.clear();
        }
        const std::size_t from = g_nm_fed > g_nm_base ? static_cast<std::size_t>(g_nm_fed - g_nm_base) : 0;
        const std::size_t to = found + 3;
        if (to > from) g_nm_dec->push(g_in.data() + from, to - from);
        g_nm_fed = g_nm_base + to;
        g_nm_dec->finish_current_picture();
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[movie] native: decoder error (%s), native decoding off for this stream\n", e.what());
        g_nm_ok = false;
        ++g_nm_errors;
    }
    ++g_nm_pictures;
    g_nm_stream = true;
    g_nm_scanning = false;

    // The library's position: at the start code found.
    g_bit = found * 8;
    commit();

    // What the library does after its slice loop (0x00563F78 onwards): restore, then go to the
    // "picture done" step with the picture number.
    const std::uint32_t sp = c.r[29].w[0];
    c.r[4].d[0] = c.r[17].d[0];
    c.r[31].d[0] = ld64(sp + 16u);
    c.r[17].d[0] = ld64(sp + 8u);
    c.r[16].d[0] = ld64(sp);
    c.r[29].sd[0] = static_cast<std::int32_t>(sp + 32u);
    c.pc = 0x00563680u;
    g_nm_decode_ticks += prof_tick() - t0;
    nm_report();
    return true;
}

#if defined(__aarch64__)
// NX-2026-11-27-CH: one 16x16 macroblock from the decoder's planes straight to 1024 bytes of RGBA,
// 16 pixels at a time. The arithmetic is that of gt4::ipu_fast::convert (the IPU's formula), in
// 32-bit lanes so every intermediate is exact, then narrowed with saturation (the same clamp to
// 0..255): lum = 149 * max(0, Y - 16); R = (lum + 204 Cr + 64) >> 7; G = (lum - 50 Cb - 104 Cr +
// 64) >> 7; B = (lum + 258 Cb + 64) >> 7, Cb and Cr less 128; alpha 0, 0x40 or 0x80 by the largest
// channel against the two thresholds. Run CG: the per-macroblock call cost 5.9 ms per picture.
inline void nm_convert_mb(const std::uint8_t *y, int y_stride, const std::uint8_t *cb, const std::uint8_t *cr, int c_stride,
                          int threshold0, int threshold1, std::uint8_t *out) {
    const uint16x8_t th0 = vdupq_n_u16(static_cast<std::uint16_t>(std::clamp(threshold0, 0, 65535)));
    const uint16x8_t th1 = vdupq_n_u16(static_cast<std::uint16_t>(std::clamp(threshold1, 0, 65535)));
    const int32x4_t round = vdupq_n_s32(64);
    for (int row = 0; row < 16; ++row) {
        const std::uint8_t *yr = y + row * y_stride;
        const uint8x8_t cb8 = vld1_u8(cb + (row / 2) * c_stride);
        const uint8x8_t cr8 = vld1_u8(cr + (row / 2) * c_stride);
        // Each chroma sample covers two pixels.
        const uint8x16_t cbx = vcombine_u8(vzip1_u8(cb8, cb8), vzip2_u8(cb8, cb8));
        const uint8x16_t crx = vcombine_u8(vzip1_u8(cr8, cr8), vzip2_u8(cr8, cr8));
        const uint8x16_t ys = vqsubq_u8(vld1q_u8(yr), vdupq_n_u8(16));
        uint8x8_t rgb[3][2];
        uint8x8_t alpha[2];
        for (int half = 0; half < 2; ++half) {
            const uint16x8_t y16 = vmovl_u8(half ? vget_high_u8(ys) : vget_low_u8(ys));
            const int16x8_t cb16 = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(half ? vget_high_u8(cbx) : vget_low_u8(cbx))), vdupq_n_s16(128));
            const int16x8_t cr16 = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(half ? vget_high_u8(crx) : vget_low_u8(crx))), vdupq_n_s16(128));
            int16x8_t ch[3];
            for (int part = 0; part < 2; ++part) {
                const uint16x4_t yq = part ? vget_high_u16(y16) : vget_low_u16(y16);
                const int16x4_t cbq = part ? vget_high_s16(cb16) : vget_low_s16(cb16);
                const int16x4_t crq = part ? vget_high_s16(cr16) : vget_low_s16(cr16);
                const int32x4_t lum = vaddq_s32(vreinterpretq_s32_u32(vmull_n_u16(yq, 149)), round);
                const int32x4_t r = vshrq_n_s32(vaddq_s32(lum, vmull_n_s16(crq, 204)), 7);
                const int32x4_t g = vshrq_n_s32(vsubq_s32(vsubq_s32(lum, vmull_n_s16(cbq, 50)), vmull_n_s16(crq, 104)), 7);
                const int32x4_t b = vshrq_n_s32(vaddq_s32(lum, vmull_n_s16(cbq, 258)), 7);
                const int16x4_t rn = vqmovn_s32(r), gn = vqmovn_s32(g), bn = vqmovn_s32(b);
                if (part == 0) {
                    ch[0] = vcombine_s16(rn, rn);
                    ch[1] = vcombine_s16(gn, gn);
                    ch[2] = vcombine_s16(bn, bn);
                } else {
                    ch[0] = vcombine_s16(vget_low_s16(ch[0]), rn);
                    ch[1] = vcombine_s16(vget_low_s16(ch[1]), gn);
                    ch[2] = vcombine_s16(vget_low_s16(ch[2]), bn);
                }
            }
            for (int k = 0; k < 3; ++k) rgb[k][half] = vqmovun_s16(ch[k]);
            const uint16x8_t largest = vmovl_u8(vmax_u8(vmax_u8(rgb[0][half], rgb[1][half]), rgb[2][half]));
            // largest < th0 -> 0; else largest < th1 -> 0x40; else 0x80.
            const uint16x8_t ge0 = vcgeq_u16(largest, th0), ge1 = vcgeq_u16(largest, th1);
            const uint16x8_t a = vbslq_u16(ge0, vbslq_u16(ge1, vdupq_n_u16(0x80), vdupq_n_u16(0x40)), vdupq_n_u16(0));
            alpha[half] = vmovn_u16(a);
        }
        uint8x16x4_t px;
        px.val[0] = vcombine_u8(rgb[0][0], rgb[0][1]);
        px.val[1] = vcombine_u8(rgb[1][0], rgb[1][1]);
        px.val[2] = vcombine_u8(rgb[2][0], rgb[2][1]);
        px.val[3] = vcombine_u8(alpha[0], alpha[1]);
        vst4q_u8(out + row * 64, px);
    }
}
#endif

std::uint64_t g_nm_rgba_frame = 0;  // NX-2026-11-27-CT: guest frame of the last picture written, see native_csc

// NX-2026-11-27-CX: the picture buffers of the game that hold a picture converted here.
struct NmBuffer {
    std::uint32_t base = 0, bytes = 0, serial = 0;
    std::uint64_t frame = 0;
};
NmBuffer g_nm_buffers[8];
std::uint32_t g_nm_buffer_serial = 0;

void nm_note_buffer(std::uint32_t base, std::uint32_t bytes) {
    NmBuffer *slot = nullptr;
    for (NmBuffer &b : g_nm_buffers) {
        if (b.bytes != 0u && b.base < base + bytes && base < b.base + b.bytes) {
            if (!slot) slot = &b;       // the same buffer, or one it overlaps: replaced
            else b = NmBuffer{};
        }
    }
    if (!slot) {
        slot = &g_nm_buffers[0];
        for (NmBuffer &b : g_nm_buffers)
            if (b.bytes == 0u || b.frame < slot->frame) slot = (b.bytes == 0u || slot->bytes != 0u) ? &b : slot;
    }
    slot->base = base;
    slot->bytes = bytes;
    slot->serial = ++g_nm_buffer_serial;
    slot->frame = ps2::frame_count();
    gt4_movie_rgba_base = base;
    gt4_movie_rgba_bytes = bytes;
    g_nm_rgba_frame = slot->frame;
}

bool native_csc(Cpu &c) {
    if (!gt4_movie_native || !g_nm_stream || !g_nm_dec) return false;
    const unsigned long long t0 = prof_tick();
    const std::uint32_t dst = c.r[4].w[0] & 0x1FFFFFFFu;
    const std::uint32_t count = c.r[6].w[0];
    bool got = false;
    try {
        got = g_nm_dec->pop(g_nm_frame);
        if (!got) {
            g_nm_dec->flush_reference();  // the end of the sequence: the last reference
            got = g_nm_dec->pop(g_nm_frame);
        }
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[movie] native: decoder error at output (%s)\n", e.what());
        ++g_nm_errors;
    }
    if (got) {
        const int mbw = g_nm_frame.width / 16, mbh = g_nm_frame.height / 16;
        if (static_cast<std::uint32_t>(mbw * mbh) != count || static_cast<std::uint64_t>(dst) + static_cast<std::uint64_t>(count) * 1024u > kRamSize) {
            static unsigned said = 0;
            if (said++ < 4)
                std::fprintf(stderr, "[movie] native: picture %dx%d does not match the game's %u macroblocks at 0x%08X\n",
                             g_nm_frame.width, g_nm_frame.height, count, dst);
            got = false;
        }
    }
    if (got) {
        const int w = g_nm_frame.width, cw = g_nm_frame.chroma_width();
        const int mbw = w / 16, mbh = g_nm_frame.height / 16;
        std::uint8_t *out = g_ram + dst;
        // NX-2026-11-27-CG: the library keeps its macroblocks column by column (all the rows of
        // the first 16-pixel column, then the next column): the game draws a movie as vertical
        // strips. Run CF wrote them row by row and the picture came out as scrambled strips.
        for (int mx = 0; mx < mbw; ++mx) {
            for (int my = 0; my < mbh; ++my) {
#if defined(__aarch64__)
                // NX-2026-11-27-CH: straight from the planes.
                nm_convert_mb(&g_nm_frame.y[static_cast<std::size_t>(my * 16) * w + mx * 16], w,
                              &g_nm_frame.u[static_cast<std::size_t>(my * 8) * cw + mx * 8],
                              &g_nm_frame.v[static_cast<std::size_t>(my * 8) * cw + mx * 8], cw, g_th0, g_th1, out);
                out += 1024;
                continue;
#endif
                std::uint8_t raw[384];
                for (int r = 0; r < 16; ++r) std::memcpy(raw + r * 16, &g_nm_frame.y[static_cast<std::size_t>(my * 16 + r) * w + mx * 16], 16);
                for (int r = 0; r < 8; ++r) {
                    std::memcpy(raw + 256 + r * 8, &g_nm_frame.u[static_cast<std::size_t>(my * 8 + r) * cw + mx * 8], 8);
                    std::memcpy(raw + 320 + r * 8, &g_nm_frame.v[static_cast<std::size_t>(my * 8 + r) * cw + mx * 8], 8);
                }
                gt4::ipu_fast::convert(raw, false, g_th0, g_th1, out);
                out += 1024;
            }
        }
        ++g_nm_frames_out;
        // NX-2026-11-27-CT: the picture also goes to the GS backend as a texture of its own, and the
        // DMA code is told where the game's copy lives so the uploads of it can go without pixels
        // (native/hw_gs/backend_dk/writeback_dk.cpp, top). The game's buffer is still written in
        // full above, so the old path works unchanged whenever the new one is off.
        // NX-2026-11-27-CX: the game keeps several picture buffers and shows one that is older
        // than the last converted (run CW: the buffer address changed from picture to picture and
        // the pieces sent to the GS stopped matching "the last one" after a few frames). Every
        // buffer written here is remembered with a serial number of its content; nothing is
        // copied any more, the GS side reads the game's buffer itself.
        nm_note_buffer(dst, count * 1024u);
    } else {
        ++g_nm_missing;  // the buffer keeps what it had
    }
    c.pc = c.r[31].w[0];  // return to the caller, as the function's own `jr ra` would
    g_nm_csc_ticks += prof_tick() - t0;
    return true;
}

void reset() {
    nm_stream_reset();
    g_in.clear();
    g_out.clear();
    g_bit = g_out_pos = 0;
    g_ctrl = g_result = g_command = 0;
    g_last = -1;
    g_busy = g_decoding = false;
    std::memcpy(g_intra_iq, kDefaultIntra, 64);
    std::fill(std::begin(g_nonintra_iq), std::end(g_nonintra_iq), 16);
    std::memset(g_vqclut, 0, sizeof g_vqclut);
    g_th0 = g_th1 = 0;
    std::memset(g_dc, 0, sizeof g_dc);
}

std::uint32_t read32(std::uint32_t a) {
    switch (a & 0xFFFFFFFCu) {
    case 0x10002000u:
        return g_last == kVdec || g_last == kFdec ? g_result : peek_now();
    case 0x10002004u:
        return g_busy ? 0x80000000u : 0u;
    case 0x10002010u: {
        const std::uint32_t ifc = g_starved ? 0u : static_cast<std::uint32_t>(std::min<std::size_t>(8, g_in.size() / 16));
        const std::uint32_t ofc = static_cast<std::uint32_t>(std::min<std::size_t>(8, (g_out.size() - g_out_pos) / 16));
        return (g_ctrl & ~0x800000FFu) | (g_busy ? 0x80000000u : 0u) | ifc | (ofc << 4);
    }
    case 0x10002020u: {
        if (g_starved) return 0;
        if (g_nm_wait) return 0;  // NX-2026-11-27-CF: makes the library's feeder fetch data (native movie path)
        const std::uint32_t bp = static_cast<std::uint32_t>(g_bit & 127u);
        std::uint32_t ifc = static_cast<std::uint32_t>(g_in.size() / 16 - std::min(g_in.size() / 16, g_bit / 128));
        std::uint32_t fp = 0;
        if (bp && ifc) {
            fp = 1;
            --ifc;
        }
        return (fp << 16) | (std::min<std::uint32_t>(ifc, 8) << 8) | bp;
    }
    case 0x10002030u:
        return g_busy ? 0u : peek_now();
    case 0x10002034u:
        return g_busy || available() < 32 ? 0x80000000u : 0u;
    default:
        return 0;
    }
}

void write32(std::uint32_t a, std::uint32_t v) {
    switch (a) {
    case 0x10002000u: {
    }
    {
        // NX-2026-11-27-CE: who in the game issues the decoder's commands (first step of the native
        // movie path: the game's movie library has no names here). For each command kind, the
        // first 8 distinct return addresses: the command word, the guest return address and stack
        // pointer, the DMA registers of the two IPU channels (3 out of the IPU, 4 into it), and
        // the words on the guest stack that look like return addresses into the game's code
        // (0x00100000 to 0x00700000, multiple of 4), nearest first: roughly the call chain.
        {
            static std::uint32_t seen_ra[16][8];
            static unsigned seen_n[16];
            const unsigned kind = v >> 28;
            const std::uint32_t ra = ps2::g_cpu.r[31].w[0];
            bool known = false;
            for (unsigned i = 0; i < seen_n[kind]; ++i) known = known || seen_ra[kind][i] == ra;
            if (!known && seen_n[kind] < 8u) {
                seen_ra[kind][seen_n[kind]++] = ra;
                const std::uint32_t sp = ps2::g_cpu.r[29].w[0];
                std::fprintf(stderr,
                             "[ipu-trace] cmd=%08X ra=%08X sp=%08X a0=%08X a1=%08X a2=%08X | ch3 chcr=%08X madr=%08X qwc=%u | ch4 chcr=%08X "
                             "madr=%08X qwc=%u tadr=%08X | stack:",
                             v, ra, sp, ps2::g_cpu.r[4].w[0], ps2::g_cpu.r[5].w[0], ps2::g_cpu.r[6].w[0], dmac::read(0x1000B000u),
                             dmac::read(0x1000B010u), dmac::read(0x1000B020u), dmac::read(0x1000B400u), dmac::read(0x1000B410u),
                             dmac::read(0x1000B420u), dmac::read(0x1000B430u));
                unsigned shown = 0;
                for (std::uint32_t off = 0; off < 2048u && shown < 20u; off += 4u) {
                    const std::uint32_t a = sp + off;
                    if (a >= ps2::kRamSize - 4u) break;
                    const std::uint32_t w = ps2::ld32(a);
                    if (w >= 0x00100000u && w < 0x00700000u && (w & 3u) == 0u) {
                        std::fprintf(stderr, " +%u:%08X", off, w);
                        ++shown;
                    }
                }
                std::fprintf(stderr, "\n");
            }
        }
        const unsigned long long cmd_t0 = prof_tick();
        ++gt4_ipu_cmds[v >> 28];
        struct CmdTimer {
            unsigned long long t0;
            ~CmdTimer() { gt4_ipu_ticks[0] += prof_tick() - t0; }
        } cmd_timer{cmd_t0};
        g_ctrl &= ~(kEcd | kScd);
        g_starved = false;
        ++g_commands[v >> 28];
        g_command = v;
        g_last = static_cast<int>(v >> 28);
        g_busy = g_decoding = g_interrupt = true;
        g_phase = 0;
        g_qsc = (v >> 16) & 0x1Fu;
        g_first = true;
        g_count = v & 0x7FFu;
        step();
        {
            static const char *trace = std::getenv("PS2_TRACE_IPU");
            static std::uint64_t traced = 0, from = trace ? std::strtoull(trace, nullptr, 10) : 0;
            if (trace && ++traced >= from && traced < from + 200000)
                std::fprintf(stderr, "[ipu] cmd 0x%08X -> result %08X ctrl %08X bit %zu next %08X%08X\n", v, g_result, g_ctrl, g_bit,
                             bits_at(g_bit, 32), bits_at(g_bit + 32, 32));
        }
    }
        break;
    case 0x10002010u:
        if (v & kReset) {
            g_starved = false;
            g_in.clear();
            g_out.clear();
            g_bit = g_out_pos = 0;
            g_busy = g_decoding = false;
            g_th0 = g_th1 = 0;
        }
        g_ctrl = (g_ctrl & ~0x3FFF0000u) | (v & 0x3FFF0000u);
        break;
    default:
        if (a >= 0x10007010u && a < 0x10007020u) {
            const std::uint8_t *bytes = reinterpret_cast<const std::uint8_t *>(&v);
            g_in.insert(g_in.end(), bytes, bytes + 4);
            step();
        }
        break;
    }
}

void write_fifo(const std::uint8_t *qword) {
    g_in.insert(g_in.end(), qword, qword + 16);
    step();
}

void read_fifo(std::uint8_t *qword) {
    if (g_out_pos + 16 <= g_out.size()) {
        std::memcpy(qword, g_out.data() + g_out_pos, 16);
        g_out_pos += 16;
    } else {
        std::memset(qword, 0, 16);
    }
    step();
}

void dma_started(int channel) {
    if (channel == 4) g_nm_wait = false;  // NX-2026-11-27-CF: the feeder has supplied data
    step();
}

void stats() {
    std::fprintf(stderr, "[ipu] commands:");
    for (int i = 0; i < 16; ++i)
        if (g_commands[i]) std::fprintf(stderr, " %X:%llu", i, static_cast<unsigned long long>(g_commands[i]));
    std::fprintf(stderr, " stalls %llu out %llu qwords, busy %d decoding %d cmd 0x%08X in %zu bytes bit %zu out %zu\n",
                 static_cast<unsigned long long>(g_stalls), static_cast<unsigned long long>(g_out_qwords), g_busy, g_decoding, g_command,
                 g_in.size(), g_bit, g_out.size() - g_out_pos);
}

}

namespace ps2::ipu {

void state(ps2::state::Stream &s) {
    s.tag("ipu");
    s.vec(g_in);
    s.size(g_bit);
    s.vec(g_out);
    s.size(g_out_pos);
    s.pod(g_ctrl);
    s.pod(g_result);
    s.pod(g_command);
    s.pod(g_last);
    s.pod(g_busy);
    s.pod(g_decoding);
    s.pod(g_interrupt);
    s.pod(g_starved);
    s.pod(g_phase);
    s.pod(g_qsc);
    s.pod(g_count);
    s.pod(g_first);
    s.pod(g_intra_iq);
    s.pod(g_nonintra_iq);
    s.pod(g_vqclut);
    s.pod(g_th0);
    s.pod(g_th1);
    s.pod(g_dc);
}

}

// NX-2026-11-27-CF: called from the translated game code (unit_0118.cpp, see the native movie path).
bool gt4_movie_skip_picture(ps2::Cpu &c) { return ps2::ipu::native_skip_picture(c); }
bool gt4_movie_native_csc(ps2::Cpu &c) { return ps2::ipu::native_csc(c); }

// NX-2026-11-27-CR: called from the translated game code at guest 0x0054D8D4 (unit_0113.cpp), the
// loop of the movie library's "wait for stream data" function 0x0054D888:
//     while (IPU input FIFO is empty) feed(ctx);      // feed = 0x00550188
// When the game's stream ring holds nothing yet, feed returns at once and the loop spins until an
// interrupt brings data. Every turn costs the host about 9 microseconds (system calls, DMA and
// interrupt registers) for some 170 guest cycles. Run CQ: 73,529 register accesses a frame in the
// windows that stutter against 123 in the smooth ones, single frames of 80 ms spent entirely here.
// The wait itself is right; only its cost is not. So an empty turn gives up the rest of the current
// time slice: guest time jumps to the next scheduled event (at most 20,000 cycles away, see
// kMaxSlice in the runtime's system.cpp), the loop's own preempt check then runs the event, and
// the loop takes one turn per event instead of some hundred. Guest time stays consistent: it is as
// if one turn of the loop had taken longer.
extern "C" {
unsigned long long gt4_movie_feed_idles = 0;
}
// NX-2026-11-27-CT: 1 while a picture was written to the game's buffer within the last 30 guest
// frames; after that the buffer may hold anything, and its uploads go the ordinary way.
extern "C" {
unsigned gt4_movie_rgba_base = 0, gt4_movie_rgba_bytes = 0;
}
extern "C" int gt4_movie_rgba_fresh(void) {
    return gt4_movie_rgba_bytes != 0u && ps2::frame_count() - ps2::ipu::g_nm_rgba_frame <= 30u ? 1 : 0;
}

// NX-2026-11-27-CX: is `qwc` qwords of data at physical address `phys` whole macroblocks of a
// picture buffer converted here (see nm_note_buffer)? Gives the serial number of that buffer's
// content. A buffer counts for 600 guest frames after its conversion (a paused movie keeps being
// sent from the same buffer); after that its memory may hold anything.
extern "C" int gt4_movie_rgba_lookup(std::uint32_t phys, std::uint32_t qwc, unsigned *serial) {
    const std::uint64_t now = ps2::frame_count();
    for (const ps2::ipu::NmBuffer &b : ps2::ipu::g_nm_buffers) {
        if (b.bytes == 0u || phys < b.base) continue;
        const std::uint32_t off = phys - b.base;
        if (off >= b.bytes) continue;
        if ((off & 1023u) != 0u || qwc == 0u || (qwc & 63u) != 0u ||
            static_cast<std::uint64_t>(off) + static_cast<std::uint64_t>(qwc) * 16u > b.bytes || now - b.frame > 600u)
            return 0;
        *serial = b.serial;
        return 1;
    }
    return 0;
}

// NX-2026-11-27-CX: the guest's main memory, for the GS side to read picture tiles from.
extern "C" const unsigned char *gt4_guest_ram(void) { return ps2::g_ram; }
extern "C" unsigned gt4_guest_ram_bytes(void) { return static_cast<unsigned>(ps2::kRamSize); }

void gt4_movie_feed_idle(ps2::Cpu &c) {
    if (((ps2::ipu::read32(0x10002020u) >> 8) & 15u) != 0u) return;
    ++gt4_movie_feed_idles;
    if (c.budget > -1) c.budget = -1;
}
