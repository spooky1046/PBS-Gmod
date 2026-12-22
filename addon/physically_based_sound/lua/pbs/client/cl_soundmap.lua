-- The sound map (PBS 2): rooms and portals of the current map, baked once and saved
-- (module: soundmap/bake.h). This file starts bakes (in pbs_baker.exe, round 12), loads saved
-- ones, takes the host's when allowed, estimates each quality level, reports how a bake went, and
-- draws the rooms and portals for checking (pbs_show_rooms 1).

local SoundMap = {}
PBS.SoundMap = SoundMap

local cv = {
	show = CreateClientConVar( "pbs_show_rooms", "0", false, false, "Draw the sound map: portals (doorways, corridor joints) and the room you are in.", 0, 1 ),
	quality = CreateClientConVar( "pbs_bake_quality", "1", true, false, "Sound map quality: 0 Fast (32-unit cubes), 1 Normal (24, finds vents), 2 Accurate (16, reverb measured with rays), 3 Ultra (12 or 8-unit cubes in and round buildings, coarse in the open air).", 0, 3 ),
	auto = CreateClientConVar( "pbs_bake_auto", "1", true, false, "Bake maps that have no sound map by themselves, in the background, a few seconds after you spawn (no question asked).", 0, 1 ),
	refine = CreateClientConVar( "pbs_bake_refine", "1", true, false, "On a map without a sound map, bake a Fast one first (ready in seconds), then the chosen quality, which replaces it.", 0, 1 ),
	process = CreateClientConVar( "pbs_bake_process", "1", true, false, "Bake in a separate program (pbs_baker.exe): the game's memory is untouched and a crash can't take the game down.", 0, 1 ),
	accept = CreateClientConVar( "pbs_bake_share_accept", "0", true, false, "Take the host's sound map when you join a map you have none for (checked against the map; if anything is off you bake your own).", 0, 1 ),
}

