-- Explosion ear ringing (plan A12). Vanilla rings through Source's DSP (the base gamemode's
-- GM:OnDamagedByExplosion calls Player:SetDSP( 35 )), which never reaches sound PBS plays. For a
-- player running PBS with ringing on, PBS rings instead (muffled sound and a capped tone, in the
-- module) and the vanilla DSP is skipped for them only. The function is wrapped rather than
-- hooked with a return value, so other addons' handlers still run.

util.AddNetworkString( "pbs_ring" )

PBS.Ringing = PBS.Ringing or { wrapped = false, gamemode = nil }

local function Wrap()
	local gm = GAMEMODE or GM
	if ( !gm or PBS.Ringing.wrapped ) then return end
	local original = gm.OnDamagedByExplosion
	PBS.Ringing.gamemode = gm.FolderName or gm.Name
	if ( !isfunction( original ) ) then
		-- This gamemode has no explosion ringing of its own: nothing to replace (H-20).
		MsgN( "[PBS] ", tostring( PBS.Ringing.gamemode ), " has no OnDamagedByExplosion; PBS ringing stays off" )
		return
	end
	gm.OnDamagedByExplosion = function( self, ply, dmginfo, ... )
		if ( IsValid( ply ) and PBS.RelayReady and PBS.RelayReady( ply ) and ply:GetInfoNum( "pbs_ear_ringing", 1 ) > 0 ) then
			-- Stronger blasts ring harder: 10 damage is light, 60 or more is the full effect.
			local damage = dmginfo and dmginfo:GetDamage() or 30
			net.Start( "pbs_ring" )
				net.WriteFloat( math.Clamp( damage / 60, 0.2, 1 ) )
			net.Send( ply )
			return
		end
		return original( self, ply, dmginfo, ... )
	end
	PBS.Ringing.wrapped = true
end

hook.Add( "PostGamemodeLoaded", "pbs_ringing", Wrap )
hook.Add( "Initialize", "pbs_ringing", Wrap )
