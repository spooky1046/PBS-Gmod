-- Core of the audit: activation, session naming, buffered JSON-lines logging and helpers.
-- Shared by the server and client realms. Each realm writes its own log file.

PBSA = PBSA or {}
PBSA.VERSION = "0.1.0"
PBSA.realm = SERVER and "SV" or "CL"

local DATA_DIR = "pbs_audit"

-- The audit is off unless the host enables it, so a normal play session is untouched.
-- Either create data/pbs_audit/enable.txt or set pbs_audit_enable 1 and change map.
local enableCvar = CreateConVar( "pbs_audit_enable", "0", FCVAR_ARCHIVE, "Enable the PBS sound coverage audit (takes effect on next map load)." )
PBSA.enabled = file.Exists( DATA_DIR .. "/enable.txt", "DATA" ) or enableCvar:GetBool()

if ( !PBSA.enabled ) then return end

file.CreateDir( DATA_DIR )

-- Optional run configuration written by the test harness (see tools/audit/run-audit.ps1).
PBSA.config = {}
do
	local raw = file.Read( DATA_DIR .. "/autorun.json", "DATA" )
	if ( raw ) then PBSA.config = util.JSONToTable( raw ) or {} end
end

local session = PBSA.config.session or os.date( "%Y%m%d_%H%M%S" )
PBSA.session = session
PBSA.logName = string.format( "%s/%s_%s_%s_%d.txt", DATA_DIR, session, string.lower( PBSA.realm ), string.lower( game.GetMap() ), os.time() )

--
-- Buffered writer. Lines are flushed to disk twice a second and on shutdown, so
-- logging never does file IO per sound.
--
local buffer, bufferCount = {}, 0
local nextId = 0
local initDone = false

function PBSA.NextId()
	nextId = nextId + 1
	return nextId
end

function PBSA.Flush()
	if ( bufferCount == 0 ) then return end
	file.Append( PBSA.logName, table.concat( buffer, "\n", 1, bufferCount ) .. "\n" )
	buffer, bufferCount = {}, 0
end

function PBSA.Write( record )
	record.r = PBSA.realm
	record.t = SysTime()
	record.ct = CurTime()
	record.tk = engine.TickCount()
	if ( CLIENT ) then record.fr = FrameNumber() end
	if ( !initDone ) then record.pre = true end

	bufferCount = bufferCount + 1
	buffer[ bufferCount ] = util.TableToJSON( record )
	if ( bufferCount >= 4000 ) then PBSA.Flush() end
end

timer.Create( "pbs_audit_flush", 0.5, 0, PBSA.Flush )
hook.Add( "ShutDown", "pbs_audit_flush", function()
	PBSA.Write( { k = "MT", what = "shutdown" } )
	PBSA.Flush()
end )
hook.Add( "InitPostEntity", "pbs_audit_init", function()
	initDone = true
	PBSA.Write( { k = "MT", what = "initpostentity", gm = engine.ActiveGamemode() } )
end )

--
-- Helpers used by every route.
--
function PBSA.Vec( v )
	if ( !isvector( v ) ) then return nil end
	return { math.Round( v.x, 1 ), math.Round( v.y, 1 ), math.Round( v.z, 1 ) }
end

function PBSA.EntInfo( ent )
	if ( isnumber( ent ) ) then
		local e = Entity( ent )
		if ( IsValid( e ) ) then return ent, e:GetClass() end
		return ent, ent == 0 and "worldspawn" or nil
	end
	if ( ent == nil ) then return nil, nil end
	if ( ent == game.GetWorld() ) then return 0, "worldspawn" end
	if ( !IsValid( ent ) ) then return -1, "NULL" end
	return ent:EntIndex(), ent:GetClass()
end

-- Where a call came from, as "path:line". Level 3 is the caller of the wrapped function.
function PBSA.Caller( level )
	local info = debug.getinfo( level or 3, "Sl" )
	if ( !info ) then return nil end
	return info.short_src .. ":" .. ( info.currentline or 0 )
end

-- Source sound characters, from the Source SDK's soundchars.h.
local SOUND_CHARS = "^[%*%?!#><%^@%)}]*"

function PBSA.SplitSoundChars( name )
	local chars = string.match( name, SOUND_CHARS ) or ""
	return chars, string.sub( name, #chars + 1 )
end

-- Resolve a soundscript or file path once per name.
local resolveCache = {}

function PBSA.Resolve( name )
	if ( !isstring( name ) or name == "" ) then return nil end
	local cached = resolveCache[ name ]
	if ( cached ) then return cached end

	local chars, bare = PBSA.SplitSoundChars( name )
	local props = sound.GetProperties( name ) or ( bare != name and sound.GetProperties( bare ) )
	local result

	if ( props ) then
		local snd = props.sound
		local first = istable( snd ) and snd[ 1 ] or snd
		result = {
			k = "script",
			waves = istable( snd ) and #snd or 1,
			first = first,
			level = props.level,
			channel = props.channel,
			volume = props.volume,
			pitch = props.pitch,
		}
		if ( isstring( first ) ) then
			local wchars = PBSA.SplitSoundChars( first )
			if ( wchars != "" ) then result.chars = wchars end
		end
	elseif ( bare != "" and file.Exists( "sound/" .. bare, "GAME" ) ) then
		result = { k = "file" }
	else
		result = { k = "missing" }
	end

	if ( chars != "" ) then result.chars = chars .. ( result.chars or "" ) end
	resolveCache[ name ] = result
	return result
end

-- A marker the report uses to group events by scenario.
function PBSA.Mark( what, extra )
	local rec = { k = "MK", what = what }
	if ( extra ) then table.Merge( rec, extra ) end
	PBSA.Write( rec )
end

-- Header for this log file.
PBSA.Write( {
	k = "MT",
	what = "start",
	version = PBSA.VERSION,
	session = session,
	map = game.GetMap(),
	sp = game.SinglePlayer(),
	arch = jit.arch,
	os = jit.os,
	branch = BRANCH,
	gmod = VERSIONSTR or tostring( VERSION ),
	addons = #engine.GetAddons(),
} )
