# Round 11 plan: Bon, Nosey, corners, endings, directions, baking

Nothing here is built yet. I need your OK before I start (questions at the end).

**[V]** = verified: measured or read in the code, with the report that shows it.
**[H]** = a guess I still have to prove.
The six reports behind this plan are in `reports/raw/r11/`:
`bon_nosey.md`, `corners.md`, `endings.md`, `directions.md`, `reverb_rays.md` and `baking.md`.

About Ghidra: Bon and Nosey are Lua scripts plus WAV/MP3 files, not compiled code. So I unpacked and
read them directly from copies. Your workshop folder was only read, never changed.

---

## 1. Why it still sounds bad

### Nosey's doubled steps: PBS plays her footsteps as endless loops [V]

- Every Nosey and Bon step file was exported from FL Studio. Each one carries a loop marker over the
  whole sound (a `smpl` chunk of type 0x400).
- PBS treats any loop marker as "loop this", both on the server and in the module. So each step keeps
  looping until the same file plays again.
- After a few steps, all 5 of Nosey's step files are looping at once, even when she stands still.
- Bon has the same problem: up to 9 step files, and his 15-second `Bon_kill.wav` loops too.
- It happens with the pills and the nextbots alike, and everyone hears it.
- Round 10's pill test counted step *starts* only, so it couldn't see this. Sorry about that.
- Withered Bon is not affected: his steps are small MP3s with no loop marker.

### Bon "right next to you": no single bug, several likely causes [H]

I found nothing in PBS that puts a Bon sound at your head. These are the likely causes, most likely first:

1. **The first play of each long Bon sound is vanilla, not PBS.**
   - Bon's MP3s are 117-316 KB, over the 96 KB that PBS decodes on the spot.
   - His voice and kill WAVs are 0.9-3.3 MB, over the 640 KB limit.
   - Nextbot sounds are never loaded ahead of time. [V for the sizes and limits]
2. **On the pill user's own PC, Bon's voice lines fall back to vanilla as flat stereo with no
   direction.** [V in the code; H that you hear it]
3. **The Gentoi Bon nextbot's "Volume" sliders actually set how far the sound carries.** At 0, Source
   plays it everywhere with no direction. [V in its code]
4. A nextbot outside your view area (dormant) can report an old position. [H]
5. Some of it is by design in the addon: the jumpscare puts your camera inside Bon's head, and Withered
   Bon's jumpscare is a flat 2D sound. [V]

### Corners and vents: the corner search gives up too often [V]

- Behind a wall, a sound either finds a way round the corner and stays almost as loud, or it drops
  straight to the "through walls" floor (-23 to -40 dB). There is nothing in between.
- The search fails often:
  - on walls built from several pieces;
  - on any path that needs two corners;
  - for sounds sitting just inside the floor;
  - and it forgets a corner it found a moment ago.
- Walking past a corner, the level fell **23-29 dB within 0.2 s**, then flickered.
- Vents are worse:
  - at the Normal bake detail, ducts narrower than about 48 units aren't air at all, so the sound map
    has no way through them;
  - even when a duct is found, PBS spreads the sound as if it were in open air.
- You're right about vents, by the way. A duct guides sound, like a speaking tube. Loss should be small:
  roughly 0.1-0.3 dB per metre and 1-3 dB per bend [H, to be tuned by ear].

### Sounds that "echo and then just stop" [V]

1. **On maps without a sound map**, Steam Audio's reverb hits a wall at 0.6-0.7 s in small or hard rooms.
   It goes to silence within 0.1 s, while a real room would still be ringing. 64 bounces run out at about
   that time.
2. **The far echo** (gunfire and explosions) is 32 separate copies with nothing after the last one. It
   stops dead after 1-3 s instead of dying away.
3. **A gun's "echo" is often recorded in the file itself.** PBS adds very little room reverb to those
   sounds (about 24 dB under normal). So when the next shot or a stop cuts the file, the echo goes with it.
4. **Far sounds get cut while still on their way to you.** A sound that is stopped while its
   speed-of-sound delay is still running plays only for the 19 ms fade.
5. **Fades never quite reach zero**, so stops can click.

### Directions "from the wrong side" [V]

- Left and right are not swapped: 24 of 24 test cases came out on the correct ear.
- Through walls, PBS plays the sound **only from the doorway where the way round enters your room**.
  That path is 26-43 dB louder than the part through the wall, so the source's own side disappears.
- With two or more doorways, the loudest one wins and **swaps instantly**. That gives jumps of 8-17 dB
  between your ears.
- Walking through a doorway puts that entry point at your head, so the direction briefly points anywhere.
- Corner directions snap to 15° search steps, so they can be off by up to 37°.

### Baking [V]

