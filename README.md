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
not: release 0.2.0 reaches 11 to 15 FPS in a race, with whole CPU cores spent imitating PS2 chips.

**The goal of this repository is to remove that hardware layer.** The game's logic and physics stay as recompiled
code. Everything that feeds the screen is replaced, stage by stage, with code written for the Switch, so that the
game's draw requests go to the Switch GPU directly instead of passing through an imitation of VU1 and the GS.

| Stage | PS2 part replaced | Native replacement | State |
|---|---|---|---|
| 1 | IPU video decoder (menu and intro videos) | MPEG-2 decoder on its own CPU core, pictures sent straight to a GPU texture | Working in development builds, not in 0.2.0 |
| 2 | VU1 vertex programs and the GS | Native renderer: the game's models and draw lists drawn directly with deko3d | In progress |
| 3 | Remaining PS2 services (sound, timing, disc) | Native versions, only where measurements show a need | Not started |

Long term, recompiled game code is to be replaced by decompiled, readable source where that is practical.

### Conversion tracker

How much of the emulated VU1 and GS work has a native replacement. An item counts only when a build that contains
it has run on a console; "released" means it is in a published release.

![VU1 programs](https://img.shields.io/badge/VU1%20programs%20native-0%20%2F%20102-d73a49?style=for-the-badge)
![GS workloads](https://img.shields.io/badge/GS%20workloads%20native-1%20%2F%209-d29922?style=for-the-badge)

```
VU1 programs   [........................................]    0 / 102    0%
GS workloads   [####....................................]    1 / 9     11%
```

**VU1.** The game's VU1 microcode is one 16 KiB image. The PC build found 102 entry points in it, and each one is a
vertex program (transform, lighting, clipping and so on) that today runs as translated PS2 vector code on its own
CPU core. A program is converted when the objects it draws are drawn by native code and it is no longer run. Which
program draws what is not mapped yet; that mapping is the first job of stage 2.

| VU1 | Count |
|---|---|
| Entry points known | 102 |
| Role mapped (what it draws) | 0 |
| Replaced by native code | 0 |

**GS.** The GS has no programs to count, so it is tracked by workload: each kind of picture the game asks the GS to
produce. A workload is converted when it reaches the Switch GPU without passing through the GS model (its registers,
its video memory and the write-backs between the two). The list is this project's own split and may grow as the
game's draw code is mapped.

| # | GS workload | Native | Released |
|---|---|---|---|
| 1 | Video pictures (intro and menu backgrounds) | Yes, development builds | No |
| 2 | Menu and 2D interface | No | No |
| 3 | Race HUD | No | No |
| 4 | Car models | No | No |
| 5 | Track and scenery | No | No |
| 6 | Sky and backdrop | No | No |
| 7 | Shadows and reflections | No | No |
| 8 | Effects (lens flare, smoke, sparks, lights) | No | No |
| 9 | Screen effects that read the picture back (fades, blur, mirror) | No | No |

Counts are updated by hand with each release.

Release 0.2.0 is the last version built on the emulated VU1 and GS path. The earlier fork that held it is
[gt4-NX-staticrecomp](https://github.com/MicleaChristian/gt4-NX-staticrecomp).

> [!IMPORTANT]
> **You need your own original copy of the game.** This project does not include or distribute Gran Turismo 4. To
> play, make a disc image of your own **Gran Turismo 4 (USA, v2.00, SCUS-97328)** disc as a plain `.iso`.

> [!WARNING]
> **This is not playable at full speed yet.** The game boots, the menus work and races run, but well below the 60 FPS
> target. See [Where it stands](#where-it-stands). Expect bugs, slowdowns and picture errors.

## Where it stands

### Progress to 1.0

**1.0 means a locked 60 FPS on every screen, on a first-model Switch at the stock clock (no overclock).**

![Progress to 1.0](https://img.shields.io/badge/progress%20to%201.0-43%25-d29922?style=for-the-badge)
![Version](https://img.shields.io/badge/version-0.2.0-1f6feb?style=for-the-badge)

```
0.2.0  [#################.......................]  43%  ->  1.0 (60 FPS, stock clock)
```

| Reference screen | Speed in 0.2.0 | Target | Share of target |
|---|---|---|---|
| Car manufacturer menu | 55 FPS | 60 | 92% |
| Menus with video behind them | 25 FPS | 60 | 42% |
| Car select | 11 FPS | 60 | 18% |
| Race (Nürburgring, 6 cars) | 12 FPS | 60 | 20% |
| **Overall** | | | **43%** |

How the number is made: each screen's average speed divided by 60, capped at 100%, then the plain average of the four
screens. Speeds are 15-second averages from the built-in logs, measured on a first-model Switch, handheld, stock clock
(CPU 1020 MHz, GPU 307 MHz), on 2026-11-27. The number only moves when a measured run moves it.

With the console overclocked (CPU 1785 MHz) the race runs at about 20 FPS; that does not count toward 1.0.

What already works (0.2.0, still on the emulated VU1 and GS path):

- The game's own code (EE) and its VU1 vertex programs run as precompiled native ARM code. Nothing is translated
  while the game runs.
- Graphics are drawn by the Switch GPU through deko3d, not by a software rasteriser.
- Three worker threads: game code, VU1 and graphics each have their own CPU core.
- Sound, controller input, memory card saves and disc reading from the SD card.
- A 60 FPS limiter, an on-screen FPS counter and detailed performance logs, including a sampling profiler.

Known problems:

- Speed, on every screen except one (table above).
- The race picture is slightly darker than it should be.
- Cars can show through walls and scenery in races.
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

1. Unpack `GT4Recomp-NX-0.2.0.zip` and copy the folder `sd/switch` onto the root of the SD card. You now have
   `switch/GT4/gt4recomp.nro`.
2. Copy your `.iso` into `switch/GT4/` (the card must be exFAT if the image is larger than 4 GiB).
3. On a PC with Python 3, make `core.elf` from your own disc image with the tool in the zip (`tools/make-core-elf.cmd`
   on Windows, `tools/make-core-elf.sh` on Linux or macOS) and copy it into `switch/GT4/`.
4. Start it from the homebrew menu.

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
