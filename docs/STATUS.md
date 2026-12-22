# How good is PBS right now (2.0.0-beta13, December 2026)

An honest picture of where PBS stands, for the owner and for whoever works on it next. Every claim
says how it is known: **heard** (the owner's own words after listening), **measured** (a test or
in-game run, with the numbers), or **not yet checked**.

## In short

The core works and is fast. Direction, distance, doppler, walls, doors, room reverb and the sound
map bake are solid and well tested. What is missing is **listening**. Big changes since beta4
fixed the owner's last complaints (corners, abrupt endings, wrong directions, Bon and Nosey) and
they pass every test, but the owner has not listened to them yet. Multiplayer with friends works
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
| Offline tests | 222 + 405 checks pass, Lua check clean (after beta13) | `pbs_tests`, `pbs_soundmap_tests`, `tools/luacheck` (2026-12-23) |
| Frame cost | PBS adds 1.4 ms a frame in a busy scene on gm_construct (2.3 ms in round 8; 0.7 cost 35.5 ms on Fazbear's Forgotten against 11.6-13.1 ms for beta1). With `pbs_enable 0` nothing of PBS runs. | `perf` in-game test, beta8 |
| Starting a sound in another room | 73 microseconds on gm_construct, 36 on gm_boreas (was 2.2 ms and 143 ms) | Round 14 speed-up measurements (commit "2.0.0-beta8") |
| Bake | gm_construct Accurate 31 s and 970 MB; Ultra 153 s and 2.8 GB; loading a saved bake 0.7 s without a stutter | `soundmap` in-game test, beta8 |
| Bon, Nosey and nextbots | 0 sounds left playing after the pills and 3 nextbots | `pills` in-game test, beta8 |
| Loops, elevators, doors after reloading a map | Pass, same as round 11 | `loops` and `soundmap` in-game tests |
| Doors | A shut door costs about 30 dB; wide doors linked went from 92 to 201 of 298 on 9 maps (round 12) | In-game and offline |
| Walls | PBS's own wall traces agree with the game's on 99.6-100 % of rays | M4 |
| Matches vanilla where it should | Loudness calibrated against vanilla (A/B), same-name sounds and loop flags behave as in the game | M2, round 11 vanilla checks |

## Built, tested, but not heard by the owner yet

These came in betas 4 to 8 and pass their tests. Whether they sound right is **not yet checked**.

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

## Weak spots we know about

Details and where to look are in `docs/ROADMAP.md`.

- Sound through a vent into the next room came out about 15 dB too quiet; fixed in round 15 in the
  offline scene, not yet checked by ear.
- Some doors don't link to a doorway (mostly cabinets; about 8 real doors on Fazbear's Forgotten),
  so they don't block sound when shut.
- Bake memory estimates were rebuilt for beta9 and again for beta12, whose bakes need 5 to 22 % less
  (offline, nine maps: Ultra within 14 %, but 20 % low on gm_bigmaze); not checked in the game yet.
- One 669 ms hitch near the end of a bake on gm_mallparking_plus (round 12): most likely the map being
  loaded on the game thread, which beta6 moved to a worker (ROADMAP 1.2). Not re-tested on that map.
- Friends: one friend got "no module" when baking; the cause on their PC is unknown. Voice chat
  going quiet during deafness, bake sharing and players without PBS were never tried with a second
  real player.
- beta10's first bounces could click loudly (uncleared buffers); fixed in beta11, checked offline.
- Built for beta10 but only tested offline: the first bounce off the walls round you; cars, props
  and contraptions blocking sound.
- Built with nothing but the Lua check so far: new maps baking by themselves and Glide's engines
  through PBS (beta10); sounds played straight from a file, the gamemode's say in a sound and loops
  taken over from the game (beta12). `lastword` and `files` are the in-game tests waiting for them.
- Until beta13 most steps and shots upstairs ignored the floor between; fixed, checked offline on three
  real maps, not heard yet. How strong the thump through the ceiling should be is a guess.
- The strength of the camcorder filters is made from their descriptions, not compared with the game's.
- Not built yet: a Max preset.
- Some addons are only partly covered: Nuke Pack 4 (stays vanilla), GWarheads, GMissiles and
  ActMod (not tested).

## What would move it to 2.0

1. The owner listens to the newest beta with a short checklist (corners, next room, vents, endings, Bon and
   Nosey, explosions indoors) and says what is off.
2. One session with friends: a joiner without PBS, a joiner with only the module, bake sharing,
   deafness with voice chat.
3. The weakest friend PC runs `pbs_benchmark`, so the presets fit it.
4. Fix what those turn up, then the roadmap's open bugs.
