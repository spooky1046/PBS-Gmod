-- Client engine glue: starts the audio engine, feeds it the listener every frame, follows
-- GMod's volume, focus and pause state, and exposes a small playback API for the rest of
-- the addon (the test emitter in M2, intercepted sounds from M3).

local cv = {
	enable = CreateClientConVar( "pbs_enable", "1", true, false, "Use Physically Based Sound (needs the 64-bit client and the DLL).", 0, 1 ),
	volume = CreateClientConVar( "pbs_volume", "1", true, false, "PBS volume on top of the game volume.", 0, 2 ),
	doppler = CreateClientConVar( "pbs_doppler", "1", true, false, "Doppler amount (0 = off).", 0, 2 ),
	hrtf = CreateClientConVar( "pbs_hrtf", "1", true, false, "Headphone 3D audio (HRTF).", 0, 1 ),
	air = CreateClientConVar( "pbs_air_absorption", "1", true, false, "Far sounds lose their high frequencies.", 0, 1 ),
	speedOfSound = CreateClientConVar( "pbs_speed_of_sound", "1", true, false, "Sound arrives after distance / 343 m/s: 0 = off, 1 = loud sounds further than 20 m (gunfire, explosions), 2 = every sound.", 0, 2 ),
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
	loudReverb = CreateClientConVar( "pbs_reverb_loud", "0.6", true, false, "Reverb of very loud sounds (explosions, gunshots), relative to the rest: 1 = the same, less = drier.", 0, 1 ),
	recorded = CreateClientConVar( "pbs_reverb_recorded", "1", true, false, "Less PBS reverb on sounds that already have echo recorded into them, so the two don't stack.", 0, 1 ),
	height = CreateClientConVar( "pbs_emphasis_height", "0", true, false, "Stronger above/below: sounds above brighter, below duller (0 = natural, 1 = up to 6 dB).", 0, 1 ),
	-- Round 8: real-life effects.
	blastBass = CreateClientConVar( "pbs_blast_bass", "6", true, false, "Extra bass on explosions, in dB.", 0, 12 ),
	thump = CreateClientConVar( "pbs_blast_thump", "1", true, false, "The pressure wave of an explosion: a low thump with the bang (0 = off, 1 = full).", 0, 1 ),
	deafness = CreateClientConVar( "pbs_deafness", "1", true, false, "A blast close by leaves you briefly half deaf, without the ringing tone and without damage (0 = off, 1 = full).", 0, 1 ),
	wind = CreateClientConVar( "pbs_wind", "1", true, false, "Air rushing past your ears when you move fast: falling, open vehicles, noclip (0 = off, 1 = full).", 0, 1 ),
	bodyBlock = CreateClientConVar( "pbs_body_block", "1", true, false, "People and NPCs between you and a sound take a little of its treble (0 = off, 1 = full).", 0, 1 ),
	ground = CreateClientConVar( "pbs_ground_effect", "1", true, false, "Over grass, dirt, sand and snow, far sounds lose some middle tones to the ground's reflection (0 = off, 1 = full).", 0, 1 ),
	muzzle = CreateClientConVar( "pbs_muzzle", "1", true, false, "Guns are louder and brighter in front of the barrel than behind the shooter; their echo is the same all round (0 = off, 1 = full).", 0, 1 ),
	otherRooms = CreateClientConVar( "pbs_other_rooms", "1", true, false, "Sound from other rooms, through doorways and down hallways (0 = none, 1 = default, up to 3).", 0, 3 ),
	-- beta10: the first bounce off the walls (module/src/acoustics/early_reflections.h).
	early = CreateClientConVar( "pbs_early", "1", true, false, "The first bounce of a sound off the walls round you, each from its own side (needs a sound map): 0 = off, 1 = sounds within 12 m, 2 = every sound.", 0, 2 ),
	earlyLevel = CreateClientConVar( "pbs_early_level", "1", true, false, "How loud the first bounces off the walls are (1 = as the walls reflect them).", 0, 3 ),
	-- beta13: walls and floors give off the sound of the room behind them (module/src/acoustics/wall_sound.h).
	walls = CreateClientConVar( "pbs_wall_sound", "1", true, false, "Walls and floors carry sound (needs a sound map): noise next door is heard from the wall, steps and drops upstairs thump through the ceiling. 0 = off, 1 = as worked out, up to 3.", 0, 3 ),
	-- beta15: walls take from speech and steps what real ones do (module/src/acoustics/occlusion.h, WallPasses).
	wallsBlock = CreateClientConVar( "pbs_walls_block", "1", true, false, "Walls block speech, steps and other quiet sounds like real walls (needs a sound map and pbs_wall_sound). Guns and explosions come through as before. 0 = off.", 0, 1 ),
	farCorners = CreateClientConVar( "pbs_far_corners", "1", true, false, "Out in the open, buildings and hills between you and a sound block it (needs a sound map). Doors and corners indoors stay as they are. 0 = off.", 0, 1 ),
	-- beta15: how far away a gun sounds, and the room round far sounds (module/src/engine/distance.h).
	fullDistance = CreateClientConVar( "pbs_distance_full", "1", true, false, "Guns, explosions and other very loud sounds get quieter with distance: 0 = hardly, like the normal game, 1 = half as much as in reality, 2 = as much as in reality (from 6 m on).", 0, 2 ),
	farRoom = CreateClientConVar( "pbs_far_room", "0.5", true, false, "Far sounds in a room that rings: how much you hear the room instead of the sound itself (needs a sound map). 0 = off, 0.5 = half as much as in reality, 1 = as in reality.", 0, 1 ),
}
PBS.cvars = cv

