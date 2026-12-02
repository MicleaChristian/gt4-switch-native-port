# Switch agent state (resumable)

Last writer update: NX-2026-11-27-R — **compiled + packaged** → **WAITING_HARDWARE**. Colour seed from SLM instead of clear-to-black; parked slot keeps `seeded`. Q device-tested by owner: car select still black ("same as before"), fps avg 45.6 / min 3.38. No PCSX2. Not device-tested: do not claim hardware results until owner confirms.

## Resume in one glance

| Field | Value |
|---|---|
| Repo | `D:/Projects/Gt4 ercomp switch/gt4-staticrecomp` (junction `D:/gt4sr`) |
| Branch | `task/174-switch-nro-port` |
| Dirty tree | Large; preserve all non-allowlist edits |
| State | **WAITING_HARDWARE** (compiled only) |
| This candidate | `NX-2026-11-27-R` — colour seed from SLM, parked slot keeps seeded |
| BUILD dir | `private/atb/6b08d541` (reuse for incremental builds; full relink ~8 min) |
| Export | `export/switch-gpu/` |
| NRO sha256 | `383bb521bb06966663192e44f0eb7bf9382bd40b86b73fa7cfac928ebf2b0e4d` (R) |
| core.elf sha256 | `8e164aee3b42887c074b7c57cfe693000f19a3076eb08eb807ceebe139334a3e` (unchanged) |
| build_id_osd | `NX-2026-11-27-R 6b08d541` (header written by hand into BUILD dir, team.py not used) |
| Prior (N) | `20261113T195145Z-dac814f4` — build-ID stamp candidate |

## This candidate (NX-2026-11-27-R) — car-select black: seed from SLM

Owner evidence on Q (Observed locally, device-tested): car select still black. session_summary: fps avg 45.6 / min 3.38; gs_gpu_draw_ms 32.7 avg, 246.7 at frame 721 (128 draws/frame, 12.5 wb flushes/frame); car-select counters flushes=727, covers(seeds)=967, readback 253 MiB, upload 1092 MiB.

Root-cause hypothesis: `cover_surface` cleared every newly covered colour area to black (G-era choice). Retargeting parked the current slot with `seeded = {}`, so each revisit (double-buffer ping-pong, host-uploaded backgrounds) re-cleared to black over SLM content.

Changes (all `native/hw_gs/backend_dk/writeback_dk.cpp`, compiled only):
1. `cover_surface(..., local)`: colour copies only `unite(seeded, area) − seeded` (≤4 strips) from SLM via `readRect` → stage (offset `stage_used`) → `dkCmdBufCopyBufferToImage`. CT16/CT16S unpacked with `unpack_frame_word`, CT24 alpha masked. No WaitIdle; dirty ⊆ seeded so never overwritten. Depth unchanged (clear 0).
2. Park on retarget keeps `seeded` (dirty already flushed).
3. `flush_surfaces`: after `writeRect` of a colour slot, the other colour slot overlapping those blocks drops `seeded` to `seeded ∩ dirty`.
4. `State::stage_used` reset in `begin_recording` (fresh list) and `submit_and_wait`.

Risk: upload_bytes may rise (seed now real copy). G note said earlier seed attempt F gave no visual gain, but F still cleared seeded on park.

Owner checklist R: stamp `NX-2026-11-27-R 6b08d541`; enter car select; return stderr.log, perf.log, session_summary.txt, halt.log.

## Prior candidate (NX-2026-11-27-Q) — car-select black / texture thrash

Owner evidence on P (Observed locally, device-tested): boot videos + menus render correctly; screen goes black on entering car select. session_summary: fps avg 45.1 / min 7.24; gs_gpu_draw_ms 24.0 avg, up to 108.6 in car select (54.5 draws/frame, wb_flushes 4.5/frame); gif_ms up to 28; other_ms ~15.

