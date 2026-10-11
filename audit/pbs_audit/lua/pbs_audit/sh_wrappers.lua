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
local function Wrap( tbl, key, route, describe )
	if ( !tbl ) then return false end
	local orig = rawget( tbl, key )
	if ( !isfunction( orig ) or wrapped[ orig ] ) then return false end

	local function wrapper( ... )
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

local function OnWatched( orig, name, gm, ... )
	-- Entity removals are logged only for entities that made sound.
	if ( name == "EntityRemoved" ) then
		local ent, fullUpdate = ...
		if ( soundEnts[ ent ] ) then
			local ei, ec = EntInfo( ent )
			Write( { k = "LC", what = "removed", ei = ei, ec = ec, full = fullUpdate } )
		end
		return orig( name, gm, ... )
	end

	local args = { ... }
	local rec, before = Describe( name, args )
	local id = PBSA.NextId()
	rec.k = "EV"
	rec.id = id

	local ctx = PBSA.ActiveContext()
	if ( ctx ) then rec.ctx = ctx.id rec.ctxr = ctx.route end

	if ( SERVER ) then
		local pp = GetPredictionPlayer()
		rec.pp = IsValid( pp ) and pp:EntIndex() or 0
	else
		rec.ftp = IsFirstTimePredicted()
	end

	if ( PBSA.OnEvent ) then PBSA.OnEvent( rec ) end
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

-- Sanity check that the hook.Call wrapper sees engine events (hypothesis H-26). This plain
-- observer returns nothing. If it runs without a frame, the wrapper was bypassed.
hook.Add( "EntityEmitSound", "pbs_audit_observer", function( data )
	local frame = frames[ #frames ]
	if ( frame ) then frame.obs = true return end
	Write( { k = "EV", id = PBSA.NextId(), rt = "EntityEmitSound", via = "observer", sn = data.SoundName, on = data.OriginalSoundName } )
end )
