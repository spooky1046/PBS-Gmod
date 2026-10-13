-- Bullets flying past (server: sv_nearmiss.lua). A supersonic bullet cracks where it passes
-- closest (the shock wave, a sound PBS makes itself); a slower one whizzes past (the game's own
-- near-miss sounds). The closer it passed, the louder (a shock wave weakens with distance to
-- the power 3/4).

local WHIZZ = { "weapons/fx/nearmiss/bulletltor03.wav", "weapons/fx/nearmiss/bulletltor04.wav", "weapons/fx/nearmiss/bulletltor06.wav",
	"weapons/fx/nearmiss/bulletltor07.wav", "weapons/fx/nearmiss/bulletltor09.wav", "weapons/fx/nearmiss/bulletltor10.wav",
	"weapons/fx/nearmiss/bulletltor13.wav", "weapons/fx/nearmiss/bulletltor14.wav" }

local crackId
local hear = CreateClientConVar( "pbs_nearmiss_hear", "1", true, false, "Hear bullets crack and whizz past you (when the host has it on).", 0, 1 )

hook.Add( "PBS_EngineStarted", "pbs_nearmiss", function() crackId = nil end )

net.Receive( "pbs_nearmiss", function()
	local pos, dir, miss, subsonic, m9k = net.ReadVector(), net.ReadNormal(), net.ReadUInt( 8 ), net.ReadBool(), net.ReadBool()
	if ( !hear:GetBool() or !PBS.Engine or !PBS.Engine.Ready() or PBS.Engine.UseVanilla() ) then return end
	-- M9K's own whizz kept (pbs_compat_m9k_nearmiss 0): PBS adds nothing for its bullets.
	if ( m9k and PBS.Compat and PBS.Compat.KeepM9KNearMiss and PBS.Compat.KeepM9KNearMiss() ) then return end
	local volume = math.Clamp( ( 40 / math.max( 8, miss ) ) ^ 0.75, 0.15, 1 )
	if ( subsonic ) then
		PBS.Engine.Play( WHIZZ[ math.random( #WHIZZ ) ], pos, nil, { level = 75, volume = volume, pitch = math.random( 95, 105 ) } )
		return
	end
	crackId = crackId or ( PBS.module.MadeSound and PBS.module.MadeSound( "crack" ) ) or 0
	if ( crackId == 0 ) then return end
	local d = pos
	PBS.module.Play( crackId, d.x, d.y, d.z, 0, 0, 0, volume, 1, 90, 0, false, false )
end )
