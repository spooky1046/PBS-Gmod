# 2.0.0-beta13: what's new and what to listen for (2026-12-22)

**This replaces beta12**, which has the same new add-on and baking parts but still the old bug below.

**Not tried in the game yet.** The module passed its offline tests (585 checks). The parts in Lua
(marked *) only had a check for syntax and unknown names. If something breaks, `pbs_enable 0`
switches PBS off, and beta8 still works (install it again).

## New since beta12

- **Floors finally block what happens on them.** Steps, shots and other sounds of players and NPCs
  upstairs came down as if there were no floor, because the game puts those sounds at their feet.
  On three real maps that was so for 84 % of the places tried; now for 0.3 %. The same went for
  things leaning on a wall. This bug is in every earlier version.
- **Walls carry sound.** * Noise in the room next door comes from the wall between you, wide, instead
  of from one point behind it.
- **Steps and drops upstairs thump through the ceiling** *, mostly bass, from right under them.

Both new effects are one slider: F10, "Walls and floors carry sound" (0 is off; the Light preset
keeps it off). They need a sound map. Your bakes from beta12 stay good.

## What to tell me

- Stand under someone who walks and shoots upstairs. Is it muffled enough now, or too much?
- Is the thump too strong or too weak? Its strength is a guess so far.
- Does noise next door sound like it comes from the wall?

## From beta12

`docs/BETA12_NOTES.md` has the rest: Combustible Lemon, ROUTINE's robot, Viewfinder's camcorder,
long loops, sharper bakes on big maps. If a loop ever plays twice, type `pbs_take_loops 0`.
