-- Client engine glue: starts the audio engine, feeds it the listener every frame, follows
-- GMod's volume, focus and pause state, and exposes a small playback API for the rest of
-- the addon (the test emitter in M2, intercepted sounds from M3).

local cv = {
	enable = CreateClientConVar( "pbs_enable", "1", true, false, "Use Physically Based Sound (needs the 64-bit client and the DLL).", 0, 1 ),
	volume = CreateClientConVar( "pbs_volume", "1", true, false, "PBS volume on top of the game volume.", 0, 2 ),
	doppler = CreateClientConVar( "pbs_doppler", "1", true, false, "Doppler amount (0 = off).", 0, 2 ),
	hrtf = CreateClientConVar( "pbs_hrtf", "1", true, false, "Headphone 3D audio (HRTF).", 0, 1 ),
	air = CreateClientConVar( "pbs_air_absorption", "1", true, false, "Far sounds lose their high frequencies.", 0, 1 ),
	speedOfSound = CreateClientConVar( "pbs_speed_of_sound", "0", true, false, "Delay sounds by distance / 343 m/s.", 0, 1 ),
	-- Distance model and loudness trim: "auto" uses the engine's built-in values, which were
	-- fitted to vanilla. A number overrides them.
	referenceMetres = CreateClientConVar( "pbs_reference_m", "auto", true, false, "Distance (m) up to which a level-75 sound plays at full volume (auto = fitted to vanilla)." ),
	levelCompression = CreateClientConVar( "pbs_level_compression", "auto", true, false, "How much a sound's level decides how far it carries, 0 to 1 (auto = fitted to vanilla)." ),
	rolloff = CreateClientConVar( "pbs_rolloff", "auto", true, false, "How fast sounds fade beyond the full-volume zone, 1 = -6 dB per doubling (auto = fitted to vanilla)." ),
	calibration = CreateClientConVar( "pbs_calibration_db", "auto", true, false, "Loudness trim in dB that matches PBS to vanilla (auto = measured value)." ),
	distanceScale = CreateClientConVar( "pbs_distance_scale", "1", true, false, "Make everything carry further (>1) or less far (<1).", 0.1, 10 ),
	ab = CreateClientConVar( "pbs_ab", "0", false, false, "A/B: 0 = PBS, 1 = vanilla (for comparing).", 0, 1 ),
	width = CreateClientConVar( "pbs_emphasis_side", "0", true, false, "Stronger left/right: a sound to the side gets quieter in the far ear (0 = natural, 1 = up to 9 dB).", 0, 1 ),
	gwater = CreateClientConVar( "pbs_compat_gwater2", "1", true, false, "With your head in GWater2's water, hear as under water.", 0, 1 ),
	vehicle = CreateClientConVar( "pbs_vehicle_muffle", "0.7", true, false, "Inside a closed vehicle, how much sound from outside is muffled (0 = none, 1 = strongest).", 0, 1 ),
	ringing = CreateClientConVar( "pbs_ear_ringing", "1", true, true, "Ear ringing after explosions, in PBS instead of the game's (0 = off, 1 = full).", 0, 1 ),
	recorded = CreateClientConVar( "pbs_reverb_recorded", "1", true, false, "Less PBS reverb on sounds that already have echo recorded into them, so the two don't stack.", 0, 1 ),
	height = CreateClientConVar( "pbs_emphasis_height", "0", true, false, "Stronger above/below: sounds above brighter, below duller (0 = natural, 1 = up to 6 dB).", 0, 1 ),
}
PBS.cvars = cv

-- Settings saved by earlier development builds held numbers that are now wrong (they were
-- the old defaults). Put them back on "auto" once.
local SETTINGS_VERSION = 2
local settingsVersion = CreateClientConVar( "pbs_settings_version", "0", true, false, "Internal: version of the saved PBS settings." )
if ( settingsVersion:GetInt() < SETTINGS_VERSION ) then
	for _, name in ipairs( { "pbs_reference_m", "pbs_level_compression", "pbs_rolloff", "pbs_calibration_db" } ) do
		RunConsoleCommand( name, "auto" )
	end
	RunConsoleCommand( "pbs_settings_version", tostring( SETTINGS_VERSION ) )
