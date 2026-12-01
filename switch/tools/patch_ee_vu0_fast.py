"""NX-2026-11-29-ES: points the translated EE code at the four-lane VU0 macro operations.

Usage: python switch/tools/patch_ee_vu0_fast.py <generated EE dir> <fresh output dir>

Copies every file of the generated EE units (private/switch-ee/generated-rc) to the output
directory with its times kept, so an incremental build recompiles only the units that change, and
in those units replaces the calls of ps2::vu macro operations listed in OPS (written `vu::NAME(`
inside namespace gen, which uses namespace ps2) with gt4::vu0m::NAME (native/vu0_macro_fast.hpp),
same arguments. The header is included after units.hpp. The output is generated from game code
and stays under private/; build with SWITCH_EE_GENERATED=<output dir>.

NX-2026-12-01-FE: units.hpp gets PS2_UNIT_ABI (ps2/generated.hpp: preserve_none on the Switch,
empty elsewhere) in front of every unit declaration; the definitions in the unit files take it
from there.
"""

import io
import os
import re
import shutil
import sys

OPS = ["add", "addbc", "sub", "subbc", "mul", "mulbc", "madd", "maddbc", "msubbc", "mulabc", "madda", "maddabc", "msubabc"]
INCLUDE = '#include "units.hpp"\n'
FAST_INCLUDE = '#include "vu0_macro_fast.hpp"  // NX-2026-11-29-ES: switch/tools/patch_ee_vu0_fast.py\n'
CALL = re.compile(r"(?<![\w:])vu::(" + "|".join(OPS) + r")\(")
UNIT_DECL = re.compile(r"^void unit_", re.M)  # NX-2026-12-01-FE


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    source, target = sys.argv[1], sys.argv[2]
    if os.path.exists(target) and os.listdir(target):
        print("output directory exists and is not empty: " + target)
        return 1
    os.makedirs(target, exist_ok=True)
    changed_units = 0
    calls = 0
    for name in sorted(os.listdir(source)):
        src = os.path.join(source, name)
        dst = os.path.join(target, name)
        if not os.path.isfile(src):
            continue
        if name == "units.hpp":
            # NX-2026-12-01-FE: the units' calling convention.
            raw = io.open(src, encoding="utf-8", newline="").read()
            new, count = UNIT_DECL.subn("PS2_UNIT_ABI void unit_", raw)
            assert count > 0, "no unit declarations in units.hpp"
            io.open(dst, "w", encoding="utf-8", newline="").write(new)
            print("units.hpp: %d declarations with PS2_UNIT_ABI" % count)
            continue
        if not name.endswith(".cpp"):
            shutil.copy2(src, dst)
            continue
        raw = io.open(src, encoding="utf-8", newline="").read()
        crlf = "\r\n" in raw
        text = raw.replace("\r\n", "\n")
        new, count = CALL.subn(lambda m: "gt4::vu0m::" + m.group(1) + "(", text)
        if count == 0:
            shutil.copy2(src, dst)
            continue
        assert INCLUDE in new, name
        new = new.replace(INCLUDE, INCLUDE + FAST_INCLUDE, 1)
        if crlf:
            new = new.replace("\n", "\r\n")
        io.open(dst, "w", encoding="utf-8", newline="").write(new)
        changed_units += 1
        calls += count
    print("%d units changed, %d calls" % (changed_units, calls))
    return 0


if __name__ == "__main__":
    sys.exit(main())
