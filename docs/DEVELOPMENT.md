# Development guide

How to build PBS, run every test, test in the game and make a release. Read `AGENTS.md` first for
the working rules. All commands run from the repository root in PowerShell unless said otherwise.

## 1. Requirements

| Tool | Why |
|---|---|
| Windows 10 or 11, x64 | The module is a 64-bit Windows DLL (`module/CMakeLists.txt` refuses 32-bit). |
| Visual Studio 2022 or its Build Tools, with "Desktop development with C++" (MSVC x64) | Compiler. `tools/build-module.ps1` finds it with `vswhere` and uses the CMake that ships with it (or `cmake` on PATH). |
| Windows PowerShell 5.1 | All scripts in `tools/` and `installer/`. |
| Node.js | `tools/luacheck` (Lua syntax and globals check), `tools/minidump.mjs`, `tools/audit/report.mjs`, the distance fit scripts. |
| Python 3 | Workshop and map tools (`tools/gma.py` and friends). Python on Windows writes CRLF unless told otherwise; the repo wants LF (`.gitattributes`). |
| Garry's Mod (64-bit client) | Only for in-game tests and dev installs. Default path: `C:\Program Files (x86)\Steam\steamapps\common\GarrysMod` (every script takes `-GModRoot`). |

## 2. First-time setup

```powershell
powershell -File tools/fetch-deps.ps1
```

`tools/fetch-deps.ps1` downloads pinned versions and checks each against a SHA-256 hash (or a git
commit) before copying it into `module/third_party/`:

| Dependency | Version | In git? |
|---|---|---|
| Steam Audio SDK (headers, `lib/windows-x64/phonon.dll`, `phonon.lib`, `THIRDPARTY.md`) | 4.8.1 | Headers and `THIRDPARTY.md` yes; the libraries no (`.gitignore`), so this script must run once after cloning. |
| miniaudio (`miniaudio.h`, `LICENSE`) | 0.11.25 | Yes |
| stb_vorbis (`extras/stb_vorbis.c`, OGG decoding) | 1.22, as shipped with miniaudio 0.11.25 | Yes |
| Facepunch gmod-module-base (headers) | commit `e0156e5f96cd0bad8eed738f0d20e2c9a14b2a0d` | Yes |

Each dependency is only fetched when it is missing; `-Force` fetches everything again.

## 3. Building

```powershell
powershell -File tools/build-module.ps1                      # RelWithDebInfo into module/build
powershell -File tools/build-module.ps1 -Config Release      # or Debug
powershell -File tools/build-module.ps1 -Clean               # delete the build folder first
powershell -File tools/build-module.ps1 -BuildDir build-mine # another folder (e.g. while a game test uses module/build)
```

Outputs in `module/<BuildDir>/<Config>/`:

| File | What |
|---|---|
| `gmcl_pbs_win64.dll` | The module GMod loads (`require( "pbs" )`). |
| `pbs_baker.exe` | Runs sound map bakes (and the old pathing bake) in their own process. |
| `pbs_tests.exe` | Offline tests: engine, distance, geometry, occlusion, reverb, cache files, endings. |
| `pbs_soundmap_tests.exe` | Offline tests: the sound map bake, rooms, doors, travel, Ultra, file format, hand-over. |
| `phonon.dll` | Copied next to the programs; they need it beside them. |

Notes from `module/CMakeLists.txt`:

- C++20, static MSVC runtime, 64-bit only.
- The shipped build is **RelWithDebInfo**, with `/Ob1` replaced by `/Ob2` (full inlining as in
  Release; round 14 measured the way search 1.8x to 3x faster) while keeping PDBs.
- `PBS_ADDON_LUA_DIR` is compiled into the sound map tests so `TestUltraEstimateRates` can read the
  estimate constants in `cl_soundmap.lua` and compare them with `bake_process.h`.
- The engine, geometry, acoustics and sound map code build as the static library `pbs_engine`, so
  the tests run exactly the code the DLL runs.

**AddressSanitizer build:** `powershell -File tools/build-asan.ps1 [-Target pbs_soundmap_tests] [-Run <args>]`
builds the offline tests with ASan into `module/build-asan` and can run one, for example the
session replay `life <bsp>`.

Two warnings (C4456, a shadowed local in `engine.cpp` and in `bake_process_tests.h`) are old and
known. Anything else is new.

## 4. Offline tests

