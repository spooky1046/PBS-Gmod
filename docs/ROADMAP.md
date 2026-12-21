# Roadmap

What is open after 2.0.0-beta8 (December 2026) and the plan for what comes next. Each item says
what it is, why it matters, where to look and how to tell it is done. Items marked [H] are
hypotheses that need checking first; the rest were measured or read in the code.

Before starting any of this, read "How a round of work goes" at the end: the owner approves the
plan first.

## 1. Bugs and risks

| # | What | Why it matters | Where | Done when |
|---|---|---|---|---|
| 1.1 | Sound from a room through a vent into the next room came out about 20 dB quieter than expected in one offline scene (round 12). | Vents were one of the owner's main corner complaints ("a grenade down a curved vent: no sound"). | Duct model in `soundmap/room_rays.cpp`, travel in `soundmap/propagation.cpp`; the duct scenes in `pbs_soundmap_tests rooms`. | The scene's level is explained or fixed, and the owner hears a vent carry sound. |
| 1.2 | One 669 ms frame near the end of a bake on gm_mallparking_plus stayed unexplained (round 12-13). The hand-over work moved off the game thread since. | A hitch like that is what the owner notices most. | `soundmap/handover.cpp`, `cl_soundmap.lua` (the `pbs_soundmap_done` and load hooks). The `soundmap` in-game test logs the 5 slowest frames. | A bake on gm_mallparking_plus shows no frame over 50 ms in the in-game test. |
| 1.3 | The bake memory estimate is a little low: beta8 in game showed 840 MB for an Accurate bake that peaked at 970 MB, and 2714 MB for Ultra against 2829 MB. | The owner asked for estimates and RAM warnings on every bake; friends have 16 GB. | `BakeRates` in `soundmap/bake_process.h` and its copy in `cl_soundmap.lua` (`TestUltraEstimateRates` keeps them equal); `pbs_soundmap_tests ultra <bsp> estimate`. | Shown estimates within about 10 % of the measured peak on gm_construct and one big map. |
| 1.4 | Some doors don't link to a doorway: on Fazbear's Forgotten mostly cabinets and closets, but about 8 real doors; on gm_boreas Ultra links 109 doors against 113 at Accurate. | An unlinked door doesn't block sound when shut. | `soundmap/door_split.cpp`, `SoundMap::LinkDoors`; `pbs_soundmap_tests ultra <bsp> doors` lists the doors only one level links; `pbs_show_rooms` shows unlinked doors in red. | The real doors link at every quality level. |
| 1.5 | The `soundmap` in-game test's travel check reads `wayDb` from `pbs.VoiceEnergy`, which is the old Steam Audio path effect; it always reads -120 with a sound map (since beta4). | The check looks like a failure and tests nothing. | `lua/pbs/tests/cl_soundmap_test.lua` (the "travel" result). | The test reads the sound map's ways and reports their level. |
| 1.6 | `make-release.ps1` zips with `Compress-Archive`, which made 20.1 MiB at beta8, over the 20 MiB the owner's project chat accepts. Python's `zipfile` at deflate level 9 made 19.9 MiB. | Releases must reach friends. | `tools/make-release.ps1` (the last lines). | The script makes the smaller zip with forward-slash paths and the installer still works from it. |
| 1.7 | Two old compiler warnings (C4456: a local shadowing another) in `engine/engine.cpp` and `tests/bake_process_tests.h`. | Noise that hides new warnings. | The two lines the build prints. | A clean build. |

## 2. Needs the owner or friends

| # | What | Why | How |
|---|---|---|---|
| 2.1 | Listening on beta8: corners, the next room's level, vents, room reverb, the deafness feel, explosions indoors, Bon and Nosey. | Tuning by ear (PBS 2 plan milestone 7) never happened after the big beta4-8 changes. | Ask the owner for a short listening list like `docs/LISTENING_CHECK_M2.md`, with what to compare (F9 for A/B). |
| 2.2 | The friend who got "no module" when baking. | Friends must be able to use PBS. The bake now shows the real reason. | Ask for the friend's `pbs_status` output and `install_log.txt` (likely the 32-bit client or a missing install [H]). |
| 2.3 | A real session with friends: voice chat going silent during deafness, a friend without the DLL, bake sharing. | Built and tested alone, never heard by a second player. | Owner plus one or two friends; host types `pbs_players`. |
| 2.4 | The weakest friend PC's benchmark (i7-6700K, GTX 1070, 16 GB). | Presets were meant to be calibrated on it. | The friend runs `pbs_benchmark` and sends `garrysmod/data/pbs/benchmark_*.txt`. |
| 2.5 | GWater2: keep or remove. | It crashes gm_boreas on load on the owner's AMD card, with or without PBS. | The owner's decision. Never remove it for them. |
| 2.6 | Choose the next round from section 3. | The owner decides direction. | A short question list with recommendations. |

