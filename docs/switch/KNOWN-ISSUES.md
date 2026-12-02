# Switch known issues

## Build / tooling

| Issue | Status | Notes |
|---|---|---|
| Runtime capsule must be ordinary immediate `private` child | Confirmed failure | Batch `20261113T025017Z-6fa54489` FAILED under `D:\gt4sr` junction + MSYS Python. Fix: Windows CPython + resolve both capsule and assets_root for `prepare()`, keep junction-relative Make path. |
| MSYS Python for `team.py` | Confirmed hazard | Prefer Windows CPython 3.12+; runner rejects `msys2` / `cygwin` for build/preflight/status/acknowledge/finalize. `notify-test` stays usable. |
| Long `BUILD=` path exceeds MSYS ARG_MAX at link | Confirmed failure; tooling fixed | Batch `20261113T031458Z-5d852ac3` FAILED: `aarch64-none-elf-g++: Argument list too long` with `BUILD=../private/agent-team/batches/<long-id>/build` on ~500 `.o` files. Fix: `BUILD=../private/atb/<8hex>`; metadata stays in the long batch folder; NRO/ELF copied to `batch/build/` after make. Host rebuild still required. |
| Thin `gt4_switch_game_main` GC'd at link | Confirmed failure; linker flag needed | Batch `20261113T033321Z-bb045165` linked a valid NRO (~65 MiB) but validation failed: ELF kept only strong `T gt4_switch_game_main_frames` because `runtime_bridge` calls `_frames` and `-ffunction-sections`/`--gc-sections` dropped the thin wrapper. `__attribute__((used))` alone is insufficient (symbol still unreferenced for GNU ld GC). Fix: `switch/Makefile` `LDFLAGS` adds `-Wl,--undefined=gt4_switch_game_main`; validate still requires strong `T` for both and names GC/`--undefined` when main is missing. Relink required; `team.py finalize` packages an already-linked FAILED batch without a full make once symbols pass. |
| Legacy `export` copying stale NRO | Confirmed risk | Controlled batches overlay-disable `export`. |
| Default `team.py --jobs 4` left cores idle | Confirmed tooling | Prior default under-used CPU. NX-2026-11-13-C: `default_make_jobs()` = clamp(1..16, max(8, cpu_count-2)); progress also mirrored to `private/agent-team/BUILD-PROGRESS.txt` + `batch/progress.log` for backgrounded Cursor runs. |

## Performance / GS

| Issue | Status | Notes |
|---|---|---|
| A/X boots but NO VIDEO (candidate B) | Confirmed compose content; picture restored in D | B `20261113T040706Z-1adc3c8f`: no picture. C magenta → host present OK. D `20261113T045745Z-03fdd8f5`: owner Confirmed **real picture restored** (flush-before-abandon + CT16 pack). Hitch risk on FB swap remains. |
| SCEA white bar / garbled title text / menu grayscale (D) | Confirmed on D; **E win Confirmed** | Owner on D: solid white SCEA bar, garbled title/menu text, grayscale menus; high `texture=` rejects. E (1024×512 slots + skip TME white soft-fail): owner Confirmed **SCEA text / UI / thumbnails OK**. Packaged `20261113T151350Z-05ab1863` NRO sha256 `53c63340d72d28ef2cd883ceda5ee9987ff17f8589b4c7b4b65db06b27608a0c`. |
| Title/menu BG horizontal static / black voids under OK UI (E/F/G/H/I/J/L/M) | Confirmed on E; **F FAILED** for BG; **G Confirmed** GPU-on + EN2-only; **H FAILED** visually; **I FEEDBACK** measured miss; **J METRIC WIN / VISUAL FAIL**; **L FEEDBACK** safe boot + BG still wrong; **M FEEDBACK** half-scanout fired / BG still FAIL | Owner on E: UI OK; BG = horizontal static / black voids. F seed **FAILED** (do not retry). H: `gpu_scanouts` only **4**. **I** miss `sub=base` 0 vs 4480. **J** dual-slot metric win; BG/car still bad. **L** (`20261113T185352Z-8ad1b26e`): depth=off boot PASS; still `want_base=4480` vs `colour1 base=0` → drove **M**. **M** (`20261113T192410Z-efa86b4b`): `scanout-half` **Confirmed fired**; World Circuits Album still static/void — **metric PASS ≠ visual BG PASS**. |
| Car select car missing/bad (J/L/M) | Confirmed visual FAIL without depth; Confirmed on M Album | J stderr: `depth=off`, `depth_unavailable` climbs. **K** depth-on → **instant crash**. **L/M** keep depth=off. **M Album:** 203825/203846 solid black; 203850 Ford Ka 2D UI only, 3D car/BG black. Do **not** re-enable `depth_available=true` without a safe path. |
| Album missing build/candidate ID (pre-N) | Confirmed gap on M; fix in N | M Album 203738–203850 had no on-screen build ID → ambiguous across candidates. **N:** host present stamps `NX-2026-11-13-N <8hex>` (top-left). Album must show stamp after N packages. |
| A/X hard crash at depth GPU self-test | Confirmed abort on A; gated in B; K ZF32 skip kept; L/M/N depth=off | Prior `20261113T033321Z-bb045165`: stderr ends at `[hw-dk] self-test: depth sprites`. Gate B: `depth_available=false`. **K:** `depth_available=true` + ZF32 skip → **instant crash Confirmed FAILED**. **L/M/N:** `depth_available=false`; ZF32 flush skip retained; no depth sprite self-test. |
| K GPU-local depth enable | Confirmed FAILED — instant crash | Packaged `20261113T183237Z-ddc2c9be`. Owner: instant crash after depth=on. gs-deko: no clear one-line cover/clear/depth bind cause → **REVERT** (batch L). |
| DISPFB half-buffer inside tall FRAME (M) | Mechanism Confirmed; visual BG FAILED | L Confirmed: `want_base=4480` = `FootprintBlocks(10,448)` above FRAME@0. M: `scanout-half y_off=448` fired; BG still wrong. Do not treat as BG fix. |
| CT16 DISPFB forces CPU compose | Hypothesis (prior batch A) | `try_scanout` accepts CT16/CT16S when `same_target` matches; left as-is in B/C/D/E. Hardware effect still Unknown. |
| `gs_cpu_draw_ms` dominant | Confirmed in 2026-11-12 logs | Separate from compose; not attacked in NX-2026-11-13-A/B/C/D/E. |
| Sustained 0.5 FPS claim | Not supported by instrumented logs | Journal anecdotal for older WaitIdle/tex-cache path; current heavy floor ~3.89 FPS in those captures. |

## Notifications

| Issue | Status | Notes |
|---|---|---|
| Toast not always visible | Confirmed semantics | `submitted_not_observed`; Focus Assist may hide. |

## Hardware results

Any playability / FPS / visual correctness for untested candidates: **Unknown**.
