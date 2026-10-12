-- Compatibility adapters (plan A18), built from the addons' own Lua (compat survey, 2026-10-12;
-- reports/raw/compat2 and compat4).
--
-- MW Base: its weapons play their own environment layers on every shot (mw_reverb.lua,
-- SWEP:HandleReverb): an "atmo" layer and, outdoors, a "reflection" layer. With PBS simulating
-- the reflections from the map, the reflection layer is a second echo on top of PBS's
-- (test drop 5: "some sounds outside have their own echo and it overlaps"). For players
-- running PBS it is dropped; players without PBS still hear it.
--
-- Bomb packs (HBOMBS, Garry's Bombs 4/5): the big blast is sent to each player when its
-- shockwave reaches them and played on the player (LocalPlayer():EmitSound), so it has no
-- direction. PBS plays it from the direction of the explosion instead (cl_relay.lua).

PBS.Compat = PBS.Compat or {}
local Compat = PBS.Compat

local mwMode = CreateConVar( "pbs_compat_mwbase", "1", { FCVAR_ARCHIVE, FCVAR_REPLICATED },
	"MW Base's own echo layers for players running PBS: 0 = keep, 1 = drop the reflection layer (PBS makes the echo), 2 = drop the atmosphere layer too.", 0, 2 )

local function IsMWBase( ent )
	if ( !IsValid( ent ) ) then return false end
	if ( ent:IsPlayer() ) then ent = ent:GetActiveWeapon() end
	return IsValid( ent ) and ent:IsWeapon() and weapons.IsBasedOn( ent:GetClass(), "mg_base" )
end

-- True when PBS should not play this sound at all (an addon's stand-in for what PBS simulates).
function Compat.DropForPBS( data )
	local mode = mwMode:GetInt()
	if ( mode <= 0 ) then return false end
	local wave = string.lower( data.SoundName or "" )
	local layer = string.find( wave, "reflection", 1, true ) and 1 or ( string.find( wave, "atmo", 1, true ) and 2 or nil )
	if ( !layer or layer > mode ) then return false end
	return IsMWBase( data.Entity )
end

if ( CLIENT ) then
	-- Where recent explosions were: bomb entities when they go (they explode and remove
	-- themselves) and loud explosion sounds PBS played.
	local BOMB_PREFIXES = { "hb_", "gb5_", "gb4_", "gb_", "gw_", "gmissiles_", "sent_nuke" }
	local recent = {}

	function Compat.NoteBlast( pos )
		table.insert( recent, 1, { pos = pos, t = CurTime() } )
		if ( #recent > 8 ) then recent[ 9 ] = nil end
	end

	hook.Add( "EntityRemoved", "pbs_compat_blasts", function( ent, fullUpdate )
		if ( fullUpdate ) then return end
		local class = ent:GetClass()
		for _, prefix in ipairs( BOMB_PREFIXES ) do
			if ( string.StartWith( class, prefix ) and !string.find( class, "shockwave", 1, true ) ) then Compat.NoteBlast( ent:GetPos() ) return end
		end
	end )

	-- The newest explosion of the last 30 s, as a direction from the listener.
	function Compat.BlastDirection( from )
		for _, b in ipairs( recent ) do
			if ( CurTime() - b.t < 30 ) then
				local d = b.pos - from
				if ( d:LengthSqr() > 1 ) then return d:GetNormalized() end
			end
		end
		return nil
	end

	-- The bomb packs' blast messages: while one is handled, the sound it plays on the player is
	-- a blast arriving (cl_relay.lua places it).
	local BLAST_MESSAGES = { "hb_net_sound_lowsh", "gb5_net_sound_lowsh", "gb4_sound" }
	Compat.inBlast = false
	local function WrapReceivers()
		for _, name in ipairs( BLAST_MESSAGES ) do
			local key = string.lower( name )
			local original = net.Receivers[ key ]
			if ( isfunction( original ) and !Compat[ "wrapped_" .. key ] ) then
				Compat[ "wrapped_" .. key ] = true
				net.Receivers[ key ] = function( ... )
					Compat.inBlast = true
					local ok, err = pcall( original, ... )
					Compat.inBlast = false
					if ( !ok ) then ErrorNoHalt( err .. "\n" ) end
				end
			end
		end
	end
	hook.Add( "InitPostEntity", "pbs_compat_blasts", WrapReceivers )
	timer.Simple( 0, WrapReceivers )
end
