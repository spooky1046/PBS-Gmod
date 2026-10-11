# M3 results: taking over the game's sounds

2026-10-11. Module 0.3.0-m3, addon 0.3.0-m3. The in-game test (`pbs/tests/*_m3_test.lua`)
runs on gm_construct as a 2-slot listen server with one bot. Raw data in `reports/raw/`:

| Run | Addons | What changed before it |
|---|---|---|
| `m3_noworkshop1` | none (`-noworkshop`) | first relay build |
| `m3_noworkshop2` | none | bots out of the relay audience, NPC speech taken over |
| `m3_workshop1` | your 444 | — |
| `m3_workshop2` | your 444 | voice stealing |
| `m3_workshop3` | your 444 | OGG decoding, first-play decoding, weapon preload |
| `m3_lipsync_*` | none / your 444 | lip-sync check only, repeated |

## Acceptance criteria (plan Part D, M3)

| Criterion | Result | Evidence |
|---|---|---|
| Relay with batching, IDs, unknown-ID fallback and no `net.WriteTable` | **Pass**. Bit-packed events (a start is about 20 bytes), sound names sent once per player as numbered registrations. An event that arrives before its registration waits up to 0.5 s; this never happened in any run (0 unknown IDs) | all runs |
| Network stress within budget, no overflow kicks | **Pass**. 12 rebels against 12 Combine plus an explosion every 0.3 s for 20 s, with your addons: busiest tick 424 bytes (budget 1,000), 0 events held back by the budget, 42 KB sent in the whole test, no kicks | `m3_workshop3` |
| Zero double playback for predicted shots on every installed weapon base | **Pass** for HL2, ArcCW, MW Base and M9K (2 weapons each from your addons). The server sent the shooter 0 copies of their own weapon sounds; the client's duplicate filter was never needed while shooting. ARC9 and TFA: no weapons installed | `m3_workshop3` per-weapon trace |
| No orphaned loops after 100 start/stop cycles with 20% simulated loss | **Pass**. 73 events dropped on purpose; the watchdog stopped the 12 loops whose stop was lost; 0 voices left playing afterwards | `m3_workshop3` loops phase |
| Watchdog expiry works | **Pass** (same phase; also 14 and 20 in earlier runs) | |
| Vanilla fallback: missing DLL, not-ready sound, unknown ID, joining clients | **Partly**. Not-ready sound: plays vanilla once, PBS after (now rare, see below). A/B switch to vanilla: the server stops relaying at once and everything is vanilla. Unknown ID: never occurred. **Missing DLL and joining clients need a second real player** (bots can't run Lua): see "For you to test" | `m3_workshop3` A/B phase |
| NPC speech decision documented (H-13) | **Decided: PBS takes over NPC speech**, with exceptions, see below | lip-sync runs |
| Capture expanded only to routes that passed | **Pass**. Taken: every 3D sound with a file name, from Lua, the engine (server) and client prediction. Left vanilla: sentences, player voice chat, level-0 sounds (music, announcers), UI sounds | `sh_rules.lua` |

Every run: 0 late audio blocks, 0 dropped engine commands, worst audio block 1.2 ms of the
5.3 ms budget (in the battle, 44 to 62 voices), no Lua errors from PBS. The 5 Lua errors in
each log come from other addons at startup (GB5, HBOMBS, two player models, M9K
Specialties).

## What the full-addon runs found and fixed

1. **Running out of voices.** In the battle with your addons, PBS hit its 64-voice limit and
   refused 578 sounds, which then played vanilla. Now, as in Source, the quietest sound
   (counting distance and volume; loops count double) fades out in 15 ms to make room for a
   louder one, and a sound quieter than everything playing is dropped. Same battle: 249 sounds
   gave way and 56 were dropped as too quiet. 56 relayed sounds still played vanilla once
   because they weren't decoded yet (OGG or larger files heard for the first time).
2. **OGG files never played through PBS.** MW Base uses OGG for its foley; the decoder didn't
   include OGG. Added stb_vorbis 1.22, as shipped with miniaudio 0.11.25 (pinned by hash in
   `tools/fetch-deps.ps1`).
3. **The first shot of every gun was vanilla**, because sounds were only decoded after their
   first use. Now WAVs up to 256 KB are decoded on the spot (at most 1 MB per frame), and the
   weapon you hold has all its sounds preloaded. Result: every gun's first shot is PBS; the
   only vanilla sounds left in the gun test were one casing and a few MW Base gear rattles
   (random OGG sounds that a weapon's table doesn't name).
4. **Bots received vanilla copies** of every relayed sound. Bots hear nothing; they are now
   left out.

Decoded sound memory after the whole test with your addons: 58 MB. The game itself used about
14 GB with your 444 addons in every run, with or without these changes.

## NPC speech (H-13)

**Decision: PBS takes over NPC speech** (`pbs_take_speech 1`, the default). The game's own
copy keeps playing at −60 dB (0.1 % volume), because Source moves the mouth from the playing
wave data, not from its loudness.

Measured: a citizen says the same line six times, alternating PBS speech and fully vanilla
speech, while the client samples the mouth flexes (jaw, lips, mouth corners and so on) every
frame (about 170 times a second).

| Run | Mouth flexes moving, PBS speech | Same, vanilla speech |
|---|---|---|
| no addons (`m3_lipsync_noworkshop`) | 10, 9, 11 (range up to 0.76) | 10, 10, 9 (up to 0.70) |
| your 444 addons (`m3_lipsync_workshop`) | 10, 9, 11 (up to 0.65) | 10, 10, 8 (up to 0.74) |

The mouth moves the same either way. Earlier full-test runs showed only 3 flexes moving for
both, because the line played right after the big battle (the NPC was likely still alarmed);
the lip-sync check now runs on its own.

Exceptions, which stay vanilla:
- **Sentences** (Combine radio chatter, HL2 sentence groups): the hook receives no usable file
  name for them (`invalid.wav`). Resolving them to their word files is possible later.
- **If anyone in earshot doesn't run PBS**, that line stays fully vanilla for everyone, since
  the quiet copy can't be made loud for one player only.
- **Captions** are expected to keep working because the vanilla line still plays. This is a
  hypothesis: captions can't be switched on from a script, so it wasn't checked.

Known gap: if an NPC dies mid-sentence, the game cuts its vanilla line but PBS lets its copy
finish (a stop that never reaches Lua). Lines are short; fix in M6 with the other adapters.

## For you to test (test drop 3)

- **Play normally** with your addons: guns from each base, NPC fights, explosions, vehicles.
  Toggle PBS against vanilla with `pbs_ab 1` / `pbs_ab 0`. Anything that sounds doubled,
  missing, stuck or late is what M3 needs to hear about.
- **With a friend** (this needs a real second player): one of you with the mod and one
  without. The one without should hear everything normally; the one with it should hear PBS.
  Then have the friend join after you've started the map.
- **Captions on**, talk to a citizen: the caption should still appear.

## Hypotheses closed

- **H-09** (PAS plus sound-level range approximates who hears an engine sound): no relayed
  sound was doubled for the host. Whether every sound reaches a second player, and only once,
  needs a real second player.
- **H-10** (channel replacement): same entity and channel replaces, except `CHAN_STATIC`;
  `CHAN_AUTO` sounds overlap. No stuck or doubled voices in any run.
- **H-11** (stops that never reach Lua): confirmed in M0 (no stop ever reached the hook).
  Handled by the stop wrappers, `EntityRemoved`, the watchdog for loops, and expiry for
  one-shots.
- **H-12** (relay traffic doesn't stall clients): holds; the heaviest tick used 42 % of the
  budget.
- **H-13**: see above.
