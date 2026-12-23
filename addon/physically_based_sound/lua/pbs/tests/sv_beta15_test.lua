-- Beta15's checks, server side (see cl_beta15_test.lua): moves the player, flying, and has a bot stand
-- somewhere and look somewhere.

if ( !file.Exists( "pbs_test/beta15.json", "DATA" ) ) then return end

util.AddNetworkString( "pbs_beta15" )

local bot

net.Receive( "pbs_beta15", function( _, ply )
	if ( !ply:IsListenServerHost() ) then return end
	local what, pos, look = net.ReadString(), net.ReadVector(), net.ReadVector()
	if ( what == "go" ) then
		ply:GodEnable()
		ply:SetMoveType( MOVETYPE_NOCLIP )
		ply:SetPos( pos )
		ply:SetLocalVelocity( vector_origin )
	elseif ( what == "bot" ) then
		if ( !IsValid( bot ) ) then bot = player.CreateNextBot( "pbs_gun_test" ) end
		if ( !IsValid( bot ) ) then return end
		bot:SetMoveType( MOVETYPE_NOCLIP )
		bot:SetPos( pos )
		bot:SetEyeAngles( ( look - bot:EyePos() ):Angle() )
		ply:SetNW2Entity( "pbs_beta15_bot", bot )
	elseif ( what == "bot_kick" and IsValid( bot ) ) then
		bot:Kick( "test done" )
	end
end )
