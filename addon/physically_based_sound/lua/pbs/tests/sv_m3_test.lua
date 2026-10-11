-- M3 acceptance test, server side. Runs only when data/pbs_test/m3.json exists.
-- Phases: host weapons (client-predicted), bot weapons (server), Combine fight, 100 loop
-- start/stop cycles with 20% of relay events dropped, NPC battle stress, the A/B switch,
-- and the lip-sync experiment for the NPC speech decision. Each phase ends with both the
-- server and the client writing their relay statistics to data/pbs_test/m3_results.txt.

local CONFIG = "pbs_test/m3.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

util.AddNetworkString( "pbs_m3" )

local function Write( rec )
	rec.realm = "SV"
	rec.t = SysTime()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/m3_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS M3] ", util.TableToJSON( rec ) )
end

local function Host() return player.GetHumans()[ 1 ] end

local function ToClient( cmd, a, b, label )
	net.Start( "pbs_m3" )
		net.WriteString( cmd )
		net.WriteString( tostring( a or "" ) )
		net.WriteFloat( b or 0 )
		net.WriteString( label or cmd )
	net.Send( Host() )
end

local function Spot( dist, yaw )
	local ply = Host()
	local eye = ply:EyePos()
	local dir = Angle( 0, ply:EyeAngles().y + ( yaw or 0 ), 0 ):Forward()
	local tr = util.TraceLine( { start = eye, endpos = eye + dir * dist, mask = MASK_SOLID_BRUSHONLY } )
	local p = tr.HitPos - dir * math.min( 40, tr.Fraction * dist )
	local down = util.TraceLine( { start = p, endpos = p - Vector( 0, 0, 4000 ), mask = MASK_SOLID_BRUSHONLY } )
	return down.HitPos + Vector( 0, 0, 8 )
end

