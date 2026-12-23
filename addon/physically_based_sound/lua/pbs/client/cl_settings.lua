-- Settings window (PBS 2, milestone 6). Every option is declared once, below, with its label,
-- help, cost, range and tab; the window (tabs, search, simple/advanced), "reset to defaults" and
-- the presets are all built from that list, so nothing can be missing from one of them.
-- Opens on a key (F10 by default), with `pbs_menu`, and from the spawn menu
-- (Utilities > Physically Based Sound). Every control is a pbs_* console variable.

local menuKey = CreateClientConVar( "pbs_menu_key", tostring( KEY_F10 ), true, false, "Key that opens the PBS settings window (a KEY_ number; F10 by default, 0 = none)." )
local abKey = CreateClientConVar( "pbs_ab_key", "0", true, false, "Key that switches between PBS and the game's own sound (a KEY_ number; 0 = none)." )
local advanced = CreateClientConVar( "pbs_menu_advanced", "0", true, false, "Show the advanced options in the settings window.", 0, 1 )
CreateClientConVar( "pbs_bake_prompt", "1", true, false, "Offer to bake the sound map on maps that don't have one yet.", 0, 1 )

local Settings = {}
PBS.Settings = Settings

--
-- The options. kind: check, slider, choice. cost: none, low, medium, high (with what it costs, from
-- the perf tests). advanced: hidden unless "Show advanced" is on. server: the host's setting.
--
local TABS = {
	{ id = "quick", title = "Quick", icon = "icon16/star.png" },
	{ id = "travel", title = "Sound travel", icon = "icon16/arrow_switch.png" },
	{ id = "reverb", title = "Reverb and echo", icon = "icon16/sound.png" },
	{ id = "effects", title = "Real life", icon = "icon16/weather_clouds.png" },
	{ id = "map", title = "Map and bake", icon = "icon16/map.png" },
	{ id = "perf", title = "Performance", icon = "icon16/chart_bar.png" },
	{ id = "compat", title = "Compatibility", icon = "icon16/plugin.png" },
	{ id = "debug", title = "Debug", icon = "icon16/bug.png" },
}

