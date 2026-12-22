-- Sound map test (PBS 2, milestone 1): bake the current map, report rooms and portals and how
-- long it took (and how smooth the game stayed meanwhile), then look at a few portals with the
-- room view on and take screenshots (garrysmod/screenshots). Runs only when
-- data/pbs_test/soundmap.json exists; { "map": "..." } switches to a workshop map first,
-- { "load": true } loads the saved bake instead of baking.

local CONFIG = "pbs_test/soundmap.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}
if ( isstring( config.map ) and config.map != "" and config.map != game.GetMap() ) then return end

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/soundmap_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS SOUNDMAP] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end

-- Frame times, and (round 13) the slowest frames with when they came and the bake's step then, to
-- tell a hitch of the hand-over at the end from one of the game's own.
local frames, last, worst, frameStart
hook.Add( "Think", "pbs_soundmap_frames", function()
	local now = SysTime()
	if ( frames and last ) then
		local dt = now - last
		frames[ #frames + 1 ] = dt
		if ( worst and dt > 0.05 ) then
			local phase, _, step = PBS.SoundMap.Status()
			worst[ #worst + 1 ] = { ms = math.Round( dt * 1000, 1 ), at = math.Round( now - frameStart, 2 ), phase = phase, step = step }
			table.sort( worst, function( a, b ) return a.ms > b.ms end )
			worst[ 6 ] = nil
		end
	end
	last = now
end )
local function Summary( f )
	table.sort( f )
	local sum = 0
	for _, x in ipairs( f ) do sum = sum + x end
	local function pct( p ) return #f > 0 and math.Round( f[ math.max( 1, math.ceil( #f * p ) ) ] * 1000, 1 ) or -1 end
	return { frames = #f, meanMs = #f > 0 and math.Round( sum / #f * 1000, 2 ) or -1, p95Ms = pct( 0.95 ), worstMs = pct( 1 ), slowest = worst }
end

local function Teleport( pos, ang )
	net.Start( "pbs_soundmap_test" ) net.WriteVector( pos ) net.WriteAngle( ang ) net.SendToServer()
end

local function Run()
	while ( !( PBS.Map and ( PBS.Map.state.phase == "active" or PBS.Map.state.phase == "failed" ) ) ) do Wait( 0.5 ) end
	Wait( 2 )
	local SM = PBS.SoundMap
	if ( config.load ) then
		-- On the module's worker (round 13): the frames meanwhile, and until the rooms are all in.
		local result
		frames, worst, frameStart = {}, {}, SysTime()
		local started, why = SM.Load( function( ok, err, stale ) result = { ok = ok, error = err, stale = stale } end )
		local t0 = SysTime()
		while ( started and !result and SysTime() - t0 < 30 ) do Wait( 0.05 ) end
		while ( SM.fetch and SysTime() - t0 < 30 ) do Wait( 0.05 ) end
		Wait( 0.5 )
		local during = Summary( frames )
		frames, worst = nil, nil
		result = result or { ok = false, error = started and "no answer in 30 s" or why }
		Write( { kind = "load", ok = result.ok, error = result.error, stale = result.stale, seconds = math.Round( SysTime() - t0, 2 ), framesDuringLoad = during,
			handoverMs = SM.info and SM.info.handoverMs } )
	else
		-- The game's frames for 8 s before the bake, to compare with those during it.
		frames, worst, frameStart = {}, {}, SysTime()
		Wait( 8 )
		local before = Summary( frames )
		Write( { kind = "before", framesBeforeBake = before } )
		-- { "level": 0-3 } bakes that level instead of the setting's (round 14), and the estimate the
		-- player is shown for it is set against the baker's measured peak.
		local level = tonumber( config.level )
		local shown
		if ( SM.Estimate and SM.LevelEstimate ) then
			SM.Estimate()
			local te = SysTime()
			while ( !SM.estimate and SysTime() - te < 60 ) do Wait( 0.25 ) end
			local e = SM.estimate and !SM.estimate.failed and SM.LevelEstimate( level or GetConVar( "pbs_bake_quality" ):GetInt() )
			if ( e ) then shown = { mb = math.Round( e.bytes / 1e6 ), seconds = math.Round( e.seconds ), voxel = e.voxel, coarseVoxel = e.coarseVoxel } end
		end
		frames, worst, frameStart = {}, {}, SysTime()
		local t0 = SysTime()
		local ok, err = SM.Bake( level )
		if ( !ok ) then Write( { kind = "error", error = "bake didn't start: " .. tostring( err ) } ) return end
		local lastStep, steps = "", {}
		while ( true ) do
			local phase, progress, step = SM.Status()
			if ( step != lastStep ) then steps[ #steps + 1 ] = { step = step, at = math.Round( SysTime() - t0, 1 ) } lastStep = step end
			if ( phase != "baking" ) then break end
			Wait( 0.25 )
		end
		local phase, _, _, err = SM.Status()
		-- And the hand-over: until the rooms and portals are all in (they come over a few frames).
		local t1 = SysTime()
		Wait( 0.1 )
		while ( SM.fetch and SysTime() - t1 < 10 ) do Wait( 0.05 ) end
		local during = Summary( frames )
		frames, worst = nil, nil
		local baked = PBS.module.SoundMapInfo and PBS.module.SoundMapInfo() or {}
		Write( { kind = "bake", phase = phase, error = err, wallSeconds = math.Round( SysTime() - t0, 1 ), steps = steps, framesDuringBake = during,
			handoverMs = SM.info and SM.info.handoverMs, level = level, shown = shown,
			peakMb = baked.processPeakBytes and math.Round( baked.processPeakBytes / 1e6 ), bakeSeconds = baked.seconds and math.Round( baked.seconds, 1 ) } )
	end
	Wait( 0.5 )
	SM.Refresh( true )
	local info = SM.info or {}
	local regions, portals = SM.regions or {}, SM.portals or {}
	-- Rooms by size.
	local sizes = { tiny = 0, small = 0, room = 0, hall = 0, huge = 0 }
	local outdoor, maxVolume = 0, 0
	for _, r in ipairs( regions ) do
		local v = r.volume
		sizes[ v < 10 and "tiny" or v < 50 and "small" or v < 500 and "room" or v < 5000 and "hall" or "huge" ] = sizes[ v < 10 and "tiny" or v < 50 and "small" or v < 500 and "room" or v < 5000 and "hall" or "huge" ] + 1
		if ( r.outdoor ) then outdoor = outdoor + 1 end
		maxVolume = math.max( maxVolume, v )
	end
	local eye = EyePos()
	Wait( 0.5 )   -- the engine takes the map over on the next frame
	local st = PBS.module.Stats and PBS.module.Stats() or {}
	Write( { kind = "map", map = game.GetMap(), info = info, sizes = sizes, outdoor = outdoor, largestM3 = math.Round( maxVolume ), spawnRoom = PBS.module.SoundMapRegionAt( eye.x, eye.y, eye.z ),
		engine = { soundMap = st.soundMap, listenerRoom = st.listenerRoom, roomReverbs = st.roomReverbs, maxBlockMs = st.maxBlockMs, lateBlocks = st.lateBlocks } } )

	-- Screenshots: stand in front of a few portals (doors first, then the widest indoor ones).
	if ( config.shots != false ) then
		RunConsoleCommand( "pbs_show_rooms", "1" )
		local viewmodelBefore = GetConVar( "r_drawviewmodel" ) and GetConVar( "r_drawviewmodel" ):GetString() or "1"
		RunConsoleCommand( "r_drawviewmodel", "0" )
		local picks = {}
		for i, p in ipairs( portals ) do if ( p.door ) then picks[ #picks + 1 ] = i end end
		local rest = {}
		for i, p in ipairs( portals ) do
			local ra, rb = regions[ p.a ], regions[ p.b ]
			if ( !p.door and ra and rb and !ra.outdoor and !rb.outdoor ) then rest[ #rest + 1 ] = i end
		end
		table.sort( rest, function( a, b ) return portals[ a ].area > portals[ b ].area end )
		for _, i in ipairs( rest ) do picks[ #picks + 1 ] = i end
		local shots = {}
		for k = 1, math.min( 6, #picks ) do
			local p = portals[ picks[ k ] ]
			local c = Vector( p.center.x, p.center.y, p.center.z )
			local n = Vector( p.normal.x, p.normal.y, p.normal.z )
			-- Back off into room a, at standing eye height above the portal's bottom.
			local from = c - n * 180
			from.z = c.z - p.height * 0.5 + 64
			local ang = ( c - from ):Angle()
			Teleport( from - Vector( 0, 0, 64 ), ang )
			Wait( 1.5 )
			RunConsoleCommand( "jpeg" )
			shots[ #shots + 1 ] = { portal = picks[ k ], door = p.doorClass, width = math.Round( p.width ), height = math.Round( p.height ), area = math.Round( p.area, 2 ), room = PBS.module.SoundMapRegionAt( from.x, from.y, from.z ) }
			Wait( 1 )
		end
		Write( { kind = "shots", shots = shots } )
		RunConsoleCommand( "pbs_show_rooms", "0" )
		RunConsoleCommand( "r_drawviewmodel", viewmodelBefore )
	end

	-- Doors: open and shut one of the sound map's doors through the game. Its state reaches the
	-- module, and the sound through its doorway follows (round 10: after a saved map was loaded,
	-- doors had stopped blocking). Measured across the doorway, 64 units each side.
	-- { "wideDoor": true } (round 12): the widest linked door of any class instead (garage and
	-- hangar doors, shutters).
	local linked, pick = SM.doorLinks or {}, nil
	for _, p in ipairs( portals ) do
		if ( config.wideDoor ) then
			if ( p.door and linked[ p.door ] and p.doorClass != "prop_door_rotating" and ( !pick or ( p.width or 0 ) > ( pick.width or 0 ) ) ) then pick = p end
		elseif ( p.door and p.doorClass == "prop_door_rotating" and linked[ p.door ] ) then
			pick = p break
		end
	end
	if ( pick ) then
		local id = pick.door
		local function Fire( input ) net.Start( "pbs_soundmap_test_door" ) net.WriteUInt( id, 32 ) net.WriteString( input ) net.SendToServer() end
		local c, n = Vector( pick.center.x, pick.center.y, pick.center.z ), Vector( pick.normal.x, pick.normal.y, pick.normal.z )
		local a, b = c - n * 64, c + n * 64
		local function Through()
			local w = PBS.module.SoundWhy( a.x, a.y, a.z, b.x, b.y, b.z ) or {}
			local way = w.ways and w.ways[ 1 ]
			return way and way.loss and math.Round( way.loss[ 2 ], 1 ) or "no way"
		end
		Fire( "Open" )
		Wait( 3 )
		local openState, openLoss = SM.doorStates[ id ], Through()
		Fire( "Close" )
		Wait( 4 )
		local shutState, shutLoss = SM.doorStates[ id ], Through()
		Write( { kind = "door", id = id, class = pick.doorClass, width = pick.width and math.Round( pick.width ), height = pick.height and math.Round( pick.height ), linked = table.Count( linked ), opened = openState, shut = shutState, sentShut = SM.doorSent[ linked[ id ] ], openWayDb = openLoss, shutWayDb = shutLoss } )
	else
		Write( { kind = "door", error = config.wideDoor and "no linked wide door" or "no linked prop_door_rotating", linked = table.Count( linked ) } )
	end

	-- Deafness: hurt by a big blast; how much you hear over time (2-4 s silent, back by ~20 s).
	if ( PBS.Deafness ) then
		local t0 = SysTime()
		PBS.Deafness.Hurt( 1 )
		local samples = {}
		for _, t in ipairs( { 0.5, 2, 3.9, 6, 10, 15, 20 } ) do
			while ( SysTime() - t0 < t ) do Wait( 0.05 ) end
			samples[ #samples + 1 ] = { t = t, hearing = math.Round( PBS.module.Hearing(), 4 ) }
		end
		Write( { kind = "deafness", samples = samples } )

		-- Respawning ends it (round 9): deaf, killed and respawned, hearing back within the fade.
		PBS.Deafness.Hurt( 1 )
		Wait( 1 )
		local before = PBS.module.Hearing()
		net.Start( "pbs_soundmap_test_respawn" ) net.SendToServer()
		Wait( 1.5 )
		Write( { kind = "respawn", hearingBefore = math.Round( before, 4 ), hearingAfter = math.Round( PBS.module.Hearing(), 4 ),
			alive = LocalPlayer():Alive(), fade = GetConVar( "pbs_deaf_respawn_fade" ) and GetConVar( "pbs_deaf_respawn_fade" ):GetFloat() } )
	end

	-- The settings window: every tab builds, the search finds, advanced shows more, and it stays
	-- put while open (drop 9's window reopened itself every frame: it flashed).
	if ( PBS.Settings ) then
		local result = { options = #PBS.Settings.OPTIONS, steady = {} }
		local advancedBefore = GetConVar( "pbs_menu_advanced" ):GetString()
		for _, adv in ipairs( { "0", "1" } ) do
			RunConsoleCommand( "pbs_menu_advanced", adv )
			Wait( 0.3 )
			local ok, f = pcall( PBS.Settings.Open )
			if ( !ok ) then result.error = tostring( f ) break end
			Wait( 1.5 )
			result.steady[ #result.steady + 1 ] = IsValid( f ) and PBS.Settings.window == f
			if ( IsValid( PBS.Settings.window ) ) then PBS.Settings.window:Remove() end
		end
		local ok, g = pcall( PBS.Settings.Open, "deaf" )
		if ( ok ) then Wait( 0.5 ) if ( IsValid( g ) ) then g:Remove() end else result.error = tostring( g ) end
		RunConsoleCommand( "pbs_menu_advanced", advancedBefore )
		result.ok = result.error == nil and result.steady[ 1 ] == true and result.steady[ 2 ] == true
		result.kind = "menu"
		Write( result )
	end

	-- Off really off (the saved setting left alone): which PBS hooks are left.
	if ( PBS.Active ) then
		PBS.Active.Set( false )
		local left = {}
		for event, list in pairs( hook.GetTable() ) do
			for id in pairs( list ) do
				local name = tostring( id )
				if ( string.find( name, "^pbs" ) and !string.find( name, "test" ) and !string.find( name, "frames" ) ) then left[ #left + 1 ] = event .. "/" .. name end
			end
		end
		local timers = timer.Exists( "pbs_soundmap_doors" )
		PBS.Active.Set( true )
		table.sort( left )
		Write( { kind = "off", hooksLeft = left, doorTimerLeft = timers } )
	end

	-- Sound travel in game: a looping noise in the next room, behind the wall beside an opening;
	-- you in front of the opening. It should come from the opening's side, not much quieter than
	-- the same noise as far away in your own room, and the room reverbs ring.
	if ( PBS.module.MadeSound and PBS.module.VoiceEnergy ) then
		local noise = PBS.module.MadeSound( "noise" )
		local regionAt = PBS.module.SoundMapRegionAt
		local function V( t ) return Vector( t.x, t.y, t.z ) end
		local tried, result = 0, { kind = "travel", error = "no opening with room on both sides" }
		for index, p in ipairs( portals ) do
			local ra, rb = regions[ p.a ], regions[ p.b ]
			if ( !p.door and ra and rb and !ra.outdoor and !rb.outdoor and p.width >= 40 and p.width <= 240 and p.height >= 60 ) then
				local c, n, u = V( p.center ), V( p.normal ), V( p.u )
				local floor = c.z - p.height * 0.5
				local listener, source
				for _, back in ipairs( { 150, 110, 200 } ) do
					local at = c - n * back
					at.z = floor + 64
					if ( regionAt( at.x, at.y, at.z ) == p.a ) then listener = at break end
				end
				for _, side in ipairs( { 1, -1 } ) do
					for _, depth in ipairs( { 200, 280, 140 } ) do
						for _, off in ipairs( { 120, 180, 80 } ) do
							local at = c + n * depth + u * ( side * ( p.width * 0.5 + off ) )
							at.z = floor + 48
							if ( !source and regionAt( at.x, at.y, at.z ) == p.b ) then source = at end
						end
					end
				end
				if ( listener and source ) then
					tried = tried + 1
					Teleport( listener - Vector( 0, 0, 64 ), ( c - listener ):Angle() )
					Wait( 1.5 )
					local h = PBS.module.Play( noise, source.x, source.y, source.z, 0, 0, 0, 0.6, 1, 85, 0, true, false )
					Wait( 3 )
					-- With a sound map one sound carries all its ways (through the wall and the opening).
					local dl, dr, _, _, occ = PBS.module.VoiceEnergy( h )
					local right_, up, back = PBS.module.VoiceDirection( h )
					local eye = EyeAngles()
					local from = right_ and eye:Right() * right_ + eye:Up() * up - eye:Forward() * back   -- in the world
					local st = PBS.module.Stats()
					PBS.module.Stop( h, 0.05 )
					Wait( 0.5 )
					-- The same noise in front of the opening, in your room, for comparison.
					local toward, far = ( c - listener ):GetNormalized(), source:Distance( listener )
					local own = listener + toward * math.min( 100, c:Distance( listener ) * 0.8 )
					local h2 = PBS.module.Play( noise, own.x, own.y, own.z, 0, 0, 0, 0.6, 1, 85, 0, true, false )
					Wait( 3 )
					local ol, orr = PBS.module.VoiceEnergy( h2 )
					PBS.module.Stop( h2, 0.05 )
					local function Db( l, r ) return l and math.Round( 10 * math.log10( math.max( 1e-12, l + r ) ), 1 ) end
					-- Which ear the opening is on (facing it it's ahead; the source is to one side).
					local right = ( source - listener ):Dot( ( c - listener ):Angle():Right() ) > 0
					result = { kind = "travel", portal = index, width = math.Round( p.width ), roomYou = st.listenerRoom, roomSource = regionAt( source.x, source.y, source.z ),
						heardDb = Db( dl, dr ), ownRoomDb = Db( ol, orr ), distance = math.Round( far ), ownRoomDistance = math.Round( own:Distance( listener ) ),
						occlusion = occ and math.Round( occ, 2 ), sourceRight = right, rightMinusLeftDb = dl and math.Round( 10 * math.log10( math.max( 1e-12, dr ) / math.max( 1e-12, dl ) ), 1 ),
						-- How far the direction it is heard from is off the opening and off the source (degrees).
						offOpening = from and math.Round( math.deg( math.acos( math.Clamp( from:GetNormalized():Dot( toward ), -1, 1 ) ) ) ),
						offSource = from and math.Round( math.deg( math.acos( math.Clamp( from:GetNormalized():Dot( ( source - listener ):GetNormalized() ), -1, 1 ) ) ) ),
						roomReverbs = st.roomReverbs }
					if ( tried >= 1 and dl ) then break end
				end
			end
		end
		Write( result )
	end

	-- pbs_why: with a gunshot-like sound remembered and a sound playing, it writes its file.
	if ( PBS.Engine and PBS.Engine.recentLoud ) then
		local eye = EyePos()
		table.insert( PBS.Engine.recentLoud, 1, { name = "test/shot.wav", pos = eye + Vector( 600, 0, 0 ), listener = Vector( eye ), t = SysTime() } )
		local sizeBefore = file.Size( "pbs/why.txt", "DATA" ) or 0
		local ok, err = pcall( function() RunConsoleCommand( "pbs_why" ) end )
		Wait( 0.5 )
		local text = file.Read( "pbs/why.txt", "DATA" ) or ""
		Write( { kind = "why", ok = ok and #text > sizeBefore, error = err and tostring( err ), sample = string.sub( text, sizeBefore + 1, sizeBefore + 600 ) } )
	end
	Write( { kind = "done" } )
	file.Write( "pbs_test/soundmap_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_soundmap_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_soundmap_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/soundmap_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
