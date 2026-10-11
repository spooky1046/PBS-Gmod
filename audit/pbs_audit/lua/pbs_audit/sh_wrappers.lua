-- Observer wrappers. Two layers:
--  1. hook.Call is wrapped for a few sound-related events, so every event is seen before
--     any addon's hook runs, together with which hook (if any) returned a value and hid
--     the event from the rest ("shadowed").
--  2. The Lua sound functions are wrapped, so calls are logged with their caller and with
--     arguments the hook never sees (like an explicit recipient filter).
-- Every wrapper passes arguments and return values through unchanged.

local Write, Vec, EntInfo, Resolve = PBSA.Write, PBSA.Vec, PBSA.EntInfo, PBSA.Resolve

local wrapped = setmetatable( {}, { __mode = "k" } )
local soundEnts = setmetatable( {}, { __mode = "k" } )
PBSA.wrapped = wrapped
PBSA.soundEnts = soundEnts

local function NoteEntity( ent )
	if ( IsEntity( ent ) and IsValid( ent ) ) then soundEnts[ ent ] = true end
end

--
-- Call context: lets a hook event fired synchronously inside a wrapped Lua call be tied
-- back to that call (hypothesis H-06). Guarded by time in case a wrapped call errored.
--
local active

function PBSA.ActiveContext()
	if ( active and SysTime() - active.t < 0.05 ) then return active end
	return nil
end

local function Enter( route, rec )
	local id = PBSA.NextId()
	rec.k = "WR"
	rec.id = id
	rec.rt = route
	rec.src = PBSA.Caller( 4 )
	if ( active ) then rec.outer = active.id end
	Write( rec )

	local prev = active
	active = { id = id, route = route, t = SysTime() }
	return prev
end

local function Leave( prev, ... )
	active = prev
	return ...
end

local function FilterInfo( filter )
	if ( filter == nil or TypeID( filter ) != TYPE_RECIPIENTFILTER ) then return nil end
	local players = {}
	for i, ply in ipairs( filter:GetPlayers() ) do players[ i ] = ply:EntIndex() end
	return players
end

-- Replace tbl[key] with a logging wrapper. describe() returns the record, or nil to skip
-- logging for this call.
--
-- Control calls (stop, fade, volume) can arrive every frame from some addons (pass 2: one
-- night-vision addon made 84,000 of them). After the first CONTROL_DETAIL calls from the
-- same caller, they are only counted, and written as "AG" records every 5 seconds.
local CONTROL = {
	[ "Entity:StopSound" ] = true, [ "CSoundPatch:Stop" ] = true, [ "CSoundPatch:FadeOut" ] = true,
	[ "CSoundPatch:ChangeVolume" ] = true, [ "CSoundPatch:ChangePitch" ] = true,
	[ "CSoundPatch:SetSoundLevel" ] = true, [ "CSoundPatch:SetDSP" ] = true,
}
local CONTROL_DETAIL = 50
local controlSeen, controlCounted = {}, {}

timer.Create( "pbs_audit_aggregate", 5, 0, function()
	for key, n in pairs( controlCounted ) do
		local route, src = string.match( key, "^(.-)|(.*)$" )
		Write( { k = "AG", rt = route, src = src, n = n, window = 5 } )
	end
	controlCounted = {}
end )

local function Wrap( tbl, key, route, describe )
	if ( !tbl ) then return false end
	local orig = rawget( tbl, key )
	if ( !isfunction( orig ) or wrapped[ orig ] ) then return false end
	local control = CONTROL[ route ]

	local function wrapper( ... )
		if ( control ) then
			local ckey = route .. "|" .. ( PBSA.Caller( 3 ) or "?" ):gsub( ":%d+$", "" )
			local seen = ( controlSeen[ ckey ] or 0 ) + 1
			controlSeen[ ckey ] = seen
			if ( seen > CONTROL_DETAIL ) then
				controlCounted[ ckey ] = ( controlCounted[ ckey ] or 0 ) + 1
				return orig( ... )
			end
		end
		local rec = describe( ... )
		if ( !rec ) then return orig( ... ) end
		local prev = Enter( route, rec )
		return Leave( prev, orig( ... ) )
	end

	wrapped[ wrapper ] = true
	tbl[ key ] = wrapper
	return true
end
PBSA.Wrap = Wrap

