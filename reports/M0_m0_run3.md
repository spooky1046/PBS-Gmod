# M0 coverage audit: m0_run3

Generated 2026-10-11T18:16:26.146Z from 2 log files, 26481 records.

## Run
| realm | map | arch | os | branch | gmod | addons | singleplayer |
|---|---|---|---|---|---|---|---|
| SV | gm_construct | x64 | Windows | x86-64 | 2026.09.22 | 444 | false |
| CL | gm_construct | x64 | Windows | x86-64 | 2026.09.22 | 444 | false |

Client audio settings: `{"snd_surround_speakers":"7","dsp_enhance_stereo":"0","cc_subtitles":"0","closecaption":"0","snd_mute_losefocus":"1","volume":"1","windows_speaker_config":"7","snd_pitchquality":"1"}`

Scenarios run: idle, soundplay, csoundpatch, steps, speech, impacts, explosions, combine, footsteps, weapons_local, weapons_bot, stress, idle

## H-26: hook.Call wrapper sees engine-dispatched events
EntityEmitSound events seen by the wrapper: 0 (plain observer hook also ran for 0). Events only the plain observer saw (wrapper bypassed): 11175. Events where the observer did not run because another hook returned first: 0.

Hook dispatcher seen by the observer: SV EntityEmitSound from lua/ulib/shared/hook.lua:98 (ULib: true); CL EntityEmitSound from lua/ulib/shared/hook.lua:98 (ULib: true)
Observer registration: SV ulib=false, SV ulib=true, CL ulib=false, CL ulib=true

## Events per route
| realm | layer | route | count |
|---|---|---|---|
| SV | hook | EntityEmitSound | 2867 |
| SV | hook | PlayerFootstep | 9 |
| SV | wrapper | Entity:EmitSound | 407 |
| SV | wrapper | Entity:FireBullets | 316 |
| SV | wrapper | sound.Play | 297 |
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
| CL | hook | EntityEmitSound | 8290 |
| CL | hook | PlayerFootstep | 9 |
| CL | wrapper | Entity:EmitSound | 332 |
| CL | wrapper | sound.Play | 278 |
| CL | wrapper | Entity:FireBullets | 147 |
| CL | wrapper | CSoundPatch:ChangeVolume | 95 |
| CL | wrapper | CSoundPatch:Stop | 76 |
| CL | wrapper | CreateSound | 68 |
| CL | wrapper | CSoundPatch:PlayEx | 64 |
| CL | wrapper | CSoundPatch:SetSoundLevel | 52 |
| CL | wrapper | Entity:StopSound | 50 |
| CL | wrapper | CSoundPatch:FadeOut | 50 |
| CL | wrapper | CSoundPatch:ChangePitch | 45 |
| CL | wrapper | surface.PlaySound | 3 |

## H-06: hook events inside wrapped Lua calls
A wrapped call followed by an `EntityEmitSound` event carrying its context id means the hook fired synchronously inside it, so a wrapper can attach the explicit filter.
| realm | wrapped route | calls | hook fired inside | explicit filter |
|---|---|---|---|---|
| SV | Entity:StopSound | 5 | 0 | 0 |
| SV | sound.Play | 297 | 297 | 0 |
| SV | EmitSound | 3 | 3 | 1 |
| SV | Entity:EmitSound | 407 | 407 | 1 |
| SV | CreateSound | 1 | 0 | 0 |
| SV | CSoundPatch:Play | 1 | 1 | 0 |
| SV | CSoundPatch:ChangeVolume | 1 | 0 | 0 |
| SV | CSoundPatch:ChangePitch | 1 | 0 | 0 |
| SV | CSoundPatch:FadeOut | 1 | 0 | 0 |
| SV | CSoundPatch:PlayEx | 1 | 1 | 0 |
| SV | Entity:EmitStepSound | 6 | 6 | 0 |
| SV | Entity:PlayScene | 1 | 0 | 0 |
| SV | NPC:PlaySentence | 1 | 1 | 0 |
| SV | EmitSentence | 1 | 1 | 0 |
| SV | Entity:FireBullets | 316 | 0 | 0 |
| SV | util.Effect | 1 | 0 | 0 |
| CL | CreateSound | 68 | 0 | 0 |
| CL | CSoundPatch:SetSoundLevel | 52 | 0 | 0 |
| CL | CSoundPatch:PlayEx | 64 | 64 | 0 |
| CL | CSoundPatch:ChangeVolume | 95 | 0 | 0 |
| CL | CSoundPatch:Stop | 76 | 0 | 0 |
| CL | Entity:StopSound | 50 | 0 | 0 |
| CL | CSoundPatch:FadeOut | 50 | 0 | 0 |
| CL | surface.PlaySound | 3 | 0 | 0 |
| CL | CSoundPatch:ChangePitch | 45 | 0 | 0 |
| CL | sound.Play | 278 | 278 | 0 |
| CL | Entity:EmitSound | 332 | 332 | 0 |
| CL | Entity:FireBullets | 147 | 16 | 0 |

