-- Server relay (plan A5.2, A6, A7). Takes over sounds the server plays, sends them as numbered,
-- batched events to clients running PBS, and plays a vanilla copy to everyone else in the
-- sound's audience. Nothing is suppressed unless at least one PBS client would hear it.

local N, Rules, C = PBS.Net, PBS.Rules, PBS.Capture

local relayCvar = GetConVar( "pbs_relay" )   -- sh_protocol.lua (replicated, so the settings window shows it)
local lossCvar = CreateConVar( "pbs_relay_test_loss", "0", 0, "Testing only: fraction of relay events (including stops) to drop.", 0, 1 )

local BUDGET_BYTES, BUDGET_EVENTS = 1000, 48    -- per client per tick, unreliable (plan A6)
local RELIABLE_EVENTS_PER_TICK = 200
local CHANGE_INTERVAL = 0.1                      -- coalesce volume/pitch changes to 10 per second
local LIVE_INTERVAL = 2

local ready = {}            -- [ply] = true once the client runs PBS with our protocol
local paused = {}           -- [ply] = true: they ran it, and compare or have it off for now
local soundIds, soundNames, nextSound = {}, {}, 1
local registered = {}       -- [ply] = { [soundId] = true }
local loopingNames = {}     -- wave name -> true, reported by clients from cue points
local loopingCount = 0
local loopReports = {}      -- [ply] = names they had taken this map
local MAX_LOOPING_NAMES, MAX_LOOP_REPORTS = 2048, 256
local instances = {}        -- [inst id] = instance
local byKey = {}            -- "entIndex|name" -> instance
local byEnt = {}            -- entIndex -> { [inst id] = true }
local byPatch = setmetatable( {}, { __mode = "k" } )
local nextInst = 1
-- One-shots by when they end, in tenths of a second (round 14: Tick looked at every instance, every
-- tick, for the few that had ended). firstSlot: no slot before it holds any.
local SLOT = 0.1
local ending, firstSlot = {}, math.huge
local unsettled = {}        -- [instance] = when its volume or pitch last changed: the last change is sent once more, for sure
local queues = {}

local stats = { taken = 0, reemits = 0, sentBytes = 0, sentEvents = 0, dropped = 0, ticks = 0, maxTickBytes = 0, testDropped = 0 }
PBS.RelayStats = stats

function PBS.RelayReady( ply ) return ready[ ply ] == true end
function PBS.RelayAnyReady() return next( ready ) != nil end   -- anyone running PBS at all

local function Queue( ply )
	local q = queues[ ply ]
	if ( !q ) then q = { ev = {}, evr = {}, reg = {} } queues[ ply ] = q end
	return q
end

local function SoundId( name )
	local id = soundIds[ name ]
	if ( !id ) then
		id = nextSound
		nextSound = nextSound % 65535 + 1
		soundIds[ name ] = id
		soundNames[ id ] = name
	end
	return id
end

