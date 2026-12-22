-- Doors for the sound map (PBS 2, milestone 2): every door, window and breakable of the map and
-- how open it is, 0 shut .. 1 open, sent to the clients running PBS. A door ajar already lets
-- most sound through, so 45 degrees counts as open.
--
-- Doors go by their map creation ID, which is the same in every session. Round 10: the client
-- used to find them by entity index, and indices move between sessions (a game for more players
-- reserves more of the first ones), so a saved sound map's doors were linked to the wrong
-- doors. The states come from here for every door, not only those near the player (a door the
-- client hadn't seen counted as open).
--
-- Round 12 (big doors): a door that slides, rises or lowers is as open as the share of its shut
-- place it no longer covers, from world positions (a door parented to another moving part used to
-- mix its parent-relative shut position with its world position, and land far from its doorway);
-- the module adds up the shares of a doorway's leaves. Also listed: gates and doors made of
-- physics boxes and trains, a func_brush the map turns on and off, and animated prop doors.
--
--   pbs_doorlist  (server -> client) the doors: id, class, bounds in the closed pose (what the
--                 sound map links to its doorways, at bake and again at every load)
--   pbs_doorstate (server -> client) id and how open, for every door that changed

util.AddNetworkString( "pbs_doorlist" )
util.AddNetworkString( "pbs_doorstate" )

local CLASSES = {
	prop_door_rotating = true, func_door = true, func_door_rotating = true, func_movelinear = true,
	func_breakable = true, func_breakable_surf = true, func_wall_toggle = true, func_brush = true,
	-- Round 12, listed only when shaped like a door leaf (DoorLike):
	func_physbox = true, func_physbox_multiplayer = true, func_tracktrain = true, func_train = true,
	prop_dynamic = true, prop_dynamic_override = true,
}
-- Doors that slide, rise or lower (their shut place is a box they move out of).
local SLIDERS = { func_door = true, func_movelinear = true }
-- Movers whose shut pose is the one they spawn in [H: true for gm_nihility's train doors and
-- gm_fork's physics gates]: open by how far they left it, or how far they turned.
local MOVERS = { func_physbox = true, func_physbox_multiplayer = true, func_tracktrain = true, func_train = true }
local PROPS = { prop_dynamic = true, prop_dynamic_override = true }

local AXES = { "x", "y", "z" }

-- A box shaped like a door leaf: its middle side at least 48, and thin (at most `ratio` of that).
local function DoorLike( lo, hi, ratio )
	local s = { hi.x - lo.x, hi.y - lo.y, hi.z - lo.z }
	table.sort( s )
	return s[ 2 ] >= 48 and s[ 1 ] <= ratio * s[ 2 ]
end

-- How much of its shut box `d` a box (lo, hi) still covers: the overlap in the shut box's plane
-- (its two largest sides), 1 shut .. 0 clear of it; a leaf off its plane (pushed back, swung or
-- fallen out) counts less, and nothing 16 units off it [H].
local function Covered( lo, hi, d )
	local covered = 1
	for k, a in ipairs( AXES ) do
		local over = math.min( hi[ a ], d.maxs[ a ] ) - math.max( lo[ a ], d.mins[ a ] )
		if ( k == d.thin ) then
			if ( over < 0 ) then covered = covered * math.Clamp( 1 + over / 16, 0, 1 ) end
		else
			local span = d.maxs[ a ] - d.mins[ a ]
			if ( span > 0.5 ) then covered = covered * math.Clamp( over / span, 0, 1 ) end
		end
	end
	return covered
end

local function AngleOff( a, b )
	return math.max( math.abs( math.AngleDifference( a.p, b.p ) ), math.abs( math.AngleDifference( a.y, b.y ) ), math.abs( math.AngleDifference( a.r, b.r ) ) )
end

-- An animated prop door: by its sequence and how far through it is [H: heuristic on the names
-- props_mining/techgate01 and props_lab/elevatordoor use, check in game].
local function Animated( ent )
	local name = string.lower( ent:GetSequenceName( ent:GetSequence() ) or "" )
	local open, close = string.find( name, "open", 1, true ), string.find( name, "clos", 1, true )
	if ( string.find( name, "idle", 1, true ) ) then return ( open and !close ) and 1 or 0 end   -- idleopen / idleclosed
	local cycle = math.Clamp( ent:GetCycle() or 0, 0, 1 )
	if ( open and !close ) then return cycle end
	if ( close ) then return 1 - cycle end
	return 0
end

local function Openness( ent, class, d )
	if ( class == "prop_door_rotating" ) then
		local closed = ent:GetInternalVariable( "m_angRotationClosed" )
		if ( isangle( closed ) ) then return math.Clamp( AngleOff( ent:GetLocalAngles(), closed ) / 45, 0, 1 ) end
		return ent:GetInternalVariable( "m_eDoorState" ) == 0 and 0 or 1
	elseif ( SLIDERS[ class ] ) then
		local lo, hi = ent:WorldSpaceAABB()
		return 1 - Covered( lo, hi, d )
	elseif ( class == "func_door_rotating" ) then
		local a1, a2 = ent:GetInternalVariable( "m_vecAngle1" ), ent:GetInternalVariable( "m_vecAngle2" )
		if ( isangle( a1 ) and isangle( a2 ) ) then
			local span = AngleOff( a1, a2 )
			if ( span < 1 ) then return 1 end
			return math.Clamp( AngleOff( ent:GetLocalAngles(), a1 ) / math.min( span, 45 ), 0, 1 )
		end
		return ent:GetInternalVariable( "m_toggle_state" ) == 1 and 0 or 1
	elseif ( MOVERS[ class ] ) then
		local lo, hi = ent:WorldSpaceAABB()
		return math.max( 1 - Covered( lo, hi, d ), math.Clamp( AngleOff( ent:GetAngles(), d.angles ) / 45, 0, 1 ) )
	elseif ( PROPS[ class ] ) then
		return Animated( ent )
	elseif ( class == "func_breakable_surf" ) then
		return ent:GetInternalVariable( "m_bIsBroken" ) == true and 1 or 0
	elseif ( class == "func_breakable" ) then
		return 0   -- once broken it is gone, and a missing door counts as open
	end
	-- func_wall_toggle, func_brush: a wall while solid and drawn.
	return ( ent:IsSolid() and !ent:GetNoDraw() ) and 0 or 1
end

local doors = {}    -- [id] = { ent, class, mins, maxs, thin, angles }
local states = {}   -- [id] = how open, as last sent

-- A position in an entity's parent frame, in the world (no parent: it is already).
local function WorldOf( ent, localPos )
	local parent = ent:GetParent()
	if ( IsValid( parent ) ) then return parent:LocalToWorld( localPos ) end
	return localPos
end

-- How far a sliding door is from its shut place, in the world (round 12). m_vecPosition1 is its
-- shut origin in its parent's frame (doors.cpp: GetLocalOrigin() at spawn), so it goes through the
-- parent; and a parent that is itself a sliding door standing open carries the child with it
-- (telescoping shutters), so its own way back is added.
local function ShutShift( ent, depth )
	if ( depth > 8 or !SLIDERS[ ent:GetClass() ] ) then return Vector( 0, 0, 0 ) end
	local p1 = ent:GetInternalVariable( "m_vecPosition1" )
	if ( !isvector( p1 ) ) then return Vector( 0, 0, 0 ) end
	local shift = WorldOf( ent, p1 ) - ent:GetPos()
	local parent = ent:GetParent()
	if ( IsValid( parent ) ) then shift = shift + ShutShift( parent, depth + 1 ) end
	return shift
end

-- The angles in the world of angles in the entity's parent frame.
local function WorldAngles( ent, ang )
	local parent = ent:GetParent()
	if ( IsValid( parent ) ) then return parent:LocalToWorldAngles( ang ) end
	return ang
end

-- The box of the entity's own bounds turned to `ang` about its origin, in world space.
local function TurnedBox( ent, ang )
	local lo, hi = ent:OBBMins(), ent:OBBMaxs()
	local pos = ent:GetPos()
	local mins, maxs
	for i = 0, 7 do
		local corner = Vector( bit.band( i, 1 ) != 0 and hi.x or lo.x, bit.band( i, 2 ) != 0 and hi.y or lo.y, bit.band( i, 4 ) != 0 and hi.z or lo.z )
		local p = LocalToWorld( corner, angle_zero, pos, ang )
		if ( !mins ) then
			mins, maxs = Vector( p ), Vector( p )
		else
			mins.x, mins.y, mins.z = math.min( mins.x, p.x ), math.min( mins.y, p.y ), math.min( mins.z, p.z )
			maxs.x, maxs.y, maxs.z = math.max( maxs.x, p.x ), math.max( maxs.y, p.y ), math.max( maxs.z, p.z )
		end
	end
	return mins, maxs
end

-- A door's box in its closed pose (round 11): the sound map links a door to the doorway it shuts,
-- so a door that spawns open (or stands open when the list is taken) must not be linked where its
-- swung leaf happens to be. Movers and props: the pose they spawned in.
local function ClosedBox( ent, class )
	if ( class == "prop_door_rotating" ) then
		local closed = ent:GetInternalVariable( "m_angRotationClosed" )
		if ( isangle( closed ) ) then return TurnedBox( ent, WorldAngles( ent, closed ) ) end
	elseif ( class == "func_door_rotating" ) then
		local closed = ent:GetInternalVariable( "m_vecAngle1" )
		if ( isangle( closed ) ) then return TurnedBox( ent, WorldAngles( ent, closed ) ) end
	elseif ( SLIDERS[ class ] ) then
		local lo, hi = ent:WorldSpaceAABB()
		local shift = ShutShift( ent, 0 )
		return lo + shift, hi + shift
	end
	return ent:WorldSpaceAABB()
end

-- Which func_brush the map turns on and off (round 12): an output that sends it Enable, Disable or
-- Toggle, or it starts off. Such a func_brush is a door (the module leaves it out of the walls:
-- world.cpp, from the same entity lump); any other is a wall for good and is not listed. Map
-- entities pass their keys here as they spawn, before InitPostEntity [H: this file is included
-- from autorun, before the map's entities spawn].
local toggled, toggledPrefix, startOff, sawKeys = {}, {}, {}, false
hook.Add( "EntityKeyValue", "pbs_doors", function( ent, key, value )
	sawKeys = true
	if ( !isstring( value ) ) then return end
	if ( string.lower( key ) == "startdisabled" ) then
		if ( tonumber( value ) == 1 ) then startOff[ ent ] = true end
		return
	end
	local sep = string.find( value, "\27", 1, true ) and "\27" or ","
	if ( !string.find( value, sep, 1, true ) ) then return end
	local parts = string.Explode( sep, value )
	if ( #parts < 4 or parts[ 1 ] == "" ) then return end
	local input = string.lower( parts[ 2 ] )
	if ( input != "enable" and input != "disable" and input != "toggle" ) then return end
	local target = string.lower( parts[ 1 ] )
	if ( string.sub( target, -1 ) == "*" ) then toggledPrefix[ string.sub( target, 1, -2 ) ] = true else toggled[ target ] = true end
end )

local function Toggled( ent )
	if ( !sawKeys ) then return true end   -- this file reloaded mid-game: no keys seen, so take any
	if ( ( ent:GetInternalVariable( "m_iSolidity" ) or 0 ) != 0 ) then return false end   -- never or always solid
	if ( startOff[ ent ] ) then return true end
	local name = string.lower( ent:GetName() or "" )
	if ( name == "" ) then return false end
	if ( toggled[ name ] ) then return true end
	for prefix in pairs( toggledPrefix ) do
		if ( string.sub( name, 1, #prefix ) == prefix ) then return true end
	end
	return false
end

-- A prop with open and close animations (round 12).
local function PropDoor( ent )
	if ( ent:GetSolid() == SOLID_NONE or ent:GetNoDraw() ) then return false end
	local lo, hi = ent:WorldSpaceAABB()
	if ( !DoorLike( lo, hi, 0.5 ) ) then return false end
	local open, close = false, false
	for _, name in pairs( ent:GetSequenceList() or {} ) do
		local n = string.lower( name )
		if ( string.find( n, "open", 1, true ) ) then open = true end
		if ( string.find( n, "clos", 1, true ) ) then close = true end
	end
	return open and close
end

local function Listed( ent, class )
	if ( class == "func_brush" ) then
		-- Shaped like a door leaf, as the module asks (world.cpp): a thick one stays a wall there.
		local lo, hi = ent:WorldSpaceAABB()
		local s = { hi.x - lo.x, hi.y - lo.y, hi.z - lo.z }
		table.sort( s )
		return Toggled( ent ) and s[ 2 ] >= 32 and s[ 1 ] <= math.max( 0.35 * s[ 2 ], 24 )
	end
	if ( MOVERS[ class ] ) then
		local lo, hi = ent:WorldSpaceAABB()
		return DoorLike( lo, hi, 0.35 )
	end
	if ( PROPS[ class ] ) then return PropDoor( ent ) end
	return true
end

-- The shut box's thin side (1 x, 2 y, 3 z), for Covered.
local function ThinAxis( lo, hi )
	local s = { hi.x - lo.x, hi.y - lo.y, hi.z - lo.z }
	local thin = 1
	if ( s[ 2 ] < s[ thin ] ) then thin = 2 end
	if ( s[ 3 ] < s[ thin ] ) then thin = 3 end
	return thin
end

local function Collect()
	doors, states = {}, {}
	for class in pairs( CLASSES ) do
		for _, ent in ipairs( ents.FindByClass( class ) ) do
			local id = ent:MapCreationID()
			if ( id and id >= 0 and Listed( ent, class ) ) then
				local lo, hi = ClosedBox( ent, class )
				local d = { ent = ent, class = class, mins = lo, maxs = hi }
				if ( SLIDERS[ class ] or MOVERS[ class ] ) then
					d.thin = ThinAxis( lo, hi )
					d.angles = ent:GetAngles()
				end
				doors[ id ] = d
			end
		end
	end
end

local function SendList( ply )
	local ids = table.GetKeys( doors )
	table.sort( ids )
	-- In parts of 200, to stay well inside a net message.
	for first = 1, math.max( 1, #ids ), 200 do
		net.Start( "pbs_doorlist" )
		net.WriteBool( first == 1 )   -- a new list
		local last = math.min( #ids, first + 199 )
		net.WriteUInt( math.max( 0, last - first + 1 ), 16 )
		for i = first, last do
			local d = doors[ ids[ i ] ]
			net.WriteUInt( ids[ i ], 32 )
			net.WriteString( d.class )
			net.WriteVector( d.mins )
			net.WriteVector( d.maxs )
		end
		net.Send( ply )
	end
end

local function SendStates( list, recipients )
	for first = 1, #list, 500 do
		net.Start( "pbs_doorstate" )
		local last = math.min( #list, first + 499 )
		net.WriteUInt( last - first + 1, 16 )
		for i = first, last do
			net.WriteUInt( list[ i ][ 1 ], 32 )
			net.WriteUInt( math.Round( list[ i ][ 2 ] * 255 ), 8 )
		end
		net.Send( recipients )
	end
end

local function Ready()
	local out = {}
	for _, ply in ipairs( player.GetHumans() ) do
		if ( PBS.RelayReady and PBS.RelayReady( ply ) ) then out[ #out + 1 ] = ply end
	end
	return out
end

-- A client that starts running PBS gets the list and every door's state.
hook.Add( "PBS_ClientReady", "pbs_doors", function( ply )
	SendList( ply )
	local all = {}
	for id, open in pairs( states ) do all[ #all + 1 ] = { id, open } end
	if ( #all > 0 ) then SendStates( all, ply ) end
end )

hook.Add( "InitPostEntity", "pbs_doors", Collect )
Collect()   -- this file reloaded mid-game (on a fresh start there's nothing yet; InitPostEntity has it)
hook.Add( "PostCleanupMap", "pbs_doors", function()
	Collect()
	for _, ply in ipairs( Ready() ) do SendList( ply ) end
end )

timer.Create( "pbs_doors", 0.2, 0, function()
	if ( !PBS.RelayAnyReady or !PBS.RelayAnyReady() ) then return end   -- nobody runs PBS; the first who does gets what changed since at the next look
	local changed = {}
	for id, d in pairs( doors ) do
		local open = IsValid( d.ent ) and Openness( d.ent, d.class, d ) or 1   -- gone (broken): open
		if ( math.abs( open - ( states[ id ] or -1 ) ) > 0.02 ) then
			states[ id ] = open
			changed[ #changed + 1 ] = { id, open }
		end
	end
	if ( #changed == 0 ) then return end
	local recipients = Ready()
	if ( #recipients > 0 ) then SendStates( changed, recipients ) end
end )

-- For the tests (sv_soundmap_test.lua): the coverage rule on two boxes.
PBS.DoorCovered = function( lo, hi, mins, maxs ) return Covered( lo, hi, { mins = mins, maxs = maxs, thin = ThinAxis( mins, maxs ) } ) end