## Hook events with no wrapped Lua call (engine-originated or unwrapped path)
| realm | scenario | sound (original name) | entity class | channel | count |
|---|---|---|---|---|---|

## Per scenario
| scenario | SV hook events | CL hook events | wrapped calls | routes |
|---|---|---|---|---|
| idle | 0 | 0 | 0 |  |
| soundplay | 10 | 0 | 11 | EntityEmitSound:10 |
| csoundpatch | 208 | 0 | 10 | EntityEmitSound:208 |
| steps | 6 | 6 | 6 | EntityEmitSound:12 |
| speech | 3 | 0 | 3 | EntityEmitSound:3 |
| impacts | 14 | 5 | 1 | EntityEmitSound:19 |
| explosions | 10 | 543 | 10 | EntityEmitSound:553 |
| combine | 151 | 689 | 41 | EntityEmitSound:840 |
| footsteps | 19 | 351 | 2 | EntityEmitSound:352, PlayerFootstep:18 |
| weapons_local | 212 | 1067 | 767 | EntityEmitSound:1279 |
| weapons_bot | 290 | 421 | 490 | EntityEmitSound:711 |
| stress | 1846 | 3967 | 643 | EntityEmitSound:5813 |
| idle | 52 | 494 | 63 | EntityEmitSound:546 |

