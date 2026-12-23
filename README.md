# Physically Based Sound (PBS) for Garry's Mod

Physically raycasted sound for GMod. PBS replaces the game's 3D world sound with sound that
behaves like the real thing, built for headphones.

**Status: 2.0.0-beta15 (December 2026), a private beta. It passes its tests offline and in the game; nobody has listened to its new parts yet (`docs/BETA15_NOTES.md`, `docs/STATUS.md`).**

## What you hear

- **Clear 3D direction on headphones**, including above and below (HRTF), with distance and air
  absorption fitted to feel like the normal game.
- **Walls and doors block sound** by material and thickness. Shut a door and the next room goes
  quiet; open it and the sound comes through the doorway.
- **Sound travels through the map**: round corners, through doorways, down hallways and vents,
  heard from the opening it comes in by, a little duller with every turn.
- **Every room rings by itself**: your room all round you, the next room from its doorway. Outdoors,
  gunfire and explosions echo back from distant buildings, cliffs and hills.
- **Explosions hit hard**: extra bass and a pressure-wave thump. A close blast deafens you: silence
  under a ringing tone, then hearing slowly comes back (voice chat too).
- **Real-life details**: physics impacts as loud as they hit, bullets that crack and whizz past
  you, speed of sound for far loud sounds, wind when you move fast, guns louder in front of the
  barrel, muffled sound under water and in closed vehicles.
- **Works with** MW Base, M9K, ArcCW, the bomb packs (HBOMBS, Garry's Bombs), GWater2, DrGBase
  NPCs and pills, Enhanced Proximity Voice Chat, ULX/ULib. Players without PBS hear the normal game.

## The sound map

The first time you load a map, PBS **bakes its sound map** by itself (or asks first: F10, Map): the map's air cut into rooms
joined by doorways, hallways and vents, like a navmesh for sound. The bake runs in the background in
its own program while you play and is saved for next time. Pick the quality in the settings (Fast,
Normal, Accurate, Ultra); each level shows how long it will take and how much memory it needs. A
host can send their bakes to friends who join (off by default on both sides).

## Requirements

- Garry's Mod on Windows, started with its **64-bit** option (PBS is a 64-bit binary module).
- Headphones or earphones recommended.
- The host needs the full install; players who only join need at least the module.

## Install a release

1. Close Garry's Mod.
2. Extract the release zip (Install.bat doesn't work from inside the zip).
3. Run `Install.bat` and choose **1 Full install** (host or solo), **2 Module only** (you only join
   a friend who has the full install), or **3 Uninstall**.
4. Start Garry's Mod with its 64-bit option.

`installer/README.txt` has the details and what to do if something goes wrong.

## Use it

| Key or command | What it does |
|---|---|
| **F10** | Settings window: presets, every effect with a description and its cost, the bake, compatibility, debug. The key can be changed there. |
| `pbs_enable 0` / `1` | Turn PBS off (nothing of it runs) or on. |
| `toggle pbs_ab` | Compare with the game's own sound (bind it to a key, for example F9). |
| `pbs_bake` | Bake this map's sound map now. |
| `pbs_show_rooms 1` | Draw the rooms and doorways. |
| `pbs_status` | Why PBS is or isn't running. The host can use `pbs_players` to see who runs it. |
| `pbs_trace 1` / `0` | Log sounds that seem to skip PBS, to report them. |
| `pbs_help` | Every setting with its description. |

Bakes are saved in `garrysmod/data/pbs/`, settings with the game's own.

## Build from source

Windows 10/11 x64 with Visual Studio 2022 (or its Build Tools, C++ x64), PowerShell, Node.js:

```powershell
powershell -File tools/fetch-deps.ps1      # pinned, hash-checked dependencies (Steam Audio)
powershell -File tools/build-module.ps1    # module/build/RelWithDebInfo/gmcl_pbs_win64.dll
module/build/RelWithDebInfo/pbs_tests.exe
module/build/RelWithDebInfo/pbs_soundmap_tests.exe
```

`docs/DEVELOPMENT.md` covers testing, the in-game test harness and making a release.

## For AI agents and contributors

Start with **[AGENTS.md](AGENTS.md)**: what the project is, the quick start, the owner's working
rules and the gotchas. Then:

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md): how it works and where everything is.
- [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md): build, test, release, every console variable.
- [docs/REQUESTED_FEATURES.md](docs/REQUESTED_FEATURES.md): every feature the owner asked for, with status.
- [docs/ROADMAP.md](docs/ROADMAP.md): what is open and what comes next.
- [docs/HISTORY.md](docs/HISTORY.md): how it got here.
- [docs/STATUS.md](docs/STATUS.md): how good it is right now.

## Licence and credits

PBS is MIT licensed (see [LICENSE](LICENSE)). It uses:

- [Steam Audio](https://github.com/ValveSoftware/steam-audio) 4.8.1 by Valve (Apache License 2.0;
  third-party parts in `module/third_party/steamaudio/THIRDPARTY.md`).
- [miniaudio](https://github.com/mackron/miniaudio) 0.11.25 (public domain or MIT-0) and stb_vorbis.
- Facepunch's [gmod-module-base](https://github.com/Facepunch/gmod-module-base) headers.

Garry's Mod is a trademark of Facepunch Studios. PBS is a fan-made mod, not affiliated with
Facepunch or Valve.
