# GMod Sound System Rework: Question Plan

Draft for your review, 2026-10-11. Nothing is built yet.

## How to use this

1. Read through the list and tell me if a question is missing, unclear or pointless. I'll fix the list first.
2. Then answer, here in the file or in the thread. Short answers are fine: `B.1 A`, `E.9 toggle`, `G.3 default`.
3. Each question has options, and **★ marks my recommended default**. Anything you skip, I take the ★ and tell you which ones I assumed.

Sections **A to C decide the architecture**, so those matter most. The rest is tuning that could also be settled later.

---

## What I already know

- The work folder is empty, so this is a fresh start.
- Your Garry's Mod install has 64-bit binaries (`bin/win64`), so you're most likely on the x86-64 branch.
- You already use client binary modules (GWater2 and VRMod DLLs in `garrysmod/lua/bin`), so installing a DLL by hand is familiar to you.
- Your GMod config has `windows_speaker_config "7"`, which I believe means **7.1 surround speakers**. If you actually listen on stereo headphones, that mismatch alone can make positioning feel flat or mono. Worth checking before anything else (see G.1).
- Subscribed addons that touch sound: **[ArcCW]** base + MW2 pack, **Sound Muffling Effect**, **Enhanced Proximity Voice Chat**, and a VManip addon. I only scanned part of your workshop folder and stopped when you declined, so this list may be incomplete.

## The big technical fork (context for section C)

GMod gives addons three ways in, with very different ceilings:

| Approach | What it can do | Limits |
|---|---|---|
| **Pure Lua addon** | Catch most entity sounds (`EntityEmitSound` hook), re-play them, pick an engine DSP preset per sound, use traces for occlusion | No real HRTF, no custom filters (only fixed DSP presets), coarse muffling, preset reverb. Works from the Workshop. |
| **Binary module (DLL) + Lua** | Run our own audio engine, e.g. **Steam Audio** (free, open source, used by Counter-Strike 2 and Half-Life: Alyx): HRTF 3D audio, frequency-dependent occlusion and transmission per material, reflections and reverb ray-traced from the map's geometry, sound pathing around corners, air absorption | Installed by hand into `garrysmod/lua/bin` (the Workshop can't ship DLLs). Written in C++. Needs maintenance when GMod updates. |
| **Hybrid** | DLL "full mode" plus a Lua-only fallback for people without the DLL | Two code paths to maintain |

My honest take: what you described (sound travelling through materials, distortion, real reverb, clear direction) is only really achievable with the DLL route. **★ I recommend DLL + Steam Audio**, with Lua doing sound capture and game logic.

One limitation on my side: **I can't hear**. I can launch GMod, read console errors, measure performance, and render test audio to files to analyze it, but you'll be the ears for how it actually sounds.

---

## A. Goal and feel

**A.1** What bothers you most today? Rank these:
(a) can't tell direction, especially front/back/up/down · (b) distance feels wrong · (c) walls don't block sound · (d) no sense of room or reverb · (e) everything sounds the same everywhere · (f) other

**A.2** Realism vs. clarity?
- A) Full realism: distant or blocked sounds can become very quiet and muffled
- B) ★ Realistic but readable: physics drive everything, but a floor keeps important sounds audible
- C) Gameplay first: physics are a subtle effect

**A.3** Which games' audio do you like, and what about it? (e.g. Counter-Strike 2, Escape from Tarkov, Hunt: Showdown, Arma 3, Battlefield, Rainbow Six Siege, Half-Life: Alyx)

**A.4** What does "distorts" mean to you? (pick any)
- A) ★ Muffled/filtered when passing through walls and materials
- B) ★ Echo and reverb tails
- C) Very loud sounds clipping or compressing, like real recordings
- D) Hearing damage: ringing/tinnitus after explosions
- E) All of the above

**A.5** "Completely replaces" means:
- A) Every sound, including UI and music
- B) ★ All 3D world sounds; UI/HUD sounds, menus and music stay vanilla
- C) Only some categories (pick in section D)

**A.6** Who is this for?
- A) ★ You and friends first, public release later
- B) Public Workshop release from the start
- C) Only you

## B. Where you play

**B.1** Where do you mainly play? (pick any, mark the main one)
A) singleplayer sandbox · B) listen server with friends · C) your own dedicated server · D) other people's public servers

