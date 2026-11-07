-- Sharing bakes (round 12, D4): with "Send my bakes to players who join" on (pbs_bake_share_send,
-- the host's setting, off by default), a joiner without a sound map for this map can get the host's.
--
--   pbs_bake_want  (client -> server)  the map the joiner wants a sound map for
--   pbs_bake_offer (server -> client)  available?, total bytes, parts, LZMA'd?, CRC of the bytes sent
--   pbs_bake_chunk (server -> client)  part number, size, bytes (at most 60 KB: a net message holds 64 KB)
--   pbs_bake_ack   (client -> server)  part number: the next one follows (one in flight, so the
--                                      reliable buffer never fills)
--
-- On a listen server the host's game and this server share garrysmod/data, so the host's bake is
-- data/pbs/soundmaps/<map>.dat. The bytes go as they are: the joiner's module checks them as it
-- checks its own files (this map's version, this PBS's bake, every index) and bakes its own if
-- anything is off. A bake file is packed already (LZMS, sound_map.cpp); only an unpacked one (from
-- beta4) is LZMA'd with util.Compress first, once per file version.

local N = { WANT = "pbs_bake_want", OFFER = "pbs_bake_offer", CHUNK = "pbs_bake_chunk", ACK = "pbs_bake_ack" }
for _, name in pairs( N ) do util.AddNetworkString( name ) end

local send = GetConVar( "pbs_bake_share_send" )   -- created in sh_protocol.lua
local CHUNK = 60000
local MAX = 32 * 1024 * 1024
local HEADER = 64   -- the cache file's header (cache_file.cpp); the payload follows

local prepared   -- { path, size, time, data, compressed, crc, chunks }
local function Prepare()
	local path = "pbs/soundmaps/" .. game.GetMap() .. ".dat"
	if ( !file.Exists( path, "DATA" ) ) then return nil end
	local size, time = file.Size( path, "DATA" ), file.Time( path, "DATA" )
	if ( size <= HEADER or size > MAX ) then return nil end
	if ( prepared and prepared.path == path and prepared.size == size and prepared.time == time ) then return prepared end
	local raw = file.Read( path, "DATA" )
	if ( !raw or #raw != size ) then return nil end
	local packed = string.sub( raw, HEADER + 1, HEADER + 4 ) == "PBSZ"
	local data = packed and raw or util.Compress( raw )
	if ( !data or data == "" ) then return nil end
	prepared = { path = path, size = size, time = time, data = data, compressed = !packed, crc = util.CRC( data ), chunks = math.ceil( #data / CHUNK ) }
	return prepared
end

local sending = {}   -- [player] = { p = prepared, next = part number }
local asked = {}     -- [player] = last request (one per 20 s)

local function SendPart( ply )
	local s = sending[ ply ]
	if ( !s or !IsValid( ply ) ) then sending[ ply ] = nil return end
	if ( s.next > s.p.chunks ) then sending[ ply ] = nil return end
	local piece = string.sub( s.p.data, ( s.next - 1 ) * CHUNK + 1, s.next * CHUNK )
	net.Start( N.CHUNK )
	net.WriteUInt( s.next, 16 )
	net.WriteUInt( #piece, 16 )
	net.WriteData( piece, #piece )
	net.Send( ply )
	s.next = s.next + 1
end

net.Receive( N.WANT, function( _, ply )
	if ( !IsValid( ply ) ) then return end
	local now = CurTime()
	if ( asked[ ply ] and now - asked[ ply ] < 20 ) then return end
	asked[ ply ] = now
	local map = net.ReadString()
	local p = send and send:GetBool() and map == game.GetMap() and !ply:IsListenServerHost() and Prepare() or nil
	net.Start( N.OFFER )
	net.WriteBool( p != nil )
	if ( p ) then
		net.WriteUInt( #p.data, 32 )
		net.WriteUInt( p.chunks, 16 )
		net.WriteBool( p.compressed )
		net.WriteString( p.crc )
	end
	net.Send( ply )
	if ( !p ) then return end
	sending[ ply ] = { p = p, next = 1 }
	SendPart( ply )
	MsgN( string.format( "[PBS] sending the sound map of %s to %s (%d KB)", map, ply:Nick(), math.ceil( #p.data / 1024 ) ) )
end )

net.Receive( N.ACK, function( _, ply )
	local s = sending[ ply ]
	if ( !s ) then return end
	if ( net.ReadUInt( 16 ) == s.next - 1 ) then SendPart( ply ) end
end )

hook.Add( "PlayerDisconnected", "pbs_bakeshare", function( ply )
	sending[ ply ] = nil
	asked[ ply ] = nil
end )
