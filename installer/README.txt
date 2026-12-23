Physically Based Sound for Garry's Mod
=====================================

3D sound for headphones; sound that travels through a map's rooms, doorways and hallways;
every room ringing by itself; walls and doors that block and muffle; outdoor echo; physics
impacts as loud as they hit; deafness after blasts; under water and in vehicles.

Install
-------
1. Close Garry's Mod.
2. Extract this zip (right-click it, Extract All). Running Install.bat from inside the zip
   doesn't work.
3. Run Install.bat and choose:
   1  Full install   if you host games or play alone.
   2  Module only    if you only join a friend who has the full install. Their game sends
                     you the rest.
   3  Uninstall
   If Windows says "Windows protected your PC" or asks whether to run it: More info, then
   Run anyway (the installer isn't signed).
4. Start Garry's Mod with its 64-bit option. PBS only runs there; otherwise you get the
   normal game sound.

Playing together
----------------
- The host needs the full install. Everyone else needs at least the module.
- Everyone needs the same release. When the host updates, everyone runs the new installer.
- Someone without PBS, or with another release, hears the normal game sound and gets a line
  in chat saying why. Nobody's game breaks.

In game
-------
F10 opens the settings (the key can be changed there; F10 is also the game's console key,
PBS closes the console again when both open). Everything is also a pbs_* console variable.

The first time you load a map, PBS reads its walls (a few seconds) and then bakes its sound map
by itself: the rooms and doorways sound travels through. That runs in the background while you
play and is saved for next time. Prefer to be asked? F10, tab "Map and bake". There the host can
also send bakes to friends (they have to accept them in the same place).

If something's wrong
--------------------
- No PBS sound: open the console (~ or F10) and look for lines starting with [PBS], or type
  pbs_status. The host can type pbs_players to see who runs PBS.
- A sound that seems to skip PBS (no direction, not muffled by walls): type pbs_trace 1 in the
  console, make the sound happen, then pbs_trace 0. Send garrysmod/data/pbs/trace.txt (and
  trace_server.txt if you host) to whoever gave you PBS.
- "doesn't match this game's": you and the host have different releases; install the
  host's release.
- "DLL didn't load": an antivirus may have removed garrysmod/lua/bin/gmcl_pbs_win64.dll.
  Allow it and run the installer again.
- Saved data lives in garrysmod/data/pbs.
- PBS limits its output below full scale, but software limiting is not hearing protection.

Licenses: Steam Audio (Valve, Apache License 2.0, with third-party parts listed in
licenses/STEAMAUDIO-THIRDPARTY.md) and miniaudio (licenses/MINIAUDIO-LICENSE).
