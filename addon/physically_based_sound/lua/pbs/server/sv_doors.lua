-- Door states for the sound map (PBS 2, milestone 2): how open each door, window and breakable
-- is, 0 shut .. 1 open, sent to the clients on the entity (they can't read a door's state
-- themselves). A door ajar already lets most sound through, so 45 degrees counts as open.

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
		return 0   -- once broken it is gone, and a missing entity counts as open
	end
	-- func_wall_toggle, func_brush: a wall while solid and drawn.
	return ( ent:IsSolid() and !ent:GetNoDraw() ) and 0 or 1
end

local doors = {}
local function Collect()
	doors = {}
	for class in pairs( CLASSES ) do
		for _, ent in ipairs( ents.FindByClass( class ) ) do doors[ #doors + 1 ] = ent end
	end
end
hook.Add( "InitPostEntity", "pbs_doors", Collect )
hook.Add( "PostCleanupMap", "pbs_doors", Collect )
hook.Add( "OnEntityCreated", "pbs_doors", function( ent )
	if ( IsValid( ent ) and CLASSES[ ent:GetClass() ] ) then doors[ #doors + 1 ] = ent end
end )

timer.Create( "pbs_doors", 0.2, 0, function()
	for i = #doors, 1, -1 do
		local ent = doors[ i ]
		if ( !IsValid( ent ) ) then
			table.remove( doors, i )
		else
			local open = Openness( ent, ent:GetClass() )
			if ( math.abs( open - ent:GetNW2Float( "pbs_open", -1 ) ) > 0.02 ) then ent:SetNW2Float( "pbs_open", open ) end
		end
	end
end )
