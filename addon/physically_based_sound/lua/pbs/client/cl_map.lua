-- Map processing (plan A14, A15): reads the map's BSP through GMod's file system, collects
-- static prop collision hulls, has the module build the sound geometry on a worker thread,
-- assigns materials and turns occlusion on. Also keeps moving geometry (doors, trains,
-- breakables) in step with their entities.
--
-- Runs by itself when a map loads. Commands: pbs_map (window), pbs_map_rescan,
-- pbs_map_cancel, pbs_map_delete.

PBS.Map = PBS.Map or {}
local Map = PBS.Map

local cv = {
	auto = CreateClientConVar( "pbs_map_auto", "1", true, false, "Process each map automatically when it loads." ),
	occlusion = CreateClientConVar( "pbs_occlusion", "1", true, false, "Walls and objects block and muffle sound." ),
	thickness = CreateClientConVar( "pbs_occlusion_thickness", "1", true, false, "Thicker walls muffle more." ),
	samples = CreateClientConVar( "pbs_occlusion_samples", "16", true, false, "Rays per sound for occlusion (1-64).", 1, 64 ),
	floor = CreateClientConVar( "pbs_occlusion_floor", "1", true, false, "How much of a sound comes through the walls themselves (1 = as worked out, 2 = twice as much, 0 = none; ways round them stay).", 0, 4 ),
	bend = CreateClientConVar( "pbs_occlusion_bend", "1", true, false, "Sound bends around corners and through doorways (no baking needed).", 0, 1 ),
	cornerSearch = CreateClientConVar( "pbs_corner_search", "0", true, false, "How hard the corner search looks for a way round (0 = normal, 1 = thorough).", 0, 1 ),
	reverb = CreateClientConVar( "pbs_reverb", "1", true, false, "Room reverb and outdoor echo from the map's geometry." ),
	reverbLevel = CreateClientConVar( "pbs_reverb_level", "1", true, false, "Reverb strength (1 = default, 3 dB under physical; 0 = none).", 0, 4 ),
	reverbRays = CreateClientConVar( "pbs_reverb_rays", "4096", true, false, "Rays per reverb simulation (more = smoother, costs more CPU).", 512, 16384 ),
	reverbBounces = CreateClientConVar( "pbs_reverb_bounces", "64", true, false, "Reflections followed per ray (fewer cuts the tail short).", 8, 64 ),
	reverbDuration = CreateClientConVar( "pbs_reverb_duration", "3", true, false, "Seconds of reverb simulated around you (its first 0.4 s are convolved as exact echoes; PBS's reverb rings on after them).", 0.5, 3 ),
	reverbRate = CreateClientConVar( "pbs_reverb_rate", "6", true, false, "Reverb updates per second.", 1, 30 ),
	pathing = CreateClientConVar( "pbs_pathing", "1", true, false, "Experimental: sound finds its way around corners (bakes each map once, then cached)." ),
	pathingSpacing = CreateClientConVar( "pbs_pathing_spacing", "3", true, false, "Metres between pathing probes (smaller = finer, slower bake).", 1, 10 ),
	pathingForce = CreateClientConVar( "pbs_pathing_force", "0", false, false, "Tests: pathing on for this session without changing the saved setting." ),
	objects = CreateClientConVar( "pbs_objects", "1", true, false, "Cars, props and contraptions block sound: 0 = off, 1 = normal, 2 = strong.", 0, 2 ),
	reverbSpots = CreateClientConVar( "pbs_reverb_spots", "0", true, false, "Experimental: loud sounds (shots, explosions, hard impacts) get the reverb of where they are, not only of where you are." ),
	reverbSpotsForce = CreateClientConVar( "pbs_reverb_spots_force", "0", false, false, "Tests: reverb spots on for this session without changing the saved setting." ),
	farEcho = CreateClientConVar( "pbs_far_echo", "1", true, false, "Gunfire and explosions echo back from distant buildings, cliffs and hills (0 = off, 1 = natural, 2 = strong).", 0, 2 ),
	horizon = CreateClientConVar( "pbs_far_horizon", "1", true, false, "Where a map is open sky to its edge, a faint echo from the land beyond, like real tree lines and hills (0 = off, 1 = natural, 2 = strong).", 0, 2 ),
}

