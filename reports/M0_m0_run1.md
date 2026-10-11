# M0 coverage audit: m0_run1

Generated 2026-10-11T15:01:01.376Z from 4 log files, 7617 records.

## Run
| realm | map | arch | os | branch | gmod | addons | singleplayer |
|---|---|---|---|---|---|---|---|
| SV | gm_construct | x64 | Windows | x86-64 | 2026.09.22 | 0 | false |
| CL | gm_construct | x64 | Windows | x86-64 | 2026.09.22 | 0 | false |
| SV | gm_flatgrass | x64 | Windows | x86-64 | 2026.09.22 | 0 | false |
| CL | gm_flatgrass | x64 | Windows | x86-64 | 2026.09.22 | 0 | false |

Client audio settings: `{"snd_surround_speakers":"7","dsp_enhance_stereo":"0","cc_subtitles":"0","closecaption":"0","snd_mute_losefocus":"1","volume":"1","windows_speaker_config":"7","snd_pitchquality":"1"}`

Scenarios run: idle, soundplay, csoundpatch, steps, speech, impacts, explosions, combine, footsteps, weapons_local, weapons_bot, stress, idle

## H-26: hook.Call wrapper sees engine-dispatched events
EntityEmitSound events seen by the wrapper: 3088 (plain observer hook also ran for 3088). Events only the plain observer saw (wrapper bypassed): 0. Events where the observer did not run because another hook returned first: 0.

## Events per route
| realm | layer | route | count |
|---|---|---|---|
| SV | hook | EntityEmitSound | 1638 |
| SV | hook | PlayerFootstep | 9 |
| SV | wrapper | Entity:EmitSound | 9 |
| SV | wrapper | Entity:EmitStepSound | 6 |
| SV | wrapper | EmitSound | 3 |
| SV | wrapper | sound.Play | 1 |
| SV | wrapper | Entity:StopSound | 1 |
| SV | wrapper | CreateSound | 1 |
| SV | wrapper | CSoundPatch:Play | 1 |
| SV | wrapper | CSoundPatch:ChangeVolume | 1 |
| SV | wrapper | CSoundPatch:ChangePitch | 1 |
| SV | wrapper | CSoundPatch:FadeOut | 1 |
| SV | wrapper | CSoundPatch:PlayEx | 1 |
| SV | wrapper | Entity:PlayScene | 1 |
| SV | wrapper | NPC:PlaySentence | 1 |
| SV | wrapper | EmitSentence | 1 |
| SV | wrapper | Entity:FireBullets | 1 |
| SV | wrapper | util.Effect | 1 |
| CL | hook | EntityEmitSound | 1450 |
| CL | hook | PlayerFootstep | 9 |
| CL | wrapper | surface.PlaySound | 5 |

## H-06: hook events inside wrapped Lua calls
A wrapped call followed by an `EntityEmitSound` event carrying its context id means the hook fired synchronously inside it, so a wrapper can attach the explicit filter.
| realm | wrapped route | calls | hook fired inside | explicit filter |
|---|---|---|---|---|
| SV | sound.Play | 1 | 1 | 0 |
| SV | EmitSound | 3 | 3 | 1 |
| SV | Entity:EmitSound | 9 | 9 | 1 |
| SV | Entity:StopSound | 1 | 0 | 0 |
| SV | CreateSound | 1 | 0 | 0 |
| SV | CSoundPatch:Play | 1 | 1 | 0 |
| SV | CSoundPatch:ChangeVolume | 1 | 0 | 0 |
| SV | CSoundPatch:ChangePitch | 1 | 0 | 0 |
| SV | CSoundPatch:FadeOut | 1 | 0 | 0 |
| SV | CSoundPatch:PlayEx | 1 | 1 | 0 |
| SV | Entity:EmitStepSound | 6 | 6 | 0 |
| SV | Entity:PlayScene | 1 | 0 | 0 |
| SV | NPC:PlaySentence | 1 | 0 | 0 |
| SV | EmitSentence | 1 | 1 | 0 |
| SV | Entity:FireBullets | 1 | 0 | 0 |
| SV | util.Effect | 1 | 0 | 0 |
| CL | surface.PlaySound | 5 | 0 | 0 |

