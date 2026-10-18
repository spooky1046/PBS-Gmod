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

local frames, last
hook.Add( "Think", "pbs_soundmap_frames", function()
	local now = SysTime()
	if ( frames and last ) then frames[ #frames + 1 ] = now - last end
	last = now
end )
local function Summary( f )
	table.sort( f )
	local sum = 0
	for _, x in ipairs( f ) do sum = sum + x end
	local function pct( p ) return #f > 0 and math.Round( f[ math.max( 1, math.ceil( #f * p ) ) ] * 1000, 1 ) or -1 end
	return { frames = #f, meanMs = #f > 0 and math.Round( sum / #f * 1000, 2 ) or -1, p95Ms = pct( 0.95 ), worstMs = pct( 1 ) }
end

local function Teleport( pos, ang )
	net.Start( "pbs_soundmap_test" ) net.WriteVector( pos ) net.WriteAngle( ang ) net.SendToServer()
end

local function Run()
	while ( !( PBS.Map and ( PBS.Map.state.phase == "active" or PBS.Map.state.phase == "failed" ) ) ) do Wait( 0.5 ) end
	Wait( 2 )
	local SM = PBS.SoundMap
	if ( config.load ) then
		local ok, err = SM.Load()
		Write( { kind = "load", ok = ok, error = err } )
	else
		-- The game's frames for 8 s before the bake, to compare with those during it.
		frames = {}
		Wait( 8 )
		local before = Summary( frames )
		Write( { kind = "before", framesBeforeBake = before } )
		frames = {}
		local t0 = SysTime()
		local ok, err = SM.Bake()
		if ( !ok ) then Write( { kind = "error", error = "bake didn't start: " .. tostring( err ) } ) return end
		local lastStep, steps = "", {}
		while ( true ) do
			local phase, progress, step = SM.Status()
			if ( step != lastStep ) then steps[ #steps + 1 ] = { step = step, at = math.Round( SysTime() - t0, 1 ) } lastStep = step end
			if ( phase != "baking" ) then break end
			Wait( 0.25 )
		end
		local phase, _, _, err = SM.Status()
		local during = Summary( frames )
		frames = nil
		Write( { kind = "bake", phase = phase, error = err, wallSeconds = math.Round( SysTime() - t0, 1 ), steps = steps, framesDuringBake = during } )
	end
	Wait( 0.5 )
	SM.Refresh()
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

	-- Doors: open and shut one of the sound map's doors through the game; the state the client
	-- passes to the module follows.
	local links, pick = SM.doorLinks or {}, nil
	for i, link in ipairs( links ) do
		if ( IsValid( link.ent ) and link.class == "prop_door_rotating" ) then pick = i break end
	end
	if ( pick ) then
		local ent = links[ pick ].ent
		local function Fire( input ) net.Start( "pbs_soundmap_test_door" ) net.WriteEntity( ent ) net.WriteString( input ) net.SendToServer() end
		local before = links[ pick ].open
		Fire( "Open" )
		Wait( 3 )
		local opened = links[ pick ].open
		Fire( "Close" )
		Wait( 4 )
		Write( { kind = "door", door = pick, class = links[ pick ].class, before = before, opened = opened, shut = links[ pick ].open, linked = #links } )
	else
		Write( { kind = "door", error = "no linked prop_door_rotating", linked = #links } )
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
	end

	-- The settings window: every tab builds, the search finds, advanced shows more.
	if ( PBS.Settings ) then
		local ok, err = pcall( function()
			local f = PBS.Settings.Open()
			f:Remove()
			local g = PBS.Settings.Open( "deaf" )
			g:Remove()
			RunConsoleCommand( "pbs_menu_advanced", "1" )
		end )
		Wait( 0.5 )
		local ok2, err2 = pcall( function() local h = PBS.Settings.Open() h:Remove() end )
		RunConsoleCommand( "pbs_menu_advanced", "0" )
		Write( { kind = "menu", ok = ok and ok2, error = tostring( err or err2 ), options = #PBS.Settings.OPTIONS } )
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
