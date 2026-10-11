-- Scripted scenarios for the audit. Each one triggers a specific sound route so the logs
-- can say which routes the hooks and wrappers see. Scenarios run in a coroutine so they
-- can wait without blocking the game.
--
-- Run one:   pbs_audit_scenario <name>
-- Run a list: write data/pbs_audit/autorun.json (see tools/audit/run-audit.ps1).

local Mark = PBSA.Mark
local Write = PBSA.Write

local spawned = {}
local current

local function Wait( seconds )
	current.wake = SysTime() + seconds
	coroutine.yield()
end

local function Host()
	return player.GetHumans()[ 1 ]
end

-- A point on the ground roughly `dist` units in front of the host, turned by `yaw` degrees,
-- pulled back from any wall in the way.
local function Spot( dist, yaw )
	local ply = Host()
	local eye = ply:EyePos()
	local dir = Angle( 0, ply:EyeAngles().y + ( yaw or 0 ), 0 ):Forward()
	local tr = util.TraceLine( { start = eye, endpos = eye + dir * dist, mask = MASK_SOLID_BRUSHONLY } )
	local point = tr.HitPos - dir * math.min( 40, tr.Fraction * dist )
	local down = util.TraceLine( { start = point, endpos = point - Vector( 0, 0, 4000 ), mask = MASK_SOLID_BRUSHONLY } )
	return down.HitPos + Vector( 0, 0, 8 )
end

