-- Debug overlay (plan A17, Debug tab): engine state and timing on screen.
-- pbs_debug 1 to show it.

local show = CreateClientConVar( "pbs_debug", "0", true, false, "Show the PBS debug overlay.", 0, 1 )

local stats, nextStats = {}, 0

hook.Add( "HUDPaint", "pbs_debug", function()
	if ( !show:GetBool() ) then return end

	local lines = {}
	if ( !PBS.module ) then
		lines[ 1 ] = "PBS: module not loaded (" .. tostring( PBS.loadError ) .. ")"
	elseif ( !PBS.engineReady ) then
		lines[ 1 ] = "PBS: engine off (" .. tostring( PBS.engineError or "pbs_enable 0" ) .. ")"
	else
		if ( RealTime() > nextStats ) then
			stats = PBS.module.Stats()
			nextStats = RealTime() + 0.25
		end
		local blockMs = 1000 * ( stats.frameSize or 256 ) / ( stats.sampleRate or 48000 )
		lines = {
			string.format( "PBS %s  %s", PBS.module.Version(), PBS.Engine.UseVanilla() and "A/B: VANILLA" or "A/B: PBS" ),
			string.format( "voices %d  (refused %d, dropped commands %d)", stats.activeVoices, stats.rejectedVoices, stats.droppedCommands ),
			string.format( "audio block %.3f ms, worst %.3f ms of %.2f ms budget, late blocks %d", stats.lastBlockMs, stats.maxBlockMs, blockMs, stats.lateBlocks ),
			string.format( "limiter %.1f dB   device %s, reroutes %d, stops %d", stats.limiterReductionDb, stats.deviceRunning and "running" or "STOPPED", stats.deviceReroutes, stats.deviceStops ),
			string.format( "decoded sounds %.1f MB", ( stats.soundMemoryBytes or 0 ) / 1048576 ),
		}
	end

	local y = 120
	for _, line in ipairs( lines ) do
		draw.SimpleTextOutlined( line, "DermaDefault", 20, y, color_white, TEXT_ALIGN_LEFT, TEXT_ALIGN_TOP, 1, color_black )
		y = y + 16
	end
end )
