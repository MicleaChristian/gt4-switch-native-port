# The game's graphics layer (PGL) on the heaviest GT mode menu screen

Written 2026-12-01 for P1 step 4 in [PRIORITIES.md](PRIORITIES.md) (native 2D interface). It is the map the native
deko3d layer is designed from.

Labels: **Confirmed** = read in the source or measured; **Reading** = my interpretation of a function from its
source, not yet checked against its callers or a run; **Unknown** = no source and not analysed.

## Evidence

- Call census, build `NX-2026-12-01-FN`, fixed bench scene (heaviest GT mode menu screen), 1,200 VBlanks:
  `tools/emu-debug/runs/fn-race/census_1.txt` (the folder name is wrong; it is the menu run).
- Source: gt4-decomp, `private/references/gt4-decomp` (head `9bcd578c`), units `src/network/unit_00494578` and
  `src/engine/unit_0046A050`. Same game code as our disc (`docs/DECOMP-IDENTITY.md`).
- Reading digest (census counts next to each function's source): `tools/emu-debug/runs/fn-race/pgl_digest.txt`,
  made by `tools/emu-debug/pgl_digest.py`.

Limits of the census (Confirmed): it counts calls (`jal`, `jalr`), not tail jumps. A function that is only ever
reached by `return other(...)` does not appear. The sprite output functions `0x004A6668` and `0x00499948` and the
rectangle output `0x0049A150` are such cases: their callers are in the census, they are not. The count of 147
functions is therefore a lower bound. A race was not measured.

## Numbers (Confirmed)

| | per frame |
|---|---|
| Guest calls | 31,285 in 658 functions |
| Calls into `0x00490000`..`0x004AD000` | 10,382 in 147 functions |
| Of those, text renderer `0x00490000`..`0x00494500` | 4,473 in 28 functions |
| Of those, PGL `0x00494500`..`0x004AD000` | 5,909 in 119 functions |
| Entry points called from outside the region | 77 functions, 2,837 calls |
| With C source in gt4-decomp | 118 of 147; 62 of the 77 entry points |
| Data sent to the GS | one display list a frame: about 2,004 DMA pieces, 2.57 MiB (GIF channel), plus 592 pieces, 0.12 MiB on VIF1 |

Nothing above `0x004AD000` was called by the graphics path.

## How it works (Confirmed unless marked)

PGL is an OpenGL 1.x style library whose state is a **shadow of the GS registers**, kept in the scratchpad at
`0x70002000` (the source calls it `spr_base()`).

- **State.** Setters write bit fields of shadow registers and set a bit in a dirty mask at `+0x1D8`. Shadow registers
  seen: frame and colour mask (`+0x170`..`+0x178`), Z buffer (`+0x188`), scissor (`+0x190`), alpha blend (`+0x198`),
  pixel test (`+0x1A0`), texture environment (`+0x1A8`, `+0x1B8`, `+0x1C0`).
- **Display list.** A write cursor at `+0x1F8` walks a buffer set by `0x004A1A00`. `0x004AB350` turns the dirty
  registers into GIF A+D register writes at the cursor (`0x004AB318` writes one register per set bit, from the
  tables `0x0062A040`, `0x0062A050`, `0x0062A060`). `0x0049FE28` wraps that in a GIF packet, `0x0049E5F8` in a VIF
  packet for the VU1 path.
- **Frame.** `0x004A1BB0` starts the list, `0x004A1C98` ends it, `0x004A11F8` hands it to the DMA controller through
  `0x004ABA50` (channel 1 and 2). The drawing functions themselves send nothing.
- **Textures.** A texture set (`PGLUtexSet`) is a table of 40-byte records holding TEX0, TEX1 and CLAMP values plus
  upload records (source address, size, format). `0x00499728` binds a set: it finds or makes room in a 32-entry
  cache of GS memory (`0x004AA650`, `0x004AAE50`, `0x004AAA20`, least recently used out through `0x004AAAF0`), moves
  the set's TEX0 page addresses to that place (`0x00498828`), and writes one upload packet per image
  (`0x00499508` -> `0x004A4CA8` -> `0x004A4CF0`: BITBLTBUF, TRXPOS, TRXREG, TRXDIR and a reference to the pixels in
  guest memory).
- **Matrices and lighting** are computed by VU0 micro programs (`vcallms 0x900`, `0x930`) and kept at `+0xFA0` and in
  eight 0xD0-byte light records at `+0x3E0`.
- **3D shapes** (`ModelSet2`, 13 models a frame on this screen) go through `0x0049D308`, which walks a shape's
  command list (`0x0049D080`, `0x0049D1A0`), selects texture and material by index (`0x0049CEA0`) and leaves the
  vertices to VU1 micro programs.

Consequence (Reading): the PGL interface is GL-shaped at the top, but its texture objects and several setters carry
GS formats (TEX0 fields, PSM codes, GS memory pages). A native PGL keeps the entry points and the scratchpad state
that game code reads back, and replaces three things: register output, texture upload, primitive output.

## Function groups

Calls per frame from the census. `E` marks an entry point called from outside the region. `-` = no decomp source.

### 1. Text (`PDISTD` font manager), `0x00490000`..`0x00494500`

| Address | Calls | Role |
|---|---|---|
| `0x00490290` E, `0x00490420`, `0x00494460` | 33 | select a font by name (`#digit`, `*scale` suffixes; hash table) (Confirmed) |
| `0x00490700` E, `0x00490740` E, `0x004908C0` E | 33 | set the text box rectangle, read a colour table, set the cursor (Confirmed) |
| `0x00490A08` E -> `0x00491418` | 33 | draw one string: layout, alignment, lines (Confirmed) |
| `0x00491220`, `0x00491028`, `0x00491380` | 28, 2, 3 | one line: measure pass then draw pass (Confirmed) |
| `0x004940E8` | 64 | walk the characters, `%` escapes for colour, symbols and font change (Confirmed) |
| `0x00493438` | 897 | read one character from the string (Confirmed) |
| `0x00492EA8` / `0x00492ED0` | 561 / 269 | per character: draw / measure, both through `0x00492978` (Confirmed) |
| `0x00491A80`, `0x00491AC0`, `0x00490640`, `0x00490660` | 704, 132, 267, 830 | glyph record lookup, advance, timing of text that types itself in (Reading) |
| `0x00491EB0` | 33 | text render state: blend on, texture parameters, screen scale (Confirmed) |
| `0x00491FC0` | 276 | **one glyph quad**: bind the font's texture set once, then output a textured sprite (`0x004A6668` or `0x00499948`, tail jumps) (Confirmed) |
| `0x00491F98` -> `0x004AA168` | 85 | current colour (Confirmed) |

### 2. State setters (PGL)

| Address | Calls | Role |
|---|---|---|
| `0x004A1638` E | 244 | `pglEnable(cap)`: caps 1..13, 0x64, lights 0x65..0x6C (Confirmed; name is mine) |
| `0x004AB040` E | 254 | `pglDisable(cap)`, the twin (Confirmed; name is mine) |
| `0x004A2808` E | 60 | blend: mode and fixed alpha (Reading) |
| `0x004A27C8` E, `0x004A28B8` E, `0x004A2858` E | 45, 45, 13 | pixel test fields: depth test mode, alpha test function and reference, a test flag (Reading) |
| `0x004A2930` E, `0x004A2980` E | 28, 26 | colour write mask (Confirmed) |
| `0x004A29A8` E | 53 | depth write on or off (Reading) |
| `0x004A26F0` E | 26 | depth function through the table `0x00629DD8` (Reading) |
| `0x004A4550` E | 79 | texture environment parameter, 14 kinds (TEX1, CLAMP, colour clamp fields) (Confirmed) |
| `0x004AA168` E - | 117 | current colour (Reading, from its callers) |
| `0x004A6100` E, `0x004A60E0` E | 13, 13 | a float colour and a four-float value at `+0xB00`, `+0xAF0` (Reading) |
| `0x004A5CC0` E, `0x004A5BF8` E, `0x004ABEC0` - | 13, 52, 52 | light model and material, light parameters (Reading) |
| `0x0049F3C0` E | 26 | three grey vectors at `+0xBA0` (ambient-like) (Reading) |
| `0x004A2E98`, `0x004A2DF8` E, `0x004A2D20` E, `0x004A2D60`, `0x004A2BC8`, `0x004A2590`, `0x004A3020` E | 13..26 | scissor, viewport, pixel offset, depth range: derived values (Confirmed) |
| `0x004A25F0` E, `0x004A2558`, `0x004A2478` E, `0x004A2A10` E, `0x004A2B10` E, `0x004A5FE0` E | 1..26 | frame buffer, Z buffer format, field mode, display setup (Confirmed) |
| `0x004A19D8` E - `pglFrontFace`, `0x004A19B0` E | 14, 13 | face winding, a cull value (Reading) |
| `0x004A5418` E - `pglPushAttrib`, `0x004A5688` E - | 13, 13 | save and restore state (Reading for the second) |
| `0x0049CC38` E, `0x0049CE40` E, `0x0049CE68` E, `0x0049CE88` E, `0x004A3078` E, `0x004A07F8` E, `0x004A7C00` E | 1..26 | small reads and writes of scratchpad fields (Confirmed) |

### 3. Matrices

| Address | Calls | Role |
|---|---|---|
| `0x004A53F8` E, `0x004A5400` E | 83, 83 | `vcallms 0x900` / `0x930`: matrix stack push and pop (Reading) |
| `0x004A5A90` E | 1 | orthographic projection (Confirmed) |
| `0x004A59B8` E, `0x004A7698` - | 13, 14 | load a matrix (Reading) |
| `0x004A7988` E -, `0x004A79B0` E -, `0x004A79D8` E -, `0x004A7350` - | 26 each, 78 | three transforms built on one helper: translate, scale, rotate (Unknown which is which) |
| `0x004A7844` E -, `0x004A7890` E -, `0x004A7454` E - | 32, 38, 28 | Unknown; called by the model code and by `mRenderContextPS2` slot 65 |
| `0x0049E3E0` E, `0x0049E480` -, `0x0049E548` - | 26, 56, 29 | bring the combined matrix up to date and load it into VU0 registers (Confirmed for the first) |

### 4. Textures

| Address | Calls | Role |
|---|---|---|
| `0x00499728` E | 56 | **bind a texture set** (see "How it works") (Confirmed) |
| `0x00498828`, `0x00499508`, `0x004A4CA8` | 46, 46, 143 | move TEX0 addresses, write upload packets (Confirmed) |
| `0x004A4CF0` | 975 | **one image upload packet** (BITBLTBUF, TRXPOS, TRXREG, TRXDIR) (Confirmed) |
| `0x004A4F48` E - | 832 | uploads driven by `0x001FE5B0` in the UI code: the 784 tile uploads a frame seen in the GS log (Reading) |
| `0x004AA650`, `0x004AAE50`, `0x004AAA20`, `0x004AA858` -, `0x004AAAF0` -, `0x004AAD78`, `0x004AAF38`, `0x004AA788`, `0x004AA6B8` E, `0x004AA4A0` E, `0x004AA558` E | 13..62 | the 32-entry cache of GS memory for texture sets (Confirmed) |
| `0x0049CC48` E - | 70 | make one 40-byte texture record current (Reading) |
| `0x0049CEA0`, `0x0049E228` - | 103, 13 | texture and material by index for model shapes (Confirmed for the first) |
| `0x0049AFD0` E, `0x0049B148` E, `0x0049AF00` E, `0x0049B220` E | 13..26 | fields of a texture record: function, filter, wrap, clamp region, size, page count (Confirmed) |
| `0x0049AC70` E - `pgluTexReset`, `0x0049AC98` E - `pgluTexImage` | 13, 13 | make a texture record from an image (names from Gran Turismo HD) |
| `0x004A2038` E, `0x004A1F60`, `0x004A4910` E | 59, 121, 59 | list marks around uploads (texture flush) (Reading) |

### 5. Primitive output

| Address | Calls | Role |
|---|---|---|
| `0x004A6668`, `0x00499948` | not in the census (tail jumps) | **textured sprite**: x0, y0, x1, y1, u0, v0, u1, v1 (Confirmed from the caller `0x00491FC0`) |
| `0x0049A080` E -> `0x00499F18` -, `0x0049A150` | 34 | **filled rectangle** from `mRenderContextPS2` slot 53 (Reading) |
| `0x004A3230` E -> `0x004A3910`, `0x004A30B0` - | 14 | **clear** colour and depth (Confirmed) |
| `0x0049D308` E -> `0x0049D080`, `0x0049D1A0`, `0x0049E5F8`, `0x0049EA80`, `0x0049ECF8`, `0x0049EE00` -, `0x0049F038` - | 29 | **3D shape**: command list, state packet for VU1, lighting set-up (Confirmed for the walk; the VU1 side is not mapped here) |
| `0x004998A8` - | 33 | Unknown; called by the text state set-up |

### 6. Register output

| Address | Calls | Role |
|---|---|---|
| `0x004AB350`, `0x004AB318` | 93, 140 | dirty shadow registers -> A+D register writes (Confirmed) |
| `0x0049FE28` | 66 | the same as a GIF packet in the list (Confirmed) |
| `0x0049E5F8` | 27 | the same wrapped for VIF1 (Confirmed) |

### 7. Frame and list control

| Address | Calls | Role |
|---|---|---|
| `0x004A1A00` E, `0x004A1BB0` E, `0x004A1C98` E | 1 each | set the list buffer, begin the list, end it (Confirmed) |
| `0x004A11F8` -> `0x004ABA50` | 1, 2 | start the DMA transfer of the list (Confirmed) |
| `0x004A22C0` E, `0x004A21F0`, `0x004A20C8` E, `0x004A23F0` E | 1 each | wait for VBlank, wait until VIF1, VU1 and GIF are idle (Confirmed) |
| `0x004A0F08`, `0x004A0F38`, `0x004A0F68` -, `0x004A0690`, `0x004A06F0`, `0x004A0B78` E | 1..7 | semaphores and locks around the list (Confirmed) |

## Callers on this screen (Confirmed)

- UI: `mRenderContextPS2` slots 50, 53, 55, 56, 61, 62, 65 (`0x002177B8`, the busiest: 13 calls a frame, about 400
  PGL calls), `mImagePS2` slot 12 (`0x002737D0`, binds a picture's texture set, 26 a frame), `mUpdateContextPS2` slot
  64, and unnamed UI functions `0x001FE5B0` (the tile uploads), `0x002472B8` (text boxes), `0x00231170`.
- Models: `ModelSet2::begin`, `_render`, `end`, `MModel` slots 1 to 3, `mModelSetPS2` slot 9.
- Start-up code `0x00105608`..`0x00107B98`: frame set-up, list begin and end, the kick.

## What a native layer replaces, in order

1. **Register output** (group 6): `0x004AB350` becomes "apply the dirty shadow registers to a native render state"
   instead of writing A+D words. One function, and every setter in group 2 stays as it is.
2. **Texture bind and upload** (group 4): `0x00499728` and `0x004A4F48` make or find a GPU texture keyed by the set's
   source data instead of placing it in GS memory. Removes the per-frame uploads this screen is dominated by.
3. **2D primitives** (group 5): sprite, filled rectangle, clear drawn with deko3d from the native render state.
   With 1 to 3 the text and the 2D interface reach the GPU without the GS model: that is GS workload 2.
4. **3D shapes** (`0x0049D308` and the VU1 programs behind it): the same seam for models, cars and track. Larger,
   and it needs the race census first.

Open before step 1 can be designed in detail: the 29 functions without source (above all `0x004A4F48`,
`0x004AA168`, `0x0049CC48`, `0x004A30B0`, `0x0049A150` and the matrix group), the full list of tail-jump targets,
and which scratchpad fields game code outside PGL reads back.

## Native layer: design (2026-12-01, proposal, nothing built)

Decision by the owner on 2026-12-01: native first, optimisation after. This section is my design for it; the owner
has agreed to start with register output and textures, not to the details below.

### What exists to build on (Confirmed, read in the tree)

- **Guest function hooks.** `tools/switch_native_movie_patch.py` inserts `if (hook(c)) return;` at a guest label of a
  generated unit. The hook is native C++ with the guest registers in `ps2::Cpu`; returning true means "handled,
  `c.pc` set". Two movie-library functions are replaced that way today. Units with hooks are generated without the
  register cache (`--no-cache-unit`), because at a label inside a cached unit the registers are in locals.
- **A GPU texture that is not in GS memory.** The video path (`writeback_dk.cpp`, "movie pictures straight to a GPU
  texture"): the main thread sends the game's upload without its pixels and marked, the GS thread skips the write to
  GS memory and records which source each destination tile holds, and `draw_batch` builds the texture from guest
  memory when a draw uses that area. It is hard-wired to 16x16 CT32 movie tiles.

### The pieces

1. **Order channel.** Native PGL code runs on the main thread while the frame's display list is still being written;
   the GS thread executes the list later. A native command must take effect at the same point of the list as the
   packet it replaces. So each native command is stored in a side buffer and a marker is written into the display
   list where the packet would have gone: one A+D write to the GS's NOP register (0x7F) whose data is the command's
   index. A real GS ignores it, so the list stays valid. The GS front end hands NOP writes with our signature to
   the native executor, after flushing the open batch.
2. **Native textures** (replaces group 4's uploads). Hook the bind of a texture set (`0x00499728`) and the tile
   uploader (`0x004A4F48`). For each image the native side records source address, size, pixel format and palette
   source, and emits "this GS memory rectangle now holds image N" as a command instead of the upload packet and its
   pixels. The GS thread keeps a map from GS memory rectangle to image; a draw whose texture lies in mapped
   rectangles gets a GPU texture decoded from guest memory (index and palette), cached by source and content. An
   ordinary upload over a rectangle clears its mapping. This is the video path, generalised from one tile shape to
   any image.
3. **Native render state** (group 6). `0x004AB350` already holds the whole truth as dirty shadow registers. The
   native executor reads the same shadow fields when it draws; the register packets stay in the list for the draws
   that are still emulated. No hook is needed until the last emulated draw is gone.
4. **Native 2D primitives** (group 5). Hook sprite (`0x004A6668`, `0x00499948`), filled rectangle (`0x0049A150`) and
   clear (`0x004A30B0`): each becomes a command (corners, texture coordinates, colour, image, a copy of the
   blend, test and scissor fields) drawn by a new function of the deko3d backend into the surface the frame
   register names. The surface bookkeeping stays in the backend until 3D is native too.

### Slices, each one build and one bench run

| Slice | Change | How it is checked |
|---|---|---|
| N1 | order channel only: markers from one hooked function, counted on the GS thread | counts equal on both threads, picture and `scene_diff` unchanged |
| N2 | native textures for texture-set binds | `[upload-shapes]` loses the 360x270 uploads, `upload copy` and GIF MiB a frame fall, picture unchanged |
| N3 | native textures for the tile uploader | the 784 uploads of 16x16 a frame are gone |
| N4 | native sprite: text first | glyph quads no longer reach the GS front end; text identical on screen |
| N5 | rectangle and clear | GS workload 2 native on this screen |

Each slice has a switch file to turn it off.

### Risks and open points

- The GS thread reads image pixels from guest memory later than the game sent them (same condition the video path
  and the by-reference ring form already accept).
- Texture decode on the native side must match the GS decode (palette layout, alpha from TEXA) or colours shift;
  N2 keeps the emulated draw, so a wrong texture is visible at once and can be compared with `nativetex.off`.
- 29 functions have no C source and this machine has no MIPS disassembler; the generated C++ is the only readable
  form of them today. Needed before N2: `0x004A4F48`, `0x0049CC48`; before N4: `0x004A6668`, `0x00499948`,
  `0x004AA168`; before N5: `0x0049A150`, `0x004A30B0`.
- Hooked units lose the register cache, which costs speed in the text code (`unit_00E4` is 8% of the main thread
  on this screen). A hook at the unit's entry switch instead of the label would keep the cache; to be tried in N1.
- GS memory no longer holds the images. Anything that reads those rectangles back (a copy inside GS memory, a
  picture read-back) sees old data. Not seen on this screen (0 write-backs); must be watched on others.

## Read from the game's machine code (2026-12-01, Confirmed)

Tool: `tools/emu-debug/gdis.py <address>` (capstone, in `private/tooling-venv`), from `private/switch-ee/core.elf`.

- **Two lists a frame.** The draw list goes out on DMA channel 1 (VIF1), the **texture list** on channel 2 (GIF,
  path 3). `0x004A11F8` starts both. The census's 2.57 MiB a frame on the GIF channel is the texture list: image
  pixels referenced in place.
- **Texture list layout.** It grows downwards from the cursor at scratchpad `0x700021FC`. Every block is linked from
  the address field of the tag before it (its location is kept at `0x70002208`) and ends in a NEXT tag.
- **`0x004A4F48`, one image upload.** Arguments: destination address, pixel format, buffer width, x, y, width,
  height (registers a0 to a3, t0 to t2) and the source pixel address (t3). It writes a block of nine quadwords: a
  CNT tag with six quadwords (BITBLTBUF, TRXPOS, TRXREG, TRXDIR through `0x004A4CF0`, then an IMAGE tag), a REF tag
  to the source pixels in guest memory, a NEXT tag. Images above 0x7FF8 quadwords are split. The count of pixel
  quadwords is added to scratchpad `+0x1030`.
- **`0x004A1FA8`** writes the list's control tags (with flags 0x10000, 0x20000 that the two channels use to wait
  for each other); `0x004A1F60` the matching mark in the draw list.
- **`0x0049CC48`, make a texture record current.** The 40-byte record is TEX0, TEX1, MIPTBP1, MIPTBP2, CLAMP. They
  go to the shadow registers at `+0x1C0`, `+0x1B8`, `+0x1C8`, `+0x1D0`, `+0x1A8`, through an optional global mask
  (table at `0x00624CC0`), and set dirty bits.
- **`0x004AA168`, current colour.** Stored at `+0xC20`, and with alpha scaled at `+0xC24`; with lighting on it
  continues in `0x004ABD40`.
- Sizes of the rest: sprite `0x004A6668` 71 instructions, `0x00499948` 133, clear `0x004A30B0` 96. The filled
  shape function `0x0049A150` is 4,098 instructions: slice N5 is larger than the others.

## Slice N1 (build NX-2026-12-01-FO)

Result (Confirmed, console run 2026-12-01, played by hand through menus and one race, 4,492 frames): 52,468 markers
sent, 52,468 seen, `out_of_order=0`, `foreign=0`, no halt. About 26 a frame on the heaviest menu screen (832 uploads
through `0x004A4F48`). During the race no marker was sent: the race does not call `0x004A4F48`. The channel works.

`switch/source/pgl_native_nx.cpp`. A hook at the entry of `0x004A4F48` (in the entry switch of `unit_00E9.cpp`, put
there by `tools/switch_pgl_native_patch.py`; the unit keeps its register cache) writes a marker block into the
texture list before every 32nd upload: CNT tag, GIF tag for one A+D write, a write to the NOP register `0x7F` with
`"NXG4"` and a running number, NEXT tag. The game's own upload then runs unchanged. The GS front end
(`FrontEnd::WriteRegister`) hands NOP writes to `gt4_gs_native_marker_hook`; the GS thread counts them and checks
the numbers arrive in order. Log every 600 frames: `[pgl-native] f= on= sent= seen= out_of_order= foreign=`.
Switch file `pglnative.off`. Every 32nd only, because the markers come on top of the game's own blocks and the
list's size is not known; from N2 on a marker replaces a block and is smaller than it.

## Slice N3 (build NX-2026-12-01-FP)

Result (Confirmed, console run 2026-12-01 by hand, 5,396 frames): the heaviest GT mode menu screen holds 59.9 FPS
(52.2 before) for 4,000 frames. 832 markers a frame sent and seen, `lost=0`, `out_of_order=0`; the 16x16 uploads no
longer appear in `[upload-shapes]`; GIF data 2,921 -> 2,037 KiB a frame. The owner saw a normal picture.

What the counters also say (Confirmed): `binds=0` and `fills=0` for the whole run, and one area made and removed per
frame. All 832 uploads go to the same GS memory area: it is one 128x128 picture sent 13 times a frame, and a 360x270
upload takes that memory again within the frame. No draw used it. So on these screens the game uploads a picture
it does not draw, and this slice removed that work. The native texture build (`guest_fill_texture`) has not run
once: it is still unproven and needs a screen that shows such a picture.

Done before N2 because its uploads turned out to be the simplest: the 832 uploads a frame through `0x004A4F48` on
the heaviest menu screen are 13 small animated pictures (128x128, 32-bit) of the UI's MStream class. The caller
`0x001FE5B0` (decomp source `src/ui/unit_001FC5F8/func_001FE5B0.cpp`) sends each as 64 tiles of 16x16 from the
picture's macroblock buffer, column by column, every frame.

- Main thread (`pgl_native_nx.cpp`, `gt4_pgl_tex_upload_hook`): for such a tile the hook does the function's work.
  It writes a marker block instead of the game's upload block, keeps a record (GS memory address, buffer width,
  tile position, guest address of the 1024 bytes), adds the 64 quadwords to the game's total at `0x70003030` and
  returns to the caller. Any other upload runs the game's code (`declined` in the log).
- GS thread (`writeback_dk.cpp`, `gt4_guest_img`): the marker handler records the tile in a "guest image" area;
  an ordinary upload over that memory removes the area; `draw_batch` builds a 128x128 texture at an area's address
  from guest memory and keys it by a hash of the bytes, taken once after new tiles arrived.
- GS memory is not written for these pictures and no GIF packet or pixel is sent for them.

Check on the bench: `[upload-shapes]` no longer lists 16x16 uploads at about 470,000 per 600 frames; `[pgl-native]`
`sent` about 832 a frame, `lost=0`, `binds` above 0, `fills` far below `binds` (a picture is rebuilt only when its
content changed); the small pictures look and animate as before. `pglnative.off` gives the old path.

## Slice N2 (builds NX-2026-12-01-FQ and FR)

Result (Confirmed, console runs 2026-12-01):
- FQ was wrong: menu pictures showed noise. Every image area was given up before its draw (`whole=9368`,
  `removed_by_uploads=9369`, `binds=0`): areas and uploads were compared by whole page rows, and the upload that
  follows an 8-bit image (its palette, kept in blocks of the image's last page row) counted as an overwrite.
- FR compares by the exact GS memory blocks (`buffer_blocks_of_rect`). Owner: pictures correct. `whole=6270`,
  `binds=6407`, `fills=29`, `binds_refused=0`, `lost=0`. The first native texels on screen. A texture is built only
  when its bytes changed: 29 builds for 6,407 uses.
- GT mode race choice submenu: 17.3 -> 26.6 to 29.8 FPS. Re-use of the largest GPU slot class 360 -> 0 per 60 frames,
  decodes 489 -> 32, GS draw 28 -> 14.5 ms a frame. Its limit is now VU1: 27.4 ms and 3,630 calls a frame.
- Still uploaded the old way: 32-bit and 4-bit images of texture sets and all palettes (`set_left`).

Text below is the description written before the runs.

The images of texture sets, 8-bit ones first (the 360x270 pictures of the heavy menu screen; about 8 a frame).

- Read from the machine code of `0x00499508` (Confirmed): a set has its image count at `+0x16` and 12-byte records
  at `+0x1C` (pixel address, BITBLTBUF destination word, width, height). The function takes
  `count * 0x80 + 0x10` bytes below the texture-list cursor and writes, per image, a block of eight quadwords: CNT
  tag of six (four upload registers through `0x004A4CA8`, IMAGE tag), REF tag to the pixels; a NEXT tag closes.
- Main thread (`pgl_native_nx.cpp`): the game's code writes the blocks. A hook at the entry of `0x00499508` notes
  the set and where the blocks go; a call at `0x00499788`, where the caller `0x00499728` continues, rewrites the
  block of every 8-bit image in place: one A+D packet of five NOP writes (the first a marker), and a CNT tag
  without data where the REF tag was. Same size, so nothing else in the list moves. Checked before rewriting: the
  block is the one expected for that record (CNT of six, REF with the record's size and address).
- GS thread (`gt4_guest_img`, kind 1): the area holds the image's format, size and guest address. `draw_batch`
  takes it for a texture of the same format and buffer width at that address and at least that size; the texels
  are the image's bytes through the palette TEX0 names (`ClutUnit::Decode`, as the ordinary decode). Palettes
  are still uploaded by the game.
- Also in FQ: the bench measures from 60 VBlanks after the recording's last pad change when at least 120 VBlanks
  follow (`bench_run.hpp`), so the race select recording measures that screen only.

Check: `[pgl-native]` `set_images` above 0, `binds` above 0 and `fills` far below `binds`, `binds_refused` 0;
`[upload-shapes]` loses the 360x270 lines; the menu pictures have the right colours. First test of the native
texel build (N3's never ran).

## Slice N2, 4-bit images (build NX-2026-12-01-FS)

The take rule of `gt4_pgl_texset_uploaded` now includes 4-bit images of even width; `guest_fill_texture` reads
two pixels a byte (the left one in the low half) through the 16-entry palette, and the hash covers half as many
bytes. 32-bit images are not taken (Reading, from the upload shapes and earlier runs): the game uploads textures of
other formats as raw 64-pixel-wide 32-bit strips of GS memory and draws from inside them with their own format and
address, so such a strip is a piece of GS memory, not a picture; and a palette is a small 32-bit image. Making
those native needs GS memory itself backed by guest memory, which is a different mechanism from a guest image.

Result on the console (Confirmed, run FS, GT mode menus by hand): `set_images=22620 whole=22611 fills=83
binds=29871 binds_refused=0 lost=0`. The 4-bit upload lines (psm 14) and the 360x270 line are gone from
`[upload-shapes]`, the menus hold 59.9 frames per second, and the owner reports the pictures as correct. Uploads
that remain: the 32-bit strips, the palettes, and one 8-bit 256x256 image that comes by another route. Race select is
now limited by VU1 (about 27 ms, 3,630 calls a frame), so the next gain in a race is on the 3D path, not here.
