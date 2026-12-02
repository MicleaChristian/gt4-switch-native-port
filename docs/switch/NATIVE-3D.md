# Native 3D path (Switch port)

Started 2026-12-01 on the owner's word ("Yes, start 3D"), after the native texture work of
[PGL-MAP.md](PGL-MAP.md). Priority P2 of [PRIORITIES.md](PRIORITIES.md): cars and track drawn natively, with the
vertex transform on the GPU. Labels: Confirmed, Reading (read from code, not yet seen in a run), Proposal.

## Where 3D geometry comes from (Confirmed from the game's code)

- A 3D shape is drawn by `0x0049D308` -> `0x0049D328` (C source in gt4-decomp,
  `src/network/unit_00494578/func_0049D328.cpp`). For every piece of the shape it writes one DMA REF tag into the
  draw list that points at **VIF data stored in the model itself** (unpack commands for positions, texture
  coordinates, colours and strip records), followed by VIF codes that set ITOP and start a VU1 program (MSCAL).
  The state the program needs (matrices, limits, lighting) goes to VU1 memory through `0x0049E5F8`.
- The VU1 program transforms the vertices and sends a GIF packet to the GS (XGKICK). The programs of the strip
  family, by entry: `0x2058` (strip, no clipping), `0x27a8` (strip with clipping), `0x1b88` / `0x1c78` and
  `0x1b60` / `0x1c50` (the same two loops behind a short prologue), and the lighting loops that run before them.
  All of these already run as hand-written C++ on the VU thread (`tools/vu_recomp/src/vu1_native_*.hpp`).
- On the race choice submenu of GT mode VU1 work is the limit: about 27 ms and 3,630 program calls a frame.

## The steps (Proposal)

| Slice | Change | State |
|---|---|---|
| G1 | Strips of the no-clipping loop (`0x2058`, `0x1b88`, `0x1b60`) transformed by the GPU; the VU thread still runs the program, only its packet is replaced | works on the console (run FV) |
| G2 | The VU thread stops running the vertex loop for those strips (only the registers the program leaves behind are computed) | works on the console (run GA) |
| G3 | The clipping loop (`0x27a8`, `0x1c78`, `0x1c50`) the same way: the GPU clips, so the guard-band test, the clipper and its re-entries are not needed | works on the console (run GB) |
| G4 | The lighting loops (`0x10a8`, `0x0418`, `0x0b48`, `0x1508`) in the vertex shader | |
| G5 | The seam moves up to `0x0049D328`: the model's VIF data is read once into GPU vertex buffers, and a shape is drawn from them with the matrices of the PGL state. No VIF unpack, no VU1, no GIF packet for 3D shapes | needs a race call census |

Each slice has a switch file, a PC check where the arithmetic can be checked, and one console run.

## Slice G1 (build NX-2026-12-01-FT)

**What changes.** `run_2058` (`vu1_native_2058.hpp`) offers the call's input to a sink at the point where it
kicks its packet. On the Switch the sink (`strip3d_sink` in the VU runtime, `gt4_strip3d_put` in
`switch/source/strip3d_nx.cpp`) stores the input as a record (`native/hw_gs/frontend/hw_strip3d.hpp`: positions,
texture coordinates, colours, strip lengths, the matrix VF28 to VF31, limit VF24, scale VF25, offset VF26) and
kicks a marker instead: a GIF packet with the packet's own PRE and PRIM fields and one write to the GS's NOP
register carrying the record's number (signature "NXS3"). The GS front end meets the marker where the packet
would have been (`FrontEnd::NativeStrip`) and puts the record into a batch of its own kind; the renderer
(`draw_batch` in `writeback_dk.cpp`) sets the batch's GS state exactly as for any batch and draws the records with
the vertex shader `gs_strip_vsh.glsl`, one `DkPrimitive_TriangleStrip` draw per strip.

**The arithmetic** (the program's, per vertex): `p = M * v`, `Q = 1 / p.w`, `s = min(p, limit) * Q`,
`XYZ = trunc((s * scale + offset) * 16)`, `STQ = (st * Q, Q)`. The shader then does what the CPU path does with a
GS vertex (XYOFFSET, the half pixel, NDC, depth).

**Facing.** The program draws a triangle whose area in `s` is positive, with the order alternating along the
strip, as GPU strips do. The renderer culls the back face and picks the front winding from the sign of
`scale.x * scale.y * y_sign` (NDC is y up on this device: the start-up self-test reports `y_sign=-1`). Reading,
not yet seen on the console: `strip3d.flip` selects the other winding, `strip3d.nocull` draws both sides.

**What is not exact.**
- The VU rounds every operation toward zero; the GPU rounds to nearest. PC check (below): x and y equal in 11,300
  of 11,302 vertices (two differ by 1/16 pixel), z equal in half and one float step (16 units) apart in the
  other half, facing equal in all. Geometry drawn by this path and geometry drawn by another program at the same
  depth can therefore differ by one step of z. To watch on the console: flicker where two layers lie on the same
  surface.
- Rules of the front end that look at single triangles are not applied to a record: the cull rectangle,
  degenerate and uncovered triangles (the rasteriser drops what covers no pixel), and the auto-flush of a batch
  that draws over its own texture. The drawn area of a batch of records is the scissor rectangle.
- A record whose PRIM is not a smooth-shaded triangle strip with STQ coordinates and without fog is transformed
  on the CPU by the front end (`transform` in `hw_strip3d.hpp`) and drawn through the ordinary strip code.

**PC check (Confirmed).** `tools/emu-debug/vu1replay` with `VU1NATIVE=1 VU1STRIP3D=1`: every call `run_2058`
takes is filled into a record, run through `transform`, and compared with the three quadwords a vertex the
program wrote.

| Capture | Calls | Vertices | x, y equal | one unit | z equal | z 16 apart | facing differs |
|---|---|---|---|---|---|---|---|
| race (`vu1cap_eb_race.bin`) | 98 | 5,540 | 5,538 | 2 | 2,819 | 2,721 | 0 |
| New York (`vu1cap_eq_newyork.bin`) | 136 | 5,071 | 5,071 | 0 | 2,604 | 2,467 | 0 |
| car select (`vu1cap_de_carselect_race.bin`) | 17 | 691 | 691 | 0 | 357 | 334 | 0 |

The same comparison runs on the console for every 16th call (`[strip3d] ... check` line). The shader itself can
only be checked on the console.

**Switch files** (next to the program): `strip3d.off` (the program kicks its own packet), `strip3d.cpu` (the GS
thread transforms on the CPU: same channel and records, no shader), `strip3d.flip`, `strip3d.nocull`.

**Log**, every 600 guest frames: `[strip3d] f= on= gpu= sent= seen= lost= vertices= | front end: to_renderer=
own= batches= dropped= | renderer: batches= records= strips= vertices=` and the check line.

**What G1 is expected to give.** Proof of the path, not speed: the VU thread does the same work plus a copy; the
GS thread no longer parses, queues and expands these vertices, but draws them in more batches-worth of state.
The gain comes with G2 to G4, when the VU thread stops transforming.

**Kill criteria.** `lost` not 0; `check` facing or `xy more` not 0; geometry missing or inside out that
`strip3d.flip` or `strip3d.cpu` does not put right.

## Run FT and build FU (2026-12-01)

Run FT (Confirmed): `sent=445361 seen=445272 lost=0`, but `to_renderer=0 own=445272`. The race draws with fog on,
so every record took the front end's CPU path and the shader never ran. The picture had layers mixed up: the
packets' vertices are XYZF2 (Z is bits 4 to 27 of z, fog is bits 4 to 11 of w), and FT read them as XYZ2, so
every depth was 16 times too large and there was no fog value. Console check: `facing=16` of 961,375 vertices.

Build FU: the record carries the kind of the tag's vertex register (`xyzf`); `transform` and the shader give
Z = z >> 4 and the fog value for XYZF2, and a record with fog values goes to the renderer with fog on. PC check
on the same three captures (all 251 calls are XYZF2): z equal in 7,063 vertices and 1 apart in 4,239, fog equal
in all, facing equal in all. The z table of slice G1 above was measured in the XYZ2 reading (16 = one unit of Z).

## Run FU and build FV (2026-12-01)

Run FU (Confirmed): the shader ran for the first time and the geometry is right. `to_renderer=371508 own=0
lost=0`, 1,953,166 strips in 243,622 batches (1.5 records a batch); console check z `worst=1`, fog 0 differences,
facing 17 of 772,120 vertices. Winding as built is right (no `strip3d.flip` needed). After some seconds of race
every texture turned to noise and stayed so. Cars seen through scenery remain; that problem is older than this
work (PRIORITIES.md, P2).

Build FV (Reading, no log line of FU proves the cause): a batch of records gave the whole scissor rectangle as
its drawn area. The renderer keeps that area as pixels the GPU holds and GS memory does not, and writes it back
to GS memory later; the game keeps textures in the memory of its small render targets, so rows that were never
drawn were written over them. FV takes the area from the records' own window coordinates
(`gt4::strip3d::bounds`, x and y of every vertex on the GS thread, one pixel wider on each side, inside the
scissor rectangle). It also counts a record batch's commands against the command list limit (a batch counted as
three operations whatever it held). The bounds loop is CPU work that G2 must not keep per vertex; a bounding box
of the record is the later form.

## Runs FV to FY (2026-12-01)

- Run FV (Confirmed): textures stay right for a whole race; `to_renderer=449868 own=0 lost=0`. Slice G1 works on
  the console. The cause given for FU's texture noise (drawn area of a record batch) fits the result; no log line
  proves it apart from the fix working.