- **Hallways are split for three reasons that pile up.** A 41 m hallway becomes 6 rooms.
  - The room finder drains each half of a hallway into the room at its end.
  - A second step cuts each half out as a corridor.
  - A third step cuts every corridor into 8 m pieces.
  - Every cut counts as an open window in the reverb maths. So that hallway rings **0.22-0.32 s
    instead of about 0.7 s**.
- **Hangars and big rooms open to the outside.** A door at least 75 % as wide as the hangar merges the
  hangar with the outdoors.
  - There is no doorway, so the hangar door can't block sound.
  - The hangar rings 0.35 s as "outdoors" instead of about 5 s.
- **Vents.** Ducts of 24-32 units need the Fine detail (16). Big maps that are forced to coarse cubes lose
  doors: gm_boreas has 75 sealed rooms, and only 47 of its 198 doors are linked.
- **Two maps can't bake at all:**
  - gm_flatgrass: its skybox box swallows the play area;
  - Nihility: the "too big" retry steps skip the size that would fit.

### "Do the rays need more bounces?" [V]

- **On a baked map, no.** Nothing bounces there: each room's reverb is a formula-driven reverb that
  already acts like endless bounces.
- What's missing is the *first few* bounces, the **early reflections**: the slap off the wall beside you.
  Those carry room size and direction.
- **On maps without a bake, more bounces would help a little.** Tails in hard rooms are 31-40 % short.
  The bigger problem there is the cliff at 0.6-0.7 s (see endings above).

---

## 2. What I'd build, in order

Effort: S = small, M = medium, L = large. The CPU costs are for your 12600KF. On your friend's 6700K,
expect roughly double [H].

### Stage 1: Bon and Nosey (S)

