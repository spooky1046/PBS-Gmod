# Test drop 7: addon compatibility

2026-10-12, PBS 0.6.1-m6. It's installed (development install). The per-addon table is in
[COMPAT_REPORT.md](COMPAT_REPORT.md). Installer for friends: `dist/PhysicallyBasedSound-0.6.1-m6.zip`.

## Fixed

- **The underwater sound stayed after surfacing** (your report). It was the game's own underwater
  ambience loop: the game starts and stops it from its own code, and the stop never reaches
  Lua, so PBS played it on. Loops the game starts that way now stay the game's sound. In game:
  after surfacing, no PBS sound was left playing.
- **Bombs that remove themselves cut their own explosion short.** PBS stopped every sound of an
  entity when the entity went; vanilla lets a one-shot play out. Now one-shots play out (measured
  from the game's output: the same level as vanilla after the removal, −19.6 vs −19.8 dB), and
  loops still stop.

## New

- **MW Base**: its own "reflection" echo layer is dropped for you (PBS makes the echo from the
  map), the "atmo" layer stays. Setting: `pbs_compat_mwbase` (0 keep both, 1 default, 2 drop both).
- **HBOMBS and Garry's Bombs**: the big blast that reaches you after the explosion now comes from
  the bomb's direction instead of from inside your head. In game: an HBOMBS bomb 2,000 units
  away to the front left; the blast arrived from exactly that direction.
- **GWater2**: with your head in its water, PBS sounds as under water (`pbs_compat_gwater2`).
- Bombs' and other spawned entities' sounds load when they spawn, so the first explosion isn't
  the game's own sound.

## For you to test

1. **Bombs**: an HBOMBS or Garry's Bombs bomb at a distance, turned sideways: the blast should
   come from its side. Also check that explosions no longer cut off.
2. **MW Base guns** outdoors: less doubled echo; compare `pbs_compat_mwbase 0` and `1`.
3. **GWater2**: swim in a pool of it; sound should go muffled when your head is in.
4. Anything from the "Partial" rows in the report that you use (Nuke Pack 4, GWarheads,
   GMissiles, ActMod emotes, DrGBase nextbots): tell me what sounds wrong.
