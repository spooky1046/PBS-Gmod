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
--   pbs_doorlist  (server -> client) the doors: id, class, bounds in the closed pose (what the
--                 sound map links to its doorways, at bake and again at every load)
--   pbs_doorstate (server -> client) id and how open, for every door that changed

util.AddNetworkString( "pbs_doorlist" )
util.AddNetworkString( "pbs_doorstate" )

local CLASSES = {
	prop_door_rotating = true, func_door = true, func_door_rotating = true, func_movelinear = true,
	func_breakable = true, func_breakable_surf = true, func_wall_toggle = true, func_brush = true,
}

local function Fraction( a, b, x )
	local span = a:Distance( b )
	if ( span < 1 ) then return 1 end
	return math.Clamp( a:Distance( x ) / span * 1.5, 0, 1 )   -- half way open already passes most of it
end

local function AngleOff( a, b )
	return math.max( math.abs( math.AngleDifference( a.p, b.p ) ), math.abs( math.AngleDifference( a.y, b.y ) ), math.abs( math.AngleDifference( a.r, b.r ) ) )
end

local function Openness( ent, class )
	if ( class == "prop_door_rotating" ) then
		local closed = ent:GetInternalVariable( "m_angRotationClosed" )
		if ( isangle( closed ) ) then return math.Clamp( AngleOff( ent:GetAngles(), closed ) / 45, 0, 1 ) end
		return ent:GetInternalVariable( "m_eDoorState" ) == 0 and 0 or 1
	elseif ( class == "func_door" or class == "func_movelinear" ) then
		local p1, p2 = ent:GetInternalVariable( "m_vecPosition1" ), ent:GetInternalVariable( "m_vecPosition2" )
		if ( isvector( p1 ) and isvector( p2 ) ) then return Fraction( p1, p2, ent:GetPos() ) end
		return ent:GetInternalVariable( "m_toggle_state" ) == 1 and 0 or 1
	elseif ( class == "func_door_rotating" ) then
		local a1, a2 = ent:GetInternalVariable( "m_vecAngle1" ), ent:GetInternalVariable( "m_vecAngle2" )
		if ( isangle( a1 ) and isangle( a2 ) ) then
			local span = AngleOff( a1, a2 )
			if ( span < 1 ) then return 1 end
			return math.Clamp( AngleOff( ent:GetAngles(), a1 ) / math.min( span, 45 ), 0, 1 )
		end
		return ent:GetInternalVariable( "m_toggle_state" ) == 1 and 0 or 1
	elseif ( class == "func_breakable_surf" ) then
		return ent:GetInternalVariable( "m_bIsBroken" ) == true and 1 or 0
	elseif ( class == "func_breakable" ) then
		return 0   -- once broken it is gone, and a missing door counts as open
	end
	-- func_wall_toggle, func_brush: a wall while solid and drawn.
	return ( ent:IsSolid() and !ent:GetNoDraw() ) and 0 or 1
end

local doors = {}    -- [id] = { ent, class, mins, maxs }
local states = {}   -- [id] = how open, as last sent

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
-- swung leaf happens to be.
local function ClosedBox( ent, class )
	if ( class == "prop_door_rotating" ) then
		local closed = ent:GetInternalVariable( "m_angRotationClosed" )
		if ( isangle( closed ) ) then return TurnedBox( ent, closed ) end
	elseif ( class == "func_door_rotating" ) then
		local closed = ent:GetInternalVariable( "m_vecAngle1" )
		if ( isangle( closed ) ) then return TurnedBox( ent, closed ) end
	elseif ( class == "func_door" or class == "func_movelinear" ) then
		local closed = ent:GetInternalVariable( "m_vecPosition1" )
		if ( isvector( closed ) ) then
			local lo, hi = ent:WorldSpaceAABB()
			local shift = closed - ent:GetPos()
			return lo + shift, hi + shift
		end
	end
	return ent:WorldSpaceAABB()
end

local function Collect()
	doors, states = {}, {}
	for class in pairs( CLASSES ) do
		for _, ent in ipairs( ents.FindByClass( class ) ) do
			local id = ent:MapCreationID()
			if ( id and id >= 0 ) then
				local lo, hi = ClosedBox( ent, class )
				doors[ id ] = { ent = ent, class = class, mins = lo, maxs = hi }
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
	local changed = {}
	for id, d in pairs( doors ) do
		local open = IsValid( d.ent ) and Openness( d.ent, d.class ) or 1   -- gone (broken): open
		if ( math.abs( open - ( states[ id ] or -1 ) ) > 0.02 ) then
			states[ id ] = open
			changed[ #changed + 1 ] = { id, open }
		end
	end
	if ( #changed == 0 ) then return end
	local recipients = Ready()
	if ( #recipients > 0 ) then SendStates( changed, recipients ) end
end )
