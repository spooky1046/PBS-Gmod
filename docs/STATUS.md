# How good is PBS right now (2.0.0-beta15, December 2026)

An honest picture of where PBS stands, for the owner and for whoever works on it next. Every claim
says how it is known: **heard** (the owner's own words after listening), **measured** (a test or
in-game run, with the numbers), or **not yet checked**.

## In short

The core works and is fast. Direction, distance, doppler, walls, doors, room reverb and the sound
map bake are solid and well tested, since beta14 in the game again too (the game tests had stopped at
beta8). What is missing is **listening**. Big changes since beta4 fixed the owner's last complaints
(corners, abrupt endings, wrong directions, Bon and Nosey) and beta10 to beta15 changed much of the
rest; they pass every test, but nobody has listened to them yet. Multiplayer with friends works
but has barely been tried. A fair label is **a good beta that needs ears and a friends session
before 2.0**.

## What the owner has heard

| What | Verdict | When |
|---|---|---|
| Direction, including above and below | "a lot better ... that works really well" | M2, 2026-10-11 |
| Doppler | "works" | M2 |
| Room reverb | "actually quite nice" | 2.0 beta1, 2026-10-18 |
| Lag compared with 0.7 | "better" | 2.0 beta1 |
| Overall after round 9 fixes | "Ok its really nice" | 2026-10-19 |
| Multiplayer | "multiplayer works" | 2026-10-27 |
| Next room through a door | "too quiet" (made 3 dB louder in round 9, not re-heard) | 2026-10-18 |
| Corners in hallways | "sometimes good, sometimes a lot worse" | 2026-10-18 |
| Last list of problems: corners die at once, echoes stop abruptly, directions through walls mostly on the wrong side, Bon sounds right next to you, Nosey's steps doubled | Fixed in beta4 (below), not re-heard | 2026-10-27 |

## What is measured

| Area | Result | How |
|---|---|---|
| Offline tests | 223 + 501 checks pass, Lua check clean (beta15) | `pbs_tests`, `pbs_soundmap_tests`, `tools/luacheck` (2026-12-23) |
| Frame cost | Beta15: PBS's own hooks and calls take 0.35 ms a frame in a busy scene on gm_construct (0.31 client, 0.04 server), timed one by one; whole frames could not be compared (other programs running: 17.0 and 19.7 ms with PBS, 22.0 and 17.2 without). Beta8: PBS adds 1.4 ms a frame in a busy scene on gm_construct (2.3 ms in round 8; 0.7 cost 35.5 ms on Fazbear's Forgotten against 11.6-13.1 ms for beta1). With `pbs_enable 0` nothing of PBS runs. | `perf` in-game test, 2026-12-23 and beta8 |
| Starting a sound in another room | 73 microseconds on gm_construct, 36 on gm_boreas (was 2.2 ms and 143 ms) | Round 14 speed-up measurements (commit "2.0.0-beta8") |
| Bake | gm_construct Normal 17 s and 572 MB (it said 643), Fazbear's Forgotten Fast 12 s and 76 MB (71); no frame over 46 ms meanwhile; loading a saved bake 0.6 s, no frame over 14 ms. (Beta8: gm_construct Accurate 31 s, Ultra 153 s) | `soundmap` in-game test, after beta13 (2026-12-22) |
| Bon, Nosey and nextbots | 0 sounds left playing after a pill and 3 nextbots | `pill` in-game test, after beta13 |
| Loops, elevators, map changes | Pass | `loops`, `mover` and `mapswitch` in-game tests, after beta13 |
| Doors in the game | A shut door on Fazbear's Forgotten and on gm_mallparking_plus: 30 dB less through it, 198 and 129 doors linked | `soundmap` in-game test, after beta13 |
| Comparing with the normal game (F9) | Loops go over and come back once each, also ones that start or change meanwhile | `beta14` in-game test |
| Voice chat behind a wall | With proximity voice: 15 % of its loudness comes through a wall at 7 m, 3 % (the least PBS leaves) at 40 m, none while you are deaf, each player's own volume kept. In normal voice chat walls do nothing unless you set them to | `beta14` in-game test, with a bot |
| Nukes (Nuke Pack 4, GMissiles) | Flash, wave and bang all from the nuke's direction | `beta14` in-game test |
| Reverb against theory | Seven rooms from a tiled bathroom to a hangar: loudness within 1.5 dB, the middle rings within 6 % of what the bake says (the bass of a hangar 20 % too short), the tail's tones as even as a perfect one's within 2 dB, and the treble follows the air within 15 % up to 8 kHz | Offline measuring bench and `pbs_soundmap_tests review`, after round 5's fixes |
| Doors | A shut door costs about 30 dB; wide doors linked went from 92 to 201 of 298 on 9 maps (round 12) | In-game and offline |
| Walls | PBS's own wall traces agree with the game's on 99.6-100 % of rays | M4 |
| Matches vanilla where it should | Loudness calibrated against vanilla (A/B), same-name sounds and loop flags behave as in the game | M2, round 11 vanilla checks |

