# Switch performance baseline

No FPS numbers are invented here. Only owner-supplied logs and prior written journal notes are cited.

## Instrumented CoreGS-on windows (Confirmed from owner logs)

Source paths: `private/switch-device-logs/2026-11-12-run*` (owner captures).

- Heavy windows floor about **3.89 FPS** (~257 ms frame time) in instrumented logs.
- This is **not** a sustained 0.5 FPS reading in those instrumented captures.

## Anecdotal older path (Journal / not this session’s instrumented floor)

- **0.5 FPS** appears in journal notes for an older WaitIdle / texture-cache path. Treat as anecdotal relative to the 2026-11-12 instrumented CoreGS-on logs above. Do not use it as the current ranked baseline.

## Cost mix (Confirmed ranking from run2/run3)

Within those captures, exclusive costs roughly order as:

1. `gs_cpu_draw_ms` — dominant
2. `gs_compose_ms` — about 11–19 ms per window
3. `ee_ms` — about 12% of the profiled mix
4. VU1 AOT — 100% AOT when VU1 is called, and ~0 ms in the reported windows

Exact scene, docked/handheld mode, and clocks are whatever the owner recorded in each run folder; agents must re-read those files before designing the next A/B.

## Hardware for batch NX-2026-11-13-A

**Unknown** until the owner tests the candidate built after this batch’s code change.

## NX-2026-11-13-F instrumentation note

Packaged batch `20261113T154119Z-4c9607e7`. NRO sha256 `2222f1d8f978af2661e5f3bb657e382485d7c11c4d158d152722dcc9e4bbb4cb`.

`WritebackDk::report` (every 60 presents) splits **soft approx (still drawn)** vs **skip**, and prints **per-60f deltas** for flushes, `gpu_scanouts`, upload/readback MiB, covers, and skipped. Kept in G. Owner Confirmed F BG FAILED (no visual gain from SLM seed); soft/skip lines remain useful for GPU-on baselines. Hardware FPS for F: **Unknown** / not a BG win.

## NX-2026-11-13-G diagnostic + A/B note

Packaged batch `20261113T160313Z-04491813`. NRO sha256 `4fa06d7cfa5060df1ab2418092b51459979d530e3a36e5b0e2ee40d0fe357ecb`. F FAILED Confirmed for BG. G reverts F colour cover seed (perf: drop seed upload on GPU-on baseline) and adds rate-limited `[hw-dk] image-diag:` / `[hw-dk] dispfb-diag:` on stderr. Owner A/B: empty `gpudraw.off` next to NRO (CoreGS CPU draw, WritebackDk off) vs GPU drawer — prefer over `coregs.off`; title + World Circuits; return both logs + photos. Hardware for G: FEEDBACK (EN2-only, `gpu_scanouts=0`).

## NX-2026-11-13-I miss costs (Confirmed owner stderr)

Batch `20261113T165045Z-4deff6bc`. Steady GPU scanout miss = `same_target` / `sub=base` (colour@0 vs DISPFB@4480) → CPU compose path remains; `gpu_scanouts` ends at 4 with `+60f` often 0; `soft_ms=0`. Drove J dual-colour park (extra ~4 MiB colour surface; no FPS claim until owner J logs).

## NX-2026-11-13-J note (FEEDBACK_RECEIVED)

Dual colour: owner Confirmed `gpu_scanouts` ~60 / `+60f` (was ~4). Compose path improved for scanout count; car/BG visual still FAIL. Soft approx stayed dominated by `depth_unavailable` (late +3413) with `GPU batches=N (depth 0)`.

## NX-2026-11-13-K note (writer done pre-build)

GPU-local depth aims to raise `(depth N)` and flatten `depth_unavailable` without ZF32 SLM readback. Hardware FPS / car occlusion: **Unknown** until packaged K.
