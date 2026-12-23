# Architecture

How PBS fits together, for anyone who has to change it safely. Paths are relative to the repo
root. The code wins over every older plan: where `docs/PBS2_PLAN.md`, the round plans or
`reports/` say something else, trust the code and its comments (most source files open with a
comment that says what the file is for and why).

## 1. The big picture

```
 Server (host)                                   Each client running PBS
 ─────────────                                   ───────────────────────
 game plays a sound                              its own predicted sounds (gun, steps, impacts)
   │ EntityEmitSound hook (sv_relay.lua)            │ EntityEmitSound hook (cl_relay.lua)
   │ rules: take it or leave it vanilla (sh_rules)  │
   ├─► relay: numbered, batched, bit-packed ───────►├─► cl_relay.lua: follow the entity, start/stop
   │   events (sh_protocol.lua)                     │
   └─► vanilla copy for players without PBS         ▼
                                                 cl_engine.lua ── pbs.Play / Update / Stop ──► module
 sv_doors.lua: door states ───────────────────►  cl_soundmap.lua: rooms, doors, bakes, loads
 sv_impacts / sv_nearmiss / sv_ringing ───────►  cl_deafness.lua, cl_nearmiss.lua
                                                         │
                                                         ▼
                                     gmcl_pbs_win64.dll (module/)
                                     ├─ engine: voices, ways, room reverbs, limiter → WASAPI
                                     ├─ occlusion worker: walls, corners, sound travel
                                     ├─ sound map: bake (pbs_baker.exe), load, propagation
                                     └─ Steam Audio: HRTF (+ reverb on maps without a sound map)
```

The game's own sound still runs for everything PBS does not take (UI, music, menus, players
without PBS). PBS plays the sounds it takes through its **own audio output** (miniaudio on
WASAPI), so the game's DSP never touches them.

## 2. The Lua addon (`addon/physically_based_sound/lua/`)

### Load order

`autorun/pbs_init.lua` is the entry point. It sets `PBS.VERSION`, includes the shared files
(`sh_rules.lua`, `sh_protocol.lua`, `sh_capture.lua`, `sh_compat.lua`, `sh_trace.lua`), then the
client files (from `cl_active.lua` on) or the server files, and the in-game tests only when their
config file exists in `data/pbs_test/`.

### Off means off

