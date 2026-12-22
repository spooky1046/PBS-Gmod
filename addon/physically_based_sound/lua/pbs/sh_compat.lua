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
--
-- Enhanced Proximity Voice Chat: voices are the game's own 3D voice chat, which PBS can't touch;
-- EPVC sets each talker's volume from distance and one trace (any wall: a fixed mute). With PBS,
-- the wall part comes from PBS instead: through walls by material and thickness, round corners
-- and doorways, under water and in closed vehicles. EPVC's range and on/off stay as they are.

-- LVS (tanks, planes, cars) and WAC (helicopters, planes): they delay their explosions by the
-- speed of sound (LVS) and bend their engines' pitch for doppler themselves. PBS does both, so
-- they came twice as late and twice as bent. PBS leaves out its own for those sounds.

PBS.Compat = PBS.Compat or {}
local Compat = PBS.Compat

-- Whether an addon already waited for a sound to travel here before playing it. LVS's explosion
-- effects do (timer.Simple( distance / 13503.9 ), then sound.Play of an LVS.*EXPLOSION* script).
function Compat.ArrivesDelayed( data, route )
	local script = data.OriginalSoundName
	return route == "sound.Play" and isstring( script ) and string.find( script, "^LVS%..*EXPLOSION" ) != nil
end

-- Whether an addon bends this loop's pitch for doppler itself (LVS's engines, missiles and bombs
-- through CalcDoppler; WAC's engines and rotors).
function Compat.OwnDoppler( ent, patch )
	if ( !patch or !IsValid( ent ) ) then return false end
	return ent._LVS == true or isfunction( ent.CalcDoppler ) or ent.isWacAircraft == true
end

local mwMode = CreateConVar( "pbs_compat_mwbase", "1", { FCVAR_ARCHIVE, FCVAR_REPLICATED },
	"MW Base's own echo layers for players running PBS: 0 = keep, 1 = drop the reflection layer (PBS makes the echo), 2 = drop the atmosphere layer too.", 0, 2 )

local function IsMWBase( ent )
	if ( !IsValid( ent ) ) then return false end
	if ( ent:IsPlayer() ) then ent = ent:GetActiveWeapon() end
	return IsValid( ent ) and ent:IsWeapon() and weapons.IsBasedOn( ent:GetClass(), "mg_base" )
end

local nearmiss = GetConVar( "pbs_nearmiss" )
local m9kReplace = CLIENT and CreateClientConVar( "pbs_compat_m9k_nearmiss", "1", true, false, "M9K's own bullet whizz: 1 = replaced by PBS's crack and whizz (all guns match), 0 = keep M9K's and PBS adds nothing for M9K.", 0, 1 )

-- True when M9K's own near-miss sounds stay (and PBS's are skipped for M9K bullets).
function Compat.KeepM9KNearMiss()
	return m9kReplace and !m9kReplace:GetBool() or false
end

-- True when PBS should not play this sound at all (an addon's stand-in for what PBS simulates).
function Compat.DropForPBS( data )
	-- M9K plays the game's near-miss sounds along each bullet itself (bobs_gun_base); with PBS's
	-- own bullet sounds on, those would play twice.
	if ( nearmiss and nearmiss:GetBool() and !Compat.KeepM9KNearMiss() and string.find( string.lower( data.SoundName or "" ), "weapons/fx/nearmiss/", 1, true ) and !IsValid( data.Entity ) ) then return true end
	local mode = mwMode:GetInt()
	if ( mode <= 0 ) then return false end
	-- The reflection layer is MW Base's far echo; it only goes when PBS makes that echo itself.
	local far = CLIENT and GetConVar( "pbs_far_echo" )
	if ( far and far:GetFloat() <= 0 and mode == 1 ) then return false end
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

	-- Whether a class is a bomb's, found once per class (round 14: seven prefix tests ran on every
	-- removal, a cleanup of a thousand props included).
	local bombClass = {}
	PBS.Hook( "EntityRemoved", "pbs_compat_blasts", function( ent, fullUpdate )
		if ( fullUpdate ) then return end
		local class = ent:GetClass()
		local bomb = bombClass[ class ]
		if ( bomb == nil ) then
			bomb = false
			for _, prefix in ipairs( BOMB_PREFIXES ) do
				if ( string.StartWith( class, prefix ) and !string.find( class, "shockwave", 1, true ) ) then bomb = true break end
			end
			bombClass[ class ] = bomb
		end
		if ( bomb ) then Compat.NoteBlast( ent:GetPos() ) end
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

--
-- The game's player filters (Player:SetDSP, dsp_player): muffled, a small speaker, an overloaded
-- microphone, over everything you hear. Viewfinder's camcorder lives off them, and She's microphones
-- use the speakers. They don't reach what PBS plays, so PBS puts its own over it: { low cut Hz, high
-- cut Hz, drive dB }, made from what the game's list says each does (wiki, DSP Presets) and not yet
-- compared by ear. Left out: ear ringing (32 to 37, cl_deafness.lua makes it) and echoes.
--
if ( CLIENT ) then
	local wanted = CreateClientConVar( "pbs_compat_filters", "1", true, false, "Sound filters other addons put over everything you hear (Viewfinder's camcorder, loudspeakers) also apply to PBS. 0 = only to the game's own sound.", 0, 1 )
	local NONE = { 0, 0, 0 }
	local FILTERS = {
		[ 14 ] = { 0, 2500, 0 }, [ 15 ] = { 0, 1200, 0 }, [ 16 ] = { 0, 1200, 0 },   -- as if under water
		[ 30 ] = { 0, 2000, 0 }, [ 31 ] = { 0, 1200, 0 },                            -- facing away
		[ 38 ] = { 300, 3500, 18 },                                                  -- distorted, squashed: a cheap speaker
		[ 55 ] = { 500, 6000, 12 }, [ 56 ] = { 1000, 8000, 4 }, [ 57 ] = { 400, 6000, 6 }, [ 58 ] = { 700, 7000, 4 },   -- speakers
	}
	local dspPlayer

	function Compat.PlayerFilter()
		dspPlayer = dspPlayer or GetConVar( "dsp_player" )
		if ( !dspPlayer or !wanted:GetBool() ) then return NONE end
		local preset = dspPlayer:GetInt()
		-- Glide muffles with 30 while you sit in a car: PBS makes that itself (Engine.CabinMuffle).
		if ( preset == 30 and !( istable( FFCam ) and FFCam.Active ) and IsValid( LocalPlayer() ) and LocalPlayer():InVehicle() ) then return NONE end
		return FILTERS[ preset ] or NONE
	end
