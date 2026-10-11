-- M2 smoke test, client side. Runs only when data/pbs_test/m2.json exists.
-- Samples the engine while the test emitters play, exercises device restarts, pause and the
-- A/B switch, and writes one JSON line per phase to data/pbs_test/m2_results.txt.

local CONFIG = "pbs_test/m2.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

local function Record( phase, extra )
	local s = PBS.module and PBS.module.Stats() or {}
	local rec = {
		phase = phase, t = SysTime(), ready = PBS.engineReady == true, err = PBS.engineError,
		voices = s.activeVoices, refused = s.rejectedVoices, dropped = s.droppedCommands,
		blocks = s.blocks, late = s.lateBlocks, lastMs = s.lastBlockMs, maxMs = s.maxBlockMs,
		limiterDb = s.limiterReductionDb, device = s.deviceRunning, reroutes = s.deviceReroutes,
		stops = s.deviceStops, latencyMs = s.deviceLatencyMs, deviceRate = s.deviceSampleRate,
		soundMB = ( s.soundMemoryBytes or 0 ) / 1048576,
	}
	if ( extra ) then table.Merge( rec, extra ) end
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/m2_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS M2] ", util.TableToJSON( rec ) )
	return rec
end

local function Run()
	local co = coroutine.create( function()
		local function wait( s ) local t = SysTime() + s while SysTime() < t do coroutine.yield() end end

		wait( ( config.delay or 8 ) + 6 )
		Record( "start" )

		-- Steady state: emitters playing through PBS.
		local first = Record( "steady_begin" )
		local frameMs = {}
		local t0 = SysTime()
		while SysTime() - t0 < ( config.steadySeconds or 20 ) do
			frameMs[ #frameMs + 1 ] = FrameTime() * 1000
			coroutine.yield()
		end
		table.sort( frameMs )
		local last = Record( "steady_end", { frameMsP50 = frameMs[ math.floor( #frameMs * 0.5 ) + 1 ], frameMsP99 = frameMs[ math.floor( #frameMs * 0.99 ) + 1 ] } )
		Record( "steady_summary", { lateDuring = ( last.late or 0 ) - ( first.late or 0 ), blocksDuring = ( last.blocks or 0 ) - ( first.blocks or 0 ) } )

		-- Device restarts (stand-in for unplugging / changing the default device).
		for i = 1, 3 do
			local ok, err = PBS.module.RestartDevice()
			wait( 1.5 )
			Record( "device_restart", { attempt = i, ok = ok, err = err } )
		end

		-- Pause and resume.
		PBS.module.SetPaused( true )
		wait( 1 )
		local paused = Record( "paused" )
		wait( 1 )
		local stillPaused = Record( "paused_later" )
		PBS.module.SetPaused( false )
		wait( 1 )
		Record( "resumed", { blocksWhilePaused = ( stillPaused.blocks or 0 ) - ( paused.blocks or 0 ) } )

		-- A/B switch to vanilla and back.
		RunConsoleCommand( "pbs_ab", "1" )
		wait( 3 )
		Record( "ab_vanilla", { useVanilla = PBS.Engine.UseVanilla() } )
		RunConsoleCommand( "pbs_ab", "0" )
		wait( 3 )
		Record( "ab_pbs", { useVanilla = PBS.Engine.UseVanilla() } )

		Record( "done" )
		net.Start( "pbs_m2_done" )
		net.SendToServer()
	end )

	hook.Add( "Think", "pbs_m2_test", function()
		if ( coroutine.status( co ) == "dead" ) then hook.Remove( "Think", "pbs_m2_test" ) return end
		local ok, err = coroutine.resume( co )
		if ( !ok ) then Record( "error", { err = tostring( err ) } ) hook.Remove( "Think", "pbs_m2_test" ) end
	end )
end

hook.Add( "InitPostEntity", "pbs_m2_test", function() timer.Simple( 1, Run ) end )