- Cars seen through walls and scenery (older than this work, listed under P2 in PRIORITIES.md):
  - Build FW, one depth buffer for a Z buffer named as 24-bit and as 32-bit: no effect. `[zmerge] z24=844684
    z32=242`, and the 32-bit count does not grow in the race. Kept (`zmerge.off` restores the old way).
  - Build FX, measurement: with `ztrace.on`, both sticks pressed trace the depth use of one frame (`[zt]` lines:
    one per batch with PRIM, FRAME, ZBUF, TEST, drawn area, Z range, colour). Three frames, 2,157 to 2,366
    batches each. After the scenery and before the first car batch the game draws a full-screen sprite with
    FBMSK 00ffffff (frame alpha only), TEST = 0 (depth test off), ZMSK = 0, Z = 0.
  - Cause (Confirmed by run FY): the renderer wrote depth whenever ZMSK was 0, so that sprite set the whole depth
    buffer to 0 and every car passed the depth test. The reference pixel code writes depth only with the depth
    test on (`native/hw_gs/pixel/hw_gs_pixel.cpp`); `depth_use` in `writeback_dk.cpp` now does the same. Owner on
    run FY: cars are no longer seen through walls.
- Runs FX and FY were made with the console overclocked: their frame rates are not results.

## Slice G2 (build NX-2026-12-01-FZ)

**What changes.** `run_2058` offers the strip before its vertex loop (`g_strip_take`). When it is taken, the loop
does not run: `vertices_tail` computes the last three vertices of the last strip, which is all the registers the
program leaves behind depend on (VF4 to VF18, the facing flags, and VF17, which the program reads back from its
last output quadword). The output quadwords in VU memory are not written. The marker is kicked where the packet
would have been (`g_strip_kick`), after the kick of VI14. Every 16th call the loop runs all the same and its
output is compared with the record's arithmetic, so the `[strip3d] check` line stays.

**PC check (Confirmed).** `vu1replay` with `VU1NATIVE=1 VU1CHAIN=1 VU1STRIPSKIP=1`: race capture 807 records, New
York capture 3,656 records. Registers identical in every record. VU memory and kicks differ in exactly the calls
whose loop was skipped (144 and 676): the output area and the packet, as intended.

**What is not checked.** Whether a later call reads the output quadwords of an earlier one (the harness replays
one call chain at a time). A value that is not finite in a vertex other than the last three is no longer noticed
(the translated program clamped it; 4 such calls in 1.3 million in run EA).

**Switch file.** `strip3d.loop`: the loop runs in every call (slice G1). Log: `[vu1-native] 2058: ...
loop_skipped=` and `skip_loop=` in the `[strip3d]` line.

**Expected.** Less VU1 time for entry 0x2058 and the entries that lead into it. The GS thread now does the bounds
of every record (x and y of every vertex), which is part of what the VU thread saved; a bounding box per record
is the later form. The larger gains are G3 (strips with clipping) and G4 (lighting loops).

## Run FZ and build GA (2026-12-01)

Run FZ (Confirmed): slice G2 ran as built. `loop_skipped=988834` of 1,054,756 calls, `sent=940499 lost=0`, check
facing 24 of 2,138,337 vertices, geometry right. The track's textures turned to noise as in run FU: shapes in the
textures still visible, colours random, which is right texels with a wrong palette.

Cause (Confirmed on the PC, Reading for the console): not in the 3D path. The by-reference form of the queue
(build FL, `gs/queue.cpp` of the runtime) sends a trusted payload as its address and hash; the GS-side reader
hashes the source when it takes the packet and, when the bytes have changed, copies the source into the arena
place. The sender's entry kept the hash of the old bytes and that place. When the game then sent the old bytes
again (it rewrites its texture buffers while streaming), the hash matched and the place was replayed with the
bytes read in between, on every send from then on. `[ring-byref] changed` per window: FU 0 0 1 0 2 and FZ
0 0 0 1 0 5 (noise), FV 0 0 1 1 1 and FW 0 1 0 2 0 (no noise: it also needs the source to go back to its old
bytes and palettes to lie in it). So the area fix of build FV is not shown to have been what cured FU.

Build GA: after a revoke every trusted entry gives up its arena place and is stored again from the bytes the game
sends. PC test `tools/emu-debug/ring_byref_race_test.cpp`: before, 150 of 150 packets after the rewrite were
wrong; after, 0. The packet that is on the way during the rewrite can still carry the bytes read in between, for
that one send (accepted when FL was built).

Run GA (Confirmed): the owner reports a good picture over a race of 6,000 frames. `[ring-byref] changed` per
window 0 0 0 0 0 0 1 0 0 1: a reference was found changed twice and no texture went wrong. Slice G2:
`loop_skipped=834721` of 890,369 calls, `lost=0`. Entry 0x2058 on the VU thread: 4.5 us a call (run FV, with the
loop: 8.6). What is left of a call is the copy of its input into the record (up to 3 KiB) and the three tail
vertices. The frame rate was not measured against a build without G2.

## Slice G3 (build NX-2026-12-01-GB)

**What changes.** `run_27a8` (`vu1_native_27a8.hpp`) offers the call's input to the same taker as slice G2, with
kind 1. When it is taken, nothing of the program runs on the VU thread: no vertex loop, no CLIP per vertex, no
clipper, no packets. The record carries `clip = 1`. The vertex shader then writes the position in homogeneous form
with w = p.w and the GPU clips (`gs_strip_vsh.glsl`):
- a vertex in front of the viewer gets the window position and depth of slice G1 (same rounding), times w;
- a vertex behind gets the same mapping without the rounding, written linear in p so that nothing is divided by a
  w that is zero or negative;
- the texture coordinate goes out undivided (the GPU's perspective division gives the GS's s / q); colour and fog
  are interpolated without perspective, as the GS does (`noperspective` in `gs_draw_fsh.glsl`; for every other
  draw w is 1 and nothing changes).
A strip is taken only when the renderer will draw it as it is: the tag has PRE, a smooth-shaded triangle strip
with STQ coordinates, XYZF2 vertices, and the GPU path and slice G2 are on. Anything else runs the program as
before (`clip_declined`).

**Registers (Confirmed on the PC).** The program is not run, so the registers it leaves behind are not computed,
except VI2. Why that is enough: `vu1replay` with `VU1LIVEIN=1` runs every captured call once per register with that
register changed at entry and compares kicks and VU memory. Two captures (race, New York), 100 programs: across a
program start (the entries 0x1b08 to 0x1ea8 the game calls) only VF23 to VF26, VF28 to VF31 and VI2 are read from
whatever ran before. The other registers are read only by the pieces a program jumps into within one call. With
`VU1STRIPSKIP=1 VU1VISIBLE=1` those nine registers are identical in all 4,463 records while 1,287 calls of the
clipping program are handed over. Limits: the captures cover the programs of those two scenes; VU memory left by
one call and read by a later one is not covered (slice G2 has run that way on the console).

**Arithmetic (Confirmed on the PC)** for calls without the clipper, where the program's output is its vertices one
for one: 1,606 calls, 61,766 vertices; x and y equal in 61,572, 1/16 pixel apart in 189, more in 5 (worst 2
pixels, at coordinates far outside the view); z at most one float step apart.

**What is not the same as the program.**
- The program clips against its view volume with a guard band; the GPU clips against the 1024 x 1024 surface and
  the depth range, and the scissor cuts the rest. In x and y the picture is the same. In depth the program's near
  plane is not applied: geometry between it and the viewer is drawn with its Z limited to the largest value.
  To watch: the road and walls right at the camera.
- A triangle with a vertex behind the viewer gives no bound, so its batch takes the whole scissor rectangle as its
  drawn area (counted in `dropped`, a name that no longer fits).
- No check on the console: the program is never run for these strips.

**Switch file.** `strip3d.noclip`: strips with clipping stay on the VU thread (slice G2). Log: `[strip3d] ...
clip_taken= clip_declined=`, `[vu1-native] 27a8: ... handed_over=`.

**Expected.** This is the larger step: in a race the clipping program, its clipper and the re-entries were about
40% of VU1 time (run EC).

Run GB (Confirmed): picture right (owner), also at the edges and near the camera. `clip_taken=2948909
clip_declined=0`; all 2,671,772 calls of the clipping program handed over, `lost=0`; the program costs 2.6 us a
call on the VU thread (run GA: 12.7). Race windows (more than 800 VU1 calls a frame), milliseconds a frame, GA
against GB: VU1 21.9 -> 12.6, GIF 22.0 -> 23.8, GPU draw 12.4 -> 14.5, batches 543 -> 646, GIF data 4,279 -> 2,640
KiB. Frame rate 26.6 -> 24.8 (clock and track section not controlled, so not a measured loss). Reading: the VU
thread got about 9 ms back, the GS thread got about 4 ms heavier and is the limit, so nothing shows in the frame
rate yet. What the GS thread now does per record: two copies of the record (3.3 KiB each), the bounds of every
vertex, one set of constants, one draw call per strip (3,670 strips a frame), and a batch holds only 1.7 records
on average. 980,991 records had a vertex behind the viewer and gave their batch the whole scissor rectangle.

Next on this path (Proposal), before G4: make a record cheap on the GS thread. Copy only the bytes a record uses;
a bounding box of the object in place of every vertex; one draw call per record (strips joined); find out why
batches stay so short (which flush reason) and whether records of different textures can share a batch.

## Build GC: a record made cheaper on the GS thread (2026-12-01)

GS thread profile of run GB in a race window: `memcpy` 10.8%, `draw_batch` 9.1%, `FrontEnd::NativeStrip` 8.5%
(run GA: `memcpy` 4.1%, no `NativeStrip`). Two changes, both on the native path:
- `gt4::strip3d::Head` and `Record`: a batch keeps the head of a record and only the bytes of the vertices it has
  (`Batch::stripData`); the fetch from the ring copies the same. Before, the whole record (3.3 KiB) was copied
  twice whatever it held; a record has 38 vertices on average (1.8 KiB).
- `box_bounds`: the drawn area from the box of the record's positions in object space (comparisons only) and its
  eight corners through the matrix, with the range of the texture coordinates from the same pass. Before, every
  vertex was transformed. PC check on 1,606 captured calls: the box range is never narrower than the vertices'
  range; it is wider by 154 to 285 pixels (width plus height) on average, and 18% of the records get no range
  because a corner lies behind the viewer (their batch takes the scissor rectangle).

Open after GC (Proposal): batches. A batch holds records or primitives, never both, so a run of draws that
alternates between a native strip and another program's primitives in the same GS state is cut at every change
(543 -> 646 batches a frame from GA to GB, at about 23 us of renderer work a batch). A batch that keeps both in
draw order, as segments, would undo that.