end

-- A number from an "auto" convar, or the engine default.
local function AutoNumber( cvar, default )
	local n = tonumber( cvar:GetString() )
	return n or default
end

local Engine = {}
PBS.Engine = Engine

function Engine.Ready()
	return PBS.engineReady == true and cv.enable:GetBool()
end

-- True when sounds should go through vanilla instead (A/B key, disabled, not loaded).
function Engine.UseVanilla()
	return !Engine.Ready() or cv.ab:GetBool()
end

local function PushSettings()
	if ( !PBS.module ) then return end
	local d = PBS.module.DefaultSettings()
	local defaultCalibrationDb = 20 * math.log10( d.calibrationGain )
	PBS.module.SetSettings( {
		dopplerAmount = cv.doppler:GetFloat(),
		hrtf = cv.hrtf:GetBool(),
		airAbsorption = cv.air:GetBool(),
		referenceMetres = AutoNumber( cv.referenceMetres, d.referenceMetres ),
		levelCompression = AutoNumber( cv.levelCompression, d.levelCompression ),
		rolloff = AutoNumber( cv.rolloff, d.rolloff ),
		distanceScale = cv.distanceScale:GetFloat(),
		calibrationGain = 10 ^ ( AutoNumber( cv.calibration, defaultCalibrationDb ) / 20 ),
		widthBoost = cv.width:GetFloat(),
		heightBoost = cv.height:GetFloat(),
	} )
end

for _, name in ipairs( { "pbs_doppler", "pbs_hrtf", "pbs_air_absorption", "pbs_reference_m", "pbs_level_compression", "pbs_rolloff", "pbs_distance_scale", "pbs_calibration_db",
	"pbs_emphasis_side", "pbs_emphasis_height" } ) do
	cvars.AddChangeCallback( name, PushSettings, "pbs_settings" )
end

function Engine.Start()
	if ( PBS.engineReady or !PBS.module or !cv.enable:GetBool() ) then return PBS.engineReady end
	local ok, err = PBS.module.Init()
	if ( !ok ) then
		PBS.engineError = err
		MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, "audio engine failed to start: ", tostring( err ), ". Normal game sound stays on.\n" )
		return false
	end
	PBS.engineReady = true
	PushSettings()
	MsgC( Color( 120, 220, 120 ), "[PBS] ", color_white, "audio engine running\n" )
	hook.Run( "PBS_EngineStarted" )
	return true
end

function Engine.Stop()
	if ( PBS.module and PBS.engineReady ) then PBS.module.Shutdown() end
	PBS.engineReady = false
	PBS.Sounds.Reset()
	hook.Run( "PBS_EngineStopped" )
end

cvars.AddChangeCallback( "pbs_enable", function( _, _, new )
	if ( tonumber( new ) == 1 ) then Engine.Start() else Engine.Stop() end
end, "pbs_engine" )

hook.Add( "InitPostEntity", "pbs_engine", function()
	timer.Simple( 0, function() if ( PBS.module ) then Engine.Start() end end )
end )

hook.Add( "ShutDown", "pbs_engine", Engine.Stop )

--
-- Listener: the actual view (so third person, vehicles and camera tools work), with a
-- velocity estimate from the view's movement for doppler.
--
local lastOrigin, lastTime
local smoothedVelocity = Vector()

hook.Add( "RenderScene", "pbs_listener", function( origin, angles )
	if ( !PBS.engineReady ) then return end
	local now = SysTime()
	if ( lastOrigin and lastTime and now > lastTime ) then
		local v = ( origin - lastOrigin ) / ( now - lastTime )
		-- Teleports and respawns would read as huge velocities; ignore those.
		if ( v:LengthSqr() > 4000 * 4000 ) then v = Vector() end
		smoothedVelocity = LerpVector( 0.25, smoothedVelocity, v )
	end
	lastOrigin, lastTime = origin, now

	local f, u = angles:Forward(), angles:Up()
	local vel = smoothedVelocity
	PBS.module.SetListener( origin.x, origin.y, origin.z, f.x, f.y, f.z, u.x, u.y, u.z, vel.x, vel.y, vel.z )
end )