Changes (all `native/hw_gs/backend_dk/writeback_dk.cpp`, compiled only):
1. FBMSK honoured per channel (Hypothesis: car-select alpha-only passes with FBMSK=0x00FFFFFF were writing black RGB over the frame). Byte ==0xFF masks the channel (CT16: `&0xF8==0xF8`); alpha masked on CT24 or masked top byte.
2. `kTexSlots` 4→16; when all slots are in use → `submit_and_wait` before reuse (previously overwrote a slot the GPU could still be sampling).
3. `cover_surface` clears depth to 0.0 (GS: larger Z = nearer) with an Always DS state.
4. Depth stays off; opt-in via empty file `sdmc:/switch/gt4recomp/depth_on` (stderr `[hw-dk] self-test: depth=ON/off`). Build K crashed with depth on.

Not done (FPS): LRU tex cache, fewer writeback flush readbacks, avoid WaitIdle in `begin_recording`, vertex ring waits.

Owner checklist Q: stamp `NX-2026-11-27-Q 6b08d541`; enter car select (image or still black?); return stderr.log, perf.log, session_summary.txt. Optional second run with `depth_on`.

## Prior candidate (NX-2026-11-27-P) — zero-copy GPU present

Design choice: remove GPU→CPU readback + `dkQueueWaitIdle` + CPU memcpy from present.
1. `deko3d_present.cpp`: `deko3d_present_attach_gpu(device, queue)` destroys the libnx fb and creates a deko swapchain on the renderer's device; `deko3d_present_gpu_image` blits the renderer colour image → swapchain image on the same queue. CPU frames/heartbeat still work via staging. Attach failure → libnx CPU fb fallback.
2. `writeback_dk.cpp`: `try_present_direct` = scanout without readback; counts `direct_presents`.
3. `hw_gs_backend_dk.cpp`: attach in `attach_window`; `end_frame` tries direct first; FFMD odd-field / `present_slot` skip when last frame was direct; detach on shutdown.
4. Keep `depth_available=false`.

Risks (Hypothesis): `dkQueueAcquireImage` may block on vsync; `begin_recording` still WaitIdles on `in_flight`.

## Owner checklist (WAITING_HARDWARE)

1. Copy `export/switch-gpu/` → Switch (`gt4recomp.nro` + `core.elf` beside USA v2.00 ISO). depth=off.
2. Album: top-left stamp **`NX-2026-11-27-P 6b08d541`**.
3. stderr: `[hw-dk] gpu present attach: ok` (if `failed (cpu path)` → fell back, same as before).
4. stderr `[hw-dk] GPU` report: `direct_presents` rising.
5. **Visible FPS by eye** (perf.log fps counts guest vblanks, not visible frames). Baseline: ~0.5–1 visible FPS.
6. Return stderr + perf + Album photos.

## Owner evidence (M → drove N) — Confirmed

Packaged M `20261113T192410Z-efa86b4b` / MTP `export/switch-gpu/logs/mtp-pull-20261113-204104/` + Album `export/switch-gpu/logs/album-2026-11-13/` 203738–203850. Detail: `private/agent-team/batches/20261113T192410Z-efa86b4b/owner-hardware-result.md`.

| Measure | Result | Label |
|---|---|---|
| `scanout-half: y_off=448 base=0 want_base=4480` | **FIRED** | Confirmed |
| `gpu_scanouts` ~60/+60f (until late car-select) | PASS metric | Confirmed |
| Visual BG (World Circuits) | **FAILED** — white static / shredding / FISCO void | Confirmed |
| Metric ≠ visual | Half-scanout PASS ≠ BG PASS | Confirmed |
| Safe boot / depth=off | PASS — no instant crash; 894 frames; avg ~31 FPS | Confirmed |
| Car-select black with depth=off | Confirmed (2D UI only / black 3D) | Confirmed |
| Album build ID | **Missing** → drives N | Confirmed |

## Prior candidate (NX-2026-11-13-N) — visible build ID

