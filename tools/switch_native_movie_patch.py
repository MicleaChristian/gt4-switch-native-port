#!/usr/bin/env python3
# Copyright 2026 GT4Recomp contributors. Licensed under the MIT License (see LICENSE).
"""Adds the native movie hooks to the translated game code of the Switch build.

The Switch port decodes the game's movies natively (see "native movie path" in
private/switch-ipu-runtime/ipu.cpp). Two places of the game's movie library hand over to it:

  guest 0x00563F70  the slice loop of "decode one picture"     -> gt4_movie_skip_picture
  guest 0x00562A70  "convert a whole picture to RGBA" (IPU CSC) -> gt4_movie_native_csc

Both labels are in unit_0118.cpp of the generated EE code (NTSC-U v2.00, SCUS-97328). Each hook
returns true when it has handled the step and set c.pc; the unit then returns to the dispatcher.
Returning false runs the game's own code unchanged.

A third hook does not replace anything, it only makes a wait cheap:

  guest 0x0054D8D4  the loop of "wait for stream data"          -> gt4_movie_feed_idle

That label is in unit_0113.cpp. The hook gives up the rest of the time slice when the stream has
no data yet, so the loop takes one turn per scheduled event instead of spinning.

The generated code is not in the repository, so this script is run on it after generation. It is
idempotent: a file that already has its hooks is left alone.

usage: switch_native_movie_patch.py <generated EE directory>
"""
import io
import sys

# Per file: marker line, declarations, {label: inserted call}.
FILES = {
    "unit_0118.cpp": (
        "// NX native movie hooks (tools/switch_native_movie_patch.py)",
        "bool gt4_movie_skip_picture(ps2::Cpu &c);\n"
        "bool gt4_movie_native_csc(ps2::Cpu &c);\n",
        {
            "L_00563F70:\n": "    if (gt4_movie_skip_picture(c)) return;\n",
            "L_00562A70:\n": "    if (gt4_movie_native_csc(c)) return;\n",
        },
    ),
    "unit_0113.cpp": (
        "// NX movie wait hook (tools/switch_native_movie_patch.py)",
        "void gt4_movie_feed_idle(ps2::Cpu &c);\n",
        {
            "L_0054D8D4:\n": "    gt4_movie_feed_idle(c);\n",
        },
    ),
}


def patch(path: str, mark: str, decl: str, hooks: dict) -> int:
    text = io.open(path, encoding="utf-8", newline="").read()
    crlf = "\r\n" in text
    text = text.replace("\r\n", "\n")
    if mark in text:
        print("already patched:", path)
        return 0
    include = '#include "units.hpp"\n'
    if text.count(include) != 1:
        print("unexpected file head in", path)
        return 1
    text = text.replace(include, include + "\n" + mark + "\n" + decl, 1)
    for label, call in hooks.items():
        if text.count(label) != 1:
            print("label not found exactly once:", label.strip(), "in", path)
            return 1
        text = text.replace(label, label + call, 1)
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
    for name, (mark, decl, hooks) in FILES.items():
        rc = patch(base + name, mark, decl, hooks)
        if rc:
            return rc
    return 0


if __name__ == "__main__":
    sys.exit(main())
