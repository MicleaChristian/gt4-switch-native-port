# Porting guide: a PS2 static recompilation on the Nintendo Switch

What the Gran Turismo 4 port taught, written so the same work can be done on another PS2 game. It separates what
carries over to any game from what was specific to this one. State: 2026-12-01, development build FS; the port is not
finished (menus hold 60 frames per second, races run at about 25 to 30).

Sources: the run ledger (`tools/emu-debug/RUNS.md` in the owner's outer folder), `docs/switch/PGL-MAP.md`,
`docs/switch/PRIORITIES.md`, `docs/switch/PC-MAP.md`, the journals, and the session notes of builds DO to FS.
Numbers are from console runs at the stock clock unless marked otherwise.

## 1. What the port is made of

| Part | What it is | Carries over |
|---|---|---|
| Game code (EE) | The game's MIPS code translated ahead of time to C++ units (one per 16 KiB of addresses, a `switch` on the entry address), compiled for AArch64. No interpreter and no JIT for the EE. | Yes, the translator is game-independent |
| Runtime | MIT ps2-web-recomp: memory, DMA, VIF, GIF, kernel calls, IOP, SPU2, disc. Edited for the Switch; the edits are kept as a patch in `switch/patches/`. | Yes |
| VU1 and VU0 | Microcode translated ahead of time per (program key, entry), with an interpreter as a counted fallback. | The translator yes, the programs no |
| GS | Our own front end (GIF parser, register file, batches) and a deko3d backend that draws batches and keeps GS memory in step ("write-back"). | Yes |
| Threads | Main (game code), VU (VIF unpack and VU1), GS (front end and GPU). A Switch application gets three cores, so that is all of them. | Yes |
| Native pieces | Hand-written replacements of the game's own libraries and VU1 programs. | The method yes, the code no |

The hard limit on this console: once all three cores are busy, moving work between threads gains nothing. Every
further frame per second comes from doing less work.

## 2. Order of work for a new game

1. **Get the translated game running on the PC first.** The PC build is where arithmetic is proven and where the
   game is mapped. Do not start on the console.
2. **Bring up the Switch build with the plain emulated path**: translated EE, interpreted or translated VU, GS on
   deko3d. Expect single-digit frame rates in 3D.
3. **Build the measuring tools before optimising** (section 3). This port lost days to builds made without them.
4. **Fix structural costs that every game has** (section 4).
5. **Find the game's own libraries** (section 5): the movie player, the graphics layer, the hot VU1 programs.
   Replace them with native code one function at a time.
6. **Only then tune.** The owner's rule since 2026-12-01: native conversion first, optimisation after.

## 3. Tools to build first

Each one paid for itself several times. They live in `tools/emu-debug/` (outer folder) unless a path is given.

- **One build script** (`nxbuild.sh <tag>`): bumps the build stamp in the log and on screen, deletes objects that
  have no header dependencies, builds, archives the ELF with debug lines, exports the NRO. A run of the wrong build
  wasted a console session more than once; the on-screen stamp ended that.
- **A run ledger** (`RUNS.md`): one row per console run with the change, the expected log lines, the result, and a
  kill condition written before the run. Without it the same idea was tried twice.
- **A fixed bench scene**: pad input recorded on the console and replayed (`native/bench_run.hpp`), a measuring
  window that starts after the last pad change, a scene check, and the program quits at the end. Measured noise:
  about 2 frames per second between two builds of the same code (code layout), about 0.35 between two runs.
  Changes smaller than that need an A/B switch inside one run.
- **A sampling profiler on the console** with per-thread buckets, system calls by number, and a tool that maps
  samples to source lines and to guest addresses (`prof/`).
- **A call census** (`switch/source/census_nx.cpp`, file `census.on`): which guest functions run in a scene and how
  often. It needs a copy of the translated units with a counter on direct calls. It found the game's graphics
  library in one run.
- **A VU1 capture and PC replay** (`vu1cap`, `vu1replay`): the console records program calls (registers and VU
  memory before and after, kicked packets); the PC replays them through the translated program and through any
  replacement and compares bit for bit. Every hand-written VU1 program was proven this way before a console build.
- **A differential tester for the translator** (`ee_regcache/`): old and new output of a unit run on the same random
  states, compared in registers, memory and call logs. It caught two real bugs in the register cache.
- **Switch files next to the program** (`name.off`, `name.on`): every change has one. A broken picture is then
  bisected on the console without a rebuild.
- **Logs written by a background thread**. Unbuffered logging to the SD card caused one frame of 90 to 140 ms per
  second; a `logsync.on` file restores direct writes for crash hunts.

## 4. What paid on the emulated path (any game)

- **GPU command lists submitted early** instead of once per frame: GPU wait fell from over 1,000 ms to about 30 ms
  per 60 frames.
- **Enough GPU texture slots per size class.** A class with too few slots re-decodes textures every frame. The log
  line to watch is slots re-used per 60 frames near a multiple of 60.
- **Palette decodes kept by content**, not by a load counter: 10% of the GS thread to 3%.
- **Exact footprints for GS memory reads** (palette loads, texture rows actually sampled). Whole-page footprints
  caused write-backs of render targets that were never touched.
- **Copy out a small render target when the game leaves it**, so a later read waits only for that copy.
- **Register caching in the EE translator** (guest registers in C++ locals, stored only where needed): the hottest
  units ran 20 to 30% faster.
- **VU0 microcode translated ahead of time** and **NEON forms of the VU float helpers**.
- **Queues that look for work for a short time before sleeping**; no fixed 1 ms naps.
- **Repeated queue payloads sent by reference** (address plus hash) instead of copied.

## 5. What did not pay

Recorded so nobody tries them again without a new reason.

- Profile-guided optimisation of the translated units: nothing measurable.
- A leaner calling convention for units (`preserve_none`): slower, the compiler kept more on the stack.
- Calls inside a unit turned into jumps: slower, far more spills.
- Guest memory on 2 MiB pages: 45 ns per random read, too little to matter.
- Skipping uploads whose bytes are unchanged: the game streams textures through the same memory, so the bytes
  really change, and the hashing cost more than it saved.
- Generated "fast form" of VU programs: exact, but not faster. The gains of hand-written programs come from
  restructuring (decision passes, hoisted constants), not from transcription.
- Removing single causes of write-backs one by one: the count did not fall until one frame was traced end to end.
- Frame skip: rejected by the owner as a hack.

General lesson: compiler-level and layout-level tweaks to translated game code reached a plateau quickly. Large gains
came only from replacing whole pieces of work with native code.

## 6. Going native: the method

The game stays translated; its libraries are replaced at their entry points.

1. **Find the seam.** Take a call census in the slow scene and group the hot functions by address range. In this game
   147 functions in one range were the game's OpenGL-style graphics library. A decompilation project of the same
   binary, when one exists, gives names and C source at the same addresses.
2. **Hook, do not rewrite.** A hook at a function's entry in the translated unit calls native C++ with the guest
   registers; it returns true when it did the work, false to run the game's code. A patch script inserts the hooks
   after every regeneration of the units (`tools/switch_pgl_native_patch.py`).
3. **Keep order with markers.** The game builds display lists that the GS thread executes later. A native command
   is stored on the side, and a marker is written into the list where the game's packet would have gone: one write
   to the GS's NOP register with a signature and a number. The list stays valid for a real GS.
4. **One slice, one build, one run.** Each slice replaces one function, has a switch file, and names the log lines
   that prove it. First slice of any new channel only counts markers on both threads.
5. **Prove arithmetic on the PC** against the translated original on captured calls, then check it again on the
   console inside the build.
6. **Fall back per call.** A native routine that meets a shape or value it does not handle returns false before it
   changed anything, and the translated code runs. Count the fallbacks in the log.

Results in this game: native movie decoding and movie pictures straight to a GPU texture (menus from 40 to 60);
texture uploads replaced by GPU textures built from guest memory (one menu screen from 52 to 60, another from 17 to
about 28); hand-written VU1 strip, clip and lighting programs (race from 8 to 14 up to 24 to 31).

Traps met on the way:

- Areas of GS memory must be compared by exact blocks. Games keep a palette in the spare blocks of an image's last
  page row; a page-row comparison threw away every native image.
- The game may show a picture buffer older than the last one decoded.
- A hooked unit loses its register cache when the hook sits at a label inside it. A hook at the unit's entry switch
  keeps the cache.
- Object files without header dependencies must be deleted by hand after a header change.
- A capture that flushes every record to the SD card makes the run unplayable; buffer it.

## 7. What was specific to Gran Turismo 4

Not reusable as code, useful as examples of what to look for:

- its graphics library "PGL" and the shadow of GS registers it keeps in the scratchpad (`docs/switch/PGL-MAP.md`);
- its VU1 programs, their memory layout and their entries (`tools/vu_recomp/src/vu1_native_*.hpp`);
- its movie library and the IPU use behind it;
- texture streaming through 64-pixel-wide strips of GS memory every race frame.

## 8. What is not in the repository

- The translator copy with the register cache, the generated units, the runtime checkout and the VU capsules are
  under `private/`, which is ignored. The runtime edits are kept as `switch/patches/ps2-web-recomp-runtime-nx.patch`
  and the VU1 runtime files as snapshots next to it; the translator changes have no patch in the repository yet.
- `tools/emu-debug/` and the iteration skill are in the owner's outer folder, outside any repository.
- A second game needs its own disc, its own reconstructed ELF and its own generated code; none of that is ever
  committed.

## 9. How a session is run

- Read the priorities file, work the top item only.
- Before a build: say whether it converts something to native or tunes the emulated path, name the expected log
  lines and the kill condition, prove what can be proven on the PC.
- One variable per build, one console run per build, the result into the ledger.
- After several builds in a row without gain, stop and measure again instead of trying the next idea.
- The owner copies the program to the console and plays; the agent reads logs and screenshots.
