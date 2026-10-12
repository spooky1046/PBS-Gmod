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
