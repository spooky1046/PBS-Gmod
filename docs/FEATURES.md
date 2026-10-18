# PBS features (2.0 beta, 2026-10-18)

How each was checked: **game** = an in-game test on your map or gm_construct, **offline** =
the module's own test programs (32 + 152 checks, all passing), **code** = the setting exists,
is in the menu and the code reads it (all 54 menu options checked).

## New in PBS 2 (what you asked for)

| Feature | Checked |
|---|---|
| **Sound map bake**: the map's air cut into rooms, doorways, corridor joints and openings, each room's size and how long it rings | game: your map 7.6 s, 172 rooms, 261 doorways; gm_construct 8.7 s, 218 rooms |
| Bake **prompt** on maps without one (Bake now / Later / Never), progress line, "ready" message in chat | game |
| Bake runs in the **background** while you play, low priority, on the efficiency cores; saved per map; everyone bakes their own | game |
| Bake settings: detail (coarse / normal / fine), offer on/off, bake again, cancel, delete, forget "never" | code |
| **Show the rooms and doorways** (`pbs_show_rooms`) | game (screenshots) |
| Big maps: the 3D skybox and invisible sealing ceilings are left out | offline + game (gm_construct) |
| **Sound through doorways and down hallways**: the shortest way through the openings, heard from the opening it comes in by, a little quieter and duller per turn | offline (corner: 3 dB quieter, first sound 6 dB duller; doorway: 8.7 dB louder on its side) |
| **Doors** open and shut the doorways they sit in (doors, sliding doors, breakable windows, toggled walls) | game (a real door on your map) + offline (shut: 26 dB quieter) |
| **Every room rings by itself**: yours all round you, the next room from its doorway | offline (level within 1 dB of room acoustics theory) |
| **Deafness** when hurt by a blast: silence under the ringing tone (2 s small to 4 s close), back over 5 to 15 s, bass first | game (silent until 4 s, 73 % at 15 s, back at 20 s) + offline (70 dB down) |
| Deafness after a close blast that doesn't hurt (1 to 2 s, back over 3 to 5 s) | code + offline |
| **Voice chat** goes silent with the deafness and comes back with it | code (needs a friend to hear it) |
| Deafness settings: each trigger on/off, silence x0.5 to x2, return x0.5 to x2, tone level, voice chat on/off | code |
| **New settings menu**: tabs, search, simple/advanced, presets (Light/Balanced/Detailed), cost of every option, live numbers, reset, `pbs_help` | game (builds); the flashing you saw is fixed, waiting to be installed |
| **Off is really off** (nothing runs; also fixes 0.7's "off" never stopping the engine); Compare (A/B, your F9) kept apart | game |
| **Lag**: on your map 11.6 to 13.1 ms a frame (0.7: 35.5), PBS's own work 0.27 ms a frame (0.7: about 11) | game (perf test) |

## From earlier drops, still in

| Feature | Checked |
|---|---|
| 3D audio for headphones (HRTF), stronger left/right and above/below | offline |
| Distance like the normal game (fitted to vanilla), air absorption, doppler | offline |
| Speed of sound (off / far loud sounds / every sound) | offline |
| Walls block sound by material and thickness; bending round nearby corners; props block | offline |
| Reverb from Steam Audio and baked paths, only on maps without a sound map | offline |
| Far echo from distant buildings and hills, and from the horizon | offline |
| Less reverb on sounds with their own recorded echo; very loud sounds drier | offline + code |
| Physics impacts as loud as they hit (metal rings, heavy sounds weightier) | game (drop 5) |
| NPC speech through PBS (lip sync and captions kept); all game sounds relayed from the server | game (M3) |
| Under water, closed vehicles | offline + game (drop 7) |
| Wind when moving fast, people block sound, ground effect, gun direction | offline |
| Explosions: extra bass, the pressure-wave thump | offline + game |
| Bullets crack and whizz past (M9K's own whizz kept or replaced) | game (drop 8) |
| Addons: MW Base, HBOMBS / Garry's Bombs blasts, GWater2, Enhanced Proximity Voice Chat | game (drop 7, 8) |
| Settings key F10, benchmark, debug overlay (now cheap), installer (full / module only / uninstall) | game |

## Not done yet

- **Tuning by ear** (milestone 7): how dull per corner, how wet the rooms are, the deafness feel.
  Needs your listening on drop 9.
- **Fine early reflections** (milestone 8, optional, only if there is room after tuning).
- From before PBS 2: your friend's PC benchmark and a real 4-player session (joining players,
  a friend without the DLL), and voice chat during deafness with a friend.
- One in-game check of the sound through a doorway on your map (written, it runs next time the
  game is closed).
