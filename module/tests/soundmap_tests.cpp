// Offline tests for the sound map bake (PBS 2, milestone 1): synthetic maps with known rooms,
// doors and corridors. Run: pbs_soundmap_tests.exe

#include "engine/coords.h"
#include "geometry/world.h"
#include "soundmap/bake.h"
#include "soundmap/door_split.h"
#include "soundmap/propagation.h"
#include "engine/room_reverb.h"
#include "engine/engine.h"
#include "engine/sound_bank.h"
#include "engine/distance.h"
#include "acoustics/occlusion.h"
#include "geometry/bsp.h"
#include "geometry/lzma.h"
#include "packed_lumps.h"

#include <atomic>
#include <random>
#include <thread>
#include <numeric>
#include <fstream>
#include <iterator>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <algorithm>

using namespace pbs;
using namespace pbs::soundmap;

namespace
{
    int g_checks = 0, g_failed = 0;

    void Check( bool ok, const std::string& what )
    {
        g_checks++;
        if ( !ok ) g_failed++;
        std::printf( "  [%s] %s\n", ok ? "pass" : "FAIL", what.c_str() );
    }

    template <typename... A> std::string Fmt( const char* f, A... a )
    {
        char buf[ 512 ];
        std::snprintf( buf, sizeof( buf ), f, a... );
        return buf;
    }

    geo::ConvexSolid Box( Vec3 lo, Vec3 hi, int surface = 0 )
    {
        geo::ConvexSolid b;
        b.planes = { { { 1, 0, 0 }, hi.x }, { { -1, 0, 0 }, -lo.x }, { { 0, 1, 0 }, hi.y }, { { 0, -1, 0 }, -lo.y }, { { 0, 0, 1 }, hi.z }, { { 0, 0, -1 }, -lo.z } };
        b.mins = lo;
        b.maxs = hi;
        b.surface = surface;
        return b;
    }

    struct Scene
    {
        std::shared_ptr<geo::World> world = std::make_shared<geo::World>();
        std::vector<AcousticMaterial> materials;

        Scene( float alpha = 0.03f )
        {
            world->surfaces = { "concrete", "sky" };
            world->surfaceMaterial = { 0, 1 };
            AcousticMaterial c;
            c.name = "concrete";
            for ( int b = 0; b < 3; b++ ) c.absorption[ b ] = alpha;
            AcousticMaterial sky;
            sky.name = "sky";
            for ( int b = 0; b < 3; b++ ) sky.absorption[ b ] = 1.0f;
            materials = { c, sky };
        }

        void Add( Vec3 lo, Vec3 hi, int surface = 0 ) { world->solids.push_back( Box( lo, hi, surface ) ); }

        // A closed box of walls `t` thick around the inside [lo, hi].
        void Shell( Vec3 lo, Vec3 hi, float t = 16.0f, int surface = 0 )
        {
            Add( { lo.x - t, lo.y - t, lo.z - t }, { hi.x + t, hi.y + t, lo.z }, surface );   // floor
            Add( { lo.x - t, lo.y - t, hi.z }, { hi.x + t, hi.y + t, hi.z + t }, surface );   // ceiling
            Add( { lo.x - t, lo.y - t, lo.z }, { lo.x, hi.y + t, hi.z }, surface );
            Add( { hi.x, lo.y - t, lo.z }, { hi.x + t, hi.y + t, hi.z }, surface );
            Add( { lo.x, lo.y - t, lo.z }, { hi.x, lo.y, hi.z }, surface );
            Add( { lo.x, hi.y, lo.z }, { hi.x, hi.y + t, hi.z }, surface );
        }

        void Finish()
        {
            std::vector<Vec3> mins, maxs;
            for ( const auto& s : world->solids ) { mins.push_back( s.mins ); maxs.push_back( s.maxs ); }
            world->solidBvh.Build( mins, maxs );
        }

        bool Bake( SoundMap& out, std::vector<Vec3> seeds, std::vector<Door> doors = {}, BakeSettings settings = {} )
        {
            Finish();
            BakeInput in;
            in.world = world.get();
            in.materials = materials;
            in.seeds = std::move( seeds );
            in.doors = std::move( doors );
            in.settings = settings;
            std::string error;
            const bool ok = soundmap::Bake( in, out, error );
            if ( !ok ) std::printf( "    bake failed: %s\n", error.c_str() );
            return ok;
        }
    };

    void Describe( const SoundMap& m )
    {
        std::printf( "    voxel %.0f, %llu air voxels, %u basins -> %zu rooms, %zu portals, %.2f s (air %.2f, distance %.2f, rooms %.2f, merge %.2f, split %.2f, portals %.2f, acoustics %.2f)\n",
            m.stats.voxelSize, (unsigned long long)m.stats.airVoxels, m.stats.basins, m.regions.size(), m.portals.size(), m.stats.seconds,
            m.stats.phaseSeconds[ 0 ], m.stats.phaseSeconds[ 1 ], m.stats.phaseSeconds[ 2 ], m.stats.phaseSeconds[ 3 ], m.stats.phaseSeconds[ 4 ], m.stats.phaseSeconds[ 5 ], m.stats.phaseSeconds[ 6 ] );
        for ( size_t i = 0; i < m.regions.size() && i < 12; i++ )
        {
            const Region& r = m.regions[ i ];
            std::printf( "      room %zu: %.1f m3, walls %.1f m2 (absorption %.2f), openings %.1f m2, peak %.0f u, T60 %.2f/%.2f/%.2f s, sky %.2f, %zu portals, x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f\n", i, r.volume,
                r.surface, r.absorption[ 1 ], r.openings, r.peak, r.reverbTime[ 0 ], r.reverbTime[ 1 ], r.reverbTime[ 2 ], r.skyFraction, r.portals.size(), r.mins.x, r.maxs.x, r.mins.y, r.maxs.y, r.mins.z, r.maxs.z );
        }
        for ( size_t i = 0; i < m.portals.size() && i < 12; i++ )
        {
            const Portal& p = m.portals[ i ];
            std::printf( "      portal %zu: %d-%d at (%.0f, %.0f, %.0f) facing (%.2f, %.2f, %.2f), %.0f x %.0f u, %.2f m2, half-width %.0f u, door %d\n", i, p.a, p.b,
                p.center.x, p.center.y, p.center.z, p.normal.x, p.normal.y, p.normal.z, p.width, p.height, p.area, p.saddle, p.door );
        }
    }

