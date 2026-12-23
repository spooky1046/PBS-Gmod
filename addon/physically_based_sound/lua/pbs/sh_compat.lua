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
local m9kReplace = CLIENT and CreateClientConVar( "pbs_compat_m9k_nearmiss", "1", true, true, "M9K's own bullet whizz: 1 = replaced by PBS's crack and whizz (all guns match), 0 = keep M9K's and PBS adds nothing for M9K.", 0, 1 )

-- True when M9K's own near-miss sounds stay (and PBS's are skipped for M9K bullets). On the server
-- (M9K plays them there): for this player, as they have it set.
function Compat.KeepM9KNearMiss( ply )
	if ( SERVER ) then return IsValid( ply ) and ply:GetInfoNum( "pbs_compat_m9k_nearmiss", 1 ) == 0 end
	return !m9kReplace:GetBool()
end

-- True when PBS should not play this sound at all (an addon's stand-in for what PBS simulates).
-- ply: on the server, who would hear it.
function Compat.DropForPBS( data, ply )
	-- M9K plays the game's near-miss sounds along each bullet itself (bobs_gun_base); with PBS's
	-- own bullet sounds on, those would play twice.
	if ( nearmiss and nearmiss:GetBool() and !Compat.KeepM9KNearMiss( ply ) and string.find( string.lower( data.SoundName or "" ), "weapons/fx/nearmiss/", 1, true ) and !IsValid( data.Entity ) ) then return true end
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
	-- themselves), and apart from them loud explosion sounds PBS played.
	local BOMB_PREFIXES = { "hb_", "gb5_", "gb4_", "gb_", "gw_", "gmissiles_", "sent_nuke" }
	local bombs, loud = {}, {}

	function Compat.NoteBlast( pos, bomb )
		local list = bomb and bombs or loud
		table.insert( list, 1, { pos = pos, t = CurTime() } )
		list[ 9 ] = nil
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
		if ( bomb ) then Compat.NoteBlast( ent:GetPos(), true ) end
	end )

	-- The explosion of the last 30 s whose wave is due here now, as a direction from the listener. The
	-- packs' waves grow by 100 units a tick (170 m/s at 66 ticks a second; hb_shockwave_sound_lowsh.lua
	-- and 73 of the 80 bombs that use it). Until beta14's fourth review it was the newest: a second
	-- bomb, or a grenade, turned the first one's bang round.
	local WAVE_PER_TICK = 100
	local function Due( list, from )
		local now, speed, best, off = CurTime(), WAVE_PER_TICK / engine.TickInterval()
		for _, b in ipairs( list ) do
			local away = b.pos:Distance( from )
			if ( now - b.t < 30 and away > 1 ) then
				local d = math.abs( now - b.t - away / speed )
				if ( !best or d < off ) then best, off = b, d end
			end
		end
		return best and ( best.pos - from ):GetNormalized() or nil
	end
	local here   -- while a nuke's own code runs: where it went off (FromBlast)
	function Compat.BlastDirection( from )
		local at = here
		if ( isfunction( at ) ) then at = at() end
		if ( isvector( at ) and at:DistToSqr( from ) > 1 ) then return ( at - from ):GetNormalized() end
		return Due( bombs, from ) or Due( loud, from )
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

	-- Nukes that play flat in your ears (surface.PlaySound) though they know where they went off
	-- (Nuke Pack 4, GMissiles): while `fn` runs, such a sound comes from `pos` like the blasts above.
	-- pos: a place, or a function that knows it once it is needed.
	local function FromBlast( pos, fn, ... )
		if ( !PBS.Engine or PBS.Engine.UseVanilla() ) then return fn( ... ) end
		local flat, inBlast, outside = surface.PlaySound, Compat.inBlast, here
		here = pos
		surface.PlaySound = function( name )
			local at = pos
			if ( isfunction( at ) ) then at = at() end
			if ( !isvector( at ) or !IsValid( LocalPlayer() ) ) then return flat( name ) end
			Compat.NoteBlast( at )
			LocalPlayer():EmitSound( name, 100, 100, 1 )
		end
		Compat.inBlast = true
		local result = { pcall( fn, ... ) }
		surface.PlaySound, Compat.inBlast, here = flat, inBlast, outside
		if ( !result[ 1 ] ) then ErrorNoHalt( tostring( result[ 2 ] ) .. "\n" ) return end
		return unpack( result, 2 )
	end

	local function WrapNukes()
		-- GMissiles: the message says where, after the sound's name and before it is played.
		local key = "gmissiles_nuclear_detonation"
		local original = net.Receivers[ key ]
		if ( isfunction( original ) and !Compat[ "wrapped_" .. key ] ) then
			Compat[ "wrapped_" .. key ] = true
			net.Receivers[ key ] = function( ... )
				local at
				local read = net.ReadVector
				net.ReadVector = function() at = read() return at end
				FromBlast( function() return at end, original, ... )
				net.ReadVector = read
			end
		end
		-- Nuke Pack 4: the nuke's own entity plays the flash's rumble and the wave as it passes, a
		-- global function the bang when it has travelled to you, and the smaller ones an effect.
		local nuke = scripted_ents.GetStored( "sent_nuke" )
		nuke = nuke and nuke.t
		if ( nuke and !nuke.pbsWrapped and isfunction( nuke.Initialize ) and isfunction( nuke.Think ) and isfunction( PlaySplodeSound ) ) then
			nuke.pbsWrapped = true
			local init, think, bang = nuke.Initialize, nuke.Think, PlaySplodeSound
			-- Each bang is on its way for as long as the sound takes, and knows only how loud it is to be
			-- (from its distance): that tells whose it is when two nukes go off close together.
			local where
			local coming = {}   -- { pos, volume, till }
			nuke.Initialize = function( self, ... ) where = self:GetPos() return FromBlast( where, init, self, ... ) end
			nuke.Think = function( self, ... )
				local at, waits = self:GetPos(), !self.HasPlayedSlopdeSnd
				local result = FromBlast( at, think, self, ... )
				if ( waits and self.HasPlayedSlopdeSnd and IsValid( LocalPlayer() ) ) then
					local away = ( at - LocalPlayer():GetPos() ):Length()
					coming[ #coming + 1 ] = { pos = at, volume = 7e5 / away, till = CurTime() + away / 18e3 + 5 }
				end
				return result
			end
			PlaySplodeSound = function( volume, ... )
				for i = #coming, 1, -1 do if ( CurTime() > coming[ i ].till ) then table.remove( coming, i ) end end
				local best, off
				for i, c in ipairs( coming ) do
					local d = math.abs( c.volume - ( tonumber( volume ) or 0 ) )
					if ( !best or d < off ) then best, off = i, d end
				end
				local at = best and table.remove( coming, best ).pos or where
				if ( at ) then Compat.NoteBlast( at ) end
				return FromBlast( at, bang, volume, ... )
			end
		end
		local effect = effects.Create( "effect_explosion_scaleable" )
		if ( effect and !effect.pbsWrapped and isfunction( effect.Init ) ) then
			effect.pbsWrapped = true
			local init = effect.Init
			effect.Init = function( self, data ) return FromBlast( data:GetOrigin(), init, self, data ) end
			effects.Register( effect, "effect_explosion_scaleable" )
		end
	end
	hook.Add( "InitPostEntity", "pbs_compat_nukes", WrapNukes )
	timer.Simple( 0, WrapNukes )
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

	-- How much of a sound the game plays itself, from `pos` on `ent`, gets to you through the world
	-- (0..1), from PBS: walls, corners, doors, water, your car. Ask again as long as it sounds.
	function Compat.Through( ent, pos )
		if ( !PBS.module or !PBS.module.HearOther ) then return 1 end
		-- (What it belongs to doesn't block it: a car whoever sits in it, a contraption its radio.)
		local f = PBS.module.HearOther( ent:EntIndex(), pos.x, pos.y, pos.z, PBS.Map.GroupOf( ent ) )
		local meUnder, itUnder = LocalPlayer():WaterLevel() == 3, ent:WaterLevel() == 3
		if ( meUnder != itUnder ) then f = f * 0.15 elseif ( meUnder ) then f = f * 0.5 end
		local cabin = PBS.Engine and PBS.Engine.cabin or 0
		if ( cabin > 0 and !PBS.Engine.PartOfMyVehicle( ent ) ) then f = f * ( 1 - 0.6 * cabin ) end
		return math.Clamp( f, 0.03, 1 )
	end

	function Compat.VoiceFactor( talker )
		local now = CurTime()
		local c = cache[ talker ]
		if ( c and now - c.t < 0.05 ) then return c.factor end
		local f = Compat.Through( talker, talker:EyePos() )
		-- Out of the area the server tells you about, they stand here where you last saw them, often in
		-- plain view, while there is at least a corner between you. (How much that takes is a guess;
		-- where they really are is not for this client to know.)
		if ( talker:IsDormant() ) then f = math.min( f, 0.25 ) end
		cache[ talker ] = { t = now, factor = f }
		return f
	end

	-- With Enhanced Proximity Voice Chat at work: true if the walls in its voices are PBS's (cl_voice.lua),
	-- false if its own stay (pbs_compat_epvc 0). nil without it.
	function Compat.EpvcWalls()
		local enabled = GetConVar( "proximity_enabled" )
		if ( !Compat.epvcWrapped or !enabled or !enabled:GetBool() ) then return nil end
		return epvcAdapter:GetBool()
	end

	local function Wrap()
		local radius, enabled = GetConVar( "proximity_radius" ), GetConVar( "proximity_enabled" )
		if ( !radius or !enabled or Compat.epvcWrapped ) then return end
		Compat.epvcWrapped = true
		local PLAYER = FindMetaTable( "Player" )
		local original = PLAYER.SetVoiceVolumeScale
		PLAYER.SetVoiceVolumeScale = function( talker, volume, ... )
			local me = LocalPlayer()
			if ( Compat.EpvcWalls() and PBS.Voice and PBS.Voice.WallsWanted() and PBS.Engine and PBS.Engine.Ready() and !PBS.Engine.UseVanilla()
				and IsValid( me ) and talker != me and me:Alive() and talker:Alive() ) then
				-- EPVC's own fall-off with distance, without its walls: PBS's, water, vehicles and your
				-- hearing after a blast go on top (cl_voice.lua).
				local distance = me:GetPos():Distance( talker:GetPos() )
				volume = math.Clamp( 1 - distance / math.max( 1, radius:GetFloat() ), 0, 1 )
			end
			return original( talker, volume, ... )
		end
	end
	hook.Add( "InitPostEntity", "pbs_compat_epvc", Wrap )
	timer.Simple( 0, Wrap )
end
