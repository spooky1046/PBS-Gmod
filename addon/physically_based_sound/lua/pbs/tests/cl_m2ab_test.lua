-- A/B loudness measurement (plan A11, M2 "A/B loudness-matched within 1 dB").
-- Runs only when data/pbs_test/m2ab.json exists.
--
-- The same looping sound is played straight ahead at several distances and sound levels,
-- first through vanilla GMod (CreateSound on a hidden prop) and then through PBS. A
-- loopback recording of the output device measures what actually came out. Results go to
-- data/pbs_test/m2ab_results.txt; tools/fit-distance.mjs fits the distance model to them.

local CONFIG = "pbs_test/m2ab.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

local SOUND = config.sound or "vehicles/v8/v8_idle_loop1.wav"
local CASES = config.cases or {
	{ level = 75, dists = { 50, 100, 200, 400, 800, 1600 } },
	{ level = 90, dists = { 100, 400, 1600, 3200 } },
	{ level = 140, dists = { 400, 1600, 6400 } },
}
local SETTLE = config.settleSeconds or 1.0
local MEASURE = config.measureSeconds or 2.0

local function Write( rec )
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/m2ab_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS A/B] ", util.TableToJSON( rec ) )
end

local function Run()
	local co = coroutine.create( function()
		local function wait( s ) local t = SysTime() + s while SysTime() < t do coroutine.yield() end end
		-- Median of short windows, so a stray sound in one window does not skew the result.
		local function measure()
			local windows, peak = {}, -200
			local n = math.max( 3, math.floor( MEASURE / 0.25 ) )
			for i = 1, n do
				PBS.module.LoopbackReset()
				wait( MEASURE / n )
				local rms, p = PBS.module.LoopbackRead()
				windows[ i ] = rms
				peak = math.max( peak, p )
			end
			table.sort( windows )
			return windows[ math.floor( n / 2 ) + 1 ], peak, windows[ 1 ], windows[ n ]
		end

		wait( config.delay or 10 )
		local ok, modeOrErr = PBS.module.LoopbackStart()
		if ( !ok ) then Write( { phase = "error", err = modeOrErr } ) net.Start( "pbs_m2ab_done" ) net.SendToServer() return end
		local captureMode = modeOrErr

		-- Raw PBS level for the measurement, restored at the end.
		local savedCalibration = GetConVar( "pbs_calibration_db" ):GetString()
		if ( !config.keepCalibration ) then RunConsoleCommand( "pbs_calibration_db", "0" ) end
		wait( 1 )

		local floor = measure()
		local st = PBS.module.Stats()
		Write( { phase = "floor", capture = captureMode, defaults = PBS.module.DefaultSettings(), reference = GetConVar( "pbs_reference_m" ):GetString(), compression = GetConVar( "pbs_level_compression" ):GetString(), rolloff = GetConVar( "pbs_rolloff" ):GetString(), latencyMs = st.deviceLatencyMs, deviceRate = st.deviceSampleRate, calibration = GetConVar( "pbs_calibration_db" ):GetString(), rms = floor, focus = system.HasFocus(), mute_losefocus = GetConVar( "snd_mute_losefocus" ):GetString() } )

		-- Make sure PBS has the file decoded before measuring.
		local path = PBS.Sounds.Parse( SOUND )
		local t0 = SysTime()
		while ( !PBS.Sounds.Get( path ) and SysTime() - t0 < 10 ) do coroutine.yield() end
		local id = PBS.Sounds.Get( path )
		if ( !id ) then Write( { phase = "error", err = "sound did not load: " .. tostring( PBS.Sounds.Status( path ) ) } ) return end

		local prop = ClientsideModel( "models/props_junk/PopCan01a.mdl" )
		prop:SetNoDraw( true )

		for _, case in ipairs( CASES ) do
			for _, dist in ipairs( case.dists ) do
				local ply = LocalPlayer()
				local eye = ply:EyePos()
				local fwd = Angle( 0, ply:EyeAngles().y, 0 ):Forward()
				local pos = eye + fwd * dist
				prop:SetPos( pos )

				-- Vanilla.
				local patch = CreateSound( prop, SOUND )
				patch:SetSoundLevel( case.level )
				patch:PlayEx( 1, 100 )
				wait( SETTLE )
				local vRms, vPeak, vMin, vMax = measure()
				patch:Stop()
				wait( 0.6 )

				-- PBS.
				local h = PBS.module.Play( id, pos.x, pos.y, pos.z, 0, 0, 0, 1, 1, case.level, 0, true, false )
				wait( SETTLE )
				local pRms, pPeak, pMin, pMax = measure()
				PBS.module.Stop( h, 0.02 )
				wait( 0.6 )

				Write( { phase = "case", level = case.level, dist = dist, metres = dist * 0.0254,
					vanilla = vRms, vanillaPeak = vPeak, vanillaSpread = vMax - vMin, pbs = pRms, pbsPeak = pPeak, pbsSpread = pMax - pMin, floor = floor,
					focus = system.HasFocus(), diff = pRms - vRms } )
			end
		end

		prop:Remove()
		PBS.module.LoopbackStop()
		RunConsoleCommand( "pbs_calibration_db", savedCalibration )
		wait( 0.5 )
		Write( { phase = "done", mute_losefocus = GetConVar( "snd_mute_losefocus" ):GetString() } )
		net.Start( "pbs_m2ab_done" )
		net.SendToServer()
	end )

	hook.Add( "Think", "pbs_m2ab_test", function()
		if ( coroutine.status( co ) == "dead" ) then hook.Remove( "Think", "pbs_m2ab_test" ) return end
		local ok, err = coroutine.resume( co )
		if ( !ok ) then Write( { phase = "error", err = tostring( err ) } ) hook.Remove( "Think", "pbs_m2ab_test" ) end
	end )
end

hook.Add( "InitPostEntity", "pbs_m2ab_test", function() timer.Simple( 1, Run ) end )
