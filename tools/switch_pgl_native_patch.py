#!/usr/bin/env python3
# Copyright 2026 GT4Recomp contributors. Licensed under the MIT License (see LICENSE).
"""Adds the native graphics-layer hooks to the translated game code of the Switch build.

The game draws through its own library, PGL (docs/switch/PGL-MAP.md). The Switch port replaces PGL functions by
native code one at a time (switch/source/pgl_native_nx.cpp). A hook sits at the function's entry in the unit's
entry switch, where every guest register is in `c` (the caller stored them before the call), so the unit keeps its
register cache. A hook returns true when it has done the function's work and set c.pc to the return address; the
unit then returns to its caller. Returning false runs the game's own code unchanged.

  guest 0x004A4F48  one image upload into the texture list  -> gt4_pgl_tex_upload_hook   (unit_00E9.cpp)
  guest 0x00499508  upload the images of a texture set      -> gt4_pgl_texset_upload_hook (unit_00E6.cpp)
  guest 0x0049D308  draw a 3D shape                         -> gt4_pgl_shape_hook         (unit_00E7.cpp)

A second kind of hook is a plain call at a label, for a point inside a function. It may not read guest registers
(at a label they are in the unit's locals):

  guest 0x00499788  after the call of 0x00499508            -> gt4_pgl_texset_uploaded    (unit_00E6.cpp)
  guest 0x0049D54C  the last block of the shape draw        -> gt4_pgl_shape_done         (unit_00E7.cpp)

The generated code is not in the repository, so this script is run on it after generation. It is idempotent.

usage: switch_pgl_native_patch.py <generated EE directory>
"""
import io
import re
import sys

MARK = "// NX native graphics-layer hooks (tools/switch_pgl_native_patch.py)"
# Per file: declarations, {guest entry address: hook name}, {guest label address: function called there}.
FILES = {
    "unit_00E9.cpp": (
        "bool gt4_pgl_tex_upload_hook(ps2::Cpu &c);\n",
        {0x004A4F48: "gt4_pgl_tex_upload_hook"},
        {},
    ),
    "unit_00E6.cpp": (
        "bool gt4_pgl_texset_upload_hook(ps2::Cpu &c);\nvoid gt4_pgl_texset_uploaded();\n",
        {0x00499508: "gt4_pgl_texset_upload_hook"},
        {0x00499788: "gt4_pgl_texset_uploaded"},
    ),
    "unit_00E7.cpp": (
        "bool gt4_pgl_shape_hook(ps2::Cpu &c);\nvoid gt4_pgl_shape_done();\n",
        {0x0049D308: "gt4_pgl_shape_hook"},
        {0x0049D54C: "gt4_pgl_shape_done"},
    ),
}


def patch(path: str, decl: str, hooks: dict, calls: dict) -> int:
    text = io.open(path, encoding="utf-8", newline="").read()
    crlf = "\r\n" in text
    text = text.replace("\r\n", "\n")
    if MARK in text:
        print("already patched:", path)
        return 0
    include = '#include "units.hpp"\n'
    if text.count(include) != 1:
        print("unexpected file head in", path)
        return 1
    text = text.replace(include, include + "\n" + MARK + "\n" + decl, 1)
    for address, hook in hooks.items():
        # The entry switch: "    case 61u: g4 = c.r[4].d[0]; ... goto L_004A4F48;"
        pattern = re.compile(r"^(    case \d+u: )(.*goto L_%08X;)$" % address, re.MULTILINE)
        found = pattern.findall(text)
        if len(found) != 1:
            print("entry for 0x%08X found %d times in %s" % (address, len(found), path))
            return 1
        text = pattern.sub(lambda m: "%sif (%s(c)) return; %s" % (m.group(1), hook, m.group(2)), text, count=1)
    for address, function in calls.items():
        label = "L_%08X:\n" % address
        if text.count(label) != 1:
            print("label for 0x%08X found %d times in %s" % (address, text.count(label), path))
            return 1
        text = text.replace(label, label + "    %s();\n" % function, 1)
    if crlf:
        text = text.replace("\n", "\r\n")
    io.open(path, "w", encoding="utf-8", newline="").write(text)
    print("patched:", path)
    return 0


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    base = sys.argv[1].rstrip("/\\") + "/"
    status = 0
    for name, (decl, hooks, calls) in FILES.items():
        status |= patch(base + name, decl, hooks, calls)
    return status


if __name__ == "__main__":
    sys.exit(main())