Run both programs with no arguments for the full suites. Each prints `N checks, M failed` and
returns 0 only when nothing failed. In December 2026 (beta15): `pbs_tests` 223 checks,
`pbs_soundmap_tests` 501 checks. One after the other they take about six minutes;
`powershell -File tools/run-tests.ps1` runs them side by side in under a minute.

A new sound map test has to be listed in `kTests` (end of `module/tests/soundmap_tests.cpp`): a mode such
as `outside` calls its tests itself, so it can pass there and still be missing from the full run. The
number of checks tells.

```powershell
module/build/RelWithDebInfo/pbs_tests.exe [outDir]     # outDir: where its WAV files go
module/build/RelWithDebInfo/pbs_soundmap_tests.exe
```

`pbs_tests.exe --loopback` checks the loopback meter on the real output device.

`pbs_soundmap_tests.exe` modes (from `main` at the end of `module/tests/soundmap_tests.cpp`):

| Mode | What it does |
|---|---|
| (none) | Every sound map check, and how long each test took. |
| `part <k> <n>` | Every n-th test from the k-th on (0 first), so that n copies share the work, but those with a tight time limit. `tools/run-tests.ps1` does this. |
| `alone` | The tests with a tight time limit (now: what 64 bouncing sounds cost). They want the PC to themselves. |
| `bake` | Only the bake tests: scenes, doors, big doors, skybox, ladder, file checks. |
| `rooms` | Only the round 12 room tests: roof cover, wide openings, areaportals, vents, layers, seeds. |
| `corners` | Only the corner search tests (round 11). |
| `directions` | Only the one-direction-per-sound tests (round 11). |
| `engine` | Only the engine test that plays through a sound map. |
| `early` | Only the first bounces off the walls (beta10). |
| `objects` | Only cars, props and contraptions that block sound (beta10). |
| `walls` | Only walls and floors that carry sound, and sounds that touch them (beta13). With a map, `walls <bsp> [voxel]`: every room's walls, and what a noise on the floor or roof right above gets through (in sight, through, round corners, by the openings). |
| `review` | One check for each mistake the review of beta13 found: layered walls, ways that ran through a roof, terrain, two doorways, switches without a click, reverbs that give way, the string round what stands in the open. |
| `walls <bsp> [voxel]` | A real map: what a look at the walls costs, and how many steps on the floors above are in plain hearing. |
| `round <bsp> [voxel]` | A real map: how often a way round what stands in the open is found (from each end, and as you walk), and what a search costs. |
| `answers` | Only the rooms next to yours that answer a sound in yours (beta15). |
| `answers <bsp> [voxel]` | A real map: how often and how loud a room answers, and what finding out costs. |
| `blocks` | Only what walls take from quiet and loud sounds, and steps on the floor above (beta15). |
| `outside` | Only what buildings, trees, cars and roofs out in the open take from a sound, and doorways that cost what they did (beta15). |
| `outside <bsp> [voxel]` | A real map: what buildings and hills take from sounds 10 to 40 m off outside, against until beta14, and what finding the way round costs. |
| `farther` | Only how loud far sounds are and what the room takes of them (beta15). |
| `handover` | Only the hand-over test (round 13). |
| `ultra` | Only the Ultra tests (`ultra_tests.h`, including `TestUltraEstimateRates`). |
| `map <bsp> [voxel]` | Bake a real map from its BSP file with its own seeds and report rooms, portals and times (default voxel 24). |
| `ultra <bsp> <level> [list]` | Bake a real map at a level: `fast`, `normal`, `accurate`, `preview`, `ultra`, `ultra@N`; or `doors` (Accurate against Ultra, the doors only one links), `doors12`, `estimate` (the estimate job's count and Ultra's predicted sizes). `list` also prints rooms without a doorway. |
| `ultra <bsp> memory` | Every level in `pbs_baker.exe`, as in the game: the memory shown before the bake against its peak. |
| `format <bsp> [voxel]` | File layouts, read and write times, grid memory, then a bake in `pbs_baker.exe` with its peak memory against the estimate. |
| `frametime <bsp> [voxel] [threads]` | A stand-in game's frame times while a map bakes in the game process and in `pbs_baker.exe`. |
| `handover <bsp> [voxel] [rays]` | How long the game thread is held when a bake or a saved file becomes the map in use. |
| `contention [seconds]` | Whether the bake worker can hold up the game thread through their shared lock when every core is busy. |
| `life <bsp> [rounds] [seconds]` | Replays whole game sessions (map built, baked, sounds, doors, deafness, shutdown) over and over. Use it with the ASan build. |

