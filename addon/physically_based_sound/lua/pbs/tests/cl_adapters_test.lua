-- Compatibility adapters in play, client side. Runs only when data/pbs_test/adapters.json exists.
-- Logs where PBS plays a bomb pack's blast (compared with where the bomb was) and what MW Base's
-- environment layers became.

local CONFIG = "pbs_test/adapters.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/adapters_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS ADAPTERS] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local replies = {}
net.Receive( "pbs_adapters", function() local what = net.ReadString() replies[ what ] = net.ReadVector() end )
local function WaitReply( names, timeout )
	local stop = SysTime() + timeout
	while ( SysTime() < stop ) do
		for _, n in ipairs( names ) do if ( replies[ n ] ) then return n, replies[ n ] end end
		Wait( 0.1 )
	end
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 2 )

	-- Bomb.
	local plays = {}
	local play = PBS.Engine.Play
	PBS.Engine.Play = function( name, pos, vel, opts )
		if ( PBS.Compat.inBlast ) then plays[ #plays + 1 ] = { name = name, pos = pos } end
		return play( name, pos, vel, opts )
	end
	local traced = {}
	PBS.Relay.trace = function( what, name ) if ( string.find( what, "blast", 1, true ) ) then traced[ #traced + 1 ] = what .. " " .. tostring( name ) end end
	net.Start( "pbs_adapters" ) net.WriteString( "bomb" ) net.SendToServer()
	local what, bombPos = WaitReply( { "bomb_at", "bomb_none" }, 20 )
	Wait( 6 )   -- the explosion, then its shockwave reaching us
	PBS.Engine.Play = play
	PBS.Relay.trace = nil
	local eye = LocalPlayer():EyePos()
	local rec = { kind = "blast", bomb = what, traced = traced, plays = #plays }
	if ( what == "bomb_at" and plays[ 1 ] ) then
		local toBomb = ( bombPos - eye ):GetNormalized()
		local toSound = ( plays[ 1 ].pos - eye ):GetNormalized()
		rec.dotToBomb = math.Round( toBomb:Dot( toSound ), 3 )
		rec.soundDistance = math.Round( plays[ 1 ].pos:Distance( eye ) )
		rec.name = plays[ 1 ].name
	end
	Write( rec )

	-- MW Base.
	traced = {}
	PBS.Relay.trace = function( what, name ) traced[ #traced + 1 ] = what .. " " .. tostring( name ) end
	net.Start( "pbs_adapters" ) net.WriteString( "mwbase" ) net.SendToServer()
	WaitReply( { "mw_done" }, 20 )
	Wait( 1 )
	PBS.Relay.trace = nil
	Write( { kind = "mwbase_client", traced = traced } )

	-- GWater2.
	net.Start( "pbs_adapters" ) net.WriteString( "gwater" ) net.SendToServer()
	local g = WaitReply( { "gwater_added", "gwater_none" }, 20 )
	if ( g == "gwater_added" ) then
		local maxInside, maxPBS, samples = false, false, {}
		for i = 1, 30 do
			Wait( 0.1 )
			local inside = PBS.Engine.InGWater( EyePos() )
			local pbs = PBS.module.Stats().listenerInWater
			maxInside = maxInside or inside
			maxPBS = maxPBS or pbs
			if ( i % 5 == 0 ) then
				local n = gwater2 and gwater2.solver and gwater2.solver:GetParticlesInRadius( EyePos(), gwater2.solver:GetParameter( "fluid_rest_distance" ) * 2 ) or -1
				samples[ #samples + 1 ] = { t = i / 10, near = n, inside = inside, pbs = pbs }
			end
		end
		Wait( 6 )
		Write( { kind = "gwater_client", everInside = maxInside, everPBS = maxPBS, samples = samples, afterwards = PBS.module.Stats().listenerInWater } )
	else
		Write( { kind = "gwater_client", available = false } )
	end

	Write( { kind = "done" } )
	file.Write( "pbs_test/adapters_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_adapters_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_adapters_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/adapters_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
