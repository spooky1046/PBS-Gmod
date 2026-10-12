# Test drop 6: settings window, heavier impacts, echo, water, vehicles, ear ringing, installer

2026-10-12. Module and addon 0.6.0-m6 (the first part of M6). Offline tests: `pbs_tests.exe`
(133 checks, 0 failed). In-game tests: `pbs/tests/*_drop6_test.lua`; raw data in
`reports/raw/drop6_*`, on gm_construct with your 444 addons.

## From your test drop 5 feedback

- **Settings window on F10** (`pbs_menu` too, and Utilities > Physically Based Sound in the
  spawn menu). Five tabs: Sound (on/off, quality preset, strength sliders, direction), Features,
  Quality, Map, Keys & debug. The key can be changed in the window. F10 is also the game's
  console key: when one press opens both, PBS closes the console again (hypothesis: works from
  what the game reports; please confirm it doesn't flicker on your PC).
  In game: the window opened with its 5 tabs; choosing Low set every quality value and showed
  as Low, choosing High put them back.
- **Metal and heavy impacts are louder, ring longer and sound weightier.** On top of the
  energy rule from drop 5: metal hits get 4 dB more level, heavy objects up to 4 dB more (4 dB
  per tenfold mass above 25 kg). Up close, hard and metal hits are up to 5 dB louder. Heavy
  objects get more low end (up to +7 dB below 200 Hz), metal gets sharper (+3 to +5 dB above
  3.5 kHz), and hard, heavy and metal hits feed the reverb up to 9 dB more, so the tail is heard
  longer. In game: a 250 kg fridge at 86 km/h went out at level 110 (vanilla 75), +7 dB low,
  +5 dB high, 9 dB more reverb; a 30 kg barrel at level 97; a wooden crate at 86 with almost
  no tone change.
- **PBS's echo no longer stacks on sounds that have echo recorded in.** When a sound file is
  decoded, PBS measures whether it has a room or distant echo baked into its tail. Those sounds
  feed PBS's reverb less, up to 16 dB less. Not for impacts (metal ringing is the object) or
  speech. Of 572 weapon sound files from your addons, 110 read as clearly wet: most M9K guns,
  the MW Base "atmo" and "reflection" layers, many ArcCW MW2 shots. HL2's shotgun reads as wet,
  its pistol and 357 as partly wet, the SMG1 and explosions as dry. `pbs_reverb_recorded 0` turns this off.
- **Reverb 3 dB lower by default.** `pbs_reverb_level` 1 is now 3 dB under the physical level;
  the "Reverb and echo" slider in the window goes from 0 to 2.
- **Stronger left/right and above/below** (your M2 request): two sliders. Left/right makes a
  sound to the side up to 9 dB quieter in the far ear; above/below makes sounds above brighter
  and below duller (up to 6 dB above 3.5 kHz). Offline: +9.0 dB more one-sided at full, a sound
  ahead unchanged; above +3.8 dB brighter, below 3.1 dB duller.

## Next M6 items done in this drop

- **Under water** (plan A10): the map's water brushes are known from M4. Sound crossing the
  surface loses about 30 dB and most highs; under water, sound in the water is only a little
  muffled, and the room reverb mostly stops. Offline: 33 dB and 28 dB across the surface, 5 dB
  in the water. In game (eyes put under the water on gm_construct): PBS said under water exactly when the game did, and not after coming out.
- **Closed vehicles**: inside a car or tank, sound from outside is up to 8 dB quieter and muffled
  above 1.5 kHz (`pbs_vehicle_muffle`, default 0.7). Seats, the HL2 buggy and airboat, bikes,
  quads and boats count as open, and so does a third-person camera. Which vehicles count as
  closed is a guess from their class and model names (hypothesis to check in play). The
  vehicle's own sounds are never muffled. Offline: a sound outside 16 dB quieter, one inside
  unchanged.
- **Ear ringing after explosions** (plan A12, `pbs_ear_ringing`): the game's own ringing is a
  Source sound effect that never reached PBS's sound. Now, for players running PBS, PBS rings
  instead: everything muffled and up to 10 dB quieter, with a high tone (capped at −18 dBFS)
  fading over 2 to 7 s depending on the blast. Other players keep the game's effect. It wraps
  the gamemode's explosion function rather than blocking it, so other addons still see it.
  Offline: everything 8 dB down while ringing, back within 0.2 dB after 7 s, tone peak 0.118.
  In game, through Sandbox's own explosion function (45 damage): ringing at 0.55 right after,
  0.05 three seconds later; the wrap was in place for Sandbox.
- **Installer** (`dist/PhysicallyBasedSound-0.6.0-m6.zip`): Install.bat with Full (host or
  alone), Module only (friends joining your game; your server sends them the rest) and
  Uninstall. It finds Garry's Mod in your Steam libraries, refuses while the game runs, warns
  when the 64-bit client is missing, and checks every file against the release's checksums
  before and after copying. Tested on a copy of the folder layout (never your real game): Full installed 37 files, Module
  only 3, Uninstall left nothing; a damaged file was refused; a missing 64-bit client gave the
  warning; a development link in the addons folder was replaced without touching what it
  pointed to.

## For you to test (test drop 6)

It's installed (the development install, same as before). In game:

1. Press **F10**. Try the sliders, especially "Reverb and echo", "Stronger left/right" and
   "Stronger above/below". Tell me if F10 also flashes the console.
2. **Impacts**: throw a fridge, a dumpster or barrels at a wall with the physics gun, near and
   from far away. Metal should ring and carry; heavy things should thud.
3. **Guns with their own echo** (M9K, MW Base): fire outdoors and indoors. The doubled echo
   should be gone. Compare with "Less reverb on sounds that have their own echo" off.
4. **Water**: dive into water while someone shoots above it, and shoot under water.
5. **Vehicles**: sit in an LVS or simfphys car (closed) and a seat or the buggy (open) while
   shooting happens outside. Tell me which vehicles get it wrong.
6. **Ear ringing**: stand near an explosion (a barrel, a grenade, an HBOMB at a safe distance).

## Known gaps

- GWater2's water isn't map water, so being "under" GWater2 water doesn't muffle yet
  (compatibility work, next).
- 29 weapon sound files your addons name don't exist in their installs (mostly MW Base atmo
  layers of two IW9 guns, and two ArcCW files); those play nothing in vanilla either.
- MW Base has its own reverb layers ("atmo" and "reflection" sounds). PBS now backs off its
  echo on them, but both still play; a proper MW Base adapter is part of the compatibility work.
