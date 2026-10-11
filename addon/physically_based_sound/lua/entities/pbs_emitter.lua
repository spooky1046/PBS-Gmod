-- Test emitter (plan A19): a radio prop that plays a sound in a loop or every few seconds,
-- through PBS or, with the A/B switch, through vanilla GMod sound. Place it behind walls,
-- around corners or far away to compare.
--
--   Spawnmenu: Entities > Physically Based Sound > PBS Test Emitter
--   Console:   pbs_emitter <sound> [interval seconds, 0 = loop] [sound level]
--   Use key:   switch it on or off

AddCSLuaFile()

ENT.Type = "anim"
ENT.Base = "base_anim"
ENT.PrintName = "PBS Test Emitter"
ENT.Category = "Physically Based Sound"
ENT.Spawnable = true
ENT.RenderGroup = RENDERGROUP_OPAQUE

local DEFAULT_SOUND = "vehicles/v8/v8_idle_loop1.wav"

function ENT:SetupDataTables()
	self:NetworkVar( "String", 0, "SoundName" )
	self:NetworkVar( "Float", 0, "Interval" )
	self:NetworkVar( "Int", 0, "Level" )
	self:NetworkVar( "Bool", 0, "Active" )
end

if ( SERVER ) then
	function ENT:Initialize()
		self:SetModel( "models/props_lab/citizenradio.mdl" )
		self:PhysicsInit( SOLID_VPHYSICS )
		self:SetMoveType( MOVETYPE_VPHYSICS )
		self:SetSolid( SOLID_VPHYSICS )
		self:SetUseType( SIMPLE_USE )
		local phys = self:GetPhysicsObject()
		if ( IsValid( phys ) ) then phys:Wake() end
		if ( self:GetSoundName() == "" ) then self:SetSoundName( DEFAULT_SOUND ) end
		if ( self:GetLevel() == 0 ) then self:SetLevel( 75 ) end
		self:SetActive( true )
	end

	function ENT:Use()
		self:SetActive( !self:GetActive() )
	end

	function ENT:SpawnFunction( ply, tr, class )
		if ( !tr.Hit ) then return end
		local ent = ents.Create( class )
		ent:SetPos( tr.HitPos + tr.HitNormal * 12 )
		ent:Spawn()
		ent:Activate()
		return ent
	end

	concommand.Add( "pbs_emitter", function( ply, _, args )
		if ( IsValid( ply ) and !ply:IsListenServerHost() and !ply:IsAdmin() ) then return end
		local tr = IsValid( ply ) and ply:GetEyeTrace()
		if ( !tr or !tr.Hit ) then return end
		local ent = ents.Create( "pbs_emitter" )
		ent:SetPos( tr.HitPos + tr.HitNormal * 12 )
		ent:SetSoundName( args[ 1 ] or DEFAULT_SOUND )
		ent:SetInterval( tonumber( args[ 2 ] ) or 0 )
		ent:SetLevel( tonumber( args[ 3 ] ) or 75 )
		ent:Spawn()
		ent:Activate()
		undo.Create( "PBS Test Emitter" )
			undo.AddEntity( ent )
			undo.SetPlayer( ply )
		undo.Finish()
	end )
	return
end

function ENT:Draw()
	self:DrawModel()
end

function ENT:StopAll()
	if ( self.pbsHandle ) then PBS.Engine.Stop( self.pbsHandle, 0.05 ) end
	if ( self.vanillaPatch ) then self.vanillaPatch:Stop() end
	self.pbsHandle, self.vanillaPatch, self.playing = nil, nil, nil
end

function ENT:Think()
	local name = self:GetSoundName()
	local interval = self:GetInterval()
	local level = self:GetLevel()
	local vanilla = !PBS.Engine or PBS.Engine.UseVanilla()
	local key = table.concat( { name, interval, level, tostring( vanilla ), tostring( self:GetActive() ) }, "|" )

	-- Anything changed: stop and start over.
	if ( key != self.playing ) then
		self:StopAll()
		self.playing = key
		self.nextPlay = 0
		if ( PBS.Engine ) then PBS.Engine.Preload( name ) end
	end
	if ( !self:GetActive() ) then return end

	local pos, vel = self:GetPos(), self:GetVelocity()

	if ( interval <= 0 ) then
		-- Looping sound.
		if ( vanilla ) then
			if ( !self.vanillaPatch ) then
				self.vanillaPatch = CreateSound( self, name )
				self.vanillaPatch:SetSoundLevel( level )
				self.vanillaPatch:Play()
			end
		else
			if ( !self.pbsHandle ) then
				self.pbsHandle = PBS.Engine.Play( name, pos, vel, { level = level, loop = true } )
			else
				PBS.Engine.Update( self.pbsHandle, pos, vel )
			end
		end
	elseif ( CurTime() >= ( self.nextPlay or 0 ) ) then
		-- Repeating one-shot.
		self.nextPlay = CurTime() + interval
		local played = !vanilla and PBS.Engine.Play( name, pos, vel, { level = level } )
		if ( !played ) then self:EmitSound( name, level ) end
	end

	self:SetNextClientThink( CurTime() )
	return true
end

function ENT:OnRemove()
	self:StopAll()
end