local function Sound( rec, name )
	rec.sn = name
	rec.res = Resolve( name )
	return rec
end

--
-- Layer 2: the Lua sound functions.
--
local ENTITY = FindMetaTable( "Entity" )
local PLAYER = FindMetaTable( "Player" )
local NPC = FindMetaTable( "NPC" )
local PATCH = FindMetaTable( "CSoundPatch" )

-- EmitSound( soundName, position, entity, channel, volume, soundLevel, soundFlags, pitch, dsp, filter )
Wrap( _G, "EmitSound", "EmitSound", function( name, pos, ent, chan, vol, lvl, flags, pitch, dsp, filter )
	local ei, ec = EntInfo( ent or 0 )
	return Sound( { p = Vec( pos ), ei = ei, ec = ec, ch = chan, v = vol, l = lvl, f = flags, pi = pitch, d = dsp, flt = FilterInfo( filter ) }, name )
end )

-- EmitSentence( soundName, position, entity, channel, volume, soundLevel, soundFlags, pitch, dsp )
Wrap( _G, "EmitSentence", "EmitSentence", function( name, pos, ent, chan, vol, lvl, flags, pitch, dsp )
	local ei, ec = EntInfo( ent or 0 )
	return { sn = name, p = Vec( pos ), ei = ei, ec = ec, ch = chan, v = vol, l = lvl, f = flags, pi = pitch, d = dsp }
end )

-- sound.Play( snd, pos, level, pitch, volume, dsp )
Wrap( sound, "Play", "sound.Play", function( name, pos, lvl, pitch, vol, dsp )
	return Sound( { p = Vec( pos ), l = lvl, pi = pitch, v = vol, d = dsp }, name )
end )

-- Entity:EmitSound( soundName, soundLevel, pitchPercent, volume, channel, soundFlags, dsp, filter )
local function DescribeEntityEmit( self, name, lvl, pitch, vol, chan, flags, dsp, filter )
	NoteEntity( self )
	local ei, ec = EntInfo( self )
	return Sound( { ei = ei, ec = ec, p = IsValid( self ) and Vec( self:GetPos() ) or nil, l = lvl, pi = pitch, v = vol, ch = chan, f = flags, d = dsp, flt = FilterInfo( filter ) }, name )
end

Wrap( ENTITY, "EmitSound", "Entity:EmitSound", DescribeEntityEmit )

-- Some metatables carry their own copy; wrap those too.
for _, metaName in ipairs( { "Player", "Weapon", "NPC", "Vehicle", "NextBot", "CSEnt" } ) do
	local meta = FindMetaTable( metaName )
	if ( meta and rawget( meta, "EmitSound" ) ) then
		Wrap( meta, "EmitSound", metaName .. ":EmitSound", DescribeEntityEmit )
	end
end

Wrap( ENTITY, "StopSound", "Entity:StopSound", function( self, name )
	local ei, ec = EntInfo( self )
	return { sn = name, ei = ei, ec = ec }
end )

-- Entity:EmitStepSound( isLeftFoot, volume ), added in the September 2026 update.
Wrap( ENTITY, "EmitStepSound", "Entity:EmitStepSound", function( self, isLeft, vol )
	NoteEntity( self )
	local ei, ec = EntInfo( self )
	return { ei = ei, ec = ec, left = isLeft, v = vol }
end )

-- Bullets explain impact sounds that arrive without a Lua caller.
Wrap( ENTITY, "FireBullets", "Entity:FireBullets", function( self, bullet )
	local ei, ec = EntInfo( self )
	return { ei = ei, ec = ec, num = istable( bullet ) and bullet.Num or nil, p = istable( bullet ) and Vec( bullet.Src ) or nil }
end )

-- Effects that play sounds (explosions mostly). Other effects are passed through silently.
local SOUND_EFFECTS = {
	Explosion = true, HelicopterMegaBomb = true, WaterSurfaceExplosion = true, AR2Explosion = true,
	cball_explode = true, Impact = true, RagdollImpact = true, GlassImpact = true, ThumperDust = true,
}

Wrap( util, "Effect", "util.Effect", function( name, data )
	if ( !isstring( name ) ) then return nil end
	if ( !SOUND_EFFECTS[ name ] and !string.find( string.lower( name ), "xplo", 1, true ) ) then return nil end
	local pos = data and data.GetOrigin and Vec( data:GetOrigin() ) or nil
	return { sn = name, p = pos }
end )

