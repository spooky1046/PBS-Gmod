# Listening check: M2

This is the first thing you can actually hear. In M2 **only the test emitter** goes through
Physically Based Sound; every other game sound is still normal GMod sound (taking those over
is M3).

Takes about 15 minutes. Use your headphones or IEMs.

## Setup (once)

1. In GMod: **Options → Audio**: Speaker configuration **Headphones**, Sound quality **High**,
   **Enable Stereo Enhancements** on. (Yours is set to 7.1 right now; for headphones this is
   better anyway, and it makes the vanilla side of the comparison fair.)
2. Open the console and run these two lines. The first binds F9 to switch between PBS and
   vanilla, the second shows the debug overlay:
   ```
   bind f9 "toggle pbs_ab"
   pbs_debug 1
   ```
   The overlay's first line says **A/B: PBS** or **A/B: VANILLA**.
3. Load **gm_flatgrass** (open space helps).

## Checks

For each one, flip F9 a few times to compare PBS with vanilla.

1. **Direction.** Spawn a test emitter: **Q menu → Entities → Physically Based Sound → PBS Test
   Emitter**. Walk around it, turn your head, stand on a crate above it. Can you tell left,
   right, front, **behind** and **above** more clearly with PBS?
2. **Distance.** In the console: `pbs_emitter weapons/ar2/fire1.wav 1 140` while looking at a
   spot. Walk away to about 10 m, 50 m and 150 m. The volume drop should feel like vanilla
   (they're matched within 1 dB), but far shots should sound **duller** with PBS.
3. **Doppler.** Pick up an emitter with the physgun and swing it quickly past your head, or
   noclip quickly past one. The pitch should rise as it comes and drop as it goes.
4. **Speed of sound.** `pbs_speed_of_sound 1`, then a gunshot emitter about 150 m away. The shot
   should arrive about half a second after you see the prop. `pbs_speed_of_sound 0` to turn off.
5. **Unplug test.** While an emitter plays, unplug your headphones (or switch the Windows
   output device) and plug them back in. Sound should come back within about 2 seconds.
6. **Anything odd**: clicks, crackles, pumping, one ear louder than the other, too loud or
   too quiet compared with vanilla.

## What to send back

One line per check: what sounded better, worse or wrong. Short is fine, for example
"1 good, behind is clear / 3 too strong / 5 didn't come back".
