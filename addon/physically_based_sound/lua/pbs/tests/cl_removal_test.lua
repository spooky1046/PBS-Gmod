-- What happens to an entity's sound when the entity is removed, in vanilla and in PBS (plan A7
-- assumed it stops; bombs and rockets often play their explosion and remove themselves at once).
-- Measured from the game's own output (process loopback). Runs only when
-- data/pbs_test/removal.json exists.

local CONFIG = "pbs_test/removal.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/removal_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS REMOVAL] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end

-- Loudness (dB) of the game's output over the next `seconds`.
local function Measure( seconds )
	PBS.module.LoopbackReset()
	Wait( seconds )
	local rms = PBS.module.LoopbackRead()
	return math.Round( rms, 1 )
end

local function Case( kind, vanilla )
	RunConsoleCommand( "pbs_ab", vanilla and "1" or "0" )
	Wait( 1.5 )
	local quiet = Measure( 0.5 )
	local traced = {}
	PBS.Relay.trace = function( what, name ) traced[ #traced + 1 ] = what .. " " .. tostring( name ) end
	net.Start( "pbs_removal" ) net.WriteString( kind ) net.SendToServer()
	Wait( 0.1 )
	local before = Measure( 0.3 )      -- 0.1 - 0.4 s: the entity still exists (removed at 0.5 s)
	Wait( 0.3 )
	local after1 = Measure( 0.8 )      -- 0.7 - 1.5 s
	local after2 = Measure( 1.5 )      -- 1.5 - 3.0 s
	PBS.Relay.trace = nil
	Write( { kind = kind, path = vanilla and "vanilla" or "pbs", quiet = quiet, before = before, after_0_7_1_5 = after1, after_1_5_3 = after2, traced = traced } )
	Wait( 3 )
end

local function Run()
	local ok, mode = PBS.module.LoopbackStart()
	Write( { kind = "loopback", ok = ok, mode = mode } )
	if ( !ok ) then return end
	-- Vanilla leaves a removed entity's loop playing for good, so PBS's loop case goes first.
	Case( "oneshot", true )
	Case( "oneshot", false )
	Case( "loop", false )
	Case( "loop", true )
	PBS.module.LoopbackStop()
	RunConsoleCommand( "pbs_ab", "0" )
	Write( { kind = "done" } )
	file.Write( "pbs_test/removal_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_removal_test", function()
	timer.Simple( 8, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_removal_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/removal_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
