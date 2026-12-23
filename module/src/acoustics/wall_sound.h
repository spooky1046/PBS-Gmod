#pragma once

// Walls and floors that carry sound (plan P3). Two things a straight line through the wall misses:
//  - the room next door rings, and that ringing drives the whole wall between you, so it is heard
//    from the wall (the part of it that borders that room), wide, and not from one point behind it;
//  - what hits a floor (a step, a dropped crate) puts its thump into the floor itself, and the
//    ceiling under it gives that off: far more bass than the air above it would bring. The slab
//    carries it on past the walls that stand on it, weaker (beta15): someone walking about upstairs
//    is heard over the next room too, from the edge of your own ceiling.
//
// The occlusion worker looks round the listener with a sphere of rays (Look, when you moved or four
// times a second): for each, which room lies behind the wall it meets and what the wall lets through.
// A sound in another room then only adds up the rays that end at its room (Hear), so many sounds
// cost no more than one.
//
// The level: a wall passing the share t of a room's reverberant field looks, from the listener, like
// that field seen through it. Averaged over the sphere, with the room's field E (relative to the
// sound's own at 1 m, soundmap::Propagation::sourceRoomReverberant), that gives E * mean( t ).
// What comes through also builds up in your room, as any sound in it: E * sum( t * area ) / A, with
// A your room's absorption (the usual L1 - TL + 10 lg( S / A ) between two rooms). The engine feeds
// that to your room's reverb.

#include "../engine/types.h"
#include "../geometry/world.h"
#include "../soundmap/propagation.h"

#include <functional>
#include <vector>

namespace pbs
{
    struct AcousticMaterial;

    namespace walls
    {
        constexpr int kRays = 128;
        constexpr float kReach = 800.0f;      // units (20 m): the farthest wall that counts
        constexpr float kDeepest = 160.0f;    // units (4 m): the thickest, hollow spaces in it included
        constexpr float kTouching = 40.0f;    // units (1 m): a sound this close over a floor is made on it
        constexpr float kAgainst = 10.0f;     // units: ... and this close to a wall beside it (a step near a wall isn't)
        // Along a slab from the spot under a step to where you see the ceiling: 9 dB for the wall between
        // (about what EN 12354 gives for a heavy junction; from memory, to tune by ear) and 0.5 dB a metre,
        // at most 20; fading out from 8 m on, nothing beyond 12.
        constexpr float kJunctionDb = 9.0f, kAlongDb = 0.5f, kMostAlongDb = 20.0f, kFades = 8.0f, kCarries = 12.0f;

        // What one ray round the listener met.
        struct Ray
        {
            Vec3 dir;                          // from the listener
            int space = -1;                    // the acoustic space behind the wall; -1: none, or your own
            bool own = false;                  // ... your own, over a roof out in the open: only for steps on it
            float passes[ 3 ] = { 0, 0, 0 };   // amplitude straight through it, per band: of a gun
            float quiet[ 3 ] = { 0, 0, 0 };    // ... and of speech (WallPasses)
            Vec3 point, normal;                // on your side of the wall, facing you
            float depth = 0.0f;                // units, through to the other side
            float middle = 0.0f;               // units, to half way through its thickest layer
            float mass = 0.0f;                 // kg/m^2
            int layers = 0;                    // 2: a hollow wall
            float area = 0.0f;                 // m^2 of the wall this ray stands for
            float through = 1.0f;              // the setting it was looked at with ("Through walls"); in passes already
        };

        // visible( a, b ): nothing in between, doors and things that move included. through: how much
        // more than real walls these let through (amplitude; 0 none, OcclusionSettings::through). blocks:
        // quiet sounds lose what a real wall takes (OcclusionSettings::blocks). outdoors: how far your room
        // is out in the open (soundmap::OutdoorPlaces): there a roof over you carries steps on it, though it is
        // your own room up there too.
        void Look( const geo::World& world, const std::vector<AcousticMaterial>& materials, const soundmap::SoundMap& map, Vec3 listener, int listenerSpace,
            const std::function<bool( Vec3, Vec3 )>& visible, std::vector<Ray>& rays, float through = 1.0f, bool blocks = false, float outdoors = 0.0f );

        // level: the sound's (WallPasses). solid( p ): is p in a wall or a floor; without it a floor's thump
        // is only heard from the spot right under it.
        soundmap::WallSound Hear( const std::vector<Ray>& rays, int sourceSpace, Vec3 listener, Vec3 source, const std::function<bool( Vec3, Vec3 )>& visible,
            int level = 75, const std::function<bool( Vec3 )>& solid = {} );

        // What a step or an impact on a floor loses on its way out of the ceiling under it, per band
        // (dB re the same sound at 1 m in the air), by the floor's mass: a wooden one drums.
        // 11 dB of bass at 460 kg/m^2 (20 cm of concrete), 10.5 dB more per doubling, 6 to 30; the middle
        // 12 dB and the treble 26 more. The values are a hypothesis to tune by ear: no measurement of a
        // step in the room below was found to set them by.
        void ContactLossDb( float mass, float out[ 3 ] );
    }
}