1. `deko3d_present.cpp`: `stamp_build_id` after guest blit (libnx) and before deko `present_staging` (covers heartbeat black frames).
2. `team.py` writes `private/atb/<8hex>/gt4_nx_build_id.hpp` with `kGt4NxBuildId = "NX-2026-11-13-N <8hex>"`; manifest `build_id_osd` / `build_id_label`. This package: **`NX-2026-11-13-N dac814f4`**.
3. Keep `depth_available=false`. Do not touch writeback scanout-half / depth gate.
4. Docs: REFERENCE-LOOK.md + KNOWN-ISSUES / HARDWARE-TESTS / KNOWLEDGE ledger.

## Prior checklist (N)

1. Copy `sd/` → Switch; load only `gt4recomp.nro` + `core.elf` beside USA v2.00 ISO. Keep `depth=off` (no depth enable). No `coregs.off` for this GPU-on ID check unless needed for boot.
2. **Primary gate:** Album must show top-left cyan-on-dark stamp **`NX-2026-11-13-N dac814f4`** (exact match to `build_id_osd`).
3. BG / car-select: **observe only** — expectations unchanged vs M (BG still wrong; car-select black with depth=off). Stamp is ID only; not a fidelity fix.
4. Return stderr + perf + Album photos with the visible ID clear.

## Do not on resume

- Open PCSX2; reset/stash/merge/push
- Re-enable `depth_available=true` without a safe enable path
- Change scanout-half / writeback BG path from N
- Build over N while WAITING_HARDWARE
- Claim device results until owner Album confirms the stamp

## NX-2026-11-27-R result (device)
- Car select still black. Overall avg 49.3 fps; car select ~11.9 fps (gs_gpu_draw 37-62 ms).
- Root cause found: GPU-drawn colour pixels (`dirty`) were dropped without writeback in two places:
  1. `WritebackDk::before_memory_access` cleared `dirty` on IMAGE/BITBLT overlap, then re-seeded from stale SLM.
  2. `draw_batch` texture-overlap path only invalidated the tex cache, so the decode read stale SLM.

## NX-2026-11-27-S (built, untested on device)
- Both paths now call `flush_surfaces(kColourBit)` first, then `invalidate_textures()`.
- New +60f stderr counters: `tex_hit_flushes`, `mem_flushes`.
- Expect car select to show the frame but stay slow (more readbacks). Next: sample the GPU colour image directly for render-to-texture, a persistent tex cache, fewer flushes/covers, lower gif cost.

## Build T (NX-2026-11-27-T)

Export: `export/switch-gpu/gt4recomp.nro` (stamp verified in binary). Not yet tested on device.

Changes (all in `native/hw_gs/backend_dk/writeback_dk.cpp` unless noted):
- Targeted texture invalidation: `invalidate_flushed` / `invalidate_textures_overlapping` replace whole-cache `invalidate_textures()` at mem-access, flush_to_slm, draw_batch retarget/victim, tex-hit and depth-hit sites.
- Direct RTT sampling: CT32 texture at exact base+fbw of the other (valid) colour slot, WMS/WMT in {1,2}, size <= 1024, no overlap with the active slot -> sampled straight from the colour image via descriptor `kRttDescBase + slot` (no readback/decode/wait). Non-FST s/t scaled by tw/1024, th/1024; CLAMP -> REGION_CLAMP to texture rect. Barrier after covering the source surface.
- Vertex ring 2 MiB -> 16 MiB (ring-full forced a GPU wait).
- Stats: `rtt_direct`, `tex_drops`, `waits` (each `submit_and_wait`) added to the `[hw-dk]` stats line.
- Diagnostic: `[hw-dk] T-tex <direct|flush|depth>: ...` on stderr, first 64 textures touching GPU-drawn memory (tex psm/tbp/tbw/size/wm, frame, other slot, fbmsk, ztst).
- Perf slots: `switch/tools/patch-system-boot.py` now wraps `iop::run` + `sif::pump` in `kIop` and EE `dispatch(c,0,0)` in `kEe`; `rt_system.o` depends on `include/perf_nx.hpp`.

Device check list: car select still black? `T-tex` lines (which path, what psm/base); `rtt_direct` vs `tex_hit_flushes`; `waits`/frame; `ee`/`iop` ms in perf.log to split the ~17.8 ms "other".
