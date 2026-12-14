-- Test drop 6 checks, client side. Runs only when data/pbs_test/drop6.json exists.
--  - The settings window opens with its five tabs, presets apply and are recognised.
--  - Reverb recorded into sound files: every weapon's sounds (your addons) and a few stock
--    sounds are decoded and their "baked reverb" reading is logged.
--  - Impact tone: what the module is asked to play for thrown props (mass, shelves, send).

local CONFIG = "pbs_test/drop6.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

local function Write( rec )
	rec.realm = "CL"
	rec.t = SysTime()
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/drop6_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS DROP6] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local function WaitFor( fn, timeout )
	local stop = SysTime() + timeout
	while ( SysTime() < stop ) do
		if ( fn() ) then return true end
		Wait( 0.1 )
	end
	return false
end

local replies = {}
net.Receive( "pbs_drop6", function()
	local what = net.ReadString()
	replies[ what ] = { net.ReadFloat(), net.ReadFloat() }
end )
local function Ask( what, reply, timeout )
	replies[ reply ] = nil
	net.Start( "pbs_drop6" ) net.WriteString( what ) net.SendToServer()
	WaitFor( function() return replies[ reply ] != nil end, timeout or 30 )
	return replies[ reply ]
end

local STOCK = {
	"weapons/smg1/smg1_fire1.wav", "weapons/ar2/fire1.wav", "weapons/shotgun/shotgun_fire6.wav", "weapons/357/357_fire2.wav",
	"weapons/pistol/pistol_fire2.wav", "ambient/explosions/explode_1.wav", "ambient/explosions/explode_4.wav",
	"physics/metal/metal_box_impact_hard1.wav", "physics/wood/wood_crate_impact_hard2.wav", "vo/npc/male01/hi01.wav",
	"vo/npc/male01/help01.wav", "weapons/explode3.wav", "ambient/levels/streetwar/city_battle1.wav",
}