local OPTIONS = {
	-- Quick.
	{ tab = "quick", section = "Strength", cvar = "pbs_volume", kind = "slider", label = "Volume", min = 0, max = 2, decimals = 2, help = "On top of the game's own volume.", cost = "none" },
	{ tab = "quick", section = "Strength", cvar = "pbs_reverb_level", kind = "slider", label = "Reverb and echo", min = 0, max = 2, decimals = 2, help = "1 is the rooms' own level, 0 is none.", cost = "none" },
	{ tab = "quick", section = "Strength", cvar = "pbs_occlusion_floor", kind = "slider", label = "Through walls", min = 0, max = 4, decimals = 2, help = "How much of a sound comes through the walls themselves. 1 is as worked out, 2 twice as much, 0 only what finds a way round.", cost = "none" },
	{ tab = "quick", section = "Strength", cvar = "pbs_distance_scale", kind = "slider", label = "Distance", min = 0.5, max = 3, decimals = 2, help = "Above 1, everything carries further.", cost = "none" },
	{ tab = "quick", section = "Strength", cvar = "pbs_other_rooms", kind = "slider", label = "Sound from other rooms", min = 0, max = 3, decimals = 2, help = "Through doorways and down hallways, and the next room's echo through its door. 1 is the default, 0 is none.", cost = "none" },
	{ tab = "quick", section = "Strength", cvar = "pbs_doppler", kind = "slider", label = "Doppler", min = 0, max = 2, decimals = 2, help = "Pitch change of moving sounds. 0 is off.", cost = "none" },

	-- Sound travel.
	{ tab = "travel", section = "Walls and corners", cvar = "pbs_occlusion", kind = "check", label = "Walls block sound", cost = "medium", costText = "background thread, a few rays per sound" },
	{ tab = "travel", section = "Walls and corners", cvar = "pbs_occlusion_thickness", kind = "check", label = "Thicker walls block more", cost = "low", costText = "one more ray per sound" },
	{ tab = "travel", section = "Walls and corners", cvar = "pbs_occlusion_bend", kind = "check", label = "Sound bends round nearby corners", help = "Inside one room of the sound map, and everywhere on maps without one. Between rooms the sound map's doorways do it.", cost = "medium", costText = "background thread" },
	{ tab = "travel", section = "Walls and corners", cvar = "pbs_walls_block", kind = "check", label = "Walls block like real ones", help = "A voice behind a shut door is a murmur, not a conversation. Guns and explosions still come through. Needs a sound map and \"Walls and floors carry sound\", so that steps upstairs stay audible.", cost = "none" },
	{ tab = "travel", section = "Walls and corners", cvar = "pbs_far_corners", kind = "check", label = "Buildings and hills block sound", help = "Outside, someone behind a house, over the edge of a roof or behind a hill gets much quieter. Guns lose about half of that. Trees, lamp posts and cars don't count, and corners indoors stay as they are. Needs a sound map.", cost = "none" },
	{ tab = "travel", section = "Walls and corners", cvar = "pbs_wall_sound", kind = "slider", label = "Walls and floors carry sound", min = 0, max = 3, decimals = 2, help = "Noise next door is heard from the wall itself, and steps or drops on the floor above thump through the ceiling. Needs a sound map. 1 is as worked out, 0 is off.", cost = "low", costText = "background thread, about 0.1 ms up to 8 times a second" },
	{ tab = "travel", section = "Walls and corners", cvar = "pbs_objects", kind = "choice", label = "Cars, props and contraptions block sound", choices = { { "Off", 0 }, { "Normal", 1 }, { "Strong", 2 } },
		help = "Take cover behind a car or a wall of crates and what is behind it gets duller and a little quieter. Up to 256 things round you; never the vehicle you sit in.", cost = "low", costText = "background thread, up to 1.5 ms per pass with 64 sounds; its share of a frame isn't measured yet" },
	{ tab = "travel", section = "Walls and corners", cvar = "pbs_corner_search", kind = "choice", label = "Corner search", choices = { { "Normal", 0 }, { "Thorough", 1 } }, help = "How hard PBS looks for the way round corners. Thorough checks more corners and follows longer chains of them (round a building, an S-bend).", cost = "medium", costText = "background thread, only for sounds behind corners" },
	{ tab = "travel", section = "Walls and corners", cvar = "pbs_occlusion_samples", kind = "slider", label = "Rays per sound for walls", min = 1, max = 64, decimals = 0, advanced = true, cost = "medium", costText = "background thread, grows with the number" },
	{ tab = "travel", section = "Distance", cvar = "pbs_speed_of_sound", kind = "choice", label = "Speed of sound", choices = { { "Off", 0 }, { "Far loud sounds (gunfire, explosions)", 1 }, { "Every sound", 2 } },
		help = "A gun 343 m away is heard a second after its flash, like real thunder.", cost = "none" },
	{ tab = "travel", section = "Distance", cvar = "pbs_air_absorption", kind = "check", label = "Far sounds lose their highs", cost = "none" },
	{ tab = "travel", section = "Distance", cvar = "pbs_distance_full", kind = "slider", label = "Far guns and explosions get quieter", min = 0, max = 2, decimals = 2, help = "So you hear how far off a fight is. 1: a gun 30 m away is 7 dB quieter than one next to you. 0 is like the normal game, where it is as loud. Steps, voices and engines stay as they are.", cost = "none" },
	{ tab = "travel", section = "Direction", cvar = "pbs_hrtf", kind = "check", label = "3D audio for headphones (HRTF)", help = "Direction, including above and below. Off plays every sound from the middle.", cost = "low", costText = "most of the ~1 ms of audio work per block" },
	{ tab = "travel", section = "Direction", cvar = "pbs_emphasis_side", kind = "slider", label = "Stronger left/right", min = 0, max = 1, decimals = 2, help = "A sound to the side gets quieter in the far ear, up to 9 dB. 0 is natural.", cost = "none" },
	{ tab = "travel", section = "Direction", cvar = "pbs_emphasis_height", kind = "slider", label = "Stronger above/below", min = 0, max = 1, decimals = 2, help = "Sounds above brighter, below duller, up to 6 dB. 0 is natural.", cost = "none" },
	{ tab = "travel", section = "Without a sound map", cvar = "pbs_pathing", kind = "check", label = "Baked paths round corners (older)", help = "Only on maps without a sound map: Steam Audio's paths, baked per area as you play.", advanced = true, cost = "medium", costText = "a bake per area, then little" },
	{ tab = "travel", section = "Without a sound map", cvar = "pbs_pathing_spacing", kind = "slider", label = "Paths: probe spacing (m)", min = 1, max = 10, decimals = 1, advanced = true, cost = "medium" },

	-- Reverb and echo.
	{ tab = "reverb", section = "Reverb", cvar = "pbs_reverb", kind = "check", label = "Reverb and echo", help = "With a sound map every room rings by itself: yours all round you, the next rooms from their doorways.", cost = "low", costText = "with a sound map: a few room reverbs on the audio thread" },
	{ tab = "reverb", section = "Reverb", cvar = "pbs_reverb_loud", kind = "slider", label = "Reverb of very loud sounds", min = 0, max = 1, decimals = 2, help = "Explosions and gunshots: 1 treats them like any sound, lower is drier.", cost = "none" },
	{ tab = "reverb", section = "Reverb", cvar = "pbs_far_room", kind = "slider", label = "Far sounds take on the room", min = 0, max = 1, decimals = 2, help = "At the other end of a hall you hear more of the hall and less of the sound itself; together they stay as loud. 0 is off, 1 as in reality, where directions get harder to hear. Needs a sound map.", cost = "none" },
	{ tab = "reverb", section = "Reverb", cvar = "pbs_reverb_recorded", kind = "check", label = "Sounds that have their own echo", help = "Many weapon sounds have an echo recorded in. With a sound map, a room that rings shortens that echo and rings with its own reverb instead; without one, PBS's reverb backs off so the two don't stack. Off: both play in full.", cost = "none" },
	{ tab = "reverb", section = "Nearby walls", cvar = "pbs_early", kind = "choice", label = "Slap off nearby walls", choices = { { "Off", 0 }, { "Near sounds (within 12 m)", 1 }, { "All sounds", 2 } },
		help = "The first bounce of a sound off the walls, floor and ceiling round you, each from its own side: a shot in a corridor cracks off its walls, and you hear that a wall is close. Needs a sound map, and \"Reverb and echo\" on.", cost = "low", costText = "audio thread, up to 0.5 ms per block with 64 sounds; background thread" },
	{ tab = "reverb", section = "Nearby walls", cvar = "pbs_early_level", kind = "slider", label = "How loud it is", min = 0, max = 3, decimals = 2, help = "1 is what the walls give back.", cost = "none" },
	{ tab = "reverb", section = "Far echo", cvar = "pbs_far_echo", kind = "slider", label = "Far echo", min = 0, max = 2, decimals = 2, help = "Gunfire and explosions echo back from distant buildings, cliffs and hills, seconds later and duller.", cost = "low", costText = "a few traces when you move 4 m" },
	{ tab = "reverb", section = "Far echo", cvar = "pbs_far_horizon", kind = "slider", label = "Far echo from the horizon", min = 0, max = 2, decimals = 2, help = "Where the map is open sky to its edge, a faint rolling echo from beyond.", cost = "none" },
	{ tab = "reverb", section = "Without a sound map", cvar = "pbs_reverb_rays", kind = "slider", label = "Simulated reverb: rays", min = 512, max = 16384, decimals = 0, advanced = true, cost = "high", costText = "background thread, 10 to 26 ms per update" },
	{ tab = "reverb", section = "Without a sound map", cvar = "pbs_reverb_bounces", kind = "slider", label = "Simulated reverb: bounces", min = 8, max = 64, decimals = 0, advanced = true, cost = "high" },
	{ tab = "reverb", section = "Without a sound map", cvar = "pbs_reverb_duration", kind = "slider", label = "Simulated reverb: length (s)", min = 0.5, max = 3, decimals = 1, advanced = true, cost = "medium" },
	{ tab = "reverb", section = "Without a sound map", cvar = "pbs_reverb_rate", kind = "slider", label = "Simulated reverb: updates per second", min = 1, max = 30, decimals = 0, advanced = true, cost = "high" },
	{ tab = "reverb", section = "Without a sound map", cvar = "pbs_reverb_spots", kind = "check", label = "Reverb from where loud sounds are (experimental)", advanced = true, cost = "high", costText = "about 10 ms of background CPU per place" },

	-- Real life.
	{ tab = "effects", section = "Deafness", cvar = "pbs_ear_ringing", kind = "check", label = "Deaf when hurt by a blast", help = "Silence under a ringing tone, 2 s for a small blast up to 4 s really close, then hearing comes back over 5 to 15 s, the bass first.", cost = "none" },
	{ tab = "effects", section = "Deafness", cvar = "pbs_deafness", kind = "check", label = "Deaf for a moment after a close blast that doesn't hurt", help = "1 to 2 s of silence, back over 3 to 5 s.", cost = "none" },
	{ tab = "effects", section = "Deafness", cvar = "pbs_deaf_silence", kind = "slider", label = "How long the silence lasts", min = 0.5, max = 2, decimals = 2, help = "x1 is the times above.", cost = "none" },
	{ tab = "effects", section = "Deafness", cvar = "pbs_deaf_return", kind = "slider", label = "How long hearing takes to come back", min = 0.5, max = 2, decimals = 2, cost = "none" },
	{ tab = "effects", section = "Deafness", cvar = "pbs_ring_tone", kind = "slider", label = "Ringing tone", min = 0, max = 1, decimals = 2, help = "0 is no tone, only the silence.", cost = "none" },
	{ tab = "effects", section = "Deafness", cvar = "pbs_deaf_voice", kind = "check", label = "Voice chat goes silent too", cost = "none" },
	{ tab = "effects", section = "Deafness", cvar = "pbs_deaf_respawn", kind = "check", label = "Respawning ends it", cost = "none" },
	{ tab = "effects", section = "Deafness", cvar = "pbs_deaf_respawn_fade", kind = "slider", label = "Hearing back after respawning (s)", min = 0, max = 3, decimals = 1, help = "0 is at once.", cost = "none" },
	{ tab = "effects", section = "Explosions", cvar = "pbs_blast_bass", kind = "slider", label = "Explosion bass (dB)", min = 0, max = 12, decimals = 1, cost = "none" },
	{ tab = "effects", section = "Explosions", cvar = "pbs_blast_thump", kind = "slider", label = "Explosion thump", min = 0, max = 1, decimals = 2, help = "The pressure wave: a low thump with the bang.", cost = "low", costText = "one extra sound per explosion" },
	{ tab = "effects", section = "Outdoors and people", cvar = "pbs_ground_effect", kind = "slider", label = "Ground effect", min = 0, max = 1, decimals = 2, help = "Over grass, dirt, sand and snow, far sounds lose some middle tones.", cost = "low", costText = "one trace when a far sound starts" },
	{ tab = "effects", section = "Outdoors and people", cvar = "pbs_muzzle", kind = "slider", label = "Gun direction", min = 0, max = 1, decimals = 2, help = "A gun is louder and brighter in front of the barrel than behind the shooter, up to 10 dB. Its echo off the walls stays the same whichever way it points.", cost = "none" },
	{ tab = "effects", section = "Outdoors and people", cvar = "pbs_body_block", kind = "slider", label = "People block sound", min = 0, max = 1, decimals = 2, help = "Players and NPCs in the way take a little treble.", cost = "low", costText = "audio thread, under 0.1 ms per block" },
	{ tab = "effects", section = "Moving", cvar = "pbs_wind", kind = "slider", label = "Wind when moving fast", min = 0, max = 1, decimals = 2, cost = "low", costText = "audio thread, a few microseconds per block" },
	{ tab = "effects", section = "Moving", cvar = "pbs_vehicle_muffle", kind = "slider", label = "Closed vehicles muffle outside", min = 0, max = 1, decimals = 2, cost = "none" },
	{ tab = "effects", section = "Bullets", cvar = "pbs_nearmiss", kind = "check", label = "Bullets crack and whizz past", help = "For everyone on the server.", server = true, cost = "low", costText = "on the host: a little maths per bullet" },
	{ tab = "effects", section = "Bullets", cvar = "pbs_nearmiss_hear", kind = "check", label = "Hear bullets crack and whizz past", cost = "none" },
	{ tab = "effects", section = "Bullets", cvar = "pbs_compat_m9k_nearmiss", kind = "check", label = "Replace M9K's own bullet whizz", advanced = true, cost = "none" },

	-- Map and bake (with the status panel built below).
	{ tab = "map", section = "Sound map", cvar = "pbs_bake_quality", kind = "choice", label = "Bake quality", choices = { { "Fast (32-unit cubes)", 0 }, { "Normal (24, finds vents)", 1 }, { "Accurate (16, reverb measured with rays)", 2 }, { "Ultra (12 or 8 in and round buildings, coarse in the open air)", 3 } },
		help = "Finer cubes find narrower doorways and vents. Each level's time and memory for this map are shown above.", cost = "none", costText = "a longer bake, once per map" },
	{ tab = "map", section = "Sound map", cvar = "pbs_bake_auto", kind = "check", label = "Bake new maps by themselves", help = "A map without a sound map gets a quick one a few seconds after you spawn, then the quality you chose, all in the background and without asking. With under 2 GB of memory free only the quick one.", cost = "low", costText = "a bake in the background, once per map" },
	{ tab = "map", section = "Sound map", cvar = "pbs_bake_prompt", kind = "check", label = "Otherwise, offer to bake on maps without a sound map", cost = "none" },
	{ tab = "map", section = "Sound map", cvar = "pbs_bake_refine", kind = "check", label = "Quick bake first", help = "A Fast sound map is ready in seconds; the chosen quality replaces it when done.", cost = "none" },
	{ tab = "map", section = "Sharing", cvar = "pbs_bake_share_send", kind = "check", label = "Send my bakes to players who join", help = "Friends without a sound map for this map get yours instead of baking (they check it against the map).", server = true, cost = "low", costText = "on the host: a few hundred KB per player, once" },
	{ tab = "map", section = "Sharing", cvar = "pbs_bake_share_accept", kind = "check", label = "Accept bakes from the host", help = "On a map you have no sound map for, take the host's. If anything about it is off, you bake your own.", cost = "none" },
	{ tab = "map", section = "Sound map", cvar = "pbs_bake_process", kind = "check", label = "Bake in a separate program", help = "pbs_baker.exe: the game's memory is untouched, and a crash can't take the game down. Off: in the game, on a background thread.", advanced = true, cost = "none" },
	{ tab = "map", section = "Sound map", cvar = "pbs_show_rooms", kind = "check", label = "Show the rooms and doorways", help = "Doorways as coloured panes (orange: with a door), the room you are in as a box.", cost = "medium", costText = "drawing, only while on" },
	{ tab = "map", section = "Map geometry", cvar = "pbs_map_auto", kind = "check", label = "Read each map's walls when it loads", advanced = true, cost = "low", costText = "a few seconds per map, saved" },

	-- Compatibility.
	{ tab = "compat", section = "Addons", cvar = "pbs_compat_epvc", kind = "check", label = "Proximity voice chat follows PBS", help = "With Enhanced Proximity Voice Chat: voices are muffled by walls, water and vehicles.", cost = "low", costText = "one wall check per talker, 5 times a second" },
	{ tab = "compat", section = "Addons", cvar = "pbs_media_walls", kind = "check", label = "Walls make Media Player quieter", help = "Its screens and radios get quieter behind walls and shut doors. Only their loudness: they don't sound muffled and don't echo.", cost = "low", costText = "like one more sound per screen" },
	{ tab = "compat", section = "Addons", cvar = "pbs_compat_glide", kind = "check", label = "Glide vehicle engines in 3D", help = "Glide's engines come from the car's engine, are muffled by walls and ring in rooms, like every other sound. Off: Glide plays them itself, flat.", cost = "low", costText = "up to 8 sounds per running engine" },
	{ tab = "compat", section = "Addons", cvar = "pbs_compat_files", kind = "check", label = "Sounds add-ons play from a file", help = "Combustible Lemon, ROUTINE's robot and watching a Friday the 13th execution: muffled by walls, with the room's echo. Music and menu sounds stay as they are. Off: as the add-on plays them.", cost = "low", costText = "like any other sound" },
	{ tab = "compat", section = "Addons", cvar = "pbs_compat_filters", kind = "check", label = "Camera and speaker filters", help = "Viewfinder's camcorder sound (muffled microphone, overload) and other addons' filters over everything you hear also apply to PBS. Off: only to the game's own sound.", cost = "low", costText = "one filter, only while used" },
	{ tab = "compat", section = "Addons", cvar = "pbs_compat_gwater2", kind = "check", label = "GWater2 water counts as water", cost = "low" },
	{ tab = "compat", section = "Addons", cvar = "pbs_compat_mwbase", kind = "choice", label = "MW Base guns' own echo", choices = { { "Keep it", 0 }, { "PBS makes the echo", 1 }, { "Also drop their distant layer", 2 } }, server = true, advanced = true, cost = "none" },
	{ tab = "compat", section = "Voice chat", cvar = "pbs_voice_walls", kind = "choice", label = "Walls make voice chat quieter", choices = { { "Off", 0 }, { "Voices in 3D (proximity voice)", 1 }, { "Every voice", 2 } }, help = "In 3D: when the server plays each voice from the player who talks. Every voice: also when everyone hears everyone, so a friend far away behind walls is hard to hear. Off: with Enhanced Proximity Voice Chat, its own walls.", cost = "low", costText = "like one more sound per talker" },
	{ tab = "compat", section = "Server", cvar = "pbs_impacts", kind = "check", label = "Physics impacts as loud as they hit", server = true, cost = "none" },
	{ tab = "compat", section = "Server", cvar = "pbs_take_speech", kind = "check", label = "Take over NPC speech", help = "Lip sync and captions keep working.", server = true, cost = "none" },
	{ tab = "compat", section = "Server", cvar = "pbs_relay", kind = "check", label = "Send game sounds to players running PBS", server = true, advanced = true, cost = "low" },

	-- Debug.
	{ tab = "debug", section = "Debug", cvar = "pbs_debug", kind = "check", label = "Debug overlay", help = "Engine, sound map and timing numbers at the top left.", cost = "low", costText = "about 0.1 ms a frame while shown" },
}
Settings.OPTIONS = OPTIONS

