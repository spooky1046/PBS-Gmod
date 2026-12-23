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
| Garry's Bombs 5 (Base), Garry's Bombs 4 Extra | **Supported, with an adapter** | Same blast mechanism as HBOMBS (its own message names), so the same adapter applies. | In game: a GB5 chemical bomb's blast came from the bomb's direction (`partials2`); GB4 from the code |
| Nuke Pack 4 | **Supported, with an adapter** (beta14) | Its flash, bang and wave play with `surface.PlaySound`, flat in your ears, though each knows where the nuke went off. PBS now plays them from there, like the bomb packs above. | In game: a nuke 85 m away, its bang, flash and wave all from its direction (`r19/beta14`) |
| GWarheads | **Partial** | Explosions at their position (`sound.Play`, level 160) through PBS; rocket engines are loops on the rocket, stopped when it goes. | From the code (the test couldn't set one off: its explode function needs more setup) |
| GMissiles | **Supported, with an adapter** (beta14) | Explosions as a sound patch on an entity at the explosion (level 160), in 3D. Its nuclear blast was played flat in your ears; its message says where it was, and PBS plays it from there. | In game: its blast message, from the right direction (`r19/beta14`) |
| GWater2 | **Supported, with an adapter** | Its water sounds are Lua sound patches on you (through PBS). Its water isn't map water, so PBS now asks GWater2 whether your head is in its fluid and then sounds as under water (`pbs_compat_gwater2`). | In game: a block of GWater2 water around the head switched PBS to under water, and back once it drained (`adapters2`) |
| Enhanced Proximity Voice Chat | **Supported, with an adapter** | It sets how loud each voice is; what PBS hears of the walls, water and vehicles between you goes into that (`pbs_compat_epvc`). | From the code |
| ActMod (and its emote packs) | **Partial** | Emote music as sound patches on players (through PBS, in 3D); menu sounds stay the game's (`surface.PlaySound`); one music stream stays the game's (`sound.PlayFile`). | From the code |
| DrGBase (base and 7 nextbot packs) | **Supported** | NPC and chase sounds with `EmitSound` and patches: relayed. A nextbot's footsteps (level 150) came from its direction as it ran at you, its hits from where it was; nothing kept playing once it was removed. Its client-side "panic" MP3 played as the game's own sound the first time (not loaded yet). | In game (`partials2`, a nextbot from your packs) |

## Added in December 2026 (read from the addons' Lua, not yet played in game)

498 workshop addons surveyed with `tools/addon_audio_survey.py`.

| Addon | Status | How it plays sound, and what PBS does | Evidence |
|---|---|---|---|
| LVS (framework, cars, tank packs) | **Supported from beta9** | Client loops for engines, `EmitSound` for guns, `sound.Play` for explosions. Its own sound hook answers `true` for every LVS sound after the first play, which kept them from PBS (vanilla: no walls, no rooms; and an engine PBS had started never heard its volume change). PBS now gets those sounds too. LVS also waits for its explosions to travel and bends engine pitch for doppler; PBS leaves out its own for them. | From the code; `lastword` in-game test written, not run |
| WAC Aircraft | **Supported from beta9** | Client loops with their own doppler: PBS leaves out its own. | From the code |
| Glide (vehicle base, Liberty City cars) | **Partial** | Guns, tyres, doors and damage through PBS. Its engines play through `sound.PlayFile` or an HTML page, panned left and right by Glide itself: no walls, no rooms, no 3D. Since beta10 PBS plays them (`cl_glide.lua`, `pbs_compat_glide`): not tried in the game yet. | From the code |
| ROUTINE Type 05 | **Supported from beta12** | Its voice, steps and gore play through `sound.PlayFile` with its own distance curve and room echo. PBS plays the robot's (`cl_files.lua`, `pbs_compat_files`) and takes the add-on's shared distance curve out, so it isn't applied twice. | From the code, not yet played |
| Combustible Lemon, and other files played with the `3d` flag | **Supported from beta12** | `sound.PlayFile` with `3d`: through PBS, with the add-on's fade distance as loudness. | From the code, not yet played |
| Viewfinder (camcorder) | **Supported from beta12** | Shapes sounds in the gamemode's own sound hook and with a player filter while its camera is up: PBS asks that hook before it takes a sound, and puts the filter on its own output (`pbs_compat_filters`). | From the code, filter tested offline, not yet played |
| Voice chat of the game and other proximity voice add-ons | **Partial** (beta14) | The game plays voices itself, so PBS can only make them quieter: by walls, shut doors and the way round them, and by your hearing after a blast. Not muffled, no room echo (that needs engine hooks). `pbs_voice_walls`. | In game with a bot: quieter behind a wall, silent while you are deaf, each player's own volume kept (`r22/beta14`) |
| Media Player (screens, radios) | **Partial** (beta14) | A web page plays the sound: PBS can only make it quieter behind walls and after a blast. `pbs_media_walls`. | From the code |
| Friday the 13th Jason, Michael Myers | **Supported** | `EmitSound` and patches through PBS; from beta12 Jason's executions too for those who watch. Music with `sound.PlayFile` stays the game's, as it should. Their hooks only mute sounds. | From the code |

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

Nuke Pack 4, GWarheads, GMissiles and ActMod emotes, and everything with a second player (M6).
