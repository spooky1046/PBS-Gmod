# Documentation index

**Current** documents describe PBS as it is now (2.0.0-beta15). **Historical** documents are the
plans, question lists and results of earlier rounds, kept because they record what the owner
decided and why. They may describe code that has changed since; the code wins.

## Current

| File | What |
|---|---|
| `../AGENTS.md` | Start here: what PBS is, quick start, the owner's working rules, gotchas. |
| `../README.md` | Front page: features, install, use, build. |
| `ARCHITECTURE.md` | How the addon and the module fit together; file-by-file map; how to make common changes. |
| `DEVELOPMENT.md` | Build, offline tests and their modes, Lua check, in-game test harness, tools, releases, every console variable. |
| `REQUESTED_FEATURES.md` | Every feature and decision the owner asked for, with status and evidence. |
| `BETA15_NOTES.md` | What beta15 brings since beta14, and what to listen for. |
| `BETA14_NOTES.md` | What beta14 brought since beta13, and what to listen for. |
| `BETA13_NOTES.md` | What beta13 brought since beta12, and what to listen for. |
| `BETA12_NOTES.md` | What beta12 brought since beta11, what to listen for, and what has not been tried in the game. |
| `BETA11_NOTES.md` | What beta11 brought since beta8, what to listen for, and what has not been tried in the game. |
| `BETA10_NOTES.md` | The same for beta10, replaced the same day because it could click loudly. |
| `ROUND15_PLAN.md` | The plan for the big overhaul (sound physics, baking, add-ons), approved 2026-12-22, being built in its order. |
| `BETA14_PLAN.md` | How sound should behave from beta15 on: distance, the room round far sounds, walls, buildings in the way; built in beta15. |
| `ROADMAP.md` | Open bugs, what needs the owner, planned improvements, how a round of work goes. |
| `HISTORY.md` | How the project got here, version by version, and the lessons. |
| `STATUS.md` | How good PBS is right now: what the owner heard, what is measured, what nobody has heard yet. |
| `FEATURES.md` | The player-facing feature list written for 2.0.0-beta1 (still accurate for the basics; later betas added more, see `REQUESTED_FEATURES.md`). |

## Historical: plans and questions

| File | What |
|---|---|
| `QUESTION_PLAN.md` | The first question list (2026-10-11). |
| `IMPLEMENTATION_PLAN_v1.md` | The first plan, before the owner's corrections. |
| `../IMPLEMENTATION_PLAN.md` | Plan v2, approved 2026-10-11: architecture, decisions, milestones M0-M6, acceptance criteria, risks, doc links. |
| `QUESTIONS_ROUND8.md` | Round 8 questions about the owner's problem list, with their answers in the project chat. |
| `REWORK_PLAN.md` | Round 8 code rework plan. |
| `RESEARCH_AND_REWRITE.md` | Research on how sound travels and why PBS 2 became a rewrite. |
| `PBS2_PLAN.md` | The PBS 2 design: sound map bake, travel, room reverbs, deafness, settings, performance. |
| `ROUND11_PLAN.md` | Round 11: Bon and Nosey, corners, endings, directions, baking (betas 4 and 5). |
| `ROUND12_PLAN.md` | Round 12: big doors, accurate rooms, quality levels, estimates, smarter bake (beta5). |

## Historical: results and drop notes

| File | What |
|---|---|
| `M0_COVERAGE_REPORT.md` | M0: how GMod plays sounds and what a hook can see. |
| `M1_RESULTS.md` | M1: the module loads and unloads across map changes. |
| `M2_RESULTS.md`, `LISTENING_CHECK_M2.md` | M2: the audio pipeline, measured, and the owner's listening check. |
| `M3_RESULTS.md` | M3: the sound takeover, relay and NPC speech. |
| `M4_RESULTS.md` | M4: map geometry, materials, occlusion. |
| `M5_RESULTS.md` | M5: reverb, pathing, moving geometry, cache. |
| `DROP6_NOTES.md` | Test drop 6 (0.6.0). |
| `DROP7_NOTES.md`, `COMPAT_REPORT.md` | Test drop 7 (0.6.1) and the addon compatibility report. |
| `DROP8_NOTES.md` | Test drop 8 (0.7.0). |
| `DROP9_NOTES.md` | Test drop 9 = 2.0.0-beta1. |

## Other folders

| Path | What |
|---|---|
| `../reports/M0_m0_run*.md`, `.json` | Raw M0 audit runs. |
| `../reports/m2/*.wav` | Sounds rendered by the offline tests in M2 (direction, doppler, limiter), for listening. |
| `../reports/raw/` | Local test output and agent reports; git-ignored, not in the repository. |
| `../audit/` | The M0 audit addon (`pbs_audit`). |
| `../installer/README.txt` | The guide players get in the release zip. |
