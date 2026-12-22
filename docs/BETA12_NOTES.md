# 2.0.0-beta12: what's new and what to listen for (2026-12-22)

**Not tried in the game yet**, like beta10 and beta11. The module passed its offline tests (573
checks). The parts in Lua (marked *) only had a check for syntax and unknown names. If something
breaks, `pbs_enable 0` switches PBS off, and beta8 still works (install it again).

## New since beta11

**Add-ons**

| New | Where to hear it | Switch (F10) |
|---|---|---|
| **Sounds add-ons play straight from a file** * now come from their place in the world, with walls and rooms. | Combustible Lemon; ROUTINE's robot (its voice and steps); watching a Friday the 13th execution. Music stays as it was. | "Sounds add-ons play from a file" |
| **Viewfinder's camcorder** * changes what PBS plays too, and so do the game's own muffled and broken-speaker effects. | Film something noisy through the camcorder. | "Camera and speaker filters" |
| **Long loops go through PBS from their first play.** * Before, the first play stayed the game's for as long as it ran: no walls, no rooms. | An engine, alarm or machine you hear for the first time on a map. | Console: `pbs_take_loops` |

**Baking**

- **Big maps get small cubes in and round buildings at every quality level**, so doorways and rooms
  come out sharper (gm_boreas at Normal: cubes half the size, 31 instead of 25 seconds).
- **Bakes need less memory**, up to a fifth less (de_school2 at Ultra: 622 instead of 798 MB), and
  the memory shown before an Ultra bake is closer.
- Empty space round a map no longer counts as its outdoors.
- Maps you baked before ask for a new bake once.

**Fixed** *

- A loop the game played for PBS could go on for good, because its stop never reached it.

## What to tell me

- Does any loop (engine, alarm, machine) ever play **twice** at once, or jump when PBS takes it over?
  `pbs_take_loops 0` switches that part off.
- Is the camcorder's sound too muffled, or not enough? Its strength is a guess so far.
- Are the Lemon and ROUTINE's robot too loud or too quiet next to other sounds?

## If you come from beta8

`docs/BETA11_NOTES.md` lists the rest: the slap off nearby walls, cars and props blocking sound, Glide
engines in 3D, new maps baking by themselves, and better doors. Skip beta10: it could click loudly.
