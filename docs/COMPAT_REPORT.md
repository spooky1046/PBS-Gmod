# Compatibility report (plan A18, M6)

2026-10-12, PBS 0.6.1-m6, on your PC with your addons. Built from the addons' own Lua, read
in game and read-only (`*_compat_test.lua`; `reports/raw/compat2` lists every line that plays,
stops or changes sound: about 3,100 lines in the 35 installed addons on the list), and from
in-game tests (`removal*`, `adapters*`, earlier `m3_*`).

**In game** means checked in a running game; **from the code** means read from the addon's
Lua, not yet heard in play.

| Addon | Status | How it plays sound, and what PBS does | Evidence |
|---|---|---|---|
| M9K (Small Arms, Assault Rifles, Heavy, Specialties) | **Supported** | `EmitSound` and `sound.Play` from the gun base: relayed, no double shots. Most of its gun files have a room tail recorded in; PBS's echo backs off on those. | In game: M3 per-weapon test, drop 6 file survey |
| ArcCW (base, MW2 pack) | **Supported** | `EmitSound` with `^` near/far files: PBS crossfades near and far by distance. | In game: M3 per-weapon test |
| MW Base (MWII Rigs and its guns) | **Supported, with an adapter** | Every shot also plays its own environment layers (`mw_reverb.lua`): an "atmo" layer and, outdoors, a "reflection" layer. For players running PBS the reflection layer is dropped (PBS makes the echo); the atmo layer stays, with PBS's echo backing off on it. `pbs_compat_mwbase` 0/1/2 keeps both, drops reflection (default), drops both. Its OGG foley plays vanilla the first time until it's loaded. 29 sound files two IW9 guns and ArcCW name aren't in their installs. | In game: 3 of 3 reflection layers dropped (`adapters1`, `adapters2`) |
| ARC9 | **Not installed** | No ARC9 weapons in your addons. | Survey |
| HBOMBS (Base, Expansion) | **Supported, with an adapter** | The big blast is sent to each player when its shockwave reaches them and played on the player, so it had no direction. PBS now plays it from where the bomb exploded. Its cluster and rocket explosions play at their position (`sound.Play`, level 160 to 180). Bombs that play their explosion and remove themselves were cut short by PBS before this drop; now they play out, as in vanilla. Their sounds load when the bomb spawns. | In game: an HBOMBS EMP bomb's blast came from the bomb's direction (exactly, `adapters1`); removal test |
| Garry's Bombs 5 (Base), Garry's Bombs 4 Extra | **Partial** | Same blast mechanism as HBOMBS (its own message names), so the same adapter applies. | From the code; not exploded in game yet |
| Nuke Pack 4 | **Partial (like vanilla)** | Its blast and rumble play with `surface.PlaySound` (no position: stays the game's own sound) and the close blast on the player. Heard as in vanilla, without direction or walls. | From the code |
| GWarheads | **Partial** | Explosions at their position (`sound.Play`, level 160) through PBS; rocket engines are loops on the rocket, stopped when it goes. | From the code |
| GMissiles | **Partial** | Explosions as a sound patch on an entity at the explosion (level 160), played in 3D. Hypothesis to test: if that entity is removed before the sound ends, PBS stops it. | From the code |
| GWater2 | **Supported, with an adapter** | Its water sounds are Lua sound patches on you (through PBS). Its water isn't map water, so PBS now asks GWater2 whether your head is in its fluid and then sounds as under water (`pbs_compat_gwater2`). | In game: a block of GWater2 water around the head switched PBS to under water, and back once it drained (`adapters2`) |
| Enhanced Proximity Voice Chat | **Supported (no overlap)** | Only scales voice chat volume; PBS doesn't handle voice chat. | From the code |
| ActMod (and its emote packs) | **Partial** | Emote music as sound patches on players (through PBS, in 3D); menu sounds stay the game's (`surface.PlaySound`); one music stream stays the game's (`sound.PlayFile`). | From the code |
| DrGBase (base and 7 nextbot packs) | **Partial** | NPC and chase sounds with `EmitSound` and patches: relayed; loops stop with their nextbot. | From the code |

## Changes made for compatibility (0.6.1-m6)

- **Self-removing entities**: a one-shot sound now plays out when its entity is removed, as in
  vanilla (bombs, rockets, breakables). Measured from the game's output: vanilla −19.8 dB 0.7 to
  1.5 s after removal, PBS −19.6 dB (before: cut to silence). Loops still stop with their entity;
  vanilla would leave them playing for good.
- **Engine-started loops on your client** (the game's own underwater ambience, and the like) stay
  the game's: their stop never reaches Lua, so PBS can't end them.
- **Scripted entities' sounds are loaded when the entity spawns** (a bomb's explosion is ready
  when it goes off).

## Still to check in game

GB5 and GB4 bombs, Nuke Pack 4, GWarheads, GMissiles, ActMod emotes and DrGBase nextbots
(planned as the next in-game scenarios), and everything with a second player (M6).
