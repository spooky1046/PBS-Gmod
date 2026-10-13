-- Strafing test (round 8: "sounds come from the side I'm moving to"). Runs only when
-- data/pbs_test/strafe.json exists. A sound plays 400 units ahead; the player is moved sideways
-- at 300 units/s, stopped, moved back. For each phase: the ear balance of that one sound as PBS
-- renders it, of all PBS voices, of PBS's reverb, and of everything the game outputs (GMod's own
-- sounds included); and where the sound truly is (how far to your right, -1..1). While moving
-- left, a sound ahead drifts to your right, so its balance should go to the right too.

local CONFIG = "pbs_test/strafe.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/strafe_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS STRAFE] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end

local function Balance( l, r ) return math.Round( 10 * math.log10( math.max( l, 1e-12 ) / math.max( r, 1e-12 ) ), 2 ) end

local handle, source
local function Energy( h )
	local dl, dr, pl, pr, occ, pathing = PBS.module.VoiceEnergy( h )
	return dl and { dl, dr, pl, pr, occ, pathing } or nil
end
local function Parts( e0, e1 )
	if ( !e0 or !e1 ) then return { voice = "gone" } end
	local direct = ( e1[ 1 ] - e0[ 1 ] ) + ( e1[ 2 ] - e0[ 2 ] )
	local path = ( e1[ 3 ] - e0[ 3 ] ) + ( e1[ 4 ] - e0[ 4 ] )
	return {
		direct = Balance( e1[ 1 ] - e0[ 1 ], e1[ 2 ] - e0[ 2 ] ),
		path = path > 0 and Balance( e1[ 3 ] - e0[ 3 ], e1[ 4 ] - e0[ 4 ] ) or "none",
		pathVsDirect = path > 0 and math.Round( 10 * math.log10( path / math.max( direct, 1e-12 ) ), 1 ) or "none",
		voice = Balance( e1[ 1 ] - e0[ 1 ] + e1[ 3 ] - e0[ 3 ], e1[ 2 ] - e0[ 2 ] + e1[ 4 ] - e0[ 4 ] ),
		occlusion = math.Round( e1[ 5 ], 2 ), pathing = e1[ 6 ],
	}
end

local function Measure( seconds, h, at )
	h, at = h or handle, at or source
	local e0 = Energy( h )
	local m0 = { PBS.module.Meter() }
	PBS.module.LoopbackReset()
	local start = EyePos()
	local left = -Angle( 0, EyeAngles().y, 0 ):Right()
	local stop = SysTime() + seconds
	local right, err, n = 0, 0, 0
	while ( SysTime() < stop ) do
		Wait( 0 )
		local eye, ang = EyePos(), EyeAngles()
		local truth = ( at - eye ):GetNormalized():Dot( ang:Right() )
		right = right + truth
		local x = PBS.module.VoiceDirection( h )
		if ( x ) then err = err + ( x - truth ) end
		n = n + 1
	end
	local m1 = { PBS.module.Meter() }
	local _, _, _, gl, gr = PBS.module.LoopbackRead()
	local r = Parts( e0, Energy( h ) )
	r.dry = Balance( m1[ 1 ] - m0[ 1 ], m1[ 2 ] - m0[ 2 ] )
	r.wet = Balance( m1[ 3 ] - m0[ 3 ], m1[ 4 ] - m0[ 4 ] )
	r.wetVsDry = math.Round( 10 * math.log10( math.max( 1e-12, m1[ 3 ] + m1[ 4 ] - m0[ 3 ] - m0[ 4 ] ) / math.max( 1e-12, m1[ 1 ] + m1[ 2 ] - m0[ 1 ] - m0[ 2 ] ) ), 1 )
	r.game = math.Round( gl - gr, 2 )
	r.trueRight = math.Round( right / math.max( 1, n ), 2 )
	r.dirError = math.Round( err / math.max( 1, n ), 3 )
	r.movedLeft = math.Round( ( EyePos() - start ):Dot( left ) )
	return r
end

-- White noise made by the engine: every frequency, so the ear difference shows (a bass-heavy
-- machine thud hardly has one, which made the first runs of this test misleading).
local noiseId
local function PlayNoise( at )
	noiseId = noiseId or PBS.module.MadeSound( "noise" )
	local h = PBS.module.Play( noiseId, at.x, at.y, at.z, 0, 0, 0, 0.6, 1, 85, 0, true, false )
	return h != 0 and h or nil
end

local function Move( dir, seconds )
	net.Start( "pbs_strafe" ) net.WriteFloat( dir ) net.WriteFloat( seconds ) net.SendToServer()
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 2 )
	local ok = PBS.module.LoopbackStart()
	if ( !ok ) then Write( { kind = "error", error = "no loopback" } ) return end
	local eye = LocalPlayer():EyePos()
	local fwd = Angle( 0, LocalPlayer():EyeAngles().y, 0 ):Forward()
	source = eye + fwd * 400
	local clear = util.TraceLine( { start = eye, endpos = source, mask = MASK_SOLID_BRUSHONLY } )
	Write( { kind = "setup", map = game.GetMap(), sourceInSight = !clear.Hit, hitFraction = math.Round( clear.Fraction, 2 ) } )
	-- Calibration, standing still: the same sound 400 units to your right, then to your left.
	local ang = Angle( 0, LocalPlayer():EyeAngles().y, 0 )
	for _, side in ipairs( { 1, -1 } ) do
		local at = eye + ang:Right() * 400 * side
		local c = PlayNoise( at )
		Wait( 1 )
		local r = Measure( 0.6, c, at )
		r.kind, r.side = "calibration", side > 0 and "right" or "left"
		Write( r )
		PBS.Engine.Stop( c, 0.05 )
		Wait( 0.5 )
	end
	local h = PlayNoise( source )
	handle = h
	Wait( 1 )
	local dopplerBefore = GetConVar( "pbs_doppler" ):GetString()
	for _, doppler in ipairs( { 1, 0 } ) do
		RunConsoleCommand( "pbs_doppler", tostring( doppler ) )
		Wait( 0.5 )
		local r = {}
		r.still = Measure( 0.5 )
		Move( 1, 1.2 )                 -- to the left
		Wait( 0.3 )
		r.movingLeft = Measure( 0.6 )
		Wait( 0.5 )
		r.stillLeft = Measure( 0.5 )
		Move( -1, 1.2 )                -- back to the right
		Wait( 0.3 )
		r.movingRight = Measure( 0.6 )
		Wait( 0.5 )
		r.stillBack = Measure( 0.5 )
		r.kind, r.doppler = "strafe", doppler
		Write( r )
	end
	PBS.Engine.Stop( h, 0.1 )
	RunConsoleCommand( "pbs_doppler", dopplerBefore )
	PBS.module.LoopbackStop()
	Write( { kind = "done", note = "balances in dB, + = left ear louder; trueRight + = the sound is to your right; direct/path = that one sound, dry = all PBS voices, wet = PBS reverb, game = everything GMod outputs" } )
	file.Write( "pbs_test/strafe_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_strafe_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_strafe_test", function()
	if ( !co or SysTime() < wake ) then return end
	local okRun, err = coroutine.resume( co )
	if ( !okRun ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/strafe_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
