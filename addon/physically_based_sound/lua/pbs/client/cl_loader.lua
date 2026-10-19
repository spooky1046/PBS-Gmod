-- Loads the client module gmcl_pbs_win64.dll. If anything is missing, PBS stays off and the
-- game keeps its normal sound.

local MODULE_NAME = "pbs"

-- Why the module can't load, or nil if it can. Architecture comes from LuaJIT, never from
-- BRANCH: since the September 2026 update the 64-bit client exists on every branch.
local function Blocker()
	if ( jit.os != "Windows" ) then return "os" end
	if ( jit.arch != "x64" ) then return "arch" end
	if ( !util.IsBinaryModuleInstalled( MODULE_NAME ) ) then return "missing" end
	return nil
end

local MESSAGES = {
	os = "Physically Based Sound only runs on Windows for now. You hear the normal game sound.",
	arch = "Physically Based Sound needs the 64-bit Garry's Mod: in Steam, start it with the 64-bit option. You hear the normal game sound for now.",
	missing = "This game uses Physically Based Sound. To hear it too, close the game and run its installer (\"Module only\" if you just join). You hear the normal game sound for now.",
	require = "Physically Based Sound's DLL didn't load (an antivirus may have taken it). Close the game and run the installer again. You hear the normal game sound for now.",
	version = "Physically Based Sound: your installed version (%s) doesn't match this game's (%s). Close the game and run the installer from the same release as the host. You hear the normal game sound for now.",
}

-- Shown once in chat too (not everyone opens the console). pbs_notice 0 hides it.
local notice = CreateClientConVar( "pbs_notice", "1", true, false, "Say in chat when Physically Based Sound can't run.", 0, 1 )

function PBS.LoadModule()
	if ( PBS.module ) then return true end

	local blocker = Blocker()
	if ( blocker ) then
		PBS.loadError = blocker
		return false
	end

	-- Only require once the module is known to exist: a failed require counts towards
	-- sv_kickerrornum even inside pcall.
	local ok, err = pcall( require, MODULE_NAME )
	if ( !ok or !istable( pbs ) ) then
		PBS.loadError = "require"
		PBS.loadErrorDetail = tostring( err )
		return false
	end

	-- The DLL and this Lua must come from one release. A friend who installed only the DLL runs
	-- the host's Lua, and a DLL from another release may lack functions it calls.
	PBS.dllVersion = isfunction( pbs.Version ) and tostring( pbs.Version() ) or "?"
	if ( PBS.dllVersion != PBS.VERSION ) then
		PBS.loadError = "version"
		PBS.loadErrorDetail = "DLL " .. PBS.dllVersion .. ", game " .. tostring( PBS.VERSION )
		return false
	end

	PBS.module = pbs
	PBS.loadError = nil
	return true
end

function PBS.LoadErrorMessage()
	if ( PBS.loadError == "version" ) then return string.format( MESSAGES.version, PBS.dllVersion or "?", tostring( PBS.VERSION ) ) end
	return PBS.loadError and MESSAGES[ PBS.loadError ] or nil
end

hook.Add( "InitPostEntity", "pbs_loader", function()
	if ( !PBS.LoadModule() ) then
		local text = PBS.LoadErrorMessage() or "unknown error"
		MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, text, "\n" )
		if ( PBS.loadErrorDetail ) then MsgN( "[PBS] ", PBS.loadErrorDetail ) end
		if ( notice:GetBool() ) then
			timer.Simple( 8, function()
				chat.AddText( Color( 255, 180, 60 ), "[PBS] ", color_white, text )
				PBS.noticeShown = true   -- tests
			end )
		end
		return
	end
	MsgC( Color( 120, 220, 120 ), "[PBS] ", color_white, "module ", PBS.module.Version(), " loaded\n" )
	PBS.Active.Set( PBS.Active.Wanted() )
end )
