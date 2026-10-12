# Physically Based Sound (PBS): Implementation Plan v2

Revised 2026-10-11 from your consolidated corrections. Work proceeds milestone by milestone, starting with M0.

Previous version: `docs/IMPLEMENTATION_PLAN_v1.md`. **Approved by you on 2026-10-11.**

**Tags used throughout**
- **[V-Dn]** verified against doc *n* in Part E.
- **[H-n]** hypothesis to test in game, listed in Part C with the milestone that tests it.
- **[D]** a design decision of mine, not a claim about GMod or Steam Audio.

**Contents.** Part A: the revised plan (sections A0 to A20). Part B: changelog. Part C: assumptions to test. Part D: acceptance criteria and risk register. Part E: doc links.

---

# Part A: The plan

## A0. My review of your corrections

I checked every version-sensitive claim. Almost all of them hold, and the plan adopts them. Where I refined or added something:

1. **Ear ringing (your §8).** `hook.Add` returning `true` would also block every other addon's `OnDamagedByExplosion` hook [V-D17]. Instead, PBS wraps the gamemode's own `GM:OnDamagedByExplosion` function, and only while PBS ringing is on. Other addons' hooks still run [H-20].
2. **Recipient filters (your §4).** Agreed that `EmitSoundInfo` has no filter field [V-D3]. Refinement: PBS also wraps the Lua sound functions (`EmitSound`, `Entity:EmitSound`, `sound.Play`). When an addon passes an explicit filter, that exact audience is attached to the event [H-06]. Only engine-originated sounds use the attenuation-based approximation. Anything still ambiguous stays vanilla.
3. **Joining and no-DLL clients (your §4).** Once the server hook returns `false`, nobody gets the vanilla sound. So "joining clients hear vanilla" needs a mechanism: the server **re-emits the vanilla sound with a recipient filter** listing only the clients that aren't PBS-ready (no DLL, or not yet past `InitPostEntity`). `EmitSound` takes a filter argument [V-D5]. If no PBS-ready client is in the audience, PBS doesn't suppress at all.
4. **Steam Audio threading (your §12).** Added: `iplSceneCommit` "cannot be called concurrently with any simulation functions" [V-D38]. That puts moving-geometry transform updates behind the same gate as scene and probe changes.
5. **Sound characters (your §6).** Source defines two more prefixes than your list: `?` (user voice data) and `}` (fast, low-quality pitch shift) [V-D30]. Also, the engine's parser skips any number of prefix characters even though the comment says "1st 2 chars", so PBS parses all of them.
6. **Coverage cross-check (your §2).** Besides `snd_show`, the Source cvar `snd_showstart` may print every sound start to the console. Logged with `con_logfile`, it can be diffed against the PBS hook log [H-08]. This is still not proof of completeness, and the report says so.
7. **Entity-index reuse (your §5).** Events carry a small per-index generation counter that the server bumps on entity removal [D]. Late events for a reused index are then detected instead of guessed.
8. **Lip sync (your §9).** The Source SDK drives NPC mouths from the engine's own wav playback [V-D31]. Suppressing vanilla speech will very likely break lip sync, so the M3 decision starts from that.

Everything else in your list is adopted as written. Part B maps each item to where it landed.

## A1. Goals (unchanged)

Replace GMod's 3D world sound with physically based audio built on Steam Audio:
- Headphone 3D direction (HRTF), distance, and air absorption.
- Occlusion, plus transmission through materials with wall thickness.
- Sound travelling around corners and through doorways (pathing).
- Room reverb and outdoor echo from the real map geometry.
- Doppler, an optional speed-of-sound delay, ear ringing, and underwater and in-vehicle muffling.
- Moving geometry blocks sound: doors, props, contraptions.

Menus, the HUD, music and UI sounds stay vanilla (`surface.PlaySound` is unspatialised since the September update [V-D1]).

## A2. Decisions from your answers (unchanged unless marked)

| Topic | Decision |
|---|---|
| Name | Physically Based Sound. Code name `pbs`. |
| Play setup | Peer-to-peer listen server, usually 4 players. Works only where installed. |
| Engine | C++ client module + Steam Audio 4.8.1 [V-D35], with its own audio output. Lua does capture and game logic. |
| Listening | Headphones/IEMs, one HRTF for now. |
| Settings | Own window. A/B on an optional key. Debug view. Presets plus advanced settings. |
| Sounds in v1 | Guns, explosions, footsteps, physics impacts, NPCs (**NPC speech stays vanilla until the M3 decision**, changed). |
| Later | Vehicles and loops, map ambience, voice chat, radio/streams, extra layers. |
| VR | Not needed. |
| Release | Private. Installer with Full and DLL-only modes. |
| Builds | Small, frequent drops. |
| **Platform** | **Public branch, 64-bit client selected in Steam's launch options.** The x86-64 beta isn't required [V-D1] (changed). |
| **Testing** | **Default test environment is your real addon set**, isolated afterwards with `-noworkshop` (changed, from your corrections). |
| **Engine hooks** | **None in the normal build** (changed). |

## A3. Architecture (core kept)

```
Server Lua (host)                    Client Lua (each player)              C++ module gmcl_pbs_win64.dll
- observer/capture hooks             - capture of local/predicted sounds   - sound bank (decode on worker)
- relay: batched, numbered events    - relay receiver, dedupe, lifecycle   - scene + materials (Steam Audio)
- vanilla re-emit for non-PBS        - asset reader (bounded chunks)       - simulation threads (direct,
  clients (filtered, tagged)         - listener/entity state per frame       reflections, pathing)
- budgets, queues, instrumentation   - settings window, map UI             - audio thread: effects, HRTF,
                                     - fallback to vanilla on any miss       mix, master limiter → WASAPI
```

Hard rules [D]:
- Worker and audio threads **never call Lua**. Lua calls into the module from the main thread only.
- **No file IO, decoding or heavy allocation on the audio thread.**
- **No memory patching, sigscans or detours** of engine code in the normal build. Lua function wrappers are allowed.
- **Any failure falls back to vanilla playback** instead of silence.

