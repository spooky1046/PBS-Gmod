-- Map list test: every map the game can load (base game and workshop), with its size, so tests
-- can pick a map by name. Runs only when data/pbs_test/maps.json exists; quits when done.

if ( !file.Exists( "pbs_test/maps.json", "DATA" ) ) then return end

hook.Add( "InitPostEntity", "pbs_maps_test", function()
	timer.Simple( 5, function()
		local names = file.Find( "maps/*.bsp", "GAME" )
		local out = {}
		for _, name in ipairs( names or {} ) do
			out[ #out + 1 ] = { name = string.StripExtension( name ), mb = math.Round( ( file.Size( "maps/" .. name, "GAME" ) or 0 ) / 1048576, 1 ) }
		end
		file.CreateDir( "pbs_test" )
		file.Write( "pbs_test/maps_results.txt", util.TableToJSON( { kind = "maps", count = #out, maps = out } ) .. "\n" )
		file.Write( "pbs_test/maps_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
	end )
end )
