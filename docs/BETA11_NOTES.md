# 2.0.0-beta11: what's new and what to listen for (2026-12-22)

**This replaces beta10. Please don't play beta10:** the first time a sound bounced off a wall from
a new direction, it could make a loud click (a buffer that wasn't emptied first). Found in an
offline test, fixed here, and tested.

**Not tried in the game yet**, like beta10. Everything in the module passed its offline tests; the
parts in Lua (marked *) only had a syntax check. If something breaks, `pbs_enable 0` switches PBS
off, and beta8 still works (install it again).

## New since beta10

- **Doors of halls with two ways in.** Shutting the doors of a hall that also has another entrance
  now muffles what is behind them. Before, PBS took the hall and the lobby for one room.
- **Rows of doors** in one wide opening each shut their part of it (a cinema with seven doors side
  by side: all 11 doors of the map work now, it was 6).
- **An honest door count** in F10 *: doors that were missed, doors inside one room, and no longer
  every drawer and crate. Only missed doors are red in the room view.
- Maps you baked before ask for a new bake once, because their doors come out better.

## New since beta8 (also in beta10)

| New | Where to hear it | Switch (F10) |
|---|---|---|
| **The slap off nearby walls.** Each sound bounces off the walls round you, from their side. | Fire a gun in a corridor, then beside a single wall, then in a field. | "Slap off nearby walls": Off, Near sounds, All |
| **Cars, props and contraptions block sound.** * | Let someone shoot or talk behind a car, a crate wall, a container. | "Cars, props and contraptions block sound": Off, Normal, Strong |
| **Glide engines in 3D.** * They come from the car's engine, are muffled by walls and ring in garages. | Drive into a tunnel; let a car idle round a corner. | "Glide vehicle engines in 3D" |
| **New maps bake by themselves.** * A quick bake starts a few seconds after you spawn, then your chosen quality replaces it. | Load a map you haven't baked. Your old bakes are made again too: the bake got better. | "Bake new maps by themselves" |

Also:

- LVS explosions no longer arrive twice as late, and LVS and WAC engines no longer bend twice as far.
- A key for switching between PBS and the game's own sound (F10).
- Bakes: thin walls hold, no air outside the map, halls only a teleport reaches are kept, and the
  memory shown before a bake is right for Fast, Normal and Accurate.

What to tell me: is the slap too strong or too weak? Is hiding behind a car clear enough? Are Glide
engines too loud or too quiet next to other sounds?
