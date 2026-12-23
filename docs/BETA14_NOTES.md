# 2.0.0-beta14: what's new and what to listen for (2026-12-23)

**Replace beta13 and everything older with this one.** They all have the bake that can stand still
(below), and beta13 has two mistakes of my own: steps, drops and impacts on grass and other terrain
were muffled, and a sound inside a wall could come out on the wrong side of it.

Your bakes from beta12 and beta13 stay good and are corrected when they load; older ones are made again
by themselves. Maps that only got their quick bake get the better one by themselves on your next visit.
On maps with hung ceilings (offices, schools, shops) bake again once: F10, Map and bake.

## Fixed

- **Sounds on grass** are clear again.
- **A bake could stand still for good** when another program kept the PC's slow cores busy. It now
  takes faster ones when it gets nowhere.
- **A noise on your roof came in nearly as loud as one in your room**, because its way in ran
  straight through the roof. Ways now go round what stands in between, outdoors too.
- **Loops** (engines, lifts, machines) no longer vanish when many sounds play, no longer fall silent
  after you compare with the normal game, and keep their last volume and pitch. One that fades out
  no longer starts once more on top.
- **The first shot after you walk quietly into a room** rings fully. Its ring still came from the door
  behind you, and much too weak.
- **The slider "Through walls"** (F10, Quick) works again. It did nothing in beta13, so it goes back to
  1 once, in case you moved it then.
- **NPCs** no longer talk over themselves.

## New

- **Reverb, reworked:**
  - Hard rooms (tiles, bare concrete) should sound less like metal.
  - Big halls hiss less: their treble dies as fast as the air makes it die.
  - A shot in front of an open garage makes the garage ring (you hear that from inside it).
  - Rooms with a hung ceiling sound dead instead of like a bathroom.
  - Streets and yards boom less right after the bang and fade out more slowly.
  - Noise next door that comes through the wall fills your whole room now, so away from that wall it is
    louder than in beta13.
  - What comes from behind a shut door also rings dull in your room.
  - The bass of a room sits all round you instead of pressing on your ears.
- **Proximity voice chat and Media Player's screens** get quieter behind walls, and Media Player also
  while you are deaf from a blast (F10, Compatibility). In normal voice chat, where everyone hears
  everyone, walls do nothing unless you set "Walls make voice chat quieter" to "Every voice". The host
  can also switch 3D voices on with `sv_alltalk 2`.
- **Nukes from Nuke Pack 4 and GMissiles** come from where they went off.

## What to tell me

- Clap (or shoot once) in a tiled bathroom, a living room and a hangar. Can you tell them apart with
  your eyes shut? Does any of them still sound like a tin can?
- With proximity voice, or set to "Every voice": is a friend behind a wall too quiet to follow, or still
  too clear?
- Does anything play twice, or go on when it should stop?

## Tested

Offline: 654 checks, all pass. In the game: loops, comparing with the normal game, fading, voice chat behind walls, nukes and missiles, and a map's bake loading, all fine. How the reverb sounds has not been judged by anyone yet.

## If you come from an older one

`docs/BETA13_NOTES.md` (walls and floors that carry sound), `docs/BETA12_NOTES.md` and
`docs/BETA11_NOTES.md` on GitHub have what is new since beta8. Everyone who plays together should run
the same version.

## Not in here yet

Walls that really block, buildings and hills in the way, how far off a gun sounds, and the garage
answering you when you shoot outside it. They come in the next version (`docs/BETA14_PLAN.md`, part 2).
