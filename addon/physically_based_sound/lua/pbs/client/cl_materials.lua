-- Acoustic materials (plan A14): which material each surface of the map is made of, and
-- what that material does to sound.
--
-- Values per material (three bands: 400 Hz, 2.5 kHz, 15 kHz):
--   absorption, scattering: used for reflections (M5).
--   transmission: fraction of sound energy that gets through a wall of `reference` metres.
--     Thicker walls lose 6 dB more per doubling (mass law), see acoustics/occlusion.cpp.
--   WALLS below: what a real wall lets through of quiet sounds, and what a floor of it weighs.
--
-- Sources: the absorption/scattering/transmission numbers of the first eleven are Steam
-- Audio's documented material presets (phonon.h, IPLMaterial). Steam Audio doesn't say how
-- thick those walls are; the `reference` thicknesses are PBS's assumption of a typical wall
-- of that material, noted per line. The rest are PBS estimates, also noted.
--
-- Everything here can be overridden in garrysmod/data/pbs/materials.json:
--   { "materials": { "concrete": { "transmission": [0.02, 0.003, 0.001], "reference": 0.25 } },
--     "surfaceprops": { "metalpanel": "metal" },
--     "textures": { "MAPS/MYMAP/WALL01": "brick" } }

PBS.Materials = PBS.Materials or {}
local M = PBS.Materials

M.list = {
	-- Scattering is higher than Steam Audio's presets (0.05): map rooms are emptier and smoother
	-- than real ones, and mirror-like walls made hallways flutter (round 8 feedback).
	--          absorption                 scat  transmission (energy)      reference m: why
	{ name = "generic",  absorption = { 0.10, 0.20, 0.30 }, scattering = 0.30, transmission = { 0.100, 0.050, 0.030 }, reference = 0.10 },  -- Steam Audio preset; unknown surfaces
	{ name = "brick",    absorption = { 0.03, 0.04, 0.07 }, scattering = 0.30, transmission = { 0.015, 0.015, 0.015 }, reference = 0.20 },  -- preset; a one-brick wall
	{ name = "concrete", absorption = { 0.05, 0.07, 0.08 }, scattering = 0.30, transmission = { 0.015, 0.002, 0.001 }, reference = 0.20 },  -- preset; a 20 cm wall
	{ name = "ceramic",  absorption = { 0.01, 0.02, 0.02 }, scattering = 0.10, transmission = { 0.060, 0.044, 0.011 }, reference = 0.01 },  -- preset; tiles (the wall behind is its own brush)
	{ name = "gravel",   absorption = { 0.60, 0.70, 0.80 }, scattering = 0.30, transmission = { 0.031, 0.012, 0.008 }, reference = 0.20 },  -- preset; ground, dirt, sand
	{ name = "carpet",   absorption = { 0.24, 0.69, 0.73 }, scattering = 0.30, transmission = { 0.020, 0.005, 0.003 }, reference = 0.01 },  -- preset; carpet, cloth
	{ name = "glass",    absorption = { 0.06, 0.03, 0.02 }, scattering = 0.10, transmission = { 0.060, 0.044, 0.011 }, reference = 0.006 }, -- preset; a window pane
	{ name = "plaster",  absorption = { 0.12, 0.06, 0.04 }, scattering = 0.30, transmission = { 0.056, 0.056, 0.004 }, reference = 0.015 }, -- preset; drywall / plaster board
	{ name = "wood",     absorption = { 0.11, 0.07, 0.06 }, scattering = 0.30, transmission = { 0.070, 0.014, 0.005 }, reference = 0.04 },  -- preset; a door, planks
	{ name = "metal",    absorption = { 0.20, 0.07, 0.06 }, scattering = 0.30, transmission = { 0.200, 0.025, 0.010 }, reference = 0.005 }, -- preset; sheet metal
	{ name = "rock",     absorption = { 0.13, 0.20, 0.24 }, scattering = 0.30, transmission = { 0.015, 0.002, 0.001 }, reference = 0.30 },  -- preset; rock, cliffs
	{ name = "foliage",  absorption = { 0.10, 0.20, 0.40 }, scattering = 0.40, transmission = { 0.700, 0.500, 0.400 }, reference = 1.00, open = true }, -- PBS estimate: mostly air
	{ name = "flesh",    absorption = { 0.20, 0.30, 0.40 }, scattering = 0.10, transmission = { 0.050, 0.020, 0.010 }, reference = 0.30 },  -- PBS estimate: water-like body
	{ name = "plastic",  absorption = { 0.05, 0.05, 0.05 }, scattering = 0.30, transmission = { 0.100, 0.050, 0.030 }, reference = 0.005 }, -- PBS estimate: thin shells, like generic
	{ name = "sky",      absorption = { 1.00, 1.00, 1.00 }, scattering = 0.00, transmission = { 0.000, 0.000, 0.000 }, reference = 1.00 },  -- PBS: the sky swallows sound
	{ name = "fence",    absorption = { 0.05, 0.05, 0.05 }, scattering = 0.50, transmission = { 0.640, 0.490, 0.360 }, reference = 1.00, open = true }, -- PBS estimate: chain link, grilles; as the module's own for brushes you can see through
	{ name = "water",    absorption = { 0.01, 0.01, 0.02 }, scattering = 0.10, transmission = { 0.010, 0.005, 0.001 }, reference = 1.00 },  -- PBS estimate (M6: underwater)
	{ name = "acoustic", absorption = { 0.50, 0.75, 0.80 }, scattering = 0.30, transmission = { 0.200, 0.080, 0.040 }, reference = 0.015 }, -- typical mineral fibre tiles of a hung ceiling (office, school, shop); what gets through is a PBS estimate
}

