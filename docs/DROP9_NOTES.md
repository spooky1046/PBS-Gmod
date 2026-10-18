# Test drop 9: PBS 2.0 beta

2026-10-18, PBS 2.0.0-beta1. Installed for you (development install). Installer for friends:
`dist/PhysicallyBasedSound-2.0.0-beta1.zip`. Settings: F10 (new window).

## What is new

### Sound travels through the map (the sound map)

- On a map without one, PBS offers to **bake a sound map**: the map's air cut into rooms and the
  doorways, corridor joints and openings between them, with each room's size and how long it
  rings. It runs in the background while you play, about 9 s on gm_construct and on Fazbear's
  Forgotten, and is saved. Each player bakes their own. Settings > Map and bake: bake again,
  detail, delete, and **Show the rooms and doorways** to see it.
- A sound in another room now comes **through the doorway**, from the doorway's side, and round
  corners down hallways: a little quieter per turn, the treble more than the bass (offline: 20 m
  round one corner of a hallway is 3 dB quieter than in sight and its first sound 6 dB duller,
  "almost as loud but duller").
- **Doors** open and shut the doorways they sit in (a shut door: 26 dB quieter in the test).
  Breakable windows open when they break.
- **Every room rings by itself**: yours all round you, the next room from its doorway. A big
  hall rings long, a small room short. Without a sound map PBS works as before.

### Deafness (your numbers)

- Hurt by a blast: **silence** under the ringing tone, 2 s for a small blast up to 4 s really
  close, then hearing comes back over 5 to 15 s, the bass first and the treble last. A close
  blast that doesn't hurt: 1 to 2 s and 3 to 5 s. **Voice chat** goes silent with it.
- Settings > Real life > Deafness: each on or off, how long, the tone, voice chat.

### Lag

Measured on Fazbear's Forgotten with the perf test's busy scene (60 props shoving, 8 NPCs,
20 s), average time per frame:

| | 0.7 | 2.0 beta |
|---|---|---|
| PBS on | 35.5 ms (95 % of frames under 80 ms) | **11.6 to 13.1 ms** (under 15.8 ms) |
| PBS's own work on the game's thread | about 11 ms | **0.27 ms** |
| Slowest call into PBS | 75 ms | **0.5 ms** |
| PBS off | (the engine kept running, see below) | **12.65 ms** |
| Without PBS installed | 10.1 to 11.3 ms | 11.3 to 12.7 ms |

Two runs each; from run to run the same setup varies by about 1.5 ms, so with PBS 2 on, off and
not installed are the same within that.

What it was:
- **Switching PBS off never stopped it** (two functions had the same name; the second replaced
  the first). Now off runs nothing: no hooks, no engine, no threads (checked in game).
- Moving props froze every sound call for up to 75 ms on big maps (the reverb thread held a lock
  while rebuilding them). Fixed, and with a sound map that work isn't needed at all.
- The debug overlay (on in your settings) cost about 7 ms a frame; now about 0.1 ms.
- Less Lua garbage every frame (the listener, sounds following their entities, moving objects).

### Settings window

- New tabs: Quick, Sound travel, Reverb and echo, Real life, Map and bake, Performance,
  Compatibility, Debug. A **search box**, and **Show advanced options** (off: the first screen
  isn't a wall of sliders). Every option says what it costs.
- **On/off** is apart from **Compare (A/B)**: off runs nothing of PBS; A/B (your F9) keeps PBS
  running and lets you hear the game's own sound.
- Presets: Light, Balanced, Detailed. `pbs_help <words>` in the console lists the settings.

## For you to test

1. Fazbear's Forgotten (already baked by my tests, so it won't ask; on other maps say **Bake
   now**): walk around with a friend shooting or a looping sound in another room. Does it come
   from the doorway? Down a hallway, round one or two
   corners: almost as loud but duller, as you wanted? Too dull, too quiet, too loud?
2. Shut a door between you and the sound, open it again.
3. Rooms: does a big hall ring and a small room not? Outside: dry with the far echo?
4. A grenade or explosion close enough to hurt you: the silence, the tone, the slow return (bass
   first). Voice chat with a friend during it.
5. **Lag** on Fazbear's: compare with 0.7 (FPS counter: `cl_showfps 1`). And PBS **off** in the
   settings: there should be no difference to not having PBS at all.
6. The settings window: can you find things? What's missing or confusing?

## Known limits

- How much quieter and duller a sound gets per corner and doorway (3 dB in the bass, 6 in the
  middle, 12 in the treble per 90° turn, at most) is my estimate of what walls reflecting round
  corners add to pure bending. Tell me "too dull", "too quiet" or "too loud" and where.
- The room reverb's loudness comes from each room's size and walls (statistical room acoustics,
  checked offline within 1 dB). Concrete halls ring a lot; if a room sounds too wet, tell me which.
- Inside one room PBS still uses the older search round nearby obstacles; the sound map does
  everything between rooms.
- Doors that are far away and out of the game's view keep the state they had when last seen.
- While a bake runs (about 8 s on your map) the game is a little slower (31 ms a frame before,
  39 during, before the bake was moved to the efficiency cores).
- Maps without a sound map (you chose "Later" or "Never") sound like 0.7.
- With your addons GMod sometimes crashes when changing map (in `amd_ags_x64.dll`, the AMD GPU
  library; 3 times in today's tests, never in PBS, also before PBS 2).
- Everyone bakes their own sound map (your choice); friends get the same offer.
