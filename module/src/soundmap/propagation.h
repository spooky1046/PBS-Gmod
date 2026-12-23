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
//    stretches thus carries sound on, losing a few dB per stretch, the more absorbent the more. A
//    vent carries what goes in at one mouth to the other, less the duct model's loss (beta9).
//  - Back to you, when you both are in one room: a room next to it fills through its opening and rings
//    longer or louder than yours does, so it answers from there (beta15): the garage you fire in front
//    of, the hall behind the open door of a small room.
//
// Pure functions of the map, the door states and two points: cheap enough to run for every sound
// on a worker thread several times a second.

#include "sound_map.h"

#include <array>
#include <memory>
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

    // beta15 (docs/BETA14_PLAN.md, B): out in the open nothing brings the sound round to you, so there an
    // edge takes what a barrier takes: 10 log10( 1 + 20 N ), N = 2 x the detour / the wavelength (ISO
    // 9613-2 has 3 + 20 N, which would step by 5 dB at the shadow line), at most 14 / 18 / 22 dB per edge
    // and 18 / 23 / 28 for a whole way (the standard: 20 and 25 in every band). Loud sounds lose half of
    // it (a gun; level 75 all of it), so that a shot behind a house isn't gone. The limits are to be tuned
    // by ear.
    constexpr float kOutdoorEdgeDb[ 3 ] = { 14.0f, 18.0f, 22.0f };
    constexpr float kOutdoorWayDb[ 3 ] = { 18.0f, 23.0f, 28.0f };
    float OutdoorEdgeDb( float excessMetres, int band );
    // How much of it a sound of this level loses: 1 up to 75, half from 140 on.
    inline float OutdoorShare( int level )
    {
        const float t = float( level - 75 ) / 65.0f;
        return 1.0f - 0.5f * ( t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t );
    }
    // How far each room is out in the open: 0 up to a tenth of its boundary open to the sky, 1 from 0.4 on.
    // What opens onto such a place counts like sky, so that the air under a shelter's roof or a bridge is
    // outside too, and a room with a door and a window isn't.
    std::vector<float> OutdoorPlaces( const SoundMap& map );

    struct Way
    {
        Vec3 from;                   // the last opening's point on the way: where it seems to come from
        Vec3 via;                    // the point just before `from` (the previous opening, or the source):
                                     // where the sound passes through `from` from, for the portal-plane crossfade
        float length = 0.0f;         // units, along the way (through a duct: along the duct)
        // Units: how far it spreads as in open air, for its loudness (DistanceGain and the detour). The
        // length, except through ducts (Region::duct), which guide it without spreading (duct model,
        // round 12: DuctSpread).
        float spread = 0.0f;
        float loss[ 3 ] = { 0, 0, 0 };   // dB per band from bending and doors (not distance); in ducts, their walls and bends too
        // What the edges out in the open take, all together: `loss` has it in it, limited
        // (kOutdoorWayDb) and by the sound's level (OutdoorShare). AddOutdoor keeps the two in step.
        float outdoor[ 3 ] = { 0, 0, 0 };
        void AddOutdoor( const float db[ 3 ], float share )
        {
            for ( int b = 0; b < 3; b++ )
            {
                const float before = outdoor[ b ] < kOutdoorWayDb[ b ] ? outdoor[ b ] : kOutdoorWayDb[ b ];
                outdoor[ b ] = outdoor[ b ] + db[ b ] > 0.0f ? outdoor[ b ] + db[ b ] : 0.0f;
                const float after = outdoor[ b ] < kOutdoorWayDb[ b ] ? outdoor[ b ] : kOutdoorWayDb[ b ];
                loss[ b ] += share * ( after - before );
            }
        }
        int portals = 0;             // openings passed
        int entry = -1;              // the portal it enters your room by
        float entryHalfWidth = 48.0f;   // half the entry opening's width (at least 48 u), for the crossfade
    };

    // The duct model (round 12, corners.md F8). A vent or duct guides sound along it like a speaking
    // tube: inside, it doesn't spread, it loses a little to the walls per metre and a little per bend
    // (hard walls carry treble round a bend by reflection, so far less than the open-air turn cap).
    // The values are a hypothesis to tune by ear (duct acoustics: ASHRAE, unlined sheet-metal ducts
    // and elbows, about 0.1-0.3 dB/m and 1-3 dB per square elbow at these bands).
    constexpr float kDuctLossDbPerM[ 3 ] = { 0.25f, 0.15f, 0.1f };
    constexpr float kDuctBendDbPer90[ 3 ] = { 1.0f, 2.0f, 3.0f };

    // How far a way spreads as in open air, from its legs in order (units): a source in a duct
    // starts as a point sqrt(S / 2 pi) away (half its power each way, so the duct's intensity W / 2S);
    // inside a duct nothing is added; out of a duct's mouth (into a half space) it spreads again, at
    // the rate of the intensity it came out with: L / r0 per unit of distance. Entering a duct from
    // the open, the duct takes what reaches its mouth (L stays, but at least r0). So from inside a
    // vent: r0 + distance from the mouth; into a vent: the distance to the mouth; room to room
    // through one: d1 (r0 + d2) / r0, much weaker than through a doorway, as a small duct's mouth
    // catches only a little of a far sound (its reverberant share goes by the rooms' coupling).
    struct DuctLegSpread { float length = 0.0f; float r0 = 0.0f; };   // r0 > 0: a duct leg (units)
    float DuctSpread( const DuctLegSpread* legs, int count );

    // What the walls between your room and the sound's give off (acoustics/wall_sound.h; the occlusion
    // worker fills it in, not the Propagator).
    struct WallSound
    {
        bool heard = false;
        float share[ 3 ] = { 0, 0, 0 };   // of the reverberant energy in the sound's room, per band
        float leak[ 3 ] = { 0, 0, 0 };    // m^2 of open wall that would let as much of it into your room
        Vec3 dir;                         // where the middle of it comes from (unit, from the listener)
        float focus = 1.0f;               // 1: from one point; less: from a wide wall
        // The sound is made on the floor (or wall) between: where that is on your side, and its loss.
        bool contact = false;
        Vec3 contactFrom;
        float contactAside = 0.0f;              // metres it went along the slab to get there
        float contactLoss[ 3 ] = { 0, 0, 0 };   // dB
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
        // The sound and you are in one room, and that is a room next to it which answers: it says nothing
        // about where the sound is.
        bool answers = false;
        WallSound wall;
    };

    // The ways found and the openings each passes, from the sound to you (Compute). The Propagator only
    // knows rooms: whether something stands in a leg between two openings is for who has the walls to
    // find out (Occlusion::BendLegs). So there are more ways here than the three that are heard: the
    // shortest three may all turn out to lead through a wall while the door you look at is the fourth.
    struct WayLegs
    {
        static constexpr int kMost = 14;   // maxHops + 2
        static constexpr int kWays = 6;
        struct Openings
        {
            int count = 0;
            int portal[ kMost ];
            Vec3 at[ kMost ];
            int region[ kMost + 1 ];       // the room leg k runs in (0: from the sound, count: to you)
            float turn[ kMost ][ 3 ];      // dB the way loses by turning at each opening, in its loss
            float turnOutdoor[ kMost ][ 3 ];   // ... and between two rooms out in the open, in its outdoor
            uint32_t ducts = 0;            // bit k: leg k runs along a duct
        } openings[ kWays ];
        Way ways[ kWays ];                 // strongest first, as the openings
        int count = 0;
    };

    class Propagator
    {
    public:
        explicit Propagator( const SoundMap& map );
        // How far a room is out in the open, 0 to 1 (OutdoorPlaces).
        float Outdoors( int region ) const { return m_outdoors[ size_t( region ) ]; }
        // The map it reads (round 13: one built off the game thread is copied for that map only).
        const SoundMap& Map() const { return m_map; }

        // Door states: 0 shut .. 1 open, by the door's index in SoundMap::doors (default open).
        void SetDoorOpen( int door, float open );
        float DoorOpen( int door ) const;

        // A shut door's loss per band (dB): a solid wooden door (mass law, ~25 kg/m^2).
        float closedDoorLoss[ 3 ] = { 20.0f, 30.0f, 35.0f };
        int maxHops = 12;
        // Edges out in the open take what a barrier takes (kOutdoorEdgeDb): 1, or 0 as until beta14. An
        // opening counts as the less open of its two rooms: a house's door costs what it always did.
        float farCorners = 1.0f;

        Propagation Compute( Vec3 listener, Vec3 source ) const;
        // The same with the rooms already decided (e.g. by HoldRegion); -1 looks one up. level: the sound's.
        Propagation Compute( Vec3 listener, Vec3 source, int listenerRegion, int sourceRegion, WayLegs* legs = nullptr, int level = 75 ) const;
        // How strong a way is (spreading over its spreading length, and the mid-band loss).
        static float Strength( const Way& w );
        static void SortWays( Way* ways, int count, WayLegs::Openings* openings );   // strongest first
        // dB lost by turning at an opening on the way from a to b; outdoor: the part of an edge in the open.
        void TurnLoss( int portal, Vec3 a, Vec3 b, float out[ 3 ], float outdoor[ 3 ] ) const;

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
        // How open a portal is: 1 minus the share of it its shut leaves cover (1 with no door).
        float PortalOpen( const Portal& p ) const;

        // A leg inside a duct region, along the duct (its voxels' geodesic, pulled tight): length
        // (units), the turning on the way (degrees, bends of 10 degrees or more), the direction it
        // leaves `from` and the one it arrives at the portal in. ok false: not a duct, or not reached.
        struct DuctLeg { float length = 0.0f, turn = 0.0f; Vec3 depart, arrive; bool ok = false; };
        bool IsDuct( int region ) const { return region >= 0 && size_t( region ) < m_ductOf.size() && m_ductOf[ size_t( region ) ] >= 0; }
        DuctLeg DuctPath( int region, Vec3 from, int portal ) const;

    private:
        void Turn( const Portal& p, float excessUnits, float degrees, float out[ 3 ], float outdoor[ 3 ] ) const;
        void FadeJoint( const Portal& p, float turn, float outdoor[ 3 ] ) const;

        const SoundMap& m_map;
        std::vector<float> m_absorption;       // per region: its space's
        std::vector<float> m_cellAbsorption;   // per region: its own (joints inside its space not counted)
        std::vector<float> m_doorOpen;
        std::vector<float> m_outdoors;         // per region
        // Per space (Region::space): the openings that lead out of it to another room (no ducts).
        std::vector<std::vector<int>> m_exits;

        // Duct regions (round 12): their voxels in a box, a chamfer distance field from each of their
        // portals, and the legs between their portals (worked out once, at load).
        struct Duct
        {
            int region = -1;
            int x0 = 0, y0 = 0, z0 = 0, nx = 0, ny = 0, nz = 0;   // voxel box
            std::vector<int32_t> cell;                            // box -> voxel index, -1 not in it
            std::vector<std::array<int, 3>> voxels;
            std::vector<int> portals;                             // the region's portal indices
            std::vector<int> anchor;                              // per portal: its nearest voxel
            std::vector<std::vector<uint32_t>> field;             // per portal: thirds of a voxel, per voxel
            std::vector<DuctLeg> between;                         // portals x portals
            float r0 = 0.0f;                                      // units: sqrt(S / 2 pi)
        };
        // Shared by copies (round 13: the engine and the occlusion worker copy one built off the game
        // thread; the duct fields can be megabytes and never change once built).
        std::shared_ptr<const std::vector<Duct>> m_ducts;
        std::vector<int> m_ductOf;             // per region: index into m_ducts, -1 not a duct
        const Duct* DuctOf( int region ) const { return IsDuct( region ) ? &( *m_ducts )[ size_t( m_ductOf[ size_t( region ) ] ) ] : nullptr; }
        void BuildDucts();
        int DuctVoxel( const Duct& d, Vec3 p ) const;              // the duct's voxel at p, or the nearest (-1: none near)
        float DuctDistance( const Duct& d, Vec3 from, size_t portalSlot ) const;   // units, by the field (quick)
        DuctLeg DuctWalk( const Duct& d, int fromVoxel, Vec3 fromPoint, size_t portalSlot ) const;
    };
}