**B.2** Must it work on servers that don't have the mod installed?
- A) ★ No, only where the addon is installed (singleplayer counts)
- B) Yes, required

Note: GMod only runs client Lua that the server sends, so B needs unofficial loading tricks or engine hooks and is much harder and more fragile.

**B.3** Which GMod branch?
- A) ★ x86-64 only
- B) x86-64 and the 32-bit main branch

**B.4** Operating systems?
- A) ★ Windows only
- B) Also Linux / Proton

**B.5** I saw VRMod. Should VR head tracking drive the 3D audio?
- A) Yes, needed in v1
- B) ★ Later
- C) No

## C. Technical approach

**C.1** Architecture (see the table above):
- A) Pure Lua
- B) ★ DLL + Lua, built on Steam Audio
- C) Hybrid with a Lua-only fallback

**C.2** Audio engine inside the DLL:
- A) ★ Steam Audio (free, Apache-2.0, physics-based)
- B) FMOD (great tooling, licence terms to check)
- C) OpenAL Soft (HRTF and EFX reverb, less physics)
- D) No preference

**C.3** How deep should we catch sounds?
- A) ★ Lua hooks plus a small server-side addon. Catches most entity sounds (guns, impacts, NPCs, footsteps). Some map ambients and looping sounds need extra handling.
- B) Also hook the engine's sound functions from inside the DLL, to catch literally everything. More complete, more fragile across GMod updates.

**C.4** If the DLL is missing or crashes:
- A) ★ Fall back to vanilla GMod sound
- B) Lua-only "lite" mode
- C) Just show a warning

**C.5** Your coding background: Lua? C++? Will you read or edit the code yourself, or mainly test? (This decides how much I explain and how I structure things.)

**C.6** May I install build tools on this PC if they're missing (Visual Studio 2022 Build Tools, CMake, Git)?
- A) ★ Yes
- B) Ask me each time
- C) No

## D. Which sounds

For each, answer **v1 / later / never**. ★ shows my default.

| # | Sound category | ★ Default |
|---|---|---|
| D.1 | Gunshots and weapon sounds (ArcCW; any other weapon bases you use, e.g. TFA, ARC9, M9K, MW Base?) | v1 |
| D.2 | Explosions | v1 |
| D.3 | Footsteps (players and NPCs) | v1 |
| D.4 | Physics impacts, scrapes, breaking props | v1 |
| D.5 | NPC voices and sounds | v1 |
| D.6 | Vehicles and other looping sounds (engines, alarms) | later |
| D.7 | Map ambient sounds and soundscapes | later |
| D.8 | Voice chat with occlusion and reverb (would replace or integrate with Enhanced Proximity Voice Chat) | later |
| D.9 | Music/radio addons that stream audio (`sound.PlayURL`) | later |

**D.10** Your own first-person sounds (your gun, your footsteps): room reverb yes, but no occlusion? ★ Yes

**D.11** Process existing sounds only, or also add new layers (distant gunshot tails, supersonic bullet crack and whizz, outdoor echo slapback)?
- A) Process only
- B) ★ Process first, add layers later
- C) Add layers in v1

**D.12** Any sounds or addons that must be left untouched?

## E. Physics features

Mark each **must / nice / skip**. ★ shows my default.

| # | Feature | ★ Default |
|---|---|---|
| E.1 | HRTF binaural 3D for headphones (true front/back/up/down) | must |
| E.2 | Distance attenuation + air absorption (far sounds lose their highs) | must |
| E.3 | Occlusion: a blocked direct path gets muffled | must |
| E.4 | Transmission through materials, different per material (concrete, wood, metal, glass, dirt) | must |
| E.5 | Material thickness matters (thin wall vs. thick wall) | nice |
| E.6 | Pathing/diffraction: sound comes from the doorway or around the corner, not through the wall | must |
| E.7 | Reflections and reverb computed from the room's real geometry and materials | must |
| E.8 | Outdoor echoes off buildings and cliffs | nice |
| E.10 | Doppler for fast-moving sources (vehicles, projectiles) | nice |
| E.12 | Underwater and inside-vehicle muffling | nice |

