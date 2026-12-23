# beta14 plan: how sound behaves (distance, rooms, walls, corners)

Part of the approved overhaul ([ROUND15_PLAN.md](ROUND15_PLAN.md), P4 and P5). The parts under
"Needs your yes" change how the game sounds, so they wait for an answer. Nothing there is built yet.

**[V]** = verified: read in the code and recalculated, measured, or tested. **[C]** = calculated from
PBS's own formulas by a reviewer, not measured. **[H]** = a guess to settle by ear.

The figures are in decibels (dB): 3 less is just noticeable, 10 less sounds about half as loud,
30 less is faint, 60 less is gone.

## 1. Built, not heard yet (plain mistakes, no taste in them)

| What you will hear | What was wrong | Checked |
|---|---|---|
| Hard halls and tiled rooms stop hissing | The air took too little treble out of the ringing. A 60 x 40 m concrete hangar's treble hung on for about 3 seconds; it should be about 1 | Air values recalculated from the ISO 9613-1 formula [V], the 3 s [C] |
| Big halls ring as loud as they should | The rooms' loudness left the air out | Loudness and ring time now agree within 0.2 dB in three rooms [V] |
| Hard rooms sound less metallic and pitched | The reverb was built from 8 echoes that were too short for a long tail. Now 16, longer in rooms that ring long | How uneven the tail's tones are, over seven rooms from a tiled bathroom to a hangar: 6.8 to 11.6 dB before, 6.3 to 7.1 now; a perfect one has 5.6 [V]. How much you hear of it [H] |
| Reverb from a room behind a shut door is dull and boomy, as it should be | It was sent with one loudness for bass, middle and treble | Measured in a test: 8 dB more bass and 7 dB less treble than a sound in your own room, 10.6 and 9.2 wanted [V] |
| A room answers right after its first echoes | In small rooms the reverb started some 30 ms late, with a hole before it (made worse by this beta's own longer echoes) | Its energy 10 to 20 ms after the sound: within 1.3 dB of an even fade in three small rooms, 1.2 to 1.5 dB under it in beta13 [V] |
| A shot in front of an open garage makes the garage ring | Only what bounced about outside first was sent in, not the sound going straight in | A test: 14 dB under the same shot inside, as calculated; 31 dB under it round the corner [V] |
| Carpet sends the bass of a sound back and swallows the rest | Its echo was turned down by one amount for every tone | 4 dB more bass in the first echo off a carpet [V] |
| Offices, schools and shops with a hung ceiling sound dead instead of like a bathroom | Ceiling tiles counted as bathroom tiles. A 10 x 8 m classroom rang 1.1 to 2.2 s, a real one about 0.5 [C] | How long such a room rings changes with the next bake of a map; its first echoes at once |
| The bass of your room's reverb sits all round you instead of pressing on the ears | The two ears got bass that had nothing in common. In a real room they share it, because bass is longer than a head is wide | 0.8 alike at 100 Hz, 0 before [V]; how much you hear of it [H] |

Old bakes keep working: they are corrected when they load.

Left out on purpose: the "slight movement in the tail" of the overhaul plan. A real room stands still.
With movement, a steady hum (a generator, a fridge) would waver in the reverb, and with 16 echoes the
tail no longer needs it.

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
- Loud things keep today's leak: a gun behind a wall stays as audible as it is now, never louder.
- It only works together with the bake and with "Hear things through walls": without them nothing
  could play the thump, and upstairs would go silent. There walls stay as they are today.
- A voice in voice chat behind a shut door in a thin wooden house gets 13 dB quieter, too.

All of it is [C].

### B. Buildings and hills between you and the sound

Today someone on a roof above you, or behind a house, sounds almost as if you could see them.

| Middle tones | Today | After | Reality |
|---|---|---|---|
| Footstep on a flat roof above you | -5 | -18 | -20 |
| Gunshot behind a house | -6 | -12 | -25 |
| Explosion 200 m away behind a hill | -1 | -9 | -20 |
| Footsteps behind a garden wall as high as your chest | -2 | -18 | -20 |

Trees, lamp posts and parked cars don't count as buildings: sound goes round both sides of them, so
walking through a wood must not make steps flutter. A door or window between inside and outside costs
what it costs today.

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

Footsteps, voices, engines and screams don't change: it starts at loudness 100 (louder than any of
those usually are [H]) and is all there from 130 (guns, explosions). It gets a slider, from "like the
normal game" to stronger, and the Distance slider still counts.

