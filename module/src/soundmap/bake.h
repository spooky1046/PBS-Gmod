#pragma once

// Baking a sound map (PBS 2, milestone 1): from the map's solids to rooms and portals.
//
//  1 Air: voxels where you can be, flood-filled from spawn points through everything that isn't
//    solid; open air more than capHeight above the highest surface below it counts as sky.
//  2 Clearance: each air voxel's distance to the nearest wall in its horizontal slice.
//  3 Rooms: watershed from the most open points down (Haumont 2003; existing rooms grow first at
//    each level, as in Turecki 2016, so flat corridors don't split at random).
//  4 Merge: two neighbouring basins stay apart only where they meet in a narrow place: a doorway
//    (opening at most doorwayRatio of the smaller room's clearance). Then corridors are cut out of
//    rooms by thickness (the widest disc of air each voxel sits in), across watershed rooms where
//    both sides are thin (a hallway drains into the rooms at both ends, but is one corridor).
//  5 Split: long corridors (tubes) become stretches of segmentM, so a path along a winding
//    corridor follows it.
//  6 Portals: where two rooms touch; each connected patch is one portal, with its size and facing.
//  7 Acoustics: thin cells that meet over their full cross-section form one acoustic space (a
//    hallway's stretches); per space volume, surfaces by material, openings (not its own joints),
//    reverb time (Eyring) per band, shared by all its cells.
//  8 Doors: door leaves whose closed-pose box covers enough of a portal's plane are linked to it
//    (several per portal); done again at every load (SoundMap::LinkDoors).
//
// Runs on the calling thread (the module runs it on a low-priority worker); cancellable.

#include "sound_map.h"
#include "../acoustics/occlusion.h"
#include "../geometry/world.h"

#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace pbs::soundmap
{
    struct BakeSettings
    {
        float voxel = 24.0f;                 // units (0.6 m); Fine 16, Coarse 32
        float capHeight = 1024.0f;           // units of open air kept above the highest surface
        float doorwayRatio = 0.7f;           // two rooms stay apart where they meet this much narrower than the narrower one
        // Corridors: parts of a room at most corridorMaxHalfWidthM from wall to middle and at most
        // corridorRatio of the room's widest clearance, at least corridorMinLengthM long, touching
        // the rest of the room over at most corridorMaxContact of their cross-section.
        float corridorMaxHalfWidthM = 2.0f;
        float corridorRatio = 0.6f;
        float corridorMinLengthM = 5.0f;
        float corridorMaxContact = 3.0f;
        float minRegionM3 = 2.0f;
        float finalMinRegionM3 = 6.0f;       // after all cuts, smaller pieces join a neighbour
        float mergeOpenRatio = 0.25f;        // rooms whose opening is this much of the smaller one's boundary are one (0: never)
        // A tube (corridor, tunnel, vent): at least tubeMinLengthM long along its middle, its
        // volume / length (mean cross-section) at most tubeMaxCrossM2, and slender:
        // length^1.5 / sqrt(volume) at least tubeRatio (a 30 m x 2.4 x 3.3 m corridor: 10.6;
        // a 30 x 20 x 6 m hall: 3.6).
        float tubeRatio = 5.0f;
        float tubeMinLengthM = 14.0f;
        float tubeMaxCrossM2 = 40.0f;
        float segmentM = 8.0f;
        uint64_t maxAirVoxels = 40000000;    // more: the bake retries with larger voxels (x1.33, the last try exactly maxVoxel)
        float maxVoxel = 64.0f;
    };

    struct BakeInput
    {
        const geo::World* world = nullptr;
        std::vector<AcousticMaterial> materials;   // world.surfaceMaterial indexes these
        std::vector<Vec3> seeds;                   // spawn points, entities: where people can be
        // Where people really are: spawn points, players. Seeds also hold static props, and a 3D
        // skybox is full of those (scale models), so only these tell the play area from a skybox.
        std::vector<Vec3> people;
        // The 3D skybox's camera (sky_camera): the sealed space around it (found by a coarse flood)
        // is left out: it is scenery seen from afar, no one can be in it. A box that holds one of
        // `people` (or, with none given, every seed) is the play area, not a skybox, and is never
        // left out (gm_flatgrass).
        std::vector<Vec3> skyCameras;
        std::vector<Door> doors;
        BakeSettings settings;
        const std::atomic<bool>* cancel = nullptr;
        std::function<void( const char* phase, float progress )> progress;   // progress 0..1 overall
    };

    bool Bake( const BakeInput& in, SoundMap& out, std::string& error );
}
