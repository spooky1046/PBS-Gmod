-- Tells a player's PBS whether the server plays someone's voice from where they are (3D, as
-- proximity voice does) or straight into the ears (cl_voice.lua): only then do walls matter to it.

util.AddNetworkString( "pbs_voice" )

local budget = {}   -- [ply] = { t, n }: at most 20 questions a second
net.Receive( "pbs_voice", function( _, ply )
	local b = budget[ ply ]
	if ( !b or CurTime() > b.t ) then b = { t = CurTime() + 1, n = 0 } budget[ ply ] = b end
	b.n = b.n + 1
	if ( b.n > 20 ) then return end
	local talker = Entity( net.ReadUInt( 8 ) )
	if ( !IsValid( talker ) or !talker:IsPlayer() or talker == ply ) then return end
	local _, in3D = hook.Run( "PlayerCanHearPlayersVoice", ply, talker )
	net.Start( "pbs_voice" )
		net.WriteUInt( talker:EntIndex(), 8 )
		net.WriteBool( in3D == true )
	net.Send( ply )
end )
hook.Add( "PlayerDisconnected", "pbs_voice", function( ply ) budget[ ply ] = nil end )
