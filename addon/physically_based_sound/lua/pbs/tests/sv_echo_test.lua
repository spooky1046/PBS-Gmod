-- Echo test, server side (see cl_echo_test.lua): hands the player the gun the client asks for,
-- with ammo, and finds an MW Base gun if one is installed. Runs only when
-- data/pbs_test/echo.json exists.

if ( !file.Exists( "pbs_test/echo.json", "DATA" ) ) then return end

util.AddNetworkString( "pbs_echo" )

local function Reply( ply, what, text )
	net.Start( "pbs_echo" ) net.WriteString( what ) net.WriteString( text or "" ) net.Send( ply )
end

net.Receive( "pbs_echo", function( _, ply )
	local what = net.ReadString()
	ply:GodEnable()
	if ( what == "find_mw" ) then
		local found = ""
		for _, w in ipairs( weapons.GetList() ) do
			local class = w.ClassName or ""
			if ( w.Base == "mg_base" and w.Spawnable and string.find( class, "^mg_" ) ) then found = class break end
		end
		Reply( ply, what, found )
	elseif ( what == "boom" ) then
		-- An explosion 500 units ahead on the ground, without damage.
		local eye = ply:EyePos()
		-- Up to 500 units ahead, short of any wall (inside a wall the game sends the sound to no one).
		local fwd = util.TraceLine( { start = eye, endpos = eye + Angle( 0, ply:EyeAngles().y, 0 ):Forward() * 500, mask = MASK_SOLID_BRUSHONLY } )
		local ahead = fwd.HitPos - Angle( 0, ply:EyeAngles().y, 0 ):Forward() * 32
		local tr = util.TraceLine( { start = ahead, endpos = ahead - Vector( 0, 0, 2000 ), mask = MASK_SOLID_BRUSHONLY } )
		local boom = ents.Create( "env_explosion" )
		boom:SetPos( tr.HitPos + Vector( 0, 0, 8 ) )
		boom:SetKeyValue( "iMagnitude", "100" )
		boom:SetKeyValue( "spawnflags", "1" )   -- no damage
		boom:Spawn()
		boom:Fire( "Explode" )
	elseif ( string.sub( what, 1, 4 ) == "gun:" ) then
		local class = string.sub( what, 5 )
		ply:StripWeapons()
		local wep = ply:Give( class )
		if ( IsValid( wep ) ) then
			ply:SelectWeapon( class )
			ply:GiveAmmo( 200, wep:GetPrimaryAmmoType(), true )
			if ( wep.SetClip1 and wep.GetMaxClip1 ) then wep:SetClip1( math.max( 1, wep:GetMaxClip1() ) ) end
		end
		Reply( ply, what, IsValid( wep ) and class or "" )
	end
end )