    // Two 400 x 400 rooms, a 16-unit wall between them with a 48 x 96 doorway.
    void TestTwoRooms()
    {
        std::printf( "two rooms and a doorway\n" );
        Scene s;
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 180, 144 } );
        s.Add( { 400, 228, 0 }, { 416, 400, 144 } );
        s.Add( { 400, 180, 96 }, { 416, 228, 144 } );
        SoundMap m;
        const bool ok = s.Bake( m, { { 200, 200, 64 } }, { Door{ 42, "prop_door_rotating", { 398, 178, 0 }, { 418, 230, 96 } } } );
        Describe( m );
        Check( ok && m.regions.size() == 2, Fmt( "two rooms (%zu)", m.regions.size() ) );
        const Portal* door = nullptr;
        for ( const Portal& p : m.portals ) if ( std::fabs( p.center.x - 408 ) < 30 && std::fabs( p.center.y - 204 ) < 30 ) door = &p;
        Check( m.portals.size() == 1 && door, Fmt( "one portal, at the doorway (%zu portals)", m.portals.size() ) );
        if ( door )
        {
            Check( std::fabs( door->normal.x ) > 0.9f && door->width > 60 && door->width < 140 && door->height > 30 && door->height < 90,
                Fmt( "it faces through the wall and is the doorway's size (%.0f x %.0f u)", door->width, door->height ) );
            Check( door->door == 0, "the door entity in it is linked" );
        }
        const int ra = m.RegionAt( { 100, 100, 50 } ), rb = m.RegionAt( { 700, 300, 50 } );
        Check( ra >= 0 && rb >= 0 && ra != rb && m.RegionAt( { 408, 300, 50 } ) != -2, Fmt( "points find their rooms (%d, %d)", ra, rb ) );

        // The file round trip.
        std::vector<uint8_t> bytes;
        m.Serialize( bytes );
        SoundMap back;
        std::string error;
        const bool read = back.Deserialize( bytes, error );
        Check( read && back.regions.size() == m.regions.size() && back.portals.size() == m.portals.size() && back.RegionAt( { 100, 100, 50 } ) == ra && back.RegionAt( { 700, 300, 50 } ) == rb,
            Fmt( "saved and loaded the same (%zu bytes)", bytes.size() ) );
        std::vector<uint8_t> broken = bytes;
        broken.resize( broken.size() / 2 );
        SoundMap bad;
        Check( !bad.Deserialize( broken, error ), "a cut-off file is refused (" + error + ")" );
    }

    // Two rooms joined by a 1184-unit (30 m) corridor, 96 wide and 128 high.
    void TestCorridors()
    {
        std::printf( "corridors\n" );
        Scene s;
        s.Add( { -16, -16, -16 }, { 2032, 416, 0 } );                       // floor
        s.Add( { -16, -16, 160 }, { 416, 416, 176 } );                      // room A ceiling
        s.Add( { 1600, -16, 160 }, { 2032, 416, 176 } );                    // room B ceiling
        s.Add( { 400, 136, 128 }, { 1616, 264, 144 } );                     // corridor ceiling
        s.Add( { -16, -16, 0 }, { 0, 416, 176 } );                          // room A walls
        s.Add( { 0, -16, 0 }, { 416, 0, 176 } );
        s.Add( { 0, 400, 0 }, { 416, 416, 176 } );
        s.Add( { 2016, -16, 0 }, { 2032, 416, 176 } );                      // room B walls
        s.Add( { 1600, -16, 0 }, { 2016, 0, 176 } );
        s.Add( { 1600, 400, 0 }, { 2016, 416, 176 } );
        for ( float x : { 400.0f, 1600.0f } )                               // the walls with the openings
        {
            s.Add( { x, 0, 0 }, { x + 16, 152, 176 } );
            s.Add( { x, 248, 0 }, { x + 16, 400, 176 } );
            s.Add( { x, 152, 128 }, { x + 16, 248, 176 } );
        }
        s.Add( { 416, 136, 0 }, { 1600, 152, 144 } );                       // corridor walls
        s.Add( { 416, 248, 0 }, { 1600, 264, 144 } );
        SoundMap m;
        const bool ok = s.Bake( m, { { 200, 200, 64 } } );
        Describe( m );
        int corridorRooms = 0;
        for ( const Region& r : m.regions ) if ( r.mins.x > 380 && r.maxs.x < 1640 ) corridorRooms++;
        Check( ok && corridorRooms >= 3 && corridorRooms <= 6, Fmt( "the 30 m corridor is a chain of stretches (%d)", corridorRooms ) );
        const int a = m.RegionAt( { 200, 200, 64 } ), b = m.RegionAt( { 1800, 200, 64 } ), c = m.RegionAt( { 1000, 200, 64 } );
        Check( a >= 0 && b >= 0 && c >= 0 && a != b && a != c && b != c, Fmt( "both rooms and the corridor are separate (%d, %d, %d)", a, b, c ) );
    }

    // A hall with pillars stays one room; a closed box rings as Eyring says.
    void TestHallAndReverb()
    {
        std::printf( "a hall with pillars, reverb time\n" );
        Scene s( 0.2f );
        s.Shell( { 0, 0, 0 }, { 1200, 816, 240 } );
        for ( float x = 240; x < 1200; x += 240 )
            for ( float y = 240; y < 816; y += 336 ) s.Add( { x - 16, y - 16, 0 }, { x + 16, y + 16, 240 } );
        SoundMap m;
        const bool ok = s.Bake( m, { { 120, 120, 64 } } );
        Describe( m );
        Check( ok && m.regions.size() == 1, Fmt( "pillars don't split the hall (%zu rooms)", m.regions.size() ) );

        Scene box( 0.2f );
        box.Shell( { 0, 0, 0 }, { 384, 312, 168 } );
        SoundMap b;
        box.Bake( b, { { 192, 156, 84 } } );
        const double lx = 384 * kMetresPerUnit, ly = 312 * kMetresPerUnit, lz = 168 * kMetresPerUnit;
        const double v = lx * ly * lz, area = 2 * ( lx * ly + lx * lz + ly * lz );
        const double eyring = 0.161 * v / ( -area * std::log( 1 - 0.2 ) + 4 * double( kAirEnergyPerMetre[ 1 ] ) * v );
        const double got = b.regions.empty() ? 0.0 : b.regions[ 0 ].reverbTime[ 1 ];
        Check( b.regions.size() == 1 && std::fabs( got - eyring ) / eyring < 0.05, Fmt( "a closed 9.8 x 7.9 x 4.3 m room rings %.2f s (Eyring %.2f s)", got, eyring ) );
    }

    // Open ground with a sky box: one outdoor room.
    void TestOutdoors()
    {
        std::printf( "outdoors\n" );
        Scene s;
        s.Add( { -4000, -4000, -64 }, { 4000, 4000, 0 } );                 // ground
        s.Add( { -4100, -4100, -64 }, { -4000, 4100, 4000 }, 1 );          // sky walls
        s.Add( { 4000, -4100, -64 }, { 4100, 4100, 4000 }, 1 );
        s.Add( { -4000, -4100, -64 }, { 4000, -4000, 4000 }, 1 );
        s.Add( { -4000, 4000, -64 }, { 4000, 4100, 4000 }, 1 );
        s.Add( { -4100, -4100, 4000 }, { 4100, 4100, 4100 }, 1 );          // sky
        s.Add( { 0, 0, 0 }, { 400, 400, 300 } );                            // a building (solid block)
        BakeSettings set;
        set.capHeight = 512;
        SoundMap m;
        const bool ok = s.Bake( m, { { -2000, -2000, 64 } }, {}, set );
        Describe( m );
        Check( ok && m.regions.size() >= 1 && m.regions.size() <= 3 && m.regions[ 0 ].outdoor && m.regions[ 0 ].reverbTime[ 1 ] < 1.0f,
            Fmt( "open ground is outdoors and barely rings (%zu rooms, sky %.2f, T60 %.2f s)", m.regions.size(), m.regions.empty() ? 0.0f : m.regions[ 0 ].skyFraction, m.regions.empty() ? 0.0f : m.regions[ 0 ].reverbTime[ 1 ] ) );
    }

    // One house on open ground, a front door and an inner doorway.
    void TestHouse()
    {
        std::puts( "one house" );
        Scene s;
        s.Add( { -2000, -2000, -64 }, { 2000, 2000, 0 } );
        s.Add( { -2100, -2100, -64 }, { -2000, 2100, 2000 }, 1 );
        s.Add( { 2000, -2100, -64 }, { 2100, 2100, 2000 }, 1 );
        s.Add( { -2000, -2100, -64 }, { 2000, -2000, 2000 }, 1 );
        s.Add( { -2000, 2000, -64 }, { 2000, 2100, 2000 }, 1 );
        s.Add( { -2100, -2100, 2000 }, { 2100, 2100, 2100 }, 1 );
        const Vec3 lo{ 0, 0, 0 }, hi{ 600, 500, 200 };
        s.Add( { lo.x - 16, lo.y - 16, 200 }, { hi.x + 16, hi.y + 16, 216 } );
        s.Add( { lo.x - 16, lo.y - 16, 0 }, { lo.x, hi.y + 16, 200 } );
        s.Add( { hi.x, lo.y - 16, 0 }, { hi.x + 16, hi.y + 16, 200 } );
        s.Add( { lo.x, hi.y, 0 }, { hi.x, hi.y + 16, 200 } );
        s.Add( { lo.x, lo.y - 16, 0 }, { lo.x + 120, lo.y, 200 } );
        s.Add( { lo.x + 168, lo.y - 16, 0 }, { hi.x, lo.y, 200 } );
        s.Add( { lo.x + 120, lo.y - 16, 96 }, { lo.x + 168, lo.y, 200 } );
        s.Add( { lo.x + 292, lo.y, 0 }, { lo.x + 308, lo.y + 200, 200 } );
        s.Add( { lo.x + 292, lo.y + 248, 0 }, { lo.x + 308, hi.y, 200 } );
        s.Add( { lo.x + 292, lo.y + 200, 96 }, { lo.x + 308, lo.y + 248, 200 } );
        BakeSettings set;
        set.capHeight = 768;
        SoundMap m;
        const bool ok = s.Bake( m, { { -1500, -1500, 64 } }, {}, set );
        Describe( m );
        int indoor = 0;
        // Round 12: the front door's cube that straddles the wall's outer face is under the roof, so
        // indoors (A2): the room reaches a cube (24) past the wall there.
        for ( const Region& r : m.regions ) if ( r.maxs.x < 620 && r.mins.x > -20 && r.maxs.y < 520 && r.mins.y > -44 && r.maxs.z < 230 ) indoor++;
        Check( ok && indoor == 2, Fmt( "two rooms inside (%d of %zu rooms)", indoor, m.regions.size() ) );
    }

    // A corridor 96 wide and 128 high along x from x0 to x1 at y 0..96 (walls, floor, ceiling).
    void CorridorX( Scene& s, float x0, float x1, bool capStart, bool capEnd )
    {
        s.Add( { x0, -16, -16 }, { x1, 112, 0 } );
        s.Add( { x0, -16, 128 }, { x1, 112, 144 } );
        s.Add( { x0, -16, 0 }, { x1, 0, 128 } );
        s.Add( { x0, 96, 0 }, { x1, 112, 128 } );
        if ( capStart ) s.Add( { x0 - 16, -16, -16 }, { x0, 112, 144 } );
        if ( capEnd ) s.Add( { x1, -16, -16 }, { x1 + 16, 112, 144 } );
    }

    struct Heard { double total[ 3 ]; double initial[ 3 ]; };
    Heard Hear( const SoundMap& m, Vec3 listener, Vec3 source, Propagator* door = nullptr )
    {
        Propagator own( m );
        const Propagator& prop = door ? *door : own;
        const Propagation r = prop.Compute( listener, source );
        Heard h{};
        for ( int b = 0; b < 3; b++ )
        {
            double initial = 0.0;
            if ( r.sourceRegion == r.listenerRegion )
            {
                const Vec3 d = source - listener;
                const double lm = std::sqrt( Dot( d, d ) ) * kMetresPerUnit;
                initial = 1.0 / ( lm * lm );
            }
            for ( int w = 0; w < r.wayCount; w++ )
            {
                const double lm = r.ways[ w ].length * kMetresPerUnit;
                initial += std::pow( 10.0, -r.ways[ w ].loss[ b ] / 10.0 ) / ( lm * lm );
            }
            h.initial[ b ] = 10.0 * std::log10( std::max( 1e-12, initial ) );
            h.total[ b ] = 10.0 * std::log10( std::max( 1e-12, initial + r.reverberant[ b ] ) );
        }
        return h;
    }

    // Round one corner of a hallway vs the same length straight (round 8: "almost as loud, but duller").
    void TestCornerLoudness()
    {
        std::puts( "a gunshot round a corner" );
        Scene straight( 0.05f );
        CorridorX( straight, 0, 1300, true, true );
        SoundMap ms;
        straight.Bake( ms, { { 600, 48, 64 } } );
        const Heard los = Hear( ms, { 100, 48, 64 }, { 900, 48, 64 } );

        Scene bend( 0.05f );
        CorridorX( bend, 0, 700, true, false );   // leg A along x, open at the corner end
        bend.Add( { 700, -16, -16 }, { 716, 112, 144 } );   // the corner's outer wall
        bend.Add( { 604, 96, -16 }, { 700, 700, 0 } );     // leg B along y (x 604..700, y 96..700)
        bend.Add( { 604, 96, 128 }, { 700, 700, 144 } );
        bend.Add( { 588, 112, 0 }, { 604, 700, 128 } );
        bend.Add( { 700, 96, 0 }, { 716, 700, 128 } );
        bend.Add( { 588, 700, -16 }, { 716, 716, 144 } );
        bend.world->solids.erase( std::remove_if( bend.world->solids.begin(), bend.world->solids.end(), []( const geo::ConvexSolid& b )
        {
            return std::fabs( b.mins.y - 96 ) < 1 && std::fabs( b.maxs.y - 112 ) < 1 && b.maxs.x > 650;   // leg A's side wall where leg B leaves
        } ), bend.world->solids.end() );
        bend.Add( { 0, 96, 0 }, { 604, 112, 128 } );
        SoundMap mb;
        bend.Bake( mb, { { 300, 48, 64 } } );
        Describe( mb );
        const Heard round = Hear( mb, { 252, 48, 64 }, { 652, 448, 64 } );
        const double drop = los.total[ 1 ] - round.total[ 1 ];
        const double dull = ( los.initial[ 2 ] - round.initial[ 2 ] ) - ( los.initial[ 0 ] - round.initial[ 0 ] );
        std::printf( "    in sight: total %.1f/%.1f/%.1f dB, initial %.1f/%.1f/%.1f; round the corner: total %.1f/%.1f/%.1f, initial %.1f/%.1f/%.1f\n",
            los.total[ 0 ], los.total[ 1 ], los.total[ 2 ], los.initial[ 0 ], los.initial[ 1 ], los.initial[ 2 ],
            round.total[ 0 ], round.total[ 1 ], round.total[ 2 ], round.initial[ 0 ], round.initial[ 1 ], round.initial[ 2 ] );
        // Round 11 (A1, corners.md F9): both corridors are sealed concrete (alpha 0.05) and each is one
        // acoustic space, so the reverberant field (16 pi / A, about +4 dB here, ~30 dB over the direct
        // sound at 20 m) is the same in sight and round the corner: the total may not drop at all
        // (it dropped 2.9 dB before only because every 8 m cut counted as an open window). The first
        // sound must still be quieter round the corner.
        Check( drop >= -0.5 && drop <= 8.0 && los.initial[ 1 ] - round.initial[ 1 ] >= 1.0,
            Fmt( "20 m round one corner of a concrete hallway is %.1f dB quieter than in sight (almost as loud), its first sound %.1f dB quieter", drop, los.initial[ 1 ] - round.initial[ 1 ] ) );
        Check( dull >= 6.0, Fmt( "and duller: its first sound loses %.1f dB more treble than bass", dull ) );
    }

    // Through a doorway: from the door, and a shut door blocks most of it.
    void TestDoorway()
    {
        std::puts( "through a doorway" );
        Scene s;
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 180, 144 } );
        s.Add( { 400, 228, 0 }, { 416, 400, 144 } );
        s.Add( { 400, 180, 96 }, { 416, 228, 144 } );
        SoundMap m;
        s.Bake( m, { { 200, 200, 64 } }, { Door{ 42, "prop_door_rotating", { 398, 178, 0 }, { 418, 230, 96 } } } );
        Propagator open( m );
        const Propagation r = open.Compute( { 100, 350, 64 }, { 700, 60, 64 } );
        const Vec3 from = r.wayCount ? r.ways[ 0 ].from : Vec3{};
        Check( r.wayCount >= 1 && std::fabs( from.x - 408 ) < 30 && from.y > 160 && from.y < 250 && r.reverberantEntry >= 0,
            Fmt( "the next room is heard from the doorway (%.0f, %.0f), its echo comes in there too", from.x, from.y ) );
        const Heard openH = Hear( m, { 100, 350, 64 }, { 700, 60, 64 }, &open );
        Propagator shut( m );
        shut.SetDoorOpen( 0, 0.0f );
        const Heard shutH = Hear( m, { 100, 350, 64 }, { 700, 60, 64 }, &shut );
        Check( openH.total[ 1 ] - shutH.total[ 1 ] >= 15.0, Fmt( "shutting the door: %.1f dB quieter", openH.total[ 1 ] - shutH.total[ 1 ] ) );
    }

    // A room's reverb: steady level, decay per band, two ears decorrelated.
    void TestRoomReverb()
    {
        std::puts( "room reverb (feedback delay network)" );
        const int rate = 48000;
        const float t60[ 3 ] = { 2.0f, 1.5f, 0.8f };
        RoomReverb rv;
        rv.Init( rate );
        rv.Configure( t60, 3.0f );
        // Steady white noise of unit power; the level per band, in through a band filter against
        // out through the same filter: 0 dB in the middle band, the others by their reverb time.
        // A big hall, a living room, a small dry room, a tiled bathroom, a long-ringing church.
        struct Room { float t60[ 3 ]; float mfp; } rooms[] = {
            { { 2.0f, 1.5f, 0.8f }, 3.0f }, { { 0.6f, 0.5f, 0.4f }, 2.2f }, { { 0.3f, 0.25f, 0.2f }, 1.5f },
            { { 1.2f, 1.4f, 1.0f }, 1.2f }, { { 6.0f, 4.5f, 2.0f }, 12.0f } };
        for ( const Room& room : rooms )
        {
            rv.Configure( room.t60, room.mfp );
            struct Band { float hz; float a0, b0, b2, a1, a2; float x1 = 0, x2 = 0, y1 = 0, y2 = 0; double e = 0; };
            auto makeBand = [ & ]( float hz )
            {
                Band b;
                b.hz = hz;
                const float w = 6.2831853f * hz / float( rate ), alpha = std::sin( w ) / ( 2.0f * 1.4f ), c = std::cos( w );
                b.a0 = 1 + alpha; b.b0 = alpha / b.a0; b.b2 = -alpha / b.a0; b.a1 = -2 * c / b.a0; b.a2 = ( 1 - alpha ) / b.a0;
                return b;
            };
            auto run = []( Band& b, float x )
            {
                const float y = b.b0 * x + b.b2 * b.x2 - b.a1 * b.y1 - b.a2 * b.y2;
                b.x2 = b.x1; b.x1 = x; b.y2 = b.y1; b.y1 = y;
                b.e += double( y ) * y;
            };
            const float hz[ 3 ] = { 400.0f, 2500.0f, 10000.0f };
            Band bin[ 3 ] = { makeBand( hz[ 0 ] ), makeBand( hz[ 1 ] ), makeBand( hz[ 2 ] ) };
            Band bout[ 3 ] = { makeBand( hz[ 0 ] ), makeBand( hz[ 1 ] ), makeBand( hz[ 2 ] ) };
            std::mt19937 rng( 3 );
            std::normal_distribution<float> noise( 0.0f, 1.0f );
            const int block = 512, blocks = rate * 8 / block;
            std::vector<float> in( block ), l( block ), r( block );
            double pl = 0, pr = 0, plr = 0;
            for ( int b = 0; b < blocks; b++ )
            {
                for ( float& x : in ) x = noise( rng );
                std::fill( l.begin(), l.end(), 0.0f );
                std::fill( r.begin(), r.end(), 0.0f );
                rv.Process( in.data(), l.data(), r.data(), block );
                if ( b < blocks / 2 ) continue;   // let it fill up first
                for ( int i = 0; i < block; i++ )
                {
                    pl += double( l[ i ] ) * l[ i ]; pr += double( r[ i ] ) * r[ i ]; plr += double( l[ i ] ) * r[ i ];
                    for ( int k = 0; k < 3; k++ ) { run( bin[ k ], in[ i ] ); run( bout[ k ], 0.70710678f * ( l[ i ] + r[ i ] ) ); }
                }
            }
            double db[ 3 ];
            for ( int k = 0; k < 3; k++ ) db[ k ] = 10.0 * std::log10( bout[ k ].e / bin[ k ].e );
            const double correlation = plr / std::sqrt( pl * pr );
            // (L + R) / sqrt 2 of two uncorrelated unit outputs is unit power too.
            const double expectLow = 10.0 * std::log10( room.t60[ 0 ] / room.t60[ 1 ] ), expectHigh = 10.0 * std::log10( room.t60[ 2 ] / room.t60[ 1 ] );
            Check( std::fabs( db[ 1 ] ) < 1.5 && std::fabs( db[ 0 ] - expectLow ) < 2.0 && std::fabs( db[ 2 ] - expectHigh ) < 2.0 && std::fabs( correlation ) < 0.3,
                Fmt( "room %.1f/%.1f/%.1f s, %.0f m: unit power in: %+.1f dB out in the middle band, %+.1f dB in the bass (expected %+.1f), %+.1f dB in the treble (expected %+.1f); the ears %.2f correlated",
                     room.t60[ 0 ], room.t60[ 1 ], room.t60[ 2 ], room.mfp, db[ 1 ], db[ 0 ], expectLow, db[ 2 ], expectHigh, correlation ) );
        }
        rv.Configure( t60, 3.0f );
        // Set up for another room on the fly (as the audio thread does): a small dry room.
        {
            const float small[ 3 ] = { 0.4f, 0.35f, 0.3f };
            const auto t0 = std::chrono::steady_clock::now();
            for ( int k = 0; k < 100; k++ ) rv.Configure( small, 2.0f, uint32_t( k ) );
            const double us = std::chrono::duration<double, std::micro>( std::chrono::steady_clock::now() - t0 ).count() / 100.0;
            Check( us < 200.0, Fmt( "setting it up for another room takes %.0f us (audio thread budget 5300 us a block)", us ) );
            rv.Configure( t60, 3.0f );
        }

        // Decay per band: the impulse response through band filters, Schroeder's backward integral.
        rv.Reset();
        const int n = rate * 5;
        std::vector<float> ir( size_t( n ), 0.0f ), irR( size_t( n ), 0.0f );
        std::vector<float> impulse( size_t( n ), 0.0f );
        impulse[ 0 ] = 1.0f;
        rv.Process( impulse.data(), ir.data(), irR.data(), n );
        auto measure = [ & ]( float hz )
        {
            // RBJ band-pass, Q 1.4.
            const float w = 6.2831853f * hz / float( rate ), alpha = std::sin( w ) / ( 2.0f * 1.4f ), c = std::cos( w );
            const float a0 = 1 + alpha, b0 = alpha / a0, b2 = -alpha / a0, a1 = -2 * c / a0, a2 = ( 1 - alpha ) / a0;
            std::vector<double> e( static_cast<size_t>( n ) );
            float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            for ( int i = 0; i < n; i++ )
            {
                const float x = ir[ size_t( i ) ];
                const float y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2;
                x2 = x1; x1 = x; y2 = y1; y1 = y;
                e[ size_t( i ) ] = double( y ) * y;
            }
            for ( int i = n - 2; i >= 0; i-- ) e[ size_t( i ) ] += e[ size_t( i + 1 ) ];
            const double top = e[ 0 ];
            int i5 = -1, i25 = -1;
            for ( int i = 0; i < n; i++ )
            {
                const double db = 10.0 * std::log10( e[ size_t( i ) ] / top );
                if ( i5 < 0 && db <= -5.0 ) i5 = i;
                if ( i25 < 0 && db <= -25.0 ) { i25 = i; break; }
            }
            return i5 >= 0 && i25 > i5 ? 3.0 * double( i25 - i5 ) / rate : -1.0;
        };
        const double low = measure( 300.0f ), high = measure( 9000.0f );
        Check( std::fabs( low - t60[ 0 ] ) / t60[ 0 ] < 0.2 && std::fabs( high - t60[ 2 ] ) / t60[ 2 ] < 0.25,
            Fmt( "it rings %.2f s in the bass (set %.1f) and %.2f s in the treble (set %.1f)", low, t60[ 0 ], high, t60[ 2 ] ) );
    }

    // --- In the engine: everything together (occlusion, ways, room reverbs), as heard. ---------

    struct EngineRig
    {
        Engine engine;
        SoundId noise = 0;
        bool Start()
        {
            EngineConfig c;
            c.openDevice = false;
            std::string error;
            if ( !engine.Init( c, error ) ) { std::printf( "    engine init failed: %s\n", error.c_str() ); return false; }
            noise = engine.Sounds().AddMade( "noise", MakeNoise( engine.SampleRate() ) );
            return true;
        }
        std::vector<float> Render( float seconds )
        {
            std::vector<float> out( size_t( seconds * float( engine.SampleRate() ) ) * 2 );
            engine.Render( out.data(), int( out.size() / 2 ) );
            return out;
        }
        // A looping noise at `source`, heard at `listener` facing +x: 2 s to settle (the occlusion
        // thread's results, the reverb filling up), then 1.5 s measured.
        std::vector<float> Hear( Vec3 listener, Vec3 source, int level = 75 )
        {
            ListenerState l;
            l.position = listener;
            engine.SetListener( l );
            for ( int i = 0; i < 4; i++ ) { Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
            PlayParams p;
            p.sound = noise;
            p.position = source;
            p.loop = true;
            p.level = level;
            const VoiceHandle h = engine.Play( p );
            for ( int i = 0; i < 40; i++ ) { Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
            const auto out = Render( 1.5f );
            engine.Stop( h, 0.0f );
            Render( 0.05f );
            return out;
        }
        // The reverb settings' loudness (0: the room reverbs silent, only the dry sound).
        void ReverbLevel( float level )
        {
            if ( Reflections* r = engine.GetReflections() )
            {
                ReflectionSettings rs;
                rs.level = level;
                r->SetSettings( rs );
            }
        }
        void Use( const Scene& scene, std::shared_ptr<const SoundMap> map )
        {
            engine.GetOcclusion()->SetWorld( scene.world, scene.materials );
            engine.SetSoundMap( std::move( map ) );
            std::this_thread::sleep_for( std::chrono::milliseconds( 100 ) );
        }
    };

    // Energy per ear in a band (RBJ band-pass, Q 1.4), dB.
    struct EarsDb { double left, right; double Both() const { return 10.0 * std::log10( 0.5 * ( std::pow( 10.0, left / 10.0 ) + std::pow( 10.0, right / 10.0 ) ) ); } };
    EarsDb BandDb( const std::vector<float>& stereo, float hz, int rate = 48000 )
    {
        const float w = 6.2831853f * hz / float( rate ), alpha = std::sin( w ) / ( 2.0f * 1.4f ), c = std::cos( w );
        const float a0 = 1 + alpha, b0 = alpha / a0, b2 = -alpha / a0, a1 = -2 * c / a0, a2 = ( 1 - alpha ) / a0;
        double e[ 2 ] = { 0, 0 };
        for ( int ch = 0; ch < 2; ch++ )
        {
            float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            for ( size_t i = size_t( ch ); i < stereo.size(); i += 2 )
            {
                const float x = stereo[ i ];
                const float y = b0 * x + b2 * x2 - a1 * y1 - a2 * y2;
                x2 = x1; x1 = x; y2 = y1; y1 = y;
                e[ ch ] += double( y ) * y;
            }
        }
        return { 10.0 * std::log10( std::max( 1e-20, e[ 0 ] ) ), 10.0 * std::log10( std::max( 1e-20, e[ 1 ] ) ) };
    }
    double TotalDb( const std::vector<float>& stereo )
    {
        double e = 0;
        for ( float x : stereo ) e += double( x ) * x;
        return 10.0 * std::log10( std::max( 1e-20, e ) );
    }

    void TestEngine()
    {
        std::puts( "in the engine (occlusion, ways through the openings, room reverbs)" );
        EngineRig rig;
        if ( !rig.Start() ) { Check( false, "engine starts" ); return; }

        // Round a corner of a hallway against the same length in sight. Walls absorbing 15 % (an
        // office or a house; bare concrete rings so long its reverb covers everything else).
        {
            Scene straight( 0.15f );
            CorridorX( straight, 0, 1300, true, true );
            auto ms = std::make_shared<SoundMap>();
            straight.Bake( *ms, { { 600, 48, 64 } } );
            rig.Use( straight, ms );
            const auto los = rig.Hear( { 100, 48, 64 }, { 900, 48, 64 } );
            rig.ReverbLevel( 0.0f );
            const auto losDry = rig.Hear( { 100, 48, 64 }, { 900, 48, 64 } );
            rig.ReverbLevel( 1.0f );

            Scene bend( 0.15f );
            CorridorX( bend, 0, 700, true, false );
            bend.Add( { 700, -16, -16 }, { 716, 112, 144 } );
            bend.Add( { 604, 96, -16 }, { 700, 700, 0 } );
            bend.Add( { 604, 96, 128 }, { 700, 700, 144 } );
            bend.Add( { 588, 112, 0 }, { 604, 700, 128 } );
            bend.Add( { 700, 96, 0 }, { 716, 700, 128 } );
            bend.Add( { 588, 700, -16 }, { 716, 716, 144 } );
            bend.world->solids.erase( std::remove_if( bend.world->solids.begin(), bend.world->solids.end(), []( const geo::ConvexSolid& b )
            {
                return std::fabs( b.mins.y - 96 ) < 1 && std::fabs( b.maxs.y - 112 ) < 1 && b.maxs.x > 650;
            } ), bend.world->solids.end() );
            bend.Add( { 0, 96, 0 }, { 604, 112, 128 } );
            auto mb = std::make_shared<SoundMap>();
            bend.Bake( *mb, { { 300, 48, 64 } } );
            rig.Use( bend, mb );
            const auto round = rig.Hear( { 252, 48, 64 }, { 652, 448, 64 } );
            const EngineStats st = rig.engine.Stats();
            rig.ReverbLevel( 0.0f );
            const auto roundDry = rig.Hear( { 252, 48, 64 }, { 652, 448, 64 } );
            rig.ReverbLevel( 1.0f );

            auto bands = []( const std::vector<float>& x, double out[ 3 ] ) { out[ 0 ] = BandDb( x, 400 ).Both(); out[ 1 ] = BandDb( x, 2500 ).Both(); out[ 2 ] = BandDb( x, 10000 ).Both(); };
            double l[ 3 ], r[ 3 ], ld[ 3 ], rd[ 3 ];
            bands( los, l ); bands( round, r ); bands( losDry, ld ); bands( roundDry, rd );
            const double drop = TotalDb( los ) - TotalDb( round );
            const double dryDrop = TotalDb( losDry ) - TotalDb( roundDry );
            const double dull = ( ld[ 2 ] - rd[ 2 ] ) - ( ld[ 0 ] - rd[ 0 ] );
            std::printf( "    in sight %.1f/%.1f/%.1f dB (dry %.1f/%.1f/%.1f), round the corner %.1f/%.1f/%.1f dB (dry %.1f/%.1f/%.1f); %d room reverbs, you in room %d\n",
                l[ 0 ], l[ 1 ], l[ 2 ], ld[ 0 ], ld[ 1 ], ld[ 2 ], r[ 0 ], r[ 1 ], r[ 2 ], rd[ 0 ], rd[ 1 ], rd[ 2 ], st.roomReverbs, st.listenerRegion );
            Check( st.soundMap && st.listenerRegion >= 0 && st.roomReverbs >= 1, Fmt( "the engine uses the sound map: you are in room %d, %d room reverbs ring", st.listenerRegion, st.roomReverbs ) );
            Check( drop >= 0.5 && drop <= 8.0, Fmt( "20 m round one corner is %.1f dB quieter than in sight, as heard with the reverb (almost as loud)", drop ) );
            // Round 9 ("through a door too quiet"): bass and middle louder round corners, the treble
            // still going: at least 4 dB duller (was 6).
            Check( dryDrop >= 0.5 && dryDrop <= 12.0 && dull >= 4.0, Fmt( "its first sound (no reverb) is %.1f dB quieter and duller: %.1f dB more treble lost than bass", dryDrop, dull ) );
        }

        // Two rooms and a doorway: heard from the doorway; shutting the door.
        {
            Scene s( 0.15f );
            s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
            s.Add( { 400, 0, 0 }, { 416, 180, 144 } );
            s.Add( { 400, 228, 0 }, { 416, 400, 144 } );
            s.Add( { 400, 180, 96 }, { 416, 228, 144 } );
            auto m = std::make_shared<SoundMap>();
            s.Bake( *m, { { 200, 200, 64 } }, { Door{ 42, "prop_door_rotating", { 398, 178, 0 }, { 418, 230, 96 } } } );
            rig.Use( s, m );
            // Facing +x the doorway (408, 204) is ahead and to the right (-y) of (100, 350); the
            // sound behind the wall straight ahead.
            double m0[ 5 ], m1[ 5 ];
            rig.engine.Meter( m0 );
            const auto open = rig.Hear( { 100, 350, 64 }, { 700, 350, 64 } );
            rig.engine.Meter( m1 );
            const EarsDb ears = BandDb( open, 2500 );
            const double dryLean = 10.0 * std::log10( ( m1[ 1 ] - m0[ 1 ] ) / std::max( 1e-20, m1[ 0 ] - m0[ 0 ] ) );
            const double wetLean = 10.0 * std::log10( ( m1[ 3 ] - m0[ 3 ] ) / std::max( 1e-20, m1[ 2 ] - m0[ 2 ] ) );
            rig.engine.SetDoorOpen( 0, 0.0f );
            const auto shut = rig.Hear( { 100, 350, 64 }, { 700, 350, 64 } );
            rig.engine.SetDoorOpen( 0, 1.0f );
            std::printf( "    next room, door open: left %.1f, right %.1f dB (2.5 kHz), the sound itself %.1f dB and the reverb %.1f dB more in the right ear; total %.1f dB open, %.1f dB shut\n",
                ears.left, ears.right, dryLean, wetLean, TotalDb( open ), TotalDb( shut ) );
            Check( dryLean > 3.0 && wetLean > -0.5 && ears.right > ears.left, Fmt( "a sound in the next room comes from the doorway's side: %.1f dB more in the right ear (the reverb %.1f dB)", dryLean, wetLean ) );
            Check( TotalDb( open ) - TotalDb( shut ) >= 15.0, Fmt( "shutting the door: %.1f dB quieter", TotalDb( open ) - TotalDb( shut ) ) );

            // Round 14: Engine::Play no longer works out the way of a sound in another room (2 ms of
            // the game's frame per sound on gm_construct, 140 ms on a big map); the occlusion thread
            // does, and the voice waits for it. Its very first block still comes from the doorway.
            {
                ListenerState l;
                l.position = { 100, 350, 64 };
                rig.engine.SetListener( l );
                for ( int i = 0; i < 4; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
                auto next = [ & ]()
                {
                    PlayParams p;
                    p.sound = rig.noise;
                    p.position = { 700, 350, 64 };
                    p.loop = true;
                    p.level = 75;
                    return rig.engine.Play( p );
                };
                // The block (of 256 frames) the voice is first heard in (0: not in 100), and from where.
                std::vector<float> block( 512 );
                auto firstHeard = [ & ]( VoiceHandle h, Vec3& dir )
                {
                    Vec3 at;
                    for ( int blocks = 1; blocks <= 100; blocks++ )
                    {
                        rig.engine.Render( block.data(), 256 );
                        if ( rig.engine.VoiceDirection( h, dir, at ) ) return blocks;
                        std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) );
                    }
                    return 0;
                };
                auto end = [ & ]( VoiceHandle h ) { rig.engine.Stop( h, 0.0f ); rig.Render( 0.05f ); };
                Vec3 dir;
                const VoiceHandle h = next();
                const int blocks = firstHeard( h, dir );
                end( h );
                std::printf( "    started next door: first heard in block %d, from %.2f / %.2f / %.2f (x right, z back)\n", blocks, dir.x, dir.y, dir.z );
                Check( blocks > 0 && dir.x > 0.2f, Fmt( "a sound started in the next room comes from the doorway's side from its first block (%.2f to the right)", dir.x ) );

                // While its travel is still on its way. Stopped at once: it ends, and the next sound
                // in its slot (the slot's next generation) waits for a travel of its own.
                const VoiceHandle stopped = next();
                rig.engine.Stop( stopped, 0.0f );
                int ending = 0;
                while ( ending < 100 && rig.engine.Stats().activeVoices > 0 ) { rig.engine.Render( block.data(), 256 ); ending++; std::this_thread::sleep_for( std::chrono::milliseconds( 1 ) ); }
                const VoiceHandle again = next();
                Vec3 againDir;
                const int againBlocks = firstHeard( again, againDir );
                end( again );
                std::printf( "    stopped before its travel came: gone after %d blocks; the next sound in its slot first heard in block %d, from %.2f to the right\n", ending, againBlocks, againDir.x );
                Check( ending < 100 && ( again & 0xFFFF ) == ( stopped & 0xFFFF ) && again != stopped && againBlocks > 0 && againDir.x > 0.2f,
                    "a sound stopped before its travel came ends; the next one in its slot comes from the doorway's side" );

                // The sound map taken away before its first block: no travel will come, so it waits at
                // most for its first occlusion result, not the whole 60 ms (12 blocks). Five times: the
                // occlusion thread sometimes answers before the map goes.
                int unmappedBlocks = 0;   // the latest first block of the five (100: one never heard)
                for ( int k = 0; k < 5; k++ )
                {
                    rig.engine.SetSoundMap( m );
                    for ( int i = 0; i < 2; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
                    const VoiceHandle unmapped = next();
                    rig.engine.SetSoundMap( nullptr );
                    Vec3 unmappedDir;
                    const int heardIn = firstHeard( unmapped, unmappedDir );
                    end( unmapped );
                    unmappedBlocks = std::max( unmappedBlocks, heardIn > 0 ? heardIn : 100 );
                }
                // Replaced by another map (the same rooms): its travel comes from one of them, still
                // through the doorway.
                rig.engine.SetSoundMap( m );
                for ( int i = 0; i < 4; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
                const VoiceHandle remapped = next();
                rig.engine.SetSoundMap( std::make_shared<SoundMap>( *m ) );
                Vec3 remappedDir;
                const int remappedBlocks = firstHeard( remapped, remappedDir );
                end( remapped );
                const EngineStats st = rig.engine.Stats();
                std::printf( "    the sound map taken away meanwhile (five times): heard by block %d; replaced: in block %d, from %.2f to the right; %u blocks not finite\n",
                    unmappedBlocks, remappedBlocks, remappedDir.x, st.nonFiniteBlocks );
                Check( unmappedBlocks < 12, Fmt( "the sound map taken away while a travel was on its way: heard by block %d", unmappedBlocks ) );
                Check( remappedBlocks > 0 && remappedDir.x > 0.2f && st.nonFiniteBlocks == 0, Fmt( "the sound map replaced while a travel was on its way: from the doorway's side (%.2f to the right)", remappedDir.x ) );
            }
        }

        // One room: the reverb's level against the direct sound, as the room's absorption says.
        {
            Scene s( 0.05f );
            s.Shell( { 0, 0, 0 }, { 600, 400, 200 } );
            auto m = std::make_shared<SoundMap>();
            s.Bake( *m, { { 300, 200, 64 } } );
            rig.Use( s, m );
            double before[ 5 ], after[ 5 ];
            rig.engine.Meter( before );
            rig.Hear( { 150, 200, 64 }, { 450, 200, 64 } );
            rig.engine.Meter( after );
            const double dry = ( after[ 0 ] - before[ 0 ] ) + ( after[ 1 ] - before[ 1 ] ), wet = ( after[ 2 ] - before[ 2 ] ) + ( after[ 3 ] - before[ 3 ] );
            Propagator prop( *m );
            const int room = m->RegionAt( { 300, 200, 64 } );
            const double energy = 16.0 * 3.14159265 / prop.Absorption( room, 1 );
            const double direct = DistanceGain( UnitsToMetres( 300.0f ), 75, DistanceSettings{} );
            const double expected = 10.0 * std::log10( energy / ( direct * direct ) );
            const double measured = 10.0 * std::log10( std::max( 1e-20, wet ) / std::max( 1e-20, dry ) );
            std::printf( "    room %.0f m3, T60 %.2f s: reverb %.1f dB against the direct sound (expected %.1f)\n", m->regions[ size_t( room ) ].volume, m->regions[ size_t( room ) ].reverbTime[ 1 ], measured, expected );
            Check( std::fabs( measured - expected ) < 3.0, Fmt( "the room's reverb is %.1f dB against the direct sound (statistical room acoustics: %.1f)", measured, expected ) );

            // Round 11: a shot with its own recorded echo (a 1.5 s tail) in this ringing room: with
            // the gate its recorded tail is shortened (the dry sound's energy after the onset falls)
            // while the room's reverb is untouched.
            const int rate = rig.engine.SampleRate();
            SoundData wetShot;
            wetShot.channels = 1;
            wetShot.frames = int64_t( rate ) * 2;
            wetShot.samples.resize( size_t( wetShot.frames ) );
            std::mt19937 rng( 7 );
            std::uniform_real_distribution<float> u( -1.0f, 1.0f );
            for ( int64_t i = 0; i < wetShot.frames; i++ )
            {
                const float t = float( i ) / float( rate );
                wetShot.samples[ size_t( i ) ] = u( rng ) * ( t < 0.02f ? 0.8f : 0.2f * std::pow( 10.0f, -3.0f * ( t - 0.02f ) / 1.5f ) );
            }
            wetShot.bakedReverb = BakedReverb( wetShot, rate, &wetShot.tailStart );
            const SoundId shotId = rig.engine.Sounds().AddMade( "wet_shot", std::move( wetShot ) );
            // The recorded tail measured from 0.4 s on (the gate is fully in by then), the room's
            // reverb over the whole shot; each shot starts in silence (the room's tail of the noise
            // above, and of the previous shot, has died away).
            auto shoot = [ & ]( float gateDb, double* lateDry, double* wetOut )
            {
                ListenerState l;
                l.position = { 150, 200, 64 };
                rig.engine.SetListener( l );
                for ( int i = 0; i < 4; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
                rig.Render( 6.0f );
                PlayParams p;
                p.sound = shotId;
                p.position = { 450, 200, 64 };
                p.tailGateDb = gateDb;
                double a[ 5 ], mid[ 5 ], b[ 5 ];
                rig.engine.Meter( a );
                rig.engine.Play( p );
                for ( int i = 0; i < 8; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
                rig.engine.Meter( mid );
                for ( int i = 0; i < 40; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) ); }
                rig.engine.Meter( b );
                *lateDry = ( b[ 0 ] - mid[ 0 ] ) + ( b[ 1 ] - mid[ 1 ] );
                *wetOut = ( b[ 2 ] - a[ 2 ] ) + ( b[ 3 ] - a[ 3 ] );
            };
            double dryKept, wetKept, dryGated, wetGated;
            shoot( 0.0f, &dryKept, &wetKept );
            shoot( 18.0f, &dryGated, &wetGated );
            const double dryDrop = 10.0 * std::log10( std::max( 1e-20, dryKept ) / std::max( 1e-20, dryGated ) );
            const double wetChange = 10.0 * std::log10( std::max( 1e-20, wetGated ) / std::max( 1e-20, wetKept ) );
            const int shotRoom = m->RegionAt( { 450, 200, 64 } );
            std::printf( "    recorded echo, gate 18 dB, room T60 %.2f s: its tail after 0.4 s %.1f dB quieter, the room's reverb %+.1f dB\n",
                shotRoom >= 0 ? m->regions[ size_t( shotRoom ) ].reverbTime[ 1 ] : 0.0f, dryDrop, wetChange );
            Check( dryDrop > 6.0 && std::fabs( wetChange ) < 1.5, Fmt( "a recorded echo in a ringing room is shortened (%.1f dB quieter after 0.4 s) and the room's reverb stays (%+.1f dB)", dryDrop, wetChange ) );
        }

        rig.engine.SetSoundMap( nullptr );
        rig.Render( 0.1f );
        Check( !rig.engine.Stats().soundMap, "and without a sound map it plays on as before" );
        rig.engine.Shutdown();
    }

    // Round 11, stage 4: one coherent direction per sound (reports/raw/r11/directions.md section 4,
    // its scenes S2 from the probe in reports/raw/r11/scratch_directions).
    void TestDirections()
    {
        std::printf( "directions (one coherent direction per sound)\n" );

        // Two doorways between the same two rooms (S2).
        Scene s( 0.15f );
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 40, 144 } );
        s.Add( { 400, 88, 0 }, { 416, 312, 144 } );
        s.Add( { 400, 360, 0 }, { 416, 400, 144 } );
        s.Add( { 400, 40, 96 }, { 416, 88, 144 } );
        s.Add( { 400, 312, 96 }, { 416, 360, 144 } );
        auto m = std::make_shared<SoundMap>();
        s.Bake( *m, { { 200, 200, 64 } } );
        {
            Propagator prop( *m );
            const Propagation p = prop.Compute( { 650, 200, 64 }, { 150, 200, 64 } );
            bool vias = p.wayCount == 2;
            for ( int w = 0; w < p.wayCount; w++ )
            {
                const Vec3 d = p.ways[ w ].via - p.ways[ w ].from;
                vias = vias && Dot( d, d ) > 1.0f && p.ways[ w ].entryHalfWidth >= 48.0f && p.ways[ w ].via.x < 400.0f;
            }
            Check( vias, Fmt( "each way knows the point it comes through its doorway from (%d ways, via x %.0f / %.0f)", p.wayCount,
                p.wayCount > 0 ? p.ways[ 0 ].via.x : 0.0f, p.wayCount > 1 ? p.ways[ 1 ].via.x : 0.0f ) );

            // A listener stepping through a doorway: the room changes after 2 passes, at once a
            // voxel deep, and stays put while it stands in the opening's plane.
            const int a = m->RegionAt( { 300, 64, 64 } ), b = m->RegionAt( { 600, 64, 64 } );
            Vec3 step{ 380, 64, 64 };   // the first point through the doorway that is the next room
            while ( step.x < 480.0f && m->RegionAt( step ) != b ) step.x += 2.0f;
            Propagator::RegionHold hold;
            const int r0 = prop.HoldRegion( { 380, 64, 64 }, hold );
            const int r1 = prop.HoldRegion( step, hold );
            const int r2 = prop.HoldRegion( step, hold );
            Propagator::RegionHold far;
            prop.HoldRegion( { 300, 64, 64 }, far );
            const int r3 = prop.HoldRegion( { 600, 64, 64 }, far );
            const Propagation held = prop.Compute( step, { 150, 200, 64 }, r1, -1 );
            Check( a != b && r0 == a && r1 == a && r2 == b && r3 == b && held.listenerRegion == a,
                Fmt( "a room change counts after 2 passes or a voxel deep (rooms %d/%d at x %.0f: %d, %d, %d; deep %d)", a, b, step.x, r0, r1, r2, r3 ) );
        }

        EngineRig rig;
        if ( !rig.Start() ) { Check( false, "engine starts" ); return; }
        rig.Use( s, m );
        auto listen = [ & ]( Vec3 at )
        {
            ListenerState l;
            l.position = at;
            l.forward = { 1, 0, 0 };
            l.up = { 0, 0, 1 };
            rig.engine.SetListener( l );
        };
        auto play = [ & ]( Vec3 at )
        {
            PlayParams p;
            p.sound = rig.noise;
            p.position = at;
            p.loop = true;
            p.level = 75;
            return rig.engine.Play( p );
        };
        auto db = []( double e ) { return 10.0 * std::log10( std::max( 1e-20, e ) ); };

        // Midway between the doorways, the source behind the wall's middle: symmetric, so centred
        // (it was 4.1 dB toward one door, all of both ways' energy played from the first).
        {
            listen( { 650, 200, 64 } );
            for ( int i = 0; i < 4; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
            const VoiceHandle h = play( { 150, 200, 64 } );
            for ( int i = 0; i < 40; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
            double e0[ 4 ], e1[ 4 ];
            float occ = 0.0f;
            bool pathing = false;
            rig.engine.VoiceEnergy( h, e0, occ, pathing );
            for ( int i = 0; i < 20; i++ ) { rig.Render( 0.075f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
            rig.engine.VoiceEnergy( h, e1, occ, pathing );
            rig.engine.Stop( h, 0.0f );
            rig.Render( 0.3f );
            const double lr = db( e1[ 1 ] - e0[ 1 ] ) - db( e1[ 0 ] - e0[ 0 ] );
            const double apart = db( ( e1[ 2 ] - e0[ 2 ] ) + ( e1[ 3 ] - e0[ 3 ] ) ) - db( ( e1[ 0 ] - e0[ 0 ] ) + ( e1[ 1 ] - e0[ 1 ] ) );
            std::printf( "    two doorways, symmetric: R-L %+.1f dB; a separate way render %.0f dB under the one dry render\n", lr, apart );
            Check( std::fabs( lr ) <= 1.5, Fmt( "two doorways either side of you, the sound behind the wall's middle is centred: R-L %+.1f dB (at most 1.5)", lr ) );
            Check( apart < -100.0, Fmt( "the ways are part of the one dry render, not a second one (%.0f dB)", apart ) );
        }

        // Walking along the wall past both doorways at 200 u/s: no step of the dry sound's balance
        // over 3 dB in 0.1 s (it was 4.8 dB, the way swapping doors at the centre line).
        {
            listen( { 600, 20, 64 } );
            for ( int i = 0; i < 4; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
            const VoiceHandle h = play( { 150, 200, 64 } );
            for ( int i = 0; i < 30; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 15 ) ); }
            double prev[ 4 ], now[ 4 ];
            float occ = 0.0f;
            bool pathing = false;
            rig.engine.VoiceEnergy( h, prev, occ, pathing );
            std::vector<double> lrs;
            for ( int step = 0; step <= 36; step++ )
            {
                listen( { 600, 20.0f + 10.0f * float( step ), 64 } );
                rig.Render( 0.05f );
                std::this_thread::sleep_for( std::chrono::milliseconds( 25 ) );
                rig.engine.VoiceEnergy( h, now, occ, pathing );
                lrs.push_back( db( now[ 1 ] - prev[ 1 ] ) - db( now[ 0 ] - prev[ 0 ] ) );
                std::copy( now, now + 4, prev );
            }
            rig.engine.Stop( h, 0.0f );
            rig.Render( 0.3f );
            double worst = 0.0;
            for ( size_t i = 2; i < lrs.size(); i++ ) worst = std::max( worst, std::fabs( lrs[ i ] - lrs[ i - 2 ] ) );
            std::printf( "    walking past both doorways: R-L %+.1f .. %+.1f .. %+.1f dB, biggest change %.1f dB per 0.1 s\n", lrs.front(), lrs[ lrs.size() / 2 ], lrs.back(), worst );
            Check( worst <= 3.0, Fmt( "walking past two doorways the sound turns smoothly: at most %.1f dB of balance change per 0.1 s (3)", worst ) );
            // Round 12 (A8): the doorways' centres are now in the middle of the openings (x 404,
            // z 48; they were at x 416, z 44, the cube faces), a little farther ahead of the
            // listener, so the end balance is a little smaller (+1.1 dB with beta4, +0.8 now).
            Check( lrs.front() < -1.0 && lrs.back() > 0.5, Fmt( "and it ends on the near doorway's side each time: R-L %+.1f at the start (left), %+.1f at the end (right)", lrs.front(), lrs.back() ) );
        }
        rig.engine.Shutdown();
    }

    // Deafness (milestone 5, the plan's pass criteria): during the silence everything is at least
    // 60 dB down, at the end back within 1 dB; the bass comes back before the treble.
    void TestDeafness()
    {
        std::puts( "deafness after a blast" );
        EngineRig rig;
        if ( !rig.Start() ) { Check( false, "engine starts" ); return; }
        EngineSettings es;
        es.ringToneLevel = 0.0f;   // the tone apart, to measure the silence
        rig.engine.SetSettings( es );
        ListenerState l;
        rig.engine.SetListener( l );
        PlayParams p;
        p.sound = rig.noise;
        p.position = { 100, 0, 0 };
        p.loop = true;
        const VoiceHandle h = rig.engine.Play( p );
        rig.Render( 0.5f );
        const auto before = rig.Render( 1.0f );
        DeafParams d;
        d.silence = 2.0f;
        d.recovery = 5.0f;
        rig.engine.Deafen( d );
        rig.Render( 0.3f );                                  // the bang, then hearing goes
        const auto silent = rig.Render( 1.5f );              // 0.3 .. 1.8 s: silent
        const float hearingSilent = rig.engine.Hearing();
        rig.Render( 0.5f + 2.0f );                           // to 4.3 s: 2.1 s into the return
        const auto middle = rig.Render( 0.5f );              // 4.3 .. 4.8 s
        rig.Render( 2.6f );                                  // past 7.2 s: back
        const auto after = rig.Render( 1.0f );
        rig.engine.Stop( h, 0.0f );
        const double silentDrop = TotalDb( before ) - TotalDb( silent );
        const double back = TotalDb( before ) - TotalDb( after );
        const double lowLoss = BandDb( before, 400 ).Both() - BandDb( middle, 400 ).Both();
        const double highLoss = BandDb( before, 10000 ).Both() - BandDb( middle, 10000 ).Both();
        Check( silentDrop >= 60.0 && hearingSilent < 0.01f, Fmt( "during the silence everything is %.0f dB down (you hear %.4f)", silentDrop, hearingSilent ) );
        Check( std::fabs( back ) < 1.0, Fmt( "after silence and return it is back within %.2f dB", std::fabs( back ) ) );
        Check( highLoss > lowLoss + 6.0, Fmt( "half way back the bass is %.1f dB down and the treble %.1f dB: the bass comes back first", lowLoss, highLoss ) );

        // With the tone: during the silence only the tone (a few kHz, capped).
        es.ringToneLevel = 0.126f;
        rig.engine.SetSettings( es );
        const VoiceHandle h2 = rig.engine.Play( p );
        rig.Render( 0.5f );
        rig.engine.Deafen( d );
        rig.Render( 0.3f );
        const auto toneOnly = rig.Render( 1.0f );
        rig.engine.Stop( h2, 0.0f );
        // A pure tone of amplitude 0.126 in each ear: energy n * 0.126^2 / 2.
        const double expected = 10.0 * std::log10( double( toneOnly.size() ) * 0.126 * 0.126 / 2.0 );
        Check( std::fabs( TotalDb( toneOnly ) - expected ) < 0.5, Fmt( "with the ringing tone on, the silence holds only the tone (%.2f dB from a pure tone)", TotalDb( toneOnly ) - expected ) );

        // Respawning ends it: hearing back over half a second, the tone gone.
        {
            const VoiceHandle h3 = rig.engine.Play( p );
            rig.Render( 0.5f );
            const auto ref = rig.Render( 0.5f );
            DeafParams big;
            big.silence = 4.0f;
            big.recovery = 15.0f;
            rig.engine.Deafen( big );
            rig.Render( 1.0f );
            rig.engine.EndDeafness( 0.5f );
            rig.Render( 0.7f );
            const auto restored = rig.Render( 0.5f );
            rig.engine.Stop( h3, 0.0f );
            rig.Render( 0.1f );
            Check( std::fabs( TotalDb( restored ) - TotalDb( ref ) ) < 1.0 && rig.engine.Hearing() > 0.999f,
                Fmt( "respawning ends the deafness: 0.7 s later it is back within %.2f dB, tone gone", std::fabs( TotalDb( restored ) - TotalDb( ref ) ) ) );
        }
        rig.engine.Shutdown();
    }

    // A real map from its BSP file (pbs_soundmap_tests map <path> [voxel]): parse, build, bake
    // with the map's own seeds (static props, brush entities), report. Sky by its tool texture.
    int BakeMapFile( const std::string& path, float voxel )
    {
        std::ifstream file( path, std::ios::binary );
        if ( !file ) { std::printf( "no %s\n", path.c_str() ); return 2; }
        const std::vector<uint8_t> bytes( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>() );
        geo::Bsp bsp;
        std::string error;
        if ( !geo::ParseBspFile( bytes, bsp, error ) ) { std::printf( "parse: %s\n", error.c_str() ); return 2; }
        auto world = std::make_shared<geo::World>();
        geo::BuildInput bi;
        bi.bsp = &bsp;
        if ( !geo::BuildWorld( bi, *world, error ) ) { std::printf( "build: %s\n", error.c_str() ); return 2; }
        std::vector<AcousticMaterial> materials( 2 );
        materials[ 0 ].name = "concrete";
        for ( int b = 0; b < 3; b++ ) materials[ 0 ].absorption[ b ] = 0.05f;
        materials[ 1 ].name = "sky";
        for ( int b = 0; b < 3; b++ ) materials[ 1 ].absorption[ b ] = 1.0f;
        world->surfaceMaterial.assign( world->surfaces.size(), 0 );
        int skySurfaces = 0;
        for ( size_t i = 0; i < world->surfaces.size(); i++ )
        {
            std::string up = world->surfaces[ i ];
            for ( char& c : up ) c = char( std::toupper( static_cast<unsigned char>( c ) ) );
            if ( up.find( "TOOLS/TOOLSSKY" ) == 0 ) { world->surfaceMaterial[ i ] = 1; skySurfaces++; }
        }
        {
            // The highest solids that aren't sky (they set how high outdoor air reaches).
            std::vector<size_t> order( world->solids.size() );
            std::iota( order.begin(), order.end(), size_t( 0 ) );
            std::sort( order.begin(), order.end(), [ & ]( size_t a, size_t b ) { return world->solids[ a ].maxs.z > world->solids[ b ].maxs.z; } );
            int shown = 0;
            for ( size_t i : order )
            {
                const auto& so = world->solids[ i ];
                const int surf = so.surface;
                if ( surf >= 0 && world->surfaceMaterial[ size_t( surf ) ] == 1 ) continue;
                if ( so.kind != geo::SolidKind::Block ) continue;
                std::printf( "  high solid %zu: %s, x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f\n", i, surf >= 0 ? world->surfaces[ size_t( surf ) ].c_str() : "?",
                    so.mins.x, so.maxs.x, so.mins.y, so.maxs.y, so.mins.z, so.maxs.z );
                if ( ++shown >= 12 ) break;
            }
            float tzMax = -1e9f;
            int high = 0;
            Vec3 tlo{ 1e9f, 1e9f, 1e9f }, thi{ -1e9f, -1e9f, -1e9f };
            for ( const Vec3& v : world->terrain.vertices )
            {
                tzMax = std::max( tzMax, v.z );
                if ( v.z > 2000.0f ) high++;
                tlo = { std::min( tlo.x, v.x ), std::min( tlo.y, v.y ), std::min( tlo.z, v.z ) };
                thi = { std::max( thi.x, v.x ), std::max( thi.y, v.y ), std::max( thi.z, v.z ) };
            }
            std::printf( "  terrain: %zu vertices, %d above z 2000, x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f\n", world->terrain.vertices.size(), high, tlo.x, thi.x, tlo.y, thi.y, tlo.z, thi.z );
            // Solids by footprint: the biggest ones and how high they reach.
            std::sort( order.begin(), order.end(), [ & ]( size_t a, size_t b )
            {
                const auto& sa = world->solids[ a ];
                const auto& sb = world->solids[ b ];
                return ( sa.maxs.x - sa.mins.x ) * ( sa.maxs.y - sa.mins.y ) > ( sb.maxs.x - sb.mins.x ) * ( sb.maxs.y - sb.mins.y );
            } );
            for ( size_t k = 0; k < 8 && k < order.size(); k++ )
            {
                const auto& so = world->solids[ order[ k ] ];
                std::printf( "  wide solid %zu: %s%s, x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f\n", order[ k ], so.surface >= 0 ? world->surfaces[ size_t( so.surface ) ].c_str() : "?",
                    so.kind == geo::SolidKind::Block ? "" : " (not blocking)", so.mins.x, so.maxs.x, so.mins.y, so.maxs.y, so.mins.z, so.maxs.z );
            }
        }
        std::vector<Vec3> seeds;
        for ( const Vec3& p : bsp.spawnPoints ) seeds.push_back( p + Vec3{ 0, 0, 40 } );
        for ( const auto& prop : bsp.props ) seeds.push_back( prop.origin + Vec3{ 0, 0, 16 } );
        for ( const auto& e : bsp.brushEntities )
            if ( e.model > 0 && size_t( e.model ) < bsp.models.size() )
                seeds.push_back( ( bsp.models[ size_t( e.model ) ].mins + bsp.models[ size_t( e.model ) ].maxs ) * 0.5f + e.origin );
        std::printf( "%s: %zu solids, %zu terrain triangles, %zu surfaces (%d sky), %zu seeds, map %.0f..%.0f x %.0f..%.0f x %.0f..%.0f\n", path.c_str(),
            world->solids.size(), world->terrain.triangles.size(), world->surfaces.size(), skySurfaces, seeds.size(),
            world->mins.x, world->maxs.x, world->mins.y, world->maxs.y, world->mins.z, world->maxs.z );
        BakeInput in;
        in.world = world.get();
        in.materials = materials;
        in.seeds = seeds;
        for ( const Vec3& p : bsp.spawnPoints ) in.people.push_back( p + Vec3{ 0, 0, 40 } );
        for ( const Vec3& p : bsp.teleports ) in.teleports.push_back( p + Vec3{ 0, 0, 16 } );
        in.skyCameras = bsp.skyCameras;
        in.settings.voxel = voxel;
        std::string lastStep;
        in.progress = [ & ]( const char* step, float ) { if ( lastStep != step ) { lastStep = step; std::printf( "  %s\n", step ); } };
        SoundMap m;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = soundmap::Bake( in, m, error );
        std::printf( "bake %s in %.1f s%s%s\n", ok ? "done" : "FAILED", std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count(), ok ? "" : ": ", error.c_str() );
        std::printf( "  %zu spawn points, %zu sky cameras, %u skyboxes left out, %u rooms joined over wide openings\n", bsp.spawnPoints.size(), bsp.skyCameras.size(), m.stats.skyboxes, m.stats.openMerges );
        int outdoor = 0, ringing = 0;
        for ( const Region& r : m.regions )
        {
            if ( r.outdoor ) outdoor++;
            if ( r.reverbTime[ 1 ] > 3.0f ) ringing++;
        }
        std::printf( "  %d rooms outdoors, %d ringing over 3 s\n", outdoor, ringing );
        std::printf( "  %zu rooms in %u spaces, %zu portals, %.0f-unit cubes, %llu air cubes, bake %.1f s (phases %.2f/%.2f/%.2f/%.2f/%.2f/%.2f/%.2f/%.3f)\n", m.regions.size(), m.stats.spaces, m.portals.size(), m.stats.voxelSize,
            (unsigned long long)m.stats.airVoxels, m.stats.seconds, m.stats.phaseSeconds[ 0 ], m.stats.phaseSeconds[ 1 ], m.stats.phaseSeconds[ 2 ], m.stats.phaseSeconds[ 3 ], m.stats.phaseSeconds[ 4 ],
            m.stats.phaseSeconds[ 5 ], m.stats.phaseSeconds[ 6 ], m.stats.phaseSeconds[ 7 ] );
        if ( ok ) Describe( m );
        return ok ? 0 : 1;
    }

    // A 16-bit WAV of noise, for the sound bank's decoder (the game hands it file bytes).
    std::vector<uint8_t> MakeWavBytes( int rate, float seconds, unsigned seed )
    {
        const uint32_t frames = uint32_t( float( rate ) * seconds ), data = frames * 2;
        std::vector<uint8_t> b;
        auto u32 = [ & ]( uint32_t v ) { for ( int k = 0; k < 4; k++ ) b.push_back( uint8_t( v >> ( 8 * k ) ) ); };
        auto u16 = [ & ]( uint16_t v ) { b.push_back( uint8_t( v ) ); b.push_back( uint8_t( v >> 8 ) ); };
        auto tag = [ & ]( const char* t ) { b.insert( b.end(), t, t + 4 ); };
        tag( "RIFF" ); u32( 36 + data ); tag( "WAVE" );
        tag( "fmt " ); u32( 16 ); u16( 1 ); u16( 1 ); u32( uint32_t( rate ) ); u32( uint32_t( rate ) * 2 ); u16( 2 ); u16( 16 );
        tag( "data" ); u32( data );
        std::mt19937 rng( seed );
        std::uniform_int_distribution<int> d( -12000, 12000 );
        for ( uint32_t i = 0; i < frames; i++ ) u16( uint16_t( int16_t( d( rng ) ) ) );
        return b;
    }

    // A whole game session as the module lives it, over and over (hunting the map-change crash,
    // 2026-10-18): the map built and handed to occlusion and reverb, the sound map baked on its
    // own thread, sounds started, moved and stopped on the game thread while an audio thread
    // renders, moving props, doors, deafness; then everything shut down in the module's order
    // (module.cpp ShutdownEngine). Built with AddressSanitizer (tools/build-asan.ps1) it stops
    // at the first bad memory access. pbs_soundmap_tests life <bsp> [rounds] [seconds]
    int Lifecycle( const std::string& path, int rounds, float seconds )
    {
        std::ifstream file( path, std::ios::binary );
        if ( !file ) { std::printf( "no %s\n", path.c_str() ); return 2; }
        const std::vector<uint8_t> bytes( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>() );
        for ( int round = 1; round <= rounds; round++ )
        {
            const auto roundStart = std::chrono::steady_clock::now();
            geo::Bsp bsp;
            std::string error;
            if ( !geo::ParseBspFile( bytes, bsp, error ) ) { std::printf( "parse: %s\n", error.c_str() ); return 2; }
            auto world = std::make_shared<geo::World>();
            geo::BuildInput bi;
            bi.bsp = &bsp;
            if ( !geo::BuildWorld( bi, *world, error ) ) { std::printf( "build: %s\n", error.c_str() ); return 2; }
            std::vector<AcousticMaterial> materials( 2 );
            materials[ 0 ].name = "concrete";
            for ( int b = 0; b < 3; b++ ) materials[ 0 ].absorption[ b ] = 0.05f;
            materials[ 1 ].name = "sky";
            for ( int b = 0; b < 3; b++ ) materials[ 1 ].absorption[ b ] = 1.0f;
            world->surfaceMaterial.assign( world->surfaces.size(), 0 );
            for ( size_t i = 0; i < world->surfaces.size(); i++ )
            {
                std::string up = world->surfaces[ i ];
                for ( char& c : up ) c = char( std::toupper( static_cast<unsigned char>( c ) ) );
                if ( up.find( "TOOLS/TOOLSSKY" ) == 0 ) world->surfaceMaterial[ i ] = 1;
            }
            std::vector<Vec3> seeds;
            for ( const Vec3& p : bsp.spawnPoints ) seeds.push_back( p + Vec3{ 0, 0, 40 } );
            for ( const auto& prop : bsp.props ) seeds.push_back( prop.origin + Vec3{ 0, 0, 16 } );
            if ( seeds.empty() ) { std::printf( "no seeds in the map\n" ); return 2; }

            auto engine = std::make_unique<Engine>();
            EngineConfig config;
            config.openDevice = false;
            if ( !engine->Init( config, error ) ) { std::printf( "engine: %s\n", error.c_str() ); return 2; }
            const int rate = engine->SampleRate();
            const SoundId noise = engine->Sounds().AddMade( "noise", MakeNoise( rate ) );
            std::vector<SoundId> files;
            for ( unsigned k = 0; k < 6; k++ ) files.push_back( engine->Sounds().Request( "file" + std::to_string( k ) + ".wav", MakeWavBytes( rate, 0.1f + 0.2f * float( k ), k ) ) );

            // The device's thread, as in the game.
            std::atomic<bool> stopAudio{ false };
            std::thread audio( [ & ]
            {
                std::vector<float> block( size_t( config.frameSize ) * 2 );
                while ( !stopAudio ) { engine->Render( block.data(), config.frameSize ); std::this_thread::sleep_for( std::chrono::milliseconds( 3 ) ); }
            } );

            // MapActivate: reverb (with the spots, so they run too) and occlusion get the world.
            ReflectionSettings rs;
            rs.perSource = true;
            engine->GetReflections()->SetSettings( rs );
            engine->GetReflections()->SetWorld( world, materials );
            engine->GetOcclusion()->SetWorld( world, materials );

            // SoundMapBake: its own thread; every other round is cut short by the shutdown.
            std::atomic<bool> cancel{ false }, bakeDone{ false };
            std::shared_ptr<SoundMap> baked;
            std::thread bake( [ & ]
            {
                BakeInput in;
                in.world = world.get();
                in.materials = materials;
                in.seeds = seeds;
                in.skyCameras = bsp.skyCameras;
                in.settings.voxel = 32.0f;
                in.cancel = &cancel;
                auto m = std::make_shared<SoundMap>();
                std::string e;
                if ( soundmap::Bake( in, *m, e ) ) baked = m;
                bakeDone = true;
            } );
            const float playFor = ( round % 2 == 0 ) ? seconds * 0.3f : seconds;

            std::mt19937 rng{ unsigned( round ) };
            std::uniform_real_distribution<float> u( 0.0f, 1.0f );
            auto pick = [ & ]() { return seeds[ size_t( u( rng ) * float( seeds.size() - 1 ) ) ]; };
            std::vector<std::vector<Vec3>> hull( 1 );
            {
                const Vec3 lo{ -16, -16, -16 }, hi{ 16, 16, 16 };
                const Vec3 c[ 8 ] = { { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, hi.y, lo.z }, { lo.x, hi.y, lo.z }, { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } };
                const int f[ 12 ][ 3 ] = { { 0, 2, 1 }, { 0, 3, 2 }, { 4, 5, 6 }, { 4, 6, 7 }, { 0, 1, 5 }, { 0, 5, 4 }, { 1, 2, 6 }, { 1, 6, 5 }, { 2, 3, 7 }, { 2, 7, 6 }, { 3, 0, 4 }, { 3, 4, 7 } };
                for ( const auto& t : f ) for ( int k = 0; k < 3; k++ ) hull[ 0 ].push_back( c[ t[ k ] ] );
            }
            std::vector<VoiceHandle> voices;
            bool handed = false;
            int frames = 0, plays = 0, doors = 0;
            Vec3 at = pick(), to = pick();
            const auto start = std::chrono::steady_clock::now();
            while ( std::chrono::duration<float>( std::chrono::steady_clock::now() - start ).count() < playFor )
            {
                frames++;
                // Walk between places on the map.
                const Vec3 d = to - at;
                const float len = std::sqrt( Dot( d, d ) );
                if ( len < 40.0f ) to = pick();
                else at = at + d * ( 12.0f / len );
                ListenerState l;
                l.position = at;
                engine->SetListener( l );

                if ( u( rng ) < 0.3f )
                {
                    PlayParams p;
                    p.sound = u( rng ) < 0.3f ? noise : files[ size_t( u( rng ) * 5.99f ) ];
                    p.position = u( rng ) < 0.5f ? pick() : at + Vec3{ 200.0f * u( rng ), 200.0f * u( rng ), 0.0f };
                    p.level = u( rng ) < 0.1f ? 140 : 60 + int( 40.0f * u( rng ) );
                    p.loop = u( rng ) < 0.1f;
                    p.attached = u( rng ) < 0.1f;
                    const VoiceHandle h = engine->Play( p );
                    if ( h != kNoVoice ) { voices.push_back( h ); plays++; }
                }
                for ( VoiceHandle& h : voices )
                {
                    if ( !engine->VoiceAlive( h ) ) { h = kNoVoice; continue; }
                    if ( u( rng ) < 0.2f ) engine->Update( h, pick(), {}, 0.5f + 0.5f * u( rng ), 1.0f );
                    if ( u( rng ) < 0.02f ) { engine->Stop( h, 0.05f ); h = kNoVoice; }
                }
                voices.erase( std::remove( voices.begin(), voices.end(), kNoVoice ), voices.end() );

                // Moving props (Lua tracks them at 20 Hz) and the people around.
                for ( int key = 1; key <= 6; key++ )
                {
                    const geo::Transform t = geo::Transform::FromAngles( at + Vec3{ 100.0f * float( key ), 0, 0 }, { 0, float( frames * key % 360 ), 0 } );
                    if ( frames % 50 == key ) { engine->GetOcclusion()->RemoveObject( key ); engine->GetReflections()->RemoveObject( key ); }
                    else if ( frames % 50 == key + 1 || frames == 1 ) { engine->GetOcclusion()->SetHullObject( key, hull, 0, t ); engine->GetReflections()->SetHullObject( key, hull, 0, t ); }
                    else if ( frames % 3 == 0 ) { engine->GetOcclusion()->MoveObject( key, t ); engine->GetReflections()->MoveObject( key, t ); }
                }
                engine->SetBodies( { Body{ at + Vec3{ 60, 0, -40 }, at + Vec3{ 60, 0, 20 } }, Body{ at + Vec3{ -80, 30, -40 }, at + Vec3{ -80, 30, 20 } } } );

                // The bake's result reaches the engine on the game thread (Sync), then the doors.
                if ( !handed && bakeDone && baked ) { engine->SetSoundMap( baked ); handed = true; }
                if ( handed && !baked->doors.empty() && u( rng ) < 0.2f ) { engine->SetDoorOpen( int( u( rng ) * float( baked->doors.size() - 1 ) ), u( rng ) ); doors++; }
                if ( handed && u( rng ) < 0.05f ) (void)engine->Travel( at, pick() );
                if ( u( rng ) < 0.01f ) { DeafParams dp; dp.silence = 0.5f; dp.recovery = 1.0f; engine->Deafen( dp ); }
                if ( u( rng ) < 0.005f ) engine->EndDeafness( 0.5f );
                if ( u( rng ) < 0.01f ) { EngineSettings es; es.masterGain = u( rng ); es.otherRooms = u( rng ) * 3.0f; engine->SetSettings( es ); }
                if ( u( rng ) < 0.002f ) { engine->SetPaused( true ); engine->SetPaused( false ); }
                (void)engine->Stats();
                std::this_thread::sleep_for( std::chrono::milliseconds( 16 ) );
            }

            // ShutdownEngine: ShutdownMaps (the bake joined, the sound map gone, the worlds
            // cleared), then the engine, whose first step stops the device's thread.
            const EngineStats st = engine->Stats();
            cancel = true;
            bake.join();
            engine->SetSoundMap( nullptr );
            engine->GetOcclusion()->ClearWorld();
            engine->GetReflections()->ClearWorld();
            stopAudio = true;
            audio.join();
            engine->Shutdown();
            engine.reset();
            std::printf( "round %d: %.1f s, %d frames, %d sounds, %llu blocks, sound map %s (%zu rooms), %d door changes, shut down\n", round,
                std::chrono::duration<double>( std::chrono::steady_clock::now() - roundStart ).count(), frames, plays, (unsigned long long)st.blocks,
                handed ? "used" : ( bakeDone ? "not used" : "cut short" ), baked ? baked->regions.size() : size_t( 0 ), doors );
        }
        std::printf( "%d rounds without a bad memory access\n", rounds );
        return 0;
    }

    // A town of 100 houses with doors, to time a bake of a real size.
    void TestTown()
    {
        std::printf( "a town of houses (timing)\n" );
        Scene s;
        s.Add( { -6000, -6000, -64 }, { 6000, 6000, 0 } );
        s.Add( { -6100, -6100, -64 }, { 6100, 6100, 6100 }, 1 );   // a sky shell (as one block below, fine: only its walls matter)
        s.world->solids.pop_back();
        s.Add( { -6100, -6100, -64 }, { -6000, 6100, 3000 }, 1 );
        s.Add( { 6000, -6100, -64 }, { 6100, 6100, 3000 }, 1 );
        s.Add( { -6000, -6100, -64 }, { 6000, -6000, 3000 }, 1 );
        s.Add( { -6000, 6000, -64 }, { 6000, 6100, 3000 }, 1 );
        s.Add( { -6100, -6100, 3000 }, { 6100, 6100, 3100 }, 1 );
        std::vector<Vec3> seeds = { { -5900, -5900, 64 } };
        int houses = 0;
        for ( float x = -5000; x < 5000; x += 1000 )
            for ( float y = -5000; y < 5000; y += 1000 )
            {
                const Vec3 lo{ x, y, 0 }, hi{ x + 600, y + 500, 200 };
                s.Add( { lo.x - 16, lo.y - 16, 200 }, { hi.x + 16, hi.y + 16, 216 } );   // roof
                s.Add( { lo.x - 16, lo.y - 16, 0 }, { lo.x, hi.y + 16, 200 } );
                s.Add( { hi.x, lo.y - 16, 0 }, { hi.x + 16, hi.y + 16, 200 } );
                s.Add( { lo.x, hi.y, 0 }, { hi.x, hi.y + 16, 200 } );
                s.Add( { lo.x, lo.y - 16, 0 }, { lo.x + 120, lo.y, 200 } );           // front wall with a door
                s.Add( { lo.x + 168, lo.y - 16, 0 }, { hi.x, lo.y, 200 } );
                s.Add( { lo.x + 120, lo.y - 16, 96 }, { lo.x + 168, lo.y, 200 } );
                s.Add( { lo.x + 300 - 8, lo.y, 0 }, { lo.x + 300 + 8, hi.y, 200 } );  // an inner wall with a doorway
                s.world->solids.pop_back();
                s.Add( { lo.x + 292, lo.y, 0 }, { lo.x + 308, lo.y + 200, 200 } );
                s.Add( { lo.x + 292, lo.y + 248, 0 }, { lo.x + 308, hi.y, 200 } );
                s.Add( { lo.x + 292, lo.y + 200, 96 }, { lo.x + 308, lo.y + 248, 200 } );
                houses++;
            }
        BakeSettings set;
        set.capHeight = 768;
        SoundMap m;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = s.Bake( m, seeds, {}, set );
        const double seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        Describe( m );
        int indoor = 0;
        for ( const Region& r : m.regions ) if ( !r.outdoor ) indoor++;
        Check( ok && indoor >= houses * 2 - 10 && indoor <= houses * 4, Fmt( "%d houses with two rooms each: %d indoor rooms, %zu portals, baked in %.1f s", houses, indoor, m.portals.size(), seconds ) );
        std::printf( "    memory: map %.1f MB, bake peak about %.0f MB\n", double( m.MemoryBytes() ) / 1048576.0, double( m.stats.peakBytes ) / 1048576.0 );
    }
}

namespace
{
    // --- Round 11 bake: scenes (reports/raw/r11/scratch_bake/scenes.cpp, baking.md), doors, skybox,
    // the retry ladder, RegionAt, file checks. --------------------------------------------------

    // Two 400 x 400 x 176 rooms joined by a hallway 96 wide, 128 high and `len` long, with
    // `sideRooms` 256 x 256 side rooms off it through 48 x 96 doorways.
    void HallwayScene( Scene& t, float len, int sideRooms )
    {
        const float x0 = 416, x1 = 416 + len;
        auto room = [ & ]( float a, float b, bool hallOnRight )
        {
            t.Add( { a - 16, -16, -16 }, { b + 16, 416, 0 } );
            t.Add( { a - 16, -16, 176 }, { b + 16, 416, 192 } );
            t.Add( { a - 16, -16, 0 }, { b + 16, 0, 176 } );
            t.Add( { a - 16, 400, 0 }, { b + 16, 416, 176 } );
            const float wx = hallOnRight ? b : a - 16, ox = hallOnRight ? a - 16 : b;
            t.Add( { ox, 0, 0 }, { ox + 16, 400, 176 } );
            t.Add( { wx, 0, 0 }, { wx + 16, 152, 176 } );
            t.Add( { wx, 248, 0 }, { wx + 16, 400, 176 } );
            t.Add( { wx, 152, 128 }, { wx + 16, 248, 176 } );
        };
        room( 0, 400, true );
        room( x1 + 16, x1 + 416, false );
        t.Add( { x0, 136, -16 }, { x1, 264, 0 } );
        t.Add( { x0, 136, 128 }, { x1, 264, 144 } );
        t.Add( { x0, 136, 0 }, { x1, 152, 128 } );
        float at = x0;
        for ( int k = 0; k < sideRooms; k++ )
        {
            const float dx = x0 + ( k + 0.5f ) * len / float( sideRooms );
            t.Add( { at, 248, 0 }, { dx - 24, 264, 128 } );
            t.Add( { dx - 24, 248, 96 }, { dx + 24, 264, 128 } );
            at = dx + 24;
            t.Add( { dx - 144, 264, -16 }, { dx + 144, 536, 0 } );
            t.Add( { dx - 144, 264, 128 }, { dx + 144, 536, 144 } );
            t.Add( { dx - 144, 520, 0 }, { dx + 144, 536, 128 } );
            t.Add( { dx - 144, 264, 0 }, { dx - 128, 520, 128 } );
            t.Add( { dx + 128, 264, 0 }, { dx + 144, 520, 128 } );
            t.Add( { dx - 128, 248, 0 }, { dx - 24, 264, 128 } );
            t.Add( { dx + 24, 248, 0 }, { dx + 128, 264, 128 } );
        }
        t.Add( { at, 248, 0 }, { x1, 264, 128 } );
    }

    // A1: a hallway is one acoustic space. The 41 m hallway rang 0.22-0.32 s as 6 pieces; as one
    // space it should ring between its measured halves (0.67 s) and one Eyring box (0.76 s).
    void TestHallwaySpace()
    {
        std::puts( "a 41 m hallway is one space (round 11, A1)" );
        // Before (round 10 bake, scenes.exe): 6 pieces ringing 0.19-0.33 s at every cube size.
        // The bake's own cubes make this 96 x 128 hallway about a third larger than it is (the same
        // 440 m3 the old halves had at 24), so as one box it rings a little over the 0.76 s of the
        // true box; the bound allows for that.
        const std::pair<float, int> cases[] = { { 16.0f, 0 }, { 24.0f, 0 }, { 32.0f, 0 }, { 24.0f, 5 } };
        for ( const auto& [ voxel, sideRooms ] : cases )
        {
            Scene t( 0.1f );
            const float len = 1600, x0 = 416, x1 = 416 + len;
            HallwayScene( t, len, sideRooms );
            BakeSettings set;
            set.voxel = voxel;
            set.maxVoxel = voxel;
            SoundMap m;
            const bool ok = t.Bake( m, { { 200, 200, 64 }, { x1 + 216, 200, 64 } }, {}, set );
            std::vector<int> cells;
            for ( size_t i = 0; i < m.regions.size(); i++ )
            {
                const Region& r = m.regions[ i ];
                if ( r.centroid.x >= x0 - 8 && r.centroid.x <= x1 + 8 && r.centroid.y >= 152 && r.centroid.y <= 248 && r.centroid.z <= 128 ) cells.push_back( int( i ) );
            }
            std::sort( cells.begin(), cells.end(), [ & ]( int a, int b ) { return m.regions[ size_t( a ) ].centroid.x < m.regions[ size_t( b ) ].centroid.x; } );
            const int endA = m.RegionAt( { 200, 200, 64 } ), endB = m.RegionAt( { x1 + 216, 200, 64 } );
            bool oneSpace = !cells.empty(), endsApart = endA >= 0 && endB >= 0;
            float rtMin = 1e9f, rtMax = 0.0f;
            for ( int c : cells )
            {
                const Region& r = m.regions[ size_t( c ) ];
                oneSpace = oneSpace && r.space == m.regions[ size_t( cells[ 0 ] ) ].space;
                rtMin = std::min( rtMin, r.reverbTime[ 1 ] );
                rtMax = std::max( rtMax, r.reverbTime[ 1 ] );
                if ( endA >= 0 ) endsApart = endsApart && r.space != m.regions[ size_t( endA ) ].space;
                if ( endB >= 0 ) endsApart = endsApart && r.space != m.regions[ size_t( endB ) ].space;
            }
            int sideApart = 0;
            for ( int k = 0; k < sideRooms; k++ )
            {
                const int s = m.RegionAt( { x0 + ( k + 0.5f ) * len / float( sideRooms ), 400, 64 } );
                if ( s >= 0 && !cells.empty() && m.regions[ size_t( s ) ].space != m.regions[ size_t( cells[ 0 ] ) ].space ) sideApart++;
            }
            float volume = 0, walls = 0, open = 0, xlo = 1e9f, xhi = -1e9f;
            for ( int c : cells )
            {
                const Region& r = m.regions[ size_t( c ) ];
                volume += r.volume; walls += r.surface; open += r.openings;
                xlo = std::min( xlo, r.mins.x ); xhi = std::max( xhi, r.maxs.x );
            }
            std::printf( "    voxel %.0f, %d side rooms: %zu rooms, %u spaces; %zu cells in the hallway (x %.0f..%.0f, %.0f m3, walls %.0f m2, openings %.1f m2), ringing %.2f..%.2f s; ends ring %.2f / %.2f s; bake %.2f s\n", voxel, sideRooms,
                m.regions.size(), m.stats.spaces, cells.size(), xlo, xhi, volume, walls, open, rtMin, rtMax,
                endA >= 0 ? m.regions[ size_t( endA ) ].reverbTime[ 1 ] : 0.0f, endB >= 0 ? m.regions[ size_t( endB ) ].reverbTime[ 1 ] : 0.0f, m.stats.seconds );
            Check( ok && cells.size() >= 3, Fmt( "%d side rooms: the hallway keeps %zu stretches as routing cells", sideRooms, cells.size() ) );
            Check( oneSpace && endsApart && sideApart == sideRooms, Fmt( "%d side rooms: its stretches are one space; the end rooms and %d of %d side rooms are spaces of their own", sideRooms, sideApart, sideRooms ) );
            if ( sideRooms == 0 )
                Check( rtMin >= 0.62f && rtMax <= 0.92f && rtMax - rtMin < 0.01f, Fmt( "voxel %.0f: every cell rings %.2f..%.2f s, as one space (was 0.19-0.33 s in pieces; true box 0.76 s)", voxel, rtMin, rtMax ) );
            else
                Check( rtMin >= 0.45f && rtMax <= 0.85f && rtMax - rtMin < 0.01f, Fmt( "with 5 doorways open every cell rings %.2f..%.2f s (was 0.27-0.36 s; true box 0.62 s)", rtMin, rtMax ) );

            // Routing unchanged: a way from one end room to the other through the cells, no loss on
            // its straight joints; the reverberant level falls along the hallway, not 3+ dB a cut.
            Propagator prop( m );
            const Propagation r = prop.Compute( { x1 + 216, 200, 64 }, { 200, 200, 64 } );
            Check( r.valid && r.wayCount >= 1 && r.ways[ 0 ].portals >= int( cells.size() ) + 1 && r.ways[ 0 ].loss[ 1 ] < 1.0f,
                Fmt( "%d side rooms: the way runs end to end through %d openings, losing %.1f dB (mid) on its straight joints", sideRooms, r.wayCount ? r.ways[ 0 ].portals : 0, r.wayCount ? r.ways[ 0 ].loss[ 1 ] : 0.0f ) );
            if ( cells.size() >= 2 )
            {
                const Vec3 src{ m.regions[ size_t( cells.front() ) ].centroid.x, 200, 64 };
                const Propagation nearCell = prop.Compute( m.regions[ size_t( cells.front() ) ].centroid, src );
                const Propagation farCell = prop.Compute( m.regions[ size_t( cells.back() ) ].centroid, src );
                const double a = 10.0 * std::log10( std::max( 1e-12f, nearCell.reverberant[ 1 ] ) ), b = 10.0 * std::log10( std::max( 1e-12f, farCell.reverberant[ 1 ] ) );
                Check( a >= b && a - b < 1.6 * double( cells.size() ), Fmt( "%d side rooms: the hallway's reverberant level falls %.1f dB from end to end (%zu cells)", sideRooms, a - b, cells.size() ) );
            }
        }
    }

    // A hangar on open ground with a door a third of its width (stays its own room, door linked),
    // and a duct between two sealed rooms (connected at Normal detail when 64 units wide).
    void TestBakeScenes()
    {
        std::puts( "hangar and duct scenes (round 11)" );
        {
            Scene s;
            const float half = 3000, top = 1600;
            s.Add( { -half, -half, -64 }, { half, half, 0 } );
            s.Add( { -half - 100, -half - 100, -64 }, { -half, half + 100, top }, 1 );
            s.Add( { half, -half - 100, -64 }, { half + 100, half + 100, top }, 1 );
            s.Add( { -half, -half - 100, -64 }, { half, -half, top }, 1 );
            s.Add( { -half, half, -64 }, { half, half + 100, top }, 1 );
            s.Add( { -half - 100, -half - 100, top }, { half + 100, half + 100, top + 100 }, 1 );
            const float W = 1536, w = 512, y0 = ( W - w ) * 0.5f, y1 = y0 + w;
            s.Add( { -16, -16, 768 }, { 2064, W + 16, 784 } );
            s.Add( { 2048, -16, 0 }, { 2064, W + 16, 768 } );
            s.Add( { -16, -16, 0 }, { 2048, 0, 768 } );
            s.Add( { -16, W, 0 }, { 2048, W + 16, 768 } );
            s.Add( { -16, 0, 0 }, { 0, y0, 768 } );
            s.Add( { -16, y1, 0 }, { 0, W, 768 } );
            s.Add( { -16, y0, 640 }, { 0, y1, 768 } );
            BakeSettings set;
            set.voxel = 32;
            set.maxVoxel = 32;
            SoundMap m;
            const bool ok = s.Bake( m, { { -2000, 700, 64 }, { 1000, 700, 64 } }, { Door{ 7, "func_door", { -16, y0, 0 }, { 0, y1, 640 } } }, set );
            const int inside = m.RegionAt( { 1000, 700, 300 } ), outside = m.RegionAt( { -2000, 700, 64 } );
            int between = 0, linked = 0;
            for ( const Portal& p : m.portals )
                if ( ( p.a == inside && p.b == outside ) || ( p.b == inside && p.a == outside ) ) { between++; linked += p.door >= 0 ? 1 : 0; }
            Check( ok && inside >= 0 && outside >= 0 && inside != outside && between >= 1 && linked >= 1,
                Fmt( "a hangar with a door a third of its width is its own room (%d, outside %d), %d portal(s) to the outside, door linked in %d", inside, outside, between, linked ) );
        }
        {
            Scene t;
            const float g = 64, cy = 200, cz = 88;
            // Two 400 x 400 x 176 rooms, their facing walls holed for a duct g x g, 512 long.
            for ( float ox : { 0.0f, 928.0f } )
            {
                const Vec3 lo{ ox, 0, 0 }, hi{ ox + 400, 400, 176 };
                t.Add( { lo.x - 16, lo.y - 16, lo.z - 16 }, { hi.x + 16, hi.y + 16, lo.z } );
                t.Add( { lo.x - 16, lo.y - 16, hi.z }, { hi.x + 16, hi.y + 16, hi.z + 16 } );
                t.Add( { lo.x, lo.y - 16, lo.z }, { hi.x, lo.y, hi.z } );
                t.Add( { lo.x, hi.y, lo.z }, { hi.x, hi.y + 16, hi.z } );
                const float wall = ox == 0.0f ? hi.x : lo.x - 16, outer = ox == 0.0f ? lo.x - 16 : hi.x;
                t.Add( { outer, lo.y - 16, lo.z }, { outer + 16, hi.y + 16, hi.z } );
                t.Add( { wall, lo.y - 16, lo.z }, { wall + 16, cy - g / 2, hi.z } );
                t.Add( { wall, cy + g / 2, lo.z }, { wall + 16, hi.y + 16, hi.z } );
                t.Add( { wall, cy - g / 2, lo.z }, { wall + 16, cy + g / 2, cz - g / 2 } );
                t.Add( { wall, cy - g / 2, cz + g / 2 }, { wall + 16, cy + g / 2, hi.z } );
            }
            t.Add( { 416, cy - g / 2 - 16, cz - g / 2 - 16 }, { 912, cy + g / 2 + 16, cz - g / 2 } );
            t.Add( { 416, cy - g / 2 - 16, cz + g / 2 }, { 912, cy + g / 2 + 16, cz + g / 2 + 16 } );
            t.Add( { 416, cy - g / 2 - 16, cz - g / 2 }, { 912, cy - g / 2, cz + g / 2 } );
            t.Add( { 416, cy + g / 2, cz - g / 2 }, { 912, cy + g / 2 + 16, cz + g / 2 } );
            BakeSettings set;
            set.voxel = 24;
            set.maxVoxel = 24;
            SoundMap m;
            const bool ok = t.Bake( m, { { 200, 200, 64 }, { 1128, 200, 64 } }, {}, set );
            Propagator prop( m );
            const Propagation r = prop.Compute( { 1128, 200, 64 }, { 200, 200, 64 } );
            Check( ok && r.valid && r.sourceRegion != r.listenerRegion && r.wayCount >= 1, Fmt( "a 64-unit duct joins two sealed rooms at 24-unit cubes (%d ways)", r.wayCount ) );
        }
    }

    // A6: doors link at load, by how much of a doorway they cover; double doors; unlinked ones
    // reported; the doorway is as open as its most open leaf.
    void TestDoorLinking()
    {
        std::puts( "doors linked by cover, double doors (round 11, A6)" );
        Scene s;
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 156, 144 } );           // the wall, with a doorway y 156..252, z 0..96
        s.Add( { 400, 252, 0 }, { 416, 400, 144 } );
        s.Add( { 400, 156, 96 }, { 416, 252, 144 } );
        const Door leafA{ 11, "prop_door_rotating", { 402, 156, 0 }, { 414, 204, 96 } };
        const Door leafB{ 12, "prop_door_rotating", { 402, 204, 0 }, { 414, 252, 96 } };
        const Door elsewhere{ 13, "func_door", { 100, 100, 0 }, { 112, 150, 96 } };   // stands in a room, shuts nothing
        const Door crate{ 14, "func_physbox", { 600, 300, 0 }, { 640, 340, 40 } };    // no door at all
        SoundMap m;
        const bool ok = s.Bake( m, { { 200, 200, 64 } }, { leafA, leafB, elsewhere, crate } );
        const Portal* doorway = nullptr;
        for ( const Portal& p : m.portals ) if ( std::fabs( p.center.x - 408 ) < 30 ) doorway = &p;
        Check( ok && doorway && doorway->doors.size() == 2 && m.stats.doorsLinked == 2 && m.stats.doorsUnlinked == 0 && m.stats.doorsInRoom == 1 && m.stats.doorsOther == 1,
            Fmt( "both leaves of the double door are linked to its doorway (%zu), the third door stands in one room, the crate is no door (%u linked, %u missed, %u in one room, %u other)",
                 doorway ? doorway->doors.size() : size_t( 0 ), m.stats.doorsLinked, m.stats.doorsUnlinked, m.stats.doorsInRoom, m.stats.doorsOther ) );
        const Vec3 L{ 100, 350, 64 }, S{ 700, 60, 64 };
        Propagator all( m );
        const Heard openH = Hear( m, L, S, &all );
        Propagator shut( m );
        shut.SetDoorOpen( 0, 0.0f );
        shut.SetDoorOpen( 1, 0.0f );
        const Heard shutH = Hear( m, L, S, &shut );
        Propagator oneLeaf( m );
        oneLeaf.SetDoorOpen( 0, 0.0f );   // leaf A shut, leaf B open
        const Heard oneH = Hear( m, L, S, &oneLeaf );
        // Round 12: each leaf shuts its share, so one leaf open leaves half the doorway open (about
        // 3 dB down; beta4 counted the most open leaf, 0 dB).
        Check( openH.total[ 1 ] - shutH.total[ 1 ] >= 15.0 && openH.total[ 1 ] - oneH.total[ 1 ] > 1.5 && openH.total[ 1 ] - oneH.total[ 1 ] < 4.5,
            Fmt( "both leaves shut: %.1f dB quieter; one leaf open: %.1f dB from fully open (half the doorway open)", openH.total[ 1 ] - shutH.total[ 1 ], openH.total[ 1 ] - oneH.total[ 1 ] ) );

        // At load, with the doors as listed this session (another order, one leaf gone): linked anew.
        std::vector<uint8_t> bytes;
        m.Serialize( bytes );
        SoundMap back;
        std::string error;
        const bool read = back.Deserialize( bytes, error );
        back.doors = { elsewhere, leafB };
        back.LinkDoors();
        const Portal* again = nullptr;
        for ( const Portal& p : back.portals ) if ( std::fabs( p.center.x - 408 ) < 30 ) again = &p;
        Check( read && again && again->doors.size() == 1 && again->door == 1 && back.stats.doorsLinked == 1 && back.stats.doorsInRoom == 1,
            Fmt( "a loaded bake links the doors listed now, not those it was baked with (doorway -> door %d)", again ? again->door : -9 ) );
    }

    // --- Round 12, stage A: big doors (door_split.h). ----------------------------------------------

    // Open ground walled by sky, `half` units each way and `top` high.
    void DoorYard( Scene& s, float half, float top )
    {
        s.Add( { -half, -half, -64 }, { half, half, 0 } );
        s.Add( { -half - 100, -half - 100, -64 }, { -half, half + 100, top }, 1 );
        s.Add( { half, -half - 100, -64 }, { half + 100, half + 100, top }, 1 );
        s.Add( { -half, -half - 100, -64 }, { half, -half, top }, 1 );
        s.Add( { -half, half, -64 }, { half, half + 100, top }, 1 );
        s.Add( { -half - 100, -half - 100, top }, { half + 100, half + 100, top + 100 }, 1 );
    }

    // A building inside x 0..depth, y 0..width, z 0..height, walls 16 thick; its front (x -16..0) is
    // open over y o0..o1, z 0..oh, wall elsewhere.
    void DoorBuilding( Scene& s, float depth, float width, float height, float o0, float o1, float oh )
    {
        s.Add( { -16, -16, height }, { depth + 16, width + 16, height + 16 } );
        s.Add( { depth, -16, 0 }, { depth + 16, width + 16, height } );
        s.Add( { -16, -16, 0 }, { depth, 0, height } );
        s.Add( { -16, width, 0 }, { depth, width + 16, height } );
        if ( o0 > 0.0f ) s.Add( { -16, 0, 0 }, { 0, o0, height } );
        if ( o1 < width ) s.Add( { -16, o1, 0 }, { 0, width, height } );
        if ( oh < height ) s.Add( { -16, o0, oh }, { 0, o1, height } );
    }

    struct DoorBake
    {
        SoundMap m;
        bool ok = false;
        int inside = -1, outside = -1;
        const Portal* doorway = nullptr;   // the portal between them that has the doors
        double openToShut = 0.0;           // mid band, outside listener, inside source
    };

    // `beta4Rooms`: stage B's room rules off (roof cover, the wide-opening rule), so only the door
    // split can part a garage from the yard, as on a beta4 bake.
    void BakeDoorScene( Scene& s, DoorBake& d, Vec3 in, Vec3 out, std::vector<Door> doors, bool beta4Rooms )
    {
        BakeSettings set;
        set.voxel = 24.0f;
        set.maxVoxel = 24.0f;
        if ( beta4Rooms ) { set.coverSplit = false; set.wideRatio = 0.0f; }
        d.ok = s.Bake( d.m, { out, in }, std::move( doors ), set );
        d.inside = d.m.RegionAt( in );
        d.outside = d.m.RegionAt( out );
        for ( const Portal& p : d.m.portals )
            if ( ( ( p.a == d.inside && p.b == d.outside ) || ( p.b == d.inside && p.a == d.outside ) ) && !p.doors.empty() ) d.doorway = &p;
        if ( d.doorway )
        {
            Propagator open( d.m ), shut( d.m );
            for ( int k : d.doorway->doors ) shut.SetDoorOpen( k, 0.0f );
            d.openToShut = Hear( d.m, out, in, &open ).total[ 1 ] - Hear( d.m, out, in, &shut ).total[ 1 ];
        }
    }

    // Beta9: maps packed with bspzip -repack (geometry/lzma.h).
    void TestPackedLumps()
    {
        std::puts( "compressed maps (beta9)" );
        std::vector<uint8_t> plain;
        for ( int i = 0; i < 400; i++ )
        {
            const float f = float( i ) * 16.0f;
            const uint16_t w = uint16_t( i * 7 );
            const uint8_t bytes[ 2 ] = { uint8_t( i % 5 ), uint8_t( 200 - i % 3 ) };
            const uint8_t* p = reinterpret_cast<const uint8_t*>( &f );
            plain.insert( plain.end(), p, p + 4 );
            p = reinterpret_cast<const uint8_t*>( &w );
            plain.insert( plain.end(), p, p + 2 );
            plain.insert( plain.end(), bytes, bytes + 2 );
        }
        const char name[] = "concrete/concretefloor001a";
        for ( int i = 0; i < 6; i++ ) plain.insert( plain.end(), name, name + sizeof( name ) );
        plain.insert( plain.end(), 700, 0 );
        std::vector<uint8_t> a, b, c;
        const bool same = geo::UnpackLump( kPackedA, sizeof( kPackedA ), 1 << 20, a ) && a == plain && geo::UnpackLump( kPackedB, sizeof( kPackedB ), 1 << 20, b ) && b == plain;
        Check( same, Fmt( "a packed lump unpacks to what went in, at two settings (%zu bytes from %zu and %zu)", a.size(), sizeof( kPackedA ), sizeof( kPackedB ) ) );
        // Damaged ones: refused or wrong, never out of bounds (the ASan build runs this too).
        std::mt19937 rng( 9 );
        int refused = 0, cut = 0;
        for ( int i = 0; i < 4000; i++ )
        {
            std::vector<uint8_t> bad( kPackedA, kPackedA + sizeof( kPackedA ) );
            for ( int k = 0; k < 3; k++ ) bad[ rng() % bad.size() ] = uint8_t( rng() );
            refused += geo::UnpackLump( bad.data(), bad.size(), 1 << 20, c ) ? 0 : 1;
            cut += geo::UnpackLump( kPackedA, rng() % sizeof( kPackedA ), 1 << 20, c ) ? 1 : 0;
        }
        Check( refused > 0 && cut == 0 && !geo::UnpackLump( kPackedA, sizeof( kPackedA ), 100, c ), Fmt( "damaged, cut off or too big: refused, no crash (%d of 4000 damaged ones)", refused ) );
    }

    // Beta9: where a map teleports people to, read from its entities.
    void TestTeleports()
    {
        const std::string text =
            "{\n\"classname\" \"worldspawn\"\n}\n"
            "{\n\"origin\" \"1 2 3\"\n\"targetname\" \"HallA\"\n\"classname\" \"info_teleport_destination\"\n}\n"
            "{\n\"origin\" \"4 5 6\"\n\"targetname\" \"Spot\"\n\"classname\" \"info_target\"\n}\n"
            "{\n\"origin\" \"7 8 9\"\n\"targetname\" \"unused\"\n\"classname\" \"info_target\"\n}\n"
            "{\n\"model\" \"*1\"\n\"target\" \"spot\"\n\"classname\" \"trigger_teleport\"\n}\n"
            "{\n\"model\" \"*2\"\n\"target\" \"halla\"\n\"classname\" \"trigger_teleport\"\n}\n"
            "{\n\"origin\" \"10 11 12\"\n\"target\" \"!player\"\n\"classname\" \"point_teleport\"\n}\n";
        std::array<geo::LumpData, geo::kNumLumps> lumps;
        lumps[ 0 ].bytes.assign( text.begin(), text.end() );
        geo::Bsp bsp;
        std::string error;
        const bool ok = geo::ParseBsp( 20, lumps, bsp, error );
        std::string got;
        for ( const Vec3& p : bsp.teleports ) got += Fmt( " %.0f", p.x );
        Check( got == " 1 10 4", Fmt( "teleport destinations: marked ones, named ones and point_teleports, each once (x%s; %s)", got.c_str(), ok ? "read" : error.c_str() ) );
    }

    // Beta9: a thin wall, a sheet of terrain and the map's own shell hold the air wherever the cubes
    // fall. A wall of 4 units between two cubes' middles let it straight through.
    void TestThinWalls()
    {
        std::puts( "thin walls, flat terrain and gaps in the map's shell (beta9)" );
        int apart = 0, tiltedApart = 0, under = 0, tried = 0;
        for ( int i = 0; i < 16; i++ )
        {
            const float x = 380.0f + 2.0f * float( i );
            BakeSettings set;
            set.voxel = set.maxVoxel = 32.0f;
            tried++;
            {
                Scene s;
                s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
                s.Add( { x, 0, 0 }, { x + 4, 400, 144 } );
                SoundMap m;
                const bool ok = s.Bake( m, { { 200, 200, 64 }, { 600, 200, 64 } }, {}, set );
                apart += ok && m.portals.empty() && m.RegionAt( { 200, 200, 64 } ) != m.RegionAt( { 600, 200, 64 } ) ? 1 : 0;
            }
            {
                // The same wall turned a little (up to 15 degrees) round its middle.
                Scene s;
                s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
                const float angle = float( i ) * 0.0175f;
                geo::ConvexSolid w = Box( { x - 120, -40, 0 }, { x + 124, 440, 144 }, 0 );
                const Vec3 n{ std::cos( angle ), std::sin( angle ), 0 };
                const float mid = Dot( n, Vec3{ x + 2, 200, 0 } );
                w.planes.push_back( { n, mid + 2.0f } );
                w.planes.push_back( { n * -1.0f, -( mid - 2.0f ) } );
                s.world->solids.push_back( w );
                SoundMap m;
                const bool ok = s.Bake( m, { { 100, 200, 64 }, { 700, 200, 64 } }, {}, set );
                tiltedApart += ok && m.portals.empty() && m.RegionAt( { 100, 200, 64 } ) != m.RegionAt( { 700, 200, 64 } ) ? 1 : 0;
            }
            {
                // Terrain over a deep hollow no one can reach.
                Scene s;
                s.Shell( { 0, 0, -400 }, { 800, 800, 300 } );
                const float z = -30.0f + 2.0f * float( i );
                s.world->terrain.AddPolygon( { { 0, 0, z }, { 800, 0, z }, { 800, 800, z }, { 0, 800, z } }, 0 );
                std::vector<Vec3> mins( s.world->terrain.triangles.size(), Vec3{ 0, 0, z } ), maxs( mins.size(), Vec3{ 800, 800, z } );
                s.world->terrainBvh.Build( mins, maxs );
                SoundMap m;
                const bool ok = s.Bake( m, { { 400, 400, 150 } }, {}, set );
                under += ok && m.RegionAt( { 400, 400, 150 } ) >= 0 && m.RegionAt( { 400, 400, -200 } ) < 0 ? 1 : 0;
            }
        }
        Check( apart == tried, Fmt( "a 4-unit wall keeps two rooms apart wherever the 32-unit cubes fall (%d of %d)", apart, tried ) );
        Check( tiltedApart == tried, Fmt( "  ... turned by up to 15 degrees too (%d of %d)", tiltedApart, tried ) );
        Check( under == tried, Fmt( "flat terrain keeps the air out from under it at every height (%d of %d)", under, tried ) );

        // A room with a hole in its shell, a big empty box round it (the map's bounds), and the map's tree
        // saying that everything out of the room is solid.
        auto leaky = [ & ]( bool tree, SoundMap& m )
        {
            Scene s;
            s.Shell( { 0, 0, 0 }, { 400, 400, 144 } );
            s.world->solids.pop_back();
            s.Add( { 0, 400, 0 }, { 300, 416, 144 } );   // the last wall ends 100 units early
            s.Shell( { -2000, -2000, -500 }, { 2400, 2400, 1500 }, 16.0f, 1 );
            if ( tree )
            {
                const Vec3 n[ 6 ] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 } };
                const float d[ 6 ] = { 0, 400, 0, 400, 0, 144 };
                for ( int k = 0; k < 6; k++ )
                    s.world->tree.push_back( { { n[ k ], d[ k ] }, { geo::TreeNode::kSolidLeaf, k < 5 ? k + 1 : geo::TreeNode::kOpenLeaf } } );
            }
            BakeSettings set;
            set.voxel = set.maxVoxel = 32.0f;
            return s.Bake( m, { { 200, 200, 64 } }, {}, set );
        };
        SoundMap with, without;
        const bool ok = leaky( true, with ) && leaky( false, without );
        const float volume = with.regions.empty() ? 0.0f : with.regions[ 0 ].volume;
        Check( ok && with.regions.size() == 1 && !with.regions[ 0 ].outdoor && with.stats.airVoxels * 20 < without.stats.airVoxels,
            Fmt( "a hole in the map's shell lets no air out of the map (%.0f m3 in %zu room, %llu cubes against %llu without the map's tree)", volume, with.regions.size(),
                (unsigned long long)with.stats.airVoxels, (unsigned long long)without.stats.airVoxels ) );
    }

    // Doorways narrower than the cubes can see (beta9): two rooms, a 40-unit doorway at eight places
    // against 32-unit cubes. It closed at some, and its rooms had no way between them, door open or not.
    void TestClosedDoorways()
    {
        std::puts( "doorways the cubes close (beta9)" );
        int doorWays = 0, shutWays = 0, gapWays = 0, sizes = 0, made = 0, madeGaps = 0;
        for ( int i = 0; i < 8; i++ )
        {
            const float y0 = 150.0f + 4.0f * float( i );
            for ( int kind = 0; kind < 2; kind++ )   // 0: with a door, the rooms' only way; 1: no door, and a hole high up elsewhere
            {
                const float wx = kind ? 376.0f : 392.0f;   // in one cube, or across two
                Scene s( 0.1f );
                s.Shell( { 0, 0, 0 }, { 816, 640, 160 } );
                s.Add( { wx, 0, 0 }, { wx + 16, y0, 160 } );
                s.Add( { wx, y0 + 40, 0 }, { wx + 16, kind ? 512.0f : 640.0f, 160 } );
                s.Add( { wx, y0, 108 }, { wx + 16, y0 + 40, 160 } );
                if ( kind ) { s.Add( { wx, 608, 0 }, { wx + 16, 640, 160 } ); s.Add( { wx, 512, 96 }, { wx + 16, 608, 160 } ); }   // a 96-unit opening
                BakeSettings set;
                set.voxel = set.maxVoxel = 32.0f;
                std::vector<Door> doors;
                if ( !kind ) doors.push_back( { 21, "prop_door_rotating", { 399, y0, 0 }, { 401, y0 + 40, 108 } } );
                SoundMap m;
                if ( !s.Bake( m, { { 200, 200, 64 }, { 600, 200, 64 } }, doors, set ) ) { Check( false, "bakes" ); return; }
                const Portal* here = nullptr;
                for ( const Portal& p : m.portals ) if ( std::fabs( p.center.x - 400 ) < 40 && std::fabs( p.center.y - ( y0 + 20 ) ) < 24 ) here = &p;
                if ( kind )
                {
                    gapWays += here ? 1 : 0;
                    madeGaps += int( m.stats.gapDoorways );
                    continue;
                }
                made += int( m.stats.doorways );
                if ( !here ) continue;
                sizes += here->width >= 90.0f && here->width <= 128.0f && here->height >= 30.0f && here->height <= 64.0f ? 1 : 0;
                Propagator open( m ), shut( m );
                shut.SetDoorOpen( 0, 0.0f );
                const Vec3 L{ 200, 200, 64 }, S{ 600, 200, 64 };
                const Heard a = Hear( m, L, S, &open ), b = Hear( m, L, S, &shut );
                doorWays += a.total[ 1 ] > -60.0 ? 1 : 0;
                shutWays += a.total[ 1 ] - b.total[ 1 ] >= 15.0 ? 1 : 0;
            }
        }
        Check( doorWays == 8 && made > 0, Fmt( "a 40-unit doorway with a door leads through wherever the cubes fall (%d of 8, %d of them made from the door)", doorWays, made ) );
        Check( shutWays == 8 && sizes == 8, Fmt( "  ... at about its size (%d), and its door shuts it (%d)", sizes, shutWays ) );
        Check( gapWays == 8 && madeGaps > 0, Fmt( "one without a door, between rooms that also meet elsewhere, does too (%d of 8, %d of them through closed cubes)", gapWays, madeGaps ) );
    }

    // A door that seals a room off leaves a small piece of it beyond the door (a strip of corridor an
    // elevator's car took in, toska): the piece goes to the room beside it, and the door still cuts.
    void TestDoorGiveAway()
    {
        constexpr int nx = 14, ny = 160, nz = 40;
        std::vector<uint32_t> labels( size_t( nx ) * ny * nz, 0 );
        auto cell = [ & ]( int x, int y, int z ) -> uint32_t& { return labels[ size_t( x ) + size_t( nx ) * ( size_t( y ) + size_t( ny ) * size_t( z ) ) ]; };
        // Corridor: x 0..3 (48 units wide), z 0..9, rooms 2 (y < 58) and 3 (y >= 62); the strip y 58..61 and the doorway
        // through the wall (x 4..5, y 58..61) belong to the car's room 1.
        for ( int y = 0; y < ny; y++ )
            for ( int z = 0; z < 10; z++ )
                for ( int x = 0; x < 4; x++ ) cell( x, y, z ) = y < 58 ? 2 : ( y < 62 ? 1 : 3 );
        for ( int y = 58; y < 62; y++ )
            for ( int z = 0; z < 10; z++ )
                for ( int x = 4; x < 6; x++ ) cell( x, y, z ) = 1;
        for ( int y = 56; y < 64; y++ )
            for ( int z = 0; z < 40; z++ )
                for ( int x = 6; x < 14; x++ ) cell( x, y, z ) = 1;
        // A big hall at the corridor's end (so the far side never runs out first).
        for ( int y = 120; y < ny; y++ )
            for ( int z = 0; z < nz; z++ )
                for ( int x = 0; x < nx; x++ ) if ( cell( x, y, z ) == 0 ) cell( x, y, z ) = 3;
        DoorSplitGrid g;
        g.voxel = 12.0f;
        g.origin = { 0, 0, 0 };
        g.nx = nx; g.ny = ny; g.nz = nz;
        g.label = [ & ]( int x, int y, int z ) -> uint32_t* { return x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz || cell( x, y, z ) == 0 ? nullptr : &cell( x, y, z ); };
        g.forEach = [ & ]( const std::function<void( uint32_t& )>& visit ) { for ( uint32_t& w : labels ) if ( w ) visit( w ); };
        std::vector<Door> doors{ Door{ 1, "func_door", { 58, 696, 0 }, { 62, 720, 120 } }, Door{ 2, "func_door", { 58, 720, 0 }, { 62, 744, 120 } } };
        DoorSplitSettings split;
        std::vector<DoorCut> cuts;
        const DoorSplitResult r = SplitRoomsAtDoors( g, doors, split, 3, cuts, nullptr );
        uint32_t strip1 = 0, corridor2 = 0, car1 = 0;
        for ( int y = 58; y < 62; y++ ) for ( int z = 0; z < 10; z++ ) for ( int x = 0; x < 4; x++ ) { const uint32_t w = cell( x, y, z ) & 0xFFFFu; if ( w == 1 ) strip1++; if ( w == 2 ) corridor2++; }
        for ( int y = 56; y < 64; y++ ) for ( int z = 0; z < 40; z++ ) for ( int x = 6; x < 14; x++ ) if ( ( cell( x, y, z ) & 0xFFFFu ) == 1 ) car1++;
        Check( r.sealed == 1 && r.cuts == 1 && cuts.size() == 1 && cuts[ 0 ].doors.size() == 2 && r.rooms == 3,
            Fmt( "a pair of lift leaves seals the car off and cuts (%u sealed, %u cuts, %u rooms)", r.sealed, r.cuts, r.rooms ) );
        Check( strip1 == 0 && corridor2 == 160 && car1 == 2560, Fmt( "the strip of corridor the car took goes to the corridor (%u of 160 to room 2, %u left in room 1, %u of the car still room 1)", corridor2, strip1, car1 ) );
    }

    // beta11, cinema_theatron: a hall behind a row of doors that also has a second way in.
    void TestDoorsInOneRoom()
    {
        std::puts( "a door parts the room it stands in, whatever other way round there is (beta11)" );
        // Plan, 12-unit cubes, 10 high: a wall at x 20..21 with a doorway y 10..15, and at y 30..33 a way round through
        // room 2 (a passage of its own). `strip`: how far the hall (room 1, x >= 22) runs on through the door into
        // the lobby: 0 .. 19 is all of it (one room on both sides); 17 .. 19 is a strip in front of the door.
        for ( int strip : { 0, 17 } )
        {
            constexpr int nx = 42, ny = 44, nz = 10;
            std::vector<uint32_t> labels( size_t( nx ) * ny * nz, 0 );
            auto cell = [ & ]( int x, int y, int z ) -> uint32_t& { return labels[ size_t( x ) + size_t( nx ) * ( size_t( y ) + size_t( ny ) * size_t( z ) ) ]; };
            for ( int z = 0; z < nz; z++ )
                for ( int y = 0; y < ny; y++ )
                    for ( int x = 0; x < nx; x++ )
                    {
                        const bool wall = x == 20 || x == 21;
                        if ( y < 28 && ( !wall || ( y >= 10 && y < 16 ) ) ) cell( x, y, z ) = x < strip || ( strip && x < 20 && ( y < 10 || y >= 16 ) ) ? 3 : 1;
                        else if ( ( y >= 30 ) || ( y >= 28 && ( x < 4 || x >= 38 ) ) ) cell( x, y, z ) = 2;   // the passage, open to both sides
                    }
            DoorSplitGrid g;
            g.voxel = 12.0f;
            g.origin = { 0, 0, 0 };
            g.nx = nx; g.ny = ny; g.nz = nz;
            g.label = [ & ]( int x, int y, int z ) -> uint32_t* { return x < 0 || y < 0 || z < 0 || x >= nx || y >= ny || z >= nz || cell( x, y, z ) == 0 ? nullptr : &cell( x, y, z ); };
            g.forEach = [ & ]( const std::function<void( uint32_t& )>& visit ) { for ( uint32_t& w : labels ) if ( w ) visit( w ); };
            const std::vector<Door> doors{ Door{ 1, "func_door_rotating", { 250, 120, 0 }, { 254, 192, 120 } } };
            std::vector<DoorCut> cuts;
            const DoorSplitResult r = SplitRoomsAtDoors( g, doors, DoorSplitSettings{}, 3, cuts, nullptr );
            const uint32_t lobby = cell( 18, 12, 5 ) & 0xFFFFu, far_ = cell( 2, 2, 5 ) & 0xFFFFu, hall = cell( 35, 12, 5 ) & 0xFFFFu;
            uint32_t marks = 0;
            for ( uint32_t w : labels ) marks += ( w & ~0xFFFFu ) ? 1 : 0;
            Check( r.sealed == 1 && r.sealedInRoom == 1 && r.cuts == 1 && cuts.size() == 1 && lobby != hall && lobby == far_ && marks == 0,
                Fmt( "%s: lobby %u, hall %u (%u cut, %u rooms), no marks left (%u)", strip ? "the hall took a strip of lobby: it goes back" : "hall and lobby were one room: two now", lobby, hall, r.cuts, r.rooms, marks ) );
        }
    }

    // beta11: seven doors in one opening, each only 8 % of it.
    void TestDoorRow()
    {
        std::puts( "a row of doors in one wide opening (beta11)" );
        SoundMap m;
        m.voxel = 24.0f;
        m.regions.resize( 2 );
        Portal p;
        p.a = 0; p.b = 1;
        p.center = { 0, 0, 64 };
        p.normal = { 1, 0, 0 }; p.axisU = { 0, 1, 0 }; p.axisV = { 0, 0, 1 };
        p.width = 640; p.height = 128;
        m.portals.push_back( p );
        for ( int k = 0; k < 7; k++ ) { const float y = -216.0f + 72.0f * float( k ); m.doors.push_back( Door{ 10 + k, "func_door_rotating", { -2, y - 28, 11 }, { 2, y + 28, 104 } } ); }
        // A pane edge on that touches the last door doesn't take it out of the row; a crate beside the row is no part of it.
        m.doors.push_back( Door{ 20, "func_breakable", { -40, 250, 0 }, { 40, 252, 100 } } );
        m.doors.push_back( Door{ 21, "func_physbox", { -50, -330, 0 }, { 50, -290, 60 } } );
        m.LinkDoors();
        float sum = 0.0f;
        for ( float s : m.portals[ 0 ].doorShut ) sum += s;
        int row = 0, crate = 0;
        for ( int d : m.portals[ 0 ].doors ) { row += d < 7 ? 1 : 0; crate += d == 8 ? 1 : 0; }
        Check( row == 7 && crate == 0 && sum > 0.99f, Fmt( "%d of the 7 doors are linked, the crate beside them isn't (%d); together they shut %.2f of it", row, crate, sum ) );
        m.doors.erase( m.doors.begin() + 1, m.doors.end() );
        m.LinkDoors();
        Check( m.stats.doorsLinked == 0, "one of them alone in the same opening is not its door" );
    }

    void TestBigDoors()
    {
        std::puts( "big doors: shut doors split rooms (round 12, stage A)" );
        {
            const std::vector<Door> v{
                Door{ 1, "func_door", { -1, 0, 0 }, { 1, 24, 112 } }, Door{ 2, "func_door", { -1, 24, 0 }, { 1, 48, 112 } },     // a pair of 24: one door, 48 x 112
                Door{ 3, "func_door", { 199, 0, 0 }, { 201, 24, 112 } },                                                        // alone: a grate or shutter
                Door{ 4, "func_door", { 299, 0, 0 }, { 301, 24, 112 } }, Door{ 5, "func_door", { 299, 60, 0 }, { 301, 84, 112 } },   // not touching
                Door{ 6, "func_door", { -1, 400, 0 }, { 1, 480, 112 } } };                                                      // wide: as before
            const std::vector<int> a = DoorLeafAxes( v );
            Check( a.size() == 6 && a[ 0 ] == 0 && a[ 1 ] == 0 && a[ 2 ] == -1 && a[ 3 ] == -1 && a[ 4 ] == -1 && a[ 5 ] == 0,
                Fmt( "a pair of 24-wide leaves is a door (%d %d), a lone one and two apart are not (%d %d %d)", a[ 0 ], a[ 1 ], a[ 2 ], a[ 3 ], a[ 4 ] ) );
        }
        const Vec3 outside{ -600, 160, 64 };
        for ( int mode = 0; mode < 2; mode++ )
        {
            const bool beta4 = mode == 0;
            const char* how = beta4 ? "beta4 rooms + door split" : "all round 12 rules";
            std::printf( "  -- %s\n", how );
            double sealedLoss = 0.0;
            {
                // A garage whose door spans its whole front.
                Scene s;
                DoorYard( s, 1200, 640 );
                DoorBuilding( s, 480, 320, 192, 0, 320, 192 );
                if ( beta4 )
                {
                    Scene bare;
                    DoorYard( bare, 1200, 640 );
                    DoorBuilding( bare, 480, 320, 192, 0, 320, 192 );
                    DoorBake none;
                    BakeDoorScene( bare, none, { 240, 160, 64 }, outside, {}, true );
                    Check( none.ok && none.inside == none.outside, Fmt( "without its door the garage is part of the yard (room %d, yard %d): the beta4 case", none.inside, none.outside ) );
                }
                DoorBake d;
                const auto t0 = std::chrono::steady_clock::now();
                BakeDoorScene( s, d, { 240, 160, 64 }, outside, { Door{ 1, "func_door", { -12, 0, 0 }, { -4, 320, 192 } } }, beta4 );
                const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
                sealedLoss = d.openToShut;
                Check( d.ok && d.inside >= 0 && d.inside != d.outside && d.doorway && ( !beta4 || ( d.doorway->doorCover > 0.99f && d.m.stats.doorCuts >= 1 ) ),
                    Fmt( "%s: the garage with its door is a room of its own (%d, yard %d), its doorway at the door (cut cover %.2f, %u cut, bake %.0f ms)", how, d.inside, d.outside,
                         d.doorway ? d.doorway->doorCover : 0.0f, d.m.stats.doorCuts, ms ) );
                Check( d.doorway && d.openToShut >= 15.0, Fmt( "%s: shutting the garage door: %.1f dB quieter outside", how, d.openToShut ) );
                if ( d.doorway && beta4 )
                {
                    // A sliding door that still covers 10 % of its opening when open (big_doors.md 4): the
                    // server sends 0.9, and 0.9 of the opening passes (beta4's travel x 1.5 called it 1).
                    Propagator open( d.m ), slid( d.m ), raised( d.m );
                    slid.SetDoorOpen( d.doorway->doors[ 0 ], 0.9f );
                    raised.SetDoorOpen( d.doorway->doors[ 0 ], 2.0f / 3.0f );
                    const double full = Hear( d.m, outside, { 240, 160, 64 }, &open ).total[ 1 ];
                    const double loss10 = full - Hear( d.m, outside, { 240, 160, 64 }, &slid ).total[ 1 ];
                    const double loss33 = full - Hear( d.m, outside, { 240, 160, 64 }, &raised ).total[ 1 ];
                    Check( std::fabs( open.PortalOpen( *d.doorway ) - 1.0f ) < 1e-4f && std::fabs( slid.PortalOpen( *d.doorway ) - 0.9f ) < 1e-3f && loss10 > 0.2 && loss10 < 1.0 && loss33 > 1.0 && loss33 < 3.0,
                        Fmt( "a door 10 %% shut passes 0.9 of the opening (%.2f dB down), a garage door raised 2/3 %.2f dB", loss10, loss33 ) );
                }
            }
            {
                // A hangar whose two door leaves stop 36 units under the lintel.
                Scene s;
                DoorYard( s, 1800, 800 );
                DoorBuilding( s, 1200, 960, 320, 0, 960, 320 );
                DoorBake d;
                BakeDoorScene( s, d, { 600, 480, 96 }, { -900, 480, 64 },
                    { Door{ 2, "func_door", { -12, 0, 0 }, { -4, 480, 284 } }, Door{ 3, "func_door", { -12, 480, 0 }, { -4, 960, 284 } } }, beta4 );
                const float shut = d.doorway && d.doorway->doorShut.size() == 2 ? d.doorway->doorShut[ 0 ] + d.doorway->doorShut[ 1 ] : 0.0f;
                Check( d.ok && d.inside >= 0 && d.inside != d.outside && d.doorway && d.doorway->doors.size() == 2 && shut > 0.6f && shut < 0.98f && ( !beta4 || d.doorway->doorCover > 0.6f ),
                    Fmt( "%s: a hangar with a gap over its doors is its own room (%d, yard %d), both leaves linked (%zu), shut they close %.2f of the doorway (284 of 320 high: 0.89; cut cover %.2f)",
                         how, d.inside, d.outside, d.doorway ? d.doorway->doors.size() : size_t( 0 ), shut, d.doorway ? d.doorway->doorCover : 0.0f ) );
                Check( d.doorway && d.openToShut > 4.0 && d.openToShut < 14.0 && d.openToShut < sealedLoss - 3.0,
                    Fmt( "%s: shut, the gap still lets sound out: %.1f dB quieter (a sealing door: %.1f dB)", how, d.openToShut, sealedLoss ) );
                if ( d.ok && d.inside >= 0 )
                {
                    const Region& r = d.m.regions[ size_t( d.inside ) ];
                    std::printf( "    hangar room: %.0f m3, T60 %.2f s (mid); the yard %.2f s\n", r.volume, r.reverbTime[ 1 ], d.outside >= 0 ? d.m.regions[ size_t( d.outside ) ].reverbTime[ 1 ] : 0.0f );
                }
            }
            {
                // A shop's rolling shutter of three parts (stacked leaves: 32, 64 and 64 high).
                Scene s;
                DoorYard( s, 1000, 512 );
                DoorBuilding( s, 320, 224, 160, 0, 224, 160 );
                DoorBake d;
                BakeDoorScene( s, d, { 160, 112, 64 }, { -500, 112, 64 },
                    { Door{ 4, "func_door", { -12, 0, 128 }, { -4, 224, 160 } }, Door{ 5, "func_door", { -12, 0, 64 }, { -4, 224, 128 } }, Door{ 6, "func_door", { -12, 0, 0 }, { -4, 224, 64 } } }, beta4 );
                float sum = 0.0f, top = 0.0f;
                if ( d.doorway )
                    for ( size_t k = 0; k < d.doorway->doors.size() && k < d.doorway->doorShut.size(); k++ )
                    {
                        sum += d.doorway->doorShut[ k ];
                        if ( d.doorway->doors[ k ] == 0 ) top = d.doorway->doorShut[ k ];
                    }
                Check( d.ok && d.inside != d.outside && d.doorway && d.doorway->doors.size() == 3 && std::fabs( sum - 1.0f ) < 0.05f && top > 0.1f && top < 0.3f,
                    Fmt( "%s: a three-part shutter: the shop is its own room, all %zu parts linked, shares sum to %.2f (top part %.2f of 0.2)", how, d.doorway ? d.doorway->doors.size() : size_t( 0 ), sum, top ) );
                if ( d.doorway )
                {
                    Propagator p( d.m );
                    for ( int k : d.doorway->doors ) p.SetDoorOpen( k, k == 0 ? 0.0f : 1.0f );   // rolled up but the top part
                    Check( std::fabs( p.PortalOpen( *d.doorway ) - ( 1.0f - top ) ) < 1e-3f, Fmt( "%s: rolled up but its top part, the doorway is %.2f open", how, p.PortalOpen( *d.doorway ) ) );
                }
            }
            {
                // Double sliding doors, together the width of the garage front: they seal together.
                Scene s;
                DoorYard( s, 1200, 640 );
                DoorBuilding( s, 480, 384, 192, 0, 384, 192 );
                DoorBake d;
                BakeDoorScene( s, d, { 240, 192, 64 }, { -600, 192, 64 },
                    { Door{ 7, "func_door", { -12, 0, 0 }, { -4, 192, 192 } }, Door{ 8, "func_door", { -12, 192, 0 }, { -4, 384, 192 } } }, beta4 );
                double half = 0.0;
                if ( d.doorway )
                {
                    Propagator open( d.m ), one( d.m );
                    one.SetDoorOpen( d.doorway->doors[ 0 ], 0.0f );
                    half = Hear( d.m, { -600, 192, 64 }, { 240, 192, 64 }, &open ).total[ 1 ] - Hear( d.m, { -600, 192, 64 }, { 240, 192, 64 }, &one ).total[ 1 ];
                }
                Check( d.ok && d.inside != d.outside && d.doorway && d.doorway->doors.size() == 2 && ( !beta4 || d.doorway->doorCover > 0.99f ) && d.openToShut >= 15.0 && half > 1.5 && half < 4.5,
                    Fmt( "%s: double doors seal together: %zu leaves linked, both shut %.1f dB, one open %.1f dB down (half the opening)", how, d.doorway ? d.doorway->doors.size() : size_t( 0 ), d.openToShut, half ) );
            }
            {
                // A lift: a small car behind an opening nearly as wide as the car, shut by two leaves each
                // narrower than 32 (toska's elevators; DoorLeafAxes counts them as one door).
                Scene s;
                DoorYard( s, 1200, 640 );
                DoorBuilding( s, 96, 96, 128, 24, 72, 108 );
                DoorBake d;
                BakeDoorScene( s, d, { 48, 48, 64 }, { -400, 48, 64 },
                    { Door{ 11, "func_door", { -9, 24, 0 }, { -7, 48, 108 } }, Door{ 12, "func_door", { -9, 48, 0 }, { -7, 72, 108 } } }, beta4 );
                Check( d.ok && d.inside >= 0 && d.inside != d.outside && d.doorway && d.doorway->doors.size() == 2 && d.openToShut >= 10.0,
                    Fmt( "%s: a lift's two narrow leaves: the car is its own room (%d, yard %d), both leaves linked (%zu), shut %.1f dB quieter outside",
                         how, d.inside, d.outside, d.doorway ? d.doorway->doors.size() : size_t( 0 ), d.openToShut ) );
            }
            {
                // Must not cut: a garage with a second way out (an open archway at the back), and a gate in
                // a fence under the open sky.
                Scene s;
                DoorYard( s, 1200, 640 );
                DoorBuilding( s, 480, 320, 192, 0, 320, 192 );
                s.world->solids.erase( s.world->solids.begin() + 7 );   // the back wall, again with an archway
                s.Add( { 480, -16, 0 }, { 496, 100, 192 } );
                s.Add( { 480, 196, 0 }, { 496, 336, 192 } );
                s.Add( { 480, 100, 128 }, { 496, 196, 192 } );
                s.Add( { 300, 500, 0 }, { 308, 800, 128 } );              // a fence, with a gate leaf in its gap
                s.Add( { 300, 896, 0 }, { 308, 1200, 128 } );
                DoorBake d;
                BakeDoorScene( s, d, { 240, 160, 64 }, outside,
                    { Door{ 9, "func_door", { -12, 0, 0 }, { -4, 320, 192 } }, Door{ 10, "func_door", { 302, 800, 0 }, { 306, 896, 112 } } }, beta4 );
                Check( d.ok && d.m.stats.doorCuts == 0, Fmt( "%s: a door with a second way round, and a gate in a fence, cut nothing (%u cuts)", how, d.m.stats.doorCuts ) );
            }
        }
    }

    // A5: the 3D skybox is found by flooding round sky_camera; a box that holds a spawn point is
    // never left out (gm_flatgrass: "no air around the spawn points").
    void TestSkybox()
    {
        std::puts( "3D skybox (round 11, A5)" );
        auto outdoors = []( Scene& s )
        {
            s.Add( { -2000, -2000, -64 }, { 2000, 2000, 0 } );
            s.Add( { -2100, -2100, -64 }, { -2000, 2100, 1500 }, 1 );
            s.Add( { 2000, -2100, -64 }, { 2100, 2100, 1500 }, 1 );
            s.Add( { -2000, -2100, -64 }, { 2000, -2000, 1500 }, 1 );
            s.Add( { -2000, 2000, -64 }, { 2000, 2100, 1500 }, 1 );
            s.Add( { -2100, -2100, 1500 }, { 2100, 2100, 1600 }, 1 );
        };
        auto bake = []( Scene& s, Vec3 cam, SoundMap& m, std::vector<Vec3> extraSeeds = {}, std::vector<Vec3> people = {} )
        {
            s.Finish();
            BakeInput in;
            in.world = s.world.get();
            in.materials = s.materials;
            in.seeds = { { -1500, -1500, 64 } };
            for ( const Vec3& e : extraSeeds ) in.seeds.push_back( e );
            in.people = std::move( people );
            in.skyCameras = { cam };
            in.settings.capHeight = 512;
            std::string error;
            const bool ok = soundmap::Bake( in, m, error );
            if ( !ok ) std::printf( "    bake failed: %s\n", error.c_str() );
            return ok;
        };
        {
            // A real 3D skybox: a small sealed box of sky walls far below, with scenery in it.
            Scene s;
            outdoors( s );
            s.Add( { -600, -600, -6016 }, { 600, 600, -6000 }, 1 );
            s.Add( { -600, -600, -5000 }, { 600, 600, -4984 }, 1 );
            s.Add( { -616, -600, -6000 }, { -600, 600, -5000 }, 1 );
            s.Add( { 600, -600, -6000 }, { 616, 600, -5000 }, 1 );
            s.Add( { -600, -616, -6000 }, { 600, -600, -5000 }, 1 );
            s.Add( { -600, 600, -6000 }, { 600, 616, -5000 }, 1 );
            s.Add( { -200, -200, -6000 }, { 200, 200, -5600 } );   // a scale model of a building
            SoundMap m;
            const bool ok = bake( s, { 0, 0, -5500 }, m );
            Check( ok && m.stats.skyboxes == 1 && !m.regions.empty(), Fmt( "a sealed skybox round sky_camera is left out (%u) and the map bakes (%zu rooms)", m.stats.skyboxes, m.regions.size() ) );
            // gm_construct: static props in the skybox are seeds too; only people (spawn points,
            // players) tell the play area from it, with them given or not.
            SoundMap withProps, withPeople;
            const bool okProps = bake( s, { 0, 0, -5500 }, withProps, { { 300, 300, -5980 } } );
            const bool okPeople = bake( s, { 0, 0, -5500 }, withPeople, { { 300, 300, -5980 } }, { { -1500, -1500, 64 } } );
            Check( okProps && okPeople && withProps.stats.skyboxes == 1 && withPeople.stats.skyboxes == 1,
                Fmt( "with a prop seed inside the skybox it is still left out (%u without people given, %u with)", withProps.stats.skyboxes, withPeople.stats.skyboxes ) );
        }
        {
            // gm_flatgrass: sky_camera in the same sealed sky box as the play area.
            Scene s;
            outdoors( s );
            SoundMap m;
            const bool ok = bake( s, { 0, 0, 1000 }, m );
            Check( ok && m.stats.skyboxes == 0 && !m.regions.empty(), Fmt( "a skybox box that holds the spawn point is not left out (%u), the map bakes (%zu rooms)", m.stats.skyboxes, m.regions.size() ) );
        }
    }

    // C2: the "too big" ladder ends exactly on maxVoxel (gm_nihility fits only at 64).
    void TestBakeLadder()
    {
        std::puts( "cube size from a quick air count (round 12, C2; was the retry ladder, round 11)" );
        Scene s;
        s.Shell( { 0, 0, 0 }, { 800, 800, 400 } );
        const float maxVoxel = 30.0f;
        auto airAt = [ & ]( float v )
        {
            BakeSettings fixed;
            fixed.voxel = v;
            fixed.maxVoxel = v;
            SoundMap m;
            s.Bake( m, { { 400, 400, 200 } }, {}, fixed );
            return m.stats.airVoxels;
        };
        const uint64_t air16 = airAt( 16.0f ), airMax = airAt( maxVoxel );
        // The count at 16 (a flood at 32, times 8) against the real air at 16.
        BakeInput in;
        in.world = s.world.get();
        in.materials = s.materials;
        in.seeds = { { 400, 400, 200 } };
        const AirEstimate e = EstimateAir( in, 16.0f );
        const double off = double( e.airVoxels ) / double( std::max<uint64_t>( 1, air16 ) ) - 1.0;
        Check( e.complete && e.error.empty() && std::fabs( off ) < 0.2 && e.peakBytes > 0 && e.seconds > 0.0,
            Fmt( "the quick count at 16: %llu cubes against %llu baked (%+.0f %%), in %.3f s; a bake of %.0f MB, %.2f s", (unsigned long long)e.airVoxels, (unsigned long long)air16, 100.0 * off,
                 e.estimateSeconds, double( e.peakBytes ) / 1048576.0, e.seconds ) );
        // Too much air for 16 by a third: one bake, at a size the count picks, with the air under the limit.
        BakeSettings set;
        set.voxel = 16;
        set.maxVoxel = maxVoxel;
        set.maxAirVoxels = air16 * 3 / 4;
        SoundMap m;
        bool ok = s.Bake( m, { { 400, 400, 200 } }, {}, set );
        Check( ok && m.stats.voxelSize > 16.5f && m.stats.voxelSize < 19.5f && m.stats.airVoxels <= set.maxAirVoxels,
            Fmt( "too much air at 16 by a third: baked at %.1f units (%llu cubes, at most %llu)", m.stats.voxelSize, (unsigned long long)m.stats.airVoxels, (unsigned long long)set.maxAirVoxels ) );
        // Fits only at the largest size: the last try is exactly that (round 11: gm_nihility at 64).
        set.maxAirVoxels = airMax;
        SoundMap last;
        ok = s.Bake( last, { { 400, 400, 200 } }, {}, set );
        Check( ok && std::fabs( last.stats.voxelSize - maxVoxel ) < 0.01f, Fmt( "air that fits only at the largest size: baked at exactly %.1f units (%llu cubes)", last.stats.voxelSize, (unsigned long long)last.stats.airVoxels ) );
    }

    // --- Round 12, stage B (rooms agent): roof cover, wide openings, areaportals, vents, cleanup,
    // seeds. Scenes after reports/raw/r11/scratch_bake/scenes.cpp and baking.md. ---------------

    // Open ground walled and roofed by sky.
    void SkyYard( Scene& s, float half, float top )
    {
        s.Add( { -half, -half, -64 }, { half, half, 0 } );
        s.Add( { -half - 100, -half - 100, -64 }, { -half, half + 100, top }, 1 );
        s.Add( { half, -half - 100, -64 }, { half + 100, half + 100, top }, 1 );
        s.Add( { -half, -half - 100, -64 }, { half, -half, top }, 1 );
        s.Add( { -half, half, -64 }, { half, half + 100, top }, 1 );
        s.Add( { -half - 100, -half - 100, top }, { half + 100, half + 100, top + 100 }, 1 );
    }

    const Portal* PortalBetween( const SoundMap& m, int a, int b )
    {
        const Portal* best = nullptr;
        for ( const Portal& p : m.portals )
            if ( ( ( p.a == a && p.b == b ) || ( p.a == b && p.b == a ) ) && ( !best || p.area > best->area ) ) best = &p;
        return best;
    }

    // Two sealed rooms joined only by a square duct g x g, 512 long, `off` units off the grid.
    // Connected: a chain of portals from one to the other.
    bool DuctConnects( float voxel, float g, float off, bool rescue, bool* duct = nullptr, float wall = 16.0f )
    {
        Scene t;
        const float cy = 200 + off, cz = 88 + off;
        for ( float ox : { 0.0f, 928.0f } )
        {
            const Vec3 lo{ ox, 0, 0 }, hi{ ox + 400, 400, 176 };
            t.Add( { lo.x - 16, lo.y - 16, lo.z - 16 }, { hi.x + 16, hi.y + 16, lo.z } );
            t.Add( { lo.x - 16, lo.y - 16, hi.z }, { hi.x + 16, hi.y + 16, hi.z + 16 } );
            t.Add( { lo.x, lo.y - 16, lo.z }, { hi.x, lo.y, hi.z } );
            t.Add( { lo.x, hi.y, lo.z }, { hi.x, hi.y + 16, hi.z } );
            const float facing = ox == 0.0f ? hi.x : lo.x - 16, outer = ox == 0.0f ? lo.x - 16 : hi.x;
            t.Add( { outer, lo.y - 16, lo.z }, { outer + 16, hi.y + 16, hi.z } );
            t.Add( { facing, lo.y - 16, lo.z }, { facing + 16, cy - g / 2, hi.z } );
            t.Add( { facing, cy + g / 2, lo.z }, { facing + 16, hi.y + 16, hi.z } );
            t.Add( { facing, cy - g / 2, lo.z }, { facing + 16, cy + g / 2, cz - g / 2 } );
            t.Add( { facing, cy - g / 2, cz + g / 2 }, { facing + 16, cy + g / 2, hi.z } );
        }
        t.Add( { 416, cy - g / 2 - wall, cz - g / 2 - wall }, { 912, cy + g / 2 + wall, cz - g / 2 } );
        t.Add( { 416, cy - g / 2 - wall, cz + g / 2 }, { 912, cy + g / 2 + wall, cz + g / 2 + wall } );
        t.Add( { 416, cy - g / 2 - wall, cz - g / 2 }, { 912, cy - g / 2, cz + g / 2 } );
        t.Add( { 416, cy + g / 2, cz - g / 2 }, { 912, cy + g / 2 + wall, cz + g / 2 } );
        BakeSettings set;
        set.voxel = voxel;
        set.maxVoxel = voxel;
        set.gapRescue = rescue;
        SoundMap m;
        if ( !t.Bake( m, { { 200, 200, 64 }, { 1128, 200, 64 } }, {}, set ) ) return false;
        if ( duct ) { *duct = false; for ( const Region& r : m.regions ) if ( r.duct ) *duct = true; }
        const int a = m.RegionAt( { 200, 200, 64 } ), b = m.RegionAt( { 1128, 200, 64 } );
        if ( a < 0 || b < 0 ) return false;
        std::vector<int> seen( m.regions.size(), 0 ), queue{ a };
        seen[ size_t( a ) ] = 1;
        for ( size_t q = 0; q < queue.size(); q++ )
            for ( int pi : m.regions[ size_t( queue[ q ] ) ].portals )
            {
                const Portal& p = m.portals[ size_t( pi ) ];
                const int o = p.a == queue[ q ] ? p.b : p.a;
                if ( !seen[ size_t( o ) ] ) { seen[ size_t( o ) ] = 1; queue.push_back( o ); }
            }
        return seen[ size_t( b ) ] != 0;
    }

    void TestRooms12()
    {
        std::puts( "rooms: roof cover, wide openings, areaportals, vents, layers, seeds (round 12, stage B)" );
        // A2: a hangar (52 x 39 x 19.5 m) on open ground, its front open over 33-100 % of its width
        // (640 high) with a func_door in it. beta4: 75 % and more was the outdoors' room, no doorway,
        // the door linked to nothing, ringing 0.35 s (baking.md 0).
        for ( float w : { 512.0f, 1024.0f, 1152.0f, 1408.0f, 1536.0f } )
        {
            Scene s;
            SkyYard( s, 3000, 1600 );
            const float W = 1536, y0 = ( W - w ) * 0.5f, y1 = y0 + w;
            s.Add( { -16, -16, 768 }, { 2064, W + 16, 784 } );
            s.Add( { 2048, -16, 0 }, { 2064, W + 16, 768 } );
            s.Add( { -16, -16, 0 }, { 2048, 0, 768 } );
            s.Add( { -16, W, 0 }, { 2048, W + 16, 768 } );
            if ( y0 > 0 ) s.Add( { -16, 0, 0 }, { 0, y0, 768 } );
            if ( y1 < W ) s.Add( { -16, y1, 0 }, { 0, W, 768 } );
            s.Add( { -16, y0, 640 }, { 0, y1, 768 } );
            BakeSettings set;
            set.voxel = 32;
            set.maxVoxel = 32;
            SoundMap m;
            const bool ok = s.Bake( m, { { -2000, 700, 64 }, { 1000, 700, 64 } }, { Door{ 7, "func_door", { -12, y0, 0 }, { -4, y1, 640 } } }, set );
            const int inside = m.RegionAt( { 1000, 700, 300 } ), outside = m.RegionAt( { -2000, 700, 64 } );
            const Portal* door = ok && inside >= 0 && outside >= 0 ? PortalBetween( m, inside, outside ) : nullptr;
            const Region* hangar = inside >= 0 ? &m.regions[ size_t( inside ) ] : nullptr;
            Check( ok && inside != outside && door && door->door >= 0 && std::fabs( door->center.x + 8.0f ) <= 32.0f && hangar && hangar->indoor && !hangar->outdoor && hangar->reverbTime[ 1 ] > 2.0f,
                Fmt( "a hangar open over %.0f %% of its front is a room of its own (%d, outside %d), its doorway in the door's plane (x %.0f), the door linked (%d), ringing %.1f s indoors",
                     100.0f * w / W, inside, outside, door ? door->center.x : 0.0f, door ? door->door : -1, hangar ? hangar->reverbTime[ 1 ] : 0.0f ) );
        }
        {
            // A garage (12 x 8 x 5 m) open across its whole front, no door: still a room.
            Scene s;
            SkyYard( s, 1200, 640 );
            s.Add( { -16, -16, 192 }, { 496, 336, 208 } );
            s.Add( { 480, -16, 0 }, { 496, 336, 192 } );
            s.Add( { -16, -16, 0 }, { 480, 0, 192 } );
            s.Add( { -16, 320, 0 }, { 480, 336, 192 } );
            BakeSettings set;
            SoundMap m;
            const bool ok = s.Bake( m, { { -600, 160, 64 }, { 240, 160, 64 } }, {}, set );
            const int inside = m.RegionAt( { 240, 160, 64 } ), outside = m.RegionAt( { -600, 160, 64 } );
            const Portal* p = ok && inside >= 0 && outside >= 0 ? PortalBetween( m, inside, outside ) : nullptr;
            Check( ok && inside != outside && p && std::fabs( p->center.x ) <= 32.0f && m.regions[ size_t( inside ) ].indoor,
                Fmt( "a garage open across its front is a room (%d, yard %d), its doorway where the roof ends (x %.0f, %.0f x %.0f u)", inside, outside, p ? p->center.x : 0.0f, p ? p->width : 0.0f, p ? p->height : 0.0f ) );
        }
        {
            // An open-sided hall (40 x 24 m, 9.6 m high): a roof on four posts and a back wall.
            Scene s;
            SkyYard( s, 2400, 1200 );
            s.Add( { 0, 0, 384 }, { 1600, 960, 400 } );
            s.Add( { 1600, 0, 0 }, { 1616, 960, 400 } );
            for ( const Vec3& c : { Vec3{ 0, 0, 0 }, Vec3{ 0, 928, 0 }, Vec3{ 1568, 0, 0 }, Vec3{ 1568, 928, 0 } } ) s.Add( c, c + Vec3{ 32, 32, 384 } );
            // ... and stays outdoors: an eave 64 deep (1.6 m) on a solid block, a bus stop roof (4.9 x 2.4 m).
            s.Add( { -1600, -1600, 0 }, { -800, -800, 400 } );
            s.Add( { -800, -1600, 256 }, { -736, -800, 272 } );
            s.Add( { 800, -1200, 160 }, { 992, -1104, 176 } );
            s.Add( { 800, -1200, 0 }, { 808, -1192, 160 } );
            s.Add( { 984, -1200, 0 }, { 992, -1192, 160 } );
            BakeSettings set;
            SoundMap m;
            const bool ok = s.Bake( m, { { -1800, 1800, 64 }, { 800, 480, 64 } }, {}, set );
            const int open = m.RegionAt( { -1800, 1800, 64 } ), hall = m.RegionAt( { 800, 480, 192 } );
            const int eave = m.RegionAt( { -768, -1200, 128 } ), stop = m.RegionAt( { 896, -1152, 64 } );
            Check( ok && hall >= 0 && hall != open && m.regions[ size_t( hall ) ].indoor && PortalBetween( m, hall, open ),
                Fmt( "an open-sided hall is a room of its own (%d, open ground %d), indoors", hall, open ) );
            Check( ok && eave == open && stop == open && open >= 0 && !m.regions[ size_t( open ) ].indoor,
                Fmt( "under an eave 1.6 m deep and a bus stop it is the open ground's room (%d, %d; ground %d)", eave, stop, open ) );
        }
        {
            // A3: a garage-sized bay (12 x 8 x 6 m) open over 75 % of its width into a 61 x 41 m hall,
            // all indoors: the narrower side is wide open, the wider one sees a doorway.
            auto build = []( Scene& s )
            {
                s.Add( { -16, -16, -16 }, { 2416, 1616, 0 } );
                s.Add( { -16, -16, 480 }, { 2416, 1616, 496 } );
                s.Add( { -16, -16, 0 }, { 0, 1616, 480 } );
                s.Add( { 2400, -16, 0 }, { 2416, 1616, 480 } );
                s.Add( { 0, -16, 0 }, { 2400, 0, 480 } );
                s.Add( { 0, 1600, 0 }, { 1040, 1616, 480 } );
                s.Add( { 1280, 1600, 0 }, { 2400, 1616, 480 } );
                s.Add( { 1040, 1600, 240 }, { 1280, 1616, 480 } );
                s.Add( { 984, 1616, -16 }, { 1336, 2112, 0 } );
                s.Add( { 984, 1616, 240 }, { 1336, 2112, 256 } );
                s.Add( { 984, 2096, 0 }, { 1336, 2112, 240 } );
                s.Add( { 984, 1616, 0 }, { 1000, 2096, 240 } );
                s.Add( { 1320, 1616, 0 }, { 1336, 2096, 240 } );
            };
            Scene s, t;
            build( s );
            build( t );
            BakeSettings set, off;
            off.wideRatio = 0.0f;
            SoundMap m, mo;
            const bool ok = s.Bake( m, { { 1200, 800, 64 }, { 1160, 1900, 64 } }, {}, set ) && t.Bake( mo, { { 1200, 800, 64 }, { 1160, 1900, 64 } }, {}, off );
            const int hall = m.RegionAt( { 1200, 800, 64 } ), bay = m.RegionAt( { 1160, 1900, 64 } );
            Check( ok && hall >= 0 && bay >= 0 && hall != bay && PortalBetween( m, hall, bay ) && mo.RegionAt( { 1200, 800, 64 } ) == mo.RegionAt( { 1160, 1900, 64 } ),
                Fmt( "a bay open over 75 %% of its width into a big hall stays a room with a doorway (%d, hall %d; with the one-sided test only: one room)", bay, hall ) );
        }
        {
            // A3: the map's areaportal in a wide opening (80 % of the wall) between two rooms, naming
            // its door; and one that stands free in a room and parts nothing.
            auto build = []( Scene& s )
            {
                s.Shell( { 0, 0, 0 }, { 816, 400, 176 } );
                s.Add( { 400, 0, 0 }, { 416, 40, 176 } );
                s.Add( { 400, 360, 0 }, { 416, 400, 176 } );
            };
            geo::AreaPortal ap;
            ap.key = 1;
            ap.target = "door1";
            ap.normal = { 1, 0, 0 };
            ap.polygon = { { 408, 40, 0 }, { 408, 360, 0 }, { 408, 360, 176 }, { 408, 40, 176 } };
            ap.targetBoxes = { { { 402, 40, 0 }, { 414, 360, 176 } } };
            geo::AreaPortal loose;
            loose.key = 2;
            loose.normal = { 1, 0, 0 };
            loose.polygon = { { 200, 100, 0 }, { 200, 200, 0 }, { 200, 200, 100 }, { 200, 100, 100 } };
            const std::vector<Door> doors = { Door{ 77, "func_door", { 402, 40, 0 }, { 414, 360, 176 } } };
            auto bake = [ & ]( Scene& s, std::vector<geo::AreaPortal> aps, std::vector<Door> withDoors, SoundMap& m )
            {
                s.Finish();
                BakeInput in;
                in.world = s.world.get();
                in.materials = s.materials;
                in.seeds = { { 200, 300, 64 } };
                in.doors = std::move( withDoors );
                in.areaPortals = std::move( aps );
                std::string error;
                return soundmap::Bake( in, m, error );
            };
            Scene s0, s1;
            build( s0 );
            build( s1 );
            SoundMap without, with;
            // (Without the areaportal, and without its door: the shut door would cut the rooms too.)
            const bool ok = bake( s0, {}, {}, without ) && bake( s1, { ap, loose }, doors, with );
            const int a = with.RegionAt( { 200, 300, 64 } ), b = with.RegionAt( { 600, 200, 64 } );
            const Portal* p = a >= 0 && b >= 0 ? PortalBetween( with, a, b ) : nullptr;
            Check( ok && without.RegionAt( { 200, 300, 64 } ) == without.RegionAt( { 600, 200, 64 } ) && a != b && p && p->areaportal && std::fabs( p->width - 320.0f ) < 2.0f && std::fabs( p->height - 176.0f ) < 2.0f &&
                   std::fabs( p->center.x - 408.0f ) < 1.0f && p->areaportalDoors.size() == 1 && p->areaportalDoors[ 0 ] == 77 && !p->doors.empty() && with.stats.areaportals == 1,
                Fmt( "an areaportal in an opening 80 %% of the wall: two rooms (without it one), its doorway the outline's exact size (%.0f x %.0f at x %.0f), naming door %d, linked (%zu); the loose one parts nothing (%u used)",
                     p ? p->width : 0.0f, p ? p->height : 0.0f, p ? p->center.x : 0.0f, p && !p->areaportalDoors.empty() ? p->areaportalDoors[ 0 ] : -1, p ? p->doors.size() : size_t( 0 ), with.stats.areaportals ) );
            // The file keeps it.
            std::vector<uint8_t> bytes;
            with.Serialize( bytes );
            SoundMap back;
            std::string error;
            bool kept = back.Deserialize( bytes, error );
            const int pa = back.RegionAt( { 200, 300, 64 } ), pb = back.RegionAt( { 600, 200, 64 } );
            const Portal* q = kept && pa >= 0 && pb >= 0 ? PortalBetween( back, pa, pb ) : nullptr;
            Check( q && q->areaportal && q->areaportalDoors == std::vector<int>{ 77 }, "and its file keeps the areaportal and its door" );
        }
        {
            // A4: ducts between two sealed rooms, 8 placements on the grid each, at 24-unit cubes.
            // beta4: 24 units 0 of 8, 32 units 2 of 8, 48 units 8 of 8 (baking.md 0). The placements
            // are 1 unit off r11's (0, 3, .. 21): at 0 the 24-unit duct's four walls run exactly through
            // the cubes' centres, and its rays only graze along them (that one is still missed).
            for ( float g : { 24.0f, 32.0f, 48.0f } )
            {
                int open = 0, before = 0;
                bool duct = false, ductAll = true;
                for ( int k = 0; k < 8; k++ )
                {
                    if ( DuctConnects( 24.0f, g, float( k ) * 3.0f + 1.0f, true, &duct ) ) { open++; ductAll = ductAll && duct; }
                    before += DuctConnects( 24.0f, g, float( k ) * 3.0f + 1.0f, false ) ? 1 : 0;
                }
                Check( open == 8 && ( g > 32.0f || ductAll ), Fmt( "a %.0f-unit duct joins two sealed rooms at 24-unit cubes in %d of 8 placements (without the gap rescue %d), a duct room each time: %s", g, open, before, ductAll ? "yes" : "no" ) );
            }
            // ... but never through a wall: an 8-unit wall between them, and a thin-walled duct.
            int leaks = 0, thin = 0;
            for ( int k = 0; k < 8; k++ )
            {
                Scene t;
                t.Shell( { 0, 0, 0 }, { 816, 400, 176 } );
                t.Add( { 404 + float( k ) * 3.0f, 0, 0 }, { 412 + float( k ) * 3.0f, 400, 176 } );
                BakeSettings set;
                SoundMap m;
                t.Bake( m, { { 200, 200, 64 }, { 700, 200, 64 } }, {}, set );
                if ( m.RegionAt( { 200, 200, 64 } ) == m.RegionAt( { 700, 200, 64 } ) || !m.portals.empty() ) leaks++;
                thin += DuctConnects( 24.0f, 24.0f, float( k ) * 3.0f, true, nullptr, 4.0f ) ? 1 : 0;
            }
            Check( leaks == 0, Fmt( "an 8-unit wall between two rooms is never opened (%d of 8 placements leak); a 24-unit duct of 4-unit walls joins them in %d of 8", leaks, thin ) );
        }
        {
            // A7: open air in two layers over and under a lattice of beams (128 wide, gaps of 64) is
            // one room; then no portal patch of one or two faces is left between two rooms.
            Scene s;
            SkyYard( s, 2000, 1400 );
            for ( float x = -1600; x < 1600; x += 192 ) s.Add( { x, -1600, 300 }, { x + 128, 1600, 316 } );
            BakeSettings set, flat;
            set.voxel = 32;
            set.maxVoxel = 32;
            flat = set;
            flat.stackRatio = 0.0f;
            SoundMap m, mf;
            const bool ok = s.Bake( m, { { -1800, -1800, 64 } }, {}, set ) && s.Bake( mf, { { -1800, -1800, 64 } }, {}, flat );
            const int below = m.RegionAt( { 64, 0, 150 } ), above = m.RegionAt( { 64, 0, 700 } );
            int specks = 0;
            const float face = ( 32.0f * kMetresPerUnit ) * ( 32.0f * kMetresPerUnit );
            for ( const Portal& p : m.portals ) specks += p.area <= 2.0f * face + 1e-4f ? 1 : 0;
            Check( ok && below >= 0 && below == above && specks == 0,
                Fmt( "open air under and over a lattice of beams is one room (%d, %d; without the layer rule %s, %zu portals), %d specks", below, above,
                     mf.RegionAt( { 64, 0, 150 } ) == mf.RegionAt( { 64, 0, 700 } ) ? "one too" : "two", mf.portals.size(), specks ) );
        }
        {
            // A8: a doorway's centre is the middle of the doorway (48 x 96 in a 16-unit wall at x 400).
            Scene s;
            s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
            s.Add( { 400, 0, 0 }, { 416, 180, 144 } );
            s.Add( { 400, 228, 0 }, { 416, 400, 144 } );
            s.Add( { 400, 180, 96 }, { 416, 228, 144 } );
            SoundMap m;
            const bool ok = s.Bake( m, { { 200, 200, 64 } } );
            const Portal* p = m.portals.empty() ? nullptr : &m.portals[ 0 ];
            Check( ok && p && std::fabs( p->center.x - 408.0f ) <= 8.0f && std::fabs( p->center.y - 204.0f ) <= 6.0f && std::fabs( p->center.z - 48.0f ) <= 6.0f,
                Fmt( "a doorway's centre is the middle of the opening: (%.0f, %.0f, %.0f), the opening's (408, 204, 48)", p ? p->center.x : 0.0f, p ? p->center.y : 0.0f, p ? p->center.z : 0.0f ) );
        }
        {
            // C4: flooded from where people are first. A sealed place only a prop reaches, a third the
            // size of the people's, is left out; a sealed closet with a prop in it is kept.
            auto bake = []( float share, SoundMap& m, bool teleport = false )
            {
                Scene s;
                s.Shell( { 0, 0, 0 }, { 2000, 2000, 300 } );
                s.Shell( { 3000, 0, 0 }, { 4200, 1200, 300 } );
                s.Shell( { 0, 3000, 0 }, { 200, 3200, 200 } );
                s.Finish();
                BakeInput in;
                in.world = s.world.get();
                in.materials = s.materials;
                in.people = { { 1000, 1000, 64 } };
                in.seeds = { { 1000, 1000, 64 }, { 3600, 600, 64 }, { 100, 3100, 64 } };
                in.settings.pocketShare = share;
                if ( teleport ) in.teleports = { { 3600, 600, 16 } };
                std::string error;
                return soundmap::Bake( in, m, error );
            };
            SoundMap m, all;
            const bool ok = bake( 0.25f, m ) && bake( 0.0f, all );
            Check( ok && m.RegionAt( { 3600, 600, 64 }, 0 ) < 0 && m.RegionAt( { 100, 3100, 64 }, 0 ) >= 0 && m.stats.pocketsLeftOut == 1 && all.RegionAt( { 3600, 600, 64 }, 0 ) >= 0,
                Fmt( "a sealed place only a prop reaches, a third of the play area, is left out (%u places, %llu cubes); a closet is kept; with every seed kept: %llu air cubes against %llu",
                     m.stats.pocketsLeftOut, (unsigned long long)m.stats.pocketVoxelsLeftOut, (unsigned long long)all.stats.airVoxels, (unsigned long long)m.stats.airVoxels ) );
            // Beta9: the same place with a teleport into it is part of the map (cinema_unison's halls).
            SoundMap t;
            Check( bake( 0.25f, t, true ) && t.RegionAt( { 3600, 600, 64 }, 0 ) >= 0 && t.stats.pocketsLeftOut == 0, Fmt( "a sealed place the map teleports people into is kept (%u left out)", t.stats.pocketsLeftOut ) );
            // beta12: a sealed place bigger than where people start. One stray prop in it: the emptiness
            // round the map (ph_ratrun_sewers), left out. A share of the map's things: the map itself,
            // its spawn room sealed (gm_k9), kept. So it is on a map with hardly any things.
            auto bigger = []( int here, int there, SoundMap& m )
            {
                Scene s;
                s.Shell( { 0, 0, 0 }, { 800, 800, 300 } );
                s.Shell( { 3000, 0, 0 }, { 5000, 2000, 300 } );
                s.Finish();
                BakeInput in;
                in.world = s.world.get();
                in.materials = s.materials;
                in.people = { { 400, 400, 64 } };
                for ( int k = 0; k < here; k++ ) in.seeds.push_back( { 100.0f + 20.0f * float( k ), 200, 64 } );
                for ( int k = 0; k < there; k++ ) in.seeds.push_back( { 3200.0f + 60.0f * float( k ), 900, 64 } );
                std::string error;
                return soundmap::Bake( in, m, error );
            };
            SoundMap stray, sealedSpawn, bare;
            const bool made = bigger( 20, 1, stray ) && bigger( 20, 6, sealedSpawn ) && bigger( 2, 1, bare );
            auto has = []( const SoundMap& q ) { return q.RegionAt( { 4000, 1000, 64 }, 0 ) >= 0; };
            Check( made && !has( stray ) && stray.stats.pocketsLeftOut == 1 && has( sealedSpawn ) && has( bare ),
                Fmt( "a bigger sealed place with 1 thing in it against 20 is left out (%s), with 6 it is kept (%s), and on a bare map too (%s)", has( stray ) ? "no" : "yes", has( sealedSpawn ) ? "yes" : "no", has( bare ) ? "yes" : "no" ) );
        }
    }

    // RegionAt: the nearest air by true distance (directions.md 4b), ties to the lower room.
    void TestRegionAtNearest()
    {
        std::puts( "the room of a point inside a wall (round 11)" );
        SoundMap m;
        m.regions.resize( 2 );
        m.Allocate( 10.0f, { 0, 0, 0 }, 16, 16, 16 );
        m.SetVoxelRegion( 10, 10, 10, 1 );   // offset (2, 2, 2): 3.46 voxels away, in the nearer shell
        m.SetVoxelRegion( 11, 8, 8, 2 );     // offset (3, 0, 0): 3 voxels away
        const int far = m.RegionAt( { 85, 85, 85 }, 3 );
        SoundMap t;
        t.regions.resize( 2 );
        t.Allocate( 10.0f, { 0, 0, 0 }, 16, 16, 16 );
        t.SetVoxelRegion( 9, 8, 8, 2 );
        t.SetVoxelRegion( 7, 8, 8, 1 );
        const int tie = t.RegionAt( { 85, 85, 85 } );
        Check( far == 1 && tie == 0, Fmt( "nearest by distance, not by search order (%d, expected 1); a tie goes to the lower room (%d, expected 0)", far, tie ) );
    }

    // A damaged or hostile bake file must be refused, never read past its arrays.
    void TestBakeFileChecks()
    {
        std::puts( "bake file checks (round 11)" );
        Scene s;
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 180, 144 } );
        s.Add( { 400, 228, 0 }, { 416, 400, 144 } );
        s.Add( { 400, 180, 96 }, { 416, 228, 144 } );
        SoundMap m;
        s.Bake( m, { { 200, 200, 64 } }, { Door{ 42, "prop_door_rotating", { 398, 178, 0 }, { 418, 230, 96 } } } );
        auto refused = [ & ]( void ( *damage )( SoundMap& ), std::string& error )
        {
            SoundMap bad = m;
            damage( bad );
            std::vector<uint8_t> bytes;
            bad.Serialize( bytes );
            SoundMap back;
            return !back.Deserialize( bytes, error );
        };
        std::string e1, e2, e3;
        const bool portalIndex = refused( []( SoundMap& b ) { b.regions[ 0 ].portals.push_back( 99999 ); }, e1 );
        const bool doorIndex = refused( []( SoundMap& b ) { if ( !b.portals.empty() ) b.portals[ 0 ].door = 5; }, e2 );
        const bool space = refused( []( SoundMap& b ) { b.regions[ 0 ].space = 70000; }, e3 );
        Check( portalIndex && doorIndex && space, Fmt( "a room's portal out of range (%s), a portal's door out of range (%s) and a bad space (%s) are refused", e1.c_str(), e2.c_str(), e3.c_str() ) );

        // Random damage: whatever loads must be safe to use.
        std::vector<uint8_t> bytes;
        m.Serialize( bytes );
        std::mt19937 rng( 11 );
        int loaded = 0, used = 0;
        for ( int round = 0; round < 3000; round++ )
        {
            std::vector<uint8_t> b = bytes;
            const int flips = 1 + int( rng() % 4 );
            for ( int k = 0; k < flips; k++ ) b[ rng() % b.size() ] = uint8_t( rng() );
            SoundMap back;
            std::string error;
            if ( !back.Deserialize( b, error ) ) continue;
            loaded++;
            back.LinkDoors();
            Propagator prop( back );
            for ( const Vec3& at : { Vec3{ 100, 100, 50 }, Vec3{ 700, 300, 50 }, Vec3{ 408, 204, 50 } } )
                used += prop.Compute( at, { 700, 60, 64 } ).valid ? 1 : 0;
        }
        Check( loaded > 0, Fmt( "3000 randomly damaged files: %d loaded and were used %d times without a bad access", loaded, used ) );
    }
}