## Hook events with no wrapped Lua call (engine-originated or unwrapped path)
| realm | scenario | sound (original name) | entity class | channel | count |
|---|---|---|---|---|---|
| SV | stress | Weapon_SMG1.NPC_Single | npc_citizen | 1 | 381 |
| SV | stress | Weapon_AR2.NPC_Single | npc_combine_s | 1 | 261 |
| SV | stress | physics/body/body_medium_scrape_rough_loop1.wav | prop_ragdoll | 0 | 248 |
| CL | stress | flesh.bulletimpact | worldspawn | 0 | 223 |
| CL | stress | concrete.bulletimpact | worldspawn | 0 | 205 |
| SV | csoundpatch | vehicles/v8/v8_idle_loop1.wav | prop_physics | 0 | 203 |
| CL | stress | drywall.impacthard | worldspawn | 0 | 113 |
| CL | stress | dirt.bulletimpact | worldspawn | 0 | 101 |
| SV | combine | Weapon_AR2.NPC_Single | npc_combine_s | 1 | 62 |
| CL | stress | BaseExplosionEffect.Sound | worldspawn | 6 | 59 |
| CL | weapons_local | dirt.bulletimpact | worldspawn | 0 | 47 |
| CL | weapons_bot | dirt.bulletimpact | worldspawn | 0 | 47 |
| CL | combine | drywall.impacthard | worldspawn | 0 | 40 |
| SV | stress | physics/body/body_medium_scrape_smooth_loop1.wav | prop_ragdoll | 0 | 40 |
| CL | combine | flesh.bulletimpact | worldspawn | 0 | 38 |
| SV | combine | Weapon_Pistol.NPC_Single | npc_metropolice | 1 | 26 |
| CL | stress | player/footsteps/grass1.wav | npc_citizen | 4 | 24 |
| SV | stress | physics/metal/soda_can_scrape_rough_loop1.wav | weapon_smg1 | 0 | 24 |
| CL | weapons_bot | player/pl_shell3.wav | worldspawn | 6 | 23 |
| CL | stress | npc/combine_soldier/gear1.wav | npc_combine_s | 4 | 22 |
| CL | combine | physics/metal/metal_box_scrape_rough_loop1.wav | class C_PhysPropClientside | 0 | 21 |
| CL | stress | npc/combine_soldier/gear2.wav | npc_combine_s | 4 | 20 |
| CL | stress | player/footsteps/grass4.wav | npc_citizen | 4 | 20 |
| SV | stress | physics/body/body_medium_impact_soft6.wav | worldspawn | 6 | 19 |
| CL | weapons_local | player/pl_shell2.wav | worldspawn | 6 | 18 |
| SV | combine | physics/body/body_medium_scrape_rough_loop1.wav | prop_ragdoll | 0 | 17 |
| CL | stress | player/footsteps/grass3.wav | npc_citizen | 4 | 17 |
| SV | weapons_local | Weapon_SMG1.Single | player | 1 | 16 |
| CL | weapons_local | Weapon_SMG1.Single | player | 1 | 16 |
| SV | weapons_bot | Weapon_SMG1.Single | player | 1 | 16 |
| SV | stress | physics/body/body_medium_impact_soft1.wav | worldspawn | 6 | 16 |
| CL | stress | player/footsteps/grass2.wav | npc_citizen | 4 | 16 |
| CL | combine | player/pl_shell1.wav | worldspawn | 6 | 15 |
| CL | weapons_local | player/pl_shell3.wav | worldspawn | 6 | 15 |
| CL | weapons_bot | player/pl_shell1.wav | worldspawn | 6 | 15 |
| CL | weapons_bot | player/pl_shell2.wav | worldspawn | 6 | 15 |
| CL | stress | npc/combine_soldier/gear3.wav | npc_combine_s | 4 | 15 |
| CL | stress | npc/combine_soldier/gear4.wav | npc_combine_s | 4 | 15 |
| CL | combine | player/pl_shell3.wav | worldspawn | 6 | 14 |
| CL | weapons_local | player/pl_shell1.wav | worldspawn | 6 | 14 |
| CL | stress | npc/combine_soldier/gear5.wav | npc_combine_s | 4 | 14 |
| SV | stress | physics/body/body_medium_impact_soft2.wav | worldspawn | 6 | 13 |
| SV | weapons_local | Weapon_AR2.Single | player | 1 | 12 |
| CL | weapons_local | Weapon_AR2.Single | player | 1 | 12 |
| SV | weapons_bot | Weapon_AR2.Single | player | 1 | 12 |
| CL | stress | player/footsteps/grass3.wav | npc_combine_s | 4 | 12 |
| CL | stress | npc/combine_soldier/gear6.wav | npc_combine_s | 4 | 12 |
| SV | stress | physics/body/body_medium_impact_soft7.wav | worldspawn | 6 | 12 |
| SV | stress | physics/body/body_medium_impact_soft5.wav | worldspawn | 6 | 12 |
| SV | stress | AI_BaseNPC.SentenceStop | npc_citizen | 2 | 12 |
| CL | combine | player/pl_shell2.wav | worldspawn | 6 | 10 |
| SV | stress | npc_citizen.ow02 | npc_citizen | 2 | 10 |
| CL | stress | player/footsteps/grass2.wav | npc_combine_s | 4 | 10 |
| CL | stress | player/footsteps/concrete1.wav | npc_combine_s | 4 | 10 |
| SV | stress | COMBINE_PAIN0 | npc_combine_s | 2 | 9 |
| SV | stress | COMBINE_PAIN2 | npc_combine_s | 2 | 9 |
| CL | stress | player/footsteps/concrete4.wav | npc_citizen | 4 | 9 |
| SV | stress | COMBINE_PAIN1 | npc_combine_s | 2 | 8 |
| CL | stress | player/footsteps/grass4.wav | npc_combine_s | 4 | 8 |
| SV | stress | physics/metal/weapon_impact_soft1.wav | worldspawn | 6 | 8 |

