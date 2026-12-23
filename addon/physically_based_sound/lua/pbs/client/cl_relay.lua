-- Client side of the takeover (plan A5.2, A6, A7):
--  - plays sounds the server relays, following their entities;
--  - captures sounds this client plays itself (its own predicted gun, impacts, shells, NPC
--    footsteps) and plays them through PBS;
--  - drops relayed copies of sounds it already played (dedupe), stops loops the server no
--    longer lists (watchdog), and falls back to vanilla whenever PBS can't play something yet.

local N, Rules, C = PBS.Net, PBS.Rules, PBS.Capture

PBS.Relay = PBS.Relay or {}
local Relay = PBS.Relay

-- The time, standing still while singleplayer is paused, as the sounds do.
local function Now() return PBS.Engine.Now() end

local DEDUPE_WINDOW = 0.15
local PENDING_TIMEOUT = 0.5
local HOLD_TIME = 0.3     -- how long a first play waits for PBS before falling back to vanilla
local TAKEOVER_TIME = 30  -- how long PBS may still take over a loop the game started meanwhile
local VOICE_RETRY = 0.25   -- seconds until a loop that found every voice taken asks again

local names = {}          -- sound id -> wave name (from registrations)
local pending = {}        -- START events waiting for their registration
local relayed = {}        -- server instance id -> sound
local locals = {}         -- id -> sound captured on this client (several may share an entity and name)
local nextLocal = 1
local recentLocal = {}    -- "entIndex|name" -> time this client last played it
local reportedLoops = {}  -- wave name -> true once reported to the server
local held = {}           -- first plays of long files, waiting up to HOLD_TIME for PBS to be ready
local takeovers = {}      -- this client's loops and patches the game plays until PBS has read their file

local relayOn = GetConVar( "pbs_relay" )   -- the server's (sh_protocol.lua)
local takeLoops = CreateClientConVar( "pbs_take_loops", "1", true, false, "Loops the game started because PBS hadn't read their file yet are taken over by PBS as soon as it has. 0 = they stay the game's until they start again.", 0, 1 )

local stats = { relayed = 0, localTaken = 0, vanillaFallback = 0, dupes = 0, unknownIds = 0, watchdogStops = 0, stops = 0, busyDrops = 0, held = 0, takenOver = 0, revived = 0 }
Relay.stats = stats

-- Tell the server whether relayed sounds should come to us through PBS.
local lastReady
function Relay.UpdateReady( force )
	local isReady = PBS.Engine and PBS.Engine.Ready() and !PBS.Engine.UseVanilla() or false
	if ( !force and isReady == lastReady ) then return end
	lastReady = isReady
	net.Start( N.READY )
	net.WriteUInt( N.VERSION, 16 )
	net.WriteBool( isReady )
	net.SendToServer()
	if ( !isReady ) then Relay.HandOver() Relay.StopAll()
	else Relay.TakeBack() end
end

hook.Add( "InitPostEntity", "pbs_relay", function()
	-- After the engine has had a chance to start (cl_engine starts it on the next frame).
	timer.Simple( 0.5, function() Relay.UpdateReady( true ) end )
end )
cvars.AddChangeCallback( "pbs_ab", function() timer.Simple( 0, Relay.UpdateReady ) end, "pbs_relay" )
cvars.AddChangeCallback( "pbs_enable", function() timer.Simple( 0.1, Relay.UpdateReady ) end, "pbs_relay" )

local function SoundEnds( name, pitch )
	local info = PBS.Engine.Info( name )
	if ( !info ) then return Now() + 5, false end
	if ( info.loops ) then return math.huge, true end
	return Now() + info.seconds / math.max( 0.1, ( pitch or 100 ) / 100 ) + 0.5, false
end

local function Endless( name )
	local info = PBS.Engine.Info( name )
	return info != nil and info.loops == true
end

local function ReportLoop( name )
	if ( reportedLoops[ name ] ) then return end
	reportedLoops[ name ] = true
	net.Start( N.LOOPS )
	net.WriteUInt( 1, 8 )
	net.WriteString( name )
	net.SendToServer()
end

local function StopSoundRecord( s, fade )
	if ( s.handle ) then
		PBS.Engine.Stop( s.handle, fade or 0.02 )
	elseif ( s.vanilla and IsValid( s.ent ) ) then
		C.reemitting = true
		s.ent:StopSound( s.vanillaName or s.name )
		C.reemitting = false
	elseif ( s.vanilla and s.entIndex ) then
		-- The entity is gone: stop the copy by its index, as the server does for its vanilla copies.
		C.reemitting = true
		EmitSound( s.vanillaName or s.name, s.pos or vector_origin, s.entIndex, s.chan or CHAN_AUTO, 0, 75, 4 --[[ SND_STOP ]], 100 )
		C.reemitting = false
	end
	stats.stops = stats.stops + 1
end

-- What is playing right now through PBS: name and where it is (pbs_why).
function Relay.Playing()
	local out = {}
	for _, tbl in ipairs( { relayed, locals } ) do
		for _, s in pairs( tbl ) do
			if ( s.handle and !s.attached ) then
				local pos = IsValid( s.ent ) and PBS.Engine.SourcePosition( s.ent, s.ent:GetPos(), s.chan ) or s.pos
				if ( pos ) then
					local _, level = PBS.Sounds.Resolve( s.name, s.level or 75, 100, 1 )   -- a soundscript has its own
					out[ #out + 1 ] = { name = s.name, pos = pos, level = level }
				end
			end
		end
	end
	return out
end

function Relay.StopAll()
	for id, s in pairs( relayed ) do if ( !s.holding ) then StopSoundRecord( s, 0.05 ) end relayed[ id ] = nil end
	for key, s in pairs( locals ) do StopSoundRecord( s, 0.05 ) locals[ key ] = nil end
	held = {}   -- held starts never start
	takeovers = {}
end

-- Compare, or PBS off: this client's own loops go on in the game, and come back to PBS with it (until
-- beta13 they stopped, and stayed silent until their add-on started them anew). The server does the
-- same for the ones it sent (sv_relay.lua).
local handed = {}
-- The server's loops this client heard when it left PBS; and those its own code stopped (id -> entity,
-- name, channel): the server doesn't know of that stop and would start them again on the way.
local away, stoppedHere = {}, {}
-- Loops the game plays itself, by entity and channel (on CHAN_AUTO by name: there only the same loop
-- ends it): a sound there ends them, as in Source, but the game never hears of one PBS takes
-- (ReplaceOnChannel).
local gameLoops = {}
local StopGameCopy
local function LoopKey( entIndex, chan, name )
	return entIndex .. "|" .. chan .. ( chan == CHAN_AUTO and "|" .. name or "" )
end
-- "entIndex|name" -> until when an add-on's FadeOut goes on: the game changes the volume of a copy it
-- doesn't have, and would start it (sv_relay.lua, OnPatchStop).
local fading = {}
local fadingKey = setmetatable( {}, { __mode = "k" } )   -- which of them a sound patch has
local function NoteGameLoop( entIndex, chan, name )
	if ( entIndex == 0 or chan == CHAN_STATIC ) then return end
	local loops = Rules.Loops( name )
	if ( chan == CHAN_AUTO and !loops ) then return end
	gameLoops[ LoopKey( entIndex, chan, name ) ] = loops and name or nil