local spawned = {}
local function Spawn( class, pos, model, keys )
	local ent = ents.Create( class )
	if ( !IsValid( ent ) ) then return NULL end
	ent:SetPos( pos )
	if ( model ) then ent:SetModel( model ) end
	for k, v in pairs( keys or {} ) do ent:SetKeyValue( k, v ) end
	ent:Spawn()
	ent:Activate()
	spawned[ #spawned + 1 ] = ent
	return ent
end
local function Cleanup()
	for _, e in ipairs( spawned ) do if ( IsValid( e ) ) then e:Remove() end end
	spawned = {}
end

local function Weapons( perBase )
	local list = { "weapon_pistol", "weapon_smg1", "weapon_ar2", "weapon_shotgun" }
	local all = weapons.GetList()
	table.SortByMember( all, "ClassName", true )
	for _, base in ipairs( { "arccw_base", "mg_base", "bobs_gun_base", "arc9_base", "tfa_gun_base" } ) do
		local n = 0
		for _, swep in ipairs( all ) do
			if ( n < perBase and swep.ClassName and swep.ClassName != base and swep.Spawnable and weapons.IsBasedOn( swep.ClassName, base ) ) then
				list[ #list + 1 ] = swep.ClassName
				n = n + 1
			end
		end
	end
	return list
end

local function Arm( ply, class )
	ply:StripWeapons()
	local wep = ply:Give( class )
	if ( !IsValid( wep ) ) then return end
	ply:SelectWeapon( class )
	local ammo = wep:GetPrimaryAmmoType()
	if ( ammo and ammo >= 0 ) then ply:GiveAmmo( 500, ammo, true ) end
end

local botDrive = {}
hook.Add( "StartCommand", "pbs_m3_bots", function( ply, cmd )
	local d = botDrive[ ply ]
	if ( !d ) then return end
	cmd:ClearMovement()
	cmd:ClearButtons()
	if ( d.attack ) then cmd:SetButtons( IN_ATTACK ) end
	if ( d.aim ) then cmd:SetViewAngles( ( d.aim - ply:EyePos() ):Angle() ) end
end )


local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end

local function Phase( name )
	Write( { phase = name, stats = table.Copy( PBS.RelayStats or {} ) } )
	ToClient( "phase", name )
	Wait( 1 )
end

local function Run()
	local ply = Host()
	ply:GodEnable()
	Wait( 2 )
	Phase( "start" )
	local only = config.only

	local bot
	if ( only != "lipsync" ) then
		-- 1. Host weapons: client-predicted shots.
		for _, class in ipairs( Weapons( config.perBase or 2 ) ) do
			Arm( ply, class ) Wait( 1.2 )
			ToClient( "weapon", class )
			ToClient( "attack", "", 1.2 ) Wait( 1.8 )
			ToClient( "weapon_end" )
		end
		ply:StripWeapons()
		Phase( "weapons_host" )

		-- 2. Bot weapons: server-originated player weapon sounds.
		bot = player.CreateNextBot( "pbs_m3_bot" )
		Wait( 1 )
		if ( IsValid( bot ) ) then
			bot:SetPos( Spot( 300, 40 ) )
			botDrive[ bot ] = { aim = Spot( 700, 40 ) + Vector( 0, 0, 40 ) }
			for _, class in ipairs( Weapons( config.perBase or 2 ) ) do
				Arm( bot, class ) Wait( 1 )
				botDrive[ bot ].attack = true Wait( 1.2 )
				botDrive[ bot ].attack = false Wait( 0.5 )
			end
			botDrive[ bot ] = nil
		end
		Phase( "weapons_bot" )

		-- 3. Combine and metrocops engaging the host.
		for i = 1, 2 do
			Spawn( "npc_metropolice", Spot( 450, -30 + i * 20 ), nil, { additionalequipment = "weapon_pistol" } )
			Spawn( "npc_combine_s", Spot( 550, -30 + i * 20 ), nil, { additionalequipment = "weapon_ar2" } )
		end
		Wait( 10 )
		Cleanup()
		Phase( "combine" )

		-- 4. Loops with lost events: 100 CSoundPatch start/stop cycles, 20% of relay events dropped.
		RunConsoleCommand( "pbs_relay_test_loss", tostring( config.loss or 0.2 ) )
		local prop = Spawn( "prop_physics", Spot( 200, 0 ), "models/props_c17/oildrum001.mdl" )
		local phys = prop:GetPhysicsObject()
		if ( IsValid( phys ) ) then phys:EnableMotion( false ) end
		for i = 1, config.loopCycles or 100 do
			local patch = CreateSound( prop, config.loopSound or "vehicles/v8/v8_idle_loop1.wav" )
			patch:Play()
			Wait( 0.15 )
			if ( i % 2 == 0 ) then patch:FadeOut( 0.1 ) else patch:Stop() end
			Wait( 0.05 )
		end
		RunConsoleCommand( "pbs_relay_test_loss", "0" )
		Wait( 6 )   -- the watchdog list goes out every 2 s
		Phase( "loops_loss" )
		Cleanup()

		-- 5. Stress: a dense NPC battle with explosions every 0.3 s.
		local rebels, combine = {}, {}
		local count = config.stressNpcs or 12
		for i = 1, count do
			rebels[ i ] = Spawn( "npc_citizen", Spot( 300, -60 + i * 10 ), nil, { citizentype = "3", additionalequipment = "weapon_smg1" } )
			combine[ i ] = Spawn( "npc_combine_s", Spot( 900, -60 + i * 10 ), nil, { additionalequipment = "weapon_ar2" } )
		end
		for _, r in ipairs( rebels ) do for _, c in ipairs( combine ) do
			if ( IsValid( r ) and IsValid( c ) ) then r:AddEntityRelationship( c, D_HT, 99 ) c:AddEntityRelationship( r, D_HT, 99 ) end
		end end
		local stop = SysTime() + ( config.stressSeconds or 20 )
		while ( SysTime() < stop ) do
			local boom = Spawn( "env_explosion", Spot( math.random( 300, 900 ), math.random( -40, 40 ) ), nil, { iMagnitude = "40" } )
			boom:Fire( "Explode" )
			Wait( 0.3 )
		end
		Cleanup()
		Phase( "stress" )

		-- 6. A/B: the client switches to vanilla; relayed sounds must come back as vanilla copies.
		ToClient( "ab", "1" ) Wait( 1 )
		local before = PBS.RelayStats.reemits
		if ( IsValid( bot ) ) then
			Arm( bot, "weapon_smg1" ) Wait( 1 )
			botDrive[ bot ] = { attack = true, aim = Spot( 700, 40 ) + Vector( 0, 0, 40 ) } Wait( 1.5 )
			botDrive[ bot ] = nil
		end
		Write( { phase = "ab_vanilla", reemitsDuring = PBS.RelayStats.reemits - before, ready = PBS.RelayReady( ply ) } )
		ToClient( "ab", "0" ) Wait( 1.5 )
		Phase( "ab_back" )
	end

	-- 7. Lip sync: the same line taken over by PBS (vanilla copy at -60 dB) and fully vanilla,
	-- alternating, three times each.
	local npc = Spawn( "npc_citizen", Spot( 120, 0 ), nil, { citizentype = "1" } )
	npc:SetAngles( Angle( 0, ( ply:GetPos() - npc:GetPos() ):Angle().y, 0 ) )
	Wait( 1.5 )
	local speechBefore = PBS.RelayStats.speech or 0
	for i = 1, config.lipsyncRounds or 3 do
		for _, take in ipairs( { "1", "0" } ) do
			RunConsoleCommand( "pbs_take_speech", take ) Wait( 0.3 )
			if ( IsValid( npc ) ) then npc:PlayScene( "scenes/npc/male01/hi01.vcd" ) end
			ToClient( "flex", npc:EntIndex(), 2.5, take == "1" and "flex_pbs" or "flex_vanilla" ) Wait( 3.5 )
		end
	end
	RunConsoleCommand( "pbs_take_speech", "1" )
	Write( { phase = "speech", speechTaken = ( PBS.RelayStats.speech or 0 ) - speechBefore, model = IsValid( npc ) and npc:GetModel() or "" } )
	Cleanup()
	Phase( "lipsync" )

	if ( IsValid( bot ) ) then bot:Kick( "done" ) end
	Phase( "done" )
	file.Write( "pbs_test/m3_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "Think", "pbs_m3_runner", function()
	if ( !co or SysTime() < wake ) then return end
	if ( coroutine.status( co ) == "dead" ) then co = nil return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then Write( { phase = "error", err = tostring( err ) } ) co = nil end
end )

hook.Add( "InitPostEntity", "pbs_m3_test", function()
	timer.Create( "pbs_m3_wait", 1, 0, function()
		local ply = Host()
		if ( !IsValid( ply ) or !ply:Alive() or !PBS.RelayReady( ply ) ) then return end
		timer.Remove( "pbs_m3_wait" )
		timer.Simple( config.delay or 5, function() co = coroutine.create( Run ) end )
	end )
end )
