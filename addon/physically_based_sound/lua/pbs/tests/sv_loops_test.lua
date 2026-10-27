-- Loop test, server side (round 10: an elevator's hum never stopped, a pill's footsteps piled
-- up). Runs only when data/pbs_test/loops.json exists. Next to the player:
--   1. a loop the game itself starts and stops (ambient_generic: PlaySound, then StopSound);
--   2. the same loop played twice on CHAN_STATIC by Lua, then one StopSound: both end;
--   3. two loops on one channel: the second replaces the first, as in Source.
-- After each step the client says how many copies play through PBS (cl_loops_test.lua).

local CONFIG = "pbs_test/loops.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

util.AddNetworkString( "pbs_loops_test" )
local LOOP = config.loop or "plats/elevator_move_loop1.wav"
local LOOP2 = config.loop2 or "ambient/machines/combine_terminal_loop1.wav"

local function Write( rec )
	rec.realm = "SV"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/loops_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS LOOPS] ", util.TableToJSON( rec ) )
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
	Wait( 3 )   -- the client preloads the loops
	Write( { kind = "files", loop = LOOP, loops = PBS.Rules.Loops( LOOP ), loop2 = LOOP2, loops2 = PBS.Rules.Loops( LOOP2 ) } )
	local here = ply:GetPos() + ply:GetForward() * 150 + Vector( 0, 0, 40 )

	-- 1. The game's own loop.
	local amb = ents.Create( "ambient_generic" )
	amb:SetPos( here )
	amb:SetKeyValue( "message", LOOP )
	amb:SetKeyValue( "health", "10" )
	amb:SetKeyValue( "radius", "2000" )
	amb:SetKeyValue( "pitch", "100" )
	amb:SetKeyValue( "spawnflags", "16" )   -- start silent
	amb:Spawn()
	amb:Activate()
	local stopsBefore = PBS.RelayStats.engineLoopStops or 0
	amb:Fire( "PlaySound" )
	Wait( 2 )
	local playing = Ask( ply, LOOP )
	amb:Fire( "StopSound" )
	Wait( 1.5 )
	local after = Ask( ply, LOOP )
	Write( { kind = "engine_loop", playing = playing, afterStop = after, watcherStops = ( PBS.RelayStats.engineLoopStops or 0 ) - stopsBefore, vanillaKept = PBS.RelayStats.engineLoopsVanilla or 0 } )
	amb:Remove()
	Wait( 1 )

	-- 2. One StopSound ends every copy.
	local prop = ents.Create( "prop_physics" )
	prop:SetModel( "models/props_junk/PopCan01a.mdl" )
	prop:SetPos( here )
	prop:Spawn()
	prop:GetPhysicsObject():EnableMotion( false )
	Wait( 0.5 )
	prop:EmitSound( LOOP, 75, 100, 1, CHAN_STATIC )
	Wait( 0.3 )
	prop:EmitSound( LOOP, 75, 100, 1, CHAN_STATIC )
	Wait( 1 )
	local both = Ask( ply, LOOP )
	prop:StopSound( LOOP )
	Wait( 1 )
	Write( { kind = "stop_all", playing = both, afterStop = Ask( ply, LOOP ) } )

	-- 3. One channel, one sound.
	prop:EmitSound( LOOP, 75, 100, 1, CHAN_ITEM )
	Wait( 0.5 )
	prop:EmitSound( LOOP2, 75, 100, 1, CHAN_ITEM )
	Wait( 1 )
	Write( { kind = "channel", first = Ask( ply, LOOP ), second = Ask( ply, LOOP2 ) } )
	prop:StopSound( LOOP2 )
	prop:Remove()
	Wait( 1 )
	Write( { kind = "done" } )
	file.Write( "pbs_test/loops_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_loops_test", function()
	co = coroutine.create( Run )
	hook.Add( "Think", "pbs_loops_test", function()
		if ( !co or CurTime() < wake ) then return end
		local ok, err = coroutine.resume( co )
		if ( !ok ) then Write( { kind = "error", error = tostring( err ) } ) co = nil file.Write( "pbs_test/loops_done.txt", "error" ) return end
		if ( coroutine.status( co ) == "dead" ) then co = nil end
	end )
end )
