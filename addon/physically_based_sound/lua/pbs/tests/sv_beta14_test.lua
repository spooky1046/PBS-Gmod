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

local LOOPS = {}   -- four that loop, picked by the client, and one that starts while it compares
local prop, bot, stays, stops

-- Voices come from the player there (as proximity voice addons have it), while the test runs.
hook.Add( "PlayerCanHearPlayersVoice", "pbs_beta14_test", function( _, talker ) if ( talker == bot and IsValid( bot ) ) then return true, true end end )

local leftToGame = {}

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
	prop:EmitSound( LOOPS[ 5 ], 75, 100, 0.8, CHAN_AUTO )
	Reply( ply, "while_comparing" )
end
function STEPS.which( ply ) Reply( ply, "which", Vector( IsValid( prop ) and prop:EntIndex() or 0, 0, 0 ) ) end
function STEPS.motor_off( ply )
	prop:EmitSound( "buttons/button9.wav", 75, 100, 0.5, CHAN_BODY )
	Reply( ply, "motor_off" )
end
function STEPS.body_loop( ply )
	prop:EmitSound( LOOPS[ 2 ], 75, 100, 0.8, CHAN_BODY )
	Reply( ply, "body_loop" )
end
-- A patch faded out: a second and a half later, how many of its changes went to the game.
function STEPS.fade( ply )
	-- What PBS leaves to the game of the loops' changes of volume, by name: ULib runs this hook after PBS's,
	-- and only when PBS had no answer. (Added here and not above: ULib loads after this file.)
	leftToGame = {}
	hook.Add( "EntityEmitSound", "pbs_beta14_left", function( data )
		if ( !PBS.Capture.reemitting and PBS.Rules.IsChange( data.Flags or 0 ) ) then leftToGame[ data.SoundName ] = ( leftToGame[ data.SoundName ] or 0 ) + 1 end
	end, HOOK_MONITOR_LOW )
	stays:FadeOut( 1 )
	timer.Simple( 1.5, function() hook.Remove( "EntityEmitSound", "pbs_beta14_left" ) Reply( ply, "fade", Vector( leftToGame[ LOOPS[ 3 ] ] or 0, HOOK_MONITOR_LOW and 1 or 0, 0 ) ) end )
end
function STEPS.loops_end( ply )
	if ( stays ) then stays:Stop() end
	if ( IsValid( prop ) ) then prop:StopSound( LOOPS[ 1 ] ) prop:StopSound( LOOPS[ 5 ] ) prop:Remove() end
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
	bot:SetPos( net.ReadVector() )
	Reply( ply, "bot_wall", bot:GetPos() )
end
-- Another proximity voice addon sets every volume itself while it is on: off, and on again after.
local proximity
function STEPS.proximity_off( ply )
	local cvar = GetConVar( "proximity_enabled" )
	if ( cvar and cvar:GetBool() ) then proximity = cvar:GetString() RunConsoleCommand( "proximity_enabled", "0" ) end
	Reply( ply, "proximity_off" )
end
function STEPS.proximity_back( ply )
	if ( proximity ) then RunConsoleCommand( "proximity_enabled", proximity ) end
	Reply( ply, "proximity_back" )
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
	if ( step == "loops" ) then for i = 1, 5 do LOOPS[ i ] = net.ReadString() end end
	if ( STEPS[ step ] ) then
		local ok, err = pcall( STEPS[ step ], ply )
		if ( !ok ) then Write( { kind = "error", step = step, error = tostring( err ) } ) Reply( ply, step ) end
	end
end )
