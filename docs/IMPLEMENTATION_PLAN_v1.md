# Physically Based Sound: Implementation Plan

For your review, 2026-10-11. **Nothing gets built until you approve this.**

Short name in code and files: `pbs` (DLL `gmcl_pbs_win64.dll`, console variables `pbs_*`, data folder `garrysmod/data/pbs/`).

---

## 1. What you'll get

A client DLL plus a Lua addon that takes over every 3D world sound in Garry's Mod and plays it through its own audio engine, built on **Steam Audio** (Valve's open-source acoustics library, the one CS2 uses). For each sound, continuously, it works out:

- **Where it is**, with headphone 3D audio (HRTF), so front, back, above and below are clear.
- **How far it is**: quieter, and duller with distance, because air soaks up high frequencies.
- **What's in the way**: walls, props and contraptions muffle it, depending on what they're made of and how thick they are.
- **How it gets to you**: around corners and through doorways, instead of straight through the wall.
- **What room you're in**: echo and reverb calculated from the real shape and materials of the map, including outdoor echoes off buildings and cliffs.
- **Extras**: doppler on fast movers, an optional speed-of-sound delay, ear ringing after big explosions, and muffling when you're underwater or in a vehicle.

Menus, the HUD and music stay vanilla. Anyone without the DLL just hears normal GMod sound.

## 2. What you decided

| Topic | Decision |
|---|---|
| Name | **Physically Based Sound** |
| Where | Peer-to-peer (listen server), usually 4 players. Only needs to work where the mod is installed. |
| Engine | DLL + Steam Audio, "as good as it can get", like GWater2. |
| Listening | Headphones and IEMs, so headphone 3D audio (HRTF) is the core output. One HRTF for now. |
| Realism vs clarity | Realistic by default, with really good settings to tune it. |
| Pain points | Direction, distance, walls not blocking, no room or reverb. |
| "Distortion" | Muffled through walls, echo and reverb, ear ringing after explosions. Not clipping. |
| Reference | CS2-level quality, but its own thing, not a copy. |
| v1 sounds | Guns, explosions, footsteps, physics impacts and breaking, NPCs. |
| Later sounds | Vehicles and engine loops, map ambience, voice chat, radio/music streams, extra layers (gun tails, bullet crack). |
| Physics | All of it: 3D, distance, air absorption, per-material muffling, wall thickness, around corners, room reverb, outdoor echo, doppler, underwater and in-vehicle. |
| Speed-of-sound delay | A toggle that stays out of the way of nuke mods doing their own. |
| Blocking geometry | Everything in the way: map, doors, props, contraptions. |
| Maps | Any map, automatically, with progress and cancel. Settings to delete the cache and rescan the current map. |
| Performance | Presets carry the cost, plus advanced settings for rays, steps, simpler and higher-quality modes. |
| Compatibility (v1) | GWater2, Enhanced Proximity Voice Chat, ARC9, M9K, MW Base, ArcCW, HBOMBS Base Pack, Nuke Pack 4, Garry's Bombs 5 Base, ActMod, GWarheads, GMissiles, DrGBase NPCs. |
| Not needed | VRMod support. |
| Gamemodes | Built for Sandbox, works in others. |
| Settings | Its own window. A/B (vanilla vs new) on a key you can enable there. Debug view included. |
| Builds | Small, frequent drops you can test. |
| Release | Private for now. An installer with **Full** (DLL + Lua) and **DLL only** modes. |
| v1 is done when | 3D audio, distance, and most of the milestone list work (section 11). |
| Your role | Mainly testing. I build, install build tools and launch GMod. You remove workshop mods and maps while I test. |

---

## 3. How it fits together

```
 GMod (your game)                                Our DLL  gmcl_pbs_win64.dll
 ┌─────────────────────────────┐                ┌──────────────────────────────────────┐
 │ Server Lua (host)           │                │ Sound bank: decodes .wav/.mp3 once,  │
 │  catches sounds as they're  │──net msg──┐    │ caches in RAM                        │
 │  emitted, stops the vanilla │           │    │                                      │
 │  version, sends to clients  │           ▼    │ Scene: map + props as triangles,     │
 ├─────────────────────────────┤     ┌─────────┐│ with acoustic materials (Steam Audio)│
 │ Client Lua (each player)    │────▶│ Lua API │▶│                                      │
 │  catches predicted sounds   │     └─────────┘│ Simulation thread: occlusion,        │
 │  (your own gun), footsteps, │                │ transmission, reflections, pathing   │
 │  player/entity positions,   │                │                                      │
 │  settings window, map loader│                │ Audio thread: per-sound effects,     │
 └─────────────────────────────┘                │ HRTF, mix, then straight to your     │
                                                │ headphones (Windows WASAPI)          │
                                                └──────────────────────────────────────┘
```

