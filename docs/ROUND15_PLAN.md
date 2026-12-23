# Round 15 plan: the big overhaul (sound physics, baking, mod compatibility)

**Approved on 2026-12-22** ("yes start"), with the recommended answers to questions 2 and 3; game tests
allowed the same day (question 4). Questions 5 to 7 are still open. Built so far, up to beta14: section 1,
P1 to P3, P5, B1 to B5, C1 to C5, C7 but for GWarheads and ActMod. Not tried in the game yet: P1, P2, B1,
C1 and Media Player (C3); C2 and C4 only with stand-ins, not the add-ons themselves. Open: P4 (now part of `docs/BETA14_PLAN.md`, which waits for four answers) and C6.

**[V]** = verified: measured, or read in the code. **[H]** = a guess I still have to prove.

## 1. Done in this round (on GitHub, not in a release yet)

All of it passes the offline tests. **None of it had been tried in the game when this was written.**

| What you should notice | What was wrong | Checked |
|---|---|---|
| A voice in the next room carries through a vent | It came out about 15 dB too quiet | [V] offline scene |
| No loudness bump as you walk through a doorway | A way through a doorway counted its distance twice | [V] offline walk test |
| Narrow doorways carry sound at Fast | The bake's cubes closed them | [V] 8 of 8 positions |
| Thin walls block | A wall thinner than a quarter of a cube vanished when it fell between two cubes. `ph_no1office` baked as one outdoor "room"; it has 15 rooms now | [V] offline, your maps |
| Rooms no longer sound like outdoors by mistake | Air leaked out of the map. `gm_7eleven_night` baked twice the air it should; `clue` and `cinema_theatron` were mostly emptiness | [V] your maps |
| Halls you teleport into have a sound map | The bake threw away big closed-off places as unreachable. `cinema_unison` got 54 rooms; it gets 91 now | [V] your maps |
| `gm_construct_north` gets a sound map | PBS couldn't read compressed maps | [V] same result as a separately unpacked copy |
| LVS tanks, planes and cars go through walls and rooms | LVS's own sound hook kept its sounds from PBS after the first play | Read in the code [V], in the game [H] |
| LVS and WAC engines and LVS explosions aren't delayed or pitch-bent twice | Both they and PBS did it | Read in the code [V], in the game [H] |

## 2. Sound physics

Today PBS has direction, distance, walls by material and thickness, travel through doorways, one
reverb per room and an echo from far away. These are the biggest things still missing.

| # | What you will hear | How | Evidence |
|---|---|---|---|
| P1 | **The slap off nearby walls.** A shot in a corridor cracks off the walls; you can hear that a wall is close behind you. | Early reflections: up to 6 per sound, each from its real direction. Off, Near sounds, or All. | Missing on baked maps [V] |
| P2 | **Things that move block sound.** Hide behind a car, a crate wall or a contraption and it gets duller. | Props are an experiment today (off, up to 96). Add vehicles and contraptions, make it cheap, switch it on. | [V] `pbs_props 0` |
| P3 | **Walls and floors that carry sound.** Noise next door comes from the wall, not from one point behind it. Footsteps and drops upstairs come through as a low thump. | The part that goes through a wall is heard from the wall's surface; impacts put bass into the floor and walls. | It comes from one point today [V]; how much it adds [H] |
| P4 | **Distance you can hear.** Near: a hard crack. Far: a rolling boom that arrives late. A tank next to you sounds wide, not like a dot. | Blasts and guns change shape with distance; big sources get a size. | Only level, dullness and delay change today [V] |
| P5 | **Better reverb.** Smoother tails; a tiled bathroom, a carpeted room and a hangar easier to tell apart. | Twice the echo density, slight movement in the tail, more from each room's shape and materials. | 8 delay lines today [V]; whether you hear it [H] |

**Limits.** PBS stays under 1 ms a frame on the game thread. Each effect gets a switch in F10 and
its cost shown. Light keeps the new effects off.

## 3. Baking