## A4. Platform and module loading

- 64-bit Windows client builds ship for every game version, chosen in Steam's launch options [V-D1]. The exact Steam wording gets confirmed on your PC [H-02].
- Before `require`: check `jit.arch == "x64"` [V-D23] and `jit.os == "Windows"`, then `util.IsBinaryModuleInstalled("pbs")` [V-D24]. Architecture is never inferred from `BRANCH`.
- If the check fails, the settings window shows how to pick the 64-bit client (or how to install the DLL), and PBS stays fully vanilla.
- Naming: `gmcl_pbs_win64.dll` in `garrysmod/lua/bin`, loaded with `require("pbs")` [V-D26, V-D25]. The wiki table still says "x86-64 branch is required", which predates the September update, so loading on the public 64-bit client is tested first in M1 [H-01].
- Steam Audio's `phonon.dll` is loaded from `garrysmod/lua/bin` by full path (delay-load) [H-18].
- The module may be closed and reopened on every map. Static state is reset on open and nothing is assumed to persist [H-23].
- The installer validates architecture (a 64-bit client present) and DLL presence. It doesn't check branch choice.

## A5. Sound capture

### A5.1 Coverage audit comes first (M0, Lua only, no DLL)

An observer addon, `pbs_audit`, runs before any interception exists.
- **Observer hooks return nothing.** They never alter, suppress or delay vanilla playback.
- **Logged per event:** route, realm, sound name, resolved soundscript (via `sound.GetProperties` [V-D12]), entity index and class, position, channel, volume, pitch, sound level, flags, timestamp [V-D3].
- **Logs:** server and client logs are kept separate.
- **Summaries:** captured, duplicated, unresolved, "shadowed" (another addon's hook returned first, inferred from wrapper-seen but hook-unseen events), and "possibly missed" (from the `snd_show` / `snd_showstart` cross-check and scenario expectations only). It never claims to detect sounds no hook reports.
- **Cross-check** against `snd_show`, which now tags SV/CL sounds [V-D1]. It may need `sv_cheats 1` in test sessions [H-08].
- **Stress mode:** dense NPC fights and overlapping explosions, recording events and estimated bytes per tick per client using the A6 encoding.
- **Environment:** your real Workshop collection, current build only. The September update fixed Lua stack corruption in the `EntityEmitSound` hook [V-D1], so older community findings may be stale.
- **Scenario checklist,** each marked supported / unsupported / unverified:
  - NPC dialogue, scripted sequences, Combine/Metrocop radio and sentences. An older wiki revision said the hook didn't fire for these; the bug was later marked fixed and removed [V-D43], [H-03].
  - Weapon fire for each installed base, and client-predicted shots [H-04].
  - Physics and bullet impacts, and explosions (`env_explosion`, `util.Effect("Explosion")`).
  - `CreateSound`/`CSoundPatch` create, play, change and stop [V-D10], [H-05].
  - `sound.Play` [V-D11], `EmitSound(pos)` [V-D5], `Entity:EmitStepSound` (new) [V-D9], `PlayerFootstep` [V-D8].
  - Engine-side starts and stops, and sounds sent to one player via a recipient filter.
  - Duplicates from relay plus prediction.
  - Sounds before map init, around entity removal, and during map transitions.
  - NPC lip sync and captions with vanilla playback, as the baseline for the M3 decision.

### A5.2 Capture routes (built in M3, only for routes the audit marks supported)

1. **Server sounds:** the server `EntityEmitSound` hook [V-D2]. GMod doesn't call the client hook for server-played sounds unless the client also emitted them [V-D2], which is why the relay exists.
2. **Client-predicted sounds:** the client hook catches the shooter's own shots locally. The server leaves out `GetPredictionPlayer()` [V-D6], [H-07], mirroring `SuppressHostEvents` [V-D7]. `Entity:EmitSound` doesn't respect `SuppressHostEvents` (GMod issue 2651) [V-D4], so a duplicate filter is mandatory.
3. **Lua wrappers** for `EmitSound`, `Entity:EmitSound`, `sound.Play`, `CreateSound`/`CSoundPatch`, `Entity:EmitStepSound`. They attach the explicit filter and other context to the event the hook sees [H-06], and cover routes the hook misses.
4. **Footsteps** via `PlayerFootstep` [V-D8].
5. **Addon-specific adapters** (A18).

### A5.3 Hook ordering

GMod stops at the first non-nil hook return [V-D17, V-D18]:
- Another addon returning first hides the event from PBS. The audit reports these as "shadowed".
- PBS returning `false` hides the event from later addons. PBS returns `false` only for sounds it has fully taken over.
- Both behaviours are documented in the compatibility report.

### A5.4 What stays vanilla

- UI sounds (entity index `-2` [V-D5], `surface.PlaySound`).
- NPC speech until the M3 decision.
- Sounds with an undeterminable audience.
- Map ambience and soundscapes (later version).
- Anything on a route the audit marks unsupported.

## A6. Network protocol and budget

**Limits** [V-D15, V-D16]:
- 65,533 bytes per message.
- About 256 KB internal buffer; overflowing it kicks the client.
- Not reliable until the client's `InitPostEntity`.
- Unreliable data is discarded first when a packet is too large.

**Event encoding** [D]:
- **Batching:** one batched message per tick per client, not one per sound. No `net.WriteTable` for routine events.
- **Sound IDs:** numeric, with a registration protocol over the reliable channel. When a client gets an unknown ID, it requests registration and plays that event vanilla meanwhile.
- **Positions:** quantised to 16-bit signed per axis at 0.5-unit precision (about 1.3 cm), covering ±16,384 units.
- **Other fields:** volume 8 bits, pitch 8, level 9, channel 4, flags 11, start offset 10 bits (ms within the tick window).
- **Entity:** index 13 bits plus a 4-bit generation counter.
- **Size:** estimated ~20 bytes per start event. Measured in the M0 stress mode.

**Channels** [D]:
- **Unreliable** (`net.Start(name, true)` [V-D15]): disposable events like footsteps, impacts and one-shot gunshots.
- **Reliable:** ID registration, loop start/stop and explicit stops.

**Budgets** [D], with initial values recalibrated from M0 data:
- Per-client queues, with 1,000 bytes and 48 events per tick per client.
- Priority-based dropping: quiet and far events go first, and predicted or nearby gunshots go last.
- The unreliable channel is budgeted too. Community reports of stalls under heavy unreliable traffic aren't verified [H-12].

**Instrumentation:** bytes and events per tick, drops, queue size, and overflow warnings, shown in the debug view.

**Loss tolerance:**
- A lost start just isn't heard (or plays vanilla on a registration miss).
- A lost stop is covered by loop expiry and periodic reconciliation (A7). No instance can live forever.

**Audience:**
- An explicit Lua filter (via wrappers) is used as-is.
- An engine-originated sound uses a PAS / sound-level based recipient set [H-09].
- If the audience can't be determined, the sound stays vanilla.
- Per-player sounds (hit markers, notifications) are never broadcast.

**Readiness:** the relay only targets clients that are past `InitPostEntity`, have the module loaded, and have acknowledged the protocol version. Everyone else gets a server-side vanilla re-emit with a recipient filter [V-D5], tagged so PBS's own hook ignores it.

**Gate:** a network stress test must pass before PBS suppresses any vanilla sound.

## A7. Sound instances, lifecycle and channels

- **Instance identity:** server event ID or client-local ID, plus entity, entity generation, channel and sound.
- **States:** start → (update)* → stop | natural end | expired.
- **Channel rules:** same entity + same channel replaces the previous sound, except `CHAN_STATIC` [V-D13]. `CHAN_AUTO` behaviour is tested [H-10].
- **Change flags:** `SND_STOP`, `SND_CHANGE_VOL`, `SND_CHANGE_PITCH`, `SND_STOP_LOOPING` are forwarded as control events [V-D14].
- **Entity removal** stops that entity's voices (with a short fade). The generation counter makes late events for a reused index harmless.
- **Engine-side stops** that never reach Lua [H-11] are handled by watchdogs:
  - One-shots are bounded by their decoded duration.
  - Loops need a heartbeat (server reconciliation every 2 s) or expire after a bounded time.
  - This approximation is documented: a loop the engine stops silently can linger up to the expiry time.
- **Cleanup:** all voices on disconnect, map change and shutdown.
- **Re-emit tags:** PBS's own vanilla re-emits and client fallback plays are tagged, so neither hook captures them again in a loop.

## A8. Source sound-file semantics

- **Resolve first:** soundscripts (random wave pick, pitch and volume ranges, level, channel) are resolved [V-D12] before decode or spatialisation is chosen.
- **Prefixes** are parsed per the Source SDK definition [V-D30]. Any number may appear; behaviour in GMod is tested [H-14].

| Char | Meaning | PBS handling |
|---|---|---|
| `^` | distance variant: left = near, right = far | crossfade by distance; **never folded to mono** |
| `)` | spatialised stereo | stereo emitter with width |
| `#` | bypasses DSP | no PBS reverb send |
| `@` | omnidirectional | distance falloff, no direction |
| `<` | direction cone: left = front-facing, right = rear-facing | mix by source facing |
| `>` | Doppler-encoded stereo: left incoming, right outgoing [V-D30] | crossfade by approach/recede; **PBS doppler disabled for it** |
| `*` | streamed | streamed decode path |
| `!` | sentence | stays vanilla until the M3 speech decision, then resolved to word files |
| `?` | user voice data | never captured |
| `}` | fast pitch shift | ignored (PBS always uses quality resampling) |

- **Ordinary stereo gunshots** (no prefix) get a separate path: folded to a point source with adjustable width.
- **Formats:** `.wav` and `.mp3` at 11025 / 22050 / 44100 Hz [V-D29], including MS-ADPCM wavs (common in HL2) [H, checked in decoder tests].
- **Mouth attachment:** `CHAN_VOICE` / `CHAN_VOICE2` sounds from entities with a `mouth` attachment are positioned at that attachment, as the Source SDK does [V-D31].

## A9. Sound loading (first-play latency)

- Lua reads assets through GMod's file system (`file.Open` with `"GAME"`), large files in bounded chunks across frames, and hands the module an owned buffer [H-17], [H-25]. The module decodes on a worker.
- **Preload** on weapon equip and NPC spawn, plus on-demand when a sound is first relayed, within a memory budget (default 256 MB, LRU) [D].
- **If a sound isn't ready**, that instance plays vanilla instead of being dropped.
- **Tracked:** hits, misses, load time, failures, and memory.

## A10. Audio pipeline and physics (features unchanged)

| Feature | How |
|---|---|
| 3D direction | Steam Audio binaural effect, default HRTF, bilinear interpolation [V-D41] |
| Distance | curve from the Source sound level, distance-scale slider |
| Air absorption | 3-band |
| Occlusion | volumetric (source as a sphere, N samples) [V-D37], sample count in settings |
| Transmission | per-material 3-band, `numTransmissionRays` surfaces [V-D37] |
| Wall thickness | PBS traces brush solids for path length per material and computes 3-band values. These are passed to the direct effect's transmission inputs, which take 3-band coefficients [V-D39]. |
| Pathing | baked probes (`iplPathBakerBake`), run on its own thread [V-D41, V-D37] |
| Room reverb | shared listener reverb first, then per-source reverb |
| Outdoor echo | longer reflection range and duration, sky fully absorbing |
| Moving geometry | instanced meshes with transform updates [V-D41], behind the scene gate (A14) |
| Doppler | from relative velocity, except `>` sounds |
| Speed-of-sound delay | toggle, skipped for addons with their own delay |
| Ear ringing | A12 |
| Underwater / vehicle | listener and source state filters |
| Clarity floor | minimum audibility for important sounds |

### A10.1 Units and coordinates

- Steam Audio is right-handed: +X right, +Y up, −Z ahead [V-D36], in metres [V-D40].
- Source is X forward, Y left, Z up. Mapping: `sa = s · (−y, z, −x)`, with `s = 0.0254 m/unit` to start [H-15].
- **One conversion module** applies the same transform to positions, velocities, geometry, probes, thickness, delay and doppler. No ad-hoc conversions anywhere else.
- **Automated tests:**
  - A scale test: a known-size object measured in the exported scene via `iplSceneSaveOBJ` [V-D38].
  - "A source on the listener's right is louder in the right ear", which catches mirrored axes.

## A11. Output safety and A/B

- **Master limiter** after everything (voices, reflections, reverb, effects). On by default, with:
  - a configurable ceiling (default −1 dBFS);
  - sane attack and release (about 1 ms and 100 ms);
  - true-peak control via 4× oversampled peak detection if CPU allows [D].
- **Ear-ringing tone** capped separately (default −18 dBFS).
- **Bounded controls:** every gain and effect control has hard bounds.
- **Stated in the settings window and docs:** software limiting is not hearing protection.
- **A/B is loudness-matched:** both paths are measured on a reference signal set and trimmed to within 1 dB.
- **Vanilla baseline for comparisons:** Headphones speaker config, High audio quality, "Enable Stereo Enhancements" on [V-D1]. Your config is currently 7.1, which would need changing for the baseline. Remaining differences are recorded with each listening test.

## A12. Explosion ear ringing

- Vanilla: the base gamemode's `GM:OnDamagedByExplosion` (server-side) calls `Player:SetDSP(35, false)` [V-D19, V-D20].
- **PBS ringing off:** nothing is touched.
- **PBS ringing on:** PBS wraps `GAMEMODE.OnDamagedByExplosion` so the vanilla DSP isn't applied for that player. It doesn't use `hook.Add` returning `true`, which would also skip every other addon's handler [V-D17].
- Gamemodes that override the function their own way are detected and reported [H-20].
- **Tested** in Sandbox plus one other gamemode.

## A13. NPC speech, lip sync and captions

- **Until the M3 decision, NPC speech (CHAN_VOICE, sentences) stays vanilla.**
- **What M3 tests:** whether suppression breaks mouth movement, captions, or gamemode/addon dialogue hooks. The SDK drives mouths from engine wav playback [V-D31], so lip sync breaking is expected [H-13].
- **Near-zero-volume vanilla playback** (keeping the mouth envelope) is a hypothesis to test, not a solution.
- **Outcome documented:** take over, leave vanilla, or a list of exceptions.

## A14. Geometry and materials

- **World geometry is classified by BSP brush CONTENTS, not texture names** [V-D32]:
  - `CONTENTS_SOLID` and `CONTENTS_WINDOW` block.
  - `CONTENTS_GRATE` is treated as mostly open.
  - `CONTENTS_PLAYERCLIP` and `CONTENTS_MONSTERCLIP` are excluded.
  - Water is a separate medium.
- **Thickness tracing** uses brushes, which are closed convex solids, so entry and exit are well defined. Nodraw sides of solid brushes are kept.
- **Displacements** are open surfaces: they block and reflect, but have no thickness.
- **Static props:** the BSP stores placement only. Geometry comes from the model's **collision (.phy) proxies**, which are preferred because `util.GetModelMeshes` returns visual meshes and fails on `*number` brush models [V-D27]. Whether .phy pieces are closed enough for thickness tracing is tested [H-16].
- **Static-prop solidity:** the lump's `m_Solid` field is honoured. `SOLID_NONE` props (foliage, decor) don't block [V-D33, V-D34].
- **Separate geometry classes:** brush entities (doors), static props, and dynamic props/contraptions, each with its own update policy and settings.
- **Materials:**
  - Seeded from `util.GetSurfaceData` (`reflectivity`, plus `density` and `thickness` where meaningful) [V-D28].
  - These are **not** measured 3-band coefficients, so PBS uses a documented, editable mapping table with per-material overrides in `garrysmod/data/pbs/materials.json`.
  - Every mapped value lists its source or rationale.

## A15. Map processing and cache

- **Steps:** read BSP → classify → props → materials → build scene → save → (later) bake pathing. Progress and cancel throughout, in the background where possible.
- **File format:** `file.Write` rejects `.bin` (allowed extensions include `.dat`) [V-D21]. So **the module writes the cache itself** with C++ file IO under `garrysmod/data/pbs/cache/`, using `.dat` names so Lua's file functions can still list, size and delete them [D].
- **Atomic writes:** temp file → flush → rename. A cancelled bake never commits a partial scene or cache.
- **Header:** format version, map checksum, settings/material-table version, Steam Audio version. All validated before load.
- **Errors:** truncated or corrupt files and disk errors are detected, and fall back to a rebuild.
- **Lua UI:** list, rescan this map, delete (this map / all), and total size.
- **Tests:** interrupted write, corrupt file, full disk (simulated).

## A16. Threading, shutdown and map changes

**Steam Audio rules** [V-D37, V-D38]:
- `iplSimulatorSetScene`, `Add/RemoveProbeBatch` and `iplSimulatorCommit` can't run while any simulation runs.
- `iplSceneCommit` can't run concurrently with any simulation function.
- `iplSimulatorRunDirect` doesn't run on the audio thread when occlusion or transmission is on.
- Reflections and pathing run on their own threads.

**Threads** [D]:
- main (Lua)
- direct simulation
- reflections
- pathing
- loader/decoder
- bake
- audio callback

**One scene-update gate,** shared by moving geometry, bake completion, map change and shutdown. Simulations stop at the gate, changes and commits apply, then simulations resume.

**Shutdown order** [D]:
1. Signal cancel.
2. Join all workers (no detached threads).
3. Stop the audio stream.
4. Release effects.
5. Release sources.
6. Release the simulator.
7. Release the scene.
8. Release the HRTF.
9. Release the context.

Each handle is released exactly once.

**Map changes:** the module may be closed and reopened each map [H-23], so all static state is reset on open.

**Tests:**
- change map mid-bake
- disconnect mid-bake
- cancel a scan
- shut down with sounds playing
- 20 consecutive map changes

## A17. Settings window (unchanged scope)

- **Presets:** Off / Low / Medium / High / Ultra / Custom.
- **Feel:** realism, clarity floor, occlusion, transmission, reverb, distance scale, doppler.
- **Features:** a toggle for each feature, including simple physics.
- **Quality:** rays, bounces, IR length, occlusion samples, transmission rays, thickness tracing, probe spacing, update rates, voice limits, moving-object detail and limits, threads.
- **Effects:** speed-of-sound delay, ear ringing.
- **Map:** status, rescan, delete cache.
- **Audio:** HRTF on/off, output device, buffer size, volume, **limiter ceiling** (new).
- **Debug:** the A/B key (off until enabled), overlay, coverage logger, **network and performance stats** (new).
- All also as `pbs_*` console variables.

## A18. Compatibility

- Adapters are built **from the installed Lua and observed behaviour** (your corrections). This means reading your installed addons' Lua, read-only. Results are reported **per addon, in stages**: supported / partial / unsupported, with evidence. No blanket claims.
- **Per weapon base and per sound reverb trim:** MW Base, ArcCW and M9K files may contain baked tails, so PBS reduces its reverb send for them [H].
- **ARC9:** keep the adapter that forces the outdoor (dry) mix via `GetIndoor`, verified per installed version [H-22]. Public source shows indoor/outdoor mixing and distant layers [V-D44].
- **ArcCW:** some sounds go through `sound.Play` [V-D45], which the wrapper covers.
- **Garry's Bombs 5:** a "shockwave sound" entity plays the explosion sound on each player, with its own speed setting [V-D46]. The adapter re-positions the sound at the blast and keeps their timing. HBOMBS, Nuke Pack 4 and GWarheads are assumed similar until their installed Lua is read [H-21].
- **GMissiles, MW Base, M9K, ActMod:** checked during M0 and M6.
- **DrGBase:** standard routes [V-D47].
- **Enhanced Proximity Voice Chat:** voice untouched in v1.
- **GWater2:** coexistence test.
- **Gamemodes:** Sandbox first, plus at least one other gamemode in M6.

## A19. Testing workflow

- **Default environment:** your real addon set. Failures are then reproduced in isolation with `-noworkshop` **only**. `-noaddons` disables folder/legacy addons, which includes PBS itself [V-D22].
- **Multiple local clients:** `-multirun`, with `sv_lan 1` set before the server starts. `server.cfg` runs too late [V-D22].
- **Finish with a real multiplayer session.** Local multi-client testing doesn't prove peer-to-peer behaviour.
- **Offline render tests** (no GMod): direction, scale, limiter, distance, air absorption, transmission and reverb decay checked numerically.
- **Test emitter tool:** places looping or repeating sounds behind walls and around corners.
- **Your part:** listening checklists for each drop, level-matched against the vanilla baseline (A11).

## A20. Performance (measured in milliseconds)

**Reported metrics:**
- main-thread submit time per frame
- audio callback time and deadline misses
- worker time and queue depth
- active and full-quality voices
- memory
- cache sizes and hit rates
- network bytes and events per tick

**Initial targets** for Medium, to calibrate [H-24]:
- main-thread submit ≤ 0.25 ms median, ≤ 1 ms p99 in heavy combat
- audio callback ≤ 50% of the buffer period on average, zero deadline misses at idle
- bounded worker queues

**Calibration** on your PC **and** the weakest friend's PC (I'll need its CPU, GPU and RAM).

