# Every feature the owner asked for, and where it stands

This is the ledger of everything the owner requested between 2026-10-11 and 2026-12-22: features,
fixes, settings, preferences and decisions. It was built from all of the owner's messages in the
project chat and the answers they gave to the question lists (`docs/QUESTION_PLAN.md`,
`IMPLEMENTATION_PLAN.md`, `docs/QUESTIONS_ROUND8.md`, `docs/PBS2_PLAN.md`,
`docs/ROUND11_PLAN.md`, `docs/ROUND12_PLAN.md`), then checked against the code of 2.0.0-beta8.

**Status words**

| Status | Meaning |
|---|---|
| Done | In 2.0.0-beta8 and checked (the evidence column says how). |
| Partial | Some of it is in, or it is in but not yet confirmed where it needs the owner's ears or friends. |
| Open | Asked for, not built yet. |
| Replaced | An earlier version did it; PBS 2 does the same job another way (said how). |
| Dropped | The owner decided against it. |

"game" means an in-game test (`tools/run-ingame-test.ps1`), "offline" means the module's test
programs, "code" means the setting or function exists and is wired up. Setting names are console
variables; all of them are also in the settings window (F10).

## Summary

130 requests in sections 1 to 14: 108 Done, 17 Partial, 1 Open, 2 Replaced and
2 Dropped. Section 15 lists the owner's working preferences. The open and partial items that
matter most:

1. **Listening by the owner** on the PBS 2 betas: corner dullness, room wetness, the deafness feel,
   the vent level (sound from a room through a vent into the next room measured 20 dB quieter in
   one offline scene). Nothing can replace the owner's ears here.
2. **A real session with friends**: the friend's "no module" report, voice chat during deafness,
   a friend without the DLL, and the weakest friend PC's benchmark.
3. A **Max preset**: planned in round 11, not built. (Early reflections are built for beta10.)
4. **An A/B key picker in the menu**: built for beta9, not tried in the game yet.

See `docs/ROADMAP.md` for the plan.

---

## 1. The goal and the ground rules (2026-10-11)

