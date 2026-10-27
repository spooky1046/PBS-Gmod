-- Sound map test, server side (see cl_soundmap_test.lua): moves the player where the client asks,
-- flying, so screenshots can be taken in front of portals.

if ( !file.Exists( "pbs_test/soundmap.json", "DATA" ) ) then return end

util.AddNetworkString( "pbs_soundmap_test" )
util.AddNetworkString( "pbs_soundmap_test_door" )
util.AddNetworkString( "pbs_soundmap_test_respawn" )

net.Receive( "pbs_soundmap_test_respawn", function( _, ply )
	local pos = ply:GetPos()
	ply:GodDisable()
	ply:Kill()
	timer.Simple( 0.3, function()
		if ( !IsValid( ply ) ) then return end
		ply:Spawn()
		ply:SetPos( pos )
		ply:GodEnable()
		ply:SetMoveType( MOVETYPE_NOCLIP )
	end )
end )

net.Receive( "pbs_soundmap_test_door", function()
	local ent, input = ents.GetMapCreatedEntity( net.ReadUInt( 32 ) ), net.ReadString()
	if ( !IsValid( ent ) ) then return end
	ent:Fire( "Unlock" )
	ent:Fire( input )
end )

net.Receive( "pbs_soundmap_test", function( _, ply )
	local pos, ang = net.ReadVector(), net.ReadAngle()
	ply:GodEnable()
	ply:SetMoveType( MOVETYPE_NOCLIP )
	ply:SetPos( pos )
	ply:SetEyeAngles( ang )
	ply:SetVelocity( -ply:GetVelocity() )
end )
