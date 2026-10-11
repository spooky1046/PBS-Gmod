-- M3 acceptance test, client side. Runs only when data/pbs_test/m3.json exists.
-- Follows the server's phases: presses attack for predicted shots, flips the A/B switch,
-- samples lip-sync flexes, and writes its relay and engine statistics at every phase.

local CONFIG = "pbs_test/m3.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "CL"
	rec.t = SysTime()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/m3_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS M3] ", util.TableToJSON( rec ) )
end

local attackUntil = 0
hook.Add( "CreateMove", "pbs_m3_attack", function( cmd )
	if ( SysTime() < attackUntil ) then cmd:SetButtons( bit.bor( cmd:GetButtons(), IN_ATTACK ) ) end
end )

-- Per-weapon trace: which sound names played locally, came from the server, or were dropped.
local weapon
local function TraceSound( what, name, entIndex )
	if ( !weapon ) then return end
	weapon[ what ] = weapon[ what ] or {}
	weapon[ what ][ name ] = ( weapon[ what ][ name ] or 0 ) + 1
end

local watch
local MOUTH_PARTS = { "jaw", "mouth", "lip", "pucker", "funnel", "stretch", "corner", "part", "bite", "presser", "tightener", "chin" }
local function MOUTH( name )
	for _, p in ipairs( MOUTH_PARTS ) do if ( string.find( name, p, 1, true ) ) then return true end end
	return false
end
hook.Add( "Think", "pbs_m3_flex", function()
	if ( !watch ) then return end
	local ent = Entity( watch.index )
	if ( IsValid( ent ) ) then
		for f = 0, ent:GetFlexNum() - 1 do
			local v = ent:GetFlexWeight( f )
			watch.min[ f ] = math.min( watch.min[ f ] or v, v )
			watch.max[ f ] = math.max( watch.max[ f ] or v, v )
		end
		watch.samples = watch.samples + 1
	end
	if ( SysTime() > watch.stop or !IsValid( ent ) ) then
		-- All flexes, and the mouth ones on their own (blinks and brows move without speech).
		local moving, range, mouthMoving, mouthRange = 0, 0, 0, 0
		for f, mx in pairs( watch.max ) do
			local r = mx - watch.min[ f ]
			if ( r > 0.05 ) then moving = moving + 1 end
			range = math.max( range, r )
			local name = IsValid( ent ) and string.lower( ent:GetFlexName( f ) or "" ) or ""
			if ( MOUTH( name ) ) then
				if ( r > 0.05 ) then mouthMoving = mouthMoving + 1 end
				mouthRange = math.max( mouthRange, r )
			end
		end
		Write( { phase = "flex", label = watch.label, samples = watch.samples, moving = moving, range = range,
			mouthMoving = mouthMoving, mouthRange = mouthRange, model = IsValid( ent ) and ent:GetModel() or "" } )
		watch = nil
	end
end )

net.Receive( "pbs_m3", function()
	local cmd, a, b, label = net.ReadString(), net.ReadString(), net.ReadFloat(), net.ReadString()
	if ( cmd == "phase" ) then
		local engine = PBS.module and PBS.module.Stats() or {}
		Write( { phase = a, relay = table.Copy( PBS.Relay.stats ), voices = engine.activeVoices, refused = engine.rejectedVoices,
			dropped = engine.droppedCommands, late = engine.lateBlocks, stolen = engine.stolenVoices, soundMB = ( engine.soundMemoryBytes or 0 ) / 1e6, maxMs = engine.maxBlockMs, limiterDb = engine.limiterReductionDb,
			ready = PBS.Engine.Ready(), vanilla = PBS.Engine.UseVanilla() } )
	elseif ( cmd == "attack" ) then
		attackUntil = SysTime() + b
	elseif ( cmd == "ab" ) then
		RunConsoleCommand( "pbs_ab", a )
	elseif ( cmd == "weapon" ) then
		weapon = { class = a }
		PBS.Relay.trace = TraceSound
	elseif ( cmd == "weapon_end" ) then
		if ( weapon ) then
			weapon.phase = "weapon"
			Write( weapon )
		end
		weapon = nil
		PBS.Relay.trace = nil
	elseif ( cmd == "flex" ) then
		watch = { index = tonumber( a ), stop = SysTime() + b, label = label, samples = 0, min = {}, max = {} }
	end
end )
