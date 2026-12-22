-- PBS has the last word on a sound (sh_capture.lua, beta9), client side. Runs only when
-- data/pbs_test/lastword.json exists. Checked: a hook that answers true (as LVS's does) no longer
-- keeps the sound from PBS, its changes count, its loops follow volume changes, a hook that
-- mutes still mutes, and with PBS off the hooks are the addon's own again. With LVS installed:
-- its real hook, on an entity marked as LVS's.

local CONFIG = "pbs_test/lastword.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end

local ONESHOT, LOOP = "weapons/pistol/pistol_fire2.wav", "vehicles/tank_turret_loop1.wav"

local function Write( rec )
	rec.realm = "CL"
	file.CreateDir( "pbs_test" )
	file.Append( "pbs_test/lastword_results.txt", util.TableToJSON( rec ) .. "\n" )
	MsgN( "[PBS LASTWORD] ", util.TableToJSON( rec ) )
end

local co, wake = nil, 0
local function Wait( s ) wake = SysTime() + s coroutine.yield() end

-- How the hook chain answers for one client sound: what PBS did ("local" = PBS played it).
local function Emit( ent, name, volume )
	local did = {}
	PBS.Relay.trace = function( what, n ) if ( n == name ) then did[ #did + 1 ] = what end end
	local got
	local play = PBS.Engine.Play
	PBS.Engine.Play = function( n, pos, vel, opts ) if ( n == name ) then got = opts.volume end return play( n, pos, vel, opts ) end
	ent:EmitSound( name, 75, 100, volume or 1 )
	PBS.Engine.Play = play
	PBS.Relay.trace = nil
	return did[ 1 ] or "not seen", got and math.Round( got, 2 )
end

local function Run()
	while ( !( PBS.Engine and PBS.Engine.Ready() and PBS.Map and PBS.Map.state.phase == "active" ) ) do Wait( 0.5 ) end
	Wait( 2 )
	PBS.Engine.Preload( ONESHOT ) PBS.Engine.Preload( LOOP )
	Wait( 2 )
	local prop = ClientsideModel( "models/props_junk/wood_crate001a.mdl" )
	prop:SetPos( EyePos() + EyeAngles():Forward() * 200 )

	-- 1. A hook that answers true and halves the volume.
	hook.Add( "EntityEmitSound", "pbs_lastword_true", function( t ) if ( t.Entity == prop ) then t.Volume = t.Volume * 0.5 return true end end )
	local before, volBefore = Emit( prop, ONESHOT )
	PBS.Capture.WrapOthers()
	local after, volAfter = Emit( prop, ONESHOT )
	Write( { kind = "true", before = before, after = after, volume = volAfter, ok = after == "local" and volAfter == 0.5 } )

	-- 2. A loop under that hook follows its volume.
	local patch = CreateSound( prop, LOOP )
	patch:PlayEx( 0, 100 )
	Wait( 0.3 )
	patch:ChangeVolume( 1, 0 )
	Wait( 0.5 )
	local playing = PBS.Relay.CountPlaying( LOOP )
	patch:Stop()
	Wait( 0.3 )
	Write( { kind = "loop", playing = playing, afterStop = PBS.Relay.CountPlaying( LOOP ), ok = playing == 1 and PBS.Relay.CountPlaying( LOOP ) == 0 } )

	-- 3. A hook that mutes still mutes.
	hook.Add( "EntityEmitSound", "pbs_lastword_false", function( t ) if ( t.Entity == prop ) then return false end end )
	PBS.Capture.WrapOthers()
	local muted = Emit( prop, ONESHOT )
	hook.Remove( "EntityEmitSound", "pbs_lastword_false" )
	Write( { kind = "false", did = muted, ok = muted == "not seen" } )

	-- 4. LVS's own hook, on an entity it takes for one of its own.
	if ( ( hook.GetTable().EntityEmitSound or {} )[ "!!!lvs_fps_rape_fixer" ] ) then
		hook.Remove( "EntityEmitSound", "pbs_lastword_true" )
		prop._LVS = true
		local first, second = Emit( prop, ONESHOT ), nil
		Wait( 0.2 )
		second = Emit( prop, ONESHOT )
		prop._LVS = nil
		Write( { kind = "lvs", first = first, second = second, ok = first == "local" and second == "local" } )
	else
		Write( { kind = "lvs", installed = false } )
	end

	-- 5. PBS off: the addon's own function is back.
	local mine = function() end
	hook.Add( "EntityEmitSound", "pbs_lastword_mine", mine )
	PBS.Capture.WrapOthers()
	local wrapped = hook.GetTable().EntityEmitSound.pbs_lastword_mine != mine
	PBS.Capture.UnwrapOthers()
	local back = hook.GetTable().EntityEmitSound.pbs_lastword_mine == mine
	PBS.Capture.WrapOthers()
	Write( { kind = "unwrap", wrapped = wrapped, back = back, ok = wrapped and back } )

	for _, id in ipairs( { "true", "false", "mine" } ) do hook.Remove( "EntityEmitSound", "pbs_lastword_" .. id ) end
	prop:Remove()
	Write( { kind = "done" } )
	file.Write( "pbs_test/lastword_done.txt", os.date( "%Y-%m-%d %H:%M:%S" ) )
end

hook.Add( "InitPostEntity", "pbs_lastword_test", function()
	timer.Simple( 3, function() co = coroutine.create( Run ) end )
end )

hook.Add( "Think", "pbs_lastword_test", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Write( { kind = "error", error = tostring( err ) } )
		co = nil
		file.Write( "pbs_test/lastword_done.txt", "error" )
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
