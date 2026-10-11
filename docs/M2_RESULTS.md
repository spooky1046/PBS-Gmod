# M2 results: standalone audio pipeline

2026-10-11. Engine 0.2.0-m2 (`module/src/engine/`), Lua glue and test emitter
(`addon/physically_based_sound/`). Raw data: `reports/raw/m2*`, offline renders: `reports/m2/`.

## Acceptance criteria (plan Part D, M2)

| Criterion | Result | Evidence |
|---|---|---|
| HRTF, direction, distance, air absorption, doppler and speed-of-sound delay on emitter sounds | **Pass** (offline numbers), in-game smoke test plays 3 emitters | `pbs_tests.exe`, `m2_smoke1` |
| Automated right-ear test and scale test | **Pass**: source on the right +17.1 dB in the right ear, left +15.7 dB in the left; 100 units = 2.54 m, doubling distance gives exactly the model's change | `pbs_tests.exe` |
| Limiter: +20 dB overload never exceeds the ceiling | **Pass**: sample peak 0.817 under the 0.891 (−1 dBFS) ceiling; true-peak estimate −0.94 dBFS | `pbs_tests.exe`, `reports/m2/limiter_overload.wav` |
| Ringing tone never exceeds its cap | **Not applicable yet**: ear ringing is built in M6 | — |
| Pause/resume, device changes without crash or stuck audio | **Pass for restarts and pause** (3 device restarts, voices continue; pause fades over one block). **Unplugging a real headset is still to be checked by you** (H-19) | `m2_smoke1` |
| Zero deadline misses in 10 min idle, < 0.1 % under load | **Pass**: 10 minutes with 3 emitters, 112,505 audio blocks, **0 late**, worst block 0.22 ms of the 5.3 ms budget; 64 voices offline: worst 0.1 ms | `m2_idle10min`, `pbs_tests.exe` |
| Latency measured and documented | **25.3 ms** from mix to device: Windows' shared-mode period on your output is 10 ms, 2 periods are buffered, plus one 5.3 ms engine block. Low-latency shared mode (IAudioClient3) was tried and not offered by this device | Stats, `pbs_tests.exe --loopback` |
| A/B loudness-matched within 1 dB | **Pass**: 12 distance/level points (1.3 m to 163 m, levels 75 to 140) re-measured with the fitted settings, all within 1 dB of vanilla (RMS 0.58 dB, worst 0.97 dB) | `m2ab_validate2` |

## How the loudness match was done

Nobody on the development side can listen, so the module records what GMod actually sends
to the output device (WASAPI loopback) and compares vanilla and PBS playing the same looping
sound straight ahead at the same distance and sound level. Each reading is the median of
eight 0.25 s windows, so a stray sound in one window doesn't skew it.

The distance model was then fitted to vanilla (`tools/fit-distance.mjs`, 18 points, RMS error
0.5 dB): full volume up to 5.8 m for a level-75 sound, the full-volume zone growing with the
sound level (compression 0.70), −8.4 dB per doubling beyond it (rolloff 1.40), and PBS
trimmed by −9.9 dB. Those are now the engine's built-in defaults; the matching settings show
"auto" unless someone overrides them.

Notes:
- The measurement captures the whole output mix. Capturing only GMod's own audio (process
  loopback) failed to start through miniaudio here, so measurements need a quiet PC.
- Vanilla was measured with your current speaker setting (7.1). The plan's baseline is
  Headphones + High quality + Stereo Enhancements; switching would change vanilla's level
  and the trim would need re-measuring.
- Settings saved by early development builds held stale numbers. A one-time migration puts
  them back on "auto".

### Update after your listening check

- **Range.** Measured vanilla beyond Source's nominal range (to 2.65x it): vanilla keeps fading
  instead of cutting off. Refitted the whole model to 29 pooled vanilla readings
  (`tools/fit-vanilla.mjs`): full volume to 6.0 m for level 75, compression 0.62, rolloff 1.35,
  fade from 0.35x to 1.85x the nominal range, trim −9.74 dB. RMS error 0.66 dB, worst 1.8 dB.
  In-game re-check (`m2ab_validate3`): 10 of 11 points within 1.3 dB, RMS 0.75 dB; the first
  point was spoiled by a stray sound (both sides about 10 dB high).
- **Breakup when switching.** Master volume, per-voice volume, fades and distance changes now
  ramp across each 5.3 ms block instead of jumping. New offline test: muting causes no step
  larger than the signal's own.

## Stability

10-minute run in GMod (`m2_idle10min`): 112,505 blocks processed, none late, worst block
0.22 ms, game frame time p50 5.75 ms / p99 6.0 ms; device restarts and pause/resume after it
all fine. With the calibrated levels the limiter now barely works (−0.5 dB at most in steady
play, −3.7 dB when paused voices all resumed at once); before calibration it was squashing
11 dB.

"Late" means the engine took longer than the block lasts. Glitches inside Windows' own audio
engine are not visible to the module; your listening check covers those.

## Hypotheses

| ID | Status |
|---|---|
| H-14 (GMod handles `^ < > @ ) #` like the SDK) | `^` near/far crossfade implemented and tested offline; the other characters are parsed. Comparing against vanilla per character is still open |
| H-15 (0.0254 m per unit) | Scale test passes; acoustic plausibility to be judged in your listening check |
| H-19 (WASAPI stream coexists with GMod's audio, survives device changes) | Coexists (both heard in the loopback); restarts work; real unplug still to check |
| H-24 (performance targets) | Audio block 0.03–0.26 ms of a 5.3 ms budget with 3 emitters; 64 voices offline 0.1 ms |
