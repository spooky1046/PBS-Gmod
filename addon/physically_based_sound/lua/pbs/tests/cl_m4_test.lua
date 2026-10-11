-- M4 acceptance test, client side. Runs only when data/pbs_test/m4.json exists.
-- Checks the sound geometry against the game's own traces (classification, scale and
-- axes), the OBJ export, wall thickness, repeatability, a door opening and closing, sounds
-- behind walls, the occlusion thread's cost, and the map window's cancel/rescan/delete.
-- Results go to data/pbs_test/m4_results.txt; m4_done.txt ends the run.

local CONFIG = "pbs_test/m4.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

local function Write( rec )
	rec.realm = "CL"
	rec.map = game.GetMap()
	rec.t = SysTime()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/m4_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS M4] ", util.TableToJSON( rec ) )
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

local MASK = bit.bor( CONTENTS_SOLID, CONTENTS_WINDOW )
-- The world, static props, and the brush entities PBS bakes in as walls (geometry/world.cpp).
local STATIC_BRUSH = { func_brush = true, func_wall = true, func_lod = true, func_reflective_glass = true, func_monitor = true }
local function WorldOnly( e ) return e:IsWorld() or STATIC_BRUSH[ e:GetClass() ] == true end
local function GameTrace( a, b ) return util.TraceLine( { start = a, endpos = b, mask = MASK, filter = WorldOnly } ) end
local function Open( p ) return bit.band( util.PointContents( p ), MASK ) == 0 end

local function RandomPoint( around, radius )
	for _ = 1, 50 do
		local p = around + Vector( math.Rand( -radius, radius ), math.Rand( -radius, radius ), math.Rand( -radius * 0.25, radius * 0.25 ) )
		if ( Open( p ) ) then return p end
	end
end

