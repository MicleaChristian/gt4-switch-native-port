**Work in progress. Not full speed yet: about 65% of the way to 1.0** (1.0 = locked 60 FPS on every screen, first-model Switch, stock clock).

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/W1A12BEHQ8)

A hotfix on 0.4.0: `core.elf` is now made on the console.

## What changed since 0.4.0

- **`core.elf` is made automatically.** Until now you had to make `core.elf` from your disc image on a PC with Python and copy it to the SD card. Now, when `core.elf` is missing next to the program, the program reads `CORE.GT4` from your `.iso`, unpacks it and writes `core.elf` itself at start. It takes a few seconds, once. A `core.elf` you already have is used as it is.
- If the file cannot be made, the start screen says why (no `CORE.GT4` in the image, another game version, card full or read-only).
- Two test switches of work in progress, both off by default: `setids.on` and `teximages.on`. They are not faster and are listed only for completeness.

Speed and picture are those of 0.4.0. Nothing in the drawing path changed for this release.

## How it was checked

- On a PC the new code's `core.elf` is byte-identical to the one the PC tool makes (6,123,004 bytes), and a damaged `CORE.GT4` is refused without leaving a file.
- On a first-model Switch: started with `core.elf` removed from the card; the game started and `core.elf` was written again.

## You need your own game

Gran Turismo 4 is **not** included. You need your own **Gran Turismo 4 (USA, v2.00, SCUS-97328)** disc image as a plain `.iso`.

## Install

1. Download **GT4-Switch-Native-Port-0.4.1.zip** and unpack it.
2. Copy the folder `sd/switch` onto the root of your SD card. You now have `switch/GT4/gt4recomp.nro`.
3. Copy your `.iso` into `switch/GT4/` (the card must be exFAT if the image is larger than 4 GiB).
4. Start GT4Recomp from the homebrew menu with full memory access (from a game title or a forwarder, not the album applet). The first start makes `core.elf`.

Updating from 0.4.0 or 0.3.0: replace `gt4recomp.nro`. Your `core.elf` still works and is not touched.

## Files

| File | What it is |
|---|---|
| `GT4-Switch-Native-Port-0.4.1.zip` | Everything, laid out ready for the SD card, with the install notes and the optional PC tool. |
| `gt4recomp.nro` | The program alone, for updating an existing install. |
| `make-core-elf-tools.zip` | The PC tool for `core.elf` (unchanged since 0.2.0; no longer needed). |

## Known problems

- Speed in races and on car select (see the 0.4.0 notes: race bench 23.5 FPS, stock clock).
- The race picture is slightly dark.
- Licence tests can crash when they start.
- A long stall when a car fades in on the car select screen.
- Choppy sound below full speed.

Build: `NX-2026-12-02-GP`. Run on a first-model Switch before release.

Based on [GT4Recomp](https://github.com/moesuito/gt4-staticrecomp) by moesuito and contributors. Video decoder from [GT3 Revisited](https://github.com/matt-pulsipher/GT3-revisited) (MIT). Not affiliated with Sony, Polyphony Digital or Nintendo.
