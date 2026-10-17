-- Performance test, server side (see cl_perf_test.lua): a busy scene that keeps going (props
-- shoved around so they keep colliding, NPCs walking), and how long PBS's own server hooks take.
-- Runs only when data/pbs_test/perf.json exists.

if ( !file.Exists( "pbs_test/perf.json", "DATA" ) ) then return end

local perfConfig = util.JSONToTable( file.Read( "pbs_test/perf.json", "DATA" ) or "" ) or {}
if ( isstring( perfConfig.map ) and perfConfig.map != "" and perfConfig.map != game.GetMap() ) then return end

util.AddNetworkString( "pbs_perf" )

-- Time every PBS hook on the server (wrapped once the hooks exist).
local spent = {}
local function WrapHooks()
	for event, list in pairs( hook.GetTable() ) do
		for id, fn in pairs( list ) do
			local name = tostring( id )
			if ( isfunction( fn ) and string.find( name, "^pbs" ) and !string.find( name, "perf" ) ) then
				local key = event .. "/" .. name
				spent[ key ] = { seconds = 0, calls = 0 }
				-- Keep ULib's priority (PBS's capture hooks run early to take sounds over).
				local priority
				if ( hook.GetULibTable ) then
					for prio, ids in pairs( hook.GetULibTable()[ event ] or {} ) do
						if ( istable( ids ) and ids[ id ] ) then priority = prio end
					end
				end
				hook.Add( event, id, function( ... )
					local t0 = SysTime()
					local a, b, c, d = fn( ... )
					local s = spent[ key ]
					s.seconds, s.calls = s.seconds + SysTime() - t0, s.calls + 1
					return a, b, c, d
				end, priority )
			end
		end
	end
end

local props, npcs = {}, {}
local function Stress( ply )
	math.randomseed( 1 )   -- the same shoves every run
	local base = ply:GetPos() + Angle( 0, ply:EyeAngles().y, 0 ):Forward() * 400
	local models = { "models/props_junk/wood_crate001a.mdl", "models/props_c17/oildrum001.mdl", "models/props_junk/metal_paintcan001a.mdl", "models/props_c17/furniturechair001a.mdl" }
	for i = 0, 59 do
		local p = ents.Create( "prop_physics" )
		p:SetModel( models[ i % #models + 1 ] )
		p:SetPos( base + Vector( ( i % 10 ) * 40 - 200, math.floor( i / 10 ) % 5 * 40 - 100, 40 + math.floor( i / 50 ) * 60 + 0 ) )
		p:Spawn()
		props[ #props + 1 ] = p
	end
	for i = 1, 8 do
		local n = ents.Create( "npc_citizen" )
		n:SetPos( base + Vector( i * 60 - 240, 300, 10 ) )
		n:Spawn()
		npcs[ #npcs + 1 ] = n
	end
end

-- Keep things moving: shove a few props every tick, send the NPCs somewhere now and then.
local nextWalk = 0
hook.Add( "Tick", "pbs_perf_test", function()
	if ( #props == 0 ) then return end
	for _ = 1, 2 do
		local p = props[ math.random( #props ) ]
		local phys = IsValid( p ) and p:GetPhysicsObject()
		if ( IsValid( phys ) ) then phys:ApplyForceCenter( VectorRand() * phys:GetMass() * 400 + Vector( 0, 0, phys:GetMass() * 300 ) ) end
	end
	if ( CurTime() > nextWalk ) then
		nextWalk = CurTime() + 3
		for _, n in ipairs( npcs ) do
			if ( IsValid( n ) ) then
				n:SetLastPosition( n:GetPos() + Vector( math.random( -400, 400 ), math.random( -400, 400 ), 0 ) )
				n:SetSchedule( SCHED_FORCED_GO_RUN )
			end
		end
	end
end )

net.Receive( "pbs_perf", function( _, ply )
	local what = net.ReadString()
	if ( what == "stress" ) then
		ply:GodEnable()
		Stress( ply )
		WrapHooks()
	elseif ( what == "reset" ) then
		for _, s in pairs( spent ) do s.seconds, s.calls = 0, 0 end
	elseif ( what == "report" ) then
		local out = {}
		for key, s in pairs( spent ) do
			if ( s.calls > 0 ) then out[ #out + 1 ] = { hook = key, ms = math.Round( s.seconds * 1000, 2 ), calls = s.calls } end
		end
		table.sort( out, function( a, b ) return a.ms > b.ms end )
		net.Start( "pbs_perf" ) net.WriteString( util.TableToJSON( out ) ) net.Send( ply )
	end
end )
