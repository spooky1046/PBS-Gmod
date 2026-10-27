-- Client side of the takeover (plan A5.2, A6, A7):
--  - plays sounds the server relays, following their entities;
--  - captures sounds this client plays itself (its own predicted gun, impacts, shells, NPC
--    footsteps) and plays them through PBS;
--  - drops relayed copies of sounds it already played (dedupe), stops loops the server no
--    longer lists (watchdog), and falls back to vanilla whenever PBS can't play something yet.

local N, Rules, C = PBS.Net, PBS.Rules, PBS.Capture

PBS.Relay = PBS.Relay or {}
local Relay = PBS.Relay

local DEDUPE_WINDOW = 0.15
local PENDING_TIMEOUT = 0.5

local names = {}          -- sound id -> wave name (from registrations)
local pending = {}        -- START events waiting for their registration
local relayed = {}        -- server instance id -> sound
local locals = {}         -- id -> sound captured on this client (several may share an entity and name)
local nextLocal = 1
local recentLocal = {}    -- "entIndex|name" -> time this client last played it
local reportedLoops = {}  -- wave name -> true once reported to the server

local stats = { relayed = 0, localTaken = 0, vanillaFallback = 0, dupes = 0, unknownIds = 0, watchdogStops = 0, stops = 0, busyDrops = 0 }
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
	if ( !isReady ) then Relay.StopAll() end
end

hook.Add( "InitPostEntity", "pbs_relay", function()
	-- After the engine has had a chance to start (cl_engine starts it on the next frame).
	timer.Simple( 0.5, function() Relay.UpdateReady( true ) end )
end )
cvars.AddChangeCallback( "pbs_ab", function() timer.Simple( 0, Relay.UpdateReady ) end, "pbs_relay" )
cvars.AddChangeCallback( "pbs_enable", function() timer.Simple( 0.1, Relay.UpdateReady ) end, "pbs_relay" )

local function SoundEnds( name, pitch )
	local info = PBS.Engine.Info( name )
	if ( !info ) then return SysTime() + 5, false end
	if ( info.loops ) then return math.huge, true end
	return SysTime() + info.seconds / math.max( 0.1, ( pitch or 100 ) / 100 ) + 0.5, false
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
				if ( pos ) then out[ #out + 1 ] = { name = s.name, pos = pos } end
			end
		end
	end
	return out
end

function Relay.StopAll()
	for id, s in pairs( relayed ) do StopSoundRecord( s, 0.05 ) relayed[ id ] = nil end
	for key, s in pairs( locals ) do StopSoundRecord( s, 0.05 ) locals[ key ] = nil end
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

function Relay.IsExplosion( name )
	local lower = string.lower( name or "" )
	return string.find( lower, "explo", 1, true ) or string.find( lower, "nuclear", 1, true ) or string.find( lower, "nuke", 1, true ) or string.find( lower, "blast", 1, true )
end

local function PlayRelayed( e, name )
	local key = e.ent .. "|" .. name
	if ( recentLocal[ key ] and SysTime() - recentLocal[ key ] < DEDUPE_WINDOW ) then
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
	local handle, why = PBS.Engine.Play( name, pos, vel, { level = e.level, pitch = e.pitch, volume = e.vol, impactMass = e.impactMass, chan = e.chan, ent = ent, attach = attached and vector_origin or nil, blast = blast } )

	if ( why == "busy" ) then
		stats.busyDrops = stats.busyDrops + 1
		Trace( "busy", name, e.ent, traced )
	elseif ( handle ) then
		Trace( "relayed", name, e.ent, traced, attached and "attached to you" or nil )
		local ends, loops = SoundEnds( name, e.pitch )
		if ( loops ) then ReportLoop( name ) end
		relayed[ e.inst ] = { handle = handle, ent = ent, name = name, chan = e.chan, vol = e.vol, pitch = e.pitch, ends = ends, lifecycle = e.patch or loops, started = SysTime(), attached = attached }
		stats.relayed = stats.relayed + 1
	else
		-- Not decoded yet: play this one vanilla, locally (plan A9). A file's name gets ')' so the
		-- game places a stereo file in the world too; without it a stereo file plays from no
		-- direction at all, right on top of you (round 10). Soundscripts keep their name.
		local vanillaName = name
		local ext = string.lower( string.GetExtensionFromFilename( name ) or "" )
		if ( !string.match( name, "^[%*%?!#><%^@%)}]" ) and ( ext == "wav" or ext == "mp3" or ext == "ogg" ) ) then vanillaName = ")" .. name end
		C.reemitting = true
		EmitSound( vanillaName, e.pos, e.ent, e.chan, e.vol, e.level, e.flags, e.pitch )
		C.reemitting = false
		relayed[ e.inst ] = { vanilla = true, ent = ent, entIndex = e.ent, pos = e.pos, chan = e.chan, name = name, vanillaName = vanillaName, ends = SysTime() + 10, lifecycle = e.patch, started = SysTime() }
		stats.vanillaFallback = stats.vanillaFallback + 1
		Trace( "fallback", name, e.ent, traced, "vanilla: not decoded yet" )
	end
