-- Pill test, client side (sv_pill_test.lua): walks forward when told, and counts the footsteps
-- this client plays through PBS (relayed from the server, or its own) and as vanilla fallbacks.

local CONFIG = "pbs_test/pill.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local counts = {}
local function Note( what, name )
	local lower = string.lower( name or "" )
	if ( !string.find( lower, "step", 1, true ) ) then return end
	local kind = string.find( lower, "player/footsteps", 1, true ) and "default" or "pill"
	local key = kind .. "_" .. what
	counts[ key ] = ( counts[ key ] or 0 ) + 1
end

hook.Add( "InitPostEntity", "pbs_pill_test", function()
	timer.Simple( 1, function() if ( PBS.Relay ) then PBS.Relay.trace = function( what, name ) Note( what, name ) end end end )
end )

net.Receive( "pbs_pill_test", function()
	local what, seconds = net.ReadString(), net.ReadFloat()
	if ( what == "walk" ) then
		counts = {}
		RunConsoleCommand( "+forward" )
		timer.Simple( seconds, function() RunConsoleCommand( "-forward" ) end )
	else
		net.Start( "pbs_pill_test" ) net.WriteString( util.TableToJSON( counts ) ) net.SendToServer()
	end
end )
