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
		if ( C.OnStopSound and isstring( name ) ) then C.OnStopSound( self, name ) end
		return orig( self, name, ... )
	end
end )

do
	local origCreate = CreateSound
	if ( isfunction( origCreate ) and !wrapped[ origCreate ] ) then
		local function wrapper( ent, name, filter, ... )
			local patch = origCreate( ent, name, filter, ... )
			if ( patch ) then patchInfo[ patch ] = { ent = ent, name = name, filter = Players( filter ) } end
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
-- else saw them; pills' muted steps played anyway, doubling their own. A hook that changes a
-- sound and returns true ends the hook chain before PBS: that sound stays vanilla.
-- With ULib (which replaces the hook library) HOOK_LOW still runs before the gamemode and can
-- return false; ULib loads after this file, so hooks are registered again once every autorun
-- file has run.
--
local registered = {}

-- On the client they come and go with PBS (cl_active.lua: off runs nothing).
local function Add( event, id, fn, priority )
	if ( CLIENT and PBS.Hook ) then PBS.Hook( event, id, fn, priority ) else hook.Add( event, id, fn, priority ) end
end

function C.AddHook( event, id, fn )
	registered[ #registered + 1 ] = { event = event, id = id, fn = fn }
	Add( event, id, fn, hook.GetULibTable and HOOK_LOW or nil )
end

hook.Add( "Initialize", "pbs_capture_hooks", function()
	if ( !hook.GetULibTable ) then return end
	for _, h in ipairs( registered ) do Add( h.event, h.id, h.fn, HOOK_LOW ) end
end )