## 3. Improvements (planned or asked for, not built)

| # | What | Background | Where it would go |
|---|---|---|---|
| 3.1 | **Early reflections on baked maps**: the first bounces off nearby walls from their real direction, as a setting (Off, Near sounds, All). | Planned in `docs/ROUND11_PLAN.md` stages 6 and 8 and in `docs/PBS2_PLAN.md` milestone 8; not built. On baked maps the room reverb has no early slap. | Rays from the listener on the occlusion worker; a few taps per voice in the engine; a new option in `cl_settings.lua`. |
| 3.2 | **Max preset** that turns everything up, with each preset's cost shown after `pbs_benchmark`. | Planned in `docs/ROUND11_PLAN.md` stage 8; the owner allowed a new top preset (round 8, Q22). Presets today: Light, Balanced, Detailed. | `PRESETS` in `cl_settings.lua`; `cl_benchmark.lua`. |
| 3.3 | **A/B key picker** in the menu. | The owner asked for a key you can turn on in the menu (2026-10-11); today the A/B checkbox is there but the key needs `bind <key> "toggle pbs_ab"`. | Quick tab in `cl_settings.lua`, like `pbs_menu_key`. |
| 3.4 | Audio settings from the first plan: limiter ceiling, output device, buffer size. | `IMPLEMENTATION_PLAN.md` A17; only the volume and HRTF switches exist. | `engine/limiter.h`, `cl_engine.lua`, `cl_settings.lua`. |
| 3.5 | The remaining partial addons: GWarheads, GMissiles (the harness couldn't set them off), ActMod, Nuke Pack 4 (uses `surface.PlaySound`, which is unspatialised). | The owner's compatibility list (`docs/COMPAT_REPORT.md`). | `sh_compat.lua`; read the addons' Lua with `tools/gma_grep.py`. |
| 3.6 | Decide what to do with the pre-PBS 2 experimental features on maps without a sound map: baked pathing (`pbs_pathing`, on), props (`pbs_props`, off), reverb spots (`pbs_reverb_spots`, off). With a sound map they are replaced (`Reflections::SetSoundMapMode`). | Less code to maintain; pathing still bakes its own cache on unbaked maps [H: check how often it runs now]. | `cl_map.lua`, `acoustics/reflections_pathing.cpp`, `acoustics/bake_job.h`. |
| 3.7 | Fresh map measurements: Fazbear's Forgotten was not re-baked offline since beta4 (its BSP is inside a workshop `.gma`). | Numbers in the notes are old for that map. | `tools/gma.py extract`, then `pbs_soundmap_tests ultra <bsp> <level>`. |

## 4. Ideas for later

- A choice of HRTF profiles (`IMPLEMENTATION_PLAN.md`: "default profile first, picker later").
- Loops and vehicles, map ambience, radio and streams (the first plan's "later" list).
- Real 3D voice chat would need engine hooks, which the owner ruled out; the voice chat adapter
  only sets loudness and muffling.

## How a round of work goes

This is how the owner likes it, and how rounds 8 to 14 ran:

1. **Collect** the owner's list (problems, ideas) and read this roadmap, `docs/REQUESTED_FEATURES.md`
   and the latest results.
2. **Question** the owner: short questions with options and a recommended pick, one-word answers
   possible. Questions about sound should say what the player will hear.
3. **Plan** in a `docs/ROUNDnn_PLAN.md`: stages, what each fixes, how it will be tested, which
   release it goes in; claims marked verified or [H]. **Wait for an explicit yes.**
4. **Build** with offline tests for every change. Bigger rounds used parallel agents with written
   build rules: each owns its files, builds in its own folder (`-BuildDir`), never commits; one
   lead bumps versions and commits.
5. **Review** the change (a second look for bugs and speed), fix what it finds.
6. **Test in game only after the owner's go**, never while they play; restore their settings and
   bakes afterwards.
7. **Release**: version bump, `tools/make-release.ps1`, short notes in plain language with what to
   listen for. Update `docs/REQUESTED_FEATURES.md` and this roadmap.
