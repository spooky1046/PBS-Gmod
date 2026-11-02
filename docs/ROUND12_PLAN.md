# Round 12 plan: a better, more accurate bake (2.0.0-beta5)

Nothing here is built yet. I need your OK before I start.

**[V]** = verified: measured or read in the code. **[H]** = a guess I still have to prove.
Evidence:
- `reports/raw/r11/baking.md`: the bake study from round 11;
- `reports/raw/r11b/big_doors.md`: big doors in your maps, and what I found online;
- the beta4 in-game bakes in `reports/raw/r11_soundmap_*`.

## Your answers (2026-11-02)

- Best quality may take **5-10 minutes** on a big map.
- Baking by itself in the background is **a setting; by default PBS still asks**.
- Sharing bakes is **off by default**, with one option to send (host) and one to receive (joiner).
- Garage and big doors: **check my maps** and search online.
- 2-4 GB of RAM is OK, but **every bake option shows an estimate**, plus a RAM warning.

---

## 1. Where the bake stands after beta4

- **Working:**
  - hallways are one space;
  - gm_flatgrass and Nihility bake;
  - doors link when a bake loads, in their closed pose;
  - a damaged file can't crash the module. [V]
- **Still weak** (baking.md section 0 [V]):
  - **Big openings:** a hangar or garage whose door is at least 75 % of the room's width merges
    with the outdoors. Then there is no doorway, the door can't block anything, and the hangar
    rings 0.35 s instead of about 5 s.
  - **Indoors open to the outside:** a big room with a wide opening becomes part of "outdoors".
  - **Vents:** ducts of 24-32 units are only found at Fine detail.
  - **Big maps:** they get coarse cubes and lose doorways. gm_boreas has 75 sealed rooms, and only
    47 of its 198 doors are linked.
  - **Doors on Fazbear's:** 188 of its 256 doors don't attach to a doorway (beta4 in game [V]).
  - **Wide doors on your maps:** only 31 % of 298 surveyed are linked (stage A).
  - **Bakes run inside the game:** Fine on Fazbear's peaks at 540 MB, and on construct at 710 MB
    [V]. A crash in the bake would take the game with it.
  - **Version changes:** every PBS update that changes the bake throws all bakes away.

## 2. What I'd build, in order

### Stage A: big doors (garage, hangar, shutters, gates)

**What your maps do** [V, all 95 workshop maps read in place]:
- 60 maps have a door-like mover at least 128 units on a side, and 42 have wide ones: 606 wide doors
  in all.
- Maps with the most:

  | Map | Wide doors |
  |---|---|
  | gm_everpine_mall | 107 |
  | rp_nycity | 64 |
  | rp_southside | 50 |
  | gm_nihility | 44 |
  | gm_york_remaster | 17 |
  | rp_unioncity | 15 |
  | gm_cloak | 10 |
  | gm_boreas | 7 |
  | gm_fork | 7 |
  | Fazbear's | 4 |
  | gm_mallparking_plus | 3 |

- Almost all of them are ordinary brush doors that PBS already tracks. 550 of the 606 are func_door,
  func_door_rotating (including tilt-up garage doors) or func_movelinear. Most of them rise (276);
  fewer slide (65).
- The garage-door look is usually a model riding on such a brush. Only 21 are real animated prop doors.

**Why they don't block sound today** [V, an offline probe baked 9 of these maps]. Of 298 wide doors:
- **92 (31 %)** are linked to a doorway and work.
- **138 (46 %)** have the same room on both sides. The door spans most of the wall, so the bake merges
  the garage with what's outside, and there is no doorway to shut. Example: gm_mallparking_plus' two
  cargo doors both sit inside one 23,458 m³ room.
- **68 (23 %)** sit between two rooms but aren't linked: the door plane is slightly off the doorway,
  or it covers under 25 % of it [H].
- Two smaller bugs:
  - **Toggled walls:** a toggled func_brush is baked as a permanent wall.
  - **Parented doors:** for a door attached to another moving part, the server mixes up its
    coordinates, so its shut position lands far from the door. Everpine's shutters are an example
    [code V, effect H].

**The fix:**
1. **Shut doors split rooms in the bake.**
   - Treat every door, shut, as a wall, and flood the air from both sides of it. If the two sides
     don't meet, the door separates two rooms and becomes a doorway of its own.
   - Tested offline: 61 of 139 merged wide doors seal. That includes all 5 on gm_cloak, 30 of 36 on
     rp_nycity, 21 of 36 on rp_southside and 2 of 3 on gm_mallparking_plus [V].
   - The rest leak through gaps beside or above the door. Boreas' hangar has 35 units of air above
     its doors. Those get the next item.
   - Double doors seal together. Usually under 1 ms per door [V].
2. **Doors that almost seal** (a gap under about 64 units) still become doorways. Their shut loss is
   scaled by how much of the opening they cover, so a hangar door with a gap above it blocks most
   of the sound but not all [H].
3. **Link every part of a door to its doorway**, with a looser plane match, so the 68 unlinked ones
   attach.
4. **"How open" is how much of the opening is uncovered**, not how far the door has travelled.
   - Today a door counts as fully open at 2/3 of its travel.
   - 147 of 364 wide doors still cover more than 10 % of their opening when fully open.
   - This uses world positions, which also fixes parented doors.