| Request | When | Status | Evidence |
|---|---|---|---|
| A mod that **completely replaces GMod's sound system**, because vanilla is "almost mono" and hard to place. Physically based: sound through materials, distortion, reverb. | 10-11 first message | Done | The whole project: server relay plus client capture (`sv_relay.lua`, `cl_relay.lua`) feed the module's own engine (`module/src/engine`). |
| What bothers most: direction, distance, walls not blocking, no room feel (A.1: a, b, c, d) | 10-11 | Done | HRTF (`pbs_hrtf`), fitted distance (`distance.h`), occlusion (`acoustics/occlusion.h`), room reverb (`engine/room_reverb.h`). |
| "Distortion" means muffling through walls, echo and reverb, and hearing damage after blasts (A.4: a, b, d) | 10-11 | Done | Occlusion and thickness, room reverb, deafness (`cl_deafness.lua`). |
| Good audio "like CS2, but don't copy" | 10-11 | Done | Own design from research (`docs/RESEARCH_AND_REWRITE.md`). |
| UI, menus and music stay vanilla; 3D world sounds are replaced | 10-11 | Done | `sh_rules.lua` decides what is taken over. |
| Peer-to-peer listen server with friends, about 4 players, some NPCs, gunshots and explosions | 10-11 | Done | Relay only to PBS clients; others hear vanilla (`sv_relay.lua`). Multiplayer confirmed by the owner 2026-10-27. |
| No need to work on servers without the mod | 10-11 | Done | PBS runs only where the addon is on the server. |
| A binary DLL "as good as it can get, just like GWater" | 10-11 | Done | `gmcl_pbs_win64.dll` (`module/`). |
| Headphones and IEMs are the target; one HRTF for now | 10-11 | Done | Steam Audio default HRTF (`pbs_hrtf`). |
| Really nice settings for all of it | 10-11 | Done | Settings window, see section 12. |
| The owner mainly tests and does not code | 10-11 | Done | Plain-language notes with every drop; `AGENTS.md` working rules. |
| Grill the owner with questions and make a plan to review before starting | 10-11, repeated every round | Done | `docs/QUESTION_PLAN.md`, `IMPLEMENTATION_PLAN.md`, `docs/QUESTIONS_ROUND8.md`, `docs/PBS2_PLAN.md`, `docs/ROUND11_PLAN.md`, `docs/ROUND12_PLAN.md`. |
| The owner's 21-point correction list: 64-bit client via Steam launch options (no beta branch), sound audit first, net budgets, lifecycle, sound-file prefixes, limiter, A/B loudness match, ear ringing, NPC speech decision in M3, BSP geometry, units, Steam Audio threading, first-play loading, weapon bases, cache files, shutdown, performance in ms, **no engine hooks**, milestones M0-M6, v1 acceptance list. Mark claims verified or hypothesis. | 10-11 13:18 | Done | `IMPLEMENTATION_PLAN.md` v2 (approved 10-11 "Alr, you can start"); results in `docs/M0_COVERAGE_REPORT.md` and `docs/M1_RESULTS.md` to `docs/M5_RESULTS.md`. |
| Do research on GMod, APIs and sound physics | 10-11, 10-13 | Done | Doc links in `IMPLEMENTATION_PLAN.md` part E; `docs/RESEARCH_AND_REWRITE.md`. |
| Install any tools needed | 10-11 | Done | VS 2022 Build Tools, CMake, Node and Python are used (`docs/DEVELOPMENT.md`). |
| Name: "Physically Based Sound"; private release for now | 10-11 | Done | Addon folder `physically_based_sound`, code name `pbs`; releases are private zips. |
| Installer with **Full** (DLL and Lua) and **module-only** modes | 10-11 | Done | `installer/install.ps1`, `installer/README.txt`. |
| Folders or git? (git was recommended and used) | 10-11 | Done | This repository; now on GitHub. |
| Mostly Sandbox, but other gamemodes should work | 10-11 | Done | Ear ringing checked in game in TTT during drop 7 (project notes; the run output is local only). |
| No VRMod support needed | 10-11 | Dropped | Owner's answer. |
| Workshop maps are the main test maps; "use any map you need" | 10-11, 10-17 | Done | Tests run on gm_construct and workshop maps via `map=` in the test config. |
| The weakest friend PC (i7-6700K, 16 GB, GTX 1070) is the target for presets | 10-11 | Partial | `pbs_benchmark` exists (`cl_benchmark.lua`); the friend's benchmark file never came back. |

## 2. Sound engine and 3D audio

| Request | When | Status | Evidence |
|---|---|---|---|
| 3D direction, including above and below | 10-11 (M2) | Done | HRTF; owner: "I can tell direction a lot better even above and below" (10-11). |
| Distance that feels right | 10-11 | Done | Distance curve fitted to vanilla (`pbs_reference_m`, `pbs_level_compression`, `pbs_rolloff` on "auto"; `docs/M2_RESULTS.md`). The owner heard the emitter about 5 m further than vanilla in M2; the far fade was refitted afterwards. |
| Doppler | 10-11 | Done | `pbs_doppler`; owner: "The doppler effect works!" |
| Settings for stronger left/right and above/below | 10-11 | Done | `pbs_emphasis_side`, `pbs_emphasis_height`. |
| Sound broke a little when spawning many emitters and switching vanilla/PBS | 10-11 | Done | Gain ramps added in M2 fixes (commit "M2 fixes from the listening check"). |
| Air absorption, speed of sound | 10-11 plan, 10-12 Q20 | Done | `pbs_air_absorption`; `pbs_speed_of_sound` (1 = loud sounds further than 20 m, on by default). |
| Loudness-matched A/B compare with vanilla | 10-11 corrections | Done | `pbs_ab`, calibration `pbs_calibration_db` (measured with the loopback meter, `engine/loopback.h`). |
| A master limiter that is on by default | 10-11 corrections | Partial | Look-ahead limiter in `engine/limiter.cpp`, always on, ceiling -1 dBFS (`docs/M2_RESULTS.md`). The planned "limiter ceiling", output device and buffer size settings were not added. |
| The source-sound prefixes (`^ ) # @ < > * !`) handled correctly | 10-11 corrections | Done | `cl_sounds.lua`; vanilla checks in round 11 (stereo MP3 with `)` is positional). |
| No first-play delay; fall back to vanilla if a sound isn't ready | 10-11 corrections | Done | Small WAV/MP3/OGG decoded on first play, held weapon and pill sounds preloaded (`cl_sounds.lua`, `docs/M3_RESULTS.md`). |