Run GC (Confirmed): picture right, `lost=0`. No gain to speak of: in a race window of the GS thread `memcpy`
10.8% -> 9.3% and `NativeStrip` 8.5% -> 7.4% (hot lines: the box pass, which is the first read of the record, and
the append to the batch), `draw_batch` 9.1% -> 10.1%. Reading: what costs is reading a record that the VU thread
wrote on another core (about 1 MiB a frame, the same bytes the GIF packets carried before), not how often the GS
thread copies it afterwards. The race section was heavier than GB's (722 batches and 5,724 VU1 calls a frame
against 646 and 5,221), so the milliseconds of the two runs do not compare; runs driven by hand are no measure for
changes of this size. Kept, since it is correct and not slower.

## Race bench scene and build GD (2026-12-01)

The owner recorded a race as a bench scene (pad replay on the same frames, `native/bench_run.hpp`). Baseline,
build GC, stock clock: 20.65 frames a second over the last 1,200 VBlanks, GS thread 96% busy (GIF 27.4, GPU draw
17.1, flush 2.6 ms a frame; 803 batches and 6,404 VU1 calls a frame), VU1 14.3 ms, game code 22.0 ms.

Build GD: a batch may hold strip records and primitives together. `FrontEnd::NativeStrip` no longer ends a batch
of primitives, and a primitive no longer ends a batch of records; the flush rules decide alone (the same rules,
which read the registers and the snapshot). The batch keeps the draw order as runs in `Batch::segments`, and the
renderer draws the runs in that order inside one `draw_batch`, changing only the vertex shader, the rasteriser
state and the vertex buffers between them (`bind_prims`, `bind_strips`). The four corner vertices that carry the
records' bounds are appended after the primitives' vertices (`Batch::stripCorner`); no primitive refers to them.
In such a batch the texture-coordinate rounding of the front end (sprites and constant-Z triangles) is not
applied. Switch file `strip3d.nomix`; log `[strip3d] mix= batches with records and primitives=`.

Run GD (Confirmed, race bench, stock clock): 20.96 frames a second against 20.65, inside the noise; batches 803
-> 800 a frame; 5,502 batches in 3,000 frames held records and primitives. The reason given above for short
batches was wrong. The `[zt]` trace of run FX shows the real one: between consecutive batches of a race frame the
texture changes (529 times alone, 281 times together with PRIM, FRAME and ALPHA), and the frame uses 437 different
textures. About 800 state changes a frame is what the scene asks for. What can still fall is the cost of one:
about 21 us of `draw_batch` on the GS thread per batch (17 ms a frame), and the front end's share of the 26 ms of
GIF work. GD is kept (correct, not slower); `strip3d.nomix` turns it off.

State of the frame on the race bench, build GD, milliseconds a frame: game code 21.9 (main thread 80% busy), VU1
14.3 (was about 22 before G2 and G3), GIF 26.2, GPU draw 17.5, flush 2.6 (GS thread 96% busy, the limit).

## Where the GS thread's time goes (race bench, build GD, measured 2026-12-01)

Tool: `tools/emu-debug/prof/regions.py <elf> <prof log> gs <from frame> [function] [step]` (the profiler's 64-byte
buckets through addr2line, summed by outermost function, and by source line inside one function). Bench window,
47,819 samples of the GS thread, which is busy 96% of a 47.7 ms frame. Shares of the thread (Confirmed):