## Weapons
Window = from the weapon's marker to the next marker or the end of the scenario. `CL ftp` = client events marked first-time-predicted. `SV pp` = server events with a prediction player set (that player would be left out of a relay).
| shooter | base | class | SV events | SV pp | CL events | CL ftp | sounds |
|---|---|---|---|---|---|---|---|
| host | hl2 | weapon_pistol | 3 | 3 | 10 | 6 | Weapon_Pistol.Single, dirt.bulletimpact, ambient/fire/mtov_flame2.wav, player/pl_shell2.wav |
| host | hl2 | weapon_smg1 | 16 | 16 | 65 | 32 | Weapon_SMG1.Single, player/pl_shell1.wav, player/pl_shell3.wav, ambient/fire/mtov_flame2.wav |
| host | hl2 | weapon_ar2 | 12 | 12 | 42 | 24 | Weapon_AR2.Single, player/pl_shell2.wav, player/pl_shell3.wav, player/pl_shell1.wav |
| host | hl2 | weapon_shotgun | 4 | 4 | 23 | 18 | Weapon_Shotgun.Single, Weapon_Shotgun.Special1, ambient/fire/mtov_flame2.wav, dirt.bulletimpact |
| host | hl2 | weapon_357 | 2 | 2 | 8 | 4 | Weapon_357.Single, weapons/fx/tink/shotgun_shell2.wav, weapons/fx/tink/shotgun_shell1.wav, dirt.bulletimpact |
| host | arccw | arccw_mw2_aa12 | 10 | 9 | 41 | 25 | BaseCombatCharacter.AmmoPickup, MW2Common.Deploy, weapons/fesiugmw2/fire/shot_aa12.wav, dirt.bulletimpact |
| host | arccw | arccw_mw2_acr | 35 | 34 | 75 | 34 | BaseCombatCharacter.AmmoPickup, weapons/fesiugmw2/foley/wpfoly_masada_reload_lift_v1.wav, weapons/fesiugmw2/foley/wpfoly_masada_reload_chamber_v1.wav, weapons/fesiugmw2/fire/acr.wav |
| host | arccw | arccw_mw2_ak47 | 28 | 27 | 63 | 27 | BaseCombatCharacter.AmmoPickup, weapons/fesiugmw2/foley/wpfoly_ak47_reload_chamber_v4.wav, weapons/fesiugmw2/fire/ak47.wav, weapons/fesiugmw2/mechanism/weap_mech_layer_c5.wav |
| host | mwbase | mg_357 | 4 | 4 | 14 | 4 | wfoly_plr_pi_cpapa_charge_in_01, Atmo_Pistol_Mag.Outside, Reflection_Pistol.Outside, weap_cpapa_fire_plr |
| host | mwbase | mg_aalpha12 | 20 | 20 | 71 | 20 | mw19.aalpha12.fire.first, Atmo_Sniper.Outside, Reflection_Shotgun.Outside, mw19.aalpha12.fire |
| host | mwbase | mg_akilo47 | 32 | 32 | 57 | 32 | mw19.akilo47.fire.first, Atmo_AR.Outside, Reflection_AR.Outside, mw19.akilo47.fire |
| host | m9k | m9k_1887winchester | 2 | 1 | 3 | 1 | BaseCombatCharacter.AmmoPickup, 1887winch.Single, MW_Casings.556.grass |
| host | m9k | m9k_1897winchester | 2 | 1 | 2 | 1 | BaseCombatCharacter.AmmoPickup, Trench_97.Single, Trench_07.Pump |
| host | m9k | m9k_acr | 17 | 16 | 22 | 16 | BaseCombatCharacter.AmmoPickup, Masada.Single, Masada.Cloth2, weapons/fx/tink/shotgun_shell2.wav |
| host | m9k_shotty | m9k_1887winchester | 2 | 1 | 9 | 1 | BaseCombatCharacter.AmmoPickup, 1887winch.Single, player/pl_shell1.wav, player/pl_shell3.wav |
| host | m9k_shotty | m9k_1897winchester | 2 | 1 | 6 | 1 | BaseCombatCharacter.AmmoPickup, Trench_97.Single, Trench_07.Pump, ambient/fire/mtov_flame2.wav |
| host | m9k_shotty | m9k_browningauto5 | 2 | 1 | 5 | 1 | BaseCombatCharacter.AmmoPickup, Weapon_a5.Single, Weapon_a5.Draw, Weapon_a5.back |
| host | m9k_scoped | m9k_auga3 | 15 | 14 | 22 | 14 | BaseCombatCharacter.AmmoPickup, aug_a3.Single, Weap_auga3.boltslap, ambient/fire/mtov_flame2.wav |
| host | m9k_scoped | m9k_aw50 | 2 | 1 | 28 | 1 | BaseCombatCharacter.AmmoPickup, Weaponaw50.Single, player/pl_shell2.wav, player/pl_shell3.wav |
| host | m9k_scoped | m9k_barret_m82 | 2 | 1 | 501 | 1 | BaseCombatCharacter.AmmoPickup, BarretM82.Single, ambient/fire/firebig.wav, player/pl_shell2.wav |
| bot | hl2 | weapon_pistol | 3 | 3 | 8 | 0 | Weapon_Pistol.Single, dirt.bulletimpact, player/pl_shell3.wav, player/pl_shell2.wav |
| bot | hl2 | weapon_smg1 | 16 | 16 | 46 | 0 | Weapon_SMG1.Single, player/pl_shell2.wav, player/pl_shell1.wav, dirt.bulletimpact |
| bot | hl2 | weapon_ar2 | 12 | 12 | 30 | 0 | Weapon_AR2.Single, player/pl_shell3.wav, player/pl_shell2.wav, player/pl_shell1.wav |
| bot | hl2 | weapon_shotgun | 4 | 4 | 21 | 0 | Weapon_Shotgun.Single, Weapon_Shotgun.Special1, dirt.bulletimpact, weapons/fx/tink/shotgun_shell1.wav |
| bot | hl2 | weapon_357 | 2 | 2 | 2 | 0 | Weapon_357.Single, dirt.bulletimpact |
| bot | arccw | arccw_mw2_aa12 | 10 | 9 | 82 | 0 | BaseCombatCharacter.AmmoPickup, MW2Common.Deploy, weapons/fesiugmw2/fire/shot_aa12.wav, dirt.bulletimpact |
| bot | arccw | arccw_mw2_acr | 33 | 32 | 56 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fesiugmw2/foley/wpfoly_masada_reload_lift_v1.wav, weapons/fesiugmw2/foley/wpfoly_masada_reload_chamber_v1.wav, weapons/fesiugmw2/fire/acr.wav |
| bot | arccw | arccw_mw2_ak47 | 22 | 21 | 23 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fesiugmw2/foley/wpfoly_ak47_reload_chamber_v4.wav, weapons/arccw/ricochet05.wav, weapons/fesiugmw2/fire/ak47.wav |
| bot | mwbase | mg_357 | 4 | 4 | 5 | 0 | wfoly_plr_pi_cpapa_charge_in_01, Atmo_Pistol_Mag.Outside, Reflection_Pistol.Outside, weap_cpapa_fire_plr |
| bot | mwbase | mg_aalpha12 | 17 | 17 | 29 | 0 | mw19.aalpha12.fire.first, Atmo_Sniper.Outside, Reflection_Shotgun.Outside, mw19.aalpha12.fire |
| bot | mwbase | mg_akilo47 | 38 | 38 | 34 | 0 | mw19.akilo47.fire.first, Atmo_AR.Outside, Reflection_AR.Outside, mw19.akilo47.fire |
| bot | m9k | m9k_1887winchester | 12 | 11 | 12 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR13.wav, weapons/fx/nearmiss/bulletLtoR09.wav, weapons/fx/nearmiss/bulletLtoR07.wav |
| bot | m9k | m9k_1897winchester | 13 | 12 | 11 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR13.wav, weapons/fx/nearmiss/bulletLtoR04.wav, weapons/fx/nearmiss/bulletLtoR03.wav |
| bot | m9k | m9k_acr | 33 | 32 | 16 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR13.wav, Masada.Single, weapons/fx/nearmiss/bulletLtoR14.wav |
| bot | m9k_shotty | m9k_1887winchester | 12 | 11 | 10 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR10.wav, weapons/fx/nearmiss/bulletLtoR03.wav, weapons/fx/nearmiss/bulletLtoR04.wav |
| bot | m9k_shotty | m9k_1897winchester | 13 | 12 | 11 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR06.wav, weapons/fx/nearmiss/bulletLtoR13.wav, weapons/fx/nearmiss/bulletLtoR14.wav |
| bot | m9k_shotty | m9k_browningauto5 | 11 | 10 | 9 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR09.wav, weapons/fx/nearmiss/bulletLtoR13.wav, weapons/fx/nearmiss/bulletLtoR04.wav |
| bot | m9k_scoped | m9k_auga3 | 29 | 28 | 14 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR09.wav, aug_a3.Single, weapons/fx/nearmiss/bulletLtoR14.wav |
| bot | m9k_scoped | m9k_aw50 | 3 | 2 | 1 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR14.wav, Weaponaw50.Single, dirt.bulletimpact |
| bot | m9k_scoped | m9k_barret_m82 | 3 | 2 | 1 | 0 | BaseCombatCharacter.AmmoPickup, weapons/fx/nearmiss/bulletLtoR09.wav, BarretM82.Single, dirt.bulletimpact |