## 3. Walls, materials and water

| Request | When | Status | Evidence |
|---|---|---|---|
| Sound through materials: muffled by material and wall thickness | 10-11 | Done | `acoustics/occlusion.h`, `cl_materials.lua` (`pbs_occlusion`, `pbs_occlusion_thickness`, `pbs_occlusion_samples`, `pbs_occlusion_floor`). gm_flatgrass 100 % and gm_construct 99.6 % trace agreement (`docs/M4_RESULTS.md`). |
| Everything that gets in the way blocks sound: doors, props, contraptions | 10-11 | Done | Moving brush entities and doors (`cl_map.lua`, `sv_doors.lua`). beta10: cars, props and contraptions by default (`pbs_objects`), offline tests only so far. |
| Materials editable | 10-11 corrections | Done | `data/pbs/materials.json` overrides (`cl_materials.lua`). |
| Everything muffled under water, including sounds from above; sounds in the water with you strongly muffled "like IRL" | 10-12 round 8 | Done | Game water check used for the listener and each sound (`docs/DROP8_NOTES.md`); GWater2 water too (`pbs_compat_gwater2`). |
| The water sound kept playing after leaving the water | 10-12 | Done | Engine-started client loops stay vanilla (commit "Engine-started client loops stay vanilla"). |
| Closed vehicles muffle outside sound | 10-11 plan | Done | `pbs_vehicle_muffle`. |

## 4. Corners, doorways and hallways

| Request | When | Status | Evidence |
|---|---|---|---|
| Sound must wrap around corners instead of dying and muffling at once; hallways bounced too much | 10-12 round 8 | Replaced | 0.7 added bending (`pbs_occlusion_bend`, answer "b": bending plus baked pathing on). PBS 2 replaced this with the sound map's travel through rooms and portals (`soundmap/propagation.h`). |
| A sound behind a corner also fills your room with reverb through the doorway | 10-12 Q4 "a" | Done | Neighbouring rooms' reverb heard from their doorways (`propagation.h`, `room_reverb.h`). |
| Complete rewrite so sound bends round corners and travels down hallways realistically; a gunshot one corner away is "almost as loud but duller" | 10-13 | Done | PBS 2 sound map plus portal-graph travel; turn losses capped per 90 degrees (`TurnLossCapDb` in `propagation.h`). Offline: a corner is 3 dB quieter (`docs/FEATURES.md`). |
| Grenades dropped sharply in volume round corners | 10-18 | Done | Turn cap in the corner bend, path wait at the start (round 9, `docs/DROP9_NOTES.md`). |
| The next room through a door was too quiet | 10-18 | Done | +3 dB for other rooms (`pbs_other_rooms`, 1 = default, up to 3). |
| Corners "sometimes good, sometimes a lot worse" | 10-18 | Partial | `pbs_why` added to diagnose; corner search reworked in round 11 (`pbs_corner_search`). Needs the owner's listening. |
| A grenade down a curved vent was mostly silent; an enclosed space should carry sound well | 10-27 round 11 | Done (offline) | Vents found by gap rescue and the duct model (`bake.h` step 1, `room_rays.h`), corner fixes in beta4. Open risk: one room-vent-room scene is 20 dB quieter than expected; check by ear. |
| Directions through a couple of walls came from the wrong side; "whatever is more realistic" | 10-27, 10-31 | Done | Energy-weighted direction over the ways a sound takes, detour cost, precedence (beta4, `docs/ROUND11_PLAN.md` stage 4). |
| Hallways should be one continuous space, not split several times | 10-27 | Done | "A hallway is one space" in beta4: corridor stretches share one acoustic space (`bake.h` step 7). |

