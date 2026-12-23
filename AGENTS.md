# AGENTS.md: start here (for any AI coding agent or new developer)

This file is the entry point for anyone, human or AI, who picks this project up. Read it fully
before you change anything. `CLAUDE.md`, `GEMINI.md` and `.github/copilot-instructions.md` only
point here.

## What this project is

**Physically Based Sound (PBS)**, code name `pbs`, is a Garry's Mod (GMod) mod that replaces the
game's 3D world sound with physically based audio: walls muffle sound by material and thickness,
sound travels through doorways and down hallways, every room rings with its own reverb, blasts
deafen you, and directions come out right on headphones.

It has two halves:

| Part | Where | What it is |
|---|---|---|
| Binary module | `module/` | C++20 DLL `gmcl_pbs_win64.dll` for the **64-bit Windows GMod client**. Its own audio engine (WASAPI output through miniaudio, Steam Audio 4.8.1 for HRTF), map reading, occlusion, the sound map bake and sound travel. Also builds `pbs_baker.exe` (bakes run in their own process) and two offline test programs. |
| Lua addon | `addon/physically_based_sound/` | Takes over the game's sounds (server relay plus client capture), drives the module, the settings window (F10), the bake prompt, deafness, doors, addon compatibility and the in-game tests. |

Current version: **2.0.0-beta15** (December 2026). The project owner plays on a listen server with
about four friends; PBS only runs for players who installed it. Releases are private zips for
friends, built with `tools/make-release.ps1`.

## Read these next

1. `README.md`: what PBS does and how to install it.
2. `docs/ARCHITECTURE.md`: how the code fits together (module, addon, bake, runtime).
3. `docs/DEVELOPMENT.md`: building, every test, the in-game test harness, releases.
4. `docs/REQUESTED_FEATURES.md`: every feature the owner has asked for, with its status.
5. `docs/ROADMAP.md`: what is open, known problems and the plan for what comes next.
6. `docs/HISTORY.md`: how the project got here (versions, big decisions, lessons).
7. `docs/STATUS.md`: how good it is right now (heard, measured, not yet checked).
8. `docs/README.md`: an index of every other document, most of them historical plans and test
   reports.

## Quick start (Windows 10/11 x64)

Needs Visual Studio 2022 or its Build Tools with the C++ x64 tools (CMake comes with it),
Windows PowerShell 5.1, Node.js (for the Lua checker) and Python 3 (some tools).

```powershell
powershell -File tools/fetch-deps.ps1     # pinned and hash-checked; fetches Steam Audio's binaries (not in git)
powershell -File tools/build-module.ps1   # builds module/build/RelWithDebInfo/*
module/build/RelWithDebInfo/pbs_tests.exe            # engine, acoustics, cache tests
module/build/RelWithDebInfo/pbs_soundmap_tests.exe   # sound map: bake, rooms, doors, travel, Ultra
cd tools/luacheck; npm install; node check.mjs       # Lua syntax and globals check of the addon
powershell -File tools/run-tests.ps1                 # both test programs side by side, in under a minute
```

All three must be green before you call anything done. Now: `pbs_tests` 223 checks,
`pbs_soundmap_tests` 495 checks, luacheck 85 files, 0 errors. Two compiler warnings (C4456) are
old and known. `phonon.dll` must sit next to any exe you run; the build copies it there, so
don't copy an exe somewhere else on its own.

`pbs_soundmap_tests.exe` has scene modes (`bake`, `rooms`, `corners`, `directions`, `engine`, `early`, `objects`, `walls`, `review`, `answers`, `farther`, `blocks`, `outside`,
`handover`, `ultra`) and modes for real maps, such as `map <bsp> [voxel]`, `round <bsp> [voxel]`,
`ultra <bsp> <fast|normal|accurate|ultra|doors|estimate>`, `format`, `frametime`, `handover <bsp>`
and `life`. `docs/DEVELOPMENT.md` lists them all.

## How the owner wants to work (follow these)

These come from months of working with the owner. They matter as much as the code.

- **Plan first, build after approval.** For anything bigger than a small fix, write a plan,
  question the owner about direction, features and preferences, and wait for an explicit yes
  before building. They like to be asked a lot of questions.
- **Mark every uncertain claim.** Tag claims in plans and reports as verified, saying how it was
  checked (measured, tested, a doc link), or as a hypothesis. Don't present a guess as a fact.
- **Plain language.** The owner is not a C++ developer. Explain results by what a player hears
  and sees, with numbers where they help.
- **Small, frequent test drops.** Each version is a zip with short notes on what changed and what
  to listen for.
- **Game tests need permission.** The owner games on the test PC. Never start Garry's Mod or run
  `tools/run-ingame-test.ps1` without their go, and never while they are playing. Check that
  `gmod.exe` is not running first.
- **Tests must leave the game as they found it.** Back up and restore `garrysmod/cfg/client.vdf`,
  `garrysmod/data/pbs/bake_rates.txt` and any map bake a test replaces. The owner normally keeps
  `pbs_enable 0`; tests switch it on and must switch it back.
- **Don't break their other addons.** Never remove or permanently change other addons (GWater2 in
  particular). Their workshop folder may be read (and `.gma` files extracted into a scratch
  folder) to learn how addons work, but never changed.
- **Stay in the project folder.** Ask before scanning the rest of the PC or the Steam install.
- **No native engine hooks in the normal build**, 64-bit client only, headphones are the target.

