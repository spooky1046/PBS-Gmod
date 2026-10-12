-- Removal test, server side: a prop plays a long one-shot or a loop and is removed 0.5 s later.
-- Runs only when data/pbs_test/removal.json exists.

local CONFIG = "pbs_test/removal.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

util.AddNetworkString( "pbs_removal" )

net.Receive( "pbs_removal", function( _, ply )
	local kind = net.ReadString()
	local fwd = Angle( 0, ply:EyeAngles().y, 0 ):Forward()
	local prop = ents.Create( "prop_physics" )
	prop:SetModel( "models/props_c17/oildrum001.mdl" )
	prop:SetPos( ply:EyePos() + fwd * 200 )
	prop:Spawn()
	local phys = prop:GetPhysicsObject()
	if ( IsValid( phys ) ) then phys:EnableMotion( false ) end
	if ( kind == "oneshot" ) then
		prop:EmitSound( "ambient/explosions/explode_1.wav", 90, 100, 1, CHAN_AUTO )      -- about 4 s long
	else
		prop:EmitSound( "vehicles/v8/v8_idle_loop1.wav", 90, 100, 1, CHAN_AUTO )         -- loops
	end
	timer.Simple( 0.5, function() if ( IsValid( prop ) ) then prop:Remove() end end )
end )
