-- M1 acceptance test, client side. Runs only when data/pbs_test/m1.json exists.
-- On every map load: check the loader result, create the Steam Audio context, cycle extra
-- contexts, and append one JSON line of results to data/pbs_test/m1_results.txt.

local CONFIG = "pbs_test/m1.json"
if ( !file.Exists( CONFIG, "DATA" ) ) then return end
local config = util.JSONToTable( file.Read( CONFIG, "DATA" ) or "" ) or {}

hook.Add( "InitPostEntity", "pbs_m1_test", function()
	-- Run after the loader's own InitPostEntity hook.
	timer.Simple( 2, function()
		local result = {
			t = os.time(),
			map = game.GetMap(),
			arch = jit.arch,
			branch = BRANCH,
			installed = util.IsBinaryModuleInstalled( "pbs" ),
			loaded = PBS.module != nil,
			loadError = PBS.loadError,
			loadErrorDetail = PBS.loadErrorDetail,
		}

		if ( PBS.module ) then
			local m = PBS.module
			result.version = m.Version()
			result.before = m.Info()
			local ok, err = m.Init()
			result.init = ok
			result.initError = err
			local cycles = config.contextCycles or 100
			local t0 = SysTime()
			result.cycleFailures, result.cycleError = m.ContextCycle( cycles )
			result.cycleSeconds = SysTime() - t0
			result.cycles = cycles
			result.after = m.Info()
		end

		file.CreateDir( "pbs_test" )
		file.Append( "pbs_test/m1_results.txt", util.TableToJSON( result ) .. "\n" )
		MsgN( "[PBS M1] ", util.TableToJSON( result ) )
	end )
	-- The help commands' output lands in the console log.
	if ( config.status ) then
		timer.Simple( 5, function() RunConsoleCommand( "pbs_status" ) RunConsoleCommand( "pbs_players" ) end )
	end
	-- When PBS can't run, the player is told in chat too (after 8 s).
	timer.Simple( 12, function()
		if ( PBS.module ) then return end
		local rec = { notice = PBS.noticeShown == true, message = PBS.LoadErrorMessage and PBS.LoadErrorMessage() }
		file.Append( "pbs_test/m1_results.txt", util.TableToJSON( rec ) .. "\n" )
		MsgN( "[PBS M1] ", util.TableToJSON( rec ) )
	end )
end )
