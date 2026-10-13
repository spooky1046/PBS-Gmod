# Research: how sound really travels, and the PBS 2 rewrite

2026-10-13. Your round 8 follow-up: sound still dies around corners and in hallways, heavy maps
lag, ringing should deafen completely, and a request for real research before a rewrite.

Tags: **measured** = a test or in-game run on this PC (which one is named); **source** = a paper
or vendor document (linked at the end); **design** = my proposal, not yet built.

## 1. What real sound does around a corner

A sound reaching you has three parts, and they behave very differently behind a corner:

1. **The direct sound** (the first few milliseconds). Behind a corner it can only *bend*
   (diffract) round the edge. Right at the edge of the shadow it is already about 6 dB down, for
   every frequency (the standard result of the uniform theory of diffraction); deeper into the
   shadow it falls further, treble much faster than bass. *(source: UTD, Kouyoumjian and Pathak)*
2. **Early reflections** (the next ~80 ms): the same sound bouncing off walls, floor and ceiling
   on its way to you. Microsoft's wave-simulation work (Project Acoustics, used in Gears of War)
   found that this part **hardly shadows at all**: it arrives along many scattered and diffracted
   paths. Their summary: an occluded source has *low direct loudness but relatively high
   early-reflection loudness*. *(source: Raghuvanshi and Snyder 2014)*
3. **Late reverberation**: the room's ringing. Barely depends on where exactly the source is, as
   long as it is in a connected space.

So a gunshot one corner away in the same hallway is **still loud**. It mostly loses clarity: it
sounds duller and more "roomy", and it seems to come from the corner or doorway. Siege's audio
director describes it as sound behaving like water: it takes the path of least resistance through
openings *(source: Dion, Ubisoft)*.

**Hallways** carry sound much better than open space. The reflections off the walls keep feeding
the sound along the corridor. Measured corridors (20 m and 47 m) lose *less* than every model
predicted, by up to 6 dB, until the models included about 30 % mirror-like (specular) reflection
*(source: corridor measurements, see links)*.

## 2. Why PBS gets it wrong today (verified in the code)

- **The reflections are cut along with the direct sound.** Every sound's share of the reverb is
  multiplied by how much of it gets past the walls in a straight line (`engine.cpp`, the reverb
  send uses `through`). A sound round a corner therefore loses its echo as well as its direct
  sound: −20 dB or more when no bend path is found. In reality that part is what keeps it loud.
- **The reverb is "listener-centric".** PBS simulates one reverb as if every sound were at your
  head. It knows the room you are in, but nothing about where each sound is or how it reaches
  you. **Measured** (offline test, 2026-10-13): with a wall 50 m to your left, the reverb's echo
  off it comes out evenly in both ears (left −0.4 dB vs right).
- **Bending finds one or two corners at most.** Down a hallway with several turns, nothing is
  found, and the sound drops to the fallback floor (−23 to −40 dB).

## 3. How others solve it

| System | Idea | Fit for PBS |
|---|---|---|
| Project Acoustics / Triton (Microsoft) | Wave simulation baked per map; at runtime each sound gets direct loudness, early-reflection loudness, decay time and arrival direction | The right parameters, but baking a whole GMod map with a wave solver takes hours on a cluster: no |
| Wwise Rooms and Portals | Designers mark rooms and doorways; sound travels through chains of portals; diffraction from the angle round each edge | Needs hand-made markup per map: no for any map, but the rendering ideas carry over |
| Rainbow Six Siege | Map split into spaces linked by openings (and holes you blow in walls); sound takes the easiest path | Same idea as portals, built from destruction |
| Steam Audio pathing (PBS today, "baked") | Probes across the map, paths baked between them | Slow bakes (lag on big maps, see 5), still misses reflections |
| UNC (Schissler and Manocha) | **Rays from the listener**, bounced through the scene, tested against every sound; reflections computed for all sounds at once; ~5x faster than tracing from each sound | **Yes**: works on any map without markup or baking, and the cost doesn't grow with the number of sounds |

## 4. The PBS 2 design (design)

**A sound field around you, built from rays.** Several times a second, about 1,500 rays leave your
head and bounce through the map up to 10 times, reflecting the way each surface does (mirror-like
and scattered parts, absorption by material, air absorption with distance). Every place they pass
through, in a grid of ~1.5 m cells out to ~80 m, records three things:

- how much reflected sound would reach you from a sound there (per bass, mid and treble);
- from which direction it would arrive (the direction those rays first left your head: the
  doorway, the corridor's mouth);
- how long the way round is (its delay).

By reciprocity (sound travels the same paths both ways) that is exactly what a sound in that cell
sends you through reflections. Then for each sound, every update:

- **direct sound**: line of sight, through walls by material and thickness, and round edges with
  proper diffraction (per band, −6 dB at the shadow edge, more deeper in);
- **reflected sound**: read from its cell: as loud, as dull and from the direction the field
  says, a little later than the direct sound. This is the part that makes a sound round the corner
  stay loud and come from the doorway, and a hallway carry it;
- **reverb**: each sound feeds the room's reverb by its own reflected energy from the field, not
  by line of sight. The room's ring and length come from the same rays;
- **far echo** (as in drop 8) beyond the grid.

This replaces baked pathing: **no baking at all**. It works on any map the moment it loads,
follows doors and props as they move, and costs the same for 5 sounds or 64.

**Ear ringing**: complete silence first (everything, including the reverb), then sound returns
slowly, treble last. Real hearing after a blast is dull with ringing for hours. In a game that has
to be compressed into seconds, and I need your numbers (questions below).

**Performance rules**: nothing heavy on the game's thread (only "here is the listener, here are
the sounds", well under 0.5 ms a frame); all tracing on one background thread with a fixed budget
that adapts to the map; no extra processes; and PBS switched off means **nothing** runs.

**Lua side, rewritten too**: one settings registry (every option with label, description and cost
in one place, the F10 window built from it), sounds started with named settings instead of 23
numbers in a row, no per-frame garbage, fewer hooks, the debug overlay only when you open it.

**Kept, because they are measured and work**: audio output and the limiter, file decoding (WAV,
MP3, OGG), the HRTF (11 to 17 dB between the ears for sounds to the side), the relay between
server and clients, the compatibility adapters, ear ringing's triggers, near-miss bullets, the far
echo.

## 5. The lag (measured)

In-game performance test (`perf`, gm_construct, 60 physics props being shoved and 8 NPCs walking,
20 s per run, your 444 addons loaded). Frame time, average:

| PBS | Frame time | FPS | Runs |
|---|---|---|---|
| Not loaded at all | 7.2 to 7.4 ms | ~136 | 2 |
| Loaded, switched off (F10 box or `pbs_enable 0`) | 8.5 ms | ~118 | 1 |
| On, but F9 (A/B: you hear vanilla) | 8.5 ms | ~117 | 1 |
| On | 9.5 to 9.7 ms | ~104 | 3 |

- PBS on costs about **2.3 ms a frame** here. Its Lua hooks are 0.8 ms of that, and **0.6 ms is
  the debug overlay**, which is switched on in your settings (`pbs_debug 1`). Calls into the
  engine are only 0.06 ms; the rest is indirect (its threads and memory competing with the game).
- **Off is not free**: 1.2 ms a frame remains, because the hooks (and the overlay) keep running.
- F9 only mutes PBS: everything else keeps running, so it costs the same as on.
- One earlier run with PBS on (more props) averaged **50 ms a frame**, and I could not reproduce
  it. The likeliest cause is the around-corner **bake**, which runs in the background when you
  reach a new part of a map. It became default in round 8, and your saved settings bake with
  10 m spacing. On a big or heavy map it can run for a long time. To measure this properly I need
  your map.

PBS 2 targets: under 0.5 ms a frame on the game's thread with PBS on, **zero** when off, no bake.

## Sources

- Raghuvanshi and Snyder, *Parametric Wave Field Coding for Precomputed Sound Propagation*, 2014:
  https://www.microsoft.com/en-us/research/publication/parametric-wave-field-coding-precomputed-sound-propagation/
- Microsoft Project Triton / Project Acoustics: https://www.microsoft.com/en-us/research/project/project-triton/
- Schissler and Manocha, *Interactive Sound Propagation and Rendering for Large Multi-Source
  Scenes*: https://gamma.cs.unc.edu/MULTISOURCE/paper.pdf
- Audiokinetic, Rooms and Portals in Wwise Spatial Audio:
  https://www.audiokinetic.com/fr/blog/rooms-and-portals-with-wwise-spatial-audio
- Ubisoft, Rainbow Six Siege sound propagation (status report and L.P. Dion's article):
  https://www.ubisoft.com/en-us/game/rainbow-six/siege/news-updates/HyDyYTuRkWtyYQ3WDFeEL/rainbow-six-siege-status-report,
  https://80.lv/articles/learn-all-about-dynamic-audio-in-rainbow-six-siege
- Corridor attenuation (measurements and models): https://www.aivc.org/resource/sound-attenuation-long-enclosures,
  https://orbi.uliege.be/handle/2268/33793
- Diffraction (UTD, Fresnel transition at the shadow boundary): https://faculty.kfupm.edu.sa/ARE/djamel/Publications/noise_attenuation_hard_wedge.pdf
- Temporary hearing loss after loud noise and blasts: https://www.sfu.ca/sonic-studio-webdav/handbook/Threshold_Shift.html,
  https://assets.publishing.service.gov.uk/government/uploads/system/uploads/attachment_data/file/798434/IMEG_-_Report_2_2013_TOPIC_2_-_Hearing_Loss__002_.pdf