--
-- Volume, focus and pause.
--
local volumeCvar = GetConVar( "volume" )
local muteUnfocused = GetConVar( "snd_mute_losefocus" )
local lastGain, lastPaused, nextDeviceCheck = -1, nil, 0

hook.Add( "Think", "pbs_engine_state", function()
	if ( !PBS.engineReady ) then return end

	local gain = ( volumeCvar and volumeCvar:GetFloat() or 1 ) * cv.volume:GetFloat()
	if ( muteUnfocused and muteUnfocused:GetBool() and !system.HasFocus() ) then gain = 0 end
	if ( cv.ab:GetBool() ) then gain = 0 end   -- A/B on vanilla: PBS silent
	if ( gain != lastGain ) then
		PBS.module.SetSettings( { masterGain = gain } )
		lastGain = gain
	end

	-- GWater2's water (compatibility, plan A18): it isn't map water, so PBS asks GWater2 whether
	-- your head is in its fluid (enough particles within two particle spacings of your eyes).
	if ( PBS.module.SetSubmerged and SysTime() > ( Engine.nextWaterCheck or 0 ) ) then
		Engine.nextWaterCheck = SysTime() + 0.1
		local submerged = Engine.InGWater( EyePos() )
		if ( submerged != Engine.submerged ) then
			Engine.submerged = submerged
			PBS.module.SetSubmerged( submerged )
		end
	end

	-- Closed vehicles.
	local cabin = Engine.CabinMuffle( LocalPlayer() )
	if ( cabin != Engine.cabin ) then
		Engine.cabin = cabin
		PBS.module.SetSettings( { cabinMuffle = cabin } )
	end

	-- Singleplayer pauses while the menu is open; multiplayer never pauses.
	local paused = game.SinglePlayer() and gui.IsGameUIVisible()
	if ( paused != lastPaused ) then
		PBS.module.SetPaused( paused )
		lastPaused = paused
	end

	-- Recover a lost output device (unplugged headset, driver reset).
	if ( SysTime() > nextDeviceCheck ) then
		nextDeviceCheck = SysTime() + 2
		local stats = PBS.module.Stats()
		if ( !stats.deviceRunning ) then
			local ok = PBS.module.RestartDevice()
			MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, "audio device restarted: ", tostring( ok ), "\n" )
		end
	end
end )

--
-- Playback API.
--

-- How a physics impact sounds from what hit and how hard (test drop 5 feedback): heavy objects
-- get more low end, metal more highs ("sharper"), and hard, heavy and metal hits feed the
-- reverb more, so their tail is heard longer. Returns low shelf dB, high shelf dB, reverb
-- send and a volume factor.
function Engine.ImpactTone( wave, level, mass )
	local heavy = math.Clamp( math.log10( math.max( mass, 1 ) / 10 ) / math.log10( 25 ), 0, 1 )   -- 10 kg -> 0, 250 kg -> 1
	local hard = math.Clamp( ( level - 80 ) / 20, 0, 1 )                                          -- level 80 -> 0, 100 -> 1
	local metal = string.find( string.lower( wave ), "/metal/", 1, true ) != nil
	local lowDb = 7 * heavy
	local highDb = metal and ( 3 + 2 * hard ) or 1.5 * hard
	local sendDb = 3 * hard + 3 * heavy + ( metal and 3 or 0 )
	local gainDb = 3 * hard + ( metal and 2 or 0 )
	return lowDb, highDb, 10 ^ ( sendDb / 20 ), 10 ^ ( gainDb / 20 )
end

