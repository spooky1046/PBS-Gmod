-- Performance test (round 8: "a hard map is laggy, even with PBS disabled"). Runs only when
-- data/pbs_test/perf.json exists; its "mode" says what is measured:
--   full     PBS as it is;
--   disabled pbs_enable 0 for the test (put back afterwards);
--   bare     PBS's Lua not loaded at all, only this test (pbs_init.lua checks it): the baseline;
--   ab       pbs_ab 1 (F9: PBS silent, vanilla heard) for the test.
-- With "fresh": true the map's saved files are deleted first, so the map is processed and the
-- around-corner bake runs again during the measurement (what a new map costs).
-- With "nowrap": true the hooks and module calls are not timed one by one (the timing wrappers
-- make garbage of their own); with "nodebug": true the debug overlay's hook is removed for the
-- test (the setting itself is left alone).
-- Lua's heap is sampled every frame: what it grew by between frames, summed, is roughly the
-- garbage made per frame (the collector's work grows with it, and with the heap's size).
-- A busy scene runs (sv_perf_test.lua), then for 20 s: frame times (mean, 95th and 99th
-- percentile, worst), the time each PBS hook took on the client and on the server, and the
-- module's own numbers.

local CONFIG = "pbs_test/perf.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}
local mode = config.mode or "full"
-- On a workshop map the game starts on gm_construct and switches (sv_changelevel_test.lua).
if ( isstring( config.map ) and config.map != "" and config.map != game.GetMap() ) then return end

local function Write( rec )
	rec.realm = "CL"
	rec.mode = mode
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/perf_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS PERF] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local serverReport
net.Receive( "pbs_perf", function() serverReport = util.JSONToTable( net.ReadString() ) end )
local function Send( what ) net.Start( "pbs_perf" ) net.WriteString( what ) net.SendToServer() end

-- Client hooks of PBS, timed.
local spent = {}
local function WrapHooks()
	for event, list in pairs( hook.GetTable() ) do
		for id, fn in pairs( list ) do
			local name = tostring( id )
			if ( isfunction( fn ) and string.find( name, "^pbs" ) and !string.find( name, "perf" ) ) then
				local key = event .. "/" .. name
				spent[ key ] = { seconds = 0, calls = 0 }
				-- Keep ULib's priority (PBS's capture hooks run early to take sounds over).
				local priority
				if ( hook.GetULibTable ) then
					for prio, ids in pairs( hook.GetULibTable()[ event ] or {} ) do
						if ( istable( ids ) and ids[ id ] ) then priority = prio end
					end
				end
				hook.Add( event, id, function( ... )
					local t0 = SysTime()
					local a, b, c, d = fn( ... )
					local s = spent[ key ]
					s.seconds, s.calls = s.seconds + SysTime() - t0, s.calls + 1
					return a, b, c, d
				end, priority )
			end
		end
	end
end

-- Every call into the module, timed (the game waits for these).
local moduleSpent = {}
local function WrapModule()
	if ( !PBS or !PBS.module ) then return end
	for name, fn in pairs( PBS.module ) do
		if ( isfunction( fn ) ) then
			moduleSpent[ name ] = { seconds = 0, calls = 0, worst = 0 }
			PBS.module[ name ] = function( ... )
				local t0 = SysTime()
				local r = { fn( ... ) }
				local d = SysTime() - t0
				local s = moduleSpent[ name ]
				s.seconds, s.calls, s.worst = s.seconds + d, s.calls + 1, math.max( s.worst, d )
				return unpack( r )
			end
		end
	end
end

