#pragma once

// Reads the parts of a Source BSP (version 19-21) that PBS needs: brushes and their planes,
// which brushes belong to which model (the world is model 0, brush entities are the rest),
// texture names, displacements, static props and brush entities (plan A14).
//
// The Lua side reads the lump bytes through GMod's file system (so workshop maps work) and
// hands them over lump by lump; nothing here touches the disk.
//
// Layouts follow the Source SDK 2013 public headers (public/bspfile.h, gamebspfile.h).

#include "../engine/types.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace pbs::geo
{
    enum LumpIndex : int
    {
        LUMP_ENTITIES = 0,
        LUMP_PLANES = 1,
        LUMP_TEXDATA = 2,
        LUMP_VERTEXES = 3,
        LUMP_NODES = 5,
        LUMP_TEXINFO = 6,
        LUMP_FACES = 7,
        LUMP_LEAFS = 10,
        LUMP_EDGES = 12,
        LUMP_SURFEDGES = 13,
        LUMP_MODELS = 14,
        LUMP_LEAFBRUSHES = 17,
        LUMP_BRUSHES = 18,
        LUMP_BRUSHSIDES = 19,
        LUMP_DISPINFO = 26,
        LUMP_DISP_VERTS = 33,
        LUMP_AREAPORTALS = 21,
        LUMP_GAME_LUMP = 35,
        LUMP_CLIPPORTALVERTS = 41,
        LUMP_TEXDATA_STRING_DATA = 43,
        LUMP_TEXDATA_STRING_TABLE = 44,
        kNumLumps = 64,
    };

    // The lumps PBS reads, for the Lua side to fetch.
    inline constexpr int kNeededLumps[] = {
        LUMP_ENTITIES, LUMP_PLANES, LUMP_TEXDATA, LUMP_VERTEXES, LUMP_NODES, LUMP_TEXINFO, LUMP_FACES,
        LUMP_LEAFS, LUMP_EDGES, LUMP_SURFEDGES, LUMP_MODELS, LUMP_LEAFBRUSHES, LUMP_BRUSHES,
        LUMP_BRUSHSIDES, LUMP_DISPINFO, LUMP_DISP_VERTS, LUMP_GAME_LUMP, LUMP_TEXDATA_STRING_DATA,
        LUMP_TEXDATA_STRING_TABLE,
    };
    // Lumps read when present (round 12): a map without them, or with them compressed, still
    // loads. Not part of the map's version hash (map_bindings.cpp), so saved bakes stay valid.
    inline constexpr int kOptionalLumps[] = { LUMP_AREAPORTALS, LUMP_CLIPPORTALVERTS };

    // Brush contents (bspflags.h).
    enum Contents : uint32_t
    {
        CONTENTS_SOLID = 0x1,
        CONTENTS_WINDOW = 0x2,
        CONTENTS_GRATE = 0x8,
        CONTENTS_SLIME = 0x10,
        CONTENTS_WATER = 0x20,
        CONTENTS_PLAYERCLIP = 0x10000,
        CONTENTS_MONSTERCLIP = 0x20000,
    };

    // Texinfo flags (bspflags.h).
    enum SurfFlags : int
    {
        SURF_SKY2D = 0x2,
        SURF_SKY = 0x4,
        SURF_NODRAW = 0x80,
    };

    struct LumpData
    {
        int fileOffset = 0;   // where the lump starts in the .bsp (game lump offsets are absolute)
        int version = 0;
        int uncompressedSize = 0;   // fourCC field: non-zero means the lump is LZMA-compressed
        std::vector<uint8_t> bytes;
    };

    struct Plane { Vec3 normal; float dist = 0.0f; };
    struct BrushSide { uint16_t plane = 0; int16_t texinfo = -1; int16_t dispinfo = -1; bool bevel = false; };
    struct Brush { int firstSide = 0; int numSides = 0; uint32_t contents = 0; };
    struct TexInfo { int flags = 0; int texdata = -1; };
    struct Model { Vec3 mins, maxs, origin; int headnode = 0; };
    struct Node { int plane = 0; int children[ 2 ] = { 0, 0 }; };
    struct Leaf { uint32_t contents = 0; uint16_t firstLeafBrush = 0, numLeafBrushes = 0; };
    struct Face { int firstEdge = 0; int numEdges = 0; int texinfo = -1; int dispinfo = -1; };
    struct DispInfo { Vec3 start; int vertStart = 0; int power = 0; uint32_t contents = 0; int mapFace = 0; };
    struct DispVert { Vec3 vec; float dist = 0.0f; };

    struct StaticProp
    {
        Vec3 origin;
        Vec3 angles;      // pitch, yaw, roll in degrees
        int model = 0;    // index into Bsp::propModels
        int solid = 0;    // SOLID_NONE 0, SOLID_BBOX 2, SOLID_VPHYSICS 6
    };

    // A brush entity from the entity lump: anything with "model" "*N".
    struct BrushEntity
    {
        std::string classname;
        std::string targetname;
        int model = 0;
        int solidity = 0;   // func_brush: 0 toggle, 1 never solid, 2 always solid
        // An output of the map turns it on or off (Enable, Disable, Toggle), or it starts off: a
        // func_brush like that is a door, not a wall (round 12, world.cpp).
        bool toggled = false;
        Vec3 origin;
        Vec3 angles;
    };

    // A map's own areaportal (func_areaportal, func_areaportalwindow): the exact outline of a
    // doorway or window the mapper sealed one area of the map from the next with (round 12, A3).
    // From lump 21 (dareaportal_t, once per side: the first is kept) and lump 41 (its outline).
    struct AreaPortal
    {
        int key = 0;                        // the entity's "portalnumber"
        bool window = false;                // func_areaportalwindow (its target is a fade brush, not a door)
        std::string target;                 // func_areaportal: the door that opens and shuts it
        Vec3 normal;                        // unit, of its plane
        std::vector<Vec3> polygon;          // its outline, convex, in its plane
        std::vector<std::pair<Vec3, Vec3>> targetBoxes;   // the target's brush entities (all with its name), Hammer pose bounds
    };

    struct Bsp
    {
        int version = 0;
        std::vector<Plane> planes;
        std::vector<BrushSide> sides;
        std::vector<Brush> brushes;
        std::vector<TexInfo> texinfo;
        std::vector<int> texdataName;          // texdata -> index into textureNames
        std::vector<std::string> textureNames;
        std::vector<Model> models;
        std::vector<Node> nodes;
        std::vector<Leaf> leafs;
        std::vector<uint16_t> leafBrushes;
        std::vector<Vec3> vertices;
        std::vector<std::array<uint16_t, 2>> edges;
        std::vector<int> surfEdges;
        std::vector<Face> faces;
        std::vector<DispInfo> dispInfos;
        std::vector<DispVert> dispVerts;
        std::vector<std::string> propModels;
        std::vector<StaticProp> props;
        std::vector<BrushEntity> brushEntities;
        // Point entities the sound map needs: where the 3D skybox's camera is (that box of scenery
        // is not a place anyone can be), where players spawn and where the map teleports them to
        // (beta9: often into a hall of its own, sealed off from the rest).
        std::vector<Vec3> skyCameras;
        std::vector<Vec3> spawnPoints;
        std::vector<Vec3> teleports;
        std::vector<AreaPortal> areaPortals;
        int staticPropVersion = 0;
        std::vector<std::string> warnings;   // non-fatal problems (e.g. compressed static props)

        // Brushes of each model, found by walking the model's BSP tree.
        std::vector<std::vector<int>> modelBrushes;

        // Texture name of a brush side, or "" when it has none.
        const std::string& SideTexture( const BrushSide& side ) const;
        int SideFlags( const BrushSide& side ) const;
    };

    // Parses the lumps. version is the BSP header's version.
    bool ParseBsp( int version, const std::array<LumpData, kNumLumps>& lumps, Bsp& out, std::string& error );

    // Parses a whole .bsp file in memory (offline tests and tools).
    bool ParseBspFile( const std::vector<uint8_t>& file, Bsp& out, std::string& error );
}
