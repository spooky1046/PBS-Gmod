-- Map-switch test, client side (sv_mapswitch_test.lua says what it is for). On every map: a few
-- quiet looping sounds through PBS, and with "heapcheck" the game's heaps checked when the map
-- is loaded, every `checkEvery` seconds, and by the module itself when it closes and opens at
-- each switch (pbs.HeapCheck; module/src/diagnostics.h). Results: data/pbs_test/mapswitch_results.txt

local CONFIG = "pbs_test/mapswitch.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}
local LOG = "pbs_test/mapswitch_results.txt"

PBS = PBS or {}
if ( config.pbs == "module" ) then PBS.testEngineOff = true end
if ( config.debugMap ) then RunConsoleCommand( "pbs_debug_map", "1" ) end   -- every step of reading the map, in the console

local function Write( rec )
	rec.realm = "CL"
	rec.map = game.GetMap()
	rec.time = os.time()
	file.CreateDir( "pbs_test" )
	file.Append( LOG, util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS MAPSWITCH] ", util.TableToJSON( rec ) )
end

local function Check( phase )
	if ( !config.heapcheck or !pbs or !pbs.HeapCheck ) then return end
	Write( { phase = phase, heap = pbs.HeapCheck( LOG ), memory = collectgarbage( "count" ) / 1024 } )
end

hook.Add( "InitPostEntity", "pbs_mapswitch_test", function()
	timer.Simple( 3, function()
		local engine = PBS.Engine and PBS.Engine.Ready and PBS.Engine.Ready() or false
		Write( { phase = "loaded", pbs = config.pbs or "full", module = pbs != nil, engine = engine } )
		Check( "check" )
		if ( engine and IsValid( LocalPlayer() ) ) then
			local eye = LocalPlayer():EyePos()
			for i = 1, 4 do
				local a = i / 4 * math.pi * 2
				PBS.Engine.Play( "ambient/machines/machine1_hit1.wav", eye + Vector( math.cos( a ) * 300, math.sin( a ) * 300, 0 ), nil, { level = 75, volume = 0.001, loop = true } )
			end
		end
		timer.Create( "pbs_mapswitch_check", config.checkEvery or 15, 0, function() Check( "check" ) end )
	end )
end )
