-- M5 lifecycle test, server side (plan A16 tests). Runs only when data/pbs_test/m5life.json
-- exists. Changes map `rounds` times, each time at a different moment of the client's work:
--   mode 0: while the pathing bake is running (cache deleted first, so it has to bake);
--   mode 1: once the bake is done (so the next visit loads it from the cache);
--   mode 2: two seconds after loading (map processing may still be going).
-- One round also cancels the bake and starts it again. At the end, with sounds playing and a
-- bake running: "disconnect" (default) leaves the game session, "quit" quits the game.

local CONFIG = "pbs_test/m5life.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

local STATE = "pbs_test/m5life_state.json"
util.AddNetworkString( "pbs_m5life" )

local state = util.JSONToTable( file.Read( STATE, "DATA" ) or "" ) or { round = 0 }
local rounds = config.rounds or 20
local maps = config.maps or { "gm_construct", "gm_flatgrass" }
local done = false

local function Mode( round ) return round % 3 end

local function NextMap()
	if ( done ) then return end
	done = true
	state.round = state.round + 1
	file.Write( STATE, util.TableToJSON( state ) )
	local nextMap = maps[ ( state.round % #maps ) + 1 ]
	game.ConsoleCommand( "changelevel " .. nextMap .. "\n" )
end

local function Finish()
	if ( done ) then return end
	done = true
	file.Write( "pbs_test/m5life_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) .. " " .. ( config.final or "disconnect" ) )
	if ( config.final == "quit" ) then
		-- engine.CloseServer() on a listen server quits the game (seen in m5life_close1).
		engine.CloseServer()
	else
		net.Start( "pbs_m5life" ) net.WriteUInt( 255, 8 ) net.Broadcast()
	end
end

-- The client says how far it got: "baking", "ready", "loaded".
net.Receive( "pbs_m5life", function()
	local what = net.ReadString()
	if ( state.round >= rounds ) then
		if ( what == "baking" ) then Finish() end
		return
	end
	local mode = Mode( state.round )
	if ( mode == 0 and what == "baking" ) then NextMap() end
	if ( mode == 1 and what == "ready" ) then NextMap() end
end )

hook.Add( "InitPostEntity", "pbs_m5life_test", function()
	timer.Simple( 2, function()
		local ply = player.GetHumans()[ 1 ]
		if ( IsValid( ply ) ) then ply:GodEnable() end
		net.Start( "pbs_m5life" )
			net.WriteUInt( state.round, 8 )
			net.WriteUInt( state.round >= rounds and 0 or Mode( state.round ), 8 )
			net.WriteBool( state.round >= rounds )
		net.Broadcast()
		if ( state.round < rounds and Mode( state.round ) == 2 ) then NextMap() end
	end )
	-- Safety: never wait on one map forever.
	timer.Simple( config.maxSecondsPerMap or 120, function()
		if ( state.round >= rounds ) then Finish() else NextMap() end
	end )
end )