## 5. Rooms, reverb and echo

| Request | When | Status | Evidence |
|---|---|---|---|
| Room reverb and outdoor echo from the real map | 10-11 | Done | PBS 2: one FDN reverb per room (`engine/room_reverb.h`); without a sound map, Steam Audio reverb (`acoustics/reflections.h`). Owner (10-18): reverb "actually quite nice". |
| Some sounds outside have their own recorded echo that overlaps; a little less echo; a strength option | 10-12 | Done | `pbs_reverb_recorded`, `pbs_reverb_level` (default 3 dB under physical). |
| On big maps the shot's echo cut out suddenly | 10-12, 10-27 | Done | Far echo from buildings, cliffs and the horizon (`acoustics/far_echo.h`, `pbs_far_echo`, `pbs_far_horizon`); endings fix in beta4 (recorded-echo tail gate). |
| Many sounds "echo and then just stop" | 10-27 round 11 | Done | Beta4 endings work (tail gate, room tails), `docs/ROUND11_PLAN.md` stage 3. |
| More ray bounces and checks for better sound, as optional quality settings | 10-27 | Done | Reverb measured with rays during the bake (`room_rays.h`, Accurate and Ultra); `pbs_reverb_rays`, `pbs_reverb_bounces` without a sound map. |
| Early reflections (the slap off nearby walls) as a setting: off, near sounds, all | 10-28 plan, answer to round 11 | Built, not heard yet | beta10: `pbs_early` 0/1/2 (Near sounds by default), `pbs_early_level`. Offline tests only. |
| Explosions indoors sounded wonky (too much echo) | 10-12 | Done | Very loud sounds feed the reverb less (`pbs_reverb_loud` 0.6). |

## 6. The sound map bake

