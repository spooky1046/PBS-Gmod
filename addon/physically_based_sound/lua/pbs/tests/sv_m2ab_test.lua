-- A/B loudness measurement, server side: marks the run done when the client reports.
-- It does not quit the game itself: the harness ends the process, so the temporary
-- +snd_mute_losefocus 0 from the command line is never saved to config.cfg.

if ( !file.Exists( "pbs_test/m2ab.json", "DATA" ) ) then return end

util.AddNetworkString( "pbs_m2ab_done" )

net.Receive( "pbs_m2ab_done", function( _, ply )
	if ( !ply:IsListenServerHost() ) then return end
	file.Write( "pbs_test/m2ab_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end )