## Per scenario
| scenario | SV hook events | CL hook events | wrapped calls | routes |
|---|---|---|---|---|
| idle | 0 | 0 | 0 |  |
| soundplay | 10 | 0 | 11 | EntityEmitSound:10 |
| csoundpatch | 208 | 0 | 10 | EntityEmitSound:208 |
| steps | 6 | 6 | 6 | EntityEmitSound:12 |
| speech | 2 | 0 | 3 | EntityEmitSound:2 |
| impacts | 16 | 5 | 1 | EntityEmitSound:21 |
| explosions | 10 | 6 | 1 | EntityEmitSound:16 |
| combine | 125 | 192 | 0 | EntityEmitSound:317 |
| footsteps | 19 | 21 | 0 | EntityEmitSound:22, PlayerFootstep:18 |
| weapons_local | 37 | 136 | 0 | EntityEmitSound:173 |
| weapons_bot | 37 | 105 | 0 | EntityEmitSound:142 |
| stress | 1172 | 978 | 0 | EntityEmitSound:2150 |
| idle | 0 | 0 | 0 |  |

## Weapons
Window = from the weapon's marker to the next marker or the end of the scenario. `CL ftp` = client events marked first-time-predicted. `SV pp` = server events with a prediction player set (that player would be left out of a relay).
| shooter | base | class | SV events | SV pp | CL events | CL ftp | sounds |
|---|---|---|---|---|---|---|---|
| host | hl2 | weapon_pistol | 3 | 3 | 10 | 6 | Weapon_Pistol.Single, dirt.bulletimpact, player/pl_shell3.wav, player/pl_shell2.wav |
| host | hl2 | weapon_smg1 | 16 | 16 | 65 | 32 | Weapon_SMG1.Single, player/pl_shell1.wav, player/pl_shell2.wav, dirt.bulletimpact |
| host | hl2 | weapon_ar2 | 12 | 12 | 34 | 24 | Weapon_AR2.Single, player/pl_shell2.wav, player/pl_shell3.wav, player/pl_shell1.wav |
| host | hl2 | weapon_shotgun | 4 | 4 | 21 | 18 | Weapon_Shotgun.Single, Weapon_Shotgun.Special1, dirt.bulletimpact, weapons/fx/tink/shotgun_shell3.wav |
| host | hl2 | weapon_357 | 2 | 2 | 6 | 4 | Weapon_357.Single, weapons/fx/tink/shotgun_shell1.wav, weapons/fx/tink/shotgun_shell2.wav, dirt.bulletimpact |
| bot | hl2 | weapon_pistol | 3 | 3 | 12 | 0 | Weapon_Pistol.Single, dirt.bulletimpact, player/pl_shell3.wav, player/pl_shell1.wav |
| bot | hl2 | weapon_smg1 | 16 | 16 | 48 | 0 | Weapon_SMG1.Single, player/pl_shell2.wav, player/pl_shell3.wav, dirt.bulletimpact |
| bot | hl2 | weapon_ar2 | 12 | 12 | 24 | 0 | Weapon_AR2.Single, player/pl_shell3.wav, player/pl_shell2.wav, player/pl_shell1.wav |
| bot | hl2 | weapon_shotgun | 4 | 4 | 18 | 0 | Weapon_Shotgun.Single, Weapon_Shotgun.Special1, dirt.bulletimpact, weapons/fx/tink/shotgun_shell2.wav |
| bot | hl2 | weapon_357 | 2 | 2 | 3 | 0 | Weapon_357.Single, weapons/fx/tink/shotgun_shell1.wav, dirt.bulletimpact |

