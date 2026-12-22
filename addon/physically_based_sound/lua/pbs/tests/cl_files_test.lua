-- beta12's addon sounds, client side. Runs only when data/pbs_test/files.json exists. Checked:
--   1. a file played with the "3d" flag goes through PBS, and its stand-in behaves like GMod's own
--      channel (state, time, loop, pause, end, no longer valid after Stop); a flat one doesn't;
--   2. the gamemode's EntityEmitSound is asked once about a sound PBS takes: its changes and its no count;
--   3. the game's player filter reaches PBS (Player:SetDSP);
--   4. a loop the game started because PBS hadn't read its file is taken over, partway in, at the
--      volume it has by then, and stops with its patch.

local CONFIG = "pbs_test/files.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local ONESHOT, LOOP = "weapons/pistol/pistol_fire2.wav", "vehicles/tank_turret_loop1.wav"

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/files_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS FILES] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end

-- Plays a file and waits for its channel.
local function Open( path, flags )
	local got
	sound.PlayFile( path, flags, function( ch ) got = ch or false end )
	local t = SysTime()
	while ( got == nil and SysTime() - t < 5 ) do Wait( 0 ) end
	return got or nil
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 2 )
	local ahead = EyePos() + EyeAngles():Forward() * 200

	-- 1. Files.
	local ch = Open( "sound/" .. LOOP, "3d noplay noblock" )
	local r = { kind = "file3d", ours = istable( ch ), valid = IsValid( ch ) }
	if ( r.ours ) then
		r.before = ch:GetState()
		ch:SetPos( ahead ) ch:SetVolume( 1 ) ch:Set3DFadeDistance( 250, 1500 ) ch:EnableLooping( true ) ch:Play()
		Wait( 0.5 )
		r.playing, r.time, r.voice = ch:GetState(), math.Round( ch:GetTime(), 2 ), ch.handle != nil
		ch:Pause()
		Wait( 0.2 )
		r.paused, r.pausedVoice = ch:GetState(), ch.handle != nil
		ch:Play()
		Wait( ch:GetLength() + 0.3 )
		r.loops = ch:GetState()
		ch:Stop()
		r.stopped = !IsValid( ch )
		r.ok = r.before == GMOD_CHANNEL_STOPPED and r.playing == GMOD_CHANNEL_PLAYING and r.voice and r.paused == GMOD_CHANNEL_PAUSED and !r.pausedVoice and r.loops == GMOD_CHANNEL_PLAYING and r.stopped
	end
	Write( r )
	local once = Open( "sound/" .. ONESHOT, "3d noblock" )   -- starts by itself
	Wait( 0.05 )
	local started = IsValid( once ) and once:GetState()
	Wait( IsValid( once ) and once:GetLength() + 0.2 or 0 )
	Write( { kind = "file_once", started = started, over = IsValid( once ) and once:GetState(), ok = started == GMOD_CHANNEL_PLAYING and IsValid( once ) and once:GetState() == GMOD_CHANNEL_STOPPED } )
	local flat = Open( "sound/" .. ONESHOT, "noplay" )
	Write( { kind = "file_flat", ours = istable( flat ), ok = IsValid( flat ) and !istable( flat ) } )
	if ( IsValid( flat ) ) then flat:Stop() end

	-- 2. The gamemode.
	PBS.Engine.Preload( ONESHOT )
	Wait( 1 )
	local prop = ClientsideModel( "models/props_junk/wood_crate001a.mdl" )
	prop:SetPos( ahead )
	local own, asked, answer, volume = rawget( GAMEMODE, "EntityEmitSound" ), 0, true, nil
	function GAMEMODE:EntityEmitSound( data )
		if ( data.Entity != prop ) then return end
		asked = asked + 1
		data.Volume = data.Volume * 0.5
		return answer
	end
	local play = PBS.Engine.Play
	PBS.Engine.Play = function( name, pos, vel, opts ) if ( name == ONESHOT ) then volume = opts.volume end return play( name, pos, vel, opts ) end
	prop:EmitSound( ONESHOT, 75, 100, 1 )
	local askedOnce, heard = asked, volume
	asked, answer, volume = 0, false, nil
	prop:EmitSound( ONESHOT, 75, 100, 1 )
	PBS.Engine.Play = play
	GAMEMODE.EntityEmitSound = own
	Write( { kind = "gamemode", asked = askedOnce, volume = heard, muted = volume == nil, ok = askedOnce == 1 and heard == 0.5 and asked == 1 and volume == nil } )

	-- 3. The player filter.
	LocalPlayer():SetDSP( 38, false )
	Wait( 0.3 )
	local on = PBS.Engine.filter and PBS.Engine.filter[ 3 ]
	LocalPlayer():SetDSP( 1, true )
	Wait( 0.3 )
	local off = PBS.Engine.filter and PBS.Engine.filter[ 3 ]
	Write( { kind = "filter", drive = on, after = off, ok = on == 18 and off == 0 } )

	-- 4. A loop PBS can't play for its first second.
	local ready = SysTime() + 1
	local info, pending = PBS.Engine.Info, PBS.Engine.Pending
	local start
	local function Late( name ) return name == LOOP and SysTime() < ready end
	PBS.Engine.Play = function( name, pos, vel, opts )
		if ( Late( name ) ) then return nil, "notloaded" end
		if ( name == LOOP ) then start = opts.start end
		return play( name, pos, vel, opts )
	end
	PBS.Engine.Info = function( name ) if ( !Late( name ) ) then return info( name ) end end
	PBS.Engine.Pending = function( name ) return Late( name ) or pending( name ) end
	local before = PBS.Relay.stats.takenOver
	local patch = CreateSound( prop, LOOP )
	patch:PlayEx( 0.2, 100 )
	Wait( 0.5 )
	patch:ChangeVolume( 1, 0 )
	local early = PBS.Relay.CountPlaying( LOOP )
	Wait( 1 )
	local late, taken = PBS.Relay.CountPlaying( LOOP ), PBS.Relay.stats.takenOver - before
	Wait( 2 )   -- listen: one loop, not two
	patch:Stop()
	Wait( 0.3 )
	local after = PBS.Relay.CountPlaying( LOOP )
	-- And one that is stopped before PBS is ready never starts there.
	ready = SysTime() + 1
	patch = CreateSound( prop, LOOP )
	patch:Play()
	Wait( 0.3 )
	patch:Stop()
	Wait( 1.2 )
	local never = PBS.Relay.CountPlaying( LOOP )
	PBS.Engine.Play, PBS.Engine.Info, PBS.Engine.Pending = play, info, pending
	Write( { kind = "takeover", early = early, late = late, taken = taken, start = start and math.Round( start, 2 ), afterStop = after, stoppedEarly = never, ok = early == 0 and late == 1 and taken == 1 and start != nil and start > 0.8 and after == 0 and never == 0 } )

	prop:Remove()
	Write( { kind = "done" } )
	file.Write( "pbs_test/files_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_files_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_files_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/files_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
