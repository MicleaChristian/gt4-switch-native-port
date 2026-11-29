"""NX-2026-11-29-EI: hands the clipper of VU1 program 0x27a8 to tools/vu_recomp/src/vu1_native_clip.hpp.

Usage: python tools/switch_vu1_clip_patch.py <generated VU1 dir>

Patches, in place, the translated programs that contain the clipper of the strip program 0x27a8
(entries 0x27a8, 0x1c78, 0x2908 and 0x2978 of the same VU1 code; their clipper text is the same).
At each of their two branches into the clipper (`goto L_2E08` after VI15 = 1313 or 1327) the
patched program writes its local registers back, calls gt4::vunative::clip_2e08, reloads its
locals as the program at the return address would at its start (registers from Vu0Regs, flag
pipeline restarted, a new instruction budget) and goes on at L_2908 or L_2978 in the same
function. Any other return address goes to the runtime's dispatch as before. With
gt4_vu_native or gt4_vu_native_clip at 0 the branch goes into the translated clipper unchanged.

Run on a copy of private/switch-vu1-gen made with `cp -p` (unchanged files keep their times, so
only the patched parts are rebuilt), and build with VU1_GEN=<that copy>. The files are generated
from game code and stay under private/.
"""

import io
import os
import re
import sys

KEYS = ["936075FFBE07F724", "53C6FD6DA077A2C8", "2E09B6FB7B2F8147", "FE9D9CC37BF0D9F7",
        "9BD2076857599529"]  # NX-2026-11-29-EP: entry 0x1c50, same program
MARK = "NX-2026-11-29-EI"


def load(path):
    raw = io.open(path, encoding="utf-8", newline="").read()
    return raw.replace("\r\n", "\n"), "\r\n" in raw


def save(path, text, crlf):
    if crlf:
        text = text.replace("\n", "\r\n")
    io.open(path, "w", encoding="utf-8", newline="").write(text)


def patch_function(body):
    """Returns the function text with both clipper branches hooked."""
    sync = re.search(r"^    (r\.vi\[1\] = i1;.*?r\.clip = last_clip;)", body, re.M)
    assert sync, "no register write-back line"
    vis = re.findall(r"r\.vi\[(\d+)\] = i\1;", sync.group(1))
    assert len(vis) == 15, vis
    locals_ = re.findall(r"^    v4u n(\d+) = vfix\(vload\(r\.vf\[\1\]\)\);", body, re.M)
    has_acc = re.search(r"^    v4u nacc = vfix\(vload\(r\.acc\)\);", body, re.M) is not None
    charge = {}
    for target in ("2908", "2978"):
        m = re.search(r"(if \(ctx\.budget < \d+u\) \{ ctx\.resume_pc = \d+u; goto vugen_exhausted; \} ctx\.budget -= \d+u; )goto L_%s;" % target, body)
        assert m, "no budget charge for L_" + target
        charge[target] = m.group(1)
    reload = " ".join("i%s = r.vi[%s];" % (i, i) for i in vis)
    reload += " last_mac = r.mac; last_clip = r.clip;"
    reload += "".join(" n%s = vfix(vload(r.vf[%s]));" % (k, k) for k in locals_)
    if has_acc:
        reload += " nacc = vfix(vload(r.acc));"
    hook = (
        "if (gt4_vu_native && gt4_vu_native_clip) { /* %s: tools/vu_recomp/src/vu1_native_clip.hpp */ "
        "%s jpc = gt4::vunative::clip_2e08(r, mem); %s fl.start(r); ctx.budget = gt4::vugen::kInterpreterInstructionBudget; "
        "if (jpc == 10504u) { %sgoto L_2908; } if (jpc == 10616u) { %sgoto L_2978; } goto dispatch; } "
        % (MARK, sync.group(1), reload, charge["2908"], charge["2978"])
    )
    old = "    if (pend) { pend = false; goto L_2E08; }"
    assert body.count(old) == 2, body.count(old)
    return body.replace(old, "    if (pend) { pend = false; " + hook + "goto L_2E08; }")


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    directory = sys.argv[1]
    done = 0
    for name in sorted(os.listdir(directory)):
        if not re.match(r"vu1_generated_\d+\.cpp$", name):
            continue
        path = os.path.join(directory, name)
        text, crlf = load(path)
        changed = False
        for key in KEYS:
            head = "RunStatus vu1_%s(Vu0Regs &r, std::uint8_t *mem, RunContext &ctx) {\n" % key
            start = text.find(head)
            if start < 0:
                continue
            end = text.find("\n}\n", start)
            assert end > 0
            body = text[start:end]
            if MARK in body:
                print("%s: vu1_%s already patched" % (name, key))
                done += 1
                continue
            text = text[:start] + patch_function(body) + text[end:]
            changed = True
            done += 1
            print("%s: vu1_%s patched" % (name, key))
        if changed:
            include = '#include "vu_recomp_contract.hpp"\n'
            assert include in text
            if '#include "vu1_native_clip.hpp"' not in text:
                text = text.replace(include, include + '#include "vu1_native_clip.hpp"  // %s\n' % MARK, 1)
            save(path, text, crlf)
    if done != len(KEYS):
        print("expected %d functions, found %d" % (len(KEYS), done))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