Together with B, in the middle tones: a gun 100 m away behind houses about -25, and an explosion 200 m
away behind a hill about -30 [C]. Faint, but there.

### D. The room round far sounds

In a real hall you mostly hear the hall when someone shoots at the other end. PBS plays the shot
itself at full strength with a little hall under it, so everything sounds close and dry.

The total loudness stays as it is. It is only shared out differently: near sounds stay direct, far
ones get more room. The room only gets what the direct sound gives away, so a gun behind a wall doesn't
get louder by it. Half as strong as in reality is my recommendation: with all of it, directions get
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

Not in here: bullet cracks that pass you from further away, and doors changing a room's own echo.
The second is small in bedrooms and halls but not in a bathroom: with the door shut it should ring
about 1.8 s instead of 1.0 [C]. It needs your own body and towels to soak up sound in the same step, or
bare tiled rooms ring for 3 s and more.

## 4. Questions

One word each is enough, or just "go" for everything I recommend.

1. **Walls block much more than now (A)?** Yes (recommended) or no.
2. **Sounds behind buildings and hills get clearly weaker (B)?** Yes (recommended) or no.
3. **Far guns get quieter than in the normal game (C)?** Yes (recommended) or no.
4. **The room round far sounds (D):** half (recommended), full, or off?

E comes along unless you say no.

## 5. For whoever builds it: the numbers

From two review rounds: the first worked the numbers out, the second tried to break them and changed
A to D. Everything here is calculated, nothing heard. L is a sound's level (75 a voice or a step, 100 a
truck, 140 a gun), three bands are bass / middle / treble, and w_out is how far a place is outdoors:
clamp( ( skyFraction - 0.1 ) / 0.3, 0, 1 ) of its region.

**A. Walls**

- old = today's loss: the square root of the material table's transmission, 6 dB more per doubling of
  thickness, no limit. new = the table as it stands, with each layer's thickness counted as
  clamp( t, 5 mm, M x reference ): M = 2 for glass and metal, 3 for wood, 4 for plaster, ceramic, carpet
  and plastic, no limit for the rest.
- Two rows of their own: brick { 2.0e-4, 6.3e-6, 1.6e-6 }, metal { 6.3e-4, 1.6e-4, 3.2e-5 }. Foliage,
  fence, flesh, water and sky stay out of it.
- s = clamp( ( L - 75 ) / 65, 0, 1 ). Loss = new + s x ( min( old, new ) - new ), per band, over the
  whole line. So a gun never gets through more than today. (Halving the new loss for guns, as first
  planned, made them up to 26 dB louder through thin metal, plaster and glass.)
- Only with a sound map loaded and wall sound on; the Light preset has to keep `pbs_wall_sound 1` then
  (about 0.1 ms, on a worker thread). Otherwise the loss is old.
- "Through walls" above 1 divides the loss; under 1 it adds -20 log10( setting ).
- Steps through a floor (`wall_sound.cpp`): mass = sum of thickness x density; bass
  clamp( 11 + 10.5 log2( mass / 460 ), 6, 30 ) dB, a hollow floor under 150 kg/m2 6 less before the
  clamp; middle and treble 12 and 26 more. Any ceiling ray counts whose far side is at the walker's
  feet, whatever room it ends in. When the spot under them can't be seen: the nearest point of your own
  ceiling, 9 dB for the wall's junction and 0.5 dB a metre from there, at most 20 together.
