-- The sound map (PBS 2): rooms and portals of the current map, baked once and saved
-- (module: soundmap/bake.h). This file starts bakes, loads saved ones, and draws the rooms and
-- portals for checking (pbs_show_rooms 1).

local SoundMap = {}
PBS.SoundMap = SoundMap

local cv = {
	show = CreateClientConVar( "pbs_show_rooms", "0", false, false, "Draw the sound map: portals (doorways, corridor joints) and the room you are in.", 0, 1 ),
	quality = CreateClientConVar( "pbs_bake_quality", "1", true, false, "Sound map detail: 0 coarse (32-unit cubes), 1 normal (24), 2 fine (16, finds narrow vents; slower).", 0, 2 ),
}
local VOXEL = { [ 0 ] = 32, [ 1 ] = 24, [ 2 ] = 16 }

-- Doors, windows and breakables: linked to the portal they sit in, so they can open and shut it.
local DOOR_CLASSES = { "prop_door_rotating", "func_door", "func_door_rotating", "func_movelinear", "func_breakable", "func_breakable_surf", "func_wall_toggle", "func_brush" }

local function Seeds()
	local seeds = {}
	local function add( p ) seeds[ #seeds + 1 ] = p.x seeds[ #seeds + 1 ] = p.y seeds[ #seeds + 1 ] = p.z end
	local ply = LocalPlayer()
	if ( IsValid( ply ) ) then add( ply:EyePos() ) end
	for _, ent in ipairs( ents.GetAll() ) do
		if ( IsValid( ent ) and !ent:IsWeapon() and ent != ply ) then add( ent:WorldSpaceCenter() ) end
	end
	return seeds
end

local function Doors()
	local doors = {}
	for _, class in ipairs( DOOR_CLASSES ) do
		for _, ent in ipairs( ents.FindByClass( class ) ) do
			local lo, hi = ent:WorldSpaceAABB()
			doors[ #doors + 1 ] = { ent:EntIndex(), class, lo.x, lo.y, lo.z, hi.x, hi.y, hi.z }
		end
	end
	return doors
end

function SoundMap.Bake()
	if ( !PBS.module or !PBS.module.SoundMapBake ) then return false, "no module" end
	return PBS.module.SoundMapBake( { voxel = VOXEL[ cv.quality:GetInt() ] or 24, seeds = Seeds(), doors = Doors() } )
end

function SoundMap.Load()
	if ( !PBS.module or !PBS.module.SoundMapLoad ) then return false, "no module" end
	local ok, err = PBS.module.SoundMapLoad()
	-- Doors linked again too (each sends its state anew: the module starts a loaded map all open).
	if ( ok ) then SoundMap.Refresh() SoundMap.LinkDoors() end
	return ok, err
end

function SoundMap.Status()
	if ( !PBS.module or !PBS.module.SoundMapStatus ) then return "none", 0, "", "" end
	return PBS.module.SoundMapStatus()
end

-- Rooms and portals for drawing (fetched once per bake or load).
function SoundMap.Refresh()
	SoundMap.regions = PBS.module.SoundMapRegions()
	SoundMap.portals = PBS.module.SoundMapPortals()
	SoundMap.info = PBS.module.SoundMapInfo()
end

PBS.Hook( "Think", "pbs_soundmap", function()
	if ( !PBS.module or !PBS.module.SoundMapStatus ) then return end
	local phase = PBS.module.SoundMapStatus()
	-- By the door links, not the rooms: a loaded map fetched its rooms already (in-game test
	-- 2026-10-19: a saved sound map loaded with no door linked, so doors never shut anything).
	if ( phase == "ready" and !SoundMap.doorLinks ) then
		if ( !SoundMap.regions ) then SoundMap.Refresh() end
		SoundMap.LinkDoors()
	end
	if ( phase != "ready" ) then SoundMap.regions, SoundMap.portals, SoundMap.doorLinks = nil, nil, nil end
end )

--
-- Doors (milestone 2): each door of the sound map is found again among the map's entities (by its
-- index when baked, else the nearest of its class), and how open it is (the server sends it, see
-- sv_doors.lua) goes to the module, which opens or shuts the portal it sits in.
--
function SoundMap.LinkDoors()
	SoundMap.doorLinks = {}
	local doors = PBS.module.SoundMapDoors and PBS.module.SoundMapDoors()
	if ( !doors ) then return end
	for i, d in ipairs( doors ) do
		local centre = ( Vector( d.mins.x, d.mins.y, d.mins.z ) + Vector( d.maxs.x, d.maxs.y, d.maxs.z ) ) * 0.5
		local ent = Entity( d.ent )
		if ( !IsValid( ent ) or ent:GetClass() != d.class ) then
			ent = nil
			local best = 64 * 64
			for _, e in ipairs( ents.FindByClass( d.class ) ) do
				local dd = e:WorldSpaceCenter():DistToSqr( centre )
				if ( dd < best ) then best, ent = dd, e end
			end
		end
		SoundMap.doorLinks[ i ] = { ent = ent, class = d.class, centre = centre, open = -1 }
	end
end

local nextRelink = 0
PBS.Timer( "pbs_soundmap_doors", 0.1, function()
	local links = SoundMap.doorLinks
	if ( !links or !PBS.module or !PBS.module.SoundMapSetDoor ) then return end
	local relink = CurTime() > nextRelink
	if ( relink ) then nextRelink = CurTime() + 5 end
	for i, link in ipairs( links ) do
		-- A door the client hasn't seen yet (outside what the server sends) keeps its last state;
		-- one that is gone (a broken window) is open.
		local ent = link.ent
		if ( !IsValid( ent ) and relink ) then
			ent = nil
			local best = 64 * 64
			for _, e in ipairs( ents.FindByClass( link.class ) ) do
				local dd = e:WorldSpaceCenter():DistToSqr( link.centre )
				if ( dd < best ) then best, ent = dd, e end
			end
			link.ent = ent
		end
		local open = link.open < 0 and 1 or link.open
		if ( IsValid( ent ) and !ent:IsDormant() ) then open = ent:GetNW2Float( "pbs_open", 1 ) elseif ( link.ent == nil and relink ) then open = 1 end
		if ( math.abs( open - link.open ) > 0.02 ) then
			link.open = open
			PBS.module.SoundMapSetDoor( i, open )
		end
	end
end )

--
-- The room view.
--
local function V( t ) return Vector( t.x, t.y, t.z ) end
local COLORS = {}
local function RoomColor( i )
	if ( !COLORS[ i ] ) then COLORS[ i ] = HSVToColor( ( i * 137.508 ) % 360, 0.7, 1 ) end
	return COLORS[ i ]
end

PBS.Hook( "PostDrawTranslucentRenderables", "pbs_show_rooms", function( depth, sky )
	if ( depth or sky or !cv.show:GetBool() or !SoundMap.portals ) then return end
	local eye = EyePos()
	local here = PBS.module.SoundMapRegionAt( eye.x, eye.y, eye.z )
	render.SetColorMaterial()
	for _, p in ipairs( SoundMap.portals ) do
		local c = V( p.center )
		if ( c:DistToSqr( eye ) < 3000 * 3000 ) then
			local u, v = V( p.u ) * ( p.width * 0.5 ), V( p.v ) * ( p.height * 0.5 )
			local col = p.door and Color( 255, 160, 40, 70 ) or ( ( p.a == here or p.b == here ) and Color( 60, 255, 120, 70 ) or Color( 80, 160, 255, 50 ) )
			render.DrawQuad( c - u - v, c + u - v, c + u + v, c - u + v, col )
			render.DrawQuad( c - u + v, c + u + v, c + u - v, c - u - v, col )
			render.DrawLine( c, c + V( p.normal ) * 24, Color( 255, 255, 255 ), false )
		end
	end
	if ( here and SoundMap.regions and SoundMap.regions[ here ] ) then
		local r = SoundMap.regions[ here ]
		render.DrawWireframeBox( vector_origin, angle_zero, V( r.mins ), V( r.maxs ), RoomColor( here ), true )
	end
end )

PBS.Hook( "HUDPaint", "pbs_show_rooms", function()
	if ( !cv.show:GetBool() ) then return end
	local phase, progress, step, err = SoundMap.Status()
	local lines = { string.format( "Sound map: %s%s", phase, phase == "baking" and string.format( " %d%% (%s)", math.floor( progress * 100 ), step ) or "" ) }
	if ( err != "" ) then lines[ #lines + 1 ] = "  " .. err end
	local info = SoundMap.info
	if ( info ) then
		lines[ #lines + 1 ] = string.format( "  %d rooms (%d outdoors), %d portals (%d with doors), %.0f-unit cubes, baked in %.1f s", info.regions, info.outdoorRegions, info.portals, info.portalsWithDoors, info.voxel, info.seconds )
	end
	local eye = EyePos()
	local here = PBS.module and PBS.module.SoundMapRegionAt and PBS.module.SoundMapRegionAt( eye.x, eye.y, eye.z )
	if ( here and SoundMap.regions and SoundMap.regions[ here ] ) then
		local r = SoundMap.regions[ here ]
		lines[ #lines + 1 ] = string.format( "  You are in room %d: %.0f m3, reverb %.2f / %.2f / %.2f s%s, %d portals", here, r.volume, r.rt60[ 1 ], r.rt60[ 2 ], r.rt60[ 3 ], r.outdoor and ", outdoors" or "", #r.portals )
	end
	for i, line in ipairs( lines ) do
		draw.SimpleTextOutlined( line, "DermaDefaultBold", 20, ScrH() * 0.5 + i * 16, Color( 255, 255, 255 ), TEXT_ALIGN_LEFT, TEXT_ALIGN_TOP, 1, Color( 0, 0, 0 ) )
	end
end )

concommand.Add( "pbs_bake", function() print( "[PBS] bake:", SoundMap.Bake() ) end )

--
-- On joining a map: load its sound map, or offer to bake one (round 8 answer: a prompt).
--
local NEVER = "pbs/soundmap_never.txt"
local function NeverList()
	local list = {}
	for name in string.gmatch( file.Read( NEVER, "DATA" ) or "", "[^\r\n]+" ) do list[ name ] = true end
	return list
end
local function AddNever( map )
	file.CreateDir( "pbs" )
	file.Append( NEVER, map .. "\n" )
end

function SoundMap.Prompt()
	if ( IsValid( SoundMap.prompt ) ) then SoundMap.prompt:Remove() end
	local f = vgui.Create( "DFrame" )
	SoundMap.prompt = f
	f:SetTitle( "Physically Based Sound" )
	f:SetSize( 460, 190 )
	f:SetPos( ScrW() - 480, ScrH() * 0.25 )
	f:SetDraggable( true )
	f:ShowCloseButton( true )
	f:MakePopup()
	f:SetKeyboardInputEnabled( false )
	local text = vgui.Create( "DLabel", f )
	text:SetWrap( true )
	text:SetAutoStretchVertical( true )
	text:Dock( TOP )
	text:DockMargin( 8, 4, 8, 8 )
	text:SetText( "This map has no sound map yet. Baking one lets sound travel through its doorways and down its hallways the way it really would.\n\nIt runs in the background (you can keep playing, it may take a few minutes on a big map) and is saved for next time." )
	local row = vgui.Create( "DPanel", f )
	row:SetPaintBackground( false )
	row:Dock( BOTTOM )
	row:SetTall( 28 )
	row:DockMargin( 8, 0, 8, 6 )
	local function Button( label, fn )
		local b = vgui.Create( "DButton", row )
		b:SetText( label )
		b:Dock( LEFT )
		b:SetWide( 140 )
		b:DockMargin( 0, 0, 6, 0 )
		b.DoClick = function() fn() f:Remove() end
	end
	Button( "Bake now", function()
		local ok, err = SoundMap.Bake()
		if ( !ok ) then MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, "bake didn't start: ", tostring( err ), "\n" ) end
	end )
	Button( "Later", function() end )
	Button( "Never for this map", function() AddNever( game.GetMap() ) end )
end

local tried, prompted
PBS.Hook( "Think", "pbs_soundmap_join", function()
	if ( tried or !PBS.Map or PBS.Map.state.phase != "active" or !PBS.module or !PBS.module.SoundMapLoad ) then return end
	tried = true
	local ok, err = SoundMap.Load()
	if ( ok ) then return end
	MsgC( Color( 120, 220, 120 ), "[PBS] ", color_white, "no sound map for ", game.GetMap(), " (", tostring( err ), ")\n" )
	-- Tests bake on their own; maps marked "never" are left alone; once a session is enough.
	local wanted = GetConVar( "pbs_bake_prompt" )
	if ( prompted or ( wanted and !wanted:GetBool() ) or file.Exists( "pbs_test/soundmap.json", "DATA" ) or NeverList()[ game.GetMap() ] ) then return end
	prompted = true
	timer.Simple( 3, SoundMap.Prompt )
end )
-- PBS switched off and on again forgets the map: load it again then.
hook.Add( "PBS_EngineStopped", "pbs_soundmap", function() tried = false end )

-- A finished bake while playing: tell the player once.
local lastPhase
PBS.Hook( "Think", "pbs_soundmap_done", function()
	if ( !PBS.module or !PBS.module.SoundMapStatus ) then return end
	local phase, _, _, err = PBS.module.SoundMapStatus()
	if ( phase != lastPhase and lastPhase == "baking" ) then
		if ( phase == "ready" ) then
			local info = PBS.module.SoundMapInfo() or {}
			chat.AddText( Color( 120, 220, 120 ), "[PBS] ", color_white, string.format( "Sound map ready: %d rooms, %d portals (baked in %.0f s).", info.regions or 0, info.portals or 0, info.seconds or 0 ) )
		elseif ( phase == "failed" ) then
			chat.AddText( Color( 255, 180, 60 ), "[PBS] ", color_white, "Baking the sound map failed: ", tostring( err ) )
		end
	end
	lastPhase = phase
end )

-- While baking: a small progress line at the top of the screen.
PBS.Hook( "HUDPaint", "pbs_soundmap_progress", function()
	if ( !PBS.module or !PBS.module.SoundMapStatus ) then return end
	local phase, progress, step = PBS.module.SoundMapStatus()
	if ( phase != "baking" ) then return end
	draw.SimpleTextOutlined( string.format( "PBS: baking the sound map, %d%% (%s)", math.floor( progress * 100 ), step ), "DermaDefault", ScrW() * 0.5, 8, Color( 255, 255, 255 ), TEXT_ALIGN_CENTER, TEXT_ALIGN_TOP, 1, Color( 0, 0, 0 ) )
end )