1. **Footsteps stop looping.** Loop markers of type 0x400 (FL Studio's) are ignored, on the server and
   in the module. The usual loop types 0, 1 and 2 keep working: the gun and rotor loops of other addons
   use those [V].
   - This needs one vanilla check in game (check A below): does Source itself loop these files? I
     expect not [H].
2. **First plays go through PBS.**
   - A long sound that is still loading waits up to 0.3 s instead of playing vanilla.
   - The server tells clients ahead of time which sounds a nextbot type uses.
   - Risk: the very first play of a long file can start up to 0.3 s late.
3. **The pill user's own fallback keeps its direction** (the `)` prefix, as relayed sounds already do).
4. **Dormant nextbots** use the sound's own position instead of an old one.
5. **The pill test counts copies still playing 3 s after the walk stops**, and covers the three nextbots
   too.

### Stage 2: corners (M)

Prototyped and measured: across six corner scenes, **0 failures and a worst step of 1.3 dB**, down from
23-29 dB drops [V].

1. **Remember a found corner** and re-check it with 2-3 rays instead of giving up.
2. **Search the corners of the actual wall pieces** in the way, and pair corners for two-corner paths.
3. **Corner chains**: extend a held corner when you walk round a second corner.
4. Search from the corrected position for sounds that sit just inside the floor.
5. If the search fails right after a success, fade to the floor over 0.5 s instead of 60 ms.
6. Doors and props get corner candidates too.

Cost: about +6 % of one core in the worst case (24 sounds behind walls) [H]. There will be a "Corner
search" setting:

- Normal: everything above;
- Thorough: a bigger search budget and longer corner chains.

### Stage 3: endings (M)

1. **On maps without a bake, the reverb's late part comes from PBS's own room reverb**, crossfaded in at
   0.3 s. No more cliff.
   - Cost: about the same as today, because the expensive part gets shorter.
2. **The far echo dies away**: the echo taps spread out over time, and a small rumbling tail fades
   to silence.
3. **A stop travels at the speed of sound**, so a far shot plays out for as long as it was still on its
   way to you.
4. **Fades reach zero**, so stops don't click.
5. When you move between rooms, the old room's reverb fades out from its doorway instead of being cut.
6. Loud sounds get their full room reverb back, and the file's own recorded echo is cut shorter
   instead. A gun in a closet rings short; in a hall it rings long. (From the reverb report, option 1.)

### Stage 4: directions (M)

1. **One direction per sound, made from all its paths**: through the wall, round the corner, and through
   each doorway. Louder paths count more, and the *first* sound to arrive counts extra, as in real life.
2. When the paths are spread out (two doors on either side), the sound gets **wider** instead of
   jumping to one door.
3. The direction **turns smoothly**: at most 360° per second, and a different doorway takes over only
   if it is 3 dB louder for 0.2 s. Turning your head stays instant.
4. While you walk through a doorway, the sound comes from the side it passes through from.
5. Corners over the top of a wall or roof come out at the correct angle.
6. **A detour costs loudness**: a way round that is 3 times longer than straight is quieter. How strong
   that cost is depends on question 2 below.

Cost: this is **cheaper** than today: -0.44 ms per audio block at 64 sounds [V], because each sound is
rendered once instead of twice.

### Stage 5: an accurate bake (L)

1. **Bugs first:**
   - gm_flatgrass bakes;
   - Nihility bakes;
   - a damaged bake file can't crash the module;
   - doors link when a bake loads, in their closed position, so a door change never needs a new bake.
2. **A hallway is one space.** The pieces stay as waypoints for routing round bends. The reverb is the
   whole hallway's: about 0.7 s instead of 0.22-0.32 s [H, bracketed by measurements]. The room view
   colours it as one.
3. **Indoors and outdoors are split by the roof.** Hangars, garages and open halls become their own room,
   with a doorway in the door plane. Their doors block sound again, and they ring like a hall [H: test
   on construct, toska, boreas and Fazbear's].
4. **Wide openings stay doorways.** The map's own areaportals (exact door and window shapes, on maps
   that have them) are used as doorways.
5. **Vents:**
   - a "gap rescue" pass finds 24-32-unit ducts at Normal detail;
   - ducts guide sound: about 0.1-0.3 dB per metre and 1-3 dB per bend, following the duct instead of
     cutting through its walls [H, to be tuned by ear].
6. **Reverb times measured with rays during the bake**: about 2 s extra per map [H]. Odd rooms
   (courtyards, mixed materials) then ring right.

### Stage 6: more real reverb (M)

1. **Early reflections**: the first bounces off the walls near you, from their real direction (a slap
   from the wall on your left comes from the left).
   - Cost: about 1-2 % of the audio budget and under 1 % of a core [V for the audio part].
   - This is a setting.
2. **Rooms pass their reverb to each other.** A small room off a concrete hall keeps the hall's long
   tail after its own short one.
3. A smoother reverb for big halls (16 delay lines instead of 8, no gap at the start).

### Stage 7: a smarter bake (M)

1. **It just happens.** A map without a bake is baked in the background 15-20 s after you spawn, with
   no popup. A small note says when it's done and how good it came out. You can turn it off, and
   "never on this map" stays.
2. **A quick coarse bake first, then the fine one**, swapped in when ready (with a short fade).
3. **A quality report** in the Map tab, for example: *Good*, *Coarse: narrow doors may be missed*, or
   *5 doors not found*. Unlinked doors show in red in the room view.
4. **The host sends their bake to friends who join** (78-589 KB per map [V]). Friends skip the bake,
   and everyone hears the same rooms.
5. **PBS updates no longer throw bakes away** unless the geometry part changed. The old bake keeps
   working while a new one runs.
6. **Bake files about 100 times smaller** [H], and the bake runs in its own process, so it can't hitch
   or crash the game.

### Stage 8: settings and quality options (S)

The new options get the same short description and cost tag as the existing ones:

- **Map tab:**
  - "Sound map detail": Fast, Normal or Accurate. Accurate means Fine cubes near walls, gap rescue and
    measured reverb.
  - "Bake automatically".
  - "Share my bake with friends" (host).
  - The quality report, with a "Bake again at higher detail" button.
- **Walls and corners**: "Corner search": Normal or Thorough.
- **Reverb**:
  - "Early reflections": Off, Near sounds, or All.
  - "Rooms pass their echo on".
  - Without a sound map: up to 192 bounces.
- **Presets**: Light, Balanced, Detailed and a new **Max**, which turns everything up. After you run
  `pbs_benchmark`, each preset shows what it costs on your PC.
- A **"Reset this tab"** button.

### Later, not in this round

Adaptive cube sizes, so huge maps like gm_boreas get Fine detail indoors and coarse detail outdoors.
That is 1-2 weeks of work.

---

## 3. Releases

My suggestion is two releases, so you hear the fixes sooner:

- **2.0.0-beta4: stages 1-4, plus the bake bugs and "a hallway is one space".**
  - Covers Bon, Nosey, corners, endings, directions and hallways.
  - Maps re-bake once.
- **2.0.0-beta5: stages 5-8.**
  - Covers the accurate bake, more real reverb, the smarter bake and the settings.

Each stage gets offline tests first: the corner scenes, the echo probes and the direction walks from
the reports become automatic tests. In-game tests come only after you say "go".

## 4. In-game checks (only after your "go")

These need the PC for about 10 minutes, and I close the game afterwards. You don't need to be there.

- **A.** With PBS off, does vanilla loop Nosey's step file and `bon_kill.wav`? This decides fix 1.1.
- **B.** In vanilla, the same file twice on one entity: does it overlap or cut? This decides whether
  PBS's "same name cuts the last one" rule goes.
- **C.** In vanilla, is a stereo MP3 with `)` positional?
- After building: Nosey and Bon pills and nextbots walk, then stop. No copies should still be playing
  3 s later.