-- The quality levels (round 12, stage C). maxAir: the most air cubes a level bakes at its cube size;
-- more and the bake picks larger cubes (and never more than about 3/4 of the free memory).
-- Ultra (round 13, module soundmap/adaptive.h): adaptive cube sizes. `voxel` is the size wanted in
-- and round buildings (8 where it is cheap); the open air is baked as Accurate bakes the map (its
-- voxel, coarser where maxAir needs it: Ultra's open air is never coarser than Accurate's, so keep
-- their maxAir the same). Its two passes each stay within maxAir (memory as Accurate's: 2-4 GB),
-- together about twice Accurate's air (time: at most 4-5 minutes).
SoundMap.LEVELS = {
	[ 0 ] = { name = "Fast", voxel = 32, gapRescue = false, rays = 0, maxAir = 40e6 },
	[ 1 ] = { name = "Normal", voxel = 24, gapRescue = true, rays = 0, maxAir = 60e6 },
	[ 2 ] = { name = "Accurate", voxel = 16, gapRescue = true, rays = 2000, maxAir = 100e6 },
	[ 3 ] = { name = "Ultra", voxel = 12, gapRescue = true, rays = 4000, maxAir = 100e6, adaptive = true },
}
-- What a bake costs, for the estimates: measured in pbs_baker.exe (round 12, offline: gm_construct
-- at 16 and 24, Fazbear's at 16, gm_flatgrass at 32: at low priority as it runs in game, about 1.5 us
-- per air cube after some 5 s per map; bytes: beta12, nine maps), then from this PC's own bakes
-- (data/pbs/bake_rates.txt).
-- baseBytes comes on top of the map as the baker reads it: the estimate says how much that is here,
-- loadedBytes stands in for it until then.
SoundMap.RATES = { secondsPerAir = 1.5e-6, bytesPerAir = 28.5, baseBytes = 10e6, loadedBytes = 44e6, baseSeconds = 5, raySeconds = 2 }
local RATES_FILE = "pbs/bake_rates.txt"
-- Goes up when the bake's own memory use changes: what older bakes taught about bytes is then dropped
-- (2: beta12, a fifth less).
local RATES_BYTES = 2
do
	local saved = util.JSONToTable( file.Read( RATES_FILE, "DATA" ) or "" )
	if ( istable( saved ) ) then
		if ( saved.bytesVersion != RATES_BYTES ) then saved.bytesPerAir = nil end
		for k, v in pairs( saved ) do if ( isnumber( v ) and SoundMap.RATES[ k ] and v > 0 ) then SoundMap.RATES[ k ] = v end end
	end
end

function SoundMap.Level( q ) return SoundMap.LEVELS[ math.Clamp( math.floor( q or cv.quality:GetInt() ), 0, 3 ) ] end

local function Seeds()
	local seeds = {}
	local function add( p ) seeds[ #seeds + 1 ] = p.x seeds[ #seeds + 1 ] = p.y seeds[ #seeds + 1 ] = p.z end
	local ply = LocalPlayer()
	if ( IsValid( ply ) ) then add( ply:EyePos() ) end
	for _, ent in ipairs( ents.GetAll() ) do
		if ( IsValid( ent ) and !ent:IsWeapon() and ent != ply ) then add( ent:WorldSpaceCenter() ) end
	end
	return seeds
end

-- The map's doors as the server lists them (sv_doors.lua), by their map creation ID: the same
-- in every session, so a saved sound map finds its doors again.
SoundMap.serverDoors = SoundMap.serverDoors or nil   -- { { id, class, mins, maxs }, ... }
SoundMap.doorStates = SoundMap.doorStates or {}      -- [id] = how open, 0 .. 1
local function Doors()
	local doors = {}
	for _, d in ipairs( SoundMap.serverDoors or {} ) do
		doors[ #doors + 1 ] = { d.id, d.class, d.mins.x, d.mins.y, d.mins.z, d.maxs.x, d.maxs.y, d.maxs.z }
	end
	return doors
end

net.Receive( "pbs_doorlist", function()
	if ( net.ReadBool() or !SoundMap.serverDoors ) then SoundMap.serverDoors = {} end
	SoundMap.doorsAt = SysTime()
	for i = 1, net.ReadUInt( 16 ) do
		SoundMap.serverDoors[ #SoundMap.serverDoors + 1 ] = { id = net.ReadUInt( 32 ), class = net.ReadString(), mins = net.ReadVector(), maxs = net.ReadVector() }
	end
	-- The list comes in parts: once it has settled, a map already loaded (or loading) links these doors.
	timer.Create( "pbs_soundmap_relink", 0.5, 1, function()
		if ( !PBS.module or !PBS.module.SoundMapStatus ) then return end
		if ( SoundMap.loading or ( PBS.module.SoundMapStatus() == "ready" and SoundMap.regions ) ) then SoundMap.Load() end
	end )
end )

-- Where people are (the players): the module never takes a box that holds one for the 3D skybox
-- (gm_flatgrass, round 11). Static props are seeds too, and a skybox is full of them.
local function People()
	local people = {}
	for _, ply in ipairs( player.GetAll() ) do
		if ( IsValid( ply ) ) then
			local p = ply:EyePos()
			people[ #people + 1 ] = p.x people[ #people + 1 ] = p.y people[ #people + 1 ] = p.z
		end
	end
	return people
end

-- Free and total memory (bytes), or nil without the module.
function SoundMap.Memory()
	if ( !PBS.module or !PBS.module.SoundMapMemory ) then return nil end
	return PBS.module.SoundMapMemory()
end

-- The bake's memory before its first cube of air.
local function BaseBytes()
	local e, R = SoundMap.estimate, SoundMap.RATES
	return R.baseBytes + ( e and e.loaded or R.loadedBytes )
end

-- The most air a level may bake on this PC now: its own cap, and about 3/4 of the free memory.
local function MaxAir( L, free )
	local R = SoundMap.RATES
	local cap = L.maxAir
	if ( free ) then cap = math.min( cap, math.max( 10e6, ( free * 0.75 - BaseBytes() ) / R.bytesPerAir ) ) end
	return cap
end

-- Why there is no module to bake or load with, in words a player can act on (cl_loader.lua): "no
-- module" alone left a friend who started the 32-bit game, or skipped the installer, guessing.
local function NoModule()
	local why = PBS.LoadErrorMessage and PBS.LoadErrorMessage()
	return why or "Physically Based Sound's module isn't loaded. Type pbs_status in the console to see why."
end
SoundMap.NoModule = NoModule

-- Bakes the map at a quality level (default: the setting) now. While it runs, the map in use (if
-- any) keeps working; the new one replaces it when ready.
function SoundMap.Bake( q )
	if ( !PBS.module or !PBS.module.SoundMapBake ) then return false, NoModule() end
	if ( !SoundMap.serverDoors ) then return false, "the server hasn't sent the map's doors yet" end
	q = math.Clamp( math.floor( q or cv.quality:GetInt() ), 0, 3 )
	local L = SoundMap.LEVELS[ q ]
	local ok, err = PBS.module.SoundMapBake( { voxel = L.voxel, quality = q, gapRescue = L.gapRescue, rays = L.rays, maxAir = MaxAir( L, SoundMap.Memory() ),
		adaptive = L.adaptive or false, process = cv.process:GetBool(), seeds = Seeds(), people = People(), doors = Doors() } )
	if ( ok ) then SoundMap.baking = { level = q, started = SysTime() } end
	return ok, err
end

-- Coarse first, then refine (round 12, D2): on a map without a sound map a Fast bake is ready in
-- seconds; the chosen level follows and replaces it. With a map in use (even one from an older PBS,
-- which works meanwhile) it bakes the level directly.
function SoundMap.BakeSmart( q, auto )
	SoundMap.auto = auto == true   -- nobody asked for this one: the refined bake minds the memory more
	q = math.Clamp( math.floor( q or cv.quality:GetInt() ), 0, 3 )
	if ( q > 0 and cv.refine:GetBool() and !SoundMap.info ) then
		local ok, err = SoundMap.Bake( 0 )
		if ( ok ) then SoundMap.refineTo = q end
		return ok, err
	end
	SoundMap.refineTo = nil
	return SoundMap.Bake( q )
end

function SoundMap.Cancel()
	SoundMap.refineTo = nil
	if ( PBS.module and PBS.module.SoundMapCancel ) then PBS.module.SoundMapCancel() end
end

-- Loads the saved bake of this map. The module reads, unpacks and links it on a worker (round 13:
-- on the game thread that took about 185 ms on gm_mallparking_plus and gm_boreas); done( ok, err,
-- stale ) once it is in use or failed. One load at a time: asked again meanwhile, it loads again
-- after (the door list came in the meantime).
-- done also gets the bake's quality and whether it is the host's.
function SoundMap.Load( done )
	if ( !PBS.module or !PBS.module.SoundMapLoad ) then local why = NoModule() if ( done ) then done( false, why ) end return false, why end
	local l = SoundMap.loading
	if ( l ) then
		l.again = true
		if ( done ) then l.afterDone = done end
		return true
	end
	-- The module links the doors to their doorways now, with the doors as the server lists them
	-- this session (closed pose, sv_doors.lua): a door change never needs a new bake (round 11).
	-- Before the list has come, the bake's own doors are used, and the load runs again once it has.
	local withDoors = SoundMap.serverDoors != nil
	local ok, err = PBS.module.SoundMapLoad( withDoors and { doors = Doors() } or nil )
	if ( !ok ) then if ( done ) then done( false, err ) end return false, err end
	SoundMap.loading = { withDoors = withDoors, done = done }
	return true
end

-- A map the module took (from the file or the host) is the engine's already: its rooms, and its
-- doors linked again (each sends its state anew: the module starts a loaded map all open).
local function Adopted()
	local generation = select( 6, PBS.module.SoundMapStatus() )
	if ( generation == SoundMap.generation ) then return end
	SoundMap.generation = generation
	SoundMap.Refresh()
	SoundMap.LinkDoors()
end

PBS.Hook( "Think", "pbs_soundmap_load", function()
	local l = SoundMap.loading
	if ( !l or !PBS.module or !PBS.module.SoundMapLoadResult ) then return end
	local r = PBS.module.SoundMapLoadResult()
	if ( r == nil ) then return end
	SoundMap.loading = nil
	if ( !r ) then return end   -- forgotten (the sound map was cleared meanwhile)
	if ( r.ok ) then
		SoundMap.loadedWithDoors = l.withDoors
		Adopted()
	end
	if ( l.done ) then l.done( r.ok, r.error, r.stale, r.quality, r.shared ) end
	-- Asked again meanwhile, or the door list came while it loaded: link those doors.
	if ( l.again or ( r.ok and !r.shared and !l.withDoors and SoundMap.serverDoors ) ) then SoundMap.Load( l.afterDone ) end
end )

function SoundMap.Status()
	if ( !PBS.module or !PBS.module.SoundMapStatus ) then return "none", 0, "", "", false, 0, 0 end
	return PBS.module.SoundMapStatus()
end

-- Rooms and portals for drawing (fetched once per bake or load). A big map has thousands of them
-- (gm_boreas: 1,294-1,435 rooms and 4,447-4,691 portals, some 300,000 Lua calls in one go): they come
-- in parts, about a millisecond's worth a frame, and replace the old ones once all are in (round 13).
-- Meanwhile `regions` and `portals` are empty tables (a map is in use: cl_engine.lua). `now`: all at once.
local FETCH_PART, FETCH_SECONDS = 64, 0.001
function SoundMap.Refresh( now )
	SoundMap.info = PBS.module.SoundMapInfo()
	SoundMap.doorList = PBS.module.SoundMapDoors and PBS.module.SoundMapDoors() or nil
	SoundMap.regions, SoundMap.portals = {}, {}
	SoundMap.fetch = { generation = select( 6, PBS.module.SoundMapStatus() ), regions = {}, portals = {}, nextRegion = 1, nextPortal = 1 }
	if ( now ) then SoundMap.FetchStep( math.huge ) end
end

-- The next part of the rooms and portals (within `seconds`, default a millisecond).
function SoundMap.FetchStep( seconds )
	local f = SoundMap.fetch
	if ( !f ) then return end
	local t0 = SysTime()
	repeat
		local part, total
		if ( !f.regionCount or f.nextRegion <= f.regionCount ) then
			part, total = PBS.module.SoundMapRegions( f.nextRegion, FETCH_PART, f.generation, f.regions )
			if ( !part ) then SoundMap.fetch = nil return end   -- another map meanwhile: its own fetch follows
			f.regionCount, f.nextRegion = total, f.nextRegion + FETCH_PART
		elseif ( !f.portalCount or f.nextPortal <= f.portalCount ) then
			part, total = PBS.module.SoundMapPortals( f.nextPortal, FETCH_PART, f.generation, f.portals )
			if ( !part ) then SoundMap.fetch = nil return end
			f.portalCount, f.nextPortal = total, f.nextPortal + FETCH_PART
		else
			SoundMap.regions, SoundMap.portals, SoundMap.fetch = f.regions, f.portals, nil
			return
		end
	until ( SysTime() - t0 >= ( seconds or FETCH_SECONDS ) )
end

PBS.Hook( "Think", "pbs_soundmap", function()
	if ( !PBS.module or !PBS.module.SoundMapStatus ) then return end
	local phase, _, _, _, hasMap, generation = PBS.module.SoundMapStatus()
	if ( !hasMap ) then
		SoundMap.regions, SoundMap.portals, SoundMap.doorLinks, SoundMap.info, SoundMap.doorList, SoundMap.fetch = nil, nil, nil, nil, nil, nil
		SoundMap.generation = generation
		return
	end
	-- Another map in use (a bake finished, a Fast one refined, the host's arrived): its rooms, and
	-- its doors linked anew (round 12, D2). By the door links, not the rooms: a loaded map fetched
	-- its rooms already (in-game test 2026-10-19: a saved sound map loaded with no door linked).
	if ( generation != SoundMap.generation ) then
		SoundMap.generation = generation
		SoundMap.Refresh()
		SoundMap.LinkDoors()
	elseif ( !SoundMap.doorLinks ) then
		if ( !SoundMap.regions ) then SoundMap.Refresh() end
		SoundMap.LinkDoors()
	end
	if ( SoundMap.fetch ) then SoundMap.FetchStep() end
end )

--
-- Estimates (round 12, stage C): before baking, each level's time and peak memory on this map,
-- from a quick count of its air (in pbs_baker.exe) and the cost per air cube.
--
SoundMap.estimate = nil   -- { air, voxel } once counted for this map

function SoundMap.Estimate()
	if ( SoundMap.estimate or SoundMap.estimating or !PBS.module or !PBS.module.SoundMapEstimate ) then return end
	-- maxAir: Ultra's budget, as its bake picks its zones with it (round 13).
	local ok = PBS.module.SoundMapEstimate( { seeds = Seeds(), people = People(), maxAir = MaxAir( SoundMap.LEVELS[ 3 ], SoundMap.Memory() ) } )
	SoundMap.estimating = ok
end

PBS.Hook( "Think", "pbs_soundmap_estimate", function()
	if ( !SoundMap.estimating ) then return end
	local r = PBS.module.SoundMapEstimateResult()
	if ( r == nil ) then return end
	SoundMap.estimating = false
	if ( !r ) then return end   -- forgotten with the sound map (deleted, the walls read again): asked for again when it's needed
	SoundMap.estimate = ( r.air or 0 ) > 0 and r or { failed = r.error or "no air found" }
end )

-- Ultra's cube sizes and air (round 13), as the module picks them (soundmap/adaptive.cpp
-- PickFineVoxel): the open air at `coarse` (Accurate's size for the map, as its own line estimates it);
-- the zones (covered air grown by 96 units, counted by the estimate without the giant parts the bake
-- leaves coarse) a whole number k of cubes to an open-air one, at least 8 units: the finest when it is
-- 8 or so (at most 8.8) and takes at most 35 % of the budget, else the coarsest at most 10 % past the size wanted, or the next
-- coarser, the first within 90 %. The fine pass also floods what the coarse cubes closed: 1.15 times
-- the zone air.
local ZONE_SLACK = 1.15
-- Ultra's fine pass in memory (module bake_process.h BakeRates): a cube costs FINE_BYTES times a plain
-- pass's (its zones' edges cut bricks; measured on eight maps, beta12), and it keeps what it needs of
-- the coarse pass meanwhile: the coarse map (about 4 bytes a cube of its air) and the fine pass's seeds
-- (12 bytes a coarse cube of the zones' air). The module's tests read these constants and check them
-- against its own (TestUltraEstimateRates).
local FINE_BYTES = 1.05
local function UltraHeld( coarseAir, zoneCoarseAir ) return 4 * coarseAir + 12 * zoneCoarseAir end
function SoundMap.UltraSizes( coarse, zoneAirAt, wanted, cap )
	local finest = math.min( 16, math.floor( coarse / 8 + 1e-4 ) )
	if ( finest < 2 ) then return coarse, nil, 0 end
	local function fineAir( k ) return zoneAirAt( coarse / k ) * ZONE_SLACK end
	if ( coarse / finest <= 8.8 and fineAir( finest ) <= 0.35 * cap ) then return coarse, coarse / finest, fineAir( finest ) end
	for k = math.Clamp( math.ceil( coarse / ( 1.1 * wanted ) - 1e-4 ), 2, finest ), 2, -1 do
		if ( fineAir( k ) <= 0.9 * cap or k == 2 ) then return coarse, coarse / k, fineAir( k ) end
	end
end

-- The cube size a plain bake of level L takes (the module's PickBakeVoxel from its count): its own, or
-- larger where its air passes 0.9 of the cap, up to 64.
local function BakeVoxel( L, airAt, cap )
	if ( airAt( L.voxel ) <= 0.9 * cap ) then return L.voxel end
	return math.min( 64, L.voxel * ( airAt( L.voxel ) / ( 0.9 * cap ) ) ^ ( 1 / 3 ) )
end

-- One level's estimate: { voxel (the cube size it will bake at), air, seconds, bytes, warn ("orange"
-- when it needs over half the free memory, "red" when more than is free); Ultra also coarseVoxel }
-- or nil.
function SoundMap.LevelEstimate( q )
	local e = SoundMap.estimate
	if ( !e or !e.air ) then return nil end
	local L, R = SoundMap.LEVELS[ q ], SoundMap.RATES
	local free = SoundMap.Memory()
	local cap = MaxAir( L, free )
	local function airAt( v ) return e.air * ( e.voxel / v ) ^ 3 end
	if ( L.adaptive and e.zoneAir ) then
		-- Two passes: time on their sum, memory on the larger (the fine one with what it keeps of the
		-- coarse one).
		local coarse = BakeVoxel( SoundMap.LEVELS[ 2 ], airAt, cap )
		local _, fine, fineAir = SoundMap.UltraSizes( coarse, function( v ) return e.zoneAir * ( e.voxel / v ) ^ 3 end, L.voxel, cap )
		if ( !fine ) then fine, fineAir = coarse, 0 end
		local coarseAir = airAt( coarse )
		local air = coarseAir + fineAir
		local seconds = R.baseSeconds + air * R.secondsPerAir + ( L.rays > 0 and R.raySeconds * L.rays / 2000 or 0 )
		local fineBytes = fineAir > 0 and fineAir * R.bytesPerAir * FINE_BYTES + UltraHeld( coarseAir, e.zoneAir * ( e.voxel / coarse ) ^ 3 ) or 0
		local bytes = BaseBytes() + math.max( coarseAir * R.bytesPerAir, fineBytes )
		local warn = free and ( bytes > free and "red" or bytes > free * 0.5 and "orange" ) or nil
		return { voxel = fine, coarseVoxel = coarse, air = air, seconds = seconds, bytes = bytes, warn = warn, coarser = fine > L.voxel * 1.1 + 0.5 }
	end
	-- Too much air: the bake takes larger cubes, as many as fit (bake.cpp picks them from its own count).
	local v = BakeVoxel( L, airAt, cap )
	local air = airAt( v )
	local bytes = BaseBytes() + air * R.bytesPerAir
	-- ... and since beta12 cubes half that size in and round buildings, in a pass of their own, unless
	-- the map is mostly buildings (adaptive.cpp PlanZones): the same memory, a little more time.
	local fine
	if ( v > L.voxel * 1.1 and e.zoneAir and e.zoneAir > 0 ) then
		local function zonesAt( c ) return e.zoneAir * ( e.voxel / ( c / 2 ) ) ^ 3 * ZONE_SLACK end
		local most = math.max( v, math.min( 64, 2 * L.voxel ) )
		if ( airAt( most ) + zonesAt( most ) <= cap ) then fine, air = v / 2, math.min( cap, air + zonesAt( v ) ) end
	end
	local seconds = R.baseSeconds + air * R.secondsPerAir + ( L.rays > 0 and R.raySeconds * L.rays / 2000 or 0 )
	local warn = free and ( bytes > free and "red" or bytes > free * 0.5 and "orange" ) or nil
	return { voxel = fine or v, coarseVoxel = fine and v, air = air, seconds = seconds, bytes = bytes, warn = warn, coarser = v > L.voxel + 0.5 }
end

local function Duration( s )
	if ( s < 60 ) then return string.format( "%d s", math.max( 1, math.Round( s / 5 ) * 5 ) ) end
	return string.format( "%.0f min", math.max( 1, s / 60 ) )
end
local function Size( b )
	if ( b >= 1e9 ) then return string.format( "%.1f GB", b / 1e9 ) end
	return string.format( "%d MB", math.Round( b / 1e6 / 10 ) * 10 )
end

-- One line per level: "Normal: about 40 s, 600 MB" (+ a warning), and its colour.
SoundMap.WARN_COLOR = { orange = Color( 230, 140, 20 ), red = Color( 220, 50, 40 ) }
function SoundMap.EstimateText( q )
	local L = SoundMap.LEVELS[ q ]
	if ( !SoundMap.estimating and !SoundMap.estimate ) then SoundMap.Estimate() end   -- asked before the map was ready: again
	if ( !SoundMap.estimating and !SoundMap.estimate ) then return L.name .. ": estimated once the map is read", nil end
	if ( SoundMap.estimating ) then return L.name .. ": estimating...", nil end
	if ( SoundMap.estimate.failed ) then return L.name .. ": no estimate (" .. tostring( SoundMap.estimate.failed ) .. ")", nil end
	local e = SoundMap.LevelEstimate( q )
	local text = string.format( "%s: about %s, %s of memory", L.name, Duration( e.seconds ), Size( e.bytes ) )
	if ( e.coarseVoxel ) then text = text .. string.format( " (about %d-unit cubes in and round buildings, %d in the open air)", math.Round( e.voxel ), math.Round( e.coarseVoxel ) )
	elseif ( e.coarser ) then text = text .. string.format( " (map too big: %d-unit cubes)", math.Round( e.voxel ) ) end
	if ( e.warn == "red" ) then text = text .. ": more than is free now"
	elseif ( e.warn == "orange" ) then text = text .. ": over half of the free memory" end
	return text, e.warn and SoundMap.WARN_COLOR[ e.warn ] or nil
end

-- This PC's own speed, from each bake in pbs_baker.exe: the estimates follow it.
local function LearnRates( info )
	if ( !info or ( info.airVoxels or 0 ) < 1e6 or ( info.processPeakBytes or 0 ) <= 0 or ( info.seconds or 0 ) <= 0 ) then return end
	local R = SoundMap.RATES
	-- Ultra (round 13): time goes with both passes' air, memory with the larger pass's (the fine one
	-- with what it keeps of the coarse one, LevelEstimate: round 14).
	local peakAir, held = info.airVoxels, 0
	if ( ( info.coarseVoxel or 0 ) > 0 ) then
		local fineAir, coarseAir = info.fineAirVoxels or 0, info.coarseAirVoxels or 0
		local k = info.coarseVoxel / math.max( 1, info.voxel or info.coarseVoxel )
		local fineHeld = fineAir > 0 and UltraHeld( coarseAir, fineAir / ( k ^ 3 * ZONE_SLACK ) ) or 0
		if ( fineAir * FINE_BYTES * R.bytesPerAir + fineHeld > coarseAir * R.bytesPerAir ) then peakAir, held = fineAir * FINE_BYTES, fineHeld else peakAir = coarseAir end
	end
	if ( peakAir < 1e6 ) then peakAir, held = info.airVoxels, 0 end
	R.secondsPerAir = 0.5 * R.secondsPerAir + 0.5 * math.max( 0.1e-6, ( info.seconds - R.baseSeconds ) / info.airVoxels )
	R.bytesPerAir = 0.5 * R.bytesPerAir + 0.5 * math.max( 1, ( info.processPeakBytes - BaseBytes() - held ) / peakAir )
	file.CreateDir( "pbs" )
	file.Write( RATES_FILE, util.TableToJSON( { secondsPerAir = R.secondsPerAir, bytesPerAir = R.bytesPerAir, bytesVersion = RATES_BYTES } ) )
end

-- "51 linked to a doorway, 2 missed (red in the room view), 44 inside one room": the doors that can
-- shut something, not every crate and drawer in the server's list (beta11).
local function DoorLine( info )
	local linked, missed, room = info.doorsLinked or 0, info.doorsUnlinked or 0, info.doorsInRoom or 0
	if ( linked + missed + room == 0 ) then return nil end
	return string.format( "%d linked to a doorway%s%s", linked, missed > 0 and string.format( ", %d missed (red in the room view)", missed ) or "",
		room > 0 and string.format( ", %d inside one room", room ) or "" )
end

--
-- The quality report (round 12, D3): after each bake, how it went, in the Map tab.
--
function SoundMap.Report( info )
	info = info or SoundMap.info
	if ( !info ) then return nil end
	local lines = {}
	local asked, used = info.voxelAsked or info.voxel, info.voxel
	local level = info.quality and info.quality >= 0 and SoundMap.LEVELS[ info.quality ]
	lines[ #lines + 1 ] = string.format( "%s%.0f-unit cubes%s%s", level and ( level.name .. ", " ) or "", used,
		( info.coarseVoxel or 0 ) > 0 and string.format( " in and round buildings, %.0f in the open air", info.coarseVoxel ) or "",
		used > asked + 0.5 and string.format( " (asked for %.0f: the map is too big for it)", asked ) or "" )
	lines[ #lines + 1 ] = string.format( "%d rooms in %d spaces, %d doorways; %d rooms without a doorway", info.regions or 0, info.spaces or 0, info.portals or 0, info.sealedRooms or 0 )
	local doors = DoorLine( info )
	if ( doors ) then lines[ #lines + 1 ] = "Doors: " .. doors end
	lines[ #lines + 1 ] = string.format( "Largest room %s m3; %d %% of the air is outdoors", string.Comma( math.Round( info.largestRoom or 0 ) ), math.Round( ( info.outdoorShare or 0 ) * 100 ) )
	local verdict
	if ( info.stale ) then verdict = "Made by an older PBS: it works, but a new bake finds the rooms better"
	elseif ( used > 24.5 ) then verdict = "Coarse: narrow doors may be missed"
	elseif ( ( info.doorsUnlinked or 0 ) > 0 ) then verdict = string.format( "%d door%s not found", info.doorsUnlinked, info.doorsUnlinked == 1 and "" or "s" )
	else verdict = "Good" end
	return verdict, lines
end

--
-- Doors (milestone 2): each door of the sound map is linked by its map ID, and how open it is
-- (the server sends every change, sv_doors.lua) goes to the module, which opens or shuts the
-- portal it sits in.
--
SoundMap.doorSent = SoundMap.doorSent or {}   -- [module index] = how open, as last passed on (tests)

local function SetDoor( i, open )
	if ( !PBS.module or !PBS.module.SoundMapSetDoor ) then return end
	PBS.module.SoundMapSetDoor( i, open )
	SoundMap.doorSent[ i ] = open
end

function SoundMap.LinkDoors()
	SoundMap.doorLinks, SoundMap.doorSent = {}, {}   -- [map ID] = the door's index in the module
	local doors = PBS.module.SoundMapDoors and PBS.module.SoundMapDoors()
	if ( !doors ) then return end
	for i, d in ipairs( doors ) do SoundMap.doorLinks[ d.ent ] = i end
	-- The module starts a map with every door open; each gets its state again.
	for id, i in pairs( SoundMap.doorLinks ) do SetDoor( i, SoundMap.doorStates[ id ] or 1 ) end
end

net.Receive( "pbs_doorstate", function()
	local links = SoundMap.doorLinks
	for k = 1, net.ReadUInt( 16 ) do
		local id, open = net.ReadUInt( 32 ), net.ReadUInt( 8 ) / 255
		SoundMap.doorStates[ id ] = open
		local i = links and links[ id ]
		if ( i ) then SetDoor( i, open ) end
	end
end )

-- A restarted engine starts the map with every door open again: link and send them anew.
hook.Add( "PBS_EngineStarted", "pbs_soundmap_doors", function() SoundMap.doorLinks = nil end )

--
-- The room view.
--
local function V( t ) return Vector( t.x, t.y, t.z ) end
local COLORS = {}
local function RoomColor( i )
	if ( !COLORS[ i ] ) then COLORS[ i ] = HSVToColor( ( i * 137.508 ) % 360, 0.7, 1 ) end
	return COLORS[ i ]
end

PBS.Hook( "PostDrawTranslucentRenderables", "pbs_show_rooms", function( depth, sky )
	if ( depth or sky or !cv.show:GetBool() or !SoundMap.portals ) then return end
	local eye = EyePos()
	local here = PBS.module.SoundMapRegionAt( eye.x, eye.y, eye.z )
	local regions = SoundMap.regions
	local space = here and regions and regions[ here ] and regions[ here ].space
	render.SetColorMaterial()
	for _, p in ipairs( SoundMap.portals ) do
		local c = V( p.center )
		if ( c:DistToSqr( eye ) < 3000 * 3000 ) then
			local u, v = V( p.u ) * ( p.width * 0.5 ), V( p.v ) * ( p.height * 0.5 )
			if ( p.joint ) then
				-- A joint between cells of one space (a hallway's stretches): a thin outline in the
				-- space's colour, not a doorway.
				local col = regions and regions[ p.a ] and RoomColor( regions[ p.a ].space ) or color_white
				render.DrawLine( c - u - v, c + u - v, col, false )
				render.DrawLine( c + u - v, c + u + v, col, false )
				render.DrawLine( c + u + v, c - u + v, col, false )
				render.DrawLine( c - u + v, c - u - v, col, false )
			else
				local col = p.door and Color( 255, 160, 40, 70 ) or ( ( p.a == here or p.b == here ) and Color( 60, 255, 120, 70 ) or Color( 80, 160, 255, 50 ) )
				render.DrawQuad( c - u - v, c + u - v, c + u + v, c - u + v, col )
				render.DrawQuad( c - u + v, c + u + v, c + u - v, c - u - v, col )
				render.DrawLine( c, c + V( p.normal ) * 24, Color( 255, 255, 255 ), false )
			end
		end
	end
	-- Doors between two rooms that fell in no doorway: red (round 12, D3; since beta11 not the crates,
	-- drawers and doors inside one room, which have no doorway to shut).
	for _, d in ipairs( SoundMap.doorList or {} ) do
		if ( d.use == "missed" ) then
			local lo, hi = V( d.mins ), V( d.maxs )
			if ( ( ( lo + hi ) * 0.5 ):DistToSqr( eye ) < 3000 * 3000 ) then render.DrawWireframeBox( vector_origin, angle_zero, lo, hi, Color( 255, 40, 40 ), true ) end
		end
	end
	-- The space you are in, in one colour: every cell of it (a whole hallway).
	if ( space ) then
		for _, r in ipairs( regions ) do
			if ( r.space == space ) then render.DrawWireframeBox( vector_origin, angle_zero, V( r.mins ), V( r.maxs ), RoomColor( space ), true ) end
		end
	end
end )

PBS.Hook( "HUDPaint", "pbs_show_rooms", function()
	if ( !cv.show:GetBool() ) then return end
	local phase, progress, step, err = SoundMap.Status()
	local lines = { string.format( "Sound map: %s%s", phase, phase == "baking" and string.format( " %d%% (%s)", math.floor( progress * 100 ), step ) or "" ) }
	if ( err != "" ) then lines[ #lines + 1 ] = "  " .. err end
	local info = SoundMap.info
	if ( info ) then
		lines[ #lines + 1 ] = string.format( "  %d rooms in %d spaces (%d outdoors), %d portals (%d with doors), %.0f-unit cubes, baked in %.1f s", info.regions, info.spaces or info.regions, info.outdoorRegions, info.portals, info.portalsWithDoors, info.voxel, info.seconds )
		local doors = DoorLine( info )
		if ( doors ) then lines[ #lines + 1 ] = "  doors: " .. doors end
	end
	local eye = EyePos()
	local here = PBS.module and PBS.module.SoundMapRegionAt and PBS.module.SoundMapRegionAt( eye.x, eye.y, eye.z )
	if ( here and SoundMap.regions and SoundMap.regions[ here ] ) then
		local r = SoundMap.regions[ here ]
		local parts, volume = 0, 0
		for _, o in ipairs( SoundMap.regions ) do
			if ( o.space == r.space ) then parts = parts + 1 volume = volume + o.volume end
		end
		lines[ #lines + 1 ] = string.format( "  You are in room %d: %.0f m3%s, reverb %.2f / %.2f / %.2f s%s, %d portals", here, volume,
			parts > 1 and string.format( " (hallway, %d parts)", parts ) or "", r.rt60[ 1 ], r.rt60[ 2 ], r.rt60[ 3 ], r.outdoor and ", outdoors" or "", #r.portals )
	end
	for i, line in ipairs( lines ) do
		draw.SimpleTextOutlined( line, "DermaDefaultBold", 20, ScrH() * 0.5 + i * 16, Color( 255, 255, 255 ), TEXT_ALIGN_LEFT, TEXT_ALIGN_TOP, 1, Color( 0, 0, 0 ) )
	end
	-- Each nearby room labelled at its centre: its size and how long it rings (round 12, D3).
	local regions = SoundMap.regions
	if ( !regions ) then return end
	local near = {}
	for i, r in ipairs( regions ) do
		local d = V( r.centroid ):DistToSqr( eye )
		if ( d < 2500 * 2500 ) then near[ #near + 1 ] = { i = i, d = d } end
	end
	table.sort( near, function( a, b ) return a.d < b.d end )
	for k = 1, math.min( #near, 40 ) do
		local r = regions[ near[ k ].i ]
		local s = V( r.centroid ):ToScreen()
		if ( s.visible ) then
			draw.SimpleTextOutlined( string.format( "%s m3, %.1f s%s", string.Comma( math.Round( r.volume ) ), r.rt60[ 2 ], r.outdoor and ", outdoors" or "" ), "DermaDefault", s.x, s.y,
				RoomColor( r.space ), TEXT_ALIGN_CENTER, TEXT_ALIGN_CENTER, 1, Color( 0, 0, 0 ) )
		end
	end
end )

concommand.Add( "pbs_bake", function( _, _, args ) print( "[PBS] bake:", SoundMap.BakeSmart( tonumber( args[ 1 ] or "" ) ) ) end )
concommand.Add( "pbs_bake_estimate", function()
	SoundMap.estimate = nil
	SoundMap.Estimate()
	timer.Create( "pbs_bake_estimate_print", 0.5, 120, function()
		if ( SoundMap.estimating ) then return end
		timer.Remove( "pbs_bake_estimate_print" )
		for q = 0, 3 do print( "[PBS] " .. ( SoundMap.EstimateText( q ) ) ) end
	end )
end )

--
-- Sharing (round 12, D4): with "Accept bakes from the host" on, a joiner without a sound map for
-- this map asks the host (sv_bakeshare.lua) and takes its bake if the module accepts it (this map's
-- version, this PBS's bake, every index checked); otherwise it goes on as without.
--
local share   -- { done = fn, total, chunks, crc, compressed, parts = {}, deadline }
local SHARE_MAX = 32 * 1024 * 1024

local function ShareDone( ok, why )
	local s = share
	share = nil
	timer.Remove( "pbs_bake_share" )
	if ( s and s.done ) then s.done( ok, why ) end
end

function SoundMap.RequestShared( done )
	if ( share or game.SinglePlayer() ) then if ( done ) then done( false, "not now" ) end return end
	local ply = LocalPlayer()
	if ( IsValid( ply ) and ply:IsListenServerHost() ) then if ( done ) then done( false, "you are the host" ) end return end
	share = { done = done, parts = {} }
	net.Start( "pbs_bake_want" )
	net.WriteString( game.GetMap() )
	net.SendToServer()
	-- No answer (a server without PBS's share), or it stalls: go on without.
	timer.Create( "pbs_bake_share", 15, 1, function() ShareDone( false, "the host didn't answer" ) end )
end

net.Receive( "pbs_bake_offer", function()
	if ( !share ) then return end
	if ( !net.ReadBool() ) then ShareDone( false, "the host has no sound map to send" ) return end
	share.total, share.chunks, share.compressed, share.crc = net.ReadUInt( 32 ), net.ReadUInt( 16 ), net.ReadBool(), net.ReadString()
	if ( share.total <= 0 or share.total > SHARE_MAX or share.chunks <= 0 ) then ShareDone( false, "too big" ) return end
	share.wait = function() timer.Create( "pbs_bake_share", 60, 1, function() ShareDone( false, "the transfer stalled" ) end ) end
	share.wait()
end )

net.Receive( "pbs_bake_chunk", function( len )
	if ( !share or !share.chunks ) then return end
	local index, size = net.ReadUInt( 16 ), net.ReadUInt( 16 )
	if ( index != #share.parts + 1 or size * 8 > len ) then ShareDone( false, "a part went missing" ) return end
	share.parts[ index ] = net.ReadData( size )
	share.wait()   -- a minute without another part, not a minute for all of them
	net.Start( "pbs_bake_ack" ) net.WriteUInt( index, 16 ) net.SendToServer()
	if ( index < share.chunks ) then return end
	local data = table.concat( share.parts )
	if ( #data != share.total or util.CRC( data ) != share.crc ) then ShareDone( false, "it arrived damaged" ) return end
	if ( share.compressed ) then data = util.Decompress( data, SHARE_MAX ) end
	if ( !data or data == "" ) then ShareDone( false, "it didn't unpack" ) return end
	-- Checked, unpacked and saved on the module's load worker (round 13); done when it is in use.
	local withDoors = SoundMap.serverDoors != nil
	local ok, err = PBS.module.SoundMapShared( data, withDoors and { doors = Doors() } or nil )
	if ( !ok ) then ShareDone( false, err ) return end
	SoundMap.loading = { withDoors = withDoors, done = ShareDone }
end )

--
-- On joining a map: load its sound map; else the host's (if allowed); else bake one by itself
-- ("Bake new maps by themselves") or offer to (the prompt, round 8).
--
local NEVER = "pbs/soundmap_never.txt"
local function NeverList()
	local list = {}
	for name in string.gmatch( file.Read( NEVER, "DATA" ) or "", "[^\r\n]+" ) do list[ name ] = true end
	return list
end
local function AddNever( map )
	file.CreateDir( "pbs" )
	file.Append( NEVER, map .. "\n" )
end
SoundMap.NeverList = NeverList

local function Say( ... ) chat.AddText( Color( 120, 220, 120 ), "[PBS] ", color_white, ... ) end

function SoundMap.Prompt( stale )
	if ( IsValid( SoundMap.prompt ) ) then SoundMap.prompt:Remove() end
	SoundMap.Estimate()
	local f = vgui.Create( "DFrame" )
	SoundMap.prompt = f
	f:SetTitle( "Physically Based Sound" )
	f:SetSize( 500, 300 )
	f:SetPos( ScrW() - 520, ScrH() * 0.25 )
	f:SetDraggable( true )
	f:ShowCloseButton( true )
	f:MakePopup()
	f:SetKeyboardInputEnabled( false )
	local text = vgui.Create( "DLabel", f )
	text:SetWrap( true )
	text:SetAutoStretchVertical( true )
	text:Dock( TOP )
	text:DockMargin( 8, 4, 8, 6 )
	text:SetText( stale and "This map's sound map is from an older PBS. It keeps working, but a new bake finds its rooms and doorways better.\n\nThe bake runs in the background, in a separate program (you can keep playing), and is saved for next time."
		or "This map has no sound map yet. Baking one lets sound travel through its doorways and down its hallways the way it really would.\n\nIt runs in the background, in a separate program (you can keep playing), and is saved for next time." )
	-- The levels, each with its estimate for this map.
	local chosen = cv.quality:GetInt()
	local boxes = {}
	for q = 0, 3 do
		local row = vgui.Create( "DCheckBoxLabel", f )
		row:Dock( TOP )
		row:DockMargin( 12, 2, 8, 0 )
		row:SetChecked( q == chosen )
		row.OnChange = function( _, on )
			if ( on ) then chosen = q end
			for k, b in pairs( boxes ) do if ( b:GetChecked() != ( k == chosen ) ) then b:SetChecked( k == chosen ) end end
		end
		local nextUpdate = 0
		row.Think = function( self )
			if ( RealTime() < nextUpdate ) then return end
			nextUpdate = RealTime() + 0.5
			local line, col = SoundMap.EstimateText( q )
			self:SetText( line )
			self:SetTextColor( col or color_white )
			self:SizeToContents()
		end
		boxes[ q ] = row
	end
	local row = vgui.Create( "DPanel", f )
	row:SetPaintBackground( false )
	row:Dock( BOTTOM )
	row:SetTall( 28 )
	row:DockMargin( 8, 0, 8, 6 )
	local function Button( label, fn )
		local b = vgui.Create( "DButton", row )
		b:SetText( label )
		b:Dock( LEFT )
		b:SetWide( 150 )
		b:DockMargin( 0, 0, 6, 0 )
		b.DoClick = function() fn() f:Remove() end
	end
	Button( "Bake now", function()
		if ( chosen != cv.quality:GetInt() ) then RunConsoleCommand( "pbs_bake_quality", tostring( chosen ) ) end
		local ok, err = SoundMap.BakeSmart( chosen )
		if ( !ok ) then MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, "bake didn't start: ", tostring( err ), "\n" ) end
	end )
	Button( "Later", function() end )
	Button( "Never for this map", function() AddNever( game.GetMap() ) end )
end

-- "Bake new maps by themselves" (round 12, D1; on since beta10, the owner's answer of 2026-12-22): no
-- prompt. The Fast bake starts once the map has been active for a few seconds and the server's door
-- list has settled, so a new map works within seconds; the chosen quality then replaces it. With under
-- 2 GB of memory free it stays with the Fast one, with under 1 GB it doesn't bake.
local AUTO_DELAY, AUTO_TRIES, AUTO_MIN_FREE, AUTO_MIN_REFINE = 4, 30, 1e9, 2e9
-- refine: a quick first bake is in use whose better one never finished (you left the map before it did,
-- or memory was short).
local function AutoBake( stale, last, refine )
	local function Stop() timer.Remove( "pbs_bake_auto" ) end
	if ( !cv.auto:GetBool() or !PBS.engineReady or NeverList()[ game.GetMap() ] or SoundMap.Status() == "baking" ) then return Stop() end
	if ( SoundMap.info and !stale and !( refine and SoundMap.info.quality == 0 ) ) then return Stop() end   -- one came in the meantime
	if ( !SoundMap.serverDoors or SysTime() - ( SoundMap.doorsAt or 0 ) < 1 ) then
		-- The list comes in parts after you spawn: looked at again in a second.
		if ( last ) then MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, "not baking the sound map by itself: the server hasn't sent the map's doors\n" ) end
		return
	end
	Stop()
	local free = SoundMap.Memory()
	if ( free and free < AUTO_MIN_FREE ) then
		MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, string.format( "not baking the sound map by itself: only %.1f GB of memory free (1 GB needed)\n", free / 1e9 ) )
		return
	end
	if ( refine and free and free < AUTO_MIN_REFINE ) then return end   -- the quick one will do for now
	local ok, err = SoundMap.BakeSmart( nil, true )
	if ( ok ) then Say( refine and "This map has only had its quick bake: the better one is being made in the background." or stale and "This map's sound map is from an older version: a new one is being made in the background." or "New map: its sound map is being made in the background. Just play on." )
	else MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, "bake didn't start: ", tostring( err ), "\n" ) end
end

-- No usable sound map: the host's, then a bake (by itself or asked).
local function WithoutSoundMap( stale, refine )
	local function Own()
		-- Tests bake on their own; maps marked "never" are left alone; once a session is enough.
		local wanted = GetConVar( "pbs_bake_prompt" )
		if ( #file.Find( "pbs_test/*.json", "DATA" ) > 0 or NeverList()[ game.GetMap() ] ) then return end
		if ( cv.auto:GetBool() ) then
			local tries = 0
			timer.Create( "pbs_bake_auto", 1, AUTO_DELAY + AUTO_TRIES, function()
				tries = tries + 1
				if ( tries >= AUTO_DELAY ) then AutoBake( stale, tries == AUTO_DELAY + AUTO_TRIES, refine ) end
			end )
			return
		end
		if ( refine ) then return end
		if ( SoundMap.prompted or ( wanted and !wanted:GetBool() ) ) then return end
		SoundMap.prompted = true
		timer.Simple( 3, function() SoundMap.Prompt( stale ) end )
	end
	if ( refine or !cv.accept:GetBool() ) then Own() return end
	SoundMap.RequestShared( function( ok, why )
		if ( ok ) then Say( "Sound map received from the host." ) return end
		MsgC( Color( 120, 220, 120 ), "[PBS] ", color_white, "no sound map from the host (", tostring( why ), ")\n" )
		Own()
	end )
end

local tried
PBS.Hook( "Think", "pbs_soundmap_join", function()
	-- (Reading the map's walls again forgets the sound map too: it is loaded again after.)
	if ( !PBS.Map or PBS.Map.state.phase != "active" ) then tried = false return end
	if ( tried or !PBS.module or !PBS.module.SoundMapLoad ) then return end
	tried = true
	SoundMap.Load( function( ok, err, stale, quality, shared )
		if ( ok and !stale ) then
			if ( quality == 0 and !shared and cv.refine:GetBool() and cv.quality:GetInt() > 0 ) then WithoutSoundMap( false, true ) end
			return
		end
		if ( ok ) then MsgC( Color( 120, 220, 120 ), "[PBS] ", color_white, "the sound map of ", game.GetMap(), " is from an older PBS: it works until a new bake replaces it\n" )
		else MsgC( Color( 120, 220, 120 ), "[PBS] ", color_white, "no sound map for ", game.GetMap(), " (", tostring( err ), ")\n" ) end
		WithoutSoundMap( ok and stale )
	end )
end )
-- PBS switched off and on again forgets the map (and a load under way): load it again then.
hook.Add( "PBS_EngineStopped", "pbs_soundmap", function() tried = false SoundMap.loading, SoundMap.estimating = nil, nil timer.Remove( "pbs_bake_auto" ) end )

-- A bake finished: the Fast one goes on to the chosen level; the last one tells the player once.
local lastPhase
PBS.Hook( "Think", "pbs_soundmap_done", function()
	if ( !PBS.module or !PBS.module.SoundMapStatus ) then return end
	local phase, _, step, err = PBS.module.SoundMapStatus()
	if ( phase != lastPhase and lastPhase == "baking" ) then
		-- Cancelled with a map in use: "ready" again, but that map's stats aren't this bake's
		-- (review 2026-11-08: they skewed the learned rates and announced a finished bake).
		local cancelled = step == "cancelled"
		local info = PBS.module.SoundMapInfo() or {}
		if ( phase == "ready" and SoundMap.baking and !cancelled ) then LearnRates( info ) end
		SoundMap.baking = nil
		local nextLevel = !cancelled and SoundMap.refineTo or nil
		if ( phase == "ready" and nextLevel ) then
			SoundMap.refineTo = nil
			local free = SoundMap.auto and SoundMap.Memory()
			local ok, why = false, "under 2 GB of memory free (the Map tab bakes it anyway)"
			if ( !free or free >= AUTO_MIN_REFINE ) then ok, why = SoundMap.Bake( nextLevel ) end
			if ( ok ) then lastPhase = "baking" return end
			MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, "the refined bake didn't start: ", tostring( why ), "\n" )
		end
		if ( phase == "ready" and !cancelled ) then
			local verdict = SoundMap.Report( info )
			Say( string.format( "Sound map ready: %d rooms, %d doorways (baked in %.0f s). %s.", info.regions or 0, info.portals or 0, info.seconds or 0, verdict or "" ) )
		elseif ( phase == "failed" ) then
			SoundMap.refineTo = nil
			chat.AddText( Color( 255, 180, 60 ), "[PBS] ", color_white, "Baking the sound map failed: ", tostring( err ) )
		end
	end
	lastPhase = phase
end )

-- While baking: a small progress line at the top of the screen.
PBS.Hook( "HUDPaint", "pbs_soundmap_progress", function()
	if ( !PBS.module or !PBS.module.SoundMapStatus ) then return end
	local phase, progress, step = PBS.module.SoundMapStatus()
	if ( phase != "baking" ) then return end
	local level = SoundMap.baking and SoundMap.LEVELS[ SoundMap.baking.level ]
	local what = level and ( level.name .. ( SoundMap.refineTo and ", then " .. SoundMap.LEVELS[ SoundMap.refineTo ].name or "" ) ) or "the sound map"
	draw.SimpleTextOutlined( string.format( "PBS: baking the sound map (%s), %d%% (%s)", what, math.floor( progress * 100 ), step ), "DermaDefault", ScrW() * 0.5, 8, Color( 255, 255, 255 ), TEXT_ALIGN_CENTER, TEXT_ALIGN_TOP, 1, Color( 0, 0, 0 ) )
end )
