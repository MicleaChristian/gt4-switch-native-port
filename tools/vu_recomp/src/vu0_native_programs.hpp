// NX-2026-11-29-EX: hand-written replacements of VU0 micro programs (P1, GT mode menus).
//
// Program 0B3B7E334C2579B1 (entry 0x700, 43 instructions, straight line, no branch): the quad
// transform the GT mode menu runs for every picture it draws. For four corners in vf1..vf4:
// corner = M * (x, y, z, 1) with M in vf16..vf19 (MULA/MADDA/MADD), Q = 1.0 / corner.w (DIV),
// corner = min(corner, vf22) (MINI), corner *= Q (MUL by Q), corner = vf21 + corner * vf20
// (MULA by 1.0, MADD), then FTOI4 on x, y and FTOI0 on z, w. Run EW, heaviest menu screen
// (49.5 fps): 7.9% of the main thread in the translated program.
//
// The arithmetic is the translated program's own (ps2::fp4, ps2::vu::div, min, fp::to_fixed, in
// the same order), so every register gets the same bits. What is left out is the flag work after
// every FMAC operation (ps2::vuops::flags and the FlagPipe history): the program never reads a flag
// (no FMAND, FMEQ, FMOR, FSAND, FSEQ, FSOR, FCAND, FCEQ, FCOR or FCGET), so only the values after
// the last instruction can be seen by the EE. Those are rebuilt exactly:
// - MAC and the current status bits 0..3 are those of the last FMAC result (the MADD at 0x800,
//   before the FTOI0 at 0x840 overwrites vf4): ps2::vuops::flags on that value;
// - the sticky bits 6..9 collect bits 0..3 of every FMAC result, so they are the OR over all 28
//   results, kept here as lane masks (zero exponent, sign, 0x7FFFFFFF in the low 31 bits; flags()
//   never sets the underflow bit);
// - bits 4 and 5 are those of the last DIV (vu::div writes nothing else), bits 10 and 11 are not
//   touched by the program, bits 12 and up are cleared by flags() as in the translated program.
// tools/emu-debug/vu0_native_test.cpp compares this with the translated program on random states.
#pragma once

#include "vu_recomp_contract.hpp"
#include "ps2/fp4.hpp"

#include <cstdint>

extern "C" int gt4_vu0_native;  // switch/source/coregs_nx.cpp; 0 with `vu0native.off`

