// Copyright 2026 GT4Recomp contributors. Licensed under the MIT License (see LICENSE).
// P1 step 0 (PC map build): the Switch EE units (private/switch-ee/generated) carry three movie hooks added by
// tools/switch_native_movie_patch.py. The PC build decodes movies with the donor IPU, so each hook hands the step back
// to the game's own code: "not handled" for the two replacements, nothing for the wait. With an EE library built from
// unpatched units these functions are simply unused.
#include "ps2/generated.hpp"

bool gt4_movie_skip_picture(ps2::Cpu &) { return false; }
bool gt4_movie_native_csc(ps2::Cpu &) { return false; }
void gt4_movie_feed_idle(ps2::Cpu &) {}