end

local function HandleEvent( e )
	if ( e.type == N.START ) then
		local name = names[ e.sound ]
		if ( !name ) then
			pending[ #pending + 1 ] = { e = e, t = SysTime() }
			return
		end
		if ( e.delayMs > 0 ) then
			timer.Simple( e.delayMs / 1000, function() PlayRelayed( e, name ) end )
		else
			PlayRelayed( e, name )
		end
	elseif ( e.type == N.UPDATE ) then
		local s = relayed[ e.inst ]
		if ( s ) then s.vol, s.pitch = e.vol, e.pitch end
	else
		local s = relayed[ e.inst ]
		if ( s ) then
			StopSoundRecord( s, e.fade )
			relayed[ e.inst ] = nil
		end
	end
end

local function ReceiveEvents()
	if ( !PBS.Engine or !PBS.Engine.Ready() ) then return end
	local n = net.ReadUInt( 8 )
	for i = 1, n do HandleEvent( N.ReadEvent() ) end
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
	local now = SysTime()
	for id, s in pairs( relayed ) do
		if ( s.lifecycle and !live[ id ] and now - s.started > 1 ) then
			StopSoundRecord( s, 0.1 )
			relayed[ id ] = nil
			stats.watchdogStops = stats.watchdogStops + 1
		end
	end
end )

--
-- Sounds this client plays itself.
--
C.AddHook( "EntityEmitSound", "pbs_capture_client", function( data )
	if ( C.reemitting or !PBS.Engine or !PBS.Engine.Ready() or PBS.Engine.UseVanilla() ) then return end

	local flags = data.Flags or 0
	local entIndex = Rules.EntityIndex( data.Entity )
	local name = data.SoundName or ""
	local key = entIndex .. "|" .. name

	-- A stop ends every copy of the sound on the entity, as in Source (round 10: only the newest
	-- one stopped, and loops piled up).
	if ( Rules.IsStop( flags ) ) then
		local any = false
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
			if ( s.entIndex == entIndex and s.name == name ) then s.vol, s.pitch = data.Volume, data.Pitch any = true end
		end
		if ( any ) then return false end
		return
	end

	local class = Rules.Classify( data )
	if ( class != "take" ) then Trace( "vanilla: " .. class, name, entIndex, data ) return end

	-- A loop the game starts from its own code (no Lua call on the stack) is stopped from there
	-- too, which Lua never hears of (M0 audit, H-11): PBS would play it forever. Those stay
	-- vanilla. Test drop 6: the underwater ambience kept playing after surfacing.
	if ( !ctx and PBS.Engine.LoopsNow( name ) != false ) then
		Trace( "engine_loop", name, entIndex, data, "vanilla: the game stops it where PBS can't see" )
		return
	end
	-- Addon stand-ins for what PBS simulates (sh_compat.lua).
	if ( PBS.Compat and PBS.Compat.DropForPBS( data ) ) then
		Trace( "compat_drop", name, entIndex, data )
		return false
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
	if ( blast and !fixed ) then
		if ( PBS.Compat ) then PBS.Compat.NoteBlast( pos ) end
		PBS.Engine.Blast( pos, data.SoundLevel )
	end
	local handle, why = PBS.Engine.Play( name, pos, IsValid( ent ) and !fixed and ent:GetVelocity() or nil,
		{ level = data.SoundLevel, pitch = data.Pitch, volume = data.Volume, chan = data.Channel, ent = ent, attach = attach, blast = blast or ( fixed and PBS.Compat and PBS.Compat.inBlast == true ) } )
	if ( why == "busy" ) then
		stats.busyDrops = stats.busyDrops + 1
		Trace( "busy", name, entIndex, data )
		return false
	end
	if ( !handle ) then Trace( "vanilla", name, entIndex, data, "not decoded yet" ) return end   -- not decoded yet: vanilla this time, PBS from the next one
	Trace( "local", name, entIndex, data, fixed and "attached to you" or nil )

	-- A sound on an entity's channel replaces what played on that channel, as in Source
	-- (CHAN_STATIC never does, CHAN_AUTO only the same sound); a patch replaces itself.
	local chan = data.Channel or CHAN_AUTO
	for id, s in pairs( locals ) do
		if ( s.entIndex == entIndex and ( ( patch and s.patch == patch ) or ( chan != CHAN_STATIC and s.chan != CHAN_STATIC and ( chan == CHAN_AUTO and s.name == name or chan != CHAN_AUTO and s.chan == chan ) ) ) ) then
			StopSoundRecord( s, 0.02 )
			locals[ id ] = nil
		end
	end
	local ends = SoundEnds( name, data.Pitch )
	locals[ nextLocal ] = { handle = handle, ent = ent, entIndex = entIndex, name = name, origName = data.OriginalSoundName, chan = chan, vol = data.Volume, pitch = data.Pitch, patch = patch, ends = ends, started = SysTime(), fixed = fixed, attached = fixed }
	nextLocal = nextLocal + 1
	recentLocal[ key ] = SysTime()
	stats.localTaken = stats.localTaken + 1
	return false
end )

