-- Echo test (round 8: "when I fire there's an echo and then it cuts out suddenly"). Runs only
-- when data/pbs_test/echo.json exists. Fires one shot from a few guns and follows it for 5 s:
-- PBS's own output every 100 ms (voices and reverb apart), every sound the shot started and
-- whether any of them stopped before its file ended, and voices stolen or refused meanwhile.

local CONFIG = "pbs_test/echo.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/echo_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS ECHO] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local replies = {}
net.Receive( "pbs_echo", function() local what = net.ReadString() replies[ what ] = net.ReadString() end )
local function Ask( what )
	replies[ what ] = nil
	net.Start( "pbs_echo" ) net.WriteString( what ) net.SendToServer()
	local stop = SysTime() + 10
	while ( SysTime() < stop and replies[ what ] == nil ) do Wait( 0.1 ) end
	return replies[ what ]
end

local function Db( x ) return math.Round( 10 * math.log10( math.max( x, 1e-12 ) ), 1 ) end

-- class: a gun to fire once, or "boom" for an explosion 500 units ahead (no damage).
local function Shot( class )
	if ( class != "boom" and Ask( "gun:" .. class ) != class ) then Write( { kind = "shot", gun = class, error = "not given" } ) return end
	Wait( 2 )
	local maxRing = 0
	local plays = {}
	local enginePlay = PBS.Engine.Play
	PBS.Engine.Play = function( name, pos, vel, opts )
		local h, why = enginePlay( name, pos, vel, opts )
		plays[ #plays + 1 ] = { name = name, handle = h, why = h and nil or why, at = SysTime(), level = opts and opts.level, attached = opts and opts.attach != nil }
		return h, why
	end
	local stats0 = PBS.module.Stats()
	local m0 = { PBS.module.Meter() }
	local fired = SysTime()
	if ( class == "boom" ) then
		net.Start( "pbs_echo" ) net.WriteString( "boom" ) net.SendToServer()
	else
		RunConsoleCommand( "+attack" )
		Wait( 0.05 )
		RunConsoleCommand( "-attack" )
	end
	local windows, last, nextAt = {}, m0, fired + 0.1
	local maxVoices = 0
	while ( SysTime() < fired + 5 ) do
		Wait( 0 )
		local st = PBS.module.Stats()
		maxVoices = math.max( maxVoices, st.activeVoices or 0 )
		maxRing = math.max( maxRing, st.ring or 0 )
		for _, p in ipairs( plays ) do
			if ( p.handle and !p.ended and !PBS.module.VoiceAlive( p.handle ) ) then p.ended = SysTime() end
		end
		if ( SysTime() >= nextAt ) then
			local m = { PBS.module.Meter() }
			local frames = math.max( 1, m[ 5 ] - last[ 5 ] )
			windows[ #windows + 1 ] = { Db( ( m[ 1 ] + m[ 2 ] - last[ 1 ] - last[ 2 ] ) / frames ), Db( ( m[ 3 ] + m[ 4 ] - last[ 3 ] - last[ 4 ] ) / frames ) }
			last, nextAt = m, nextAt + 0.1
		end
	end
	PBS.Engine.Play = enginePlay
	local stats1 = PBS.module.Stats()
	local sounds = {}
	for _, p in ipairs( plays ) do
		local info = PBS.Engine.Info( PBS.Sounds.Resolve( p.name, 75, 100, 1 ) or p.name )
		sounds[ #sounds + 1 ] = {
			name = p.name, level = p.level, attached = p.attached, refused = p.why,
			fileSeconds = info and math.Round( info.seconds, 2 ),
			heardSeconds = p.handle and math.Round( ( p.ended or SysTime() ) - p.at, 2 ),
			started = math.Round( p.at - fired, 2 ),
		}
	end
	local eye = EyePos()
	local up = util.TraceLine( { start = eye, endpos = eye + Vector( 0, 0, 16000 ), mask = MASK_SOLID_BRUSHONLY } )
	Write( {
		kind = "shot", gun = class, map = game.GetMap(), outdoors = up.HitSky,
		dryWetEvery100ms = windows, sounds = sounds, maxVoices = maxVoices, maxRing = math.Round( maxRing, 2 ),
		stolen = ( stats1.stolenVoices or 0 ) - ( stats0.stolenVoices or 0 ), refused = ( stats1.rejectedVoices or 0 ) - ( stats0.rejectedVoices or 0 ),
		reverb = PBS.module.ReverbStats and PBS.module.ReverbStats() or nil,
	} )
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 3 )
	local guns = { "weapon_357", "weapon_shotgun" }
	local mw = Ask( "find_mw" )
	if ( mw and mw != "" ) then guns[ #guns + 1 ] = mw end
	guns[ #guns + 1 ] = "boom"
	-- The reverb's own impulse response where you stand: energy in 0-50 ms, 50-200 ms, 200-500 ms,
	-- 0.5-1 s, 1-2 s, 2-3 s (early reflections against the tail).
	if ( PBS.module.ReverbImpulse ) then
		PBS.module.ReverbImpulse()
		local stop, result = SysTime() + 6, nil
		while ( SysTime() < stop and !result ) do Wait( 0.2 ) result = PBS.module.ReverbImpulseResult() end
		local rounded = {}
		for i, v in ipairs( result or {} ) do rounded[ i ] = math.Round( v, 1 ) end
		Write( { kind = "impulse", map = game.GetMap(), windows = "0-50ms 50-200ms 0.2-0.5s 0.5-1s 1-2s 2-3s", dB = rounded } )
	end
	for _, class in ipairs( guns ) do
		Shot( class )
		Wait( 2 )
	end
	Write( { kind = "done" } )
	file.Write( "pbs_test/echo_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_echo_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_echo_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/echo_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