namespace
{
    // Round 11, stage 2: the corner search on map-like scenes (walls in pieces, an L, a U-turn, a Z
    // with two corners, walking round to behind a building). A listener walks at 250 u/s while the
    // occlusion worker's rhythm is replayed: a pass every 25 ms, a fresh search every fourth (every
    // sixteenth while a held corner works), the held corner(s) re-checked in between. The level is the mid band mixed the way RenderVoice
    // mixed direct, floor and bend (no easing, so a step here is the worst case). Before round 11
    // the search lost these corners and the sound fell to the floor (corners.md: 23-29 dB drops).
    struct CornerScene
    {
        std::string name;
        Scene scene{ 0.15f };
        Vec3 source;
        std::vector<Vec3> path;
        float segment = 0.0f;              // > 0: walls cut into pieces this long, like a map's brushes
        bool prop = false;                 // the box propLo..propHi is a prop (an object), not the map
        Vec3 propLo, propHi;

        void Wall( Vec3 lo, Vec3 hi )
        {
            const float dx = hi.x - lo.x, dy = hi.y - lo.y;
            if ( segment > 0.0f && dx >= dy && dx > segment )
            {
                for ( float x = lo.x; x < hi.x - 0.5f; x += segment ) scene.Add( { x, lo.y, lo.z }, { std::min( hi.x, x + segment ), hi.y, hi.z } );
                return;
            }
            if ( segment > 0.0f && dy > dx && dy > segment )
            {
                for ( float y = lo.y; y < hi.y - 0.5f; y += segment ) scene.Add( { lo.x, y, lo.z }, { hi.x, std::min( hi.y, y + segment ), hi.z } );
                return;
            }
            scene.Add( lo, hi );
        }
    };