-- Closed vehicles muffle what's outside them (plan A10). Seats and open vehicles (the HL2
-- buggy and airboat, bikes, quads, boats) don't, and neither does a camera outside the vehicle
-- (third person). Which vehicles count as closed is a guess from their class and model names,
-- to be checked in play; pbs_vehicle_muffle sets how strong it is.
local OPEN_WORDS = { "buggy", "airboat", "jalopy", "prisoner_pod", "chair", "seat", "bike", "quad", "atv", "jetski", "boat", "bicycle", "motor" }
function Engine.CabinMuffle( ply )
	if ( !IsValid( ply ) or !ply:InVehicle() or ply:ShouldDrawLocalPlayer() ) then return 0 end
	local seat = ply:GetVehicle()
	if ( !IsValid( seat ) ) then return 0 end
	local car = IsValid( seat:GetParent() ) and seat:GetParent() or seat   -- simfphys, LVS, Glide: a seat on the car
	if ( car == seat and seat:GetClass() == "prop_vehicle_prisoner_pod" ) then return 0 end   -- a plain seat
	local text = string.lower( car:GetClass() .. " " .. ( car:GetModel() or "" ) )
	for _, word in ipairs( OPEN_WORDS ) do
		if ( string.find( text, word, 1, true ) ) then return 0 end
	end
	return cv.vehicle:GetFloat()
end

function Engine.InGWater( eye )
	local g = gwater2
	if ( !cv.gwater:GetBool() or !istable( g ) or !g.solver ) then return false end
	local ok, n = pcall( function()
		if ( g.solver:GetActiveParticles() <= 0 ) then return 0 end
		return g.solver:GetParticlesInRadius( eye, g.solver:GetParameter( "fluid_rest_distance" ) * 2 )
	end )
	return ok and isnumber( n ) and n >= 12
end

-- Sounds of the vehicle you sit in (its engine, horn, other seats) are inside the cabin.
function Engine.PartOfMyVehicle( ent )
	if ( !IsValid( ent ) ) then return false end
	local ply = LocalPlayer()
	if ( !IsValid( ply ) or !ply:InVehicle() ) then return false end
	local seat = ply:GetVehicle()
	local car = IsValid( seat ) and IsValid( seat:GetParent() ) and seat:GetParent() or seat
	return ent == seat or ent == car or ent:GetParent() == car or ent:GetParent() == seat or ( ent:IsPlayer() and ent:InVehicle() and IsValid( ent:GetVehicle() ) and ent:GetVehicle():GetParent() == car )
end

-- Reverb recorded into the file (many weapon sounds carry their own room or distant echo):
-- PBS's reverb backs off, up to 16 dB, so the two don't stack (test drop 5 feedback). Not for
-- impacts (a metal object ringing is the object) or speech (a short voice line can read like a
-- decay). In-game survey of 572 weapon sound files: 110 read as clearly wet (drop6_1).
local function RecordedReverbFactor( path, opts )
	if ( !cv.recorded:GetBool() or opts.impactMass or opts.chan == CHAN_VOICE or opts.chan == CHAN_VOICE2 ) then return 1 end
	local lower = string.lower( path )
	if ( string.find( lower, "^vo/" ) or string.find( lower, "^physics/" ) ) then return 1 end
	local b = PBS.Sounds.Baked( path ) or 0
	return 1 - 0.85 * math.Clamp( ( b - 0.2 ) / 0.6, 0, 1 )
end

-- Play a Source sound name (soundscript or path, with sound characters) at a position.
-- Returns a voice handle, or nil if the sound isn't loaded yet (caller falls back).
-- Returns a handle, or nil and why: "busy" means every voice is louder than this sound, so
-- it is dropped (as Source drops it when its channels are full); anything else means PBS
-- can't play it yet and vanilla should.
function Engine.Play( name, pos, vel, opts )
	if ( !Engine.Ready() ) then return nil, "notready" end
	opts = opts or {}
	local wave, level, pitch, volume = PBS.Sounds.Resolve( name, opts.level or 75, opts.pitch or 100, opts.volume or 1 )
	if ( !isstring( wave ) ) then return nil, "noname" end
	local path, flags = PBS.Sounds.Parse( wave )
	local id = PBS.Sounds.Get( path, true )
	if ( !id ) then return nil, "notloaded" end

	vel = vel or vector_origin
	local cabinExempt = Engine.PartOfMyVehicle( opts.ent )
	local lowDb, highDb, send = 0, 0, 1
	if ( opts.impactMass ) then
		local gain
		lowDb, highDb, send, gain = Engine.ImpactTone( wave, level, opts.impactMass )
		volume = math.min( 2, volume * gain )
	end
	send = send * RecordedReverbFactor( path, opts )
	local attach = opts.attach   -- an offset from the listener (world axes), or nil
	local handle, result = PBS.module.Play( id, pos.x, pos.y, pos.z, vel.x, vel.y, vel.z,
		volume, pitch / 100, level, flags, opts.loop == true, cv.speedOfSound:GetBool() and !attach, lowDb, highDb, send, cabinExempt,
		attach != nil, attach and attach.x or 0, attach and attach.y or 0, attach and attach.z or 0 )
	if ( handle == 0 ) then return nil, result or "notloaded" end
	return handle
