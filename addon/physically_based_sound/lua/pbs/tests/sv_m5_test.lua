-- M5 acceptance test, server side: finds indoor and outdoor spots on the map and moves the
-- host there when the client asks. Runs only when data/pbs_test/m5.json exists.

local CONFIG = "pbs_test/m5.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

util.AddNetworkString( "pbs_m5" )

local function Ground( x, y, top, bottom )
	local tr = util.TraceLine( { start = Vector( x, y, top ), endpos = Vector( x, y, bottom ), mask = MASK_PLAYERSOLID_BRUSHONLY } )
	if ( !tr.Hit or tr.HitSky or tr.StartSolid or bit.band( util.PointContents( tr.HitPos + Vector( 0, 0, 8 ) ), CONTENTS_WATER ) != 0 ) then return end
	return tr.HitPos
end

-- Indoors: a ceiling within 400 units and walls on all four sides within 1200.
-- Outdoors: open sky above, nothing within 300 units around.
local function Classify( p )
	local eye = p + Vector( 0, 0, 64 )
	local up = util.TraceLine( { start = eye, endpos = eye + Vector( 0, 0, 32000 ), mask = MASK_SOLID_BRUSHONLY } )
	if ( up.StartSolid ) then return end
	local walls, open = 0, 0
	for _, d in ipairs( { Vector( 1, 0, 0 ), Vector( -1, 0, 0 ), Vector( 0, 1, 0 ), Vector( 0, -1, 0 ) } ) do
		local tr = util.TraceLine( { start = eye, endpos = eye + d * 1200, mask = MASK_SOLID_BRUSHONLY } )
		if ( tr.Hit and !tr.HitSky ) then walls = walls + 1 end
		if ( !tr.Hit or tr.Fraction * 1200 > 300 ) then open = open + 1 end
	end
	if ( up.Hit and !up.HitSky and up.Fraction * 32000 < 400 and walls == 4 ) then return "indoor" end
	if ( ( up.HitSky or !up.Hit ) and open == 4 ) then return "outdoor" end
end

local function FindSpots( want, around )
	local found = { indoor = {}, outdoor = {} }
	for _ = 1, 20000 do
		local x, y = around.x + math.Rand( -5000, 5000 ), around.y + math.Rand( -5000, 5000 )
		local z = around.z + math.Rand( -200, 900 )
		local p = Ground( x, y, z, z - 3000 )
		if ( p ) then
			local hull = util.TraceHull( { start = p + Vector( 0, 0, 2 ), endpos = p + Vector( 0, 0, 2 ), mins = Vector( -16, -16, 0 ), maxs = Vector( 16, 16, 72 ), mask = MASK_PLAYERSOLID } )
			local kind = !hull.StartSolid and Classify( p )
			if ( kind and #found[ kind ] < want ) then found[ kind ][ #found[ kind ] + 1 ] = p end
		end
		if ( #found.indoor >= want and #found.outdoor >= want ) then break end
	end
	return found
end

local spots
local m5prop

net.Receive( "pbs_m5", function( _, ply )
	local cmd = net.ReadString()
	if ( cmd == "spots" ) then
		spots = FindSpots( net.ReadUInt( 8 ), ply:GetPos() )
		net.Start( "pbs_m5" )
			net.WriteString( "spots" )
			net.WriteUInt( #spots.indoor, 8 )
			net.WriteUInt( #spots.outdoor, 8 )
		net.Send( ply )
	elseif ( cmd == "prop" ) then
		-- A big slab of a door, frozen, at eye height in front of the player, facing them.
		local eye = ply:EyePos()
		local fwd = Angle( 0, ply:EyeAngles().y, 0 ):Forward()
		local prop = ents.Create( "prop_physics" )
		prop:SetModel( "models/props_lab/blastdoor001c.mdl" )
		prop:SetPos( eye + fwd * 150 - Vector( 0, 0, 40 ) )
		prop:SetAngles( Angle( 0, ply:EyeAngles().y + 90, 0 ) )
		prop:Spawn()
		local phys = prop:GetPhysicsObject()
		if ( IsValid( phys ) ) then phys:EnableMotion( false ) end
		prop:SetNWBool( "pbs_m5_prop", true )
		m5prop = prop
	elseif ( cmd == "prop_move" and IsValid( m5prop ) ) then
		m5prop:SetPos( m5prop:GetPos() + Angle( 0, ply:EyeAngles().y, 0 ):Right() * 600 )
	elseif ( cmd == "go" ) then
		local kind, i = net.ReadString(), net.ReadUInt( 8 )
		local p = spots and spots[ kind ] and spots[ kind ][ i ]
		if ( p ) then
			ply:SetPos( p + Vector( 0, 0, 2 ) )
			ply:SetVelocity( -ply:GetVelocity() )
		end
	end
end )

hook.Add( "InitPostEntity", "pbs_m5_test", function()
	timer.Simple( 2, function()
		local ply = player.GetHumans()[ 1 ]
		if ( IsValid( ply ) ) then ply:GodEnable() end
	end )
end )
