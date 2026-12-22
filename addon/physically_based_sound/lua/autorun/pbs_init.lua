-- Physically Based Sound: entry point.
-- Clients load the binary module and run the audio engine; the server only sends the client
-- files (and, from M3, runs the sound relay).

AddCSLuaFile()
AddCSLuaFile( "pbs/sh_rules.lua" )
AddCSLuaFile( "pbs/sh_protocol.lua" )
AddCSLuaFile( "pbs/sh_capture.lua" )
AddCSLuaFile( "pbs/sh_compat.lua" )
AddCSLuaFile( "pbs/sh_trace.lua" )
AddCSLuaFile( "pbs/client/cl_active.lua" )
AddCSLuaFile( "pbs/client/cl_loader.lua" )
AddCSLuaFile( "pbs/client/cl_sounds.lua" )
AddCSLuaFile( "pbs/client/cl_engine.lua" )
AddCSLuaFile( "pbs/client/cl_relay.lua" )
AddCSLuaFile( "pbs/client/cl_materials.lua" )
AddCSLuaFile( "pbs/client/cl_map.lua" )
AddCSLuaFile( "pbs/client/cl_soundmap.lua" )
AddCSLuaFile( "pbs/client/cl_deafness.lua" )
AddCSLuaFile( "pbs/client/cl_debug.lua" )
AddCSLuaFile( "pbs/client/cl_settings.lua" )
AddCSLuaFile( "pbs/client/cl_benchmark.lua" )
AddCSLuaFile( "pbs/client/cl_nearmiss.lua" )
AddCSLuaFile( "pbs/client/cl_glide.lua" )
AddCSLuaFile( "pbs/client/cl_files.lua" )
-- <tests> (make-release.ps1 leaves these parts and pbs/tests out of what players get)
AddCSLuaFile( "pbs/tests/cl_m1_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m2_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m2ab_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m3_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m4_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m5_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m5life_test.lua" )
AddCSLuaFile( "pbs/tests/cl_impact_test.lua" )
AddCSLuaFile( "pbs/tests/cl_drop6_test.lua" )
AddCSLuaFile( "pbs/tests/cl_removal_test.lua" )
AddCSLuaFile( "pbs/tests/cl_adapters_test.lua" )
AddCSLuaFile( "pbs/tests/cl_partials_test.lua" )
AddCSLuaFile( "pbs/tests/cl_round8_test.lua" )
AddCSLuaFile( "pbs/tests/cl_strafe_test.lua" )
AddCSLuaFile( "pbs/tests/cl_echo_test.lua" )
AddCSLuaFile( "pbs/tests/cl_perf_test.lua" )
AddCSLuaFile( "pbs/tests/cl_soundmap_test.lua" )
AddCSLuaFile( "pbs/tests/cl_mapswitch_test.lua" )
AddCSLuaFile( "pbs/tests/cl_loops_test.lua" )
AddCSLuaFile( "pbs/tests/cl_pill_test.lua" )
AddCSLuaFile( "pbs/tests/cl_vanilla_test.lua" )
AddCSLuaFile( "pbs/tests/cl_lastword_test.lua" )
AddCSLuaFile( "pbs/tests/cl_files_test.lua" )

-- Tests: the performance baseline ("bare") loads nothing of PBS but the performance test.
if ( string.find( file.Read( "pbs_test/perf.json", "DATA" ) or "", "\"bare\"", 1, true ) ) then
	if ( CLIENT ) then include( "pbs/tests/cl_perf_test.lua" ) else include( "pbs/tests/sv_perf_test.lua" ) include( "pbs/tests/sv_changelevel_test.lua" ) end
	return
end
-- And the map-switch test's baseline: map switches with nothing of PBS loaded.
if ( string.find( file.Read( "pbs_test/mapswitch.json", "DATA" ) or "", "\"bare\"", 1, true ) ) then
	if ( CLIENT ) then include( "pbs/tests/cl_mapswitch_test.lua" ) else include( "pbs/tests/sv_mapswitch_test.lua" ) end
	return
end
-- </tests>

PBS = PBS or {}
PBS.VERSION = "2.0.0-beta12"

if ( CLIENT ) then include( "pbs/client/cl_active.lua" ) end
include( "pbs/sh_rules.lua" )
include( "pbs/sh_protocol.lua" )
include( "pbs/sh_capture.lua" )
include( "pbs/sh_compat.lua" )
include( "pbs/sh_trace.lua" )

