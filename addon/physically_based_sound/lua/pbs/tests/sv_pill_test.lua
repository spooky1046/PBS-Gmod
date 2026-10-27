-- Pill test, server side (round 10: "nosey his walking starts doubling"). Runs only when
-- data/pbs_test/pill.json exists. Turns the player into each pill of "pills" (Parakeet's pill
-- base), lets the client walk for "seconds", and counts the footsteps the server plays (all of
-- them, seen by a monitor hook) against what the client plays through PBS (cl_pill_test.lua).
-- Default player footsteps the pill mutes must not be heard. Results: pill_results.txt

local CONFIG = "pbs_test/pill.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}
if ( isstring( config.map ) and config.map != "" and config.map != game.GetMap() ) then return end

util.AddNetworkString( "pbs_pill_test" )

local function Write( rec )
	rec.realm = "SV"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/pill_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS PILL] ", util.TableToJSON( rec ) )
end

-- Every sound, whatever other hooks then do with it (a monitor can't change anything).
local counts = {}
local function Count( data )
	local name = string.lower( data.SoundName or "" )
	local kind = ( string.find( name, "footstep", 1, true ) or string.find( name, "step", 1, true ) ) and ( string.find( name, "player/footsteps", 1, true ) and "default" or "pill" ) or nil
	if ( kind ) then counts[ kind ] = ( counts[ kind ] or 0 ) + 1 end
end
if ( hook.GetULibTable ) then hook.Add( "EntityEmitSound", "pbs_pill_test", Count, HOOK_MONITOR_HIGH )
else hook.Add( "EntityEmitSound", "pbs_pill_test", function( data ) Count( data ) end ) end

local co, wake, answer = nil, 0, nil
local function Wait( s ) wake = CurTime() + s coroutine.yield() end
net.Receive( "pbs_pill_test", function() answer = util.JSONToTable( net.ReadString() ) end )

local function Run()
	local ply = player.GetHumans()[ 1 ]
	while ( !IsValid( ply ) or !( PBS.RelayReady and PBS.RelayReady( ply ) ) ) do Wait( 0.5 ) ply = player.GetHumans()[ 1 ] end
	ply:GodEnable()
	Wait( 2 )
	for _, form in ipairs( config.pills or { "pill_gentoi_nosey" } ) do
		if ( !pk_pills or !pk_pills.apply ) then Write( { kind = "error", error = "no pill base" } ) break end
		pk_pills.apply( ply, form )
		Wait( 2 )
		counts = {}
		answer = nil
		net.Start( "pbs_pill_test" ) net.WriteString( "walk" ) net.WriteFloat( config.seconds or 6 ) net.Send( ply )
		Wait( ( config.seconds or 6 ) + 2 )
		net.Start( "pbs_pill_test" ) net.WriteString( "report" ) net.WriteFloat( 0 ) net.Send( ply )
		local t = CurTime()
		while ( answer == nil and CurTime() - t < 3 ) do Wait( 0.1 ) end
		Write( { kind = "pill", form = form, serverPillSteps = counts.pill or 0, serverDefaultSteps = counts.default or 0, client = answer } )
		if ( pk_pills.restore ) then pk_pills.restore( ply ) end
		Wait( 2 )
	end
	Write( { kind = "done" } )
	file.Write( "pbs_test/pill_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_pill_test", function()
	co = coroutine.create( Run )
	hook.Add( "Think", "pbs_pill_test", function()
		if ( !co or CurTime() < wake ) then return end
		local ok, err = coroutine.resume( co )
		if ( !ok ) then Write( { kind = "error", error = tostring( err ) } ) co = nil file.Write( "pbs_test/pill_done.txt", "error" ) return end
		if ( coroutine.status( co ) == "dead" ) then co = nil end
	end )
end )