local function Register( ply, id )
	registered[ ply ] = registered[ ply ] or {}
	if ( !registered[ ply ][ id ] ) then
		registered[ ply ][ id ] = true
		local q = Queue( ply )
		q.reg[ #q.reg + 1 ] = id
	end
end

-- Sound names each entity class relayed this session (at most CLASS_SOUNDS_MAX per class). When a
-- new entity of that class spawns, PBS clients get them as registrations, which preload them
-- (cl_relay.lua's REG handler): the second Nosey or Bon then starts its long voice and kill
-- sounds through PBS from the first play, instead of vanilla (round 11: names built inside
-- functions are invisible to the client's table scan, cl_sounds.lua PreloadClass).
local CLASS_SOUNDS_MAX = 64
local classSounds = {}      -- [class] = { list of names, [name] = true }

local function RememberClassSound( ent, name )
	if ( !IsValid( ent ) or ent:IsPlayer() or ent:IsWorld() ) then return end   -- players and the world spawn too rarely to matter
	local class = ent:GetClass()
	local rec = classSounds[ class ]
	if ( !rec ) then rec = { names = {}, has = {} } classSounds[ class ] = rec end
	if ( rec.has[ name ] or #rec.names >= CLASS_SOUNDS_MAX ) then return end
	rec.has[ name ] = true
	rec.names[ #rec.names + 1 ] = name
end

local function Lifecycle( inst )
	return inst.patch != nil or inst.loops or loopingNames[ inst.name ] == true
end

-- The instances playing on an entity.
local function OnEntity( entIndex )
	local list = {}
	for id in pairs( byEnt[ entIndex ] or {} ) do
		local inst = instances[ id ]
		if ( inst ) then list[ #list + 1 ] = inst end
	end
	return list
end

local function Named( inst, name )
	return name != nil and name != "" and ( inst.name == name or inst.origName == name )
end

-- Loops the game starts from its own code are stopped from there too, and that never reaches
-- Lua (M0 audit, H-11): an elevator's hum played on forever (round 10). PBS takes such a loop
-- only when it can tell from the entity when the game would stop it: a moving brush (doors,
-- elevators, trains, fans) plays its loop while it moves, an ambient_generic while active.
-- Anything else stays vanilla.
local function Watcher( ent )
	if ( !IsValid( ent ) ) then return nil end
	if ( ent:GetClass() == "ambient_generic" ) then
		if ( ent:GetInternalVariable( "m_fActive" ) == nil ) then return nil end
		return function( e ) return e:GetInternalVariable( "m_fActive" ) == true end
	end
	if ( ent:GetMoveType() == MOVETYPE_PUSH ) then
		return function( e )
			local a = e:GetLocalAngularVelocity()
			return e:GetVelocity():LengthSqr() > 1 or math.abs( a.p ) + math.abs( a.y ) + math.abs( a.r ) > 0.5
		end
	end
	return nil
end

local function Forget( inst )
	instances[ inst.id ] = nil
	if ( byKey[ inst.key ] == inst ) then byKey[ inst.key ] = nil end
	if ( inst.keyOrig and byKey[ inst.keyOrig ] == inst ) then byKey[ inst.keyOrig ] = nil end
	if ( byEnt[ inst.entIndex ] ) then byEnt[ inst.entIndex ][ inst.id ] = nil end
	if ( inst.patch ) then byPatch[ inst.patch ] = nil end
end

-- Its events that wait for this tick's unreliable batch are dropped; true when its start was one of
-- them, so that player never heard of it.
local function Unqueue( q, id )
	local start = false
	for i = #q.ev, 1, -1 do
		local e = q.ev[ i ].e
		if ( e.inst == id ) then
			start = start or e.type == N.START
			table.remove( q.ev, i )
		end
	end
	return start
end

-- To everyone who hears it through PBS: it ends, over so many seconds.
local function SendStop( inst, fade )
	for ply in pairs( inst.players ) do
		if ( IsValid( ply ) and ready[ ply ] ) then
			local q = Queue( ply )
			-- (Stopped in the tick it started: the stop goes out before the start, which then played on.)
			if ( !Unqueue( q, inst.id ) ) then q.evr[ #q.evr + 1 ] = { type = N.STOP, inst = inst.id, fade = fade or 0 } end
		end
	end
end

local function StopInstance( inst, fade )
	unsettled[ inst ] = nil
	SendStop( inst, fade )
	-- Stop the vanilla copy too.
	if ( inst.vanillaPlayers and #inst.vanillaPlayers > 0 ) then
		local rf = RecipientFilter()
		for _, p in ipairs( inst.vanillaPlayers ) do if ( IsValid( p ) ) then rf:AddPlayer( p ) end end
		C.reemitting = true
		EmitSound( inst.name, inst.pos, inst.entIndex, inst.chan or CHAN_AUTO, 0, 75, 4 --[[ SND_STOP ]], 100, 0, rf )
		C.reemitting = false
	end
	Forget( inst )
end

-- An instance's volume and pitch as they are now, to everyone who hears it.
local function SendChange( inst, reliable )
	inst.lastChange = SysTime()
	local e = { type = N.UPDATE, inst = inst.id, vol = inst.vol, pitch = inst.pitch }
	for ply in pairs( inst.players ) do
		if ( IsValid( ply ) and ready[ ply ] ) then
			local q = Queue( ply )
			if ( reliable ) then q.evr[ #q.evr + 1 ] = e else q.ev[ #q.ev + 1 ] = { e = e, prio = 1000 } end
		end
	end
	-- Players without PBS: their copy changes as the game would have changed it.
	if ( inst.vanillaPlayers and #inst.vanillaPlayers > 0 and ( inst.vol != inst.vanillaVol or inst.pitch != inst.vanillaPitch ) ) then
		inst.vanillaVol, inst.vanillaPitch = inst.vol, inst.pitch
		local rf = RecipientFilter()
		for _, p in ipairs( inst.vanillaPlayers ) do if ( IsValid( p ) ) then rf:AddPlayer( p ) end end
		C.reemitting = true
		EmitSound( inst.name, inst.pos, inst.entIndex, inst.chan or CHAN_AUTO, inst.vol, inst.level or 75, 3 --[[ SND_CHANGE_VOL, SND_CHANGE_PITCH ]], inst.pitch, 0, rf )
		C.reemitting = false
	end
end

-- Who would hear the sound in vanilla: the explicit filter of the Lua call if there was one,
-- otherwise the potentially-audible set within Source's attenuation range, as
-- CPASAttenuationFilter does. The predicting player is left out (they heard their own copy).
local function Audience( data, pos, level )
	local ctx = C.Context()
	local list
	if ( ctx and ctx.filter ) then
		list = ctx.filter
	else
		local rf = RecipientFilter()
		rf:AddPAS( pos )
		list = {}
		level = level or data.SoundLevel or 75
		local maxDist = level > 0 and 2000 / ( level > 50 and 20 / ( level - 50 ) or 4 ) or math.huge
		for _, ply in ipairs( rf:GetPlayers() ) do
			if ( ply:EyePos():Distance( pos ) <= maxDist ) then list[ #list + 1 ] = ply end
		end
	end

	-- Bots don't hear anything, and the predicting player already heard their own copy.
	local predicting = GetPredictionPlayer()
	local out = {}
	for _, ply in ipairs( list ) do
		if ( IsValid( ply ) and !ply:IsBot() and ply != predicting ) then out[ #out + 1 ] = ply end
	end
	return out
end

local function Priority( level, pos, ply )
	local metres = math.max( 1, ply:EyePos():Distance( pos ) * 0.0254 )
	return ( level or 75 ) - 20 * math.log10( metres )
end

local function Reemit( data, pos, entIndex, players )
	local rf = RecipientFilter()
	for _, p in ipairs( players ) do rf:AddPlayer( p ) end
	C.reemitting = true
	EmitSound( data.SoundName, pos, entIndex, data.Channel or CHAN_AUTO, data.Volume or 1, data.SoundLevel or 75, data.Flags or 0, data.Pitch or 100, data.DSP or 0, rf )
	C.reemitting = false
	stats.reemits = stats.reemits + 1
end

-- A sound on an entity's channel replaces what played on that channel, as in Source
-- (CHAN_STATIC never does; plan A7). On CHAN_AUTO the same sound again plays alongside the
-- first, as in Source (in-game check 2026-11-02, reports/raw/r11_vanilla), unless it loops:
-- a loop replaces itself. World sounds (entity 0) never replace each other, and a patch
-- replaces itself.
local function ReplaceOnChannel( entIndex, chan, name, loops, patch )
	if ( chan != CHAN_STATIC and entIndex != 0 ) then
		for _, other in ipairs( OnEntity( entIndex ) ) do
			if ( other.chan != CHAN_STATIC and ( chan == CHAN_AUTO and other.name == name and ( loops or other.loops ) or chan != CHAN_AUTO and other.chan == chan ) ) then StopInstance( other, 0.02 ) end
		end
	end
	if ( patch and byPatch[ patch ] ) then StopInstance( byPatch[ patch ], 0.02 ) end
end

-- A sound the game plays to these players ends, for them alone, what they heard on its channel: whoever
-- of them is only comparing doesn't get that loop back. (Someone out of its reach still hears the loop.)
local function ReplaceFor( players, entIndex, chan, name, loops, patch )
	if ( chan == CHAN_STATIC or entIndex == 0 ) then return end
	for _, other in ipairs( OnEntity( entIndex ) ) do
		if ( other.vanillaPlayers and other.chan != CHAN_STATIC and !( patch and other.patch == patch )
			and ( chan == CHAN_AUTO and other.name == name and ( loops or other.loops ) or chan != CHAN_AUTO and other.chan == chan ) ) then
			for _, ply in ipairs( players ) do table.RemoveByValue( other.vanillaPlayers, ply ) end
			if ( #other.vanillaPlayers == 0 and next( other.players ) == nil ) then   -- nobody left who hears it
				unsettled[ other ] = nil
				Forget( other )
			end
		end
	end
end

-- Loops the game plays itself (started while nobody ran PBS, or left to it), by entity and channel (on
-- CHAN_AUTO by name: there only the same loop ends it): a sound there ends them, as in Source, but
-- the game never hears of one that PBS takes, and they played on for good.
local gameLoops = {}
local function LoopKey( chan, name ) return chan == CHAN_AUTO and "auto|" .. name or chan end
local function NoteGameLoop( entIndex, chan, name )
	if ( entIndex == 0 or chan == CHAN_STATIC ) then return end
	local on = gameLoops[ entIndex ]
	if ( Rules.Loops( name ) or loopingNames[ name ] == true ) then
		if ( !on ) then on = {} gameLoops[ entIndex ] = on end
		on[ LoopKey( chan, name ) ] = name
	elseif ( on ) then
		on[ LoopKey( chan, name ) ] = nil
	end
end
local function EndGameLoop( entIndex, chan, new, pos, players )
	local on = gameLoops[ entIndex ]
	local name = on and on[ LoopKey( chan, new ) ]
	if ( !name ) then return end
	on[ LoopKey( chan, new ) ] = nil
	local rf = RecipientFilter()
	for _, ply in ipairs( players ) do rf:AddPlayer( ply ) end
	C.reemitting = true
	EmitSound( name, pos, entIndex, chan, 0, 75, 4 --[[ SND_STOP ]], 100, 0, rf )
	C.reemitting = false
end

-- A sound PBS plays or, for a loop, may play later: its record, with nobody hearing it yet.
local function NewInstance( data, name, entIndex, pos, chan, volume, level, patch, loops, watch )
	-- A free id (round 14): ids wrap at 65,535 while a long-lived loop keeps its own, and a reused
	-- one made the client drop that loop's record without stopping it (it played on for good).
	local id, tries = nextInst, 0
	while ( instances[ id ] and tries < 65535 ) do id, tries = id % 65535 + 1, tries + 1 end
	local inst = {
		id = id, key = entIndex .. "|" .. name, name = name, origName = data.OriginalSoundName, entIndex = entIndex, pos = pos, chan = chan,
		keyOrig = data.OriginalSoundName and ( entIndex .. "|" .. data.OriginalSoundName ) or nil,
		vol = volume or 1, pitch = data.Pitch or 100, level = level, patch = patch, loops = loops, watch = watch, ent = data.Entity, lastActive = CurTime(), players = {}, created = CurTime(),
	}
	nextInst = id % 65535 + 1
	instances[ inst.id ] = inst
	byKey[ inst.key ] = inst
	if ( inst.keyOrig ) then byKey[ inst.keyOrig ] = byKey[ inst.keyOrig ] or inst end
	byEnt[ entIndex ] = byEnt[ entIndex ] or {}
	byEnt[ entIndex ][ inst.id ] = true
	if ( patch ) then byPatch[ patch ] = inst end

	-- (Played low it lasts longer. A length the server can't read, for want of the file: a minute, so a
	-- stop still finds it.)
	-- (It takes the file's name without the characters in front that say how it is played.)
	local ok, duration = pcall( SoundDuration, ( string.gsub( name, "^[%*%?!#><%^@%)}]+", "" ) ) )
	local known = ok and isnumber( duration ) and duration > 0
	inst.expires = CurTime() + ( known and duration / math.Clamp( ( data.Pitch or 100 ) / 100, 0.1, 2.55 ) or 60 ) + 1
	-- A patch may be faded and bent and stopped much later, so it is kept; but one that plays a file to
	-- its end is over then, and add-ons that make a new one for every shot never stop them.
	if ( patch and known and !loops and PBS.ServerReads( name ) ) then
		inst.finite = true
		inst.expires = inst.expires + duration + 5
	end
	local slot = math.floor( inst.expires / SLOT )
	ending[ slot ] = ending[ slot ] or {}
	table.insert( ending[ slot ], inst )
	firstSlot = math.min( firstSlot, slot )
	return inst
end

-- A loop that starts while whoever runs PBS only compares, or has it off for now: the game plays it, and
-- it is noted like the ones handed over, so it comes back to PBS with them. players: who hears it.
local function NoteForLater( data, entIndex, name, patch, players )
	if ( next( paused ) == nil and relayCvar:GetBool() ) then return false end
	if ( !Rules.Loops( name ) and loopingNames[ name ] != true or Rules.Classify( data ) != "take" ) then return false end
	local watch
	if ( !C.Context() ) then
		watch = Watcher( data.Entity )
		if ( !watch ) then return false end
	end
	if ( patch and byPatch[ patch ] ) then return true end
	local pos = Rules.Position( data )
	players = players or Audience( data, pos )
	local back = false
	for _, ply in ipairs( players ) do back = back or paused[ ply ] or ready[ ply ] end
	if ( !back ) then return false end
	local inst = NewInstance( data, name, entIndex, pos, data.Channel or CHAN_AUTO, data.Volume, data.SoundLevel, patch, true, watch )
	inst.vanillaPlayers = players
	inst.vanillaVol, inst.vanillaPitch = inst.vol, inst.pitch
	return true
end
-- A sound the game plays and PBS leaves to it.
local function LeaveToGame( data, entIndex, name, patch, players )
	if ( !NoteForLater( data, entIndex, name, patch, players ) ) then NoteGameLoop( entIndex, data.Channel or CHAN_AUTO, name ) end
end

local function OnEmit( data )
	if ( C.reemitting ) then return end
	-- With nobody on PBS just now (or pbs_relay 0) only the loops handed to the game matter
	-- (SwitchLoops): their stops and changes, and what replaces them, so none comes back that has ended.
	local nobody = next( ready ) == nil or !relayCvar:GetBool()
	if ( nobody and next( instances ) == nil ) then
		local ctx = C.Context()
		if ( ( data.Flags or 0 ) == 0 or ctx and ctx.patch ) then LeaveToGame( data, Rules.EntityIndex( data.Entity ), data.SoundName or "", ctx and ctx.patch ) end
		return
	end

	local flags = data.Flags or 0
	local entIndex = Rules.EntityIndex( data.Entity )
	local name = data.SoundName or ""
	local T = PBS.Trace and PBS.Trace.on and PBS.Trace or nil   -- pbs_trace (sh_trace.lua)

	-- A stop ends every copy of that sound on the entity, as in Source (only the newest one
	-- stopped before, and a pill's footsteps piled up; round 10).
	if ( Rules.IsStop( flags ) ) then
		local any = false
		for _, inst in ipairs( OnEntity( entIndex ) ) do
			if ( Named( inst, name ) or Named( inst, data.OriginalSoundName ) ) then StopInstance( inst, 0 ) any = true end
		end
		if ( T ) then T.Note( any and "stop" or "vanilla: stop", data ) end
		if ( any ) then return false end
		return
	end

	-- CSoundPatch starts arrive with change flags set; anything else with change flags
	-- updates a sound that is already playing.
	local ctx = C.Context()
	local patch = ctx and ctx.patch
	if ( Rules.IsChange( flags ) and !patch ) then
		local any = false
		local now = SysTime()
		for _, inst in ipairs( OnEntity( entIndex ) ) do
			if ( Named( inst, name ) or Named( inst, data.OriginalSoundName ) ) then
				any = true
				inst.vol, inst.pitch = data.Volume or inst.vol, data.Pitch or inst.pitch
				unsettled[ inst ] = now
				if ( now - ( inst.lastChange or 0 ) >= CHANGE_INTERVAL ) then SendChange( inst ) end
			end
		end
		if ( !any ) then if ( T ) then T.Note( "vanilla: change", data, "a sound PBS isn't playing (a game patch starts like this)" ) end return end   -- a vanilla sound changing: leave it to vanilla
		return false
	end

	-- What still fades out there under this name is over now, also for whoever has the game's copy: the stop
	-- at the end of that fade goes by name, and would end the new sound.
	for _, inst in ipairs( OnEntity( entIndex ) ) do
		if ( inst.fadeEnds and ( patch and inst.patch == patch or inst.name == name and inst.chan == ( data.Channel or CHAN_AUTO ) ) ) then StopInstance( inst, 0 ) end
	end

	if ( nobody ) then
		ReplaceOnChannel( entIndex, data.Channel or CHAN_AUTO, name, Rules.Loops( name ) or loopingNames[ name ] == true, patch )
		LeaveToGame( data, entIndex, name, patch )
		return
	end

	local class = Rules.Classify( data )
	local speech = class == "speech" and Rules.TakeSpeech()
	if ( class != "take" and !speech ) then if ( T ) then T.Note( "vanilla: " .. class, data ) end return end

	local loops = Rules.Loops( name ) or loopingNames[ name ] == true
	local watch
	if ( loops and !ctx ) then
		watch = Watcher( data.Entity )
		if ( !watch ) then
			stats.engineLoopsVanilla = ( stats.engineLoopsVanilla or 0 ) + 1
			NoteGameLoop( entIndex, data.Channel or CHAN_AUTO, name )
			if ( T ) then T.Note( "engine_loop", data, "vanilla: the game stops it where PBS can't see" ) end
			return
		end
	end

	if ( C.AskGamemode( data ) == false ) then if ( T ) then T.Note( "muted", data, "by the gamemode" ) end return false end
	if ( isstring( data.SoundName ) and data.SoundName != name ) then
		name = data.SoundName
	end

	local pos = Rules.Position( data )
	-- Physics impacts are as loud as they were hard (sv_impacts.lua); vanilla copies stay vanilla.
	local level, volume, impact = data.SoundLevel, data.Volume, nil
	if ( !speech and PBS.Impacts and PBS.Impacts.IsImpact( data ) ) then level, volume, impact = PBS.Impacts.Adjust( data, pos ) end
	if ( PBS.RelayObserver ) then PBS.RelayObserver( data, pos, level, volume, impact ) end

	local pbsPlayers, vanillaPlayers = {}, {}
	for _, ply in ipairs( Audience( data, pos, level ) ) do
		if ( ready[ ply ] ) then pbsPlayers[ #pbsPlayers + 1 ] = ply else vanillaPlayers[ #vanillaPlayers + 1 ] = ply end
	end
	if ( #pbsPlayers == 0 ) then
		ReplaceFor( vanillaPlayers, entIndex, data.Channel or CHAN_AUTO, name, loops, patch )
		LeaveToGame( data, entIndex, name, patch, vanillaPlayers )
		if ( T ) then T.Note( "vanilla: nobody with PBS hears it", data ) end
		return
	end
	-- Addon stand-ins for what PBS simulates (sh_compat.lua): players running PBS don't get them.
	local dropped = 0
	for i = #pbsPlayers, 1, -1 do
		if ( PBS.Compat and PBS.Compat.DropForPBS( data, pbsPlayers[ i ] ) ) then
			table.remove( pbsPlayers, i )
			dropped = dropped + 1
		end
	end
	if ( dropped > 0 and #pbsPlayers == 0 ) then
		if ( #vanillaPlayers > 0 ) then Reemit( data, pos, entIndex, vanillaPlayers ) end
		stats.compatDropped = ( stats.compatDropped or 0 ) + 1
		if ( T ) then T.Note( "compat_drop", data ) end
		return false
	end
	-- Speech keeps a quiet vanilla copy for everyone (lip sync, captions), so with anyone
	-- who doesn't run PBS in earshot it stays fully vanilla.
	-- (It still ends the line before it, which PBS may be playing: the two lines may have reached
	-- different players.)
	local chan = data.Channel or CHAN_AUTO
	ReplaceOnChannel( entIndex, chan, name, loops, patch )
	if ( speech and #vanillaPlayers > 0 ) then if ( T ) then T.Note( "vanilla: speech, a listener without PBS", data ) end return end
	EndGameLoop( entIndex, chan, name, pos, pbsPlayers )

	local inst = NewInstance( data, name, entIndex, pos, chan, volume, level, patch, loops, watch )
	local soundId = SoundId( name )
	local delayMs = ( data.SoundTime and data.SoundTime > CurTime() ) and ( data.SoundTime - CurTime() ) * 1000 or 0
	local e = {
		type = N.START, inst = inst.id, sound = soundId, ent = entIndex, pos = pos, chan = data.Channel,
		level = level, vol = volume, pitch = data.Pitch, flags = flags, delayMs = delayMs, patch = patch != nil,
		impactMass = impact and impact.mass or nil,
	}
	local lifecycle = Lifecycle( inst ) or speech   -- speech goes on the reliable channel
	for _, ply in ipairs( pbsPlayers ) do
		Register( ply, soundId )
		inst.players[ ply ] = true
		local q = Queue( ply )
		if ( lifecycle ) then
			q.evr[ #q.evr + 1 ] = e
		else
			q.ev[ #q.ev + 1 ] = { e = e, prio = Priority( level, pos, ply ) }
		end
	end

	if ( #vanillaPlayers > 0 ) then
		inst.vanillaPlayers = vanillaPlayers
		Reemit( data, pos, entIndex, vanillaPlayers )
	end

	stats.taken = stats.taken + 1
	RememberClassSound( data.Entity, name )
	if ( T ) then T.Note( "relayed", data, ( watch and "follows its entity " or "" ) .. #pbsPlayers .. " with PBS, " .. #vanillaPlayers .. " vanilla" ) end
	if ( speech ) then
		stats.speech = ( stats.speech or 0 ) + 1
		data.Volume = ( data.Volume or 1 ) * Rules.SPEECH_VANILLA_VOLUME
		return true
	end
	return false
end

C.AddHook( "EntityEmitSound", "pbs_relay", OnEmit )

-- A new entity of a class that has relayed sounds: register (and so preload) them on every PBS
-- client now, before it plays them. Register sends each name to a client only once.
hook.Add( "OnEntityCreated", "pbs_relay_preload", function( ent )
	timer.Simple( 0, function()   -- the class is set up by the next tick
		if ( !IsValid( ent ) ) then return end
		local rec = classSounds[ ent:GetClass() ]
		if ( !rec ) then return end
		for ply in pairs( ready ) do
			if ( IsValid( ply ) ) then
				for _, name in ipairs( rec.names ) do Register( ply, SoundId( name ) ) end
			end
		end
	end )
end )

-- Stops that never reach the hook: every copy of the sound on the entity.
function C.OnStopSound( ent, name )
	for _, inst in ipairs( OnEntity( Rules.EntityIndex( ent ) ) ) do
		if ( Named( inst, name ) ) then StopInstance( inst, 0 ) end
	end
end

-- Loops the game started itself end when their entity says so (Watcher).
timer.Create( "pbs_relay_watch", 0.1, 0, function()
	-- The last change of a fade, which may have come right after the one before it or got lost on the
	-- way (until beta13 a loop faded to nothing could hang on at a tenth of its volume).
	local real = SysTime()
	for inst, at in pairs( unsettled ) do
		if ( instances[ inst.id ] != inst ) then unsettled[ inst ] = nil
		elseif ( real - at >= 1.5 * CHANGE_INTERVAL ) then
			unsettled[ inst ] = nil
			SendChange( inst, true )
		end
	end
	local now = CurTime()
	for _, inst in pairs( instances ) do
		if ( inst.fadeEnds ) then
			if ( now > inst.fadeEnds ) then StopInstance( inst, 0 ) end
		elseif ( inst.watch ) then
			if ( !IsValid( inst.ent ) ) then
				StopInstance( inst, 0.05 )
			elseif ( inst.watch( inst.ent ) ) then
				inst.lastActive = now
			elseif ( now - inst.lastActive > 0.3 ) then
				StopInstance( inst, 0.15 )
				stats.engineLoopStops = ( stats.engineLoopStops or 0 ) + 1
			end
		end
	end
end )

-- A fade out (FadeOut): the game goes on changing the volume of its own copy until it is over. The record
-- stays until then: those changes find it and go to whoever has the game's copy. Without it they were
-- the game's, which starts a sound it isn't playing: you heard the loop once more, from its beginning
-- and through every wall, while PBS's faded.
function C.OnPatchStop( patch, fade )
	local inst = byPatch[ patch ]
	if ( !inst ) then return end
	if ( ( fade or 0 ) <= 0 ) then StopInstance( inst, 0 ) return end
	SendStop( inst, fade )
	inst.players, inst.watch = {}, nil
	inst.fadeEnds = CurTime() + fade + 0.2
end

-- An entity removed while its sound plays: loops stop (vanilla would leave them playing
-- forever), one-shots play on, as in vanilla (removal test, 2026-10-12).
hook.Add( "EntityRemoved", "pbs_relay", function( ent )
	gameLoops[ ent:EntIndex() ] = nil
	local set = byEnt[ ent:EntIndex() ]
	if ( !set ) then return end
	for id in pairs( set ) do
		local inst = instances[ id ]
		if ( inst and Lifecycle( inst ) ) then StopInstance( inst, 0.05 ) end
	end
	byEnt[ ent:EntIndex() ] = nil
end )

--
-- Sending, once per tick.
--
local function SendEvents( msg, ply, list, reliable )
	net.Start( msg, !reliable )
	net.WriteUInt( #list, 8 )
	for _, e in ipairs( list ) do N.WriteEvent( e ) end
	local bytes = net.BytesWritten()
	net.Send( ply )
	stats.sentBytes = stats.sentBytes + bytes
	stats.sentEvents = stats.sentEvents + #list
	return bytes
end

hook.Add( "Tick", "pbs_relay_send", function()
	-- One-shots that have ended are forgotten (clients end them on their own): those in the slots up
	-- to now. A loop stays a loop (loopingNames only grows), so it leaves its slot for good.
	local now = CurTime()
	local last = math.floor( now / SLOT )
	if ( firstSlot <= last ) then
		local first = last + 1
		for slot = firstSlot, last do
			local list = ending[ slot ]
			if ( list ) then
				local keep
				for _, inst in ipairs( list ) do
					if ( instances[ inst.id ] == inst and ( !Lifecycle( inst ) or inst.finite and loopingNames[ inst.name ] != true ) ) then
						if ( now > inst.expires ) then Forget( inst ) else keep = keep or {} keep[ #keep + 1 ] = inst end
					end
				end
				ending[ slot ] = keep
				if ( keep ) then first = math.min( first, slot ) end
			end
		end
		firstSlot = first
	end

	local loss = lossCvar:GetFloat()
	local tickBytes = 0
	for ply, q in pairs( queues ) do
		if ( !IsValid( ply ) or !ready[ ply ] ) then
			queues[ ply ] = nil
			continue
		end

		-- Registrations first, so names arrive before the events that use them.
		if ( #q.reg > 0 ) then
			net.Start( N.REG )
			net.WriteUInt( #q.reg, 16 )
			for _, id in ipairs( q.reg ) do
				net.WriteUInt( id, 16 )
				net.WriteString( soundNames[ id ] or "" )
			end
			tickBytes = tickBytes + net.BytesWritten()
			net.Send( ply )
			q.reg = {}
		end

		if ( #q.evr > 0 ) then
			local batch, rest = {}, {}
			for i, e in ipairs( q.evr ) do
				if ( loss > 0 and math.random() < loss ) then stats.testDropped = stats.testDropped + 1
				elseif ( #batch < RELIABLE_EVENTS_PER_TICK ) then batch[ #batch + 1 ] = e
				else rest[ #rest + 1 ] = e end
			end
			for i = 1, #batch, 120 do
				tickBytes = tickBytes + SendEvents( N.EVR, ply, { unpack( batch, i, math.min( #batch, i + 119 ) ) }, true )
			end
			q.evr = rest
		end

		if ( #q.ev > 0 ) then
			table.sort( q.ev, function( a, b ) return a.prio > b.prio end )
			local maxEvents = math.min( BUDGET_EVENTS, math.floor( ( BUDGET_BYTES - 4 ) / N.START_BYTES ) )
			local batch = {}
			for i, item in ipairs( q.ev ) do
				if ( i > maxEvents ) then stats.dropped = stats.dropped + 1
				elseif ( loss > 0 and math.random() < loss ) then stats.testDropped = stats.testDropped + 1
				else batch[ #batch + 1 ] = item.e end
			end
			if ( #batch > 0 ) then tickBytes = tickBytes + SendEvents( N.EV, ply, batch, false ) end
			q.ev = {}
		end
	end

	stats.ticks = stats.ticks + 1
	if ( tickBytes > stats.maxTickBytes ) then stats.maxTickBytes = tickBytes end
end )

-- Watchdog list: which long-lived instances are still alive, per client.
timer.Create( "pbs_relay_live", LIVE_INTERVAL, 0, function()
	for ply in pairs( ready ) do
		if ( !IsValid( ply ) ) then ready[ ply ] = nil continue end
		local ids = {}
		for id, inst in pairs( instances ) do
			if ( inst.players[ ply ] and Lifecycle( inst ) ) then ids[ #ids + 1 ] = id end
		end
		net.Start( N.LIVE )
		net.WriteUInt( #ids, 16 )
		for _, id in ipairs( ids ) do net.WriteUInt( id, 16 ) end
		net.Send( ply )
	end
end )

-- sv_doors.lua sends the doors then: at most every other second, however often a client asks.
local toldAt = {}
local function TellReady( ply )
	local wait = ( toldAt[ ply ] or -math.huge ) + 2 - SysTime()
	if ( wait <= 0 ) then
		toldAt[ ply ] = SysTime()
		hook.Run( "PBS_ClientReady", ply )
	else
		timer.Create( "pbs_ready_" .. ply:UserID(), wait, 1, function()
			if ( !IsValid( ply ) or !ready[ ply ] ) then return end
			toldAt[ ply ] = SysTime()
			hook.Run( "PBS_ClientReady", ply )
		end )
	end
end

-- A player switches PBS on or off (or compares): the loops they hear go on the other way, as loud and
-- as high as they are now. Until beta13 they fell silent until their add-on started them anew.
local function SwitchLoops( ply, toPBS )
	for _, inst in pairs( instances ) do
		if ( inst.loops or loopingNames[ inst.name ] == true ) then
			local rf = RecipientFilter()
			rf:AddPlayer( ply )
			if ( toPBS and inst.vanillaPlayers and table.RemoveByValue( inst.vanillaPlayers, ply ) ) then
				C.reemitting = true
				EmitSound( inst.name, inst.pos, inst.entIndex, inst.chan or CHAN_AUTO, 0, 75, 4 --[[ SND_STOP ]], 100, 0, rf )
				C.reemitting = false
				inst.players[ ply ] = true
				local id = SoundId( inst.name )
				Register( ply, id )
				local q = Queue( ply )
				q.evr[ #q.evr + 1 ] = { type = N.START, inst = inst.id, sound = id, ent = inst.entIndex, pos = IsValid( inst.ent ) and inst.ent:GetPos() or inst.pos, chan = inst.chan,
					level = inst.level, vol = inst.vol, pitch = inst.pitch, flags = 0, delayMs = 0, patch = inst.patch != nil }
			elseif ( !toPBS and inst.players[ ply ] ) then
				inst.players[ ply ] = nil
				inst.vanillaPlayers = inst.vanillaPlayers or {}
				table.insert( inst.vanillaPlayers, ply )
				-- Told apart from what earlier ones got, or a change back to that would look sent already.
				inst.vanillaVol, inst.vanillaPitch = nil, nil
				C.reemitting = true
				EmitSound( inst.name, IsValid( inst.ent ) and inst.ent:GetPos() or inst.pos, inst.entIndex, inst.chan or CHAN_AUTO, inst.vol, inst.level or 75, 0, inst.pitch, 0, rf )
				C.reemitting = false
			end
		end
	end
end

net.Receive( N.READY, function( _, ply )
	local version = net.ReadUInt( 16 )
	local isReady = net.ReadBool()
	if ( version == N.VERSION and isReady ) then
		local was = ready[ ply ]
		ready[ ply ] = true
		paused[ ply ] = nil
		registered[ ply ] = {}   -- the client starts with an empty name table
		if ( !was ) then
			TellReady( ply )
			if ( relayCvar:GetBool() ) then SwitchLoops( ply, true ) end
		end
	else
		local was = ready[ ply ]
		ready[ ply ] = nil
		queues[ ply ] = nil
		if ( was ) then
			paused[ ply ] = true
			SwitchLoops( ply, false )
		end
	end
end )

-- pbs_relay switched while sounds play: the loops go over to the game and back, as when a player
-- compares (they stayed in PBS, at their last volume).
cvars.AddChangeCallback( "pbs_relay", function( _, _, new )
	local on = ( tonumber( new ) or 0 ) != 0
	for ply in pairs( ready ) do
		if ( IsValid( ply ) ) then
			if ( !on ) then
				for _, inst in pairs( instances ) do
					if ( inst.players[ ply ] and ( inst.loops or loopingNames[ inst.name ] == true ) ) then
						local q = Queue( ply )
						if ( !Unqueue( q, inst.id ) ) then q.evr[ #q.evr + 1 ] = { type = N.STOP, inst = inst.id, fade = 0.05 } end
					end
				end
			end
			SwitchLoops( ply, on )
		end
	end
end, "pbs_relay_switch" )

-- Whether every file a sound can play is one the server reads itself: then Rules.Loops' answer
-- stands, whatever a client says.
local function ServerReads( name )
	local clean = string.gsub( string.gsub( name, "^[%*%?!#><%^@%)}]+", "" ), "\\", "/" )
	if ( string.find( clean, ".", 1, true ) ) then return file.Exists( "sound/" .. string.lower( clean ), "GAME" ) end   -- as Rules.Loops reads it
	local props = sound.GetProperties( clean )
	local waves = props and props.sound
	if ( isstring( waves ) ) then waves = { waves } end
	if ( !istable( waves ) or #waves == 0 ) then return false end
	for _, w in ipairs( waves ) do
		if ( !isstring( w ) or !ServerReads( w ) ) then return false end
	end
	return true
end
PBS.ServerReads = ServerReads

-- A client says a sound loops (its file has loop points). Round 14: the mark is for every player,
-- so only a ready client is heard, only for sounds whose files the server can't read itself,
-- and only so many names per player and in all.
net.Receive( N.LOOPS, function( _, ply )
	if ( !ready[ ply ] ) then return end
	local n = math.min( net.ReadUInt( 8 ), 64 )
	for i = 1, n do
		local name = net.ReadString()
		if ( ( loopReports[ ply ] or 0 ) >= MAX_LOOP_REPORTS or loopingCount >= MAX_LOOPING_NAMES ) then return end
		if ( soundIds[ name ] and !loopingNames[ name ] and !ServerReads( name ) ) then   -- only names we sent
			loopingNames[ name ] = true
			loopingCount = loopingCount + 1
			loopReports[ ply ] = ( loopReports[ ply ] or 0 ) + 1
		end
	end
end )

hook.Add( "PlayerDisconnected", "pbs_relay", function( ply )
	ready[ ply ], paused[ ply ] = nil, nil
	toldAt[ ply ] = nil
	queues[ ply ] = nil
	registered[ ply ] = nil
	loopReports[ ply ] = nil
	for _, inst in pairs( instances ) do inst.players[ ply ] = nil end
end )
