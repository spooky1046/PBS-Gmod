-- Test drop 6 checks, server side: throws three props at the ground when the client asks, and
-- logs what the relay sent for their impacts. Runs only when data/pbs_test/drop6.json exists.

local CONFIG = "pbs_test/drop6.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

util.AddNetworkString( "pbs_drop6" )

local function Write( rec )
	rec.realm = "SV"
	rec.t = CurTime()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/drop6_results.txt", util.TableToJSON( rec ) .. "\n" )
end

local current
PBS.RelayObserver = function( data, pos, level, volume, impact )
	if ( !current or !impact ) then return end
	Write( { kind = "impact", scenario = current, name = data.SoundName, vanillaLevel = data.SoundLevel, level = level, volume = volume, mass = impact.mass, joules = impact.joules } )
end

local THROWS = {
	{ "models/props_c17/FurnitureFridge001a.mdl", 900 },
	{ "models/props_c17/oildrum001.mdl", 900 },
	{ "models/props_junk/wood_crate001a.mdl", 300 },
}

local function Reply( ply, what, a, b )
	net.Start( "pbs_drop6" ) net.WriteString( what ) net.WriteFloat( a or 0 ) net.WriteFloat( b or 0 ) net.Send( ply )
end

net.Receive( "pbs_drop6", function( _, ply )
	local cmd = net.ReadString()
	if ( cmd == "ring" ) then
		-- What the engine does when an explosion hurts a player.
		local dmg = DamageInfo()
		dmg:SetDamage( 45 )
		dmg:SetDamageType( DMG_BLAST )
		gamemode.Call( "OnDamagedByExplosion", ply, dmg )
		Write( { kind = "ring_sent", wrapped = PBS.Ringing and PBS.Ringing.wrapped, gamemode = PBS.Ringing and PBS.Ringing.gamemode, dsp = isfunction( ply.GetDSP ) and ply:GetDSP() or -1 } )
		Reply( ply, "rung" )
		return
	elseif ( cmd == "water" ) then
		-- Find water (random points in the map's bounds) and put the player's eyes under it.
		local found
		local mins, maxs = game.GetWorld():GetModelBounds()
		for i = 1, 40000 do
			local p = Vector( math.Rand( mins.x, maxs.x ), math.Rand( mins.y, maxs.y ), math.Rand( mins.z, maxs.z ) )
			if ( bit.band( util.PointContents( p ), CONTENTS_WATER ) != 0 and bit.band( util.PointContents( p + Vector( 0, 0, 80 ) ), CONTENTS_WATER ) != 0 and bit.band( util.PointContents( p ), CONTENTS_SOLID ) == 0 ) then found = p break end
		end
		if ( found ) then
			ply:SetMoveType( MOVETYPE_NOCLIP )
			ply:SetPos( found )
		end
		Write( { kind = "water_spot", found = found != nil } )
		Reply( ply, "water", found and 1 or 0 )
		return
	elseif ( cmd == "dry" ) then
		ply:SetMoveType( MOVETYPE_WALK )
		ply:Spawn()
		Reply( ply, "dry" )
		return
	end
	if ( cmd != "throw" ) then return end
	ply:GodEnable()
	local fwd = Angle( 0, ply:EyeAngles().y, 0 ):Forward()
	local ground = util.TraceLine( { start = ply:EyePos() + fwd * 300, endpos = ply:EyePos() + fwd * 300 - Vector( 0, 0, 2000 ), mask = MASK_SOLID_BRUSHONLY } ).HitPos
	for i, t in ipairs( THROWS ) do
		timer.Simple( ( i - 1 ) * 2, function()
			current = string.GetFileFromFilename( t[ 1 ] ) .. "@" .. t[ 2 ]
			local prop = ents.Create( "prop_physics" )
			prop:SetModel( t[ 1 ] )
			prop:SetPos( ground + Vector( 0, 0, 100 ) )
			prop:Spawn()
			local phys = prop:GetPhysicsObject()
			if ( IsValid( phys ) ) then phys:Wake() phys:SetVelocity( Vector( 0, 0, -t[ 2 ] ) ) end
			timer.Simple( 1.5, function() if ( IsValid( prop ) ) then prop:Remove() end end )
		end )
	end
	timer.Simple( #THROWS * 2 + 0.5, function()
		current = nil
		Reply( ply, "thrown" )
	end )
end )