5. **Also tracked:**
   - physics-box doors and train doors (func_physbox, func_tracktrain);
   - toggled walls (func_brush, func_wall_toggle), as doors instead of permanent walls;
   - animated prop doors (shut box at spawn, openness from the animation).
6. Test scenes (garage, hangar with a gap above, shutters, double doors, parented door), then in game
   on gm_mallparking_plus, rp_nycity, rp_southside, gm_cloak, gm_boreas and gm_everpine_mall.
   - Everpine's store fronts are built from props, which offline bakes leave out. Only the game can
     tell whether they seal.

### Stage B: accurate rooms

1. **Indoors and outdoors are split by the roof.**
   - An air cube with a ceiling above it is "covered".
   - A covered room is never merged with open sky. A hangar, garage or open-sided hall becomes its
     own room, with a doorway in its door plane.
   - So its door can block sound, and it rings like a hall.
   - Small overhangs (eaves, balconies, bus stops) stay outdoors.
   - [H: needs checking on construct, toska, boreas and Fazbear's with the room view.]
2. **Wide openings stay doorways.** An opening narrower than about 60 % of *either* side stays a
   doorway (today only the smaller side counts).
   - The map's own **areaportals** (the exact door and window shapes mappers place) become doorways
     too, linked to the door they belong to.
   - On maps without areaportals, nothing changes. [V that southside has 183 and toska 82]
3. **Vents:**
   - A "gap rescue" pass finds 24-32-unit ducts at Normal detail. It checks thin gaps with rays,
     which don't leak through walls.
   - Ducts carry sound the way you'd expect: about 0.1-0.3 dB per metre and 1-3 dB per bend.
     The sound follows the duct instead of cutting through its walls. [H: tuned by ear]
4. **Reverb measured with rays during the bake.**
   - About 2,000 rays per space, bounced through the real map (Kuttruff's method).
   - Odd rooms (courtyards, mixed materials, rooms open to other rooms) then ring right.
   - About 2 s per map [H].
5. **Cleanup:**
   - tiny slivers of doorway are folded into the big ones (about half of construct's 1,200 doorways
     go away);
   - stacked outdoor layers are joined;
   - each doorway's centre goes at its narrowest point.

### Stage C: quality levels, estimates and RAM

| Level | Cubes | Extras | Expected on a big map |
|---|---|---|---|
| Fast | 32 | none | under 1 min |
| Normal | 24 | gap rescue | about 1 min |
| Accurate | 16 | gap rescue, ray reverb | 1-3 min |
| **Ultra (new)** | 8-12 near walls and indoors, coarse in open air | gap rescue, ray reverb with more rays, every vent | 5-10 min |

- Ultra relies on **adaptive cube sizes**: fine cubes only where they matter. 93-99.6 % of a map's
  air is open sky [V]. The open air is baked coarse, the indoor zones fine, and the two are
  stitched together.
  - This also gives huge maps like gm_boreas real detail indoors instead of 56-unit cubes.
  - It is the biggest item: about 1-2 weeks of work.
- **Every level shows an estimate for this map** before you bake: time and peak RAM. The numbers
  come from a quick air count (1/8 of the work) and the measured speed per cube.
  - The estimate turns orange, with a warning, when the RAM would be more than half of the free
    memory, and red when it won't fit.
- The bake **runs in its own process** (like the pathing baker PBS already has):
  - the game's memory is untouched, and a crash or a cancel never hurts the game;
  - it uses 2-4 cores at low priority, so the game stays smooth.

### Stage D: a smarter bake

1. **Bake automatically** (a setting, off by default). With it on, a map without a bake is baked in
   the background 15-20 s after you spawn. With it off, you get today's prompt.
2. **Coarse first, then refine.** A quick Fast bake is ready in seconds, and the chosen level
   replaces it when done (with a short fade, so sounds don't jump).
3. **Quality report** in the Map tab, for example: *Good*, *Coarse: narrow doors may be missed*, or
   *5 doors not found*.
   - Unlinked doors show in red in the room view.
   - Rooms are labelled with their size and reverb time.
   - A "Bake again at a higher level" button.
4. **Sharing bakes** (both off by default):
   - "Send my bakes to players who join" (host);
   - "Accept bakes from the host" (joiner).
   - A bake is 78-589 KB packed [V]. It is checked against the map and versions, and read with full
     bounds checks; if anything is off, the joiner bakes their own.
5. **PBS updates keep your bakes.** An update that only changes the reverb maths or the doors
   recomputes those when the map loads. Only a change to how rooms are found re-bakes, and the old
   bake keeps working while the new one runs.
6. **Smaller bake files** (about 100x smaller [H]), and less RAM while playing.

### Stage E: speed

- Merging rooms works on the room list instead of rescanning every cube: about 25 % off the bake [H].
- The cube size is picked from the quick air count instead of retrying.
- The bake floods from the spawn points first, which gives the same rooms for every player.

---

## 3. Release

**2.0.0-beta5**, built in the order A, B, E, C (without Ultra), D, then Ultra.
- If adaptive cubes (Ultra) take long, I'll ship everything else as beta5 first and Ultra as beta6.
- Maps re-bake once, for the last time: after this, updates keep your bakes.

Testing:
- Offline first: each item gets a test scene (hangar, garage, vents, courtyard, two-sided openings).
- Then in game after your "go": construct, flatgrass, Fazbear's, toska, boreas, and the maps with big
  doors from the survey.
- I'll compare the room view and the quality report before and after.
