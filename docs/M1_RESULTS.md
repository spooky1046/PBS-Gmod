# M1 results: build and load

2026-10-11. Module `gmcl_pbs_win64.dll` 0.1.0-m1 with Steam Audio 4.8.1, built with
MSVC 19.44 (VS 2022 Build Tools) from a clean build folder, no warnings.
Raw data: `reports/raw/m1_*`.

## Acceptance criteria (plan Part D, M1)

| Criterion | Result | Evidence |
|---|---|---|
| Toolchain installed only after your approval; reproducible build | **Pass**. Installed after your "yes install anything u need"; `tools/fetch-deps.ps1` (pinned, hash-checked) + `tools/build-module.ps1 -Clean` | build log |
| 64-bit client: architecture check passes, module loads, reports its version, unloads | **Pass**. `jit.arch = x64`, `util.IsBinaryModuleInstalled("pbs") = true`, version `0.1.0-m1`, Steam Audio 4.8.1 context created | `m1_noworkshop_b/m1_results.txt` |
| 20 consecutive map changes, no crash, < 20 MB growth | **Pass without workshop addons**: 21 loads, 0 failures, no crash. PBS adds about 10–20 MB (phonon.dll + context; single samples between −16 and +22 MB) that does not grow: memory over 20 changes rose 400 MB with PBS and 408 MB without it (GMod's own growth) | `m1_noworkshop_b`, `m1_control` |
| | **With your 444 addons**: crashed at the 5th map change (4 succeeded), in AMD's GPU library `amd_ags_x64.dll`. The same crash (same library, offset 0x1967 vs 0x1996) happened in audit pass 2, when the PBS module did not exist yet. A second crash was at startup in `tier0.dll`, identical to your crash from Oct 8, before PBS was loaded | crash dumps, `tools/minidump.mjs` |
| 32-bit client: clear message, no Lua errors | **Pass**. `bin\gmod.exe` (32-bit) prints: "Physically Based Sound needs the 64-bit Garry's Mod client. In Steam, start Garry's Mod with the 64-bit launch option. Normal game sound stays on." No Lua errors | `m1_32bit_console.log` |
| Steam Audio context created and released 100 times without leaks | **Pass**. 100 cycles on each of 21 loads (2,100 total), 0 failures, memory unchanged before/after | `m1_noworkshop_b` |

## Hypotheses

| ID | Status | Notes |
|---|---|---|
| H-01 | **Verified on the x86-64 beta branch** (your install has `BetaKey x86-64`). The public branch with the 64-bit launch option is still to be confirmed, e.g. on a friend's PC | `appmanifest_4000.acf` |
| H-18 | **Verified**: `phonon.dll` loads from `garrysmod/lua/bin` by full path (delay-load) and unloads with the module, 21 times in one session | |
| H-23 | **Verified**: GMod unloads and reloads client modules on every map change (the module's own open counter stays at 1 while the process-wide counter goes 1 → 21) | |

## Notes

- The root `GarrysMod\gmod.exe` is a launcher ("Version Selector") that starts
  `bin\win64\gmod.exe` or `bin\gmod.exe`; through Steam on your PC it starts the 64-bit one
  without asking.
- `BRANCH` and the `x86-64:` console line appear in both 32-bit and 64-bit runs, which
  confirms the plan's rule to check `jit.arch` instead.
- The map-change crash with your full addon set is worth knowing about on its own: it is in
  AMD's GPU services library, not in Lua or PBS. Updating the AMD driver is the usual first
  step if you see it while playing.
