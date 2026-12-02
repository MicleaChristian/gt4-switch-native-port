# Switch hardware tests (owner only)

Agents never claim device FPS, visuals, or playability. The owner performs every physical test.

## What to load

- Candidate `gt4recomp.nro` and `core.elf` from the batch `sd/` folder only.
- Owner’s legally supplied USA v2.00 ISO and existing settings/saves (back up saves first).
- Full-memory title takeover, not applet mode.
- No `coregs.off` marker for GPU-on baseline comparisons. Prefer empty `gpudraw.off` for CoreGS CPU-draw A/B (WritebackDk off).

## Capture checklist

- Title, menu, car select, and a fixed Time Trial scene
- Docked vs handheld and clock settings as recorded
- Return `perf.log`, `stderr.log`, `session_summary.txt`, and `halt.log` if present
- Image/video if picture is wrong; note sound, save/load, exit
- **From N onward:** Album must show the top-left host build-ID stamp (cyan on dark bar, e.g. `NX-2026-11-13-N <8hex>`). Match to batch `manifest.json` `build_id_osd`. See `docs/switch/REFERENCE-LOOK.md`.

## Notification expectation

Successful controlled build toast title: **`GT4 candidate ready for Switch testing`**. Delivery may be `submitted_not_observed`.

## Pending / results

