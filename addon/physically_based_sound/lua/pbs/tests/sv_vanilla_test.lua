-- Vanilla checks, server side (round 11, reports/raw/r11/bon_nosey.md section 5 and endings.md
-- F4): a frozen prop in front of the player plays what the client asks for, PBS out of the way.
-- Runs only when data/pbs_test/vanilla.json exists.

local CONFIG = "pbs_test/vanilla.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

util.AddNetworkString( "pbs_vanilla" )

local prop

net.Receive( "pbs_vanilla", function( _, ply )
	local what, name, volume, side = net.ReadString(), net.ReadString(), net.ReadFloat(), net.ReadFloat()
	if ( what == "spawn" ) then
		if ( IsValid( prop ) ) then prop:Remove() end
		local ang = Angle( 0, ply:EyeAngles().y, 0 )
		prop = ents.Create( "prop_physics" )
		prop:SetModel( "models/props_c17/oildrum001.mdl" )
		prop:SetPos( ply:EyePos() + ang:Forward() * 200 + ang:Right() * side - Vector( 0, 0, 40 ) )
		prop:Spawn()
		local phys = prop:GetPhysicsObject()
		if ( IsValid( phys ) ) then phys:EnableMotion( false ) end
	elseif ( what == "emit" and IsValid( prop ) ) then
		prop:EmitSound( name, 75, 100, volume, CHAN_AUTO )
	elseif ( what == "world" and IsValid( prop ) ) then
		-- Two world sounds of one name at two places (entity 0): the second 300 units to the side.
		sound.Play( name, prop:GetPos() + Vector( 0, 0, 40 ) + Angle( 0, ply:EyeAngles().y, 0 ):Right() * side, 75, 100, volume )
	elseif ( what == "stop" and IsValid( prop ) ) then
		prop:StopSound( name )
	elseif ( what == "remove" and IsValid( prop ) ) then
		prop:Remove()
	end
end )
