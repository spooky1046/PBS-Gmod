-- Shared capture plumbing (plan A5.2): wrappers around the Lua sound functions so the
-- EntityEmitSound hook knows which call it fired inside (H-06, verified in M0), what explicit
-- recipient filter was given, and which CSoundPatch is starting; and wrappers that report
-- stops, which never reach the hook (H-11, verified in M0).
--
-- The wrappers pass arguments and return values through unchanged. The realm code sets
-- PBS.Capture.OnStopSound and PBS.Capture.OnPatchStop.

PBS.Capture = PBS.Capture or {}
local C = PBS.Capture

C.reemitting = false     -- true while PBS itself plays a vanilla copy (never capture it)

local wrapped = setmetatable( {}, { __mode = "k" } )
local patchInfo = setmetatable( {}, { __mode = "k" } )
C.patchInfo = patchInfo

local ctx   -- { route, filter, patch, t } while a wrapped call is on the stack

-- The context of the Lua sound call currently running, if any. Time-guarded in case a
-- wrapped call errored and never restored it.
function C.Context()
	if ( ctx and SysTime() - ctx.t < 0.05 ) then return ctx end
	return nil
end

local function Restore( prev, ... )
	ctx = prev
	return ...
end

local function Call( newCtx, orig, ... )
	newCtx.t = SysTime()
	if ( PBS.Trace and PBS.Trace.on ) then newCtx.src = PBS.Trace.Caller( 3 ) end   -- pbs_trace: who played it
	local prev = ctx
	ctx = newCtx
	return Restore( prev, orig( ... ) )
end

local function Wrap( tbl, key, make )
	if ( !tbl ) then return end
	local orig = rawget( tbl, key )
	if ( !isfunction( orig ) or wrapped[ orig ] ) then return end
	local w = make( orig )
	wrapped[ w ] = true
	tbl[ key ] = w
end

local function Players( filter )
	if ( filter == nil or TypeID( filter ) != TYPE_RECIPIENTFILTER ) then return nil end
	return filter:GetPlayers()
end

local ENTITY = FindMetaTable( "Entity" )
local PATCH = FindMetaTable( "CSoundPatch" )

-- Entity:EmitSound( name, level, pitch, volume, channel, flags, dsp, filter )
Wrap( ENTITY, "EmitSound", function( orig )
	return function( self, name, lvl, pitch, vol, chan, flags, dsp, filter, ... )
		return Call( { route = "Entity:EmitSound", filter = Players( filter ) }, orig, self, name, lvl, pitch, vol, chan, flags, dsp, filter, ... )
	end
end )

-- EmitSound( name, pos, entity, channel, volume, level, flags, pitch, dsp, filter )
Wrap( _G, "EmitSound", function( orig )
	return function( name, pos, ent, chan, vol, lvl, flags, pitch, dsp, filter, ... )
		return Call( { route = "EmitSound", filter = Players( filter ) }, orig, name, pos, ent, chan, vol, lvl, flags, pitch, dsp, filter, ... )
	end
end )

Wrap( sound, "Play", function( orig )
	return function( ... )
		return Call( { route = "sound.Play" }, orig, ... )
	end
end )

Wrap( ENTITY, "StopSound", function( orig )
	return function( self, name, ... )
		-- Not for PBS's own stops of a copy the game plays (beta12): the record being stopped was found
		-- again by its name, and stopped again, without end.
		if ( C.OnStopSound and isstring( name ) and !C.reemitting ) then C.OnStopSound( self, name ) end
		return orig( self, name, ... )
	end
end )

do
	local origCreate = CreateSound
	if ( isfunction( origCreate ) and !wrapped[ origCreate ] ) then
		local function wrapper( ent, name, filter, ... )
			local patch = origCreate( ent, name, filter, ... )
			if ( patch ) then patchInfo[ patch ] = { ent = ent, name = name, filter = Players( filter ) } end
			-- Often made a while before it plays: its file can be read by then (client).
			if ( patch and isstring( name ) and PBS.Engine and PBS.Engine.Ready and PBS.Engine.Ready() ) then PBS.Engine.Preload( name ) end
			return patch
		end
		wrapped[ wrapper ] = true
		CreateSound = wrapper
	end
end

for _, method in ipairs( { "Play", "PlayEx" } ) do
	Wrap( PATCH, method, function( orig )
		return function( self, ... )
			local info = patchInfo[ self ]
			return Call( { route = "CSoundPatch", patch = self, filter = info and info.filter }, orig, self, ... )
		end
	end )
end

Wrap( PATCH, "Stop", function( orig )
	return function( self, ... )
		if ( C.OnPatchStop ) then C.OnPatchStop( self, 0 ) end
		return orig( self, ... )
	end
end )

Wrap( PATCH, "FadeOut", function( orig )
	return function( self, seconds, ... )
		if ( C.OnPatchStop ) then C.OnPatchStop( self, tonumber( seconds ) or 0 ) end
		return orig( self, seconds, ... )
	end
end )