| Share | About ms a frame | What |
|---|---|---|
| 17.0% | 8 | system calls: GPU driver requests (SendSyncRequest, 7 to 8%: the command lists sent early, 27 a frame), waits (WaitSynchronization, 3 to 5%), locks (4%) |
| 14.2% | 7 | `draw_batch` itself and its helpers; inside it `tex_source_hash` 2.5% (391 hashes a frame), no other part above 1.5% |
| 13.0% | 6 | front end and GIF parser for what is still emulated (FlushBatch, Kick, registers, register lists) |
| 11.3% | 5 | GS memory: texture uploads into it (2.05 MiB a frame), palette decode and copy, memory access hooks (2,283 a frame), comparisons |
| 8.5% | 4 | memcpy (texture uploads, vertex data to GPU memory, strip records) |
| 6.8% | 3 | strip records in the front end (first read of a record written on the VU thread's core) |
| 2.7% | 1 | malloc and free |

The renderer's own timers for the same window: draw 21.0 ms a frame (800 batches), of which GPU waits 2.5,
memory access hooks 2.2, texture hashes 1.4, upload copies 1.9, decodes 0.3.

Reading. No single item is large. `draw_batch` has no hot spot: the per-batch cost is spread over the whole
function. The largest group that one change of design removes is the emulated texture memory: the game streams
about 2 MiB of texture data a frame into GS memory, and uploads, hooks, hashes, palette work and their copies come
to roughly 9 to 10 ms a frame. Textures of the race taken straight from guest memory (as slice N2 does for the
menus' 8-bit and 4-bit images) would remove most of that; the 32-bit strips that N2 left out are the case to
solve. Smaller items, each 1 to 3 ms: strip records at 24 bytes a vertex in place of 48 (packed on the VU thread,
which has idle time now); fewer or cheaper early submissions; fewer allocations per batch.

## Native race textures: study and design (2026-12-01, nothing built)

Owner on 2026-12-01: "Yes, native textures".

### What the race does with textures (Confirmed, race bench, `[upload-shapes]` of run GD)

- Per frame the game sends four large images, each exactly once, always to the same place: 64x1536 at block
  030c0, 64x1472 at 03500, 64x1312 at 02fc0, 64x1248 at 037e0, plus smaller ones (64x416 at 03b60, 64x320 at
  02fc0, 64x224 at 036e0, 64x128 at 03000). Together about 1.6 MiB a frame, all 32-bit, 64 pixels wide, from x, y
  = 0, whole pages.
- These are not pictures. A 32-bit upload 64 wide is a plain copy into GS memory, page by page; the textures
  drawn from that memory are 8-bit and 4-bit ones with their palettes, at addresses inside it.
- The four areas overlap (02fc0 + 1,312 blocks reaches 034e0; 030c0 starts inside it), so within one frame the
  game draws with one set, uploads the next over part of it, draws with that, and so on, and does the same next
  frame with the same bytes (`[ring-byref] equal` about 30,000 per 600 frames).
- The renderer already decodes almost nothing (0.3 ms a frame): it finds each texture in its GPU cache. What it
  pays every frame is proving that: the bytes are copied into GS memory (`hostToLocal` and the copy into the GS
  queue, about 2 MiB), 2,283 memory access hooks, and 391 hashes of texture bytes.

### Design (Proposal)

The bytes need not move at all when they are known to be the same as last time.

1. **Content number.** The runtime's queue already has a 128-bit hash of every large payload it sends by replay
   or by reference (`gs/queue.cpp`), computed off the GS thread. That number travels with the image data to the
   GS thread (today only the bytes do).
2. **Announced areas.** An upload that is 32-bit, 64 wide, whole pages and arrives with a content number is not
   written into GS memory. The GS thread notes: these blocks hold content N, bytes at this place. Any later
   ordinary write over a block ends the note for it (the exact-block comparison of the menu images, slice N2).
3. **Textures by number.** A draw whose texture and palette lie wholly inside announced areas looks up its GPU
   texture by (content number, offset in the area, format and size, palette's content number and offset). No
   bytes are read: no hash, no copy.
4. **Blocks on demand.** Whatever does need the bytes (a texture not yet in the cache, a palette load, a copy
   inside GS memory, a read-back, a render target seeded from there) first writes the blocks it touches from the
   noted bytes, 64 words a block through the page layout. GS memory is then exactly what it would have been.

### Slices

| Slice | Change | What it removes | Risk |
|---|---|---|---|
| T1 | Content number through the queue to the GS thread; texture cache key from it for textures inside one upload. The upload itself still happens | 391 hashes a frame (about 1.4 ms) | key wrong: a texture shows another's picture |
| T2 | Announced areas and blocks on demand; the upload no longer writes GS memory | upload copies and hooks (about 6 ms more) | a reader of GS memory that does not ask first sees old bytes: every reader must be found (draw, palette load, transfers, target seeds, write-backs, display) |
| T3 | The bytes stay in guest memory or the queue's arena and are not copied to the GS thread | the copy into the GS queue | bytes changed before they are read |

T2 is the large one and the one with the gain; T1 is its base and can be checked on its own.

### Open points

- Where the noted bytes live until they are needed: the queue's arena gives places up, guest memory can be
  rewritten. A store owned by the GS thread (one copy per content, kept across frames) is the safe form.
- The palettes of an 8-bit texture are read at every TEX0 write today; with numbers, a palette already loaded
  with the same number need not be read again.
- The 1,120 draws of one 8x32 sprite a frame (frame 01a40, texture 03544) are a separate matter, not touched here.

## Native race textures, slice T1 (build NX-2026-12-01-GE)

**What changes.**
- Queue (`gs/queue.cpp` of the runtime): every packet sent as a store, a replay or a reference carries a content
  number, 64 bits made of both halves of its 128-bit hash. The consumer (the VU thread) exposes the number of the
  payload it is handling (`gt4_ring_payload_id`; 0 for a plain packet or a reference found changed).
- VU thread to GS thread (`switch/source/coregs_nx.cpp`): a GIF piece with a number is forwarded with the number
  (`kGifIdFlag`); the GS thread makes number, bytes and length known while the piece is parsed.
- Renderer (`WritebackDk::note_content`): when an upload has just been written whole from exactly those bytes and
  is a plain copy into whole blocks (32-bit, one page wide, from 0, 0, whole pages), each block it filled is
  noted with the number, the block's write stamp, and the upload's first block. A note holds only while the
  block's write stamp is unchanged, so any later write ends it without further code.
- `draw_batch`: a texture whose blocks (the range `tex_source_hash` reads) all carry one number from one upload
  takes its source key from (number, offset, block count) and is not hashed.
The upload itself still happens: GS memory is as before. Switch file `texids.off`; log `[tex-ids]`.

**PC check (Confirmed).** `ring_dedupe_test` (300 rounds, by reference on): 28,479 packets carried a number, 1,036
different numbers, none came with other bytes. The first form, one half of the hash, failed it (1,317 numbers
with other bytes): each half of the queue's hash covers every other 16 bytes.

**Expected.** About 1.4 ms a frame of hashing gone in the race. It is the base of slice T2, which carries the gain.

Run GE (Confirmed, race bench, two replays): 21.10 and 21.23 frames a second (GD 20.94 and 20.96). Texture hashes
391 -> 149 a frame, their time 1.41 -> 0.59 ms, `draw_batch` time 21.0 -> 20.4 ms a frame. Two textures in three
are now found by number; the rest lie in uploads of another shape or across two uploads. About 11.5 uploads a
frame are noted. The gain is the size of the hashing it removed; slice T2 is the one that removes the copies.

## Native race textures, slice T2 (build NX-2026-12-01-GF)

**What changes.** An upload with a content number that is a plain copy into whole blocks (32-bit, one page wide,
from 0, 0, whole pages) is announced as before (the access hook runs for the write: targets under it are handled,
blocks are stamped) and then not written. `WritebackDk::lazy_upload` keeps its bytes, once per content number, in
a store of the GS thread (96 MiB, least recently used given up) and marks each of its blocks as waiting.
`wait_write` writes one waiting block (its 8x8 pixels, through the same `hostToLocal` the upload would have used)
when something needs it:

| Who touches GS memory | Where the waiting blocks are written first |
|---|---|
| transfers (uploads, copies inside GS memory, read-backs) and palette loads | `before_memory_access`, before any of its early returns; a write that covers a block whole only ends the wait |
| a texture that is hashed or decoded | `settle_texture` in `draw_batch` |
| a render target seeded from memory | `settle_rect` in the seed code |
| pages of an upload copied to a target | `settle_rect` in `apply_newer_pages` |
| a write-back of a target | `settle_rect` and the saved newer blocks in `flush_surfaces` |

A texture found by its content number (slice T1) reads nothing. Switch file `texlazy.off`; log `[tex-lazy]`.

**Also in GF, a hole of slice T1.** The access hook returns early for an access it has already handled since the
last draw. A second write to the same blocks with no draw between was therefore not stamped, and a content note
could outlive the bytes. A write now clears the notes of its range before that return, and wherever blocks are
stamped.

**What is not proven.** That the table above lists every reader. A reader that was missed sees the bytes the
block held before the upload. No PC test covers this slice (the code is Switch-only).

**Result of run GF (race bench, stock clock).** 21.19 fps (GE 21.10 and 21.23), scene_diff 0.6%, the owner saw
nothing wrong in the race, the menus and the car select. Correct, no gain. All 34,471 uploads of the window were
kept out of GS memory (13,429,920 blocks), 8,715,930 blocks ended their wait by a whole write and 4,712,777 were
written on demand: about 1,571 blocks a frame. Per frame, `upload copy` fell from 1.92 to 0.66 ms and from 2.05 to
0.50 MiB, but `hooks` rose from 2.10 to 2.90 ms, `tex hash` from 0.59 to 1.20 ms (149 textures hashed a frame, as
in GE) and `flush` from 2.5 to 3.3 ms. The saved copy was paid back by blocks written one at a time through
`hostToLocal`, and by the block lists built for every target rectangle.

## Native race textures, slice T2 continued (build NX-2026-12-01-GG)

No new conversion to native code; GG makes slice T2 pay and measures what still reads GS memory.

- `wait_write` copies a block as 64 words in the block's own order. The order is read once, on the console, by
  writing the pixels 0 to 63 into block 0 with `hostToLocal` and reading the words back (block 0 is saved and
  restored). If that reading is not a permutation the old path is used and a line is logged.
- `settle_rect` returns at once for a rectangle that ends below the lowest block that has ever waited (the frame
  buffers lie below the texture memory).
- `[tex-lazy] blocks written for:` counts the waiting blocks written by cause: a read through the access hook
  (transfers and palette loads), a write of part of a block, a texture hashed, a texture decoded, a target
  rectangle, other. The same line counts why a texture was hashed and not found by its content number: its first
  block has no number, or a later block has none or another.

**Not proven.** Which reader forces the 1,571 blocks a frame. My guess is the palette load at each TEX0 write
(`ClutUnit::ProcessWrite` reads 4 blocks, and every upload over the palette marks it stale); the cause line of
run GG decides it. If it is so, the next change lets a palette load be skipped when the content number and offset
of its blocks equal those of the last load with the same key.

**Result of run GG (race bench, stock clock).** 20.89 fps (GF 21.19, GE 21.10 and 21.23), scene_diff 0.6%, picture
unchanged. No gain; the fast block write is safe but does not show in the frame time. The cause line over the
window: of 4,712,777 blocks written on demand, 2,854,842 (61%) were written for a texture that was hashed,
1,009,594 (21%) for a write of part of a block, 504,217 (11%) for a read through the access hook, 325,682 (7%) for
a target rectangle and 18,442 for a decode. The guess above was wrong: palette loads are inside the 11% and are
not the main reader. The main reader is the 149 textures a frame that are still hashed, and of those 114,578 had
no content number on their first block and 49,140 had a later block without one or with another (uploads that are
not plain whole-block copies, so they carry no number into the blocks).

**Decision (2026-12-01).** GC, GD, GE, GF and GG moved the race bench from 20.65 to about 21 fps, inside or near
the noise of 0.35 fps. Each attacked 1 to 2 ms of the GS thread's 47.5 ms a frame. Slice T2 stays as built (it is
correct); no further builds on it. The cost is the GS packet path itself, so the next work is slice G5.

## Slice G5, step 0: what a shape draw carries (build NX-2026-12-01-GH, measurement only)

**Why first.** Slices G1 to G3 already replaced the strip packets by records, so moving the seam up to the shape
draw does not by itself remove much of the GS thread's work. An estimate from the GD profile, not measured: strip
records and their copies are about 5 to 6 ms of the thread's 47.5 ms a frame. The larger parts are the emulated
texture memory (9 to 10 ms) and the 800 batches (21 ms in `draw_batch`). The shape draw is still the right seam,
because a shape drawn natively knows its texture set and its state without GS registers, and both of those larger
parts can then be removed for 3D shapes. The census decides how.

**The hook.** `gt4_pgl_shape_hook` (`switch/source/pgl_shape_nx.cpp`) at the entry of guest `0x0049D308`, put
into `unit_00E7.cpp` by `tools/switch_pgl_native_patch.py`. It reads the command block (pieces: address of VIF
data, quadwords, event) and the state at scratchpad `0x70002000`, and always lets the game's code run. Per piece it
keeps address, size and a hash of the VIF data, and walks the VIF codes of a piece that is new or has changed.
Log `[shape]`, every 600 guest frames; switch file `shapecensus.off`.

**Questions the run answers.**
- Shape draws and pieces a frame, and VIF data a frame (with each piece counted once).
- How many pieces have the same bytes as at their last use. If nearly all, a piece can be turned into a GPU
  vertex buffer once and drawn from it.
- How much model data is live (the table's size).
- Which unpack formats and other VIF commands the pieces use, and which VU1 program state the draws select.

**Result of run GH (race bench).** 21.26 fps, scene_diff 0.7% (the hook was on; not a speed result). Confirmed,
`[shape]` lines of the window:

| A frame, late in the window | Value |
|---|---|
| shape draws | 276 |
| pieces | 1,860 (342 of them drawn a second time in the same frame) |
| VIF data referenced | 1.13 MiB (0.94 MiB with each piece counted once) |
| pieces with the same bytes as at their last use | all: changed 0.00, new 1.6 |
| pieces with an event number (the state's callback runs) | 1,827 |

Live model data over the whole run: 3,802 pieces, 2.5 MiB. The walker followed the VIF codes of every piece
(`unparsed=0`). Unpack commands seen, with the number of items: `0x69` V3-16 131,824; `0x65` V2-16 113,200; `0x6e`
V4-8 109,798; `0x6a` V3-8 49,505; `0x68` V3-32 37,776; `0x72` S-8 with mask 26,936; `0x64` V2-32 14,672. Other
commands: STMOD, STMASK (one a piece), STROW, NOP. The state's value at +0x14 is the VU1 entry in units of eight
bytes: `0x371` = `0x1b88`, `0x38f` = `0x1c78` (the two strip programs of slices G1 and G3, 339,175 of 403,424
draws), and `0x367`, `0x385`, `0x37b`, `0x399` = `0x1b38`, `0x1c28`, `0x1bd8`, `0x1cc8`.

Reading. A piece's data never changes, so it can be decoded once into a GPU vertex buffer and drawn from there.
An event on nearly every piece is the likely reason for the 800 batches a frame (a state change, probably the
texture, per piece); not yet read from the code.

The GS thread in the same window (`regions.py`, 60,810 samples): `FrontEnd::NativeStrip` 7.1%, memcpy 8.7%,
`draw_batch` 9.7% plus 5.6% in its helpers, system calls about 17%. About 36,000 vertices a frame pass as records
of 48 bytes a vertex, copied from the ring into the batch and from the batch into GPU memory.

## Slice G5: design (Proposal, 2026-12-01)

The time budget comes first, since builds GC to GG each attacked 1 to 2 ms. GS thread: 47.5 ms a frame.

| Step | Change | Removes from the GS thread | Estimate |
|---|---|---|---|
| G5a | A piece's vertices are kept in GPU memory, keyed by the address and size of its VIF data. A record names the piece and carries only matrices and state; vertex data travels once | reading 1.7 MiB of records a frame and both of its copies | 4 to 5 ms |
| G5b | A piece batch is drawn by a short path: the state of the batch is looked up by its register set, not rebuilt | most of `draw_batch` for strip batches (21 ms a frame for 800 batches today) | up to 12 ms, to be measured before it is built |
| G5c | The textures of a piece come from the model's texture set in guest memory (as slice N2 does for the menus); the game's uploads for them are not sent | the emulated texture memory: uploads, hooks, palette work | 9 to 10 ms |

All three together would leave about 20 ms, which is below the EE thread's 22.6 ms a frame: the EE thread would
then be the limit, at about 44 fps. None of the three reaches that alone. The estimates are from the profile
shares above and are not measurements.

G5a is the base of the other two: only a batch that knows its piece can find its state and textures without the
GS registers and GS memory.

## Slice G5a: kept pieces (build NX-2026-12-01-GI)

**What changes.** `gt4_strip3d_put` (VU thread, `switch/source/strip3d_nx.cpp`) hashes a record's vertex data
(counts, positions, texture coordinates, colours; 128 bits) and looks it up in a table. Data seen for the second
time is kept: copied once into three arrays in GPU memory that the renderer made (`piece_mem`, 512,000 vertices,
24 MiB), with the box of its positions and the range of its texture coordinates. From then on a record with the
same data carries `piece` (the first vertex in the arrays) and no vertices. On the GS thread `fetch` copies only
the head, `FrontEnd::NativeStrip` takes the bounds from the piece's box (`piece_bounds`), and `draw_batch` binds
the kept arrays for such a record. Data seen once and never again (vertex colours that change every frame) is
never kept and travels as before.

The key is the vertex data itself, not the address of the model's VIF data, so the DMA and VIF code are untouched.
The price is the hash on the VU thread, which has idle time; the GS thread is the limit.

**Budget.** Run GH: `NativeStrip` 7.1% and memcpy 8.7% of the GS thread. Estimate 4 to 5 ms of 47.5 ms a frame if
most records name a kept piece.

**Limits.**
- When the arrays are full, nothing more is kept (`no room`); there is no way yet to give kept pieces up.
- The front end's CPU path and the depth trace read vertices: the first fetches them on demand
  (`gt4_gs_strip_data_hook`), the trace skips records of kept pieces.
- No PC test covers the lookup or the renderer's binding. The picture and `pieces.off` are the test.

Log `[pieces]`, every 600 guest frames; switch file `pieces.off`.

**Result of run GI (race bench, stock clock).** 22.35 fps (GH 21.26, GG 20.89), scene_diff 1.4%. The first gain
above the noise since build GC. Late in the window 54% of the records named a kept piece, 34% found no room and
12% carried data seen once. The arrays were full at frame 1800 with 11,970 pieces: the menus and the car select
keep pieces too. GS thread (`regions.py`, 57,244 samples): `NativeStrip` 7.1 -> 5.5%, memcpy 8.7 -> 5.7%.

**Found in the same profile (Confirmed).** System calls are 18% of the GS thread, and the log counts 86,043 early
list submissions, about 40 a race frame; run DX had 6 a frame. Since build FV a batch of records adds one
operation per record and a quarter per strip to `list_ops`, and the early submission fires every `kEagerOps` = 96
operations: the 3D path made the lists seven times as short. Each submission is a call into the GPU service.
`draw_batch` and its helpers are 16% of the thread (about 7 ms), not the 21 ms its timer shows: the timer
includes those calls. The estimate for step G5b above is therefore too high; about 5 ms is the most it can give.

## Slice G5a continued (build NX-2026-12-01-GJ)

Two changes in one build; `pieces.off` separates them if the result is unclear.

- **Two halves.** The arrays hold 1,048,576 vertices (48 MiB) and are used as two halves. When the half in use
  is full the table is emptied and keeping goes on in the other half; a piece is kept again at its second
  sighting. Records already sent name the old half, which is written again only when the new half is full too.
- **Early submissions.** The records' operations are added to `eager_mark` as well as to `list_ops`: they count
  for the command memory's limit and not for the early submissions, which return to about one per 32 batches.

Budget: the missing 34% of hits about 1.5 ms; 30 fewer submissions a frame about 4 ms (estimates).
To watch: `wait` in `[hw-dk] time`. Run DY showed that fewer, larger lists can make the GPU waits longer.

**Result of run GJ (race bench, stock clock).** 23.45 fps (GI 22.35, GH 21.26), scene_diff 1.3%. Late in the
window 87% of the records named a kept piece (GI 54%); the half in use changed 3 times in the run (a half fills
in about 600 race frames as the car moves along the track) and each change cost one record. Early submissions
fell from about 40 to about 27 a race frame, not to 6 to 8: 800 batches at three operations each give 25 by
themselves, so that expectation was wrong. GPU waits rose from 2.4 to 3.2 ms a frame. GS thread (`regions.py`,
53,959 samples): `NativeStrip` 4.6%, memcpy 4.1%, `draw_batch` and helpers 16.8%, system calls about 17%
(the bucket of the fence waits alone 10%).

Slice G5a over runs GH to GJ: 21.26 -> 23.45 fps, 47.0 -> 42.7 ms a frame.

## Slice G5c, step 1: texture-set images by number (build NX-2026-12-02-GK)

**Why.** Run GG: 61% of the blocks written on demand were for textures that were hashed, and 70% of those had no
content number on their first block. `[pgl-native]` of the race: about 147 texture-set images a frame are left as
plain uploads, while the queue gives a content number to about 29 uploads a frame (large payloads only). So most
of the models' texture strips reached the renderer without a number.

**What changes.** `gt4_pgl_texset_uploaded` (`switch/source/pgl_native_nx.cpp`) already rewrites the list block of
an 8-bit or 4-bit image (slice N2). For every other image whose block is as expected it now keeps the four
upload registers, turns the IMAGE tag into a marker and the REF tag into a CNT tag without data, and stores a
command: where the bytes are in guest memory, how many, and `blob_id`, a number made from all of them on the EE
thread. On the GS thread the marker comes right after TRXDIR; `FrontEnd::WriteRegister` hands the bytes to the
armed transfer (`AcceptImageQwords`) straight from guest memory, with the number as the upload's content number.
Everything behind that is slices T1 and T2 unchanged. The bytes no longer pass through the GS queue.

**The lag.** The GS thread reads guest memory later than the number was made. A number the GS thread has not met
is checked against the bytes once; on a mismatch the bytes go as a plain upload without a number (`bytes
changed`). A number already met is trusted.

**Budget.** Texture hashes 1.2 ms, the blocks written for them, part of the hooks: about 3 ms a frame (estimate).
Switch file `setids.off`; log `[set-ids]`.

## Found on the way: read-backs stall the GS thread (Confirmed, run GJ; nothing changed)

`[hw-dk] +60f` in the race: 184 to 253 write-backs of a render target to GS memory per 60 frames (3 to 4 a frame),
96 to 120 waits for the GPU, and `wait` 264 to 305 ms per 60 frames: 4.4 to 5 ms of every frame, the largest single
item left on the GS thread. The cause histogram: 1,190 write-backs of the target at block 03d80 and 727 of the one
at 03e80 (both 128x128, 32-bit), all forced by small uploads into their memory (palettes of 8x2 pixels, 4-bit
images of 8x8). The game reuses that memory for a target and for textures within one frame; the renderer reads
the whole target back from the GPU to keep the pixels the upload does not cover, which nothing reads afterwards.

The page write-through of build DG avoids such a write-back, and has been off by default since build DM because
it broke the race HUD. A form limited to small off-screen targets would cover 2,450 of about 2,600 of these
write-backs. That is renderer work, not a conversion to native code: the owner decides.

**Result of run GK (race bench, stock clock, two replays).** 24.05 and 23.52 fps (GJ 23.45): a mean gain of 0.3,
inside the noise. scene_diff 2.1% and 2.0% (GJ 1.3%); not explained. The mechanism works: `set_left=0`, about 147
images a frame handed to their transfer, the bytes had changed 22 times in the whole run. But `uploads noted`
rose only from 34,471 to 36,181 over the window, and textures hashed fell only from 136 to 98 a frame. Slices T1
and T2 note an upload only when it fills whole blocks (32-bit, 64 wide, whole pages); most texture-set images
are small ones that fill part of a block (palettes of 8x2, 4-bit images of 8x8, 32x16), and a number on those is
not used. The hash costs the EE thread about 1.7 ms a frame (`ee_ms` 24.0 -> 25.8).

Reading. The estimate of 3 ms was wrong: it assumed the unnumbered uploads were whole-block strips. A texture
whose memory was filled by small uploads needs another identity than a note per block; nothing is designed for
that. As built, step 1 costs the EE thread more than it gives the GS thread.

## Native race textures, the next form (Proposal, 2026-12-02; owner: "No, native only")

The owner declined the renderer fix for the read-back stall. What follows is the native route to the same
memory: the race's textures taken from the models' texture sets in guest memory, as slice N2 does for the menus,
so that the sets' uploads are not sent and GS memory is not involved.

**How the game binds a texture to a piece (Confirmed from the code).** `ModelSet2::begin` installs the callback
`0x0049CEA0` (`0x0049CC38` stores it at state +0x21C). `0x0049D328` calls it with a piece's event number: bits 0
to 8 are a texture index, bits 9 to 15 a material index. The texture index selects a 40-byte entry of the table
at `D_0084AF58`; `0x0049CC48` copies the entry into the state's register shadow: TEX0 at +0x00, TEX1 at +0x08,
MIPTBP1 and MIPTBP2 at +0x10 and +0x18, CLAMP at +0x20. So a piece's texture is (table, index), and the entry
already holds the GS addresses the set was bound to. The material index selects an 80-byte entry for `0x0049E228`.

**The form.** A texture set's images are raw copies of GS memory (32-bit strips, palettes, small 4-bit images),
each with a destination. With every image known by number and place (slice G5c step 1), a texture of a piece is
a place inside those images: its texels and its palette can be read from guest memory, its GPU texture built
once and kept by (image number, offset, format, size, palette's image number and offset). Then the images need
not be written to GS memory at all: no upload, no access hook, no block written on demand, no hash, no palette
load, and no small write into a render target's memory, which is what forces the read-backs.

**What must be true first (build GL measures it).** That the textures still hashed lie wholly in memory written
by numbered uploads. Run GK: 98 a frame are hashed; 55 of them have no whole-block note on their first block.

## Build NX-2026-12-02-GL (measurement only)

`State::any_id` and `any_gen` note, per block, the last numbered upload that wrote any part of it. A texture that
reaches the hash is counted in `[tex-why]`: all blocks from one numbered upload, from several, a block never
numbered, a block written since; and 8-bit, 4-bit or another format. No behaviour changes.

**Result of run GL (race bench).** 23.48 fps, scene_diff 1.8% (not a speed result). `[tex-why]`, frames 2400 to
3000: of 58,930 hashed textures (98 a frame) the blocks of 43,521 (74%) were written by several numbered uploads,
15,000 (25%) had a block written since by something without a number, 411 (0.7%) a block never numbered, and
none lay in one numbered upload. 95% are 4-bit, 5% 8-bit.

Reading. Nearly all of that memory does come from texture-set images (99%), so the textures can in principle be
taken from guest memory. But the hashed ones are small 4-bit images that share GS blocks with their neighbours
(an 8x8 4-bit image is a quarter of a block's columns and half its rows), so an identity per block does not
name a texture: every neighbour's upload changes the block. An identity has to be kept per image, found by the
texture's own address (a piece's TEX0 points at an image's destination, its CBP at a palette image's), and
ended only by a later write that touches the image's own words, not its block. A quarter of the cases have such
a later writer without a number; who that is has not been measured.

Until the textures and palettes of every piece are named this way, the sets' uploads must still be written to GS
memory, and the access hooks and the read-backs they force remain. That is the larger part of the gain (run GJ:
4.4 to 5 ms a frame of GPU waits), and it comes only at the end of this route.

## Native race textures by image, step 1 (build NX-2026-12-02-GM)

Owner on 2026-12-02: "Native textures" (of the two native routes offered).

**What changes** (`native/hw_gs/backend_dk/writeback_dk.cpp`, GS thread).
- `image_note`: a numbered upload that starts at its buffer's origin becomes an image: number, destination,
  format, size, and for each GS block it touches a mask of the 64 words of the block that it wrote
  (`rect_word_masks`: the pixel addresses of the rectangle, or whole blocks for a rectangle above 16,384 pixels).
- `images_written_by_access` at the top of the access hook, before its early returns: an upload names its words
  (`gt4_gs_write_info`) and ends every image that holds one of them; a write without a rectangle ends every
  image in its blocks. `invalidate_textures_overlapping` does the same for writes that do not come through the
  hook (write-backs of a target, textures drawn over).
- `draw_batch`, where a texture would be hashed: if its TBP0 is the destination of a live image of the same
  format (and the same buffer width, unless both are at most 64 pixels wide), its cache key is made from the
  image's number and the texture's format and size. Its bytes are not read.

**Not exact.** A texture larger than its image (216x24 used as 256x32) holds texels outside the image; they are
whatever was there at the first build and are not part of the key. The game does not sample them.

**Budget.** By itself about 1 ms a frame (the hashes). The steps after it, in order: the palette by its image
(no palette load from GS memory), then textures and palettes built from the images' bytes in guest memory, then
the uploads left out, which is where the hooks and the read-backs go.

Log `[tex-image]`; switch file `teximages.off`. No PC test covers it.

**Result of run GM (race bench, stock clock).** 19.66 fps (GL 23.48): a loss of 3.8 fps. Off by default from build
GN (`teximages.on` turns it on). Two failures:

- Cost. `memory::pixelSlot` is 9.1% of the GS thread and the registry's other code about as much: about 8 ms a
  frame, for masks computed pixel by pixel for every upload, twice.
- Use. Only 12 textures a frame were known by an image. `no image at the address` 61 a frame, `other format or
  width` 25 a frame. The model "a texture's TBP0 is the destination of an image of its own format" holds for few
  of the hashed textures.

Lesson. Three builds on this route (GK, GL, GM) each rested on a guess about how the textures lie in the sets'
images, and each guess was partly wrong. No further build on it before the layout has been read from data.

## Build NX-2026-12-02-GN (measurement only)

Two frames of the race, the scan-outs 2000 and 2001, are written to the log: `[tt] up` for every upload
(destination, buffer width, format, rectangle, content number or 0) and `[tt] tex` for every texture use (TBP0,
TBW, format, size, CBP, palette format and offset, and how it was found: kept, guest, number, image, hash). With
that the layout is read offline, and the next identity can be written and checked on the PC against the same
lines before it goes to the console.

**Result of run GN (race bench).** 23.72 fps, scene_diff 2.2%: the speed is back at GL's level with the registry
off. The trace (`tools/emu-debug/tt_report.py`), per frame: 143 uploads and 656 texture uses; 408 found as kept
(not written since), 181 by number, 58 hashed, 9 guest images.

What the trace shows (Confirmed):
- The sets' images are 32-bit rectangles that copy whole GS blocks: 8x8, 16x8, 16x16, 32x16, 32x32, 64x32, 64x64
  and the 64-wide strips up to 64x1536. Per frame 23 palettes of 8x2 and about 12 rectangles in 4-bit format fill
  part of a block.
- A hashed texture's TBP0 is the first block of such an image in about half the cases and lies inside a larger
  one in the rest.
- `tex_footprint_blocks` counts whole pages (32 blocks or more) for any texture, so the footprint of a small
  texture always reaches into its neighbours' uploads. That, not shared blocks, is why run GL saw "several
  numbered uploads" for 74%.

**A tighter rule, simulated on the PC against the same trace** (`tools/emu-debug/tt_rule.py`; nothing built). An
upload notes each block it fills whole; a texture is known when the blocks its own size reaches carry one note,
or when TBP0 is the first block of an upload whose blocks all still carry it. Result: 39 of the 58 hashed
textures a frame become known, 19 do not (TBP0 in a block filled in part: 11; the texture's declared size reaches
past its upload: 8).

Reading. That rule would save about two thirds of 1 ms a frame. The gain of this route was never the hashes: it
is leaving the uploads out, which needs every texture and palette of a frame known without GS memory, the 408
"kept" ones included, and a third of the hard cases is still open. Three console runs (GK, GL, GM) went into
guesses here; the route is not close to its gain.

## Native shape draw (owner, 2026-12-02: "add native shapes please")

The texture route is left as it stands (GK and GM stay in the code, GM off by default). The work is now the
shape draw itself: a 3D shape drawn from the game's call, with its vertices, state and textures taken from the
model's own data, and no VIF unpack, no VU1 program and no GS packet for it.

**What is known (Confirmed from the code and runs GH, GN).**
- The call: `0x0049D308` -> `0x0049D328(command, state)`. Pieces: address and quadwords of VIF data, an event
  number. The event's low nine bits select a 40-byte texture entry (TEX0, TEX1, MIPTBP1, MIPTBP2, CLAMP), the
  next seven a material entry of 80 bytes.
- The strip programs take their vertices as they lie in VU memory after the unpack: entries `0x1b88` and `0x1c78`
  are four instructions (VI2 = TOP, VF2 = mem[TOP], VI2 + 1, VI14 = 0) in front of the loops. No program
  converts the vertices. So the vertex arrays of a piece are the result of its VIF unpack commands alone
  (V3-16, V2-16, V4-8 and others, with STCYCL, STMOD, STMASK and STROW), and the record of slice G1 holds
  exactly those values. Reading, not checked: the 16-bit positions become floats through the row offset.
- A piece's data never changes; 3,802 pieces and 2.5 MiB in a race.

**Steps (Proposal).**

| Step | Change | Check |
|---|---|---|
| S1 | A native decoder: the VIF data of a piece into the vertex arrays the strip programs read | on the PC, from `shapecap.bin`, against the VU1 call captures and the runtime's own VIF unpack |
| S2 | The shape hook makes the records itself for pieces of the strip programs (matrices and limits from the state, as `0x0049E5F8` sends them); the VU thread no longer gets those pieces | console: picture, `[strip3d]` counters |
| S3 | State and texture of a piece from the texture and material entries, not from GS registers | console |
| S4 | Textures built from the texture set's bytes in guest memory by the entry; the set's uploads are left out when every user is native | console; the hooks and read-backs go here |

S1 has no gain; S2 frees the VU thread (20 ms a frame) and part of the EE thread; S3 and S4 are where the GS thread
gains. The lighting programs and the other entries (`0x1b38`, `0x1c28`, `0x1bd8`, `0x1cc8`) stay on the VU
thread until they are read.

## Build NX-2026-12-02-GO

- **core.elf.** `gt4_make_core_elf` (`switch/source/core_elf_nx.cpp`): finds CORE.GT4 in the image's root
  directory, unpacks its raw deflate stream with an inflater of its own (no library added), merges the sections
  into segments and writes the ELF, as the donor's `gt4_core.py` does. Called from the start-up check and from
  the game's start when core.elf is not there. PC check `tools/emu-debug/core_elf_test.sh`: the result is
  byte-identical to `private/switch-ee/core.elf` (6,123,004 bytes), and a damaged stream is refused with no
  file left behind. Not checked on the PC: the directory lookup on a real disc image (the test wraps CORE.GT4
  in an image of its own making), and a file beyond 4 GiB of the image.
- **Piece capture.** `shapecap.on` next to the program: the shape hook writes each piece once to `shapecap.bin`
  (format at the top of `pgl_shape_nx.cpp`). Input for step S1.

## Native shape draw, step S1: what the capture shows (2026-12-02, PC work, nothing built)

`shapecap.bin` from the owner's run of build GP (`tools/emu-debug/runs/go2`, reader `tools/emu-debug/shapecap.py`):
3,883 pieces, 2.77 MiB, 381 different sequences of VIF codes. Race bench of that run: 22.99 fps with the capture
on (not a speed result).

**A piece (Confirmed).** All addresses are relative to TOPS:
- `UNPACK V3-32` of one item at 192: the first three words of the GIF tag of the strip packet.
- positions at 0: `V3-16`, signed, usually with STMOD 2 and a STROW before it (each value is added to the row and
  the row is kept: the positions are differences), or `V3-32` for the entry `0x1b38`;
- at 128: colours `V4-8` unsigned, or normals `V3-8`;
- at 64: texture coordinates `V2-16`, or `V3-8`;
- `STMASK 0x3f3f3f3f` and a masked `S-8` at 64: the strip records (word 3 of each row only).

**Correction of the plan above.** The positions are integers after the unpack, and the strip loops read floats.
"No program converts the vertices" was wrong: it is true of the entries `0x1b88` and `0x1c78` themselves, but
the piece's tag starts another program first. In `0x0049D328` the start address is the state's value plus 60
units when the command's flag is set (264 of 276 draws a frame), and VU1 program `0x0080` (599,611 calls in the
run, the most called) is a dispatcher into the vertex loops that `vu1_native_loops.hpp` describes: `0x1058`,
`0x0b08`, `0x03d8` (itof of positions, normals, texture coordinates), `0x1508` (colours from integer colours),
`0x0b48` and `0x0418` (lighting from normals), `0x10a8` (lighting and reflection mapping), and others not yet
read (`0x2ad8`, `0x2300`, `0x2ca8`, `0x1ec8`, `0x0290`, `0x2c38`, `0x0ea0`). Only then does a strip loop run.

So step S1 is not a VIF unpacker alone. It is the unpack and the chain of vertex loops a piece goes through,
with the constants the state sent for that draw. That is slice G4 of the first plan, and it is the larger part
of the native shape draw. 87% of the strip records of a race name a kept piece, so for most pieces the chain's
result does not depend on the frame (conversions, fixed colours); the rest is lit per frame.

**Next (PC work, no console run needed).** `captures/vu1cap_eq_newyork.bin` holds up to 64 calls of every program
with registers and memory before and after. From it and the capture of pieces: which loops a piece's chain
runs, in which order, with which constants, and how many pieces take each chain. The decoder for the commonest
chain is then written against those captured calls.

## Native shape draw: the kinds of pieces (2026-12-02, PC study from the decompilation and `shapecap.bin`)

Owner asked whether the decompilation can give this, as it did for the menus. It gives the game's side: which
kind a shape is, what state the game sends for it, and which VU1 start it picks. It does not hold the VU1
microcode (its notes say the 3D renderer is not named and the VU1 packet code is unmapped). The microcode's
meaning comes from this project's own translation (`private/switch-vu1-gen-clip`) and the hand-written loops
(`tools/vu_recomp/src/vu1_native_*.hpp`), checked against captured calls.

**From the game's code (Confirmed, gt4-decomp `func_0049D080.cpp`, `func_0049D1A0.cpp`, `func_0049D328.cpp`).**
The command's byte at +8 (`kind`; the capture's `flag`) has two fields:
- bits 0 to 4, the shading type, 0 to 6. `0x0049D080` sends state by type: 2 `0x0049F1F8` and `0x0049F170`, 3
  `0x0049F4C8` and `0x0049F448`, 5 `0x0049F0F0` (two colour vectors and an alpha), 6 `0x0049CFE8`; `0x0049D1A0`
  calls `0x0049EA80` for type 1 and `0x0049EB90` for type 4 (the lights). Types 0, 1 and 4 send nothing there.
- bits 5 to 7, the data variant. The state gets x = 22 and y = `D_00624C88[variant]` = 0, -2, -4, -6, -6, -8,
  -10, -12 (read from the game image); the tag's ITOP is x + y. The dispatcher at VU1 `0x0080` reads it.
- The command's byte at +9: bit 6 picks the unpack mask (`0x3f3f3f3f` when set), bit 7 calls `0x0049DA60`.

**From the capture (Confirmed, 3,883 pieces of a race).**

| Type | Variant | Pieces | Data of a piece |
|---|---|---|---|
| 0 | 4 | 2,180 (56%) | positions 16-bit, colours 8-bit, texture coordinates 16-bit |
| 1 | 5 | 822 (21%) | positions 16-bit, normals 8-bit, texture coordinates 16-bit |
| 2 | 6 | 337 (9%) | positions 16-bit, colours 8-bit, a 3x8-bit vector in place of texture coordinates |
| 1 | 0 | 319 (8%) | floats: positions, normals, texture coordinates |
| 0, 2, 5 | 0 | about 100 | floats, with colours |
| 4 | 5 | 44 | as type 1 variant 5 |
| 5 | 4, 1 | 72 | 16-bit without texture coordinates; one layout with two sets of positions and colours |
| 3 | 6 | 4 | as type 2 variant 6 |

Each of these goes to one of the strip entries afterwards (`0x1c78` and `0x1b88` for nearly all; `0x1b38`,
`0x1c28`, `0x1bd8`, `0x1cc8` for about 500 pieces).

**Reading.** Type 0 variant 4 is geometry with fixed colours and no lighting: more than half of the pieces, and
its vertex chain is conversion only. It is the first chain to decode. Type 1 is lit from normals (the cars).

**Next (PC).** The dispatcher at `0x0080`: which loops it runs for ITOP 16 (variant 4), from the translated
program and the captured calls; then the decoder for type 0 variant 4, checked against those calls.

## Native shape draw, step S1 for data variant 4: decoder checked on the PC (2026-12-02)

**The chains (Confirmed, PC replay of `captures/vu1cap_eq_newyork.bin` with `VU1CHAIN=1 VU1HOPS=1`).** A piece's tag
starts VU1 at the state's entry plus 0x1e0 (`0x1d68` for `0x1b88`, `0x1e58` for `0x1c78`, `0x1e30` for `0x1c50`),
a stub that jumps by ITOP. Chains seen:

| Chain | Reading |
|---|---|
| stub > `0x0080` > `0x00b0` > strip loop | ITOP 16 (variant 4): conversion, then the strip loop. `0x0080` is the most called program of a race (599,611 calls against 655,791 of the two strip loops) |
| stub > `0x0b08` > `0x0b48` > `0x2058` | conversion with colours to floats, then the colour sum of `0x0b48` |
| stub > `0x14d8` > `0x1508` > `0x2058` | conversion, then colours scaled (`0x1508`) |
| stub > `0x03d8` > `0x0418` > `0x2058`, `0x1058` > `0x10a8` > `0x2058` | normals: lighting, lighting with reflection mapping |
| `0x0250` > `0x0290` > `0x27a8`, `0x12c8` > `0x27a8`, `0x16f8` > `0x2300`, `0x1508` > `0x2300`, `0x0418` > `0x1ec8` | not read yet |

**What `0x0080` does with ITOP 16 (Confirmed).** Positions (rows TOP + 0 ..): x, y, z become floats of the integers
(itof0). Texture coordinates (rows TOP + 64 ..): x, y become the integers divided by 4096 (itof12); z and w stay
(w holds the strip records). Colours (rows TOP + 128 ..) stay integers. `0x00b0` writes no row of the piece.
Check: `shape_decode.py check-program`, 66 captured calls, 4,533 rows compared with the console's memory after
the call, 0 differ.

**The decoder (`tools/emu-debug/shape_decode.py`, Python, the reference for the C++ to come).** It runs a
piece's VIF codes by the runtime's rules (`vif.cpp`: sign extension, V2 copied into z and w, V3 with w = 0, STMOD
1 and 2 with the row, STMASK), which gives the rows relative to TOPS, and then applies the two conversions.
- It takes all 2,220 pieces of variant 4 in the capture (87,620 vertices).
- `check-pieces`: of the 66 captured calls, 12 are pieces that the race capture also holds (the two captures
  are from different sessions). For all 12 the decoded rows are identical to the console's VU memory before the
  strip loop, in positions, texture coordinates with the strip records, and colours.

So for more than half of the pieces the vertex arrays the strip loops read can be made from the model's bytes
with no VIF unit and no VU1 program, and they are the bytes a record of slice G1 carries.

**Not done.** The other variants (5 normals, 6, 0 floats) and their lighting loops. And step S2 needs what the
strip loop gets besides the vertices: the matrix, limits, scale and offset (VF24 to VF26, VF28 to VF31) and the
packet's tag, which the state sends to VU memory (`0x0049E5F8`) and `0x00b0` loads. Next PC step: where each of
those comes from in the state.

## Native shape draw: the constants of a draw, and the form of step S2 (2026-12-02, PC study)

**Where the strip loop's constants are (Confirmed, 140 captured calls of `0x2058` and `0x27a8`).** The registers
the loop needs are rows of VU memory relative to TOP: the matrix VF28 to VF31 at TOP + 193 to 196, the scale VF25
at 197, the offset VF26 at 198, the limit VF24 at 199. In 124 of 140 calls the matrix is in the piece's own
buffer; in the rest it is only in the other buffer (TOP alternates between 0 and 435) and the registers still
hold it from an earlier piece.

**How they get there (Confirmed from the game's code, gt4-decomp `func_0049D328.cpp`, `func_0049E5F8.cpp`).**
- `0x0049E548(state, 0xc1, value)` sends seven rows to TOPS + 193 when the state's `valid` byte (+3) is 0 or
  the command's float differs from the state's. The piece that follows starts one unit earlier (`n--`), at a
  stub that loads the seven registers first. Later pieces rely on the registers.
- `0x0049E5F8(state, 0xd9)` sends the changed GS registers as a ready GIF packet to TOPS + 217 when the state's
  dirty mask says so; the piece then starts five units earlier (`0x1b60`, `0x1c50`), at the stub that kicks that
  packet before the strip.
- The strip packet's own GIF tag is the piece's first unpack (row 192).

So everything a record of slice G1 holds can be read from what `0x0049D328` appends to the draw list: the
seven rows, and per piece the VIF data (decoded by step S1) and the tag.

**Step S2 (Proposal).** Let the game's `0x0049D328` run, then rewrite what it appended to the list, as slice N2
does for texture sets:
- a shape is taken only whole: every piece of data variant 4, at most 64 vertices, a strip entry the GPU path
  draws (`0x1b88`, `0x1b60`, `0x1c78`, `0x1c50`), bit 7 of the command's bits clear;
- per piece the REF tag to the model's VIF data becomes a tag with a VIF DIRECT code and the marker packet the
  GS front end already knows (`NXS3` and a number); the record is filled on the EE thread from the decoded
  piece, the seven rows and the tag. The VU thread forwards the marker in order and neither unpacks nor runs a
  program for the piece;
- the GIF packet of the changed GS registers goes out as VIF DIRECT at its place in the list;
- after a taken shape the state's `valid` byte is cleared, so the next shape sends its seven rows again and
  starts at the loading stub. That keeps the VU registers right for shapes that are not taken (live-in check of
  build GB: only VF23 to VF26, VF28 to VF31 and VI2 pass from one start to the next).

What it removes for those pieces: the VIF unpack and the VU1 calls (the VU thread, about 20 ms a frame in
all), and the copy of record data between threads. What it does not change: the GS thread's work per record.

To settle before building: how a hook can run the game's function and continue after it (the unit's call
depth), the list's tag layout around a piece as the game writes it (to be dumped once), and the C++ form of the
decoder with a PC check against `shape_decode.py`.

## Native shape draw, step S2 as a dry run (build NX-2026-12-02-GQ)

**The C++ decoder.** `switch/source/shape_decode.hpp`, `gt4::shape::decode_variant4`. PC check
`tools/emu-debug/shape_decode_test.sh` on the race capture: 2,160 pieces decoded identically to the Python
reference, 60 refused by both (pieces of variant 4 without texture coordinates; they are not this decoder's).

**The dry run.** Nothing is drawn differently and the list is not changed. Two hooks in `pgl_shape_nx.cpp`:
`gt4_pgl_shape_hook` at the entry of `0x0049D308` notes the command and where the draw list ends;
`gt4_pgl_shape_done`, called at guest `0x0049D54C` (the last block of `0x0049D328`, put into `unit_00E7.cpp` by
`tools/switch_pgl_native_patch.py`), reads what the function appended and decides as step S2 would: shading
type 0 and data variant 4, bit 7 of the bits clear, state entry `0x1b88` or `0x1c78`, the list of exactly the
expected form with the command's pieces in order, every MSCAL at one of the four stubs (entry + 60, less 1,
less 5, less 6), constants known, every piece decoded. For a shape it would take it leaves three kinds of
numbers (`gt4_shape_dry_note` in `strip3d_nx.cpp`): of each piece's vertex data (the same number the VU thread
keeps pieces by, now `gt4::strip3d::data_key`), of each piece's tag, of the seven constant rows. The VU thread
looks up the numbers of every record it makes.

Log `[shape-dry]`, two lines every 600 frames: what the hook would take and why not, and how many VU records
found their vertex data, tag and constants among the hook's numbers. Switch file `shapedry.off`.

**What the run decides.** Whether the list has the form read from the decompiled code, and whether a record
filled by the hook would equal the VU thread's. If yes, the next build rewrites the list.

**Result of run GQ (race bench).** 23.36 fps, scene_diff 2.0% (not a speed result). Late in the window:

| A frame | Value |
|---|---|
| shapes | 276.1 |
| shapes the hook would take | 126.7, with 1,245 pieces (67% of the pieces) |
| not taken: another kind | 117.9 |
| not taken: another state entry | 30.3 |
| not taken: a piece not decoded | 1.2 |
| not taken: list form, start address, no constants | 0, 0, 0 |

VU thread, frames 2400 to 3000: 746,872 records found their vertex data among the hook's numbers, against 747,000
pieces the hook would take in those frames; the tag was found for the same records but one in the whole run;
the constants were found for 91% of all records (shapes of other kinds use the same rows).

Reading (Confirmed). The draw list has exactly the form read from the decompiled code, in every shape of the
run. A record filled by the hook from the model's bytes holds the vertex data and the tag the VU thread makes.
Not shown by this run: that the constants match for the taken records in particular (the 9% without a match
are not attributed), so the first build that rewrites the list checks that directly.

## Capture mode (build NX-2026-12-02-GR; owner's idea, 2026-12-02)

Owner: go through about everything in the game once while it is recorded, so that work goes faster. The game's
code is already translated and needs no decompiling on the way; what speeds the work up is reference data on
the PC, as the piece decoder showed (written and checked with no console run).

`switch/source/capture_nx.cpp`, on with an empty file `capture.on`. A double tap on the touch screen, or both
sticks, makes a mark; the status line shows `CAPTURE n SAVED` for three seconds and `FPS .. CAP n` otherwise.
A mark writes, for the two frames after it: every shape draw (`shapelists.bin`: command block, state, the list
the game appended, and the texture and material tables once per mark), everything the GS thread executes
(`gsframes.bin`: GIF pieces with their bytes, privileged writes, presents), and the renderer's texture trace
(`[tt]` lines). Every model piece goes once to `shapecap.bin`. File formats are at the top of the source file.
`pull_logs.ps1` fetches the new files. The screens to mark are in [CAPTURE-ROADMAP.md](CAPTURE-ROADMAP.md).

Not in this build: the function census per screen (a build of its own) and VU1 call captures (`vucap.on`).
The touch trigger and the files have not run on a console yet.

**Run GR, capture mode (owner, car select).** The touch trigger works and mark 1 was recorded; its files parse to
the end. Then the picture broke for good: every texture garbage, 2 fps. Cause (Confirmed from the log): build GR
wrote the records with `fwrite` on the GS thread (3.6 MiB of GS data for two frames of car select) and on the
main thread. The GS thread was held long enough for the draw list to be overtaken; the log has `[vif1] unknown
command 0x3F3BA46E` and `coregs_glue_ms` of 410 ms a frame from then on. The same would follow from any long
stall of the GS thread; nothing in the port guards against it. Noted for later, not changed here.

**Build NX-2026-12-02-GS.** The records are copied into memory by the thread that has them (12 MiB for shape
draws, 40 MiB for GS work) and a thread of its own writes them to the card afterwards. A mark is refused until
the last one is saved. The status line shows `CAPTURE n ..` while a mark is recorded and written, `CAPTURE n
SAVED` for three seconds after, `FPS .. CAP n` otherwise. `marks.txt` also says the bytes of each mark and
OVERFLOW if a buffer was too small.

**Run GS, capture mode (owner, car select): broken the same way. The cause given for run GR was wrong.** With the
records in memory and written by another thread, the picture broke again after the first mark. What the two
logs show (Confirmed):
- The first `[vif1] unknown command` is the same word in both runs, `0xBD1DF10A`, with the marks at different
  guest frames (1231 and 1325). It is the 105th word of a model piece of the car that had just appeared on the
  car select screen: shading type 1, data variant 0 (floats), state entry `0x1cc8`, 118 quadwords at
  `0x013fa0b0`. The piece itself is ordinary; the word is inside its position data, so the VIF unit began to
  read codes in the middle of that piece.
- No frame of the window was longer than 49 ms in either run. Nothing stalled: "the GS thread was held too
  long by the card write" does not hold, and build GS's change did not address the fault.
- Mark 1's own files are complete in both runs.

Not known: whether the fault needs a mark, needs capture mode (which also writes every new piece to the card
from the shape hook), or happens on the car select screen in these builds without either. The owner tapped when
the car had settled, which is also when a new car's pieces are first drawn. To be separated by two short runs
before anything else is changed.

**Texture swapping on the Nurburgring (owner, screenshots of build GK).** One screenshot shows a square of noise
over the cars at the start. Build GK had texture-set images by number on by default (`setids`, off since GP),
whose run logged bytes that had changed under a number. Not known whether builds from GP on show it.

**The showroom fault: cause found, it is not capture mode (owner's third run, build GS without `capture.on`).**
The picture broke the same way with capture mode off, and came back by itself after a while. First bad word
again `0xBD1DF10A`. Of 41 kept run logs only GR, GS and this run have the message; they are the only runs in
which the owner waited in a GT mode showroom while a new car was being loaded.

Cause (Confirmed in the code, and by a PC test of the case; the console count is still to be seen). VIF1 data
goes to the VU thread through the runtime's queue (`vif.cpp`, `gs::queue::vu().post(kVif1, ...)`). A payload
that repeats, as a model's pieces do every frame, is sent by reference since build FL: the VU thread reads the
guest memory itself when it takes the packet, and when the bytes have changed it handed on whatever the memory
held at that moment (`gs/queue.cpp`, "By reference": "the GS gets the new bytes for that one send, or a mix of
old and new", accepted on 2026-12-01 with textures in mind). When the showroom swaps the car, the game frees the
model and loads the next into the same memory while pieces of the old one are still on their way. The VIF unit
then read half-loaded vertex data as codes; its cycle, mask and mode state went wrong, so every piece after it
was misread too, until the game's own codes happened to set the state right again: garbage and 2 fps for many
seconds, then back to normal. The fault is in releases 0.4.0 and 0.4.1 as well (the form is from build FL).

**Build NX-2026-12-02-GT.** In the queue's consumer a by-reference packet of type `kVif1` that is found changed
is handed on as zeros, which are VIF NOPs: the piece is not unpacked for that one send, the VIF unit's state
stays as it was, and the program that follows draws what the buffer held before. Other packet types behave as
before. Counter `gt4_ring_byref_vif_dropped`, in the `[ring-byref] since start` log line. PC test
`tools/emu-debug/ring_byref_vif_test.cpp`: the game rewrites half of a piece while a reference is on its way; in
5 of 5 rounds the packet came out as zeros and no later packet was wrong. `ring_byref_race_test` and
`ring_dedupe_test` still pass. The runtime patch snapshot (`switch/patches/ps2-web-recomp-runtime-nx.patch`)
is refreshed. Also fixed: a `[shape]` log line printed an unterminated buffer when no program had been seen.

What I got wrong on the way: for run GR I wrote that the card write on the GS thread was the cause and called it
confirmed from the log. It was not; no frame of that window was long. Build GS changed the capture for nothing
(the change is still right to keep: the game's threads should not write to the card).

**Result of run GT (owner, GT mode showroom, several UK makers, 4,899 frames).** Fixed, and the cause is
confirmed on the console: no `[vif1] unknown command` at all (runs GR and GS had 1,966 to 6,388), while the
counter shows the case did occur: 446 references found changed, every one of them VIF1 data, every one handed
on as NOPs, rising in steps at each car change (0, 73, 84, 230, 446). The slowest 60-frame window of the run
was 17.9 fps, where GS fell to 2. The owner reported no garbage. Capture marks were not tested in this run
(`capture.on` was not on the card).
