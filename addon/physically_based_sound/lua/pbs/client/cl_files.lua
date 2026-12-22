-- Sounds add-ons play straight from a file (beta12, C2).
--
-- sound.PlayFile gives a file to GMod's own audio library, past the game's sound system: nothing can
-- hear, move or muffle it from outside. Most of what add-ons play that way is music and beeps of their
-- screens, which stay as they are. What belongs in the world goes through PBS here:
--   - files played with the "3d" flag (Combustible Lemon: its fire, a lemon's voice), where the add-on
--     says where they are;
--   - ROUTINE's robot, which pans and muffles its files itself and adds an echo of its own;
--   - Friday the 13th's executions, for those who watch (the two in it hear them as the scene has them).
-- The add-on gets a stand-in for the audio channel it asked for and uses it as always.

local wanted = CreateClientConVar( "pbs_compat_files", "1", true, false, "Sounds add-ons play straight from a file in the world (Combustible Lemon, ROUTINE's robot, Friday the 13th's executions) go through PBS. 0 = as the add-on plays them.", 0, 1 )

local function Now() return PBS.Engine.Now() end   -- stands still while singleplayer is paused

local F = PBS.Files or { on = false, live = {}, waiting = {} }   -- live: channels playing; waiting: files being read
PBS.Files = F
F.routine = F.routine or { on = false }
local R = F.routine

local START, QUIET = 0.004, 0.002   -- a voice above -48 dB, given back below -54 dB
local QUIET_TIME = 0.5              -- ... after this long
local MOST = 3                      -- these channels take volumes over 1 (3 = 300 %)
local WAIT = 3                      -- a file not read by then plays the add-on's way
local HOLD = 0.3                    -- a sound whose file is still being read starts this much late, not partway in
local LATE = 0.1                    -- ... and one a frame or two late starts at its start
-- Larger files are music: PBS keeps a sound decoded in memory whole.
local LARGEST, LARGEST_WAV = 3 * 1024 * 1024, 16 * 1024 * 1024

-- The sound level at which PBS plays a sound half as loud at `half` units (distance.h with its
-- defaults, as cl_glide.lua's Level).
local function LevelFor( half )
	return math.Clamp( math.Round( 75 + 32.26 * math.log10( math.max( 20, half ) / 394.7 ) ), 40, 110 )
end

--
-- The stand-in for an IGModAudioChannel. It keeps the time itself, so a sound whose voice was taken or
-- was too quiet to have one goes on from where it would be.
--
local Channel = {}
Channel.__index = Channel
Channel.__tostring = function( ch ) return "IGModAudioChannel [PBS " .. tostring( ch.file ) .. "]" end

-- place( channel, now ) -> position, velocity, volume, level, entity; or nothing: not yet.
local function New( file, length, place )
	return setmetatable( { file = file, path = "sound/" .. file, length = math.max( 0.01, tonumber( length ) or 0 ), place = place,
		volume = 1, rate = 1, pan = 0, pos = Vector(), vel = Vector(), movedAt = 0, min = 200, max = 1e9, in3D = true,
		elapsed = 0, from = 0, since = 0, nextTry = 0, nextCheck = 0 }, Channel )
end

-- While PBS is off or compared with the game's sound: a channel of GMod's own, kept in step.
local function Also( ch, name, ... )
	if ( IsValid( ch.real ) ) then ch.real[ name ]( ch.real, ... ) end
end

function Channel:ToGame()
	self:Silence( 0.05 )
	if ( self.asked or IsValid( self.real ) or !F.PlayFile ) then return end
	self.asked = true
	-- Next frame: as the game closes PBS stops too, and then there is none.
	timer.Simple( 0, function() self:AskGame() end )
end

function Channel:AskGame()
	F.PlayFile( self.path, self.direct and "3d noplay noblock" or "noplay noblock", function( real )
		self.asked = nil
		if ( !IsValid( real ) ) then return end
		if ( F.on or self:GetState() != GMOD_CHANNEL_PLAYING ) then real:Stop() return end
		self.real = real
		real:SetVolume( self.volume )
		real:SetPlaybackRate( self.rate )
		real:EnableLooping( self.loop == true )
		if ( self.direct ) then
			real:SetPos( self.pos )
			real:Set3DFadeDistance( self.min, self.max )
			if ( !self.in3D ) then real:Set3DEnabled( false ) end
		else
			real:SetPan( self.pan )
		end
		real:SetTime( self:GetTime() )
		real:Play()
	end )
end

function Channel:FromGame()
	if ( IsValid( self.real ) ) then self.real:Stop() end
	self.real = nil
end

function Channel:Silence( fade )
	if ( self.handle ) then PBS.Engine.Stop( self.handle, fade ) end
	self.handle, self.quietSince = nil, nil
end

function Channel:IsValid() return !self.dead end

function Channel:GetTime()
	local t = self.elapsed + ( self.playing and ( Now() - self.since ) * self.rate or 0 )
	if ( self.loop ) then return t % self.length end
	return math.min( t, self.length )
end

function Channel:GetState()
	if ( self.dead ) then return GMOD_CHANNEL_STOPPED end
	if ( self.playing and ( self.loop or self:GetTime() < self.length ) ) then return GMOD_CHANNEL_PLAYING end
	return self.paused and GMOD_CHANNEL_PAUSED or GMOD_CHANNEL_STOPPED
end

function Channel:Play()
	if ( self.dead or self:GetState() == GMOD_CHANNEL_PLAYING ) then return end
	local at = self:GetTime()
	self.elapsed = ( self.loop or at < self.length ) and at or 0   -- after its end: from the start
	self.playing, self.paused, self.since, self.nextTry = true, nil, Now(), 0
	self.from, self.sounded, self.hold = self.elapsed, nil, nil
	F.live[ self ] = true
	if ( F.on ) then self:FromGame()
	elseif ( IsValid( self.real ) ) then self.real:Play()
	else self:ToGame() end
end

function Channel:Pause()
	if ( self:GetState() != GMOD_CHANNEL_PLAYING ) then return end
	self.elapsed = self:GetTime()
	self.playing, self.paused = false, true
	self:Silence( 0.02 )
	Also( self, "Pause" )
end

-- GMod's own are no longer valid after this either.
function Channel:Stop()
	if ( self.playing and !self.loop and self:GetTime() >= self.length ) then self.handle = nil end   -- over: its last bit may still be on its way
	self:Silence( 0.05 )
	self:FromGame()
	self.dead, self.playing, self.paused = true, false, nil
	F.live[ self ] = nil
end

function Channel:SetTime( t )
	t = math.Clamp( tonumber( t ) or 0, 0, self.length )
	if ( math.abs( t - self:GetTime() ) > 0.02 ) then self:Silence( 0.01 ) end   -- its next voice starts there
	self.elapsed, self.from, self.since = t, t, Now()
	Also( self, "SetTime", t )
end

function Channel:SetPlaybackRate( rate )
	rate = math.Clamp( tonumber( rate ) or 1, 0.01, 16 )
	if ( rate == self.rate ) then return end
	self.elapsed, self.since = self:GetTime(), Now()
	self.rate = rate
	Also( self, "SetPlaybackRate", self.rate )
end

function Channel:EnableLooping( on )
	on = on == true
	if ( on == ( self.loop == true ) ) then return end
	self.elapsed, self.since = self:GetTime(), Now()
	self.loop = on
	self:Silence( 0.01 )   -- whether a voice loops is settled when it starts
	Also( self, "EnableLooping", on )
end

function Channel:SetVolume( volume )
	self.volume = math.max( 0, tonumber( volume ) or 0 )
	Also( self, "SetVolume", self.volume )
end

function Channel:SetPan( pan )
	self.pan = tonumber( pan ) or 0
	if ( self.routine and R.on ) then self.at, self.owner, self.level, self.fix = R.origin, R.owner, R.level, R.fix end   -- see ROUTINE below
	Also( self, "SetPan", self.pan )
end

function Channel:SetPos( pos, dir )
	if ( !isvector( pos ) ) then return end
	if ( pos:DistToSqr( self.pos ) > 0.01 ) then
		-- Moved with whatever carries it: its speed, for doppler. A jump to somewhere else isn't one.
		local now = Now()
		local took = now - self.movedAt
		local vel = ( pos - self.pos ) / math.max( took, 0.001 )
		if ( took > 0.25 or vel:LengthSqr() > 3000 * 3000 ) then self.vel = Vector() else self.vel = LerpVector( 0.5, self.vel, vel ) end
		self.pos, self.movedAt = Vector( pos ), now
	end
	Also( self, "SetPos", pos, dir )
end

function Channel:Set3DFadeDistance( min, max )
	min, max = tonumber( min ) or 0, tonumber( max ) or 0
	if ( min > 0 ) then self.min = min end
	if ( max > 0 ) then self.max = max end
	Also( self, "Set3DFadeDistance", min, max )
end

function Channel:Set3DEnabled( on )
	self.in3D = on == true
	Also( self, "Set3DEnabled", self.in3D )
end

function Channel:Set3DCone( inner, outer, volume )
	self.cone = { inner, outer, volume }   -- kept for Get3DCone: PBS plays it all round
	Also( self, "Set3DCone", inner, outer, volume )
end

function Channel:GetLength() return self.length end
function Channel:GetVolume() return self.volume end
function Channel:GetPlaybackRate() return self.rate end
function Channel:GetPan() return self.pan end
function Channel:GetPos() return Vector( self.pos ) end
function Channel:GetFileName() return self.path end
function Channel:Get3DFadeDistance() return self.min, self.max end
function Channel:Get3DEnabled() return self.in3D end
function Channel:Get3DCone() local c = self.cone or {} return c[ 1 ] or 360, c[ 2 ] or 360, c[ 3 ] or 1 end
function Channel:IsLooping() return self.loop == true end
function Channel:Is3D() return self.direct == true end
function Channel:IsOnline() return false end
function Channel:IsBlockStreamed() return false end
function Channel:GetBufferedTime() return self.length end
function Channel:GetSamplingRate() return 44100 end
function Channel:GetBitsPerSample() return 16 end
function Channel:GetAverageBitRate() return 0 end
function Channel:GetLevel() return 0, 0 end
function Channel:FFT( out ) if ( istable( out ) ) then for i = 1, 128 do out[ i ] = 0 end end return 128 end
for _, name in ipairs( { "GetTagsHTTP", "GetTagsID3", "GetTagsMeta", "GetTagsMP4", "GetTagsOGG", "GetTagsVendor", "GetTagsWMA" } ) do Channel[ name ] = function() end end

--
-- Its voice, each frame.
--
local function Step( ch, now )
	local at = ch:GetTime()
	if ( !ch.playing or ( !ch.loop and at >= ch.length ) ) then
		ch.handle = nil   -- over: the voice ends by itself, its last bit may still be on its way here
		F.live[ ch ] = nil
		return
	end
	local pos, vel, volume, level, ent = ch.place( ch, now )
	if ( !pos ) then return end
	local pitch = ch.rate * 100
	if ( ch.handle and level != ch.playedLevel ) then ch:Silence( 0.05 ) end
	if ( ch.handle ) then
		if ( volume < QUIET ) then
			ch.quietSince = ch.quietSince or now
			if ( now - ch.quietSince > QUIET_TIME ) then return ch:Silence( 0.05 ) end
		else
			ch.quietSince = nil
		end
		if ( now >= ch.nextCheck ) then
			-- With every voice taken, the quietest gives way: it comes back when there is room.
			ch.nextCheck = now + 0.5
			if ( !PBS.module.VoiceAlive( ch.handle ) ) then ch.handle, ch.nextTry = nil, now + 0.5 return end
		end
		PBS.Engine.Update( ch.handle, pos, vel, volume, pitch, MOST )
		return
	end
	if ( volume < START or now < ch.nextTry ) then return end
	if ( !ch.loop and at > 0.1 and ch.length - at < 0.1 ) then return end   -- not for its last moment
	-- Its first moment (a step's, a shot's) matters most.
	local start = at
	if ( !ch.sounded and at - ch.from < LATE ) then start = ch.from < LATE and 0 or ch.from end
	local handle, why = PBS.Engine.Play( ch.file, pos, vel, { ent = ent, chan = CHAN_STATIC, level = level, volume = volume, pitch = pitch, loop = ch.loop == true,
		once = !ch.loop, start = start, mostVolume = MOST } )
	if ( handle ) then
		ch.handle, ch.playedLevel, ch.nextCheck = handle, level, now + 0.5
		ch.elapsed, ch.since, ch.sounded = start, now, true
	elseif ( why == "notloaded" ) then
		if ( PBS.Sounds.Status( ( PBS.Sounds.Parse( ch.file ) ) ) == "failed" ) then
			ch.nextTry = math.huge
			if ( ch.routine ) then R.broken = true end   -- the robot goes back to its own player
			return
		end
		ch.nextTry = now + 0.01
		if ( !ch.sounded ) then
			ch.hold = ch.hold or now + HOLD
			if ( now < ch.hold ) then ch.elapsed, ch.since = ch.from, now end
		end
	else
		ch.nextTry = now + 0.5
	end
end

--
-- Files with the "3d" flag: where the add-on puts them. GMod's 3D channels are at full volume up to
-- the first fade distance and fall off with the distance from there: half as loud at twice it.
--
local function Direct( ch, now )
	return ch.pos, now - ch.movedAt < 0.1 and ch.vel or vector_origin, ch.volume, ch.in3D and LevelFor( 2 * ch.min ) or 0
end

--
-- Friday the 13th: an execution's sounds are flat, at a volume from how far away you are. The scene is
-- only in the function it hands to sound.PlayFile, which is where this looks.
--
local JASON_REACH = 1400   -- its own, in a straight line to nothing: half at half of it
local function JasonPlace( file, callback )
	if ( !string.StartsWith( string.lower( file ), "friday_jason/" ) or !debug.getupvalue ) then return end
	local up = {}
	for i = 1, 40 do
		local name, value = debug.getupvalue( callback, i )
		if ( !name ) then break end
		up[ name ] = value
	end
	local scene, event = up.scene, up.event
	if ( !istable( scene ) or !istable( event ) or event.music or up.participant != false or !isvector( scene.origin ) ) then return end
	local faded = math.Clamp( 1 - ( tonumber( up.distance ) or 0 ) / JASON_REACH, 0.05, 1 )
	local chest = scene.origin + Vector( 0, 0, 50 )
	return function( ch )
		local victim = scene.victim
		local seen = IsValid( victim ) and !victim:IsDormant()
		return seen and victim:WorldSpaceCenter() or chest, vector_origin, ch.volume / faded, LevelFor( JASON_REACH / 2 ), seen and victim or nil
	end
end

-- Which files PBS takes: the file (under sound/), how to place it, and whether it is a 3D channel.
local function Take( path, flags, callback )
	if ( !isstring( path ) or !isfunction( callback ) ) then return end
	local name = string.match( path, "^[/\\]*[sS][oO][uU][nN][dD][/\\]+(.+)$" )
	if ( !name ) then return end
	name = string.gsub( name, "\\", "/" )
	local place, direct = JasonPlace( name, callback ), false
	if ( !place and isstring( flags ) and string.find( " " .. string.lower( flags ) .. " ", " 3d ", 1, true ) ) then place, direct = Direct, true end
	if ( !place ) then return end
	local size = file.Size( "sound/" .. name, "GAME" )
	local wav = string.lower( string.GetExtensionFromFilename( name ) or "" ) == "wav"
	if ( size <= 0 or size > ( wav and LARGEST_WAV or LARGEST ) ) then return end
	return name, place, direct
end

-- sound.PlayFile, wrapped once. While PBS is off (or this is), it does what it always did.
local function Install()
	if ( F.PlayFile ) then return end
	F.PlayFile = sound.PlayFile
	function sound.PlayFile( path, flags, callback, ... )
		if ( F.on ) then
			local file, place, direct = F.Take( path, flags, callback )
			if ( file ) then
				F.waiting[ #F.waiting + 1 ] = { path = path, flags = flags, callback = callback, file = file, place = place, direct = direct, since = Now() }
				PBS.Sounds.Get( file, true )
				return
			end
		end
		return F.PlayFile( path, flags, callback, ... )
	end
end
F.Take = Take

-- The files asked for: a channel once decoded, as GMod calls back once a file is open.
local function StepWaiting( now )
	local list = F.waiting
	if ( #list == 0 ) then return end
	F.waiting = {}   -- a callback may ask for the next
	for _, w in ipairs( list ) do
		local id = PBS.Sounds.Get( w.file, true )
		local info = id and PBS.module.SoundInfo( id )
		if ( info and info.seconds > 0 ) then
			local ch = New( w.file, info.seconds, w.place )
			ch.path, ch.direct = w.path, w.direct
			if ( !string.find( string.lower( tostring( w.flags ) ), "noplay", 1, true ) ) then ch:Play() end
			xpcall( w.callback, ErrorNoHaltWithStack, ch )
		elseif ( PBS.Sounds.Status( w.file ) == "failed" or now - w.since > WAIT ) then
			F.PlayFile( w.path, w.flags, w.callback )
		else
			F.waiting[ #F.waiting + 1 ] = w
		end
	end
end

--
-- ROUTINE's robot (read from its source, December 2026). It has a second player for its sounds,
-- T.CameraVoice, for when a Viewfinder camera is up, and moves its loops over whenever T.CameraAudio's
-- answer changes. PBS is that player here. The robot's own muffling and echo are switched off meanwhile
-- (T.AudioEnvironment, asked for each sound just before its volume and pan are set, with where it is),
-- and its fall-off with distance is taken out of the volumes these channels get (T.AudioMix.DistanceGain
-- says what it was). A sound its own player was in the middle of keeps its volume. If one of these
-- functions is missing, the robot is left alone.
--
local CLEAR = { gain = 1, occluded = 0, direct = 0, room = 0 }
local GORE = "routine/type05/gore/"
local GORE_HALF = 278   -- its impacts fade with the square of 1 - distance / 950

local function RoutinePlace( ch )
	if ( !ch.at ) then return end   -- not mixed yet
	local owner = ch.owner
	local seen = IsValid( owner ) and !owner:IsDormant()
	return ch.at, seen and owner:GetVelocity() or vector_origin, ch.volume * ( ch.fix or 1 ), ch.level or 73, seen and owner or nil
end

local function InstallRoutine()
	local T = ROUTINE_T5
	if ( R.installed or !istable( T ) or !istable( T.AudioMix ) ) then return end
	for _, name in ipairs( { "CameraAudio", "CameraVoice", "AudioEnvironment", "OggInfo", "LocalGain" } ) do
		if ( !isfunction( T[ name ] ) ) then return end
	end
	if ( !isfunction( T.AudioMix.DistanceGain ) ) then return end
	R.installed = true
	local cameraAudio, cameraVoice, environment, distanceGain = T.CameraAudio, T.CameraVoice, T.AudioEnvironment, T.AudioMix.DistanceGain

	function T.CameraAudio( ... )
		if ( R.on ) then return true end
		return cameraAudio( ... )
	end

	function T.CameraVoice( entity, path, duration, ... )
		if ( !R.on or !isstring( path ) ) then return cameraVoice( entity, path, duration, ... ) end
		if ( !duration or duration <= 0 ) then duration = T.OggInfo( "sound/" .. path ).duration end
		local ch
		local impact = string.StartsWith( path, GORE ) and T.LastExecutionImpact
		if ( istable( impact ) and isvector( impact.position ) ) then
			ch = New( path, duration, function()
				return impact.position, vector_origin, tonumber( T.LocalGain( "impactVolume" ) ) or 1, LevelFor( GORE_HALF ), IsValid( impact.owner ) and impact.owner or nil
			end )
		else
			ch = New( path, duration, RoutinePlace )
			ch.routine = true
		end
		PBS.Sounds.Get( path, true )
		return ch
	end

	function T.AudioEnvironment( owner, origin, ... )
		if ( !R.on ) then return environment( owner, origin, ... ) end
		R.owner, R.origin = owner, origin
		return CLEAR
	end

	-- Its table (audio_levels.lua) is the same curve for every sound, 1 up to 100 units and
	-- ( 100 / distance ) ^ 0.58 from there, times what a sound's near and far layers lose while they
	-- fade into each other. Only the curve goes. A sound without a table fades in a straight line.
	function T.AudioMix.DistanceGain( row, distance, reach, layered, ... )
		local gain = distanceGain( row, distance, reach, layered, ... )
		if ( R.on and isnumber( distance ) and isnumber( reach ) ) then
			if ( row ) then
				R.fix, R.level = ( math.max( distance, 100 ) / 100 ) ^ 0.58, LevelFor( 330 )
			else
				local edge = 1 - math.Clamp( ( distance - reach * 0.85 ) / ( reach * 0.15 ), 0, 1 )
				R.fix, R.level = gain > 0.01 and edge / gain or 0, LevelFor( reach / 2 )
			end
		end
		return gain
	end
end

local function SwitchRoutine()
	if ( F.on and !R.installed ) then InstallRoutine() end
	local on = F.on and R.installed == true and !R.broken
	if ( on == R.on ) then return end
	R.on = on
	if ( on ) then
		for _, kind in ipairs( { "head_burst", "neck_crack" } ) do
			for i = 1, 3 do PBS.Sounds.Get( GORE .. kind .. "_" .. i .. ".ogg" ) end
		end
	end
end

-- Over to PBS, or back: what is playing goes on where it is.
local function Switch( on )
	on = on == true
	if ( on == F.on ) then return end
	if ( on ) then Install() end
	F.on = on
	for ch in pairs( F.live ) do
		if ( on ) then ch:FromGame() else ch:ToGame() end
	end
	if ( !on ) then
		local list = F.waiting
		F.waiting = {}
		for _, w in ipairs( list ) do F.PlayFile( w.path, w.flags, w.callback ) end
	end
	SwitchRoutine()
end

-- For the debug overlay and tests: files playing, those with a voice, and those being read.
function F.Count()
	local playing, heard = 0, 0
	for ch in pairs( F.live ) do
		playing = playing + 1
		if ( ch.handle ) then heard = heard + 1 end
	end
	return playing, heard, #F.waiting
end

PBS.Hook( "Think", "pbs_files", function()
	Switch( wanted:GetBool() and PBS.Engine.Ready() and !PBS.Engine.UseVanilla() )
	if ( !F.on ) then return end
	if ( !R.installed or R.broken == R.on ) then SwitchRoutine() end
	local now = Now()
	StepWaiting( now )
	for ch in pairs( F.live ) do Step( ch, now ) end
end )
hook.Add( "PBS_EngineStopped", "pbs_files", function() Switch( false ) end )
hook.Add( "PBS_Deactivated", "pbs_files", function() Switch( false ) end )
