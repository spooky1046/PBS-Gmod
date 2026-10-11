-- Sound loading and Source sound-name handling for the client engine.
--
-- Files are read through GMod's file system ("GAME" path, so VPK and workshop content
-- work), in bounded chunks spread over frames, and handed to the module, which decodes
-- them on its own worker thread (plan A9).

PBS.Sounds = PBS.Sounds or {}
local Sounds = PBS.Sounds

local CHUNK_BYTES = 256 * 1024       -- read at most this much per frame
local MAX_FILE_BYTES = 64 * 1024 * 1024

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

-- Request a file. Returns the module sound id once it's decoded, or nil while loading
-- (the caller plays vanilla meanwhile, plan A9).
function Sounds.Get( path )
	local entry = cache[ path ]
	if ( !entry ) then
		entry = { state = "reading" }
		cache[ path ] = entry
		readQueue[ #readQueue + 1 ] = path
		return nil
	end
	if ( entry.state == "queued" and PBS.module ) then
		local state, err = PBS.module.SoundState( entry.id )
		if ( state == 1 ) then entry.state = "ready"
		elseif ( state < 0 ) then entry.state = "failed" entry.err = err end
	end
	return entry.state == "ready" and entry.id or nil
end

function Sounds.Status( path )
	local entry = cache[ path ]
	return entry and entry.state or "unknown", entry and entry.err
end

function Sounds.Reset()
	cache = {}
	readQueue = {}
end

-- Read queued files a chunk at a time.
local reading   -- { path, file, parts, size, done }

hook.Add( "Think", "pbs_sound_reader", function()
	if ( !PBS.module ) then return end
	local budget = CHUNK_BYTES

	while ( budget > 0 ) do
		if ( !reading ) then
			local path = table.remove( readQueue, 1 )
			if ( !path ) then return end
			local f = file.Open( "sound/" .. path, "rb", "GAME" )
			local entry = cache[ path ]
			if ( !f ) then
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
				reading.file:Close()
				local entry = cache[ reading.path ]
				local id = PBS.module.LoadSound( reading.path, table.concat( reading.parts ) )
				if ( id and id > 0 ) then
					entry.id = id
					entry.state = "queued"
				else
					entry.state = "failed"
					entry.err = "module refused the data"
				end
				reading = nil
			end
		end
	end
end )