M.index = {}
for i, m in ipairs( M.list ) do M.index[ m.name ] = i end

-- beta15 (docs/BETA14_PLAN.md, A). The transmission above lets a voice next door through as if the walls
-- were cardboard. It stays for guns and explosions, whose loss must not hide them; speech and steps get
-- what follows, and what is between them in level something in between.
--   quiet: amplitude that gets through `reference` metres. Left out: the transmission's own numbers read
--     as amplitude, which doubles the loss in dB (20 cm of concrete: 36/54/60 dB; measured walls of that
--     weight have 43 to 63, engineeringtoolbox.com/sound-transmission-massive-walls-d_1409.html).
--   most: brushes are often far thicker than the wall they stand for; only this many times the reference
--     counts (for quiet sounds, and for a floor's weight).
--   density: kg/m3, for steps on the floor above (acoustics/wall_sound.h). skin: tiles and carpet lie on
--     a slab that is the same brush; its whole thickness counts, as concrete.
-- What isn't listed lets the same through of every sound.
M.WALLS = {
	generic  = { most = 0, density = 1000 },
	brick    = { most = 0, density = 1900, quiet = { 0.0141, 0.0025, 0.00126 } },
	concrete = { most = 0, density = 2300 },
	ceramic  = { most = 4, density = 2300, skin = true },
	gravel   = { most = 0, density = 1700 },
	carpet   = { most = 4, density = 2300, skin = true },
	glass    = { most = 2, density = 2500 },
	plaster  = { most = 4, density = 1000 },
	wood     = { most = 3, density = 600 },
	metal    = { most = 2, density = 7800, quiet = { 0.0251, 0.0126, 0.0057 } },
	rock     = { most = 0, density = 2600 },
	plastic  = { most = 4, density = 1000 },
	acoustic = { most = 4, density = 300 },
}

-- Source surfaceprops (scripts/surfaceproperties*.txt) -> PBS material.
M.surfaceprops = {
	concrete = "concrete", concrete_block = "concrete", asphalt = "concrete", pottery = "ceramic",
	rock = "rock", boulder = "rock", stone = "rock", gravel = "gravel",
	brick = "brick",
	tile = "ceramic", ceramic = "ceramic", porcelain = "ceramic",
	plaster = "plaster", drywall = "plaster", sheetrock = "plaster",
	wood = "wood", wood_crate = "wood", wood_plank = "wood", wood_panel = "wood", wood_box = "wood",
	wood_furniture = "wood", wood_solid = "wood", wood_lowdensity = "wood", wood_dense = "wood", ladder = "metal",
	metal = "metal", metalpanel = "metal", metal_box = "metal", metalvent = "metal", metalgrate = "fence",
	chainlink = "fence", solidmetal = "metal", metal_barrel = "metal", floating_metal_barrel = "metal",
	canister = "metal", combine_metal = "metal", computer = "metal", metalvehicle = "metal", strider = "metal",
	weapon = "metal", gunship = "metal", roller = "metal", popcan = "metal", paintcan = "metal",
	glass = "glass", glassbottle = "glass", combine_glass = "glass",
	dirt = "gravel", mud = "gravel", sand = "gravel", grass = "gravel", snow = "gravel", quicksand = "gravel", antlionsand = "gravel",
	carpet = "carpet", cloth = "carpet", paper = "carpet", cardboard = "carpet", upholstery = "carpet",
	rubber = "plastic", rubbertire = "plastic", plastic = "plastic", plastic_barrel = "plastic", plastic_box = "plastic",
	flesh = "flesh", alienflesh = "flesh", antlion = "flesh", bloodyflesh = "flesh", watermelon = "flesh",
	zombieflesh = "flesh", player = "flesh",
	foliage = "foliage", ceiling_tile = "acoustic",
	water = "water", wade = "water", slime = "water", ice = "glass",
}

-- Source MAT_ types (from util.GetSurfaceData) -> PBS material, when the name isn't listed.
local function ByMatType( t )
	if ( t == MAT_CONCRETE ) then return "concrete" end
	if ( t == MAT_METAL or t == MAT_VENT or t == MAT_COMPUTER ) then return "metal" end
	if ( t == MAT_GRATE ) then return "fence" end
	if ( t == MAT_WOOD ) then return "wood" end
	if ( t == MAT_GLASS ) then return "glass" end
	if ( t == MAT_TILE ) then return "ceramic" end
	if ( t == MAT_DIRT or t == MAT_SAND or t == MAT_GRASS or t == MAT_SNOW ) then return "gravel" end
	if ( t == MAT_PLASTIC ) then return "plastic" end
	if ( t == MAT_FOLIAGE ) then return "foliage" end
	if ( t == MAT_FLESH or t == MAT_BLOODYFLESH or t == MAT_ALIENFLESH or t == MAT_ANTLION ) then return "flesh" end
	if ( t == MAT_SLOSH ) then return "water" end
	return nil
end

-- Texture names without a usable $surfaceprop: guess from the name.
local NAME_HINTS = {
	{ "concrete", "concrete" }, { "cement", "concrete" }, { "brick", "brick" }, { "stone", "rock" }, { "rock", "rock" },
	{ "cliff", "rock" }, { "metal", "metal" }, { "steel", "metal" }, { "wood", "wood" }, { "glass", "glass" },
	{ "window", "glass" }, { "tile", "ceramic" }, { "plaster", "plaster" }, { "drywall", "plaster" }, { "carpet", "carpet" },
	{ "dirt", "gravel" }, { "grass", "gravel" }, { "sand", "gravel" }, { "gravel", "gravel" }, { "mud", "gravel" },
	{ "snow", "gravel" }, { "water", "water" }, { "foliage", "foliage" },
}

-- Hung ceilings, whatever type their texture carries (many say tile or plaster, and a room with a
-- ceiling of bathroom tiles rings five times as long).
local CEILING_NAMES = { "ceilingtile", "ceiling_tile", "tileceiling", "tile_ceiling" }

local overrides = { materials = {}, surfaceprops = {}, textures = {} }

function M.LoadOverrides()
	overrides = { materials = {}, surfaceprops = {}, textures = {} }
	local raw = file.Read( "pbs/materials.json", "DATA" )
	if ( !raw ) then return end
	local t = util.JSONToTable( raw )
	if ( !istable( t ) ) then
		MsgN( "[PBS] data/pbs/materials.json is not valid JSON; ignored" )
		return
	end
	overrides.materials = istable( t.materials ) and t.materials or {}
	overrides.surfaceprops = istable( t.surfaceprops ) and t.surfaceprops or {}
	overrides.textures = istable( t.textures ) and t.textures or {}
end

-- The material table with overrides applied, as the module expects it.
function M.Table()
	local out = {}
	for i, m in ipairs( M.list ) do
		local o = overrides.materials[ m.name ] or {}
		local w = M.WALLS[ m.name ]
		-- (A wall of the player's own numbers follows those, not ours.)
		local quiet = w and ( istable( o.transmission ) and o.transmission or w.quiet or m.transmission )
		out[ i ] = {
			name = m.name,
			absorption = istable( o.absorption ) and o.absorption or m.absorption,
			scattering = isnumber( o.scattering ) and o.scattering or m.scattering,
			transmission = istable( o.transmission ) and o.transmission or m.transmission,
			reference = isnumber( o.reference ) and o.reference or m.reference,
			open = m.open == true,
			quiet = istable( o.quiet ) and o.quiet or quiet or nil,
			most = isnumber( o.most ) and o.most or w and w.most or 0,
			density = isnumber( o.density ) and o.density or w and w.density or 1000,
			skin = w != nil and w.skin == true,
		}
	end
	return out
end

local function FromSurfaceProp( prop )
	if ( !isstring( prop ) or prop == "" ) then return nil end
	prop = string.lower( prop )
	local name = overrides.surfaceprops[ prop ] or M.surfaceprops[ prop ]
	if ( name and M.index[ name ] ) then return name end
	local idx = util.GetSurfaceIndex( prop )
	local data = idx and idx >= 0 and util.GetSurfaceData( idx )
	return data and ByMatType( data.material ) or nil
end

-- PBS material name for a brush texture or a "prop:<surfaceprop>" surface, and how it was
-- decided (for the report).
function M.Resolve( surface )
	local prop = string.match( surface, "^prop:(.*)$" )
	if ( prop ) then return FromSurfaceProp( prop ) or "generic", "prop" end

	local upper = string.upper( surface )
	local o = overrides.textures[ upper ] or overrides.textures[ surface ]
	if ( o and M.index[ o ] ) then return o, "override" end
	if ( upper == "TOOLS/TOOLSSKYBOX" or upper == "TOOLS/TOOLSSKYBOX2D" or string.find( upper, "^TOOLS/TOOLSSKY" ) ) then return "sky", "tool" end
	if ( string.find( upper, "^TOOLS/" ) ) then return "generic", "tool" end

	local lower = string.lower( surface )
	for _, h in ipairs( CEILING_NAMES ) do
		if ( string.find( lower, h, 1, true ) ) then return "acoustic", "name" end
	end
	local mat = Material( surface )
	if ( mat and !mat:IsError() ) then
		local name = FromSurfaceProp( mat:GetString( "$surfaceprop" ) )
		if ( name ) then return name, "surfaceprop" end
	end
	for _, h in ipairs( NAME_HINTS ) do
		if ( string.find( lower, h[ 1 ], 1, true ) ) then return h[ 2 ], "name" end
	end
	return "generic", "default"
end

-- Material indices (1-based) for the module, plus counts by material and by method.
function M.ResolveAll( surfaces )
	local indices, byMaterial, byMethod = {}, {}, {}
	for i, s in ipairs( surfaces ) do
		local name, how = M.Resolve( s )
		indices[ i ] = M.index[ name ] or 1
		byMaterial[ name ] = ( byMaterial[ name ] or 0 ) + 1
		byMethod[ how ] = ( byMethod[ how ] or 0 ) + 1
	end
	return indices, byMaterial, byMethod
end

function M.IndexOfSurfaceProp( prop )
	return M.index[ FromSurfaceProp( prop ) or "generic" ] or 1
end