-- pbs_reverb_level 1 is 3 dB under the physical level since test drop 5 ("the echo might be
-- a bit much"); the settings window's reverb strength goes from there.
PBS.REVERB_TRIM = 0.7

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
Engine.recentLoud = {}   -- the last 8 loud sounds (gunfire, explosions), for pbs_why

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
		bodyBlock = cv.bodyBlock:GetFloat(),
		otherRooms = cv.otherRooms:GetFloat(),
		-- They follow the reverb's strength in the module, without its trim: they are single echoes
		-- as loud as the wall gives them back.
		earlyLevel = cv.early:GetInt() > 0 and cv.earlyLevel:GetFloat() / PBS.REVERB_TRIM or 0,
		wallSound = cv.walls:GetFloat(),
		fullDistance = cv.fullDistance:GetFloat(),
		farRoom = cv.farRoom:GetFloat(),
	} )
end

for _, name in ipairs( { "pbs_doppler", "pbs_hrtf", "pbs_air_absorption", "pbs_reference_m", "pbs_level_compression", "pbs_rolloff", "pbs_distance_scale", "pbs_calibration_db",
	"pbs_emphasis_side", "pbs_emphasis_height", "pbs_body_block", "pbs_other_rooms", "pbs_early", "pbs_early_level", "pbs_wall_sound",
	"pbs_distance_full", "pbs_far_room" } ) do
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

-- The time as the sounds have it: it stands still while singleplayer is paused.
local pausedAt, pausedFor, lastPaused = nil, 0, nil
local lastGain = -1
function Engine.Now() return ( pausedAt or SysTime() ) - pausedFor end

-- Shuts the audio engine down (PBS switched off). Not Engine.Stop, which stops one sound: in 0.7
-- both had that name, the second replaced the first, and switching PBS off never stopped the
-- engine (found by the perf test, 2026-10-18).
function Engine.Shutdown()
	if ( PBS.module and PBS.engineReady ) then PBS.module.Shutdown() end
	PBS.engineReady = false
	Engine.submerged, Engine.cabin, Engine.filter = nil, nil, nil   -- a new engine is told anew
	if ( pausedAt ) then pausedAt, pausedFor = nil, pausedFor + SysTime() - pausedAt end   -- the clock goes on
	lastPaused, lastGain = nil, -1
	PBS.Sounds.Reset()
	hook.Run( "PBS_EngineStopped" )
end

cvars.AddChangeCallback( "pbs_enable", function( _, _, new )
	if ( tonumber( new ) == 1 ) then Engine.Start() else Engine.Shutdown() end
end, "pbs_engine" )