`client/cl_active.lua` is the registry of PBS's runtime hooks and timers (`PBS.Hook`,
`PBS.Timer`). They are added while PBS is on and removed when it is off, so with `pbs_enable 0`
nothing of PBS runs. (0.7 "off" still cost 4.8 ms a frame on Fazbear's Forgotten.) `pbs_ab`
(Compare, the owner's F9) is different: PBS keeps running and only what you hear switches.

### Files

| File | Realm | What it does |
|---|---|---|
| `autorun/pbs_init.lua` | shared | Entry point, `PBS.VERSION`, includes. |
| `entities/pbs_emitter.lua` | shared | Test emitter prop (`pbs_emitter`). |
| `pbs/sh_rules.lua` | shared | Which sounds PBS takes and which stay vanilla; NPC speech taken over with a quiet vanilla copy for lip sync. |
| `pbs/sh_protocol.lua` | shared | Relay protocol (`N.VERSION`), batching, bit packing, sound name registration; server settings `pbs_relay`, `pbs_bake_share_send`. |
| `pbs/sh_capture.lua` | shared | Wrappers around Lua sound functions so the hook knows which call fired it, its recipient filter and its `CSoundPatch`. |
| `pbs/sh_compat.lua` | shared | Addon adapters: MW Base layers, HBOMBS/GB4/GB5 blasts, GWater2 water, nukes that play flat (Nuke Pack 4, GMissiles), M9K near-miss, Enhanced Proximity Voice Chat, LVS and WAC (their own sound delay and doppler). |
| `pbs/sh_trace.lua` | shared | `pbs_trace`: logs every sound PBS sees and what it did. |
| `pbs/client/cl_loader.lua` | client | Loads the DLL after checking the 64-bit client, the file and the version; tells the player why not (`pbs_status`, `pbs_notice`). |
| `pbs/client/cl_engine.lua` | client | Starts the engine, feeds the listener every frame, follows game volume, focus and pause, maps settings to the module (`SetSettings`). |
| `pbs/client/cl_sounds.lua` | client | Reads sound files through GMod's file system (VPK and workshop content), resolves soundscripts and prefixes, preloads. |
| `pbs/client/cl_relay.lua` | client | Plays relayed sounds, captures this client's own, follows entities, handles loops and stops. |
| `pbs/client/cl_map.lua` | client | Reads the BSP lumps and prop collision hulls, has the module build the sound geometry, tracks moving brush entities (doors, trains) and props; `pbs_map*` commands. |
| `pbs/client/cl_materials.lua` | client | Acoustic material per surface; `data/pbs/materials.json` overrides. |
| `pbs/client/cl_soundmap.lua` | client | The sound map: prompt, bake, refine, load, host sharing, estimates, quality report, room view (`pbs_show_rooms`). |
| `pbs/client/cl_deafness.lua` | client | Deafness after blasts (silence, return, tone, respawn). |
| `pbs/client/cl_voice.lua`, `pbs/server/sv_voice.lua` | client, server | How loud voice chat and Media Player's screens are behind walls and while you are deaf (`SetVoiceVolumeScale`; PBS can't reach their sound itself). |
| `pbs/client/cl_nearmiss.lua` | client | Bullet crack and whizz. |
| `pbs/client/cl_glide.lua` | client | Glide's engines through PBS: Glide does its own maths, each engine layer's audio channel is a stand-in that PBS plays (`pbs_compat_glide`). |
| `pbs/client/cl_files.lua` | client | Sounds add-ons play straight from a file with `sound.PlayFile` and that belong in the world: files with the `3d` flag, ROUTINE's robot, watching a Friday the 13th execution. The add-on gets a stand-in for the audio channel, PBS plays it (`pbs_compat_files`). Music and screen sounds are left alone. |
| `pbs/client/cl_settings.lua` | client | Settings window (F10): one `OPTIONS` list builds tabs, search, simple/advanced, presets, reset, `pbs_help`. |
| `pbs/client/cl_benchmark.lua` | client | `pbs_benchmark`: what each preset costs. |
| `pbs/client/cl_debug.lua` | client | Debug overlay (`pbs_debug`), `pbs_why`. |
| `pbs/server/sv_relay.lua` | server | Takes server sounds, relays them to PBS clients, plays a vanilla copy to the rest of the audience. |
| `pbs/server/sv_doors.lua` | server | Every door, window and breakable with how open it is (by map creation ID), sent to PBS clients. |
| `pbs/server/sv_impacts.lua` | server | Physics impacts as loud as their energy (mass sent in the relay). |
| `pbs/server/sv_nearmiss.lua` | server | Bullets that pass within 4 m of a player's head. |
| `pbs/server/sv_ringing.lua` | server | Replaces the game's explosion ringing (`SetDSP( 35 )`) for PBS players. |
| `pbs/server/sv_status.lua` | server | Who runs PBS (`pbs_players`); host chat line when a friend can't. |
| `pbs/server/sv_bakeshare.lua` | server | Sends the host's bake to joiners who accept it. |
| `pbs/tests/*` | both | In-game tests (see `docs/DEVELOPMENT.md`). |

### Sound capture and the relay

- GMod stops a hook at the first non-nil return. The owner runs ULib, so PBS hooks
  `EntityEmitSound` at `HOOK_LOW` to run after other addons (13 of the owner's addons hook it).
  Hooks that answer `true` ("use my changes") would end the chain there: `sh_capture.lua` wraps
  them, so PBS still sees the sound, with their changes, and passes their `true` on when it
  leaves the sound to the game (LVS answers `true` for all its vehicles' sounds).
- The gamemode's own `EntityEmitSound` runs after every hook, so PBS taking a sound would skip it:
  `C.AskGamemode` asks it once, just before PBS takes the sound (Viewfinder's camcorder works there).
- `dsp_player` filters (camcorder, broken speaker) can't reach PBS's output, so `Compat.PlayerFilter`
  turns the common ones into a low cut, a high cut and drive on it (`ToneFilter` in `engine/filters.h`).
- The server decides per sound (`sh_rules.lua`). Nothing is suppressed unless at least one PBS
  client would hear it; everyone else gets the vanilla sound.
- Events are batched per tick and per client, sound names are registered once per client as
  numbers, positions are quantised. Disposable events go unreliable, lifecycle events reliable.
  Losing a start or stop is harmless: loops are watched (`sv_relay.lua`), and stops end every
  copy.
- A loop or patch whose file isn't read yet starts as the game's own, so its stop always works. PBS
  takes it over as soon as the file is ready, from where it is (`pbs_take_loops`, `cl_relay.lua`).
- Engine-started loops (elevators, trains) are only taken with a watcher that can see them stop
  (moving `MOVETYPE_PUSH` entities, active `ambient_generic`); otherwise they stay vanilla.
- Sound files are read in Lua and handed to the module as bytes; a decoder thread in the module
  turns them into float samples (`engine/sound_bank.h`; WAV, MP3, FLAC via miniaudio, OGG via
  stb_vorbis).

## 3. The module (`module/src/`)

### Lua interface

`module.cpp` registers the `pbs` table: engine functions (`Init`, `Play`, `Update`, `Stop`,
`SetListener`, `SetSettings`, `EarRing`, `Deafen`, `Hearing`, `SetBodies`, `SetSubmerged`,
`LoadSound`, `Stats`, the loopback meter, `HeapCheck`, `Version`, ...). `map_bindings.cpp` adds map
reading, occlusion, reverb, pathing and moving objects (`MapBegin`, `MapLump`, `MapBuild`,
`ObjectMove`, `SoundWhy`, ...). `soundmap_bindings.cpp` adds the sound map (`SoundMapBake`,
`SoundMapLoad`, `SoundMapStatus`, `SoundMapEstimate`, `SoundMapShared`, `SoundMapInfo`,
`SoundMapRegions`, `SoundMapPortals`, `SoundMapSetDoor`, ...); its opening comment documents every
call. `loader.cpp` handles delay-loading `phonon.dll`.

Rule: **worker threads never call Lua.** Lua polls status functions from the game thread.

### Threads

| Thread | Runs | Rules |
|---|---|---|
| Game thread | Every public engine method except `Render`, all Lua calls. | Never waits on the audio thread. Commands go through a lock-free queue (`engine/spsc_queue.h`, 4096 commands; must-arrive commands wait in a deferred list when it is full). |
| Audio thread | `Engine::Render`, called by the device. | No locks, no allocation, no file IO. |
| Decoder | Inside `SoundBank`. | Decodes sound files. |
| Occlusion worker | `acoustics/occlusion.h`: recomputes every playing sound at a fixed rate (walls, corners, sound travel). | Runs at once for a new sound. |
| Reflections | Steam Audio's simulation (`acoustics/reflections.h`), only on maps without a sound map. | Scene changes behind one gate. |
| Map build, sound map load | Workers in `map_bindings.cpp` and `soundmap/handover.cpp`. | Hand a ready result to the game thread. |
| `pbs_baker.exe` | Separate process for bakes, BelowNormal priority, 2-4 threads. | A cancel ends the process; a crash can't take the game down. |

### The audio engine (`engine/`)

- `engine.h/.cpp`: voices (64 heard at once plus 32 reserve slots so a voice that gives way can
  fade; when full, the quietest gives way), distance, air absorption, doppler, speed-of-sound
  delay, HRTF via Steam Audio, emphasis, blast bass and thump, wind, body blocking, ground effect,
  muzzle directivity, deafness and ring tone, the master bus. NaN guards keep one bad value from
  Lua from poisoning the mix (round 14).
- **Ways**: a sound in another room is heard as the ways it takes through the openings, each from
  where it enters your room (`soundmap/propagation.h`).
- `room_reverb.h/.cpp`: a feedback delay network per room you can hear (16 lines, Hadamard
  matrix, 3-band absorption set from the baked reverb time; 8 lines up to beta13). 6 room buses
  plus 2 that let tails fade out. A sound enters each line at up to 12 places along it, and the
  diffusers in front are as long as the room allows, so the tail starts right after the first
  bounces, however small the room; the treble splits off at 10 kHz with two filters after each other, which follows the air up there. Each sound is sent with its own level per band, so what came
  through a shut door also rings dull. In your own room the two ears share the bass
  (`EarsAlike` in `filters.h`), as they do in a real one.
- `limiter.h/.cpp`: look-ahead master limiter, ceiling -1 dBFS.
- `distance.h/.cpp`: the distance curve fitted to vanilla. Beta15 adds two things. **Loud sounds**
  (`pbs_distance_full`) fall off by 3 dB per doubling from 6 m on, as they hardly fall off in the normal
  game; it sits inside the curve, so all that is heard of a sound itself (straight, round corners, through
  openings, its first bounces) has it. **The hall takes its share** (`pbs_far_room`, `ShareWithRoom`): a far
  sound in a room that rings hands part of its energy to the room's reverb, so all together stays as loud
  as in the normal game. `RenderVoice` works that out per sound and block: only as much as you hear of that
  room's ringing, only from what really arrives, and from the gain without the first thing
  (`GameDistanceGain`): in a real hall the ringing is as loud at its far end, so there a far gun loses less
  than out in the open.
- `coords.h`: the **only** place that converts Source units and axes to Steam Audio's.
- `loopback.h/.cpp`: records the game's output to match loudness and measure in tests.
- `sound_bank.h/.cpp`, `miniaudio_impl.cpp`, `filters.h`, `types.h`, `spsc_queue.h`.

### Walls and corners (`acoustics/occlusion.h`, `geometry/`)

`geometry/bsp.h` reads the BSP lumps Lua hands over (brushes, planes, models, textures,
displacements, static props, brush entities). `geometry/world.h` builds convex solids with a BVH,
a triangle mesh for Steam Audio, terrain as open surfaces and moving brush models in their own
space. Occlusion is PBS's own: rays from the listener to points round the source give how much is
blocked, wall thickness per material gives the 3-band loss, and sound bends round edges (a corner
once found is held and re-checked, and grows into a chain of up to 3 corners, 5 with
`pbs_corner_search 1`). `Play` gets a one-ray estimate on the game thread so a sound behind a wall
never starts at full loudness.

**Round what stands in the open** (`acoustics/way_round.h`, beta14). A way through the rooms
(`soundmap/propagation.h`) is a chain of openings; where a house, a hill or a shed stands between two of
them, the stretch between goes round it. `way::Search` looks for that way through the sound map's own air
cubes (A*, 32 units a step under the sky, 16 indoors, up to 40,000 cubes) and then pulls it tight like a
string on the real map; each corner of the string costs what a corner costs anywhere else. Results are
kept per 16-unit cell, and a pass spends at most about 6,000 cubes on new ones. On four real maps it finds
98 to 100 % of the ways outdoors, where the ray search before it found 65 to 93 %.

**Things** (beta10, `pbs_objects`): cars, props and parts of contraptions block sound too. `cl_map.lua`
lists every entity that could (solid, second-longest side 24 units or more), looks at the list about
once a second and hands the ones near you to the module, up to 256 (with more, the reach shrinks);
what moves is followed 20 times a second, what stands still 4 times. Each model's shape is sent once
(`ObjectShape`, `ObjectProp`). `Occlusion::ObjectSet` keeps them in a box tree and joins what touches
into clusters, so a wall of crates is one thing to go round. An object has a group, its root entity:
it never blocks sounds of its own group, and the vehicle you sit in blocks nothing for you. Going
round a thing costs more than round a wall's corner (`ThingLossDb`: at most 3 / 6 / 12 dB for low,
mid and high, twice that at `pbs_objects 2`), as no walls bring the sound round. The reverb leaves
things out.

### The first bounce off the walls (`acoustics/early_reflections.h`, beta10)

With a sound map, each sound near you (`pbs_early 1`, or all with `2`) also comes back once off up to
6 flat surfaces round you. The occlusion worker keeps a list of those surfaces (96 rays a search,
7 sets of directions in turn; again after 32 units or 0.25 s) and, ten times a second per sound,
mirrors the sound in each: the mirror point must lie on the surface and both legs must be clear,
moving objects included. It hands the audio thread planes, not places, so the audio thread mirrors
the sound anew every block and the delay and direction follow you smoothly. Each voice keeps its
last 0.17 s in a delay line; the echoes go into ten directions fixed in the world, each played with
the HRTF once for all sounds. Loudness: spreading from 1 m on, times what the material reflects;
less than 0.3 m of extra way is left out (it would only colour the sound), and from 20 m on the far
echo takes over. A sound that has ended keeps its voice until its last bounce is out (up to 0.12 s).

### Walls and floors that carry sound (`acoustics/wall_sound.h`, beta13)

With a sound map (`pbs_wall_sound`), the occlusion worker looks round the listener with 128 rays when
they moved 32 units or four times a second: which room lies behind the wall each ray meets, and what
the wall (hollow ones included) lets through. For a sound in another room, the rays that end at its
room give two things (`soundmap::WallSound`, sent along with its ways): the share of that room's
reverberant field that comes through, with its direction and width, and, when the sound touches the
floor between, the place on your ceiling right under it. The audio thread adds both as arrivals: the
first for every sound, the second (its thump, with your room's reverb) only for steps and impacts
(`SOUND_CONTACT`, set by `Engine.IsContact` and for physics impacts).

**What a wall takes** (beta15, `pbs_walls_block`): each material has two losses, `transmission` (what PBS
used until beta14) and `quiet` (about what a real wall of it takes; `M.WALLS` in `cl_materials.lua`). A
sound of level 140 and more loses the first, one of 75 and less the second, and in between by level
(`LoudShare`, `WallPasses`). The wall's own share of the next room and the way straight through it both
work like that. It needs a sound map and `pbs_wall_sound`: without them nothing would make up for what
the wall takes, so they keep the first loss.

**Buildings and hills** (beta15, `pbs_far_corners`): an edge indoors costs at most 2 / 4 / 11 dB per 90
degrees of turn, as walls bring the sound round. Out in the open nothing does, so there an edge takes what
a barrier takes (`OutdoorEdgeDb`: 14 / 18 / 22 dB at most, 18 / 23 / 28 for a whole way; half for a gun,
`OutdoorShare`). `OutdoorPlaces` says how far each room is outside: by the sky in its boundary, and what
opens widely onto such a place (under a shelter, a bridge) counts too. An opening counts as the less open of
its two rooms, so a house's door costs what it did. `Occlusion::Blockers` lists what stands on the line and
`Occlusion::Broad` measures how far to both sides, and up and down, each obstacle goes by itself; the
broadest counts. Up to 1 m (trunks, lamp posts, a railing's beam) nothing changes, from 4 m on all of it
counts, and less within 1 m of its nearer end; a sound keeps that from pass to pass and follows it over about 0.3 s
(`Occlusion::Width`), as it differs at every step along railings and porches. The whole detour counts at
least once however the corners share it: two close together would cost nothing. The map's
own small props (`ConvexSolid::thing`) count as cars and crates (`ThingLossDb`), the less the more of a
building stands there too. In one room there is always a way round: when none was found (`StandIn`) it costs
what one round a building does and goes 25 m further than the straight line (indoors 23 / 30 / 40 dB, as a leg
of a way between rooms does, and 10 m). Not behind what players or props close off: there may be none. `Way::outdoor` and
`DirectPath::bendOut` keep the outdoor part apart, as its limit and the sound's level go over all of it.

**Steps on the floor above** (`ContactLossDb`): by the floor's weight a square metre. If the wall below
hides the place under the walker, the thump goes along the slab, as long as that is solid all the way,
to where you can see your ceiling: 9 dB for the junction, 0.5 dB a metre, fading out from 8 to 12 m. A
roof over you out in the open carries them too, though it is the same outdoor room above it.

A sound's place for the walls is worked out by `ProbePoint` in `occlusion.cpp`: it leaves the floor or
wall it touches on its own side, never through it.

### Reverb without a sound map (`acoustics/reflections.h`, `acoustics/far_echo.h`)

On a map with no sound map, Steam Audio's listener-centric reflections give the room reverb.
The far echo (rays out to the map's edge and a virtual horizon) adds echoes from distant buildings
and hills; with a sound map only the far echo stays on. The older experimental pathing
(`reflections_pathing.cpp`, `bake_job.h`, `pbs_pathing`) and reverb spots predate the sound map.

### The sound map (`soundmap/`)

A sound map divides a map's air into **rooms** ("regions") joined by **portals** (doorways,
corridor joints, windows, vent openings), like a navmesh for sound. It is baked once per map and
quality level, saved as `garrysmod/data/pbs/soundmaps/<map>.dat` (LZMS-compressed payload, checked
against the map), and loaded on later visits.

**The bake** (`bake.h` lists the steps):

1. **Air**: voxels where you can be, flood-filled from where people are; open air high above the
   ground counts as sky. Ducts through solid cubes are opened where rays follow them (gap rescue).
   A cube is solid when a wall reaches its middle three quarters; a wall or terrain thin enough to
   lie between two cubes marks the one it is in, and what the map's own BSP tree calls outside the
   map is solid (`World::InSolidLeaf`), so air can't leak through or out.
   Air under a roof stays indoors (hangars, garages).
2. **Clearance**: each voxel's distance to the nearest wall.
3. **Rooms**: watershed from the most open points down (Haumont 2003, Turecki 2016).
4. **Merge**: neighbouring basins stay apart only where they meet in a narrow place; corridors are
   cut out by thickness, so a hallway is one corridor.
5. **Split**: long corridors become stretches; small pieces, wide bays and open-air layers join;
   areaportals and shut doors cut rooms (`door_split.h`: big doors, paired leaves, `GiveAway`).
6. **Portals**: where two rooms touch, measured at the narrowest place.
7. **Acoustics**: one acoustic space per hallway; volume, surfaces by material, openings, reverb
   time per band (Eyring), refined by rays at Accurate and Ultra (`room_rays.h`).
8. **Doors**: door leaves linked to the portals they cover (`SoundMap::LinkDoors`, again at every
   load, because entity indices shift).

**Quality levels** (`pbs_bake_quality`): 0 Fast (32-unit cubes), 1 Normal (24, finds vents),
2 Accurate (16, reverb measured with rays), 3 Ultra (`adaptive.h`: a coarse pass at Accurate's
size, then fine 12 or 8-unit zones in and around buildings; open air never coarser than Accurate).
A map too big for its level gets bigger cubes in the open, and since beta12 small ones in and round
its buildings at every level, so the air count still fits the memory budget.

**The bake process** (`bake_process.h`): bakes run in `pbs_baker.exe` (`pbs_bake_process 1`), with
a background-thread fallback in the game. With `pbs_bake_refine 1` a Fast bake comes first and the
chosen level replaces it. Estimates of time and peak memory come from a quick air count
(`EstimateAirCount`) and rates (`BakeRates`) that `cl_soundmap.lua` keeps a copy of; the game
learns this PC's speed in `data/pbs/bake_rates.txt`.

**Versions**: `kBakeVersion` (`bake_process.h`) marks bake output changes, so old bakes ask to
rebake (8 at beta8, 11 at beta10, 12 at beta11, 13 at beta12);
`kFormatVersion` (`sound_map.h`) is the payload layout. Every file read is
bounds-checked and size-capped, because a bake can come from another player.

**Loading** (`handover.h`): a saved or shared bake is read, unpacked, linked and its `Propagator`
built on a worker; the game thread only swaps in the ready result (under 5 ms). Lua fetches room
and portal tables in parts over several frames.

**Sound travel** (`propagation.h`): for a sound and the listener, the shortest ways from room to
room through the portals, pulled tight through each opening; bending round an opening's edge loses
per band by the detour (capped per 90 degrees, `TurnLossCapDb`); a shut door costs its
transmission loss; the source's room also passes reverberant energy on to the next rooms (coupled
rooms). The result arrives from the last opening it comes through. In your own room it is computed
in `Play`; in another room the occlusion worker computes it first and the voice waits up to
60 ms (round 14: the search used to cost 2 ms per sound on gm_construct and 140 ms on gm_boreas on
the game thread). The search ends once no way still open could be among the three shortest into your room (round 14).

**Doors at runtime**: `sv_doors.lua` sends how open each door is; `cl_soundmap.lua` maps doors to
portals and calls `SoundMapSetDoor`.

### Other module files

| File | What |
|---|---|
| `cache/cache_file.h/.cpp` | Atomic, validated cache files under `data/pbs/cache/` (format version, map checksum, settings). |
| `diagnostics.h/.cpp` | Heap and thread checks for the map-change crash hunt (tests only). |
| `baker/baker_main.cpp` | `pbs_baker.exe`: sound map and pathing bakes. |
| `version.h` | `PBS_VERSION`, must equal `PBS.VERSION`. |

## 4. How to make common changes

- **Add a setting**: create the convar where it is used (`CreateClientConVar` for players,
  `CreateConVar` for the host), add one entry to `OPTIONS` in `cl_settings.lua` (tab, section,
  label, help, cost, range, `advanced`, `server`), and pass it to the module through
  `cl_engine.lua`'s settings if the module needs it. Presets are in `PRESETS` in the same file.
- **Change the bake**: edit the step in `bake.cpp` (or `door_split.cpp`, `adaptive.cpp`,
  `room_rays.cpp`), add a scene test in `soundmap_tests.cpp` (`bake` or `rooms` mode), bump
  `kBakeVersion` with a comment, and check real maps with `pbs_soundmap_tests ultra <bsp> <level>`.
- **Add a field to the sound map file**: add it at the end of its record in `sound_map.h`, write
  and read it in `sound_map.cpp`, bump `kFormatVersion` if old files can't be read the same way.
- **Change sound travel or the engine**: keep the game thread cheap, add a test to
  `pbs_tests` or `pbs_soundmap_tests` (`engine`, `corners`, `directions` modes), and measure
  before and after.
- **Change the relay protocol**: edit `sh_protocol.lua` on both realms and bump `N.VERSION`.
- **Change bake estimates**: change `BakeRates` in `bake_process.h` and its copy in
  `cl_soundmap.lua` together; `TestUltraEstimateRates` fails if they differ.
