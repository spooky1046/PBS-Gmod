-- Physics impacts: an impact is as loud as it was hard. Source plays a prop's impact sound at
-- the soundscript's level for any object, scaled only by speed (full volume from 320 units/s,
-- physics_impact_sound.cpp in the Source SDK), so a door slammed into a wall carries no further
-- than a can. Here the kinetic energy of the hit decides: a heavy, fast hit gets a higher sound
-- level (so it carries down the hallway), a light one is quieter than vanilla up close.
--
-- Source's impact sounds come from the engine with the world as their entity and the contact
-- point as their position (M0 audit), so every physics object reports its collisions here and
-- the relay looks up the collision that made each impact sound.

PBS.Impacts = PBS.Impacts or {}
local Impacts = PBS.Impacts

local enabled = GetConVar( "pbs_impacts" )   -- created in sh_rules.lua

local REFERENCE_JOULES = 150   -- this hard keeps the soundscript's level (a 25 kg crate dropped from 60 cm)
local MAX_BOOST = 30           -- sound level added at most (dB per tenfold energy above the reference: 10)
local MIN_VOLUME = 0.25        -- lighter hits are quieter than vanilla, by 12 dB at most
local MAX_LEVEL = 120
local WINDOW = 0.1             -- seconds from the collision to its sound (the same tick in practice)
local METAL_BOOST = 4          -- dB of level: metal rings and carries (test drop 5 feedback: "really loud")
local HEAVY_BOOST = 4          -- dB of level at most for heavy objects: 4 dB per tenfold mass above 25 kg
local MIN_SPEED = 60           -- units/s; Source makes no impact sound below 70

local SIZE = 64
local recent = {}              -- ring buffer of recent collisions
local head = 0
local stats = { collisions = 0, matched = 0, unmatched = 0, boosted = 0, cut = 0 }
Impacts.stats = stats

local function OnCollide( ent, data )
	if ( ( data.Speed or 0 ) < MIN_SPEED or !enabled:GetBool() or !PBS.RelayAnyReady or !PBS.RelayAnyReady() ) then return end
	local phys = data.PhysObject
	if ( !IsValid( phys ) ) then return end
	local m1 = phys:GetMass()
	if ( m1 <= 0 ) then return end

	-- Energy of the hit: the reduced mass of the two bodies (the world and frozen props don't
	-- move) and their closing speed along the contact normal.
	local other, hitEnt = data.HitObject, data.HitEntity
	local mu = m1
	if ( IsValid( other ) and other:IsMotionEnabled() and IsValid( hitEnt ) and !hitEnt:IsWorld() ) then
		local m2 = other:GetMass()
		if ( m2 > 0 ) then mu = m1 * m2 / ( m1 + m2 ) end
	end
	local rel = data.OurOldVelocity - ( data.TheirOldVelocity or vector_origin )
	local normal = data.HitNormal or vector_origin
	local closing = normal:IsZero() and rel:Length() or math.abs( rel:Dot( normal ) )
	local metresPerSecond = closing * 0.0254
	local joules = 0.5 * mu * metresPerSecond * metresPerSecond

	head = head % SIZE + 1
	recent[ head ] = {
		t = CurTime(), pos = data.HitPos, center = ent:WorldSpaceCenter(), radius = ent:BoundingRadius(),
		joules = joules, ent = ent, mass = m1, speed = metresPerSecond,
	}
	stats.collisions = stats.collisions + 1
end

local function Track( ent )
	if ( !IsValid( ent ) or ent.pbsImpacts or ent:GetMoveType() != MOVETYPE_VPHYSICS ) then return end
	ent.pbsImpacts = true
	ent:AddCallback( "PhysicsCollide", OnCollide )
end

hook.Add( "OnEntityCreated", "pbs_impacts", function( ent )
	-- The physics object exists once the entity has spawned.
	timer.Simple( 0, function() Track( ent ) end )
end )
hook.Add( "InitPostEntity", "pbs_impacts", function()
	for _, ent in ipairs( ents.GetAll() ) do Track( ent ) end
end )
-- Props frozen at spawn become physical later (unfrozen, or a door knocked off its hinges by
-- an addon that swaps in a physics prop): those are new entities or already tracked.

-- Physics impact sounds: the engine's (waves under physics/) and soundscripts named *.Impact*.
-- Bullet impacts, scrapes and rolling loops are other things.
function Impacts.IsImpact( data )
	if ( !enabled:GetBool() ) then return false end
	local name = string.lower( data.SoundName or "" )
	local original = string.lower( data.OriginalSoundName or "" )
	if ( string.find( name, "bullet", 1, true ) or string.find( name, "scrape", 1, true ) or string.find( name, "roll", 1, true ) ) then return false end
	return string.find( name, "^[%*%?!#><%^@%)}]*physics/" ) != nil or string.find( original, "%.impact" ) != nil
end

-- The strongest collision that can have made a sound at `pos` (on `ent`, if it isn't the world).
function Impacts.Energy( pos, ent )
	local now = CurTime()
	local best, bestRec
	local own = IsValid( ent ) and !ent:IsWorld()
	for i = 1, SIZE do
		local r = recent[ i ]
		if ( r and now - r.t <= WINDOW ) then
			local near = ( own and r.ent == ent ) or ( r.pos and r.pos:DistToSqr( pos ) < 64 * 64 ) or pos:Distance( r.center ) <= r.radius + 32
			if ( near and ( !best or r.joules > best ) ) then best, bestRec = r.joules, r end
		end
	end
	return best, bestRec
end

-- Level and volume for an impact sound. Unchanged when no collision is found.
function Impacts.Adjust( data, pos )
	local level, volume = data.SoundLevel or 75, data.Volume or 1
	local joules, rec = Impacts.Energy( pos, data.Entity )
	if ( !joules ) then
		stats.unmatched = stats.unmatched + 1
		return level, volume, nil
	end
	stats.matched = stats.matched + 1
	local ratio = math.max( joules, 1e-6 ) / REFERENCE_JOULES
	if ( ratio >= 1 ) then
		-- Harder than the reference: carries further, 10 dB of level per tenfold energy, more for
		-- metal (it rings) and for heavy objects.
		local boost = math.min( MAX_BOOST, 10 * math.log10( ratio ) )
		if ( string.find( string.lower( data.SoundName or "" ), "/metal/", 1, true ) ) then boost = boost + METAL_BOOST end
		boost = boost + math.Clamp( 4 * math.log10( ( rec.mass or 0 ) / 25 ), 0, HEAVY_BOOST )
		level = math.min( MAX_LEVEL, math.Round( level + boost ) )
		if ( ratio > 1.26 ) then stats.boosted = stats.boosted + 1 end
	else
		-- Softer: quieter up close (amplitude follows the square root of the energy).
		volume = volume * math.max( MIN_VOLUME, math.sqrt( ratio ) )
		stats.cut = stats.cut + 1
	end
	return level, volume, rec
end
