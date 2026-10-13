-- Bullets flying past (test drop 7 request). Every bullet the game fires (FireBullets, so the
-- hitscan guns: HL2, M9K, ArcCW, MW Base's hitscan mode, NPCs) is checked against each player
-- running PBS: if it passed within 4 m of their head and they didn't fire it, they are told
-- where it passed closest, and whether it was faster than sound (a crack) or not (a whizz).
-- Bullets in GMod arrive instantly, so the crack comes as the gun fires; with the speed of sound
-- on, a far gun's report then arrives after it, as in real life.

util.AddNetworkString( "pbs_nearmiss" )

local enabled = GetConVar( "pbs_nearmiss" )   -- created in sh_rules.lua
local NEAR = 160                               -- units (4 m) from the head
local MUZZLE = 160                             -- the first 4 m of a shot are the shooter's own

-- Slower than sound: pistol-calibre ammunition. Everything else counts as supersonic.
local function Subsonic( ammo )
	local name = string.lower( isnumber( ammo ) and ( game.GetAmmoName( ammo ) or "" ) or tostring( ammo or "" ) )
	return string.find( name, "pistol", 1, true ) != nil or string.find( name, "9mm", 1, true ) != nil or string.find( name, "45", 1, true ) != nil
		or string.find( name, "subsonic", 1, true ) != nil
end

local function Shooter( ent, data )
	local who = IsValid( data.Attacker ) and data.Attacker or ent
	if ( IsValid( who ) and who:IsWeapon() and IsValid( who:GetOwner() ) ) then who = who:GetOwner() end
	return who
end

hook.Add( "PostEntityFireBullets", "pbs_nearmiss", function( ent, data )
	if ( !enabled:GetBool() or !data or !data.Trace ) then return end
	local a, b = data.Trace.StartPos, data.Trace.HitPos
	if ( !a or !b ) then return end
	local ab = b - a
	local len2 = ab:LengthSqr()
	if ( len2 < MUZZLE * MUZZLE ) then return end
	local shooter = Shooter( ent, data )
	local subsonic = Subsonic( data.AmmoType )
	-- M9K plays its own near-miss sounds; players choose whether PBS's replace them.
	local wep = ent:IsWeapon() and ent or ( IsValid( shooter ) and shooter.GetActiveWeapon and shooter:GetActiveWeapon() )
	local m9k = IsValid( wep ) and weapons.IsBasedOn( wep:GetClass(), "bobs_gun_base" )
	for _, ply in player.Iterator() do
		if ( ply != shooter and ply:Alive() and PBS.RelayReady and PBS.RelayReady( ply ) ) then
			local eye = ply:EyePos()
			local t = math.Clamp( ( eye - a ):Dot( ab ) / len2, 0, 1 )
			local closest = a + ab * t
			local miss = eye:Distance( closest )
			if ( miss < NEAR and closest:DistToSqr( a ) > MUZZLE * MUZZLE ) then
				net.Start( "pbs_nearmiss", true )
					net.WriteVector( closest )
					net.WriteNormal( ab:GetNormalized() )
					net.WriteUInt( math.min( 255, math.floor( miss ) ), 8 )
					net.WriteBool( subsonic )
					net.WriteBool( m9k )
				net.Send( ply )
			end
		end
	end
end )
