-- M4 acceptance test, server side: spawns, opens and closes the door the client measures.

local CONFIG = "pbs_test/m4.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

util.AddNetworkString( "pbs_m4" )

local door

net.Receive( "pbs_m4", function( _, ply )
	local cmd = net.ReadString()
	if ( cmd == "door" ) then
		if ( IsValid( door ) ) then door:Remove() end
		local eye = ply:EyePos()
		local dir = Angle( 0, ply:EyeAngles().y, 0 ):Forward()
		local tr = util.TraceLine( { start = eye, endpos = eye + dir * 160, mask = MASK_SOLID_BRUSHONLY } )
		local p = tr.HitPos - dir * math.min( 60, tr.Fraction * 160 )
		local down = util.TraceLine( { start = p, endpos = p - Vector( 0, 0, 4000 ), mask = MASK_SOLID_BRUSHONLY } )
		door = ents.Create( "prop_door_rotating" )
		door:SetModel( "models/props_c17/door01_left.mdl" )
		door:SetKeyValue( "hardware", "1" )
		door:SetKeyValue( "distance", "90" )
		door:SetKeyValue( "speed", "200" )
		door:SetKeyValue( "returndelay", "-1" )
		door:SetPos( down.HitPos + Vector( 0, 0, 54 ) )
		door:SetAngles( Angle( 0, ply:EyeAngles().y, 0 ) )
		door:Spawn()
		door:Activate()
		door:SetNWBool( "pbs_m4_door", true )
	elseif ( cmd == "open" and IsValid( door ) ) then
		door:Fire( "Open" )
	elseif ( cmd == "close" and IsValid( door ) ) then
		door:Fire( "Close" )
	end
end )

hook.Add( "InitPostEntity", "pbs_m4_test", function()
	timer.Simple( 2, function()
		local ply = player.GetHumans()[ 1 ]
		if ( IsValid( ply ) ) then ply:GodEnable() end
	end )
end )
