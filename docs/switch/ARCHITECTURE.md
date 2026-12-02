# Switch port architecture (TASK-174)

Label: Confirmed / High confidence / Hypothesis / Unknown as marked.

## Origin and checkout (Confirmed)

- Working fork origin: `MicleaChristian/gt4-NX-staticrecomp`.
- Upstream (read-only reference for PC lineage): `moesuito/gt4-staticrecomp`.
- Active branch: `task/174-switch-nro-port` at HEAD `7f265e76` (batch NX-2026-11-13-A baseline).
- Short path junction: `D:\gt4sr` → `D:\Projects\Gt4 ercomp switch\gt4-staticrecomp` (Confirmed needed for space-free Make paths).

## Layers (High confidence)

- **Host / NRO:** `switch/source`, `switch/include`, libnx entry; deko3d present path under `native/platform/nx`.
- **GS (CoreGS on Switch):** MIT hardware GS in `native/hw_gs`, Switch backend `native/hw_gs/backend_dk` (WritebackDk / deko3d).
- **EE:** AArch64-translated units under `private/switch-ee` (generated C++ + `core.elf`); no JIT.
- **VU1:** AOT table/objects from `private/switch-vu1-gen` linked with a prepared runtime capsule (`private/switch-vu1-runtime` or batch-regenerated `private/agent-team-vu1-*`).
- **IPU:** `private/switch-ipu-runtime` with pinned donor/source hashes.

## Clean-room (Confirmed)

TASK-027 / Switch GS implementers never open PCSX2 sources, the `gt4recomp-gs` fork, debug dumps, or private PCSX2 tooling. Spec and MIT donor / public hardware docs only.

## Related docs

- Link recipe: `docs/switch/RUNTIME-LINK.md`
- Build/deploy: `docs/switch/BUILD-AND-DEPLOY.md`
- Team workflow: `docs/agent-team/WORKFLOW.md`