    std::vector<std::unique_ptr<CornerScene>> CornerScenes()
    {
        std::vector<std::unique_ptr<CornerScene>> v;
        auto add = [ & ]( const char* name, float segment ) -> CornerScene&
        {
            v.push_back( std::make_unique<CornerScene>() );
            v.back()->name = name;
            v.back()->segment = segment;
            return *v.back();
        };
        // An L corridor (96 wide, 128 high, 16 u walls): the sound in leg A, the listener walks up
        // leg A to the corner and away up leg B.
        for ( float segment : { 0.0f, 128.0f } )
        {
            CornerScene& c = add( segment > 0.0f ? "L, walls in 128 u pieces" : "L, one brush per wall", segment );
            const float A = 700, B = 1500, W = 96, H = 128;
            c.scene.Add( { -16, -16, -16 }, { A + 16, B + 16, 0 } );
            c.scene.Add( { -16, -16, H }, { A + 16, B + 16, H + 16 } );
            c.Wall( { 0, -16, 0 }, { A, 0, H } );
            c.Wall( { -16, -16, 0 }, { 0, W + 16, H } );
            c.Wall( { A, -16, 0 }, { A + 16, B + 16, H } );
            c.Wall( { 0, W, 0 }, { A - W, W + 16, H } );
            c.Wall( { A - W - 16, W, 0 }, { A - W, B, H } );
            c.Wall( { A - W - 16, B, 0 }, { A + 16, B + 16, H } );
            c.source = { 150, 48, 40 };
            c.path = { { 300, 48, 64 }, { 652, 48, 64 }, { 652, 1450, 64 } };
        }
        // A U-turn: two corridors joined at one end (two corners).
        {
            CornerScene& c = add( "U-turn", 0.0f );
            const float H = 128;
            c.scene.Add( { -16, -16, -16 }, { 716, 416, 0 } );
            c.scene.Add( { -16, -16, H }, { 716, 416, H + 16 } );
            c.Wall( { 0, -16, 0 }, { 700, 0, H } );
            c.Wall( { -16, -16, 0 }, { 0, 416, H } );
            c.Wall( { 700, -16, 0 }, { 716, 416, H } );
            c.Wall( { 0, 400, 0 }, { 700, 416, H } );
            c.Wall( { 0, 96, 0 }, { 604, 304, H } );
            c.source = { 150, 48, 40 };
            c.path = { { 400, 48, 64 }, { 652, 48, 64 }, { 652, 352, 64 }, { 60, 352, 64 } };
        }
        // A Z: leg A along +x, leg B up +y, leg C along +x again (two corners), walls in pieces.
        {
            CornerScene& c = add( "Z, two corners, walls in 128 u pieces", 128.0f );
            const float H = 128;
            c.scene.Add( { -16, -16, -16 }, { 1216, 616, 0 } );
            c.scene.Add( { -16, -16, H }, { 1216, 616, H + 16 } );
            c.Wall( { -16, -16, 0 }, { 0, 112, H } );        // leg A's end
            c.Wall( { 0, -16, 0 }, { 616, 0, H } );          // leg A south
            c.Wall( { 0, 96, 0 }, { 504, 112, H } );         // leg A north
            c.Wall( { 488, 112, 0 }, { 504, 616, H } );      // leg B west
            c.Wall( { 600, 0, 0 }, { 616, 504, H } );        // leg B east
            c.Wall( { 504, 600, 0 }, { 1216, 616, H } );     // legs B and C north
            c.Wall( { 616, 488, 0 }, { 1200, 504, H } );     // leg C south
            c.Wall( { 1200, 488, 0 }, { 1216, 616, H } );    // leg C's end
            c.source = { 150, 48, 40 };
            c.path = { { 300, 48, 64 }, { 552, 48, 64 }, { 552, 552, 64 }, { 1150, 552, 64 } };
        }
        // Outdoors: the sound on the street south of a building, the listener walks east, north round
        // the corner, then west behind it (two corners). The building is one brush, hollow walls in
        // 256 u pieces with a roof, or a prop (its box gives the corners: doors and props).
        for ( int kind = 0; kind < 3; kind++ )
        {
            CornerScene& c = add( kind == 0 ? "behind a building, one brush" : kind == 1 ? "behind a hollow building, walls in 256 u pieces" : "behind a building that is a prop", kind == 1 ? 256.0f : 0.0f );
            c.scene.Add( { -3000, -3000, -16 }, { 3000, 3000, 0 } );
            if ( kind == 0 ) c.scene.Add( { 0, 0, 0 }, { 1024, 1024, 512 } );
            else if ( kind == 1 )
            {
                c.Wall( { 0, 0, 0 }, { 1024, 16, 512 } );
                c.Wall( { 0, 1008, 0 }, { 1024, 1024, 512 } );
                c.Wall( { 0, 16, 0 }, { 16, 1008, 512 } );
                c.Wall( { 1008, 16, 0 }, { 1024, 1008, 512 } );
                c.scene.Add( { 0, 0, 496 }, { 1024, 1024, 512 } );   // roof
            }
            else
            {
                c.prop = true;
                c.propLo = { 0, 0, 0 };
                c.propHi = { 1024, 1024, 512 };
            }
            c.source = { 512, -200, 40 };
            c.path = { { 700, -200, 64 }, { 1250, -200, 64 }, { 1250, 1250, 64 }, { 300, 1250, 64 } };
        }
        for ( auto& c : v ) c->scene.Finish();
        return v;
    }