**Offline map bakes:** `powershell -File tools/bake-map-offline.ps1 -Bsp <file.bsp>[,<file2.bsp>] [-Voxel 24] [-TimeoutMinutes 15]`
runs the `map` mode on BSP files without the game. Workshop maps are inside `.gma` files: extract
the BSP into a scratch folder first with `tools/gma.py` (section 8), and delete big extracts after.

## 5. Lua check

```powershell
cd tools/luacheck
npm install      # once
node check.mjs   # 83 files, 0 errors
```

Match the surrounding GMod Lua style (tabs, `!` and `!=` as GMod allows, spaces inside parentheses).

## 6. Dev install into the game

```powershell
powershell -File tools/install-dev.ps1              # copy the addon and the DLLs into GMod
powershell -File tools/install-dev.ps1 -Uninstall   # remove them
```

It copies `addon/physically_based_sound` into `garrysmod/addons/` (a copy, not a link: a link once
let the game delete the repository's files) and `gmcl_pbs_win64.dll`, `phonon.dll` and
`pbs_baker.exe` into `garrysmod/lua/bin/`. The game must be closed; it locks the DLLs. Parameters:
`-GModRoot`, `-Config`, `-Uninstall`.

## 7. In-game tests

**Only with the owner's go, never while they play, and only when `gmod.exe` is not running.**

```powershell
powershell -File tools/run-ingame-test.ps1 -Name soundmap -Session my_session -Config @{ level = 2; shots = 3 }
```

What the harness does (`tools/run-ingame-test.ps1`): installs the dev build, writes
`garrysmod/data/pbs_test/<name>.json` from `-Config`, starts the 64-bit client through Steam as a
2-slot listen server on `-Map` (default `gm_construct`), samples memory every 5 s, waits for
`<name>_done.txt` (the test quits the game itself), copies `<name>_results.txt`, `console.log`,
`memory.csv` and `lifecycle.txt` to `reports/raw/<session>/`, and removes the config so normal play
is untouched. It puts `client.vdf`, `server.vdf` and `config.cfg` back when it is done.

The game may run behind other windows: it is started with `fps_max_nofocus 0`, so it doesn't slow
down there, and it stays silent (the player's `snd_mute_losefocus`; PBS still measures each sound's
level). `-Minimise` minimises it once PBS runs. `memory.csv` says at each sample whether it was in
front. Only frame times (`perf`) need it in front and nothing else running.

Parameters: `-Name` (required), `-Config`, `-Map`, `-GModRoot`, `-TimeoutMinutes` (20), `-Session`,
`-NoWorkshop`, `-ExtraArgs`, `-Minimise`, `-NoInstall` (test what is installed now), `-AfterDone kill|watch-alive|watch-exit`.

Tests live in `addon/physically_based_sound/lua/pbs/tests/` as `cl_<name>_test.lua` and
`sv_<name>_test.lua`. Each runs only when its `data/pbs_test/<name>.json` exists. Workshop maps
can't be the start map: pass `map` in the config and `sv_changelevel_test.lua` switches to it from
gm_construct.

| Test | Config keys | What it checks |
|---|---|---|
| `soundmap` | `level`, `load`, `map`, `shots`, `wideDoor` | Bakes the map (at `level`), reports rooms, portals, time, memory against the shown estimate and frame times; `load` loads the saved bake instead. |
| `pill` | `map`, `nextbots`, `pills`, `seconds` | Pill and nextbot footsteps: every step relayed, none left playing (Bon, Nosey). |
| `loops` | `loop`, `sound` | How many copies of a looping sound play through PBS (elevator loops). |
| `mover` | `inputs`, `map`, `sound`, `target` | Moves a map entity (`inputs` as `{input, seconds}` pairs) and checks its sound stops (gm_mallparking_plus elevator). |
| `perf` | `fresh`, `map`, `mode` (`full`, `bare`, `disabled`, `ab`), `nodebug`, `nowrap` | Frame time with PBS on, without PBS, off, and on A/B, in a busy scene. |
| `mapswitch` | `checkEvery`, `debugMap`, `heapcheck`, `maps`, `pbs` (`full`, `module`, `bare`), `rounds`, `seconds` | Map changes with sounds playing; optional heap checks. |
| `vanilla` |  | Vanilla behaviour measured from the game's own output (loop points, channel rules, stereo files). |
| `echo` |  | Follows a gunshot's echo for 5 s (round 8 echo cut-out). |
| `strafe` |  | Direction while moving sideways (round 8). |
| `impact` |  | Physics and grenade sounds: where and how loud. |
| `removal` |  | What happens to an entity's sound when it is removed, vanilla against PBS. |
| `round8` |  | Bullet near-miss sounds and the voice chat adapter. |
| `adapters` |  | Bomb pack blasts and MW Base layers in play. |
| `lastword` |  | PBS gets sounds another addon's hook answered `true` for (LVS), with that addon's changes; a mute still mutes. |
| `files` |  | beta12's addon sounds: files played with the `3d` flag and their stand-in channel, the gamemode asked once per sound, the game's player filter on PBS, a loop taken over once its file is read. |
| `walls` | `map`, `spots` | beta13: noises and steps on the floor above and in the room next door, with walls carrying sound off and on (needs a bake of this version). |
| `beta14` | `map` | Loops that go to the game and back when you compare, voice chat through a wall (a bot), nukes from their direction. |
| `beta15` | `map`, `only`, `spots` | How loud things are, each setting off and on: a noise next door, behind a building, a gun 6 to 90 m off, a bot's gun pointing at you and away, a walk past a building, and what 48 sounds cost. |
| `partials` |  | The partially supported addons set off in game. |
| `compat` | `dump` | Server-side survey of installed addon Lua for the compatibility list. |
| `drop6` | `maxWaves`, `only` | Settings window, presets and the drop 6 features. |
| `m1` to `m5`, `m2ab`, `m5life` | see each file | The milestone acceptance tests of the 0.x versions (load and unload, audio pipeline, A/B loudness, relay and lifecycle, geometry, reverb and pathing). |
| `maps` |  | Lists every map the game can load, with sizes. |
| `changelevel` | `map` | Helper: switches from gm_construct to a workshop map. |

**Leave the game as you found it.** The harness restores the settings; back up
`garrysmod/data/pbs/bake_rates.txt`, the installed addon and any saved bake under `garrysmod/data/pbs/` that a test
replaces, and restore them afterwards. The owner keeps `pbs_enable 0`.

Known noise: the owner's addon set prints Lua errors from other addons in every run (5 at beta8,
none from PBS). Perf runs vary by about 1.5 ms between runs and are worse when the PC is in use.
A first run's "exit 1" in PowerShell can be just `$LASTEXITCODE`; `lifecycle.txt` says whether
the test finished.

