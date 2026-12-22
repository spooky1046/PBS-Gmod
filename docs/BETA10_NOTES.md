# 2.0.0-beta10: what's new and what to listen for (2026-12-22)

**Replaced by beta11 the same day: beta10 can click loudly when a sound first bounces off a wall
(see `BETA11_NOTES.md`). Don't play it.**

**Not tried in the game yet.** Everything in the module passed its offline tests; the parts in Lua
(marked *) only had a syntax check. If something breaks, `pbs_enable 0` switches PBS off, and beta8
still works (install it again).

| New | Where to hear it | Switch (F10) |
|---|---|---|
| **The slap off nearby walls.** Each sound bounces off the walls round you, from their side. | Fire a gun in a corridor, then beside a single wall, then in a field. | "Slap off nearby walls": Off, Near sounds, All |
| **Cars, props and contraptions block sound.** * | Let someone shoot or talk behind a car, a crate wall, a container. | "Cars, props and contraptions block sound": Off, Normal, Strong |
| **Glide engines in 3D.** * They come from the car's engine, are muffled by walls and ring in garages. | Drive into a tunnel; let a car idle round a corner. | "Glide vehicle engines in 3D" |
| **New maps bake by themselves.** * A quick bake starts a few seconds after you spawn, then your chosen quality replaces it. | Load a map you haven't baked. Your old bakes are made again too: the bake got better. | "Bake new maps by themselves" |

Also in it, since beta8:

- LVS explosions no longer arrive twice as late, and LVS and WAC engines no longer bend twice as far.
- A key for switching between PBS and the game's own sound (F10).
- Bakes: thin walls hold, no air outside the map, halls only a teleport reaches are kept, and the
  memory shown before a bake is right for Fast, Normal and Accurate.

What to tell me: is the slap too strong or too weak? Is hiding behind a car clear enough? Are Glide
engines too loud or too quiet next to other sounds?
