-- Preset benchmark (plan A20, H-24): runs each quality preset for a while with sounds playing
-- around you and writes what it costs, so the presets can be set for a slower PC. Console:
-- pbs_benchmark (or the button on the settings window's Quality tab). Takes about a minute;
-- your own settings are put back afterwards.

local Benchmark = {}
PBS.Benchmark = Benchmark

-- The settings window's presets (cl_settings.lua), lightest first. Round 14: this list still named
-- "Low" .. "Ultra" after they became Light / Balanced / Detailed, so every run measured the
-- player's own settings four times.
local function Presets() return PBS.Settings and PBS.Settings.PRESETS or {} end
local SOUND = "ambient/machines/machine1_hit1.wav"

local co, wake
local function Wait( s ) wake = SysTime() + s coroutine.yield() end

local function Say( text )
	MsgC( Color( 120, 220, 120 ), "[PBS benchmark] ", color_white, text, "\n" )
	if ( chat and chat.AddText ) then chat.AddText( Color( 120, 220, 120 ), "[PBS] ", color_white, text ) end
end

local function Run()
	local m = PBS.module
	if ( !PBS.Engine or !PBS.Engine.Ready() or !PBS.Map or PBS.Map.state.phase != "active" or !m.ReverbStats().active ) then
		Say( "needs PBS running on a loaded map with reverb on." )
		return
	end
	local presets = Presets()
	if ( #presets == 0 ) then
		Say( "no presets to try." )
		return
	end
	Benchmark.running = true
	-- Every setting any preset sets is put back afterwards (pbs_bake_quality too).
	local saved = {}
	for _, p in ipairs( presets ) do
		for name in pairs( p.values ) do
			local c = GetConVar( name )
			if ( c and saved[ name ] == nil ) then saved[ name ] = c:GetString() end
		end
	end

	-- 32 quiet looping sounds around you, near and far.
	local eye = LocalPlayer():EyePos()
	local handles = {}
	for i = 1, 32 do
		local a = i / 32 * math.pi * 2
		local r = 400 + ( i % 4 ) * 300
		handles[ #handles + 1 ] = PBS.Engine.Play( SOUND, eye + Vector( math.cos( a ) * r, math.sin( a ) * r, ( i % 3 ) * 60 ), nil, { level = 80, volume = 0.03, loop = true } )
	end
	Say( "running, about a minute. Keep still." )

	local results = {}
	for _, p in ipairs( presets ) do
		local preset = p.name
		PBS.Settings.ApplyPreset( preset )
		Wait( 3 )
		m.Stats()   -- resets the worst block time
		local late0 = m.Stats().lateBlocks
		local r = { preset = preset, blockMs = 0, blockMax = 0, simMs = 0, simMax = 0, occMs = 0, occMax = 0, frameMs = 0, n = 0 }
		for _ = 1, 20 do
			Wait( 0.5 )
			local s, rv, oc = m.Stats(), m.ReverbStats(), m.OcclusionStats()
			r.blockMs = r.blockMs + ( s.lastBlockMs or 0 )
			r.blockMax = math.max( r.blockMax, s.maxBlockMs or 0 )
			r.simMs = r.simMs + ( rv.lastSimMs or 0 )
			r.simMax = math.max( r.simMax, rv.lastSimMs or 0 )
			r.occMs = r.occMs + ( oc.lastPassMs or 0 )
			r.occMax = math.max( r.occMax, oc.lastPassMs or 0 )
			r.frameMs = r.frameMs + FrameTime() * 1000
			r.n = r.n + 1
		end
		for _, k in ipairs( { "blockMs", "simMs", "occMs", "frameMs" } ) do r[ k ] = math.Round( r[ k ] / r.n, 2 ) end
		r.blockMax, r.simMax, r.occMax = math.Round( r.blockMax, 2 ), math.Round( r.simMax, 1 ), math.Round( r.occMax, 1 )
		r.lateBlocks = m.Stats().lateBlocks - late0
		local s = m.Stats()
		local blockBudget = 1000 * s.frameSize / s.sampleRate
		local ratePeriod = 1000 / GetConVar( "pbs_reverb_rate" ):GetFloat()
		-- Fits: the audio never late and well inside its block, the background simulations
		-- inside their own update periods.
		r.fits = r.lateBlocks == 0 and r.blockMax < 0.6 * blockBudget and r.simMax < 0.7 * ratePeriod and r.occMs < 25
		results[ #results + 1 ] = r
		Say( string.format( "%s: audio %.2f ms per block (worst %.2f of %.1f), reverb %.0f ms (worst %.0f), walls %.1f ms, frame %.1f ms%s",
			preset, r.blockMs, r.blockMax, blockBudget, r.simMs, r.simMax, r.occMs, r.frameMs, r.fits and "" or "  - too heavy" ) )
	end

	for _, h in ipairs( handles ) do PBS.Engine.Stop( h, 0.1 ) end
	for name, value in pairs( saved ) do RunConsoleCommand( name, value ) end

	local best = presets[ 1 ].name
	for _, r in ipairs( results ) do if ( r.fits ) then best = r.preset end end
	file.CreateDir( "pbs" )
	local path = "pbs/benchmark_" .. os.date( "%Y%m%d_%H%M%S" ) .. ".txt"
	file.Write( path, util.TableToJSON( { version = PBS.VERSION, map = game.GetMap(), recommended = best, results = results }, true ) )
	Say( "recommended preset on this PC: " .. best .. ". Saved to garrysmod/data/" .. path .. " (send that file over)." )
	Benchmark.running = false
end

concommand.Add( "pbs_benchmark", function()
	if ( Benchmark.running ) then return end
	co = coroutine.create( Run )
	wake = 0
end )

PBS.Hook( "Think", "pbs_benchmark", function()
	if ( !co or SysTime() < wake ) then return end
	local ok, err = coroutine.resume( co )
	if ( !ok ) then
		Say( "stopped: " .. tostring( err ) )
		Benchmark.running = false
		co = nil
	elseif ( coroutine.status( co ) == "dead" ) then
		co = nil
	end
end )
