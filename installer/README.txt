Physically Based Sound for Garry's Mod
=====================================

3D sound for headphones; sound that travels through a map's rooms, doorways and hallways;
every room ringing by itself; walls and doors that block and muffle; outdoor echo; physics
impacts as loud as they hit; deafness after blasts; under water and in vehicles.

Install
-------
1. Close Garry's Mod.
2. Run Install.bat and choose:
   1  Full install   if you host games or play alone.
   2  Module only    if you only join a friend who has the full install (their server sends
                     you the rest).
   3  Uninstall
3. Start Garry's Mod with its 64-bit client. PBS only runs there; the 32-bit client plays the
   normal game sound.

In game
-------
F10 opens the settings (the key can be changed there; F10 is also the game's console key,
PBS closes the console again when both open). Everything is also a pbs_* console variable.

Notes
-----
- The first time you load a map, PBS reads its walls (a few seconds) and offers to bake its
  sound map: the rooms and doorways sound travels through. The bake runs in the background
  while you play (about 10 s on a big map) and is saved. Everyone bakes their own.
  Settings > Map and bake to bake again, delete it or see the rooms.
- Saved data lives in garrysmod/data/pbs.
- PBS limits its output below full scale, but software limiting is not hearing protection.

Licenses: Steam Audio (Valve, Apache License 2.0, with third-party parts listed in
licenses/STEAMAUDIO-THIRDPARTY.md) and miniaudio (licenses/MINIAUDIO-LICENSE).