**Repeatable scenarios:**
- idle Sandbox
- a furnished room
- heavy NPC combat
- overlapping explosions

Each result lists hardware, map, source count and settings.

Presets map to measured costs, not FPS percentages.

---

# Part B: Changelog (v1 → v2)

| # | Your item | Change in v2 | Where |
|---|---|---|---|
| 1 | Platform | Dropped the x86-64 beta requirement. Runtime `jit.arch`/`jit.os` + `IsBinaryModuleInstalled` check. Installer validates architecture and DLL, not branch. | A4 |
| 2 | Coverage audit | New M0: Lua-only observer audit with full logging, summaries, `snd_show` cross-check, stress mode, scenario list. Hook-ordering effects documented. | A5.1, A5.3 |
| 3 | Testing workflow | Real addon set by default, `-noworkshop` isolation, `-multirun` + `sv_lan 1`, a real MP session. Replaces "workshop removed while testing". | A19 |
| 4 | Network | Batched numbered events, ID registration, quantised positions, budgets, priorities, instrumentation, reliable vs unreliable split, loss tolerance, audience rules, readiness gating, stress gate. **Added:** filtered vanilla re-emit for non-PBS and joining clients, and filter capture via wrappers. | A6 |
| 5 | Lifecycle | Instance tracking, channel replacement, entity removal and index reuse (**added** generation counter), watchdogs, cleanup, re-emit tagging. | A7 |
| 6 | Sound files | Full prefix table (**added** `?` and `}`), resolve-first, `^` never folded, ADPCM, mouth attachment. | A8 |
| 7 | Output safety | Master limiter, separate ringing cap, bounded controls, "not hearing protection", loudness-matched A/B with a documented vanilla baseline. | A11 |
| 8 | Ear ringing | Vanilla suppressed only while PBS ringing is on. **Changed** mechanism: wrap the gamemode function instead of `hook.Add` returning `true`. | A12 |
| 9 | NPC speech | Vanilla until the M3 decision. Lip sync, captions and dialogue hooks tested. | A13 |
| 10 | Geometry | CONTENTS-based classification, brushes for thickness, clip exclusion, grates, displacements, .phy proxies, `m_Solid`, separate classes, documented material mapping. | A14 |
| 11 | Units | Right-handed metres, explicit mapping, a single conversion module, scale and right-ear tests. | A10.1 |
| 12 | Threading | Steam Audio commit/scene rules (**added** `iplSceneCommit`), a single scene gate. | A16 |
| 13 | Loading | No IO on the audio thread, chunked reads, worker decode, preload, vanilla fallback, metrics. | A9 |
| 14 | Weapon bases | Per-base and per-sound reverb trim, ARC9 adapter verified per version, staged per-addon reports. | A18 |
| 15 | Cache | Module writes `.dat` caches, atomic, versioned, validated, corruption handling, Lua UI kept. | A15 |
| 16 | Shutdown | Join workers, no Lua from workers, release order, no partial commits, per-map reopen, tests. | A16 |
| 17 | Performance | Milliseconds, full metric list, two-PC calibration, repeatable scenarios. | A20 |
| 18 | Engine hooks | Removed from the plan. Any native-hook research is separate, opt-in, off by default, and not in the installer. | A3, Part D |
| 19 | Milestones | Re-ordered riskiest-first, M0 to M6. | Part D |
| 20 | v1 definition | Replaced with your criteria. Per-source reverb, pathing and props may ship experimental. | Part D |
| — | Also | Original goals, features, settings, installer modes, name and private release unchanged. | A1, A2, A17 |

