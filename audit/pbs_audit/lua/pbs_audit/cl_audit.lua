-- Client side of the audit: client-only sound routes, the input driver used for
-- client-predicted shots and footsteps, lip-sync sampling and screenshots.

local Write, Wrap, Vec = PBSA.Write, PBSA.Wrap, PBSA.Vec

-- UI sounds and streams. These stay vanilla in PBS, but the audit still counts them.
Wrap( surface, "PlaySound", "surface.PlaySound", function( name )
	return { sn = name, res = PBSA.Resolve( name ) }
end )

Wrap( sound, "PlayFile", "sound.PlayFile", function( path, flags )
	return { sn = path, flags = flags }
end )

Wrap( sound, "PlayURL", "sound.PlayURL", function( url, flags )
	return { sn = url, flags = flags }
end )

-- Audio settings that define the vanilla baseline (plan section A11).
hook.Add( "InitPostEntity", "pbs_audit_settings", function()
	local settings = {}
	for _, name in ipairs( { "windows_speaker_config", "snd_surround_speakers", "dsp_enhance_stereo", "snd_pitchquality", "volume", "snd_mute_losefocus", "closecaption", "cc_subtitles" } ) do
		local cvar = GetConVar( name )
		if ( cvar ) then settings[ name ] = cvar:GetString() end
	end
	Write( { k = "MT", what = "audio_settings", settings = settings } )
end )

--
-- Input driver: real client input, so weapon fire and footsteps are client-predicted.
--
local drive

net.Receive( "pbs_audit_drive", function()
	drive = { attack = net.ReadBool(), forward = net.ReadBool(), stop = SysTime() + net.ReadFloat() }
end )

hook.Add( "CreateMove", "pbs_audit_drive", function( cmd )
	if ( !drive ) then return end
	if ( SysTime() > drive.stop ) then drive = nil return end
	if ( drive.attack ) then cmd:SetButtons( bit.bor( cmd:GetButtons(), IN_ATTACK ) ) end
	if ( drive.forward ) then
		cmd:SetButtons( bit.bor( cmd:GetButtons(), IN_FORWARD ) )
		cmd:SetForwardMove( 200 )
	end
end )

--
-- Lip sync: sample an entity's flex weights while it speaks. Movement means the mouth is
-- being driven.
--
local watches = {}

net.Receive( "pbs_audit_flex", function()
	local index = net.ReadUInt( 13 )
	local duration = net.ReadFloat()
	local label = net.ReadString()
	watches[ #watches + 1 ] = { index = index, stop = SysTime() + duration, label = label, samples = 0, min = {}, max = {} }
end )

hook.Add( "Think", "pbs_audit_flex", function()
	for i = #watches, 1, -1 do
		local w = watches[ i ]
		local ent = Entity( w.index )
		if ( IsValid( ent ) and ent.GetFlexNum ) then
			for f = 0, ent:GetFlexNum() - 1 do
				local v = ent:GetFlexWeight( f )
				w.min[ f ] = math.min( w.min[ f ] or v, v )
				w.max[ f ] = math.max( w.max[ f ] or v, v )
			end
			w.samples = w.samples + 1
		end

		if ( SysTime() > w.stop or !IsValid( ent ) ) then
			local moving, range = 0, 0
			for f, mx in pairs( w.max ) do
				local r = mx - w.min[ f ]
				if ( r > 0.05 ) then moving = moving + 1 end
				range = math.max( range, r )
			end
			Write( { k = "LC", what = "flex", label = w.label, ei = w.index, samples = w.samples, moving = moving, range = math.Round( range, 3 ) } )
			table.remove( watches, i )
		end
	end
end )

--
-- Closed captions on for the speech scenario, then restored.
--
local savedCaptions

net.Receive( "pbs_audit_cc", function()
	local on = net.ReadBool()
	local cvar = GetConVar( "closecaption" )
	if ( !cvar ) then return end
	if ( on ) then
		savedCaptions = cvar:GetString()
		RunConsoleCommand( "closecaption", "1" )
	elseif ( savedCaptions ) then
		RunConsoleCommand( "closecaption", savedCaptions )
		savedCaptions = nil
	end
end )

--
-- Screenshots into data/pbs_audit/shots/, taken in a render hook.
--
local pendingShot

net.Receive( "pbs_audit_capture", function()
	pendingShot = net.ReadString()
end )

hook.Add( "PostRender", "pbs_audit_capture", function()
	if ( !pendingShot ) then return end
	local name = pendingShot
	pendingShot = nil
	local data = render.Capture( { format = "jpg", x = 0, y = 0, w = ScrW(), h = ScrH(), quality = 70 } )
	if ( data ) then
		file.CreateDir( "pbs_audit/shots" )
		file.Write( "pbs_audit/shots/" .. PBSA.session .. "_" .. name .. ".jpg", data )
		Write( { k = "LC", what = "screenshot", name = name } )
	end
end )

concommand.Add( "pbs_audit_mark_cl", function( _, _, args )
	PBSA.Mark( "manual", { text = table.concat( args, " " ) } )
end )
