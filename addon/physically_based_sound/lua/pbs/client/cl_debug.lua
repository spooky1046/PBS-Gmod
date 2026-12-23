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
		local t = PBS.Map and PBS.Map.things
		lines[ #lines + 1 ] = GetConVar( "pbs_objects" ):GetFloat() == 0 and "cars and props: OFF"
			or string.format( "cars and props: %d of %d block sound, up to %.0f m away", t and t.count or 0, t and #t.list or 0, ( t and t.reach or 0 ) / 40 )
		if ( PBS.Glide and PBS.Glide.on ) then lines[ #lines + 1 ] = string.format( "Glide: %d engines, %d sounds", PBS.Glide.Count() ) end
		if ( PBS.Files and PBS.Files.on and next( PBS.Files.live ) ) then lines[ #lines + 1 ] = string.format( "files played by add-ons: %d (%d heard, %d loading)", PBS.Files.Count() ) end
		if ( stats.soundMap ) then
			lines[ #lines + 1 ] = GetConVar( "pbs_early" ):GetInt() == 0 and "wall slaps: OFF"
				or string.format( "wall slaps: %d bounces off %d surfaces round you, %.2f ms a pass", o.earlyPaths or 0, o.earlySurfaces or 0, o.earlyMs or 0 )
			lines[ #lines + 1 ] = GetConVar( "pbs_wall_sound" ):GetFloat() == 0 and "walls carry sound: OFF" or string.format( "walls carry sound: %.2f ms a look", o.wallMs or 0 )
		end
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

-- pbs_why: how PBS hears the sounds playing now and the last loud ones (gunfire, explosions, from
-- where you were then): straight through walls, round nearby corners, through the sound map's
-- rooms. Printed and saved to data/pbs/why.txt, to send when something sounds wrong.
local function Db3( t ) return t and string.format( "%.0f / %.0f / %.0f dB", t[ 1 ], t[ 2 ], t[ 3 ] ) or "-" end

local function Describe( name, pos, listener, level, ago )
	local w = PBS.module.SoundWhy( listener.x, listener.y, listener.z, pos.x, pos.y, pos.z, level or 75 ) or {}
	local lines = { string.format( "%s (level %d), %.1f m away%s", tostring( name ), level or 75, w.metres or 0, ago and string.format( " (%.0f s ago)", ago ) or "" ) }
	if ( w.mapped == nil ) then
		lines[ #lines + 1 ] = "  no sound map on this map"
	elseif ( w.mapped ) then
		lines[ #lines + 1 ] = string.format( "  you in room %d, it in room %d%s", w.yourRoom, w.itsRoom, w.yourRoom == w.itsRoom and " (the same room)" or "" )
	else
		lines[ #lines + 1 ] = "  not in the sound map (inside a wall or prop, or outside the baked air)"
	end
	if ( w.visible ) then lines[ #lines + 1 ] = string.format( "  straight line: %.0f %% in sight, through walls %s (low / mid / high)", w.visible * 100, Db3( w.throughWalls ) ) end
	if ( w.bent ) then lines[ #lines + 1 ] = string.format( "  round nearby corners: %s, %.1f m", Db3( w.bend ), w.bendMetres or 0 ) end
	for i, way in ipairs( w.ways or {} ) do
		lines[ #lines + 1 ] = string.format( "  way %d through %d opening(s): %.1f m, %s", i, way.openings, way.metres, Db3( way.loss ) )
	end
	if ( w.reverb ) then lines[ #lines + 1 ] = "  its echo in your room: " .. Db3( w.reverb ) end
	return lines
end

concommand.Add( "pbs_why", function()
	if ( !PBS.module or !PBS.module.SoundWhy or !PBS.engineReady ) then MsgN( "[PBS] PBS is off." ) return end
	local out = { os.date( "%Y-%m-%d %H:%M:%S" ) .. "  " .. game.GetMap() .. "  PBS " .. tostring( PBS.VERSION ) }
	local listener = PBS.Engine.ListenerPos()
	local playing = PBS.Relay and PBS.Relay.Playing and PBS.Relay.Playing() or {}
	table.sort( playing, function( a, b ) return a.pos:DistToSqr( listener ) < b.pos:DistToSqr( listener ) end )
	out[ #out + 1 ] = "Playing now (nearest first):"
	for i = 1, math.min( 10, #playing ) do
		for _, line in ipairs( Describe( playing[ i ].name, playing[ i ].pos, listener, playing[ i ].level ) ) do out[ #out + 1 ] = line end
	end
	out[ #out + 1 ] = "The last loud sounds (from where you were then):"
	for _, r in ipairs( PBS.Engine.recentLoud or {} ) do
		for _, line in ipairs( Describe( r.name, r.pos, r.listener, r.level, SysTime() - r.t ) ) do out[ #out + 1 ] = line end
	end
	for _, line in ipairs( out ) do MsgN( line ) end
	file.CreateDir( "pbs" )
	file.Append( "pbs/why.txt", table.concat( out, "\n" ) .. "\n\n" )
	chat.AddText( Color( 120, 220, 120 ), "[PBS] ", color_white, "pbs_why: written to the console and garrysmod/data/pbs/why.txt" )
end )