## Hook ordering (shadowed events)
Events where some hook returned a value: 0 of 3106. Any hook after it (and the gamemode function) did not run. A PBS hook in that position would have missed these events, and a PBS `false` would hide events from the rest.
| realm | returned by | value | count |
|---|---|---|---|

## Starts, changes and stops
| realm | starts | changes (SND_CHANGE_VOL/PITCH) | stops (SND_STOP/STOP_LOOPING) |
|---|---|---|---|
| SV | 1094 | 544 | 0 |
| CL | 1429 | 21 | 0 |

Busiest change streams (a relay must coalesce these):
| realm | entity | sound | change events | per second |
|---|---|---|---|---|
| SV | 90 | vehicles/v8/v8_idle_loop1.wav | 205 | 41.3 |
| SV | 163 | physics/body/body_medium_scrape_rough_loop1.wav | 44 | 13.3 |
| SV | 178 | physics/body/body_medium_scrape_rough_loop1.wav | 36 | 4.3 |
| SV | 181 | physics/body/body_medium_scrape_rough_loop1.wav | 28 | 9.2 |
| SV | 72 | physics/body/body_medium_scrape_rough_loop1.wav | 25 | 6.1 |
| SV | 183 | physics/body/body_medium_scrape_rough_loop1.wav | 23 | 14.0 |
| CL | -1 | physics/metal/metal_box_scrape_rough_loop1.wav | 21 | 11.7 |
| SV | 151 | physics/body/body_medium_scrape_rough_loop1.wav | 19 | 0.4 |
| SV | 166 | physics/metal/soda_can_scrape_rough_loop1.wav | 18 | 9.1 |
| SV | 196 | physics/body/body_medium_scrape_rough_loop1.wav | 16 | 14.2 |
| SV | 81 | physics/body/body_medium_scrape_rough_loop1.wav | 16 | 9.5 |
| SV | 77 | physics/body/body_medium_scrape_rough_loop1.wav | 16 | 14.2 |
| SV | 175 | physics/body/body_medium_scrape_smooth_loop1.wav | 16 | 14.2 |
| SV | 182 | physics/body/body_medium_scrape_rough_loop1.wav | 16 | 14.2 |
| SV | 179 | physics/body/body_medium_scrape_rough_loop1.wav | 13 | 12.0 |