## Hook ordering (shadowed events)
Events where some hook returned a value: 25 of 11157. Any hook after it (and the gamemode function) did not run. A PBS hook in that position would have missed these events, and a PBS `false` would hide events from the rest.
| realm | returned by | value | count |
|---|---|---|---|
| SV | vFireSuppressDefaultIngiteSound | returned | 25 |

## Starts, changes and stops
| realm | starts | changes (SND_CHANGE_VOL/PITCH) | stops (SND_STOP/STOP_LOOPING) |
|---|---|---|---|
| SV | 2177 | 690 | 0 |
| CL | 2893 | 5397 | 0 |

Busiest change streams (a relay must coalesce these):
| realm | entity | sound | change events | per second |
|---|---|---|---|---|
| CL | 157 | ambient/fire/fire_small_loop2.wav | 1583 | 75.3 |
| CL | 785 | ambient/fire/fire_med_loop1.wav | 1020 | 74.8 |
| CL | 163 | ambient/fire/firebig.wav | 521 | 6.9 |
| CL | 369 | ambient/fire/firebig.wav | 510 | 56.2 |
| CL | 601 | ambient/fire/fire_big_loop1.wav | 474 | 49.4 |
| CL | 486 | ambient/fire/fire_small1.wav | 403 | 44.7 |
| CL | 626 | ambient/fire/firebig.wav | 266 | 88.9 |
| CL | 855 | ambient/fire/firebig.wav | 210 | 70.2 |
| SV | 84 | vehicles/v8/v8_idle_loop1.wav | 205 | 41.5 |
| CL | 381 | ambient/fire/fire_small_loop2.wav | 192 | 54.1 |
| CL | 630 | ambient/fire/fire_med_loop1.wav | 60 | 69.4 |
| SV | 805 | physics/body/body_medium_scrape_smooth_loop1.wav | 55 | 6.2 |
| CL | -1 | physics/metal/metal_box_scrape_rough_loop1.wav | 32 | 12.2 |
| SV | 176 | physics/body/body_medium_scrape_smooth_loop1.wav | 30 | 13.4 |
| SV | 154 | physics/metal/soda_can_scrape_rough_loop1.wav | 25 | 5.0 |