---

# Part C: Assumptions that still need in-game testing

| ID | Assumption | Tested in |
|---|---|---|
| H-01 | The 64-bit client on the **public** branch loads `gmcl_pbs_win64.dll` via `require("pbs")`. The wiki table still says the x86-64 branch is required. | M1 |
| H-02 | How exactly the 64-bit client is picked in Steam on your PC (wording, default). | M0 |
| H-03 | The server `EntityEmitSound` fires for NPC dialogue, scripted sequences, Combine radio and sentences, impacts, explosions, `sound.Play`, `EmitSound(pos)`, `EmitStepSound`. | M0 |
| H-04 | The client hook fires for client-predicted shots and client-side effect sounds. | M0 |
| H-05 | `CreateSound`/`CSoundPatch` lifecycle doesn't pass through `EntityEmitSound` (needs wrappers). | M0 |
| H-06 | The hook runs synchronously inside the Lua sound calls, so wrappers can attach filter and context. | M0 |
| H-07 | `GetPredictionPlayer()` is valid in the server hook during predicted shots and matches the engine's excluded player. | M0 |
| H-08 | `snd_show` / `snd_showstart` are usable for cross-checks (may need `sv_cheats 1`). | M0 |
| H-09 | A PAS / sound-level recipient set approximates the engine's audience for engine-originated sounds. | M3 |
| H-10 | Channel replacement rules, especially `CHAN_AUTO`. | M3 |
| H-11 | Engine-side stops exist that never reach Lua (removal, channel steal). | M0/M3 |
| H-12 | The planned unreliable traffic doesn't stall clients. | M0/M3 |
| H-13 | Suppressing NPC speech breaks lip sync and/or captions. Near-zero-volume playback might keep lip sync. | M3 |
| H-14 | GMod handles `^ < > @ ) #` like the Source SDK. | M2 |
| H-15 | 0.0254 m/unit gives correct acoustic scale. | M4 |
| H-16 | .phy collision pieces are closed enough for thickness tracing. | M4 |
| H-17 | `file.Open(..., "GAME")` reads workshop map BSPs and VPK sounds at acceptable speed. | M0/M4 |
| H-18 | `phonon.dll` loads from `lua/bin` by full path and survives repeated load/unload. | M1 |
| H-19 | A WASAPI shared-mode stream inside GMod coexists with GMod's audio and survives device changes. | M2 |
| H-20 | Wrapping `GAMEMODE.OnDamagedByExplosion` suppresses vanilla ringing without blocking other addons, in Sandbox and one other gamemode. | M6 |
| H-21 | HBOMBS, Nuke Pack 4 and GWarheads share GB5's shockwave-sound design, and installed GB5 matches the public source. | M6 |
| H-22 | ARC9's indoor mix can be forced to outdoor in the installed version. | M6 |
| H-23 | Whether GMod unloads and reloads client modules on map change. | M1 |
| H-24 | The millisecond targets are reachable on both PCs. | M2–M6 |
| H-25 | Chunked reads of large files across frames cause no visible hitch. | M4 |

