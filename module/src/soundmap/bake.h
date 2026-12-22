#pragma once

// Baking a sound map (PBS 2, milestone 1): from the map's solids to rooms and portals.
//
//  1 Air: voxels where you can be, flood-filled from where people are (then the other seeds,
//    leaving out big unreachable places) through everything that isn't solid; open air more than
//    capHeight above the highest surface below it counts as sky. A solid cube a duct runs through
//    is opened where rays follow the duct (gap rescue). Air under a roof, deep enough in, is
//    indoors: it never shares a room with open air (a hangar, a garage, an open-sided hall).
//  2 Clearance: each air voxel's distance to the nearest wall in its horizontal slice.
//  3 Rooms: watershed from the most open points down (Haumont 2003; existing rooms grow first at
//    each level, as in Turecki 2016, so flat corridors don't split at random).
//  4 Merge: two neighbouring basins stay apart only where they meet in a narrow place: a doorway
//    (opening at most doorwayRatio of the smaller room's clearance; indoors also wideRatio of the
//    wider one's, for a room in its own right). Then corridors are cut out of
//    rooms by thickness (the widest disc of air each voxel sits in), across watershed rooms where
//    both sides are thin (a hallway drains into the rooms at both ends, but is one corridor).
//  5 Split: long corridors (tubes) become stretches of segmentM, so a path along a winding
//    corridor follows it. On the room graph, small pieces, wide-open bays and open-air layers
//    join; the map's areaportals and shut doors cut rooms where they part the air.
//  6 Portals: where two rooms touch; each connected patch is one portal (specks fold into the
//    largest), with its size and facing measured at its narrowest place; an areaportal's is its
//    outline.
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
        // ... and indoors also where they meet this much narrower than the WIDER one, when the
        // narrower is a room of at least wideMinM3 (round 12, A3: a garage open across 75 % of its
        // front into a hall stays a room with a doorway). 0: off.
        float wideRatio = 0.6f;
        float wideMinM3 = 40.0f;
        // Indoors, a room open to its neighbours over more than this share of its boundary (all its
        // openings together) is a bay of the one it opens most to (a hall's pillars; round 12, A3).
        float enclosedMax = 0.2f;
        // Roof cover (round 12, A2): air with a solid above it is covered; covered air that reaches
        // at least coverMinDepthM in from open air and holds at least coverMinM3 is indoors, and
        // never shares a room with open air (a hangar, a garage, an open-sided hall). Shallower or
        // smaller cover (eaves, balconies, a bus stop) stays outdoors.
        bool coverSplit = true;
        float coverMinDepthM = 2.5f;
        float coverMinM3 = 50.0f;
        // Gap rescue (round 12, A4): a solid cube a free channel runs through (a vent, a duct, a
        // grille-less hole a cube too fine to see) is opened when rays from cube centre to cube
        // centre follow the channel all the way to air, and every open cube beside it is reached
        // by a ray too (so it never opens a way through a wall). 24-32 unit ducts at 24-unit cubes.
        bool gapRescue = true;
        int gapMaxCubes = 160;               // longest duct followed, in cubes
        int gapMinCubes = 2;                 // shortest: a one-cube gap is a doorway's or a window's edge more often than a vent (1 at cubes of 40+)
        // Ducts (round 12, A4): a room whose mean cross-section is at most ductMaxCrossM2 and whose
        // widest clearance is at most ductMaxPeakM (Region::duct).
        float ductMaxCrossM2 = 1.5f;
        float ductMaxPeakM = 0.8f;
        // Outdoor layers (round 12, A7): two open-air rooms one above the other whose horizontal
        // contact is at least stackRatio of the smaller one's top or bottom are one.
        float stackRatio = 0.25f;
        // Portal patches of at most this many faces fold into the largest portal between the same
        // two rooms (round 12, A7).
        int speckFaces = 2;
        // Seeds (round 12, C4): the air is flooded from `people` first (spawn points, players); a
        // place reached only from another seed (a prop, a brush entity) that holds more than
        // pocketShare of that air but less than all of it is left out: an unreachable part of the
        // map, not a pocket someone stands in. 0: every seed's air is kept.
        float pocketShare = 0.25f;
        // ... and a bigger one too, when it holds less than this share of the seeds (props, entities)
        // the people's air holds: the emptiness round a map, not its other half (beta12).
        float pocketSeedShare = 0.1f;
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
        // More air than this: larger cubes, picked from a quick count (EstimateAir) instead of
        // retrying (round 12, C2); if the count was off, a few small steps, the last exactly maxVoxel.
        uint64_t maxAirVoxels = 40000000;
        float maxVoxel = 64.0f;
        // Ultra (round 13, soundmap/adaptive.h): adaptive cube sizes. `voxel` is then the cube size
        // wanted in the zones (indoors, round walls and doorways, vents; 8 where it is cheap), the open
        // air is baked as Accurate bakes the map (accurateVoxel asked, coarser where maxAirVoxels needs
        // it: never coarser than Accurate's), and the two are stitched where zones end.
        bool adaptive = false;
        // Not Ultra, but the map is too big for `voxel`: small cubes in and round buildings, coarser ones
        // in the open air, no more in all (beta12, adaptive.h PlanZones). false: one size, as before.
        bool bigMapZones = true;
        float zoneMarginUnits = 96.0f;       // a zone: covered air grown by this much
        float accurateVoxel = 16.0f;         // Accurate's cube size asked (cl_soundmap.lua LEVELS[ 2 ])
    };

    struct BakeInput
    {
        const geo::World* world = nullptr;
        std::vector<AcousticMaterial> materials;   // world.surfaceMaterial indexes these
        std::vector<Vec3> seeds;                   // spawn points, entities: where people can be
        // Where people really are: spawn points, players. Seeds also hold static props, and a 3D
        // skybox is full of those (scale models), so only these tell the play area from a skybox.
        std::vector<Vec3> people;
        // Where the map teleports people to (beta9): their air counts as the people's, so a hall only
        // a teleport reaches is not left out as unreachable (cinema_unison); but one inside a 3D
        // skybox doesn't make that the play area.
        std::vector<Vec3> teleports;
        // The 3D skybox's camera (sky_camera): the sealed space around it (found by a coarse flood)
        // is left out: it is scenery seen from afar, no one can be in it. A box that holds one of
        // `people` (or, with none given, every seed) is the play area, not a skybox, and is never
        // left out (gm_flatgrass).
        std::vector<Vec3> skyCameras;
        std::vector<Door> doors;
        // The map's own areaportals (geo::Bsp::areaPortals; round 12, A3). One that really parts
        // two air regions becomes a portal of its exact outline, linked to the door it names
        // (Portal::areaportalDoors). Maps without them bake as before.
        std::vector<geo::AreaPortal> areaPortals;
        BakeSettings settings;
        // Reverb times measured with rays (round 12, B4; soundmap/room_rays.h): rays per acoustic
        // space, 0 for the analytic Eyring only. Quality levels: Accurate about 2,000, Ultra more.
        int reverbRays = 0;
        const std::atomic<bool>* cancel = nullptr;
        std::function<void( const char* phase, float progress )> progress;   // progress 0..1 overall
    };

    bool Bake( const BakeInput& in, SoundMap& out, std::string& error );

    // The cube size Bake takes for `in` (round 12, C2): settings.voxel, coarser where the air passes
    // the budget (maxAirVoxels), from quick counts of the air; the bake then steps coarser if the count
    // was a little off. Ultra's open air (round 13) is baked at the size this gives Accurate.
    float PickBakeVoxel( const BakeInput& in, double& estimateSeconds );

    // A quick count of the air a bake at `voxel` would flood (round 12, C2): the same flood (seeds,
    // skybox, column cap, pockets) at twice the cube size, an eighth of the work, scaled by 8.
    // With maxCoarseVoxels > 0 the count stops there (complete false: more than that times 8).
    // peakBytes and seconds: what the bake at `voxel` would take, from the measured cost per air
    // cube (bake.cpp, kBytesPerAir and kSecondsPerAir: one core at normal priority, offline).
    struct AirEstimate
    {
        float voxel = 0.0f;
        uint64_t airVoxels = 0;
        uint64_t peakBytes = 0;
        double seconds = 0.0;
        double estimateSeconds = 0.0;        // what this count took
        bool complete = true;
        std::string error;                   // non-empty: no air (no seeds in the open, cancelled)
        // With zones (Ultra, round 13): the share of airVoxels in Ultra's zones (covered air grown by
        // zoneMarginUnits), counted the same way.
        uint64_t zoneAirVoxels = 0;
    };
    AirEstimate EstimateAir( const BakeInput& in, float voxel, uint64_t maxCoarseVoxels = 0, bool zones = false, struct ZoneCount* count = nullptr );
}
