-- Mover test, server side (round 10: on gm_mallparking_plus the elevator's hum played on after
-- it stopped). Runs only when data/pbs_test/mover.json exists, on its "map". Moves the player
-- next to the entity named "target", fires its "inputs" in turn ({ input, seconds to wait after })
-- and after each asks the client how many copies of "sound" play through PBS
-- (cl_loops_test.lua answers). Results: data/pbs_test/mover_results.txt

local CONFIG = "pbs_test/mover.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}
if ( isstring( config.map ) and config.map != "" and config.map != game.GetMap() ) then return end

util.AddNetworkString( "pbs_loops_test" )

local function Write( rec )
	rec.realm = "SV"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/mover_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS MOVER] ", util.TableToJSON( rec ) )
end

local co, wake, answer = nil, 0, nil
local function Wait( s ) wake = CurTime() + s coroutine.yield() end
local function Ask( ply, name )
	answer = nil
	net.Start( "pbs_loops_test" ) net.WriteString( name ) net.Send( ply )
	local t = CurTime()
	while ( answer == nil and CurTime() - t < 3 ) do Wait( 0.1 ) end
	return answer
end
net.Receive( "pbs_loops_test", function() answer = net.ReadUInt( 16 ) end )

local function Run()
	local ply = player.GetHumans()[ 1 ]
	while ( !IsValid( ply ) or !( PBS.RelayReady and PBS.RelayReady( ply ) ) ) do Wait( 0.5 ) ply = player.GetHumans()[ 1 ] end
	ply:GodEnable()
	local target = ents.FindByName( config.target or "" )[ 1 ]
	if ( !IsValid( target ) ) then Write( { kind = "error", error = "no entity named " .. tostring( config.target ) } ) return end
	-- Next to it, flying, so the player doesn't ride along; in open air inside the map (a spot in
	-- a wall or the void hears nothing: the first run stood in the shaft's wall).
	ply:SetMoveType( MOVETYPE_NOCLIP )
	local c = target:WorldSpaceCenter()
	local spot = c
	for _, off in ipairs( { Vector( 0, 0, 0 ), Vector( 0, 0, 48 ), Vector( 96, 0, 0 ), Vector( -96, 0, 0 ), Vector( 0, 96, 0 ), Vector( 0, -96, 0 ), Vector( 160, 0, 0 ), Vector( -160, 0, 0 ), Vector( 0, 160, 0 ), Vector( 0, -160, 0 ) } ) do
		local p = c + off
		if ( util.IsInWorld( p ) and !util.TraceHull( { start = p, endpos = p, mins = Vector( -16, -16, 0 ), maxs = Vector( 16, 16, 64 ), mask = MASK_PLAYERSOLID_BRUSHONLY } ).StartSolid ) then spot = p break end
	end
	ply:SetPos( spot )
	Wait( 3 )
	Write( { kind = "start", class = target:GetClass(), movetype = target:GetMoveType(), loops = PBS.Rules.Loops( config.sound or "" ), playing = Ask( ply, config.sound ) } )
	if ( PBS.Trace ) then PBS.Trace.Start() end   -- what the server's sound hook saw: data/pbs_test/mover_trace.txt
	for _, step in ipairs( config.inputs or {} ) do
		target:Fire( step[ 1 ] )
		Wait( step[ 2 ] or 3 )
		local a = target:GetLocalAngularVelocity()
		local moving = target:GetVelocity():Length() > 1 or math.abs( a.p ) + math.abs( a.y ) + math.abs( a.r ) > 0.5
		Write( { kind = "input", input = step[ 1 ], moving = moving, speed = math.Round( target:GetVelocity():Length() ), playing = Ask( ply, config.sound ),
			watcherStops = PBS.RelayStats.engineLoopStops or 0, kept = PBS.RelayStats.engineLoopsVanilla or 0 } )
	end
	if ( PBS.Trace ) then PBS.Trace.Stop( "pbs_test/mover_trace.txt" ) end
	Write( { kind = "done" } )
	file.Write( "pbs_test/mover_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_mover_test", function()
	co = coroutine.create( Run )
	hook.Add( "Think", "pbs_mover_test", function()
		if ( !co or CurTime() < wake ) then return end
		local ok, err = coroutine.resume( co )
		if ( !ok ) then Write( { kind = "error", error = tostring( err ) } ) co = nil file.Write( "pbs_test/mover_done.txt", "error" ) return end
		if ( coroutine.status( co ) == "dead" ) then
			co = nil
			if ( !file.Exists( "pbs_test/mover_done.txt", "DATA" ) ) then file.Write( "pbs_test/mover_done.txt", "ended" ) end
		end
	end )
end )
