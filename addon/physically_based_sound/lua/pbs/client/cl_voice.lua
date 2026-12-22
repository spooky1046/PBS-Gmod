-- Voice chat and videos (beta14). The game plays these itself (voice chat, and the web pages
-- Media Player shows): PBS can't get at their sound, only at how loud they are. So walls, shut
-- doors and the way round them make them quieter, and your hearing after a blast does too, but
-- they don't sound muffled and don't ring in the room.
-- The Cinema gamemodes need nothing: a theater's film plays only for who is in that theater.

local Voice = {}
PBS.Voice = Voice

local walls = CreateClientConVar( "pbs_voice_walls", "1", true, false, "Walls make voice chat quieter: 0 off, 1 voices the server plays from the player (proximity voice), 2 every voice.", 0, 2 )
local media = CreateClientConVar( "pbs_media_walls", "1", true, false, "Walls make Media Player's screens and radios quieter.", 0, 1 )
local deafVoice = CreateClientConVar( "pbs_deaf_voice", "1", true, false, "Deafness silences voice chat too.", 0, 1 )

local function Hearing()
	return PBS.module and PBS.module.Hearing and PBS.module.Hearing() or 1
end

-- Does the server play this one's voice from where they are (3D)? Only the gamemode there knows
-- (PlayerCanHearPlayersVoice), so it is asked when they talk, and again every 5 seconds.
local asked, in3D = {}, {}
local function Is3D( ply )
	local now = SysTime()
	local a = asked[ ply ]
	if ( ( !a or now > a ) and util.NetworkStringToID( "pbs_voice" ) != 0 ) then
		asked[ ply ] = now + ( in3D[ ply ] == nil and 1 or 5 )
		net.Start( "pbs_voice" )
			net.WriteUInt( ply:EntIndex(), 8 )
		net.SendToServer()
	end
	return in3D[ ply ] == true
end
net.Receive( "pbs_voice", function()
	local ply = Entity( net.ReadUInt( 8 ) )
	local yes = net.ReadBool()
	if ( IsValid( ply ) and ply:IsPlayer() ) then in3D[ ply ] = yes end
end )

-- Whether walls are to matter to voices at all.
function Voice.WallsWanted() return walls:GetInt() > 0 end

-- How much of this one's voice the world lets through to you, 0..1.
function Voice.Walls( ply )
	local mode, epvc = walls:GetInt(), PBS.Compat.EpvcWalls()
	if ( mode == 0 or epvc == false or !ply:Alive() or !LocalPlayer():Alive() ) then return 1 end
	if ( !epvc and mode == 1 and !Is3D( ply ) ) then return 1 end
	return PBS.Compat.VoiceFactor( ply )
end

-- What makes a voice quieter goes on top of the player's own volume (yours to set in the scoreboard)
-- where nobody else sees it: the scoreboard and other addons read and set their own as ever. (They
-- used to read the lowered one: a friend behind a wall turned up a notch became quieter, for good.)
local voices = {}   -- [ply] = { own, factor, wall }: who is quieter now
local spoke = {}    -- [ply] = when they last spoke
local PLAYER = FindMetaTable( "Player" )
PBS.gameVoice = PBS.gameVoice or { set = PLAYER.SetVoiceVolumeScale, get = PLAYER.GetVoiceVolumeScale }   -- once, whatever is reloaded
local set, get = PBS.gameVoice.set, PBS.gameVoice.get
PLAYER.SetVoiceVolumeScale = function( ply, volume, ... )
	local v = voices[ ply ]
	if ( !v or !isnumber( volume ) ) then return set( ply, volume, ... ) end
	v.own = math.Clamp( volume, 0, 1 )
	return set( ply, v.own * v.factor, ... )
end
PLAYER.GetVoiceVolumeScale = function( ply, ... )
	local v = voices[ ply ]
	return v and v.own or get( ply, ... )
end
-- The volume the game plays this voice at, with PBS's part in it.
function Voice.Volume( ply ) return get( ply ) end

