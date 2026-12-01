// NX-2026-11-29-EU: ps2/fp4.hpp for the Switch build: the four-lane R5900 arithmetic the generated VU0
// programs use (gt4_vu_recomp --unit 0: fp4::load, splat, store_lanes, add, sub, mul).
//
// The PC build takes native/fp4.hpp, whose fast form needs SSE4.1; elsewhere it falls back to the
// scalar ps2::fp operations lane by lane. Here the same operations come from gt4::fp4v
// (native/vu0_macro_fast.hpp): branch-free GCC vector code, NEON on the Switch, the same bits as
// ps2::fp::add, sub and mul for every input (tools/emu-debug/vu0_fast_test.cpp, 2 billion pairs).
#pragma once

#include "ps2/cpu.hpp"
#include "ps2/fpu.hpp"
#include "vu0_macro_fast.hpp"

#include <cstdint>

namespace ps2::fp4 {

// NX-2026-11-29-EV: forced inline like the gt4::fp4v helpers they wrap (GT4_FP4V_INLINE).
using V = gt4::fp4v::U;

GT4_FP4V_INLINE V load(const Reg128 &r) { return gt4::fp4v::load(r); }
GT4_FP4V_INLINE V splat(std::uint32_t x) { return gt4::fp4v::splat(x); }
// Lane i is written when dest has bit 3 - i, as ps2::vu::lane.
GT4_FP4V_INLINE void store_lanes(Reg128 &r, unsigned dest, V value) {
    gt4::fp4v::store(r, gt4::fp4v::sel(gt4::fp4v::dest_mask(dest), value, gt4::fp4v::load(r)));
}
GT4_FP4V_INLINE V add(V a, V b) { return gt4::fp4v::add(a, b); }
GT4_FP4V_INLINE V sub(V a, V b) { return gt4::fp4v::sub(a, b); }
GT4_FP4V_INLINE V mul(V a, V b) { return gt4::fp4v::mul(a, b); }

}  // namespace ps2::fp4