Wrap( PLAYER, "SetDSP", "Player:SetDSP", function( self, dsp, fast )
	local ei = EntInfo( self )
	return { ei = ei, d = dsp, fast = fast }
end )

if ( SERVER ) then
	Wrap( NPC, "PlaySentence", "NPC:PlaySentence", function( self, sentence, delay, vol )
		NoteEntity( self )
		local ei, ec = EntInfo( self )
		return { sn = sentence, ei = ei, ec = ec, delay = delay, v = vol }
	end )

	Wrap( ENTITY, "PlayScene", "Entity:PlayScene", function( self, scene, delay )
		NoteEntity( self )
		local ei, ec = EntInfo( self )
		return { sn = scene, ei = ei, ec = ec, delay = delay }
	end )
end

-- CreateSound returns a CSoundPatch; give each patch an id so its later calls can be tied
-- back to it.
local patchIds = setmetatable( {}, { __mode = "k" } )

do
	local origCreate = CreateSound
	if ( isfunction( origCreate ) and !wrapped[ origCreate ] ) then
		local function wrapper( ent, name, filter )
			NoteEntity( ent )
			local ei, ec = EntInfo( ent )
			local rec = Sound( { ei = ei, ec = ec, p = IsValid( ent ) and Vec( ent:GetPos() ) or nil, flt = FilterInfo( filter ) }, name )
			local prev = Enter( "CreateSound", rec )
			local patch = origCreate( ent, name, filter )
			active = prev
			if ( patch ) then patchIds[ patch ] = rec.id end
			return patch
		end
		wrapped[ wrapper ] = true
		CreateSound = wrapper
	end
end

local function DescribePatch( method )
	return function( self, a, b )
		return { pid = patchIds[ self ], m = method, a = a, b = b }
	end
end

for _, method in ipairs( { "Play", "PlayEx", "Stop", "ChangeVolume", "ChangePitch", "FadeOut", "SetSoundLevel", "SetDSP" } ) do
	Wrap( PATCH, method, "CSoundPatch:" .. method, DescribePatch( method ) )
end

--
-- Layer 1: hook.Call for watched events, plus per-hook attribution.
--
local WATCH = {
	EntityEmitSound = true,
	PlayerFootstep = true,
	OnDamagedByExplosion = true,
	EntityRemoved = true,
}

local frames = {}