---

# Part D: Milestones, acceptance criteria and risk register

Drops stay small. Pathing, adapters for private addons and anything native-hook-related never delay the first reliable processed sound.

### M0: Lua-only coverage audit + network estimate (no DLL, no build tools; can run in parallel with M1 setup)
- [ ] `pbs_audit` hooks return nothing. With the audit on vs off, the `snd_show` list for a scripted scenario is identical.
- [ ] Separate server and client logs with every field in A5.1.
- [ ] Summary report: captured, duplicated, unresolved, shadowed, possibly missed, with the limits of each category stated.
- [ ] Every scenario in A5.1 marked supported / unsupported / unverified, on the real addon set and the current build.
- [ ] Stress-mode report: events and bytes per tick per client (p50/p99/max) using the A6 encoding, with a verdict against the budget.
- [ ] H-02 to H-08, H-11, H-12 and H-17 answered or reclassified.

### M1: Build and load
- [ ] Toolchain installed only after you approve at that time. Reproducible build from a clean checkout.
- [ ] 64-bit client: the architecture check passes, and the module loads, reports its version, and unloads.
- [ ] 20 consecutive map changes with no crash and less than 20 MB memory growth (H-18, H-23).
- [ ] 32-bit client: a clear message on how to pick the 64-bit client, no Lua errors.
- [ ] Steam Audio context created and released 100 times without leaks.

