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
			string.format( "decoded sounds %.1f MB   voices given way %d", ( stats.soundMemoryBytes or 0 ) / 1048576, stats.stolenVoices or 0 ),
		}
		if ( PBS.Map ) then
			local s, m = PBS.Map.state, PBS.Map.state.stats
			lines[ #lines + 1 ] = s.phase == "active" and m
				and string.format( "map: %d brushes, %d props, %d displacements, %d moving objects (built in %.1f s)", m.brushesBlock or 0, m.propsPlaced or 0,
					m.displacements or 0, table.Count( PBS.Map.objects or {} ), s.seconds or 0 )
				or string.format( "map: %s %s", s.phase, s.message or "" )
		end
		if ( PBS.module.OcclusionStats ) then
			local o = PBS.module.OcclusionStats()
			lines[ #lines + 1 ] = string.format( "occlusion: %s, %d sounds, pass %.2f ms (worst %.2f), %d rays each", GetConVar( "pbs_occlusion" ):GetBool() and "on" or "OFF",
				o.sources or 0, o.lastPassMs or 0, o.maxPassMs or 0, GetConVar( "pbs_occlusion_samples" ):GetInt() )
		end
		if ( PBS.module.ReverbStats ) then
			local r = PBS.module.ReverbStats()
			local rt = r.rt60 or {}
			lines[ #lines + 1 ] = r.active and string.format( "reverb: RT60 %.2f / %.2f / %.2f s (low/mid/high), simulation %.1f ms (worst %.1f), %s", rt[ 1 ] or 0, rt[ 2 ] or 0, rt[ 3 ] or 0,
				r.lastSimMs or 0, r.maxSimMs or 0, r.embree and "Embree" or "Steam Audio tracer" ) .. ( ( r.spots or 0 ) > 0 and string.format( ", %d reverb spot(s)", r.spots ) or "" ) or ( "reverb: " .. ( GetConVar( "pbs_reverb" ):GetBool() and "waiting for the map" or "OFF" ) )
		end
		if ( PBS.module.BakeStatus and GetConVar( "pbs_pathing" ):GetBool() ) then
			local b = PBS.module.BakeStatus()
			lines[ #lines + 1 ] = b.ready and string.format( "around corners: %d probes (%s)", b.probes, b.fromCache and "from the cache" or string.format( "baked in %.0f s", b.seconds ) )
				or string.format( "around corners: %s %d%% %s", b.phase, math.floor( ( b.progress or 0 ) * 100 ), b.error or "" )
		end
	end

	local y = 120
	for _, line in ipairs( lines ) do
		draw.SimpleTextOutlined( line, "DermaDefault", 20, y, color_white, TEXT_ALIGN_LEFT, TEXT_ALIGN_TOP, 1, color_black )
		y = y + 16
	end
end )
