-- Glide's engines through PBS (beta10, C1).
--
-- Glide plays an engine as up to 8 loops ("layers") straight from their files (sound.PlayFile, or a
-- web page), which nothing outside can hear or change: flat left/right panning, through walls, no
-- room. Here Glide keeps doing its own maths (gears, throttle, rev limiter); only each layer's audio
-- channel is a stand-in, and PBS plays the layer at the engine's place on the car. So walls, rooms,
-- doppler and HRTF apply as to any other sound, and a car Glide adds later works by itself.
--
-- What it uses of Glide (read from its source, December 2026): Glide.CreateEngineStream,
-- Glide.EngineStream.AddLayer, Glide.streamInstances, and a stream's parent, layers, volume,
-- volumeMultiplier, isPlaying, fadeDist and offset. If one is missing, Glide is left alone.

local wanted = CreateClientConVar( "pbs_compat_glide", "1", true, false, "Glide's vehicle engines play through PBS: 3D, muffled by walls, with the room's reverb. 0 = Glide plays them itself.", 0, 1 )

local G = PBS.Glide or { on = false }
PBS.Glide = G

local START, QUIET = 0.004, 0.002   -- a layer gets a voice above -48 dB and gives it back below -54 dB
local QUIET_TIME = 0.5              -- ... after this long
local INTERVAL = 1 / 30             -- cars you are not in; your own follows every frame
local MOST = 3                      -- Glide's volumes go over 1 (a stream's own up to 1.5, times its layers')

--
-- The stand-in for a layer's IGModAudioChannel: Glide starts, pauses and stops it. The volume it is
-- told has Glide's own distance fade in it, so Step reads the layer's instead.
--
local Channel = {}
Channel.__index = Channel

function Channel:IsValid() return !self.dead end
function Channel:Play() self.playing = true end
function Channel:Pause() self.playing = false end
function Channel:GetState() return self.playing and GMOD_CHANNEL_PLAYING or GMOD_CHANNEL_STOPPED end
function Channel:Stop()
	self.dead = true
	self:Silence( 0.1 )
end
function Channel:Silence( fade )
	if ( self.handle ) then PBS.Engine.Stop( self.handle, fade ) end
	self.handle, self.quietSince = nil, nil
end
for _, name in ipairs( { "SetPlaybackRate", "SetVolume", "SetPan", "EnableLooping", "SetTime" } ) do Channel[ name ] = function() end end

-- Where the engine is on the car: where Glide would set it on fire (the hood of most cars, behind the
-- seats of an Infernus); else the middle of the car, as Glide itself has it.
local function EngineOffset( stream )
	local fires = stream.parent.EngineFireOffsets
	local sum, n = Vector(), 0
	if ( istable( fires ) ) then
		for _, f in ipairs( fires ) do
			if ( istable( f ) and isvector( f.offset ) ) then sum:Add( f.offset ) n = n + 1 end
		end
	end
	if ( n > 0 ) then return sum / n end
	return isvector( stream.offset ) and stream.offset or vector_origin
end

-- Glide fades an engine in a straight line to nothing at fadeDist; PBS lets it fall off as sounds do.
-- The level at which both are half as loud at half that distance (distance.h with its defaults: full
-- up to 6 m at level 75, 0.62 compression, rolloff 1.35): 91 for Glide's usual 2500 units.
local function Level( fadeDist )
	return math.Clamp( math.Round( 75 + 32.26 * math.log10( math.max( 100, tonumber( fadeDist ) or 2500 ) / 789.5 ) ), 60, 99 )
end

-- A file PBS can't play goes back to Glide, which loads it itself.
local function GiveBack( layer )
	local ch = layer.channel
	if ( getmetatable( ch ) == Channel ) then ch:Stop() end
	layer.channel, layer.isLoaded = nil, false
end

local function StepLayer( stream, layer, ch, now, pos, vel, inWater, gain )
	local volume = ( !ch.playing or layer.isMuted ) and 0 or ( tonumber( layer.volume ) or 0 ) * gain
	local pitch = ( tonumber( layer.pitch ) or 1 ) * 100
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
		PBS.Engine.Update( ch.handle, pos, vel, volume, pitch, MOST, inWater )
		return
	end
	if ( volume < START or now < ch.nextTry ) then return end
	local handle, why = PBS.Engine.Play( layer.path, pos, vel, { ent = stream.parent, chan = CHAN_STATIC, level = Level( stream.fadeDist ), volume = volume, pitch = pitch, loop = true, mostVolume = MOST } )
	if ( handle ) then
		ch.handle, ch.nextCheck = handle, now + 0.5
	elseif ( why == "notloaded" ) then
		if ( PBS.Sounds.Status( ( PBS.Sounds.Parse( layer.path ) ) ) == "failed" ) then return GiveBack( layer ) end
		ch.nextTry = now + 0.05
	else
		ch.nextTry = now + 0.5
	end
end

