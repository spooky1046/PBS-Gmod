-- The partial addons set off in game, client side (see sv_partials_test.lua). Logs every sound
-- PBS was asked to play during each scenario (name, level, how far, whether it came from the
-- scenario's direction) and every sound that stayed vanilla, and the voices left afterwards.

local CONFIG = "pbs_test/partials.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/partials_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS PARTIALS] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local replies = {}
net.Receive( "pbs_partials", function() local what = net.ReadString() replies[ what ] = net.ReadVector() end )
local function WaitReply( names, timeout )
	local stop = SysTime() + timeout
	while ( SysTime() < stop ) do
		for _, n in ipairs( names ) do if ( replies[ n ] ) then return n, replies[ n ] end end
		Wait( 0.1 )
	end
end

local function Scenario( name, seconds )
	replies = {}
	local plays, traced = {}, {}
	local play = PBS.Engine.Play
	local where
	PBS.Engine.Play = function( snd, pos, vel, opts )
		local handle, why = play( snd, pos, vel, opts )
		if ( #plays < 60 ) then
			local eye = EyePos()
			local rec = { name = snd, level = opts and opts.level, played = handle != nil, why = why, dist = pos and math.Round( pos:Distance( eye ) ) }
			if ( where and pos and pos:Distance( eye ) > 1 ) then rec.dot = math.Round( ( pos - eye ):GetNormalized():Dot( ( where - eye ):GetNormalized() ), 2 ) end
			plays[ #plays + 1 ] = rec
		end
		return handle, why
	end
	PBS.Relay.trace = function( what, snd ) if ( what != "relayed" and what != "local" and #traced < 40 ) then traced[ #traced + 1 ] = what .. " " .. tostring( snd ) end end
	local voicesBefore = PBS.module.Stats().activeVoices
	net.Start( "pbs_partials" ) net.WriteString( name ) net.SendToServer()
	local r, pos = WaitReply( { "at", "none" }, 20 )
	where = pos
	if ( r == "at" ) then Wait( seconds ) end
	PBS.Engine.Play = play
	PBS.Relay.trace = nil
	Wait( 4 )
	Write( { kind = name, found = r == "at", plays = plays, otherTraces = traced, voicesBefore = voicesBefore, voicesAfter = PBS.module.Stats().activeVoices } )
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 2 )
	Scenario( "gb5", 8 )
	Scenario( "gwarheads", 8 )
	Scenario( "gmissiles", 8 )
	Scenario( "drgbase", 10 )
	Write( { kind = "done" } )
	file.Write( "pbs_test/partials_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_partials_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_partials_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/partials_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
