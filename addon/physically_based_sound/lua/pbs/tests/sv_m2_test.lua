-- M2 smoke test, server side. Runs only when data/pbs_test/m2.json exists: spawns test
-- emitters in front of the host, waits for the client to report, then quits (-allowquit).

local CONFIG = "pbs_test/m2.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

util.AddNetworkString( "pbs_m2_done" )

local function Spot( ply, dist, yaw )
	local eye = ply:EyePos()
	local dir = Angle( 0, ply:EyeAngles().y + ( yaw or 0 ), 0 ):Forward()
	local tr = util.TraceLine( { start = eye, endpos = eye + dir * dist, mask = MASK_SOLID_BRUSHONLY } )
	local p = tr.HitPos - dir * math.min( 40, tr.Fraction * dist )
	local down = util.TraceLine( { start = p, endpos = p - Vector( 0, 0, 4000 ), mask = MASK_SOLID_BRUSHONLY } )
	return down.HitPos + Vector( 0, 0, 16 )
end

local function Emitter( pos, snd, interval, level )
	local ent = ents.Create( "pbs_emitter" )
	ent:SetPos( pos )
	ent:SetSoundName( snd )
	ent:SetInterval( interval )
	ent:SetLevel( level )
	ent:Spawn()
	ent:Activate()
	local phys = ent:GetPhysicsObject()
	if ( IsValid( phys ) ) then phys:EnableMotion( false ) end
	return ent
end

hook.Add( "InitPostEntity", "pbs_m2_test", function()
	timer.Create( "pbs_m2_wait", 1, 0, function()
		local ply = player.GetHumans()[ 1 ]
		if ( !IsValid( ply ) or !ply:Alive() ) then return end
		timer.Remove( "pbs_m2_wait" )
		timer.Simple( config.delay or 8, function()
			Emitter( Spot( ply, 200, 0 ), "vehicles/v8/v8_idle_loop1.wav", 0, 75 )
			Emitter( Spot( ply, 1500, 60 ), "weapons/ar2/fire1.wav", 1.0, 140 )
			Emitter( Spot( ply, 400, -90 ), "^weapons/357/357_fire2.wav", 1.5, 140 )
		end )
	end )
end )

net.Receive( "pbs_m2_done", function( _, ply )
	if ( !ply:IsListenServerHost() ) then return end
	file.Write( "pbs_test/m2_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
	timer.Simple( 1, function() engine.CloseServer() end )
end )