    std::vector<std::vector<Vec3>> BoxHull( Vec3 lo, Vec3 hi )
    {
        std::vector<std::vector<Vec3>> hull( 1 );
        const Vec3 c[ 8 ] = { { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, hi.y, lo.z }, { lo.x, hi.y, lo.z }, { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } };
        const int f[ 12 ][ 3 ] = { { 0, 2, 1 }, { 0, 3, 2 }, { 4, 5, 6 }, { 4, 6, 7 }, { 0, 1, 5 }, { 0, 5, 4 }, { 1, 2, 6 }, { 1, 6, 5 }, { 2, 3, 7 }, { 2, 7, 6 }, { 3, 0, 4 }, { 3, 4, 7 } };
        for ( const auto& t : f ) for ( int k = 0; k < 3; k++ ) hull[ 0 ].push_back( c[ t[ k ] ] );
        return hull;
    }

    Vec3 CornerPathAt( const std::vector<Vec3>& poly, float s )
    {
        for ( size_t i = 0; i + 1 < poly.size(); i++ )
        {
            const Vec3 d = poly[ i + 1 ] - poly[ i ];
            const float L = std::sqrt( Dot( d, d ) );
            if ( s <= L ) return poly[ i ] + d * ( s / std::max( 1e-3f, L ) );
            s -= L;
        }
        return poly.back();
    }

