-- Deafness after a blast (PBS 2, milestone 5; the player's numbers). Hurt by a blast: 2 s of
-- silence and 5 s to come back for a small one, up to 4 s and 15 s really close. A close blast
-- that doesn't hurt (setting): 1 to 2 s and 3 to 5 s. During the silence nothing is heard but the
-- ringing tone, voice chat included; hearing comes back bass first (the module does the sound).

local Deafness = {}
PBS.Deafness = Deafness

local cv = {
	silence = CreateClientConVar( "pbs_deaf_silence", "1", true, false, "Deafness: how long the silence lasts (x0.5 to x2).", 0.5, 2 ),
	back = CreateClientConVar( "pbs_deaf_return", "1", true, false, "Deafness: how long hearing takes to come back (x0.5 to x2).", 0.5, 2 ),
	tone = CreateClientConVar( "pbs_ring_tone", "1", true, false, "Deafness: the ringing tone's level (0 = none).", 0, 1 ),
	voice = CreateClientConVar( "pbs_deaf_voice", "1", true, false, "Deafness silences voice chat too.", 0, 1 ),
	respawn = CreateClientConVar( "pbs_deaf_respawn", "1", true, false, "Respawning ends the deafness.", 0, 1 ),
	respawnFade = CreateClientConVar( "pbs_deaf_respawn_fade", "0.5", true, false, "How long hearing takes to come back when you respawn deaf (seconds).", 0, 3 ),
}

-- Voice chat follows your hearing while you are deaf (each player's own volume is kept and put
-- back). The hook only runs while deaf.
local saved, started = {}, 0
local function Restore()
	for ply, scale in pairs( saved ) do
		if ( IsValid( ply ) ) then ply:SetVoiceVolumeScale( scale ) end
	end
	saved = {}
end

local function VoiceThink()
	local hearing = PBS.module and PBS.module.Hearing and PBS.module.Hearing() or 1
	if ( cv.voice:GetBool() ) then
		local me = LocalPlayer()
		for _, ply in ipairs( player.GetAll() ) do
			if ( ply != me ) then
				if ( saved[ ply ] == nil ) then saved[ ply ] = ply:GetVoiceVolumeScale() end
				ply:SetVoiceVolumeScale( saved[ ply ] * hearing )
			end
		end
	elseif ( next( saved ) ) then
		Restore()
	end
	-- Done once hearing is back (the module takes the start a moment later: wait for it).
	if ( hearing >= 0.999 and SysTime() > started + 0.5 ) then
		Restore()
		hook.Remove( "Think", "pbs_deafness_voice" )
	end
end

function Deafness.Start( silence, recovery )
	if ( !PBS.engineReady or !PBS.module or !PBS.module.Deafen ) then return end
	PBS.module.Deafen( silence * cv.silence:GetFloat(), recovery * cv.back:GetFloat(), cv.tone:GetFloat(), 1 )
	started = SysTime()
	hook.Add( "Think", "pbs_deafness_voice", VoiceThink )
end

-- Hurt by a blast: intensity 0.2 (about 10 damage) .. 1 (60 or more), from the server.
function Deafness.Hurt( intensity )
	local ringing = GetConVar( "pbs_ear_ringing" )
	if ( ringing and ringing:GetFloat() <= 0 ) then return end
	local k = math.Clamp( ( intensity - 0.2 ) / 0.8, 0, 1 )
	Deafness.Start( 2 + 2 * k, 5 + 10 * k )
end

-- A close blast that didn't hurt (setting): intensity 0..0.6 from how close, loud and unblocked.
function Deafness.Close( intensity )
	local close = GetConVar( "pbs_deafness" )
	if ( close and close:GetFloat() <= 0 ) then return end
	local k = math.Clamp( intensity / 0.6, 0, 1 )
	Deafness.Start( 1 + k, 3 + 2 * k )
end

-- Respawning ends it (the player's round 9 feedback): hearing back over half a second (settings).
gameevent.Listen( "player_spawn" )
hook.Add( "player_spawn", "pbs_deafness", function( data )
	local me = LocalPlayer()
	if ( !IsValid( me ) or data.userid != me:UserID() ) then return end
	-- Nothing happens when you aren't deaf; voice chat follows hearing back (VoiceThink).
	if ( cv.respawn:GetBool() and PBS.engineReady and PBS.module and PBS.module.Undeafen ) then PBS.module.Undeafen( math.max( 0.02, cv.respawnFade:GetFloat() ) ) end
end )

hook.Add( "ShutDown", "pbs_deafness", Restore )
