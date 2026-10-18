// Offline tests for the sound map bake (PBS 2, milestone 1): synthetic maps with known rooms,
// doors and corridors. Run: pbs_soundmap_tests.exe

#include "engine/coords.h"
#include "geometry/world.h"
#include "soundmap/bake.h"
#include "soundmap/propagation.h"
#include "engine/room_reverb.h"
#include "engine/engine.h"
#include "engine/sound_bank.h"
#include "geometry/bsp.h"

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
        const double eyring = 0.161 * v / ( -area * std::log( 1 - 0.2 ) + 4 * 0.0011 * v );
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
        for ( const Region& r : m.regions ) if ( r.maxs.x < 620 && r.mins.x > -20 && r.maxs.y < 520 && r.mins.y > -20 && r.maxs.z < 230 ) indoor++;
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
        Check( drop >= 0.5 && drop <= 8.0, Fmt( "20 m round one corner of a concrete hallway is %.1f dB quieter than in sight (almost as loud)", drop ) );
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
        }

        rig.engine.SetSoundMap( nullptr );
        rig.Render( 0.1f );
        Check( !rig.engine.Stats().soundMap, "and without a sound map it plays on as before" );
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

int main( int argc, char** argv )
{
    if ( argc > 2 && std::string( argv[ 1 ] ) == "map" ) return BakeMapFile( argv[ 2 ], argc > 3 ? float( std::atof( argv[ 3 ] ) ) : 24.0f );
    if ( argc > 2 && std::string( argv[ 1 ] ) == "life" ) return Lifecycle( argv[ 2 ], argc > 3 ? std::atoi( argv[ 3 ] ) : 4, argc > 4 ? float( std::atof( argv[ 4 ] ) ) : 20.0f );
    // "engine": only the engine test (quicker while working on it).
    if ( argc > 1 && std::string( argv[ 1 ] ) == "engine" )
    {
        TestEngine();
        TestDeafness();
        std::printf( "%d checks, %d failed\n", g_checks, g_failed );
        return g_failed == 0 ? 0 : 1;
    }
    TestTwoRooms();
    TestCorridors();
    TestHallAndReverb();
    TestOutdoors();
    TestHouse();
    TestCornerLoudness();
    TestDoorway();
    TestRoomReverb();
    TestEngine();
    TestDeafness();
    TestTown();
    std::printf( "%d checks, %d failed\n", g_checks, g_failed );
    return g_failed == 0 ? 0 : 1;
}
