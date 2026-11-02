-- Vanilla checks (round 11, reports/raw/r11/bon_nosey.md section 5 and endings.md F4), measured
-- from the game's own output (process loopback) with PBS out of the way (pbs_ab 1):
-- A. does Source loop one-shots that carry FL Studio's smpl loop of type 0x400 (Nosey's steps,
--    Bon_kill.wav), and a type-0 smpl file (control)?
-- B. the same file twice on one entity's CHAN_AUTO, and twice as world sounds at two places:
--    does the second cut the first?
-- C. is a stereo MP3 with ")" positional (the right ear louder for a sound on the right)?
-- Runs only when data/pbs_test/vanilla.json exists.

local CONFIG = "pbs_test/vanilla.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/vanilla_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS VANILLA] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end

-- Loudness (dB) of the game's output over the next `seconds`, and per ear.
local function Measure( seconds )
	PBS.module.LoopbackReset()
	Wait( seconds )
	local rms, _, _, gl, gr = PBS.module.LoopbackRead()
	return math.Round( rms, 1 ), math.Round( gl or -200, 1 ), math.Round( gr or -200, 1 )
end

local function Send( what, name, volume, side )
	net.Start( "pbs_vanilla" ) net.WriteString( what ) net.WriteString( name or "" ) net.WriteFloat( volume or 1 ) net.WriteFloat( side or 0 ) net.SendToServer()
end

local function Exists( name ) return file.Exists( "sound/" .. name, "GAME" ) end

-- A: plays `name` once and listens well after its end.
local function LoopCase( name )
	if ( !Exists( name ) ) then Write( { case = "loop", name = name, skipped = "not installed" } ) return end
	local length = SoundDuration( name ) or 0
	Send( "spawn", nil, 1, 0 )
	Wait( 1 )
	local quiet = Measure( 0.5 )
	Send( "emit", name, 1 )
	Wait( 0.05 )
	local during = Measure( math.min( 0.4, math.max( 0.1, length * 0.5 ) ) )
	Wait( math.max( 0, length + 1 - 0.45 ) )
	local after = Measure( 2 )
	Send( "stop", name )
	Wait( 0.5 )
	Send( "remove" )
	Write( { case = "loop", name = name, length = math.Round( length, 2 ), quiet = quiet, during = during, after = after,
		loops = after > quiet + 10 } )
	Wait( 1 )
end

-- B: a long sound, and 0.3 s later the same file again at 3 % volume. Against the first alone:
-- if the second replaces the first, the level after it falls by about 30 dB.
local function CutCase( mode )
	local name = "ambient/explosions/explode_1.wav"
	local levels = {}
	for _, twice in ipairs( { false, true } ) do
		Send( "spawn", nil, 1, 0 )
		Wait( 1.5 )
		Send( mode, name, 1, 0 )
		Wait( 0.3 )
		if ( twice ) then Send( mode, name, 0.03, mode == "world" and 300 or 0 ) end
		Wait( 0.2 )
		levels[ #levels + 1 ] = Measure( 1 )
		Wait( 4 )
		Send( "remove" )
	end
	Write( { case = "same name twice", mode = mode, alone = levels[ 1 ], twice = levels[ 2 ], cut = levels[ 2 ] < levels[ 1 ] - 10 } )
end

-- C: a stereo MP3 300 units to the right, with and without ")".
local function StereoCase()
	local name = "dark/bon/bonsound1.mp3"
	if ( !Exists( name ) ) then Write( { case = "stereo", name = name, skipped = "not installed" } ) return end
	for _, prefix in ipairs( { "", ")" } ) do
		local eye = EyePos()
		sound.Play( prefix .. name, eye + LocalPlayer():EyeAngles():Right() * 300, 75, 100, 1 )
		Wait( 0.1 )
		local rms, l, r = Measure( 1 )
		Write( { case = "stereo", name = prefix .. name, level = rms, left = l, right = r, rightMinusLeft = math.Round( r - l, 1 ) } )
		Wait( math.max( 1, ( SoundDuration( name ) or 3 ) ) )
	end
end

local function Run()
	local ok, mode = PBS.module.LoopbackStart()
	Write( { kind = "loopback", ok = ok, mode = mode } )
	if ( !ok ) then return end
	RunConsoleCommand( "pbs_ab", "1" )
	Wait( 2 )
	LoopCase( "nosey/nosey_footstep1.wav" )
	LoopCase( "dark/bon/bon_walkstep1.wav" )
	LoopCase( "npc_johncena/jump.wav" )
	LoopCase( "dark/bon/bon_kill.wav" )
	CutCase( "emit" )
	CutCase( "world" )
	StereoCase()
	PBS.module.LoopbackStop()
	RunConsoleCommand( "pbs_ab", "0" )
	Write( { kind = "done" } )
	file.Write( "pbs_test/vanilla_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_vanilla_test", function()
	timer.Simple( 8, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_vanilla_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/vanilla_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