-- Entity:StopSound on this client stops every copy of that sound on the entity, the server's
-- included, as it would in vanilla (addons stop their pills' and weapons' loops this way).
function C.OnStopSound( ent, name )
	local entIndex = Rules.EntityIndex( ent )
	for id, s in pairs( locals ) do
		if ( s.entIndex == entIndex and ( s.name == name or s.origName == name ) ) then StopSoundRecord( s, 0 ) locals[ id ] = nil end
	end
	for id, s in pairs( relayed ) do
		if ( s.ent == ent and IsValid( ent ) and s.name == name ) then StopSoundRecord( s, 0 ) relayed[ id ] = nil end
	end
end

function C.OnPatchStop( patch, fade )
	for key, s in pairs( locals ) do
		if ( s.patch == patch ) then StopSoundRecord( s, fade ) locals[ key ] = nil end
	end
end

-- An entity removed while its sound plays: one-shots play on where it was, as in vanilla (a
-- bomb plays its explosion and removes itself at once; removal test, 2026-10-12: vanilla kept
-- the explosion going, PBS had cut it). Loops stop: vanilla would leave them playing forever.
PBS.Hook( "EntityRemoved", "pbs_relay", function( ent, fullUpdate )
	if ( fullUpdate ) then return end
	for id, s in pairs( relayed ) do
		-- (A vanilla copy played while the file was still loading: whether it loops is known by now.)
		local loops = s.lifecycle or s.ends == math.huge or ( s.vanilla and PBS.Engine.Info( s.name ) and PBS.Engine.Info( s.name ).loops )
		if ( s.ent == ent and loops ) then StopSoundRecord( s, 0.05 ) relayed[ id ] = nil end
	end
	for key, s in pairs( locals ) do
		if ( s.ent == ent and ( s.patch or s.ends == math.huge ) ) then StopSoundRecord( s, 0.05 ) locals[ key ] = nil end
	end
end )

-- Follow moving entities, apply volume/pitch changes, forget finished one-shots. Each sound 30
-- times a second (the engine eases in between): every update reads the entity's position and
-- velocity, and those make Lua garbage.
local UPDATE_INTERVAL = 1 / 30
local function UpdateSounds( tbl, now )
	for k, s in pairs( tbl ) do
		if ( now > s.ends ) then
			tbl[ k ] = nil
		elseif ( s.handle and now >= ( s.nextUpdate or 0 ) and IsValid( s.ent ) ) then
			s.nextUpdate = now + UPDATE_INTERVAL
			if ( s.attached ) then
				PBS.Engine.Update( s.handle, vector_origin, vector_origin, s.vol, s.pitch )   -- volume and pitch only: it follows the listener
			elseif ( !s.fixed ) then
				PBS.Engine.Update( s.handle, PBS.Engine.SourcePosition( s.ent, s.ent:GetPos(), s.chan ), s.ent:GetVelocity(), s.vol, s.pitch )
			end
		end
	end
end

PBS.Hook( "Think", "pbs_relay_update", function()
	local now = SysTime()
	UpdateSounds( relayed, now )
	UpdateSounds( locals, now )

	if ( #pending > 0 ) then
		for i = #pending, 1, -1 do
			if ( now - pending[ i ].t > PENDING_TIMEOUT ) then
				table.remove( pending, i )
				stats.unknownIds = stats.unknownIds + 1
			end
		end
	end
	for key, t in pairs( recentLocal ) do if ( now - t > 1 ) then recentLocal[ key ] = nil end end
end )
