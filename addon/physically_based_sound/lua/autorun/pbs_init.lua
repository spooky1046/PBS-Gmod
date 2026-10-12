-- Physically Based Sound: entry point.
-- Clients load the binary module and run the audio engine; the server only sends the client
-- files (and, from M3, runs the sound relay).

AddCSLuaFile()
AddCSLuaFile( "pbs/sh_rules.lua" )
AddCSLuaFile( "pbs/sh_protocol.lua" )
AddCSLuaFile( "pbs/sh_capture.lua" )
AddCSLuaFile( "pbs/client/cl_loader.lua" )
AddCSLuaFile( "pbs/client/cl_sounds.lua" )
AddCSLuaFile( "pbs/client/cl_engine.lua" )
AddCSLuaFile( "pbs/client/cl_relay.lua" )
AddCSLuaFile( "pbs/client/cl_materials.lua" )
AddCSLuaFile( "pbs/client/cl_map.lua" )
AddCSLuaFile( "pbs/client/cl_debug.lua" )
AddCSLuaFile( "pbs/tests/cl_m1_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m2_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m2ab_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m3_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m4_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m5_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m5life_test.lua" )
AddCSLuaFile( "pbs/tests/cl_impact_test.lua" )

PBS = PBS or {}
PBS.VERSION = "0.5.0-m5"

include( "pbs/sh_rules.lua" )
include( "pbs/sh_protocol.lua" )
include( "pbs/sh_capture.lua" )

if ( CLIENT ) then
	include( "pbs/client/cl_loader.lua" )
	include( "pbs/client/cl_sounds.lua" )
	include( "pbs/client/cl_engine.lua" )
	include( "pbs/client/cl_relay.lua" )
	include( "pbs/client/cl_materials.lua" )
	include( "pbs/client/cl_map.lua" )
	include( "pbs/client/cl_debug.lua" )
	include( "pbs/tests/cl_m1_test.lua" )
	include( "pbs/tests/cl_m2_test.lua" )
	include( "pbs/tests/cl_m2ab_test.lua" )
	include( "pbs/tests/cl_m3_test.lua" )
	include( "pbs/tests/cl_m4_test.lua" )
	include( "pbs/tests/cl_m5_test.lua" )
	include( "pbs/tests/cl_m5life_test.lua" )
	include( "pbs/tests/cl_impact_test.lua" )
else
	include( "pbs/server/sv_impacts.lua" )
	include( "pbs/server/sv_relay.lua" )
	include( "pbs/tests/sv_m1_test.lua" )
	include( "pbs/tests/sv_m2_test.lua" )
	include( "pbs/tests/sv_m2ab_test.lua" )
	include( "pbs/tests/sv_m3_test.lua" )
	include( "pbs/tests/sv_m4_test.lua" )
	include( "pbs/tests/sv_m5_test.lua" )
	include( "pbs/tests/sv_m5life_test.lua" )
	include( "pbs/tests/sv_impact_test.lua" )
end
