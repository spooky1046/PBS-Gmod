-- How loud things are since beta15 (docs/BETA14_PLAN.md, part 2), client side. Runs only when
-- data/pbs_test/beta15.json exists, on a map with a sound map. Each part measures PBS's own voices with
-- its setting off (as until beta14) and on, a quiet sound (level 75) and a gun (140):
--   walls: a noise in the room next door; outside: one behind a building; far: a gun 6, 30 and 90 m off;
--   muzzle: a bot's gun pointing at you and away, the shot and what the rooms make of it;
--   walk: past a building with a noise behind it, how much it changes in 0.1 s;
--   cost: 48 sounds round you, what the walls' thread and the audio thread take.

local CONFIG = "pbs_test/beta15.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}   -- only: one part's name; spots: 4

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/beta15_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS BETA15] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local function V( t ) return Vector( t.x, t.y, t.z ) end
local function Region( p ) return PBS.module.SoundMapRegionAt( p.x, p.y, p.z ) or 0 end
local function Db( x ) return math.Round( 10 * math.log10( math.max( 1e-12, x ) ), 1 ) end
local function Send( what, pos, look ) net.Start( "pbs_beta15" ) net.WriteString( what ) net.WriteVector( pos or vector_origin ) net.WriteVector( look or vector_origin ) net.SendToServer() end
local function Blocked( a, b ) return util.TraceLine( { start = a, endpos = b, mask = MASK_SOLID_BRUSHONLY } ).Hit end

local function Go( eye )
	Send( "go", eye - Vector( 0, 0, 64 ) )
	for _ = 1, 40 do
		Wait( 0.05 )
		if ( LocalPlayer():EyePos():Distance( eye ) < 24 ) then break end
	end
	Wait( 0.4 )
end

local function Noise( pos, level ) return PBS.module.Play( PBS.module.MadeSound( "noise" ), pos.x, pos.y, pos.z, 0, 0, 0, 0.5, 1, level, 0, true, false ) or 0 end

-- How loud looping noises there reach you (dB; only against each other), all at once: { pos, level }.
local function Hear( sounds )
	local out, voices, before = {}, {}, {}
	for i, s in ipairs( sounds ) do voices[ i ] = Noise( s[ 1 ], s[ 2 ] ) end
	Wait( 1.3 )
	for i, h in ipairs( voices ) do if ( h != 0 ) then local l, r = PBS.module.VoiceEnergy( h ) before[ i ] = l and l + r end end
	Wait( 1 )
	for i, h in ipairs( voices ) do
		local l, r = nil, nil
		if ( h != 0 ) then l, r = PBS.module.VoiceEnergy( h ) PBS.module.Stop( h, 0.05 ) end
		out[ i ] = l and before[ i ] and Db( l + r - before[ i ] ) or -999
	end
	Wait( 0.2 )
	return out
end

-- The same with a setting off and on: { quiet off, quiet on, gun off, gun on }.
local function OffOn( cvar, on, pos )
	RunConsoleCommand( cvar, "0" ) Wait( 0.4 )
	local a = Hear( { { pos, 75 }, { pos, 140 } } )
	RunConsoleCommand( cvar, on ) Wait( 0.4 )
	local b = Hear( { { pos, 75 }, { pos, 140 } } )
	return { quiet = math.Round( b[ 1 ] - a[ 1 ], 1 ), gun = math.Round( b[ 2 ] - a[ 2 ], 1 ), off = a, on = b }
end

-- A place a person can stand, 64 over the ground, near `p`; outside: under open sky.
local function Stand( p, outside )
	if ( !util.IsInWorld( p ) ) then return end
	local down = util.TraceLine( { start = p, endpos = p - Vector( 0, 0, 1500 ), mask = MASK_SOLID_BRUSHONLY } )
	if ( !down.Hit or down.StartSolid or down.HitSky ) then return end
	local at = down.HitPos + Vector( 0, 0, 64 )
	if ( Region( at ) == 0 ) then return end
	if ( outside and !util.TraceLine( { start = at, endpos = at + Vector( 0, 0, 16000 ), mask = MASK_SOLID_BRUSHONLY } ).HitSky ) then return end
	return at
