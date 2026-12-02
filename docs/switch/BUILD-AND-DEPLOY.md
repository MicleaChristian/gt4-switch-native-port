# Switch build and deploy

## Toolchain (Confirmed)

- DevKitPro at `D:\devkitPro`.
- `aarch64-none-elf-g++` 16.1.0, libnx present.
- Make runs via MSYS bash under DevKitPro.
- Batch runner (`switch/tools/team/team.py`) must use **Windows CPython 3.12+**, not MSYS Python. Example:

```powershell
C:\Users\Miclea\AppData\Local\Programs\Python\Python312\python.exe switch\tools\team\team.py build --repo D:\gt4sr --jobs 4
```

## Full runtime inputs (Confirmed present)

- `private/switch-ee` — 329 generated cpp units + `core.elf`
- `private/switch-vu1-gen`
- `private/switch-vu1-runtime` (do not silently edit pins; batch regenerates a sibling capsule)
- `private/switch-ipu-runtime`

## Junction / prepare note (Confirmed)

`prepare_perf_runtime.py` requires `output.parent == (assets_root/private).resolve()`. When `--repo D:\gt4sr`, the runner resolves capsule and assets for `prepare()` but keeps the junction-relative `VU1_RUNTIME=../private/agent-team-vu1-*` for Make. Prior failure: batch `20261113T025017Z-6fa54489` FAILED with “Runtime capsule must be an ordinary immediate private child” under junction + MSYS Python.

## Short Make BUILD path (Confirmed tooling fix; rebuild pending)

Batch metadata stays under `private/agent-team/batches/<UTC-ID>/`. Make object/link output uses `BUILD=../private/atb/<8hex>` (batch trailing hex; path after `../` ≤25 characters) so the final g++ link line does not exceed MSYS ARG_MAX. Manifest fields: `make_build`, `build_objects`. After make, NRO/ELF are staged into `batch/build/` for validate/package. Prior failure: batch `20261113T031458Z-5d852ac3` compiled EE/VU/`writeback_dk.o` then FAILED at link with `aarch64-none-elf-g++: Argument list too long`.

## Known export NRO (Confirmed bytes; hardware Unknown)

- Path: `export/switch-gpu/gt4recomp.nro`
- Size: ~65,190,085 bytes
- SHA256: `577E6473FD277C249E814BED71B69984F550CF116AA51E2038EF626C38F8E552`
- Hardware results for this session: **Unknown** (owner tests only).

## SD deploy (Confirmed process; no new hardware claim)

Owner copies candidate `sd/gt4recomp.nro` and `sd/core.elf` beside their own USA v2.00 ISO. Do not distribute ISO or saves. Shaders are embedded. Controlled batches disable the legacy `export` Make recipe so an old NRO cannot be packaged by mistake.

## Notification (Confirmed submission semantics)

Successful build submits toast title **`GT4 candidate ready for Switch testing`**. Status may be `submitted_not_observed`; Focus Assist can hide delivery. `notify-test` exercises the path without claiming a build.
