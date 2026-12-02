<div align="center">

# GT4 Switch Native Port

**Gran Turismo 4 as a native Nintendo Switch homebrew program.**<br>
Recompiled game code, with native video and graphics in place of PS2 hardware emulation. Work in progress.

![Status](https://img.shields.io/badge/status-work%20in%20progress-d29922?style=for-the-badge)
![Platform](https://img.shields.io/badge/Nintendo%20Switch-homebrew%20NRO-e60012?style=for-the-badge)
![MIT](https://img.shields.io/badge/license-MIT-1f6feb?style=for-the-badge)

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/W1A12BEHQ8)

</div>

This project started as a Switch port of [GT4Recomp](https://github.com/moesuito/gt4-staticrecomp) by moesuito, the
static recompilation of **Gran Turismo 4 (NTSC-U, SCUS-97328)** for Windows, and keeps that project's full history
and layout. Its goal is now different, so it lives in its own repository.

## Scope: a native port, not an emulated one

GT4Recomp runs the game's recompiled code on top of software models of the PS2's hardware: the VU1 vector unit, the
Graphics Synthesizer (GS) and the IPU video decoder. On a PC that is fast enough. On a Switch at its stock clock it is
not: release 0.2.0, fully emulated, reached 11 to 15 FPS in a race, with whole CPU cores spent imitating PS2 chips.

**The goal of this repository is to remove that hardware layer.** The game's logic and physics stay as recompiled
code. Everything that feeds the screen is replaced, stage by stage, with code written for the Switch, so that the
game's draw requests go to the Switch GPU directly instead of passing through an imitation of VU1 and the GS.

| Stage | PS2 part replaced | Native replacement | State |
|---|---|---|---|
| 1 | IPU video decoder (menu and intro videos) | MPEG-2 decoder on its own CPU core, pictures sent straight to a GPU texture | Done, in release 0.3.0 |
| 2 | VU1 vertex programs and the GS | Native renderer: the game's models and draw lists drawn directly with deko3d | In progress: the six triangle-strip entries are drawn by the GPU in 0.4.0 (vertex transform and clipping in a shader); menu thumbnails and texture sets come from the game's own drawing library |
| 3 | Remaining PS2 services (sound, timing, disc) | Native versions, only where measurements show a need | Not started |

Long term, recompiled game code is to be replaced by decompiled, readable source where that is practical.

### Conversion tracker

How much of the emulated VU1 and GS work has a native replacement. An item counts only when a build that contains
it has run on a console; "released" means it is in a published release.

![VU1 programs](https://img.shields.io/badge/VU1%20programs%20native-6%20%2F%20102-d29922?style=for-the-badge)
![GS workloads](https://img.shields.io/badge/GS%20workloads%20native-1%20%2F%209-d29922?style=for-the-badge)

```
VU1 programs   [##......................................]    6 / 102    6%
GS workloads   [####....................................]    1 / 9     11%
```

**VU1.** The game's VU1 microcode is one 16 KiB image. The PC build found 102 entry points in it, and each one is a
vertex program (transform, lighting, clipping and so on) that today runs as translated PS2 vector code on its own
CPU core. A program is converted when hand-written native code does its work and the translated program is no
longer run for it. Every native program is checked bit for bit on a PC against the translated original, using calls
captured from the console, before it goes into a build.

| VU1 | Count |
|---|---|
| Entry points known | 102 |
| Role mapped (what it draws) | 6 |
| Native code | 6 |

| Program | Role | Native since | On the GPU since |
|---|---|---|---|
| `0x2058` | Textured triangle strips, no clipping | 0.3.0 | 0.4.0 |
| `0x1b88` | `0x2058` entered through a four-instruction prologue (VIF TOP) | 0.4.0 | 0.4.0 |
| `0x1b60` | The same loop behind another short prologue | 0.4.0 | 0.4.0 |
| `0x27a8` | Textured triangle strips with clipping | 0.3.0 (80% of calls), 0.4.0 (all) | 0.4.0; the GPU clips, so the clipper at `0x2E08` no longer runs |
| `0x1c78` | `0x27a8` entered through the same prologue | 0.4.0 | 0.4.0 |
| `0x1c50` | The clipping loop behind the other prologue | 0.4.0 | 0.4.0 |

"On the GPU" means the program's input goes to a deko3d vertex shader that does its arithmetic; the VU1 thread no
longer runs the vertex loop. Model data that is the same from frame to frame is kept in GPU memory (87% of the
strips in a race). Textures and draw batches still go through the GS model; that is the next part of the GS work
below. The lighting programs that run before the strips are still translated code.

**GS.** The GS has no programs to count, so it is tracked by workload: each kind of picture the game asks the GS to
produce. A workload is converted when it reaches the Switch GPU without passing through the GS model (its registers,
its video memory and the write-backs between the two). The list is this project's own split and may grow as the
game's draw code is mapped.

| # | GS workload | Native | Released |
|---|---|---|---|
| 1 | Video pictures (intro and menu backgrounds) | Yes | 0.3.0 |
| 2 | Menu and 2D interface | No | No |
| 3 | Race HUD | No | No |
| 4 | Car models | No | No |
| 5 | Track and scenery | No | No |
| 6 | Sky and backdrop | No | No |
| 7 | Shadows and reflections | No | No |
| 8 | Effects (lens flare, smoke, sparks, lights) | No | No |
| 9 | Screen effects that read the picture back (fades, blur, mirror) | No | No |

Counts are updated by hand with each release.

Release 0.2.0 was the last fully emulated version. The earlier fork that held it is
[gt4-NX-staticrecomp](https://github.com/MicleaChristian/gt4-NX-staticrecomp).

### What changed in 0.4.2

A hotfix on 0.4.1. In a Gran Turismo Mode showroom, while a newly chosen car was being loaded, the whole picture
could turn to garbage and the game could drop to about 2 FPS for many seconds before it recovered. That is fixed.
The fault was in 0.4.0 and 0.4.1. Speed and picture are otherwise those of 0.4.0. Notes:
[docs/release-notes/nx-0.4.2.md](docs/release-notes/nx-0.4.2.md).

### What changed in 0.4.1

A hotfix on 0.4.0. `core.elf` no longer has to be made on a PC: when it is missing next to the program, the program
makes it from your disc image's `CORE.GT4` at start, in a few seconds. A `core.elf` you already have keeps working.
Speed and picture are those of 0.4.0. Notes: [docs/release-notes/nx-0.4.1.md](docs/release-notes/nx-0.4.1.md).

### What changed in 0.4.0

Build `NX-2026-12-01-GJ`, first-model Switch, handheld, stock clock.

- **3D strips on the GPU.** The six VU1 triangle-strip entries that carry nearly all 3D geometry no longer send
  transformed vertices through the emulated GS. Their input goes to a vertex shader that does the transform, fog and
  clipping. VU1 time in a race fell from 21.9 to 12.6 ms a frame.
- **Model data kept in GPU memory.** A model's vertex data is the same from frame to frame, so it is uploaded once
  and named afterwards; 87% of the strips in a race reuse kept data.
- **Native drawing library, first functions.** The game's own drawing library is mapped (147 functions) and replaced
  one function at a time. Thumbnail tiles: 832 uploads a frame that were never drawn are gone. Texture sets are built
  from game memory. All menus now run at 60 FPS except car select. Race select went from 17 to about 27 to 30 FPS.
- **Race textures.** Uploads carry a content number, so textures are recognised without hashing their bytes
  (391 to 149 hashes a frame), and uploads stay out of emulated GS memory until something reads them.
- **Fixes.** Cars are no longer seen through walls and scenery (depth was written with the depth test off). Race
  textures no longer go wrong and stay wrong after a while (stale data replayed by the graphics queue).
- **Defaults.** GPU depth is on by default (`depth_off` turns it off; `depth_on` is no longer needed). The game starts
  without the start menu (an empty `launcher` file shows it).
- **Race speed.** On a fixed race scene replayed from recorded pad input (the bench, used for every speed change since
  2026-12-01): 20.65 FPS before the 3D work, 23.45 FPS in 0.4.0. Race speed was not measured again by hand.
  Overclocked (CPU 1785 MHz, GPU 921 MHz, memory 1600 MHz): about 45 to 60 FPS in races on all tracks, by hand;
  this does not count toward 1.0.
- New switch files: `strip3d.off`, `pieces.off`, `texids.off`, `texlazy.off`, `pglnative.off` and others, each turning
  one of the changes off for testing.

What limits a race now: the graphics thread, still busy with the GS model (about 800 draw batches a frame, because a
race frame uses about 440 textures, and emulated texture memory). The next work moves textures and batches to the
native path; the game code thread (about 22.6 ms a frame) is the limit after that.

### What changed in 0.3.0

Measured on a first-model Switch, handheld, stock clock, build `NX-2026-11-28-EA`.

- **Native video.** Intro and menu videos are decoded by a native MPEG-2 decoder (from GT3 Revisited, MIT) instead of
  the emulated IPU, and each picture goes straight to a GPU texture instead of 1,120 small uploads through GS memory.
  Menus with video: about 25 FPS in 0.2.0, about 54 FPS now.
- **First native VU1 programs.** The two triangle-strip programs that carry most of the 3D geometry have hand-written
  native versions (table above).
- **Graphics thread.** GPU work is submitted while a frame is still being recorded instead of once per frame, narrow
  render targets are read back early, palettes are decoded once per content, the texture cache no longer thrashes
  with decal-heavy cars, and uploads are copied faster.
- **Race speed.** 11 to 15 FPS in 0.2.0, 16 to 37 FPS now (26 on average over 49 fifteen-second windows).
- New switch files: `moviegpu.off`, `vunative.off`, `vunative27a8.off`, `gpueager.off`, `rbearly.off`,
  `clutrange.off`, `dirtytrim.off`, each turning one of the changes off for testing.

What still limits a race: all three worker threads are close to full at about 25 FPS (game code, VU1, graphics), so
60 FPS needs roughly a 2.5 times cut on each. That is the case for the native renderer of stage 2.

### Road to 60 FPS

60 FPS leaves 16.7 ms per frame on each thread. The table is the state in a race at about 25 FPS (build
`NX-2026-11-28-EA`, stock clock) and what is expected of each part. The "after" column is an estimate, not a
measurement.

| Part | Today | After VU1 and GS are native |
|---|---|---|
| VU1 thread | Full | Nearly gone: the vertex transform moves to the GPU |
| Graphics thread | Over 90% busy, mostly imitating GS memory (uploads, palette decode, write-backs) | Mostly gone |
| GPU | 47 to 84% busy at 20 FPS, much of it write-back and re-upload traffic | Expected to fit; not proven |
| Main thread (game logic, physics, AI) | 80 to 87% busy, about 30 ms per frame | Becomes the limit. Building PS2 draw packets goes away; the translated game code with its exact software floating point stays |

**Rewriting VU1 and the GS is not enough on its own.** It is expected to bring a race to somewhere around 35 to 50
FPS, with the main thread as the new limit. A locked 60 at the stock clock also needs the game code itself to get
about twice as fast. Menus are expected to reach 60 from the graphics work alone.

Work in order, largest expected win first:

| # | Work | Wins | Size |
|---|---|---|---|
| 1 | Native renderer for cars and track (GS workloads 4 and 5), vertex transform on the GPU | Frees most of the VU1 and graphics threads and part of the main thread in races and car select. The largest single step | Large |
| 2 | Game code built with link-time and profile-guided optimisation | Main thread; 28% less game-code time was measured on the PC build | Small |
| 3 | Hottest game functions rewritten natively, and a cheaper floating point path for the physics code | Main thread; needed for the last stretch to 60 | Large, done function by function |
| 4 | Remaining 3D workloads native: sky, shadows and reflections, effects (GS workloads 6 to 8) | Removes the last write-backs in a race and the car select stalls | Medium |
| 5 | Work moved off the main thread to idle cores (sound, disc, the game's own helper threads) | Main thread, a few ms per frame | Medium |
| 6 | Menus, HUD and screen effects native (GS workloads 2, 3 and 9) | Little speed; lets the GS model be removed completely | Medium |
| 7 | Remaining small VU1 programs | Little once step 1 is done; needed to remove the VU1 code completely | Small each |

Step 2 is cheap and independent, so it is worth doing first even though step 1 is the bigger win. Until step 1
lands, native versions of the hot VU1 programs (the clipping path of `0x27a8` next) keep paying off, but that work is
replaced by step 1.

> [!IMPORTANT]
> **You need your own original copy of the game.** This project does not include or distribute Gran Turismo 4. To
> play, make a disc image of your own **Gran Turismo 4 (USA, v2.00, SCUS-97328)** disc as a plain `.iso`.

> [!WARNING]
> **This is not playable at full speed yet.** The game boots, the menus work and races run, but well below the 60 FPS
> target. See [Where it stands](#where-it-stands). Expect bugs, slowdowns and picture errors.

## Where it stands

### Progress to 1.0

**1.0 means a locked 60 FPS on every screen, on a first-model Switch at the stock clock (no overclock).**

![Progress to 1.0](https://img.shields.io/badge/progress%20to%201.0-65%25-d29922?style=for-the-badge)
![Version](https://img.shields.io/badge/version-0.4.2-1f6feb?style=for-the-badge)

```
0.2.0  [#################.......................]  43%
0.3.0  [########################................]  61%
0.4.0  [##########################..............]  65%  ->  1.0 (60 FPS, stock clock)
```

| Reference screen | 0.2.0 | 0.3.0 | 0.4.0 | Target | Share of target |
|---|---|---|---|---|---|
| Car manufacturer menu | 55 FPS | 55 FPS (not measured again) | 60 FPS | 60 | 100% |
| Menus with video behind them | 25 FPS | 54 FPS | 60 FPS | 60 | 100% |
| Car select | 11 FPS | 11 FPS (not measured again) | 11 FPS (not measured again) | 60 | 18% |
| Race (6 cars) | 12 FPS | 26 FPS | 26 FPS (not measured again by hand; race bench 20.65 -> 23.45 FPS) | 60 | 43% |
| **Overall** | **43%** | **61%** | **65%** | | |

How the number is made: each screen's average speed divided by 60, capped at 100%, then the plain average of the four
screens. Speeds are 15-second averages from the built-in logs, measured on a first-model Switch, handheld, stock clock
(CPU 1020 MHz, GPU 307 MHz), on 2026-11-27 (0.2.0), 2026-11-28 (0.3.0) and 2026-12-01 (0.4.0; menu speeds
reported by the owner). The number only moves when a measured
run moves it; a screen that was not measured again keeps its last measured speed.

Overclocked speeds do not count toward 1.0. For reference, 0.4.0 at CPU 1785 MHz, GPU 921 MHz and memory 1600 MHz
runs races at about 45 to 60 FPS on all tracks (owner, by hand).

What already works:

- The game's own code (EE) and its VU1 vertex programs run as precompiled native ARM code. Nothing is translated
  while the game runs.
- Graphics are drawn by the Switch GPU through deko3d, not by a software rasteriser.
- Three worker threads: game code, VU1 and graphics each have their own CPU core.
- Sound, controller input, memory card saves and disc reading from the SD card.
- A 60 FPS limiter, an on-screen FPS counter and detailed performance logs, including a sampling profiler.

Known problems:

- Speed in races and on car select (table above).
- The race picture is slightly darker than it should be.
- Licence tests can crash when they start.
- A long stall when a car fades in on the car select screen.
- Choppy sound when the game runs below full speed.

## How it works today

The upstream project translates the PS2 game's machine code ahead of time into C++, and reproduces the PS2 hardware
the game talks to in software. This is a **hybrid recompilation**: PS2 hardware is still modelled in software, so
there is no claim of zero emulation yet. Removing that layer is the work described under
[Scope](#scope-a-native-port-not-an-emulated-one). Release 0.2.0 compiles the same C++ for the Switch's ARM processor
and replaces the parts that depend on the host machine:

- **Game code:** the recompiled EE units and VU1 programs, built with devkitA64.
- **Graphics:** the CoreGS front end from upstream, with a new back end that draws on the Switch GPU (deko3d) and
  writes pixels back to the PS2's video memory only when the game really reads them.
- **Platform layer:** audio, input, file access, threads and timing through libnx.

Design notes: [docs/SWITCH-PORT-PLAN.md](docs/SWITCH-PORT-PLAN.md),
[docs/NATIVE-PORT-PLAN.md](docs/NATIVE-PORT-PLAN.md). Upstream architecture:
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Requirements

- A Nintendo Switch that can run homebrew (Atmosphère).
- Your own disc image of Gran Turismo 4 (USA, v2.00, SCUS-97328) as a plain `.iso`.
- An SD card with room for the image and the program.
- Full memory access for the program: start it from a game title or a forwarder, not from the album applet.

## Install

Download the latest [release](https://github.com/MicleaChristian/gt4-switch-native-port/releases):

1. Unpack `GT4-Switch-Native-Port-0.4.2.zip` and copy the folder `sd/switch` onto the root of the SD card. You now have
   `switch/GT4/gt4recomp.nro`.
2. Copy your `.iso` into `switch/GT4/` (the card must be exFAT if the image is larger than 4 GiB).
3. Start it from the homebrew menu. At the first start the program makes `core.elf` from your disc image (a few
   seconds). No PC step is needed; the PC tool in the zip (`tools/`) is still there if you prefer it.

Full notes are in `INSTALL.txt` inside the zip.

Logs are written next to the program (`stderr_*.log`, `perf_*.log`, `sys_*.log`, `prof_*.log`).

## Build

You need [devkitPro](https://devkitpro.org/) with devkitA64, libnx and deko3d, and the recompiled game code generated
from your own copy of the game (the upstream [Build guide](docs/BUILD.md) covers the recompiler).

```sh
cd switch
make require SWITCH_EE_GENERATED=../private/switch-ee/generated BUILD=../private/build -j
```

The result is `gt4recomp.nro` in the build folder.

## Support

If you want to support the Switch port:

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/W1A12BEHQ8)

The recompilation itself is the work of the upstream project. If you enjoy it, please support them as well:
[ko-fi.com/moesuito](https://ko-fi.com/moesuito).

Bug reports are welcome in the [issues](https://github.com/MicleaChristian/gt4-switch-native-port/issues). Please say
which Switch model you use, docked or handheld, and attach the log files.

## Credits

**Switch port:** [MicleaChristian](https://github.com/MicleaChristian).

**GT4Recomp** by [moesuito](https://github.com/moesuito) and contributors is the project this port is built on: the
static recompilation, the runtime and the CoreGS renderer. Its contributors on GitHub: Wise
([gustavocanepa](https://github.com/gustavocanepa)), Julio Vitor Rufino ([JulioHeroZ](https://github.com/JulioHeroZ))
and Luan Antony ([luanantony](https://github.com/luanantony)).

| Project | Author | What it gives this project |
|---|---|---|
| [GT4Recomp](https://github.com/moesuito/gt4-staticrecomp) (MIT) | moesuito and contributors | The PC recompilation this repository grew out of and still carries the history of. |
| gt4-staticrecomp, the original project | [Kaezzey](https://github.com/Kaezzey) (Niket Shah) | Where GT4Recomp started. |
| [ps2-web-recomp](https://github.com/snuri00/ps2-web-recomp) (MIT) | snuri00 | The runtime foundation: EE-to-C++ translator, PS2 hardware models and the original VU1 compiler. |
| [gt4-decomp](https://github.com/gustavocanepa/gt4-decomp) (MIT) | gustavocanepa | GT4's decompilation: function names, class layouts and engine notes. |
| [Nenkai's GT research](https://github.com/Nenkai) | Nenkai | File formats and the VU1 microcode encryption scheme. |
| [GT4FS](https://github.com/Razer2015/GT4FS) | Razer2015 | GT4 volume file-system research. |
| [PCSX2](https://github.com/PCSX2/pcsx2) (GPL-3.0) | PCSX2 team | Decades of PS2 knowledge. No PCSX2 code is in the Switch program. |
| [devkitPro](https://devkitpro.org/), libnx, deko3d | devkitPro team, fincs | The Switch homebrew toolchain, system library and graphics API. |

Exact revisions and licenses of the upstream dependencies: [THIRD_PARTY.md](native/THIRD_PARTY.md),
[NOTICE.md](NOTICE.md), [SOURCES.md](SOURCES.md).

## License and legal

- The code in this repository is under the [MIT License](LICENSE), as upstream.
- **You bring your own game.** The project does not include Gran Turismo 4, disc images, BIOS files, keys or saves.
- "Gran Turismo" and "PlayStation" are trademarks of Sony Interactive Entertainment. Gran Turismo 4, its logos and
  artwork belong to Sony Interactive Entertainment and Polyphony Digital. "Nintendo Switch" is a trademark of
  Nintendo. This is an unofficial fan project, not affiliated with or endorsed by any of them.

## Documentation

[Switch port plan](docs/SWITCH-PORT-PLAN.md) · [TASKS](TASKS.md) · [BUILD](docs/BUILD.md) ·
[ARCHITECTURE](docs/ARCHITECTURE.md) · [STATUS](docs/STATUS.md)
