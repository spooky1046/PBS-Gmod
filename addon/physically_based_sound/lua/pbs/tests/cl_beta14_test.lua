-- Beta14's checks, client side (sv_beta14_test.lua says what they are). Needs no sound card to be
-- heard: it asks PBS what it plays, how loud, and from where.

local CONFIG = "pbs_test/beta14.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}   -- only: "compare", "voices" or "nukes"

-- The first nine of these that loop: four for the server, three for this client, two that start later.
local CANDIDATES = { "plats/elevator_move_loop1.wav", "ambient/machines/combine_terminal_loop1.wav", "ambient/machines/city_ventpump_loop1.wav", "ambient/machines/turbine_loop_1.wav", "ambient/machines/turbine_loop_2.wav",
	"ambient/machines/turbine_loop_3.wav", "ambient/machines/engine1.wav", "ambient/machines/engine4.wav", "ambient/machines/diesel_engine_idle1.wav", "ambient/machines/laundry_machine1_amb.wav", "ambient/machines/machine3.wav",
	"ambient/machines/machine6.wav", "ambient/machines/machine_whine1.wav", "ambient/machines/lab_loop1.wav", "ambient/machines/power_transformer_loop_1.wav", "ambient/machines/power_transformer_loop_2.wav",
	"ambient/machines/air_conditioner_loop_1.wav", "ambient/machines/train_idle.wav", "ambient/machines/big_truck.wav", "ambient/fire/fire_small_loop1.wav", "ambient/fire/fire_med_loop1.wav", "ambient/fire/fire_big_loop1.wav" }
local LOOPS, OWN = {}, {}
local LATE = {}    -- two more that only start while comparing: the server's and this client's
local PROP = 0     -- the server's can, by index

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/beta14_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS BETA14] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local replies, behind = {}, vector_origin
net.Receive( "pbs_beta14", function() local what = net.ReadString() replies[ what ] = net.ReadVector() end )
local function Ask( step, timeout )
	replies[ step ] = nil
	net.Start( "pbs_beta14" )
	net.WriteString( step )
	if ( step == "loops" ) then for i = 1, 4 do net.WriteString( LOOPS[ i ] ) end net.WriteString( LATE[ 1 ] ) end
	if ( step == "bot_wall" ) then net.WriteVector( behind ) end
	net.SendToServer()
	local stop = SysTime() + ( timeout or 10 )
	while ( !replies[ step ] and SysTime() < stop ) do Wait( 0.05 ) end
	return replies[ step ]
end

-- How many of each PBS plays now, in the lists' order.
local function Counts( list )
	local out = {}
	for i, name in ipairs( list ) do out[ i ] = PBS.Relay.CountPlaying( name ) end
	return out
end

