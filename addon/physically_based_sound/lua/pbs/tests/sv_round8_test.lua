-- Round 8 checks, server side. Runs only when data/pbs_test/round8.json exists.
--  - Bullets: a prop far away fires rifle and pistol bullets that pass 1.5 m from the player.
--  - Voice chat: a bot stands in the open, then behind a wall (for the EPVC adapter).

local CONFIG = "pbs_test/round8.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

util.AddNetworkString( "pbs_round8" )

local function Write( rec )
	rec.realm = "SV"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/round8_results.txt", util.TableToJSON( rec ) .. "\n" )
end

local function Reply( ply, what, n ) net.Start( "pbs_round8" ) net.WriteString( what ) net.WriteUInt( n or 0, 16 ) net.Send( ply ) end

local bot

-- A spot behind a wall from the player: along a line that hits a wall within 600 units, 96
-- units past it, with floor under it and not inside anything.
local function BehindWall( ply )
	local eye = ply:EyePos()
	for i = 0, 15 do
		local dir = Angle( 0, i * 22.5, 0 ):Forward()
		local tr = util.TraceLine( { start = eye, endpos = eye + dir * 600, mask = MASK_SOLID_BRUSHONLY } )
		if ( tr.Hit and !tr.HitSky ) then
			local p = tr.HitPos + dir * 96
			if ( bit.band( util.PointContents( p ), CONTENTS_SOLID ) == 0 ) then
				local ground = util.TraceLine( { start = p, endpos = p - Vector( 0, 0, 300 ), mask = MASK_SOLID_BRUSHONLY } )
				if ( ground.Hit and !ground.StartSolid ) then return ground.HitPos + Vector( 0, 0, 4 ) end
			end
		end
	end
end

net.Receive( "pbs_round8", function( _, ply )
	local cmd = net.ReadString()
	ply:GodEnable()
	if ( cmd == "bullets" ) then
		local fwd = Angle( 0, ply:EyeAngles().y, 0 ):Forward()
		local right = Angle( 0, ply:EyeAngles().y, 0 ):Right()
		local shooter = ents.Create( "prop_physics" )
		shooter:SetModel( "models/props_junk/PopCan01a.mdl" )
		shooter:SetPos( ply:EyePos() + fwd * 1500 )
		shooter:Spawn()
		local phys = shooter:GetPhysicsObject()
		if ( IsValid( phys ) ) then phys:EnableMotion( false ) end
		local src = ply:EyePos() + fwd * 1500 + Vector( 0, 0, 20 )
		local passBy = ply:EyePos() + right * 60 - fwd * 400   -- 1.5 m to the right, then on past
		local count = 0
		for i, ammo in ipairs( { "AR2", "AR2", "Pistol", "Pistol" } ) do
			timer.Simple( i * 0.6, function()
				if ( !IsValid( shooter ) ) then return end
				shooter:FireBullets( { Src = src, Dir = ( passBy - src ):GetNormalized(), Num = 1, Spread = vector_origin, Damage = 0, Force = 0, Distance = 4000, AmmoType = ammo, Tracer = 0 } )
				count = count + 1
			end )
		end
		timer.Simple( 3.2, function() if ( IsValid( shooter ) ) then shooter:Remove() end Reply( ply, "fired", count ) end )
	elseif ( cmd == "bot" ) then
		if ( !IsValid( bot ) ) then bot = player.CreateNextBot( "pbs_listener_test" ) end
		Reply( ply, "bot", IsValid( bot ) and bot:EntIndex() or 0 )
	elseif ( cmd == "bot_open" or cmd == "bot_wall" ) then
		if ( !IsValid( bot ) ) then Reply( ply, cmd, 0 ) return end
		local fwd = Angle( 0, ply:EyeAngles().y, 0 ):Forward()
		local pos = cmd == "bot_open" and ( ply:GetPos() + fwd * 200 ) or BehindWall( ply )
		if ( pos ) then bot:SetPos( pos ) end
		Write( { kind = cmd, placed = pos != nil, distance = pos and math.Round( pos:Distance( ply:GetPos() ) ) } )
		Reply( ply, cmd, pos and 1 or 0 )
	elseif ( cmd == "bot_kick" ) then
		if ( IsValid( bot ) ) then bot:Kick( "test done" ) end
		Reply( ply, cmd, 1 )
	end
end )
