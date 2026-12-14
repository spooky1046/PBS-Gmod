-- Who runs PBS, for playing with friends: each client says once on joining whether PBS can run
-- there and, if not, why (cl_loader.lua). pbs_players lists everyone; the host of a listen
-- server also gets a chat line when someone's PBS can't run.

local N = PBS.Net
local states = {}   -- [ply] = { problem = loadError or "", dll = version, arch = "x64" | "x86" }

local REASONS = {
	os = "not on Windows",
	arch = "the 32-bit game (PBS needs 64-bit)",
	missing = "PBS isn't installed",
	require = "the DLL didn't load (antivirus?)",
	version = "another release",
	unknown = "a reason this release doesn't know",
}

local function Describe( ply )
	if ( PBS.RelayReady and PBS.RelayReady( ply ) ) then return "PBS on" end
	local s = states[ ply ]
	if ( !s ) then return "no report yet" end
	if ( s.problem == "" ) then return "PBS installed, but off right now (starting, or switched off)" end
	local why = REASONS[ s.problem ] or s.problem
	if ( s.problem == "version" ) then why = why .. " (theirs " .. s.dll .. ", this game " .. tostring( PBS.VERSION ) .. ")" end
	return "no PBS: " .. why
end

-- A client's own text, kept short and on one line.
local function Clean( text ) return string.sub( string.gsub( text, "%c", "" ), 1, 32 ) end

-- Round 14: a client says this once (cl_loader.lua TellServer), so a second report is ignored,
-- and only a known reason reaches the host's chat: any client could otherwise fill it with text
-- of its choosing, as often as it liked.
net.Receive( N.STATE, function( _, ply )
	if ( states[ ply ] ) then return end
	local problem = net.ReadString()
	if ( problem != "" and !REASONS[ problem ] ) then problem = "unknown" end
	local s = { problem = problem, dll = Clean( net.ReadString() ), arch = Clean( net.ReadString() ) }
	states[ ply ] = s
	if ( s.problem == "" ) then return end
	for _, host in ipairs( player.GetHumans() ) do
		if ( host != ply and host:IsListenServerHost() ) then
			host:ChatPrint( "[PBS] " .. ply:Nick() .. ": " .. Describe( ply ) .. ". They hear the normal game sound." )
		end
	end
end )

hook.Add( "PlayerDisconnected", "pbs_status", function( ply ) states[ ply ] = nil end )

concommand.Add( "pbs_players", function( caller )
	local lines = { "[PBS] this game runs PBS " .. tostring( PBS.VERSION ) .. ":" }
	for _, ply in ipairs( player.GetHumans() ) do lines[ #lines + 1 ] = "  " .. ply:Nick() .. ": " .. Describe( ply ) end
	for _, l in ipairs( lines ) do
		if ( IsValid( caller ) ) then caller:PrintMessage( HUD_PRINTCONSOLE, l ) else print( l ) end
	end
end, nil, "Who in this game runs Physically Based Sound, and why not." )
