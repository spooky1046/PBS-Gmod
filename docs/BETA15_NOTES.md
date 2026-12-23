# 2.0.0-beta15: what's new and what to listen for (2026-12-23)

This one changes how loud things are, so some of it will surprise you. Every change has its own switch
in F10, so you can turn off one you don't like and keep the rest.

Your bakes stay good.

## New

| What you will hear | Until now | Switch (F10) |
|---|---|---|
| **Walls and floors really block.** Someone talking next door is a mumble | Speech came through a wooden wall 16 dB louder than now. Guns and explosions come through as before | Walls block like real ones |
| **Steps upstairs thump by the floor's weight:** a wooden floor drums, a concrete one hardly | Every floor thumped the same | the same |
| **Buildings and hills block.** Steps behind a house are about 20 dB quieter, a gun there about 10 | A house in the way took 1 to 2 dB: you heard steps behind it as if it wasn't there | Buildings and hills block sound |
| **Guns get quieter with distance,** about half as fast as in reality | A gun 30 m off was hardly quieter than one beside you, like in the normal game; now 7 dB | Far guns and explosions get quieter |
| **Far sounds in a hall are more hall than sound,** half as much as in reality | A shout across a hall sounded as close as one beside you | Far sounds take on the room |
| **Guns point somewhere.** From behind the shooter a gun is 10 dB quieter and duller; its echo is as loud whichever way it points | 5 dB, and the echo got quieter with it | Gun direction |
| **The room next to yours answers.** Shoot in front of an open garage and you hear the garage ring from its door | You only heard that from inside the garage | Reverb and echo |

Also fixed: behind a hill or a very long wall, sounds in the same yard could cut out completely when PBS
found no way round. Now they stay, faintly.

Trees, lamp posts, railings and parked cars take next to nothing, as before. So do doorways and corners
indoors.

## What to tell me

- Stand behind a house while a friend walks and shoots on the other side. Too quiet, right, or still too
  loud?
- Are far guns too quiet to notice in a fight?
- Can you still follow a friend talking in the next room as much as you want to?
- Walk along a fence, a porch or a row of trees while something plays behind it. Does it ever jump?

## Tested

- **Without the game:** all 724 checks pass, most of the new ones on small test worlds. On four real maps,
  walking past what hides a sound changes it by more than 6 dB in 29 of 8,900 steps of 10 cm; with
  beta14's rules in 41.
- **In the game, on gm_construct:** behind a building steps get 16 to 20 dB quieter and guns 8 to 10; far
  guns 7 dB quieter at 30 m and 12 at 90 m; a gun pointing away 10 dB quieter with the same echo; no jump
  over 1.5 dB while walking. With 48 sounds at once PBS's background work takes 2.2 ms a pass
  (2.1 before), forty times a second and beside the game.
- **By reviewers:** three read all of it in two rounds. They found no crash; what they did find is fixed.
- **Frame rate:** in a busy scene on gm_construct (64 props knocking about, NPCs walking) PBS's own work
  takes 0.35 ms of each frame, about 2 % at 60 frames a second. With and without PBS the frame rate
  swung more by itself than any difference between them, as other programs were running.
- **Not checked yet:** how it sounds to a person. That one is yours.