`tools/without-gwater2.ps1 -Run { ... }` runs a script block with GWater2's module set aside and
always puts it back (used to show the gm_boreas crash is GWater2's). `tools/run-m1-test.ps1` is the
old M1 load test.

## 8. Other tools

| Tool | What it does |
|---|---|
| `tools/gma.py index\|extract` | Reads workshop addons (`.gma` and LZMA `.bin`) without the game; `index` writes an addon index, `extract` unpacks one into a folder you name. |
| `tools/gma_search.py` | Searches that index by title or file name. |
| `tools/gma_grep.py` | Greps the Lua of every workshop addon without extracting. |
| `tools/addon_audio_survey.py` | Counts how every workshop addon plays sound: routes PBS takes, routes it misses, and what can get in its way. `--show <json> <route>` lists the addons. |
| `tools/map_sweep.py` | Bakes every workshop map offline (one scratch copy at a time, low priority, waits while the game runs) and notes rooms, doors, time and memory. |
| `tools/mdl_events.py` | Lists a model's animation sound events (sounds that play without Lua). |
| `tools/bsp_lumps.py` | Sizes of the BSP lumps PBS reads, per map. |
| `tools/minidump.mjs <file.dmp>` | Prints a crash dump's exception, faulting module and the modules on its stack. |
| `tools/fit-distance.mjs`, `tools/fit-vanilla.mjs` | Fit the distance model and loudness trim to vanilla readings from the `m2ab` test. |
| `tools/audit/run-audit.ps1`, `tools/audit/report.mjs` | The M0 sound coverage audit (uses the `audit/pbs_audit` addon) and its report. |

Reading the owner's workshop folder is allowed; never change it. Extract only into a scratch folder.

## 9. Releases

1. Bump the version (all must agree):
   - `PBS.VERSION` in `addon/physically_based_sound/lua/autorun/pbs_init.lua`
   - `PBS_VERSION` in `module/src/version.h`
   - `kBakeVersion` in `module/src/soundmap/bake_process.h` if bake output changed (old bakes then
     ask to rebake; add a comment saying why)
   - `kFormatVersion` in `module/src/soundmap/sound_map.h` if the file payload layout changed
   - `N.VERSION` in `addon/physically_based_sound/lua/pbs/sh_protocol.lua` if the network messages changed
2. Build and run all tests (sections 3 to 5).
3. `powershell -File tools/make-release.ps1 [-Config RelWithDebInfo]`

`make-release.ps1` checks that the two version strings match, then builds
`dist/PhysicallyBasedSound-<version>/` with `Install.bat`, `install.ps1`, `README.txt` (CRLF), the
addon, `bin/` (`gmcl_pbs_win64.dll`, `pbs_baker.exe`, `phonon.dll`), `licenses/`, `version.txt` and
`SHA256SUMS.txt` (the installer checks every file against it), and zips it.

**Zip size:** releases are shared through a chat that takes files up to 20 MiB. The script zips
with Python's `zipfile` at deflate level 9 and forward-slash paths (19.9 MiB at beta8), and falls
back to `Compress-Archive` (20.1 MiB at beta8) when Python can't run.

**GitHub releases:** the repository is `spooky1046/PBS-Gmod`. Each release is a tag
`v<version>` with the zip attached and short notes on what changed and what to listen for.

**The player installer** (`installer/Install.bat`, `installer/install.ps1`, `installer/README.txt`):
Full install (host or solo), module only (joining a host who has the full install), or uninstall.
It finds GMod through Steam's `appmanifest_4000.acf` first, checks the files against
`SHA256SUMS.txt`, unblocks them, and writes `install_log.txt`.

## 10. Console variables and commands

Generated from the addon's `CreateClientConVar`, `CreateConVar` and `concommand.Add` calls
(test-only files left out). "client" settings are saved per player; "server" ones are the host's.
The settings window shows most of them with a description and a cost tag (`OPTIONS` in
`cl_settings.lua`).

| Setting | Realm | Default | Meaning | File |
|---|---|---|---|---|
| `pbs_enable` | client | 1 | Use Physically Based Sound (needs the 64-bit client and the DLL). | `cl_active.lua` |
| `pbs_deaf_silence` | client | 1 | Deafness: how long the silence lasts (x0.5 to x2). | `cl_deafness.lua` |
| `pbs_deaf_return` | client | 1 | Deafness: how long hearing takes to come back (x0.5 to x2). | `cl_deafness.lua` |
| `pbs_ring_tone` | client | 1 | Deafness: the ringing tone's level (0 = none). | `cl_deafness.lua` |
| `pbs_deaf_voice` | client | 1 | Deafness silences voice chat too. | `cl_voice.lua` |
| `pbs_voice_walls` | client | 1 | Walls make voice chat quieter: 0 off, 1 voices the server plays from the player (proximity voice), 2 every voice. | `cl_voice.lua` |
| `pbs_media_walls` | client | 1 | Walls make Media Player's screens and radios quieter. | `cl_voice.lua` |
| `pbs_deaf_respawn` | client | 1 | Respawning ends the deafness. | `cl_deafness.lua` |
| `pbs_deaf_respawn_fade` | client | 0.5 | How long hearing takes to come back when you respawn deaf (seconds). | `cl_deafness.lua` |
| `pbs_debug` | client | 0 | Show the PBS debug overlay. | `cl_debug.lua` |
| `pbs_volume` | client | 1 | PBS volume on top of the game volume. | `cl_engine.lua` |
| `pbs_doppler` | client | 1 | Doppler amount (0 = off). | `cl_engine.lua` |
| `pbs_hrtf` | client | 1 | Headphone 3D audio (HRTF). | `cl_engine.lua` |
| `pbs_air_absorption` | client | 1 | Far sounds lose their high frequencies. | `cl_engine.lua` |
| `pbs_speed_of_sound` | client | 1 | Sound arrives after distance / 343 m/s: 0 = off, 1 = loud sounds further than 20 m (gunfire, explosions), 2 = every sound. | `cl_engine.lua` |
| `pbs_reference_m` | client | auto | Distance (m) up to which a level-75 sound plays at full volume (auto = fitted to vanilla). | `cl_engine.lua` |
| `pbs_level_compression` | client | auto | How much a sound's level decides how far it carries, 0 to 1 (auto = fitted to vanilla). | `cl_engine.lua` |
| `pbs_rolloff` | client | auto | How fast sounds fade beyond the full-volume zone, 1 = -6 dB per doubling (auto = fitted to vanilla). | `cl_engine.lua` |
| `pbs_calibration_db` | client | auto | Loudness trim in dB that matches PBS to vanilla (auto = measured value). | `cl_engine.lua` |
| `pbs_distance_scale` | client | 1 | Make everything carry further (>1) or less far (<1). | `cl_engine.lua` |
| `pbs_distance_full` | client | 1 | Very loud sounds (from level 100, all of it from 130) get quieter with distance: 0 = hardly, like the normal game, 1 = 3 dB per doubling from 6 m on, 2 = 6 dB. | `cl_engine.lua` |
| `pbs_ab` | client | 0 | A/B: 0 = PBS, 1 = vanilla (for comparing). | `cl_engine.lua` |
| `pbs_emphasis_side` | client | 0 | Stronger left/right: a sound to the side gets quieter in the far ear (0 = natural, 1 = up to 9 dB). | `cl_engine.lua` |
| `pbs_compat_glide` | client | 1 | Glide's vehicle engines play through PBS: 3D, muffled by walls, with the room's reverb. 0 = Glide plays them itself. | `cl_glide.lua` |
| `pbs_compat_files` | client | 1 | Sounds add-ons play straight from a file in the world (Combustible Lemon, ROUTINE's robot, Friday the 13th's executions for those who watch) go through PBS. 0 = as the add-on plays them. | `cl_files.lua` |
| `pbs_take_loops` | client | 1 | Loops the game started because PBS hadn't read their file yet are taken over by PBS as soon as it has. 0 = they stay the game's until they start again. | `cl_relay.lua` |
| `pbs_compat_filters` | client | 1 | The game's player filters (`dsp_player`: Viewfinder's camcorder, loudspeakers) also apply to what PBS plays. 0 = only to the game's own sound. | `sh_compat.lua` |
| `pbs_compat_gwater2` | client | 1 | With your head in GWater2's water, hear as under water. | `cl_engine.lua` |
| `pbs_vehicle_muffle` | client | 0.7 | Inside a closed vehicle, how much sound from outside is muffled (0 = none, 1 = strongest). | `cl_engine.lua` |
| `pbs_ear_ringing` | client | 1 | Ear ringing after explosions, in PBS instead of the game's (0 = off, 1 = full). | `cl_engine.lua` |
| `pbs_reverb_loud` | client | 0.6 | Reverb of very loud sounds (explosions, gunshots), relative to the rest: 1 = the same, less = drier. | `cl_engine.lua` |
| `pbs_far_room` | client | 0.5 | Far sounds in a room that rings hand part of themselves to the room (needs a sound map). Together they stay as loud as in the normal game, so in a hall a far gun is louder than `pbs_distance_full` alone would leave it. 0 = off, 1 = as in reality. | `cl_engine.lua` |
| `pbs_reverb_recorded` | client | 1 | Less PBS reverb on sounds that already have echo recorded into them, so the two don't stack. | `cl_engine.lua` |
| `pbs_emphasis_height` | client | 0 | Stronger above/below: sounds above brighter, below duller (0 = natural, 1 = up to 6 dB). | `cl_engine.lua` |
| `pbs_blast_bass` | client | 6 | Extra bass on explosions, in dB. | `cl_engine.lua` |
| `pbs_blast_thump` | client | 1 | The pressure wave of an explosion: a low thump with the bang (0 = off, 1 = full). | `cl_engine.lua` |
| `pbs_deafness` | client | 1 | A blast close by leaves you briefly half deaf, without the ringing tone and without damage (0 = off, 1 = full). | `cl_engine.lua` |
| `pbs_wind` | client | 1 | Air rushing past your ears when you move fast: falling, open vehicles, noclip (0 = off, 1 = full). | `cl_engine.lua` |
| `pbs_body_block` | client | 1 | People and NPCs between you and a sound take a little of its treble (0 = off, 1 = full). | `cl_engine.lua` |
| `pbs_ground_effect` | client | 1 | Over grass, dirt, sand and snow, far sounds lose some middle tones to the ground's reflection (0 = off, 1 = full). | `cl_engine.lua` |
| `pbs_muzzle` | client | 1 | Guns are louder and brighter in front of the barrel than behind the shooter, up to 10 dB; the rooms and the far echo get the same whichever way they point (0 = off, 1 = full). | `cl_engine.lua` |
| `pbs_other_rooms` | client | 1 | Sound from other rooms, through doorways and down hallways (0 = none, 1 = default, up to 3). | `cl_engine.lua` |
| `pbs_early` | client | 1 | The first bounce of a sound off the walls round you, each from its own side (needs a sound map): 0 = off, 1 = sounds within 12 m, 2 = every sound. | `cl_engine.lua` |
| `pbs_wall_sound` | client | 1 | Walls and floors carry sound (needs a sound map): noise next door from the wall, steps and drops upstairs through the ceiling. 0 = off, up to 3. | `cl_engine.lua` |
| `pbs_walls_block` | client | 1 | Walls take from speech and steps what real walls take; guns and explosions still come through (needs a sound map and `pbs_wall_sound`). 0 = every sound as until beta14. | `cl_engine.lua` |
| `pbs_far_corners` | client | 1 | Out in the open, buildings and hills between you and a sound block it (needs a sound map); guns lose half of that. Corners and doors indoors stay as they are. 0 = as until beta14. | `cl_engine.lua` |
| `pbs_early_level` | client | 1 | How loud the first bounces off the walls are (1 = as the walls reflect them). | `cl_engine.lua` |
| `pbs_settings_version` | client | 0 | Internal: version of the saved PBS settings. | `cl_engine.lua` |
| `pbs_notice` | client | 1 | Say in chat when Physically Based Sound can't run. | `cl_loader.lua` |
| `pbs_map_auto` | client | 1 | Process each map automatically when it loads. | `cl_map.lua` |
| `pbs_occlusion` | client | 1 | Walls and objects block and muffle sound. | `cl_map.lua` |
| `pbs_occlusion_thickness` | client | 1 | Thicker walls muffle more. | `cl_map.lua` |
| `pbs_occlusion_samples` | client | 16 | Rays per sound for occlusion (1-64). | `cl_map.lua` |
| `pbs_occlusion_floor` | client | 1 | How much of a sound comes through the walls themselves (1 = as worked out, 2 = twice as much, 0 = none; ways round them stay). | `cl_map.lua` |
| `pbs_occlusion_bend` | client | 1 | Sound bends around corners and through doorways (no baking needed). | `cl_map.lua` |
| `pbs_corner_search` | client | 0 | How hard the corner search looks for a way round (0 = normal, 1 = thorough). | `cl_map.lua` |
| `pbs_reverb` | client | 1 | Room reverb and outdoor echo from the map's geometry. | `cl_map.lua` |
| `pbs_reverb_level` | client | 1 | Reverb strength (1 = default, 3 dB under physical; 0 = none). | `cl_map.lua` |
| `pbs_reverb_rays` | client | 4096 | Rays per reverb simulation (more = smoother, costs more CPU). | `cl_map.lua` |
| `pbs_reverb_bounces` | client | 64 | Reflections followed per ray (fewer cuts the tail short). | `cl_map.lua` |
| `pbs_reverb_duration` | client | 3 | Seconds of reverb simulated around you (its first 0.4 s are convolved as exact echoes; PBS's reverb rings on after them). | `cl_map.lua` |
| `pbs_reverb_rate` | client | 6 | Reverb updates per second. | `cl_map.lua` |
| `pbs_pathing` | client | 1 | Experimental: sound finds its way around corners (bakes each map once, then cached). | `cl_map.lua` |
| `pbs_pathing_spacing` | client | 3 | Metres between pathing probes (smaller = finer, slower bake). | `cl_map.lua` |
| `pbs_pathing_force` | client | 0 | Tests: pathing on for this session without changing the saved setting. | `cl_map.lua` |
| `pbs_objects` | client | 1 | Cars, props and contraptions block sound: 0 = off, 1 = normal, 2 = strong. | `cl_map.lua` |
| `pbs_reverb_spots` | client | 0 | Experimental: loud sounds (shots, explosions, hard impacts) get the reverb of where they are, not only of where you are. | `cl_map.lua` |
| `pbs_reverb_spots_force` | client | 0 | Tests: reverb spots on for this session without changing the saved setting. | `cl_map.lua` |
| `pbs_far_echo` | client | 1 | Gunfire and explosions echo back from distant buildings, cliffs and hills (0 = off, 1 = natural, 2 = strong). | `cl_map.lua` |
| `pbs_far_horizon` | client | 1 | Where a map is open sky to its edge, a faint echo from the land beyond, like real tree lines and hills (0 = off, 1 = natural, 2 = strong). | `cl_map.lua` |
| `pbs_debug_map` | client | 0 | Tests: print each step of reading the map, down to each prop model. | `cl_map.lua` |
| `pbs_nearmiss_hear` | client | 1 | Hear bullets crack and whizz past you (when the host has it on). | `cl_nearmiss.lua` |
| `pbs_ab_key` | client | 0 | Key that switches between PBS and the game's own sound (a KEY_ number; 0 = none). | `cl_settings.lua` |
| `pbs_menu_key` | client | F10 (`KEY_F10`) | Key that opens the PBS settings window (a KEY_ number; F10 by default, 0 = none). | `cl_settings.lua` |
| `pbs_menu_advanced` | client | 0 | Show the advanced options in the settings window. | `cl_settings.lua` |
| `pbs_bake_prompt` | client | 1 | Offer to bake the sound map on maps that don't have one yet. | `cl_settings.lua` |
| `pbs_show_rooms` | client | 0 | Draw the sound map: portals (doorways, corridor joints) and the room you are in. | `cl_soundmap.lua` |
| `pbs_bake_quality` | client | 1 | Sound map quality: 0 Fast (32-unit cubes), 1 Normal (24, finds vents), 2 Accurate (16, reverb measured with rays), 3 Ultra (12 or 8-unit cubes in and round buildings, coarse in the open air). | `cl_soundmap.lua` |
| `pbs_bake_auto` | client | 1 | Bake maps that have no sound map by themselves, in the background, a few seconds after you spawn (no question asked). | `cl_soundmap.lua` |
| `pbs_bake_refine` | client | 1 | On a map without a sound map, bake a Fast one first (ready in seconds), then the chosen quality, which replaces it. | `cl_soundmap.lua` |
| `pbs_bake_process` | client | 1 | Bake in a separate program (pbs_baker.exe): the game's memory is untouched and a crash can't take the game down. | `cl_soundmap.lua` |
| `pbs_bake_share_accept` | client | 0 | Take the host's sound map when you join a map you have none for (checked against the map; if anything is off you bake your own). | `cl_soundmap.lua` |
| `pbs_relay_test_loss` | server | 0 | Testing only: fraction of relay events (including stops) to drop. | `sv_relay.lua` |
| `pbs_compat_mwbase` | server | 1 |  | `sh_compat.lua` |
| `pbs_compat_m9k_nearmiss` | client | 1 | M9K's own bullet whizz: 1 = replaced by PBS's crack and whizz (all guns match), 0 = keep M9K's and PBS adds nothing for M9K. | `sh_compat.lua` |
| `pbs_compat_epvc` | client | 1 | Enhanced Proximity Voice Chat: voices are muffled by walls, water and vehicles the way PBS hears them. | `sh_compat.lua` |
| `pbs_relay` | server | 1 | Relay game sounds to clients running Physically Based Sound. | `sh_protocol.lua` |
| `pbs_bake_share_send` | server | 0 | Send your sound map bakes to players who join and have none (they check them against the map). | `sh_protocol.lua` |
| `pbs_take_speech` | server | 1 | Take over NPC speech (a quiet vanilla copy keeps lip sync and captions working). | `sh_rules.lua` |
| `pbs_impacts` | server | 1 | Physics impacts as loud as their energy: a heavy door slammed into a wall carries down the hallway. | `sh_rules.lua` |
| `pbs_nearmiss` | server | 1 | Bullets passing near a player crack or whizz past them. | `sh_rules.lua` |

| Command | What it does | File |
|---|---|---|
| `pbs_emitter` | (host or admin) Spawns the test emitter where you look. | `pbs_emitter.lua` |
| `pbs_benchmark` | Runs each preset with sounds playing and writes what it costs. | `cl_benchmark.lua` |
| `pbs_why` | How PBS hears the sounds playing now and the last loud ones; also written to data/pbs/why.txt. | `cl_debug.lua` |
| `pbs_status` | Says whether PBS runs here and, if not, why. | `cl_loader.lua` |
| `pbs_map_rescan` | Reads the map again. | `cl_map.lua` |
| `pbs_map_cancel` | Cancels map reading. | `cl_map.lua` |
| `pbs_map_delete` | Deletes this map's cache files. | `cl_map.lua` |
| `pbs_map` | Opens the map window (map reading status, materials). | `cl_map.lua` |
| `pbs_menu` | Opens the settings window. | `cl_settings.lua` |
| `pbs_help` | Prints every setting with its description. | `cl_settings.lua` |
| `pbs_bake` | Bakes the sound map now; optional quality level 0-3. | `cl_soundmap.lua` |
| `pbs_bake_estimate` | Prints each quality level's time and memory estimate for this map. | `cl_soundmap.lua` |
| `pbs_players` | (host) Lists who runs PBS. | `sv_status.lua` |
| `pbs_trace` | `pbs_trace 1` logs every sound PBS sees and what it did with it, `0` stops (writes data/pbs/trace.txt). | `sh_trace.lua` |