-- Wrap each function registered for a watched event so the frame records who ran and
-- who returned a value first.
local function WrapHookEntries( event )
	local hooks = hook.GetTable()[ event ]
	if ( !istable( hooks ) ) then return end

	for key, fn in pairs( hooks ) do
		if ( isfunction( fn ) and !wrapped[ fn ] ) then
			local name = isstring( key ) and key or ( "<" .. tostring( key ) .. ">" )
			local function wrapper( ... )
				local frame = frames[ #frames ]
				local a, b, c, d, e, f = fn( ... )
				if ( frame ) then
					frame.ran[ #frame.ran + 1 ] = name
					if ( a != nil and !frame.by ) then frame.by = name end
				end
				return a, b, c, d, e, f
			end
			wrapped[ wrapper ] = true
			hooks[ key ] = wrapper
		end
	end
end

local function Fields( data )
	return { data.SoundName, data.Volume, data.Pitch, data.SoundLevel, data.Channel, data.Flags, data.DSP, data.SoundTime, data.Pos }
end

local FIELD_NAMES = { "SoundName", "Volume", "Pitch", "SoundLevel", "Channel", "Flags", "DSP", "SoundTime", "Pos" }

local function Describe( name, args )
	if ( name == "EntityEmitSound" ) then
		local data = args[ 1 ]
		if ( !istable( data ) ) then return { rt = name } end
		NoteEntity( data.Entity )
		local ei, ec = EntInfo( data.Entity )
		local rec = {
			rt = name, sn = data.SoundName, on = data.OriginalSoundName,
			res = Resolve( data.OriginalSoundName or data.SoundName ),
			ei = ei, ec = ec, p = Vec( data.Pos ), ch = data.Channel, v = data.Volume,
			pi = data.Pitch, l = data.SoundLevel, f = data.Flags, d = data.DSP, st = data.SoundTime,
		}
		return rec, Fields( data )
	elseif ( name == "PlayerFootstep" ) then
		local ply, pos, foot, snd, vol, filter = unpack( args, 1, 6 )
		local ei = EntInfo( ply )
		return Sound( { rt = name, ei = ei, ec = "player", p = Vec( pos ), foot = foot, v = vol, flt = FilterInfo( filter ) }, snd )
	elseif ( name == "OnDamagedByExplosion" ) then
		local ei = EntInfo( args[ 1 ] )
		return { rt = name, ei = ei }
	end
end

-- The full event record, shared by the hook.Call wrapper and the observer hooks.
local function BuildEvent( name, args )
	local rec, before = Describe( name, args )
	rec.k = "EV"
	rec.id = PBSA.NextId()

	local ctx = PBSA.ActiveContext()
	if ( ctx ) then rec.ctx = ctx.id rec.ctxr = ctx.route end

	if ( SERVER ) then
		local pp = GetPredictionPlayer()
		rec.pp = IsValid( pp ) and pp:EntIndex() or 0
	else
		rec.ftp = IsFirstTimePredicted()
	end

	if ( PBSA.OnEvent ) then PBSA.OnEvent( rec ) end
	return rec, before
end

local function PopFrame( ... )
	frames[ #frames ] = nil
	return ...
end

local function OnWatched( orig, name, gm, ... )
	-- Entity removals are logged only for entities that made sound.
	if ( name == "EntityRemoved" ) then
		local ent, fullUpdate = ...
		if ( soundEnts[ ent ] ) then
			local ei, ec = EntInfo( ent )
			Write( { k = "LC", what = "removed", ei = ei, ec = ec, full = fullUpdate } )
		end
		frames[ #frames + 1 ] = { ran = {} }
		return PopFrame( orig( name, gm, ... ) )
	end

	local args = { ... }
	local rec, before = BuildEvent( name, args )
	local id = rec.id
	Write( rec )

	WrapHookEntries( name )
	local frame = { ran = {} }
	frames[ #frames + 1 ] = frame

	local a, b, c, d, e, f = orig( name, gm, ... )

	frames[ #frames ] = nil

	local res = { k = "RS", id = id, res = a == nil and "nil" or tostring( a ), by = frame.by, ran = #frame.ran, obs = frame.obs }
	if ( a != nil and !frame.by ) then res.by = "GM" end

	-- A true return applies changes to the table; record what changed.
	if ( before and a == true ) then
		local after = Fields( args[ 1 ] )
		local changed = {}
		for i = 1, #FIELD_NAMES do
			if ( after[ i ] != before[ i ] ) then changed[ #changed + 1 ] = FIELD_NAMES[ i ] end
		end
		res.mod = changed
	end

	Write( res )
	return a, b, c, d, e, f
end

local callWrapper

local function InstallCallWrapper()
	local current = hook.Call
	if ( current == callWrapper ) then return end

	local orig = current
	callWrapper = function( name, gm, ... )
		if ( !WATCH[ name ] ) then return orig( name, gm, ... ) end
		return OnWatched( orig, name, gm, ... )
	end
	wrapped[ callWrapper ] = true
	hook.Call = callWrapper
	Write( { k = "MT", what = "hookcall_wrapped" } )
end

InstallCallWrapper()

-- Another hook library (ULib, for example) may replace hook.Call later. Re-wrap whatever
-- is current, and pick up hooks added since the last check.
timer.Create( "pbs_audit_rewrap", 1, 0, function()
	InstallCallWrapper()
	for event in pairs( WATCH ) do WrapHookEntries( event ) end
end )

--
-- Observer hooks. They return nothing. When the hook.Call wrapper is on the engine's path
-- they only mark its frame. When it isn't (audit pass 2: ULib replaced the hook library and
-- the engine kept calling ULib's Call), they capture the full event themselves.
--
-- With ULib, the observer runs at HOOK_MONITOR_HIGH so it sees every event before any
-- other hook, and a HOOK_MONITOR_LOW observer runs only if no hook returned early. A frame
-- the low observer never closed was hidden by the hook named in frame.by.
--
local open = setmetatable( {}, { __mode = "k" } )
local openList = {}
local dispatcherLogged = false

local function LogDispatcher( event )
	if ( dispatcherLogged ) then return end
	dispatcherLogged = true
	-- 1 LogDispatcher, 2 ObserveHigh, 3 the registered closure, 4 whoever dispatched it.
	local info = debug.getinfo( 4, "S" )
	Write( { k = "MT", what = "dispatcher", event = event, src = info and info.short_src, line = info and info.linedefined, ulib = PBSA.ulib or false } )
end

local function ObserveHigh( event, ... )
	local outer = frames[ #frames ]
	if ( outer ) then outer.obs = true return end
	LogDispatcher( event )

	local rec, before = BuildEvent( event, { ... } )
	rec.via = "observer"
	Write( rec )

	local data = ...
	if ( PBSA.ulib and event == "EntityEmitSound" and istable( data ) ) then
		open[ data ] = { id = rec.id, ran = {}, before = before }
		openList[ #openList + 1 ] = data
	end
end

local function ObserveLow( data )
	local frame = istable( data ) and open[ data ]
	if ( !frame ) then return end
	open[ data ] = nil
	Write( { k = "RS", id = frame.id, res = "nil", ran = #frame.ran, via = "observer" } )
end

-- Close frames that the low observer never saw: some hook returned a value first.
hook.Add( "Think", "pbs_audit_frames", function()
	if ( #openList == 0 ) then return end
	for _, data in ipairs( openList ) do
		local frame = open[ data ]
		if ( frame ) then
			local res = { k = "RS", id = frame.id, res = "returned", by = frame.by or "?", ran = #frame.ran, via = "observer" }
			if ( frame.before ) then
				local after = Fields( data )
				local changed = {}
				for i = 1, #FIELD_NAMES do
					if ( after[ i ] != frame.before[ i ] ) then changed[ #changed + 1 ] = FIELD_NAMES[ i ] end
				end
				res.mod = changed
			end
			Write( res )
			open[ data ] = nil
		end
	end
	openList = {}
end )

-- Under ULib, wrap each registered hook's function in ULib's own table for attribution.
local function WrapULibEntries( event )
	local ulib = hook.GetULibTable and hook.GetULibTable()[ event ]
	if ( !istable( ulib ) ) then return end
	for priority = -1, 1 do
		for key, entry in pairs( ulib[ priority ] or {} ) do
			local fn = istable( entry ) and entry.fn
			if ( isfunction( fn ) and !wrapped[ fn ] and entry.isstring ) then
				local name = tostring( key )
				local function wrapper( data, ... )
					local frame = istable( data ) and open[ data ]
					local a, b, c, d, e, f = fn( data, ... )
					if ( frame ) then
						frame.ran[ #frame.ran + 1 ] = name
						if ( a != nil and !frame.by ) then frame.by = name end
					end
					return a, b, c, d, e, f
				end
				wrapped[ wrapper ] = true
				entry.fn = wrapper
			end
		end
	end
end

local function RegisterObservers()
	PBSA.ulib = hook.GetULibTable != nil
	local high = PBSA.ulib and HOOK_MONITOR_HIGH or nil
	hook.Add( "EntityEmitSound", "pbs_audit_observer", function( ... ) ObserveHigh( "EntityEmitSound", ... ) end, high )
	hook.Add( "PlayerFootstep", "pbs_audit_observer", function( ... ) ObserveHigh( "PlayerFootstep", ... ) end, high )
	hook.Add( "EntityRemoved", "pbs_audit_observer", function( ent, fullUpdate )
		if ( frames[ #frames ] or !soundEnts[ ent ] ) then return end
		local ei, ec = EntInfo( ent )
		Write( { k = "LC", what = "removed", ei = ei, ec = ec, full = fullUpdate, via = "observer" } )
	end, high )
	if ( PBSA.ulib ) then
		hook.Add( "EntityEmitSound", "pbs_audit_observer_low", ObserveLow, HOOK_MONITOR_LOW )
		WrapULibEntries( "EntityEmitSound" )
	end
	Write( { k = "MT", what = "observers", ulib = PBSA.ulib } )
end

RegisterObservers()
-- ULib loads after this file; register again once every autorun file has run.
hook.Add( "Initialize", "pbs_audit_observers", RegisterObservers )
timer.Create( "pbs_audit_ulibwrap", 1, 0, function()
	if ( PBSA.ulib ) then WrapULibEntries( "EntityEmitSound" ) end
end )