### M2: Standalone audio pipeline (test emitter only, no interception)
- [ ] HRTF, direction, distance, air absorption, doppler and speed-of-sound delay work on emitter sounds.
- [ ] Automated right-ear test and scale test pass.
- [ ] Limiter: a +20 dB overload test never exceeds the ceiling, and the ringing tone never exceeds its cap.
- [ ] Pause/resume, device unplug/replug and default-device change cause no crash or stuck audio (H-19).
- [ ] Zero audio deadline misses in 10 min idle, and under 0.1% under synthetic load.
- [ ] Latency measured and documented.
- [ ] A/B loudness-matched within 1 dB.

### M3: Interception and lifecycle
- [x] Relay with batching, IDs, unknown-ID fallback and no `net.WriteTable`.
- [x] Network stress within budget, with no overflow kicks.
- [x] Zero double playback for predicted shots on every installed weapon base tested.
- [x] No orphaned loops after 100 start/stop cycles with 20% simulated loss.
- [x] Watchdog expiry works.
- [ ] Vanilla fallback works for a missing DLL, a not-ready sound, an unknown ID, and joining clients. (not-ready and unknown ID pass; missing DLL and joining clients wait for a second real player, see docs/M3_RESULTS.md)
- [x] NPC speech decision documented (H-13).
- [x] Capture expanded only to routes that passed.

