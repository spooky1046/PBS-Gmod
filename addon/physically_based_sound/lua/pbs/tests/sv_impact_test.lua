-- Impact and grenade test, server side. Runs only when data/pbs_test/impact.json exists.
--  - Props of different masses are thrown at the ground at different speeds; every impact
--    sound the relay takes is logged with the collision it was matched to and the level and
--    volume it went out with (sv_impacts.lua).
--  - A frag grenade owned by the player beeps 500 units away; the client checks where PBS
--    plays the beeps.
--  - Reverb spots: with them on (for this session), ten loud shots 1200 units away make a spot,
--    which ends a few seconds after the last shot.

local CONFIG = "pbs_test/impact.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

util.AddNetworkString( "pbs_impact" )

local function Write( rec )
	rec.realm = "SV"
	rec.t = CurTime()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/impact_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS IMPACT] ", util.TableToJSON( rec ) )
end

local current   -- the scenario running now, for the observer

PBS.RelayObserver = function( data, pos, level, volume, impact )
	if ( !current ) then return end
	local name = string.lower( data.SoundName or "" )
	if ( !string.find( name, "physics/", 1, true ) and !string.find( name, "tick", 1, true ) and !string.find( string.lower( data.OriginalSoundName or "" ), "impact", 1, true ) ) then return end
	Write( {
		kind = "sound", scenario = current, name = data.SoundName, original = data.OriginalSoundName,
		ent = IsValid( data.Entity ) and data.Entity:GetClass() or ( data.Entity == game.GetWorld() and "world" or "none" ),
		chan = data.Channel, pos = { pos.x, pos.y, pos.z }, vanillaLevel = data.SoundLevel, vanillaVolume = data.Volume,
		level = level, volume = volume, joules = impact and impact.joules, mass = impact and impact.mass, speed = impact and impact.speed,
		hitDist = impact and impact.pos and impact.pos:Distance( pos ), tick = engine.TickCount(),
	} )
end

local co, wake = nil, 0
local function Wait( s ) wake = CurTime() + s coroutine.yield() end

local PROPS = {
	{ model = "models/props_junk/PopCan01a.mdl", speeds = { 300, 900 } },
	{ model = "models/props_junk/wood_crate001a.mdl", speeds = { 150, 300, 900 } },
	{ model = "models/props_c17/door01_left.mdl", speeds = { 300, 900, 1500 } },
	{ model = "models/props_c17/oildrum001.mdl", speeds = { 300, 900 } },
	{ model = "models/props_c17/FurnitureFridge001a.mdl", speeds = { 900 } },
}

local function Run( ply )
	ply:GodEnable()
	local fwd = Angle( 0, ply:EyeAngles().y, 0 ):Forward()
	local ground = util.TraceLine( { start = ply:EyePos() + fwd * 300, endpos = ply:EyePos() + fwd * 300 - Vector( 0, 0, 2000 ), mask = MASK_SOLID_BRUSHONLY } ).HitPos
	Write( { kind = "start", ground = { ground.x, ground.y, ground.z }, impacts = GetConVar( "pbs_impacts" ):GetBool() } )

	for _, p in ipairs( PROPS ) do
		for _, speed in ipairs( p.speeds ) do
			current = string.GetFileFromFilename( p.model ) .. "@" .. speed
			local prop = ents.Create( "prop_physics" )
			prop:SetModel( p.model )
			prop:SetPos( ground + Vector( 0, 0, 100 ) )
			prop:SetAngles( Angle( 0, 0, 0 ) )
			prop:Spawn()
			local phys = prop:GetPhysicsObject()
			if ( IsValid( phys ) ) then
				phys:Wake()
				phys:SetVelocity( Vector( 0, 0, -speed ) )
			end
			Write( { kind = "throw", scenario = current, mass = IsValid( phys ) and phys:GetMass() or -1, speedMs = speed * 0.0254 } )
			Wait( 1.5 )
			Write( { kind = "tracked", scenario = current, tracked = IsValid( prop ) and prop.pbsImpacts == true } )
			current = nil
			if ( IsValid( prop ) ) then prop:Remove() end
			Wait( 0.3 )
		end
	end

	-- The grenade, thrown by the player.
	current = "grenade"
	local nade = ents.Create( "npc_grenade_frag" )
	nade:SetPos( ply:EyePos() + fwd * 500 )
	nade:SetOwner( ply )
	nade:Spawn()
	nade:Fire( "SetTimer", "3" )
	Write( { kind = "grenade", index = nade:EntIndex() } )
	net.Start( "pbs_impact" ) net.WriteString( "grenade" ) net.WriteEntity( nade ) net.WriteUInt( nade:EntIndex(), 16 ) net.Send( ply )
	Wait( 4.5 )
	current = nil

	Write( { kind = "stats", stats = PBS.Impacts and PBS.Impacts.stats } )

	-- Reverb spots.
	net.Start( "pbs_impact" ) net.WriteString( "spots" ) net.WriteEntity( NULL ) net.Send( ply )
	Wait( 1.5 )
	local far = util.TraceLine( { start = ply:EyePos(), endpos = ply:EyePos() + fwd * 1200, mask = MASK_SOLID_BRUSHONLY } ).HitPos - fwd * 32
	for i = 1, 10 do
		EmitSound( "weapons/ar2/fire1.wav", far, 0, CHAN_AUTO, 1, 140, 0, 100 )
		Wait( 0.3 )
	end
	Write( { kind = "shots", distance = far:Distance( ply:EyePos() ) } )
	net.Start( "pbs_impact" ) net.WriteString( "shots_done" ) net.WriteEntity( NULL ) net.Send( ply )
	Wait( 7 )
	net.Start( "pbs_impact" ) net.WriteString( "done" ) net.WriteEntity( NULL ) net.Send( ply )
end

net.Receive( "pbs_impact", function( _, ply )
	if ( net.ReadString() != "start" or co ) then return end
	co = coroutine.create( function() Run( ply ) end )
end )

hook.Add( "Think", "pbs_impact_test", function()
	if ( !co or CurTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