## Built, tested, but not heard by the owner yet

These came in betas 4 to 15 and pass their tests. Whether they sound right is **not yet checked**.

- Corners: reworked bending that holds a corner and follows you round several (beta4).
- Abrupt endings: the room's reverb carries a recorded echo's tail, the far echo dies away, a stop
  travels at the speed of sound and fades reach zero (beta4).
- Directions through walls: one direction per sound made from all its paths (through the wall,
  round the corner, each doorway), the louder and the first to arrive counting more, turning
  smoothly (beta4).
- Hallways as one space, so a long corridor is not cut into pieces (beta4).
- The more accurate bake: reverb measured with rays, vents, big garage and hangar doors, Ultra
  (betas 5-7).
- Round 14 speed-ups and fixes (beta8).
- First bounces off the walls round you; cars and props blocking sound; Glide's engines (beta10).
- Sounds add-ons play straight from a file, the camcorder's filter, loops taken over (beta12).
- Walls and floors that carry sound, steps upstairs (beta13).
- Reverb built anew, ways round buildings, voice chat and Media Player behind walls (beta14).
- Walls, buildings and hills that block, guns that get quieter with distance and point somewhere, more of
  the hall in far sounds, the room next to yours answering (beta15). The numbers are calculated and tested;
  whether that much is good to play with is for ears.

## Weak spots we know about

Details and where to look are in `docs/ROADMAP.md`.

- Sound through a vent into the next room came out about 15 dB too quiet; fixed in round 15 in the
  offline scene, not yet checked by ear.
- Some doors don't link to a doorway (mostly cabinets; about 8 real doors on Fazbear's Forgotten),
  so they don't block sound when shut.
- The bake's memory estimate is within 14 % on eight of nine maps (20 % low on gm_bigmaze); its time
  estimate can be three times too long on a PC's first bake (it learns from each one).
- Beta13 muffled steps and impacts on grass and other terrain (fixed in beta14), and
  bakes since beta5 could stand still while another program kept the PC's slow cores busy (fixed in beta14).
- Friends: one friend got "no module" when baking; the cause on their PC is unknown. Voice chat
  going quiet during deafness, bake sharing and players without PBS were never tried with a second
  real player.
- beta10's first bounces could click loudly (uncleared buffers); fixed in beta11, checked offline.
- Not tried in the game yet: new maps baking by themselves, and Glide's engines through PBS (beta10).
- How strong the thump through the ceiling and the first bounces should be is a guess until heard.
- The strength of the camcorder filters is made from their descriptions, not compared with the game's.
- Not built yet: a Max preset.
- Some addons are only partly covered or untested: GWarheads, ActMod (`docs/COMPAT_REPORT.md`).

## What would move it to 2.0

1. The owner listens to the newest beta with a short checklist (corners, next room, vents, endings, Bon and
   Nosey, explosions indoors) and says what is off.
2. One session with friends: a joiner without PBS, a joiner with only the module, bake sharing,
   deafness with voice chat.
3. The weakest friend PC runs `pbs_benchmark`, so the presets fit it.
4. Fix what those turn up, then the roadmap's open bugs.
