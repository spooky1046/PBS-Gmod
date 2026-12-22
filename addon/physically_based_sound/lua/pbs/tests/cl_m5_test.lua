-- M5 acceptance test, client side. Runs only when data/pbs_test/m5.json exists.
-- Reverb: the simulated reverb time indoors and outdoors on the real map, and its cost.
-- Results go to data/pbs_test/m5_results.txt; m5_done.txt ends the run.

local CONFIG = "pbs_test/m5.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

local function Write( rec )
	rec.realm = "CL"
	rec.map = game.GetMap()
	rec.t = SysTime()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/m5_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS M5] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local function WaitFor( fn, timeout )
	local stop = SysTime() + timeout
	while ( SysTime() < stop ) do
		if ( fn() ) then return true end
		Wait( 0.1 )
	end
	return false
end

local spotCounts
net.Receive( "pbs_m5", function()
	if ( net.ReadString() == "spots" ) then spotCounts = { indoor = net.ReadUInt( 8 ), outdoor = net.ReadUInt( 8 ) } end
end )

local function Run()
	local map = PBS.Map
	WaitFor( function() return map.state.phase == "active" end, config.timeout or 180 )
	local active = WaitFor( function() local r = PBS.module.ReverbStats() return r.active end, 10 )
	local r0 = PBS.module.ReverbStats()
	Write( { phase = "start", mapActive = map.state.phase == "active", reverbActive = active, embree = r0.embree, buildMs = r0.buildMs } )
	if ( !active ) then return end

	net.Start( "pbs_m5" ) net.WriteString( "spots" ) net.WriteUInt( config.spots or 3, 8 ) net.SendToServer()
	WaitFor( function() return spotCounts != nil end, 30 )
	if ( !spotCounts ) then Write( { phase = "error", err = "no spots" } ) return end

	local summary = { indoor = {}, outdoor = {} }
	for _, kind in ipairs( { "indoor", "outdoor" } ) do
		for i = 1, spotCounts[ kind ] do
			net.Start( "pbs_m5" ) net.WriteString( "go" ) net.WriteString( kind ) net.WriteUInt( i, 8 ) net.SendToServer()
			Wait( 1 )
			local before = PBS.module.ReverbStats().simulations
			Wait( config.settle or 2.5 )
			local r = PBS.module.ReverbStats()
			local rt = r.rt60 or {}
			summary[ kind ][ #summary[ kind ] + 1 ] = rt[ 2 ] or 0
			PBS.module.ReverbImpulse()
			local impulse
			WaitFor( function() impulse = PBS.module.ReverbImpulseResult() return impulse != nil end, 5 )
			Write( { phase = "spot", kind = kind, index = i, pos = tostring( LocalPlayer():GetPos() ), rt60 = rt, impulseDb = impulse,
				simulations = r.simulations - before, lastSimMs = r.lastSimMs, maxSimMs = r.maxSimMs } )
		end
	end
	local function Mean( t ) local s = 0 for _, v in ipairs( t ) do s = s + v end return #t > 0 and s / #t or 0 end
	Write( { phase = "reverb", indoorMid = Mean( summary.indoor ), outdoorMid = Mean( summary.outdoor ), indoor = summary.indoor, outdoor = summary.outdoor,
		rays = GetConVar( "pbs_reverb_rays" ):GetInt(), bounces = GetConVar( "pbs_reverb_bounces" ):GetInt(), rate = GetConVar( "pbs_reverb_rate" ):GetFloat() } )

	-- Things: a big slab between you and a spot blocks it; moved aside, it doesn't.
	if ( config.props != false ) then
		local wasObjects = GetConVar( "pbs_objects" ):GetString()
		RunConsoleCommand( "pbs_objects", "1" )
		Wait( 0.5 )
		net.Start( "pbs_m5" ) net.WriteString( "prop" ) net.SendToServer()
		local prop
		WaitFor( function()
			for _, e in ipairs( ents.FindByClass( "prop_physics" ) ) do
				if ( e:GetNWBool( "pbs_m5_prop" ) ) then prop = e return true end
			end
		end, 5 )
		if ( IsValid( prop ) ) then
			local tracked = WaitFor( function() return PBS.Map.objects[ prop:EntIndex() ] != nil end, 3 )
			local eye = LocalPlayer():EyePos()
			local centre = prop:WorldSpaceCenter()
			local target = centre + ( centre - eye ):GetNormalized() * 100
			Wait( 0.5 )
			local blocked = PBS.module.OcclusionCompute( eye.x, eye.y, eye.z, target.x, target.y, target.z )
			net.Start( "pbs_m5" ) net.WriteString( "prop_move" ) net.SendToServer()
			Wait( 1 )
			local clear = PBS.module.OcclusionCompute( eye.x, eye.y, eye.z, target.x, target.y, target.z )
			Write( { phase = "props", tracked = tracked, blocked = blocked, clear = clear, reverbObjects = PBS.module.ReverbStats().objects } )
		else
			Write( { phase = "props", error = "no prop" } )
		end
		RunConsoleCommand( "pbs_objects", wasObjects )
	end

	-- Sound around corners (experimental): bake, then sounds behind walls near the listener.
	if ( config.pathing != false ) then
		local was = GetConVar( "pbs_pathing" ):GetString()
		RunConsoleCommand( "pbs_pathing", "1" )
		local baked = WaitFor( function() local b = PBS.module.BakeStatus() return b.ready or b.phase == "failed" end, config.bakeTimeout or 600 )
		local b = PBS.module.BakeStatus()
		Write( { phase = "bake", ready = b.ready, probes = b.probes, seconds = b.seconds, fromCache = b.fromCache, error = b.error, cacheNote = b.cacheNote, timedOut = !baked } )
		if ( b.ready and spotCounts.indoor > 0 ) then
			-- Indoors, where walls are close: back to the first indoor spot, let its tile bake.
			net.Start( "pbs_m5" ) net.WriteString( "go" ) net.WriteString( "indoor" ) net.WriteUInt( 1, 8 ) net.SendToServer()
			Wait( 2 )
			WaitFor( function() local s2 = PBS.module.BakeStatus() return s2.ready and s2.phase == "ready" end, config.bakeTimeout or 600 )
			local b2 = PBS.module.BakeStatus()
			Write( { phase = "bake_indoor", probes = b2.probes, seconds = b2.seconds, fromCache = b2.fromCache, tile = { b2.tileX, b2.tileY, b2.tileZ } } )
			local eye = LocalPlayer():EyePos()
			local MASK = bit.bor( CONTENTS_SOLID, CONTENTS_WINDOW )
			local tried, withPath, turned, samples = 0, 0, 0, {}
			for _ = 1, 400 do
				if ( tried >= ( config.pathSounds or 12 ) ) then break end
				-- On the floor near the listener (where people and NPCs make sounds), out of sight.
				local top = eye + Vector( math.Rand( -1200, 1200 ), math.Rand( -1200, 1200 ), 100 )
				local down = util.TraceLine( { start = top, endpos = top - Vector( 0, 0, 600 ), mask = MASK } )
				local p = down.HitPos + Vector( 0, 0, 48 )
				if ( down.Hit and !down.StartSolid and bit.band( util.PointContents( p ), MASK ) == 0 and util.TraceLine( { start = eye, endpos = p, mask = MASK } ).Hit ) then
					tried = tried + 1
					local h = PBS.Engine.Play( "ambient/machines/machine1_hit1.wav", p, nil, { level = 85, volume = 0.001, loop = true } )
					Wait( 0.6 )
					local eq1, eq2, eq3, w, y, z, x = PBS.module.PathOf( h or 0 )
					if ( eq1 and w and w > 0 ) then
						withPath = withPath + 1
						local dir = Vector( x, y, z ):GetNormalized()
						local straight = ( p - eye ):GetNormalized()
						local dot = dir:Dot( straight )
						if ( dot < 0.9 ) then turned = turned + 1 end
						if ( #samples < 8 ) then samples[ #samples + 1 ] = { w = w, eq = { eq1, eq2, eq3 }, dotStraight = dot, distance = eye:Distance( p ) } end
					end
					if ( h ) then PBS.Engine.Stop( h, 0.05 ) end
				end
			end
			local r = PBS.module.ReverbStats()
			Write( { phase = "pathing", blockedSounds = tried, withPath = withPath, arrivingFromElsewhere = turned, samples = samples, simMs = r.lastSimMs } )
		end
		RunConsoleCommand( "pbs_pathing", was )
	end
end

hook.Add( "Think", "pbs_m5_runner", function()
	if ( !co or SysTime() < wake ) then return end
	if ( coroutine.status( co ) == "dead" ) then
		co = nil
		Write( { phase = "done" } )
		file.Write( "pbs_test/m5_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
		return
	end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { phase = "error", err = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/m5_done.txt", "error" )
	end
end )

hook.Add( "InitPostEntity", "pbs_m5_test", function()
	timer.Simple( config.delay or 5, function() co = coroutine.create( Run ) end )
end )
