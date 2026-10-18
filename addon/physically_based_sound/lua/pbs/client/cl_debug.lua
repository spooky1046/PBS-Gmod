-- Debug overlay (plan A17, Debug tab): engine state and timing on screen. pbs_debug 1 to show it.
-- The text is rebuilt four times a second and only drawn in between (0.7 rebuilt it every frame,
-- with four calls into the module: 7 ms a frame on Fazbear's Forgotten, perf test 2026-10-18).

local show = CreateClientConVar( "pbs_debug", "0", true, false, "Show the PBS debug overlay.", 0, 1 )

local lines, nextBuild = {}, 0

local function Build()
	lines = {}
	if ( !PBS.module ) then
		lines[ 1 ] = "PBS: module not loaded (" .. tostring( PBS.loadError ) .. ")"
		return
	elseif ( !PBS.engineReady ) then
		lines[ 1 ] = "PBS: engine off (" .. tostring( PBS.engineError or "pbs_enable 0" ) .. ")"
		return
	end
	local stats = PBS.module.Stats()
	local blockMs = 1000 * ( stats.frameSize or 256 ) / ( stats.sampleRate or 48000 )
	lines[ #lines + 1 ] = string.format( "PBS %s  %s", PBS.module.Version(), PBS.Engine.UseVanilla() and "A/B: VANILLA" or "A/B: PBS" )
	lines[ #lines + 1 ] = string.format( "voices %d  (refused %d, dropped commands %d, given way %d)", stats.activeVoices, stats.rejectedVoices, stats.droppedCommands, stats.stolenVoices or 0 )
	lines[ #lines + 1 ] = string.format( "audio block %.3f ms, worst %.3f ms of %.2f ms budget, late blocks %d", stats.lastBlockMs, stats.maxBlockMs, blockMs, stats.lateBlocks )
	lines[ #lines + 1 ] = string.format( "limiter %.1f dB   device %s, reroutes %d, stops %d   decoded sounds %.1f MB", stats.limiterReductionDb, stats.deviceRunning and "running" or "STOPPED",
		stats.deviceReroutes, stats.deviceStops, ( stats.soundMemoryBytes or 0 ) / 1048576 )
	-- PBS 2: the sound map.
	if ( stats.soundMap ) then
		local info = PBS.SoundMap and PBS.SoundMap.info or {}
		lines[ #lines + 1 ] = string.format( "sound map: %d rooms, %d doorways; you are in room %d, %d room reverbs ringing", info.regions or 0, info.portals or 0, stats.listenerRoom or 0, stats.roomReverbs or 0 )
	else
		local phase = PBS.SoundMap and select( 1, PBS.SoundMap.Status() ) or "none"
		lines[ #lines + 1 ] = "sound map: " .. phase .. " (without one: the older reverb and around-corner search)"
	end
	if ( ( stats.hearing or 1 ) < 0.999 ) then lines[ #lines + 1 ] = string.format( "deaf: hearing %.0f %%", ( stats.hearing or 1 ) * 100 ) end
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
	if ( !stats.soundMap and PBS.module.ReverbStats ) then
		local r = PBS.module.ReverbStats()
		local rt = r.rt60 or {}
		lines[ #lines + 1 ] = r.active and string.format( "reverb: RT60 %.2f / %.2f / %.2f s (low/mid/high), simulation %.1f ms (worst %.1f)", rt[ 1 ] or 0, rt[ 2 ] or 0, rt[ 3 ] or 0,
			r.lastSimMs or 0, r.maxSimMs or 0 ) or ( "reverb: " .. ( GetConVar( "pbs_reverb" ):GetBool() and "waiting for the map" or "OFF" ) )
	end
end

PBS.Hook( "HUDPaint", "pbs_debug", function()
	if ( !show:GetBool() ) then return end
	local now = RealTime()
	if ( now > nextBuild ) then
		nextBuild = now + 0.25
		Build()
	end
	local y = 120
	for i = 1, #lines do
		draw.SimpleTextOutlined( lines[ i ], "DermaDefault", 20, y, color_white, TEXT_ALIGN_LEFT, TEXT_ALIGN_TOP, 1, color_black )
		y = y + 16
	end
end )
