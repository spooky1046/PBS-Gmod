-- Map-switch test, server side (map-change crashes, 2026-10-18). Runs only when
-- data/pbs_test/mapswitch.json exists. Stays `seconds` on each map, then switches to the next
-- of `maps`, `rounds` times; the client side checks the game's memory on every map.
-- "pbs" in the config says how much of PBS is there: "full" (default), "module" (the DLL loaded,
-- nothing of PBS running) or "bare" (PBS not loaded at all; pbs_init.lua checks it).

local CONFIG = "pbs_test/mapswitch.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

local STATE = "pbs_test/mapswitch_state.json"
local state = util.JSONToTable( file.Read( STATE, "DATA" ) or "" ) or { round = 0 }
local rounds = config.rounds or 6
local maps = config.maps or { "gm_flatgrass", "gm_construct" }

local function Write( rec )
	rec.realm = "SV"
	rec.map = game.GetMap()
	rec.round = state.round
	rec.time = os.time()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/mapswitch_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS MAPSWITCH] ", util.TableToJSON( rec ) )
end

hook.Add( "InitPostEntity", "pbs_mapswitch_test", function()
	Write( { phase = "map", pbs = config.pbs or "full" } )
	timer.Simple( config.seconds or 45, function()
		if ( state.round >= rounds ) then
			Write( { phase = "done" } )
			file.Write( "pbs_test/mapswitch_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
			return
		end
		state.round = state.round + 1
		file.Write( STATE, util.TableToJSON( state ) )
		local nextMap = maps[ ( ( state.round - 1 ) % #maps ) + 1 ]
		Write( { phase = "switch", to = nextMap } )
		game.ConsoleCommand( "changelevel " .. nextMap .. "\n" )
	end )
end )