| Request | When | Status | Evidence |
|---|---|---|---|
| Maps processed automatically with progress, cancel, delete cache and rescan options | 10-11 | Done | `pbs_map_auto`, `pbs_map_rescan`, `pbs_map_cancel`, `pbs_map_delete`; bake cancel and delete in the Map tab. |
| An extensive bake system, "like navmeshes but for sound", that prompts you on an unbaked map; research it | 10-13 | Done | Sound map (`soundmap/bake.h`, `sound_map.h`); prompt Bake now / Later / Never (`pbs_bake_prompt`). Research in `docs/PBS2_PLAN.md`. |
| Show a prompt (A); each player bakes their own (A); the bake may take its time | 10-17 | Done | Prompt as above; per-player bakes in `data/pbs/`; later sharing added (below). |
| Saved bakes lost door blocking after reloading the map | 10-27 round 10 | Done | Doors identified by map creation ID (`sv_doors.lua`), kBakeVersion 3; game: 73 doors linked after load. |
| Some big maps crash on load (gm_boreas) | 10-27 | Done (PBS part) | PBS froze it measuring huge prop models; fixed with a bounds check. The crash itself is GWater2 with the old AMD library on the owner's card (3 of 3 crashes with GWater2, 0 without). Whether to keep GWater2 is the owner's call. |
| "Smarter and nicer" baking: really accurate rooms, vents, big openings like hangar doors, big rooms open to the outside | 10-27 round 11 | Done | Roof cover keeps indoor air apart from open air, wide openings, gap rescue (`bake.h` steps 1-5); Accurate level. |
| Make the baking better and more advanced, with higher quality options | 11-02 round 12 | Done | Quality levels Fast, Normal, Accurate, Ultra (`pbs_bake_quality` 0-3). |
| Detect bigger sliding or lowering doors such as garage doors | 11-02 | Done | `soundmap/door_split.cpp`: shut doors split rooms; wide doors linked 92 to 201 of 298 on 9 maps (`docs/ROUND12_PLAN.md`, beta5 notes in the project history). |
| Check the owner's maps and search them online for big doors | 11-02 | Done | Survey of 95 maps and 606 wide doors (`reports/raw/r11b/big_doors.md`, local only). |
| Auto background bake as a setting; by default it asks | 11-02 | Done | `pbs_bake_auto`. Since beta10 on by default (the owner's answer of 2026-12-22): a quick bake a few seconds after spawning, then the chosen quality. Not tried in the game yet. |
| Best quality may take 5-10 minutes on a big map | 11-02 | Done | Ultra: gm_construct about 150 s in game (beta8). |
| Host bake sharing off by default, with separate send and receive options | 11-02 | Done | `pbs_bake_share_send` (host, server setting) and `pbs_bake_share_accept` (joiner), both 0; checked against the map (`sv_bakeshare.lua`). |
| 2-4 GB of RAM is fine, but every bake option shows an estimate (time, RAM) and a RAM warning | 11-02 | Done | "Estimates for this map" in the Map tab, orange over half the free memory (`cl_settings.lua`, `SoundMap.EstimateText` in `cl_soundmap.lua`); `pbs_bake_estimate`. Beta8 in game: Accurate shown 840 MB vs 970 MB peak, Ultra 2714 MB vs 2829 MB. |
| Ultra: fine cubes where they matter (adaptive) | 11-08 round 13 | Done | `soundmap/adaptive.h`; beta6-8. Beta8 made the fine pass run on gm_construct (kBakeVersion 8). |
| No stutter when a bake finishes or a saved one loads | 11-08 round 13 | Done | `soundmap/handover.h`: loading and preparing off the game thread; saved Ultra map loads in 0.72 s, worst frame 12.8 ms (beta8 game test). One 669 ms frame on gm_mallparking_plus stays unexplained. |
| Bake in its own process so the game stays smooth and safe | round 12 plan | Done | `pbs_baker.exe` (`bake_process.h`, `pbs_bake_process`). |
| A quality report and "bake again at a higher level" | round 12 plan | Done | `cl_soundmap.lua` quality report; button in the Map tab. |
| Show the rooms and doorways | PBS 2 plan | Done | `pbs_show_rooms`; unlinked doors in red. |

## 7. Doors

| Request | When | Status | Evidence |
|---|---|---|---|
| Doors open and shut the doorways they sit in (doors, sliding doors, windows, toggled walls) | PBS 2 | Done | `sv_doors.lua` and `SoundMap::LinkDoors`; offline: shut is 26 dB quieter; game: shut door -30 dB. |
| Paired narrow door leaves and garage/hangar doors | rounds 12-13 | Done | `DoorLeafAxes` and `GiveAway` in `door_split.cpp` (beta7). Some maps still have unlinked doors (mostly cabinets on Fazbear's Forgotten). |

## 8. Deafness, ear ringing and explosions

| Request | When | Status | Evidence |
|---|---|---|---|
| Ear ringing toggleable (bomb mods have their own) | 10-11 | Done | `pbs_ear_ringing`. |
| When ears ring, all other sound goes silent and slowly comes back | 10-12, 10-13 | Done | `cl_deafness.lua`: small blast 2 s silence and 5 s back, really close 4 s and 15 s (the owner's numbers); game: silent until 4 s, back at 20 s. |
| Deafness 100 % when a blast hurts you, and for close blasts that don't hurt, with settings | 10-13 | Done | `pbs_deafness` (close, not hurt); `pbs_deaf_silence`, `pbs_deaf_return`, `pbs_ring_tone`. |
| Voice chat goes silent too ("YES") | 10-13 | Partial | `pbs_deaf_voice` (`cl_voice.lua`, beta14): on top of each player's own volume, which the scoreboard still shows and sets. Never heard with a real friend. |
| Ringing stops on respawn, fading over half a second, with settings | 10-18 | Done | `pbs_deaf_respawn`, `pbs_deaf_respawn_fade` 0.5. |
| Loud explosions lost their strength: less bass and shockwave; hit harder than vanilla with the limiter kept; as many options as possible | 10-12 | Done | `pbs_blast_bass` (6 dB), `pbs_blast_thump`. |
| Blast mod explosions come from the blast's direction | 10-11 compat | Done | HBOMBS, GB4 and GB5 net messages wrapped (`sh_compat.lua`). |

## 9. Weapons, impacts, bullets and NPCs

| Request | When | Status | Evidence |
|---|---|---|---|
| Guns, explosions, footsteps, impacts, NPCs in v1 | 10-11 | Done | `sh_rules.lua`; NPC speech taken over with lip sync kept (`pbs_take_speech`, `docs/M3_RESULTS.md`). |
| Grenade beeps sounded right next to you | 10-12 | Done | Owned entities are no longer treated as held (drop 5). |
| Prop collisions with physics: a door blown or kicked into a wall heard down a hallway | 10-12 | Done | `sv_impacts.lua`, `pbs_impacts`. |
| Metal and heavy objects really loud, ringing longer, sharper or heavier | 10-12 | Done | Impact mass in the relay (protocol 2), metal and heavy tone (`docs/DROP6_NOTES.md`). |
| Bullets whoosh or crack past you; anyone the bullet passes except the shooter; physics-based crack and whizz; replace M9K's with an option, on by default | 10-12 | Done | `sv_nearmiss.lua`, `cl_nearmiss.lua`, `pbs_nearmiss`, `pbs_nearmiss_hear`, `pbs_compat_m9k_nearmiss` 1. |
| Guns louder in front of the barrel | 10-12 Q20 | Done | `pbs_muzzle`; since beta15 10 dB, and their echo stays as loud. |
| Bon and "the new" pill, melee weapons like chainsaws and some map sounds played right next to you | 10-27 round 10 | Done | Takeover fixes, `pbs_trace` to find bypassing sounds, Realistic Chainsaw handled; beta4 game test: pill and 3 nextbots, every step relayed. |
| Nosey's steps doubled; endless loops (elevators on gm_mallparking_plus) | 10-27 | Done | Loop watcher on the server, beta4 loop fix (vanilla does not loop 0x400 files); game: 0 copies left playing. |
| "Bon and Nosey still not fixed" (sounds next to you for Bon, doubled steps for Nosey, both NPCs and players); decompile them | 10-27 round 11 | Done | Beta4: they are Lua plus models, read from the workshop files with `tools/gma.py`; game test passed (beta4 and beta8). Owner's listening not yet reported. |

## 10. Real-life effects (round 8 list)

The owner said "all of these yeah" to the list in `docs/QUESTIONS_ROUND8.md` Q20 and asked whether
other real-life sound effects were missing.

| Effect | Status | Setting |
|---|---|---|
| Bending round corners | Replaced by PBS 2 travel | `pbs_occlusion_bend` (without a sound map) |
| Speed of sound on for far loud sounds | Done | `pbs_speed_of_sound` |
| Muzzle directivity | Done | `pbs_muzzle` |
| Wind when moving fast | Done | `pbs_wind` |
| Ground effect over grass and dirt | Done | `pbs_ground_effect` |
| Short deafness without damage | Done | `pbs_deafness` |
| People and NPCs block a little | Done | `pbs_body_block` |
| Far echoes off cliffs and buildings | Done | `pbs_far_echo`, `pbs_far_horizon` |

## 11. Addon compatibility

| Request | When | Status | Evidence |
|---|---|---|---|
| ARC9, M9K, MW Base, ArcCW (weapon bases) | 10-11 | Partial | MW Base reflection layers dropped for PBS players (`pbs_compat_mwbase`), M9K near-miss option, ArcCW via `sound.Play` capture. The owner probably has no ARC9 weapons (the audit found none). |
| GWater2 | 10-11 | Done | Submersion via GWater2 particles (`pbs_compat_gwater2`). |
| Glide (vehicles), from "check my add-ons more thoroughly" | 12-21 | Partial | beta10: its engines play through PBS at the engine's place on the car (`cl_glide.lua`, `pbs_compat_glide`). Not tried in the game yet. |
| Add-on sounds played straight from a file (ROUTINE, Combustible Lemon, Friday the 13th), from "check my add-ons more thoroughly" | 12-21 | Partial | beta12: `cl_files.lua`, `pbs_compat_files`. The `files` in-game test passes (after beta13); the add-ons themselves not tried yet. |
| Viewfinder's camcorder works on PBS sounds | 12-21 | Partial | beta12: the gamemode is asked before PBS takes a sound, player filters on PBS's output (`pbs_compat_filters`). The `lastword` in-game test passes (after beta13); the camcorder itself not tried yet. |
| Loops go through PBS on their first play | 12-21 | Done | beta12: `pbs_take_loops`, `cl_relay.lua`. The `loops` and `beta14` in-game tests pass. |
| Enhanced Proximity Voice Chat, so it works with PBS | 10-11, 10-12 ("A for now") | Partial | Voices made quieter by walls, water and vehicles (`pbs_compat_epvc`); beta14 does the same for every other 3D voice chat (`pbs_voice_walls`) and for Media Player's screens and radios (`pbs_media_walls`). Untested with a friend. |
| HBOMBS, Nuke Pack 4, Garry's Bombs 5, GWarheads, GMissiles, ActMod | 10-11 | Partial | HBOMBS/GB4/GB5 blasts from their direction (`sh_compat.lua`), GB5 checked in game; beta14: Nuke Pack 4 and GMissiles too, both checked in the game (each sound came from where the bomb went off); GWarheads not triggered by the test harness; ActMod partial (`docs/COMPAT_REPORT.md`). |
| NPCs or pills using DrGBase | 10-11 | Done | DrGBase checked in game (partials test), Bon/Nosey nextbots pass. |
| Work alongside ULX/ULib and the other addons that hook sounds | M0 finding | Done | PBS capture at ULib's `HOOK_LOW` so it runs last. |
| "Sound Muffling Effect" overlap: removed by the owner | 10-11 | Dropped | Owner removed that addon. |

## 12. Settings window and presets

| Request | When | Status | Evidence |
|---|---|---|---|
| Settings menu on F10 | 10-12 | Done | `pbs_menu_key` (default `KEY_F10`), `pbs_menu`. |
| A/B compare with a key you can turn on in the menu | 10-11 | Partial | "Compare" checkbox and, from beta9, a key picker next to it (`pbs_ab_key`, `cl_settings.lua`). Not tried in the game yet. |
| Options for ray and step counts, simpler physics and higher quality | 10-11 | Done | Occlusion samples, reverb rays and bounces, bake quality, feature toggles. |
| Cost shown with presets and in-depth settings | 10-11, 10-12 | Done | Every option has a cost tag and description (`OPTIONS` in `cl_settings.lua`); `pbs_benchmark` measures presets. |
| Every effect as an option with a description ("as many options for as much stuff") | 10-12 | Done | "Real life" tab and per-effect settings. |
| A new top preset is fine for the new effects (Q22 "b") | 10-12 | Partial | Presets are Light, Balanced, Detailed (`PRESETS` in `cl_settings.lua`). The "Max" preset planned in round 11 was not built; the Ultra bake level is the top quality. |
| A better settings menu | 10-13 | Done | Tabs, search, simple/advanced, presets, reset, live numbers, `pbs_help` (`cl_settings.lua`). |
| The menu flashed | 10-18 | Done | Fixed (commit "Fix the flashing settings window"). |
| "Make the settings a tiny bit better" with the new quality options | 10-27 | Done | Corner search, bake levels, estimates, quality report (beta4-5). |
| Debug view | 10-11 | Done | `pbs_debug` overlay (now about 0.1 ms a frame), `pbs_show_rooms`, `pbs_why`, `pbs_trace`. |

## 13. Performance

| Request | When | Status | Evidence |
|---|---|---|---|
| Report performance in milliseconds; calibrate on the dev PC and the weakest friend PC | 10-11 corrections | Partial | Perf test in ms (`cl_perf_test.lua`); friend PC data missing. |
| Heavy maps lagged even with PBS "disabled" (F9) | 10-13 | Done | "Off is really off" (`cl_active.lua`); F9 is only A/B. Fazbear's Forgotten busy scene: 0.7 on 35.5 ms a frame, beta1 11.6-13.1 ms. Owner (10-18): lag "better". |
| Code reviews and optimisations | 11-30 | Done | Beta8: 16 bugs fixed; starting a sound in another room 2167 to 73 us on gm_construct and 142.6 ms to 36 us on gm_boreas; PBS overhead 1.4 ms in a busy scene (was 2.3 ms in round 8). |
| Review everything built so far and improve it | 11-14 | Done | Rounds 13 and 14 reviews (beta6-8). |

## 14. Install, release and multiplayer

| Request | When | Status | Evidence |
|---|---|---|---|
| Make sure the installer works for friends | 10-19 | Partial | Installer finds the right GMod folder (Steam's app manifest first), writes `install_log.txt`; `pbs_status` and `pbs_players` show who can run PBS. A friend's retry was never reported. |
| A friend got "no module" when baking | 11-30 | Partial | The bake now says why the module didn't load (commit "Bake and load say why the module isn't there"). The cause on the friend's PC is unknown (likely the 32-bit client or no installer); needs the friend's `pbs_status`. |
| Small, frequent test drops | 10-11 | Done | 0.6.0-m6 to 2.0.0-beta8 (`docs/HISTORY.md`). |
| Put the project on GitHub, set it up so any AI can pick it up, document the plan and every requested feature | 12-21 | Done | This repository: `AGENTS.md`, `README.md`, `docs/`. |
| An honest page on how good PBS is | 12-21 | Done | `docs/STATUS.md`. |
| A real big overhaul of sound physics, baking and mod compatibility | 12-21 | Partial | `docs/ROUND15_PLAN.md` (its status is at the top); what is left is in `docs/BETA14_PLAN.md`. |
| Releases on GitHub | 12-21 | Open | The beta8 zip is rebuilt without the build folder's path in the DLL; it waits on the owner's choice of a private or public repository. |

## 15. How the owner wants work done

| Preference | Status | Where it is kept |
|---|---|---|
| Plan first, question the owner, build only after an explicit yes | Followed | `AGENTS.md` |
| Mark claims as verified (how) or hypothesis | Followed | `AGENTS.md`, every plan doc |
| Test with the real addon set; isolate with `-noworkshop` only | Followed | `docs/DEVELOPMENT.md` |
| No game tests while the owner is playing; ask first ("pause testing", "wait if you wanna test", "be careful about testing") | Followed | `AGENTS.md` |
| Tests leave settings, bake rates and bakes as they were | Followed | `AGENTS.md`, `docs/DEVELOPMENT.md` |
| Read and decompile workshop addons when needed, but never change them ("try not to f smth up") | Followed | `tools/gma.py` and friends; `AGENTS.md` |
| Use a team of agents when it helps | Followed | Rounds 11-14 ran parallel agents under shared build rules |
| Reviewer agents in rounds ("like a gauntlet loop") over plans, code and how real the sound is (12-22) | Followed | In rounds for beta14; what they found and how it was fixed is in the commits from 2026-12-22 on |
| Game tests allowed (12-22); the game may be in the background or minimised, but not while the owner plays | Followed | `tools/run-ingame-test.ps1 -Minimise` |

## Waiting on the owner

- Listening on beta15: how much walls, buildings and distance take, corners, next-room level, vents, room reverb, deafness feel, explosions indoors.
- Whether the four recommended answers in `docs/BETA14_PLAN.md`, as built in beta15, sound right to them.
- A session with friends: the "no module" friend's `pbs_status`, voice chat during deafness, a
  friend without the DLL, the weakest PC's `pbs_benchmark` file.
- Whether to keep GWater2 (it crashes gm_boreas on the owner's AMD card, without PBS involved).
- Whether to build the planned Max preset next (see `docs/ROADMAP.md`).
