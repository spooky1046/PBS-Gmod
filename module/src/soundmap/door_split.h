#pragma once

// Big doors (PBS 2, round 12, stage A): shut doors split rooms, and doors link to their doorways.
//
// The bake finds rooms where the air narrows (bake.h steps 3-4). A garage, hangar or shop whose door
// spans most of its front wall has no narrow place there, so it merges with what is outside: no
// doorway, and its door can't shut anything (reports/raw/r11b/big_doors.md: 46 % of the wide doors
// in the user's maps). So, after the rooms are found and before the portals:
//
//  - every door leaf of the door list, in its shut pose (thin boxes only), is a wall for a moment:
//    the air voxels in its box, grown half a voxel in its plane and at least a voxel thick;
//  - for each door (leaves that touch are one door: double doors, stacked shutters, a hangar's four
//    leaves) whose two sides are one room, the air on both sides is flooded at once, the smaller
//    front first, capped. When a side runs out, the shut door seals it off, and the part of each room
//    on that side that also lies beyond the door becomes a room of its own (pieces under
//    minRegionM3 are left alone). The portal step then makes the doorway in the door's plane;
//  - a door with another way round it, through other rooms, still parts the room it stands in when
//    that room alone has no way round it (a cinema hall with two ways in; beta11). A small piece it
//    cuts off (the strip of lobby in front of the doors) goes to the room it lies in;
//  - a door that doesn't seal is tried again with gaps of up to gapUnits next to its leaves closed
//    (a hangar door 35 units under its lintel). If that seals it, it still cuts, and the doorway
//    remembers how much of it the door covers (DoorCut::cover): shut, it passes the rest.
//
// Then SoundMap::LinkDoors (here too; at bake and at every load) links every leaf of a door to its
// doorway, and gives each leaf its share of the opening (Portal::doorShut), so a portal is as shut
// as the share of it its shut leaves cover (one leaf of a double door open: half open).

#include "sound_map.h"
#include "../geometry/world.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <vector>

namespace pbs::soundmap
{
    // The bake's air as the split sees it (bake.cpp fills it in).
    struct DoorSplitGrid
    {
        float voxel = 24.0f;
        Vec3 origin;                                // voxel (x, y, z) covers origin + (x, y, z) * voxel .. + voxel
        int nx = 0, ny = 0, nz = 0;
        // An air voxel's label word (nullptr: not air). The low 16 bits are its room (from 1); the
        // split marks voxels with bits 29-31 while it runs and clears them before it returns.
        std::function<uint32_t*( int x, int y, int z )> label;
        // Calls `visit` with every air voxel's label word (to count each room's voxels, once).
        std::function<void( const std::function<void( uint32_t& )>& visit )> forEach;
    };

    struct DoorSplitSettings
    {
        float minRegionM3 = 6.0f;                   // a piece cut off smaller than this stays in its room
        float gapUnits = 64.0f;                     // a gap next to a door this wide is closed for a second try
        float minCover = 0.5f;                      // ... and the door must still cover this much of the opening
        uint64_t floodCap = 2000000;                // voxels per door (both sides): more counts as "doesn't seal"
        uint64_t totalCap = 60000000;               // voxels for all doors of a map: the rest are not tried
    };

    struct DoorSplitResult
    {
        uint32_t rooms = 0;                         // the room count after the cuts
        uint32_t doorsTried = 0;                    // doors (groups of leaves) with one room on both sides
        uint32_t sealed = 0;                        // ... that sealed
        uint32_t sealedWithGap = 0;                 // ... of them only with a gap closed
        uint32_t sealedInRoom = 0;                  // ... of them only within the room they stand in
        uint32_t cuts = 0;                          // rooms made
        uint64_t voxelsFlooded = 0;
        double seconds = 0.0;
    };

    // The thin axis (0 x, 1 y, 2 z) of a door leaf that can shut an opening, or -1: a box at most
    // 0.35 of its middle side thick (or at most 24 units), its middle side at least 32.
    int DoorLeafAxis( const Door& door );

    // DoorLeafAxis of every door, with leaves narrower than 32 units counted when they belong to a
    // door of more than one leaf: leaves that touch (within 2 units) and share a thin axis, and
    // together span at least 32 units in both directions of their plane (an elevator's two 24-unit
    // halves; toska: 30 of them, whose car had no doorway).
    std::vector<int> DoorLeafAxes( const std::vector<Door>& doors );

    // Splits rooms at shut doors. Labels hold rooms 1..rooms; new rooms take the next ids (at most
    // 65000 in all). Each cut is added to `cuts`.
    DoorSplitResult SplitRoomsAtDoors( const DoorSplitGrid& grid, const std::vector<Door>& doors, const DoorSplitSettings& settings,
                                       uint32_t rooms, std::vector<DoorCut>& cuts, const std::atomic<bool>* cancel );

    // Links the map's doors (SoundMap::LinkDoors), and gives each door that found no doorway, though
    // it stands between two rooms, one of its own: its opening was too narrow for the cubes (a
    // 48-unit door at 32-unit cubes closes one time in four), so the rooms had no way between them and
    // the open door stayed shut to the ear. The opening is the door's box where rays through it find
    // the way clear; where the cubes found an opening just beside the door, that one moves to it (beta9).
    // map.doors must be set. Returns how many doors it helped; bake only.
    uint32_t AddDoorways( SoundMap& map, const geo::World& world );
}
