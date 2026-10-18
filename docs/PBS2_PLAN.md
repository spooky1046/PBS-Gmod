# PBS 2 plan

2026-10-13. For your go-ahead before anything is built.

**What you asked for** (round 8 follow-up and your answers):
- Sound bends round corners and travels down hallways like real life: a gunshot one corner away
  is *almost as loud, but duller* (answer 3a).
- No lag: on your map (Fazbear's Forgotten) and when PBS is off (you used F9, which only mutes).
- Deafness: total silence, then slow return. Hurt by a blast always; close without being hurt
  with settings. Small: 2 s silent, back over 5 s. Really close: 4 s silent, back over 15 s.
  Voice chat goes silent too. Options for all of it.
- A **bake**, like a navmesh but for sound: on a map that isn't baked, PBS offers to bake it.
- A better settings menu.
- Rewrite as much as needed ("just make it work").

Tags: **measured** = from a test on this PC; **source** = paper or vendor docs (section 10);
**hypothesis** = to be checked by the test named next to it.

---

## 1. The idea in one picture

```
 BAKE (once per map, a few minutes at most)          PLAY (every update, cheap)
 ─────────────────────────────────────────          ───────────────────────────
 map brushes, displacements, static props            where are you, where is each sound?
        │                                                    │
 1 fill the air with small cubes (voxels)            look up both "rooms" (one lookup each)
 2 how far is each cube from a wall (distance field)         │
 3 grow rooms from the open middles (watershed)      same room → direct sound + its reverb
 4 where two rooms meet in a narrow gap: a PORTAL    other room → shortest way through the
    (door, hallway mouth, vent, window)                portals (like an NPC on a navmesh):
 5 per room: size, surfaces, materials →               its length, how sharply it turns,
    reverb time per bass/mid/treble                    doors open or shut
 6 doors, windows, breakables linked to portals              │
 7 save: maps/<map>.pbsmap (a few MB)               the sound arrives from the last portal
                                                     (the doorway), as loud as that path lets
                                                     it, duller at every sharp turn; rooms'
                                                     reverbs are heard from their doorways
```

Why this and not my earlier "rays from your head" idea: you asked for a bake, and the bake makes
the play-time part cheap and steady (no rays every frame). The ray idea stays as an optional
extra for fine detail on fast PCs (milestone 8), not the foundation.

## 2. Research behind it (source)

- **Rooms and portals from geometry automatically**: Haumont, Debeir and Sillion (2003) split
  scenes into rooms by running a 3D *watershed* on a *distance field* (how far each point is from
  the nearest wall): rooms grow outwards from their most open points, and where two growing rooms
  meet in a narrow place, a portal is placed. Turecki et al. (2016) adapted it **for 3D audio**:
  they smooth the distance field's peaks so narrow spots in one room don't become false portals,
  keep thin walls, merge two areas when a "portal" would be nearly as big as the room
  (threshold 0.9), and tested cubes of 0.25 to 1 m (the smoothing lets larger cubes work).
  Voxelizing and the distance field took 0.4 s for a 91 x 11 x 82 m scene at 0.5 m on one core
  of a 2.2 GHz Core 2 Duo.
- **The same idea as navmeshes**: Recast (the navmesh builder in Unreal and Unity) does exactly
  this on walkable floors: voxelize, distance field, watershed into regions, then a graph you
  pathfind on. PBS 2 does it for the air, so vents, stairwells and high windows count too.
  GMod's own navmesh is floors only, server-side, and slow to generate, so it is not used.
- **Sound through doorways (coupled rooms)**: for a partition wall the reverberant level drops
  from one room to the next by R + 10·log10(receiving room's absorption / wall area) (Billon et
  al.). For an open doorway (everything passes, R = 0) that gives a drop of
  10·log10(absorption / opening area): a 2 m² door into a room with 20 m² of absorption, 10 dB
  (hypothesis: my reading of the formula, checked against a two-room test in milestone 3). Two coupled
  rooms ring with a double slope (Jing and Xiang): a short room-own decay, then the longer one.
- **What to keep loud behind a corner**: the direct sound is ~6 dB down at the corner's shadow
  edge and falls faster for treble deeper in (diffraction theory, UTD). Reflections barely shadow
  (Raghuvanshi and Snyder 2014, Project Acoustics). Hallways carry sound better than models predict
  (corridor measurements: up to 6 dB less loss than diffusion models).
- **How games ship it**: Wwise Rooms and Portals (sound through portal chains, each room's reverb
  heard from its doorway), Rainbow Six Siege (map split into spaces linked by openings, sound
  takes the easiest way, destruction opens new ways), Project Acoustics (baked wave simulation).
  PBS 2 is the Wwise/Siege model with the rooms found automatically instead of placed by hand.

## 3. The bake (new)

**When**: joining a map without a bake shows a prompt: *Bake now (about N min) / Later / Never
for this map*. Later = PBS plays in simple mode (direct sound and walls, no room-to-room
travel). The bake runs on background threads at low priority; you can keep playing. A progress
bar shows on screen and in the Map tab. Bakes are saved and checked against the map's checksum,
so a changed map is offered a new bake.

**Steps and how each is checked**:

| Step | What | Check (offline unless noted) |
|---|---|---|
| 1 Air | Cubes of 24 units (0.6 m; Fine 16, Coarse 32) only where you can be: flood-filled through air from spawns and map entities, up to a cap above the ground (open sky above that is just "sky") | Synthetic maps: air volume within 2 % of the true volume |
| 2 Distance field | Distance from each air cube to the nearest wall (exact Euclidean, 3 passes), then peak smoothing (Turecki) | Known shapes: values exact to one cube |
| 3 Rooms | 3D watershed from the open middles; merge rules: tiny areas, portals nearly as big as their room (0.9) | Synthetic: 2 rooms + door = 2 rooms, 1 portal; L-hallway = 1 to 2 rooms; vent = its own thin room |
| 4 Portals | Rectangle fitted to the gap, its centre, size and facing | Door 1.2 x 2 m found within one cube |
| 5 Room acoustics | Volume, surface, materials of its walls → reverb time per band (Eyring, checked with a few thousand rays per room) | Box rooms vs Sabine within 15 % (the current reverb test passes at ±25 %) |
| 6 Moving things | Doors, windows, func_breakable, func_movelinear inside a portal become its "door": open, closed, broken at play time | gm_construct's doors and a test map |
| 7 Save | `data/pbs/maps/<map>-<checksum>.pbsmap`, compressed, with a version | Corrupt or old file → offered a re-bake, never a crash |

**Budgets** (hypothesis, measured in milestone 1): gm_construct under 1 min, Fazbear's
Forgotten under 5 min, at most 1 GB RAM during the bake, file under 20 MB.

**Debug view**: `pbs_show_rooms` draws rooms (coloured) and portals in the world, so we can both
see whether the bake got the map right.

**Multiplayer**: each player bakes their own copy (same input, same result). Later option: the
host sends theirs.

## 4. Sound travel at play time (rewrite of occlusion, bending, pathing)

For each sound, about 10 times a second on a background thread:

1. **Rooms**: which room you're in, which room the sound is in (one lookup each).
2. **Direct sound**: the straight line, through walls by material and thickness (kept from now:
   measured to match vanilla's distance curve), and bending round nearby edges with a proper
   per-band loss (−6 dB at the shadow edge, treble falling faster), replacing today's search.
3. **Through the rooms**: shortest way through the portals (Dijkstra on the room graph, cached
   per pair of rooms), with door states. Loudness = distance along the path + a loss at each
   portal by how sharply the path turns there (none straight through, a few dB per band at 90°
   for bass, more for treble) + doors (closed: by material). The sound is heard **from the
   portal it enters your room by**, spread over the doorway's width (not a point).
4. **Mix**: the louder of "direct" and "through the rooms" sets loudness, and both are heard
   (a sound behind a thin wall can come both through it and round through the door).

**Pass criteria** (offline test maps, then gm_construct and your map):
- L-shaped hallway, sound 10 m away round one 90° corner: **3 to 8 dB quieter overall than in
  sight, treble at least 6 dB more than bass** (your answer 3a).
- Two rooms and an open door: heard from the doorway's side (right/left ear difference has the
  doorway's sign) and moves as you move past the door.
- Closing that door: at least 15 dB quieter.
- A long hallway with 3 turns: still audible (not the −40 dB floor of today).

## 5. Reverb (rewrite)

- **Each room rings by itself**, with its own baked reverb time per band and size, in a cheap
  reverb (feedback delay network) on the audio thread. Sounds feed the room they are in.
- **You hear your room all round you, and the neighbouring rooms' reverb from their doorways**
  (Wwise's model). Coupled rooms give the natural double-slope ring.
- Outdoors: little reverb, the **far echo** from drop 8 (kept: measured working).
- Steam Audio's reverb simulation (16 to 26 ms per update, **measured**, and no left/right in
  its echoes, **measured** −0.4 dB) and its baked pathing (separate baker process) are removed.
  Steam Audio stays only for the HRTF (left/right/up/down: 11 to 17 dB between the ears,
  **measured**).

**Pass**: box rooms vs Sabine within 15 %; a room next door heard from its door's side; the
first-order reverb can't fail that test the way today's does.

## 6. Deafness and ringing (your numbers)

| | Hurt by a blast (always) | Close blast, not hurt (setting, on) |
|---|---|---|
| Silence | 2 s (small) to 4 s (really close), scaled by damage | 1 to 2 s by distance and loudness |
| Return | 5 s (small) to 15 s (really close) | 3 to 5 s |
| What is silenced | every PBS sound and its reverb, **and voice chat** (each player's voice volume set to 0, restored with the rest) | the same |
| Return shape | bass first, treble last (real temporary hearing loss hits the highs most) | the same |

Settings: on/off for each trigger, silence length x0.5 to x2, return length x0.5 to x2, ringing
tone on/off and its level, voice chat included yes/no.

**Pass**: during the silence everything is at least 60 dB down; voice volume 0; back to
normal within 1 dB at the end; tested offline and in TTT and Sandbox (as the ringing was).

## 7. Settings menu (rewrite)

- **One registry**: every option declared once (label, description, cost, range, tab, preset
  values). The window, "reset", presets and console help are built from it, so nothing can be
  missing (today the reset list is kept by hand).
- **Layout**: Quick (on/off, presets, volume, the 5 most-used sliders) · Sound travel · Reverb
  and echo · Effects (real-life tab of drop 8) · Map and bake (status, Bake / Re-bake / Delete,
  quality, the room view) · Performance (live ms numbers) · Compatibility · Debug.
- A **search box**, a cost badge on every option (as in drop 8), "Simple / Advanced" so the
  first screen isn't a wall of sliders, and **Off clearly separate from A/B**: Off stops PBS
  entirely; A/B (F9) keeps it running and plays vanilla, for comparing.

## 8. Performance (rules and checks)

- Game thread: only "here are the listener and the sounds" and starting sounds. Target **under
  0.5 ms per frame** with PBS on (today +2.3 ms, **measured**).
- **Off = nothing runs**: hooks removed, module stopped. Target within 0.1 ms of PBS not being
  loaded (today +1.2 ms, **measured**).
- The debug overlay only when opened (it costs 0.6 ms a frame and is on in your settings,
  **measured**).
- No per-frame garbage in Lua.
- Bake: low priority, never the game's cores at full.
- The **perf test** (built this round) runs before and after every milestone on gm_construct
  and on your map, with the same scene each time.

### Milestone 0: 0.7 on your map (measured 2026-10-18)

gm_fazbears_forgotten (7,194 brushes, 1,533 props, 237,168 triangles), the perf test's busy
scene (60 props shoving, 8 NPCs), 20 s, i5-12600KF. Average time per frame:

| 0.7 | ms per frame | Lua garbage per frame |
|---|---|---|
| PBS on | 35.5 (p95 80) | 109 KB |
| PBS on, debug overlay off | 28.2 | 107 KB |
| F9 (A/B: vanilla heard, PBS still running) | 29.7 | 93 KB |
| PBS switched off (the engine kept running: a bug, found later) | 14.9 | 84 KB |
| PBS not installed | 10.1 | 55 KB |

Where it went (measured with timing wrappers, PBS on):
- The debug overlay rebuilt its text and called the module four times every frame: about 7 ms.
- Every call into the module now and then stalled **65 to 75 ms** (Play, Update, SetListener):
  the reverb thread rebuilt moving props' meshes and committed the scene while holding the lock
  those calls wait on. Fixed: built and committed outside the lock.
- Switched off, PBS's hooks still ran every frame (4.8 ms and 29 KB of garbage). Fixed: off
  removes every hook (cl_active.lua).
- Per-frame garbage from vector maths in the listener, relay and moving-object hooks. Reduced:
  plain numbers, 30 and 20 updates a second instead of every frame.
- Switching PBS off never stopped the engine: Engine.Stop() was redefined further down as
  Engine.Stop( handle, fade ). Fixed (Engine.Shutdown).

PBS 2.0 beta, same test (2026-10-18): on 11.6 / 13.1 ms, off 12.65, not installed 11.3 / 12.7
(two runs each, about 1.5 ms apart run to run); PBS's own hooks 0.27 ms a frame (target 0.5),
slowest module call 0.54 ms.

## 9. Milestones

| # | What | Ends with |
|---|---|---|
| 0 | Baseline on **your map**: find its file name through the game, measure 0.7 (on, off, F9, bake) | Numbers in the plan, so we know what the lag was |
| 1 | Bake core: air, distance field, rooms, portals, room acoustics, save, `pbs_show_rooms` | Synthetic tests pass; gm_construct and your map baked and shown to you as screenshots |
| 2 | Bake prompt, progress, cache, doors and windows linked | In game: prompt appears, bake survives quitting midway |
| 3 | Sound travel: rooms, direct, portals, doors, mix | Pass criteria of section 4 |
| 4 | Room reverbs and doorway reverb; far echo kept; Steam Audio reverb and pathing removed | Section 5 criteria, perf test not worse |
| 5 | Deafness and voice chat | Section 6 criteria |
| 6 | Lua rewrite and the new settings menu; Off really off | Section 7, off within 0.1 ms |
| **Drop 9** | PBS 2.0 beta for you to play, especially on Fazbear's Forgotten | Notes with what to listen for |
| 7 | Fixes from your listening; performance pass on your map | Section 8 targets |
| 8 | Optional: rays from your head for fine early reflections (High/Max) | Only if 7 leaves room |

Kept from 0.7 (measured, working): audio output and limiter, decoding (WAV, MP3, OGG), HRTF,
server relay, addon compatibility (MW Base, bombs, GWater2, EPVC, M9K), bullets cracking, far
echo, the real-life effects of drop 8.

## 10. Risks

| Risk | What I'd do |
|---|---|
| Watershed splits one room into many or merges two | Turecki's smoothing and merge rules, tuned on test maps; `pbs_show_rooms` to see it; bake quality setting |
| Thin walls or gaps between brushes leak air between rooms | Mark any cube touched by a wall as solid; brushes are exact convex shapes in PBS already |
| Huge outdoor maps: too many cubes | Only reachable air, a height cap, sky above; coarser cubes far from walls |
| Vents narrower than a cube | Fine quality (16 units); vents found as thin rooms |
| Doors that are props or scripted | Link any moving entity whose bounds sit in a portal |
| Your map not available offline | Tests run in game through the test runner, as now |

## 11. Questions (one word each)

1. May I find your map's file name through the game (it lists installed maps) and use the map
   in tests? (my pick: yes)
2. When a map isn't baked:
   a. a prompt: Bake now / Later / Never (my pick)
   b. bake automatically in the background
3. Ringing tone during the silence: a. yes, a tone while everything else is silent (my pick)
   b. pure silence
4. Multiplayer for now: a. each player bakes their own copy (my pick) b. the host sends it

## 12. Sources

- Haumont, Debeir, Sillion, *Volumetric cell-and-portal generation*, Computer Graphics Forum
  22(3), 2003: https://diglib.eg.org/handle/10.2312/8755
- Turecki, Pędzimąż, Pałka, Ziółko, *Automatic portal generation for 3D audio – from triangle
  soup to a portal system*, Computer Science (AGH) 17(3), 2016:
  https://journals.agh.edu.pl/csci/article/view/1611
- Recast region partitioning (watershed on a distance field):
  https://docs.unrealengine.com/4.27/API/Runtime/Navmesh/Recast/rcRegionPartitioning/index.html
- GMod navmesh (server side, floors): https://wiki.facepunch.com/gmod/navmesh
- Coupled rooms: Billon et al. (diffusion model, two rooms joined by an open door),
  https://orbi.uliege.be/handle/2268/32519; level difference through a partition (Billon 2008,
  as cited in the ANSYS verification manual VM300); Jing and Xiang, double-slope decay through an
  aperture: https://www.comsol.com/paper/on-the-use-of-a-diffusion-equation-model-for-sound-energy-flow-prediction-in-acoustically-coupled-spaces-5124
- Raghuvanshi and Snyder 2014 and Project Acoustics: see docs/RESEARCH_AND_REWRITE.md
- Wwise Rooms and Portals: https://www.audiokinetic.com/fr/blog/rooms-and-portals-with-wwise-spatial-audio
- Microsoft patent, audio propagation with zones, portals and voxelized obstructions:
  https://patents.justia.com/patent/10251013
