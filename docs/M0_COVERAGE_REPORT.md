# M0 coverage audit: results

2026-10-11. Three audit passes with the observer-only `pbs_audit` addon on the 64-bit client
(build 2026.09.22), as a 2-slot listen server on gm_construct. Raw numbers per pass are in
`reports/M0_m0_run1.md` (no workshop addons), `reports/M0_m0_run2.md` (444 addons, partial
detail) and **`reports/M0_m0_run3.md` (444 addons, full detail; the main source here)**.

## Summary

- **The hook sees almost every 3D sound.** Pass 3 logged 11,157 `EntityEmitSound` events
  across NPC fights, weapons from every installed base, explosions, impacts, footsteps,
  loops and speech. Every Lua sound call that reached the engine also fired the hook.
- **Your addon set changes how hooks are dispatched.** ULX's ULib replaces GMod's hook
  library, and the engine calls ULib's `Call` directly. Wrapping `hook.Call` therefore
  sees nothing with your addons, and PBS must hook in through ULib's priority levels
  instead (see "Consequences").
- **Stops never reach the hook.** Zero `SND_STOP` events in any pass, even though sounds
  were stopped, faded and their entities removed. PBS has to catch stops through Lua
  wrappers and entity removal.
- **Looping sounds flood the hook with updates.** vFire's fire loops send up to 90
  volume/pitch updates per second each, client-side. The relay must coalesce them.
- **The network load is small.** With 12 rebels against 12 Combine and an explosion every
  0.3 s, the estimated relay traffic peaked at 172 bytes and 9 events in one tick for the
  busiest client (p99: 104 bytes, 5 events). The plan's budget is 1,000 bytes and 48 events.
- **Your own shots can be left out of the relay.** For the host's weapons, almost every
  server event carried the shooter as `GetPredictionPlayer()` (e.g. ArcCW AK-47: 27 of 28,
  MW Base AK-47: 32 of 32). 203 of 211 client/server pairs of the same sound were
  excludable this way.
- **The game crashed once at a map change** (pass 2, during `changelevel` with 444 addons;
  the crash report shows no Lua code running). Your PC has older crash reports (Oct 7 and 8)
  too. The M1 test repeats map changes 20 times to see whether this is reproducible.

## Hypotheses from the plan (Part C)

| ID | Hypothesis | Status after M0 | Evidence |
|---|---|---|---|
| H-02 | How the 64-bit client is picked in Steam | **Answered**: Steam launches `bin\win64\gmod.exe` directly with `-applaunch 4000`, no dialog on your PC | run-audit output, passes 2–3 |
| H-03 | Server hook fires for NPC speech, sentences, impacts, explosions, `sound.Play`, `EmitSound(pos)`, `EmitStepSound` | **Verified** for all of these. Sentences arrive with `SoundName = "invalid.wav"` and the sentence name in `OriginalSoundName` | pass 3: 77 sentence events, `sound.Play` 297/297, `EmitStepSound` 6/6 |
| H-04 | Client hook fires for predicted shots and client effects | **Verified**: host shots appear client-side with `IsFirstTimePredicted() = true`; bullet impacts, shell casings and NPC footsteps are client-side events | pass 3 weapons table |
| H-05 | `CSoundPatch` lifecycle is invisible to the hook | **Partly false**: `Play`/`PlayEx` fire the hook, and volume/pitch envelopes fire it with `SND_CHANGE_VOL/PITCH` every tick. `Stop`, `FadeOut`'s end and `StopSound` never do | passes 1 and 3 |
| H-06 | The hook runs synchronously inside Lua sound calls | **Verified**: `Entity:EmitSound` 407/407, `sound.Play` 297/297, `EmitSound` 3/3 server-side | pass 3 |
| H-07 | `GetPredictionPlayer()` identifies the excluded shooter | **Verified** for HL2, ArcCW, MW Base and M9K weapons (a few non-predicted extras, like ammo pickup sounds, have no prediction player) | pass 3 weapons table |
| H-08 | `snd_show` / `snd_showstart` usable as a cross-check | **Not verified**: `+snd_showstart 1` produced no console output. To retry from Lua after load | pass 3 console.log |
| H-11 | Engine-side stops never reach Lua | **Verified** (zero stop events, including entities removed while their loop played) | passes 1–3 |
| H-12 | Planned traffic doesn't stall clients | **Estimate well under budget**; real traffic is tested in M3 | pass 3 network table |
| H-13 | Suppressing NPC speech breaks lip sync | **Baseline recorded**: with vanilla playback a citizen's scene moved 25 face controllers. Suppression test is in M3 | pass 3 lifecycle |
| H-17 | `file.Open(..., "GAME")` reads assets fast enough | **Not tested yet** (M2/M4) | — |
| H-26 (new) | A `hook.Call` wrapper sees engine-dispatched hooks | **False with ULib** (dispatcher is `lua/ulib/shared/hook.lua:98`); true without it (pass 1) | passes 1–3 |
| H-27 (new) | ULib priorities give PBS first look and the ability to suppress | **Partly verified**: a `HOOK_MONITOR_HIGH` observer saw every event first. Suppression needs `HOOK_HIGH` (monitor returns are ignored by ULib) | pass 3, ULib source |

