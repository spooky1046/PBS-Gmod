-- Beta14's checks, client side (sv_beta14_test.lua says what they are). Needs no sound card to be
-- heard: it asks PBS what it plays, how loud, and from where.

local CONFIG = "pbs_test/beta14.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

-- The first seven of these that loop: four for the server, three for this client.
local CANDIDATES = { "plats/elevator_move_loop1.wav", "ambient/machines/combine_terminal_loop1.wav", "ambient/machines/city_ventpump_loop1.wav", "ambient/machines/turbine_loop_1.wav", "ambient/machines/turbine_loop_2.wav",
	"ambient/machines/turbine_loop_3.wav", "ambient/machines/engine1.wav", "ambient/machines/engine4.wav", "ambient/machines/diesel_engine_idle1.wav", "ambient/machines/laundry_machine1_amb.wav", "ambient/machines/machine3.wav",
	"ambient/machines/machine6.wav", "ambient/machines/machine_whine1.wav", "ambient/machines/lab_loop1.wav", "ambient/machines/power_transformer_loop_1.wav", "ambient/machines/power_transformer_loop_2.wav",
	"ambient/machines/air_conditioner_loop_1.wav", "ambient/machines/train_idle.wav", "ambient/machines/big_truck.wav", "ambient/fire/fire_small_loop1.wav", "ambient/fire/fire_med_loop1.wav", "ambient/fire/fire_big_loop1.wav" }
local LOOPS, OWN = {}, {}

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/beta14_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS BETA14] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local replies = {}
net.Receive( "pbs_beta14", function() local what = net.ReadString() replies[ what ] = net.ReadVector() end )
local function Ask( step, timeout )
	replies[ step ] = nil
	net.Start( "pbs_beta14" )
	net.WriteString( step )
	if ( step == "loops" ) then for i = 1, 4 do net.WriteString( LOOPS[ i ] ) end end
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
			if ( #LOOPS < 4 ) then LOOPS[ #LOOPS + 1 ] = name elseif ( #OWN < 3 ) then OWN[ #OWN + 1 ] = name end
		end
	end
	Write( { kind = "files", loops = LOOPS, own = OWN } )
	if ( #OWN < 3 ) then return end
	Ask( "loops" )
	-- This client's own: a plain loop that stays, one that is stopped while comparing, and a patch.
	me:EmitSound( OWN[ 1 ], 75, 100, 0.5, CHAN_STATIC )
	me:EmitSound( OWN[ 2 ], 75, 100, 0.5, CHAN_STATIC )
	local patch = CreateSound( me, OWN[ 3 ] )
	patch:PlayEx( 0.5, 100 )
	Wait( 1.5 )
	local rec = { kind = "compare", before = Counts( LOOPS ), ownBefore = Counts( OWN ) }
	RunConsoleCommand( "pbs_ab", "1" )
	Wait( 1.5 )
	rec.vanilla = PBS.Engine.UseVanilla()
	rec.during, rec.ownDuring, rec.patchPlays = Counts( LOOPS ), Counts( OWN ), patch:IsPlaying()
	Ask( "while_comparing" )
	me:StopSound( OWN[ 2 ] )
	patch:ChangeVolume( 0.2, 0 )
	Wait( 1 )
	RunConsoleCommand( "pbs_ab", "0" )
	Wait( 2 )
	-- Wanted: { 1, 0, 1, 0 } and { 1, 0, 1 }.
	rec.after, rec.ownAfter = Counts( LOOPS ), Counts( OWN )
	Write( rec )
	Ask( "loops_end" )
	me:StopSound( OWN[ 1 ] )
	patch:Stop()
	Wait( 1 )
	Write( { kind = "compare_end", loops = Counts( LOOPS ), own = Counts( OWN ) } )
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
	local rec = { kind = "voice", taken = PBS.Compat.VoicesTaken(), own = 0.8 }
	for _, step in ipairs( { "bot_open", "bot_wall" } ) do
		local pos = Ask( step )
		Wait( 3 )
		rec[ step ] = { placed = pos != nil and pos != vector_origin, walls = math.Round( PBS.Voice.Walls( bot ), 3 ), volume = math.Round( bot:GetVoiceVolumeScale(), 3 ) }
	end
	talks = false
	Wait( 3 )
	rec.silent = math.Round( bot:GetVoiceVolumeScale(), 3 )   -- their own again: 0.8
	PLAYER.IsSpeaking = speaking
	Write( rec )
	Ask( "bot_kick" )
end

local function Nukes()
	local eye = LocalPlayer():EyePos()
	local play = PBS.Engine.Play
	for _, step in ipairs( { "gmissiles", "nuke" } ) do
		local plays = {}
		PBS.Engine.Play = function( name, pos, vel, opts )
			if ( PBS.Compat.inBlast ) then plays[ #plays + 1 ] = { name = name, pos = pos } end
			return play( name, pos, vel, opts )
		end
		local at = Ask( step )
		Wait( step == "nuke" and 12 or 2 )
		PBS.Engine.Play = play
		local rec = { kind = step, there = at != nil and at != vector_origin, sounds = {} }
		if ( rec.there ) then
			for _, p in ipairs( plays ) do
				rec.sounds[ #rec.sounds + 1 ] = { name = p.name, towards = math.Round( ( at - eye ):GetNormalized():Dot( ( p.pos - eye ):GetNormalized() ), 3 ) }
			end
		end
		Write( rec )
	end
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 2 )
	for _, part in ipairs( { Compare, Voices, Nukes } ) do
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