hook.Add( "InitPostEntity", "pbs_engine", function()
	timer.Simple( 0, function() if ( PBS.module ) then Engine.Start() end end )
end )

hook.Add( "ShutDown", "pbs_engine", Engine.Shutdown )

--
-- Listener: the actual view (so third person, vehicles and camera tools work), with a
-- velocity estimate from the view's movement for doppler.
--
-- Plain numbers throughout: this runs every frame, and vector maths makes Lua garbage.
local lastX, lastY, lastZ, lastTime
local velX, velY, velZ = 0, 0, 0

PBS.Hook( "RenderScene", "pbs_listener", function( origin, angles )
	if ( !PBS.engineReady ) then return end
	local now = SysTime()
	local ox, oy, oz = origin.x, origin.y, origin.z
	if ( lastTime and now > lastTime ) then
		local dt = now - lastTime
		local nx, ny, nz = ( ox - lastX ) / dt, ( oy - lastY ) / dt, ( oz - lastZ ) / dt
		-- Teleports and respawns would read as huge velocities; ignore those.
		if ( nx * nx + ny * ny + nz * nz > 4000 * 4000 ) then nx, ny, nz = 0, 0, 0 end
		velX, velY, velZ = velX + ( nx - velX ) * 0.25, velY + ( ny - velY ) * 0.25, velZ + ( nz - velZ ) * 0.25
	end
	lastX, lastY, lastZ, lastTime = ox, oy, oz, now

	Engine.listenerPos, Engine.listenerSpeed = origin, math.sqrt( velX * velX + velY * velY + velZ * velZ )
	-- Forward and up from the angles (Source's AngleVectors).
	local p, y, r = math.rad( angles.p ), math.rad( angles.y ), math.rad( angles.r )
	local sp, cp, sy, cy, sr, cr = math.sin( p ), math.cos( p ), math.sin( y ), math.cos( y ), math.sin( r ), math.cos( r )
	PBS.module.SetListener( ox, oy, oz, cp * cy, cp * sy, -sp, cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp, velX, velY, velZ )
end )

--
-- Volume, focus and pause.
--
local volumeCvar = GetConVar( "volume" )
local muteUnfocused = GetConVar( "snd_mute_losefocus" )
local nextDeviceCheck = 0

PBS.Hook( "Think", "pbs_engine_state", function()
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
		-- Your head under water: the game's own reckoning (any water, brush entities included),
		-- or GWater2's fluid.
		local eye = EyePos()
		local submerged = bit.band( util.PointContents( eye ), CONTENTS_WATER ) != 0 or Engine.InGWater( eye )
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

	-- A filter over everything, as the game's own (sh_compat.lua). Every frame: a camcorder's
	-- microphone overloads for a twentieth of a second.
	local filter = PBS.Compat and PBS.Compat.PlayerFilter()
	if ( filter and filter != Engine.filter ) then
		Engine.filter = filter
		PBS.module.SetSettings( { toneLowCut = filter[ 1 ], toneHighCut = filter[ 2 ], toneDrive = filter[ 3 ] } )
	end

	-- Wind in your ears when you move fast: from 450 units/s (a sprint is 400) up to full at
	-- 2000 (a long fall, a fast car). Not under water or in a closed vehicle.
	local wind = 0
	if ( cv.wind:GetFloat() > 0 and !Engine.submerged and ( Engine.cabin or 0 ) < 0.3 ) then
		wind = math.Clamp( ( ( Engine.listenerSpeed or 0 ) - 450 ) / 1550, 0, 1 ) * cv.wind:GetFloat()
	end
	if ( math.abs( wind - ( Engine.wind or 0 ) ) > 0.01 or ( wind == 0 and ( Engine.wind or 0 ) != 0 ) ) then
		Engine.wind = wind
		PBS.module.SetSettings( { wind = wind } )
	end

	Engine.UpdateBodies()

	-- Singleplayer pauses while the menu is open; multiplayer never pauses.
	local paused = game.SinglePlayer() and gui.IsGameUIVisible()
	if ( paused != lastPaused ) then
		PBS.module.SetPaused( paused )
		lastPaused = paused
		if ( paused ) then pausedAt = SysTime()
		elseif ( pausedAt ) then pausedAt, pausedFor = nil, pausedFor + SysTime() - pausedAt end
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
-- With a sound map (round 11) it goes the other way round: the room's reverb gets the full send
-- and the file's own tail is shortened instead, up to 18 dB, as far as the room rings (the module
-- works that out per room, so outdoors the file keeps its echo). Before, a gun indoors lost about
-- 24 dB of room reverb and its echo ended with the file. Returns the send factor and that gate.
local function RecordedReverb( path, opts )
	if ( !cv.recorded:GetBool() or opts.impactMass or opts.chan == CHAN_VOICE or opts.chan == CHAN_VOICE2 ) then return 1, 0 end
	local lower = string.lower( path )
	if ( string.find( lower, "^vo/" ) or string.find( lower, "^physics/" ) ) then return 1, 0 end
	local wet = math.Clamp( ( ( PBS.Sounds.Baked( path ) or 0 ) - 0.2 ) / 0.6, 0, 1 )
	if ( PBS.SoundMap and PBS.SoundMap.regions ) then return 1, 18 * wet end
	return 1 - 0.85 * wet, 0
end

-- Where PBS hears from (the view, set every frame).
function Engine.ListenerPos()
	return Engine.listenerPos or EyePos()
end

-- Muzzle directivity: a gun is louder in front of its barrel than behind the shooter (measured
-- muzzle blasts: 15 to 20 dB straight behind a rifle, more in the treble; here 10 dB, or a gun that
-- points away is lost behind a house). Returns a volume factor, a treble change in dB and what the
-- rooms and the far echo get on top, for a weapon sound from `ent` heard at `listener`: they hear it
-- from every side, so they get as much of it whichever way it points (docs/BETA14_PLAN.md, E).
function Engine.Muzzle( ent, listener )
	local k = cv.muzzle:GetFloat()
	if ( k <= 0 or !IsValid( ent ) ) then return 1, 0, 1 end
	local shooter = ent:IsWeapon() and ent:GetOwner() or ent
	if ( !IsValid( shooter ) or shooter == LocalPlayer() or !( shooter:IsPlayer() or shooter:IsNPC() ) ) then return 1, 0, 1 end
	local aim = isfunction( shooter.GetAimVector ) and shooter:GetAimVector() or shooter:GetForward()
	local to = listener - shooter:EyePos()
	if ( to:LengthSqr() < 1 ) then return 1, 0, 1 end
	local behind = ( 1 - aim:Dot( to:GetNormalized() ) ) / 2   -- 0 in front .. 1 straight behind
	local gain = 10 ^ ( -10 * behind * k / 20 )
	return gain, -6 * behind * k, 1 / gain
end

-- Ground effect: over soft ground the reflection off the ground cancels the middle tones of a
-- far sound, more when the sound and you are low (outdoor acoustics: a dip of 10 to 20 dB
-- around a few hundred Hz over grass). Hard ground reflects in step and is left alone. One trace,
-- when the sound starts. Returns the dip in dB (<= 0).
local SOFT = { [ MAT_GRASS ] = 1, [ MAT_DIRT ] = 1, [ MAT_SNOW ] = 1, [ MAT_FOLIAGE ] = 1, [ MAT_SAND ] = 0.8, [ MAT_SLOSH ] = 0.5 }
function Engine.GroundDip( pos, listener )
	local k = cv.ground:GetFloat()
	if ( k <= 0 ) then return 0 end
	local d = pos:Distance( listener )
	if ( d < 600 ) then return 0 end
	local mid = ( pos + listener ) * 0.5
	local tr = util.TraceLine( { start = mid, endpos = mid - Vector( 0, 0, 400 ), mask = MASK_SOLID_BRUSHONLY } )
	if ( !tr.Hit or tr.StartSolid or tr.HitSky ) then return 0 end
	local soft = SOFT[ tr.MatType ] or 0
	if ( soft <= 0 ) then return 0 end
	local low = math.Clamp( 1 - ( math.max( 0, pos.z - tr.HitPos.z ) + math.max( 0, listener.z - tr.HitPos.z ) ) / 600, 0, 1 )
	local far = math.Clamp( ( d - 600 ) / 2000, 0, 1 )
	return -12 * soft * low * far * k
end

-- People and NPCs near you, for the engine's body blocking: up to 24 nearest, ten times a second.
local nextBodies, hadBodies = 0, false
function Engine.UpdateBodies()
	if ( SysTime() < nextBodies or !PBS.module.SetBodies ) then return end
	nextBodies = SysTime() + 0.1
	if ( cv.bodyBlock:GetFloat() <= 0 ) then
		if ( hadBodies ) then PBS.module.SetBodies( {} ) hadBodies = false end
		return
	end
	local me, from = LocalPlayer(), Engine.ListenerPos()
	local near = {}
	for _, ent in ipairs( ents.FindInSphere( from, 2500 ) ) do
		if ( ent != me and !ent:GetNoDraw() and ( ( ent:IsPlayer() and ent:Alive() ) or ent:IsNPC() or ent:IsNextBot() ) ) then
			near[ #near + 1 ] = { ent = ent, d = ent:GetPos():DistToSqr( from ) }
		end
	end
	table.sort( near, function( a, b ) return a.d < b.d end )
	local flat = {}
	for i = 1, math.min( 24, #near ) do
		local ent = near[ i ].ent
		local p, mins, maxs = ent:GetPos(), ent:OBBMins(), ent:OBBMaxs()
		local radius = math.Clamp( math.min( maxs.x - mins.x, maxs.y - mins.y ) * 0.4, 6, 40 )
		local n = #flat
		flat[ n + 1 ], flat[ n + 2 ], flat[ n + 3 ] = p.x, p.y, p.z + mins.z + radius
		flat[ n + 4 ], flat[ n + 5 ], flat[ n + 6 ] = p.x, p.y, p.z + math.max( mins.z + radius, maxs.z - radius )
		flat[ n + 7 ] = radius
	end
	if ( #flat > 0 or hadBodies ) then PBS.module.SetBodies( flat ) end
	hadBodies = #flat > 0
end

-- An explosion went off at `pos` (cl_relay.lua): the pressure wave's thump with it, and if it
-- was close and not behind walls, a moment of deafness (no tone; real damage still brings the
-- ringing, sv_ringing.lua). Several sounds of one explosion count once.
local thumpId, lastBlast = nil, nil
hook.Add( "PBS_EngineStarted", "pbs_blast", function() thumpId = nil end )
function Engine.Blast( pos, level, arrived )   -- arrived: its addon already waited for it to get here
	if ( !Engine.Ready() or Engine.UseVanilla() ) then return end
	if ( lastBlast and SysTime() - lastBlast.t < 0.3 and lastBlast.pos:DistToSqr( pos ) < 200 * 200 ) then return end
	lastBlast = { t = SysTime(), pos = pos }
	level = level or 140
	local listener = Engine.ListenerPos()
	local thump = cv.thump:GetFloat()
	if ( thump > 0 and PBS.module.MadeSound ) then
		thumpId = thumpId or PBS.module.MadeSound( "thump" ) or 0
		if ( thumpId != 0 ) then
			local delayed = !arrived and cv.speedOfSound:GetInt() > 0 and pos:DistToSqr( listener ) > 1000 * 1000
			local inWater = bit.band( util.PointContents( pos ), CONTENTS_WATER ) != 0
			PBS.module.Play( thumpId, pos.x, pos.y, pos.z, 0, 0, 0, 0.9 * thump, math.Rand( 0.9, 1.1 ), level, 0, false, delayed,
				0, 0, 0.4, false, false, 0, 0, 0, inWater, 0 )
		end
	end
	local deaf = cv.deafness:GetFloat()
	if ( deaf > 0 ) then
		local near = math.Clamp( 1 - ( pos:Distance( listener ) - 100 ) / 700, 0, 1 )
		local loud = math.Clamp( ( level - 110 ) / 30, 0, 1 )
		if ( near > 0 and loud > 0 ) then
			-- How much of it reaches you: the map's own estimate (walls, corners), else one line.
			local through = 1
			if ( PBS.module.HearThrough and PBS.Map and PBS.Map.state.phase == "active" ) then
				through = PBS.module.HearThrough( listener.x, listener.y, listener.z, pos.x, pos.y, pos.z, level ) or 1
			elseif ( util.TraceLine( { start = listener, endpos = pos, mask = MASK_SOLID_BRUSHONLY } ).Hit ) then
				through = 0.3
			end
			local intensity = 0.6 * near * near * loud * math.Clamp( through, 0, 1 ) * deaf
			if ( intensity > 0.05 and PBS.Deafness ) then PBS.Deafness.Close( intensity ) end
		end
	end
end

-- Play a Source sound name (soundscript or path, with sound characters) at a position.
-- Returns a voice handle, or nil if the sound isn't loaded yet (caller falls back).
-- Returns a handle, or nil and why: "busy" means every voice is louder than this sound, so
-- it is dropped (as Source drops it when its channels are full); anything else means PBS
-- can't play it yet and vanilla should. With a handle, third: what the volume asked for was times'd by
-- (a gun heard from behind, a heavy impact), to be kept in later updates.
function Engine.Play( name, pos, vel, opts )
	if ( !Engine.Ready() ) then return nil, "notready" end
	opts = opts or {}
	local wave, level, pitch, volume = PBS.Sounds.Resolve( name, opts.level or 75, opts.pitch or 100, opts.volume or 1 )
	if ( !isstring( wave ) ) then return nil, "noname" end
	-- The game caps a sound's volume at 1; addons pass more (round 10: a chainsaw played its saw
	-- with PlayEx( 100, 50 ), and PBS played it 40 dB too loud).
	-- mostVolume: a source whose own volumes go over 1 (cl_glide.lua).
	volume = math.Clamp( tonumber( volume ) or 1, 0, opts.mostVolume or 1 )
	local path, flags = PBS.Sounds.Parse( wave )
	local id = PBS.Sounds.Get( path, true )
	if ( !id ) then return nil, "notloaded" end

	vel = vel or vector_origin
	local cabinExempt = Engine.PartOfMyVehicle( opts.ent )
	local lowDb, highDb, send = 0, 0, 1
	local made = 1
	if ( opts.impactMass ) then
		local gain
		lowDb, highDb, send, gain = Engine.ImpactTone( wave, level, opts.impactMass )
		volume, made = math.min( 2, volume * gain ), gain
	end
	local recordedSend, tailGateDb = RecordedReverb( path, opts )
	send = send * recordedSend
	-- Very loud sounds fill a room less than their level says (round 8: explosions indoors had too
	-- much echo): from level 100 down to pbs_reverb_loud at 140.
	if ( level > 100 ) then send = send * ( 1 - ( 1 - cv.loudReverb:GetFloat() ) * math.Clamp( ( level - 100 ) / 40, 0, 1 ) ) end
	-- In water by the game's own reckoning (water brush entities included).
	local inWater = bit.band( util.PointContents( pos ), CONTENTS_WATER ) != 0
	local attach = opts.attach   -- an offset from the listener (world axes), or nil
	-- Explosions: more bass (round 8: they lacked weight).
	if ( opts.blast ) then lowDb = lowDb + cv.blastBass:GetFloat() end
	local listener = Engine.ListenerPos()
	local dip, roomSend, directHighDb = 0, 1, 0
	if ( !attach ) then
		-- A gun heard from behind the shooter is quieter and duller than from in front. Not one that loops
		-- (a minigun): the shooter turns while it goes on.
		if ( opts.chan == CHAN_WEAPON and level >= 100 and !opts.loop and ( opts.once or !( PBS.module.SoundInfo( id ) or {} ).loops ) ) then
			local gain
			gain, directHighDb, roomSend = Engine.Muzzle( opts.ent, listener )
			volume, made = volume * gain, made * gain
		end
		dip = Engine.GroundDip( pos, listener )
	end
	-- Speed of sound: for loud sounds further than 20 m (1000 units), or for every sound.
	local mode = cv.speedOfSound:GetInt()
	local delayed = !attach and !opts.arrived and ( mode >= 2 or ( mode == 1 and level >= 100 and pos:DistToSqr( listener ) > 1000 * 1000 ) )
	if ( opts.ownDoppler ) then flags = bit.bor( flags, 64 ) end   -- SOUND_OWNDOPPLER: its addon bends the pitch
	if ( opts.impactMass or Engine.IsContact( path ) ) then flags = bit.bor( flags, 128 ) end   -- SOUND_CONTACT: into the floor too
	if ( level >= 100 and !attach ) then
		-- Remembered for pbs_why, with where you were.
		local recent = Engine.recentLoud
		table.insert( recent, 1, { name = path, pos = Vector( pos ), listener = Vector( listener ), level = level, t = SysTime() } )
		recent[ 9 ] = nil
	end
	local handle, result = PBS.module.Play( id, pos.x, pos.y, pos.z, vel.x, vel.y, vel.z,
		volume, pitch / 100, level, flags, opts.loop == true, delayed, lowDb, highDb, send, cabinExempt,
		attach != nil, attach and attach.x or 0, attach and attach.y or 0, attach and attach.z or 0, inWater, dip, tailGateDb,
		!attach and PBS.Map and PBS.Map.GroupOf( opts.ent ) or 0,
		opts.start or 0, opts.once == true, roomSend, directHighDb )   -- partway into its file; never looping (cl_files.lua)
	if ( handle == 0 ) then return nil, result or "notloaded" end
	return handle, nil, made
end

-- most: the highest volume (default 1); inWater: when the caller knows it already.
function Engine.Update( handle, pos, vel, volume, pitch, most, inWater )
	if ( !handle or !PBS.engineReady ) then return end
	vel = vel or vector_origin
	if ( inWater == nil ) then inWater = bit.band( util.PointContents( pos ), CONTENTS_WATER ) != 0 end
	PBS.module.Update( handle, pos.x, pos.y, pos.z, vel.x, vel.y, vel.z, math.Clamp( tonumber( volume ) or 1, 0, most or 1 ), ( pitch or 100 ) / 100, inWater )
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

-- Whether a sound's file is still being read or decoded (so a first play can wait for PBS a
-- moment rather than falling back to vanilla at once). False once it is ready, failed or missing.
function Engine.Pending( name )
	if ( !PBS.module ) then return false end
	local wave = PBS.Sounds.Resolve( name, 75, 100, 1 )
	if ( !isstring( wave ) ) then return false end
	local path = PBS.Sounds.Parse( wave )
	local state = PBS.Sounds.Status( path )
	return state == "reading" or state == "queued"
end

-- Is this the sound of something touching a floor or a wall (a step, a dropped or scraping thing)?
-- Those go into the floor as well as the air. By the file's path, remembered per file.
local contacts = {}
function Engine.IsContact( path )
	local is = contacts[ path ]
	if ( is == nil ) then
		local lower = string.lower( path )
		is = string.find( lower, "footstep", 1, true ) != nil or string.find( lower, "[/_]foot[%w_]*%.%w+$" ) != nil or string.find( lower, "[/_]step[%w_]*%.%w+$" ) != nil
			or string.find( lower, "^physics/" ) != nil or string.find( lower, "[/_]land[_%d]*%.%w+$" ) != nil
		contacts[ path ] = is
	end
	return is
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
	-- Out of the PVS (dormant): the entity's GetPos() is a stale networked value, so a nextbot
	-- that walked out of sight would drag its sounds to where it last updated. Use the event's
	-- own position and don't follow it (UpdateSounds checks IsDormant too).
	if ( ent:IsDormant() ) then return fallback, false end
	return Engine.LivePosition( ent, channel )
end

-- The same for an entity the caller has found valid and not dormant (cl_relay.lua UpdateSounds,
-- 30 times a second per sound: round 14).
function Engine.LivePosition( ent, channel )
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
	if ( PBS.engineReady and cv.ringing:GetFloat() > 0 and PBS.Deafness ) then PBS.Deafness.Hurt( intensity ) end
end )
