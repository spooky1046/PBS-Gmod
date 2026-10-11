# M0 coverage audit: m0_run2

Generated 2026-10-11T18:09:53.298Z from 2 log files, 115323 records.

## Run
| realm | map | arch | os | branch | gmod | addons | singleplayer |
|---|---|---|---|---|---|---|---|
| SV | gm_construct | x64 | Windows | x86-64 | 2026.09.22 | 444 | false |
| CL | gm_construct | x64 | Windows | x86-64 | 2026.09.22 | 444 | false |

Client audio settings: `{"snd_surround_speakers":"7","dsp_enhance_stereo":"0","cc_subtitles":"0","closecaption":"0","snd_mute_losefocus":"1","volume":"1","windows_speaker_config":"7","snd_pitchquality":"1"}`

Scenarios run: idle, soundplay, csoundpatch, steps, speech, impacts, explosions, combine, footsteps, weapons_local, weapons_bot, stress, maptransition

## H-26: hook.Call wrapper sees engine-dispatched events
EntityEmitSound events seen by the wrapper: 0 (plain observer hook also ran for 0). Events only the plain observer saw (wrapper bypassed): 12185. Events where the observer did not run because another hook returned first: 0.

## Events per route
| realm | layer | route | count |
|---|---|---|---|
| SV | hook | EntityEmitSound | 2781 |
| SV | wrapper | Entity:EmitSound | 451 |
| SV | wrapper | sound.Play | 323 |
| SV | wrapper | Entity:FireBullets | 315 |
| SV | wrapper | Entity:EmitStepSound | 6 |
| SV | wrapper | Entity:StopSound | 5 |
| SV | wrapper | EmitSound | 3 |
| SV | wrapper | CreateSound | 1 |
| SV | wrapper | CSoundPatch:Play | 1 |
| SV | wrapper | CSoundPatch:ChangeVolume | 1 |
| SV | wrapper | CSoundPatch:ChangePitch | 1 |
| SV | wrapper | CSoundPatch:FadeOut | 1 |
| SV | wrapper | CSoundPatch:PlayEx | 1 |
| SV | wrapper | Entity:PlayScene | 1 |
| SV | wrapper | NPC:PlaySentence | 1 |
| SV | wrapper | EmitSentence | 1 |
| SV | wrapper | util.Effect | 1 |
| CL | hook | EntityEmitSound | 9404 |
| CL | wrapper | Entity:StopSound | 56140 |
| CL | wrapper | CSoundPatch:FadeOut | 28070 |
| CL | wrapper | CSoundPatch:ChangeVolume | 11908 |
| CL | wrapper | CSoundPatch:Stop | 4737 |
| CL | wrapper | Entity:EmitSound | 322 |
| CL | wrapper | sound.Play | 305 |
| CL | wrapper | Entity:FireBullets | 148 |
| CL | wrapper | CSoundPatch:ChangePitch | 110 |
| CL | wrapper | CreateSound | 63 |
| CL | wrapper | CSoundPatch:SetSoundLevel | 59 |
| CL | wrapper | CSoundPatch:PlayEx | 59 |
| CL | wrapper | surface.PlaySound | 3 |

