# History

How PBS got to 2.0.0-beta15, and the lessons that shaped it. Dates are 2026. The detailed plans
and results of each step are in `docs/` (see `docs/README.md`); the commit log has the rest.

## The start: a plan, then milestones M0 to M5 (October 11-12)

The owner asked for a mod that completely replaces GMod's sound, which is "almost mono" and hard
to place, with physically based sound: reverb, muffling through materials, distortion. They asked
to be questioned first and to review a plan before any work.

- A question list (`docs/QUESTION_PLAN.md`) and the first plan, then the owner's 21-point
  correction list, led to `IMPLEMENTATION_PLAN.md` v2: a Lua capture layer plus a C++ module with
  Steam Audio and its own audio output, no engine hooks, 64-bit client, milestones riskiest first.
  Approved the same day.
- **M0**: a Lua-only audit of every way GMod plays sounds, on the owner's real addon set
  (`docs/M0_COVERAGE_REPORT.md`). It found that ULib replaces the hook system and that stops never
  reach the sound hook.
- **M1**: an empty module loads and unloads cleanly across map changes (`docs/M1_RESULTS.md`).
- **M2**: the audio engine with HRTF, distance fitted to vanilla, air absorption, doppler, speed of
  sound and a limiter (`docs/M2_RESULTS.md`). The owner: direction "a lot better, even above and
  below", "the doppler effect works".
- **M3**: the takeover. Server relay, client capture, voice stealing, OGG decoding, NPC speech
  taken over with a quiet vanilla copy so lip sync keeps working (`docs/M3_RESULTS.md`).