    float CornerPathLength( const std::vector<Vec3>& poly )
    {
        float L = 0.0f;
        for ( size_t i = 0; i + 1 < poly.size(); i++ ) { const Vec3 d = poly[ i + 1 ] - poly[ i ]; L += std::sqrt( Dot( d, d ) ); }
        return L;
    }

    // Mid band (2.5 kHz) of a level-75 sound, dB re the sound at 1 m: direct, floor and bend combined.
    double CornerLevelDb( const DirectPath& d, Vec3 l, Vec3 s )
    {
        const DistanceSettings ds;
        const Vec3 ls = s - l;
        const float dg = DistanceGain( UnitsToMetres( std::sqrt( Dot( ls, ls ) ) ), 75, ds );
        float extra = 0.0f;
        if ( d.bent && d.bendLength > 0.0f && dg > 1e-6f ) extra = std::min( 1.0f, DistanceGain( UnitsToMetres( d.bendLength ), 75, ds ) / dg );
        const float t = d.transmission[ 1 ], b = d.bent ? d.bend[ 1 ] * extra : 0.0f;
        const float blocked = std::min( 1.0f, std::sqrt( t * t + b * b ) );
        return 20.0 * std::log10( std::max( 1e-9, double( dg * ( d.occlusion + ( 1.0f - d.occlusion ) * blocked ) ) ) );
    }