- Tests: plaster, wood, concrete, brick, generic at 1, 2, 4, 8 units, level 140 loses at least today's
  minus 3 dB, level 75 never less than level 140. A step upstairs moved from over the next room to over
  yours changes by at most 10 dB from one step to the next. Today's loss without a map.

**B. Outdoor corners**

- Indoor part of an edge: as today (2 / 4 / 11 dB per 90 degrees at most). Outdoor part:
  min( C1, 10 log10( 1 + 20 N ) ), N = 2 x extra metres x f / 343, C1 = 14 / 18 / 22 dB.
- p = 1 - 0.5 clamp( ( L - 75 ) / 65, 0, 1 ) scales the outdoor part only. A whole way takes at most
  C2 = 18 / 23 / 28 dB outdoors: keep indoor and outdoor sums apart through every leg and opening, and
  limit them where the way is put together.
- An opening counts as the lesser w_out of its two regions, so a door or window of a house costs what
  it costs today.
- Map props whose box is under 240 units wide and 120 high count as things (as players' props do); a
  brush's w_out is scaled by clamp( ( width across the line - 1 m ) / 3 m, 0, 1 ).
- The stand-in while the search is busy: ( 1 - w_out ) x today's + w_out x C2.
- The ground's dip counts for the share of the sound in plain view only.
- Together with it: the thump through a roof when you and the walker are in the same outdoor space.
- Tests: a row of posts moves the middle by at most 3 dB as you walk past; a house's doorway is the
  same with B on and off; a search budget of 0 is within 3 dB of an unlimited one.

**C. Distance**

- N( r ) = ( R / max( r, R ) )^q with R = referenceMetres x distanceScale (6 m) and
  q = 0.5 x setting x clamp( ( L - 100 ) / 30, 0, 1 ). Fall-off = min( today's, N ), inside `FallOff`; the
  fade stays.
- Tests: level 140 at 30 m gives -7.0 dB, and -4.0 and -2.2 with the Distance slider at 2 and 3. Level
  75 and 100 don't change anywhere.

**D. Room against direct sound**

- k = room level x the sound's reverb send. E, T = middle-band energy and ring time of the room the
  sound is in. G = today's direct gain, F = the distance fade, r = metres (at least 1).
- now = k2 E F2 / G2, want = k2 E e^( -0.04 r / T ) r^( 2q ), q = 0.5 for "half" (k2 is k squared, and so on).
  rho = max( now, min( want, 4 ) ), D = sqrt( G2 ( 1 + now ) / ( 1 + rho ) ).
- V = min( 1, energy of the arrivals now / G2 ). Dry arrivals x D / G, room sends
  x sqrt( 1 + V ( G2 - D2 ) / ( k2 E F2 ) ), eased over 0.3 s. A wall's own ringing stays as it is.
  Nothing for dry or directionless sounds, or without reverb. With C: D = min( D, F x N ).
- The first bounces go with the room: x W^-q, W = how much louder than physics PBS's direct sound is,
  counted from 1 m.
- Tests: a hall with a next room, level 140 at 20 m, on against off: in plain view within 0.5 dB,
  behind a pillar and through the wall within 1 dB.

**E. Guns**

- b = ( 1 - cos angle ) / 2. The bang x 10^( -10 b / 20 ), its treble 6 b dB less, and the room's send
  x 10^( 10 b / 20 ) on top of today's `pbs_reverb_loud`, so the room hears the same gun whichever way
  it points. The far echo gets the same factor.

**Doors and a room's own echo (later)**

- A' = A - doorway areas x ( 1 - open ) x ( 1 - 0.1 ) + the listener's body (0.3 / 0.5 / 0.5 m2), per band;
  T' = T x A / A', level 16 pi / A', eased over 0.3 s (`RoomReverb::Retune`). No new bake.