## Duplicates (start events only)
Same entity and sound within 50 ms, server: 40; client: 57 (client re-prediction shows up here).
Client hook events where IsFirstTimePredicted() was false: 8018.
Client and server both saw the same entity and sound within 200 ms: 211. Of those, the server event had a prediction player set (excludable): 203.

## Sound names
Unresolved (neither soundscript nor file): 77
| sound | count |
|---|---|
| COMBINE_PAIN2 | 15 |
| COMBINE_PAIN0 | 15 |
| COMBINE_PAIN1 | 15 |
| COMBINE_DIE1 | 4 |
| COMBINE_TAUNT1 | 3 |
| COMBINE_TAUNT0 | 3 |
| COMBINE_DIE0 | 3 |
| COMBINE_DIE2 | 3 |
| METROPOLICE_PAIN0 | 2 |
| METROPOLICE_PAIN_LIGHT0 | 2 |
| COMBINE_TAUNT2 | 2 |
| COMBINE_COVER1 | 2 |
| COMBINE_COVER2 | 2 |
| METROPOLICE_PAIN2 | 1 |
| METROPOLICE_PAIN1 | 1 |
| METROPOLICE_PAIN_HEAVY2 | 1 |
| METROPOLICE_DIE1 | 1 |
| COMBINE_COVER0 | 1 |
| COMBINE_COVER3 | 1 |

Sound characters seen: `^` 1253, `)` 183, `*` 37

Channels seen (hook events): 0: 7556, 1: 1279, 6: 1168, 4: 552, 2: 170, 139: 116, 146: 113, 3: 65, 137: 52, 144: 32, 178: 20, 145: 7, 143: 6, 179: 5, 151: 4, 180: 4, 147: 3, 150: 2, 149: 2, 152: 1

## Lifecycle
| realm | what | count |
|---|---|---|
| CL | removed | 119 |
| SV | removed | 79 |
| CL | flex | 2 |
| SV | index_reuse | 1 |
| CL | screenshot | 1 |
| SV | playsentence_result | 1 |

Lip sync samples (flex controllers that moved more than 0.05 while speaking):
| label | samples | moving flexes | max range |
|---|---|---|---|
| scene_hi01 | 401 | 25 | 9.718 |
| sentence | 311 | 0 | 0 |

NPC voice events (CHAN_VOICE / CHAN_VOICE2):
| realm | kind | count |
|---|---|---|
| SV | sentence (SoundName invalid.wav, sentence name in OriginalSoundName) | 77 |
| SV | soundscript | 44 |
| SV | streamed voice line (*) | 37 |
| CL | soundscript | 12 |

