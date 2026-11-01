#pragma once

// Sound travel through the sound map (PBS 2, milestone 3): how a sound in one room reaches you
// in another, the way the physics does it (docs/RESEARCH_AND_REWRITE.md, docs/PBS2_PLAN.md):
//
//  - Through the portals (the "initial" sound): the shortest way from room to room through
//    doorways, corridor joints and openings, pulled tight through each opening (a path that can
//    go straight through an opening does). Where it has to bend round an opening's edge it loses
//    per band by the extra length of the bend (diffraction: 10 log10(1 + 20 N), N = 2 delta / lambda;
//    0 dB on the shadow line, 13 dB at N = 1, treble far more than bass, at most 25/30/35 dB). A closed door costs its
//    transmission loss. It arrives from the last opening it comes through.
//  - As reverberant energy (statistical room acoustics): the source fills its room with
//    reverberant energy 16 pi / A times the direct sound at 1 m (A: the room's absorption area,
//    m^2 sabins, per band); each opening of area S passes S / A_next of it on to the next room
//    (coupled rooms, the standard balance for a partition with full transmission). A corridor of
//    stretches thus carries sound on, losing a few dB per stretch, the more absorbent the more.
//
// Pure functions of the map, the door states and two points: cheap enough to run for every sound
// on a worker thread several times a second.

#include "sound_map.h"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace pbs::soundmap
{
    // The centre frequencies of the three bands everything in PBS works in.
    constexpr float kBandHz[ 3 ] = { 400.0f, 2500.0f, 10000.0f };

    // The most a turn of `degrees` round a corner or through an opening costs, per band: 2 / 4 /
    // 11 dB per 90 degrees (drop 9 had 3 / 6 / 12; "through a door too quiet", still duller). An edge alone
    // (Maekawa) costs 5 dB right at the shadow line and 12+ dB a step past it, while real walls
    // also reflect sound round corners: "almost as loud but
    // duller" (the player's answer). Applied to the sound map's ways and to bending round nearby
    // corners alike. The values are a hypothesis to tune by ear.
    inline float TurnLossCapDb( float degrees, int band )
    {
        constexpr float kPer90[ 3 ] = { 2.0f, 4.0f, 11.0f };
        return kPer90[ band ] * ( degrees > 0.0f ? degrees : 0.0f ) / 90.0f;
    }

    struct Way
    {
        Vec3 from;                   // the last opening's point on the way: where it seems to come from
        Vec3 via;                    // the point just before `from` (the previous opening, or the source):
                                     // where the sound passes through `from` from, for the portal-plane crossfade
        float length = 0.0f;         // units, along the way
        float loss[ 3 ] = { 0, 0, 0 };   // dB per band from bending and doors (not distance)
        int portals = 0;             // openings passed
        int entry = -1;              // the portal it enters your room by
        float entryHalfWidth = 48.0f;   // half the entry opening's width (at least 48 u), for the crossfade
    };

    struct Propagation
    {
        int sourceRegion = -1, listenerRegion = -1;
        bool valid = false;          // both points are in the map
        // Ways through the openings, strongest first (none when both are in the same room).
        Way ways[ 3 ];
        int wayCount = 0;
        // Reverberant energy reaching your room from this sound, per band, relative to the
        // sound's own direct energy at 1 m; and the opening most of it comes in by (-1: it is
        // your room's own).
        float reverberant[ 3 ] = { 0, 0, 0 };
        float sourceRoomReverberant[ 3 ] = { 0, 0, 0 };
        int reverberantEntry = -1;
        // The room on the other side of that opening and the reverberant energy in it (its
        // reverb is heard from the opening), and the opening itself.
        int neighborRegion = -1;
        float neighborReverberant[ 3 ] = { 0, 0, 0 };
        Vec3 entryCenter;
        Vec3 entryVia;            // half the opening's width (at least 48 u) into that room: where its reverb
                                  // comes through the opening from, for the portal-plane crossfade
        float entryHalfWidth = 48.0f;
        float entryArea = 0.0f;   // m^2
        float entryPasses[ 3 ] = { 1, 1, 1 };   // how much of it passes, per band (a shut door: its loss)
    };

    class Propagator
    {
    public:
        explicit Propagator( const SoundMap& map );

        // Door states: 0 shut .. 1 open, by the door's index in SoundMap::doors (default open).
        void SetDoorOpen( int door, float open );
        float DoorOpen( int door ) const;

        // A shut door's loss per band (dB): a solid wooden door (mass law, ~25 kg/m^2).
        float closedDoorLoss[ 3 ] = { 20.0f, 30.0f, 35.0f };
        int maxHops = 12;

        Propagation Compute( Vec3 listener, Vec3 source ) const;
        // The same with the rooms already decided (e.g. by HoldRegion); -1 looks one up.
        Propagation Compute( Vec3 listener, Vec3 source, int listenerRegion, int sourceRegion ) const;

        // A room with hysteresis (round 11, directions.md 4.3): a point that steps into another room
        // counts there only after 2 calls in a row (50 ms at the worker's 40 Hz) or once it is a
        // voxel deep in it, so standing in a doorway's plane doesn't flip the room, and every way,
        // back and forth. Call once per pass per point; reset the hold for a new sound.
        struct RegionHold { int region = -1; int candidate = -1; int passes = 0; };
        int HoldRegion( Vec3 p, RegionHold& hold ) const;

        // Each room's absorption area per band (m^2 sabins), openings counted as full absorbers;
        // for a cell of a larger acoustic space (a hallway's stretch), the whole space's.
        float Absorption( int region, int band ) const { return m_absorption[ size_t( region ) * 3 + size_t( band ) ]; }

        // A portal between two cells of the same acoustic space (a bake cut, not a doorway).
        bool Internal( const Portal& p ) const;
        // How open a portal is: its most open door leaf (1 with no door).
        float PortalOpen( const Portal& p ) const;

    private:
        const SoundMap& m_map;
        std::vector<float> m_absorption;       // per region: its space's
        std::vector<float> m_cellAbsorption;   // per region: its own (joints inside its space not counted)
        std::vector<float> m_doorOpen;
    };
}
