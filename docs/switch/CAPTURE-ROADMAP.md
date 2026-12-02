# Capture roadmap (Switch port)

A checklist of the screens to visit with capture mode on, so that the native work can be written and checked on
the PC before it goes to the console. Capture mode is in `switch/source/capture_nx.cpp` (from build
`NX-2026-12-02-GS`).

The screen names below are written from memory of the game and may differ slightly from what your screen says.
If you meet a screen that is not listed, mark it anyway and write its mark number at the end of this file.
Skip anything your save has not unlocked.

## Before you start

1. Copy the build to the SD card.
2. Next to `gt4recomp.nro`, create an empty file `capture.on`.
3. Delete `shapecap.on` and `bench.txt` replays you do not want (a bench replay would drive the pad).
4. Have a few GB free. A mark writes about 5 to 10 MiB; 300 marks are about 2 to 3 GiB.
5. Play handheld (the touch screen is the trigger). Docked, press both sticks together instead.

## How to mark a screen

1. Go to the screen and wait until it is fully drawn and has settled (animations in, car loaded, lights on).
2. **Double tap the touch screen** (two taps within half a second).
3. The top left line shows **`CAPTURE n ..`** while the mark is recorded and written (one to a few seconds), then
   **`CAPTURE n SAVED`** for three seconds. `n` is the mark number. Between marks the line shows `FPS .. CAP n`,
   with the number of the last mark.
4. Write `n` in the "Mark" column of the table. A tap is ignored until the last mark says SAVED.
5. In a race, keep driving for two seconds after the tap: the two frames after the tap are what is recorded.

If no confirmation appears, the tap was not taken: tap again. The numbers only go up; a repeated screen simply
gets a new number.

When you are done, close the game normally (so the files are complete) and tell the agent "done, pull logs".

## Part 1: start and top menus

| # | Screen | What to do | Mark |
|---|---|---|---|
| 1.1 | Opening logos | mark once during a logo | |
| 1.2 | Intro movie | mark twice, at different scenes | |
| 1.3 | Title screen ("press start") | mark once | |
| 1.4 | Top menu | mark once with the cursor on Arcade, once on Gran Turismo Mode | |
| 1.5 | Options: top list | mark once | |
| 1.6 | Options: each page (controller, sound, screen, game, network, memory card) | mark each page once | |
| 1.7 | Memory card save and load dialogs | mark the dialog, and the "saving" message | |
| 1.8 | Replay theatre and music theatre, if on the top menu | mark each list once | |

## Part 2: Arcade mode menus

| # | Screen | What to do | Mark |
|---|---|---|---|
| 2.1 | Arcade mode: Single Race, Time Trial, 2P Battle list | mark once | |
| 2.2 | Difficulty select | mark once | |
| 2.3 | Course category select (world circuits, original circuits, city courses, dirt and snow) | mark once | |
| 2.4 | Course list of each category | mark each of the four lists once, with the course preview shown | |
| 2.5 | Car class or country select | mark once | |
| 2.6 | Manufacturer list | mark once | |
| 2.7 | Car select with the 3D car (known slow screen) | mark three cars: one road car, one race car, one old car | |
| 2.8 | Car colour select | mark once | |
| 2.9 | Race settings (transmission, tyres, driving aids) | mark once | |
| 2.10 | Loading screen before a race | mark once while it loads | |

## Part 3: races, by what the picture contains

Each race gets the same six marks. Use Arcade, Single Race, six cars, unless the row says otherwise.

**The six marks of a race:** (a) on the grid before the start, (b) just after the start with cars in front,
(c) mid lap in a corner with at least two cars in view, (d) alone on a straight at speed, (e) the pause menu,
(f) after the finish: the results screen.

| # | Kind of track | A track to use | Marks a to f |
|---|---|---|---|
| 3.1 | Permanent circuit, day | Tsukuba or Suzuka | |
| 3.2 | Long circuit with scenery | Nurburgring Nordschleife | |
| 3.3 | City course, day | New York or Tokyo R246 | |
| 3.4 | City course, night | Special Stage Route 5 | |
| 3.5 | Night with many lights | Hong Kong or Seoul | |
| 3.6 | Wet track | Tsukuba Wet or Special Stage Route 5 Wet | |
| 3.7 | Dirt (one opponent, dust) | Grand Canyon or Cathedral Rocks | |
| 3.8 | Snow and ice | Chamonix or Ice Arena | |
| 3.9 | Original fantasy circuit | Trial Mountain or Deep Forest | |
| 3.10 | High speed oval | Test Course or Motegi Super Speedway | |
| 3.11 | Narrow old town | Citta di Aria or Costa di Amalfi | |
| 3.12 | The bench track you already use | your race bench track | |

Extra marks, once each, on any one race:

| # | Situation | What to do | Mark |
|---|---|---|---|
| 3.20 | Bumper view | mark once | |
| 3.21 | Chase view | mark once | |
| 3.22 | Looking back | hold the look-back button and mark | |
| 3.23 | Car with brake lights on and one with headlights at night | mark behind a braking car | |
| 3.24 | Smoke or dust | spin the wheels or run wide on dirt, mark in the cloud | |
| 3.25 | Collision close up | mark against another car or a wall | |
| 3.26 | Race car with rear wing, and an open-wheel or very old car | one mark each as your own car | |
| 3.27 | Pit stop, if the race has one | mark in the pit lane and during the stop | |
| 3.28 | Time Trial with the ghost car | mark with the ghost in view | |
| 3.29 | 2P Battle, split screen | mark on the grid and mid race | |