| Batch | Hypothesis | Host | Hardware | Notes |
|---|---|---|---|---|
| *(pending N package)* (NX-2026-11-13-N) | Host present build-ID stamp only (`NX-2026-11-13-N <8hex>`); depth stays off; no scanout-half/writeback change | Writer done → QA → build | **Unknown** until packaged | Album must show stamp. Pure observability after M. |
| `20261113T192410Z-efa86b4b` (NX-2026-11-13-M) | Half-buffer `try_scanout`: DISPFB base = parent + `FootprintBlocks(fbw,y_off)` → CopyImage at `dby+y_off`; depth stays off | QA PASS; `team.py` build exit 0 | **FEEDBACK_RECEIVED** — half-scanout fired; BG visual **FAILED** | NRO sha256 `5797567dd0f34be22ab88fd33233621e88a3e25e417a46a436282823041316ac`. `scanout-half` Confirmed; World Circuits static/void; car-select black with depth=off Confirmed; no Album build ID → drove N. |
| `20261113T185352Z-8ad1b26e` (NX-2026-11-13-L) | Safe-boot revert: keep `depth_available=false` after colour self-test; ZF32 flush skip retained | QA PASS; `team.py` build exit 0 | **FEEDBACK_RECEIVED** — boot PASS; BG still wrong | NRO sha256 `b7f642fb2994bf3dac5bcb8ce87a5b953bd8ba00f5481507722300f2f0016086`. Safe boot Confirmed; `want_base=4480` vs colour@0 same fbw/psm → drove M. |
| `20261113T183237Z-ddc2c9be` (NX-2026-11-13-K) | GPU-local depth: `depth_available=true`; skip ZF32 CopyImageToBuffer into SLM | QA PASS; `team.py` build exit 0 | **FEEDBACK_RECEIVED** — **INSTANT CRASH FAILED** | NRO sha256 `99a4d0f971c9e20952e303bce66e9dd7f9b58b280aadf2d55847d6e59d8f7eb5`. Instant crash after depth=on. Depth enable without ZF32 still unsafe. Drove L revert. |
| `20261113T174604Z-b7d34a00` (NX-2026-11-13-J) | Dual colour slots: park FRAME-tagged DkImage so `try_scanout` can `same_target(DISPFB@4480)` without relaxing base | QA PASS; `team.py` build exit 0 | **FEEDBACK_RECEIVED** — metric win / visual fail | NRO sha256 `ae7e389731502d17b185c7eb0381a8483c6f206ddac75f8278b9c4b0f35c8650`. `gpu_scanouts` ~60/+60f Confirmed; car missing/bad + BG still bad → ruled out as BG/car fix. Drove K. |
| `20261113T165045Z-4deff6bc` (NX-2026-11-13-I) | Diagnostic only: rate-limited `scanout-miss` reasons + `slm-dispfb` ≤64 SLM taps; rare `scanout-skip` | QA PASS; `team.py` build exit 0 | **FEEDBACK_RECEIVED** | NRO sha256 `057cef17864ee85b2eb2f33c455587da84bea79e806f021a8991c812e98e1446`. Miss table: all `same_target`; steady `sub=base` colour=0 vs want=4480; `gpu_scanouts` ends 4 / +60f often 0; `slm-dispfb` intermittent. Drove J. |
| `20261113T162527Z-c2546558` (NX-2026-11-13-H) | `Backend::scanout` try_scanout RC2 when `plan_merge` is single EN2 (`true,true`); SyncForDisplay+ComposeDisplay fallback unchanged | Packaged; SHA256SUMS | **FEEDBACK_RECEIVED** — **H FAILED** Confirmed | NRO sha256 `39fd2b6b6450a7f25b4624a2fc7bcfffc9ea034eae4e1a891c8bec757c38ecff`. Visual FAILED; `gpu_scanouts` only **4** total; still EN2-only c1 fbp=140 psm=1 rw=640 rh=224; present 640×448. Drove I diagnostics. |
| `20261113T160313Z-04491813` (NX-2026-11-13-G) | Revert F colour cover seed → clear-to-black; IMAGE/DISPFB diags; `gpudraw.off` A/B | Packaged; SHA256SUMS | **FEEDBACK_RECEIVED** (GPU-on only) | NRO sha256 `4fa06d7cfa5060df1ab2418092b51459979d530e3a36e5b0e2ee40d0fe357ecb`. **G Confirmed:** GPU-on incomplete A/B; EN2-only diag. Not soft GS (WritebackDk + BackendDk; `gs_gpu_draw`; `cpu_fallback=0`; `soft_ms=0`); BG still broken. `dispfb-diag`: `c0 en=0 \| c1 en=1 … \| en1=0 en2=1` → **RC2 only**; `gpu_scanouts=0` always. Drove H. |
| `20261113T154119Z-4c9607e7` (NX-2026-11-13-F) | Colour `cover_surface` seed from SLM (not clear-to-black) | Packaged | **FEEDBACK_RECEIVED** | Owner Confirmed **BG unchanged** (same static/void); E UI still OK. Seed cost, no gain → **F FAILED** for BG (Confirmed). Drove G. NRO sha256 `2222f1d8f978af2661e5f3bb657e382485d7c11c4d158d152722dcc9e4bbb4cb`. |
| `20261113T151350Z-05ab1863` (NX-2026-11-13-E) | 1024×512 tex slots + skip TME rejects (no white soft-fail) | Packaged | **FEEDBACK_RECEIVED** | Owner Confirmed **SCEA text / UI / thumbnails OK**; BG = horizontal static / black voids under OK UI. Drove F. NRO sha256 `53c63340d72d28ef2cd883ceda5ee9987ff17f8589b4c7b4b65db06b27608a0c`. |
| `20261113T045745Z-03fdd8f5` (NX-2026-11-13-D) | Colour flush before FRAME retarget abandon + CT16 pack on flush; remove magenta | `team.py` build exit 0 | **FEEDBACK_RECEIVED** | Owner Confirmed **real picture**; SCEA white bar; garbled title/menu text; menu grayscale; high `texture=` rejects. NRO sha256 `052d7a5ebede88aaeb47b8b2b7a55c5df76362176dba9dee5b4eaeeaaba10003`. Drove E. |
| `20261113T043823Z-7a22bf8c` (NX-2026-11-13-C) | Magenta solid present probe + wire `present_ms`/`present_w`/`present_h` | `team.py` build exit 0 | **FEEDBACK_RECEIVED** | Owner Confirmed **magenta on screen** → host present OK; prior black = compose content. NRO sha256 `5a531573e9b1c93f99cb4facbffec692838b7e0c4798e773d248243dede20c9f`. Magenta probe removed in D. |
| `20261113T040706Z-1adc3c8f` | NX-2026-11-13-B — depth self-test gated | QA PASS; build exit 0 | FEEDBACK_RECEIVED | Confirmed: A/X works; **NO VIDEO**; audio choppy secondary. Present path runs but present counters were 0 (instrumentation gap). NRO sha256 `c0e53c8e73eaaea1149a2f8c055f6338980effa459953d779290a5c7e0507dd0`. |
| `20261113T033321Z-bb045165` | NX-2026-11-13-A CT16 scanout | READY then FEEDBACK_RECEIVED | FEEDBACK_RECEIVED | Confirmed: colour self-test passed; abort at `[hw-dk] self-test: depth sprites`. NRO sha256 `ad63f9bcad0929496c1c69e85efbfff1f3ca2ac52feec32475109731a2a2bcde`. |

