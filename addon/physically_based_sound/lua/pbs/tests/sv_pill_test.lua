-- Pill test, server side (round 10: "nosey his walking starts doubling"). Runs only when
-- data/pbs_test/pill.json exists. Turns the player into each pill of "pills" (Parakeet's pill
-- base), lets the client walk for "seconds", and counts the footsteps the server plays (all of
-- them, seen by a monitor hook) against what the client plays through PBS (cl_pill_test.lua).
-- Default player footsteps the pill mutes must not be heard.
--
-- Round 11: 3 s after the walk stops, the client also counts step copies still playing through
-- PBS (stillPlaying, expected 0: FL Studio's loop marker had made every step loop forever). Then
-- the same for the DrGBase nextbots of "nextbots" that are installed (others are skipped): each
-- walks for "seconds", is frozen with ai_disabled (not removed: removing stops loops anyway, which
-- would hide the bug), and is counted 3 s later. Results: pill_results.txt

local CONFIG = "pbs_test/pill.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}
if ( isstring( config.map ) and config.map != "" and config.map != game.GetMap() ) then return end

local NEXTBOTS = config.nextbots or { "npc_drg_nosey_apexnew", "npc_drgbase_thebonwalten", "npc_drg_bontherabbit" }
local STILL_AFTER = 3   -- seconds after the walk stops before counting what still plays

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

local function Tell( ply, what, seconds )
	net.Start( "pbs_pill_test" ) net.WriteString( what ) net.WriteFloat( seconds or 0 ) net.Send( ply )
end

-- Ask the client for its counts; nil if it doesn't answer within 3 s.
local function Report( ply )
	answer = nil
	Tell( ply, "report" )
	local t = CurTime()
	while ( answer == nil and CurTime() - t < 3 ) do Wait( 0.1 ) end
	return answer
end

-- Somewhere on the floor in front of the player, `dist` units away.
local function SpotInFront( ply, dist )
	local from = ply:GetPos() + ply:GetForward() * dist + Vector( 0, 0, 64 )
	local tr = util.TraceLine( { start = from, endpos = from - Vector( 0, 0, 512 ), mask = MASK_SOLID_BRUSHONLY } )
	return tr.Hit and tr.HitPos + Vector( 0, 0, 8 ) or from
end

local function TestNextbot( ply, class, seconds )
	if ( !scripted_ents.GetStored( class ) ) then
		Write( { kind = "nextbot", class = class, skipped = "not installed" } )
		return
	end
	local ok, npc = pcall( function()
		local e = ents.Create( class )
		if ( !IsValid( e ) ) then return nil end
		e:SetPos( SpotInFront( ply, 600 ) )
		e:Spawn()
		e:Activate()
		return e
	end )
	if ( !ok or !IsValid( npc ) ) then
		Write( { kind = "nextbot", class = class, skipped = "spawn failed", error = !ok and tostring( npc ) or nil } )
		return
	end

	Tell( ply, "watch" )
	counts = {}
	Wait( seconds )   -- it chases the (god-mode) player, walking and running
	local aiDisabled = GetConVar( "ai_disabled" ):GetString()
	RunConsoleCommand( "ai_disabled", "1" )   -- it stops where it is; Think-driven steps stop too
	Wait( STILL_AFTER )
	local client = Report( ply )
	Write( { kind = "nextbot", class = class, serverSteps = counts.pill or 0, stillPlaying = client and client.stillPlaying, client = client } )
	RunConsoleCommand( "ai_disabled", aiDisabled )
	if ( IsValid( npc ) ) then npc:Remove() end
	Wait( 2 )
end

local function Run()
	local ply = player.GetHumans()[ 1 ]
	while ( !IsValid( ply ) or !( PBS.RelayReady and PBS.RelayReady( ply ) ) ) do Wait( 0.5 ) ply = player.GetHumans()[ 1 ] end
	ply:GodEnable()
	Wait( 2 )
	local seconds = config.seconds or 6
	for _, form in ipairs( config.pills or { "pill_gentoi_nosey" } ) do
		if ( !pk_pills or !pk_pills.apply ) then Write( { kind = "error", error = "no pill base" } ) break end
		pk_pills.apply( ply, form )
		Wait( 2 )
		counts = {}
		Tell( ply, "walk", seconds )
		Wait( seconds + STILL_AFTER )   -- the walk, then STILL_AFTER seconds standing still
		local client = Report( ply )
		Write( { kind = "pill", form = form, serverPillSteps = counts.pill or 0, serverDefaultSteps = counts.default or 0, stillPlaying = client and client.stillPlaying, client = client } )
		if ( pk_pills.restore ) then pk_pills.restore( ply ) end
		Wait( 2 )
	end
	for _, class in ipairs( NEXTBOTS ) do
		if ( !IsValid( ply ) ) then break end
		TestNextbot( ply, class, seconds )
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