### M4: Geometry, materials, occlusion, transmission (stock maps)
- [x] CONTENTS classification and the OBJ export match the map on gm_construct and gm_flatgrass.
- [x] Scale and coordinate tests pass.
- [x] Repeated identical setups give occlusion within ±0.02.
- [x] Opening and closing a door changes occlusion.
- [x] Wall-thickness values are monotonic with thickness.
- [x] Map processing UI: progress, cancel, rescan, delete.

### M5: Reverb, pathing, moving geometry, cache
- [x] Shared listener reverb: offline decay time for reference rooms is within ±25% of a Sabine estimate [H]. (−7 % to −13 %, docs/M5_RESULTS.md)
- [x] Per-source reverb, pathing, and props/contraptions behind "experimental" flags until they pass their own tests. (per-source reverb became reverb spots, see docs/M5_RESULTS.md)
- [x] Doors as moving geometry.
- [x] Cache: the A15 tests pass, plus change map mid-bake, disconnect mid-bake, cancel a scan, and shut down with sounds playing.

### M6: Compatibility and packaging
- [x] Per-addon compatibility report (A18). (docs/COMPAT_REPORT.md; Nuke Pack 4, GWarheads, GMissiles, ActMod still partial)
- [x] Underwater and vehicle filters. (which vehicles count as closed is still a hypothesis)
- [x] Ear ringing tested in Sandbox and one other gamemode (H-20). (Sandbox drop6_3, Trouble in Terrorist Town ring_ttt1)
- [x] Settings window complete. (F10, docs/DROP6_NOTES.md)
- [ ] Presets calibrated on both PCs (H-24).
- [x] Installer: Full / DLL only / Uninstall, validating architecture and DLL presence. (installer/, tools/make-release.ps1)
- [ ] Real 4-player multiplayer session with written observations.

### v1 is complete when
1. 3D direction and distance attenuation are correct (automated tests plus your listening check).
2. Output is stable and independent, with bounded cost and a working master limiter.
3. There's no unacceptable double playback, orphaned loops or silent failures on tested routes.
4. A coverage report lists unsupported and unverified routes.
5. Material occlusion is repeatable on validated geometry, including doors.
6. Room reverb is geometry-based (at least the shared listener reverb).
7. Cache, cancellation, shutdown and map changes are reliable.
8. Network spam tests stay within budget.
9. There are per-addon compatibility results.
10. Performance is measured on the dev PC and a weaker PC.
11. There's a level-matched listening checklist.
12. Per-source reverb, pathing and props/contraptions may ship disabled or marked experimental.

### Risk register (prioritised)

| # | Risk | Likelihood | Impact | Mitigation | Owner milestone |
|---|---|---|---|---|---|
| R1 | Coverage gaps or double playback from relay + prediction | High | High | M0 audit first, dedupe, re-emit tags, leave-vanilla rules | M0, M3 |
| R2 | Network overflow kicks (256 KB buffer) or stalls in heavy scenes | Medium | High | batching, budgets, priority drops, stress gate before any suppression | M0, M3 |
| R3 | Wrong audience: per-player sounds broadcast | Medium | High | filter capture via wrappers, vanilla when unknown | M3 |
| R4 | Orphaned or immortal loops, missed stops | High | Medium | instance tracking, heartbeats, expiry | M3 |
| R5 | Crash or use-after-free at shutdown or map change | Medium | High | single gate, join-before-free, release order, mid-bake tests | M1, M5 |
| R6 | NPC lip sync, captions or dialogue hooks broken | High | Medium | vanilla until the M3 decision | M3 |
| R7 | Dangerous output levels | Low | High | master limiter, caps, bounded controls | M2 |
| R8 | 64-bit public-branch module loading differs from the docs | Low | High | M1 first, clear in-game guidance | M1 |
| R9 | CPU cost too high on the weakest PC | Medium | Medium | ms instrumentation, presets, experimental flags | M2–M6 |
| R10 | Geometry or material misclassification | Medium | Medium | CONTENTS-based, OBJ inspection, scale tests | M4 |
| R11 | Private addons need adapters I can't fully verify | Medium | Medium | read installed Lua, staged per-addon reports | M6 |
| R12 | Cache corruption | Low | Medium | atomic, versioned, validated | M5 |
| R13 | GMod updates change hook or sound behaviour | Low | Medium | re-run the M0 audit after each GMod update | ongoing |
| R14 | I can't hear | Certain | Medium | offline numeric tests, your level-matched checklists | all |
| R15 | Pathing bake too slow on big maps | Medium | Low | background bake, cancel, probe spacing, experimental flag | M5 |

**Native engine hooks:** out of the normal build. If the M0 audit finds important routes Lua can't see, the report documents the missing route and its real impact first. Any native-hook work would be a separate, opt-in research task, off by default and excluded from the installer. VAC implications are unverified, and `-insecure` is not a guarantee.

---

# Part E: Doc links used

