# M5 results: reverb, sound around corners, moving geometry, cache

2026-10-12. Module 0.5.0-m5, addon 0.5.0-m5. Offline tests: `pbs_tests.exe` (117 checks, 0
failed). In-game tests: `pbs/tests/*_m5_test.lua` (reverb, props, pathing),
`*_m5life_test.lua` (map changes, cancel, disconnect and quit during bakes) and
`*_impact_test.lua` (your test drop 4 feedback, reverb spots); raw data in `reports/raw/m5*` and
`reports/raw/impact*`. All on gm_construct with your 444 addons unless noted.

## What M5 adds

- **Room reverb and outdoor echo** (`pbs_reverb`, on). Steam Audio simulates the reflections of
  the space around you from the map's walls and materials, six times a second, with 4096 rays
  and 64 bounces. The result is a 2 s response: the first second is convolved as is (echoes
  stay echoes), the rest is a smooth tail. Every sound feeds it; a far sound feeds it less (it
  falls off half as fast as the direct sound), and a sound behind a wall feeds it through the
  wall.
- **Moving geometry in the reverb**: doors, trains, elevators and breakable walls follow their
  entity, as they already did for occlusion in M4.
- **Props and contraptions** (`pbs_props`, experimental, off): physics props about 1.2 m
  across or bigger (bounding radius 24 units), up to 96 at once, block and reflect sound, and
  move with the prop.
- **Sound around corners** (`pbs_pathing`, experimental, off): a sound behind a wall is also
  heard along its shortest way around, from the direction it arrives from (the doorway), with
  the highs it loses bending around edges. This needs the paths baked once per area: 160 x 160 m
  tiles around you, baked in the background by a helper program (`pbs_baker.exe`, next to the
  module) and saved, so the next visit loads in about a millisecond.
- **Reverb spots** (`pbs_reverb_spots`, experimental, off): where loud sounds happen (shots,
  explosions, hard impacts) more than 8 m from you, the reflections are also simulated from
  there, at up to two places at once. A shot in a hall then carries the hall's reverb even
  when you stand outside it. Sounds starting within 4 m of a spot use it; a spot ends 4 s
  after the last sound near it.
- **Cache files** for baked areas, in `garrysmod/data/pbs/cache`, checked against the map's
  checksum, the settings and the Steam Audio version, and written so a crash or a full disk
  never leaves a broken file in place.

From your test drop 4 feedback:

- **Grenade beeps came from your head.** Sounds of what you hold are placed at your eyes so
  your own gun doesn't swing around with the weapon model; that rule also caught everything
  you own, like a grenade you threw. Now only you, your weapons, view model and hands count.
  In game, with a grenade you own 500 units away: its beeps play at the grenade (0 units from
  it, 502 from your eyes), while your held weapon stays at your eyes.
- **Physics impacts are as loud as they were hard** (`pbs_impacts`, on). Vanilla plays every
  prop's impact at the same sound level, scaled only by speed. Now the energy of the hit
  (mass and closing speed) decides: 10 dB more sound level for every tenfold energy above a
  25 kg crate dropped from 60 cm (150 J), so a heavy hit carries further; lighter hits are
  quieter up close, by 12 dB at most.
- **First plays of a sound no longer fall back to vanilla** when the sound arrived from the
  server together with its name: it was being preloaded slowly in the background, so the first
  play missed it. Small files are now decoded on the spot: in the second impact run, all 37
  impact and grenade sounds played through PBS, against 14 of 38 that fell back to vanilla in the first run.

## Acceptance criteria (plan Part D, M5)

| Criterion | Result | Evidence |
|---|---|---|
| Shared listener reverb: offline decay time for reference rooms within ±25 % of a Sabine estimate | **Pass**: six box rooms from 90 to 2400 m³, absorption 0.10 to 0.25, including two with the in-game settings: **−7 % to −13 %** | `pbs_tests.exe` "room reverb against Sabine" |
| Per-source reverb, pathing, and props/contraptions behind "experimental" flags until they pass their own tests | **Pass**: all three are off by default (`pbs_reverb_spots`, `pbs_pathing`, `pbs_props`) and pass their own tests below | |
| Doors as moving geometry | **Pass**: doors and brush entities were in occlusion from M4 (closed 0, open 1); in the reverb, a turned and moved room object gives the same decay as the room itself (1.48 s), moving it away removes its reverb (−54 dB) | `pbs_tests.exe` "moving objects", `m4_*` door |
| Cache: the A15 tests pass, plus change map mid-bake, disconnect mid-bake, cancel a scan, and shut down with sounds playing | **Pass**. Offline: a cache reads back identical; one for another map, other settings or a flipped byte is refused; an interrupted write or a full disk leaves the previous file intact. In game: 21 map loads with 7 map changes during a bake, a cancel and restart, and a disconnect during a bake with sounds playing: the game was still running and responding, no crash files. Quitting during a bake: the game closed by itself in 4 s, no baker left running | `pbs_tests.exe` "cache files", `m5life_disconnect2`, `m5life_quit1` |

Their own tests for the experimental features:

