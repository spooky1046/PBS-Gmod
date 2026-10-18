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

FILL

### Settings window

- New tabs: Quick, Sound travel, Reverb and echo, Real life, Map and bake, Performance,
  Compatibility, Debug. A **search box**, and **Show advanced options** (off: the first screen
  isn't a wall of sliders). Every option says what it costs.
- **On/off** is apart from **Compare (A/B)**: off runs nothing of PBS; A/B (your F9) keeps PBS
  running and lets you hear the game's own sound.
- Presets: Light, Balanced, Detailed. `pbs_help <words>` in the console lists the settings.

## For you to test

1. Fazbear's Forgotten: when it asks, **Bake now**. Then walk around with a friend shooting or a
   looping sound in another room: does it come from the doorway? Down a hallway, round one or two
   corners: almost as loud but duller, as you wanted? Too dull, too quiet, too loud?
2. Shut a door between you and the sound, open it again.
3. Rooms: does a big hall ring and a small room not? Outside: dry with the far echo?
4. A grenade or explosion close enough to hurt you: the silence, the tone, the slow return (bass
   first). Voice chat with a friend during it.
5. **Lag** on Fazbear's: compare with 0.7 (FPS counter: `cl_showfps 1`). And PBS **off** in the
   settings: there should be no difference to not having PBS at all.
6. The settings window: can you find things? What's missing or confusing?

## Known limits

FILL