local function StepStream( stream, now, carVolume )
	local state, parent = stream.pbs, stream.parent
	local alive = IsValid( parent )
	if ( alive and now < state.nextUpdate and !stream.firstPerson ) then return end
	state.nextUpdate = now + INTERVAL
	local gain = alive and stream.isPlaying and ( tonumber( stream.volume ) or 1 ) * ( tonumber( stream.volumeMultiplier ) or 1 ) * carVolume or 0
	-- Out of sight of the server's updates (dormant): it stays where it was last.
	if ( alive and ( !state.pos or !parent:IsDormant() ) ) then
		state.offset = state.offset or EngineOffset( stream )
		state.pos, state.vel = parent:LocalToWorld( state.offset ), parent:IsDormant() and vector_origin or parent:GetVelocity()
	elseif ( alive ) then
		state.vel = vector_origin
	end
	if ( !state.pos ) then return end
	local inWater = bit.band( util.PointContents( state.pos ), CONTENTS_WATER ) != 0
	for _, layer in pairs( stream.layers ) do
		local ch = layer.channel
		if ( getmetatable( ch ) == Channel ) then
			local pos = alive and isvector( layer.offset ) and !parent:IsDormant() and parent:LocalToWorld( layer.offset ) or state.pos
			StepLayer( stream, layer, ch, now, pos, state.vel, inWater, gain )
		end
	end
end

-- Glide's own functions, wrapped once. While PBS is off (or this is), they do what they always did.
local function Install()
	if ( G.installed ) then return true end
	if ( !istable( Glide ) or !isfunction( Glide.CreateEngineStream ) or !istable( Glide.EngineStream ) or !isfunction( Glide.EngineStream.AddLayer ) or !istable( Glide.streamInstances ) ) then return false end
	G.installed = true
	local create, addLayer = Glide.CreateEngineStream, Glide.EngineStream.AddLayer

	-- Not the web page backend for these. A stream on a player is the preview in Glide's sound editor.
	function Glide.CreateEngineStream( parent, noWebAudio, ... )
		local take = G.on and IsValid( parent ) and !parent:IsPlayer()
		local stream = create( parent, take or noWebAudio, ... )
		if ( take and istable( stream ) ) then stream.pbs = { nextUpdate = 0 } end
		return stream
	end

	function Glide.EngineStream:AddLayer( id, ... )
		addLayer( self, id, ... )
		local layer = self.pbs and istable( self.layers ) and self.layers[ id ]
		if ( layer and !layer.isLoaded and !layer.channel ) then
			layer.isLoaded = true   -- so Glide doesn't load the file itself
			layer.channel = setmetatable( { playing = false, nextTry = 0, nextCheck = 0 }, Channel )
			PBS.Sounds.Get( ( PBS.Sounds.Parse( layer.path ) ) )   -- read it now: a layer may first be heard at high revs
		end
	end
	return true
end

-- Over to PBS, or back. A vehicle whose stream is gone makes a new one at its next update (Glide does
-- the same when its audio backend is changed), which then goes the new way.
local function Switch( on )
	if ( on == G.on ) then return end
	if ( on and !Install() ) then return end
	G.on = on
	if ( !istable( Glide ) or !istable( Glide.streamInstances ) ) then return end
	for _, stream in ipairs( table.ClearKeys( Glide.streamInstances ) ) do   -- a list of its own: Destroy takes them out
		local parent = stream.parent
		if ( ( stream.pbs != nil ) == on ) then continue end
		if ( IsValid( parent ) and !parent:IsPlayer() and parent.stream == stream and isfunction( stream.Destroy ) ) then
			stream:Destroy()
			parent.stream = nil
		elseif ( !on ) then
			-- Kept somewhere we don't know: the same stream goes on with Glide's own channels.
			stream.pbs = nil
			for _, layer in pairs( stream.layers or {} ) do GiveBack( layer ) end
		end
	end
end

-- For the debug overlay and tests: engines and layers playing through PBS.
function G.Count()
	local engines, layers = 0, 0
	if ( !G.on ) then return engines, layers end
	for _, stream in pairs( Glide.streamInstances ) do
		if ( stream.pbs and istable( stream.layers ) ) then
			engines = engines + 1
			for _, layer in pairs( stream.layers ) do
				if ( getmetatable( layer.channel ) == Channel and layer.channel.handle ) then layers = layers + 1 end
			end
		end
	end
	return engines, layers
end

PBS.Hook( "Think", "pbs_glide", function()
	if ( !istable( Glide ) ) then return end
	Switch( wanted:GetBool() and PBS.Engine.Ready() and !PBS.Engine.UseVanilla() )
	if ( !G.on ) then return end
	local now = SysTime()
	local config = Glide.Config
	local carVolume = istable( config ) and isfunction( config.GetVolume ) and tonumber( config.GetVolume( "carVolume" ) ) or 1
	for _, stream in pairs( Glide.streamInstances ) do
		if ( stream.pbs and istable( stream.layers ) ) then StepStream( stream, now, carVolume ) end
	end
end )
hook.Add( "PBS_EngineStopped", "pbs_glide", function() Switch( false ) end )
hook.Add( "PBS_Deactivated", "pbs_glide", function() Switch( false ) end )