| Feature | Result | Evidence |
|---|---|---|
| Pathing | Offline (two rooms joined by a doorway): the sound in the other room arrives from the doorway (direction 1.00 towards it), its loudness follows PBS's distance model over the path's length (0.314 against 0.290), the bend takes highs, not lows. In game, indoors: **15 of 16** sounds hidden behind walls have a path, **13** arrive from another direction than straight through the wall. A 160 m tile bakes in 5 to 14 s (4,187 to 5,942 probes); the cache loads in 1 ms | `pbs_tests.exe`, `m5_construct11`, `m5_construct12` |
| Props | A wall of a prop between you and a sound: blocked 0, moved away: clear 1; the reverb counted the props as objects | `m5_construct12` props |
| Reverb spots | Offline (a quiet room beside a hard hall, joined by a doorway): from the quiet room, a click at the shot's place rings on with the hall, **20 to 43 dB** more late reverb (0.3 to 1 s) than the quiet room's own; standing in the hall, the spot and the shared reverb agree within 0.4 dB (no jump between them). In the engine, end to end: **49 dB** more late reverb with spots. In game: ten loud shots 30 m away made **one spot**, which was gone 7 s after the last shot; simulations took at most 19 ms with it | `pbs_tests.exe` "reverb spots", `impact2` |

Also measured (your PC):

- **Reverb cost**: 23 to 32 ms per simulation indoors, 7 to 8 ms outdoors, six per second on a
  background thread (Embree ray tracing, 2.5 times faster than Steam Audio's own). Each reverb
  spot adds about 10 ms per simulation (offline, 17 to 27 ms). The audio thread only convolves.
- **Pathing**: updates 15 times a second on the same background thread; bakes run in their own
  process at below-normal priority.
- **Reverb in game**: indoors, the reverb 0.5 to 1 s after a click is 12 to 13 dB below the
  click's first 50 ms; outdoors it is 30 dB below by then and gone after 1 s (except near
  buildings).
- **Memory** over 21 map loads with bakes: rose 467 MB, about what GMod itself grows over map
  changes (408 MB over 20 changes without PBS in M1's control run).
- **Impacts** (`impact1`): a 1 kg can at 8 m/s stays at its vanilla level, 12 dB quieter up close;
  a 30 kg crate at 23 m/s goes from level 75 to 92; a 50 kg door at 24 m/s to 95, at 38 m/s to 99;
  a 250 kg fridge at 24 m/s to 102. At level 95 a sound keeps full loudness out to 25 m
  instead of 6 m, and is heard almost twice as far. Every impact sound but one was matched to
  its collision (32 of 33, then 32 of 32 in `impact2`).
- No Lua errors from PBS in any run.

## Changes from the plan

- **Pathing is baked in tiles around you, not for the whole map.** gm_construct at 3 m spacing
  would need about 300,000 probes; at 10 m, 27,000 already made Steam Audio end the game. A
  tile allows up to 8,000 probes, spacing widens if it needs more.
- **Bakes run in a separate program.** Cancelling a bake inside the game (map change, quit)
  crashed Steam Audio's own bake threads. The baker is ended instead, which can't touch the
  game. `pbs_baker.exe` has to sit next to the module (the installer in M6 will put it there).
- **Moving objects are rebuilt in place in the reverb scene** rather than moved as instances:
  turned instances reflected wrongly with Embree.
- **Per-source reverb became reverb spots**: up to two places, chosen from where loud sounds
  happen, rather than one simulation per sound. Gunfire comes in bursts from one place, so the
  first shot makes the spot and the following ones use it, and the cost stays fixed.

## Known gaps

- Maps with compressed lumps (some ported maps) are still not read.
- Pathing needs a few seconds of baking when you enter a new area for the first time; until
  then blocked sounds use the M4 floor. Outdoors, with nothing to go around, it does nothing.
- In a side room, a reverb spot's hall reverb varies between simulations when little of the
  hall is reachable through the doorway (Steam Audio traces 4096 rays; few get through).
- Impacts of clientside physics (gibs, shells, ragdolls of NPCs killed on your side) keep their
  vanilla loudness; only server-side props are measured.
- Missing-DLL and joining-client fallbacks still wait for a second real player (M3 gap).

## For you to test (test drop 5)

It's installed. On by default: reverb, the grenade fix, impacts. `pbs_debug 1` shows the reverb
(and reverb spots), pathing and voices.

1. **Grenades**: throw a frag grenade and listen to the beeps; they should come from the
   grenade.
2. **Impacts**: spawn a heavy prop (a fridge, a door, a dumpster), pick it up with the physics
   gun and throw it at a wall, then do the same from far down a hallway or across the map.
   Compare `pbs_impacts 0` and `pbs_impacts 1`.
3. **Reverb**: walk from outdoors into the big building on gm_construct and talk or shoot.
   Compare `pbs_reverb 0` and `pbs_reverb 1`; `pbs_reverb_level` (default 1) if it's too much
   or too little.
4. **Experimental, one at a time**:
   - `pbs_reverb_spots 1`: spawn NPCs fighting inside the building, step outside: their shots
     should keep the building's reverb.
   - `pbs_pathing 1`: the first time in an area it bakes for 5 to 15 s (`pbs_map` shows it).
     Then sounds behind a wall should come from the doorway or around the corner.
   - `pbs_props 1`: crates and barrels between you and a sound should muffle it.

Tell me what sounds wrong or too strong, and whether the experimental ones are worth keeping.