## H-06: hook events inside wrapped Lua calls
A wrapped call followed by an `EntityEmitSound` event carrying its context id means the hook fired synchronously inside it, so a wrapper can attach the explicit filter.
| realm | wrapped route | calls | hook fired inside | explicit filter |
|---|---|---|---|---|
| SV | Entity:StopSound | 5 | 0 | 0 |
| SV | sound.Play | 323 | 0 | 0 |
| SV | EmitSound | 3 | 0 | 1 |
| SV | Entity:EmitSound | 451 | 0 | 1 |
| SV | CreateSound | 1 | 0 | 0 |
| SV | CSoundPatch:Play | 1 | 0 | 0 |
| SV | CSoundPatch:ChangeVolume | 1 | 0 | 0 |
| SV | CSoundPatch:ChangePitch | 1 | 0 | 0 |
| SV | CSoundPatch:FadeOut | 1 | 0 | 0 |
| SV | CSoundPatch:PlayEx | 1 | 0 | 0 |
| SV | Entity:EmitStepSound | 6 | 0 | 0 |
| SV | Entity:PlayScene | 1 | 0 | 0 |
| SV | NPC:PlaySentence | 1 | 0 | 0 |
| SV | EmitSentence | 1 | 0 | 0 |
| SV | Entity:FireBullets | 315 | 0 | 0 |
| SV | util.Effect | 1 | 0 | 0 |
| CL | CreateSound | 63 | 0 | 0 |
| CL | CSoundPatch:SetSoundLevel | 59 | 0 | 0 |
| CL | CSoundPatch:PlayEx | 59 | 0 | 0 |
| CL | CSoundPatch:ChangeVolume | 11908 | 0 | 0 |
| CL | CSoundPatch:Stop | 4737 | 0 | 0 |
| CL | Entity:StopSound | 56140 | 0 | 0 |
| CL | CSoundPatch:FadeOut | 28070 | 0 | 0 |
| CL | surface.PlaySound | 3 | 0 | 0 |
| CL | sound.Play | 305 | 0 | 0 |
| CL | Entity:EmitSound | 322 | 0 | 0 |
| CL | CSoundPatch:ChangePitch | 110 | 0 | 0 |
| CL | Entity:FireBullets | 148 | 0 | 0 |

## Hook events with no wrapped Lua call (engine-originated or unwrapped path)
| realm | scenario | sound (original name) | entity class | channel | count |
|---|---|---|---|---|---|

## Per scenario
| scenario | SV hook events | CL hook events | wrapped calls | routes |
|---|---|---|---|---|
| idle | 0 | 0 | 600 |  |
| soundplay | 10 | 0 | 652 | EntityEmitSound:10 |
| csoundpatch | 116 | 0 | 4748 | EntityEmitSound:116 |
| steps | 6 | 6 | 2522 | EntityEmitSound:12 |
| speech | 3 | 0 | 4336 | EntityEmitSound:3 |
| impacts | 8 | 5 | 2783 | EntityEmitSound:13 |
| explosions | 10 | 13 | 3489 | EntityEmitSound:23 |
| combine | 134 | 148 | 3118 | EntityEmitSound:282 |
| footsteps | 11 | 52 | 1430 | EntityEmitSound:63 |
| weapons_local | 214 | 1744 | 30656 | EntityEmitSound:1958 |
| weapons_bot | 285 | 1700 | 30703 | EntityEmitSound:1985 |
| stress | 1978 | 5482 | 8331 | EntityEmitSound:7460 |
| maptransition | 0 | 0 | 10 |  |

