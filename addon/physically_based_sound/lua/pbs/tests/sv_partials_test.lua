-- The addons the compatibility report still marks partial, set off in game. Server side; runs
-- only when data/pbs_test/partials.json exists. Each scenario spawns one entity of the addon
-- 1,500 units to the player's front right and makes it go off (bombs, missiles) or run around
-- (a nextbot), then removes it; the client logs what PBS played.

local CONFIG = "pbs_test/partials.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

util.AddNetworkString( "pbs_partials" )

local function Write( rec )
	rec.realm = "SV"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/partials_results.txt", util.TableToJSON( rec ) .. "\n" )
end

local function Reply( ply, what, vec )
	net.Start( "pbs_partials" ) net.WriteString( what ) net.WriteVector( vec or vector_origin ) net.Send( ply )
end

-- The smallest (by explosion radius, else any) spawnable-ish class with a given base or prefix.
local function Pick( test )
	local best, score
	for class, t in pairs( scripted_ents.GetList() ) do
		local e = t.t
		if ( e and test( class, e ) ) then
			local s = tonumber( e.ExplosionRadius ) or tonumber( e.ExplosionDamage ) or 1e9
			if ( !best or s < score ) then best, score = class, s end
		end
	end
	return best
end

local SCENARIOS = {
	gb5 = function( class, e ) return e.Base == "gb5_base_advanced" and ( e.ExplosionRadius or 0 ) > 0 end,
	gwarheads = function( class, e ) return string.StartWith( class, "gw_" ) and isfunction( e.Explode ) and !string.find( class, "base", 1, true ) end,
	gmissiles = function( class, e ) return string.StartWith( class, "gmissiles_" ) and isfunction( e.Explode ) and !string.find( class, "base", 1, true ) and !string.find( class, "sound", 1, true ) end,
	drgbase = function( class, e ) return e.Base and string.find( e.Base, "drgbase_nextbot", 1, true ) != nil and e.Spawnable != false end,
}

net.Receive( "pbs_partials", function( _, ply )
	local name = net.ReadString()
	ply:GodEnable()
	local test = SCENARIOS[ name ]
	local class = test and Pick( test )
	if ( !class ) then Write( { kind = "scenario", name = name, found = false } ) Reply( ply, "none" ) return end
	local ang = Angle( 0, ply:EyeAngles().y - 45, 0 )
	local pos = util.TraceLine( { start = ply:EyePos() + ang:Forward() * 1500, endpos = ply:EyePos() + ang:Forward() * 1500 - Vector( 0, 0, 3000 ), mask = MASK_SOLID_BRUSHONLY } ).HitPos + Vector( 0, 0, 40 )
	local ent = ents.Create( class )
	if ( !IsValid( ent ) ) then Write( { kind = "scenario", name = name, class = class, created = false } ) Reply( ply, "none" ) return end
	ent:SetPos( pos )
	-- The packs keep who set the bomb off; some need it to explode.
	for _, key in ipairs( { "GBOWNER", "HBOWNER", "GWOWNER", "GMOWNER" } ) do ent[ key ] = ply ent:SetVar( key, ply ) end
	if ( ent.SetOwner and name != "drgbase" ) then ent:SetOwner( ply ) end
	ent:Spawn()
	ent:Activate()
	local phys = ent:GetPhysicsObject()
	if ( name != "drgbase" and IsValid( phys ) ) then phys:EnableMotion( false ) end
	Write( { kind = "scenario", name = name, class = class, created = true } )
	Reply( ply, "at", pos )
	if ( name == "drgbase" ) then
		timer.Simple( 8, function() if ( IsValid( ent ) ) then ent:Remove() end Reply( ply, "removed" ) end )
	else
		timer.Simple( 1, function()
			if ( !IsValid( ent ) ) then return end
			ent.Exploded, ent.Armed, ent.Arming = true, true, false
			local ok, err = pcall( function() ent:Explode() end )
			Write( { kind = "explode", name = name, class = class, ok = ok, err = err and tostring( err ) } )
		end )
	end
end )
