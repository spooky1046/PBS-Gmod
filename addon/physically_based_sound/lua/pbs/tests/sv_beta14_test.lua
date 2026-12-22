-- Beta14's checks, server side. Runs only when data/pbs_test/beta14.json exists; the client
-- (cl_beta14_test.lua) says what to do next.
--  - Compare: loops the server plays, before, while and after everyone hears the game's own sound.
--  - Voice chat: a bot in the open, then behind a wall.
--  - Nukes: GMissiles' message and Nuke Pack 4's nuke, some way off.

local CONFIG = "pbs_test/beta14.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

util.AddNetworkString( "pbs_beta14" )

local function Write( rec )
	rec.realm = "SV"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/beta14_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS BETA14] ", util.TableToJSON( rec ) )
end
local function Reply( ply, what, pos ) net.Start( "pbs_beta14" ) net.WriteString( what ) net.WriteVector( pos or vector_origin ) net.Send( ply ) end

local LOOPS = {}   -- four that loop, picked by the client
local prop, bot, stays, stops

-- As in the round 8 test: past a wall that a line from the player hits, on the floor there.
local function BehindWall( ply )
	local eye = ply:EyePos()
	for i = 0, 31 do
		local dir = Angle( 0, i * 11.25, 0 ):Forward()
		local tr = util.TraceLine( { start = eye, endpos = eye + dir * 900, mask = MASK_SOLID_BRUSHONLY } )
		if ( tr.Hit and !tr.HitSky ) then
			local p = tr.HitPos + dir * 96
			if ( bit.band( util.PointContents( p ), CONTENTS_SOLID ) == 0 ) then
				local ground = util.TraceLine( { start = p, endpos = p - Vector( 0, 0, 300 ), mask = MASK_SOLID_BRUSHONLY } )
				if ( ground.Hit and !ground.StartSolid ) then return ground.HitPos + Vector( 0, 0, 4 ) end
			end
		end
	end
end

-- Voices come from the player there (as proximity voice addons have it), while the test runs.
hook.Add( "PlayerCanHearPlayersVoice", "pbs_beta14_test", function( _, talker ) if ( talker == bot and IsValid( bot ) ) then return true, true end end )

local STEPS = {}
function STEPS.loops( ply )
	prop = ents.Create( "prop_physics" )
	prop:SetModel( "models/props_junk/PopCan01a.mdl" )
	prop:SetPos( ply:GetPos() + Angle( 0, ply:EyeAngles().y, 0 ):Forward() * 150 + Vector( 0, 0, 40 ) )
	prop:Spawn()
	prop:GetPhysicsObject():EnableMotion( false )
	timer.Simple( 0.5, function()
		prop:EmitSound( LOOPS[ 1 ], 75, 100, 0.8, CHAN_STATIC )
		prop:EmitSound( LOOPS[ 2 ], 75, 100, 0.8, CHAN_STATIC )
		stays, stops = CreateSound( prop, LOOPS[ 3 ] ), CreateSound( prop, LOOPS[ 4 ] )
		stays:PlayEx( 0.8, 100 )
		stops:PlayEx( 0.8, 100 )
		Write( { kind = "loops", names = LOOPS, loops = { PBS.Rules.Loops( LOOPS[ 1 ] ), PBS.Rules.Loops( LOOPS[ 2 ] ), PBS.Rules.Loops( LOOPS[ 3 ] ), PBS.Rules.Loops( LOOPS[ 4 ] ) } } )
		Reply( ply, "loops", prop:GetPos() )
	end )
end
function STEPS.while_comparing( ply )
	Write( { kind = "while_comparing", ready = PBS.RelayReady( ply ), any = PBS.RelayAnyReady() } )
	prop:StopSound( LOOPS[ 2 ] )
	stops:Stop()
	stays:ChangeVolume( 0.3, 0 )
	Reply( ply, "while_comparing" )
end
function STEPS.loops_end( ply )
	if ( stays ) then stays:Stop() end
	if ( IsValid( prop ) ) then prop:StopSound( LOOPS[ 1 ] ) prop:Remove() end
	Reply( ply, "loops_end" )
end
function STEPS.bot( ply )
	bot = player.CreateNextBot( "pbs_voice_test" )
	Reply( ply, "bot", Vector( IsValid( bot ) and bot:EntIndex() or 0, 0, 0 ) )
end
function STEPS.bot_open( ply )
	local pos = ply:GetPos() + Angle( 0, ply:EyeAngles().y, 0 ):Forward() * 200
	bot:SetPos( pos )
	Reply( ply, "bot_open", pos )
end
function STEPS.bot_wall( ply )
	local pos = BehindWall( ply )
	if ( pos ) then bot:SetPos( pos ) end
	Write( { kind = "bot_wall", placed = pos != nil, distance = pos and math.Round( pos:Distance( ply:GetPos() ) ) } )
	Reply( ply, "bot_wall", pos )
end
function STEPS.bot_kick( ply )
	if ( IsValid( bot ) ) then bot:Kick( "test done" ) end
	Reply( ply, "bot_kick" )
end
function STEPS.gmissiles( ply )
	local at = ply:EyePos() + Vector( 2500, 1500, 300 )
	if ( util.NetworkStringToID( "GMissiles_Nuclear_Detonation" ) == 0 ) then Reply( ply, "gmissiles" ) return end
	net.Start( "GMissiles_Nuclear_Detonation" )
		net.WriteString( "ambient/explosions/explode_1.wav" )
		net.WriteFloat( 1 ) net.WriteFloat( 1 ) net.WriteFloat( 0.1 )
		net.WriteVector( at )
		net.WriteString( "" )
	net.Send( ply )
	Reply( ply, "gmissiles", at )
end
function STEPS.nuke( ply )
	local nuke = ents.Create( "sent_nuke" )
	if ( !IsValid( nuke ) ) then Reply( ply, "nuke" ) return end
	local at = ply:GetPos() + Vector( -3000, 1500, 60 )
	nuke:SetPos( at )
	nuke:SetVar( "owner", ply )
	nuke:Spawn()
	nuke:Activate()
	Reply( ply, "nuke", at )
end

net.Receive( "pbs_beta14", function( _, ply )
	local step = net.ReadString()
	ply:GodEnable()
	if ( step == "loops" ) then for i = 1, 4 do LOOPS[ i ] = net.ReadString() end end
	if ( STEPS[ step ] ) then
		local ok, err = pcall( STEPS[ step ], ply )
		if ( !ok ) then Write( { kind = "error", step = step, error = tostring( err ) } ) Reply( ply, step ) end
	end
end )
