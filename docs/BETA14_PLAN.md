# beta14 plan: how sound behaves (distance, rooms, walls, corners)

Part of the approved overhaul ([ROUND15_PLAN.md](ROUND15_PLAN.md), P4 and P5). The parts under
"Needs your yes" change how the game sounds, so they wait for an answer. Nothing there is built yet.

**[V]** = verified: read in the code and recalculated, measured, or tested. **[C]** = calculated from
PBS's own formulas by a reviewer, not measured. **[H]** = a guess to settle by ear.

The figures are in decibels (dB): 3 less is just noticeable, 10 less sounds about half as loud,
30 less is faint, 60 less is gone.

## 1. Being built now (plain mistakes, no taste in them)

| What you will hear | What was wrong | Checked |
|---|---|---|
| Hard halls and tiled rooms stop hissing | The air took too little treble out of the ringing. A 60 x 40 m concrete hangar's treble hung on for about 3 seconds; it should be about 1 | Air values recalculated from the ISO 9613-1 formula [V], the 3 s [C] |
| Big halls ring as loud as they should | The rooms' loudness left the air out | Loudness and ring time now agree within 0.2 dB in three rooms [V] |
| Hard rooms sound less metallic and pitched | The reverb is built from 8 echoes that are too short for a long tail | The length rule [V]; how much you hear of it [H] |
| Reverb from a room behind a shut door is dull and boomy, as it should be | It was sent with one loudness for bass, middle and treble | [C] |

Old bakes keep working: they are corrected when they load.

## 2. Needs your yes

### A. Walls and floors that really block

Today a concrete wall takes 18 / 27 / 30 dB (bass / middle / treble) [V]. A real one takes about 45 to
60. That is why you can follow every word through a shut wooden door.

| Someone talks in the next room (middle tones) | Today | After |
|---|---|---|
| Door open | +2 | +2, the doorway decides |
| Door shut, concrete wall | -18 | -28 |
| Door shut, thin wood wall | -8 | -24 |

- Footsteps upstairs stay audible, as a thump through the floor with some click in it. That has to
  come in the same version, or you would hear nobody upstairs any more.
- Loud things keep part of today's leak: a gun behind concrete stays clearly audible.

All of it is [C].

### B. Buildings and hills between you and the sound

Today someone on a roof above you, or behind a house, sounds almost as if you could see them.

| Middle tones | Today | After | Reality |
|---|---|---|---|
| Footstep on a flat roof above you | -5 | -18 | -20 |
| Gunshot behind a house | -6 | -12 | -25 |
| Explosion 200 m away behind a hill | -1 | -9 | -20 |

All of it is [C]. Corners **inside** buildings stay as they are: you asked for "almost as loud but
duller", and that still holds there.

### C. How far away a gun sounds

A pistol 100 m away is as loud as one next to you, apart from about 2 dB [V]. That is close to what the normal game does,
and it is why you can't hear how far off a fight is.

| Pistol in the open | 3 m | 10 m | 30 m | 100 m |
|---|---|---|---|---|
| Today | 0 | 0 | 0 | -2 |
| After | 0 | -2 | -7 | -12 |
| Reality | 0 | -11 | -20 | -32 |

Footsteps and voices don't change. It gets a slider, from "like the normal game" to stronger.

### D. The room round far sounds

In a real hall you mostly hear the hall when someone shoots at the other end. PBS plays the shot
itself at full strength with a little hall under it, so everything sounds close and dry.

The total loudness stays as it is. It is only shared out differently: near sounds stay direct, far
ones get more room. Half as strong as in reality is my recommendation: with all of it, directions get
hard to hear [H].

### E. Guns pointed away from you

A gun is louder in front of its barrel. Today both the bang and its echo get 5 dB weaker behind
it [C]. Then: the bang gets up to 10 dB weaker behind the shooter, and the echo stays the same
whichever way they aim, because the room hears the gun from every side.

## 3. Order

1. Section 1.
2. C and D together, because both make far sounds weaker indoors.
3. A, with the footsteps upstairs.
4. B, then E.

Each step gets offline tests, then a run in the game. Every one of A to D gets its own setting, so
you can compare it with how it was.

Not in beta14: bullet cracks that pass you from further away, and doors changing a room's own echo.
Both are right but small.

## 4. Questions

One word each is enough, or just "go" for everything I recommend.

1. **Walls block much more than now (A)?** Yes (recommended) or no.
2. **Sounds behind buildings and hills get clearly weaker (B)?** Yes (recommended) or no.
3. **Far guns get quieter than in the normal game (C)?** Yes (recommended) or no.
4. **The room round far sounds (D):** half (recommended), full, or off?

E comes along unless you say no.