-- Presets (Quick tab): what each sets. "Light" for weak PCs.
local PRESETS = {
	{ name = "Light", values = { pbs_occlusion_samples = 8, pbs_bake_quality = 0, pbs_early = 0, pbs_objects = 0, pbs_wall_sound = 1, pbs_reverb_rays = 1024, pbs_reverb_bounces = 32, pbs_reverb_duration = 1.5, pbs_reverb_rate = 4 } },
	{ name = "Balanced", values = { pbs_occlusion_samples = 16, pbs_bake_quality = 1, pbs_early = 1, pbs_objects = 1, pbs_wall_sound = 1, pbs_reverb_rays = 4096, pbs_reverb_bounces = 64, pbs_reverb_duration = 3, pbs_reverb_rate = 6 } },
	{ name = "Detailed", values = { pbs_occlusion_samples = 32, pbs_bake_quality = 2, pbs_early = 2, pbs_objects = 1, pbs_wall_sound = 1, pbs_reverb_rays = 8192, pbs_reverb_bounces = 64, pbs_reverb_duration = 3, pbs_reverb_rate = 8 } },
}
Settings.PRESETS = PRESETS   -- the benchmark tries each (cl_benchmark.lua)

function Settings.CurrentPreset()
	for _, p in ipairs( PRESETS ) do
		local same = true
		for name, value in pairs( p.values ) do
			local c = GetConVar( name )
			if ( !c or math.abs( c:GetFloat() - value ) > 1e-3 ) then same = false break end
		end
		if ( same ) then return p.name end
	end
	return "Custom"
