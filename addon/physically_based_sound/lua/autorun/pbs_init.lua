-- Physically Based Sound: entry point.
-- Clients load the binary module and run the audio engine; the server only sends the client
-- files (and, from M3, runs the sound relay).

AddCSLuaFile()
AddCSLuaFile( "pbs/client/cl_loader.lua" )
AddCSLuaFile( "pbs/client/cl_sounds.lua" )
AddCSLuaFile( "pbs/client/cl_engine.lua" )
AddCSLuaFile( "pbs/client/cl_debug.lua" )
AddCSLuaFile( "pbs/tests/cl_m1_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m2_test.lua" )
AddCSLuaFile( "pbs/tests/cl_m2ab_test.lua" )

PBS = PBS or {}
PBS.VERSION = "0.2.0-m2"

if ( CLIENT ) then
	include( "pbs/client/cl_loader.lua" )
	include( "pbs/client/cl_sounds.lua" )
	include( "pbs/client/cl_engine.lua" )
	include( "pbs/client/cl_debug.lua" )
	include( "pbs/tests/cl_m1_test.lua" )
	include( "pbs/tests/cl_m2_test.lua" )
	include( "pbs/tests/cl_m2ab_test.lua" )
else
	include( "pbs/tests/sv_m1_test.lua" )
	include( "pbs/tests/sv_m2_test.lua" )
	include( "pbs/tests/sv_m2ab_test.lua" )
end
