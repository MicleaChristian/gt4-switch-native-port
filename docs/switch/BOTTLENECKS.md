# Switch bottlenecks (ranked from evidence)

## Ranked costs (Confirmed: 2026-11-12 run2/run3)

1. **`gs_cpu_draw_ms`** — largest exclusive cost.
2. **`gs_compose_ms`** — ~11–19 ms every measured window (SyncForDisplay + CPU ComposeDisplay when GPU scanout fails).
3. **`ee_ms`** — ~12% of the profiled mix.
4. **VU1 AOT** — 100% AOT coverage when called; ~0 ms in those windows (not the current attack surface).

## Active work NX-2026-11-13-N (writer done; awaiting coordinator build)

**Hypothesis:** Pure observability — stamp on-screen build/candidate ID on host present. Keep `depth_available=false`. No scanout-half / writeback BG / depth changes. Next: QA → `team.py build` → WAITING_HARDWARE.

## Prior NX-2026-11-13-M (FEEDBACK_RECEIVED; half-scanout fired; BG visual FAILED; drove N)

**Packaged** `20261113T192410Z-efa86b4b`. `scanout-half` Confirmed; World Circuits BG still static/void; car-select black with depth=off Confirmed; Album lacked build ID → N.

## Prior NX-2026-11-13-L (FEEDBACK_RECEIVED; boot PASS; BG wrong; drove M)

**Packaged** `20261113T185352Z-8ad1b26e`. Safe-boot depth=off Confirmed. Steady miss `want_base=4480` vs `colour1 base=0` same fbw/psm → M half-buffer scanout.

## Prior NX-2026-11-13-K (FEEDBACK_RECEIVED; INSTANT CRASH FAILED; drove L)

**Packaged** `20261113T183237Z-ddc2c9be`. Enabled GPU depth draws with GPU-local Z; ZF32 SLM skip kept. Owner: **instant crash** after depth=on. gs-deko: no clear one-line crash cause → **L reverts depth gate**.

## Prior NX-2026-11-13-J (FEEDBACK_RECEIVED; metric win / visual fail; drove K)

**Packaged** `20261113T174604Z-b7d34a00`. Dual colour: `gpu_scanouts` ~60/+60f Confirmed. Ruled out as BG/car visual fix. Depth gate → K.

## Prior NX-2026-11-13-I (FEEDBACK_RECEIVED; drove J)

**Packaged** `20261113T165045Z-4deff6bc`. Diagnostic miss/SLM lines Confirmed: all miss `same_target`; steady base-only 0 vs 4480; intermittent `slm-dispfb`; `+60f` scanouts often 0.

## Prior NX-2026-11-13-G (FEEDBACK_RECEIVED)

**Packaged** `20261113T160313Z-04491813`. NRO sha256 `4fa06d7cfa5060df1ab2418092b51459979d530e3a36e5b0e2ee40d0fe357ecb`. F FAILED Confirmed. G EN2-only / `gpu_scanouts=0` drove H.

## Prior candidate NX-2026-11-13-F (FEEDBACK_RECEIVED; BG FAILED Confirmed)

Batch `20261113T154119Z-4c9607e7`. NRO sha256 `2222f1d8f978af2661e5f3bb657e382485d7c11c4d158d152722dcc9e4bbb4cb`. Owner Confirmed **BG unchanged** (same static/void); E UI still OK. Seed cost without gain → **F FAILED** for BG. Drove G (revert + DISPFB/IMAGE diag).

## Prior candidate NX-2026-11-13-E (FEEDBACK_RECEIVED; UI win Confirmed)

Batch `20261113T151350Z-05ab1863`. UI text Confirmed OK. BG static/voids Confirmed (drove F). NRO sha256 `53c63340d72d28ef2cd883ceda5ee9987ff17f8589b4c7b4b65db06b27608a0c`.

## Prior candidate NX-2026-11-13-D (FEEDBACK_RECEIVED)

Batch `20261113T045745Z-03fdd8f5`. Picture Confirmed. Texture white soft-fail symptoms Confirmed (drove E).

## Prior candidate NX-2026-11-13-C (FEEDBACK_RECEIVED)

Batch `20261113T043823Z-7a22bf8c`. Magenta on screen Confirmed. Present counters wired in C remain useful.

## Prior candidate NX-2026-11-13-B (FEEDBACK_RECEIVED)

Batch `20261113T040706Z-1adc3c8f`. Depth self-test gated (`depth_available=false`). Boot survived; no picture (now classified as compose content).

## Prior hypothesis NX-2026-11-13-A (still in tree)

Menus / car select often present **CT16 / CT16S** DISPFB. `try_scanout` accepts CT16/CT16S when `same_target` matches. Hardware effect still Unknown; left as-is in B/C/D/E/F/G.

## Explicitly out of scope for this batch (Confirmed policy)

- Changing draw-path `same_target()` (M is `try_scanout`-only half-buffer offset)
- Re-enabling `depth_available=true` / ZF32 depth self-test
- Re-implementing colour cover seed; leaving F seed on
- Defaulting to `coregs.off` (prefer `gpudraw.off` A/B)
- Compose merge / present path / GT3 port / depth dual slots / dual-slot retarget rewrite
- EE `-O3`, LTO, or broad renderer / depth-pipeline rewrites
- Reverting CT16 `try_scanout` or magenta probe
- Dropping D flush-before-retarget / CT16 pack or E tex 1024
- Broad EE Scope wiring; new exclusive time / WaitIdle probes
- Changing pad mapping
- Silent pin edits / regenerating over `private/switch-vu1-runtime` in place
- Claiming hardware FPS from a host build alone
