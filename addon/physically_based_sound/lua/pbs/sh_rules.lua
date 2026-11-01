-- Which sounds PBS takes over, and which stay vanilla (plan A5.4). Shared by the server
-- relay and client-side capture so both realms decide the same way.

PBS.Rules = PBS.Rules or {}
local Rules = PBS.Rules

-- M3 decision (plan A13): NPC speech is taken over. The original vanilla line keeps playing
-- at -60 dB so lip sync and captions still work (the mouth follows the wave data, not the
-- volume: tested in M3 at 1% volume).
local takeSpeech = CreateConVar( "pbs_take_speech", "1", { FCVAR_ARCHIVE, FCVAR_REPLICATED }, "Take over NPC speech (a quiet vanilla copy keeps lip sync and captions working)." )
Rules.SPEECH_VANILLA_VOLUME = 0.001

function Rules.TakeSpeech() return takeSpeech:GetBool() end

-- Physics impacts as loud as their energy (server/sv_impacts.lua). Replicated so the settings
-- window can show it.
CreateConVar( "pbs_impacts", "1", { FCVAR_ARCHIVE, FCVAR_REPLICATED }, "Physics impacts as loud as their energy: a heavy door slammed into a wall carries down the hallway." )
-- Bullets that pass near you crack (supersonic) or whizz (server/sv_nearmiss.lua).
CreateConVar( "pbs_nearmiss", "1", { FCVAR_ARCHIVE, FCVAR_REPLICATED }, "Bullets passing near a player crack or whizz past them." )


local SND_CHANGE_VOL, SND_CHANGE_PITCH, SND_STOP, SND_STOP_LOOPING = 1, 2, 4, 32
Rules.SND_CHANGE = bit.bor( SND_CHANGE_VOL, SND_CHANGE_PITCH )
Rules.SND_STOPS = bit.bor( SND_STOP, SND_STOP_LOOPING )

local function SoundChars( name )
	return string.match( name or "", "^[%*%?!#><%^@%)}]*" ) or ""
end

-- "take" or the reason the sound stays vanilla.
function Rules.Classify( data )
	local name = data.SoundName or ""
	if ( name == "" ) then return "noname" end
	if ( name == "invalid.wav" ) then return "sentence" end   -- sentences arrive like this (M0 audit)

	local chars = SoundChars( name )
	if ( string.find( chars, "!", 1, true ) ) then return "sentence" end
	if ( string.find( chars, "?", 1, true ) ) then return "uservoice" end
	if ( data.Channel == CHAN_VOICE or data.Channel == CHAN_VOICE2 ) then return "speech" end

	-- Level 0 plays everywhere without position (announcers, music): leave it alone.
	if ( data.SoundLevel == 0 ) then return "everywhere" end

	-- UI sounds have no entity and no position.
	local ent = data.Entity
	local hasEntity = IsValid( ent ) or ent == game.GetWorld()
	if ( !hasEntity and ( !data.Pos or data.Pos == vector_origin ) ) then return "ui" end

	return "take"
end

function Rules.IsChange( flags )
	return bit.band( flags or 0, Rules.SND_CHANGE ) != 0
end

function Rules.IsStop( flags )
	return bit.band( flags or 0, Rules.SND_STOPS ) != 0
end

-- Where a sound is: its explicit position, else its entity's.
function Rules.Position( data )
	if ( data.Pos and data.Pos != vector_origin ) then return data.Pos end
	local ent = data.Entity
	if ( IsValid( ent ) ) then return ent:GetPos() end
	return data.Pos or vector_origin
end

function Rules.EntityIndex( ent )
	if ( IsValid( ent ) ) then return ent:EntIndex() end
	return 0
end

-- Does this sound loop? A wave loops when it has cue points or a sampler loop, as Source plays
-- it (the module reads the same chunks: sound_bank.cpp ReadLoopPoints). The server reads only
-- the chunk headers, once per file. A soundscript loops when any of its waves does.
local loopCache = {}
local function WaveLoops( path )
	local cached = loopCache[ path ]
	if ( cached != nil ) then return cached end
	local loops = false
	local f = file.Open( "sound/" .. path, "rb", "GAME" )
	if ( f ) then
		local size = f:Size()
		if ( size >= 12 and f:Read( 4 ) == "RIFF" ) then
			f:Seek( 12 )
			local guard = 0
			while ( f:Tell() + 8 <= size and guard < 64 ) do
				guard = guard + 1
				local id, len = f:Read( 4 ), f:ReadULong()
				if ( !id or !len ) then break end
				local body = f:Tell()
				if ( id == "cue " and len >= 4 and f:ReadULong() > 0 ) then loops = true break end
				-- A 'smpl' loop counts only when its first loop's dwType is 0, 1 or 2 (the loop
				-- types Source understands). FL Studio stamps one-shot exports with a whole-file
				-- loop of type 0x400 (Nosey/Bon footsteps, Bon_kill.wav): an editor marker, not a
				-- loop, so it is ignored. Must agree with sound_bank.cpp ReadLoopPoints.
				if ( id == "smpl" and len >= 36 + 24 ) then   -- header + one loop, as the module requires
					f:Seek( body + 28 )
					if ( ( f:ReadULong() or 0 ) > 0 ) then
						f:Seek( body + 36 + 4 )   -- first loop's dwType
						local loopType = f:ReadULong() or 0
						if ( loopType == 0 or loopType == 1 or loopType == 2 ) then loops = true break end
					end
				end
				f:Seek( body + len + len % 2 )
			end
		end
		f:Close()
	end
	loopCache[ path ] = loops
	return loops
end

function Rules.Loops( name )
	if ( !isstring( name ) or name == "" ) then return false end
	local clean = string.gsub( string.gsub( name, "^[%*%?!#><%^@%)}]+", "" ), "\\", "/" )
	if ( string.match( string.lower( clean ), "%.wav$" ) ) then return WaveLoops( string.lower( clean ) ) end
	if ( string.find( clean, ".", 1, true ) ) then return false end   -- mp3 and ogg don't loop in Source
	local props = sound.GetProperties( clean )
	local waves = props and props.sound
	if ( isstring( waves ) ) then waves = { waves } end
	for _, w in ipairs( istable( waves ) and waves or {} ) do
		if ( isstring( w ) and Rules.Loops( w ) ) then return true end
	end
	return false
end
