-- pbs_trace: every sound PBS sees, and what it did with it, to find sounds that skip PBS
-- (round 10: pills, chainsaws and some map sounds were heard right next to the player).
--
--   pbs_trace 1   start recording (the host records the server's side too)
--   pbs_trace 0   stop; written to garrysmod/data/pbs/trace.txt (and trace_server.txt)
--
-- One line per sound: seconds since the start, realm, what PBS did, the sound, its entity (and
-- owner), channel, level, how far away, and the Lua file that played it ("engine" when the game
-- played it from its own code). Sounds played with surface.PlaySound or sound.PlayFile never
-- reach PBS's hook; they are listed too, with the file that played them.

PBS.Trace = PBS.Trace or { on = false, lines = {}, t0 = 0 }
local T = PBS.Trace
local MAX_LINES = 5000

local function Describe( ent )
	if ( ent == nil ) then return "-" end
	if ( !IsValid( ent ) ) then return ( ent == game.GetWorld() ) and "world" or "-" end
	local s = ent:GetClass() .. "#" .. ent:EntIndex()
	local owner = ent:GetOwner()
	if ( IsValid( owner ) ) then s = s .. " owner " .. owner:GetClass() .. "#" .. owner:EntIndex() end
	local parent = ent:GetParent()
	if ( IsValid( parent ) ) then s = s .. " parent " .. parent:GetClass() .. "#" .. parent:EntIndex() end
	return s
end

local function Listener()
	if ( CLIENT ) then return EyePos() end
	local ply = player.GetHumans()[ 1 ]
	return IsValid( ply ) and ply:EyePos() or nil
end

-- decision: what PBS did; data: the EntityEmitSound table, or a table with the same fields.
function T.Note( decision, data, extra )
	if ( !T.on or #T.lines >= MAX_LINES ) then return end
	local pos = data.Pos
	if ( ( !pos or pos == vector_origin ) and IsValid( data.Entity ) ) then pos = data.Entity:GetPos() end
	local eye = Listener()
	local dist = ( pos and eye ) and string.format( "%.0f m", pos:Distance( eye ) * 0.0254 ) or "?"
	local ctx = PBS.Capture and PBS.Capture.Context and PBS.Capture.Context()
	local src = data.src or ( ctx and ctx.src ) or ( ctx and ctx.route ) or "engine"
	T.lines[ #T.lines + 1 ] = string.format( "%7.2f  %s  %-22s %-52s %-40s chan %-3s level %-4s flags %-3s %-8s %s%s",
		SysTime() - T.t0, CLIENT and "CL" or "SV", decision, tostring( data.SoundName or "?" ), Describe( data.Entity ),
		tostring( data.Channel or "?" ), tostring( data.SoundLevel or "?" ), tostring( data.Flags or 0 ), dist, src, extra and ( "  " .. extra ) or "" )
end

-- Where a Lua sound call came from (called inside the capture wrappers, only while recording).
function T.Caller( level )
	if ( !T.on ) then return nil end
	local info = debug.getinfo( level + 1, "Sl" )
	return info and ( info.short_src .. ":" .. tostring( info.currentline ) ) or nil
end

function T.Start()
	T.lines, T.t0, T.on = {}, SysTime(), true
end

function T.Stop( file_name )
	T.on = false
	file.CreateDir( "pbs" )
	local header = "PBS " .. tostring( PBS.VERSION ) .. ", " .. game.GetMap() .. ", " .. os.date( "%Y-%m-%d %H:%M:%S" ) .. ( #T.lines >= MAX_LINES and " (stopped at " .. MAX_LINES .. " lines)" or "" ) .. "\n"
	file.Write( file_name, header .. table.concat( T.lines, "\n" ) .. "\n" )
	return #T.lines
end

if ( CLIENT ) then
	-- Sounds that never reach PBS: 2D sounds and BASS streams. Listed with who played them.
	local function Wrap( tbl, key, describe )
		local orig = tbl and tbl[ key ]
		if ( !isfunction( orig ) or T[ "wrapped_" .. key ] == orig ) then return end
		local w = function( ... )
			if ( T.on ) then
				local args = { ... }
				T.Note( "skips PBS (" .. key .. ")", { SoundName = describe( args ), src = T.Caller( 2 ) } )
			end
			return orig( ... )
		end
		T[ "wrapped_" .. key ] = w
		tbl[ key ] = w
	end
	Wrap( surface, "PlaySound", function( a ) return a[ 1 ] end )
	Wrap( sound, "PlayFile", function( a ) return a[ 1 ] end )
	Wrap( sound, "PlayURL", function( a ) return a[ 1 ] end )

	concommand.Add( "pbs_trace", function( _, _, args )
		local on = tonumber( args[ 1 ] or "" )
		if ( on == nil ) then on = T.on and 0 or 1 end
		if ( on != 0 ) then
			T.Start()
			MsgN( "[PBS] recording every sound; pbs_trace 0 to stop" )
		else
			local n = T.Stop( "pbs/trace.txt" )
			MsgN( "[PBS] ", n, " sounds written to garrysmod/data/pbs/trace.txt" )
		end
		net.Start( "pbs_trace" ) net.WriteBool( on != 0 ) net.SendToServer()
	end, nil, "Record every sound and what PBS did with it (pbs_trace 1, then pbs_trace 0 writes data/pbs/trace.txt)." )
else
	util.AddNetworkString( "pbs_trace" )
	net.Receive( "pbs_trace", function( _, ply )
		-- Only the host (or an admin) records the server's side.
		if ( !IsValid( ply ) or !( ply:IsListenServerHost() or ply:IsAdmin() ) ) then return end
		if ( net.ReadBool() ) then
			T.Start()
		elseif ( T.on ) then
			T.Stop( "pbs/trace_server.txt" )
		end
	end )
end
