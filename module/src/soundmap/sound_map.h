#pragma once

// The sound map (PBS 2): a map's air divided into rooms joined by portals, baked once per map
// (soundmap/bake.h) and loaded at play time, like a navmesh for sound.
//
// - Rooms ("regions") are spaces you mostly see across: a room, a hall, a stretch of
//   corridor, a vent, the outdoors. Each knows its size, its surfaces and how long it rings.
// - Portals are where two rooms meet in a narrow place: a doorway, a corridor's mouth, a window,
//   a vent opening. Sound goes from room to room through them.
// - Doors, windows and breakables that sit in a portal are linked to it, so it can be open or
//   shut at play time.
//
// Every air cube (voxel) knows its room, so "which room is this point in" is one lookup.
// Methods: Haumont, Debeir and Sillion 2003 (volumetric cell-and-portal generation: watershed on
// a distance field); Turecki et al. 2016 (the same for 3D audio); see docs/PBS2_PLAN.md.

#include "../engine/types.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace pbs::soundmap
{
    // How a room's reverb is worked out (BakeRecord::acousticsVersion). Raise it when that changes in a
    // way RecomputeAcoustics follows at load. 2: the air at the bands' own frequencies.
    inline constexpr uint32_t kAcousticsVersion = 2;
    constexpr uint32_t kFormatVersion = 2;          // payload layout (2: a space per region); the cache key's kBakeVersion is separate
    constexpr int kBrick = 8;                       // voxels per brick edge
    constexpr int kBrickVoxels = kBrick * kBrick * kBrick;

    // The payload after round 12 (sound_map.cpp): it starts with kPayloadMagic and a layout number, so
    // the beta4 layout (kFormatVersion 2, which starts with the number 2) is still read; packed files
    // (Pack/Unpack) are compressed. Adding a field: put it at the END of its record (region, portal,
    // door, header) in Serialize and read it in Deserialize with `if ( rr.More() )`: older files then
    // leave it at its default, and nothing needs a new layout number or a re-bake.
    constexpr uint32_t kPayloadMagic = 0x4D534250;  // "PBSM"
    constexpr uint32_t kPayloadLayout = 1;
    // An Ultra file (round 13) is written as layout 2 so an older PBS refuses it ("made by a newer
    // PBS") instead of reading the fine grid and missing the coarse level that answers outside the
    // zones. Every other bake stays layout 1.
    constexpr uint32_t kPayloadLayoutUltra = 2;

    // Quality levels (round 12, stage C): what a bake was asked for.
    enum Quality : int32_t { kQualityUnknown = -1, kQualityFast = 0, kQualityNormal = 1, kQualityAccurate = 2, kQualityUltra = 3 };

    // What a bake was made with (round 12, B6), kept in its file. A newer PBS compares the versions
    // at load (soundmap_bindings.cpp):
    //  - geometry: how air, rooms and portals are found. Older: the bake still loads and works, but is
    //    "stale", and a new one is offered (or made, with "bake automatically") to replace it;
    //  - acoustics: how reverb is worked out from the rooms; redone at load from what the file keeps
    //    (each room's wall faces by material: RecomputeAcoustics), as are material changes;
    //  - doors: how doors are linked; they are linked at every load anyway (LinkDoors).
    struct BakeRecord
    {
        uint32_t geometryVersion = 0, acousticsVersion = 0, doorsVersion = 0;   // 0: unknown (a beta4 file)
        int32_t quality = kQualityUnknown;
        float voxelAsked = 0.0f;                    // the cube size asked for (SoundMap::voxel is the one used)
        uint32_t options = 0;                       // kOption* as asked
    };
    constexpr uint32_t kOptionGapRescue = 1, kOptionRayReverb = 2;

    // A material as the bake used it: by name (the material table can change order between
    // versions), with its absorption then.
    struct BakedMaterial
    {
        std::string name;
        float absorption[ 3 ] = { 0.1f, 0.1f, 0.1f };
    };

    struct Region
    {
        Vec3 mins, maxs, centroid;                  // Source units
        float volume = 0.0f;                        // m^3
        float surface = 0.0f;                       // m^2 of walls, floor and ceiling (openings not counted)
        float openings = 0.0f;                      // m^2 of portals and open sky
        float skyFraction = 0.0f;                   // of its boundary, open to the sky
        float absorption[ 3 ] = { 0, 0, 0 };        // mean of its walls, per band (low, mid, high)
        float reverbTime[ 3 ] = { 0, 0, 0 };        // s, Eyring, per band
        float meanFreePath = 0.0f;                  // m, 4V/S
        float peak = 0.0f;                          // units: the most open point's distance to a wall
        uint32_t voxels = 0;
        bool outdoor = false;
        // The acoustic space this cell belongs to (round 11): a hallway's stretches share one, so
        // the whole corridor rings as one room. A plain room is its own space. -1 before it is set.
        int space = -1;
        std::vector<int> portals;                   // indices into SoundMap::portals
        // Its boundary in voxel faces (round 12, for RecomputeAcoustics): against walls by material
        // (index into SoundMap::materials, faces), open to the sky, and open to another space.
        std::vector<std::pair<uint16_t, uint32_t>> wallFaces;
        uint32_t skyFaces = 0, openFaces = 0;
        // Round 12 (bake.cpp): a vent or duct, a tube of small cross-section (BakeSettings::ductMax*),
        // for the duct model; its mean cross-section (m^2, volume / length) and its length (m, the
        // longest side of its bounds). Indoors: covered by a roof (BakeSettings::coverSplit). Stored.
        bool duct = false;
        float crossSection = 0.0f, length = 0.0f;
        bool indoor = false;
    };

    // How many times its reverbTime a place outdoors really rings. The bake shortens Eyring's time by
    // ( 1 - sky ) squared, sky being the open sky's share of the boundary; that made up for a reverb that
    // was too loud there. The reverb's level is right now, and rays followed through streets, yards and
    // squares (smooth walls and rough ones) want ( 1 - sky ) to the half: with the square, a street was 2 to
    // 4 dB too quiet 0.1 to 0.2 s after a shot and 6 to 13 dB in the next tenth of a second.
    inline float OutdoorRing( const Region& r ) { return r.outdoor ? std::pow( std::max( 0.25f, 1.0f - r.skyFraction ), -1.5f ) : 1.0f; }

    struct Portal
    {
        int a = -1, b = -1;                         // regions it joins
        Vec3 center;                                // Source units
        Vec3 normal;                                // unit, from a towards b
        Vec3 axisU, axisV;                          // unit, the opening's long and short sides
        float width = 0.0f, height = 0.0f;          // units, along axisU and axisV
        float area = 0.0f;                          // m^2
        float saddle = 0.0f;                        // units: the opening's half-width (distance field)
        int door = -1;                              // the leaf that covers most of it (index into SoundMap::doors, or -1); display and back-compat
        // Every door leaf in this opening (double doors, shutters of several parts). Linked at load,
        // not stored (LinkDoors), so a door change never forces a re-bake.
        std::vector<int> doors;
        // Round 12: how much of the opening each of `doors` shuts when it is shut (their share of it;
        // together at most 1). The opening is open 1 - sum( doorShut * (1 - leaf open) ). Not stored.
        std::vector<float> doorShut;
        // A doorway a shut door cut at bake (door_split.h): how much of it the shut door covers
        // (1: it seals it; less: a gap beside it was closed to cut). 0: an ordinary portal. Stored.
        float doorCover = 0.0f;
        // On one of the map's own areaportals (round 12, A3): the map cut the rooms here, and when the
        // areaportal's outline is this one opening, its size and place are that outline, not the
        // cubes'. areaportalDoors: the map creation IDs (Door::entIndex) of the doors in this opening
        // that the map's areaportals open and shut with, matched at bake; meant for LinkDoors to
        // link whatever they cover (it doesn't read them yet). Stored.
        bool areaportal = false;
        std::vector<int> areaportalDoors;
    };

    struct Door
    {
        int entIndex = 0;                           // the door's map creation ID (the same every session)
        std::string classname;
        Vec3 mins, maxs;                            // world bounds when baked
    };

    // A shut door that cut a room in two at bake (round 12, door_split.h): the box of its leaves (and
    // of a gap closed beside them), its thin axis, and how much of the opening it covers. Used by
    // LinkDoors at bake to mark the doorway (Portal::doorCover); not stored.
    struct DoorCut
    {
        Vec3 mins, maxs;
        int axis = 0;                               // 0 x, 1 y, 2 z
        float cover = 1.0f;
        std::vector<int> doors;                     // its leaves (indices into SoundMap::doors)
    };

    struct BakeStats
    {
        float voxelSize = 0.0f;
        uint64_t airVoxels = 0;
        uint64_t solidVoxels = 0;
        uint32_t basins = 0;                        // before merging
        uint32_t skyboxes = 0;                      // 3D skyboxes left out
        uint32_t openMerges = 0;                    // rooms joined because their opening was most of their boundary
        uint32_t spaces = 0;                        // acoustic spaces (a hallway's stretches count as one)
        uint32_t doorsLinked = 0;                   // doors linked to at least one portal
        uint32_t doorsUnlinked = 0;                 // doors between two rooms that fell in no portal (missed)
        uint32_t doorsInRoom = 0;                   // doors with one room on both sides (or nothing behind them): no doorway to shut
        uint32_t doorsOther = 0;                    // things in the door list that shut nothing: drawers, crates, trains
        uint32_t doorCuts = 0;                      // rooms cut off by shut doors (round 12, door_split.h)
        double doorCutSeconds = 0.0;                // ... how long that took (not stored)
        // Doorways the cubes had closed (beta9, not stored): made from a door between two rooms
        // (door_split.h AddDoorways), and from a gap a clear ray leads through.
        uint32_t doorways = 0, gapDoorways = 0;
        // Round 12 (bake.cpp): cubes opened by the gap rescue; air left out as unreachable pockets
        // (cubes, places); the map's areaportals that became portals; ducts; indoor rooms.
        uint64_t rescuedVoxels = 0, pocketVoxelsLeftOut = 0;
        uint32_t pocketsLeftOut = 0, areaportals = 0, ducts = 0, indoorRooms = 0;
        double seconds = 0.0;
        double phaseSeconds[ 8 ] = {};              // air, distance, rooms, merge, split, portals, acoustics, doors
        uint64_t peakBytes = 0;                     // the bake's own estimate (bake.cpp)
        uint64_t processPeakBytes = 0;              // measured: the baker process's peak memory (0: baked in the game)
        // Ultra (round 13, soundmap/adaptive.h): the open air's cube size (0: one size, voxelSize), and
        // the air cubes of each pass (airVoxels is their sum: what the bake cost). Stored.
        float coarseVoxelSize = 0.0f;
        uint64_t fineAirVoxels = 0, coarseAirVoxels = 0;
    };

    class SoundMap
    {
    public:
        // Grid: voxel (x, y, z) covers origin + (x, y, z) * voxel .. + voxel.
        float voxel = 24.0f;
        Vec3 origin;
        int nx = 0, ny = 0, nz = 0;

        std::vector<Region> regions;
        std::vector<Portal> portals;
        std::vector<Door> doors;
        BakeStats stats;
        uint64_t mapChecksum = 0;
        BakeRecord record;                          // what it was made with (round 12)
        std::vector<BakedMaterial> materials;       // Region::wallFaces index these (empty in a beta4 file)
        std::vector<DoorCut> doorCuts;              // bake only (door_split.h), for LinkDoors; not stored
        // Ultra (round 13, adaptive cube sizes; soundmap/adaptive.h): the bake's zones (indoors, round
        // walls and doorways, vents) hold `voxel`-sized cubes; elsewhere, in the open air, a coarse
        // grid of coarseScale-times-larger cubes with the same origin answers. 0: one grid (every
        // other bake). VoxelRegion and RegionAt hide it: callers always ask in `voxel` cubes. Stored.
        int coarseScale = 0;
        static constexpr uint16_t kCoarseHere = 0xFFFF;   // a cube of a zone brick that the coarse grid answers for

        bool Empty() const { return regions.empty(); }

        // The region a point is in (-1: none). A point inside a wall or prop looks around it up
        // to `search` voxels for the nearest air (Ultra: then, where the coarse grid answers, up to
        // `search` of its cubes, as a bake at that size would).
        int RegionAt( Vec3 p, int search = 2 ) const;
        // Region id of a voxel (0: not air; else region index + 1).
        uint16_t VoxelRegion( int x, int y, int z ) const;

        // Building (soundmap/bake.cpp).
        void Allocate( float voxelSize, Vec3 gridOrigin, int sizeX, int sizeY, int sizeZ );
        void SetVoxelRegion( int x, int y, int z, uint16_t id );
        // Bricks whose voxels are all one room become a single entry, and empty parts of the grid
        // are dropped (round 12, B5: gm_construct at 16 units, 114 MB to about a third). Lookups give
        // the same answers before and after; Deserialize and the bake call it.
        void Compact();
        // Ultra's coarse level (round 13). AttachCoarse takes a grid of coarseScale * voxel cubes with
        // this one's origin (its VoxelRegion values are this map's region ids, no regions of its own).
        // MarkZoneBrick: that brick of this grid is the zones' (its cubes answer, kCoarseHere where
        // the coarse grid does); a brick not marked is the coarse grid's whole. Allocate clears both.
        void AttachCoarse( std::shared_ptr<SoundMap> coarse, int scale );
        void MarkZoneBrick( int bxi, int byi, int bzi );
        bool ZoneBrick( int bxi, int byi, int bzi ) const;
        const SoundMap* Coarse() const { return m_coarse.get(); }
        // Every air cube stored in this grid, f( x, y, z, region id ): this level only (not the coarse
        // grid's cubes, not kCoarseHere). For the bake's stitch and tests.
        void ForEachAir( const std::function<void( int x, int y, int z, uint16_t id )>& f ) const;
        // Renumbers every cube: id -> to[ id ] (0 and kCoarseHere stay; ids past `to` become 0).
        void RemapRegions( const std::vector<uint16_t>& to );
        // A whole brick of cubes at once (kBrickVoxels values, x fastest), read or written.
        void GetBrick( int bxi, int byi, int bzi, uint16_t* voxels ) const;
        void SetBrick( int bxi, int byi, int bzi, const uint16_t* voxels );
        int BricksX() const { return bx; }
        int BricksY() const { return by; }
        int BricksZ() const { return bz; }

        // Link each portal to the door leaves whose closed-pose box covers enough of its plane
        // (several leaves to one portal; the primary is the one that covers most), and give each
        // its share of the opening (Portal::doorShut). Leaves that touch are one door: all of them
        // link where one does. `doors` must already be set. Done at load so a door that spawns
        // open, or changes, never forces a re-bake. Fills stats.doorsLinked, doorsUnlinked,
        // doorsInRoom and doorsOther. (soundmap/door_split.cpp)
        void LinkDoors( float coverageMin = 0.25f );

        // What became of each entry of `doors` (the list has every func_door, prop, breakable and
        // physbox the server found that could shut something; most crates and drawers can't).
        enum class DoorUse : uint8_t { Linked, Missed, InRoom, Other };
        std::vector<DoorUse> DoorUses() const;

        // File payload (cache/cache_file.h wraps it with the checks). Deserialize also reads the
        // beta4 layout, checks every index against its array (the file may come from another
        // player: bake sharing), and compacts the grid.
        void Serialize( std::vector<uint8_t>& out ) const;
        bool Deserialize( const std::vector<uint8_t>& in, std::string& error );
        // The same, compressed (Windows' LZMS; round 12, B5): what the files hold. Unpack also takes
        // an uncompressed payload (a beta4 file). maxBytes caps the unpacked size.
        void Pack( std::vector<uint8_t>& out ) const;
        bool Unpack( const std::vector<uint8_t>& in, std::string& error, uint64_t maxBytes = 512ull << 20 );

        // Reverb again from the walls the file keeps (Region::wallFaces), with the materials as they
        // are now (by name; ones not given keep their baked absorption): a material or reverb-maths
        // change never forces a re-bake (round 12, B6). Each space's reverb time is scaled by the
        // ratio of its Eyring time with the new materials to that with the baked ones, so whatever
        // the bake measured (rays, Eyring) follows the change. False when nothing changed (or the
        // file has no wall record).
        bool RecomputeAcoustics( const std::vector<BakedMaterial>& now );

        uint64_t MemoryBytes() const;

    private:
        // The grid in two levels (round 12): superbricks of kSuper^3 bricks, each either absent (no
        // air) or a block of brick entries; a brick entry is a brick of voxels (>= 0, its index in
        // m_bricks) or, when all its voxels are one room, that room (-(id + 1); -1 is no air).
        static constexpr int kSuper = 8;
        int bx = 0, by = 0, bz = 0;                 // bricks per axis
        int sx = 0, sy = 0, sz = 0;                 // superbricks per axis
        std::vector<int32_t> m_top;                 // per superbrick: -1 or the first of its entries in m_mid
        std::vector<int32_t> m_mid;                 // kSuper^3 brick entries per present superbrick
        std::vector<uint16_t> m_bricks;             // kBrickVoxels per stored brick

        int32_t* Entry( int bxi, int byi, int bzi, bool create );
        int32_t EntryAt( int bxi, int byi, int bzi ) const;
        void PutBrick( int bxi, int byi, int bzi, const uint16_t* voxels );   // reading files
        bool DeserializeV2( const std::vector<uint8_t>& in, std::string& error );
        bool SoundRooms( std::string& error ) const;   // regions and portals just read are usable

        // Ultra's coarse level (round 13): the grid (shared by copies: it never changes once made) and
        // a bit per brick of this grid: the zones'.
        std::shared_ptr<SoundMap> m_coarse;
        std::vector<uint64_t> m_zone;
        uint16_t VoxelRegionZoned( int x, int y, int z ) const;
        bool CoarseAnswers( int x, int y, int z ) const;   // this cube is the coarse grid's (out of the zones)
        void AppendCoarse( std::vector<uint8_t>& out ) const;
        bool ReadCoarse( const uint8_t* data, size_t size, size_t& at, int scale, std::string& error );
    };
}