local function Compare()
	local me = LocalPlayer()
	for _, name in ipairs( CANDIDATES ) do if ( file.Exists( "sound/" .. name, "GAME" ) ) then PBS.Engine.Preload( name ) end end
	Wait( 3 )
	for _, name in ipairs( CANDIDATES ) do
		if ( file.Exists( "sound/" .. name, "GAME" ) and PBS.Engine.LoopsNow( name ) == true ) then
			if ( #LOOPS < 4 ) then LOOPS[ #LOOPS + 1 ] = name elseif ( #OWN < 3 ) then OWN[ #OWN + 1 ] = name elseif ( #LATE < 2 ) then LATE[ #LATE + 1 ] = name end
		end
	end
	Write( { kind = "files", loops = LOOPS, own = OWN, late = LATE } )
	if ( #LATE < 2 ) then return end
	Ask( "loops" )
	PROP = math.Round( ( Ask( "which" ) or vector_origin ).x )
	-- This client's own: a plain loop that stays, one that is stopped while comparing, and a patch.
	me:EmitSound( OWN[ 1 ], 75, 100, 0.5, CHAN_STATIC )
	me:EmitSound( OWN[ 2 ], 75, 100, 0.5, CHAN_STATIC )
	local patch, patchName = CreateSound( me, OWN[ 3 ] ), OWN[ 3 ]
	patch:PlayEx( 0.5, 100 )
	Wait( 1.5 )
	local rec = { kind = "compare", before = Counts( LOOPS ), ownBefore = Counts( OWN ) }
	RunConsoleCommand( "pbs_ab", "1" )
	Wait( 1.5 )
	rec.vanilla = PBS.Engine.UseVanilla()
	rec.during, rec.ownDuring, rec.patchPlays = Counts( LOOPS ), Counts( OWN ), patch:IsPlaying()
	Ask( "while_comparing" )   -- (and starts a fifth loop)
	me:StopSound( OWN[ 2 ] )
	patch:ChangeVolume( 0.2, 0 )
	-- One of this client's that only starts now.
	me:EmitSound( LATE[ 2 ], 75, 100, 0.5, CHAN_STATIC )
	Wait( 1 )
	RunConsoleCommand( "pbs_ab", "0" )
	Wait( 2 )
	-- Wanted: { 1, 0, 1, 0 }, { 1, 0, 1 } and { 1, 1 }.
	rec.after, rec.ownAfter, rec.lateAfter = Counts( LOOPS ), Counts( OWN ), Counts( LATE )
	-- Changed while comparing: 0.3 (the server's) and 0.2 (this client's).
	rec.volumes = { PBS.Relay.VolumeOf( LOOPS[ 3 ] ) or -1, PBS.Relay.VolumeOf( OWN[ 3 ] ) or -1 }
	rec.ok = table.concat( rec.after, "" ) == "1010" and table.concat( rec.ownAfter, "" ) == "101" and table.concat( rec.lateAfter, "" ) == "11" and table.concat( rec.during, "" ) == "0000"
		and math.abs( rec.volumes[ 1 ] - 0.3 ) < 0.02 and math.abs( rec.volumes[ 2 ] - 0.2 ) < 0.02
	Write( rec )
	-- This client's motor on a channel of the can, and the server's "off" there: it stops; also with no
	-- voice left for the "off". One that is a sound patch goes on: whoever made it stops it.
	local can = Entity( PROP )
	if ( IsValid( can ) ) then
		can:EmitSound( OWN[ 2 ], 75, 100, 0.5, CHAN_BODY )
		Wait( 1 )
		local motor = { kind = "motor", before = PBS.Relay.CountPlaying( OWN[ 2 ] ) }
		Ask( "motor_off" )
		Wait( 1 )
		motor.after = PBS.Relay.CountPlaying( OWN[ 2 ] )
		can:EmitSound( OWN[ 2 ], 75, 100, 0.5, CHAN_BODY )
		Wait( 1 )
		local play = PBS.Engine.Play
		PBS.Engine.Play = function( name, ... ) if ( string.find( name, "button9", 1, true ) ) then motor.refused = true return nil, "busy" end return play( name, ... ) end
		Ask( "motor_off" )
		Wait( 1 )
		PBS.Engine.Play = play
		motor.afterBusy = PBS.Relay.CountPlaying( OWN[ 2 ] )
		sound.Add( { name = "pbs_test.motor", channel = CHAN_BODY, volume = 0.5, level = 75, pitch = 100, sound = OWN[ 2 ] } )
		local machine = CreateSound( can, "pbs_test.motor" )
		machine:PlayEx( 0.5, 100 )
		Wait( 1 )
		motor.patchBefore = PBS.Relay.CountPlaying( OWN[ 2 ] )
		Ask( "motor_off" )
		for i = 1, 10 do machine:ChangePitch( 100 + i, 0 ) Wait( 0.1 ) end
		motor.patchAfter = PBS.Relay.CountPlaying( OWN[ 2 ] )
		machine:Stop()
		motor.ok = motor.before == 1 and motor.after == 0 and motor.refused and motor.afterBusy == 0 and motor.patchBefore == 1 and motor.patchAfter == 1
		Write( motor )
		-- While comparing this client's own sound ends a loop of the server's: it stays ended.
		Ask( "body_loop" )
		Wait( 1 )
		local ended = { kind = "ended", before = PBS.Relay.CountPlaying( LOOPS[ 2 ] ) }
		RunConsoleCommand( "pbs_ab", "1" )
		Wait( 1.5 )
		can:EmitSound( "buttons/button9.wav", 75, 100, 0.5, CHAN_BODY )
		Wait( 0.5 )
		RunConsoleCommand( "pbs_ab", "0" )
		Wait( 2 )
		ended.after = PBS.Relay.CountPlaying( LOOPS[ 2 ] )
		ended.ok = ended.before == 1 and ended.after == 0
		Write( ended )
	end
	-- Patches faded out: nothing of it reaches the game, which would play them once more.
	local left = 0
	hook.Add( "EntityEmitSound", "pbs_beta14_left", function( data )
		if ( !PBS.Capture.reemitting and PBS.Rules.IsChange( data.Flags or 0 ) and data.SoundName == patchName ) then left = left + 1 end
	end, HOOK_MONITOR_LOW )
	patch:FadeOut( 1 )
	local server = Ask( "fade" ) or vector_origin
	hook.Remove( "EntityEmitSound", "pbs_beta14_left" )
	Write( { kind = "fade", server = server.x, own = left, after = { PBS.Relay.CountPlaying( LOOPS[ 3 ] ), PBS.Relay.CountPlaying( OWN[ 3 ] ) }, asked = server.y == 1,
		ok = server.y == 1 and server.x == 0 and left == 0 and PBS.Relay.CountPlaying( LOOPS[ 3 ] ) == 0 and PBS.Relay.CountPlaying( OWN[ 3 ] ) == 0 } )
	Ask( "loops_end" )
	me:StopSound( OWN[ 1 ] )
	me:StopSound( LATE[ 2 ] )
	patch:Stop()
	Wait( 1 )
	Write( { kind = "compare_end", loops = Counts( LOOPS ), own = Counts( OWN ), late = Counts( LATE ) } )
end

-- Of the places past the walls round you, on the floor there, the one a voice reaches you from the
-- least; and how much of it does.
local function BehindWall()
	local eye, spots = LocalPlayer():EyePos(), {}
	for i = 0, 63 do
		local dir = Angle( 0, i * 5.625, 0 ):Forward()
		local tr = util.TraceLine( { start = eye, endpos = eye + dir * 1500, mask = MASK_SOLID_BRUSHONLY } )
		for _, past in ipairs( { 60, 150, 300 } ) do
			local p = tr.HitPos + dir * past
			if ( tr.Hit and !tr.HitSky and #spots < 12 * ( 1 + i / 13 ) and bit.band( util.PointContents( p ), CONTENTS_SOLID ) == 0 ) then
				local ground = util.TraceLine( { start = p, endpos = p - Vector( 0, 0, 300 ), mask = MASK_SOLID_BRUSHONLY } )
				local seen = util.TraceLine( { start = eye, endpos = ground.HitPos + Vector( 0, 0, 68 ), mask = MASK_SOLID_BRUSHONLY } )
				if ( ground.Hit and !ground.StartSolid and !ground.HitSky and seen.Hit ) then spots[ #spots + 1 ] = ground.HitPos + Vector( 0, 0, 4 ) end
			end
		end
	end
	local best, least = nil, 2
	for i = 1, #spots, 8 do
		local heard = {}
		for _ = 1, 15 do   -- asked for a second and a half: the walls are looked at beside the game
			for k = i, math.min( #spots, i + 7 ) do local at = spots[ k ] + Vector( 0, 0, 64 ) heard[ k ] = PBS.module.HearOther( 5000 + k, at.x, at.y, at.z ) end
			Wait( 0.1 )
		end
		for k, f in pairs( heard ) do if ( f < least ) then best, least = spots[ k ], f end end
	end
	return best, least, #spots
end

local function Voices()
	local index = Ask( "bot" )
	local bot
	for _ = 1, 40 do
		bot = index and Entity( index.x )
		if ( IsValid( bot ) and bot:IsPlayer() ) then break end
		Wait( 0.1 )
	end
	if ( !IsValid( bot ) or !bot:IsPlayer() ) then Write( { kind = "voice", bot = false } ) return end
	-- A bot has no microphone: for the test it always speaks.
	local PLAYER = FindMetaTable( "Player" )
	local speaking = PLAYER.IsSpeaking
	local talks = true
	PLAYER.IsSpeaking = function( self ) if ( self == bot ) then return talks end return speaking( self ) end
	bot:SetVoiceVolumeScale( 0.8 )
	local rec = { kind = "voice", addon = PBS.Compat.EpvcWalls() == true }
	local spot, least, tried = BehindWall()
	rec.spots, rec.leastHeard = tried, math.Round( least, 3 )
	behind = spot or LocalPlayer():GetPos()
	local function Look( step )
		Ask( step )
		Wait( 3 )
		return { heard = math.Round( PBS.Compat.VoiceFactor( bot ), 3 ), walls = math.Round( PBS.Voice.Walls( bot ), 3 ), volume = math.Round( PBS.Voice.Volume( bot ), 3 ), own = math.Round( bot:GetVoiceVolumeScale(), 3 ), dormant = bot:IsDormant(),
			seen = !util.TraceLine( { start = LocalPlayer():EyePos(), endpos = bot:EyePos(), mask = MASK_SOLID_BRUSHONLY } ).Hit, units = math.Round( bot:GetPos():Distance( LocalPlayer():GetPos() ) ) }
	end
	if ( rec.addon ) then rec.withAddon = { open = Look( "bot_open" ), wall = Look( "bot_wall" ) } end
	Ask( "proximity_off" )
	bot:SetVoiceVolumeScale( 0.8 )
	Wait( 1 )
	-- (With proximity off, the addon still sets every volume to 1, four times a second.)
	rec.addonNow = PBS.Compat.EpvcWalls() == true
	local own = rec.addon and 1 or 0.8
	rec.open, rec.wall = Look( "bot_open" ), Look( "bot_wall" )
	-- Turned up a notch in the scoreboard while muffled: their own volume, and louder, not quieter.
	bot:SetVoiceVolumeScale( 0.5 )
	local half = PBS.Voice.Volume( bot )
	bot:SetVoiceVolumeScale( bot:GetVoiceVolumeScale() + 0.05 )
	rec.notch = { own = math.Round( bot:GetVoiceVolumeScale(), 3 ), from = math.Round( half, 3 ), to = math.Round( PBS.Voice.Volume( bot ), 3 ) }
	-- Who leaves while muffled leaves with their own volume.
	PBS.Voice.Forget( bot )
	rec.left = math.Round( PBS.Voice.Volume( bot ), 3 )
	bot:SetVoiceVolumeScale( own )
	Wait( 1 )
	-- Deaf after a blast: silent, in plain view too, and back.
	Ask( "bot_open" )
	PBS.module.Deafen( 2, 1, 0, 1 )
	Wait( 1 )
	rec.deaf = math.Round( PBS.Voice.Volume( bot ), 3 )
	Wait( 4 )
	rec.heardAgain = math.Round( PBS.Voice.Volume( bot ), 3 )
	Ask( "bot_wall" )
	Wait( 2 )
	talks = false
	Wait( 3 )
	rec.silent = math.Round( PBS.Voice.Volume( bot ), 3 )   -- their own again
	PLAYER.IsSpeaking = speaking
	rec.ok = rec.open.volume > own * 0.95 and !rec.wall.seen and rec.wall.volume < own * 0.6 and rec.wall.own > own - 0.01 and rec.notch.own == 0.55 and rec.notch.to > rec.notch.from
		and rec.left == 0.55 and rec.deaf < 0.05 and rec.heardAgain > own * 0.9 and math.abs( rec.silent - own ) < 0.02
	Write( rec )
	Ask( "bot_kick" )
	Ask( "proximity_back" )
end

local function Nukes()
	local eye = LocalPlayer():EyePos()
	local play = PBS.Engine.Play
	for _, step in ipairs( { "gmissiles", "nuke" } ) do
		local plays = {}
		PBS.Engine.Play = function( name, pos, vel, opts )
			local handle, why, made = play( name, pos, vel, opts )
			if ( PBS.Compat.inBlast ) then
				plays[ #plays + 1 ] = { name = name, pos = pos, played = handle != nil, why = why, at = SysTime() }
			elseif ( handle ) then
				-- Its file wasn't read yet: held, and started here once it is (cl_relay.lua).
				for _, p in ipairs( plays ) do
					if ( p.name == name and !p.played ) then p.played, p.pos, p.waited = true, pos, math.Round( SysTime() - p.at, 3 ) break end
				end
			end
			return handle, why, made
		end
		local at = Ask( step )
		Wait( step == "nuke" and 12 or 2 )
		PBS.Engine.Play = play
		local rec = { kind = step, there = at != nil and at != vector_origin, sounds = {} }
		if ( rec.there ) then
			for _, p in ipairs( plays ) do
				rec.sounds[ #rec.sounds + 1 ] = { name = p.name, played = p.played, why = p.why, waited = p.waited, towards = math.Round( ( at - eye ):GetNormalized():Dot( ( p.pos - eye ):GetNormalized() ), 3 ) }
			end
		end
		Write( rec )
	end
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 2 )
	for name, part in pairs( { compare = Compare, voices = Voices, nukes = Nukes } ) do
		if ( config.only and config.only != name ) then continue end
		local inner = coroutine.create( part )
		while ( coroutine.status( inner ) != "dead" ) do
			local ok, err = coroutine.resume( inner )
			if ( !ok ) then Write( { kind = "error", error = tostring( err ) } ) break end
			if ( coroutine.status( inner ) != "dead" ) then coroutine.yield() end
		end
	end
	Write( { kind = "done" } )
	file.Write( "pbs_test/beta14_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_beta14_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_beta14_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		file.Write( "pbs_test/beta14_done.txt", "error" )
		co = nil
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