- **Lua decides what to play.** It catches sounds, reads the sound files through GMod's own file system (so sounds inside workshop addons and VPKs work), and tells the DLL where things are each frame.
- **The DLL does all the audio** on its own threads, so most of the work stays off the game's main thread. That's what keeps the FPS cost low.
- **Our audio goes straight to your output device**, next to GMod's own (which then only plays menus, HUD, music and anything not covered yet). It follows GMod's volume, pauses with the game, and mutes when the window loses focus if GMod does.
- **Why "DLL only" works for friends:** in a peer-to-peer game, the host's addon sends its client Lua to everyone who joins. So only the host needs the full install, and friends only need the DLL.

### Libraries

| Library | Why | License |
|---|---|---|
| Steam Audio 4.8.1 (Feb 2026) | HRTF, occlusion, transmission, reflections, pathing. Includes Intel Embree for fast CPU ray tracing. | Apache-2.0 |
| miniaudio + dr_wav / dr_mp3 | Audio output and decoding | Public domain / MIT-0 |
| gmod-module-base (Facepunch) | Talking to GMod's Lua | Facepunch's headers |

Everything installs into `garrysmod/lua/bin`, like GWater2. Our DLL loads Steam Audio from that folder by full path, so nothing has to go next to `gmod.exe`.

## 4. Catching the sounds

This is the trickiest GMod-specific part. GMod only tells a client about a sound in its own `EntityEmitSound` hook if that client emitted it itself. Server sounds skip the client hook entirely. So capture runs on both sides:

