# PC map build: VU1 programs and GS workload per screen (P1 step 0)

Step 0 of P1 in [PRIORITIES.md](PRIORITIES.md): run GT4Recomp for Windows with a logger and turn the log into a table of
which VU1 program and which GS workload appears on which screen. PC speed numbers do not count; only the map does.

Status (2026-11-29): the logger, the table script and the unattended replay work (tested on the boot screens). The first
manual pass by the owner is pending; its table goes to [SCREEN-MAP.md](SCREEN-MAP.md) and `screen-map.csv`.

## What the build is

The PC build outputs of the original GT4Recomp (pinned `private/slice*-build` folders, the qualified `ps2game.lib`) are
not on this machine, so the map build is the plain slice 114 recipe rebuilt from what is here:

| Part | Source |
|---|---|
| Game code (EE) | the Switch port's translated units, `private/switch-ee/generated` (330 units, portable C++), compiled for x64 with clang-cl through `tools/ee_producer` into `private/p1-map-pc/ee-build/ps2game.lib` |
| Movie hooks of those units | `native/movie_hooks_pc.cpp`: all three return "not handled", so movies play through the donor IPU as on PC before |
| Runtime | the pinned donor ps2-web-recomp runtime, VU1 interpreter (no VU1 AOT table, no VU1 worker thread), donor GS on Vulkan compute (`native/native_vulkan.cpp`), as in `native/build.cmd` |
| Guest ELF | `private/switch-ee/core.elf` (the ELF the units were translated from) |
| Vulkan headers | the Vulkan SDK's `Include` folder through the new CMake cache variable `GT4_VULKAN_HEADERS` (the default path is unchanged) |
| SDL3 3.4.18 | `private/tooling/sdl3-3.4.18`, unpacked from the two release zips pinned in `docs/inputs/slice210-sdl3.json` (hashes checked) |

Downloads made for it, with the owner's approval on 2026-11-29: rustup-init and a stable Rust toolchain (cargo home
`F:\Caches\cargo`), the naga 30.0.0 crate and its dependencies (locked by `tools/wgsl_spirv/Cargo.lock`), pycdlib 1.20.0
into a new `private/tooling-venv`, and the two SDL3 3.4.18 zips.

Recipe (scripts in `private/p1-map-pc/`, not committed):

1. `build_ee.cmd`: configure `tools/ee_producer` with `GT4_GENERATED=private/switch-ee/generated`,
   `GT4_BUILD_TRANSLATOR=OFF`, `GT4_FAST_HEADERS=ON`, and build `ps2game`.
2. `build_pc.cmd map`: `scripts/prepare_external_vulkan.py private/slice114-native-base/port --map-hooks`, the naga
   shader compiler and shaders as in `native/build.cmd`, then configure the root project with
   `-DGT4_EE_PROFILE=production -DGT4_EE_LIBRARY=<ps2game.lib> -DGT4_EE_LIBRARY_SHA256=<its hash>
   -DGT4_VULKAN_HEADERS=C:/VulkanSDK/1.4.363.0/Include -DGT4_MAP_LOG=ON` (C and C++ compiler clang-cl) and build the
   `gt4vulkan` target. Output: `private/p1-map-pc/build/gt4vulkan.exe`.

## The logger

`native/map_log.hpp` describes the format. In short:

- Built only with `-DGT4_MAP_LOG=ON` and a port made with `--map-hooks`, which derives `gs.cpp`, `vu_micro.cpp` and
  `gif.cpp` from the pinned donor with small hooks (anchor and replacement pairs in `scripts/prepare_external_vulkan.py`,
  checked to occur once and to reverse to the input). Release builds are unchanged.
- Records only when `GT4_MAP_LOG` names an output file. Otherwise each hook is one test of a bool that is fixed at start.
- One JSON line per window. A window closes at every screen mark and every 600 VBlanks. Each window holds:
  - every VU1 program run: program key (the donor's `program_key` over the reachable code, the same key as the VU1 corpus
    and AOT tables), entry address, calls;
  - every GS primitive, grouped by draw kind: GIF path (1 = VU1, 2 = VIF1 direct, 3 = EE DMA), primitive type, texture
    and palette format, texture coordinates and function, blending, alpha and destination alpha test, depth test and
    write, frame and depth formats, frame mask; with the number of primitives and of runs (a run starts when the kind
    differs from the previous primitive's);
  - every GS image transfer: upload, read-back or local copy, formats, path, count and pixels.
- Screen labels: the player presses F5 on each new screen (F6 steps back); labels come from `GT4_MAP_SCREENS` (one per
  line), and the window title shows the current one. Recording starts on the first label.

New switches and files (all off unless set):

| Name | Meaning |
|---|---|
| `GT4_MAP_LOG=<file>` | turn the map log on and write it here |
| `GT4_MAP_SCREENS=<file>` | screen labels, one per line (`#` lines and empty lines skipped) |
| `GT4_MAP_MARKS=<map.jsonl>` | replay the screen marks of an earlier run at the same VBlanks |
| `-DGT4_MAP_LOG=ON` (CMake) | build the logger; needs a port made with `--map-hooks` |
| `-DGT4_VULKAN_HEADERS=<folder>` (CMake) | another copy of the Khronos headers |
| `[map]` lines in the game log | log on, each mark, log closed |

Limits: GS primitives are counted per thread in runs, so up to one run per window boundary is counted in the next
window. Read-backs are counted when the transfer starts (TRXDIR), not per downloaded block. The 2D or 3D reading in the
table's Class column uses only whether depth is tested or written.

## Manual pass

```powershell
powershell -ExecutionPolicy Bypass -File D:\gt4sr\private\p1-map-pc\run_map.ps1
```

`run_map.ps1` starts the map build with the card `private/p1-map-pc/card.ps2` (kept between runs), the labels from
`private/p1-map-pc/screens.txt`, and a new session folder under `private/p1-map-pc/sessions/` with `map.jsonl`,
`game.log`, the pad recording `input.txt` and the card as it was at the start (`card-before.ps2`). Then:

```powershell
private\tooling-venv\Scripts\python.exe scripts\map_table.py private\p1-map-pc\sessions\<session>
```

writes `docs/switch/SCREEN-MAP.md` and `docs/switch/screen-map.csv` (labels, keys and counts only, no game data).

## Scripted tour

Built (small): `run_replay.ps1 -Session <session folder>` plays a recorded manual session again without a person:
`GT4_INPUT_REPLAY` gives the same pad state at the same VBlanks, `GT4_MAP_MARKS` gives the same screen marks, and the
card starts as it was. Test on 2026-11-29: an 1,800-VBlank recording with 75 pad changes replayed with identical
primitive, draw kind and transfer counts in every window, and two replayed marks landed on VBlanks 600 and 1200.
So one recorded tour can be mapped again on every new build, unattended.

Not built (what a tour of every scene would still take, about half a day):

- record one tour per area (menus, a race, a licence, replays, photo mode, rally, night and rain races) instead of one
  long one, so a change in one scene does not shift the rest;
- start each segment from a save state (`--save-state <frame>:<file>` and `--load-state <file>` exist in the donor
  host; not yet tried on this build, and the replay VBlank numbers must then count from the loaded state);
- optionally a small converter from a readable button script ("wait 300, Cross, wait 60, Down ...") to `input.txt`;
  blind timings break when load times change, so recordings stay the main way.
