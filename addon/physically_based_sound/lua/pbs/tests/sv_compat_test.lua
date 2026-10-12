-- Compatibility survey (plan A18), server side (the client can't read addon Lua files). Runs only when data/pbs_test/compat.json exists.
-- For each addon on the compatibility list that is installed, reads its Lua (read-only, from the
-- mounted addon) and logs every line that plays, stops or changes sound, so adapters are built
-- from what the addons actually do.

local CONFIG = "pbs_test/compat.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "SV"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/compat_results.txt", util.TableToJSON( rec ) .. "\n" )
end

local LIST = {
	{ key = "gwater2", words = { "gwater" } },
	{ key = "proximity_voice", words = { "proximity" } },
	{ key = "arc9", words = { "arc9" } },
	{ key = "m9k", words = { "m9k" } },
	{ key = "mw_base", words = { "mw base", "modern warfare base", "mwbase", "mg_base" } },
	{ key = "arccw", words = { "arccw", "arc cw", "arctic's customizable" } },
	{ key = "hbombs", words = { "hbomb" } },
	{ key = "nuke_pack", words = { "nuke" } },
	{ key = "gb5", words = { "garry's bombs", "gb5" } },
	{ key = "actmod", words = { "actmod" } },
	{ key = "gwarheads", words = { "gwarhead" } },
	{ key = "gmissiles", words = { "gmissile" } },
	{ key = "drgbase", words = { "drgbase", "drg base" } },
}

local PATTERNS = { "EmitSound", "sound%.Play", "sound%.PlayFile", "sound%.PlayURL", "surface%.PlaySound", "CreateSound", "StopSound", "SetDSP",
	"BroadcastLua", "PlaySound", "ChangeVolume", "ChangePitch", "SoundDuration", "sound%.Add", "EntityEmitSound", "Reverb", "reverb", "DSP", "util%.ScreenShake" }

local function Survey( addon, key )
	local files, hits, total = 0, 0, 0
	local function Walk( dir, depth )
		if ( depth > 8 ) then return end
		local found, dirs = file.Find( dir .. "*", addon.title )
		for _, f in ipairs( found or {} ) do
			if ( string.EndsWith( f, ".lua" ) ) then
				local path = dir .. f
				local text = file.Read( path, addon.title ) or file.Read( string.sub( path, 5 ), "LUA" ) or ""
				if ( text == "" ) then Write( { kind = "unreadable", addon = key, file = path } ) end
				files = files + 1
				local n = 0
				for line in string.gmatch( text, "[^\n]*" ) do
					n = n + 1
					for _, p in ipairs( PATTERNS ) do
						if ( string.find( line, p ) ) then
							total = total + 1
							if ( hits < 400 ) then
								hits = hits + 1
								Write( { kind = "hit", addon = key, title = addon.title, file = path, line = n, text = string.sub( string.Trim( line ), 1, 200 ) } )
							end
							break
						end
					end
				end
			end
		end
		for _, d in ipairs( dirs or {} ) do Walk( dir .. d .. "/", depth + 1 ) end
	end
	Walk( "lua/", 0 )
	Write( { kind = "addon", addon = key, title = addon.title, wsid = addon.wsid, mounted = addon.mounted, luaFiles = files, soundLines = total } )
end

-- Whole files, for the adapters (config.dump: Lua paths as the game sees them, "lua/...").
local function Dump( paths )
	for _, path in ipairs( paths or {} ) do
		local text = file.Read( path, "GAME" ) or file.Read( string.sub( path, 5 ), "LUA" )
		file.CreateDir( "pbs_test/compat_dump" )
		local name = string.gsub( path, "/", "__" ) .. ".txt"
		file.Write( "pbs_test/compat_dump/" .. name, text or "(not found)" )
		Write( { kind = "dumped", path = path, bytes = text and #text or -1 } )
	end
end

hook.Add( "InitPostEntity", "pbs_compat_test", function()
	local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}
	if ( config.dump ) then
		timer.Simple( 2, function()
			Dump( config.dump )
			Write( { kind = "done" } )
			file.Write( "pbs_test/compat_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
		end )
		return
	end
	timer.Simple( 5, function()
		local seen = {}
		for _, addon in ipairs( engine.GetAddons() ) do
			local title = string.lower( addon.title or "" )
			for _, entry in ipairs( LIST ) do
				for _, w in ipairs( entry.words ) do
					if ( string.find( title, w, 1, true ) and addon.mounted ) then
						seen[ entry.key ] = true
						local ok, err = pcall( Survey, addon, entry.key )
						if ( !ok ) then Write( { kind = "error", addon = entry.key, title = addon.title, error = tostring( err ) } ) end
						break
					end
				end
			end
		end
		for _, entry in ipairs( LIST ) do
			if ( !seen[ entry.key ] ) then Write( { kind = "missing", addon = entry.key } ) end
		end
		Write( { kind = "done" } )
		file.Write( "pbs_test/compat_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
	end )
end )