local frames, last = nil, nil
local heapLast, heapGrowth, heapFrames = nil, 0, 0
hook.Add( "Think", "pbs_perf_frames", function()
	local now = SysTime()
	if ( frames and last ) then frames[ #frames + 1 ] = now - last end
	last = now
	local kb = collectgarbage( "count" )
	if ( frames and heapLast ) then
		if ( kb > heapLast ) then heapGrowth = heapGrowth + kb - heapLast end
		heapFrames = heapFrames + 1
	end
	heapLast = kb
end )

-- Frame times while PBS processes the map (from joining until it is ready).
local function Summary( f )
	table.sort( f )
	local sum = 0
	for _, x in ipairs( f ) do sum = sum + x end
	local function pct( p ) return #f > 0 and math.Round( f[ math.max( 1, math.ceil( #f * p ) ) ] * 1000, 2 ) or -1 end
	return { frames = #f, seconds = math.Round( sum, 1 ), meanMs = #f > 0 and math.Round( sum / #f * 1000, 2 ) or -1, p95Ms = pct( 0.95 ), worstMs = pct( 1 ) }
end

local function Run()
	local enableBefore, stopCheck
	if ( mode != "bare" ) then
		frames = {}
		local joined = SysTime()
		local nextReport, window = SysTime() + 10, {}
		while ( !( PBS.Map and ( PBS.Map.state.phase == "active" or PBS.Map.state.phase == "failed" ) ) ) do
			Wait( 0.5 )
			-- Every 10 s while PBS processes the map: where it is and how smooth the game is.
			if ( SysTime() >= nextReport ) then
				nextReport = SysTime() + 10
				local recent = {}
				for i = math.max( 1, #frames - 2000 ), #frames do recent[ #recent + 1 ] = frames[ i ] end
				local st = PBS.Map and PBS.Map.state or {}
				Write( { kind = "loading", t = math.Round( SysTime() - joined ), phase = st.phase, progress = st.progress and math.Round( st.progress, 3 ), message = st.message,
					frames = Summary( recent ), luaMB = math.Round( collectgarbage( "count" ) / 1024 ) } )
				frames = {}
			end
		end
		local loading = Summary( frames )
		loading.waitedSeconds = math.Round( SysTime() - joined, 1 )
		loading.phase = PBS.Map.state.phase
		loading.mapSeconds = PBS.Map.state.seconds
		loading.message = PBS.Map.state.message
		Write( { kind = "processing", map = game.GetMap(), frames = loading } )
		frames = nil
		if ( config.fresh ) then
			PBS.Map.DeleteFiles()
			PBS.Map.Start()
			Wait( 1 )
			while ( !( PBS.Map.state.phase == "active" or PBS.Map.state.phase == "failed" ) ) do Wait( 0.5 ) end
		end
		if ( mode == "disabled" ) then
			-- What switching PBS off does, without touching the saved setting (pbs_enable is
			-- archived: a test killed before putting it back would leave PBS off for the player).
			enableBefore = PBS.Engine.Start
			stopCheck = { readyBefore = PBS.engineReady == true }
			PBS.Engine.Shutdown()
			stopCheck.readyAfter = PBS.engineReady == true
			stopCheck.statsAfter = PBS.module and PBS.module.Stats and PBS.module.Stats().activeVoices
			PBS.Engine.Start = function() return false end
			if ( PBS.Active ) then PBS.Active.Set( false ) end   -- what pbs_enable 0 does: no hooks
		elseif ( mode == "ab" ) then
			RunConsoleCommand( "pbs_ab", "1" )
		end
	else
		Wait( 20 )
	end
	Wait( 3 )
	Send( "stress" )
	Wait( 8 )   -- props settle into their shoving, NPCs start walking
	if ( !config.nowrap ) then
		WrapHooks()
		WrapModule()
	end
	if ( config.nodebug ) then hook.Remove( "HUDPaint", "pbs_debug" ) end
	local bakeAtStart = PBS and PBS.module and PBS.module.BakeStatus and PBS.module.BakeStatus().phase
	Send( "reset" )
	frames = {}
	heapGrowth, heapFrames = 0, 0
	Wait( 20 )
	local f = frames
	frames = nil
	Send( "report" )
	local stop = SysTime() + 5
	while ( !serverReport and SysTime() < stop ) do Wait( 0.1 ) end
	table.sort( f )
	local sum = 0
	for _, x in ipairs( f ) do sum = sum + x end
	local function pct( p ) return #f > 0 and math.Round( f[ math.max( 1, math.ceil( #f * p ) ) ] * 1000, 2 ) or -1 end
	local client = {}
	for key, s in pairs( spent ) do
		if ( s.calls > 0 ) then client[ #client + 1 ] = { hook = key, ms = math.Round( s.seconds * 1000, 2 ), calls = s.calls } end
	end
	table.sort( client, function( a, b ) return a.ms > b.ms end )
	local calls = {}
	for name, m in pairs( moduleSpent ) do
		if ( m.calls > 0 ) then calls[ #calls + 1 ] = { fn = name, ms = math.Round( m.seconds * 1000, 2 ), calls = m.calls, worstMs = math.Round( m.worst * 1000, 2 ) } end
	end
	table.sort( calls, function( a, b ) return a.ms > b.ms end )
	local rec = {
		moduleCalls = calls,
		kind = "perf", map = game.GetMap(), frames = #f, seconds = math.Round( sum, 1 ),
		meanMs = #f > 0 and math.Round( sum / #f * 1000, 2 ) or -1, p95Ms = pct( 0.95 ), p99Ms = pct( 0.99 ), worstMs = pct( 1 ),
		clientHooks = client, serverHooks = serverReport, props = #ents.FindByClass( "prop_physics" ),
		garbageKBPerFrame = heapFrames > 0 and math.Round( heapGrowth / heapFrames, 1 ) or -1, luaMB = math.Round( collectgarbage( "count" ) / 1024 ),
		nowrap = config.nowrap == true, nodebug = config.nodebug == true,
	}
	if ( PBS and PBS.module and PBS.module.Stats ) then
		local s = PBS.module.Stats()
		rec.audio = { voices = s.activeVoices, lastBlockMs = s.lastBlockMs and math.Round( s.lastBlockMs, 2 ), maxBlockMs = s.maxBlockMs and math.Round( s.maxBlockMs, 2 ), late = s.lateBlocks }
		if ( PBS.module.ReverbStats ) then local r = PBS.module.ReverbStats() rec.reverb = { lastSimMs = r.lastSimMs, maxSimMs = r.maxSimMs, active = r.active } end
		if ( PBS.module.OcclusionStats ) then rec.occlusion = PBS.module.OcclusionStats() end
		if ( PBS.module.BakeStatus ) then local b = PBS.module.BakeStatus() rec.bake = { phase = b.phase, ready = b.ready, atStart = bakeAtStart } end
	end
	rec.fresh = config.fresh == true
	if ( stopCheck ) then stopCheck.readyAtEnd = PBS.engineReady == true rec.stopCheck = stopCheck end
	Write( rec )
	if ( enableBefore ) then
		PBS.Engine.Start = enableBefore
		if ( PBS.Active ) then PBS.Active.Set( true ) end
		PBS.Engine.Start()
	end
	if ( mode == "ab" ) then RunConsoleCommand( "pbs_ab", "0" ) end
	Write( { kind = "done" } )
	file.Write( "pbs_test/perf_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_perf_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_perf_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/perf_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