## Rules for changing the code

- **Versions must match.** `PBS.VERSION` in `addon/physically_based_sound/lua/autorun/pbs_init.lua`
  and `PBS_VERSION` in `module/src/version.h` must be the same string. The addon refuses a DLL
  with another version, and `make-release.ps1` checks it too.
- **Bump the bake version when bake output changes.** `kBakeVersion` in
  `module/src/soundmap/bake_process.h` (each value has a comment saying why) makes old saved bakes
  ask to rebake. `kFormatVersion` in `module/src/soundmap/sound_map.h` is the file payload layout.
  `N.VERSION` in `addon/physically_based_sound/lua/pbs/sh_protocol.lua` is the network protocol.
- **New behaviour gets an offline test** in `pbs_tests` or `pbs_soundmap_tests`. Re-baseline an
  existing test only when your change legitimately moves its numbers, and say so in the commit.
- **Keep the game thread cheap.** PBS's budget is well under a millisecond a frame on the game
  thread. Heavy work runs on worker threads, and bakes in `pbs_baker.exe`. "Off" must mean nothing
  of PBS runs (hooks and timers go through the registry in `cl_active.lua`).
- **Some constants live twice.** The bake estimate rates are in both `cl_soundmap.lua` and
  `bake_process.h`; a test (`TestUltraEstimateRates`) fails if they drift apart.
- **Line endings:** LF everywhere, CRLF for `.ps1`, `.bat` and `installer/*.txt`
  (`.gitattributes` enforces it). Python on Windows writes CRLF unless told otherwise.
- **Style:** match the surrounding code. C++20, MSVC, 4-space indent, spaces inside parentheses,
  comments that explain why. GMod Lua style in the addon.
- **Never commit** binaries or downloads (`module/third_party/steamaudio/lib/`), build folders,
  `dist/`, `reports/raw/` (local test output), or anything with personal data (names, emails,
  Steam IDs, local user paths).

## Gotchas that cost time before

- Launch the game through Steam (`steam.exe -applaunch 4000`), not `gmod.exe` directly, or
  workshop addons don't mount. The test harness does this for you.
- The owner runs ULX/ULib, which replaces GMod's hook system. PBS captures sounds at ULib's
  `HOOK_LOW` so it runs after the 13 addons that also hook `EntityEmitSound`.
- GMod must be closed before `tools/install-dev.ps1` (it locks the DLLs). Don't edit addon Lua
  while a game test runs.
- Workshop maps can't be started directly by the harness: start on `gm_construct` and pass
  `map=` in the test config.
- Map-change crashes in `amd_ags_x64.dll` are GMod's own on the owner's AMD card (they also
  happen without PBS), and GWater2 crashes `gm_boreas` on load there. Neither is a PBS bug.
- Measure directions with broadband sounds; clicks and thuds give misleading left/right numbers.
  The loopback recorder hears all game audio, so use `pbs.Meter()` for PBS-only levels.
- `near` and `far` are macros in Windows headers; don't use them as names.
- Steam Audio's `iplAudioBufferAllocate` doesn't clear the buffer. Always allocate with
  `AllocateSilent` (`module/src/engine/coords.h`); beta10 clicked loudly without it.
- A test that fails now and then is a bug until proven otherwise: that click was found through one.
- Two test programs running at once must not share temp files (they use per-process names now).
- The release zip must stay under 20 MiB to share it in the owner's project chat.
  `make-release.ps1` zips with Python's `zipfile` at deflate level 9 (19.9 MiB at beta8;
  `Compress-Archive`, its fallback, made 20.1 MiB). It leaves out the in-game tests (`pbs/tests` and
  the parts of `pbs_init.lua` between `-- <tests>` and `-- </tests>`): new test files go between
  those marks. GitHub releases have no such limit.
- Binaries record only their PDB's file name (`/PDBALTPATH` in `module/CMakeLists.txt`), so a
  shipped DLL doesn't carry the build folder and the builder's user name. Keep it that way.

## Where things are

```
addon/physically_based_sound/lua/
  autorun/pbs_init.lua     load order, PBS.VERSION
  pbs/client/              engine glue, settings window, sound map bake and load, deafness, map
  pbs/server/              sound relay, doors, impacts, ear ringing, status, bake sharing
  pbs/sh_*.lua             protocol, capture rules, compatibility adapters, tracing
  pbs/tests/               in-game tests (cl_/sv_<name>_test.lua), run by tools/run-ingame-test.ps1
module/src/
  engine/                  audio engine, voices, room reverb (FDN), limiter, sound bank
  acoustics/               occlusion, reflections (Steam Audio), far echo
  geometry/                BSP reader, world geometry
  soundmap/                the bake (voxels, rooms, doors, Ultra), sound travel, file format
  baker/                   pbs_baker.exe
  *_bindings.cpp, module.cpp   the Lua interface
module/tests/              offline test programs
installer/                 Install.bat and install.ps1 for players (full or module only)
tools/                     build, deps, install, in-game test, release, map and addon readers
audit/                     the M0 sound audit addon (history)
docs/                      documentation (see docs/README.md)
reports/                   early audit and listening outputs (history)
```

## Licence

MIT (`LICENSE`). Third-party code keeps its own licence: Steam Audio (Apache 2.0,
`module/third_party/steamaudio/THIRDPARTY.md`), miniaudio (public domain or MIT-0), stb_vorbis
(public domain or MIT) and Facepunch's gmod-module-base headers.
