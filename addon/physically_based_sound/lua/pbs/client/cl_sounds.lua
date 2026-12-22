-- Sound loading and Source sound-name handling for the client engine.
--
-- Files are read through GMod's file system ("GAME" path, so VPK and workshop content
-- work), in bounded chunks spread over frames, and handed to the module, which decodes
-- them on its own worker thread (plan A9).

PBS.Sounds = PBS.Sounds or {}
local Sounds = PBS.Sounds

local CHUNK_BYTES = 256 * 1024       -- read at most this much per frame
local MAX_FILE_BYTES = 64 * 1024 * 1024
local NOW_MAX_FILE = 640 * 1024      -- WAVs up to this size are decoded on first play (Nosey's steps are 270 KB)...
local NOW_MAX_PACKED = 96 * 1024     -- ...MP3s and OGGs up to this (decoding them costs more)...
local NOW_FRAME_BUDGET = 1024 * 1024 -- ...within this many bytes per frame

-- Source sound characters (Source SDK soundchars.h) -> engine flags.
local FLAG = {
	[ "^" ] = 1,    -- SOUND_DISTVARIANT
	[ "#" ] = 2,    -- SOUND_DRYMIX
	[ "@" ] = 4,    -- SOUND_OMNI
	[ ")" ] = 8,    -- SOUND_SPATIALSTEREO
	[ ">" ] = 16,   -- SOUND_DOPPLERSTEREO
	[ "<" ] = 32,   -- SOUND_DIRECTIONAL
}

-- Split "^)weapons/x.wav" into the path and the engine flags. Any number of leading
-- characters is accepted, as the engine's own parser does.
function Sounds.Parse( name )
	local chars = string.match( name, "^[%*%?!#><%^@%)}]*" ) or ""
	local flags = 0
	for i = 1, #chars do
		local f = FLAG[ string.sub( chars, i, i ) ]
		if ( f ) then flags = bit.bor( flags, f ) end
	end
	return string.sub( name, #chars + 1 ), flags, chars
end

-- Resolve a soundscript or a plain path to one concrete wave and its parameters.
function Sounds.Resolve( name, level, pitch, volume )
	local props = sound.GetProperties( name )
	if ( props ) then
		local wave = props.sound
		if ( istable( wave ) ) then wave = wave[ math.random( #wave ) ] end
		local function pick( v, fallback )
			if ( istable( v ) ) then return math.Rand( v[ 1 ], v[ 2 ] ) end
			return v or fallback
		end
		return wave, props.level or level, pick( props.pitch, pitch ), pick( props.volume, volume )
	end
	return name, level, pitch, volume
end

local cache = {}       -- path -> { id = number|nil, state = "reading"|"queued"|"ready"|"failed", err }
local readQueue = {}   -- paths waiting to be read
local reading          -- the file being read a chunk at a time: { path, file, parts, size, done }
-- Classes, entities and pill forms whose sounds were preloaded (below); Reset forgets them.
local scannedClasses, scannedEntities, scannedPills = {}, {}, {}

-- Small files are read and decoded on the spot, so a sound's first play isn't a miss (it would
-- play as plain game sound: a stereo file then has no direction at all, round 10's pill steps
-- and voice lines). Larger files go through the queue; MP3 and OGG take longer to decode, so
-- only short ones are done on the spot.
local nowFrame, nowUsed = -1, 0
local function LoadNow( path, entry )
	local ext = string.lower( string.GetExtensionFromFilename( path ) or "" )
	local limit = ( ext == "wav" and NOW_MAX_FILE ) or ( ( ext == "mp3" or ext == "ogg" ) and NOW_MAX_PACKED ) or nil
	if ( !PBS.module.LoadSoundNow or !limit ) then return false end
	local frame = FrameNumber()
	if ( frame != nowFrame ) then nowFrame, nowUsed = frame, 0 end
	if ( nowUsed >= NOW_FRAME_BUDGET ) then return false end
	local f = file.Open( "sound/" .. path, "rb", "GAME" )
	if ( !f ) then return false end   -- the queued read reports it
	local size = f:Size()
	if ( size <= 0 or size > limit ) then entry.notNow = true end   -- never small enough: don't reopen it every retry (cl_relay holds)
	if ( size <= 0 or size > limit or nowUsed + size > NOW_FRAME_BUDGET ) then f:Close() return false end
	local bytes = f:Read( size ) or ""
	f:Close()
	nowUsed = nowUsed + size
	local id, state = PBS.module.LoadSoundNow( path, bytes )
	if ( !id or id == 0 ) then return false end
	entry.id = id
	if ( state == 1 ) then entry.state = "ready"
	elseif ( state and state < 0 ) then entry.state = "failed" entry.err = "decode failed"
	else entry.state = "queued" end
	return true
end

-- Request a file. Returns the module sound id once it's decoded, or nil while loading
-- (the caller plays vanilla meanwhile, plan A9). now: try to decode it immediately.
function Sounds.Get( path, now )
	local entry = cache[ path ]
	if ( !entry ) then
		entry = { state = "reading" }
		cache[ path ] = entry
		if ( now and PBS.module and LoadNow( path, entry ) ) then
			return entry.state == "ready" and entry.id or nil
		end
		if ( now ) then
			entry.urgent = true   -- a play wants it now: ahead of the preloads
			table.insert( readQueue, 1, path )
		else
			readQueue[ #readQueue + 1 ] = path
		end
		return nil
	end
	-- Preloaded but still waiting in the queue (a relayed sound arrives with its registration,
	-- which preloads it): decode it now instead of missing this play (impact test, 2026-10-12).
	if ( entry.state == "reading" and now and !entry.notNow and PBS.module and !( reading and reading.path == path ) and LoadNow( path, entry ) ) then
		table.RemoveByValue( readQueue, path )
	end
	-- A play is waiting for this file (cl_relay holds a first play up to 0.3 s): read it before
	-- the preloads queued ahead of it. Once per file.
	if ( entry.state == "reading" and now and !entry.urgent and !( reading and reading.path == path ) ) then
		entry.urgent = true
		if ( table.RemoveByValue( readQueue, path ) ) then table.insert( readQueue, 1, path ) end
	end
	if ( entry.state == "queued" and PBS.module ) then
		local state, err = PBS.module.SoundState( entry.id )
		if ( state == 1 ) then entry.state = "ready"
		elseif ( state < 0 ) then entry.state = "failed" entry.err = err end
	end
	return entry.state == "ready" and entry.id or nil
end

-- How much reverb the file has recorded into it, 0 (dry) to 1, once it is decoded.
function Sounds.Baked( path )
	local entry = cache[ path ]
	if ( !entry or entry.state != "ready" or !PBS.module ) then return nil end
	if ( entry.baked == nil ) then
		local info = PBS.module.SoundInfo( entry.id )
		entry.baked = info and info.bakedReverb or 0
	end
	return entry.baked
end

function Sounds.Status( path )
	local entry = cache[ path ]
	return entry and entry.state or "unknown", entry and entry.err
end

-- PBS off: everything is forgotten, the read under way too (round 14: it used to finish into the
-- emptied cache and throw every frame, so no large file loaded again that session), and the
-- preloads run again once PBS is back on.
function Sounds.Reset()
	if ( reading ) then
		local f = reading.file
		reading = nil
		pcall( f.Close, f )
	end
	cache = {}
	readQueue = {}
	scannedClasses, scannedEntities, scannedPills = {}, {}, {}
end

-- Read queued files a chunk at a time.

PBS.Hook( "Think", "pbs_sound_reader", function()
	if ( !PBS.engineReady ) then return end   -- without an engine the module refuses the data, and the file would count as failed
	local budget = CHUNK_BYTES

	while ( budget > 0 ) do
		if ( !reading ) then
			local path = table.remove( readQueue, 1 )
			if ( !path ) then return end
			local entry = cache[ path ]
			local f = entry and file.Open( "sound/" .. path, "rb", "GAME" )
			if ( !entry ) then
				if ( f ) then f:Close() end
			elseif ( !f ) then
				entry.state = "failed"
				entry.err = "file not found"
			else
				local size = f:Size()
				if ( size <= 0 or size > MAX_FILE_BYTES ) then
					f:Close()
					entry.state = "failed"
					entry.err = "bad size " .. size
				else
					reading = { path = path, file = f, parts = {}, size = size, done = 0 }
				end
			end
		end

		if ( reading ) then
			local n = math.min( budget, reading.size - reading.done )
			local part = reading.file:Read( n ) or ""
			reading.parts[ #reading.parts + 1 ] = part
			reading.done = reading.done + #part
			budget = budget - n

			if ( reading.done >= reading.size or #part == 0 ) then
				-- Done with it before anything that could fail, so one bad read never sticks.
				local done = reading
				reading = nil
				done.file:Close()
				local entry = cache[ done.path ]
				if ( entry ) then   -- not forgotten meanwhile (Reset)
					local id = PBS.module.LoadSound( done.path, table.concat( done.parts ) )
					if ( id and id > 0 ) then
						entry.id = id
						entry.state = "queued"
					else
						entry.state = "failed"
						entry.err = "module refused the data"
					end
				end
			end
		end
	end
end )

-- Every wave a sound name can play (all of a soundscript's random choices).
function Sounds.Waves( name )
	local props = sound.GetProperties( name )
	if ( !props ) then return { name } end
	if ( istable( props.sound ) ) then return props.sound end
	return { props.sound }
end

--
-- Preload the local player's weapons, so the first shot after picking one up or switching
-- to it isn't vanilla (OGG and large files can't be decoded on the spot). Sound names are
-- found by scanning the weapon's table and its bases.
--
local SOUND_EXT = { wav = true, ogg = true, mp3 = true }

local function LooksLikeSound( v )
	if ( #v < 4 or #v > 200 ) then return false end
	local ext = string.match( v, "%.(%w+)$" )
	if ( ext and SOUND_EXT[ string.lower( ext ) ] ) then return true end
	return !string.find( v, "/", 1, true ) and sound.GetProperties( v ) != nil   -- soundscripts like "Weapon_X.Single"
end

local function Scan( t, depth, seen, out )
	if ( depth > 5 or seen[ t ] ) then return end
	seen[ t ] = true
	for _, v in pairs( t ) do
		if ( isstring( v ) ) then
			if ( LooksLikeSound( v ) ) then out[ v ] = true end
		elseif ( istable( v ) ) then
			Scan( v, depth + 1, seen, out )
		end
	end
end

-- Sound names a weapon class (and its bases) mentions anywhere in its table.
function Sounds.WeaponSounds( class )
	local names, seen = {}, {}
	local stored, guard = weapons.GetStored( class ), 0
	while ( stored and guard < 8 ) do
		Scan( stored, 0, seen, names )
		stored = stored.Base and weapons.GetStored( stored.Base ) or nil
		guard = guard + 1
	end
	return names
end

function Sounds.PreloadWeapon( class )
	if ( scannedClasses[ class ] ) then return end
	scannedClasses[ class ] = true
	local names = Sounds.WeaponSounds( class )
	local n = 0
	for name in pairs( names ) do
		for _, wave in ipairs( Sounds.Waves( name ) ) do
			if ( isstring( wave ) ) then
				Sounds.Get( ( Sounds.Parse( wave ) ) )
				n = n + 1
			end
		end
	end
	return n
end

-- Scripted entities too (bombs, rockets, NPCs): their sounds load while they exist, so a bomb's
-- explosion isn't played vanilla the first time (removal test: the first explosion fell back
-- because the 4 s file wasn't loaded yet).
local function PreloadClass( ent )
	if ( !IsValid( ent ) or !PBS.module ) then return end
	local class = ent:GetClass()
	if ( scannedEntities[ class ] ) then return end
	scannedEntities[ class ] = true
	local stored, names, seen, guard = scripted_ents.GetStored( class ), {}, {}, 0
	while ( stored and guard < 8 ) do
		Scan( stored.t or stored, 0, seen, names )
		local base = ( stored.t or stored ).Base
		stored = base and scripted_ents.GetStored( base ) or nil
		guard = guard + 1
	end
	for name in pairs( names ) do
		for _, wave in ipairs( Sounds.Waves( name ) ) do
			if ( isstring( wave ) ) then Sounds.Get( ( Sounds.Parse( wave ) ) ) end
		end
	end
end
-- Pills (Parakeet's Pill Pack and the packs built on it): each pill form's own sounds, which
-- live in the form's table, not the entity's (round 10: Bon's and Nosey's).
local function PreloadPill( ent )
	if ( !IsValid( ent ) or !PBS.module or !isfunction( ent.GetPillForm ) or !pk_pills or !isfunction( pk_pills.getPillTable ) ) then return end
	local form = ent:GetPillForm()
	if ( !isstring( form ) or form == "" or scannedPills[ form ] ) then return end
	local t = pk_pills.getPillTable( form )
	if ( !istable( t ) ) then return end
	scannedPills[ form ] = true
	local names = {}
	Scan( t, 0, {}, names )
	for name in pairs( names ) do
		for _, wave in ipairs( Sounds.Waves( name ) ) do
			if ( isstring( wave ) ) then Sounds.Get( ( Sounds.Parse( wave ) ) ) end
		end
	end
end

PBS.Hook( "OnEntityCreated", "pbs_preload_entities", function( ent )
	timer.Simple( 0, function() PreloadClass( ent ) end )
	timer.Simple( 0.5, function() PreloadPill( ent ) end )   -- the form arrives a little later
end )
-- Switched on (or loaded) after the map's entities were made: those too.
hook.Add( "PBS_Activated", "pbs_preload_entities", function()
	for _, ent in ipairs( ents.GetAll() ) do PreloadClass( ent ) PreloadPill( ent ) end
end )

PBS.Hook( "Think", "pbs_preload_weapons", function()
	local ply = LocalPlayer()
	if ( !IsValid( ply ) ) then return end
	local wep = ply:GetActiveWeapon()
	if ( IsValid( wep ) ) then Sounds.PreloadWeapon( wep:GetClass() ) end
end )
