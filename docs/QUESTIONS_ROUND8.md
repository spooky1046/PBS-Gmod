# Questions about your new list

Answer by number and letter, for example `1b 2a 3a ...`. Where I recommend an option it is
marked **(my pick)**; if you skip a question, I'll go with that. I'm already looking into the
bugs while you answer.

## Under water

1. Which sounds stayed clear under water?
   a. your own gun and footsteps
   b. sounds from above the water
   c. addon sounds (bombs, music, emotes)
   d. a bit of everything
2. A sound that is in the water with you (someone shooting under water next to you): how muffled?
   a. strongly, like everything else under water **(my pick: that's how ears hear under water)**
   b. only a little, like now

## Corners, walls and hallways

3. Sound around corners: right now a blocked sound gets muffled and quiet fast, and the real
   "around the corner" feature is off because it needs baking. I'd add a new, light bending
   model that works everywhere without baking: sound bends around wall edges, keeping more of
   its bass than its treble, and gets quieter with how far it has to bend.
   a. yes, always on **(my pick)**
   b. yes, and also turn the baked "around corners" on by default
   c. no
4. A sound behind a corner should also fill the room you're in with reverb (through the
   doorway), not just come through the wall.
   a. yes **(my pick)**
   b. no
5. The hallway that bounced too much: which map, and what was wrong?
   a. the tail went on too long
   b. a fast metallic ringing or flutter
   c. the echo was too loud
   d. other (tell me)

## Big maps

6. The echo that cuts out after a shot: which map, and when does it cut?
   a. about 1 second after the shot
   b. about 2 seconds after the shot
   c. almost straight away
   Indoors, outdoors, or both?

## Ear ringing

7. How quiet should everything get?
   a. almost silent **(my pick, as you described)**
   b. very quiet
   c. quiet
8. How long?
   a. silent for 1 to 2 s, then back over 5 to 10 s, longer for bigger blasts **(my pick)**
   b. longer: silent for 3 to 4 s, back over 15 to 20 s
9. Should you still hear the bang itself at full strength, and the silence start right after it?
   a. yes **(my pick: right now the ringing starts at the same moment and swallows the bang,
      which is probably part of "loud explosions lose their impact")**
   b. no

## Moving and direction

10. Which sounds moved to the side you were walking to?
    a. explosions from the bomb addons
    b. your own gun
    c. other people's or NPCs' guns
    d. all of them
11. Does it still happen with `pbs_doppler 0`?
    a. yes
    b. no
    c. didn't try

## Explosions

12. The explosions that lose their impact: near you or far away, and which addon?
13. How do they lose it?
    a. quieter than they should be
    b. thin, not enough bass
    c. squashed or cut when several go off together
14. Let very loud explosions hit harder than vanilla: more bass and punch, with the safety limiter
    still there?
    a. yes **(my pick)**
    b. no
15. "Wonky" explosions indoors means:
    a. too much echo
    b. crackly or distorted
    c. they sound like they're outside
    d. the echo changes while it rings out

## Bullets flying past

16. Who should get bullet sounds?
    a. anyone a bullet passes near, except the shooter **(my pick)**
    b. only when the bullet is aimed at you
17. Which sound?
    a. physics-based: a sharp crack for fast rifle bullets, which arrives before the gunshot
       when the shooter is far away, and a whizz for slower bullets **(my pick)**
    b. one whoosh for all
18. M9K already plays its own near-miss whizz.
    a. replace it with the new one, so all guns match **(my pick)**
    b. keep M9K's and skip M9K

## Proximity voice chat

19. As far as I know, Garry's Mod doesn't let addons touch the voice chat audio itself, and voice
    chat isn't 3D. Without hooking into the engine (which we ruled out), PBS can't put voices
    through its 3D sound and reverb. What I can do is make Enhanced Proximity Voice Chat use
    PBS's walls, distance, water and vehicles for how loud and muffled each voice is.
    a. do that **(my pick)**
    b. try an engine hook for real 3D voices (can break with game updates)
    c. skip it

## Real-life sound effects that aren't in yet (pick any)

20. a. Sound bending around corners (question 3)
    b. Speed of sound on by default for far, loud sounds: you see the flash, then hear the bang
       (it exists but is off)
    c. Guns are louder in front of the barrel than behind the shooter
    d. Wind rushing in your ears when you move fast (falling, fast vehicles)
    e. Sound skimming over grass or dirt loses its middle tones over distance
    f. Short deafness after a very loud sound even without being hurt
    g. People and NPCs between you and a sound block a little of it
    h. Echoes off far cliffs and buildings on big maps (a longer echo window; ties in with question 6)
    i. The thump of a big blast's shockwave you feel in your chest, arriving with the wave
    **(my pick: a, b, c, f, h, i)**

## The code rework

21. Order:
    a. fix your reported problems first, then rework and clean up everything **(my pick)**
    b. rework first
22. New effects on the slowest PC:
    a. must stay within what the "High" preset costs today **(my pick)**
    b. fine to add a new top preset for them
