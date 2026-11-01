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

-- The map's doors as the server lists them (sv_doors.lua), by their map creation ID: the same
-- in every session, so a saved sound map finds its doors again.
SoundMap.serverDoors = SoundMap.serverDoors or nil   -- { { id, class, mins, maxs }, ... }
SoundMap.doorStates = SoundMap.doorStates or {}      -- [id] = how open, 0 .. 1
local function Doors()
	local doors = {}
	for _, d in ipairs( SoundMap.serverDoors or {} ) do
		doors[ #doors + 1 ] = { d.id, d.class, d.mins.x, d.mins.y, d.mins.z, d.maxs.x, d.maxs.y, d.maxs.z }
	end
	return doors
end

net.Receive( "pbs_doorlist", function()
	if ( net.ReadBool() or !SoundMap.serverDoors ) then SoundMap.serverDoors = {} end
	for i = 1, net.ReadUInt( 16 ) do
		SoundMap.serverDoors[ #SoundMap.serverDoors + 1 ] = { id = net.ReadUInt( 32 ), class = net.ReadString(), mins = net.ReadVector(), maxs = net.ReadVector() }
	end
	-- The list comes in parts: once it has settled, a map already loaded links these doors.
	timer.Create( "pbs_soundmap_relink", 0.5, 1, function()
		if ( !PBS.module or !PBS.module.SoundMapStatus ) then return end
		if ( PBS.module.SoundMapStatus() == "ready" and SoundMap.regions ) then SoundMap.Load() end
	end )
end )

-- Where people are (the players): the module never takes a box that holds one for the 3D skybox
-- (gm_flatgrass, round 11). Static props are seeds too, and a skybox is full of them.
local function People()
	local people = {}
	for _, ply in ipairs( player.GetAll() ) do
		if ( IsValid( ply ) ) then
			local p = ply:EyePos()
			people[ #people + 1 ] = p.x people[ #people + 1 ] = p.y people[ #people + 1 ] = p.z
		end
	end
	return people
end

function SoundMap.Bake()
	if ( !PBS.module or !PBS.module.SoundMapBake ) then return false, "no module" end
	if ( !SoundMap.serverDoors ) then return false, "the server hasn't sent the map's doors yet" end
	return PBS.module.SoundMapBake( { voxel = VOXEL[ cv.quality:GetInt() ] or 24, seeds = Seeds(), people = People(), doors = Doors() } )
end

function SoundMap.Load()
	if ( !PBS.module or !PBS.module.SoundMapLoad ) then return false, "no module" end
	-- The module links the doors to their doorways now, with the doors as the server lists them
	-- this session (closed pose, sv_doors.lua): a door change never needs a new bake (round 11).
	-- Before the list has come, the bake's own doors are used, and the load runs again once it has.
	local ok, err = PBS.module.SoundMapLoad( SoundMap.serverDoors and { doors = Doors() } or nil )
	SoundMap.loadedWithDoors = ok and SoundMap.serverDoors != nil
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
-- Doors (milestone 2): each door of the sound map is linked by its map ID, and how open it is
-- (the server sends every change, sv_doors.lua) goes to the module, which opens or shuts the
-- portal it sits in.
--
SoundMap.doorSent = SoundMap.doorSent or {}   -- [module index] = how open, as last passed on (tests)

local function SetDoor( i, open )
	if ( !PBS.module or !PBS.module.SoundMapSetDoor ) then return end
	PBS.module.SoundMapSetDoor( i, open )
	SoundMap.doorSent[ i ] = open
end

function SoundMap.LinkDoors()
	SoundMap.doorLinks, SoundMap.doorSent = {}, {}   -- [map ID] = the door's index in the module
	local doors = PBS.module.SoundMapDoors and PBS.module.SoundMapDoors()
	if ( !doors ) then return end
	for i, d in ipairs( doors ) do SoundMap.doorLinks[ d.ent ] = i end
	-- The module starts a map with every door open; each gets its state again.
	for id, i in pairs( SoundMap.doorLinks ) do SetDoor( i, SoundMap.doorStates[ id ] or 1 ) end
end

net.Receive( "pbs_doorstate", function()
	local links = SoundMap.doorLinks
	for k = 1, net.ReadUInt( 16 ) do
		local id, open = net.ReadUInt( 32 ), net.ReadUInt( 8 ) / 255
		SoundMap.doorStates[ id ] = open
		local i = links and links[ id ]
		if ( i ) then SetDoor( i, open ) end
	end
end )

-- A restarted engine starts the map with every door open again: link and send them anew.
hook.Add( "PBS_EngineStarted", "pbs_soundmap_doors", function() SoundMap.doorLinks = nil end )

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
	local regions = SoundMap.regions
	local space = here and regions and regions[ here ] and regions[ here ].space
	render.SetColorMaterial()
	for _, p in ipairs( SoundMap.portals ) do
		local c = V( p.center )
		if ( c:DistToSqr( eye ) < 3000 * 3000 ) then
			local u, v = V( p.u ) * ( p.width * 0.5 ), V( p.v ) * ( p.height * 0.5 )
			if ( p.joint ) then
				-- A joint between cells of one space (a hallway's stretches): a thin outline in the
				-- space's colour, not a doorway.
				local col = regions and regions[ p.a ] and RoomColor( regions[ p.a ].space ) or color_white
				render.DrawLine( c - u - v, c + u - v, col, false )
				render.DrawLine( c + u - v, c + u + v, col, false )
				render.DrawLine( c + u + v, c - u + v, col, false )
				render.DrawLine( c - u + v, c - u - v, col, false )
			else
				local col = p.door and Color( 255, 160, 40, 70 ) or ( ( p.a == here or p.b == here ) and Color( 60, 255, 120, 70 ) or Color( 80, 160, 255, 50 ) )
				render.DrawQuad( c - u - v, c + u - v, c + u + v, c - u + v, col )
				render.DrawQuad( c - u + v, c + u + v, c + u - v, c - u - v, col )
				render.DrawLine( c, c + V( p.normal ) * 24, Color( 255, 255, 255 ), false )
			end
		end
	end
	-- The space you are in, in one colour: every cell of it (a whole hallway).
	if ( space ) then
		for _, r in ipairs( regions ) do
			if ( r.space == space ) then render.DrawWireframeBox( vector_origin, angle_zero, V( r.mins ), V( r.maxs ), RoomColor( space ), true ) end
		end
	end
end )

PBS.Hook( "HUDPaint", "pbs_show_rooms", function()
	if ( !cv.show:GetBool() ) then return end
	local phase, progress, step, err = SoundMap.Status()
	local lines = { string.format( "Sound map: %s%s", phase, phase == "baking" and string.format( " %d%% (%s)", math.floor( progress * 100 ), step ) or "" ) }
	if ( err != "" ) then lines[ #lines + 1 ] = "  " .. err end
	local info = SoundMap.info
	if ( info ) then
		lines[ #lines + 1 ] = string.format( "  %d rooms in %d spaces (%d outdoors), %d portals (%d with doors), %.0f-unit cubes, baked in %.1f s", info.regions, info.spaces or info.regions, info.outdoorRegions, info.portals, info.portalsWithDoors, info.voxel, info.seconds )
		if ( info.doors and info.doors > 0 ) then
			lines[ #lines + 1 ] = string.format( "  doors: %d of %d linked to a doorway%s", info.doorsLinked or 0, info.doors, ( info.doorsUnlinked or 0 ) > 0 and string.format( " (%d in no doorway)", info.doorsUnlinked ) or "" )
		end
	end
	local eye = EyePos()
	local here = PBS.module and PBS.module.SoundMapRegionAt and PBS.module.SoundMapRegionAt( eye.x, eye.y, eye.z )
	if ( here and SoundMap.regions and SoundMap.regions[ here ] ) then
		local r = SoundMap.regions[ here ]
		local parts, volume = 0, 0
		for _, o in ipairs( SoundMap.regions ) do
			if ( o.space == r.space ) then parts = parts + 1 volume = volume + o.volume end
		end
		lines[ #lines + 1 ] = string.format( "  You are in room %d: %.0f m3%s, reverb %.2f / %.2f / %.2f s%s, %d portals", here, volume,
			parts > 1 and string.format( " (hallway, %d parts)", parts ) or "", r.rt60[ 1 ], r.rt60[ 2 ], r.rt60[ 3 ], r.outdoor and ", outdoors" or "", #r.portals )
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