## Which addons use which routes (pass 3)

| Addon | Routes seen | Notes for PBS |
|---|---|---|
| ArcCW (MW2 pack) | `Entity:EmitSound` (sh_util), `sound.Play` for shell effects, `FireBullets` + penetration | `^` distance-variant shots; predicted |
| MW Base | `Entity:EmitSound` from `mw_reverb.lua` (its own "Atmo/Reflection ... Outside" layers), primary-fire task, viewmodel events | Has its **own reverb module**; needs the same treatment as ARC9's indoor logic |
| M9K | `Entity:EmitSound` and `sound.Play` from `bobs_gun_base` | near-miss "whizz" sounds come from the server |
| ARC9 | no spawnable ARC9 weapons were found by the scenario (base only, or weapons not marked spawnable) | to check in M6 |
| vFire | client `CreateSound`/`PlayEx`/`ChangeVolume`/`ChangePitch` loops; a hook that suppresses default ignite sounds (25 times) | change floods (50–90/s per fire); the only hook that returned a value |
| Zippy's gore/blood mods | `sound.Play` (211 calls), `EmitSound` on gibs | many short server sounds |
| gweather | `CSoundPatch:ChangeVolume` ~12,000 extra calls | per-frame control calls |
| Night-vision addon (`cl_vrnvgs.lua`) | `StopSound` ~70,000 and `FadeOut` ~35,000 extra calls | per-frame no-op stops; PBS wrappers must early-out cheaply |
| GWater2 | `CSoundPatch:Stop` ~4,750 extra calls | per-frame control calls |
| Explosive bases (GB5, HBOMBS, …) | not exercised (the stress scene used `env_explosion`) | needs their bombs spawned; scheduled for M6 |

## Other findings

- **Custom channels.** Addons use channels above 136 (`CHAN_USER_BASE`): 139, 146, 137, 144,
  178 and others. Channel replacement rules must treat each number separately.
- **Sound characters in use:** `^` 1,253 times (distance variants), `)` 183, `*` 37.
- **Entity indexes were not reused immediately** after removal (84 → 106), so the planned
  generation counter is a safety net, not a hot path.
- **Captions** could not be tested: Lua can't switch `closecaption` on (blocked command), and
  yours is off.
- **Pre-existing addon errors at load** (not caused by PBS): El Gato and John Cena player
  models, GB5 and HBOMBS help hooks, M9K Specialties language strings.
- **Baseline audio settings** on your client: `windows_speaker_config 7`,
  `snd_surround_speakers 7` (7.1), `dsp_enhance_stereo 0`. The plan's A/B baseline needs
  Headphones + High quality + Stereo Enhancements.

## Consequences for the next milestones

1. **Hook registration (M3).** Use ULib's `HOOK_HIGH` when `hook.GetULibTable` exists, so
   PBS runs before normal-priority hooks and can still return `false`. Without ULib, the
   standard library's order is undefined; the audit saw no other hook returning a value
   except vFire's ignite suppression, so the risk is low but must be reported per addon.
2. **Stops (M3).** Track stops through `Entity:StopSound`, `CSoundPatch:Stop`/`FadeOut`
   wrappers and `EntityRemoved`; give loops a bounded lifetime as planned.
3. **Changes (M3).** Coalesce `SND_CHANGE_VOL/PITCH` per instance (≤10/s on the network,
   applied smoothly client-side). Client-only loops like vFire's stay local.
4. **Cheap wrappers (M3).** Some addons call stop/fade functions every frame; PBS's
   wrappers must return immediately when the sound isn't one PBS is playing.
5. **Sentences stay vanilla** until the M3 speech decision (the hook gives no usable file).
6. **Weapon bases with their own reverb** (MW Base `mw_reverb`, ARC9 indoor mix) get
   adapters in M6.

## What was not covered

- ARC9 weapons and the explosive bases' own sound systems (GB5, HBOMBS, Nuke Pack 4,
  GWarheads, GMissiles): need targeted scenarios in M6.
- Sounds sent to one player by a recipient filter were only checked with one client.
  A second client (`-multirun`) is needed to confirm the audience rules (H-09).
- `snd_showstart` cross-check (H-08) and captions.