end

function Settings.ApplyPreset( name )
	for _, p in ipairs( PRESETS ) do
		if ( p.name == name ) then
			for cvar, value in pairs( p.values ) do RunConsoleCommand( cvar, tostring( value ) ) end
		end
	end
end

-- Everything "reset" puts back: every option of the list (the host's only for the host), and the
-- few outside it.
function Settings.Reset()
	local names = { "pbs_enable", "pbs_ab", "pbs_ab_key", "pbs_menu_key", "pbs_menu_advanced" }
	for _, o in ipairs( OPTIONS ) do
		if ( !o.server or Settings.CanChangeServer() ) then names[ #names + 1 ] = o.cvar end
	end
	for _, name in ipairs( names ) do
		local c = GetConVar( name )
		if ( c ) then RunConsoleCommand( name, c:GetDefault() ) end
	end
end

-- Settings that live on the server: only the host can change them from here. Round 14: a client's
-- RunConsoleCommand can't set a server's replicated cvar, so a superadmin on a dedicated server
-- saw the boxes enabled and silently snap back (they set them in the server's console).
function Settings.CanChangeServer()
	local ply = LocalPlayer()
	return game.SinglePlayer() or ( IsValid( ply ) and ply:IsListenServerHost() )
end

--
-- Building blocks.
--
local TEXT, NOTE = Color( 30, 30, 30 ), Color( 90, 90, 90 )
local COST_COLOR = { none = Color( 90, 140, 90 ), low = Color( 60, 140, 60 ), medium = Color( 190, 130, 20 ), high = Color( 200, 60, 50 ) }

local function Note( parent, text, indent )
	local l = vgui.Create( "DLabel", parent )
	l:SetText( text )
	l:SetWrap( true )
	l:SetAutoStretchVertical( true )
	l:SetTextColor( NOTE )
	l:Dock( TOP )
	l:DockMargin( indent or 24, 0, 8, 6 )
	return l
end

local function Heading( parent, text )
	local l = vgui.Create( "DLabel", parent )
	l:SetText( text )
	l:SetFont( "DermaDefaultBold" )
	l:SetTextColor( TEXT )
	l:Dock( TOP )
	l:DockMargin( 4, 12, 4, 4 )
	return l
end

local function Cost( parent, o )
	if ( !o.cost ) then return end
	local l = vgui.Create( "DLabel", parent )
	l:SetText( "Cost: " .. o.cost .. ( o.costText and ( ", " .. o.costText ) or "" ) )
	l:SetWrap( true )
	l:SetAutoStretchVertical( true )
	l:SetTextColor( COST_COLOR[ o.cost ] or COST_COLOR.medium )
	l:Dock( TOP )
	l:DockMargin( 24, -4, 8, 8 )
end

-- One option's control, its help and its cost.
local function Control( parent, o, prefix )
	local label = ( prefix or "" ) .. o.label .. ( o.server and " (host only)" or "" )
	if ( o.kind == "check" ) then
		local c = vgui.Create( "DCheckBoxLabel", parent )
		c:SetText( label )
		c:SetTextColor( TEXT )
		c:SetConVar( o.cvar )
		c:Dock( TOP )
		c:DockMargin( 4, 4, 4, 2 )
		if ( o.server and !Settings.CanChangeServer() ) then c:SetEnabled( false ) end
	elseif ( o.kind == "slider" ) then
		local s = vgui.Create( "DNumSlider", parent )
		s:SetText( label )
		s:SetMin( o.min )
		s:SetMax( o.max )
		s:SetDecimals( o.decimals or 2 )
		s:SetConVar( o.cvar )
		s:SetDark( true )
		s:Dock( TOP )
		s:DockMargin( 4, 2, 4, 0 )
	elseif ( o.kind == "choice" ) then
		local row = vgui.Create( "DPanel", parent )
		row:SetPaintBackground( false )
		row:Dock( TOP )
		row:SetTall( 24 )
		row:DockMargin( 4, 4, 4, 2 )
		local l = vgui.Create( "DLabel", row )
		l:SetText( label )
		l:SetTextColor( TEXT )
		l:Dock( LEFT )
		l:SetWide( 200 )
		local combo = vgui.Create( "DComboBox", row )
		combo:Dock( FILL )
		combo:DockMargin( 0, 0, 120, 0 )
		local current = GetConVar( o.cvar ) and GetConVar( o.cvar ):GetFloat() or 0
		for _, choice in ipairs( o.choices ) do combo:AddChoice( choice[ 1 ], choice[ 2 ], math.abs( choice[ 2 ] - current ) < 1e-3 ) end
		combo.OnSelect = function( _, _, _, value ) RunConsoleCommand( o.cvar, tostring( value ) ) end
		if ( o.server and !Settings.CanChangeServer() ) then combo:SetEnabled( false ) end
	end
	if ( o.help ) then Note( parent, o.help ) end
	Cost( parent, o )
end

local function Page( sheet, title, icon )
	local scroll = vgui.Create( "DScrollPanel", sheet )
	scroll:DockPadding( 8, 4, 8, 8 )
	sheet:AddSheet( title, scroll, icon )
	return scroll
end

-- A tab's options, by section in the list's order.
local function FillTab( p, tab )
	local section
	for _, o in ipairs( OPTIONS ) do
		if ( o.tab == tab and ( !o.advanced or advanced:GetBool() ) ) then
			if ( o.section != section ) then section = o.section Heading( p, section ) end
			Control( p, o )
		end
	end
end

local function Button( parent, label, fn, wide )
	local b = vgui.Create( "DButton", parent )
	b:SetText( label )
	b:Dock( LEFT )
	b:SetWide( wide or 150 )
	b:DockMargin( 4, 0, 4, 0 )
	b.DoClick = fn
	return b
end

local function Row( parent )
	local row = vgui.Create( "DPanel", parent )
	row:SetPaintBackground( false )
	row:Dock( TOP )
	row:SetTall( 28 )
	row:DockMargin( 0, 4, 0, 4 )
	return row
end

local function LiveLabel( parent, think )
	local l = vgui.Create( "DLabel", parent )
	l:SetWrap( true )
	l:SetAutoStretchVertical( true )
	l:SetTextColor( TEXT )
	l:Dock( TOP )
	l:DockMargin( 4, 8, 4, 8 )
	local nextUpdate = 0
	local base = l.Think   -- the label's own (it grows wrapped text to fit)
	l.Think = function( self )
		if ( base ) then base( self ) end
		if ( RealTime() < nextUpdate ) then return end
		nextUpdate = RealTime() + 0.5
		l:SetText( think() )
	end
	l:SetText( think() )
	return l
end

--
-- The window.
--
function Settings.Open( search )
	if ( IsValid( Settings.window ) ) then Settings.window:Remove() end
	local f = vgui.Create( "DFrame" )
	Settings.window = f
	f:SetTitle( "Physically Based Sound " .. ( PBS.VERSION or "" ) .. "   (" .. string.upper( input.GetKeyName( menuKey:GetInt() ) or "pbs_menu" ) .. " to close)" )
	f:SetSize( math.min( 680, ScrW() - 40 ), math.min( 660, ScrH() - 40 ) )
	f:Center()
	f:MakePopup()
	f:SetKeyboardInputEnabled( true )

	-- Top: search and the advanced switch.
	local top = vgui.Create( "DPanel", f )
	top:SetPaintBackground( false )
	top:Dock( TOP )
	top:SetTall( 26 )
	top:DockMargin( 0, 0, 0, 4 )
	local find = vgui.Create( "DTextEntry", top )
	find:Dock( LEFT )
	find:SetWide( 260 )
	find:SetPlaceholderText( "Search settings..." )
	local adv = vgui.Create( "DCheckBoxLabel", top )
	adv:SetText( "Show advanced options" )
	adv:SetTextColor( color_white )
	adv:SetConVar( "pbs_menu_advanced" )
	adv:Dock( RIGHT )
	adv:DockMargin( 8, 4, 4, 0 )
	adv:SizeToContents()
	-- Rebuilt when the switch really changes: a checkbox also reports a change on its first frame,
	-- when it reads its setting (drop 9 reopened the window on that, every frame: it flashed).
	local builtAdvanced = advanced:GetBool()
	adv.OnChange = function( _, value )
		if ( tobool( value ) == builtAdvanced ) then return end
		builtAdvanced = tobool( value )
		timer.Simple( 0.05, function() if ( IsValid( f ) ) then Settings.Open( find:GetValue() ) end end )
	end

	local body = vgui.Create( "DPanel", f )
	body:SetPaintBackground( false )
	body:Dock( FILL )

	local sheet = vgui.Create( "DPropertySheet", body )
	sheet:Dock( FILL )
	local results = vgui.Create( "DScrollPanel", body )
	results:Dock( FILL )
	results:SetVisible( false )
	results:DockPadding( 8, 4, 8, 8 )

	-- Search: every option whose label or help has the words, with its tab.
	local function Search( text )
		text = string.Trim( string.lower( text or "" ) )
		results:Clear()
		if ( text == "" ) then results:SetVisible( false ) sheet:SetVisible( true ) return end
		results:SetVisible( true )
		sheet:SetVisible( false )
		local found = 0
		for _, o in ipairs( OPTIONS ) do
			local hay = string.lower( o.label .. " " .. ( o.help or "" ) .. " " .. o.cvar .. " " .. o.section )
			if ( string.find( hay, text, 1, true ) ) then
				local tabTitle = o.tab
				for _, t in ipairs( TABS ) do if ( t.id == o.tab ) then tabTitle = t.title end end
				Control( results, o, tabTitle .. ": " )
				found = found + 1
			end
		end
		if ( found == 0 ) then Note( results, "Nothing matches \"" .. text .. "\".", 4 ) end
	end
	find.OnChange = function() Search( find:GetValue() ) end

	for _, t in ipairs( TABS ) do
		local p = Page( sheet, t.title, t.icon )
		if ( t.id == "quick" ) then
			-- On/off apart from the A/B comparison: off runs nothing at all.
			Heading( p, "Physically Based Sound" )
			local onOff = vgui.Create( "DCheckBoxLabel", p )
			onOff:SetText( "On" )
			onOff:SetFont( "DermaDefaultBold" )
			onOff:SetTextColor( TEXT )
			onOff:SetConVar( "pbs_enable" )
			onOff:Dock( TOP )
			onOff:DockMargin( 4, 4, 4, 2 )
			Note( p, "Off: nothing of PBS runs and costs nothing; the game's own sound plays." )
			local ab = vgui.Create( "DCheckBoxLabel", p )
			ab:SetText( "Compare: hear the game's own sound (A/B)" )
			ab:SetTextColor( TEXT )
			ab:SetConVar( "pbs_ab" )
			ab:Dock( TOP )
			ab:DockMargin( 4, 8, 4, 2 )
			Note( p, "PBS keeps running and listening; only what you hear switches. For comparing, not for saving performance (that is Off). Click the box below and press a key to switch without this window (right-click clears it)." )
			local abBinder = vgui.Create( "DBinder", p )
			abBinder:Dock( TOP )
			abBinder:DockMargin( 4, 0, 420, 2 )
			abBinder:SetConVar( "pbs_ab_key" )
			Heading( p, "Preset" )
			local combo = vgui.Create( "DComboBox", p )
			combo:Dock( TOP )
			combo:DockMargin( 4, 0, 340, 2 )
			for _, preset in ipairs( PRESETS ) do combo:AddChoice( preset.name ) end
			combo:SetValue( Settings.CurrentPreset() )
			combo.OnSelect = function( _, _, value ) Settings.ApplyPreset( value ) end
			local comboThink, nextCheck = combo.Think, 0
			combo.Think = function( self )
				if ( comboThink ) then comboThink( self ) end
				if ( combo:IsMenuOpen() or RealTime() < nextCheck ) then return end
				nextCheck = RealTime() + 0.25
				local now = Settings.CurrentPreset()
				if ( combo:GetValue() != now ) then combo:SetValue( now ) end
			end
			Note( p, "Light for slower PCs (coarser bake, fewer rays), Detailed for fast ones. Custom means a setting was changed by hand." )
			FillTab( p, t.id )
		elseif ( t.id == "map" ) then
			Heading( p, "This map" )
			LiveLabel( p, function()
				local SM = PBS.SoundMap
				if ( !SM ) then return "The sound map isn't available." end
				local phase, progress, step, err = SM.Status()
				local text = game.GetMap() .. ": "
				if ( phase == "ready" or ( phase != "baking" and SM.info ) ) then
					local i = SM.info or {}
					text = text .. string.format( "sound map ready, %d rooms (%d outdoors), %d doorways (%d with doors), %s-unit cubes, baked in %.1f s", i.regions or 0, i.outdoorRegions or 0,
						i.portals or 0, i.portalsWithDoors or 0, ( i.coarseVoxel or 0 ) > 0 and string.format( "%.0f/%.0f", i.voxel or 0, i.coarseVoxel ) or string.format( "%.0f", i.voxel or 0 ), i.seconds or 0 )
				elseif ( phase == "baking" ) then
					local level = SM.baking and SM.LEVELS[ SM.baking.level ]
					text = text .. string.format( "baking the sound map%s, %d%% (%s)%s", level and ( " (" .. level.name .. ")" ) or "", math.floor( ( progress or 0 ) * 100 ), step or "",
						SM.info and "; the current one works meanwhile" or "" )
				elseif ( phase == "failed" ) then
					text = text .. "the bake failed: " .. tostring( err )
				else
					text = text .. "no sound map yet. Sound still works without one (the older reverb and corner search), but it can't travel through the doorways."
				end
				local m = PBS.Map and PBS.Map.state
				if ( m and m.phase != "active" ) then text = text .. "\nMap geometry: " .. ( m.message != "" and m.message or m.phase ) end
				return text
			end )
			-- How the last bake went (round 12, D3): one line, then the details.
			LiveLabel( p, function()
				local SM = PBS.SoundMap
				if ( !SM ) then return "" end
				local verdict, lines = SM.Report()   -- ("SM and SM.Report()" would keep only the first value)
				if ( !verdict ) then return "" end
				return "Quality: " .. verdict .. "\n" .. table.concat( lines, "\n" )
			end )
			local row = Row( p )
			Button( row, "Bake now", function() local ok, err = PBS.SoundMap.BakeSmart() if ( !ok ) then Derma_Message( "The bake didn't start: " .. tostring( err ), "Physically Based Sound", "OK" ) end end )
			Button( row, "Cancel the bake", function() PBS.SoundMap.Cancel() end )
			local higher = Button( row, "Bake again at a higher level", function()
				local i = PBS.SoundMap.info
				local q = math.min( 3, math.max( ( i and i.quality or -1 ), GetConVar( "pbs_bake_quality" ):GetInt() - 1 ) + 1 )
				RunConsoleCommand( "pbs_bake_quality", tostring( q ) )
				local ok, err = PBS.SoundMap.Bake( q )
				if ( !ok ) then Derma_Message( "The bake didn't start: " .. tostring( err ), "Physically Based Sound", "OK" ) end
			end, 180 )
			local higherThink = higher.Think
			higher.Think = function( self )
				if ( higherThink ) then higherThink( self ) end
				local i = PBS.SoundMap and PBS.SoundMap.info
				self:SetEnabled( i != nil and ( i.quality or -1 ) < 3 )
			end
			local row3 = Row( p )
			Button( row3, "Delete this map's bake", function()
				Derma_Query( "Delete the saved sound map of " .. game.GetMap() .. "?", "Physically Based Sound", "Delete", function()
					file.Delete( "pbs/soundmaps/" .. game.GetMap() .. ".dat" )
					if ( PBS.module and PBS.module.SoundMapClear ) then PBS.module.SoundMapClear() end
				end, "Cancel" )
			end )
			-- Each level's estimate for this map: time and peak memory, orange over half the free
			-- memory, red over all of it (round 12, stage C).
			Heading( p, "Estimates for this map" )
			if ( PBS.SoundMap ) then PBS.SoundMap.Estimate() end
			for q = 0, 3 do
				local l = vgui.Create( "DLabel", p )
				l:SetTextColor( TEXT )
				l:Dock( TOP )
				l:DockMargin( 24, 0, 8, 2 )
				local nextUpdate = 0
				l.Think = function( self )
					if ( RealTime() < nextUpdate or !PBS.SoundMap ) then return end
					nextUpdate = RealTime() + 0.5
					local text, col = PBS.SoundMap.EstimateText( q )
					local free = PBS.SoundMap.Memory()
					self:SetText( text .. ( q == GetConVar( "pbs_bake_quality" ):GetInt() and "   (chosen)" or "" ) )
					self:SetTextColor( col or TEXT )
					self:SizeToContents()
					if ( q == 3 and free ) then self:SetTooltip( string.format( "%.1f GB of memory free now", free / 1e9 ) ) end
				end
			end
			Note( p, "The bake runs in the background in a separate program, at low priority, and is saved for next time. Hosts can send theirs to friends (below).", 4 )
			FillTab( p, t.id )
			local row2 = Row( p )
			Button( row2, "Forget \"never for this map\"", function() file.Delete( "pbs/soundmap_never.txt" ) end, 200 )
			Button( row2, "Re-read the map's walls", function() if ( PBS.Map ) then PBS.Map.Start() end end, 170 )
		elseif ( t.id == "perf" ) then
			Heading( p, "Right now" )
			LiveLabel( p, function()
				local text = string.format( "Game: %.1f ms a frame (%.0f fps)", FrameTime() * 1000, 1 / math.max( 1e-4, FrameTime() ) )
				if ( !PBS.module or !PBS.engineReady ) then return text .. "\nPBS is off: it costs nothing." end
				local s = PBS.module.Stats()
				local blockMs = 1000 * ( s.frameSize or 256 ) / ( s.sampleRate or 48000 )
				text = text .. string.format( "\nAudio: %.2f ms of work per %.1f ms block (worst %.2f), %d late blocks, %d sounds playing", s.lastBlockMs or 0, blockMs, s.maxBlockMs or 0, s.lateBlocks or 0, s.activeVoices or 0 )
				if ( PBS.module.OcclusionStats ) then
					local o = PBS.module.OcclusionStats()
					text = text .. string.format( "\nWalls and travel (background thread): %.2f ms per pass for %d sounds (worst %.2f)", o.lastPassMs or 0, o.sources or 0, o.maxPassMs or 0 )
				end
				if ( s.soundMap ) then text = text .. string.format( "\nRoom reverbs ringing: %d (you are in room %d)", s.roomReverbs or 0, s.listenerRoom or 0 ) end
				return text
			end )
			Note( p, "The audio and the background threads never make the game wait. What costs frame time is PBS's game-side work; Off removes all of it.", 4 )
			local row = Row( p )
			Button( row, "Test which preset this PC handles (about a minute)", function() f:Remove() RunConsoleCommand( "pbs_benchmark" ) end, 320 )
		elseif ( t.id == "debug" ) then
			FillTab( p, t.id )
			Heading( p, "Key for this window" )
			local binder = vgui.Create( "DBinder", p )
			binder:Dock( TOP )
			binder:DockMargin( 4, 0, 420, 2 )
			binder:SetConVar( "pbs_menu_key" )
			Note( p, "Click, then press a key. F10 is also the game's console key; when it opens both, PBS closes the console again." )
			Heading( p, "Safety" )
			Note( p, "PBS limits its output below full scale, but software limiting is not hearing protection. Keep your volume at a comfortable level.", 4 )
			local row = Row( p )
			Button( row, "Reset everything to defaults", function()
				Derma_Query( "Put every PBS setting back to its default?", "Physically Based Sound", "Reset", function()
					Settings.Reset()
					timer.Simple( 0.1, function() if ( IsValid( f ) ) then Settings.Open() end end )
				end, "Cancel" )
			end, 220 )
		else
			FillTab( p, t.id )
		end
	end
	if ( search and search != "" ) then find:SetValue( search ) Search( search ) end
	return f
end

concommand.Add( "pbs_menu", function() Settings.Toggle() end )

function Settings.Toggle()
	if ( IsValid( Settings.window ) ) then Settings.window:Remove() return end
	Settings.Open()
end

-- Console help built from the list: pbs_help [words].
concommand.Add( "pbs_help", function( _, _, args )
	local filter = string.lower( table.concat( args, " " ) )
	for _, o in ipairs( OPTIONS ) do
		local text = o.cvar .. "  " .. o.label .. ( o.help and ( ": " .. o.help ) or "" )
		if ( filter == "" or string.find( string.lower( text ), filter, 1, true ) ) then
			local c = GetConVar( o.cvar )
			MsgN( text, c and ( "  [" .. c:GetString() .. "]" ) or "" )
		end
	end
end )

-- The A/B key (0 = none): PBS or the game's own sound, with a word on the screen saying which.
-- Not while typing, in a menu of the game's or while the menu waits for the key itself.
local abDown = false
PBS.Hook( "Think", "pbs_ab_key", function()
	local key = abKey:GetInt()
	if ( key <= 0 ) then return end
	local down = input.IsKeyDown( key )
	local focus = vgui.GetKeyboardFocus()
	local busy = gui.IsGameUIVisible() or input.IsKeyTrapping() or ( IsValid( focus ) and focus:GetClassName() == "TextEntry" )
	-- A key bound by hand (bind f9 "toggle pbs_ab") does it already: twice would change nothing.
	local bound = down and !abDown and input.LookupKeyBinding( key )
	if ( down and !abDown and !busy and !( bound and string.find( bound, "pbs_ab", 1, true ) ) ) then
		local vanilla = !GetConVar( "pbs_ab" ):GetBool()
		RunConsoleCommand( "pbs_ab", vanilla and "1" or "0" )
		notification.AddLegacy( vanilla and "Hearing: the game's own sound" or "Hearing: PBS", NOTIFY_GENERIC, 2 )
	end
	abDown = down
end )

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
		panel:Help( "Physically Based Sound: sound that travels through the map's rooms and doorways, 3D audio, reverb and echo." )
		panel:Button( "Open the settings window", "pbs_menu" )
		panel:Help( "Or press " .. string.upper( input.GetKeyName( menuKey:GetInt() ) or "F10" ) .. " in game." )
	end )
end )
