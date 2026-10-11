# M4 results: walls, materials, occlusion and wall thickness

2026-10-12. Module 0.4.0-m4, addon 0.4.0-m4. Offline tests: `pbs_tests.exe` (76 checks). In-game
test: `pbs/tests/*_m4_test.lua`; raw data in `reports/raw/m4_*`.

| Run | Map | Addons |
|---|---|---|
| `m4_construct3` | gm_construct | none (`-noworkshop`) |
| `m4_flatgrass1` | gm_flatgrass | none |
| `m4_construct_workshop1` | gm_construct | your 444 |

## What M4 adds

- **The map is read from its BSP**: brush solids classified by CONTENTS (solid and window
  block, grates are mostly open, water is separate, clips and tool volumes are left out),
  displacements as terrain, static props from their collision hulls (props marked
  non-solid, like skybox trees and lights, are left out), and brush entities: walls such as
  `func_brush` are baked in, doors, trains and breakables follow their entity.
- **Occlusion**: for every playing sound, 16 rays from your ears to points on a small
  sphere around the sound (volumetric occlusion). The result eases in over about 60 ms, and
  a sound that starts behind a wall starts muffled (no loud first moment).
- **Wall thickness**: the line to the sound is traced through the solids; each wall it
  crosses loses sound by its material and thickness (6 dB more per doubling, the mass law),
  lows getting through better than highs. Two separate walls lose more than one wall of
  their combined thickness.
- **Materials**: Steam Audio's documented presets (generic, brick, concrete, ceramic, gravel,
  carpet, glass, plaster, wood, metal, rock) plus PBS estimates for foliage, flesh, plastic,
  sky and water, chosen from each texture's `$surfaceprop` (gm_construct: 187 of 194
  surfaces that way). Overridable in `garrysmod/data/pbs/materials.json`.
- **A floor**: a blocked sound always keeps a little (−15 dB lows, −22 dB mids, −30 dB highs at
  the default `pbs_occlusion_floor 1`). Until sound can find its way around corners (pathing,
  M5), this stands in for it, so a fight in the next room is muffled rather than gone.
- **Map window** `pbs_map`: progress, Cancel, Rescan, Delete files. A progress line shows at the
  top right while a map is processed. Processing starts by itself when a map loads.

**Change from the plan:** occlusion and transmission are traced against PBS's own brush
solids instead of Steam Audio's simulator. Both use the same closed brushes, results repeat
exactly, and doors move without rebuilding Steam Audio's scene. The Steam Audio scene is still
built from the same geometry (OBJ export below) and is what M5's reflections and pathing use.

## Acceptance criteria (plan Part D, M4)

| Criterion | Result | Evidence |
|---|---|---|
| CONTENTS classification and the OBJ export match the map on gm_construct and gm_flatgrass | **Pass**. Random lines across the map, PBS's solids against the game's own traces (world, static props, static brush entities): **gm_flatgrass 1500 of 1500 agree, gm_construct 1494 of 1500 (99.6 %)**, 99.9 % with your addons. The rest are lines coming up through terrain from below: Source's displacement collision is one-sided, PBS blocks both ways like real ground (counted separately in the last run). The OBJ written by Steam Audio, read back and converted to Source units, matches PBS's own bounds within 0.001 units (gm_construct 114,156 vertices) | `m4_*` traces, obj |
| Scale and coordinate tests pass | **Pass**. Offline: unit box clipping, hull planes, Source angle matrices (yaw 90 turns forward to the left, pitch 90 looks down), transform round trips. In game: the trace agreement above, and wall thickness (next row) | `pbs_tests.exe`, `m4_*` |
| Repeated identical setups give occlusion within ±0.02 | **Pass**: spread 0 over 10 repeats (a fixed sample pattern) | `m4_*` repeat |
| Opening and closing a door changes occlusion | **Pass** on both maps: a spawned `prop_door_rotating` between two points reads 0 (blocked) closed, 1 (clear) open, 0 closed again | `m4_*` door |
| Wall-thickness values are monotonic with thickness | **Pass** offline (2 to 128 units, every band). In game, PBS's thickness of real walls against the game's own measure (a trace out of the solid): **within 2 units on every wall measured** (56 of 56, 59 of 59, 55 of 55) | `pbs_tests.exe`, `m4_*` thickness |
| Map processing UI: progress, cancel, rescan, delete | **Pass**: cancel mid-way → cancelled; rescan → active again; delete removes this map's files | `m4_*` window |

Also measured:

- **Processing time**: gm_construct 0.05 s (2,100 brushes, 110 displacements, 46,932
  triangles), gm_flatgrass 0.02 s. Cost of 48 sounds at once: 1.6 to 1.8 ms per pass (worst
  2.7 ms) on the occlusion thread at about 37 passes per second, on your PC.
- **Sounds through the engine**: a sound placed behind a wall from where you stand reads
  occlusion 0; one in the open reads 1.
- No Lua errors from PBS in any run.

## Known gaps

- **Maps with compressed lumps** (LZMA, used by some ported maps) aren't read yet. They show
  "failed" in `pbs_map` and play without occlusion.
- **No cache yet**: stock maps take a fraction of a second, so it hasn't mattered. Large
  workshop maps with many props will tell (A15 cache is in M5).
- **Sound around corners** isn't simulated yet (M5 pathing); the floor stands in for it.
- **Water** volumes are read but not used yet (M6 underwater).
- Props without a physics mesh fall back to their bounding box.

## For you to test (test drop 4)

Everything below is on by default. `pbs_debug 1` now also shows the map and occlusion state.

1. On gm_construct, stand outside a building and run `pbs_emitter` while looking inside it
   (or have NPCs fight inside). Walk in and out of the doorway: the sound should get
   muffled behind walls and clear up when you can see it.
2. Compare with `pbs_occlusion 0` / `pbs_occlusion 1`.
3. If blocked sounds are too quiet or too loud, try `pbs_occlusion_floor 2` (more comes
   through) or `0.5` (less). Tell me which feels right.
4. Open a door between you and an emitter (`prop_door_rotating`, or a map door).
5. On one of your workshop maps, open `pbs_map` and tell me how long it took and whether it
   says ready or failed.
