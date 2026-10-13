-- Round 8 checks, client side (see sv_round8_test.lua). Runs only when data/pbs_test/round8.json
-- exists: which bullet sounds PBS plays and where; the voice volume the EPVC adapter sets for a
-- bot in the open and behind a wall; and where your own gun's sounds are placed.

local CONFIG = "pbs_test/round8.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/round8_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS ROUND8] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local replies = {}
net.Receive( "pbs_round8", function() local what = net.ReadString() replies[ what ] = net.ReadUInt( 16 ) end )
local function Ask( what, timeout )
	replies[ what ] = nil
	net.Start( "pbs_round8" ) net.WriteString( what ) net.SendToServer()
	local stop = SysTime() + ( timeout or 20 )
	while ( SysTime() < stop and replies[ what ] == nil ) do Wait( 0.1 ) end
	return replies[ what ]
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 2 )

	-- Bullets.
	local plays = {}
	local modulePlay, enginePlay = PBS.module.Play, PBS.Engine.Play
	PBS.module.Play = function( id, x, y, z, ... )
		local eye = EyePos()
		plays[ #plays + 1 ] = { what = "module", id = id, dist = math.Round( Vector( x, y, z ):Distance( eye ) ) }
		return modulePlay( id, x, y, z, ... )
	end
	PBS.Engine.Play = function( name, pos, vel, opts )
		if ( string.find( string.lower( name ), "nearmiss", 1, true ) ) then plays[ #plays + 1 ] = { what = "whizz", name = name, dist = pos and math.Round( pos:Distance( EyePos() ) ) } end
		return enginePlay( name, pos, vel, opts )
	end
	replies.fired = nil
	net.Start( "pbs_round8" ) net.WriteString( "bullets" ) net.SendToServer()
	local stop = SysTime() + 10
	while ( SysTime() < stop and replies.fired == nil ) do Wait( 0.1 ) end
	PBS.module.Play, PBS.Engine.Play = modulePlay, enginePlay
	local crackId = PBS.module.MadeSound and PBS.module.MadeSound( "crack" ) or -1
	local cracks, whizzes = 0, 0
	for _, p in ipairs( plays ) do
		if ( p.what == "module" and p.id == crackId ) then cracks = cracks + 1 elseif ( p.what == "whizz" ) then whizzes = whizzes + 1 end
	end
	Write( { kind = "bullets", fired = replies.fired, cracks = cracks, whizzes = whizzes, plays = plays } )

	-- Voice chat (EPVC adapter).
	local idx = Ask( "bot" )
	Wait( 1 )
	local bot = idx and Entity( idx )
	if ( IsValid( bot ) and bot:IsPlayer() ) then
		local function Volume()
			bot:SetVoiceVolumeScale( 1 )   -- what EPVC would call; the adapter decides
			return math.Round( bot:GetVoiceVolumeScale(), 3 ), math.Round( PBS.Compat.VoiceFactor and PBS.Compat.VoiceFactor( bot ) or -1, 3 )
		end
		Ask( "bot_open" )
		Wait( 1 )
		local openVol, openF = Volume()
		Ask( "bot_wall" )
		Wait( 1 )
		local wallVol, wallF = Volume()
		Write( { kind = "voice", epvc = GetConVar( "proximity_radius" ) != nil, wrapped = PBS.Compat.epvcWrapped == true, open = openVol, openFactor = openF, wall = wallVol, wallFactor = wallF } )
		Ask( "bot_kick" )
	else
		Write( { kind = "voice", bot = false } )
	end

	-- Your own gun's sounds: attached to you, not placed at your eyes.
	local wep = LocalPlayer():GetActiveWeapon()
	local pos, attached = PBS.Engine.SourcePosition( wep, nil, CHAN_WEAPON )
	Write( { kind = "own_gun", weapon = IsValid( wep ) and wep:GetClass() or "none", attached = attached == true } )

	Write( { kind = "done" } )
	file.Write( "pbs_test/round8_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_round8_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_round8_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/round8_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
