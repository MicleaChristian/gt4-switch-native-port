# Switch port priorities

Set by the owner on 2026-11-29. Every session works from this list, top item first. Work that is not on the list,
or out of order, needs the owner's go-ahead first.

**Goal (1.0):** a locked 60 FPS on every screen, first-model Switch, stock clock, no frame skip, no hacks.

## Now

### P1: Gran Turismo mode menus (GS workload 2: menus and 2D interface)

The Gran Turismo mode menu runs very badly. It is the first thing a player sees after the intro, and the
menus are the screens closest to 60 FPS today.

0. Map the game on the PC build (added by the owner 2026-11-29, also serves P2 to P4): run GT4Recomp for Windows
   with a logger that records, per screen, every VU1 program run (key, entry, calls) and every kind of GS draw
   (texture formats, sprites or triangles, depth, blending, picture read-backs), and turn it into a table of which
   VU1 program and which GS workload appears on which screen. First by playing through the game by hand; then, if it
   works, a scripted tour (the runtime can press buttons from a script and make save states) that visits every
   scene without a person. The tooling is there in part: `Jogar-GT4.cmd` and `scripts/play_external_runtime.py`
   (with a `vu1_record` option). PC speed numbers do not count; only the map does.
1. Measure: one console run through the GT mode menu (home screen, dealer list, garage) with the usual logs and the
   profiler. Write down FPS per screen and what each thread spends its time on.
2. Find what the menu asks of the GS: textures and their upload paths, palette changes, write-backs, full-screen
   copies and blends, how many draw batches per frame.
3. Fix the largest cost first, check on the console, repeat until the menu holds 60.
4. Then make the 2D interface native (GS workload 2): menu pictures and text drawn straight with deko3d, without the
   GS model. It counts in the README tracker once a console run shows it.

**Order changed by the owner on 2026-12-01: native first, optimisation after.** Step 3 (tuning the emulated path)
stops at build FL (heaviest GT mode menu screen 52.2 FPS on the fixed bench scene, was 50.6). Step 4, the native 2D
interface, is the work now. Speed work on the emulated path waits until the native conversion is done; a tuning
change is made only when the native work itself needs it.

Done when: every GT mode menu screen holds 60 FPS at the stock clock, and workload 2 is native.

## Next (in this order, after P1)

- **P2: race rendering.** Native renderer for cars and track (GS workloads 4 and 5) with the vertex transform on the
  GPU. The graphics thread limits the race today (about 27 FPS). Part of P2:
  - cars visible through walls: fixed in build FY, 2026-12-01 (the renderer wrote depth with the depth test off;
    see NATIVE-3D.md);
  - licence races crash on launch: fixed first in P2, so licence races can be used as race test scenes (needs a
    run with `logsync.on`; check once with `vunative.off`).
- **P3: main thread.** Game code built with link-time and profile-guided optimisation, then the hottest functions.
  Pulled forward into P1 by the owner on 2026-11-29 ("Pull P3 forward"): on the heaviest GT mode menu screen (about
  50 FPS after build EZ) the main thread limits the frame, and the game's own translated code is 48% of it (copying
  GIF/VIF data to the VU thread 16%, VU0 11%). Started with profile-guided optimisation of the translated EE units.
- **P4: remaining 3D workloads** (sky, shadows and reflections, effects; GS workloads 6 to 8).

## Parked (not worked on until the owner says so)

- More hand-written VU1 programs: only where P1 or P2 needs them.
- Generic VU translator speed-ups.
- More GPU texture slots for the largest size class (GT mode race choice submenu, 17 FPS: 3 slots, about 9 such
  textures a frame, 25 ms of decodes a frame). Owner on 2026-12-01: "No, native only". The native texture path for
  texture sets (slice N2 in PGL-MAP.md) is the way this screen gets fixed.
- By reference for queue payloads under 2,048 bytes (build FM idea, dropped 2026-12-01).

## How work is done

- One priority at a time. Each step: measure, change, console run, compare the logs, then the next step.
- Every build names its goal in the build stamp's comment and the hand-over note.
- Anything found on the way that is not the current priority goes to "Parked" with one line; it is not worked on.
- The README tracker and this file are updated when a priority changes state.