local function SetFactor( ply, factor, wall )
	local v = voices[ ply ]
	if ( !v ) then
		if ( factor >= 0.999 ) then return end
		v = { own = get( ply ), factor = factor }   -- at once: they only start to speak now
		voices[ ply ] = v
	else
		-- Over about a tenth of a second (it is set 20 times a second), so nothing jumps.
		v.factor = v.factor + ( factor - v.factor ) * 0.4
		if ( factor >= 0.999 and v.factor >= 0.99 ) then Voice.Forget( ply ) return end
	end
	v.wall = wall
	set( ply, v.own * v.factor )
end

-- Their own volume again. The game keeps a volume for someone who leaves and comes back.
function Voice.Forget( ply )
	local v = voices[ ply ]
	voices[ ply ] = nil
	if ( v and IsValid( ply ) ) then set( ply, v.own ) end
end

local function Restore()
	for _, ply in ipairs( table.GetKeys( voices ) ) do Voice.Forget( ply ) end
end

PBS.Timer( "pbs_voice", 0.05, function()
	if ( PBS.Engine.UseVanilla() ) then if ( next( voices ) ) then Restore() end return end
	local me = LocalPlayer()
	if ( !IsValid( me ) ) then return end
	local hearing = deafVoice:GetBool() and math.Clamp( Hearing(), 0, 1 ) or 1
	for _, ply in ipairs( player.GetAll() ) do
		if ( ply != me ) then
			-- Who is silent needs no look at the walls; after a second they have their own volume back.
			local wall, now = 1, SysTime()
			if ( ply:IsSpeaking() ) then
				wall, spoke[ ply ] = Voice.Walls( ply ), now
			elseif ( voices[ ply ] and now - ( spoke[ ply ] or 0 ) < 1 ) then
				wall = voices[ ply ].wall or 1
			end
			SetFactor( ply, hearing * wall, wall )
		end
	end
end )

PBS.Hook( "EntityRemoved", "pbs_voice", function( ent )
	if ( !ent:IsPlayer() ) then return end
	Voice.Forget( ent )
	asked[ ent ], in3D[ ent ], spoke[ ent ] = nil, nil, nil
end )

-- Media Player (workshop 546392647) sets each screen's volume five times a second from its own
-- slider, MediaPlayer.Volume(). While it does so for one screen, that answers with what the walls
-- leave of it; the slider and the menu keep showing yours.
local function MediaFactor( mp )
	local ent = mp.Entity
	if ( !IsValid( ent ) or !PBS.Engine or PBS.Engine.UseVanilla() ) then return 1 end
	local f = math.Clamp( Hearing(), 0, 1 )
	if ( media:GetBool() ) then f = f * PBS.Compat.Through( ent, ent:WorldSpaceCenter() ) end
	-- Sound files and streams get the square root of the volume from it (services/audiofile), videos all of it.
	local playing = isfunction( mp.GetMedia ) and mp:GetMedia()
	if ( playing and IsValid( playing.Channel ) ) then f = f * f end
	return f
end

local function WrapMedia()
	if ( !istable( MediaPlayer ) or !istable( MediaPlayer.List ) or !isfunction( MediaPlayer.Volume ) ) then return end
	for _, mp in pairs( MediaPlayer.List ) do
		if ( !rawget( mp, "pbsWrapped" ) and isfunction( mp.Think ) ) then
			mp.pbsWrapped = true
			local think = mp.Think
			mp.Think = function( self, ... )
				local f = MediaFactor( self )
				if ( f >= 0.999 ) then return think( self, ... ) end
				local own = MediaPlayer.Volume
				MediaPlayer.Volume = function( volume )
					if ( volume != nil ) then return own( volume ) end
					return ( own() or 0 ) * f
				end
				local ok, err = pcall( think, self, ... )
				MediaPlayer.Volume = own
				if ( !ok ) then error( err, 0 ) end
			end
		end
	end
end
PBS.Timer( "pbs_media", 1, WrapMedia )

hook.Add( "PBS_Deactivated", "pbs_voice", Restore )
hook.Add( "ShutDown", "pbs_voice", Restore )