## Weapons
Window = from the weapon's marker to the next marker or the end of the scenario. `CL ftp` = client events marked first-time-predicted. `SV pp` = server events with a prediction player set (that player would be left out of a relay).
| shooter | base | class | SV events | SV pp | CL events | CL ftp | sounds |
|---|---|---|---|---|---|---|---|
| host | hl2 | weapon_pistol | 3 | 0 | 607 | 0 | Weapon_Pistol.Single, ambient/fire/fire_small1.wav, dirt.bulletimpact, player/pl_shell1.wav |
| host | hl2 | weapon_smg1 | 16 | 0 | 194 | 0 | Weapon_SMG1.Single, ambient/fire/fire_small1.wav, player/pl_shell3.wav, ambient/fire/mtov_flame2.wav |
| host | hl2 | weapon_ar2 | 12 | 0 | 39 | 0 | Weapon_AR2.Single, player/pl_shell1.wav, player/pl_shell2.wav, player/pl_shell3.wav |
| host | hl2 | weapon_shotgun | 4 | 0 | 20 | 0 | Weapon_Shotgun.Single, Weapon_Shotgun.Special1, dirt.bulletimpact, ambient/fire/mtov_flame2.wav |
| host | hl2 | weapon_357 | 2 | 0 | 10 | 0 | Weapon_357.Single, weapons/fx/tink/shotgun_shell2.wav, weapons/fx/tink/shotgun_shell1.wav, weapons/fx/tink/shotgun_shell3.wav |
| host | arccw | arccw_mw2_aa12 | 10 | 0 | 48 | 0 | BaseCombatCharacter.AmmoPickup, MW2Common.Deploy, weapons/fesiugmw2/fire/shot_aa12.wav, ambient/fire/mtov_flame2.wav |
| host | arccw | arccw_mw2_acr | 35 | 0 | 77 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fesiugmw2/foley/wpfoly_masada_reload_lift_v1.wav, weapons/fesiugmw2/foley/wpfoly_masada_reload_chamber_v1.wav, weapons/fesiugmw2/fire/acr.wav |
| host | arccw | arccw_mw2_ak47 | 30 | 0 | 63 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fesiugmw2/foley/wpfoly_ak47_reload_chamber_v4.wav, weapons/fesiugmw2/fire/ak47.wav, weapons/fesiugmw2/mechanism/weap_mech_layer_c4.wav |
| host | mwbase | mg_357 | 4 | 0 | 15 | 0 | wfoly_plr_pi_cpapa_charge_in_01, Atmo_Pistol_Mag.Outside, Reflection_Pistol.Outside, weap_cpapa_fire_plr |
| host | mwbase | mg_aalpha12 | 20 | 0 | 61 | 0 | mw19.aalpha12.fire.first, Atmo_Sniper.Outside, Reflection_Shotgun.Outside, mw19.aalpha12.fire |
| host | mwbase | mg_akilo47 | 32 | 0 | 52 | 0 | mw19.akilo47.fire.first, Atmo_AR.Outside, Reflection_AR.Outside, mw19.akilo47.fire |
| host | m9k | m9k_1887winchester | 2 | 0 | 6 | 0 | BaseCombatCharacter.AmmoPickup, 1887winch.Single, MW_Casings.556.grass, ambient/fire/mtov_flame2.wav |
| host | m9k | m9k_1897winchester | 2 | 0 | 2 | 0 | BaseCombatCharacter.AmmoPickup, Trench_97.Single, Trench_07.Pump |
| host | m9k | m9k_acr | 17 | 0 | 25 | 0 | BaseCombatCharacter.AmmoPickup, Masada.Single, Masada.Cloth2, ambient/fire/mtov_flame2.wav |
| host | m9k_shotty | m9k_1887winchester | 2 | 0 | 9 | 0 | BaseCombatCharacter.AmmoPickup, 1887winch.Single, player/pl_shell3.wav, player/pl_shell2.wav |
| host | m9k_shotty | m9k_1897winchester | 2 | 0 | 6 | 0 | BaseCombatCharacter.AmmoPickup, Trench_97.Single, Trench_07.Pump, ambient/fire/firebig.wav |
| host | m9k_shotty | m9k_browningauto5 | 2 | 0 | 6 | 0 | BaseCombatCharacter.AmmoPickup, Weapon_a5.Single, Weapon_a5.Draw, Weapon_a5.back |
| host | m9k_scoped | m9k_auga3 | 15 | 0 | 21 | 0 | BaseCombatCharacter.AmmoPickup, aug_a3.Single, Weap_auga3.boltslap, ambient/fire/mtov_flame2.wav |
| host | m9k_scoped | m9k_aw50 | 2 | 0 | 473 | 0 | BaseCombatCharacter.AmmoPickup, Weaponaw50.Single, player/pl_shell2.wav, ambient/fire/fire_small1.wav |
| host | m9k_scoped | m9k_barret_m82 | 2 | 0 | 10 | 0 | BaseCombatCharacter.AmmoPickup, BarretM82.Single, ambient/fire/fire_small1.wav, player/pl_shell3.wav |
| bot | hl2 | weapon_pistol | 3 | 0 | 317 | 0 | Weapon_Pistol.Single, ambient/fire/fire_small1.wav, dirt.bulletimpact, player/pl_shell3.wav |
| bot | hl2 | weapon_smg1 | 16 | 0 | 41 | 0 | Weapon_SMG1.Single, player/pl_shell3.wav, dirt.bulletimpact, player/pl_shell1.wav |
| bot | hl2 | weapon_ar2 | 12 | 0 | 26 | 0 | Weapon_AR2.Single, player/pl_shell1.wav, player/pl_shell3.wav, player/pl_shell2.wav |
| bot | hl2 | weapon_shotgun | 4 | 0 | 21 | 0 | Weapon_Shotgun.Single, Weapon_Shotgun.Special1, ambient/fire/mtov_flame2.wav, dirt.bulletimpact |
| bot | hl2 | weapon_357 | 2 | 0 | 6 | 0 | Weapon_357.Single, weapons/fx/tink/shotgun_shell2.wav, ambient/fire/mtov_flame2.wav, dirt.bulletimpact |
| bot | arccw | arccw_mw2_aa12 | 11 | 0 | 459 | 0 | BaseCombatCharacter.AmmoPickup, MW2Common.Deploy, weapons/fesiugmw2/fire/shot_aa12.wav, weapons/arccw/ricochet02.wav |
| bot | arccw | arccw_mw2_acr | 32 | 0 | 142 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fesiugmw2/foley/wpfoly_masada_reload_lift_v1.wav, weapons/fesiugmw2/foley/wpfoly_masada_reload_chamber_v1.wav, weapons/fesiugmw2/fire/acr.wav |
| bot | arccw | arccw_mw2_ak47 | 20 | 0 | 22 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fesiugmw2/foley/wpfoly_ak47_reload_chamber_v4.wav, weapons/fesiugmw2/fire/ak47.wav, weapons/fesiugmw2/mechanism/weap_mech_layer_c2.wav |
| bot | mwbase | mg_357 | 4 | 0 | 4 | 0 | wfoly_plr_pi_cpapa_charge_in_01, Atmo_Pistol_Mag.Outside, Reflection_Pistol.Outside, weap_cpapa_fire_plr |
| bot | mwbase | mg_aalpha12 | 17 | 0 | 178 | 0 | mw19.aalpha12.fire.first, Atmo_Sniper.Outside, Reflection_Shotgun.Outside, mw19.aalpha12.fire |
| bot | mwbase | mg_akilo47 | 35 | 0 | 261 | 0 | mw19.akilo47.fire.first, Atmo_AR.Outside, Reflection_AR.Outside, mw19.akilo47.fire |
| bot | m9k | m9k_1887winchester | 12 | 0 | 12 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR07.wav, weapons/fx/nearmiss/bulletLtoR13.wav, weapons/fx/nearmiss/bulletLtoR09.wav |
| bot | m9k | m9k_1897winchester | 13 | 0 | 11 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR13.wav, weapons/fx/nearmiss/bulletLtoR10.wav, weapons/fx/nearmiss/bulletLtoR14.wav |
| bot | m9k | m9k_acr | 33 | 0 | 16 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR09.wav, Masada.Single, weapons/fx/nearmiss/bulletLtoR06.wav |
| bot | m9k_shotty | m9k_1887winchester | 12 | 0 | 10 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR14.wav, weapons/fx/nearmiss/bulletLtoR09.wav, weapons/fx/nearmiss/bulletLtoR10.wav |
| bot | m9k_shotty | m9k_1897winchester | 13 | 0 | 11 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR10.wav, weapons/fx/nearmiss/bulletLtoR04.wav, weapons/fx/nearmiss/bulletLtoR06.wav |
| bot | m9k_shotty | m9k_browningauto5 | 11 | 0 | 9 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR10.wav, weapons/fx/nearmiss/bulletLtoR06.wav, weapons/fx/nearmiss/bulletLtoR09.wav |
| bot | m9k_scoped | m9k_auga3 | 29 | 0 | 14 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR04.wav, aug_a3.Single, weapons/fx/nearmiss/bulletLtoR10.wav |
| bot | m9k_scoped | m9k_aw50 | 3 | 0 | 1 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR13.wav, Weaponaw50.Single, dirt.bulletimpact |
| bot | m9k_scoped | m9k_barret_m82 | 3 | 0 | 1 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR14.wav, BarretM82.Single, dirt.bulletimpact |

