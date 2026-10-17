-- Tests on workshop maps: the game can't start on one (workshop addons mount after the start
-- command), so a test config with a "map" field starts on gm_construct and switches here.

for _, name in ipairs( file.Find( "pbs_test/*.json", "DATA" ) or {} ) do
	local config = util.JSONToTable( file.Read( "pbs_test/" .. name, "DATA" ) or "" ) or {}
	if ( isstring( config.map ) and config.map != "" and config.map != game.GetMap() ) then
		hook.Add( "InitPostEntity", "pbs_test_changelevel", function()
			timer.Simple( 5, function() RunConsoleCommand( "changelevel", config.map ) end )
		end )
		break
	end
end