if ( CLIENT ) then
	include( "pbs/client/cl_loader.lua" )
	include( "pbs/client/cl_sounds.lua" )
	include( "pbs/client/cl_engine.lua" )
	include( "pbs/client/cl_relay.lua" )
	include( "pbs/client/cl_materials.lua" )
	include( "pbs/client/cl_map.lua" )
	include( "pbs/client/cl_soundmap.lua" )
	include( "pbs/client/cl_deafness.lua" )
	include( "pbs/client/cl_debug.lua" )
	include( "pbs/client/cl_settings.lua" )
	include( "pbs/client/cl_benchmark.lua" )
	include( "pbs/client/cl_nearmiss.lua" )
	include( "pbs/client/cl_glide.lua" )
	include( "pbs/client/cl_files.lua" )
	-- <tests>
	include( "pbs/tests/cl_m1_test.lua" )
	include( "pbs/tests/cl_m2_test.lua" )
	include( "pbs/tests/cl_m2ab_test.lua" )
	include( "pbs/tests/cl_m3_test.lua" )
	include( "pbs/tests/cl_m4_test.lua" )
	include( "pbs/tests/cl_m5_test.lua" )
	include( "pbs/tests/cl_m5life_test.lua" )
	include( "pbs/tests/cl_impact_test.lua" )
	include( "pbs/tests/cl_drop6_test.lua" )
	include( "pbs/tests/cl_removal_test.lua" )
	include( "pbs/tests/cl_adapters_test.lua" )
	include( "pbs/tests/cl_partials_test.lua" )
	include( "pbs/tests/cl_round8_test.lua" )
	include( "pbs/tests/cl_strafe_test.lua" )
	include( "pbs/tests/cl_echo_test.lua" )
	include( "pbs/tests/cl_perf_test.lua" )
	include( "pbs/tests/cl_soundmap_test.lua" )
	include( "pbs/tests/cl_mapswitch_test.lua" )
	include( "pbs/tests/cl_loops_test.lua" )
	include( "pbs/tests/cl_pill_test.lua" )
	include( "pbs/tests/cl_vanilla_test.lua" )
	include( "pbs/tests/cl_lastword_test.lua" )
	include( "pbs/tests/cl_files_test.lua" )
	-- </tests>
else
	include( "pbs/server/sv_impacts.lua" )
	include( "pbs/server/sv_ringing.lua" )
	include( "pbs/server/sv_nearmiss.lua" )
	include( "pbs/server/sv_relay.lua" )
	include( "pbs/server/sv_doors.lua" )
	include( "pbs/server/sv_status.lua" )
	include( "pbs/server/sv_bakeshare.lua" )
	-- <tests>
	include( "pbs/tests/sv_m1_test.lua" )
	include( "pbs/tests/sv_m2_test.lua" )
	include( "pbs/tests/sv_m2ab_test.lua" )
	include( "pbs/tests/sv_m3_test.lua" )
	include( "pbs/tests/sv_m4_test.lua" )
	include( "pbs/tests/sv_m5_test.lua" )
	include( "pbs/tests/sv_m5life_test.lua" )
	include( "pbs/tests/sv_impact_test.lua" )
	include( "pbs/tests/sv_drop6_test.lua" )
	include( "pbs/tests/sv_compat_test.lua" )
	include( "pbs/tests/sv_removal_test.lua" )
	include( "pbs/tests/sv_adapters_test.lua" )
	include( "pbs/tests/sv_partials_test.lua" )
	include( "pbs/tests/sv_round8_test.lua" )
	include( "pbs/tests/sv_strafe_test.lua" )
	include( "pbs/tests/sv_echo_test.lua" )
	include( "pbs/tests/sv_perf_test.lua" )
	include( "pbs/tests/sv_soundmap_test.lua" )
	include( "pbs/tests/sv_maps_test.lua" )
	include( "pbs/tests/sv_changelevel_test.lua" )
	include( "pbs/tests/sv_mapswitch_test.lua" )
	include( "pbs/tests/sv_loops_test.lua" )
	include( "pbs/tests/sv_mover_test.lua" )
	include( "pbs/tests/sv_pill_test.lua" )
	include( "pbs/tests/sv_vanilla_test.lua" )
	-- </tests>
end