-- The saved settings' version, brought up to the latest in one go, each step in turn. Round 14:
-- a fresh install (version 0) went only to 3 here, so the steps for 5 and 6 ran on the second
-- launch and put back pathing and the speed of sound the player had switched off in the first.
local version = GetConVar( "pbs_settings_version" )
local savedVersion = version and version:GetInt() or 10
-- Version 3: test builds saved earlier reverb defaults (16 bounces cut the tail short); put the
-- map and reverb settings back to their defaults once.
if ( savedVersion < 3 ) then for _, c in pairs( cv ) do c:Revert() end end
-- Version 4: the reverb window went from 2 to 3 s (far echoes on big maps were cut off).
if ( savedVersion < 4 and cv.reverbDuration:GetFloat() == 2 ) then RunConsoleCommand( "pbs_reverb_duration", "3" ) end
-- Version 5: baked sound around corners is on by default (round 8 answer 3b).
if ( savedVersion < 5 ) then RunConsoleCommand( "pbs_pathing", "1" ) end
-- Version 6: speed of sound on for far loud sounds by default (round 8, answer 20b).
if ( savedVersion < 6 and GetConVar( "pbs_speed_of_sound" ) and GetConVar( "pbs_speed_of_sound" ):GetInt() == 0 ) then RunConsoleCommand( "pbs_speed_of_sound", "1" ) end
-- Version 7 (beta10): the Light preset keeps the new effects off.
if ( savedVersion > 0 and savedVersion < 7 and cv.samples:GetInt() == 8 and cv.reverbRays:GetInt() == 1024 ) then
	RunConsoleCommand( "pbs_early", "0" )
	RunConsoleCommand( "pbs_objects", "0" )
