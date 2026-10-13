-- Settings window (plan A17): presets, sliders and switches for everything PBS does. Opens on a
-- key (F10 by default, test drop 5 feedback), with `pbs_menu`, and from the spawn menu
-- (Utilities > Physically Based Sound). Every control is a pbs_* console variable, so all of it
-- can also be set from the console.

local menuKey = CreateClientConVar( "pbs_menu_key", tostring( KEY_F10 ), true, false, "Key that opens the PBS settings window (a KEY_ number; F10 by default, 0 = none)." )

local Settings = {}
PBS.Settings = Settings

-- Quality presets: more rays, bounces and updates cost more CPU on PBS's background threads,
-- never on the audio thread. High is the default. (Calibrating them on your friend's PC is M6.)
local QUALITY = { "pbs_reverb_rays", "pbs_reverb_bounces", "pbs_reverb_duration", "pbs_reverb_rate", "pbs_occlusion_samples" }
local PRESETS = {
	{ name = "Low", values = { 1024, 32, 1.5, 4, 8 } },
	{ name = "Medium", values = { 2048, 48, 2, 5, 12 } },
	{ name = "High", values = { 4096, 64, 3, 6, 16 } },
	{ name = "Ultra", values = { 8192, 64, 3, 8, 32 } },
	{ name = "Max", values = { 16384, 64, 3, 10, 48 } },
}

function Settings.CurrentPreset()
	for _, p in ipairs( PRESETS ) do
		local same = true
		for i, name in ipairs( QUALITY ) do
			local c = GetConVar( name )
			if ( !c or math.abs( c:GetFloat() - p.values[ i ] ) > 1e-3 ) then same = false break end
		end
		if ( same ) then return p.name end
	end
	return "Custom"
end

function Settings.ApplyPreset( name )
	for _, p in ipairs( PRESETS ) do
		if ( p.name == name ) then
			for i, cvar in ipairs( QUALITY ) do RunConsoleCommand( cvar, tostring( p.values[ i ] ) ) end
		end
	end
end

-- Everything "Reset to defaults" puts back (saved client settings only).
local RESETTABLE = {
	"pbs_enable", "pbs_volume", "pbs_doppler", "pbs_hrtf", "pbs_air_absorption", "pbs_speed_of_sound", "pbs_distance_scale",
	"pbs_emphasis_side", "pbs_emphasis_height", "pbs_ear_ringing", "pbs_vehicle_muffle", "pbs_compat_epvc", "pbs_occlusion", "pbs_occlusion_thickness", "pbs_occlusion_bend", "pbs_occlusion_samples", "pbs_occlusion_floor",
	"pbs_reverb", "pbs_reverb_level", "pbs_reverb_recorded", "pbs_reverb_rays", "pbs_reverb_bounces", "pbs_reverb_duration", "pbs_reverb_rate",
	"pbs_pathing", "pbs_pathing_spacing", "pbs_props", "pbs_reverb_spots", "pbs_map_auto", "pbs_debug", "pbs_menu_key",
	"pbs_reverb_loud", "pbs_blast_bass", "pbs_blast_thump", "pbs_deafness", "pbs_wind", "pbs_body_block", "pbs_ground_effect", "pbs_muzzle",
	"pbs_nearmiss_hear", "pbs_compat_m9k_nearmiss", "pbs_compat_gwater2", "pbs_far_echo", "pbs_far_horizon",
}

-- Settings that live on the server: only the host (or an admin) can change them.
local function CanChangeServer()
	local ply = LocalPlayer()
	return game.SinglePlayer() or ( IsValid( ply ) and ( ply:IsListenServerHost() or ply:IsSuperAdmin() ) )
end

--
-- Building blocks.
--
local function Note( parent, text )
	local l = vgui.Create( "DLabel", parent )
	l:SetText( text )
	l:SetWrap( true )
	l:SetAutoStretchVertical( true )
	l:SetTextColor( Color( 90, 90, 90 ) )
	l:Dock( TOP )
	l:DockMargin( 24, 0, 8, 8 )
	return l
end

local function Heading( parent, text )
	local l = vgui.Create( "DLabel", parent )
	l:SetText( text )
	l:SetFont( "DermaDefaultBold" )
	l:SetTextColor( Color( 30, 30, 30 ) )
	l:Dock( TOP )
	l:DockMargin( 4, 10, 4, 4 )
	return l
end

-- What an option costs, from the benchmark (pbs_benchmark, High preset): the audio itself is about
-- 1 ms of work per 21 ms block; the wall checks and the reverb run on background threads, so a
-- heavy setting there makes those updates slower, never the sound choppy.
local COST_COLOR = { none = Color( 90, 140, 90 ), low = Color( 60, 140, 60 ), medium = Color( 190, 130, 20 ), high = Color( 200, 60, 50 ) }
local function Cost( parent, level, text )
	local l = vgui.Create( "DLabel", parent )
	l:SetText( "Cost: " .. level .. ( text and ( ", " .. text ) or "" ) )
	l:SetWrap( true )
	l:SetAutoStretchVertical( true )
	l:SetTextColor( COST_COLOR[ level ] or COST_COLOR.medium )
	l:Dock( TOP )
	l:DockMargin( 24, -6, 8, 8 )
	return l
end

local function Check( parent, label, cvar, help, server )
	local c = vgui.Create( "DCheckBoxLabel", parent )
	c:SetText( label .. ( server and " (host only)" or "" ) )
	c:SetTextColor( Color( 30, 30, 30 ) )
	c:SetConVar( cvar )
	c:Dock( TOP )
	c:DockMargin( 4, 4, 4, 2 )
	if ( server and !CanChangeServer() ) then c:SetEnabled( false ) end
	if ( help ) then Note( parent, help ) end
	return c
end

local function Slider( parent, label, cvar, min, max, decimals, help )
	local s = vgui.Create( "DNumSlider", parent )
	s:SetText( label )
	s:SetMin( min )
	s:SetMax( max )
	s:SetDecimals( decimals )
	s:SetConVar( cvar )
	s:SetDark( true )
	s:Dock( TOP )
	s:DockMargin( 4, 2, 4, 0 )
	if ( help ) then Note( parent, help ) end
	return s
end

local function Page( sheet, title, icon )
	local scroll = vgui.Create( "DScrollPanel", sheet )
	scroll:DockPadding( 8, 4, 8, 8 )
	sheet:AddSheet( title, scroll, icon )
	return scroll
end

--
-- The window.
--
function Settings.Open()
	if ( IsValid( Settings.window ) ) then Settings.window:Remove() end
	local f = vgui.Create( "DFrame" )
	Settings.window = f
	f:SetTitle( "Physically Based Sound " .. ( PBS.VERSION or "" ) .. "   (" .. string.upper( input.GetKeyName( menuKey:GetInt() ) or "pbs_menu" ) .. " to close)" )
	f:SetSize( math.min( 640, ScrW() - 40 ), math.min( 620, ScrH() - 40 ) )
	f:Center()
	f:MakePopup()
	f:SetKeyboardInputEnabled( true )

	local sheet = vgui.Create( "DPropertySheet", f )
	sheet:Dock( FILL )

	-- Sound.
	local p = Page( sheet, "Sound", "icon16/sound.png" )
	Check( p, "Physically Based Sound on", "pbs_enable", "Off plays the normal game sound." )
	Heading( p, "Quality preset" )
	local combo = vgui.Create( "DComboBox", p )
	combo:Dock( TOP )
	combo:DockMargin( 4, 0, 300, 2 )
	for _, preset in ipairs( PRESETS ) do combo:AddChoice( preset.name ) end
	combo:SetValue( Settings.CurrentPreset() )
	combo.OnSelect = function( _, _, value ) Settings.ApplyPreset( value ) end
	Note( p, "How detailed the reverb and the wall checks are. Higher costs more CPU on background threads; the sound itself never waits for it. Custom means you changed the Quality tab." )
	Heading( p, "Strength" )
	Slider( p, "Volume", "pbs_volume", 0, 2, 2, "On top of the game's own volume." )
	Slider( p, "Reverb and echo", "pbs_reverb_level", 0, 2, 2, "1 is the default (a little under the physical level), 0 is none." )
	Slider( p, "Through walls", "pbs_occlusion_floor", 0, 4, 2, "How much of a sound behind a wall still comes through. 0 is none, 1 the default." )
	Slider( p, "Distance", "pbs_distance_scale", 0.5, 3, 2, "Above 1, everything carries further." )
	Slider( p, "Doppler", "pbs_doppler", 0, 2, 2, "Pitch change of moving sounds. 0 is off." )
	Heading( p, "Direction" )
	Slider( p, "Stronger left/right", "pbs_emphasis_side", 0, 1, 2, "A sound to the side gets quieter in the far ear, up to 9 dB. 0 is natural." )
	Slider( p, "Stronger above/below", "pbs_emphasis_height", 0, 1, 2, "Sounds above get brighter, below duller, up to 6 dB. 0 is natural." )

	-- Features.
	p = Page( sheet, "Features", "icon16/brick.png" )
	Heading( p, "Hearing direction" )
	Check( p, "3D audio for headphones (HRTF)", "pbs_hrtf", "Direction, including above and below. Off plays every sound from the middle." )
	Cost( p, "low", "most of the ~1 ms of audio work per block" )
	Check( p, "Far sounds lose their highs", "pbs_air_absorption" )
	Cost( p, "none" )
	Heading( p, "Walls" )
	Check( p, "Walls block sound", "pbs_occlusion" )
	Cost( p, "medium", "background thread, a few rays per sound" )
	Check( p, "Thicker walls block more", "pbs_occlusion_thickness" )
	Cost( p, "low", "one more ray per sound" )
	Check( p, "Sound bends around corners and through doorways", "pbs_occlusion_bend", "Found from the map as you play, no baking. Bass bends round more easily than treble." )
	Cost( p, "medium", "background thread; walls and bending together measured 2 to 4 ms per update for 32 sounds" )
	Check( p, "Sound around corners, baked", "pbs_pathing", "The long way round, through rooms and corridors. Bakes the area around you the first time (5 to 15 s, see the Map tab), then it's saved." )
	Cost( p, "medium", "a one-off bake per map, then little" )
	Check( p, "Props block sound", "pbs_props", "Crates, barrels and contraption parts block and reflect sound." )
	Cost( p, "medium", "rebuilds the scene when props move; heavy with big contraptions" )
	Heading( p, "Reverb" )
	Check( p, "Reverb and outdoor echo", "pbs_reverb" )
	Cost( p, "high", "background thread, 10 to 16 ms per update (the Quality tab sets how often)" )
	Check( p, "Less reverb on sounds that have their own echo", "pbs_reverb_recorded", "Many weapon sounds have a room or a distant echo recorded in; PBS's echo backs off on those so the two don't stack." )
	Cost( p, "none" )
	Slider( p, "Reverb of very loud sounds", "pbs_reverb_loud", 0, 1, 2, "Explosions and gunshots fill a room less than their loudness says; 1 treats them like any sound, lower is drier." )
	Cost( p, "none" )
	Slider( p, "Far echo", "pbs_far_echo", 0, 2, 2, "Gunfire and explosions echo back from distant buildings, cliffs and hills, seconds later and duller, from their direction. 0 is off (MW Base guns then keep their own echo layer)." )
	Cost( p, "low", "a few traces when you move 4 m; audio thread under 0.1 ms per block" )
	Slider( p, "Far echo from the horizon", "pbs_far_horizon", 0, 2, 2, "Where the map is open sky to its edge, a faint rolling echo from the land beyond, like real tree lines and hills." )
	Cost( p, "none" )
	Check( p, "Reverb from where loud sounds are (experimental)", "pbs_reverb_spots", "A shot in a hall keeps the hall's reverb even when you're outside it." )
	Cost( p, "high", "about 10 ms of background CPU per place, up to 2 places" )
	Heading( p, "Game" )
	Check( p, "Physics impacts as loud as they hit", "pbs_impacts", "Heavy and fast hits carry further and sound heavier; metal rings.", true )
	Cost( p, "none" )
	Check( p, "Take over NPC speech", "pbs_take_speech", "Lip sync and captions keep working.", true )
	Cost( p, "none" )
	Check( p, "Proximity voice chat follows PBS", "pbs_compat_epvc", "With Enhanced Proximity Voice Chat: voices are muffled by walls, water and vehicles the way PBS hears them." )
	Cost( p, "low", "one wall check per talker, 5 times a second" )
	Check( p, "GWater2 water counts as water", "pbs_compat_gwater2", "With your head in GWater2's fluid, you hear as under water." )
	Cost( p, "low", "one check 10 times a second" )

	-- Real-life effects (round 8).
	p = Page( sheet, "Real life", "icon16/weather_clouds.png" )
	Heading( p, "Distance" )
	local sos = vgui.Create( "DComboBox", p )
	sos:Dock( TOP )
	sos:DockMargin( 4, 4, 300, 2 )
	local SOS = { "Off", "Far loud sounds (gunfire, explosions)", "Every sound" }
	for i, label in ipairs( SOS ) do sos:AddChoice( label, i - 1 ) end
	sos:SetValue( SOS[ math.Clamp( GetConVar( "pbs_speed_of_sound" ):GetInt(), 0, 2 ) + 1 ] )
	sos.OnSelect = function( _, _, _, value ) RunConsoleCommand( "pbs_speed_of_sound", tostring( value ) ) end
	Note( p, "Speed of sound: a gun 343 m away is heard a second after its flash, like real thunder. \"Far loud sounds\" delays gunfire and explosions further than 20 m; \"every sound\" delays everything, footsteps too." )
	Cost( p, "none" )
	Slider( p, "Ground effect", "pbs_ground_effect", 0, 1, 2, "Over grass, dirt, sand and snow, far sounds lose some middle tones to the ground's reflection." )
	Cost( p, "low", "one trace when a far sound starts" )
	Slider( p, "Gun direction", "pbs_muzzle", 0, 1, 2, "A gun is louder and brighter in front of the barrel than behind the shooter." )
	Cost( p, "none" )
	Slider( p, "People block sound", "pbs_body_block", 0, 1, 2, "Players and NPCs between you and a sound take a little of its treble (about 3 dB each)." )
	Cost( p, "low", "audio thread, under 0.1 ms per block" )
	Heading( p, "Explosions" )
	Slider( p, "Explosion bass (dB)", "pbs_blast_bass", 0, 12, 1, "Extra low end on explosions so they have weight." )
	Cost( p, "none" )
	Slider( p, "Explosion thump", "pbs_blast_thump", 0, 1, 2, "The pressure wave: a low thump with the bang, felt more than heard." )
	Cost( p, "low", "one extra sound per explosion" )
	Slider( p, "Short deafness after a blast", "pbs_deafness", 0, 1, 2, "A blast close by and in the open leaves you half deaf for a moment, without the ringing tone and without damage." )
	Cost( p, "none" )
	Slider( p, "Ear ringing when hurt by a blast", "pbs_ear_ringing", 0, 1, 2, "Muffled sound and a high tone that fades, instead of the game's own effect. 0 is off." )
	Cost( p, "none" )
	Heading( p, "Moving" )
	Slider( p, "Wind when moving fast", "pbs_wind", 0, 1, 2, "Air rushing past your ears when falling, in open vehicles or in noclip. Not in closed vehicles or under water." )
	Cost( p, "low", "audio thread, a few microseconds per block" )
	Slider( p, "Closed vehicles muffle outside", "pbs_vehicle_muffle", 0, 1, 2, "Inside a car or tank, sound from outside is quieter and duller. Seats and open vehicles don't." )
	Cost( p, "none" )
	Heading( p, "Bullets" )
	Check( p, "Bullets crack and whizz past", "pbs_nearmiss", "Fast bullets crack where they pass closest, slower ones whizz. For everyone on the server.", true )
	Cost( p, "low", "on the host: a little math per bullet" )
	Check( p, "Hear bullets crack and whizz past", "pbs_nearmiss_hear", "Your own choice, when the host has it on." )
	Cost( p, "none" )
	Check( p, "Replace M9K's own bullet whizz", "pbs_compat_m9k_nearmiss", "On: M9K bullets sound like every other gun's. Off: M9K keeps its own whizz and PBS adds nothing for it." )
	Cost( p, "none" )

	-- Quality.
	p = Page( sheet, "Quality", "icon16/cog.png" )
	Slider( p, "Reverb rays", "pbs_reverb_rays", 512, 16384, 0, "More is smoother and costs more." )
	Slider( p, "Reverb bounces", "pbs_reverb_bounces", 8, 64, 0, "Fewer cuts long tails short." )
	Slider( p, "Reverb length (s)", "pbs_reverb_duration", 0.5, 3, 1, "Longer keeps far echoes on big maps; the audio thread's reverb work grows with it." )
	Slider( p, "Reverb updates per second", "pbs_reverb_rate", 1, 30, 0 )
	Slider( p, "Rays per sound for walls", "pbs_occlusion_samples", 1, 64, 0 )
	Slider( p, "Sound around corners: probe spacing (m)", "pbs_pathing_spacing", 1, 10, 1, "Smaller is finer and bakes longer." )
	local bench = vgui.Create( "DButton", p )
	bench:SetText( "Test which preset this PC handles (about a minute)" )
	bench:Dock( TOP )
	bench:DockMargin( 4, 12, 260, 0 )
	bench:SetTall( 28 )
	bench.DoClick = function() f:Remove() RunConsoleCommand( "pbs_benchmark" ) end
	Note( p, "Plays quiet sounds around you and tries each preset; the result shows in chat and is saved to garrysmod/data/pbs." )

	-- Map.
	p = Page( sheet, "Map", "icon16/map.png" )
	local status = vgui.Create( "DLabel", p )
	status:SetWrap( true )
	status:SetAutoStretchVertical( true )
	status:SetTextColor( Color( 30, 30, 30 ) )
	status:Dock( TOP )
	status:DockMargin( 4, 8, 4, 8 )
	local bar = vgui.Create( "DProgress", p )
	bar:Dock( TOP )
	bar:SetTall( 16 )
	bar:DockMargin( 4, 0, 4, 8 )
	local buttons = vgui.Create( "DPanel", p )
	buttons:SetPaintBackground( false )
	buttons:Dock( TOP )
	buttons:SetTall( 30 )
	local function MapButton( label, fn )
		local b = vgui.Create( "DButton", buttons )
		b:SetText( label )
		b:Dock( LEFT )
		b:SetWide( 130 )
		b:DockMargin( 4, 0, 4, 0 )
		b.DoClick = fn
	end
	MapButton( "Rescan", function() if ( PBS.Map ) then PBS.Map.Start() end end )
	MapButton( "Cancel", function() if ( PBS.Map ) then PBS.Map.Cancel() end end )
	MapButton( "Delete saved files", function() if ( PBS.Map ) then PBS.Map.DeleteFiles() end end )
	Check( p, "Process each map when it loads", "pbs_map_auto" )
	status.Think = function()
		local m = PBS.Map
		if ( !m ) then status:SetText( "Map processing isn't available." ) return end
		local s = m.state
		local text = game.GetMap() .. ": " .. ( s.phase == "active" and string.format( "ready (took %.1f s)", s.seconds or 0 ) or ( s.message != "" and s.message or s.phase ) )
		if ( GetConVar( "pbs_pathing" ):GetBool() and PBS.module and PBS.module.BakeStatus ) then
			local b = PBS.module.BakeStatus()
			text = text .. "\n" .. ( b.ready and string.format( "Sound around corners: ready, %d probes (%s)", b.probes, b.fromCache and "saved" or string.format( "baked in %.0f s", b.seconds ) )
				or string.format( "Sound around corners: %s %d%%", b.phase, math.floor( ( b.progress or 0 ) * 100 ) ) )
		end
		status:SetText( text )
		bar:SetFraction( s.phase == "active" and 1 or ( s.progress or 0 ) )
	end

	-- Keys and debug.
	p = Page( sheet, "Keys & debug", "icon16/keyboard.png" )
	Heading( p, "Key for this window" )
	local binder = vgui.Create( "DBinder", p )
	binder:Dock( TOP )
	binder:DockMargin( 4, 0, 400, 2 )
	binder:SetConVar( "pbs_menu_key" )
	Note( p, "Click, then press a key. F10 is also the game's console key; when it opens both, PBS closes the console again." )
	Check( p, "Hear vanilla instead (A/B)", "pbs_ab", "For comparing. Bind a key to \"toggle pbs_ab\" to switch quickly." )
	Check( p, "Debug overlay", "pbs_debug", "Engine, map, reverb and voice numbers at the top left." )
	Heading( p, "Safety" )
	Note( p, "PBS limits its output below full scale, but software limiting is not hearing protection. Keep your volume at a comfortable level." )
	local reset = vgui.Create( "DButton", p )
	reset:SetText( "Reset everything to defaults" )
	reset:Dock( TOP )
	reset:DockMargin( 4, 12, 380, 0 )
	reset:SetTall( 28 )
	reset.DoClick = function()
		Derma_Query( "Put every PBS setting back to its default?", "Physically Based Sound", "Reset", function()
			for _, name in ipairs( RESETTABLE ) do
				local c = GetConVar( name )
				if ( c ) then RunConsoleCommand( name, c:GetDefault() ) end
			end
			timer.Simple( 0.1, function() if ( IsValid( f ) ) then Settings.Open() end end )
		end, "Cancel" )
	end

	-- Keep the preset box honest when the Quality tab changes things.
	f.Think = function()
		if ( !combo:IsMenuOpen() ) then
			local now = Settings.CurrentPreset()
			if ( combo:GetValue() != now ) then combo:SetValue( now ) end
		end
	end
	return f
end

concommand.Add( "pbs_menu", function() Settings.Toggle() end )

function Settings.Toggle()
	if ( IsValid( Settings.window ) ) then Settings.window:Remove() return end
	Settings.Open()
end

-- The key. It's read directly, so it works whatever the key is bound to; F10 is the game's
-- console key by default, so if the console opened with the window, it's closed again.
local wasDown = false
hook.Add( "Think", "pbs_menu_key", function()
	local key = menuKey:GetInt()
	if ( key <= 0 ) then return end
	local down = input.IsKeyDown( key )
	if ( down and !wasDown ) then
		local focus = vgui.GetKeyboardFocus()
		local typing = IsValid( focus ) and focus:GetClassName() == "TextEntry"
		if ( !typing ) then
			local consoleBefore = gui.IsConsoleVisible()
			Settings.Toggle()
			if ( IsValid( Settings.window ) ) then
				for _, delay in ipairs( { 0, 0.1, 0.25 } ) do
					timer.Simple( delay, function()
						if ( IsValid( Settings.window ) and !consoleBefore and gui.IsConsoleVisible() ) then gui.HideGameUI() end
					end )
				end
			end
		end
	end
	wasDown = down
end )

hook.Add( "PopulateToolMenu", "pbs_settings", function()
	spawnmenu.AddToolMenuOption( "Utilities", "Physically Based Sound", "pbs_settings", "Settings", "", "", function( panel )
		panel:Help( "Physically Based Sound: 3D audio, walls, reverb and echo from the map." )
		panel:Button( "Open the settings window", "pbs_menu" )
		panel:Help( "Or press " .. string.upper( input.GetKeyName( menuKey:GetInt() ) or "F10" ) .. " in game." )
	end )
end )