end

function Engine.Update( handle, pos, vel, volume, pitch )
	if ( !handle or !PBS.engineReady ) then return end
	vel = vel or vector_origin
	PBS.module.Update( handle, pos.x, pos.y, pos.z, vel.x, vel.y, vel.z, volume or 1, ( pitch or 100 ) / 100 )
end

function Engine.Stop( handle, fade )
	if ( handle and PBS.engineReady ) then PBS.module.Stop( handle, fade or 0.05 ) end
end

-- Whether a sound loops (its file has loop points), decoding it now if it's small enough:
-- true, false, or nil when that isn't known yet.
function Engine.LoopsNow( name )
	if ( !PBS.module ) then return nil end
	local wave = PBS.Sounds.Resolve( name, 75, 100, 1 )
	if ( !isstring( wave ) ) then return nil end
	local id = PBS.Sounds.Get( ( PBS.Sounds.Parse( wave ) ), true )
	if ( !id ) then return nil end
	local info = PBS.module.SoundInfo( id )
	if ( !info ) then return nil end
	return info.loops == true
end

-- Preload so the first play isn't a miss (every wave a soundscript can pick).
function Engine.Preload( name )
	for _, wave in ipairs( PBS.Sounds.Waves( name ) ) do
		if ( isstring( wave ) ) then PBS.Sounds.Get( ( PBS.Sounds.Parse( wave ) ) ) end
	end
end

-- Length and loop information of a loaded sound (nil until it is decoded).
function Engine.Info( name )
	if ( !PBS.module ) then return nil end
	local id = PBS.Sounds.Get( ( PBS.Sounds.Parse( name ) ) )
	return id and PBS.module.SoundInfo( id ) or nil
end

-- What the local player holds: themselves, their weapons, view models and hands. Things they
-- own but let go of (a thrown grenade, a rocket, a placed SLAM) are not held: those were
-- placed at the player's head too, so a grenade's beep sounded right next to them.
local function Held( ent, ply )
	if ( ent == ply ) then return true end
	if ( ent:GetOwner() != ply ) then return false end
	if ( ent:IsWeapon() or ent == ply:GetHands() ) then return true end
	for i = 0, 2 do
		if ( ent == ply:GetViewModel( i ) ) then return true end
	end
	return false
end

-- Where a sound attached to `ent` should come from, and whether it is attached to the listener.
-- Sounds of what the local player holds are attached in first person: centred, following the
-- listener on the audio thread (placed at the eyes from here, they trailed a moving listener by
-- a frame and swung to the side you move to; test drop 7).
function Engine.SourcePosition( ent, fallback, channel )
	if ( !IsValid( ent ) ) then return fallback end
	-- Voice comes from the mouth, as in the Source SDK (C_BaseFlex::GetSoundSpatialization).
	if ( channel == CHAN_VOICE or channel == CHAN_VOICE2 ) then
		local id = ent:LookupAttachment( "mouth" )
		local att = id and id > 0 and ent:GetAttachment( id )
		if ( att ) then return att.Pos end
	end
	local ply = LocalPlayer()
	if ( IsValid( ply ) and Held( ent, ply ) and !ply:ShouldDrawLocalPlayer() ) then
		return ply:EyePos(), true
	end
	return ent:GetPos(), false
end

-- Explosion ear ringing (plan A12): the server sends it instead of the game's DSP effect.
net.Receive( "pbs_ring", function()
	local intensity = net.ReadFloat()
	if ( PBS.engineReady and cv.ringing:GetFloat() > 0 ) then PBS.module.EarRing( intensity * cv.ringing:GetFloat() ) end
end )
