# Test drop 8: your round 8 list, plus real-life sound

2026-10-13, PBS 0.7.0-m6. It's installed (development install). Installer for friends:
`dist/PhysicallyBasedSound-0.7.0-m6.zip`. Everything new has a setting (F10, new **Real life**
tab), and every setting now says what it costs.

## Your problems

| You said | What it was | What changed | Checked |
|---|---|---|---|
| Not everything muffled under water | PBS only knew the map's own water | The game's water check is used too (water entities), for you and for each sound; under water everything is dull and direction is weaker | In game earlier this round; please retest |
| Sound dies behind corners; some hallways bounce too much | Only straight-line blocking | Sound bends round corners and through doorways (no baking), and baked "around corners" is on by default | Offline doorway tests |
| Echo on big maps cuts out | Measured: on open maps PBS's reverb is only the ground's slap (gm_flatgrass: reverb time 0.1 s), and MW Base's own echo layer was being dropped for you | **Far echo**: loud sounds come back from distant buildings, cliffs and hills, seconds later, duller, from their side. Where the map is open sky to its edge, a faint roll from the land beyond | gm_construct: a 357 shot's echo now rolls on to about 2 s (before: gone at 1 s). gm_flatgrass: a faint roll from 1 s to 3.5 s (before: nothing after 0.1 s) |
| Ringing: everything silent, then back slowly | Was 40 dB down | The bang first at full strength, then very quiet (25 dB down) for 1 to 2 s, back over 5 to 10 s | Offline |
| Strafing: sound comes from the side you move to | **Not found in PBS's output.** Measured with white noise while strafing at 300 units/s: a sound ahead drifts to the correct side (42° right: 11 dB louder in the right ear), the same moving or standing. The first measurements used a bassy test sound that hides direction, which made them look wrong | Your own gun and bomb blasts now follow you exactly (they could trail a frame) | Please retest, see below |
| Explosions lose impact | Not enough bass, no pressure wave | +6 dB bass on explosions, a low **thump** with the bang, and a moment of **deafness** (no tone) after a close blast in the open | In game: a blast 500 units away triggers the deafness |
| Explosions indoors wonky | Too much echo on very loud sounds | Very loud sounds feed the reverb less (`Reverb of very loud sounds`, 0.6) | |
| Bullets whooshing past | Not built | Fast bullets **crack** where they pass you, pistol bullets **whizz**; not for the shooter; M9K's own whizz is replaced (option) | In game: 2 cracks, 2 whizzes |
| Enhanced Proximity Voice Chat | Not built | Voices are muffled by walls, water and vehicles the way PBS hears them | In game: a bot in the open 0.93, behind a wall 0.04 |

## New real-life effects (all on by default, all in the Real life tab)

- **Speed of sound** for gunfire and explosions further than 20 m (off / far loud sounds / everything).
- **Gun direction**: a gun is louder and brighter in front of the barrel than behind the shooter.
- **Ground effect**: over grass, dirt, sand and snow, far sounds lose some middle tones.
- **People block sound**: players and NPCs between you and a sound take a little treble.
- **Wind** when you move fast (falling, open vehicles, noclip).
- **Far echo** and **far echo from the horizon** (Features tab, Reverb).
- Explosion bass, thump and deafness; ear ringing when hurt (as before).
- New **Max** quality preset.

## For you to test

1. **Big maps outdoors**: fire a few guns (HL2, MW Base, M9K). Does the echo roll on now? Too
   loud or too quiet? (`Far echo` slider, 0 to 2.)
2. **Strafing**: walk left/right with a sound in front (a looping prop sound, a friend shooting).
   If it still comes from the side you move to, press F9 (vanilla) and tell me whether vanilla
   does it too, which map, and which weapon or addon is in your hands.
3. **Explosions**: near and far, in the open and in a building. More weight now? Is the
   deafness after a close one too much or too little?
4. **Bullets** passing you, and **voice chat** behind walls, with a friend.
5. Wind (noclip fast or jump off something high), people blocking, ground effect over grass:
   anything that sounds wrong, tell me which slider.