end

if ( CLIENT ) then
	local epvcAdapter = CreateClientConVar( "pbs_compat_epvc", "1", true, false, "Enhanced Proximity Voice Chat: voices are muffled by walls, water and vehicles the way PBS hears them.", 0, 1 )
	local cache = setmetatable( {}, { __mode = "k" } )   -- talker -> { t, factor }

	-- How much of a talker's voice gets to you through the world (0..1), from PBS.
	function Compat.VoiceFactor( talker )
		local me = LocalPlayer()
		local now = CurTime()
		local c = cache[ talker ]
		if ( c and now - c.t < 0.2 ) then return c.factor end
		local eye, mouth = me:EyePos(), talker:EyePos()
		local f = PBS.module and PBS.module.HearThrough and PBS.module.HearThrough( eye.x, eye.y, eye.z, mouth.x, mouth.y, mouth.z ) or 1
		local meUnder = PBS.module and PBS.module.Stats().listenerInWater
		local themUnder = talker:WaterLevel() == 3
		if ( meUnder != themUnder ) then f = f * 0.15 elseif ( meUnder ) then f = f * 0.5 end
		local cabin = PBS.Engine and PBS.Engine.cabin or 0
		if ( cabin > 0 and !PBS.Engine.PartOfMyVehicle( talker ) ) then f = f * ( 1 - 0.6 * cabin ) end
		f = math.Clamp( f, 0.03, 1 )
		cache[ talker ] = { t = now, factor = f }
		return f
	end

	local function Wrap()
		local radius, enabled = GetConVar( "proximity_radius" ), GetConVar( "proximity_enabled" )
		if ( !radius or !enabled or Compat.epvcWrapped ) then return end
		Compat.epvcWrapped = true
		local PLAYER = FindMetaTable( "Player" )
		local original = PLAYER.SetVoiceVolumeScale
		PLAYER.SetVoiceVolumeScale = function( talker, volume, ... )
			local me = LocalPlayer()
			if ( epvcAdapter:GetBool() and enabled:GetBool() and PBS.Engine and PBS.Engine.Ready() and !PBS.Engine.UseVanilla()
				and IsValid( me ) and talker != me and me:Alive() and talker:Alive() ) then
				-- EPVC's own fall-off with distance, PBS's walls, water and vehicles.
				local distance = me:GetPos():Distance( talker:GetPos() )
				volume = math.Clamp( 1 - distance / math.max( 1, radius:GetFloat() ), 0, 1 ) * Compat.VoiceFactor( talker )
				-- And your hearing after a blast (round 14): this replaces the volume the deafness
				-- sets (cl_deafness.lua VoiceThink), so with EPVC voices never went quiet.
				local deafVoice = GetConVar( "pbs_deaf_voice" )
				local hearing = deafVoice and deafVoice:GetBool() and PBS.module and PBS.module.Hearing and PBS.module.Hearing() or 1
				if ( isnumber( hearing ) and hearing < 0.999 ) then volume = volume * math.Clamp( hearing, 0, 1 ) end
			end
			return original( talker, volume, ... )
		end
	end
	hook.Add( "InitPostEntity", "pbs_compat_epvc", Wrap )
	timer.Simple( 0, Wrap )
end
