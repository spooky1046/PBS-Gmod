-- Server side of the audit: network workload estimate per tick, and helpers the
-- scenario runner and the client driver use.

util.AddNetworkString( "pbs_audit_drive" )
util.AddNetworkString( "pbs_audit_flex" )
util.AddNetworkString( "pbs_audit_capture" )

local Write = PBSA.Write

--
-- Network estimate, using the event encoding from the plan (section A6): about 20 bytes
-- per start event, a few bytes of message overhead per batch, and a one-time reliable
-- registration per sound name per client. Nothing is actually sent.
--
local EVENT_BYTES = 20
local CHANGE_BYTES = 8
local CHANGE_RATE = 10
local BATCH_OVERHEAD = 4
local REGISTRATION_OVERHEAD = 3

local registered = {}
local lastChange = {}
local tickEvents = 0
local tickClients = {}

local function MaxAudibleDistance( level )
	-- SNDLVL_TO_ATTN from the Source SDK's soundflags.h. Level 0 plays everywhere.
	-- The 2000 / attenuation cut-off approximates CPASAttenuationFilter and is itself
	-- a hypothesis (H-09).
	if ( !level or level == 0 ) then return math.huge end
	local attn = level > 50 and 20 / ( level - 50 ) or 4
	return 2000 / attn
end

local function Relayable( rec )
	if ( rec.rt != "EntityEmitSound" and rec.rt != "PlayerFootstep" ) then return false, "route" end
	local chars = rec.res and rec.res.chars or ""
	if ( rec.ch == CHAN_VOICE or rec.ch == CHAN_VOICE2 ) then return false, "speech" end
	if ( string.find( chars, "!", 1, true ) ) then return false, "sentence" end
	if ( string.find( chars, "?", 1, true ) ) then return false, "uservoice" end
	return true
end

function PBSA.OnEvent( rec )
	local ok, why = Relayable( rec )
	if ( !ok ) then rec.relay = why return end

	local pos
	if ( rec.p ) then
		pos = Vector( rec.p[ 1 ], rec.p[ 2 ], rec.p[ 3 ] )
	elseif ( rec.ei and rec.ei > 0 ) then
		local ent = Entity( rec.ei )
		if ( IsValid( ent ) ) then pos = ent:GetPos() end
	end
	if ( !pos ) then rec.relay = "nopos" return end

	local name = rec.sn or ""
	local bytes = EVENT_BYTES

	-- Volume/pitch changes to a playing sound (CSoundPatch envelopes send one per tick)
	-- would be coalesced by the relay to at most CHANGE_RATE per second per instance.
	if ( bit.band( rec.f or 0, 3 ) != 0 ) then
		local key = ( rec.ei or 0 ) .. "|" .. name
		local now = SysTime()
		if ( lastChange[ key ] and now - lastChange[ key ] < 1 / CHANGE_RATE ) then rec.relay = "coalesced" return end
		lastChange[ key ] = now
		rec.change = true
		bytes = CHANGE_BYTES
	end

	local filter = RecipientFilter()
	filter:AddPAS( pos )
	local maxDist = MaxAudibleDistance( rec.l )
	local audience = 0

	for _, ply in ipairs( filter:GetPlayers() ) do
		local idx = ply:EntIndex()
		if ( idx != rec.pp and ply:GetPos():Distance( pos ) <= maxDist ) then
			audience = audience + 1
			local c = tickClients[ idx ]
			if ( !c ) then c = { e = 0, b = 0, reg = 0 } tickClients[ idx ] = c end
			c.e = c.e + 1
			c.b = c.b + bytes

			registered[ idx ] = registered[ idx ] or {}
			if ( !registered[ idx ][ name ] ) then
				registered[ idx ][ name ] = true
				c.reg = c.reg + #name + REGISTRATION_OVERHEAD
			end
		end
	end

	rec.relay = "yes"
	rec.aud = audience
	tickEvents = tickEvents + 1
end

hook.Add( "Tick", "pbs_audit_netestimate", function()
	if ( tickEvents == 0 ) then return end
	local clients = {}
	for idx, c in pairs( tickClients ) do
		c.b = c.b + BATCH_OVERHEAD
		clients[ tostring( idx ) ] = c
	end
	Write( { k = "NT", e = tickEvents, c = clients } )
	tickEvents = 0
	tickClients = {}
end )

hook.Add( "PlayerDisconnected", "pbs_audit_netestimate", function( ply )
	registered[ ply:EntIndex() ] = nil
end )

--
-- Helpers for scenarios and the client driver. Only the listen-server host (or the
-- server console) may use them.
--
local function IsHost( ply )
	return !IsValid( ply ) or ply:IsListenServerHost() or ply:IsSuperAdmin()
end
PBSA.IsHost = IsHost

concommand.Add( "pbs_audit_mark", function( ply, _, args )
	if ( !IsHost( ply ) ) then return end
	PBSA.Mark( "manual", { text = table.concat( args, " " ) } )
end )

-- Ask a client to press keys for a while (predicted input, so shots are client-predicted).
function PBSA.Drive( ply, attack, forward, duration )
	net.Start( "pbs_audit_drive" )
		net.WriteBool( attack )
		net.WriteBool( forward )
		net.WriteFloat( duration )
	net.Send( ply )
end

-- Ask a client to sample an entity's flex weights (lip sync check).
function PBSA.WatchFlex( ply, ent, duration, label )
	net.Start( "pbs_audit_flex" )
		net.WriteUInt( ent:EntIndex(), 13 )
		net.WriteFloat( duration )
		net.WriteString( label )
	net.Send( ply )
end

-- Ask a client to save a screenshot to data/pbs_audit/shots/.
function PBSA.Capture( ply, name )
	net.Start( "pbs_audit_capture" )
		net.WriteString( name )
	net.Send( ply )
end

