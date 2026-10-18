-- PBS's runtime hooks and timers, kept in one place: added while PBS is on, removed when it is
-- off, so nothing of PBS runs then (PBS 2 plan, section 8: "Off = nothing runs"; 0.7 switched
-- off still cost 4.8 ms a frame and 29 KB of Lua garbage on Fazbear's Forgotten, perf test
-- 2026-10-18). What stays: the settings key, the spawn menu entry and the start-up hooks.

local Active = PBS.Active or { hooks = {}, timers = {}, on = false }
PBS.Active = Active

-- hook.Add, but only while PBS is on. priority: ULib's (the capture hooks run early).
function PBS.Hook( event, id, fn, priority )
	for _, h in ipairs( Active.hooks ) do
		if ( h.event == event and h.id == id ) then h.fn, h.priority = fn, priority if ( Active.on ) then hook.Add( event, id, fn, priority ) end return end
	end
	Active.hooks[ #Active.hooks + 1 ] = { event = event, id = id, fn = fn, priority = priority }
	if ( Active.on ) then hook.Add( event, id, fn, priority ) end
end

-- timer.Create, but only while PBS is on (repeating timers).
function PBS.Timer( id, delay, fn )
	Active.timers[ id ] = { delay = delay, fn = fn }
	if ( Active.on ) then timer.Create( id, delay, 0, fn ) end
end

function Active.Set( on )
	on = on == true
	if ( on == Active.on ) then return end
	Active.on = on
	for _, h in ipairs( Active.hooks ) do
		if ( on ) then hook.Add( h.event, h.id, h.fn, h.priority ) else hook.Remove( h.event, h.id ) end
	end
	for id, t in pairs( Active.timers ) do
		if ( on ) then timer.Create( id, t.delay, 0, t.fn ) else timer.Remove( id ) end
	end
	hook.Run( on and "PBS_Activated" or "PBS_Deactivated" )
end

-- On with the setting (and the module there to run it).
local enable = CreateClientConVar( "pbs_enable", "1", true, false, "Use Physically Based Sound (needs the 64-bit client and the DLL).", 0, 1 )
-- PBS.testEngineOff: a test that wants the module loaded but nothing of PBS running (mapswitch).
function Active.Wanted() return enable:GetBool() and PBS.module != nil and !PBS.testEngineOff end
cvars.AddChangeCallback( "pbs_enable", function() Active.Set( Active.Wanted() ) end, "pbs_active" )
