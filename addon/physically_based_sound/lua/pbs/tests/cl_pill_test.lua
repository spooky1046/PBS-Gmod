-- Pill test, client side (sv_pill_test.lua): walks forward when told, and counts the footsteps
-- this client plays through PBS (relayed from the server, or its own) and as vanilla fallbacks.
-- On "report" it also counts the step copies still playing through PBS (round 11: FL Studio's
-- loop marker made every step loop forever; counting starts alone could not see that).

local CONFIG = "pbs_test/pill.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local counts = {}
local stepNames = {}   -- exact names of the steps heard since the last reset, for CountPlaying
local function Note( what, name )
	local lower = string.lower( name or "" )
	if ( !string.find( lower, "step", 1, true ) ) then return end
	local kind = string.find( lower, "player/footsteps", 1, true ) and "default" or "pill"
	local key = kind .. "_" .. what
	counts[ key ] = ( counts[ key ] or 0 ) + 1
	if ( kind == "pill" ) then stepNames[ name ] = true end
end

hook.Add( "InitPostEntity", "pbs_pill_test", function()
	timer.Simple( 1, function() if ( PBS.Relay ) then PBS.Relay.trace = function( what, name ) Note( what, name ) end end end )
end )

net.Receive( "pbs_pill_test", function()
	local what, seconds = net.ReadString(), net.ReadFloat()
	if ( what == "walk" ) then
		counts, stepNames = {}, {}
		RunConsoleCommand( "+forward" )
		timer.Simple( seconds, function() RunConsoleCommand( "-forward" ) end )
	elseif ( what == "watch" ) then
		-- A nextbot walks on its own: just start counting afresh.
		counts, stepNames = {}, {}
	else
		-- The server asks this a few seconds after the walk stopped: one-shot steps are over by
		-- now, so anything still playing is a step that loops.
		local still, names = 0, {}
		if ( PBS.Relay and PBS.Relay.CountPlaying ) then
			for name in pairs( stepNames ) do
				local n = PBS.Relay.CountPlaying( name )
				if ( n > 0 ) then still = still + n names[ #names + 1 ] = name end
			end
		end
		counts.stillPlaying = still
		counts.stillPlayingNames = names
		net.Start( "pbs_pill_test" ) net.WriteString( util.TableToJSON( counts ) ) net.SendToServer()
	end
end )
