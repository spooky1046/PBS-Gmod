-- Walls and floors that carry sound (beta13), client side. Runs only when data/pbs_test/walls.json
-- exists; { "map": "..." } switches to a workshop map first. The map needs a sound map of this
-- version (run the soundmap test on it before). In up to { "spots": 6 } rooms with a floor above:
--   1. a noise standing on the floor above is blocked by it, louder and boomier with the walls
--      carrying sound, more so as a step (contact), and far quieter than one on your own floor;
--   2. a step the server plays there reaches PBS blocked, and counts as a contact sound;
-- and in up to as many with a room next door: from which side a noise there is heard, off and on.

local CONFIG = "pbs_test/walls.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}
if ( isstring( config.map ) and config.map != "" and config.map != game.GetMap() ) then return end

local STEP = "player/footsteps/concrete1.wav"
local CONTACT = 128

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/walls_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS WALLS] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end
local function V( t ) return Vector( t.x, t.y, t.z ) end
local function Region( p ) return PBS.module.SoundMapRegionAt( p.x, p.y, p.z ) or 0 end
local function Db( x ) return math.Round( 10 * math.log10( math.max( 1e-12, x ) ), 1 ) end

local function Send( what, pos, name )
	net.Start( "pbs_walls_test" ) net.WriteString( what ) net.WriteVector( pos ) net.WriteString( name or "" ) net.SendToServer()
end

-- A looping noise there for a while: how loud it comes in, how much of the straight line is open and
-- how far (degrees) its direction is off `toward`.
local function Hear( pos, flags, toward )
	local h = PBS.module.Play( PBS.module.MadeSound( "noise" ), pos.x, pos.y, pos.z, 0, 0, 0, 0.6, 1, 75, flags, true, false )
	if ( !h or h == 0 ) then return nil end
	Wait( 1.2 )
	local l0, r0 = PBS.module.VoiceEnergy( h )
	Wait( 1 )
	local l, r, _, _, open = PBS.module.VoiceEnergy( h )
	local right, up, back = PBS.module.VoiceDirection( h )
	PBS.module.Stop( h, 0.05 )
	Wait( 0.3 )
	if ( !l or !l0 ) then return nil end
	local off
	if ( right and toward ) then
		local eye = EyeAngles()
		local from = eye:Right() * right + eye:Up() * up - eye:Forward() * back
		off = math.Round( math.deg( math.acos( math.Clamp( from:GetNormalized():Dot( toward ), -1, 1 ) ) ) )
	end
	return { db = Db( l + r - l0 - r0 ), open = open and math.Round( open, 2 ), off = off }
end

-- The floor over `at`: where feet on it would be, or nil.
local function Above( at )
	local up = util.TraceLine( { start = at, endpos = at + Vector( 0, 0, 600 ), mask = MASK_SOLID_BRUSHONLY } )
	if ( !up.Hit or up.HitSky or up.StartSolid ) then return nil end
	for d = 8, 72, 8 do
		local p = up.HitPos + Vector( 0, 0, d + 40 )
		if ( util.IsInWorld( p ) and bit.band( util.PointContents( p ), CONTENTS_SOLID ) == 0 ) then
			local down = util.TraceLine( { start = p, endpos = p - Vector( 0, 0, 120 ), mask = MASK_SOLID_BRUSHONLY } )
			if ( down.Hit and !down.StartSolid and down.HitPos.z > up.HitPos.z + 1 ) then return down.HitPos, up.HitPos end
			return nil
		end
	end
end