## Part 4: replays

| # | Screen | What to do | Mark |
|---|---|---|---|
| 4.1 | Replay after a race, TV cameras | mark four different camera shots (far, close, low, from above) | |
| 4.2 | Replay, in-car and chase views | mark once each | |
| 4.3 | Replay with the information overlay on | mark once | |
| 4.4 | Replay menu (save replay, exit) | mark once | |
| 4.5 | Night replay and wet replay | one mark each (lights and reflections) | |

## Part 5: Gran Turismo Mode menus

| # | Screen | What to do | Mark |
|---|---|---|---|
| 5.1 | World map, whole | mark once, then once with the cursor on a different area | |
| 5.2 | Home: top | mark once | |
| 5.3 | Home: garage list | mark the list, and one car's detail page | |
| 5.4 | Home: status, game progress, diary or calendar | mark each once | |
| 5.5 | Car town of a country: manufacturer list | mark one from Japan, one from Europe, one from America | |
| 5.6 | A dealer: new car line-up | mark the list | |
| 5.7 | A dealer: one car's page with the 3D car | mark two different cars | |
| 5.8 | A dealer: buying dialog and colour choice | mark each once | |
| 5.9 | A dealer: tuning shop lists (engine, drivetrain, suspension, tyres, other) | mark each list once | |
| 5.10 | A dealer: one-make race list | mark once | |
| 5.11 | Used car showrooms (there are three) | mark each list once, and one car's page | |
| 5.12 | Tuner village | mark the list and one tuner's page | |
| 5.13 | GT Auto: top | mark once | |
| 5.14 | GT Auto: car wash, oil change (while it plays) | mark each during the animation | |
| 5.15 | GT Auto: wheel shop, wing shop | mark each list and one preview | |
| 5.16 | Licence centre: licence list | mark once | |
| 5.17 | Licence centre: test list of one licence | mark once | |
| 5.18 | Race halls: beginner, professional, extreme, endurance, special conditions, driving missions | mark each hall's list once | |
| 5.19 | An event's page (entry list, prize) and its race list | mark each once | |
| 5.20 | Pre-race menu of an event (settings, start, B-spec choice) | mark once | |
| 5.21 | Car settings page (the tuning sliders) | mark two pages | |
| 5.22 | Regional event halls (Japanese, American, European) | mark each list once | |
| 5.23 | Power and Speed (test course, drag strip, top speed) | mark the list once | |
| 5.24 | Circuits: free run, photo, family cup choice | mark once | |
| 5.25 | Prize car screen, licence result screen with the medal | mark when they appear | |
| 5.26 | Messages and dialogs (not enough credits, confirm) | mark two different ones | |

## Part 6: Gran Turismo Mode driving

| # | Screen | What to do | Mark |
|---|---|---|---|
| 6.1 | A licence test: briefing, the demonstration, the run, the result | mark each of the four | |
| 6.2 | A licence test that is known to crash at start | try one; if it crashes, note which test (no mark needed) | |
| 6.3 | A coffee break test (cones) | mark during the run | |
| 6.4 | A driving mission (rolling start, overtaking) | the six race marks | |
| 6.5 | A beginner hall race with rolling start | the six race marks | |
| 6.6 | Special conditions rally race (dirt or snow, one opponent) | the six race marks | |
| 6.7 | B-spec mode: director screen with the map and commands | mark the director screen and the race view | |
| 6.8 | B-spec at 3x speed | mark once | |
| 6.9 | Test course top speed run and drag strip | mark the start and mid run | |
| 6.10 | Endurance race with pit stop and tyre wear display | mark the pit stop | |

## Part 7: photo mode

| # | Screen | What to do | Mark |
|---|---|---|---|
| 7.1 | Photo travel: location list | mark once | |
| 7.2 | Photo travel: a location with the car placed | mark two locations | |
| 7.3 | Camera controls (zoom, aperture overlay) | mark once | |
| 7.4 | Taking the picture (the processing bar) and the result | mark each | |
| 7.5 | Photo mode from a replay | mark once | |

## Part 8: anything left

| # | Screen | Mark |
|---|---|---|
| 8.1 | | |
| 8.2 | | |
| 8.3 | | |
| 8.4 | | |

## What a mark records

- `marks.txt`: number, guest frame, scan-out, seconds since start.
- `shapelists.bin`: every 3D shape draw of the two frames after the mark, with the game's command, the graphics
  state and what the game wrote to its draw list; the texture and material tables once per mark.
- `gsframes.bin`: everything the graphics thread executed in those two frames, for replay on the PC.
- `[tt]` lines in the log: every texture upload and texture use of those two frames.
- `shapecap.bin` (not per mark): every model piece the session met, once.

Not recorded by this build: the list of functions called per screen (needs the separate census build), and
calls of VU1 programs (needs `vucap.on`, which turns the native VU1 programs off and is a session of its own).