**E.9** Speed-of-sound delay (you see a far explosion before you hear it)?
- A) ★ Yes, realistic
- B) No
- C) Toggle

**E.11** Which moving geometry should block sound?
- A) ★ Doors only
- B) Doors + large props
- C) Everything, including built contraptions

**E.13** Hearing damage / tinnitus after very loud sounds?
- A) Yes, always on
- B) ★ Optional toggle, off by default
- C) No

## F. Maps and materials

**F.1** Which maps do you play most? I'll use them as test maps.

**F.2** Map support:
- A) ★ Any map automatically: geometry is read when the map loads and cached on disk
- B) Only hand-tuned maps

**F.3** How materials behave acoustically:
- A) ★ Derived automatically from the map's surface properties, with an editable table to override
- B) Fully hand-made table

**F.4** Acceptable wait the first time a map loads (while geometry is processed, then cached):
- A) ★ A few seconds
- B) Up to a minute is fine
- C) Must be instant, even if quality suffers

## G. Performance and hardware

**G.1** What do you listen on?
- A) Headphones or headset (which model?)
- B) Stereo speakers
- C) 5.1 / 7.1 surround

(Your GMod config currently says 7.1, see "What I already know".)

**G.2** Your CPU, GPU and RAM? Steam Audio's heavy work runs on CPU threads, with optional GPU acceleration.

**G.3** Acceptable FPS cost:
- A) ★ Up to 5%
- B) Up to 10%
- C) Don't care, max quality

**G.4** The worst-case scene it must survive? (e.g. big NPC battle, 10+ players shooting, explosion spam)

**G.5** Quality presets (Low / Medium / High / Ultra)? ★ Yes

## H. Compatibility

**H.1** Addons it must work with: ArcCW, Enhanced Proximity Voice Chat, VRMod, GWater2, others?

**H.2** Sound Muffling Effect overlaps with this mod:
- A) ★ This mod replaces it; disable it while testing
- B) They should coexist

**H.3** Gamemodes to support: Sandbox ★, DarkRP, TTT, Prop Hunt, Murder, others?

## I. Settings and debugging

**I.1** Settings UI:
- A) ★ A panel in the spawnmenu Options/Utilities tab, plus console variables
- B) A custom menu
- C) Console variables only

**I.2** A live toggle to A/B compare vanilla vs. new sound? ★ Yes

**I.3** A debug view drawing rays, occlusion amount and reverb per sound? ★ Yes (dev setting)

**I.4** What should players be able to tweak?
- A) ★ Presets, plus a few sliders (reverb amount, occlusion strength)
- B) Every feature separately
- C) Presets only

**I.5** HRTF profile choice (different HRTFs suit different ears)? ★ Default profile first, picker later

## J. Workflow and testing

**J.1** May I launch GMod on this PC myself to check for Lua errors, crashes and performance?
- A) ★ Yes
- B) Only when you're around
- C) No, you run it

**J.2** How often do you want testable builds?
- A) ★ At each milestone
- B) Small, frequent drops
- C) Only the finished thing

**J.3** Version control:
- A) ★ Local git in the work folder
- B) Also a private GitHub repo (tell me the name)
- C) None

**J.4** Where does the code live?
- A) ★ In the work folder, with a script that copies/links the addon into `garrysmod/addons` for testing
- B) Directly inside `garrysmod/addons`

**J.5** Test setup: should I build a spawnable "sound emitter" tool you can place behind walls and around corners? ★ Yes, before any test map

## K. Release

**K.1** Name for the mod? (placeholder: "GMod Acoustics")

**K.2** Distribution:
- A) ★ Lua part on the Workshop, DLL via GitHub releases
- B) GitHub only
- C) Private

**K.3** License:
- A) ★ MIT
- B) Something else
- C) Keep it private

## L. Milestones

Proposed order, to check against your priorities:

1. **Capture**: intercept sounds and play them through the new engine with HRTF, distance and air absorption. A/B toggle and test tool.
2. **Occlusion and transmission** with the material table.
3. **Reflections and reverb** from map geometry.
4. **Pathing** around corners and through doors, with dynamic doors.
5. **Coverage and polish**: vehicles, ambients, voice chat, presets, compatibility.

**L.1** Does this order match what you care about most?

**L.2** What has to work for you to call v1 "done"?
