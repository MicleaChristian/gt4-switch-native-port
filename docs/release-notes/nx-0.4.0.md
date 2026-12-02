**Work in progress. Not full speed yet: about 65% of the way to 1.0** (1.0 = locked 60 FPS on every screen, first-model Switch, stock clock). 0.3.0 was at 61%.

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/W1A12BEHQ8)

This is the first release where 3D geometry is transformed by the Switch GPU instead of an imitation of the PS2's VU1 and GS.

## What changed since 0.3.0

- **3D strips on the GPU.** The six VU1 triangle-strip entries that carry nearly all 3D geometry (`0x2058`, `0x1b88`, `0x1b60`, `0x27a8`, `0x1c78`, `0x1c50`) no longer send transformed vertices through the emulated GS. Their input goes to a deko3d vertex shader that does the transform, fog and clipping. VU1 time in a race: 21.9 ms a frame before, 12.6 ms now.
- **Model data kept in GPU memory.** A model's vertex data is the same from frame to frame, so it is uploaded once and named afterwards. 87% of the strips in a race reuse kept data.
- **Native drawing library, first functions.** The game's own drawing library is mapped (147 functions) and replaced one function at a time. Thumbnail tiles: 832 uploads a frame that were never drawn are gone. Texture sets are built from game memory. **All menus now run at 60 FPS except car select.** Race select: 17 FPS before, about 27 to 30 FPS now.
- **Race textures.** Uploads carry a content number, so textures are recognised without hashing their bytes (391 hashes a frame before, 149 now), and uploads stay out of emulated GS memory until something reads them.
- **Fixed: cars seen through walls.** Depth was written by draws that had the depth test off.
- **Fixed: race textures going wrong and staying wrong** after a while (stale data replayed by the graphics queue).
- **Defaults.** GPU depth is on by default (empty `depth_off` turns it off; `depth_on` is no longer needed). The game starts directly, without the start menu (empty `launcher` shows it).
- New switch files for testing: `strip3d.off`, `pieces.off`, `texids.off`, `texlazy.off`, `pglnative.off` (list in `INSTALL.txt`).

## Speed in this version

First-model Switch, handheld, stock clock (CPU 1020 MHz):

| Screen | 0.3.0 | 0.4.0 | Target |
|---|---|---|---|
| Car manufacturer menu | 55 FPS | 60 FPS | 60 |
| Menus with video behind them | about 54 FPS | 60 FPS | 60 |
| Car select | 11 FPS | not measured again | 60 |
| Race, by hand | 16 to 37 FPS, 26 on average | not measured again | 60 |
| Race bench (fixed scene, replayed pad input) | - | 20.65 FPS before the 3D work, 23.45 FPS now | 60 |

Overclocked (CPU 1785 MHz, GPU 921 MHz, memory 1600 MHz, first-model Switch): about 45 to 60 FPS in races on all tracks, by hand. Overclocked speeds do not count toward 1.0.

What limits a race now: the graphics thread, still busy with the GS model (about 800 draw batches a frame, because a race frame uses about 440 textures). Next: textures and batches on the native path.

## You need your own game

Gran Turismo 4 is **not** included. You need your own **Gran Turismo 4 (USA, v2.00, SCUS-97328)** disc image as a plain `.iso`.

## Install

1. Download **GT4-Switch-Native-Port-0.4.0.zip** and unpack it.
2. Copy the folder `sd/switch` onto the root of your SD card. You now have `switch/GT4/gt4recomp.nro`.
3. Copy your `.iso` into `switch/GT4/` (the card must be exFAT if the image is larger than 4 GiB).
4. On a PC with Python 3, make `core.elf` from your own disc image: on Windows drag the `.iso` onto `tools\make-core-elf.cmd`; on Linux or macOS run `bash tools/make-core-elf.sh /path/to/game.iso`. Copy `core.elf` into `switch/GT4/`.
5. Start GT4Recomp from the homebrew menu with full memory access (from a game title or a forwarder, not the album applet).

Updating from 0.3.0: replace `gt4recomp.nro`. The `depth_on` file can be deleted. Your `core.elf` still works.

## Files

| File | What it is |
|---|---|
| `GT4-Switch-Native-Port-0.4.0.zip` | Everything, laid out ready for the SD card, with the install notes and the `core.elf` tool. |
| `gt4recomp.nro` | The program alone, for updating an existing install. |
| `make-core-elf-tools.zip` | The `core.elf` tool alone (unchanged since 0.2.0). |

## Known problems

- Speed in races and on car select (table above).
- The race picture is slightly dark.
- Licence tests can crash when they start.
- A long stall when a car fades in on the car select screen.
- Choppy sound below full speed.

Build: `NX-2026-12-01-GJ` (commit 616fa144). Run on a first-model Switch before release, stock clock: race bench and menus.

Based on [GT4Recomp](https://github.com/moesuito/gt4-staticrecomp) by moesuito and contributors. Video decoder from [GT3 Revisited](https://github.com/matt-pulsipher/GT3-revisited) (MIT). Not affiliated with Sony, Polyphony Digital or Nintendo.