end

-- Pairs outside with something in the way, 8 to 25 m apart.
local function HiddenOutside( count )
	local out = {}
	math.randomseed( 15 )
	for i = 1, 4000 do
		if ( #out >= count ) then break end
		if ( i % 200 == 0 ) then Wait( 0 ) end
		local r = PBS.SoundMap.regions[ math.random( #PBS.SoundMap.regions ) ]
		if ( r.outdoor and r.volume > 500 ) then
			local you = Stand( V( r.centroid ) + Vector( math.Rand( -1500, 1500 ), math.Rand( -1500, 1500 ), 0 ), true )
			local a = math.Rand( 0, 6.2832 )
			local sound = you and Stand( you + Vector( math.cos( a ), math.sin( a ), 0 ) * math.Rand( 320, 1000 ) + Vector( 0, 0, 60 ), true )
			if ( sound and Blocked( you, sound ) and math.abs( you.z - sound.z ) < 200 ) then
				local apart = true
				for _, o in ipairs( out ) do if ( o.you:Distance( you ) < 400 ) then apart = false end end
				if ( apart ) then out[ #out + 1 ] = { you = you, sound = sound } end
			end
		end
	end
	return out
end

local PARTS = {}

function PARTS.walls()
	local done = 0
	for i, r in ipairs( PBS.SoundMap.regions ) do
		if ( done >= ( config.spots or 4 ) ) then break end
		local you = !r.outdoor and r.volume > 20 and Stand( V( r.centroid ) )
		local next_
		if ( you and Region( you ) == i ) then
			for a = 0, 315, 45 do
				local dir = Angle( 0, a, 0 ):Forward()
				local hit = util.TraceLine( { start = you, endpos = you + dir * 500, mask = MASK_SOLID_BRUSHONLY } )
				if ( hit.Hit and hit.HitNormal:Dot( dir ) < -0.9 ) then
					for d = 8, 48, 8 do
						local p = hit.HitPos + dir * ( d + 50 )
						if ( util.IsInWorld( p ) and Region( p ) > 0 and Region( p ) != i and !PBS.SoundMap.regions[ Region( p ) ].outdoor and !Blocked( p, p - dir * 46 ) ) then next_ = p break end
					end
				end
				if ( next_ ) then break end
			end
		end
		if ( next_ ) then
			done = done + 1
			Go( you )
			local rec = OffOn( "pbs_walls_block", "1", next_ )
			rec.kind, rec.room, rec.over, rec.away = "walls", i, Region( next_ ), math.Round( next_:Distance( you ) )
			rec.ok = rec.quiet < 0.5 and math.abs( rec.gun ) < 1.5
			Write( rec )
		end
	end
end

function PARTS.outside()
	for _, pair in ipairs( HiddenOutside( config.spots or 4 ) ) do
		Go( pair.you )
		local rec = OffOn( "pbs_far_corners", "1", pair.sound )
		rec.kind, rec.away, rec.you, rec.sound = "outside", math.Round( pair.you:Distance( pair.sound ) ), tostring( pair.you ), tostring( pair.sound )
		rec.ok = rec.quiet < 0.5 and rec.gun < 0.5 and rec.gun >= rec.quiet - 0.5
		Write( rec )
	end
end

function PARTS.far()
	-- The longest free line outside.
	local best, from, dir = 0, nil, nil
	for _, r in ipairs( PBS.SoundMap.regions ) do
		local you = r.outdoor and Stand( V( r.centroid ), true )
		for a = 0, you and 345 or -1, 15 do
			local d = Angle( 0, a, 0 ):Forward()
			local length = util.TraceLine( { start = you, endpos = you + d * 3700, mask = MASK_SOLID_BRUSHONLY } ).Fraction * 3700
			if ( length > best ) then best, from, dir = length, you, d end
		end
	end
	if ( !from ) then Write( { kind = "far", found = false } ) return end
	Go( from )
	local rec = { kind = "far", room = math.Round( best * 0.0254 ), metres = {}, less = {} }
	local sounds = {}
	for _, m in ipairs( { 6, 30, 90 } ) do if ( m / 0.0254 < best ) then sounds[ #sounds + 1 ] = { from + dir * ( m / 0.0254 ), 140 } rec.metres[ #rec.metres + 1 ] = m end end
	RunConsoleCommand( "pbs_distance_full", "0" ) Wait( 0.4 )
	local off = Hear( sounds )
	RunConsoleCommand( "pbs_distance_full", "1" ) Wait( 0.4 )
	local on = Hear( sounds )
	rec.ok = true
	for i, m in ipairs( rec.metres ) do
		rec.less[ i ] = math.Round( on[ i ] - off[ i ], 1 )
		if ( math.abs( rec.less[ i ] + 10 * math.log10( m / 6 ) ) > 1.5 ) then rec.ok = false end   -- by hand: 0, -7, -11.8
	end
	Write( rec )
end

function PARTS.muzzle()
	-- In the biggest room with a roof, where there is something to ring.
	local best
	for i, r in ipairs( PBS.SoundMap.regions ) do if ( !r.outdoor and r.volume > 300 and ( !best or r.volume > PBS.SoundMap.regions[ best ].volume ) and Stand( V( r.centroid ) ) ) then best = i end end
	if ( !best ) then Write( { kind = "muzzle", found = false } ) return end
	local you = Stand( V( PBS.SoundMap.regions[ best ].centroid ) )
	local at
	for a = 0, 330, 30 do
		local d = Angle( 0, a, 0 ):Forward()
		if ( !Blocked( you, you + d * 330 ) ) then at = you + d * 300 break end
	end
	if ( !at ) then Write( { kind = "muzzle", found = false } ) return end
	Go( you )
	local rec = { kind = "muzzle", room = best, volume = math.Round( PBS.SoundMap.regions[ best ].volume ) }
	local GUN = "weapons/ar2/fire1.wav"
	PBS.Engine.Preload( GUN )
	local function Shot( look )
		Send( "bot", at - Vector( 0, 0, 64 ), look )
		Wait( 1.5 )
		local bot = LocalPlayer():GetNW2Entity( "pbs_beta15_bot" )
		if ( !IsValid( bot ) ) then return end
		local gain, dull, rooms = PBS.Engine.Muzzle( bot, PBS.Engine.ListenerPos() )
		local a = { PBS.module.Meter() }
		PBS.Engine.Play( GUN, bot:EyePos(), vector_origin, { ent = bot, chan = CHAN_WEAPON, level = 140, volume = 1, pitch = 100 } )
		Wait( 2.5 )
		local b = { PBS.module.Meter() }
		return { gain = math.Round( 20 * math.log10( gain ), 1 ), treble = math.Round( dull, 1 ), rooms = math.Round( 20 * math.log10( rooms ), 1 ), shot = Db( b[ 1 ] + b[ 2 ] - a[ 1 ] - a[ 2 ] ), ring = Db( b[ 3 ] + b[ 4 ] - a[ 3 ] - a[ 4 ] ) }
	end
	rec.at = Shot( you )
	rec.away = Shot( at + ( at - you ) * 4 )
	rec.again = Shot( you )
	if ( rec.at and rec.away ) then
		rec.shot, rec.ring = math.Round( rec.away.shot - rec.at.shot, 1 ), math.Round( rec.away.ring - rec.at.ring, 1 )
		rec.ok = rec.away.gain < -9 and rec.at.gain > -1 and rec.shot < -8 and math.abs( rec.ring ) < 3
	end
	Send( "bot_kick" )
	Write( rec )
end

function PARTS.walk()
	for n, pair in ipairs( HiddenOutside( math.min( 2, config.spots or 4 ) ) ) do
		local d = pair.sound - pair.you
		local side = Vector( -d.y, d.x, 0 ):GetNormalized()
		for _, on in ipairs( { "0", "1" } ) do
			RunConsoleCommand( "pbs_far_corners", on )
			Go( pair.you )
			local h = Noise( pair.sound, 75 )
			Wait( 1 )
			local rec = { kind = "walk", pair = n, on = on, db = {}, worst = 0 }
			local l0, r0 = PBS.module.VoiceEnergy( h )
			local last = l0 and l0 + r0
			for i = 1, 60 do   -- 9 m in 6 s, a tenth of a second at a time
				local p = pair.you + side * ( 6 * i )
				if ( !last or !util.IsInWorld( p ) ) then break end
				Send( "go", p - Vector( 0, 0, 64 ) )
				Wait( 0.1 )
				local l, r = PBS.module.VoiceEnergy( h )
				if ( !l ) then break end
				rec.db[ i ] = Db( l + r - last )
				last = l + r
				if ( i > 1 ) then rec.worst = math.max( rec.worst, math.Round( math.abs( rec.db[ i ] - rec.db[ i - 1 ] ), 1 ) ) end
			end
			PBS.module.Stop( h, 0.05 )
			Write( rec )
		end
	end
end

function PARTS.cost()
	local hidden = HiddenOutside( 1 )[ 1 ]
	if ( hidden ) then Go( hidden.you ) end
	local eye = EyePos()
	local SETTINGS = { "pbs_far_corners", "pbs_walls_block", "pbs_distance_full", "pbs_far_room" }
	local ON = { "1", "1", "1", "0.5" }
	for _, on in ipairs( { false, true, false, true } ) do
		for i, name in ipairs( SETTINGS ) do RunConsoleCommand( name, on and ON[ i ] or "0" ) end
		Wait( 0.5 )
		local voices = {}
		for i = 1, 48 do voices[ i ] = Noise( eye + Angle( 0, i * 7.5, 0 ):Forward() * ( 150 + 25 * i ) + Vector( 0, 0, ( i % 5 ) * 20 ), i % 4 == 0 and 140 or 75 ) end
		Wait( 1 )
		local pass, most, block, n = 0, 0, 0, 0
		for _ = 1, 80 do
			Wait( 0.05 )
			local o, s = PBS.module.OcclusionStats(), PBS.module.Stats()
			pass, most, block, n = pass + o.lastPassMs, math.max( most, o.lastPassMs ), block + s.lastBlockMs, n + 1
		end
		local late = PBS.module.Stats().lateBlocks
		for _, h in ipairs( voices ) do if ( h != 0 ) then PBS.module.Stop( h, 0.05 ) end end
		Write( { kind = "cost", on = on, sounds = #voices, wallsMs = math.Round( pass / n, 2 ), wallsMostMs = math.Round( most, 2 ), audioMs = math.Round( block / n, 2 ), late = late } )
		Wait( 0.5 )
	end
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 4 )
	if ( !PBS.SoundMap.regions ) then Write( { kind = "error", error = "no sound map" } ) return end
	Write( { kind = "start", map = game.GetMap(), rooms = #PBS.SoundMap.regions, version = PBS.VERSION } )
	local before = {}
	for _, name in ipairs( { "pbs_far_corners", "pbs_walls_block", "pbs_distance_full", "pbs_far_room" } ) do before[ name ] = GetConVar( name ):GetString() end
	for _, name in ipairs( { "walls", "outside", "far", "muzzle", "walk", "cost" } ) do
		if ( config.only and config.only != name ) then continue end
		local inner = coroutine.create( PARTS[ name ] )
		while ( coroutine.status( inner ) != "dead" ) do
			local ok, err = coroutine.resume( inner )
			if ( !ok ) then Write( { kind = "error", part = name, error = tostring( err ) } ) break end
			if ( coroutine.status( inner ) != "dead" ) then coroutine.yield() end
		end
		for cvar, value in pairs( before ) do RunConsoleCommand( cvar, value ) end
		Wait( 0.5 )
	end
	Write( { kind = "done" } )
end

hook.Add( "InitPostEntity", "pbs_beta15_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_beta15_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then Write( { kind = "error", error = tostring( err ) } ) end
	if ( !ok or coroutine.status( co ) == "dead" ) then
		co = nil
		file.Write( "pbs_test/beta15_done.txt", ok and os.date( "%Y-%m-%d %H:%M:%S" ) or "error" )
	end
end )
