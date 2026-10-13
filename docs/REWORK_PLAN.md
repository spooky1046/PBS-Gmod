# Code rework plan (round 8, answer 21 A)

PBS 0.7.0-m6: about 9,600 lines of C++ and 6,300 lines of Lua, grown over 8 rounds. The aim is
the same sound with code that is easier to change safely, plus the fixes the review below turned
up. Nothing here changes what you hear unless it says so.

Tags: **measured** = checked by a test or in game (where); **hypothesis** = to check during the work.

## Safety net (before any change)

- 152 offline checks (`pbs_tests.exe`) and the in-game tests (strafe, echo, round8, drop6,
  impact, removal, compat, partials) are the reference. Each step below ends with all of them
  passing again, and with the same numbers where a test prints levels.
- One commit per step, so any step can be undone on its own.
- No changes while you are in the middle of testing drop 8: I work on a copy and install only
  when a step is green.

## 1. Fixes found while reviewing

1. **Room reverb has no direction.** Measured (offline far echo test): with a wall 50 m to your
   left, the reverb's echo off it is −0.4 dB left/right, i.e. no direction at all. The far echo
   and every sound's direct path are fine (12 dB and 11 to 17 dB). Hypothesis: something in how
   Steam Audio's first-order reverb output is set up or decoded. If it can't be fixed there,
   the near walls get the same per-direction treatment as the far echo.
2. **Voice stealing uses each sound's starting loudness**, so a long echo tail that has died
   down counts as loud as the shot was. Use what each voice actually puts out now (measured per
   block, already there for tests). Changes which sound gives way when 64 play at once.
3. **Test-only measuring in the audio loop** (per-voice energy, meters) costs a little on every
   block. Measure only while a test asks for it.

## 2. Engine (C++)

1. **One sound's processing (`RenderVoice`, ~440 lines)** split into named stages: read and
   pitch, tone and medium filters, sends (reverb, far echo), walls and bending, direct and
   binaural, around-corner path. Same order, same maths.
2. **`Play` from Lua takes 23 positional numbers**; one in the wrong place is a silent bug (it
   happened twice this round). Make it one table of named fields (`pos`, `level`, `attach`,
   `groundDip`, ...). Three Lua callers change with it.
3. **Settings** (engine, reverb, occlusion, pathing): each field is listed in three places (C++
   struct, Lua binding, Lua sender). One list per settings struct, used by both sides.
4. Duplicated constants (speed of sound was defined twice; shelf frequencies), dead code from
   earlier rounds, and comments that describe old behaviour.

## 3. Addon (Lua)

1. **`cl_engine.lua` (520 lines)** split: playback API, listener and state, and a new
   `cl_effects.lua` for blast, wind, bodies, ground and muzzle.
2. **One settings registry**: every option declared once with its label, description, cost
   and tab. The F10 window, "Reset to defaults" and the console help are built from it, so an
   option can't be missing from one of them (today the reset list is kept by hand).
3. **Settings migrations** are in two files sharing one version number; move them to one place.
4. Tests (14 files) move to a folder the release leaves out.

## 4. Performance check

`pbs_benchmark` before and after, on this PC: the rework must not cost more per block. The
new round 8 effects are tagged as low cost; the benchmark confirms it with numbers in the notes.

## Order and size

Fixes 1.1 to 1.3 first (they change behaviour, so you hear them in drop 9), then 2.x and 3.x
(no audible change), then the benchmark. Roughly a drop's worth of work; you get a test drop at
the end, or earlier if a fix needs your ears.