-- A room behind a wall beside `at` that no straight way leads to: a spot in it and the wall.
local function Beside( at, own )
	for a = 0, 315, 45 do
		local dir = Angle( 0, a, 0 ):Forward()
		local hit = util.TraceLine( { start = at, endpos = at + dir * 700, mask = MASK_SOLID_BRUSHONLY } )
		if ( hit.Hit and !hit.HitSky and hit.HitNormal:Dot( dir ) < -0.9 ) then
			for d = 8, 48, 8 do
				local p = hit.HitPos + dir * ( d + 60 )
				if ( util.IsInWorld( p ) and Region( p ) > 0 and Region( p ) != own and !PBS.SoundMap.regions[ Region( p ) ].outdoor ) then
					if ( util.TraceLine( { start = p, endpos = p - dir * 56, mask = MASK_SOLID_BRUSHONLY } ).Fraction == 1 ) then return p, hit.HitPos end
				end
			end
		end
	end
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 4 )
	local SM = PBS.SoundMap
	if ( !SM.regions ) then Write( { kind = "error", error = "no sound map" } ) file.Write( "pbs_test/walls_done.txt", "error" ) return end
	Write( { kind = "start", map = game.GetMap(), rooms = #SM.regions, stale = SM.info and SM.info.stale, contact = PBS.Engine.IsContact( STEP ) } )
	PBS.Engine.Preload( STEP )
	local setting = GetConVar( "pbs_wall_sound" ):GetString()
	local spots, above, beside = tonumber( config.spots ) or 6, 0, 0
	for i, r in ipairs( SM.regions ) do
		local eye = V( r.centroid )
		if ( ( above < spots or beside < spots ) and !r.outdoor and r.volume > 20 and util.IsInWorld( eye ) ) then
			local floor = util.TraceLine( { start = eye, endpos = eye - Vector( 0, 0, 400 ), mask = MASK_SOLID_BRUSHONLY } )
			local you = floor.HitPos + Vector( 0, 0, 64 )
			if ( floor.Hit and !floor.StartSolid and Region( you ) == i ) then
				local feet, ceiling = Above( you )
				local next_, wall = Beside( you, i )
				feet = above < spots and feet and Region( feet + Vector( 0, 0, 40 ) ) != i and feet or nil
				next_ = beside < spots and next_ or nil
				if ( feet or next_ ) then
					Send( "go", you - Vector( 0, 0, 64 ) )
					Wait( 1 )
				end
				if ( feet ) then
					above = above + 1
					local up = Vector( 0, 0, 1 )
					local rec = { kind = "above", room = i, over = Region( feet + Vector( 0, 0, 40 ) ), thick = math.Round( feet.z - ceiling.z ), away = math.Round( feet:Distance( EyePos() ) ) }
					RunConsoleCommand( "pbs_wall_sound", "0" ) Wait( 0.5 )
					rec.off = Hear( feet, 0, up )
					RunConsoleCommand( "pbs_wall_sound", "1" ) Wait( 0.5 )
					rec.on = Hear( feet, 0, up )
					rec.step = Hear( feet, CONTACT, up )
					rec.here = Hear( floor.HitPos + EyeAngles():Forward() * 30, CONTACT )
					-- The server's own step up there, as it reaches PBS.
					local play, handle, flags = PBS.Engine.Play, nil, nil
					PBS.Engine.Play = function( name, ... )
						local h, why = play( name, ... )
						if ( string.find( name, "footsteps/concrete1", 1, true ) ) then handle = h end
						return h, why
					end
					Send( "step", feet, STEP )
					Wait( 0.4 )
					PBS.Engine.Play = play
					if ( handle ) then
						local _, _, _, _, open = PBS.module.VoiceEnergy( handle )
						rec.serverStep = { open = open and math.Round( open, 2 ) }
					end
					rec.ok = rec.off != nil and rec.step != nil and rec.here != nil and rec.off.open < 0.05 and rec.step.db > rec.off.db and rec.step.db < rec.here.db - 6 and rec.serverStep != nil
					Write( rec )
				end
				if ( next_ ) then
					beside = beside + 1
					local toward = ( wall - EyePos() ):GetNormalized()
					local rec = { kind = "beside", room = i, over = Region( next_ ), away = math.Round( next_:Distance( EyePos() ) ), wallAway = math.Round( wall:Distance( EyePos() ) ) }
					RunConsoleCommand( "pbs_wall_sound", "0" ) Wait( 0.5 )
					rec.off = Hear( next_, 0, toward )
					RunConsoleCommand( "pbs_wall_sound", "1" ) Wait( 0.5 )
					rec.on = Hear( next_, 0, toward )
					Write( rec )
				end
			end
		end
	end
	RunConsoleCommand( "pbs_wall_sound", setting )
	local o = PBS.module.OcclusionStats and PBS.module.OcclusionStats() or {}
	Write( { kind = "done", above = above, beside = beside, wallMs = o.wallMs and math.Round( o.wallMs, 3 ) } )
	file.Write( "pbs_test/walls_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_walls_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_walls_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/walls_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