## Hook ordering (shadowed events)
Events where some hook returned a value: 0 of 0. Any hook after it (and the gamemode function) did not run. A PBS hook in that position would have missed these events, and a PBS `false` would hide events from the rest.
| realm | returned by | value | count |
|---|---|---|---|

## Starts, changes and stops
| realm | starts | changes (SND_CHANGE_VOL/PITCH) | stops (SND_STOP/STOP_LOOPING) |
|---|---|---|---|
| SV | 2781 | 0 | 0 |
| CL | 9404 | 0 | 0 |

## Duplicates (start events only)
Same entity and sound within 50 ms, server: 1176; client: 6981 (client re-prediction shows up here).
Client hook events where IsFirstTimePredicted() was false: 0.
Client and server both saw the same entity and sound within 200 ms: 212. Of those, the server event had a prediction player set (excludable): 0.

## Sound names
Unresolved (neither soundscript nor file): 0

Sound characters seen: none

Channels seen (hook events): 

## Lifecycle
| realm | what | count |
|---|---|---|
| CL | flex | 2 |
| SV | index_reuse | 1 |
| CL | screenshot | 1 |
| SV | playsentence_result | 1 |

Lip sync samples (flex controllers that moved more than 0.05 while speaking):
| label | samples | moving flexes | max range |
|---|---|---|---|
| scene_hi01 | 345 | 25 | 9.692 |
| sentence | 300 | 0 | 0 |

