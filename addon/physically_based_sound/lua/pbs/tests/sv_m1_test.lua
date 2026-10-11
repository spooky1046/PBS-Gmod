-- M1 acceptance test, server side. Runs only when data/pbs_test/m1.json exists.
-- Changes map `mapChanges` times (alternating maps), then quits (needs -allowquit).

local CONFIG = "pbs_test/m1.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

local STATE = "pbs_test/m1_state.json"

hook.Add( "InitPostEntity", "pbs_m1_test", function()
	local state = util.JSONToTable( file.Read( STATE, "DATA" ) or "" ) or { changes = 0 }
	local total = config.mapChanges or 20
	local maps = config.maps or { "gm_construct", "gm_flatgrass" }

	-- Give the client time to load in and write its result line.
	timer.Simple( config.secondsPerMap or 12, function()
		if ( state.changes >= total ) then
			file.Write( "pbs_test/m1_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
			engine.CloseServer()
			return
		end
		state.changes = state.changes + 1
		file.Write( STATE, util.TableToJSON( state ) )
		local nextMap = maps[ ( state.changes % #maps ) + 1 ]
		game.ConsoleCommand( "changelevel " .. nextMap .. "\n" )
	end )
end )