namespace gt4::vu0native {

constexpr std::uint64_t kKey0b3b = 0x0B3B7E334C2579B1ull;
constexpr std::uint32_t kEntry0b3b = 0x700u;

struct Stats {
    // calls: calls that reached the routine; native: run here; budget: handed to the translated
    // program because the instruction budget was smaller than the program.
    unsigned long long calls = 0, native = 0, budget = 0;
};
inline Stats g_stats_0b3b;

namespace detail {

using ps2::Reg128;
using ps2::Vu0Regs;
using namespace ps2::vuops;

struct FlagOr {
    // Lane masks over every FMAC result: exponent zero, sign, 0x7FFFFFFF in the low 31 bits.
    gt4::fp4v::U zero{}, sign{}, over{};
    GT4_FP4V_INLINE void note(const Reg128 &value) {
        const gt4::fp4v::U v = gt4::fp4v::load(value);
        zero |= (gt4::fp4v::U)((v & 0x7F800000u) == 0u);
        sign |= v;
        over |= (gt4::fp4v::U)((v & 0x7FFFFFFFu) == 0x7FFFFFFFu);
    }
    static bool any(gt4::fp4v::U m) { return (m[0] | m[1] | m[2] | m[3]) != 0u; }
    std::uint32_t sticky() const {
        return (any(zero) ? 0x40u : 0u) | (any(sign & gt4::fp4v::kSign) ? 0x80u : 0u) | (any(over) ? 0x200u : 0u);
    }
};

}  // namespace detail

// Same signature and results as the translated vu0_0B3B7E334C2579B1; `translated` is that function,
// used when the budget is too small (it then stops and hands over as before).
inline gt4::vugen::RunStatus run_0b3b(ps2::Vu0Regs &r, std::uint8_t *mem, gt4::vugen::RunContext &ctx,
                                      gt4::vugen::ProgramFunction translated) {
    using namespace ps2;
    using namespace ps2::vuops;
    ++g_stats_0b3b.calls;
    if (ctx.budget < 43u) {
        ++g_stats_0b3b.budget;
        return translated(r, mem, ctx);
    }
    ctx.budget -= 43u;
    ++g_stats_0b3b.native;
    detail::FlagOr fo;
    auto note = [&fo](const Reg128 &v) { fo.note(v); };
    // Each line is one instruction of the program (its address), as gt4_vu_recomp emits it,
    // without the flag work.
    // NX-2026-11-29-EZ: a multiply by 1.0 (vf19 * 1.0 at 0718, 0738, 0768, 07A0; vf21 * 1.0 at
    // 07B0, 07D0, 07E8, 07F8) is fp4v::flush of the other operand, bit for bit: fp::mul keeps the
    // exponent (e + 127 - 127, never above 255) and the mantissa (m * 2^23 >> 23), and gives the
    // signed zero for a zero exponent, which is flush.
    /* 0700 */ { const fp4::V u4 = fp4::mul(fp4::load(r.vf[16]), fp4::splat(r.vf[1].w[0])); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0708 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[17]), fp4::splat(r.vf[1].w[1]))); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0710 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[18]), fp4::splat(r.vf[1].w[2]))); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0718 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), gt4::fp4v::flush(fp4::load(r.vf[19]))); fp4::store_lanes(r.vf[1], 15u, u4); note(r.vf[1]); }
    /* 0720 */ { const fp4::V u4 = fp4::mul(fp4::load(r.vf[16]), fp4::splat(r.vf[2].w[0])); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0728 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[17]), fp4::splat(r.vf[2].w[1]))); vu::div(r, r.vf[0].w[3], r.vf[1].w[3]); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0730 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[18]), fp4::splat(r.vf[2].w[2]))); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0738 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), gt4::fp4v::flush(fp4::load(r.vf[19]))); fp4::store_lanes(r.vf[2], 15u, u4); note(r.vf[2]); }
    /* 0740 */ { const std::uint32_t ux = min(r.vf[1].w[0], r.vf[22].w[0]); const std::uint32_t uy = min(r.vf[1].w[1], r.vf[22].w[1]); const std::uint32_t uz = min(r.vf[1].w[2], r.vf[22].w[2]); const std::uint32_t uw = min(r.vf[1].w[3], r.vf[22].w[3]); r.vf[1].w[0] = ux; r.vf[1].w[1] = uy; r.vf[1].w[2] = uz; r.vf[1].w[3] = uw; }
    /* 0748 */ { const fp4::V u4 = fp4::mul(fp4::load(r.vf[16]), fp4::splat(r.vf[3].w[0])); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0750 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[17]), fp4::splat(r.vf[3].w[1]))); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0758 */ { const fp4::V u4 = fp4::mul(fp4::load(r.vf[1]), fp4::splat(r.q)); vu::div(r, r.vf[0].w[3], r.vf[2].w[3]); fp4::store_lanes(r.vf[1], 15u, u4); note(r.vf[1]); }
    /* 0760 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[18]), fp4::splat(r.vf[3].w[2]))); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0768 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), gt4::fp4v::flush(fp4::load(r.vf[19]))); fp4::store_lanes(r.vf[3], 15u, u4); note(r.vf[3]); }
    /* 0770 */ { const std::uint32_t ux = min(r.vf[2].w[0], r.vf[22].w[0]); const std::uint32_t uy = min(r.vf[2].w[1], r.vf[22].w[1]); const std::uint32_t uz = min(r.vf[2].w[2], r.vf[22].w[2]); const std::uint32_t uw = min(r.vf[2].w[3], r.vf[22].w[3]); r.vf[2].w[0] = ux; r.vf[2].w[1] = uy; r.vf[2].w[2] = uz; r.vf[2].w[3] = uw; }
    /* 0778 */ // nop
    /* 0780 */ { const fp4::V u4 = fp4::mul(fp4::load(r.vf[16]), fp4::splat(r.vf[4].w[0])); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0788 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[17]), fp4::splat(r.vf[4].w[1]))); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0790 */ { const fp4::V u4 = fp4::mul(fp4::load(r.vf[2]), fp4::splat(r.q)); vu::div(r, r.vf[0].w[3], r.vf[3].w[3]); fp4::store_lanes(r.vf[2], 15u, u4); note(r.vf[2]); }
    /* 0798 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[18]), fp4::splat(r.vf[4].w[2]))); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 07A0 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), gt4::fp4v::flush(fp4::load(r.vf[19]))); fp4::store_lanes(r.vf[4], 15u, u4); note(r.vf[4]); }
    /* 07A8 */ { const std::uint32_t ux = min(r.vf[3].w[0], r.vf[22].w[0]); const std::uint32_t uy = min(r.vf[3].w[1], r.vf[22].w[1]); const std::uint32_t uz = min(r.vf[3].w[2], r.vf[22].w[2]); const std::uint32_t uw = min(r.vf[3].w[3], r.vf[22].w[3]); r.vf[3].w[0] = ux; r.vf[3].w[1] = uy; r.vf[3].w[2] = uz; r.vf[3].w[3] = uw; }
    /* 07B0 */ { const fp4::V u4 = gt4::fp4v::flush(fp4::load(r.vf[21])); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 07B8 */ { const fp4::V u4 = fp4::mul(fp4::load(r.vf[3]), fp4::splat(r.q)); vu::div(r, r.vf[0].w[3], r.vf[4].w[3]); fp4::store_lanes(r.vf[3], 15u, u4); note(r.vf[3]); }
    /* 07C0 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[1]), fp4::load(r.vf[20]))); fp4::store_lanes(r.vf[1], 15u, u4); note(r.vf[1]); }
    /* 07C8 */ { const std::uint32_t ux = min(r.vf[4].w[0], r.vf[22].w[0]); const std::uint32_t uy = min(r.vf[4].w[1], r.vf[22].w[1]); const std::uint32_t uz = min(r.vf[4].w[2], r.vf[22].w[2]); const std::uint32_t uw = min(r.vf[4].w[3], r.vf[22].w[3]); r.vf[4].w[0] = ux; r.vf[4].w[1] = uy; r.vf[4].w[2] = uz; r.vf[4].w[3] = uw; }
    /* 07D0 */ { const fp4::V u4 = gt4::fp4v::flush(fp4::load(r.vf[21])); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 07D8 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[2]), fp4::load(r.vf[20]))); fp4::store_lanes(r.vf[2], 15u, u4); note(r.vf[2]); }
    /* 07E0 */ { const fp4::V u4 = fp4::mul(fp4::load(r.vf[4]), fp4::splat(r.q)); fp4::store_lanes(r.vf[4], 15u, u4); note(r.vf[4]); }
    /* 07E8 */ { const fp4::V u4 = gt4::fp4v::flush(fp4::load(r.vf[21])); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 07F0 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[3]), fp4::load(r.vf[20]))); fp4::store_lanes(r.vf[3], 15u, u4); note(r.vf[3]); }
    /* 07F8 */ { const fp4::V u4 = gt4::fp4v::flush(fp4::load(r.vf[21])); fp4::store_lanes(r.acc, 15u, u4); note(r.acc); }
    /* 0800 */ { const fp4::V u4 = fp4::add(fp4::load(r.acc), fp4::mul(fp4::load(r.vf[4]), fp4::load(r.vf[20]))); fp4::store_lanes(r.vf[4], 15u, u4); note(r.vf[4]); }
    // MAC, current bits and the last result's sticky bits, as the translated program leaves them
    // after 0x800; then the sticky bits of all 28 results (see the top of this file).
    flags(r, r.vf[4], 15u);
    r.status |= fo.sticky();
    /* 0808 */ { const std::uint32_t ux = fp::to_fixed(r.vf[1].w[0], 4); const std::uint32_t uy = fp::to_fixed(r.vf[1].w[1], 4); r.vf[1].w[0] = ux; r.vf[1].w[1] = uy; }
    /* 0810 */ { const std::uint32_t ux = fp::to_fixed(r.vf[2].w[0], 4); const std::uint32_t uy = fp::to_fixed(r.vf[2].w[1], 4); r.vf[2].w[0] = ux; r.vf[2].w[1] = uy; }
    /* 0818 */ { const std::uint32_t ux = fp::to_fixed(r.vf[3].w[0], 4); const std::uint32_t uy = fp::to_fixed(r.vf[3].w[1], 4); r.vf[3].w[0] = ux; r.vf[3].w[1] = uy; }
    /* 0820 */ { const std::uint32_t ux = fp::to_fixed(r.vf[4].w[0], 4); const std::uint32_t uy = fp::to_fixed(r.vf[4].w[1], 4); r.vf[4].w[0] = ux; r.vf[4].w[1] = uy; }
    /* 0828 */ { const std::uint32_t uz = fp::to_fixed(r.vf[1].w[2], 0); const std::uint32_t uw = fp::to_fixed(r.vf[1].w[3], 0); r.vf[1].w[2] = uz; r.vf[1].w[3] = uw; }
    /* 0830 */ { const std::uint32_t uz = fp::to_fixed(r.vf[2].w[2], 0); const std::uint32_t uw = fp::to_fixed(r.vf[2].w[3], 0); r.vf[2].w[2] = uz; r.vf[2].w[3] = uw; }
    /* 0838 */ { const std::uint32_t uz = fp::to_fixed(r.vf[3].w[2], 0); const std::uint32_t uw = fp::to_fixed(r.vf[3].w[3], 0); r.vf[3].w[2] = uz; r.vf[3].w[3] = uw; }
    /* 0840 */ { const std::uint32_t uz = fp::to_fixed(r.vf[4].w[2], 0); const std::uint32_t uw = fp::to_fixed(r.vf[4].w[3], 0); r.vf[4].w[2] = uz; r.vf[4].w[3] = uw; }
    /* 0848, 0850: E bit and the delay slot, nothing else. */
    r.tpc = 2136u;
    return gt4::vugen::RunStatus::Completed;
}

}  // namespace gt4::vu0native