NPC voice events (CHAN_VOICE / CHAN_VOICE2):
| realm | kind | count |
|---|---|---|

Captions emitted on the client: 0 (only counted when the player's own closecaption setting is on).

Entity index reuse test: removed 84, next spawn got 106 (not reused).

NPC:PlaySentence returned 473.

## Network estimate (nothing was sent)
Budget from the plan: 1,000 bytes and 48 events per tick per client. Only ticks with at least one event are counted.
| client | ticks with events | bytes p50 | p99 | max | events p99 | max | stress bytes p99 | stress max | stress events max | registration bytes |
|---|---|---|---|---|---|---|---|---|---|---|

Server events by relay decision: n/a: 2781

## Callers of wrapped functions
| realm | route | caller file | count |
|---|---|---|---|
| CL | Entity:StopSound | lua/autorun/client/cl_vrnvgs.lua | 56140 |
| CL | CSoundPatch:FadeOut | lua/autorun/client/cl_vrnvgs.lua | 28070 |
| CL | CSoundPatch:ChangeVolume | lua/gweather/functions/atmosphere/atmosphere.lua | 11798 |
| CL | CSoundPatch:Stop | lua/autorun/gwater2_init.lua | 4720 |
| SV | sound.Play | lua/zippy_realistic_blood/damage.lua | 237 |
| SV | Entity:FireBullets | lua/weapons/arccw_base/sh_firing.lua | 181 |
| CL | sound.Play | lua/entities/vfire/shared.lua | 179 |
| SV | Entity:EmitSound | lua/weapons/arccw_base/sh_util.lua | 130 |
| CL | CSoundPatch:ChangeVolume | lua/entities/vfire_cluster/shared.lua | 110 |
| CL | CSoundPatch:ChangePitch | lua/entities/vfire_cluster/shared.lua | 110 |
| SV | Entity:EmitSound | lua/entities/zippygoremod3_gib.lua | 98 |
| CL | Entity:FireBullets | lua/weapons/arccw_base/sh_firing.lua | 94 |
| SV | sound.Play | lua/weapons/bobs_gun_base/shared.lua | 83 |
| SV | Entity:FireBullets | lua/weapons/bobs_gun_base/shared.lua | 74 |
| SV | Entity:EmitSound | lua/weapons/bobs_gun_base/shared.lua | 74 |
| CL | Entity:EmitSound | lua/weapons/arccw_base/sh_util.lua | 72 |
| SV | Entity:EmitSound | lua/weapons/mg_base/modules/reverb/mw_reverb.lua | 68 |
| CL | sound.Play | lua/effects/ceiling_droplets.lua | 66 |
| CL | Entity:EmitSound | lua/effects/mwb_shelleject.lua | 62 |
| CL | sound.Play | lua/effects/arccw_shelleffect.lua | 60 |
| CL | CreateSound | lua/entities/vfire_cluster/shared.lua | 57 |
| CL | CSoundPatch:PlayEx | lua/entities/vfire_cluster/shared.lua | 57 |
| CL | CSoundPatch:SetSoundLevel | lua/entities/vfire_cluster/shared.lua | 57 |
| CL | Entity:EmitSound | lua/entities/mg_viewmodel/client/cl_events.lua | 53 |
| CL | Entity:EmitSound | lua/autorun/combinelight.lua | 42 |
| CL | Entity:FireBullets | lua/weapons/bobs_gun_base/shared.lua | 37 |
| CL | Entity:EmitSound | lua/weapons/bobs_gun_base/shared.lua | 37 |
| SV | Entity:EmitSound | lua/weapons/mg_base/modules/shared/tasks/task_primaryfire.lua | 34 |
| SV | Entity:FireBullets | lua/weapons/mg_base/modules/shared/sh_primaryattack_behaviour.lua | 34 |
| CL | Entity:EmitSound | lua/weapons/mg_base/modules/reverb/mw_reverb.lua | 34 |
| SV | Entity:EmitSound | lua/zippygoremod3/dismemberment.lua | 28 |
| SV | Entity:FireBullets | lua/arccw/shared/sh_penetration.lua | 25 |
| CL | Entity:EmitSound | lua/weapons/mg_base/modules/shared/tasks/task_primaryfire.lua | 17 |
| CL | Entity:FireBullets | lua/weapons/mg_base/modules/shared/sh_primaryattack_behaviour.lua | 17 |
| CL | CSoundPatch:Stop | lua/entities/vfire_cluster/shared.lua | 17 |
| SV | Entity:EmitSound | lua/weapons/mg_base/modules/shared/sh_trigger_behavior.lua | 10 |
| SV | Entity:EmitSound | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 9 |
| SV | Entity:EmitStepSound | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 6 |
| CL | Entity:EmitSound | lua/weapons/mg_base/modules/shared/sh_trigger_behavior.lua | 5 |
| CL | surface.PlaySound | gamemodes/sandbox/gamemode/cl_hints.lua | 3 |
| SV | EmitSound | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 3 |
| SV | Entity:StopSound | lua/entities/hazmat_suit.lua | 2 |
| SV | Entity:StopSound | lua/autorun/server/hb_main.lua | 2 |
| CL | CreateSound | lua/gweather/functions/functions.lua | 2 |
| CL | CSoundPatch:SetSoundLevel | lua/gweather/functions/functions.lua | 2 |
| CL | CSoundPatch:PlayEx | lua/gweather/functions/functions.lua | 2 |
| CL | CreateSound | lua/autorun/gwater2_init.lua | 2 |
| CL | CreateSound | lua/autorun/client/cl_vrnvgs.lua | 2 |
| SV | sound.Play | lua/arccw/shared/sh_penetration.lua | 2 |
| SV | sound.Play | addons/pbs_audit/lua/pbs_audit/sv_scenarios.lua | 1 |

## Console cross-check (heuristic)
Sound files named in console.log: 0. Not seen by any audit route: 0. These are candidates for "possibly missed", not proof.
