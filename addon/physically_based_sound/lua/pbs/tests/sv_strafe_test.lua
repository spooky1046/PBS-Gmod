-- Strafing test, server side: moves the player sideways (left for +1, right for -1) at 300
-- units/s for a while, like walking. Runs only when data/pbs_test/strafe.json exists.

if ( !file.Exists( "pbs_test/strafe.json", "DATA" ) ) then return end

util.AddNetworkString( "pbs_strafe" )

local moving

net.Receive( "pbs_strafe", function( _, ply )
	local dir, seconds = net.ReadFloat(), net.ReadFloat()
	ply:GodEnable()
	moving = { ply = ply, dir = dir, stop = CurTime() + seconds, left = -Angle( 0, ply:EyeAngles().y, 0 ):Right() }
end )

hook.Add( "Tick", "pbs_strafe_test", function()
	if ( !moving ) then return end
	if ( !IsValid( moving.ply ) or CurTime() > moving.stop ) then moving = nil return end
	moving.ply:SetPos( moving.ply:GetPos() + moving.left * moving.dir * 300 * engine.TickInterval() )
end )