    struct CornerWalk
    {
        int passes = 0, failures = 0;
        double worstStep = 0.0, worstAt = 0.0;
        double corePercent = 0.0;                 // search and re-check time per second of walking, % of one core
        std::vector<double> searchUs, recheckUs;   // per sound: a fresh search, a re-check of the held corner
    };

    CornerWalk WalkCorners( const CornerScene& c, int cornerSearch )
    {
        OcclusionSettings os;
        const float floorBending[ 3 ] = { 0.07f, 0.03f, 0.01f };   // cl_map.lua FLOOR_BENDING
        std::copy( floorBending, floorBending + 3, os.floor );
        os.cornerSearch = cornerSearch;
        OcclusionSettings plainSettings = os;
        plainSettings.bending = false;
        Occlusion occ( 1 ), plain( 1 );   // plain: the same without the corner search, to time the search alone
        occ.SetSettings( os );
        plain.SetSettings( plainSettings );
        occ.SetWorld( c.scene.world, c.scene.materials );
        plain.SetWorld( c.scene.world, c.scene.materials );
        if ( c.prop )
        {
            occ.SetHullObject( 1, BoxHull( c.propLo, c.propHi ), 0, geo::Transform{} );
            plain.SetHullObject( 1, BoxHull( c.propLo, c.propHi ), 0, geo::Transform{} );
        }
        CornerWalk w;
        Occlusion::BendHold hold;
        const float step = 250.0f * 0.025f;   // 250 u/s, a worker pass every 25 ms
        const float total = CornerPathLength( c.path );
        double prev = 0.0;
        bool havePrev = false;
        using Clock = std::chrono::steady_clock;
        auto us = []( Clock::duration d ) { return std::chrono::duration<double, std::micro>( d ).count(); };
        int pass = 0;
        bool searched = false;
        double busyUs = 0.0;
        for ( float arc = 0.0f; arc <= total; arc += step, pass++ )
        {
            const Vec3 l = CornerPathAt( c.path, arc );
            const bool searches = !searched || pass % ( hold.has ? 16 : 4 ) == 0;
            const auto t0 = Clock::now();
            const DirectPath d = occ.ComputeHold( l, c.source, hold, searches );
            const auto t1 = Clock::now();
            searched = d.occlusion < 1.0f;   // the worker forgets a sound while it is in sight
            if ( d.occlusion < 1.0f )
            {
                ( void )plain.Compute( l, c.source );
                const double cost = std::max( 0.0, us( t1 - t0 ) - us( Clock::now() - t1 ) );
                ( searches ? w.searchUs : w.recheckUs ).push_back( cost );
                busyUs += cost;
            }
            w.passes++;
            if ( d.occlusion < 0.01f && !d.bent ) w.failures++;
            if ( pass % 2 == 0 )   // every 50 ms
            {
                const double level = CornerLevelDb( d, l, c.source );
                if ( havePrev && std::fabs( level - prev ) > std::fabs( w.worstStep ) ) { w.worstStep = level - prev; w.worstAt = arc; }
                prev = level;
                havePrev = true;
            }
        }
        w.corePercent = 100.0 * busyUs / ( double( w.passes ) * 25000.0 );
        return w;
    }

