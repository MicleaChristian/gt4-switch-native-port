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
| G3 | The clipping loop (`0x27a8`, `0x1c78`, `0x1c50`) the same way: the GPU clips, so the guard-band test, the clipper and its re-entries are not needed | |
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