1. **Server sounds** (NPCs, explosions, impacts, other players' guns, ARC9 shots, which ARC9 sends to everyone): the server's `EntityEmitSound` hook stops the vanilla sound and sends a compact network message (sound, entity, position, volume, pitch, level, channel, flags, start time) to every client.
2. **Your own predicted sounds** (your gun, so it fires with zero delay): the client hook catches these locally. The server leaves the shooter out of its message using `GetPredictionPlayer()`, mirroring the engine. Because GMod's `Entity:EmitSound` doesn't always respect that (a known GMod bug), clients also drop exact duplicates (same entity, same sound, within a few milliseconds).
3. **Footsteps** go through `PlayerFootstep`. NPC and DrGBase footsteps go through `EmitSound` and are caught in step 1.
4. **Other routes:** `sound.Play` and `EmitSound(pos)` (ArcCW plays some sounds this way), explosion effects (`env_explosion`, `util.Effect("Explosion")`), and the explosive addons' own systems (section 9) get small wrappers.
5. **Stop and change messages:** when something stops or changes a sound (a reload cut short, a loop ending), that goes to the DLL too, so nothing keeps playing that shouldn't.

UI sounds (`surface.PlaySound`, emits on entity index -2) stay vanilla.

A **coverage logger** (debug setting) lists every sound, which route caught it, and anything that slipped through vanilla. In the first drops it shows whether a deeper engine-level hook inside the DLL is worth its fragility for sounds Lua never sees. An existing Lua-only reverb addon (Dynamic Weapon Reverb) uses the same server-to-client relay and its author notes it isn't reliable in every case, so this gets measured from day one.

**Players without the DLL** still get the message. Their client plays it the vanilla way, so a friend who hasn't installed it yet isn't left in silence.

**Sound details handled:** soundscripts (random wave picks, pitch and volume ranges, levels), Source's wave prefixes (`^` near/far variants crossfaded by distance, `)` spatial stereo, `#` and others), stereo gunshot files (folded to a point source with an adjustable width), Source's 11/22/44.1 kHz files resampled to the output rate, and game timescale (slow-mo lowers the pitch).

## 5. The physics, feature by feature

| Feature | How it's done |
|---|---|
| **3D direction** | Steam Audio binaural rendering with its built-in HRTF and smooth interpolation. |
| **Distance** | A curve derived from each sound's Source sound level, so loud guns carry far and footsteps don't. A "distance scale" slider. |
| **Air absorption** | 3-band (low/mid/high) loss over distance. Far sounds lose their crack. |
| **Occlusion** | Rays from you to a sphere around the source (Steam Audio's volumetric occlusion), so muffling fades in smoothly as a sound goes behind cover instead of snapping. Sample count is a setting. |
| **Transmission per material** | Each surface gets a material with 3-band absorption, scattering and transmission. Glass and thin wood let a lot through, concrete very little and only the lows. |
| **Wall thickness** | Our own pass: trace through the blocking geometry, measure how far the ray travels inside each solid and what it's made of, and turn that into a 3-band loss (heavier and thicker means darker and quieter). Steam Audio then applies it. Low settings fall back to per-surface transmission. |
| **Around corners and through doors** | Steam Audio **pathing**: probes are placed through the map on first load, the shortest open routes between them are baked, and a sound behind a wall comes from the doorway it can actually travel through. Paths re-check live when a door closes or a prop blocks them. |
| **Room reverb** | Steam Audio reflections, ray-traced against the real map with the real materials. Low and Medium use one shared "listener room" reverb (cheap, still geometry-based). High and Ultra give each nearby loud sound its own reflections, so a gunshot in the next room sounds like that room. |
| **Outdoor echo** | The same reflections with longer ray range and duration, and the sky treated as fully absorbing, so you get slapback off buildings and cliffs and dry open fields. |
| **Moving geometry** | Doors and other brush entities, props and contraptions become moving meshes that update as they move. Settings: minimum size, detail (box or convex hull), how many, how often. |
| **Doppler** | Pitch shift from relative velocity, with an amount slider. |
| **Speed-of-sound delay** | Each sound starts after distance ÷ 343 m/s. A toggle. Auto-skipped for explosive addons that already delay their own sounds. |
| **Ear ringing** | A loudness meter at your ears. Past a threshold you get muffling, ducking and a fading ring. Toggle plus intensity. |
| **Underwater** | You underwater: everything heavily low-passed. Source underwater and you're not: strong transmission loss. |
| **Inside a vehicle** | Outside sounds pass through a "cabin" filter. |
| **Clarity floor** | A realism slider plus a minimum-audibility floor for important sounds (gunshots, explosions, player footsteps), so realism never makes the game unplayable unless you set it to. |

## 6. Map processing

When a map loads:

1. **Read the map.** The DLL parses the `.bsp`, which Lua reads through GMod's file system, so workshop maps inside `.gma` files work. That covers world faces, displacements, static props, and brush entities like doors. Tool textures (nodraw, triggers, skybox) are skipped.
2. **Assign materials.** Each texture's `$surfaceprop` (concrete, metal, wood, glass, dirt…) maps to an acoustic material. GMod's own surface data (density, thickness) seeds the defaults. Props use their model's surface property. There's an editable override file at `garrysmod/data/pbs/materials.json`.
3. **Build the scene** for Steam Audio and save it to the cache.
4. **Bake pathing probes.** This is the slow part, and it runs **in the background while you play**. Sounds already have 3D, occlusion and reverb, and around-corner pathing switches on when the bake finishes.

**UI:** a small progress display ("Processing map: 63%", plus the current step) and a **Cancel** button. Cancelling keeps everything except pathing for this session.
**Cache:** `garrysmod/data/pbs/cache/<map>_<checksum>.bin`, so an updated map version is reprocessed automatically.
**Settings:** "Rescan this map" and "Delete cache" (this map or all maps), with the total cache size shown.

## 7. Settings window

Its own window, opened from a spawnmenu button or `pbs_menu` (so it works in any gamemode). Everything is also a console variable (`pbs_*`).

- **Preset:** Off (vanilla) · Low · Medium · High · Ultra · Custom. Each shows its expected cost.
- **Feel:** realism, clarity floor, occlusion strength, transmission strength, reverb amount, distance scale, doppler amount.
- **Features:** a toggle for each physics feature in section 5, including a "simple physics" mode.
- **Quality (advanced):** reflection rays, bounces, reverb length, occlusion samples, transmission rays, thickness tracing, probe spacing, simulation update rate, max simultaneous 3D sounds, moving-object detail, size filter and limit, worker threads.
- **Effects:** speed-of-sound delay, ear ringing (on/off and intensity).
- **Map:** processing status, rescan, delete cache.
- **Audio:** HRTF on/off, output device, latency/buffer size, volume.
- **Debug:** A/B key (off until you enable it and pick a key; flips live between vanilla and new), debug overlay (rays, paths, occlusion and reverb per sound), coverage logger, performance stats (ms per frame, active sounds).

## 8. Performance

| Preset | Target FPS cost | What changes |
|---|---|---|
| Low | ≤ 2% | Shared listener reverb, few rays, single-ray occlusion, box-shaped props, coarse probes |
| Medium (default) | ≤ 5% | Smooth occlusion, thickness tracing, more rays |
| High | ≤ 10% | Per-source reverb for nearby loud sounds, convex-hull props, finer probes |
| Ultra | unlimited | Everything up |

- Heavy work runs on worker threads. The game thread only gathers positions and sends events.
- **Sound priority:** with many sounds (NPC battles, explosion spam), the loudest and closest get full processing. Quiet and far ones get a cheaper path or are paused silently until they matter, so a 4-player NPC fight with explosions stays smooth.
- Presets get **calibrated on your PC** once testing starts (Medium is the default until then).

## 9. Compatibility

What I found in the public source code, and what each addon needs:

| Addon | Finding | Plan |
|---|---|---|
| **ARC9** | Shots go through `EmitSound`, sent to everyone. Guns with indoor variants mix indoor/outdoor sounds from their own traces (`GetIndoor`), plus separate "distant" layers. | Caught by the server path. While our mod is on, force ARC9's "outdoor" (dry) mix so our reverb supplies the room instead of doubling it. Distant layers are kept and propagated like any other sound. |
| **ArcCW** | Most sounds use `EmitSound`, some use `sound.Play`. | The `sound.Play` wrapper covers it. Check its indoor and distant options the same way as ARC9. |
| **MW Base, M9K** | Not checked yet. | Expected to work via `EmitSound`. Checked during the compatibility pass. |
| **Garry's Bombs 5** (and very likely HBOMBS, Nuke Pack 4, GWarheads, which share its design) | An expanding invisible "shockwave sound" entity plays the explosion sound directly on each player when the wave reaches them, with its own speed setting. It sounds the same from every direction. | An adapter recognises these, moves the sound back to the blast position, keeps their timing (so our delay is skipped), and runs it through occlusion and reverb. Big blasts then come from where they happened. |
| **GMissiles** | Not checked yet. | Same approach as the bomb packs if it shares the design. |
| **DrGBase NPCs** | `EmitSound`, `EmitFootstep`, `util.Effect("Explosion")`, and a few `surface.PlaySound` UI-style sounds. | Caught by the normal routes. UI-style ones stay vanilla. |
| **Enhanced Proximity Voice Chat** | Voice is untouched in v1. | Make sure nothing conflicts. Voice through walls comes later. |
| **ActMod** | Emote music and streams. | Stays vanilla in v1. Footsteps and impacts during emotes still go 3D. |
| **GWater2** | Its own DLL. | Make sure both load together. Use GWater2 water for underwater muffling if it exposes that. |

The bomb packs other than GB5, MW Base, M9K, GMissiles and ActMod aren't public on GitHub. To check them I need to read their Lua in your workshop folder (read only), ideally before you remove them. For the compatibility pass at the end I'll also need those addons installed again (just those).

## 10. Testing

**What I can do (I can't hear):**
- **Offline render tests:** a small test program renders scenes to `.wav` (a sound behind 10 cm of wood vs 50 cm of concrete, a corridor, a large hall) and checks the numbers: levels per frequency band, reverb decay time, left/right timing. This catches regressions without ears.
- **In-game checks** on a clean install with stock maps (gm_construct, gm_flatgrass): Lua errors, crashes, frame-time cost with the mod on and off, and scripted scenarios (spawn emitters, move the listener, open and close doors).
- **Sound emitter tool:** a toolgun tool that places a looping or repeating sound anywhere, for behind-the-wall and around-the-corner tests.

**What you do:** each drop comes with a short listening checklist (what to try and what it should sound like). Workshop maps are yours to test, and a session with friends at the end.

## 11. Milestones and drops

You get small, frequent drops inside each milestone, installed straight into your GMod, each with a few lines on what changed and what to listen for.

| # | Milestone | Example drops | You can test |
|---|---|---|---|
| **M0** | **Setup** | Build tools, git, empty DLL loads in GMod, addon skeleton linked in | It loads without errors |
| **M1** | **Capture + 3D** | (1) emitter tool through the new engine with HRTF; (2) distance and air absorption; (3) server/client capture for all routes + A/B key; (4) doppler, speed-of-sound toggle, settings window shell, coverage logger | Direction and distance, compared live against vanilla |
| **M2** | **Map + materials + muffling** | (1) BSP reading with progress/cancel/cache/rescan; (2) occlusion; (3) per-material transmission; (4) wall thickness + debug overlay | Walls block sound, and wood sounds different from concrete |
| **M3** | **Reverb + echo** | (1) shared listener reverb; (2) per-source reverb on High/Ultra; (3) outdoor echo; (4) presets calibrated on your PC | Rooms, halls and outdoors sound different |
| **M4** | **Around corners + moving stuff** | (1) pathing bake in the background; (2) doors; (3) props and contraptions | Sound comes from the doorway, and closing a door changes it |
| **M5** | **Coverage + compatibility + polish** | One drop per addon group in section 9; underwater; in-vehicle; ear ringing; finished settings; installer | Everything, the way you actually play, then with friends |

**v1 = M1 to M4 plus the compatibility pass.** Polish items from M5 that aren't ready can slip to v1.1 without holding v1.

**Later versions:** vehicles and loops, map ambience and soundscapes, voice chat with occlusion and reverb, radio/music streams in 3D, gun tails and bullet crack/whizz, HRTF picker.

## 12. Installer

A small Windows installer for you and your friends:

- **Full install:** the DLL files into `garrysmod/lua/bin`, and the Lua addon into `garrysmod/addons/physically_based_sound`. For the host, or for singleplayer.
- **DLL only:** just the DLL files. For friends joining your game, who get the Lua from you automatically.
- **Uninstall**, and a check that GMod is on the 64-bit (x86-64) branch, since the DLL needs it.

It finds GMod through Steam's library list, so nobody has to dig for folders.

## 13. Risks

| Risk | What I'll do |
|---|---|
| Some sounds never reach Lua | The coverage logger measures it in the first drops. If it matters, add an optional engine-level hook in the DLL. |
| The server-to-client relay misses edge cases (doubled or missing shots) | Duplicate filter, stop/change forwarding, and per-weapon-base testing in M1 and M5. |
| GMod updates break the DLL | By default the DLL only uses GMod's stable Lua interface, which rarely breaks. An engine hook would raise this risk, which is why it'd be optional. |
| Pathing bake is slow on huge maps | Runs in the background, has a probe-spacing setting and cancel, and is cached. |
| Too many moving props | Size filter, cap, box shapes, lower update rate for slow movers. |
| Our audio drifting out of sync with the picture | A small output buffer (~10–20 ms), with latency in the settings. |
| Explosive addons with custom sound systems | Per-addon adapters (section 9). |
| I can't hear the result | Offline numeric tests plus your listening checklists. Your ears decide the tuning. |

## 14. Workflow

- **Version control: local git inside the work folder.** It's a hidden `.git` folder, so to you it's just normal folders and files. It gives me a full history to undo any change that breaks something. Nothing goes online.
- **Code lives in the work folder.** A script links the addon into `garrysmod/addons` and copies the DLLs into `garrysmod/lua/bin` for each drop.
- **Tools I'll install** (you approved): Visual Studio 2022 Build Tools (C++), CMake. Git is already on this PC.
- **Third-party licenses** (Steam Audio's Apache-2.0 and others) are bundled with the installer even while the mod is private.

### Folder layout

```
GMOD SOUND SYSTEM/
  addon/          the GMod addon (Lua): autorun, client, server, shared, emitter tool, settings window
  module/         the DLL (C++, CMake): Lua bindings, sound bank, mixer, BSP reader, scene, simulation
    third_party/  steam-audio, miniaudio, dr_libs, gmod-module-base
  installer/      the Full / DLL only installer
  tools/          link/copy scripts, offline render test program
  docs/           this plan, listening checklists, materials table
```

## 15. After you approve

1. Install VS 2022 Build Tools and CMake, set up git and the folder layout.
2. Build an empty `gmcl_pbs_win64.dll` that loads in your GMod and prints a hello in the console. That's the first drop.
3. Start M1 with the emitter tool playing through Steam Audio.