GMod and Facepunch
- D1 September 2026 update notes (64-bit for all versions, Stereo Enhancements, `snd_show` SV/CL, `Entity:EmitStepSound`, `EntityEmitSound` stack fix, `surface.PlaySound` unspatialised, audio-device-loss fix): https://gmod.facepunch.com/news/september-2026-update
- D2 GM:EntityEmitSound: https://wiki.facepunch.com/gmod/GM:EntityEmitSound
- D3 Structures/EmitSoundInfo (no filter field): https://wiki.facepunch.com/gmod/Structures/EmitSoundInfo
- D4 Entity:EmitSound (filter arg; issue 2651, SuppressHostEvents): https://wiki.facepunch.com/gmod/Entity:EmitSound
- D5 Global.EmitSound (entity −1/−2; filter arg): https://wiki.facepunch.com/gmod/Global.EmitSound
- D6 Global.GetPredictionPlayer: https://wiki.facepunch.com/gmod/Global.GetPredictionPlayer
- D7 Global.SuppressHostEvents: https://wiki.facepunch.com/gmod/Global.SuppressHostEvents
- D8 GM:PlayerFootstep: https://wiki.facepunch.com/gmod/GM:PlayerFootstep
- D9 Entity:EmitStepSound (added 2026.07.01): https://wiki.facepunch.com/gmod/Entity:EmitStepSound
- D10 Global.CreateSound: https://wiki.facepunch.com/gmod/Global.CreateSound
- D11 sound.Play: https://wiki.facepunch.com/gmod/sound.Play
- D12 sound.GetProperties: https://wiki.facepunch.com/gmod/sound.GetProperties
- D13 Enums/CHAN (`CHAN_STATIC` overlaps): https://wiki.facepunch.com/gmod/Enums/CHAN
- D14 Enums/SND: https://wiki.facepunch.com/gmod/Enums/SND
- D15 net.Start (65,533 bytes, ~256 KB buffer, InitPostEntity, unreliable flag): https://wiki.facepunch.com/gmod/net.Start
- D16 Net library usage (unreliable layer): https://wiki.facepunch.com/gmod/Net_Library_Usage
- D17 hook.Add (non-nil return stops later hooks and the GM function): https://wiki.facepunch.com/gmod/hook.Add
- D18 hook.Call: https://wiki.facepunch.com/gmod/hook.Call
- D19 GM:OnDamagedByExplosion (server, `SetDSP(35, false)`): https://wiki.facepunch.com/gmod/GM:OnDamagedByExplosion
- D20 Player:SetDSP: https://wiki.facepunch.com/gmod/Player:SetDSP
- D21 file.Write (allowed extensions): https://wiki.facepunch.com/gmod/file.Write
- D22 Command line parameters (`-noworkshop`, `-noaddons`, `-multirun`, `sv_lan`): https://wiki.facepunch.com/gmod/Command_Line_Parameters
- D23 jit.arch: https://wiki.facepunch.com/gmod/jit.arch
- D24 util.IsBinaryModuleInstalled: https://wiki.facepunch.com/gmod/util.IsBinaryModuleInstalled
- D25 Global.require (modules only from `lua/bin`): https://wiki.facepunch.com/gmod/Global.require
- D26 Creating Binary Modules: CMake (naming table): https://wiki.facepunch.com/gmod/Creating_Binary_Modules:_CMake
- D27 util.GetModelMeshes (visual meshes, fails on brush models): https://wiki.facepunch.com/gmod/util.GetModelMeshes
- D28 util.GetSurfaceData: https://wiki.facepunch.com/gmod/util.GetSurfaceData
- D29 surface.PlaySound (valid sample rates): https://wiki.facepunch.com/gmod/surface.PlaySound
- D43 GM:EntityEmitSound revision history (bug 1021: sentences/Combine, later "fixed"): https://wiki.facepunch.com/gmod/GM:EntityEmitSound~history

Source SDK 2013
- D30 soundchars.h (all sound prefix characters): https://github.com/ValveSoftware/source-sdk-2013/blob/master/src/public/soundchars.h
- D31 c_baseflex.cpp (CHAN_VOICE on mouth attachment; mouth driven by wav playback): https://github.com/ValveSoftware/source-sdk-2013/blob/master/src/game/client/c_baseflex.cpp
- D32 bspflags.h (CONTENTS flags): https://github.com/ValveSoftware/source-sdk-2013/blob/master/src/public/bspflags.h
- D33 gamebspfile.h (StaticPropLump `m_Solid`): https://github.com/ValveSoftware/source-sdk-2013/blob/master/src/public/gamebspfile.h
- D34 const.h (SOLID_ types): https://github.com/ValveSoftware/source-sdk-2013/blob/master/src/public/const.h

Steam Audio
- D35 Releases (4.8.1, 2026-02-11): https://github.com/ValveSoftware/steam-audio/releases
- D36 Geometry (right-handed, +X right, +Y up, −Z ahead): https://valvesoftware.github.io/steam-audio/doc/capi/geometry.html
- D37 Simulation (commit/probe rules, RunDirect not on audio thread, volumetric occlusion, transmission rays): https://valvesoftware.github.io/steam-audio/doc/capi/simulation.html
- D38 Scene (iplSceneCommit concurrency, save/load, SaveOBJ): https://valvesoftware.github.io/steam-audio/doc/capi/scene.html
- D39 Direct effect (3-band transmission inputs): https://valvesoftware.github.io/steam-audio/doc/capi/direct-effect.html
- D40 Baking (radii in metres): https://valvesoftware.github.io/steam-audio/doc/capi/baking.html
- D41 Programmer's guide (HRTF, instanced meshes, baked pathing): https://valvesoftware.github.io/steam-audio/doc/capi/guide.html
- D42 core/CMakeLists.txt (`BUILD_SHARED_LIBS`, Embree options): https://github.com/ValveSoftware/steam-audio/blob/master/core/CMakeLists.txt

Addon source (public versions; installed versions may differ)
- D44 ARC9 (`GetIndoor`, distant layers): https://github.com/necoarctic/ARC-9
- D45 ArcCW (`MyEmitSound` → `sound.Play`): https://github.com/necoarctic/ArcCW
- D46 Garry's Bombs 5 (shockwave sound entity, 2014 source): https://github.com/rcs2112/gbombs5
- D47 DrGBase: https://github.com/Dragoteryx/drgbase
- D48 Dynamic Weapon Reverb (prior art for the server-to-client relay): https://github.com/modusmogulus/GmodDynamicWeaponReverb

---

Approved 2026-10-11. Build tools are still installed only after a separate yes (M1).
