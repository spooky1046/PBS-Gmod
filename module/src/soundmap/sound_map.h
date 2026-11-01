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

#include <cstdint>
#include <string>
#include <vector>

namespace pbs::soundmap
{
    constexpr uint32_t kFormatVersion = 2;          // payload layout (2: a space per region); the cache key's kBakeVersion is separate
    constexpr int kBrick = 8;                       // voxels per brick edge
    constexpr int kBrickVoxels = kBrick * kBrick * kBrick;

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
    };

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
        // Every door leaf in this opening (double doors): the opening is as open as its most open
        // leaf. Linked at load, not stored (LinkDoors), so a door change never forces a re-bake.
        std::vector<int> doors;
    };

    struct Door
    {
        int entIndex = 0;                           // the door's map creation ID (the same every session)
        std::string classname;
        Vec3 mins, maxs;                            // world bounds when baked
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
        uint32_t doorsUnlinked = 0;                 // doors that fell in no portal (reported, round 11 A6)
        double seconds = 0.0;
        double phaseSeconds[ 8 ] = {};              // air, distance, rooms, merge, split, portals, acoustics, doors
        uint64_t peakBytes = 0;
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

        bool Empty() const { return regions.empty(); }

        // The region a point is in (-1: none). A point inside a wall or prop looks around it up
        // to `search` voxels for the nearest air.
        int RegionAt( Vec3 p, int search = 2 ) const;
        // Region id of a voxel (0: not air; else region index + 1).
        uint16_t VoxelRegion( int x, int y, int z ) const;

        // Building (soundmap/bake.cpp).
        void Allocate( float voxelSize, Vec3 gridOrigin, int sizeX, int sizeY, int sizeZ );
        void SetVoxelRegion( int x, int y, int z, uint16_t id );

        // Link each portal to the door leaves whose closed-pose box covers enough of its plane
        // (several leaves to one portal; the primary is the one that covers most). `doors` must
        // already be set. Done at load so a door that spawns open, or changes, never forces a
        // re-bake. Fills stats.doorsLinked / doorsUnlinked. (soundmap/bake.cpp)
        void LinkDoors( float coverageMin = 0.25f );

        // File payload (cache/cache_file.h wraps it with the checks).
        void Serialize( std::vector<uint8_t>& out ) const;
        bool Deserialize( const std::vector<uint8_t>& in, std::string& error );

        uint64_t MemoryBytes() const;

    private:
        int bx = 0, by = 0, bz = 0;                 // bricks per axis
        std::vector<int32_t> m_brickIndex;          // -1: no air in it
        std::vector<uint16_t> m_bricks;             // kBrickVoxels per allocated brick
    };
}