end
local function EndGameLoop( entIndex, chan, name )
	if ( entIndex == 0 or chan == CHAN_STATIC ) then return end
	local key = LoopKey( entIndex, chan, name )
	local loop = gameLoops[ key ]
	if ( !loop ) then return end
	gameLoops[ key ] = nil
	StopGameCopy( loop, Entity( entIndex ), entIndex, chan )
end
local function StoppedHere( id, entIndex, name, chan )
	stoppedHere[ id ] = { entIndex = entIndex, name = name, chan = chan }
end
function Relay.HandOver()
	-- Loops that still waited for PBS (their file being read, every voice taken) wait on.
	local now, real = Now(), SysTime()
	for _, h in ipairs( takeovers ) do
		if ( !h.cancelled ) then
			h.since, h.nextTry, h.compared = real - ( now - h.since ), nil, PBS.Engine.Ready()
			handed[ #handed + 1 ] = h
		end
	end
	takeovers = {}
	away = {}
	for id, s in pairs( relayed ) do
		if ( s.lifecycle and !s.holding ) then away[ id ] = { entIndex = s.entIndex, name = s.name, chan = s.chan, patch = s.patch } end
	end
	if ( next( stoppedHere ) ) then
		for _, wait in ipairs( { 0.25, 1 } ) do   -- once the server's copies are here
			timer.Simple( wait, function()
				for _, h in pairs( stoppedHere ) do StopGameCopy( h.name, Entity( h.entIndex ), h.entIndex, h.chan ) end
			end )
		end
	end
	for key, s in pairs( locals ) do
		if ( s.ends == math.huge and !s.vanilla and ( ( s.entIndex or 0 ) == 0 or IsValid( s.ent ) ) ) then
			StopSoundRecord( s, 0.05 )
			locals[ key ] = nil
			C.reemitting = true
			if ( s.patch ) then
				s.patch:Stop()
				s.patch:PlayEx( s.vol or 1, s.pitch or 100 )
			else
				EmitSound( s.name, s.seenAt or s.pos or vector_origin, s.entIndex, s.chan or CHAN_AUTO, s.vol or 1, s.level or 75, 0, s.pitch or 100 )
			end
			C.reemitting = false
			handed[ #handed + 1 ] = { kind = "local", name = s.name, ent = s.ent, entIndex = s.entIndex, origName = s.origName, chan = s.chan, volume = s.vol, pitch = s.pitch, level = s.level,
				flags = 0, patch = s.patch, eventPos = s.seenAt or s.pos or vector_origin, pos = s.seenAt or s.pos or vector_origin, ownDoppler = s.ownDoppler, since = SysTime(), compared = PBS.Engine.Ready() }
		end
	end
end
-- While comparing PBS hears of every stop. While it is off it doesn't: then only what can be asked (a
-- patch: IsPlaying) comes back, and the rest stays the game's until it starts again.
function Relay.TakeBack()
	local now, real = Now(), SysTime()
	for _, h in ipairs( handed ) do
		if ( takeLoops:GetBool() and ( h.patch or h.compared ) ) then
			h.since, h.deadline = now - ( real - h.since ), now + TAKEOVER_TIME
			takeovers[ #takeovers + 1 ] = h
		else
			NoteGameLoop( h.entIndex or 0, h.chan or CHAN_AUTO, h.name )
		end
	end
	handed = {}
end
hook.Add( "PBS_Deactivated", "pbs_relay_handed", function() for _, h in ipairs( handed ) do h.compared = false end end )
-- The game was told to stop one of them.
local function CancelHanded( entIndex, name, origName )
	for i = #handed, 1, -1 do
		local h = handed[ i ]
		if ( h.entIndex == entIndex and ( h.name == name or ( origName and h.origName == origName ) ) ) then table.remove( handed, i ) end
	end
end
-- Its volume or pitch changed, or another sound took its channel (ReplaceOnChannel's rule).
local function ChangeHanded( entIndex, name, volume, pitch )
	for _, h in ipairs( handed ) do
		if ( h.entIndex == entIndex and h.name == name and !h.patch ) then h.volume, h.pitch = volume or h.volume, pitch or h.pitch end
	end
end
local function ReplaceHanded( entIndex, chan, name, patch )
	if ( entIndex == 0 or chan == CHAN_STATIC ) then return end
	for i = #handed, 1, -1 do
		local h = handed[ i ]
		if ( h.entIndex == entIndex and h.chan == chan and ( chan != CHAN_AUTO or h.name == name ) and !( patch and h.patch == patch ) ) then table.remove( handed, i ) end
	end
end

-- Stops the copy the game plays: on its own channel, and by its name on the entity. (A stop for a
-- sound that isn't there does nothing; one that missed would leave the loop playing twice.)
function StopGameCopy( name, ent, entIndex, chan, pos )
	C.reemitting = true
	EmitSound( name, pos or vector_origin, entIndex, chan or CHAN_AUTO, 0, 75, 4 --[[ SND_STOP ]], 100 )
	if ( IsValid( ent ) ) then ent:StopSound( name ) end
	C.reemitting = false
end

-- A sound from the server ends this client's own loop on that channel, as in Source: a machine whose
-- client code runs its motor and whose server code plays the "off" sound. (Only loops: the rest is
-- over by itself. Not a sound patch, on either side: in the game it is back at its next change of volume
-- or pitch, and whoever made it stops it. And not one this client started just now: the server's
-- sound was a moment on its way, so in the game the loop came later. at: when it got here, which may be
-- a while before PBS can play it.)
local function EndLocalLoops( entIndex, chan, name, at )
	if ( ( entIndex or 0 ) <= 0 or !chan or chan == CHAN_AUTO or chan == CHAN_STATIC ) then return end
	EndGameLoop( entIndex, chan, name )
	for _, h in ipairs( takeovers ) do
		if ( !h.cancelled and h.entIndex == entIndex and h.chan == chan and !h.patch ) then
			h.cancelled = true
			StopGameCopy( h.name, h.ent, h.entIndex, h.chan, h.eventPos )
		end
	end
	for id, s in pairs( locals ) do
		if ( s.entIndex == entIndex and s.chan == chan and s.ends == math.huge and !s.patch and ( at or Now() ) - s.started > 0.1 ) then
			StopSoundRecord( s, 0.02 )
			locals[ id ] = nil
		end
	end
end

--
-- Relayed sounds.
--
-- Optional test hook: Relay.trace( what, soundName, entIndex ); and pbs_trace (sh_trace.lua),
-- which records the sound itself (data: EntityEmitSound's table, or one like it).
local function Trace( what, name, entIndex, data, extra )
	if ( Relay.trace ) then Relay.trace( what, name, entIndex ) end
	if ( data and PBS.Trace and PBS.Trace.on ) then PBS.Trace.Note( what, data, extra ) end
end

-- Test helper: how many relayed copies of a sound play through PBS right now.
function Relay.CountPlaying( name )
	local n = 0
	for _, s in pairs( relayed ) do if ( s.name == name and s.handle ) then n = n + 1 end end
	for _, s in pairs( locals ) do if ( s.name == name and s.handle ) then n = n + 1 end end
	return n
end

-- (Tests.) The volume of one of them.
function Relay.VolumeOf( name )
	for _, list in ipairs( { relayed, locals } ) do
		for _, s in pairs( list ) do if ( s.name == name and s.handle ) then return s.heardVol or s.vol end end
	end
end

function Relay.IsExplosion( name )
	local lower = string.lower( name or "" )
	return string.find( lower, "explo", 1, true ) or string.find( lower, "nuclear", 1, true ) or string.find( lower, "nuke", 1, true ) or string.find( lower, "blast", 1, true )
end

-- Play a sound through vanilla locally (plan A9). A file's name gets ')' so the game places a
-- stereo file in the world too; without it a stereo file plays from no direction at all, right
-- on top of you (round 10). Soundscripts keep their name. Returns the name used for the stop.
local function ReemitVanilla( name, pos, entIndex, chan, vol, level, flags, pitch )
	local vanillaName = name
	local ext = string.lower( string.GetExtensionFromFilename( name ) or "" )
	if ( !string.match( name, "^[%*%?!#><%^@%)}]" ) and ( ext == "wav" or ext == "mp3" or ext == "ogg" ) ) then vanillaName = ")" .. name end
	C.reemitting = true
	EmitSound( vanillaName, pos, entIndex, chan or CHAN_AUTO, vol, level, flags, pitch )
	C.reemitting = false
	return vanillaName
end

-- A start for an instance id that still has a record: the server reused the id (they wrap at
-- 65,535), so that record is an old sound it no longer follows. It stops rather than playing on
-- where nothing can reach it (round 14). A held start has no sound yet.
local function ReplaceRecord( inst )
	local old = relayed[ inst ]
	if ( old and !old.holding ) then StopSoundRecord( old, 0.05 ) end
end

-- Record a relayed sound that PBS has started playing. (handle nil: a loop that got no voice, see Revive.)
-- gain: what the engine made of its volume at the start (a gun heard from behind, a heavy crate).
local function RecordRelayed( e, name, ent, handle, attached, gain )
	ReplaceRecord( e.inst )
	EndLocalLoops( e.ent, e.chan, name, e.at )
	local ends, loops = SoundEnds( name, e.pitch )
	if ( loops ) then ReportLoop( name ) end
	relayed[ e.inst ] = { handle = handle, ent = ent, entIndex = e.ent, name = name, pos = e.pos, gain = gain, chan = e.chan, vol = e.vol, pitch = e.pitch, ends = ends, lifecycle = e.patch or loops, patch = e.patch or nil, started = Now(), attached = attached, level = e.level, heardVol = e.vol, heardPitch = e.pitch, lost = !handle or nil }
	stats.relayed = stats.relayed + 1
end

-- PBS can't play it (not decoded, and not loading or no longer worth waiting for): vanilla.
local function RelayedFallback( e, name, traced )
	ReplaceRecord( e.inst )
	EndLocalLoops( e.ent, e.chan, name, e.at )
	local vanillaName = ReemitVanilla( name, e.pos, e.ent, e.chan, e.vol, e.level, e.flags, e.pitch )
	-- A loop's record stays until the server stops it (beta12: it was forgotten after 10 s, and a
	-- later stop never reached the sound), and PBS takes it over once its file is read.
	local lasts = e.patch or Rules.Loops( name )
	-- (A server without the file can't tell that it loops, and wouldn't list it as playing.)
	if ( Rules.Loops( name ) ) then ReportLoop( name ) end
	local takeover = lasts and takeLoops:GetBool() and PBS.Engine.Pending( name ) and { e = e, deadline = Now() + TAKEOVER_TIME } or nil
	relayed[ e.inst ] = { vanilla = true, ent = e.ent > 0 and Entity( e.ent ) or NULL, entIndex = e.ent, pos = e.pos, chan = e.chan, name = name, vanillaName = vanillaName, vol = e.vol, pitch = e.pitch, ends = lasts and math.huge or Now() + 10, lifecycle = lasts, patch = e.patch or nil, started = Now(), takeover = takeover }
	stats.vanillaFallback = stats.vanillaFallback + 1
	Trace( "fallback", name, e.ent, traced, "vanilla: not decoded yet" )
end

-- The first play of a long file isn't decoded yet (plan A9 / round 11). If it is still loading,
-- the start is held for up to HOLD_TIME and starts through PBS when ready (Think retries); only
-- then does it fall back to vanilla. A held start that is stopped meanwhile never starts.
local function PlayRelayed( e, name )
	local key = e.ent .. "|" .. name
	if ( recentLocal[ key ] and Now() - recentLocal[ key ] < DEDUPE_WINDOW ) then
		stats.dupes = stats.dupes + 1
		Trace( "dupe", name, e.ent )
		return
	end

	local ent = e.ent > 0 and Entity( e.ent ) or NULL
	local traced = PBS.Trace and PBS.Trace.on and { SoundName = name, Entity = ent, Channel = e.chan, SoundLevel = e.level, Pos = e.pos, src = "server" } or nil
	local vel = IsValid( ent ) and ent:GetVelocity() or vector_origin
	local blast = ( e.level or 0 ) >= 120 and Relay.IsExplosion( name )
	if ( blast ) then
		if ( PBS.Compat ) then PBS.Compat.NoteBlast( e.pos ) end
		PBS.Engine.Blast( e.pos, e.level )
	end
	local pos, attached = PBS.Engine.SourcePosition( ent, e.pos, e.chan )
	local handle, why, gain = PBS.Engine.Play( name, pos, vel, { level = e.level, pitch = e.pitch, volume = e.vol, impactMass = e.impactMass, chan = e.chan, ent = ent, attach = attached and vector_origin or nil, blast = blast } )

	if ( why == "busy" ) then
		stats.busyDrops = stats.busyDrops + 1
		Trace( "busy", name, e.ent, traced )
		if ( Endless( name ) ) then RecordRelayed( e, name, ent, nil, attached )
		else EndLocalLoops( e.ent, e.chan, name, e.at ) end   -- not heard, but it ends what it would have
	elseif ( handle ) then
		Trace( "relayed", name, e.ent, traced, attached and "attached to you" or nil )
		RecordRelayed( e, name, ent, handle, attached, gain )
	elseif ( PBS.Engine.Pending( name ) ) then
		-- Still loading: hold the start, retried from Think, rather than losing it to vanilla.
		local entry = { kind = "relayed", e = e, name = name, traced = traced, deadline = Now() + HOLD_TIME, blast = blast }
		held[ #held + 1 ] = entry
		stats.held = stats.held + 1
		ReplaceRecord( e.inst )
		relayed[ e.inst ] = { holding = entry, ent = ent, name = name, lifecycle = e.patch, started = Now(), ends = entry.deadline + 1 }
		Trace( "hold", name, e.ent, traced, "waiting for PBS to decode" )
	else
		RelayedFallback( e, name, traced )
	end
end

-- Retry a held relayed start; returns true once it is settled (started, dropped or fell back).
local function RetryRelayed( entry )
	local e, name = entry.e, entry.name
	-- Stopped or replaced while held (relayed[ inst ] no longer points at our placeholder).
	local slot = relayed[ e.inst ]
	if ( !slot or slot.holding != entry ) then return true end
	local ent = e.ent > 0 and Entity( e.ent ) or NULL
	local vel = IsValid( ent ) and ent:GetVelocity() or vector_origin
	local pos, attached = PBS.Engine.SourcePosition( ent, e.pos, e.chan )
	local handle, why, gain = PBS.Engine.Play( name, pos, vel, { level = e.level, pitch = e.pitch, volume = e.vol, impactMass = e.impactMass, chan = e.chan, ent = ent, attach = attached and vector_origin or nil, blast = entry.blast } )
	if ( why == "busy" ) then
		relayed[ e.inst ] = nil
		if ( Endless( name ) ) then RecordRelayed( e, name, ent, nil, attached )
		else EndLocalLoops( e.ent, e.chan, name, e.at ) end
		stats.busyDrops = stats.busyDrops + 1
		Trace( "busy", name, e.ent, entry.traced )
		return true
	elseif ( handle ) then
		Trace( "relayed", name, e.ent, entry.traced, attached and "attached to you" or nil )
		RecordRelayed( e, name, ent, handle, attached, gain )
		return true
	elseif ( Now() >= entry.deadline or !PBS.Engine.Pending( name ) ) then
		relayed[ e.inst ] = nil   -- RelayedFallback writes a fresh record
		RelayedFallback( e, name, entry.traced )
		return true
	end
	return false
end

-- A relayed loop the game plays, once PBS has its file: PBS goes on from where it is, at the volume
-- and pitch the server last gave it (the game's copy kept the ones it started with).
local function TakeOverRelayed( s, now )
	local t = s.takeover
	if ( now > t.deadline ) then s.takeover = nil return end
	if ( now < ( t.nextTry or 0 ) ) then return end
	local e, name = t.e, s.name
	local info = PBS.Engine.Info( name )   -- asking is what notices that it is ready
	if ( !info and PBS.Engine.Pending( name ) ) then return end
	local at = ( now - s.started ) * math.max( 1, e.pitch or 100 ) / 100
	if ( !info ) then s.takeover = nil return end
	if ( !info.loops and at > info.seconds - 0.1 ) then s.takeover, s.ends = nil, now + 0.5 return end   -- over by itself
	e.vol, e.pitch = s.vol, s.pitch
	local ent = e.ent > 0 and Entity( e.ent ) or NULL
	local pos, attached = PBS.Engine.SourcePosition( ent, e.pos, e.chan )
	local handle, why, gain = PBS.Engine.Play( name, pos, IsValid( ent ) and ent:GetVelocity() or vector_origin, { level = e.level, pitch = e.pitch, volume = e.vol, chan = e.chan, ent = ent, attach = attached and vector_origin or nil, start = at, arrived = true } )
	if ( why == "busy" ) then
		t.nextTry = now + VOICE_RETRY
		if ( info.loops ) then t.deadline = now + TAKEOVER_TIME end
		return
	end
	s.takeover = nil
	if ( !handle ) then return end
	StopGameCopy( s.vanillaName, ent, s.entIndex, s.chan, s.pos )
	RecordRelayed( e, name, ent, handle, attached, gain )   -- stops the old record too
	stats.takenOver = stats.takenOver + 1
	Trace( "takeover", name, e.ent )
end

local function HandleEvent( e )
	if ( e.type == N.START ) then
		local name = names[ e.sound ]
		local stopped = stoppedHere[ e.inst ]
		if ( stopped and name ) then
			if ( stopped.name == name and stopped.entIndex == e.ent ) then return end   -- the same one again, after Compare
			stoppedHere[ e.inst ] = nil
		end
		if ( !name ) then
			pending[ #pending + 1 ] = { e = e, t = Now() }
			return
		end
		if ( e.delayMs > 0 ) then
			timer.Simple( e.delayMs / 1000, function() PlayRelayed( e, name ) end )
		else
			PlayRelayed( e, name )
		end
	elseif ( e.type == N.UPDATE ) then
		local s = relayed[ e.inst ]
		if ( s ) then
			-- One that ends by itself lasts longer when it is bent down.
			if ( s.ends != math.huge and !s.holding ) then s.ends = Now() + math.max( 0, s.ends - Now() ) * math.max( 1, s.pitch or 100 ) / math.max( 1, e.pitch or 100 ) end
			s.vol, s.pitch = e.vol, e.pitch
			if ( s.holding ) then s.holding.e.vol, s.holding.e.pitch = e.vol, e.pitch end   -- it starts with these
		end
	else
		local ended = stoppedHere[ e.inst ]
		stoppedHere[ e.inst ] = nil
		-- (The host switched pbs_relay off: the game's own copies come next, of this one too.)
		if ( ended ) then timer.Simple( 0.25, function() if ( !relayOn:GetBool() ) then StopGameCopy( ended.name, Entity( ended.entIndex ), ended.entIndex, ended.chan ) end end ) end
		local s = relayed[ e.inst ]
		if ( s ) then
			if ( !s.holding ) then StopSoundRecord( s, e.fade ) end   -- a held start just gets dropped: RetryRelayed sees it is gone
			relayed[ e.inst ] = nil
		end
	end
end

local function ReceiveEvents()
	if ( !PBS.Engine or !PBS.Engine.Ready() ) then return end
	local n = net.ReadUInt( 8 )
	for i = 1, n do
		local e = N.ReadEvent()
		e.at = Now()
		HandleEvent( e )
	end
end
net.Receive( N.EV, ReceiveEvents )
net.Receive( N.EVR, ReceiveEvents )

net.Receive( N.REG, function()
	local n = net.ReadUInt( 16 )
	for i = 1, n do
		local id = net.ReadUInt( 16 )
		names[ id ] = net.ReadString()
		if ( PBS.Engine ) then PBS.Engine.Preload( names[ id ] ) end
	end
	-- Events that arrived before their registration.
	local still = {}
	for _, p in ipairs( pending ) do
		if ( names[ p.e.sound ] ) then HandleEvent( p.e ) else still[ #still + 1 ] = p end
	end
	pending = still
end )

-- Watchdog: long-lived sounds the server no longer lists are stopped (a lost stop can
-- never leave a loop playing forever, plan A6/A7).
net.Receive( N.LIVE, function()
	local live = {}
	for i = 1, net.ReadUInt( 16 ) do live[ net.ReadUInt( 16 ) ] = true end
	local now = Now()
	for id in pairs( stoppedHere ) do if ( !live[ id ] ) then stoppedHere[ id ] = nil end end
	for id, s in pairs( relayed ) do
		-- (One that plays its file once ends by itself: the server only guesses how long it is.)
		if ( s.lifecycle and s.ends == math.huge and !live[ id ] and now - s.started > 1 ) then
			StopSoundRecord( s, 0.1 )
			relayed[ id ] = nil
			stats.watchdogStops = stats.watchdogStops + 1
		end
	end
end )

--
-- Sounds this client plays itself.
--

-- A sound on an entity's channel replaces what played on that channel, as in Source
-- (CHAN_STATIC never does); on CHAN_AUTO the same sound again plays alongside the first unless
-- it loops (in-game check 2026-11-02); world sounds never replace each other; a patch replaces
-- itself.
local function ReplaceOnChannel( entIndex, chan, name, patch )
	EndGameLoop( entIndex, chan, name )
	-- (One the server started too; it doesn't know, so it must not come back after Compare.)
	if ( entIndex > 0 and chan != CHAN_AUTO and chan != CHAN_STATIC ) then
		for id, s in pairs( relayed ) do
			if ( s.entIndex == entIndex and s.chan == chan and s.lifecycle and s.ends == math.huge and !s.holding and !s.patch ) then
				StopSoundRecord( s, 0.02 )
				relayed[ id ] = nil
				StoppedHere( id, entIndex, s.name, chan )
			end
		end
	end
	-- (A loop the game plays for now: the game may never hear of the sound that replaces it, so its
	-- copy is stopped here, or it would play on underneath.)
	for _, h in ipairs( takeovers ) do
		if ( !h.cancelled and h.entIndex == entIndex and ( ( patch and h.patch == patch ) or ( entIndex != 0 and chan != CHAN_STATIC and h.chan == chan and ( chan != CHAN_AUTO or h.name == name ) ) ) ) then
			h.cancelled = true
			StopGameCopy( h.name, h.ent, h.entIndex, h.chan, h.eventPos )
		end
	end
	for id, s in pairs( locals ) do
		if ( s.entIndex == entIndex and ( ( patch and s.patch == patch ) or ( entIndex != 0 and chan != CHAN_STATIC and s.chan != CHAN_STATIC and ( chan == CHAN_AUTO and s.name == name and s.ends == math.huge or chan != CHAN_AUTO and s.chan == chan ) ) ) ) then
			StopSoundRecord( s, 0.02 )
			locals[ id ] = nil
		end
	end
end

-- h: what the capture hook worked out for one sound (name, entity, channel, levels, where).
local function PlayLocal( h )
	return PBS.Engine.Play( h.name, h.pos, h.vel, { level = h.level, pitch = h.pitch, volume = h.volume, chan = h.chan, ent = h.ent, attach = h.attach, blast = h.blast, arrived = h.arrived, ownDoppler = h.ownDoppler, start = h.start } )
end

local function RecordLocal( h, handle, gain )
	ReplaceOnChannel( h.entIndex, h.chan, h.name, h.patch )
	fading[ h.entIndex .. "|" .. h.name ] = nil
	locals[ nextLocal ] = { handle = handle, gain = gain, ent = h.ent, entIndex = h.entIndex, name = h.name, origName = h.origName, chan = h.chan, vol = h.volume, pitch = h.pitch, patch = h.patch, pos = h.eventPos, ends = SoundEnds( h.name, h.pitch ), started = Now(), fixed = h.fixed, attached = h.fixed, level = h.level, ownDoppler = h.ownDoppler, heardVol = h.volume, heardPitch = h.pitch, lost = !handle or nil }
	nextLocal = nextLocal + 1
	stats.localTaken = stats.localTaken + 1
end

-- PBS can't play this one-shot: vanilla, with ')' so a stereo file keeps its direction (round 11:
-- the pill user's own Bon voice lines played flat, right on top of them). Recorded, so a stop or
-- a sound replacing it on its channel still reaches the renamed copy.
local function LocalFallback( h )
	ReplaceOnChannel( h.entIndex, h.chan, h.name, h.patch )
	local vanillaName = ReemitVanilla( h.name, h.eventPos, h.entIndex, h.chan, h.volume, h.level, h.flags, h.pitch )
	locals[ nextLocal ] = { vanilla = true, ent = h.ent, entIndex = h.entIndex, name = h.name, origName = h.origName, vanillaName = vanillaName, pos = h.eventPos, chan = h.chan, ends = Now() + 10, started = Now() }
	nextLocal = nextLocal + 1
	stats.vanillaFallback = stats.vanillaFallback + 1
	Trace( "fallback", h.name, h.entIndex, h.data, "vanilla: not decoded yet" )
end

-- Retry a held local start; returns true once it is settled.
local function RetryLocal( h )
	if ( h.cancelled ) then return true end
	local handle, why, gain = PlayLocal( h )
	if ( why == "busy" ) then
		stats.busyDrops = stats.busyDrops + 1
		Trace( "busy", h.name, h.entIndex, h.data )
		if ( Endless( h.name ) ) then RecordLocal( h, nil )
		else ReplaceOnChannel( h.entIndex, h.chan, h.name, h.patch ) end   -- not heard, but it ends what it would have
		return true
	elseif ( handle ) then
		Trace( "local", h.name, h.entIndex, h.data, h.fixed and "attached to you" or nil )
		RecordLocal( h, handle, gain )
		return true
	elseif ( Now() >= h.deadline or !PBS.Engine.Pending( h.name ) ) then
		LocalFallback( h )
		return true
	end
	return false
end

-- Held local starts of this sound on this entity never start (a stop arrived while they waited).
local function CancelHeldLocal( entIndex, name, origName )
	local any = false
	for _, h in ipairs( held ) do
		if ( h.kind == "local" and !h.cancelled and h.entIndex == entIndex and ( h.name == name or ( origName and h.origName == origName ) ) ) then
			h.cancelled = true
			any = true
		end
	end
	return any
end

-- A loop or patch this client started the game's way, waiting to be taken over: stopped meanwhile.
local function CancelTakeovers( entIndex, name, origName )
	for _, h in ipairs( takeovers ) do
		if ( h.entIndex == entIndex and ( h.name == name or ( origName and h.origName == origName ) ) ) then h.cancelled = true end
	end
end

-- Once PBS has its file it goes on from where the game is. Returns true when settled.
local function TakeOverLocal( h, now )
	if ( h.cancelled ) then return true end
	if ( now > h.deadline ) then NoteGameLoop( h.entIndex, h.chan, h.name ) return true end   -- the game's for good
	if ( now < ( h.nextTry or 0 ) ) then return false end
	local info, patch = PBS.Engine.Info( h.name ), h.patch
	if ( !info and PBS.Engine.Pending( h.name ) ) then return false end
	if ( !info ) then NoteGameLoop( h.entIndex, h.chan, h.name ) return true end
	if ( ( patch and !patch:IsPlaying() ) or ( h.entIndex != 0 and !IsValid( h.ent ) ) ) then return true end
	if ( patch ) then h.volume, h.pitch = patch:GetVolume(), patch:GetPitch() end   -- it may have faded in meanwhile
	h.start = ( now - h.since ) * math.max( 1, h.pitch or 100 ) / 100
	if ( !info.loops and h.start > info.seconds - 0.1 ) then return true end
	local pos, attached = PBS.Engine.SourcePosition( h.ent, h.eventPos, h.chan )
	h.pos, h.attach, h.fixed = pos, attached and vector_origin or nil, attached == true
	h.vel = IsValid( h.ent ) and !h.fixed and h.ent:GetVelocity() or nil
	h.arrived = true   -- it is being heard already: no wait for it to travel here
	local handle, why, gain = PlayLocal( h )
	if ( why == "busy" ) then   -- every voice taken: a loop waits for one, however long
		h.nextTry = now + VOICE_RETRY
		if ( info.loops ) then h.deadline = now + TAKEOVER_TIME end
		return false
	end
	if ( handle ) then
		h.cancelled = true   -- settled: RecordLocal needn't stop it again
		StopGameCopy( h.name, h.ent, h.entIndex, h.chan, h.eventPos )
		RecordLocal( h, handle, gain )
		stats.takenOver = stats.takenOver + 1
		Trace( "takeover", h.name, h.entIndex )
	end
	return true
end

C.AddHook( "EntityEmitSound", "pbs_capture_client", function( data )
	if ( C.reemitting or !PBS.Engine or !PBS.Engine.Ready() ) then return end

	local flags = data.Flags or 0
	local entIndex = Rules.EntityIndex( data.Entity )
	if ( PBS.Engine.UseVanilla() ) then
		local name, chan = data.SoundName or "", data.Channel or CHAN_AUTO
		local ctx = C.Context()
		local patch = ctx and ctx.patch
		if ( Rules.IsStop( flags ) ) then CancelHanded( entIndex, name, data.OriginalSoundName )
		elseif ( Rules.IsChange( flags ) and !patch ) then ChangeHanded( entIndex, name, data.Volume, data.Pitch )
		else
			ReplaceHanded( entIndex, chan, name, patch )
			if ( entIndex > 0 and chan != CHAN_AUTO and chan != CHAN_STATIC ) then   -- one of the server's: over for good
				for id, s in pairs( away ) do if ( s.entIndex == entIndex and s.chan == chan and !s.patch ) then StoppedHere( id, entIndex, s.name, chan ) end end
			end
			NoteGameLoop( entIndex, chan, name )
			-- A loop an add-on starts while you compare goes to PBS with the others.
			local known = !ctx or !Rules.Loops( name ) or Rules.Classify( data ) != "take" or ( PBS.Compat and PBS.Compat.DropForPBS( data ) )
			for _, h in ipairs( handed ) do if ( patch and h.patch == patch ) then known = true end end
			if ( !known ) then
				local at = Rules.Position( data )
				handed[ #handed + 1 ] = { kind = "local", name = name, ent = data.Entity, entIndex = entIndex, origName = data.OriginalSoundName, chan = chan, volume = data.Volume, pitch = data.Pitch, level = data.SoundLevel,
					flags = 0, patch = patch, eventPos = at, pos = at, ownDoppler = PBS.Compat and PBS.Compat.OwnDoppler( data.Entity, patch ), since = SysTime(), compared = true }
			end
		end
		return
	end
	local name = data.SoundName or ""
	local key = entIndex .. "|" .. name

	-- A stop ends every copy of the sound on the entity, as in Source (round 10: only the newest
	-- one stopped, and loops piled up).
	if ( Rules.IsStop( flags ) ) then
		local any = CancelHeldLocal( entIndex, name, data.OriginalSoundName )   -- a held one-shot never starts
		CancelTakeovers( entIndex, name, data.OriginalSoundName )
		for id, s in pairs( locals ) do
			if ( s.entIndex == entIndex and ( s.name == name or ( s.origName and s.origName == data.OriginalSoundName ) ) ) then StopSoundRecord( s, 0 ) locals[ id ] = nil any = true end
		end
		if ( any ) then return false end
		return
	end

	local ctx = C.Context()
	local patch = ctx and ctx.patch
	if ( Rules.IsChange( flags ) and !patch ) then
		local any = false
		for _, s in pairs( locals ) do
			if ( s.entIndex == entIndex and s.name == name ) then
				if ( s.ends != math.huge ) then s.ends = Now() + math.max( 0, s.ends - Now() ) * math.max( 1, s.pitch or 100 ) / math.max( 1, data.Pitch or 100 ) end   -- bent down it lasts longer
				s.vol, s.pitch = data.Volume, data.Pitch
				any = true
			end
		end
		for _, h in ipairs( takeovers ) do
			if ( h.entIndex == entIndex and h.name == name ) then h.volume, h.pitch = data.Volume, data.Pitch end   -- the game's until then
		end
		if ( any or ( fading[ key ] or 0 ) > Now() ) then return false end
		return
	end

	local class = Rules.Classify( data )
	if ( class != "take" ) then Trace( "vanilla: " .. class, name, entIndex, data ) return end

	-- A loop the game starts from its own code (no Lua call on the stack) is stopped from there
	-- too, which Lua never hears of (M0 audit, H-11): PBS would play it forever. Those stay
	-- vanilla. Test drop 6: the underwater ambience kept playing after surfacing.
	if ( !ctx and PBS.Engine.LoopsNow( name ) != false ) then
		Trace( "engine_loop", name, entIndex, data, "vanilla: the game stops it where PBS can't see" )
		NoteGameLoop( entIndex, data.Channel or CHAN_AUTO, name )
		return
	end
	-- Addon stand-ins for what PBS simulates (sh_compat.lua).
	if ( PBS.Compat and PBS.Compat.DropForPBS( data ) ) then
		Trace( "compat_drop", name, entIndex, data )
		return false
	end
	if ( C.AskGamemode( data ) == false ) then Trace( "muted", name, entIndex, data, "by the gamemode" ) return false end
	if ( isstring( data.SoundName ) and data.SoundName != name ) then
		name = data.SoundName
		key = entIndex .. "|" .. name
	end

	local ent = data.Entity
	local pos, attached = PBS.Engine.SourcePosition( ent, Rules.Position( data ) )
	local attach = attached and vector_origin or nil
	-- A bomb pack's blast reaching you (sh_compat.lua): from where the explosion was, not your
	-- head; attached to you, 60 units towards it, so it stays in that direction as you move.
	if ( PBS.Compat and PBS.Compat.inBlast and ent == LocalPlayer() ) then
		local eye = LocalPlayer():EyePos()
		local dir = PBS.Compat.BlastDirection( eye )
		if ( dir ) then pos, attach = eye + dir * 60, dir * 60 end
		Trace( dir and "blast_directed" or "blast_undirected", name, entIndex )
	end
	local fixed = attach != nil
	local blast = ( data.SoundLevel or 0 ) >= 120 and Relay.IsExplosion( name )
	local arrived = PBS.Compat and PBS.Compat.ArrivesDelayed( data, ctx and ctx.route ) or false
	if ( blast and !fixed ) then
		if ( PBS.Compat ) then PBS.Compat.NoteBlast( pos ) end
		PBS.Engine.Blast( pos, data.SoundLevel, arrived )
	end
	local h = {
		kind = "local", name = name, ent = ent, entIndex = entIndex, origName = data.OriginalSoundName, chan = data.Channel or CHAN_AUTO,
		volume = data.Volume, pitch = data.Pitch, level = data.SoundLevel, flags = flags, patch = patch, data = data,
		pos = pos, eventPos = Rules.Position( data ), vel = IsValid( ent ) and !fixed and ent:GetVelocity() or nil, attach = attach, fixed = fixed,
		blast = blast or ( fixed and PBS.Compat and PBS.Compat.inBlast == true ),
		-- Already late or bent by its addon (sh_compat.lua: LVS, WAC).
		arrived = arrived, ownDoppler = PBS.Compat and PBS.Compat.OwnDoppler( ent, patch ),
	}
	local handle, why, gain = PlayLocal( h )
	if ( why == "busy" ) then
		stats.busyDrops = stats.busyDrops + 1
		Trace( "busy", name, entIndex, data )
		if ( Endless( name ) ) then RecordLocal( h, nil )
		else ReplaceOnChannel( entIndex, h.chan, name, patch ) end   -- not heard, but it ends what it would have
		return false
	end
	if ( handle ) then
		Trace( "local", name, entIndex, data, fixed and "attached to you" or nil )
		RecordLocal( h, handle, gain )
		recentLocal[ key ] = Now()
		return false
	end

	-- Not decoded yet. A patch or a loop stays plain vanilla under its own name, so the game's own
	-- stop (or the patch's) still reaches it, until PBS has its file and takes it over (beta12). A
	-- one-shot waits up to HOLD_TIME for PBS if its file is loading, else plays vanilla with ')'
	-- (direction kept).
	if ( patch or Rules.Loops( name ) ) then
		Trace( "vanilla", name, entIndex, data, "not decoded yet" )
		ReplaceOnChannel( entIndex, h.chan, name, patch )
		if ( takeLoops:GetBool() and PBS.Engine.Pending( name ) ) then
			h.since = Now()
			h.deadline = h.since + TAKEOVER_TIME
			takeovers[ #takeovers + 1 ] = h
		else
			NoteGameLoop( entIndex, h.chan, name )
		end
		return
	end
	recentLocal[ key ] = Now()   -- the server's relayed copy (if any) is the same sound
	if ( PBS.Engine.Pending( name ) ) then
		h.deadline = Now() + HOLD_TIME
		held[ #held + 1 ] = h
		stats.held = stats.held + 1
		Trace( "hold", name, entIndex, data, "waiting for PBS to decode" )
	else
		LocalFallback( h )
	end
	return false
end )

-- Entity:StopSound on this client stops every copy of that sound on the entity, the server's
-- included, as it would in vanilla (addons stop their pills' and weapons' loops this way).
function C.OnStopSound( ent, name )
	local entIndex = Rules.EntityIndex( ent )
	CancelHanded( entIndex, name, name )
	CancelHeldLocal( entIndex, name, name )
	CancelTakeovers( entIndex, name, name )
	for id, s in pairs( locals ) do
		if ( s.entIndex == entIndex and ( s.name == name or s.origName == name ) ) then StopSoundRecord( s, 0 ) locals[ id ] = nil end
	end
	for id, s in pairs( relayed ) do
		-- (A held start is just dropped: RetryRelayed sees its slot is gone.)
		if ( s.ent == ent and IsValid( ent ) and s.name == name ) then
			if ( !s.holding ) then StopSoundRecord( s, 0 ) end
			relayed[ id ] = nil
			if ( s.lifecycle and s.ends == math.huge ) then StoppedHere( id, entIndex, name, s.chan ) end
		end
	end
	if ( PBS.Engine and PBS.Engine.UseVanilla() ) then
		for id, s in pairs( away ) do
			if ( s.entIndex == entIndex and s.name == name ) then StoppedHere( id, entIndex, name, s.chan ) end
		end
	end
end

function C.OnPatchStop( patch, fade )
	if ( C.reemitting ) then return end   -- PBS's own (HandOver)
	-- Told to fade out once more while it does (some add-ons say so every frame): the game's fade takes
	-- that much longer.
	local fades = fadingKey[ patch ]
	if ( fades and ( fade or 0 ) > 0 and ( fading[ fades ] or 0 ) > Now() ) then fading[ fades ] = Now() + fade + 0.2 end
	for i = #handed, 1, -1 do if ( handed[ i ].patch == patch ) then table.remove( handed, i ) end end
	for _, h in ipairs( takeovers ) do if ( h.patch == patch ) then h.cancelled = true end end
	for key, s in pairs( locals ) do
		if ( s.patch == patch ) then
			StopSoundRecord( s, fade )
			locals[ key ] = nil
			if ( ( fade or 0 ) > 0 ) then
				fadingKey[ patch ] = s.entIndex .. "|" .. s.name
				fading[ fadingKey[ patch ] ] = Now() + fade + 0.2
			end
		end
	end
end

-- An entity removed while its sound plays: one-shots play on where it was, as in vanilla (a
-- bomb plays its explosion and removes itself at once; removal test, 2026-10-12: vanilla kept
-- the explosion going, PBS had cut it). Loops stop: vanilla would leave them playing forever.
PBS.Hook( "EntityRemoved", "pbs_relay", function( ent, fullUpdate )
	if ( fullUpdate ) then
		-- After a hitch in the connection everything is made anew under the same number: its loops go
		-- along with it again once it is back (UpdateSounds; not at once, or it finds the old one).
		for _, tbl in ipairs( { relayed, locals } ) do
			for _, s in pairs( tbl ) do if ( s.ent == ent ) then s.ent, s.wasHere, s.findAt = NULL, nil, Now() + 0.1 end end
		end
		return
	end
	if ( next( gameLoops ) ) then
		local its = "^" .. ent:EntIndex() .. "|"
		for key in pairs( gameLoops ) do if ( string.find( key, its ) ) then gameLoops[ key ] = nil end end
	end
	for id, s in pairs( relayed ) do
		-- (A vanilla copy played while the file was still loading: whether it loops is known by now.)
		-- Only this entity's records are asked (round 14: every record was, with two Engine.Info calls
		-- for a vanilla one, on every removal).
		if ( s.ent == ent ) then
			local loops = s.lifecycle or s.ends == math.huge or ( s.vanilla and PBS.Engine.Info( s.name ) and PBS.Engine.Info( s.name ).loops )
			if ( loops ) then StopSoundRecord( s, 0.05 ) relayed[ id ] = nil end
		end
	end
	for key, s in pairs( locals ) do
		if ( s.ent == ent and ( s.patch or s.ends == math.huge ) ) then StopSoundRecord( s, 0.05 ) locals[ key ] = nil end
	end
end )

-- Follow moving entities, apply volume/pitch changes, forget finished one-shots. Each sound 30
-- times a second (the engine eases in between): every update reads the entity's position and
-- velocity, and those make Lua garbage.
local UPDATE_INTERVAL = 1 / 30

-- With every voice taken the quietest gives way. A loop (an engine at idle, a fire) gets one again when
-- there is room, going on from where it would be; until beta13 it stayed silent until its addon
-- started it anew.
-- One that soon loses it again waits longer each time: with more loops than voices they would
-- otherwise take each other's in turn, all of them flickering.
local VOICE_CHECK, VOICE_RETRY_MOST, VOICE_KEPT = 0.5, 8, 3
local function Revive( s, now )
	s.nextVoice = now + ( s.retry or VOICE_RETRY )
	if ( ( s.vol or 1 ) < 0.004 or !s.lifecycle and ( s.entIndex or 0 ) != 0 and !IsValid( s.ent ) ) then return end
	local live = IsValid( s.ent ) and !s.ent:IsDormant()
	local pos, attached = s.seenAt or s.pos, false
	if ( live ) then pos, attached = PBS.Engine.SourcePosition( s.ent, s.pos, s.chan ) end
	if ( !pos ) then return end
	local handle, _, gain = PBS.Engine.Play( s.name, pos, live and s.ent:GetVelocity() or vector_origin, { level = s.level, pitch = s.pitch, volume = s.vol, chan = s.chan, ent = s.ent,
		attach = attached and vector_origin or nil, ownDoppler = s.ownDoppler, start = ( now - s.started ) * math.max( 1, s.pitch or 100 ) / 100, arrived = true } )
	if ( !handle ) then return end
	s.handle, s.lost, s.nextUpdate, s.gain, s.since = handle, nil, nil, gain, now
	s.heardVol, s.heardPitch = s.vol, s.pitch
	s.attached, s.fixed, s.nextVoice = attached, s.fixed and attached or nil, now + VOICE_CHECK
	stats.revived = stats.revived + 1
end

local function HasVoice( s, now )
	s.nextVoice = now + VOICE_CHECK
	if ( PBS.module.VoiceAlive( s.handle ) ) then
		if ( s.retry and now - s.since > VOICE_KEPT ) then s.retry = nil end
		return true
	end
	if ( s.since and now - s.since <= VOICE_KEPT ) then
		s.retry = math.min( VOICE_RETRY_MOST, 2 * ( s.retry or VOICE_RETRY ) )
		s.nextVoice = now + s.retry
	end
	return false
end

-- A sound's volume and pitch as they are now, where it is now.
local function Follow( s, pos, vel, inWater )
	local gain = s.gain or 1
	PBS.Engine.Update( s.handle, pos, vel, math.min( 1, s.vol or 1 ) * gain, s.pitch, gain > 1 and 2 or nil, inWater )
end

local due = {}   -- relayed loops the game plays for now
local function UpdateSounds( tbl, now )
	for k, s in pairs( tbl ) do
		-- Started on something this client had never seen (a car on the other side of the map): the sound
		-- goes along with it once it is here. Only loops: the number of something gone is given out again.
		local lasts = s.lifecycle or s.ends == math.huge
		if ( lasts and ( s.entIndex or 0 ) > 0 and !IsValid( s.ent ) and !s.wasHere and now >= ( s.findAt or 0 ) ) then
			local ent = Entity( s.entIndex )
			if ( IsValid( ent ) ) then s.ent = ent end
		end
		if ( lasts and !s.wasHere and IsValid( s.ent ) ) then s.wasHere = true end
		if ( s.takeover ) then
			due[ #due + 1 ] = s   -- after this: taking over writes a new record
		elseif ( now > s.ends ) then
			tbl[ k ] = nil
		elseif ( s.lost ) then
			if ( now >= ( s.nextVoice or 0 ) ) then Revive( s, now ) end
		elseif ( s.handle and s.ends == math.huge and now >= ( s.nextVoice or 0 ) and !HasVoice( s, now ) ) then
			s.handle, s.lost = nil, true
		elseif ( s.handle and now >= ( s.nextUpdate or 0 ) and !IsValid( s.ent ) ) then
			-- A sound of the world's own, or one whose entity is gone: it stays where it is, but may fade.
			s.nextUpdate = now + UPDATE_INTERVAL
			if ( s.pos and !s.attached and ( s.vol != s.heardVol or s.pitch != s.heardPitch ) ) then
				Follow( s, s.seenAt or s.pos, vector_origin )
				s.heardVol, s.heardPitch = s.vol, s.pitch
			end
		elseif ( s.handle and now >= ( s.nextUpdate or 0 ) ) then
			s.nextUpdate = now + UPDATE_INTERVAL
			s.heardVol, s.heardPitch = s.vol, s.pitch
			if ( s.attached ) then
				-- Volume and pitch only: it follows the listener, and is under water when they are (not when
				-- the map's 0 0 0 is: until beta13 your own sounds were dull and faint on such maps).
				Follow( s, vector_origin, vector_origin, PBS.Engine.submerged == true )
			elseif ( s.ent:IsDormant() ) then
				-- Out of the PVS: GetPos() is stale, so don't follow it; the sound stays where it was
				-- last seen, else where its event put it (volume and pitch still apply).
				Follow( s, s.seenAt or s.pos or s.ent:GetPos(), vector_origin )
			elseif ( !s.fixed ) then
				-- Valid and not dormant: no fallback position to read (round 14).
				local at = PBS.Engine.LivePosition( s.ent, s.chan )
				if ( s.ends == math.huge ) then s.seenAt = at end
				Follow( s, at, s.ent:GetVelocity() )
			end
		end
	end
end

-- Held first plays: retried every frame until PBS can play them, they are stopped, or HOLD_TIME
-- runs out (then vanilla).
local function RetryHeld()
	local i = 1
	while ( i <= #held ) do
		local h = held[ i ]
		local done
		if ( h.kind == "relayed" ) then done = RetryRelayed( h ) else done = RetryLocal( h ) end
		if ( done ) then table.remove( held, i ) else i = i + 1 end
	end
end

PBS.Hook( "Think", "pbs_relay_update", function()
	local now = Now()
	if ( #held > 0 ) then RetryHeld() end
	UpdateSounds( relayed, now )
	UpdateSounds( locals, now )
	if ( #due > 0 ) then
		local list = due
		due = {}
		for _, s in ipairs( list ) do TakeOverRelayed( s, now ) end
	end
	for i = #takeovers, 1, -1 do
		if ( TakeOverLocal( takeovers[ i ], now ) ) then table.remove( takeovers, i ) end
	end

	if ( #pending > 0 ) then
		for i = #pending, 1, -1 do
			if ( now - pending[ i ].t > PENDING_TIMEOUT ) then
				table.remove( pending, i )
				stats.unknownIds = stats.unknownIds + 1
			end
		end
	end
	for key, t in pairs( recentLocal ) do if ( now - t > 1 ) then recentLocal[ key ] = nil end end
	for key, over in pairs( fading ) do if ( now > over ) then fading[ key ] = nil end end
end )