local function Run()
	local ply = LocalPlayer()
	local map = PBS.Map

	-- 1. The map gets processed by itself.
	local ready = WaitFor( function() return map.state.phase == "active" or map.state.phase == "failed" end, config.timeout or 180 )
	Write( { phase = "processed", ok = ready and map.state.phase == "active", seconds = map.state.seconds, message = map.state.message,
		stats = map.state.stats, info = map.state.info, byMaterial = map.state.byMaterial, byMethod = map.state.byMethod } )
	if ( map.state.phase != "active" ) then return end

	-- 2. OBJ export: Steam Audio's scene, read back by the module and converted back to
	-- Source units.
	local path, obj = PBS.module.MapSaveOBJ( game.GetMap() )
	local objName = "pbs/obj/" .. game.GetMap() .. ".obj"
	local verts = istable( obj ) and obj.vertices or 0
	local lo = istable( obj ) and Vector( obj.mins.x, obj.mins.y, obj.mins.z ) or Vector()
	local hi = istable( obj ) and Vector( obj.maxs.x, obj.maxs.y, obj.maxs.z ) or Vector()
	local st = map.state.stats
	local function Off( a, b ) return math.max( math.abs( a.x - b.x ), math.abs( a.y - b.y ), math.abs( a.z - b.z ) ) end
	local meshLo, meshHi = Vector( st.mins.x, st.mins.y, st.mins.z ), Vector( st.maxs.x, st.maxs.y, st.maxs.z )
	Write( { phase = "obj", path = path, error = !istable( obj ) and obj or nil, triangles = st.triangles, vertices = verts, objMins = tostring( lo ), objMaxs = tostring( hi ),
		meshMins = tostring( meshLo ), meshMaxs = tostring( meshHi ), worst = verts > 0 and math.max( Off( lo, meshLo ), Off( hi, meshHi ) ) or -1 } )

	-- 3. Trace agreement: PBS's solids against the game's own traces (world and static props).
	local eye = ply:EyePos()
	local n, agree, hitsGame, hitsOurs, oneSided = 0, 0, 0, 0, 0
	local misses = {}
	local walls = {}
	for _ = 1, config.traces or 600 do
		local a, b = RandomPoint( eye, config.radius or 2000 ), RandomPoint( eye, config.radius or 2000 )
		if ( a and b ) then
			n = n + 1
			local tr = GameTrace( a, b )
			local ours = PBS.module.MapTrace( a.x, a.y, a.z, b.x, b.y, b.z )
			local len = a:Distance( b )
			local game = tr.Hit and tr.Fraction or 1
			if ( tr.Hit ) then hitsGame = hitsGame + 1 end
			if ( ours < 1 ) then hitsOurs = hitsOurs + 1 end
			local _, solid = PBS.module.MapTraceInfo( a.x, a.y, a.z, b.x, b.y, b.z )
			local back = !solid and ours < 1 and util.TraceLine( { start = b, endpos = a, mask = MASK, filter = WorldOnly } )
			if ( math.abs( game - ours ) * len <= ( config.tolerance or 4 ) or ( game >= 0.999 and ours >= 0.999 ) ) then
				agree = agree + 1
			elseif ( back and back.HitTexture == "**displacement**" and ours < game ) then
				-- Source's displacement collision is one-sided: a ray from underneath passes
				-- through. PBS blocks both ways, like real ground. Counted on their own.
				oneSided = oneSided + 1
			elseif ( #misses < 16 ) then
				misses[ #misses + 1 ] = { a = tostring( a ), b = tostring( b ), game = game, ours = ours, len = len, tex = tr.HitTexture,
					ent = tostring( tr.Entity ), solid = solid }
			end
			if ( tr.Hit and !tr.StartSolid and #walls < 60 ) then walls[ #walls + 1 ] = { a = a, b = b, tr = tr } end
		end
		if ( n % 50 == 0 ) then Wait( 0 ) end
	end
	Write( { phase = "traces", segments = n, agree = agree, oneSidedTerrain = oneSided, rate = n > 0 and ( agree + oneSided ) / n or 0, hitsGame = hitsGame, hitsOurs = hitsOurs, misses = misses } )

	-- 4. Wall thickness: the game's own measure (trace out of the solid) against PBS's crossing.
	local measured, close, samples = 0, 0, {}
	for _, w in ipairs( walls ) do
		local dir = ( w.b - w.a ):GetNormalized()
		local inside = w.tr.HitPos + dir * 0.5
		local out = util.TraceLine( { start = inside, endpos = inside + dir * 1024, mask = MASK, filter = WorldOnly } )
		if ( out.StartSolid and !out.AllSolid ) then
			local thick = out.FractionLeftSolid * 1024 + 0.5
			local from, to = w.tr.HitPos - dir * 2, w.tr.HitPos + dir * ( thick + 2 )
			local crossings = PBS.module.MapCrossings( from.x, from.y, from.z, to.x, to.y, to.z )
			local ours = crossings[ 1 ] and crossings[ 1 ].metres / 0.0254 or 0
			measured = measured + 1
			if ( math.abs( ours - thick ) <= 2 ) then close = close + 1 end
			if ( #samples < 10 ) then samples[ #samples + 1 ] = { game = thick, ours = ours, material = crossings[ 1 ] and PBS.Materials.list[ crossings[ 1 ].material ] and PBS.Materials.list[ crossings[ 1 ].material ].name } end
		end
	end
	Write( { phase = "thickness", walls = measured, within2 = close, rate = measured > 0 and close / measured or 0, samples = samples } )

	-- 5. Repeatability: the same blocked pair, ten times.
	local pair = walls[ 1 ]
	if ( pair ) then
		local values, lo2, hi2 = {}, math.huge, -math.huge
		for i = 1, 10 do
			local o = PBS.module.OcclusionCompute( pair.a.x, pair.a.y, pair.a.z, pair.b.x, pair.b.y, pair.b.z )
			values[ i ] = o
			lo2, hi2 = math.min( lo2, o ), math.max( hi2, o )
		end
		local _, t1, t2, t3 = PBS.module.OcclusionCompute( pair.a.x, pair.a.y, pair.a.z, pair.b.x, pair.b.y, pair.b.z )
		Write( { phase = "repeat", spread = hi2 - lo2, occlusion = values[ 1 ], transmission = { t1, t2, t3 } } )
	end

	-- 6. Sounds through the engine: one behind a wall (as seen from the listener), one in the open.
	local blockedHandle, openHandle
	local behind
	for _ = 1, 200 do
		local p = RandomPoint( eye, 1500 )
		if ( p and GameTrace( eye, p ).Hit ) then behind = p break end
	end
	if ( behind ) then
		blockedHandle = PBS.Engine.Play( "ambient/machines/machine1_hit1.wav", behind, nil, { level = 80, volume = 0.05, loop = true } )
	end
	local openSpot = eye + ply:GetAimVector() * 120
	openHandle = PBS.Engine.Play( "ambient/machines/machine1_hit1.wav", openSpot, nil, { level = 80, volume = 0.05, loop = true } )
	Wait( 0.5 )
	local bo = blockedHandle and PBS.module.OcclusionOf( blockedHandle )
	local oo = openHandle and PBS.module.OcclusionOf( openHandle )
	Write( { phase = "voices", blocked = bo, open = oo, openIsClear = Open( openSpot ) and !GameTrace( eye, openSpot ).Hit } )
	if ( blockedHandle ) then PBS.Engine.Stop( blockedHandle, 0.05 ) end
	if ( openHandle ) then PBS.Engine.Stop( openHandle, 0.05 ) end

	-- 7. Cost: 48 sounds all over the map at once.
	local handles = {}
	for i = 1, 48 do
		local p = RandomPoint( eye, 3000 )
		if ( p ) then handles[ #handles + 1 ] = PBS.Engine.Play( "ambient/machines/machine1_hit1.wav", p, nil, { level = 75, volume = 0.001, loop = true } ) end
	end
	Wait( 2 )
	local os1 = PBS.module.OcclusionStats()
	Wait( 2 )
	local os2 = PBS.module.OcclusionStats()
	Write( { phase = "cost", sounds = #handles, sources = os2.sources, lastPassMs = os2.lastPassMs, maxPassMs = os2.maxPassMs,
		updatesPerSecond = ( os2.updates - os1.updates ) / 2, samples = GetConVar( "pbs_occlusion_samples" ):GetInt() } )
	for _, h in ipairs( handles ) do PBS.Engine.Stop( h, 0.05 ) end

	-- 8. A door: closed, then opened by the server.
	net.Start( "pbs_m4" ) net.WriteString( "door" ) net.SendToServer()
	local door
	WaitFor( function()
		for _, e in ipairs( ents.FindByClass( "prop_door_rotating" ) ) do
			if ( e:GetNWBool( "pbs_m4_door" ) ) then door = e return true end
		end
	end, 5 )
	if ( IsValid( door ) ) then
		WaitFor( function() return map.objects[ door:EntIndex() ] != nil end, 3 )
		local mins, maxs = door:OBBMins(), door:OBBMaxs()
		local size = maxs - mins
		local axis = size.x < size.y and ( size.x < size.z and door:GetForward() or door:GetUp() ) or ( size.y < size.z and -door:GetRight() or door:GetUp() )
		local centre = door:LocalToWorld( ( mins + maxs ) * 0.5 )
		local a, b = centre + axis * 40, centre - axis * 40
		local closed = PBS.module.OcclusionCompute( a.x, a.y, a.z, b.x, b.y, b.z )
		net.Start( "pbs_m4" ) net.WriteString( "open" ) net.SendToServer()
		Wait( 3 )
		local opened = PBS.module.OcclusionCompute( a.x, a.y, a.z, b.x, b.y, b.z )
		net.Start( "pbs_m4" ) net.WriteString( "close" ) net.SendToServer()
		Wait( 3 )
		local closedAgain = PBS.module.OcclusionCompute( a.x, a.y, a.z, b.x, b.y, b.z )
		Write( { phase = "door", tracked = map.objects[ door:EntIndex() ] != nil, closed = closed, opened = opened, closedAgain = closedAgain } )
	else
		Write( { phase = "door", tracked = false, error = "no door" } )
	end

	-- 9. The map window's actions: cancel mid-way, rescan, delete files.
	map.Start()
	Wait( 0 )
	map.Cancel()
	local cancelled = map.state.phase
	map.Start()
	local rescanned = WaitFor( function() return map.state.phase == "active" end, config.timeout or 180 )
	local hadObj = file.Exists( objName, "DATA" )
	local deleted = map.DeleteFiles()
	Write( { phase = "window", cancelled = cancelled, rescanned = rescanned, seconds = map.state.seconds, hadObj = hadObj,
		deleted = deleted, objGone = !file.Exists( objName, "DATA" ) } )
end

hook.Add( "Think", "pbs_m4_runner", function()
	if ( !co or SysTime() < wake ) then return end
	if ( coroutine.status( co ) == "dead" ) then
		co = nil
		Write( { phase = "done" } )
		file.Write( "pbs_test/m4_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
		return
	end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { phase = "error", err = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/m4_done.txt", "error" )
	end
end )

hook.Add( "InitPostEntity", "pbs_m4_test", function()
	timer.Simple( config.delay or 5, function() co = coroutine.create( Run ) end )
end )
