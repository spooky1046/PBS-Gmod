-- Relay protocol (plan A6). Events are batched per tick and per client and bit-packed;
-- sound names are sent once per client as numbered registrations.
--
--   pbs_ready (client -> server, reliable)   protocol version, ready flag
--   pbs_reg   (server -> client, reliable)   sound id -> name registrations; the client preloads
--                                            each name, so the server also sends a class's past
--                                            sounds ahead when a new entity of it spawns
--   pbs_ev    (server -> client, unreliable) disposable events (one-shots, updates)
--   pbs_evr   (server -> client, reliable)   lifecycle events (loop starts, stops)
--   pbs_live  (server -> client, reliable)   instances still alive (watchdog)
--   pbs_loops (client -> server, reliable)   which sound files loop (from their cue points)
--   pbs_state (client -> server, reliable)   once on joining: why PBS can't run there ("" when
--                                            it can), the DLL's version, the game's bitness

PBS.Net = PBS.Net or {}
local N = PBS.Net

N.VERSION = 3   -- 2: impacts carry the mass that hit; 3: stop fades in 16 bits (10 ms steps, up to 655 s)
N.READY, N.REG, N.EV, N.EVR, N.LIVE, N.LOOPS = "pbs_ready", "pbs_reg", "pbs_ev", "pbs_evr", "pbs_live", "pbs_loops"
N.STATE = "pbs_state"

N.START, N.UPDATE, N.STOP = 0, 1, 2

-- Positions: 0.5-unit steps in 18-bit signed integers (±65,536 units).
local POS_SCALE, POS_BITS = 2, 18

local function WritePos( v )
	net.WriteInt( math.Clamp( math.Round( v.x * POS_SCALE ), -131071, 131071 ), POS_BITS )
	net.WriteInt( math.Clamp( math.Round( v.y * POS_SCALE ), -131071, 131071 ), POS_BITS )
	net.WriteInt( math.Clamp( math.Round( v.z * POS_SCALE ), -131071, 131071 ), POS_BITS )
end

local function ReadPos()
	return Vector( net.ReadInt( POS_BITS ) / POS_SCALE, net.ReadInt( POS_BITS ) / POS_SCALE, net.ReadInt( POS_BITS ) / POS_SCALE )
end

-- Approximate size in bytes, for the budget.
N.START_BYTES, N.UPDATE_BYTES, N.STOP_BYTES = 20, 5, 5

function N.WriteEvent( e )
	net.WriteUInt( e.type, 2 )
	net.WriteUInt( e.inst, 16 )
	if ( e.type == N.START ) then
		net.WriteUInt( e.sound, 16 )
		net.WriteUInt( e.ent, 13 )
		WritePos( e.pos )
		net.WriteUInt( math.Clamp( e.chan or 0, 0, 255 ), 8 )
		net.WriteUInt( math.Clamp( e.level or 75, 0, 511 ), 9 )
		net.WriteUInt( math.Clamp( math.Round( ( e.vol or 1 ) * 255 ), 0, 255 ), 8 )
		net.WriteUInt( math.Clamp( math.Round( e.pitch or 100 ), 0, 255 ), 8 )
		net.WriteUInt( math.Clamp( e.flags or 0, 0, 2047 ), 11 )
		net.WriteUInt( math.Clamp( math.Round( e.delayMs or 0 ), 0, 1023 ), 10 )
		net.WriteBool( e.patch == true )
		-- Physics impacts: the mass that hit, log-coded (1 kg steps at the bottom, ~4 % at the top, to ~6,900 kg).
		net.WriteBool( e.impactMass != nil )
		if ( e.impactMass ) then net.WriteUInt( math.Clamp( math.Round( math.log( 1 + e.impactMass, 2 ) * 20 ), 0, 255 ), 8 ) end
	elseif ( e.type == N.UPDATE ) then
		net.WriteUInt( math.Clamp( math.Round( ( e.vol or 1 ) * 255 ), 0, 255 ), 8 )
		net.WriteUInt( math.Clamp( math.Round( e.pitch or 100 ), 0, 255 ), 8 )
	else
		-- Fade-out time in 10 ms steps: 16 bits reaches 655 s, so long engine/ambient fades aren't cut
		-- short (the old 8-bit field capped at 2.55 s).
		net.WriteUInt( math.Clamp( math.Round( ( e.fade or 0 ) * 100 ), 0, 65535 ), 16 )
	end
end

function N.ReadEvent()
	local e = { type = net.ReadUInt( 2 ), inst = net.ReadUInt( 16 ) }
	if ( e.type == N.START ) then
		e.sound = net.ReadUInt( 16 )
		e.ent = net.ReadUInt( 13 )
		e.pos = ReadPos()
		e.chan = net.ReadUInt( 8 )
		e.level = net.ReadUInt( 9 )
		e.vol = net.ReadUInt( 8 ) / 255
		e.pitch = net.ReadUInt( 8 )
		e.flags = net.ReadUInt( 11 )
		e.delayMs = net.ReadUInt( 10 )
		e.patch = net.ReadBool()
		if ( net.ReadBool() ) then e.impactMass = 2 ^ ( net.ReadUInt( 8 ) / 20 ) - 1 end
	elseif ( e.type == N.UPDATE ) then
		e.vol = net.ReadUInt( 8 ) / 255
		e.pitch = net.ReadUInt( 8 )
	else
		e.fade = net.ReadUInt( 16 ) / 100
	end
	return e
end

if ( SERVER ) then
	for _, name in ipairs( { N.READY, N.REG, N.EV, N.EVR, N.LIVE, N.LOOPS, N.STATE } ) do util.AddNetworkString( name ) end
end

-- The server relays its sounds (sv_relay.lua). Replicated (round 14) so the settings window shows
-- the host's value; it was a server-only cvar, and the box always read off on other players' games.
CreateConVar( "pbs_relay", "1", { FCVAR_ARCHIVE, FCVAR_REPLICATED }, "Relay game sounds to clients running Physically Based Sound." )

-- Sharing bakes (round 12, sv_bakeshare.lua): the host's setting, shown in every player's settings.
CreateConVar( "pbs_bake_share_send", "0", { FCVAR_ARCHIVE, FCVAR_REPLICATED }, "Send your sound map bakes to players who join and have none (they check them against the map).", 0, 1 )
