-- Loop test, client side (sv_loops_test.lua): preloads the loops and says how many copies of a
-- sound play through PBS when the server asks.

if ( !file.Exists( "pbs_test/loops.json", "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( "pbs_test/loops.json", "DATA" ) or "" ) or {}

hook.Add( "InitPostEntity", "pbs_loops_test", function()
	timer.Simple( 1, function()
		if ( PBS.Engine and PBS.Engine.Preload ) then
			PBS.Engine.Preload( config.loop or "plats/elevator_move_loop1.wav" )
			PBS.Engine.Preload( config.loop2 or "ambient/machines/combine_terminal_loop1.wav" )
		end
	end )
end )

net.Receive( "pbs_loops_test", function()
	local name = net.ReadString()
	net.Start( "pbs_loops_test" )
	net.WriteUInt( PBS.Relay and PBS.Relay.CountPlaying and PBS.Relay.CountPlaying( name ) or 65535, 16 )
	net.SendToServer()
end )
