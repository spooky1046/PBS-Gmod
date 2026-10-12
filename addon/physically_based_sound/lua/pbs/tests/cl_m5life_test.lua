-- M5 lifecycle test, client side. Runs only when data/pbs_test/m5life.json exists.
-- On every map: pathing on, six looping sounds playing, and one result line per map with the
-- module, engine, map and bake state. Tells the server when the bake runs and when it's done.

local CONFIG = "pbs_test/m5life.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

local function Write( rec )
	rec.realm = "CL"
	rec.map = game.GetMap()
	rec.t = SysTime()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/m5life_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS M5LIFE] ", util.TableToJSON( rec ) )
end

local function Tell( what )
	net.Start( "pbs_m5life" ) net.WriteString( what ) net.SendToServer()
end

local round, mode, final

net.Receive( "pbs_m5life", function()
	local first = net.ReadUInt( 8 )
	if ( first == 255 ) then
		-- The final disconnect, with sounds playing and the bake running.
		Write( { phase = "disconnecting", bake = PBS.module.BakeStatus().phase, voices = PBS.module.Stats().activeVoices } )
		RunConsoleCommand( "disconnect" )
		return
	end
	round, mode, final = first, net.ReadUInt( 8 ), net.ReadBool()
	-- Pathing on for this test only (a session-only switch: the saved setting stays as it was).
	RunConsoleCommand( "pbs_pathing_force", "1" )
	-- Mode 0 and the final round must bake for real: no cache for this map, processed again.
	if ( ( mode == 0 or final ) and PBS.Map ) then
		PBS.Map.DeleteFiles()
		PBS.Map.Start()
	end

	-- Six sounds around the player, playing through everything that follows.
	local eye = LocalPlayer():EyePos()
	for i = 1, 6 do
		local a = i / 6 * math.pi * 2
		PBS.Engine.Play( "ambient/machines/machine1_hit1.wav", eye + Vector( math.cos( a ) * 300, math.sin( a ) * 300, 0 ), nil, { level = 75, volume = 0.001, loop = true } )
	end

	local start, toldBaking, toldReady, cancelled = SysTime(), false, false, false
	hook.Add( "Think", "pbs_m5life", function()
		if ( !PBS.module or !PBS.module.BakeStatus ) then return end
		local b = PBS.module.BakeStatus()
		-- One round (round 6, which bakes from scratch) cancels the bake mid-way and starts it again.
		if ( round == 6 and !cancelled and ( b.phase == "baking" or b.phase == "probes" ) ) then
			cancelled = true
			PBS.Map.Cancel()
			Write( { phase = "cancel", round = round, bake = b.phase } )
			timer.Simple( 1, function()
				Write( { phase = "after_cancel", round = round, bake = PBS.module.BakeStatus().phase, map = PBS.Map.state.phase } )
				PBS.Map.Start()
			end )
			return
		end
		if ( !toldBaking and ( b.phase == "baking" or b.phase == "probes" ) ) then
			toldBaking = true
			Write( { phase = "baking", round = round, mode = mode, final = final, seconds = SysTime() - start, info = PBS.module.Info() } )
			Tell( "baking" )
		end
		if ( !toldReady and b.ready ) then
			toldReady = true
			Write( { phase = "ready", round = round, mode = mode, probes = b.probes, fromCache = b.fromCache, bakeSeconds = b.seconds, cacheNote = b.cacheNote,
				seconds = SysTime() - start, voices = PBS.module.Stats().activeVoices, info = PBS.module.Info() } )
			Tell( "ready" )
		end
	end )
	Write( { phase = "loaded", round = round, mode = mode, final = final, engine = PBS.Engine.Ready(), mapPhase = PBS.Map and PBS.Map.state.phase, info = PBS.module and PBS.module.Info() } )
end )
