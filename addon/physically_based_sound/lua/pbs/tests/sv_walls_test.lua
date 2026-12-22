-- Walls and floors test, server side (see cl_walls_test.lua): moves the player, flying, and plays a
-- step at a place the client asks for.

if ( !file.Exists( "pbs_test/walls.json", "DATA" ) ) then return end

util.AddNetworkString( "pbs_walls_test" )

net.Receive( "pbs_walls_test", function( _, ply )
	if ( !ply:IsListenServerHost() ) then return end
	local what, pos, name = net.ReadString(), net.ReadVector(), net.ReadString()
	if ( what == "go" ) then
		ply:GodEnable()
		ply:SetMoveType( MOVETYPE_NOCLIP )
		ply:SetPos( pos )
		ply:SetEyeAngles( Angle( 0, 0, 0 ) )
		ply:SetVelocity( -ply:GetVelocity() )
	elseif ( what == "step" ) then
		local e = ents.Create( "prop_dynamic" )
		if ( !IsValid( e ) ) then return end
		e:SetModel( "models/props_junk/popcan01a.mdl" )
		e:SetPos( pos )
		e:Spawn()
		e:EmitSound( name, 75, 100, 1, CHAN_BODY )
		SafeRemoveEntityDelayed( e, 2 )
	end
end )