local function Run()
	WaitFor( function() return PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" end, 240 )
	if ( config.only == "bench" ) then
		Wait( 3 )
		RunConsoleCommand( "pbs_benchmark" )
		Wait( 1 )
		WaitFor( function() return !PBS.Benchmark.running end, 150 )
		local found = file.Find( "pbs/benchmark_*.txt", "DATA" )
		table.sort( found )
		local latest = found[ #found ]
		Write( { kind = "bench", file = latest, content = latest and util.JSONToTable( file.Read( "pbs/" .. latest, "DATA" ) or "" ) } )
		Write( { kind = "done" } )
		file.Write( "pbs_test/drop6_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
		return
	end
	if ( config.only == "ring" ) then
		-- Ear ringing in another gamemode (plan A12, H-20).
		Wait( 2 )
		Ask( "ring", "rung" )
		Wait( 0.3 )
		local r1 = PBS.module.Stats().ring
		Write( { kind = "ring", gamemode = engine.ActiveGamemode(), right_after = r1 } )
		Write( { kind = "done" } )
		file.Write( "pbs_test/drop6_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
		return
	end

	if ( config.only != "water" ) then
	-- 1. Settings window.
	local f = PBS.Settings.Open()
	Wait( 0.5 )
	local tabs = 0
	for _, child in ipairs( f:GetChildren() ) do
		if ( child:GetClassName() == "Panel" and child.GetItems ) then tabs = #child:GetItems() end
	end
	if ( tabs == 0 ) then
		for _, child in ipairs( f:GetChildren() ) do if ( child.GetItems ) then tabs = #child:GetItems() end end
	end
	local before = PBS.Settings.CurrentPreset()
	PBS.Settings.ApplyPreset( "Light" )
	Wait( 0.3 )
	local low = PBS.Settings.CurrentPreset()
	PBS.Settings.ApplyPreset( before == "Custom" and "Detailed" or before )
	Wait( 0.3 )
	Write( { kind = "settings", open = IsValid( f ), tabs = tabs, presetBefore = before, afterLow = low, restored = PBS.Settings.CurrentPreset(),
		key = GetConVar( "pbs_menu_key" ):GetInt(), keyName = input.GetKeyName( GetConVar( "pbs_menu_key" ):GetInt() ) } )
	PBS.Settings.Toggle()
	Wait( 0.2 )
	Write( { kind = "settings_closed", closed = !IsValid( PBS.Settings.window ) } )

	-- 2. Reverb recorded into files.
	local waves = {}
	for _, w in ipairs( STOCK ) do waves[ w ] = "stock" end
	local classes = 0
	for _, wep in ipairs( weapons.GetList() ) do
		local class = wep.ClassName
		if ( class ) then
			classes = classes + 1
			for name in pairs( PBS.Sounds.WeaponSounds( class ) ) do
				for _, wave in ipairs( PBS.Sounds.Waves( name ) ) do
					if ( isstring( wave ) ) then waves[ ( PBS.Sounds.Parse( wave ) ) ] = class end
				end
			end
		end
		if ( table.Count( waves ) >= ( config.maxWaves or 600 ) ) then break end
	end
	for path in pairs( waves ) do PBS.Sounds.Get( path ) end
	WaitFor( function()
		for path in pairs( waves ) do
			local st = PBS.Sounds.Status( path )
			if ( st == "reading" or st == "queued" ) then PBS.Sounds.Get( path ) return false end
		end
		return true
	end, 120 )
	local hist, rows = { dry = 0, low = 0, mid = 0, wet = 0, failed = 0 }, {}
	for path, source in pairs( waves ) do
		local info = PBS.Engine.Info( path )
		if ( !info ) then
			hist.failed = hist.failed + 1
			if ( hist.failed <= 30 ) then
				local st, err = PBS.Sounds.Status( path )
				Write( { kind = "baked_failed", path = path, from = source, status = st, err = err } )
			end
		else
			local b = info.bakedReverb or 0
			if ( b == 0 ) then hist.dry = hist.dry + 1 elseif ( b < 0.3 ) then hist.low = hist.low + 1 elseif ( b < 0.6 ) then hist.mid = hist.mid + 1 else hist.wet = hist.wet + 1 end
			rows[ #rows + 1 ] = { path = path, from = source, baked = math.Round( b, 2 ), seconds = math.Round( info.seconds, 2 ), loops = info.loops }
		end
	end
	table.sort( rows, function( a, b ) return a.baked > b.baked end )
	Write( { kind = "baked_summary", weaponClasses = classes, files = table.Count( waves ), hist = hist } )
	for i, r in ipairs( rows ) do
		if ( i <= 60 or r.from == "stock" ) then r.kind = "baked" Write( r ) end
	end
	-- A sample of what reads dry, for listening checks.
	local dryShown = 0
	for _, r in ipairs( rows ) do
		if ( r.baked == 0 and r.seconds > 0.8 and dryShown < 25 ) then dryShown = dryShown + 1 r.kind = "baked_dry_long" Write( r ) end
	end

	-- 3. Impact tone.
	local play = PBS.module.Play
	PBS.module.Play = function( ... )
		local a = { ... }
		if ( a[ 14 ] and ( a[ 14 ] != 0 or a[ 15 ] != 0 or a[ 16 ] != 1 ) ) then
			Write( { kind = "tone", volume = a[ 8 ], level = a[ 10 ], lowDb = a[ 14 ], highDb = a[ 15 ], send = a[ 16 ] } )
		end
		return play( ... )
	end
	Ask( "throw", "thrown" )
	PBS.module.Play = play

	-- 4. Ear ringing, through the gamemode's explosion function.
	Ask( "ring", "rung" )
	Wait( 0.3 )
	local r1 = PBS.module.Stats().ring
	Wait( 3 )
	local r2 = PBS.module.Stats().ring
	Write( { kind = "ring", right_after = r1, after_3s = r2 } )

	end   -- config.only

	-- 5. Under water, and what the game plays there itself (its underwater ambience loop).
	local traced = {}
	PBS.Relay.trace = function( what, name ) if ( string.find( string.lower( name or "" ), "water", 1, true ) ) then traced[ #traced + 1 ] = what .. " " .. name end end
	local w = Ask( "water", "water", 60 )
	if ( w and w[ 1 ] == 1 ) then
		Wait( 1.5 )
		Write( { kind = "water", gameSaysUnder = LocalPlayer():WaterLevel() == 3, eyeContents = bit.band( util.PointContents( EyePos() ), CONTENTS_WATER ) != 0, pbsSaysUnder = PBS.module.Stats().listenerInWater } )
		Ask( "dry", "dry" )
		Wait( 1.5 )
		Write( { kind = "dry", pbsSaysUnder = PBS.module.Stats().listenerInWater, waterSounds = traced, voicesAfter = PBS.module.Stats().activeVoices } )
		PBS.Relay.trace = nil
	else
		Write( { kind = "water", found = false } )
	end
	Write( { kind = "done" } )
	file.Write( "pbs_test/drop6_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_drop6_test", function()
	timer.Simple( 2, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_drop6_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/drop6_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