end
-- New maps bake by themselves (it asked before; the owner's answer of 2026-12-22).
if ( savedVersion > 0 and savedVersion < 7 ) then RunConsoleCommand( "pbs_bake_auto", "1" ) end
-- Version 9 (beta14): "Through walls" did nothing in beta13. Moved then and forgotten, it would now open or
-- shut every wall.
if ( savedVersion < 9 ) then cv.floor:Revert() end
-- Version 10 (beta15): the Light preset turned "Walls and floors carry sound" off. Real walls need it (steps
-- upstairs would be gone), and it costs next to nothing.
if ( savedVersion > 0 and savedVersion < 10 and cv.samples:GetInt() == 8 and cv.reverbRays:GetInt() == 1024 and PBS.cvars.walls:GetFloat() == 0 ) then RunConsoleCommand( "pbs_wall_sound", "1" ) end
if ( savedVersion < 10 ) then RunConsoleCommand( "pbs_settings_version", "10" ) end

local READ_BUDGET = 4 * 1024 * 1024   -- BSP bytes read per frame
local PROP_BUDGET = 4                 -- prop models measured per frame
local FLOOR = { 0.18, 0.08, 0.03 }    -- per band at pbs_occlusion_floor 1
local FLOOR_BENDING = { 0.07, 0.03, 0.01 }   -- with bending on, the floor only stands for what it doesn't find

Map.state = { phase = "idle", progress = 0, message = "", stats = nil, startTime = 0, seconds = 0 }
local job       -- coroutine while reading and measuring

local function SetPhase( phase, message, progress )
	-- Each step in the console as it starts, with the time so far: a map that hangs or crashes
	-- the game shows where (round 10: gm_boreas froze while PBS processed it).
	if ( phase != Map.state.phase and phase != "idle" ) then
		MsgN( string.format( "[PBS] %s: %s (%.1f s)", game.GetMap(), message or phase, SysTime() - ( Map.state.startTime or SysTime() ) ) )
	end
	Map.state.phase = phase
	Map.state.message = message or ""
	if ( progress ) then Map.state.progress = progress end
end

function Map.PushSettings()
	if ( !PBS.module or !PBS.module.SetOcclusionSettings ) then return end
	-- The floor stands in for sound finding its way around obstacles; with pathing on, the
	-- paths do that, so only what really gets through the wall is left.
	local pathing = cv.pathing:GetBool() or cv.pathingForce:GetBool()
	local f = pathing and 0 or cv.floor:GetFloat()
	local bending = cv.bend:GetBool()
	local floor = bending and FLOOR_BENDING or FLOOR
	PBS.module.SetOcclusionSettings( {
		enabled = cv.occlusion:GetBool(),
		thickness = cv.thickness:GetBool(),
		samples = cv.samples:GetInt(),
		floor = { math.min( 1, floor[ 1 ] * f ), math.min( 1, floor[ 2 ] * f ), math.min( 1, floor[ 3 ] * f ) },
		bending = bending,
		cornerSearch = cv.cornerSearch:GetInt(),
		early = PBS.cvars.early:GetInt(),
		things = cv.objects:GetFloat(),
		through = cv.floor:GetFloat(),
		walls = PBS.cvars.walls:GetFloat() > 0,
		blocks = PBS.cvars.wallsBlock:GetBool(),
		farCorners = PBS.cvars.farCorners:GetFloat(),
	} )
	if ( PBS.module.SetReverbSettings ) then
		PBS.module.SetReverbSettings( {
			enabled = cv.reverb:GetBool(),
			level = cv.reverbLevel:GetFloat() * PBS.REVERB_TRIM,
			rays = cv.reverbRays:GetInt(),
			bounces = cv.reverbBounces:GetInt(),
			-- Round 11: Steam Audio still simulates the whole window (its reverb time estimate needs
			-- it), but only the first 0.4 s of its response is convolved (the early reflections,
			-- exact); PBS's own reverb, fed by it, carries the tail at the room's reverb time. With 64
			-- bounces the response ran dry at 0.6-0.7 s in small or hard rooms and the reverb fell off
			-- a cliff into silence (endings.md P6). Echoes from far away are the far echo's.
			duration = cv.reverbDuration:GetFloat(),
			transition = math.min( 0.4, cv.reverbDuration:GetFloat() ),
			rate = cv.reverbRate:GetFloat(),
			perSource = cv.reverbSpots:GetBool() or cv.reverbSpotsForce:GetBool(),
			farEcho = cv.farEcho:GetFloat(),
			horizon = cv.horizon:GetFloat(),
		} )
	end
	if ( PBS.module.SetPathingSettings ) then
		PBS.module.SetPathingSettings( { enabled = pathing, spacing = cv.pathingSpacing:GetFloat() } )
	end
end
for name, c in pairs( cv ) do
	if ( name != "auto" ) then cvars.AddChangeCallback( c:GetName(), function() Map.PushSettings() end, "pbs_map" ) end
end
cvars.AddChangeCallback( "pbs_early", function() Map.PushSettings() end, "pbs_map" )
cvars.AddChangeCallback( "pbs_wall_sound", function() Map.PushSettings() end, "pbs_map" )
cvars.AddChangeCallback( "pbs_walls_block", function() Map.PushSettings() end, "pbs_map" )
cvars.AddChangeCallback( "pbs_far_corners", function() Map.PushSettings() end, "pbs_map" )
cvars.AddChangeCallback( "pbs_objects", function( _, old, new )
	if ( Map.state.phase == "active" and ( ( tonumber( old ) or 0 ) > 0 ) != ( ( tonumber( new ) or 0 ) > 0 ) ) then Map.RefreshObjects() end
end, "pbs_map_objects" )

--
-- Reading the BSP
--
local LUMPS = { 0, 1, 2, 3, 5, 6, 7, 10, 12, 13, 14, 17, 18, 19, 21, 26, 33, 35, 41, 43, 44 }   -- 21, 41: areaportals (round 12; not in the map's version hash)

local function ReadBsp()
	local path = "maps/" .. game.GetMap() .. ".bsp"
	local f = file.Open( path, "rb", "GAME" )
	if ( !f ) then return false, "can't open " .. path end
	if ( f:Read( 4 ) != "VBSP" ) then f:Close() return false, path .. " is not a VBSP file" end
	local version = f:ReadLong()
	local dir = {}
	for i = 0, 63 do
		dir[ i ] = { ofs = f:ReadLong(), len = f:ReadLong(), version = f:ReadLong(), fourCC = f:ReadLong() }
	end
	PBS.module.MapBegin( version, game.GetMap() )

	local total, done = 0, 0
	for _, i in ipairs( LUMPS ) do total = total + math.max( 0, dir[ i ].len ) end
	local budget = READ_BUDGET
	for _, i in ipairs( LUMPS ) do
		local d = dir[ i ]
		local parts = {}
		if ( d.len > 0 ) then
			f:Seek( d.ofs )
			local left = d.len
			while ( left > 0 ) do
				local n = math.min( left, budget, 1024 * 1024 )
				parts[ #parts + 1 ] = f:Read( n ) or ""
				left = left - n
				done = done + n
				budget = budget - n
				if ( budget <= 0 ) then
					SetPhase( "reading", "Reading the map", 0.2 * done / math.max( 1, total ) )
					coroutine.yield()
					budget = READ_BUDGET
				end
			end
		end
		PBS.module.MapLump( i, d.ofs, d.version, d.fourCC, table.concat( parts ) )
	end
	f:Close()
	return true
end

--
-- Static prop hulls, measured from the model's collision mesh
--
local hullCache = {}   -- model -> { hulls = {...}, surface = "metal" } or false

local function BoxHull( mins, maxs )
	local c = {
		Vector( mins.x, mins.y, mins.z ), Vector( maxs.x, mins.y, mins.z ), Vector( maxs.x, maxs.y, mins.z ), Vector( mins.x, maxs.y, mins.z ),
		Vector( mins.x, mins.y, maxs.z ), Vector( maxs.x, mins.y, maxs.z ), Vector( maxs.x, maxs.y, maxs.z ), Vector( mins.x, maxs.y, maxs.z ),
	}
	local faces = { { 1, 2, 3 }, { 1, 3, 4 }, { 5, 7, 6 }, { 5, 8, 7 }, { 1, 5, 6 }, { 1, 6, 2 }, { 2, 6, 7 }, { 2, 7, 3 }, { 3, 7, 8 }, { 3, 8, 4 }, { 4, 8, 5 }, { 4, 5, 1 } }
	local flat = {}
	for _, t in ipairs( faces ) do
		for _, k in ipairs( t ) do
			flat[ #flat + 1 ] = c[ k ].x flat[ #flat + 1 ] = c[ k ].y flat[ #flat + 1 ] = c[ k ].z
		end
	end
	return flat
end

-- Collision hulls of a model in model space: { { x, y, z, ... }, ... }, and its surfaceprop.
-- A model bigger than this is left out: gm_boreas puts whole stretches of forest into single
-- models 16,000 units across, and spawning one with physics to read its shape froze the game
-- (round 10). Its size is read first from a model without physics.
local MAX_MEASURED_SIZE = 4096
function Map.ModelHulls( model, solid )
	local cached = hullCache[ model ]
	if ( cached != nil ) then return cached end
	local probe = ClientsideModel( model, RENDERGROUP_OTHER )
	if ( IsValid( probe ) ) then
		local mins, maxs = probe:GetModelBounds()
		probe:Remove()
		local size = ( mins and maxs ) and math.max( maxs.x - mins.x, maxs.y - mins.y, maxs.z - mins.z ) or 0
		if ( size > MAX_MEASURED_SIZE ) then
			MsgN( string.format( "[PBS] %s: left out of the sound geometry, %d units across (too big to measure)", model, size ) )
			hullCache[ model ] = false
			return false
		end
	end
	local result = false
	local ent = ents.CreateClientProp( model )
	if ( IsValid( ent ) ) then
		ent:Spawn()
		local phys = ent:GetPhysicsObject()
		local surface = IsValid( phys ) and phys:GetMaterial() or "default"
		local hulls = {}
		if ( solid != 2 and IsValid( phys ) ) then
			for _, convex in ipairs( phys:GetMeshConvexes() or {} ) do
				local flat = {}
				for _, v in ipairs( convex ) do
					local p = isvector( v ) and v or v.pos
					if ( p ) then flat[ #flat + 1 ] = p.x flat[ #flat + 1 ] = p.y flat[ #flat + 1 ] = p.z end
				end
				if ( #flat >= 36 ) then hulls[ #hulls + 1 ] = flat end
			end
		end
		if ( #hulls == 0 ) then
			-- SOLID_BBOX, or no physics mesh: the model's box.
			local mins, maxs = ent:GetModelBounds()
			if ( mins and maxs and ( maxs - mins ):LengthSqr() > 1 ) then hulls[ 1 ] = BoxHull( mins, maxs ) end
		end
		ent:Remove()
		if ( #hulls > 0 ) then result = { hulls = hulls, surface = surface } end
	end
	hullCache[ model ] = result
	return result
end

local debugMap = CreateClientConVar( "pbs_debug_map", "0", false, false, "Tests: print each step of reading the map, down to each prop model.", 0, 1 )
local function MeasureProps( models )
	local names = table.GetKeys( models )
	table.sort( names )
	local n = 0
	if ( debugMap:GetBool() ) then MsgN( "[PBS] ", #names, " prop models to measure" ) end
	for i, model in ipairs( names ) do
		if ( debugMap:GetBool() ) then MsgN( "[PBS] prop ", i, ": ", model ) end
		local h = Map.ModelHulls( model, models[ model ] )
		if ( h ) then PBS.module.MapPropModel( model, h.surface, h.hulls ) end
		n = n + 1
		if ( n >= PROP_BUDGET ) then
			n = 0
			SetPhase( "props", "Measuring props", 0.2 + 0.2 * i / math.max( 1, #names ) )
			coroutine.yield()
		end
	end
end

--
-- The whole job
--
local function Run()
	Map.state.startTime = SysTime()
	Map.state.stats = nil
	SetPhase( "reading", "Reading the map", 0 )
	local ok, err = ReadBsp()
	if ( !ok ) then return SetPhase( "failed", err ) end

	local parsed, info = PBS.module.MapParse()
	if ( !parsed ) then return SetPhase( "failed", "Couldn't read the map: " .. tostring( info ) ) end
	Map.state.info = info
	for _, w in ipairs( info.warnings or {} ) do MsgN( "[PBS] map: ", w ) end

	SetPhase( "props", "Measuring props", 0.2 )
	MeasureProps( info.propModels or {} )

	if ( !PBS.module.MapBuild() ) then return SetPhase( "failed", "Couldn't start building" ) end
	SetPhase( "building", "Building", 0.4 )
	while ( true ) do
		local phase, progress, buildErr = PBS.module.MapStatus()
		if ( phase == "built" ) then break end
		if ( phase == "failed" or phase == "cancelled" ) then return SetPhase( phase, buildErr != "" and buildErr or phase ) end
		SetPhase( "building", "Building", 0.4 + 0.55 * progress )
		coroutine.yield()
	end

	SetPhase( "materials", "Materials", 0.95 )
	PBS.Materials.LoadOverrides()
	local surfaces = PBS.module.MapSurfaces()
	local indices, byMaterial, byMethod = PBS.Materials.ResolveAll( surfaces )
	Map.PushSettings()
	if ( !PBS.module.MapActivate( PBS.Materials.Table(), indices ) ) then return SetPhase( "failed", "Couldn't activate the map" ) end

	Map.state.stats = PBS.module.MapStats()
	Map.state.byMaterial, Map.state.byMethod = byMaterial, byMethod
	Map.state.seconds = SysTime() - Map.state.startTime
	SetPhase( "active", "Ready", 1 )
	MsgN( string.format( "[PBS] %s: sound geometry ready in %.1f s (%d brushes, %d props, %d triangles)",
		game.GetMap(), Map.state.seconds, Map.state.stats.brushesBlock or 0, Map.state.stats.propsPlaced or 0, Map.state.stats.triangles or 0 ) )
	Map.RefreshObjects()
end

function Map.Start()
	if ( !PBS.engineReady or !PBS.module or !PBS.module.MapBegin ) then return false end
	Map.Cancel()
	job = coroutine.create( Run )
	return true
end

function Map.Cancel()
	job = nil
	if ( PBS.module and PBS.module.MapCancel ) then PBS.module.MapCancel() end
	if ( Map.state.phase != "active" and Map.state.phase != "idle" ) then SetPhase( "cancelled", "Cancelled" ) end
end

function Map.Clear()
	job = nil
	if ( PBS.module and PBS.module.MapClear ) then PBS.module.MapClear() end
	Map.objects = {}
	Map.things.list, Map.things.at, Map.things.count = {}, {}, 0
	SetPhase( "idle", "", 0 )
end

-- Removes this map's exported files (the scene OBJ; the cache from M5 goes here too).
function Map.DeleteFiles()
	local deleted = 0
	for _, dir in ipairs( { "pbs/obj/", "pbs/cache/" } ) do
		local files = file.Find( dir .. game.GetMap() .. "*", "DATA" )
		for _, f in ipairs( files or {} ) do
			file.Delete( dir .. f )
			deleted = deleted + 1
		end
	end
	return deleted
end

PBS.Hook( "Think", "pbs_map_job", function()
	if ( !job ) then return end
	local ok, err = coroutine.resume( job )
	if ( !ok ) then
		job = nil
		SetPhase( "failed", tostring( err ) )
		ErrorNoHaltWithStack( "[PBS] map processing: " .. tostring( err ) .. "\n" )
	elseif ( coroutine.status( job ) == "dead" ) then
		job = nil
	end
end )

-- Start whenever the engine starts (map load, or PBS switched back on); the module forgets
-- the map when the engine stops.
hook.Add( "PBS_EngineStarted", "pbs_map", function()
	Map.PushSettings()
	if ( cv.auto:GetBool() ) then timer.Simple( 0, Map.Start ) end
end )
hook.Add( "PBS_EngineStopped", "pbs_map", function()
	job = nil
	Map.objects = {}
	Map.things.list, Map.things.at, Map.things.count = {}, {}, 0
	SetPhase( "idle", "", 0 )
end )

--
-- Moving geometry: brush entities whose model the module kept (doors, trains, breakables),
-- prop doors, and things (cars, props, parts of contraptions: below).
--
Map.objects = {}   -- entIndex -> { ent, pos, ang, thing }

local function Pose( ent )
	return ent:GetPos(), ent:GetAngles()
end

--
-- Things: cars, props and parts of contraptions (beta10, plan P2). Whatever could block sound is
-- listed when it appears. A few of the list are looked at each frame, and those near you go to
-- the module, up to a number; with more than that around, the reach shrinks. They only block
-- sound: the reverb leaves them out (rebuilding its scene for each one that moved made this too
-- dear before).
--
local THINGS_MOST = 256       -- in the module at once (1.7 ms of background work a pass at 384)
local THINGS_REACH = 2500     -- units
local THING_SIZE = 24         -- units: its second-longest side; sound goes round anything smaller
local Things = { list = {}, at = {}, step = 0, count = 0, reach = THINGS_REACH, crowded = false, nextMeasure = 0 }
Map.things = Things

-- What of an entity never changes: a model with a size worth it, and not alive.
local NOT_THINGS = { prop_door_rotating = true, prop_vehicle_prisoner_pod = true }
local function CouldBlock( ent )
	if ( ent:EntIndex() <= 0 or NOT_THINGS[ ent:GetClass() ] or ent:IsPlayer() or ent:IsNPC() or ent:IsNextBot() or ent:IsWeapon() or ent:IsRagdoll() ) then return false end
	if ( !string.EndsWith( string.lower( ent:GetModel() or "" ), ".mdl" ) ) then return false end
	local size = ent:OBBMaxs() - ent:OBBMins()
	local x, y, z = size.x, size.y, size.z
	if ( x + y + z - math.max( x, y, z ) - math.min( x, y, z ) < THING_SIZE ) then return false end
	-- A prop that moves by an animation (a map's gate) has the shape of its first frame only.
	if ( string.StartWith( ent:GetClass(), "prop_dynamic" ) and ( ent:GetSequenceCount() or 0 ) > 1 ) then return false end
	return true
end

-- The entity it all hangs on: a car for its seats, wheels and guns.
function Map.RootOf( ent )
	for _ = 1, 8 do
		local parent = ent:GetParent()
		if ( !IsValid( parent ) ) then break end
		ent = parent
	end
	return ent
end

-- What a sound belongs to, for the module: a car doesn't block its own engine, nor the shots and
-- voices of who sits in it. Known before the car itself is tracked: an engine's loop can start
-- first. 0: none.
function Map.GroupOf( ent )
	if ( !cv.objects:GetBool() or !IsValid( ent ) ) then return 0 end
	if ( ent:IsWeapon() and IsValid( ent:GetOwner() ) ) then ent = ent:GetOwner() end
	if ( ent:IsPlayer() and ent:InVehicle() and IsValid( ent:GetVehicle() ) ) then ent = ent:GetVehicle() end
	return math.max( 0, Map.RootOf( ent ):EntIndex() )
end

local function ListThing( ent )
	local index = ent:EntIndex()
	local at = Things.at[ index ]
	if ( at ) then
		Things.list[ at ].ent = ent   -- made anew by a full update from the server
		return
	end
	if ( !CouldBlock( ent ) ) then return end
	Things.list[ #Things.list + 1 ] = { ent = ent, index = index }
	Things.at[ index ] = #Things.list
end

local function UnlistThing( index )
	local at = Things.at[ index ]
	if ( !at ) then return end
	local last = #Things.list
	Things.list[ at ] = Things.list[ last ]
	Things.at[ Things.list[ at ].index ] = at
	Things.list[ last ] = nil
	Things.at[ index ] = nil
end

local function DropThing( index )
	local o = Map.objects[ index ]
	if ( !o or !o.thing ) then return end
	Map.objects[ index ] = nil
	Things.count = Things.count - 1
	if ( PBS.module and PBS.module.ObjectRemove ) then PBS.module.ObjectRemove( index ) end
end

local function PlaceThing( ent, index )
	local model = ent:GetModel()
	local pos, ang = Pose( ent )
	local group = Map.RootOf( ent ):EntIndex()
	if ( !PBS.module.ObjectProp( index, model, group, pos.x, pos.y, pos.z, ang.p, ang.y, ang.r ) ) then
		-- A model PBS hasn't seen: reading its shape can take a few ms, so not one after the other.
		local now = SysTime()
		if ( now < Things.nextMeasure ) then return end
		local h = Map.ModelHulls( model, 6 )
		if ( h ) then PBS.module.ObjectShape( model, PBS.Materials.IndexOfSurfaceProp( h.surface ), h.hulls ) end
		Things.nextMeasure = SysTime() + math.max( 0.05, 20 * ( SysTime() - now ) )
		if ( !h or !PBS.module.ObjectProp( index, model, group, pos.x, pos.y, pos.z, ang.p, ang.y, ang.r ) ) then
			UnlistThing( index )   -- no shape to block with
			return
		end
	end
	Map.objects[ index ] = { ent = ent, pos = pos, ang = ang, thing = true, still = 0, group = group }
	Things.count = Things.count + 1
end

local function StepThings()
	local n = #Things.list
	if ( n == 0 ) then return end
	local eye = PBS.Engine.ListenerPos()
	for _ = 1, math.Clamp( math.ceil( n * FrameTime() ), 1, 24 ) do   -- the whole list about once a second
		Things.step = Things.step + 1
		if ( Things.step > #Things.list ) then
			Things.step = 1
			if ( Things.crowded ) then Things.reach = math.max( 400, Things.reach * 0.85 )
			elseif ( Things.count < 0.7 * THINGS_MOST ) then Things.reach = math.min( THINGS_REACH, Things.reach * 1.1 ) end
			Things.crowded = false
		end
		local t = Things.list[ Things.step ]
		if ( !t ) then return end
		local ent, index = t.ent, t.index
		local o = Map.objects[ index ]
		local wanted = IsValid( ent ) and !ent:IsDormant() and ent:GetSolid() == SOLID_VPHYSICS and !ent:GetNoDraw()
			and ent:GetPos():Distance( eye ) - ent:BoundingRadius() < Things.reach * ( o and 1.15 or 1 )
		if ( !wanted ) then
			DropThing( index )
		elseif ( !o ) then
			if ( Things.count < THINGS_MOST ) then PlaceThing( ent, index ) else Things.crowded = true end
		elseif ( o.group != Map.RootOf( ent ):EntIndex() ) then
			DropThing( index )   -- parented to something else since
			PlaceThing( ent, index )
		end
	end
end

local function Track( ent )
	if ( !IsValid( ent ) or Map.state.phase != "active" ) then return end
	local index = ent:EntIndex()
	local o = Map.objects[ index ]
	if ( o and o.ent == ent ) then return end
	if ( o ) then
		-- The one known by this number is gone (a full update makes them all anew).
		DropThing( index )
		if ( Map.objects[ index ] ) then
			Map.objects[ index ] = nil
			PBS.module.ObjectRemove( index )
		end
	end
	local model = ent:GetModel() or ""
	local brush = tonumber( string.match( model, "^%*(%d+)$" ) or "" )
	local pos, ang = Pose( ent )
	if ( brush ) then
		if ( !Map.dynamicModels or !Map.dynamicModels[ brush ] ) then return end
		PBS.module.ObjectModel( index, brush, pos.x, pos.y, pos.z, ang.p, ang.y, ang.r, Map.RootOf( ent ):EntIndex() )
	elseif ( ent:GetClass() == "prop_door_rotating" ) then
		local h = Map.ModelHulls( model, 6 )
		if ( !h ) then return end
		PBS.module.ObjectHulls( index, PBS.Materials.IndexOfSurfaceProp( h.surface ), h.hulls, pos.x, pos.y, pos.z, ang.p, ang.y, ang.r )
	else
		if ( cv.objects:GetBool() and PBS.module.ObjectProp ) then ListThing( ent ) end
		return
	end
	Map.objects[ index ] = { ent = ent, pos = pos, ang = ang }
end

function Map.RefreshObjects()
	if ( PBS.module and PBS.module.ObjectRemove ) then
		for index in pairs( Map.objects or {} ) do PBS.module.ObjectRemove( index ) end
	end
	Map.objects = {}
	Things.list, Things.at, Things.step, Things.count, Things.reach, Things.crowded = {}, {}, 0, 0, THINGS_REACH, false
	Map.ownVehicle = nil
	Map.dynamicModels = {}
	for _, m in ipairs( ( Map.state.stats and Map.state.stats.dynamic ) or {} ) do Map.dynamicModels[ m ] = true end
	for _, ent in ipairs( ents.GetAll() ) do Track( ent ) end
end

PBS.Hook( "NetworkEntityCreated", "pbs_map_objects", function( ent ) timer.Simple( 0, function() Track( ent ) end ) end )

PBS.Hook( "EntityRemoved", "pbs_map_objects", function( ent, fullUpdate )
	if ( fullUpdate ) then return end
	local index = ent:EntIndex()
	DropThing( index )
	UnlistThing( index )
	if ( Map.objects[ index ] ) then
		Map.objects[ index ] = nil
		if ( PBS.module and PBS.module.ObjectRemove ) then PBS.module.ObjectRemove( index ) end
	end
end )

-- A toggled wall (func_brush, func_wall_toggle) switched off stops being sent to clients: it goes
-- dormant instead of being removed, and its occluder would keep muffling a doorway the server
-- says is open (review 2026-11-08). It goes with the transmission and comes back with it.
local TOGGLED = { func_brush = true, func_wall_toggle = true }
PBS.Hook( "NotifyShouldTransmit", "pbs_map_objects", function( ent, should )
	if ( !IsValid( ent ) ) then return end
	if ( !should ) then DropThing( ent:EntIndex() ) end   -- where it is now isn't known: it stops blocking
	if ( !TOGGLED[ ent:GetClass() ] ) then return end
	local index = ent:EntIndex()
	if ( !should and Map.objects[ index ] ) then
		Map.objects[ index ] = nil
		if ( PBS.module and PBS.module.ObjectRemove ) then PBS.module.ObjectRemove( index ) end
	elseif ( should ) then
		timer.Simple( 0, function() Track( ent ) end )
	end
end )

-- Moving objects are looked at 20 times a second each (spread over the frames) and sent when
-- they moved by more than half a unit or turned by more than half a degree. Asleep physics
-- objects are skipped (each look makes a little Lua garbage: a position and an angle). The time
-- is tested first: an object not due this frame costs no call (round 14). A thing that has stood
-- still for half a second is looked at 4 times a second until it moves (beta10).
PBS.Hook( "Think", "pbs_map_objects", function()
	local now = SysTime()
	if ( Map.state.phase == "active" and cv.objects:GetBool() and PBS.module.ObjectProp ) then
		StepThings()
		-- What you sit in blocks nothing for you: its cabin's muffling (pbs_vehicle_muffle) does that.
		local ply = LocalPlayer()
		local mine = IsValid( ply ) and ply:InVehicle() and Map.GroupOf( ply ) or 0
		if ( mine != Map.ownVehicle ) then
			Map.ownVehicle = mine
			PBS.module.SetOwnVehicle( mine )
		end
	end
	for index, o in pairs( Map.objects ) do
		local ent = o.ent
		if ( now >= ( o.next or 0 ) and IsValid( ent ) ) then
			o.next = now + ( o.thing and o.still > 10 and 0.25 or 0.05 )
			local phys = !o.thing and ent:GetMoveType() == MOVETYPE_VPHYSICS and ent:GetPhysicsObject()
			if ( !( phys and IsValid( phys ) and phys:IsAsleep() and o.sent ) ) then
				local pos, ang = Pose( ent )
				local op, oa = o.pos, o.ang
				if ( pos:DistToSqr( op ) > 0.25 or math.abs( math.AngleDifference( ang.p, oa.p ) ) + math.abs( math.AngleDifference( ang.y, oa.y ) ) + math.abs( math.AngleDifference( ang.r, oa.r ) ) > 0.5 ) then
					o.pos, o.ang = pos, ang
					PBS.module.ObjectMove( index, pos.x, pos.y, pos.z, ang.p, ang.y, ang.r )
					o.still = 0
				elseif ( o.thing ) then
					o.still = o.still + 1
				end
				o.sent = true
			end
		end
	end
end )

--
-- Commands and the progress line
--
concommand.Add( "pbs_map_rescan", function() Map.Start() end )
concommand.Add( "pbs_map_cancel", function() Map.Cancel() end )
concommand.Add( "pbs_map_delete", function()
	local n = Map.DeleteFiles()
	MsgN( "[PBS] deleted ", n, " file(s) for ", game.GetMap() )
end )

PBS.Hook( "HUDPaint", "pbs_map_progress", function()
	local s = Map.state
	if ( s.phase == "idle" or s.phase == "active" or s.phase == "cancelled" ) then return end
	local text = s.phase == "failed" and ( "PBS: " .. s.message ) or string.format( "PBS: %s %d%%", s.message, math.floor( s.progress * 100 ) )
	draw.SimpleTextOutlined( text, "DermaDefault", ScrW() - 16, 16, color_white, TEXT_ALIGN_RIGHT, TEXT_ALIGN_TOP, 1, color_black )
end )

-- The window: status, progress, cancel, rescan, delete.
concommand.Add( "pbs_map", function()
	if ( IsValid( Map.window ) ) then Map.window:Remove() end
	local f = vgui.Create( "DFrame" )
	Map.window = f
	f:SetTitle( "Physically Based Sound: map" )
	f:SetSize( 380, 236 )
	f:Center()
	f:MakePopup()

	local status = vgui.Create( "DLabel", f )
	status:SetPos( 12, 32 )
	status:SetSize( 356, 40 )
	status:SetWrap( true )

	local bar = vgui.Create( "DProgress", f )
	bar:SetPos( 12, 76 )
	bar:SetSize( 356, 18 )

	local details = vgui.Create( "DLabel", f )
	details:SetPos( 12, 98 )
	details:SetSize( 356, 80 )
	details:SetWrap( true )

	local function Button( label, x, fn )
		local b = vgui.Create( "DButton", f )
		b:SetText( label )
		b:SetPos( x, 192 )
		b:SetSize( 112, 30 )
		b.DoClick = fn
		return b
	end
	Button( "Cancel", 12, function() Map.Cancel() end )
	Button( "Rescan", 134, function() Map.Start() end )
	Button( "Delete files", 256, function() Map.DeleteFiles() end )

	f.Think = function()
		local s = Map.state
		status:SetText( game.GetMap() .. ": " .. ( s.phase == "active" and string.format( "ready (took %.1f s)", s.seconds ) or ( s.message != "" and s.message or s.phase ) ) )
		bar:SetFraction( s.progress or 0 )
		local st = s.stats
		local text = st and string.format( "%d brushes, %d props, %d displacements, %d moving objects, %d triangles", st.brushesBlock or 0,
			st.propsPlaced or 0, st.displacements or 0, table.Count( Map.objects ), st.triangles or 0 ) or ""
		if ( cv.pathing:GetBool() and PBS.module.BakeStatus ) then
			local b = PBS.module.BakeStatus()
			local line = b.ready and string.format( "Sound around corners: ready, %d probes (%s)", b.probes, b.fromCache and "from the cache" or string.format( "baked in %.0f s", b.seconds ) )
				or string.format( "Sound around corners: %s %d%%%s", b.phase, math.floor( ( b.progress or 0 ) * 100 ), b.error != "" and ( " - " .. b.error ) or "" )
			text = text .. "\n" .. line
		end
		details:SetText( text )
	end
end )
