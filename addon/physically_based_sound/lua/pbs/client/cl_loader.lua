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
	os = "Physically Based Sound only runs on Windows for now. Normal game sound stays on.",
	arch = "Physically Based Sound needs the 64-bit Garry's Mod client. In Steam, start Garry's Mod with the 64-bit launch option. Normal game sound stays on.",
	missing = "Physically Based Sound: the DLL is not installed in garrysmod/lua/bin. Run the installer (Full or DLL only). Normal game sound stays on.",
	require = "Physically Based Sound: the DLL failed to load. Normal game sound stays on.",
}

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

	PBS.module = pbs
	PBS.loadError = nil
	return true
end

function PBS.LoadErrorMessage()
	return PBS.loadError and MESSAGES[ PBS.loadError ] or nil
end

hook.Add( "InitPostEntity", "pbs_loader", function()
	if ( !PBS.LoadModule() ) then
		MsgC( Color( 255, 180, 60 ), "[PBS] ", color_white, PBS.LoadErrorMessage() or "unknown error", "\n" )
		if ( PBS.loadErrorDetail ) then MsgN( "[PBS] ", PBS.loadErrorDetail ) end
		return
	end
	MsgC( Color( 120, 220, 120 ), "[PBS] ", color_white, "module ", PBS.module.Version(), " loaded\n" )
	PBS.Active.Set( PBS.Active.Wanted() )
end )
