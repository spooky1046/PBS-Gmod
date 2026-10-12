-- Impact and grenade test, client side. Runs only when data/pbs_test/impact.json exists.
-- Logs every physics or grenade sound PBS plays (where, how loud), and checks that a grenade
-- the player threw is heard where it is, while their own weapon stays at their eyes.

local CONFIG = "pbs_test/impact.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "CL"
	rec.t = SysTime()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/impact_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS IMPACT] ", util.TableToJSON( rec ) )
end

local nade, nadeIndex

hook.Add( "InitPostEntity", "pbs_impact_test", function()
	-- Wrap Play to see what PBS is asked to play.
	timer.Simple( 1, function()
		local play = PBS.Engine.Play
		PBS.Engine.Play = function( name, pos, vel, opts )
			local handle, why = play( name, pos, vel, opts )
			local lower = string.lower( name or "" )
			if ( string.find( lower, "tick", 1, true ) or string.find( lower, "physics/", 1, true ) ) then
				local eye = LocalPlayer():EyePos()
				Write( {
					kind = "play", name = name, played = handle != nil, why = why, level = opts and opts.level, volume = opts and opts.volume,
					fromEyes = pos and pos:Distance( eye ) or -1,
					fromNade = nadeIndex and IsValid( Entity( nadeIndex ) ) and pos and pos:Distance( Entity( nadeIndex ):GetPos() ) or -1,
				} )
			end
			return handle, why
		end
	end )

	-- Start once PBS plays relayed sounds.
	timer.Create( "pbs_impact_start", 1, 240, function()
		if ( !PBS.Engine or !PBS.Engine.Ready() or PBS.Engine.UseVanilla() ) then return end
		if ( !PBS.Map or PBS.Map.state.phase != "active" or !PBS.module.ReverbStats().active ) then return end
		timer.Remove( "pbs_impact_start" )
		timer.Simple( 3, function()
			net.Start( "pbs_impact" ) net.WriteString( "start" ) net.SendToServer()
		end )
	end )
end )

net.Receive( "pbs_impact", function()
	local what, ent = net.ReadString(), net.ReadEntity()
	if ( what == "grenade" ) then
		nadeIndex = net.ReadUInt( 16 )
		timer.Simple( 0.5, function()
			nade = Entity( nadeIndex )
			local ply = LocalPlayer()
			local wep = ply:GetActiveWeapon()
			local nadePos = IsValid( nade ) and PBS.Engine.SourcePosition( nade, nil, CHAN_WEAPON )
			local wepPos = IsValid( wep ) and PBS.Engine.SourcePosition( wep, nil, CHAN_WEAPON )
			Write( {
				kind = "positions", nadeValid = IsValid( nade ), nadeOwnedByMe = IsValid( nade ) and nade:GetOwner() == ply,
				nadeFromItself = nadePos and nadePos:Distance( nade:GetPos() ) or -1,
				nadeFromEyes = nadePos and nadePos:Distance( ply:EyePos() ) or -1,
				weapon = IsValid( wep ) and wep:GetClass() or "none",
				weaponFromEyes = wepPos and wepPos:Distance( ply:EyePos() ) or -1,
			} )
		end )
	elseif ( what == "spots" ) then
		RunConsoleCommand( "pbs_reverb_spots_force", "1" )
		local maxSpots, maxSim, shotsDone = 0, 0, nil
		hook.Add( "Think", "pbs_impact_spots", function()
			local r = PBS.module.ReverbStats()
			if ( !shotsDone or SysTime() - shotsDone < 0.5 ) then maxSpots = math.max( maxSpots, r.spots or 0 ) end
			maxSim = math.max( maxSim, r.lastSimMs or 0 )
		end )
		net.Receive( "pbs_impact", function()
			local w = net.ReadString()
			net.ReadEntity()
			if ( w == "shots_done" ) then
				shotsDone = SysTime()
				Write( { kind = "spots_during", maxSpots = maxSpots, maxSimMs = maxSim } )
			elseif ( w == "done" ) then
				local r = PBS.module.ReverbStats()
				Write( { kind = "spots_after", spots = r.spots, maxSimMs = maxSim, lastSimMs = r.lastSimMs } )
				hook.Remove( "Think", "pbs_impact_spots" )
				RunConsoleCommand( "pbs_reverb_spots_force", "0" )
				Write( { kind = "done" } )
				file.Write( "pbs_test/impact_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
			end
		end )
	elseif ( what == "done" ) then
		Write( { kind = "done" } )
		file.Write( "pbs_test/impact_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
	end
end )