Captions emitted on the client: 0 (only counted when the player's own closecaption setting is on).

Entity index reuse test: removed 84, next spawn got 106 (not reused).

NPC:PlaySentence returned 473.

## Network estimate (nothing was sent)
Budget from the plan: 1,000 bytes and 48 events per tick per client. Only ticks with at least one event are counted.
| client | ticks with events | bytes p50 | p99 | max | events p99 | max | stress bytes p99 | stress max | stress events max | registration bytes |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | 1190 | 24 | 104 | 172 | 5 | 9 | 104 | 172 | 9 | 4770 |
| 2 | 12 | 24 | 24 | 24 | 1 | 1 | 0 | 0 | 0 | 24 |

Server events by relay decision: yes: 2019, speech: 158

## Callers of wrapped functions
| realm | route | caller file | count |
|---|---|---|---|
| SV | sound.Play | lua/zippy_realistic_blood/damage.lua | 211 |
| SV | Entity:FireBullets | lua/weapons/arccw_base/sh_firing.lua | 181 |
| CL | sound.Play | lua/entities/vfire/shared.lua | 179 |
| SV | Entity:EmitSound | lua/weapons/arccw_base/sh_util.lua | 130 |
| CL | Entity:FireBullets | lua/weapons/arccw_base/sh_firing.lua | 93 |
| SV | sound.Play | lua/weapons/bobs_gun_base/shared.lua | 83 |
| SV | Entity:FireBullets | lua/weapons/bobs_gun_base/shared.lua | 74 |
| SV | Entity:EmitSound | lua/weapons/bobs_gun_base/shared.lua | 74 |
| CL | Entity:EmitSound | lua/weapons/arccw_base/sh_util.lua | 70 |
| CL | Entity:EmitSound | lua/entities/mg_viewmodel/client/cl_events.lua | 70 |
| SV | Entity:EmitSound | lua/weapons/mg_base/modules/reverb/mw_reverb.lua | 70 |
| CL | Entity:EmitSound | lua/effects/mwb_shelleject.lua | 64 |
| CL | CreateSound | lua/entities/vfire_cluster/shared.lua | 62 |
| CL | CSoundPatch:PlayEx | lua/entities/vfire_cluster/shared.lua | 62 |
| CL | sound.Play | lua/effects/arccw_shelleffect.lua | 61 |
| SV | Entity:EmitSound | lua/entities/zippygoremod3_gib.lua | 53 |
| CL | CSoundPatch:ChangeVolume | lua/gweather/functions/atmosphere/atmosphere.lua | 50 |
| CL | CSoundPatch:Stop | lua/autorun/gwater2_init.lua | 50 |
| CL | Entity:StopSound | lua/autorun/client/cl_vrnvgs.lua | 50 |
| CL | CSoundPatch:FadeOut | lua/autorun/client/cl_vrnvgs.lua | 50 |
| CL | CSoundPatch:SetSoundLevel | lua/entities/vfire_cluster/shared.lua | 50 |
| CL | CSoundPatch:ChangeVolume | lua/entities/vfire_cluster/shared.lua | 45 |
| CL | CSoundPatch:ChangePitch | lua/entities/vfire_cluster/shared.lua | 45 |
| CL | sound.Play | lua/effects/ceiling_droplets.lua | 38 |
| CL | Entity:FireBullets | lua/weapons/bobs_gun_base/shared.lua | 37 |
| CL | Entity:EmitSound | lua/weapons/bobs_gun_base/shared.lua | 37 |
| SV | Entity:EmitSound | lua/weapons/mg_base/modules/shared/tasks/task_primaryfire.lua | 35 |
| SV | Entity:FireBullets | lua/weapons/mg_base/modules/shared/sh_primaryattack_behaviour.lua | 35 |
| CL | Entity:EmitSound | lua/autorun/combinelight.lua | 35 |
| CL | Entity:EmitSound | lua/weapons/mg_base/modules/reverb/mw_reverb.lua | 34 |
| CL | CSoundPatch:Stop | lua/entities/vfire_cluster/shared.lua | 26 |
| SV | Entity:EmitSound | lua/zippygoremod3/dismemberment.lua | 26 |
| SV | Entity:FireBullets | lua/arccw/shared/sh_penetration.lua | 25 |
| CL | Entity:EmitSound | lua/weapons/mg_base/modules/shared/tasks/task_primaryfire.lua | 17 |
| CL | Entity:FireBullets | lua/weapons/mg_base/modules/shared/sh_primaryattack_behaviour.lua | 17 |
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

## High-frequency control calls (counted after the first 50 per caller)
| realm | route | caller file | extra calls |
|---|---|---|---|
| CL | Entity:StopSound | lua/autorun/client/cl_vrnvgs.lua | 69650 |
| CL | CSoundPatch:FadeOut | lua/autorun/client/cl_vrnvgs.lua | 34800 |
| CL | CSoundPatch:ChangeVolume | lua/gweather/functions/atmosphere/atmosphere.lua | 11948 |
| CL | CSoundPatch:Stop | lua/autorun/gwater2_init.lua | 4750 |
| CL | CSoundPatch:SetSoundLevel | lua/entities/vfire_cluster/shared.lua | 12 |

## Console cross-check (heuristic)
Sound files named in console.log: 0. Not seen by any audit route: 0. These are candidates for "possibly missed", not proof.