local function Spawn( class, pos, model, keys, frozen )
	local ent = ents.Create( class )
	if ( !IsValid( ent ) ) then return NULL end
	ent:SetPos( pos )
	if ( model ) then ent:SetModel( model ) end
	for k, v in pairs( keys or {} ) do ent:SetKeyValue( k, v ) end
	ent:Spawn()
	ent:Activate()
	if ( frozen ) then
		local phys = ent:GetPhysicsObject()
		if ( IsValid( phys ) ) then phys:EnableMotion( false ) end
	end
	spawned[ #spawned + 1 ] = ent
	return ent
end

local function Cleanup()
	for _, ent in ipairs( spawned ) do
		if ( IsValid( ent ) ) then ent:Remove() end
	end
	spawned = {}
end

local function FaceHost( npc )
	local ply = Host()
	local ang = ( ply:GetPos() - npc:GetPos() ):Angle()
	npc:SetAngles( Angle( 0, ang.y, 0 ) )
end

local BARREL = "models/props_c17/oildrum001.mdl"
local CRATE = "models/props_junk/wood_crate001a.mdl"
local CAN = "models/props_junk/metal_paintcan001a.mdl"
local EXPLOSIVE_BARREL = "models/props_c17/oildrum001_explosive.mdl"
local LOOP_WAV = "vehicles/v8/v8_idle_loop1.wav"

--
-- Weapon list for the weapon scenarios: a few weapons per installed base, plus HL2's own.
--
local WEAPON_BASES = {
	{ name = "arc9", base = "arc9_base" },
	{ name = "arccw", base = "arccw_base" },
	{ name = "mwbase", base = "mg_base" },
	{ name = "m9k", base = "bobs_gun_base" },
	{ name = "m9k_shotty", base = "bobs_shotty_base" },
	{ name = "m9k_scoped", base = "bobs_scoped_base" },
	{ name = "tfa", base = "tfa_gun_base" },
}
local HL2_WEAPONS = { "weapon_pistol", "weapon_smg1", "weapon_ar2", "weapon_shotgun", "weapon_357" }

function PBSA.WeaponList( perBase )
	perBase = perBase or 3
	local list = {}
	for _, class in ipairs( HL2_WEAPONS ) do list[ #list + 1 ] = { class = class, base = "hl2" } end

	local all = weapons.GetList()
	table.SortByMember( all, "ClassName", true )
	for _, family in ipairs( WEAPON_BASES ) do
		local n = 0
		for _, swep in ipairs( all ) do
			local class = swep.ClassName
			if ( n < perBase and class and class != family.base and swep.Spawnable and weapons.IsBasedOn( class, family.base ) ) then
				list[ #list + 1 ] = { class = class, base = family.name }
				n = n + 1
			end
		end
	end
	return list
end

local function Arm( ply, class )
	ply:StripWeapons()
	local wep = ply:Give( class )
	if ( !IsValid( wep ) ) then return NULL end
	ply:SelectWeapon( class )
	local ammo = wep:GetPrimaryAmmoType()
	if ( ammo and ammo >= 0 ) then ply:GiveAmmo( 500, ammo, true ) end
	return wep
end

-- Bots get their buttons set server-side.
local botDrive = {}
hook.Add( "StartCommand", "pbs_audit_bots", function( ply, cmd )
	local drive = botDrive[ ply ]
	if ( !drive ) then return end
	cmd:ClearMovement()
	cmd:ClearButtons()
	if ( drive.attack ) then cmd:SetButtons( IN_ATTACK ) end
	if ( drive.aim ) then cmd:SetViewAngles( ( drive.aim - ply:EyePos() ):Angle() ) end
end )

--
-- Scenarios.
--
local S = {}
PBSA.Scenarios = S

S.idle = function()
	Wait( 5 )
end

-- Lua sound calls: sound.Play, EmitSound(pos), soundscripts, channel replacement,
-- CHAN_STATIC overlap, level 0, explicit recipient filters, StopSound.
S.soundplay = function()
	local ply = Host()
	sound.Play( "buttons/button1.wav", Spot( 200, 0 ) ) Wait( 0.6 )
	EmitSound( "buttons/button3.wav", Spot( 200, 30 ), 0, CHAN_AUTO, 1, 75, 0, 100 ) Wait( 0.6 )

	local prop = Spawn( "prop_physics", Spot( 150, -30 ), BARREL, nil, true )
	prop:EmitSound( "Weapon_AR2.Single" ) Wait( 0.6 )

	Mark( "channel_replace" )
	prop:EmitSound( "weapons/smg1/smg1_fire1.wav", 85, 100, 1, CHAN_WEAPON ) Wait( 0.05 )
	prop:EmitSound( "weapons/ar2/fire1.wav", 85, 100, 1, CHAN_WEAPON ) Wait( 0.6 )

	Mark( "chan_static_overlap" )
	prop:EmitSound( "ambient/alarms/klaxon1.wav", 75, 100, 1, CHAN_STATIC ) Wait( 0.1 )
	prop:EmitSound( "ambient/alarms/klaxon1.wav", 75, 100, 1, CHAN_STATIC ) Wait( 0.6 )
	prop:StopSound( "ambient/alarms/klaxon1.wav" ) Wait( 0.3 )

	Mark( "level0" )
	EmitSound( "buttons/button9.wav", Spot( 300, 0 ), 0, CHAN_AUTO, 1, 0 ) Wait( 0.6 )

	Mark( "filtered" )
	local filter = RecipientFilter()
	filter:AddPlayer( ply )
	EmitSound( "buttons/blip1.wav", Spot( 200, 0 ), 0, CHAN_AUTO, 1, 75, 0, 100, 0, filter ) Wait( 0.5 )
	ply:EmitSound( "buttons/blip2.wav", 75, 100, 1, CHAN_AUTO, 0, 0, filter ) Wait( 0.5 )
end

-- CreateSound / CSoundPatch lifecycle, a looping EmitSound, removal while playing.
S.csoundpatch = function()
	local a = Spawn( "prop_physics", Spot( 200, 20 ), BARREL, nil, true )
	local patch = CreateSound( a, LOOP_WAV )
	patch:Play() Wait( 1 )
	patch:ChangeVolume( 0.4, 1 ) Wait( 1.2 )
	patch:ChangePitch( 140, 1 ) Wait( 1.2 )
	patch:FadeOut( 1 ) Wait( 1.5 )
	patch:PlayEx( 1, 100 ) Wait( 1 )
	Mark( "remove_while_patch_playing" )
	a:Remove() Wait( 1 )

	local b = Spawn( "prop_physics", Spot( 200, -20 ), BARREL, nil, true )
	b:EmitSound( LOOP_WAV ) Wait( 1.5 )
	Mark( "remove_while_emit_loop_playing" )
	b:Remove() Wait( 1 )

	Mark( "index_reuse" )
	local c = Spawn( "prop_physics", Spot( 200, 0 ), BARREL, nil, true )
	local idx = c:EntIndex()
	c:EmitSound( LOOP_WAV ) Wait( 0.5 )
	c:Remove()
	local d = Spawn( "prop_physics", Spot( 200, 0 ), CAN, nil, true )
	Write( { k = "LC", what = "index_reuse", old = idx, new = d:EntIndex() } )
	d:EmitSound( "buttons/button1.wav" ) Wait( 1 )
end

-- NPC footsteps via the new EmitStepSound and via walking.
S.steps = function()
	local npc = Spawn( "npc_citizen", Spot( 150, 0 ) )
	FaceHost( npc ) Wait( 0.5 )
	for i = 1, 6 do npc:EmitStepSound( i % 2 == 0, 1 ) Wait( 0.3 ) end
	Mark( "npc_walk" )
	npc:SetLastPosition( Spot( 400, 40 ) )
	npc:SetSchedule( SCHED_FORCED_GO )
	Wait( 3 )
end

-- NPC speech: choreographed scenes (lip sync), sentences, EmitSentence.
S.speech = function()
	local ply = Host()
	local npc = Spawn( "npc_citizen", Spot( 120, 0 ) )
	FaceHost( npc ) Wait( 1 )

	Mark( "scene" )
	npc:PlayScene( "scenes/npc/male01/hi01.vcd" )
	PBSA.WatchFlex( ply, npc, 2.5, "scene_hi01" )
	Wait( 1 ) PBSA.Capture( ply, "speech_scene" ) Wait( 2 )

	Mark( "sentence" )
	local cop = Spawn( "npc_metropolice", Spot( 160, 25 ) )
	FaceHost( cop ) Wait( 0.5 )
	local idx = cop:PlaySentence( "METROPOLICE_PAIN", 0, 1 )
	Write( { k = "LC", what = "playsentence_result", idx = idx } )
	PBSA.WatchFlex( ply, cop, 2, "sentence" )
	Wait( 2 )

	Mark( "emitsentence" )
	EmitSentence( "METROPOLICE_PAIN0", cop:GetPos(), cop:EntIndex(), CHAN_VOICE, 1, 75, 0, 100 )
	Wait( 2 )
end

-- Combine and metrocops engaging the host: weapon fire and radio chatter from NPCs.
S.combine = function()
	local ply = Host()
	local god = ply:HasGodMode()
	ply:GodEnable()
	for i = 1, 2 do
		Spawn( "npc_metropolice", Spot( 450, -30 + i * 20 ), nil, { additionalequipment = "weapon_pistol" } )
		Spawn( "npc_combine_s", Spot( 550, -30 + i * 20 ), nil, { additionalequipment = "weapon_ar2" } )
	end
	Wait( 10 )
	if ( !god ) then ply:GodDisable() end
end

-- Physics impacts, a breaking crate and server-side (unpredicted) bullet impacts.
S.impacts = function()
	local ply = Host()
	for i, model in ipairs( { BARREL, CRATE, CAN } ) do
		Spawn( "prop_physics", Spot( 180, -30 + i * 20 ) + Vector( 0, 0, 120 ), model )
	end
	Wait( 2.5 )
	Mark( "break" )
	local crate = Spawn( "prop_physics", Spot( 160, 0 ), CRATE )
	crate:TakeDamage( 500, ply, ply ) Wait( 1.5 )
	Mark( "bullets_server" )
	ply:FireBullets( { Src = ply:EyePos(), Dir = ply:GetAimVector(), Num = 5, Damage = 0, Spread = Vector( 0.05, 0.05, 0 ) } )
	Wait( 1.5 )
end

-- Explosions through the engine entity, a Lua blast + effect, a barrel and a grenade.
S.explosions = function()
	local ply = Host()
	local god = ply:HasGodMode()
	ply:GodEnable()

	Mark( "env_explosion" )
	local boom = Spawn( "env_explosion", Spot( 400, 0 ), nil, { iMagnitude = "50" } )
	boom:Fire( "Explode" ) Wait( 1.5 )

	Mark( "lua_blast_effect" )
	local pos = Spot( 400, 25 )
	util.BlastDamage( game.GetWorld(), game.GetWorld(), pos, 100, 1 )
	local ed = EffectData()
	ed:SetOrigin( pos )
	util.Effect( "Explosion", ed, true, true ) Wait( 1.5 )

	Mark( "barrel" )
	local barrel = Spawn( "prop_physics", Spot( 400, -25 ), EXPLOSIVE_BARREL )
	barrel:TakeDamage( 200, ply, ply ) Wait( 1.5 )

	Mark( "grenade" )
	local nade = Spawn( "npc_grenade_frag", Spot( 400, 10 ) + Vector( 0, 0, 20 ) )
	nade:Fire( "SetTimer", "1" ) Wait( 2.5 )

	if ( !god ) then ply:GodDisable() end
end

-- A bot fires each weapon: server-originated player weapon sounds, as other players hear them.
S.weapons_bot = function()
	local list = PBSA.WeaponList( PBSA.config.perBase )
	local bot = player.CreateNextBot( "pbs_audit_bot" )
	if ( !IsValid( bot ) ) then Write( { k = "MT", what = "error", err = "bot_failed" } ) return end
	Wait( 1 )
	bot:SetPos( Spot( 250, 40 ) )
	botDrive[ bot ] = { attack = false, aim = Spot( 600, 40 ) + Vector( 0, 0, 40 ) }

	for _, w in ipairs( list ) do
		Mark( "bot_weapon", { class = w.class, base = w.base } )
		Arm( bot, w.class ) Wait( 1 )
		botDrive[ bot ].attack = true Wait( 1.2 )
		botDrive[ bot ].attack = false Wait( 0.5 )
	end

	botDrive[ bot ] = nil
	bot:Kick( "pbs audit done" )
end

-- The host fires each weapon with real (client-predicted) input.
S.weapons_local = function()
	local ply = Host()
	local list = PBSA.WeaponList( PBSA.config.perBase )
	local god = ply:HasGodMode()
	ply:GodEnable()

	for _, w in ipairs( list ) do
		Mark( "local_weapon", { class = w.class, base = w.base } )
		Arm( ply, w.class ) Wait( 1.2 )
		PBSA.Drive( ply, true, false, 1.2 ) Wait( 1.8 )
	end

	ply:StripWeapons()
	ply:Give( "weapon_physgun" )
	ply:Give( "gmod_tool" )
	if ( !god ) then ply:GodDisable() end
end

-- The host walks forward: predicted player footsteps.
S.footsteps = function()
	PBSA.Drive( Host(), false, true, 3 )
	Wait( 3.5 )
end

-- Dense NPC battle plus overlapping explosions, for the network estimate.
S.stress = function()
	local ply = Host()
	local god = ply:HasGodMode()
	ply:GodEnable()
	local duration = PBSA.config.stressSeconds or 30
	local count = PBSA.config.stressNpcs or 8
	local interval = PBSA.config.stressExplosionInterval or 0.5

	local rebels, combine = {}, {}
	for i = 1, count do
		rebels[ i ] = Spawn( "npc_citizen", Spot( 300, -60 + i * 15 ), nil, { citizentype = "3", additionalequipment = "weapon_smg1" } )
		combine[ i ] = Spawn( "npc_combine_s", Spot( 900, -60 + i * 15 ), nil, { additionalequipment = "weapon_ar2" } )
	end
	for _, r in ipairs( rebels ) do
		for _, c in ipairs( combine ) do
			if ( IsValid( r ) and IsValid( c ) ) then
				r:AddEntityRelationship( c, D_HT, 99 )
				c:AddEntityRelationship( r, D_HT, 99 )
			end
		end
	end

	local stop = SysTime() + duration
	while ( SysTime() < stop ) do
		local boom = Spawn( "env_explosion", Spot( math.random( 300, 900 ), math.random( -40, 40 ) ), nil, { iMagnitude = "40" } )
		boom:Fire( "Explode" )
		Wait( interval )
	end

	if ( !god ) then ply:GodDisable() end
end

-- Change map and keep going (the runner resumes from its saved state).
S.maptransition = function()
	local target = game.GetMap() == "gm_construct" and "gm_flatgrass" or "gm_construct"
	Mark( "changelevel", { to = target } )
	PBSA.Flush()
	game.ConsoleCommand( "changelevel " .. target .. "\n" )
	Wait( 30 )
end

--
-- Runner.
--
local STATE_FILE = "pbs_audit/" .. PBSA.session .. "_state.json"

local function SaveState( index )
	file.Write( STATE_FILE, util.TableToJSON( { next = index } ) )
end

local function RunList( names, startIndex )
	current = { wake = 0 }
	current.co = coroutine.create( function()
		for i = startIndex or 1, #names do
			local name = names[ i ]
			local fn = S[ name ]
			SaveState( i + 1 )
			if ( fn ) then
				Mark( "scenario_start", { name = name } )
				local ok, err = pcall( fn )
				if ( !ok ) then Write( { k = "MT", what = "error", scenario = name, err = tostring( err ) } ) end
				Cleanup()
				Mark( "scenario_end", { name = name } )
				Wait( 1 )
			else
				Write( { k = "MT", what = "error", scenario = name, err = "unknown scenario" } )
			end
		end

		Mark( "all_done" )
		PBSA.Flush()
		file.Write( "pbs_audit/" .. PBSA.session .. "_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
		if ( PBSA.config.quit ) then
			Wait( 2 )
			engine.CloseServer()
		end
	end )
end

hook.Add( "Think", "pbs_audit_runner", function()
	if ( !current or !current.co or SysTime() < current.wake ) then return end
	if ( coroutine.status( current.co ) == "dead" ) then current = nil return end
	local ok, err = coroutine.resume( current.co )
	if ( !ok ) then
		Write( { k = "MT", what = "error", err = tostring( err ) } )
		Cleanup()
		current = nil
	end
end )

concommand.Add( "pbs_audit_scenario", function( ply, _, args )
	if ( !PBSA.IsHost( ply ) ) then return end
	if ( current ) then print( "[pbs_audit] a scenario is already running" ) return end
	RunList( args )
end )

concommand.Add( "pbs_audit_list", function( ply )
	if ( !PBSA.IsHost( ply ) ) then return end
	local names = table.GetKeys( S )
	table.sort( names )
	print( "[pbs_audit] scenarios: " .. table.concat( names, ", " ) )
end )

-- Automatic run from autorun.json, resuming after a map change.
hook.Add( "InitPostEntity", "pbs_audit_autorun", function()
	local names = PBSA.config.scenarios
	if ( !istable( names ) or #names == 0 ) then return end
	if ( file.Exists( "pbs_audit/" .. PBSA.session .. "_done.txt", "DATA" ) ) then return end

	local state = util.JSONToTable( file.Read( STATE_FILE, "DATA" ) or "" ) or {}
	local startIndex = state.next or 1
	local delay = PBSA.config.delay or 10

	-- Wait for the host to be in game, then give the client time to settle.
	timer.Create( "pbs_audit_autorun", 1, 0, function()
		local ply = Host()
		if ( !IsValid( ply ) or !ply:Alive() ) then return end
		timer.Remove( "pbs_audit_autorun" )
		timer.Simple( delay, function() RunList( names, startIndex ) end )
	end )
end )