## This session

- Candidate N *(pending package)*: writer done — host build-ID OSD. After package: Album must show stamp; BG/car expectations unchanged vs M.
- Candidate M `20261113T192410Z-efa86b4b`: **FEEDBACK_RECEIVED** — `scanout-half` fired; BG visual **FAILED**; car-select black Confirmed with depth=off; no Album ID → drove N.
- Candidate L `20261113T185352Z-8ad1b26e`: **FEEDBACK_RECEIVED** — safe boot PASS; BG still wrong (`want_base=4480`); drove M.
- Candidate K `20261113T183237Z-ddc2c9be`: **FEEDBACK_RECEIVED** — **INSTANT CRASH FAILED** (depth=on); drove L.
- Candidate J `20261113T174604Z-b7d34a00`: **FEEDBACK_RECEIVED** — metric win (`gpu_scanouts` ~60/+60f); VISUAL FAIL (car/BG); drove K.
- Candidate I `20261113T165045Z-4deff6bc`: **FEEDBACK_RECEIVED** — miss table Confirmed (`same_target`/`sub=base`); drove J.
- Candidate H `20261113T162527Z-c2546558`: **FEEDBACK_RECEIVED** — **H FAILED** Confirmed (`gpu_scanouts=4`, no BG win; EN2-only); drove I.
- Candidate G `20261113T160313Z-04491813`: **FEEDBACK_RECEIVED** (GPU-on) — NRO sha256 `4fa06d7cfa5060df1ab2418092b51459979d530e3a36e5b0e2ee40d0fe357ecb`. **G Confirmed:** GPU-on incomplete A/B; EN2-only diag; `gpu_scanouts=0`; BG still broken; drove H.
- Candidate F `20261113T154119Z-4c9607e7`: **FEEDBACK_RECEIVED** — BG **FAILED** Confirmed (unchanged static/void); E UI OK; drove G.
- Candidate E `20261113T151350Z-05ab1863`: **FEEDBACK_RECEIVED** — UI text Confirmed OK; BG static/voids Confirmed (drove F).
- Candidate D `20261113T045745Z-03fdd8f5`: FEEDBACK_RECEIVED — picture Confirmed; white-bar / garbled text / grayscale Confirmed (drove E).
- Candidate C `20261113T043823Z-7a22bf8c`: FEEDBACK_RECEIVED — magenta Confirmed (host present OK).
- Prior B `20261113T040706Z-1adc3c8f`: FEEDBACK_RECEIVED (A/X, no video = compose content).

## Known export NRO (not this batch’s candidate)

`export/switch-gpu/gt4recomp.nro` ~65,190,085 bytes, SHA256 `577E6473FD277C249E814BED71B69984F550CF116AA51E2038EF626C38F8E552` — bytes Confirmed; hardware for that file Unknown for this session.
