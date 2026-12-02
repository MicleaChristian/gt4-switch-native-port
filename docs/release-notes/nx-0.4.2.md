**Work in progress. Not full speed yet: about 65% of the way to 1.0** (1.0 = locked 60 FPS on every screen, first-model Switch, stock clock).

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/W1A12BEHQ8)

A hotfix on 0.4.1: garbage picture in the showrooms while a car loads.

## What changed since 0.4.1

- **Fixed: garbage picture and about 2 FPS in a Gran Turismo Mode showroom while a new car loads.** After choosing another car the whole screen (text, car, background) could turn to noise for many seconds and then recover by itself. The fault was in 0.4.0 and 0.4.1.
  - Cause: a car's model data is the same every frame, so it is handed to the graphics side by reference and read a moment later. When the game loaded the next car into the same memory, data still on its way was read half-loaded, and the unit that reads it lost its place for every piece after it.
  - Fix: model data that changed while on its way is skipped for that one frame. At worst a piece of the previous car shows for one frame.
- **Capture mode, for development only.** With an empty file `capture.on` next to the program, a double tap on the touch screen records two frames of reference data (`CAPTURE n SAVED` appears top left). It is off without the file and is not needed to play. Its screen checklist is `docs/switch/CAPTURE-ROADMAP.md`.
- Work in progress on drawing models natively: the game's model data is now decoded by the port's own code in a dry run and compared with the emulated path (it matches). Nothing is drawn differently yet. `shapedry.off` turns the dry run off.

Speed and picture are otherwise those of 0.4.0 (race bench 23.5 FPS, stock clock).

## How it was checked

- On a PC: a test rewrites model data while a reference to it is on its way. 5 of 5 such packets came out as skipped data, and no later packet was wrong.
- On a first-model Switch: several car changes in the UK showrooms. Before the fix the log had 1,966 to 6,388 read errors per visit and the frame rate fell to 2 FPS; with the fix it had none, the slowest stretch was 17.9 FPS, and the counter shows the case was met and handled 446 times.

## You need your own game

Gran Turismo 4 is **not** included. You need your own **Gran Turismo 4 (USA, v2.00, SCUS-97328)** disc image as a plain `.iso`.

## Install

1. Download **GT4-Switch-Native-Port-0.4.2.zip** and unpack it.
2. Copy the folder `sd/switch` onto the root of your SD card. You now have `switch/GT4/gt4recomp.nro`.
3. Copy your `.iso` into `switch/GT4/` (the card must be exFAT if the image is larger than 4 GiB).
4. Start GT4Recomp from the homebrew menu with full memory access (from a game title or a forwarder, not the album applet). The first start makes `core.elf` from your disc image.

Updating from 0.4.1, 0.4.0 or 0.3.0: replace `gt4recomp.nro`. Your `core.elf` still works and is not touched.

## Files

| File | What it is |
|---|---|
| `GT4-Switch-Native-Port-0.4.2.zip` | Everything, laid out ready for the SD card, with the install notes and the optional PC tool. |
| `gt4recomp.nro` | The program alone, for updating an existing install. |
| `make-core-elf-tools.zip` | The PC tool for `core.elf` (unchanged since 0.2.0; not needed since 0.4.1). |

## Known problems

- Speed in races and on car select (see the 0.4.0 notes).
- The race picture is slightly dark.
- Licence tests can crash when they start.
- A long stall when a car fades in on the car select screen.
- Choppy sound below full speed.

Build: `NX-2026-12-02-GT`. Run on a first-model Switch before release.

Based on [GT4Recomp](https://github.com/moesuito/gt4-staticrecomp) by moesuito and contributors. Video decoder from [GT3 Revisited](https://github.com/matt-pulsipher/GT3-revisited) (MIT). Not affiliated with Sony, Polyphony Digital or Nintendo.