    void TestCornerSearch()
    {
        std::puts( "the corner search on map-like scenes (round 11: hold, brush edges, chains)" );
        const auto scenes = CornerScenes();
        auto median = []( std::vector<double> v ) { if ( v.empty() ) return 0.0; std::sort( v.begin(), v.end() ); return v[ v.size() / 2 ]; };
        auto worst = []( const std::vector<double>& v ) { return v.empty() ? 0.0 : *std::max_element( v.begin(), v.end() ); };
        for ( int mode = 0; mode < 2; mode++ )
        {
            const char* modeName = mode ? "thorough" : "normal";
            std::vector<double> allSearch, allRecheck;
            double worstCore = 0.0;
            for ( const auto& c : scenes )
            {
                const CornerWalk w = WalkCorners( *c, mode );
                allSearch.insert( allSearch.end(), w.searchUs.begin(), w.searchUs.end() );
                allRecheck.insert( allRecheck.end(), w.recheckUs.begin(), w.recheckUs.end() );
                worstCore = std::max( worstCore, w.corePercent );
                std::printf( "    %-48s %-8s: %d of %d passes on the floor, worst step %+.1f dB per 50 ms at %.0f u; search %.0f us typical, %.0f worst; re-check %.0f us; %.2f %% of a core\n",
                    c->name.c_str(), modeName, w.failures, w.passes, w.worstStep, w.worstAt, median( w.searchUs ), worst( w.searchUs ), median( w.recheckUs ), w.corePercent );
                Check( w.failures == 0, Fmt( "%s (%s): the way round is never lost (%d of %d passes on the floor)", c->name.c_str(), modeName, w.failures, w.passes ) );
                Check( std::fabs( w.worstStep ) <= 3.0, Fmt( "%s (%s): walking at 250 u/s, no step over 3 dB per 50 ms (worst %+.1f dB)", c->name.c_str(), modeName, w.worstStep ) );
            }
            std::printf( "    %s, all scenes: a fresh search %.0f us typical, %.0f us worst (fan included); a re-check %.0f us typical, %.0f us worst; up to %.2f %% of a core per sound behind a corner\n",
                modeName, median( allSearch ), worst( allSearch ), median( allRecheck ), worst( allRecheck ), worstCore );
        }

        // A sound whose origin sits in the floor (an NPC on a displacement) still bends round the
        // corner: the search starts from the point moved out of the solid.
        {
            const CornerScene& L = *scenes[ 0 ];
            OcclusionSettings os;
            Occlusion occ( 1 );
            occ.SetSettings( os );
            occ.SetWorld( L.scene.world, L.scene.materials );
            const Vec3 listener{ 652, 600, 64 };
            const DirectPath above = occ.Compute( listener, { 150, 48, 40 } );
            for ( float z : { 0.0f, -1.0f, -8.0f } )
            {
                const DirectPath d = occ.Compute( listener, { 150, 48, z } );
                const double diff = 20.0 * std::log10( std::max( 1e-9f, d.bend[ 1 ] ) / std::max( 1e-9f, above.bend[ 1 ] ) );
                Check( d.bent && std::fabs( diff ) < 3.0, Fmt( "a sound %.0f u into the floor bends round the corner like one above it (bent %s, %+.1f dB)", -z, d.bent ? "yes" : "no", diff ) );
            }
        }
    }
}

#include "bake_process_tests.h"   // round 12, stages C and D (bake process, files, estimates)
#include "acoustics_tests.h"       // round 12, stage B (ray reverb, ducts)
#include "handover_tests.h"        // round 13 (the game thread when a bake or a file becomes the map in use)
#include "ultra_tests.h"           // round 13 (Ultra: adaptive cube sizes)
#include "walk_tests.h"            // beta9 (walks through doorways, as heard)
#include "early_tests.h"           // beta10 (the first bounce off the walls)
#include "wall_tests.h"            // beta13 (walls and floors that carry sound)
#include "object_tests.h"          // beta10 (cars, props and contraptions)
#include "answer_tests.h"
#include "review_tests.h"
#include "far_tests.h"             // beta15 (how loud far sounds are, and what the room takes of them)
#include "block_tests.h"           // beta15 (walls that block like real ones, steps on the floor above)
#include "corner_tests.h"          // beta15 (buildings and hills out in the open)

void AskForFullSpeed();   // full_speed.cpp

int main( int argc, char** argv )
{
    AskForFullSpeed();
    if ( argc > 2 && std::string( argv[ 1 ] ) == "format" ) return bakeprocess::FormatMode( argv[ 2 ], argc > 3 ? float( std::atof( argv[ 3 ] ) ) : 24.0f );
    if ( argc > 2 && std::string( argv[ 1 ] ) == "frametime" ) return bakeprocess::FrameTimeMode( argv[ 2 ], argc > 3 ? float( std::atof( argv[ 3 ] ) ) : 24.0f, argc > 4 ? std::atoi( argv[ 4 ] ) : 4 );
    if ( argc > 2 && std::string( argv[ 1 ] ) == "handover" ) return handover::HandoverMode( argv[ 2 ], argc > 3 ? float( std::atof( argv[ 3 ] ) ) : 16.0f, argc > 4 ? std::atoi( argv[ 4 ] ) : 2000 );
    if ( argc > 2 && std::string( argv[ 1 ] ) == "walls" ) return walltests::WallMapMode( argv[ 2 ], argc > 3 ? float( std::atof( argv[ 3 ] ) ) : 32.0f );
    if ( argc > 2 && std::string( argv[ 1 ] ) == "answers" ) return answertests::MapMode( argv[ 2 ], argc > 3 ? float( std::atof( argv[ 3 ] ) ) : 32.0f );
    if ( argc > 2 && std::string( argv[ 1 ] ) == "outside" ) return cornertests::MapMode( argv[ 2 ], argc > 3 ? float( std::atof( argv[ 3 ] ) ) : 32.0f );
    if ( argc > 2 && std::string( argv[ 1 ] ) == "round" ) return walltests::RoundMapMode( argv[ 2 ], argc > 3 ? float( std::atof( argv[ 3 ] ) ) : 32.0f );
    if ( argc > 1 && std::string( argv[ 1 ] ) == "contention" ) return handover::ContentionMode( argc > 2 ? std::atof( argv[ 2 ] ) : 10.0 );
    // "handover": only the hand-over test (round 13).
    if ( argc == 2 && std::string( argv[ 1 ] ) == "handover" )
    {
        handover::TestHandover();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    if ( argc > 2 && std::string( argv[ 1 ] ) == "map" ) return BakeMapFile( argv[ 2 ], argc > 3 ? float( std::atof( argv[ 3 ] ) ) : 24.0f );
    if ( argc > 3 && std::string( argv[ 1 ] ) == "ultra" ) return ultra::UltraMapMode( argv[ 2 ], argv[ 3 ], argc > 4 && std::string( argv[ 4 ] ) == "list" );
    // "ultra": only the Ultra test (round 13).
    if ( argc == 2 && std::string( argv[ 1 ] ) == "ultra" )
    {
        ultra::TestUltraField();
        ultra::TestBigMapZones();
        ultra::TestUltraSeams();
        ultra::TestUltraFile();
        ultra::TestUltraSizes();
        ultra::TestUltraZoneMask();
        ultra::TestUltraGround();
        ultra::TestUltraVent();
        ultra::TestUltraTerrain();
        ultra::TestUltraWideBounds();
        ultra::TestUltraEstimateRates();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    if ( argc > 2 && std::string( argv[ 1 ] ) == "life" ) return Lifecycle( argv[ 2 ], argc > 3 ? std::atoi( argv[ 3 ] ) : 4, argc > 4 ? float( std::atof( argv[ 4 ] ) ) : 20.0f );
    // "corners": only the corner search (round 11, stage 2).
    if ( argc > 1 && std::string( argv[ 1 ] ) == "corners" )
    {
        TestCornerSearch();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "bake": only the bake tests (scenes, doors, big doors, skybox, ladder, file checks).
    if ( argc > 1 && std::string( argv[ 1 ] ) == "bake" )
    {
        TestTwoRooms();
        TestCorridors();
        TestHallwaySpace();
        TestBakeScenes();
        TestDoorLinking();
        TestDoorGiveAway();
        TestDoorsInOneRoom();
        TestDoorRow();
        TestClosedDoorways();
        TestThinWalls();
        TestPackedLumps();
        TestTeleports();
        TestBigDoors();
        TestSkybox();
        TestBakeLadder();
        TestRooms12();
        TestRegionAtNearest();
        TestBakeFileChecks();
        bakeprocess::TestFileFormat();
        bakeprocess::TestRecomputeAcoustics();
        bakeprocess::TestBakerProcess();
        bakeprocess::TestEstimate();
        r12acoustics::TestRayReverb();
        r12acoustics::TestDuctWays();
        ultra::TestUltraField();
        ultra::TestBigMapZones();
        ultra::TestUltraSeams();
        ultra::TestUltraFile();
        ultra::TestUltraSizes();
        ultra::TestUltraZoneMask();
        ultra::TestUltraGround();
        ultra::TestUltraVent();
        ultra::TestUltraTerrain();
        ultra::TestUltraWideBounds();
        ultra::TestUltraEstimateRates();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "rooms": only the round 12 room tests (roof cover, wide openings, areaportals, vents, layers, seeds).
    if ( argc > 1 && std::string( argv[ 1 ] ) == "rooms" )
    {
        TestHouse();
        TestHallAndReverb();
        TestBakeLadder();
        TestRooms12();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "directions": only the one-direction-per-sound tests (round 11, stage 4).
    if ( argc > 1 && std::string( argv[ 1 ] ) == "directions" )
    {
        TestDirections();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "walk": the walks through doorways, every step printed.
    if ( argc > 1 && std::string( argv[ 1 ] ) == "walk" )
    {
        walks::TestDoorwayWalk( true );
        walks::TestGiveWay();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "objects": only cars, props and contraptions that block sound.
    if ( argc > 1 && std::string( argv[ 1 ] ) == "objects" )
    {
        objecttests::TestObjects();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed ? 1 : 0;
    }
    // "early": only the first bounces off the walls.
    if ( argc > 1 && std::string( argv[ 1 ] ) == "early" )
    {
        earlytests::TestSurfaces();
        earlytests::TestEarlyInEngine();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "walls": only walls and floors that carry sound.
    if ( argc > 1 && std::string( argv[ 1 ] ) == "walls" )
    {
        walltests::TestLook();
        walltests::TestLookFurther();
        walltests::TestOnTheFloor();
        walltests::TestWallsInEngine();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "answers": only the rooms next to yours that answer a sound in yours (beta15).
    if ( argc > 1 && std::string( argv[ 1 ] ) == "answers" )
    {
        answertests::All();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "review": only the checks from the review of beta13.
    if ( argc > 1 && std::string( argv[ 1 ] ) == "review" )
    {
        reviewtests::All();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "outside": only buildings, trees and roofs out in the open.
    if ( argc > 1 && std::string( argv[ 1 ] ) == "outside" )
    {
        cornertests::All();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "blocks": only what walls take from quiet and loud sounds, and steps on the floor above.
    if ( argc > 1 && std::string( argv[ 1 ] ) == "blocks" )
    {
        blocktests::All();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "farther": only how loud far sounds are and what the room takes of them.
    if ( argc > 1 && std::string( argv[ 1 ] ) == "farther" )
    {
        fartests::RunFarTests();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // "engine": only the engine test (quicker while working on it).
    if ( argc > 1 && std::string( argv[ 1 ] ) == "engine" )
    {
        TestEngine();
        TestDirections();
        TestDeafness();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    // Everything; "part <k> <of>" runs every of-th test from the k-th on (0 first), so that several
    // copies of this program share the work. No test needs another one to have run, but those that hold
    // a time to a tight limit want the PC to themselves: the parts leave them out, "alone" runs them.
    struct Test { const char* name; void ( *run )(); bool alone = false; };
    static const Test kTests[] = {
        { "TestTwoRooms", [] { TestTwoRooms(); } },
        { "TestCorridors", [] { TestCorridors(); } },
        { "TestHallAndReverb", [] { TestHallAndReverb(); } },
        { "TestOutdoors", [] { TestOutdoors(); } },
        { "TestHouse", [] { TestHouse(); } },
        { "TestCornerLoudness", [] { TestCornerLoudness(); } },
        { "TestCornerSearch", [] { TestCornerSearch(); } },
        { "TestDoorway", [] { TestDoorway(); } },
        { "TestHallwaySpace", [] { TestHallwaySpace(); } },
        { "TestBakeScenes", [] { TestBakeScenes(); } },
        { "TestDoorLinking", [] { TestDoorLinking(); } },
        { "TestDoorGiveAway", [] { TestDoorGiveAway(); } },
        { "TestDoorsInOneRoom", [] { TestDoorsInOneRoom(); } },
        { "TestDoorRow", [] { TestDoorRow(); } },
        { "TestClosedDoorways", [] { TestClosedDoorways(); } },
        { "TestThinWalls", [] { TestThinWalls(); } },
        { "TestPackedLumps", [] { TestPackedLumps(); } },
        { "TestTeleports", [] { TestTeleports(); } },
        { "TestBigDoors", [] { TestBigDoors(); } },
        { "TestSkybox", [] { TestSkybox(); } },
        { "TestBakeLadder", [] { TestBakeLadder(); } },
        { "TestRooms12", [] { TestRooms12(); } },
        { "TestRegionAtNearest", [] { TestRegionAtNearest(); } },
        { "TestBakeFileChecks", [] { TestBakeFileChecks(); } },
        { "TestFileFormat", [] { bakeprocess::TestFileFormat(); } },
        { "TestRecomputeAcoustics", [] { bakeprocess::TestRecomputeAcoustics(); } },
        { "TestBakerProcess", [] { bakeprocess::TestBakerProcess(); } },
        { "TestEstimate", [] { bakeprocess::TestEstimate(); } },
        { "TestRayReverb", [] { r12acoustics::TestRayReverb(); } },
        { "TestDuctWays", [] { r12acoustics::TestDuctWays(); } },
        { "TestUltraField", [] { ultra::TestUltraField(); } },
        { "TestBigMapZones", [] { ultra::TestBigMapZones(); } },
        { "TestUltraSeams", [] { ultra::TestUltraSeams(); } },
        { "TestUltraFile", [] { ultra::TestUltraFile(); } },
        { "TestUltraSizes", [] { ultra::TestUltraSizes(); } },
        { "TestUltraZoneMask", [] { ultra::TestUltraZoneMask(); } },
        { "TestUltraGround", [] { ultra::TestUltraGround(); } },
        { "TestUltraVent", [] { ultra::TestUltraVent(); } },
        { "TestUltraTerrain", [] { ultra::TestUltraTerrain(); } },
        { "TestUltraWideBounds", [] { ultra::TestUltraWideBounds(); } },
        { "TestUltraEstimateRates", [] { ultra::TestUltraEstimateRates(); } },
        { "TestHandover", [] { handover::TestHandover(); } },
        { "TestRoomReverb", [] { TestRoomReverb(); } },
        { "TestEngine", [] { TestEngine(); } },
        { "TestDirections", [] { TestDirections(); } },
        { "TestDoorwayWalk", [] { walks::TestDoorwayWalk(); } },
        { "TestGiveWay", [] { walks::TestGiveWay(); } },
        { "TestObjects", [] { objecttests::TestObjects(); } },
        { "TestSurfaces", [] { earlytests::TestSurfaces(); } },
        { "TestEarlyInEngine", [] { earlytests::TestEarlyInEngine(); }, true },
        { "TestLook", [] { walltests::TestLook(); } },
        { "TestLookFurther", [] { walltests::TestLookFurther(); } },
        { "TestOnTheFloor", [] { walltests::TestOnTheFloor(); } },
        { "TestWallsInEngine", [] { walltests::TestWallsInEngine(); } },
        { "Review", [] { reviewtests::All(); } },
        { "Answers", [] { answertests::All(); } },
        { "GunPointsAway", [] { fartests::TestGunPointsAway(); } },
        { "SteadyRoundCorners", [] { cornertests::TestSteadyRoundCorners(); } },
        { "Buildings", [] { cornertests::TestBehindBuildings(); cornertests::TestTreesAndCars(); cornertests::TestThroughTheDoor(); } },
        { "OnTheShelter", [] { cornertests::TestOnTheShelter(); } },
        { "ThinThings", [] { cornertests::TestThinThingsTogether(); cornertests::TestNoWayRound(); cornertests::TestJointInTheOpen(); } },
        { "RealWalls", [] { blocktests::TestRealWalls(); blocktests::TestStepsUpstairs(); } },
        { "NextDoor", [] { blocktests::TestNextDoorInEngine(); } },
        { "FarGuns", [] { fartests::TestFarGuns(); fartests::TestShare(); } },
        { "InTheOpen", [] { fartests::TestInTheOpen(); } },
        { "HallTakesItsShare", [] { fartests::TestHallTakesItsShare(); } },
        { "WalkOut", [] { fartests::TestWalkOut(); } },
        { "TestDeafness", [] { TestDeafness(); } },
        { "TestTown", [] { TestTown(); } },
    };
    const bool part = argc > 3 && std::string( argv[ 1 ] ) == "part";
    const bool alone = argc > 1 && std::string( argv[ 1 ] ) == "alone";
    const int of = part ? std::max( 1, std::atoi( argv[ 3 ] ) ) : 1;
    const int first = part ? std::clamp( std::atoi( argv[ 2 ] ), 0, of - 1 ) : 0;
    for ( int i = first; i < int( std::size( kTests ) ); i += of )
    {
        if ( ( part && kTests[ i ].alone ) || ( alone && !kTests[ i ].alone ) ) continue;
        const auto start = std::chrono::steady_clock::now();
        kTests[ i ].run();
        std::printf( "  (%s: %.1f s)\n", kTests[ i ].name, std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count() );
    }
    std::printf( "%d checks, %d failed\n", g_checks, g_failed );
    return g_failed == 0 ? 0 : 1;
}