--
-- Hook registration. PBS answers EntityEmitSound last: other addons' hooks run first, so
-- nextbots and monsters that hear through it still hear (DrGBase, Evil Crawling Thing), lights
-- that flash with explosions still flash, and an addon that mutes a sound (a pill muting its
-- player's footsteps, DrGBase muting a possessing player, vFire its default fire) mutes it
-- for PBS too. Round 10: PBS answered first (HOOK_HIGH) and took those sounds before anyone
-- else saw them; pills' muted steps played anyway, doubling their own.
-- With ULib (which replaces the hook library) HOOK_LOW still runs before the gamemode and can
-- return false; ULib loads after this file, so hooks are registered again once every autorun
-- file has run.
--
local registered = {}

-- On the client they come and go with PBS (cl_active.lua: off runs nothing).
local function Add( event, id, fn, priority )
	if ( CLIENT and PBS.Hook ) then PBS.Hook( event, id, fn, priority ) else hook.Add( event, id, fn, priority ) end
end

--
-- PBS has the last word (beta9). A hook that returns true ("use my changes to this sound") ends
-- the hook chain, so PBS never saw the sound and it stayed vanilla: LVS answers true for every
-- sound of its vehicles once it knows the file exists (engines, guns: no walls, no rooms, and an
-- engine PBS had started never heard its volume change), JMod and SUPERHOT while time is slowed.
-- Those hooks are wrapped: their true is remembered, the chain goes on to PBS with their changes
-- in the sound's table, and PBS gives that true when it leaves the sound to the game. What the
-- addon does and what the game is told stay the same. A false (a muted sound) ends it as before.
--
local changed = setmetatable( {}, { __mode = "k" } )   -- sound tables another hook answered true for
local answered                                         -- the sound PBS answered last
local others = {}                                      -- { event, name, fn, wrapper, priority }

--
-- The gamemode's own EntityEmitSound comes after every hook, so it never heard of a sound PBS took:
-- Viewfinder's camcorder sits there (its microphone's gain and overload), and a gamemode may mute or
-- change sounds. PBS asks it just before it takes a sound, once: a sound PBS then leaves to the
-- game after all keeps the gamemode's answer, and so do the copies PBS plays the game's way.
--
local asked = setmetatable( {}, { __mode = "k" } )

local function GamemodeAnswers() return istable( GAMEMODE ) and isfunction( GAMEMODE.EntityEmitSound ) end

-- false: it doesn't want the sound played. Anything it changed is in data.
function C.AskGamemode( data )
	if ( !GamemodeAnswers() ) then return end
	asked[ data ] = true
	return GAMEMODE:EntityEmitSound( data )
end

local function LastWord( fn )
	return function( data )
		local r = fn( data )
		answered = data
		if ( r == nil and ( changed[ data ] or asked[ data ] or ( C.reemitting and GamemodeAnswers() and !PBS.Rules.IsStop( data.Flags or 0 ) ) ) ) then r = true end
		return r
	end
end

-- Without ULib hooks run in no set order: one that runs after PBS keeps its own answer.
local function LetPBSAnswer( fn )
	return function( data, ... )
		local r = fn( data, ... )
		if ( r != true or answered == data or !istable( data ) ) then return r end
		changed[ data ] = true
	end
end

-- ULib's priority of a hook; its monitor priorities can't answer, so those hooks are left alone.
local function PriorityOf( event, name )
	local byPriority = hook.GetULibTable and hook.GetULibTable()[ event ]
	if ( !byPriority ) then return nil end
	for p = HOOK_MONITOR_HIGH, HOOK_MONITOR_LOW do
		if ( byPriority[ p ] and byPriority[ p ][ name ] ) then return p end
	end
end

-- Hooks added since are found too; one already wrapped is left as it is. (An id that isn't a
-- string is an object, passed to its hook first: those stay as they are.)
function C.WrapOthers()
	if ( CLIENT and PBS.Active and !PBS.Active.on ) then return end   -- off runs nothing
	for _, h in ipairs( registered ) do
		local found = {}
		for name, fn in pairs( hook.GetTable()[ h.event ] or {} ) do
			if ( isstring( name ) and name != h.id and isfunction( fn ) and !wrapped[ fn ] ) then found[ name ] = fn end
		end
		for name, fn in pairs( found ) do
			local priority = PriorityOf( h.event, name )
			if ( priority != HOOK_MONITOR_HIGH and priority != HOOK_MONITOR_LOW or priority == nil ) then
				local w = LetPBSAnswer( fn )
				wrapped[ w ] = true
				others[ #others + 1 ] = { event = h.event, name = name, fn = fn, wrapper = w, priority = priority }
				hook.Add( h.event, name, w, priority )
			end
		end
	end
end

-- PBS switched off: the addons' own hooks again, unless they replaced or removed them meanwhile.
function C.UnwrapOthers()
	for _, o in ipairs( others ) do
		if ( ( hook.GetTable()[ o.event ] or {} )[ o.name ] == o.wrapper ) then hook.Add( o.event, o.name, o.fn, o.priority ) end
	end
	others = {}
end

function C.AddHook( event, id, fn )
	fn = LastWord( fn )
	registered[ #registered + 1 ] = { event = event, id = id, fn = fn }
	Add( event, id, fn, hook.GetULibTable and HOOK_LOW or nil )
end

-- Once every autorun file has run, again when the entities' and weapons' own files have, and
-- (client) whenever PBS is switched on.
hook.Add( "InitPostEntity", "pbs_capture_others", function() C.WrapOthers() end )
if ( CLIENT ) then
	hook.Add( "PBS_Activated", "pbs_capture_others", function() C.WrapOthers() end )
	hook.Add( "PBS_Deactivated", "pbs_capture_others", function() C.UnwrapOthers() end )
end

hook.Add( "Initialize", "pbs_capture_hooks", function()
	if ( hook.GetULibTable ) then
		for _, h in ipairs( registered ) do Add( h.event, h.id, h.fn, HOOK_LOW ) end
	end
	C.WrapOthers()
end )
