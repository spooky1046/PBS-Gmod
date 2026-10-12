-- Compatibility adapters in play, server side. Runs only when data/pbs_test/adapters.json exists.
--  - Bomb: the smallest HBOMBS (or GB5) bomb explodes 2000 units to the player's left-front;
--    its blast reaches the player through the pack's own message.
--  - MW Base: an MW Base weapon plays its outdoor environment layers (SWEP:HandleReverb).

local CONFIG = "pbs_test/adapters.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

util.AddNetworkString( "pbs_adapters" )

local function Write( rec )
	rec.realm = "SV"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/adapters_results.txt", util.TableToJSON( rec ) .. "\n" )
end

local function Reply( ply, what, vec )
	net.Start( "pbs_adapters" ) net.WriteString( what ) net.WriteVector( vec or vector_origin ) net.Send( ply )
end

-- The smallest bomb of a base, by explosion radius.
local function SmallestBomb( base )
	local best, radius
	for class, t in pairs( scripted_ents.GetList() ) do
		local e = t.t
		if ( e and e.Base == base and ( e.ExplosionRadius or 0 ) > 0 and ( !radius or e.ExplosionRadius < radius ) ) then best, radius = class, e.ExplosionRadius end
	end
	return best, radius
end

net.Receive( "pbs_adapters", function( _, ply )
	local cmd = net.ReadString()
	ply:GodEnable()
	if ( cmd == "bomb" ) then
		local class, radius = SmallestBomb( "hb_base_advanced" )
		if ( !class ) then class, radius = SmallestBomb( "gb5_base_advanced" ) end
		if ( !class ) then Write( { kind = "bomb", found = false } ) Reply( ply, "bomb_none" ) return end
		local ang = Angle( 0, ply:EyeAngles().y + 45, 0 )
		local pos = ply:EyePos() + ang:Forward() * 2000
		local bomb = ents.Create( class )
		bomb:SetPos( pos )
		bomb:Spawn()
		bomb:Activate()
		local phys = bomb:GetPhysicsObject()
		if ( IsValid( phys ) ) then phys:EnableMotion( false ) end
		Write( { kind = "bomb", found = true, class = class, radius = radius, realistic = GetConVar( "hb_realistic_sound" ) and GetConVar( "hb_realistic_sound" ):GetInt() } )
		Reply( ply, "bomb_at", pos )
		timer.Simple( 1, function()
			if ( !IsValid( bomb ) ) then return end
			bomb.Exploded = true
			bomb:Explode()
		end )
	elseif ( cmd == "gwater" ) then
		-- A block of GWater2 water around the player's head.
		if ( !istable( gwater2 ) or !isfunction( gwater2.AddCube ) ) then Write( { kind = "gwater", found = false } ) Reply( ply, "gwater_none" ) return end
		local ok, err = pcall( function() gwater2.AddCube( gwater2.quick_matrix( ply:EyePos() - Vector( 0, 0, 60 ) ), Vector( 24, 24, 24 ), {} ) end )
		Write( { kind = "gwater", found = true, ok = ok, err = err and tostring( err ) } )
		Reply( ply, "gwater_added" )
	elseif ( cmd == "mwbase" ) then
		local class
		for _, w in ipairs( weapons.GetList() ) do
			if ( w.ClassName and weapons.IsBasedOn( w.ClassName, "mg_base" ) and w.Reverb ) then class = w.ClassName break end
		end
		if ( !class ) then Write( { kind = "mwbase", found = false } ) Reply( ply, "mw_done" ) return end
		local wep = ply:Give( class )
		timer.Simple( 1, function()
			if ( !IsValid( wep ) ) then Reply( ply, "mw_done" ) return end
			ply:SelectWeapon( class )
			local before = PBS.RelayStats.compatDropped or 0
			local names = {}
			PBS.RelayObserver = function( data ) names[ #names + 1 ] = data.SoundName end
			wep.LastReverbState = true   -- outdoors
			for i = 1, 3 do wep:HandleReverb() end
			PBS.RelayObserver = nil
			Write( { kind = "mwbase", found = true, class = class, dropped = ( PBS.RelayStats.compatDropped or 0 ) - before, sounds = names } )
			Reply( ply, "mw_done" )
		end )
	end
end )