## Duplicates (start events only)
Same entity and sound within 50 ms, server: 7; client: 6 (client re-prediction shows up here).
Client hook events where IsFirstTimePredicted() was false: 1357.
Client and server both saw the same entity and sound within 200 ms: 42. Of those, the server event had a prediction player set (excludable): 41.

## Sound names
Unresolved (neither soundscript nor file): 52
| sound | count |
|---|---|
| COMBINE_PAIN0 | 9 |
| COMBINE_PAIN2 | 9 |
| COMBINE_PAIN1 | 8 |
| COMBINE_DIE0 | 3 |
| COMBINE_DIE1 | 3 |
| METROPOLICE_PAIN_LIGHT0 | 2 |
| METROPOLICE_PAIN0 | 2 |
| COMBINE_TAUNT0 | 2 |
| COMBINE_TAUNT1 | 2 |
| COMBINE_TAUNT2 | 2 |
| COMBINE_DIE2 | 2 |
| COMBINE_COVER0 | 2 |
| METROPOLICE_PAIN1 | 1 |
| METROPOLICE_PAIN2 | 1 |
| METROPOLICE_DIE0 | 1 |
| COMBINE_COVER3 | 1 |
| COMBINE_COVER1 | 1 |
| COMBINE_COVER2 | 1 |

Sound characters seen: `^` 793, `)` 127, `*` 32

Channels seen (hook events): 0: 1401, 1: 859, 6: 389, 4: 322, 2: 97, 3: 20

## Lifecycle
| realm | what | count |
|---|---|---|
| SV | removed | 34 |
| CL | removed | 19 |
| CL | flex | 2 |
| SV | index_reuse | 1 |
| CL | screenshot | 1 |
| SV | playsentence_result | 1 |

Lip sync samples (flex controllers that moved more than 0.05 while speaking):
| label | samples | moving flexes | max range |
|---|---|---|---|
| scene_hi01 | 426 | 27 | 9.686 |
| sentence | 348 | 0 | 0 |

NPC voice events (CHAN_VOICE / CHAN_VOICE2):
| realm | kind | count |
|---|---|---|
| SV | sentence (SoundName invalid.wav, sentence name in OriginalSoundName) | 52 |
| SV | streamed voice line (*) | 32 |
| SV | soundscript | 13 |

Captions emitted on the client: 0 (only counted when the player's own closecaption setting is on).

Entity index reuse test: removed 90, next spawn got 140 (not reused).

NPC:PlaySentence returned -1.

## Network estimate (nothing was sent)
Budget from the plan: 1,000 bytes and 48 events per tick per client. Only ticks with at least one event are counted.
| client | ticks with events | bytes p50 | p99 | max | events p99 | max | stress bytes p99 | stress max | stress events max | registration bytes |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 1187 | 24 | 64 | 104 | 3 | 5 | 84 | 104 | 5 | 2120 |

Server events by relay decision: yes: 997, speech: 97

## Callers of wrapped functions
| realm | route | caller file | count |
|---|---|---|---|
| SV | Entity:EmitSound | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 9 |
| SV | Entity:EmitStepSound | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 6 |
| CL | surface.PlaySound | gamemodes/sandbox/gamemode/cl_hints.lua | 5 |
| SV | EmitSound | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 3 |
| SV | sound.Play | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | Entity:StopSound | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | CreateSound | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | CSoundPatch:Play | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | CSoundPatch:ChangeVolume | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | CSoundPatch:ChangePitch | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | CSoundPatch:FadeOut | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | CSoundPatch:PlayEx | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | Entity:PlayScene | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | NPC:PlaySentence | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | EmitSentence | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | Entity:FireBullets | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |
| SV | util.Effect | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |

## Console cross-check (heuristic)
Sound files named in console.log: 0. Not seen by any audit route: 0. These are candidates for "possibly missed", not proof.
