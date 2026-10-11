-- pbs_audit: observer-only sound coverage audit for Physically Based Sound (milestone M0).
-- It never alters, suppresses or delays vanilla playback. Every hook and wrapper returns
-- exactly what the original returned. The file name starts with "!!!" so it loads before
-- most other autorun files and its wrappers are in place before addons cache functions.

AddCSLuaFile()
AddCSLuaFile( "pbs_audit/sh_core.lua" )
AddCSLuaFile( "pbs_audit/sh_wrappers.lua" )
AddCSLuaFile( "pbs_audit/cl_audit.lua" )

include( "pbs_audit/sh_core.lua" )

if ( !PBSA.enabled ) then return end

include( "pbs_audit/sh_wrappers.lua" )

if ( SERVER ) then
	include( "pbs_audit/sv_audit.lua" )
	include( "pbs_audit/sv_scenarios.lua" )
else
	include( "pbs_audit/cl_audit.lua" )
end