- **M4**: PBS's own map reading and occlusion with wall thickness per material
  (`docs/M4_RESULTS.md`; 99.6 to 100 % agreement with the game's traces).
- **M5**: Steam Audio room reverb, moving geometry, experimental pathing baked in a separate
  process (Steam Audio's bake cancel crashed), cache files (`docs/M5_RESULTS.md`).

## Test drops 6 to 8 (0.6.0 to 0.7.0, October 12-13)

- **Drop 6** (`docs/DROP6_NOTES.md`): the F10 settings window, heavier impacts for metal and heavy
  objects, less reverb on sounds with their own recorded echo, water and vehicle muffling, ear
  ringing, the installer.
- **Drop 7** (`docs/DROP7_NOTES.md`, `docs/COMPAT_REPORT.md`): addon adapters (MW Base, bomb packs,
  GWater2), loops that kept playing after their entity was removed, the benchmark.
- **Round 8 and drop 8** (`docs/QUESTIONS_ROUND8.md`, `docs/DROP8_NOTES.md`): the owner's problem
  list (corners, echo cut-outs, deafness, bullets, voice chat, real-life effects). Added far echo,
  blast bass and thump, deafness, bullet crack and whizz, wind, body blocking, ground effect,
  muzzle directivity, the voice chat adapter, corner bending without baking.

## Why PBS 2 was a rewrite (October 13)

After drop 8 the owner reported that sound still died round corners and in hallways, and that a
heavy map stayed laggy even with PBS "disabled". They asked for research and a big rework.
`docs/RESEARCH_AND_REWRITE.md` found the causes:

- The reverb send was multiplied by the line of sight, so a blocked sound lost its room as well.
  The listener-centric reverb also had no direction (measured -0.4 dB left/right).
- "Disabled" was the A/B switch, which only mutes. Hooks ran while off, the debug overlay cost
  about 7 ms a frame, and the reflections held a lock during mesh rebuilds (65-75 ms stalls).

The owner also asked for an extensive bake, "like navmeshes but for sound", with a prompt on
unbaked maps. `docs/PBS2_PLAN.md` designed the sound map: voxelised air, rooms by watershed,
portals, a portal-graph search at runtime, a reverb per room heard from its doorways, Steam Audio
kept for HRTF.

## 2.0 betas (October 18 to December 23)

| Version | Date | What it brought | Key numbers |
|---|---|---|---|
| 2.0.0-beta1 (drop 9) | 10-18 | Sound map bake, travel through rooms and portals, room reverbs, doors, deafness with silence, new settings menu, off really off (`docs/DROP9_NOTES.md`, `docs/FEATURES.md`). Round 9 polish after the owner's listening. | Fazbear's Forgotten busy scene: 35.5 ms a frame in 0.7, 11.6-13.1 ms in beta1. |
| 2.0.0-beta2 | 10-19 | Installer for friends: version check between DLL and addon, finds the right GMod folder, `pbs_status`, `pbs_players`; doors after loading a saved bake. | |
| 2.0.0-beta3 | 10-27 | Round 10: endless loops (elevators), doors after a reload (map creation IDs), pills and chainsaw sounds next to you, `pbs_trace`, PBS answers the sound hook last, gm_boreas no longer freezes. | Pill test: 0 copies left playing. |
| 2.0.0-beta4 | 11-01 | Round 11 (`docs/ROUND11_PLAN.md`): Bon and Nosey (a loop flag vanilla ignores), corners, sound endings, directions through walls, hallways as one space. | 298 offline checks. |
| 2.0.0-beta5 | 11-08 | Round 12 (`docs/ROUND12_PLAN.md`): big doors (garage, hangar), accurate rooms, reverb measured with rays, ducts, quality levels with estimates and RAM warnings, bake in `pbs_baker.exe`, auto bake setting, bake sharing, compressed files. | gm_construct Accurate 54 to 38 s; wide doors linked 92 to 201 of 298 on 9 maps. |
| 2.0.0-beta6 | 11-23 | Round 13: Ultra with adaptive cubes, no stutter when a bake finishes (loading off the game thread), review fixes. | |
| 2.0.0-beta7 | 11-24 | Paired narrow door leaves (elevators), small sealed pockets left out, better Ultra estimate. | gm_boreas sealed rooms 35 to 3. |
| (fix) | 11-30 | A friend got "no module" when baking: the bake now says why the module didn't load. | |
| 2.0.0-beta8 | 12-14 | Round 14 reviews: 16 bugs (Ultra's fine pass never ran on gm_construct, NaN could silence voices, dropped stop commands, crafted bake files, relay id reuse) and speed-ups. | Starting a sound in another room 2167 to 73 us (gm_construct), 142.6 ms to 36 us (gm_boreas); Ultra peak 4.9 to 2.8 GB; PBS overhead 1.4 ms in a busy scene (2.3 ms in round 8). |
| 2.0.0-beta10 | 12-22 | Round 15, first part of the overhaul (`docs/ROUND15_PLAN.md`, `docs/BETA10_NOTES.md`; there was no beta9): early reflections, cars and props blocking sound, Glide's engines through PBS, new maps baking by themselves; LVS and WAC fixes, the A/B key, better bakes (bake version 11). Offline tests only. | 554 offline checks. 97 workshop maps baked offline: Fast median 0.8 s, 86 under 20 s. Early reflections: at most 0.6 ms of a 5.33 ms audio block. |
| 2.0.0-beta11 | 12-22 | Replaces beta10, whose first bounces could click loudly (Steam Audio's buffers were not cleared). Doors part the room they stand in whatever other way leads round it, rows of doors link, an honest door count (bake version 12; `docs/BETA11_NOTES.md`). Offline tests only. | 559 offline checks. cinema_theatron links 11 of 11 doors (6 before), gm_cloak 100 of 151 (87); bake times unchanged. |
| 2.0.0-beta12 | 12-22 | Rest of the baking plan (small cubes round buildings on big maps at every level, the emptiness round a map left out, less memory; bake version 13) and add-ons: sounds played straight from a file, Viewfinder's camcorder and the game's player filters, loops taken over once their file is read (`docs/BETA12_NOTES.md`). The Lua checker now finds unknown names. Offline tests only. | 573 offline checks. gm_boreas Normal 34 to 17-unit cubes, 25 to 31 s; de_school2 Ultra 798 to 622 MB. |
| 2.0.0-beta13 | 12-22 | Sounds at an entity's feet no longer step through the floor to a listener below (an old bug, found while testing the next part); walls and floors carry sound (plan P3, `docs/BETA13_NOTES.md`). Offline tests only. | 585 offline checks. Steps upstairs heard as if there were no floor: 4442 of 5257 places on three real maps before, 17 now. A look at the walls takes 0.2 to 0.4 ms there. |
| 2.0.0-beta14 | 12-23 | The first game tests since beta8, and reviewers in rounds over beta13 and each fix since (`docs/BETA14_NOTES.md`). Fixed: sounds on grass were muffled (beta13), bakes that stood still (since beta5), noises on your roof came in through it, loops around comparing with the normal game. New: the reverb built anew, halls whose treble dies with the air, ways round buildings, voice chat and Media Player behind walls, nukes from where they went off. | 222 + 432 checks. In the game (gm_construct, bots): loops, voices, nukes, walls. Unevenness of the reverb's tones over seven rooms 6.8-11.6 dB before, 6.4-7.6 now (a perfect one 5.6). |
| 2.0.0-beta15 | 12-23 | How loud things are (`docs/BETA14_PLAN.md`, part 2; `docs/BETA15_NOTES.md`): walls block speech and steps by their weight, buildings and hills block, guns get quieter with distance and point somewhere, far sounds in a hall are more of the hall, the room next to yours answers a sound in yours. | 223 + 501 checks. A voice next door behind 3 cm of wood 16 dB quieter, steps behind a house 21, a gun there 10. Walks past houses on four real maps: sounds jump more rarely than before (29 of 8945 steps of 10 cm over 6 dB, 41 with beta14's rules). |

## Lessons worth keeping

- **A test that fails now and then is a bug until proven otherwise.** beta10's loud click showed up
  as one echo check failing in some runs; it had shipped as "all passed".
- **Measure before believing.** Several "bugs" were test artefacts: bassy test sounds hid
  direction (round 8 strafing), the loopback recorder hears all game audio, PowerShell's exit code
  said "1" for a finished test.
- **Not every crash is PBS.** Map-change crashes in `amd_ags_x64.dll` happened without PBS and
  in crash dumps from before PBS existed. The gm_boreas crash on load was GWater2 with an old AMD
  library on the owner's card (3 of 3 with GWater2, 0 without).
- **The owner's addon set matters.** ULib's hook system, 13 other addons hooking sounds, pill
  packs with sounds in model events: test on the real set, isolate with `-noworkshop` only.
- **Off must be off**, and the game thread must stay cheap: every big frame-time problem came from
  work on the game thread (debug overlay, locks, the way search before round 14).
- **Vanilla is the reference.** Before changing how PBS treats a sound, check what the game itself
  does (round 11 vanilla checks: loop flags, same sound twice, stereo files).
- **Usage limits stop long jobs.** Big rounds ran as parallel agents under shared build rules;
  back up work in progress before a limit hits.