I baked 97 of your workshop maps offline. Half of them take under 1 second at Fast and about 2
at Normal; the slowest took 67 seconds [V]. In the game a bake is slower, as it stays out of the
game's way.

| # | What changes for you | Why |
|---|---|---|
| B1 | **A new map works at once.** PBS makes a quick bake by itself while you load in, then improves it in the background. | 86 of 97 maps finish Fast in under 20 seconds [V] |
| B2 | **Big maps get small cubes where it matters**, near buildings, at every quality level. | At Normal, about 1 in 5 maps is too big for the cube size you pick (1 in 9 at Fast), so doorways and rooms get blurred. The worst uses 64-unit cubes instead of 32 [V] |
| B3 | **More real doors work**: rows of doors side by side, and doors inside what the bake takes for one room. The door count stops including drawers and boxes. | `cinema_theatron` links 6 of its 11 doors at Normal [V] |
| B4 | **Areas no one can reach are left out.** | `ph_ratrun_sewers` still bakes a hidden space round its tunnels as outdoors at Normal [V] |
| B5 | **Right estimates, no hitch.** Ultra's memory figure within 10 %, and the one 0.7 second freeze at the end of a bake found. | Ultra's figure is up to 18 % low; the other levels are fixed [V] |

## 4. Mod compatibility

I read how all 498 of your add-ons make sound; 155 of them do [V].

| # | What changes for you | Notes |
|---|---|---|
| C1 | **Glide engines in 3D**, with walls and rooms. | Glide plays engines outside the game's sound system. PBS would play Glide's own engine files itself [H: needs a trial] |
| C2 | **Sounds that add-ons play straight from a file** (ROUTINE, Withered Bon, Combustible Lemon and others). | 9 add-ons. Music stays as it is |
| C3 | **Cinema, Media Player and normal voice chat** get quieter behind walls. | Loudness only; PBS can't get inside those sounds |
| C4 | **Viewfinder's camcorder** effect works on PBS sounds. | PBS takes the sound before the camcorder sees it [V] |
| C5 | **The first play of a loop** goes through PBS too. | It plays as vanilla until it is loaded [V] |
| C6 | **A robot test of your add-ons.** It spawns each vehicle, NPC and weapon once and notes every sound that slips past PBS. | Finds what reading code can't. Needs the game, so only when you say so |
| C7 | GWarheads, GMissiles, ActMod and Nuke Pack 4 checked and finished. | Partly covered today |

## 5. Order

Each step is a zip you can listen to, and the next one starts from what you say about it.

1. **beta9**: section 1, after a test in the game.
2. **beta10**: early reflections (P1), moving things (P2), Glide (C1), quick bake (B1).
3. **beta11** (out early, 2026-12-22): the click fix for beta10 and the doors (B3).
4. **beta12**: the rest of baking (B2, B4, B5), direct file sounds (C2), camcorder and loops (C4, C5).
5. **beta13** (out early, 2026-12-22): walls and floors (P3) and the floor bug found on the way.
6. **beta14** (2026-12-23): reverb (P5), voice chat and the nukes (C3, C7), and what the first game tests
   and the reviews of beta13 found.
7. Next: `docs/BETA14_PLAN.md`, part 2 (distance and what blocks sound), and the robot test (C6).

Every change gets an offline test. Speed is measured in the game before and after each step.

## 6. Questions

One word each is enough, or just say "go" and I use the recommended answers. "Go" doesn't cover
4, 5 and 6: those need their own answer.

1. **Build this, in this order?** Yes (recommended), or tell me what comes first.
2. **Quick bake on a new map:** start by itself (recommended), or keep asking first as now?
3. **Early reflections from the start:** Near sounds (recommended), All, or Off?
4. **Game tests:** may I start Garry's Mod myself whenever it's closed and you're not playing
   (recommended), or ask you each time?
5. **GitHub:** the repository is public right now. Make it private (recommended), or leave it public?
6. **May I install `fengari`** on your PC? It is a small Lua interpreter, for testing the add-on
   half without the game. Yes (recommended) or no.
7. **Which add-ons do you and your friends play most?** Those get done first.
