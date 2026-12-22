#pragma once

// Round 13: Ultra, adaptive cube sizes (soundmap/adaptive.h; reports/raw/r13/ultra_design.md).
//  - A building in a big open field: two rooms with a door between them, a front door into a walled
//    yard whose gate opens onto the field, and a sealed room reached only through a 24-unit vent.
//    Ultra against a uniform bake at its fine size: the same rooms, doorways, vent and doors linked,
//    the field baked coarse, the yard no more rooms than the uniform bake's, its gate a doorway.
//  - The estimate: zone air counted, Ultra's air and cube sizes predicted.
//  - A pocket only the coarse cubes reach (a sealed box whose thin walls they don't see): left out.
//  - A field with no roof anywhere: Ultra is the coarse bake alone. A giant covered part: it stays
//    coarse and the building keeps its fine cubes.
//  - Seams (TestUltraSeams): a courtyard, its walls and a gate across zone borders: no fake rooms, no
//    leaks, the gate split by the margin linked whole; RegionAt, doors and sound across the seams.
//  - The file (TestUltraFile): packs and unpacks to the same answers everywhere; a damaged coarse
//    level, or a crafted grid size that would wrap, is refused (never thrown).
//  - The sizes (TestUltraSizes): the open air at Accurate's cube size for the map, the zones a whole
//    part of it; the estimate predicts both.
//  - The zone masks (TestUltraZoneMask): sparse, the same sets as a plain array (round 14).
//  - RegionAt just above the ground in the open air (TestUltraGround), and a vent that runs on past a
//    zone's border (TestUltraVent) (review 2026-11-23).
//  - Terrain over a ground brush (TestUltraTerrain): the gap under it is no roofed wing (toska).
//  - The estimate's constants (TestUltraEstimateRates): cl_soundmap.lua's copies are bake_process.h's (round 14).
// Map mode (real maps, offline; doors: the map's brush doors in their Hammer pose):
//   pbs_soundmap_tests ultra <bsp> memory (each level in pbs_baker.exe: the memory shown before against its peak)
//   pbs_soundmap_tests ultra <bsp> <fast|normal|accurate|preview|ultra|ultra@N|doors|doors12|estimate> [list] (doors: Accurate and Ultra,
//   the doors only one links; doors12: Accurate and a uniform 12-unit bake; estimate: the estimate job's count and Ultra's sizes
//   and air predicted from it; ultra@N: Ultra with N as Accurate's size asked; list: the rooms without a doorway too)
// Included by soundmap_tests.cpp, which provides Check, Fmt, Scene, SkyYard, Hear and PortalBetween.

#include "soundmap/adaptive.h"
#include "soundmap/bake_process.h"
#include "soundmap/door_split.h"

#include <cstdlib>
#include <cstring>
#include <random>

namespace ultra
{
    struct Field
    {
        Scene s;
        std::vector<Door> doors;
        std::vector<Vec3> seeds, people;
        Vec3 inA{ 200, 200, 64 }, inB{ 600, 200, 64 }, inC{ 1144, 200, 64 };
        Vec3 yardNear{ -30, 60, 64 }, yardFar{ -124, 340, 64 };
        Vec3 field{ -1100, 200, 64 }, fieldFar{ 1200, 1200, 64 };
    };

    // The field: x, y -half..half, sky walls and a sky ceiling at 1500. Building A|B x 0..800,
    // y 0..400, z 0..176 (walls 16), its west facade up to the sky; room C x 944..1344 with a 24-unit
    // square duct from B (x 816..928, y 188..212, z 76..100); the yard x -136..-16 walled up to the
    // sky, gate y 160..240 in its west wall. Doors: 1 front (B's west wall), 2 A|B, 3 the gate.
    // canopy: a roof on no walls over much of the field's south half (x -1400..1400, y -1400..-200, at
    // 400): 1.3e9 cubic units of covered air, a giant part for the smallest budget (1 M cubes).
    // extra: more solids, added before the scene is finished.
    void MakeField( Field& f, float half, bool building = true, bool canopy = false, const std::function<void( Scene& )>& extra = nullptr )
    {
        Scene& s = f.s;
        SkyYard( s, half, 1500 );
        if ( building )
        {
            const float top = 1500;
            s.Add( { -16, -16, 176 }, { 816, 416, 192 } );                            // roof
            s.Add( { -16, -16, 0 }, { 816, 0, 176 } );                                // south
            s.Add( { -16, 400, 0 }, { 816, 416, 176 } );                              // north
            s.Add( { 800, -16, 0 }, { 816, 188, 176 } );                              // east, round the duct
            s.Add( { 800, 212, 0 }, { 816, 416, 176 } );
            s.Add( { 800, 188, 0 }, { 816, 212, 76 } );
            s.Add( { 800, 188, 100 }, { 816, 212, 176 } );
            s.Add( { -16, -32, 0 }, { 0, 172, top } );                                // west facade, front door y 172..228, z 0..104
            s.Add( { -16, 228, 0 }, { 0, 432, top } );
            s.Add( { -16, 172, 104 }, { 0, 228, top } );
            s.Add( { 392, 0, 0 }, { 408, 176, 176 } );                                // A|B, doorway y 176..224, z 0..96
            s.Add( { 392, 224, 0 }, { 408, 400, 176 } );
            s.Add( { 392, 176, 96 }, { 408, 224, 176 } );
            // Room C, sealed but for the duct.
            s.Add( { 928, -16, 176 }, { 1360, 416, 192 } );
            s.Add( { 928, -16, 0 }, { 1360, 0, 176 } );
            s.Add( { 928, 400, 0 }, { 1360, 416, 176 } );
            s.Add( { 1344, 0, 0 }, { 1360, 400, 176 } );
            s.Add( { 928, 0, 0 }, { 944, 188, 176 } );
            s.Add( { 928, 212, 0 }, { 944, 400, 176 } );
            s.Add( { 928, 188, 0 }, { 944, 212, 76 } );
            s.Add( { 928, 188, 100 }, { 944, 212, 176 } );
            // The duct.
            s.Add( { 816, 172, 60 }, { 928, 228, 76 } );
            s.Add( { 816, 172, 100 }, { 928, 228, 116 } );
            s.Add( { 816, 172, 76 }, { 928, 188, 100 } );
            s.Add( { 816, 212, 76 }, { 928, 228, 100 } );
            // The yard, walled up to the sky; its gate y 160..240, z 0..112.
            s.Add( { -152, -32, 0 }, { -16, -16, top } );
            s.Add( { -152, 416, 0 }, { -16, 432, top } );
            s.Add( { -152, -32, 0 }, { -136, 160, top } );
            s.Add( { -152, 240, 0 }, { -136, 432, top } );
            s.Add( { -152, 160, 112 }, { -136, 240, top } );
            auto door = [ & ]( int id, Vec3 lo, Vec3 hi ) { Door d; d.entIndex = id; d.classname = "func_door"; d.mins = lo; d.maxs = hi; f.doors.push_back( d ); };
            door( 1, { -12, 172, 0 }, { -4, 228, 104 } );
            door( 2, { 396, 176, 0 }, { 404, 224, 96 } );
            door( 3, { -148, 160, 0 }, { -140, 240, 112 } );
            f.seeds = { f.inA, f.yardNear };
        }
        if ( canopy ) s.Add( { -1400, -1400, 400 }, { 1400, -200, 416 } );
        if ( extra ) extra( s );
        f.people = { f.field };
        s.Finish();
    }

    bool BakeField( Field& f, SoundMap& m, BakeSettings set, int rays, std::string& error )
    {
        BakeInput in;
        in.world = f.s.world.get();
        in.materials = f.s.materials;
        in.seeds = f.seeds;
        in.seeds.push_back( f.field );
        in.people = f.people;
        in.doors = f.doors;
        in.settings = set;
        in.reverbRays = rays;
        return soundmap::Bake( in, m, error );
    }

    // The portal a door (by its map ID) is linked to, or null.
    const Portal* DoorPortal( const SoundMap& m, int id )
    {
        for ( const Portal& p : m.portals )
            for ( int d : p.doors )
                if ( d >= 0 && size_t( d ) < m.doors.size() && m.doors[ size_t( d ) ].entIndex == id ) return &p;
        return nullptr;
    }

    bool Reaches( const SoundMap& m, int a, int b )
    {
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

    int Sealed( const SoundMap& m )
    {
        int n = 0;
        for ( const Region& r : m.regions ) n += r.portals.empty() ? 1 : 0;
        return m.regions.size() > 1 ? n : 0;
    }

    void TestUltraField()
    {
        std::puts( "Ultra: adaptive cube sizes (round 13): a building with a vent and doors in an open field" );
        const float half = 1500.0f;
        Field uf, af;
        MakeField( uf, half );
        MakeField( af, half );
        std::string error;

        // Ultra: the open air is 9.2 M cube-units of 1,024 high air, baked as Accurate would with 36-unit
        // cubes asked (accurateVoxel; the default 16 is TestUltraSizes'), the zones at 12. The smallest
        // budget (1 M cubes: the bake takes no less).
        BakeSettings ultra;
        ultra.adaptive = true;
        ultra.voxel = 12.0f;
        ultra.accurateVoxel = 36.0f;
        ultra.maxAirVoxels = 400000;
        SoundMap a;
        const auto t0 = std::chrono::steady_clock::now();
        const bool okA = BakeField( af, a, ultra, 0, error );
        const double secondsA = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        Check( okA, Fmt( "Ultra bakes the field (%s)", error.c_str() ) );
        if ( !okA ) return;
        const float fineSize = a.voxel, coarseSize = a.coarseScale > 0 ? a.voxel * float( a.coarseScale ) : 0.0f;

        // The uniform bake at Ultra's fine size, for comparison.
        BakeSettings uniform;
        uniform.voxel = fineSize;
        uniform.maxVoxel = fineSize;
        uniform.maxAirVoxels = 20000000;
        SoundMap u;
        const auto t1 = std::chrono::steady_clock::now();
        const bool okU = BakeField( uf, u, uniform, 0, error );
        const double secondsU = std::chrono::duration<double>( std::chrono::steady_clock::now() - t1 ).count();
        Check( okU, Fmt( "the uniform %.0f-unit bake of the field (%s)", fineSize, error.c_str() ) );
        if ( !okU ) return;
        std::printf( "    Ultra: %.0f-unit cubes in the zones, %.0f outside; air %llu (zones %llu, open air %llu), %zu rooms, %zu portals, %.2f s, grid %.1f MB\n",
            fineSize, coarseSize, (unsigned long long)a.stats.airVoxels, (unsigned long long)a.stats.fineAirVoxels, (unsigned long long)a.stats.coarseAirVoxels,
            a.regions.size(), a.portals.size(), secondsA, double( a.MemoryBytes() ) / 1e6 );
        std::printf( "    uniform %.0f: air %llu, %zu rooms, %zu portals, %.2f s, grid %.1f MB\n", fineSize, (unsigned long long)u.stats.airVoxels, u.regions.size(), u.portals.size(),
            secondsU, double( u.MemoryBytes() ) / 1e6 );
        Check( fineSize <= 12.0f && coarseSize >= 36.0f, Fmt( "fine cubes in the zones (%.0f), coarse outside (%.0f)", fineSize, coarseSize ) );
        Check( a.stats.airVoxels * 3 < u.stats.airVoxels, Fmt( "the field stays coarse: Ultra baked %llu cubes, the uniform bake %llu", (unsigned long long)a.stats.airVoxels, (unsigned long long)u.stats.airVoxels ) );
        Check( a.MemoryBytes() * 2 < u.MemoryBytes(), Fmt( "and holds a smaller grid (%.2f MB against %.2f MB)", double( a.MemoryBytes() ) / 1e6, double( u.MemoryBytes() ) / 1e6 ) );

        int yardRooms[ 2 ] = { 0, 0 };
        for ( const SoundMap* m : { &u, &a } )
        {
            const char* name = m == &a ? "Ultra" : "uniform";
            const int A = m->RegionAt( af.inA ), B = m->RegionAt( af.inB ), Cr = m->RegionAt( af.inC ), Y = m->RegionAt( af.yardNear ), Y2 = m->RegionAt( af.yardFar ), F = m->RegionAt( af.field ),
                      F2 = m->RegionAt( af.fieldFar );
            std::printf( "    %s: A %d, B %d, C %d, yard %d / %d, field %d / %d; %d sealed rooms\n", name, A, B, Cr, Y, Y2, F, F2, Sealed( *m ) );
            Check( A >= 0 && B >= 0 && Cr >= 0 && A != B && B != Cr && A != Cr, Fmt( "%s: rooms A, B and the vent's room C are three rooms", name ) );
            Check( Reaches( *m, B, Cr ), Fmt( "%s: the 24-unit vent joins B to C", name ) );
            // The uniform bake cuts the narrow yard in two (by the front door, by the gate); Ultra keeps
            // it one room or cuts it the same way, never more.
            Check( Y >= 0 && Y2 >= 0 && Y != F && Y2 != F && Y != A && Y2 != A && Reaches( *m, Y, Y2 ), Fmt( "%s: the yard is its own (not the field's or A's) and whole", name ) );
            yardRooms[ m == &a ? 1 : 0 ] = Y == Y2 ? 1 : 2;
            Check( F >= 0 && F == F2, Fmt( "%s: the field is one room", name ) );
            for ( int id : { 1, 2, 3 } ) Check( DoorPortal( *m, id ) != nullptr, Fmt( "%s: door %d is linked to a doorway", name, id ) );
            auto yard = [ & ]( int r ) { return r == Y || r == Y2; };
            if ( const Portal* gate = DoorPortal( *m, 3 ) )
                Check( ( yard( gate->a ) && gate->b == F ) || ( gate->a == F && yard( gate->b ) ), Fmt( "%s: the gate's doorway is between the yard and the field", name ) );
            if ( const Portal* front = DoorPortal( *m, 1 ) )
                Check( ( yard( front->a ) && front->b == A ) || ( front->a == A && yard( front->b ) ), Fmt( "%s: the front door's doorway is between A and the yard", name ) );
            // Shutting the gate: the field hears A through two doors, then through one shut.
            if ( const Portal* gate = DoorPortal( *m, 3 ) )
            {
                Propagator open( *m ), shut( *m );
                for ( int k : gate->doors ) shut.SetDoorOpen( k, 0.0f );
                const double drop = Hear( *m, af.field, af.yardNear, &open ).total[ 1 ] - Hear( *m, af.field, af.yardNear, &shut ).total[ 1 ];
                Check( drop > 6.0, Fmt( "%s: the shut gate cuts the yard off from the field (%.1f dB)", name, drop ) );
            }
        }
        Check( yardRooms[ 1 ] <= yardRooms[ 0 ], Fmt( "Ultra cuts the yard into no more rooms than the uniform bake (%d against %d)", yardRooms[ 1 ], yardRooms[ 0 ] ) );
        Check( Sealed( a ) <= Sealed( u ), Fmt( "Ultra has no sealed room the uniform bake hasn't (%d against %d)", Sealed( a ), Sealed( u ) ) );
        Check( a.regions.size() <= u.regions.size(), Fmt( "no fake rooms at the seams (%zu rooms against %zu)", a.regions.size(), u.regions.size() ) );

        // The file: packed and unpacked, the same answers at 20,000 points.
        {
            std::vector<uint8_t> packed;
            a.Pack( packed );
            SoundMap b;
            const bool ok = b.Unpack( packed, error );
            Check( ok && b.coarseScale == a.coarseScale && b.regions.size() == a.regions.size() && b.portals.size() == a.portals.size(),
                Fmt( "an Ultra map packs (%.1f KB) and unpacks whole (%s)", double( packed.size() ) / 1024.0, ok ? "ok" : error.c_str() ) );
            {
                // An older PBS knows only layout 1: an Ultra file must say 2 so it is refused, not misread.
                std::vector<uint8_t> pa, pu;
                a.Serialize( pa );
                u.Serialize( pu );
                uint32_t la = 0, lu = 0;
                if ( pa.size() >= 8 ) std::memcpy( &la, pa.data() + 4, 4 );
                if ( pu.size() >= 8 ) std::memcpy( &lu, pu.data() + 4, 4 );
                Check( la == kPayloadLayoutUltra && lu == kPayloadLayout, Fmt( "  an Ultra file is layout %u (older PBS refuses it), a uniform one layout %u", la, lu ) );
            }
            std::mt19937 rng( 13 );
            std::uniform_real_distribution<float> px( -half, half ), pz( -32.0f, 1400.0f );
            int same = 0, air = 0;
            for ( int i = 0; i < 20000; i++ )
            {
                const Vec3 p{ px( rng ), px( rng ), pz( rng ) };
                const int ra = a.RegionAt( p, 0 ), rb = b.RegionAt( p, 0 );
                same += ra == rb ? 1 : 0;
                air += ra >= 0 ? 1 : 0;
            }
            Check( same == 20000, Fmt( "  the unpacked map answers the same at %d of 20,000 points (%d in air)", same, air ) );
            SoundMap copy = a;
            Check( copy.RegionAt( af.inC ) == a.RegionAt( af.inC ) && copy.RegionAt( af.field ) == a.RegionAt( af.field ), "  a copy shares the coarse grid and answers the same" );
        }

        // The estimate: the zones' air counted, Ultra's air predicted from it (as cl_soundmap.lua does).
        {
            BakeInput in;
            in.world = af.s.world.get();
            in.materials = af.s.materials;
            in.seeds = af.seeds;
            in.seeds.push_back( af.field );
            in.people = af.people;
            const AirEstimate e = EstimateAir( in, 16.0f, 0, true );
            const double coarse = AirAt( double( e.airVoxels ), 16.0f, coarseSize ), fine = AirAt( double( e.zoneAirVoxels ), 16.0f, fineSize ) * kZoneFineSlack;
            const double ratio = ( coarse + fine ) / double( std::max<uint64_t>( 1, a.stats.airVoxels ) );
            std::printf( "    estimate: %llu air at 16 (%llu in zones): Ultra %.0f open air + %.0f zones = %.0f; baked %llu + %llu\n", (unsigned long long)e.airVoxels,
                (unsigned long long)e.zoneAirVoxels, coarse, fine, coarse + fine, (unsigned long long)a.stats.coarseAirVoxels, (unsigned long long)a.stats.fineAirVoxels );
            Check( e.zoneAirVoxels > 0 && e.zoneAirVoxels < e.airVoxels / 4, "the estimate counts the zones' air, a small part of the field's" );
            Check( ratio > 0.5 && ratio < 2.0, Fmt( "the estimate's Ultra air is within a factor 2 of the bake's (%.2f)", ratio ) );
            // The sizes as the estimate (cl_soundmap.lua UltraSizes) picks them from the count: the bake's.
            const uint64_t budget = std::max<uint64_t>( 1000000, ultra.maxAirVoxels );
            const float c = OpenAirVoxel( ultra.accurateVoxel, budget, AirAt( double( e.airVoxels ), 16.0f, ultra.accurateVoxel ) );
            const AdaptiveSizes s = PickFineVoxel( c, 12.0f, budget, AirAt( double( e.zoneAirVoxels ), 16.0f, c ) );
            Check( std::fabs( s.fine - fineSize ) < 0.01f && std::fabs( c - coarseSize ) < 0.01f,
                Fmt( "the estimate picks the bake's cube sizes (%.1f/%.1f against %.1f/%.1f)", s.fine, c, fineSize, coarseSize ) );
        }

        // A pocket only the coarse cubes reach: a sealed box in room A whose 4-unit walls lie on the
        // coarse cubes' borders, in their outer eighths, which the bake doesn't count as solid
        // (bake.cpp Rasterize). The coarse air runs through it, the fine pass seeded from that air
        // finds it sealed, and no seed or person is in it: a uniform bake at the fine size never
        // reaches it, so Ultra leaves it out too (adaptive.cpp Stitch; toska had 6 such pockets).
        {
            const float C = coarseSize;
            auto above = [ & ]( float v, float o ) { return o + C * std::ceil( ( v - o ) / C ); };
            const Vec3 lo{ above( 100.0f, a.origin.x ), above( 220.0f, a.origin.y ), above( 24.0f, a.origin.z ) }, hi = lo + Vec3{ 2 * C, 2 * C, 2 * C };
            Field pf;
            MakeField( pf, half, true, false, [ & ]( Scene& s )
            {
                const float t = 2.0f;
                s.Add( { lo.x - t, lo.y - t, lo.z - t }, { lo.x + t, hi.y + t, hi.z + t } );
                s.Add( { hi.x - t, lo.y - t, lo.z - t }, { hi.x + t, hi.y + t, hi.z + t } );
                s.Add( { lo.x - t, lo.y - t, lo.z - t }, { hi.x + t, lo.y + t, hi.z + t } );
                s.Add( { lo.x - t, hi.y - t, lo.z - t }, { hi.x + t, hi.y + t, hi.z + t } );
                s.Add( { lo.x - t, lo.y - t, lo.z - t }, { hi.x + t, hi.y + t, lo.z + t } );
                s.Add( { lo.x - t, lo.y - t, hi.z - t }, { hi.x + t, hi.y + t, hi.z + t } );
            } );
            SoundMap m;
            const bool ok = BakeField( pf, m, ultra, 0, error );
            const Vec3 inside = ( lo + hi ) * 0.5f;
            const int box = ok ? m.RegionAt( inside, 0 ) : -2, A = ok ? m.RegionAt( pf.inA ) : -1;
            std::printf( "    a sealed box with coarse-thin walls in room A (%.0f..%.0f, %.0f..%.0f, %.0f..%.0f): room %d inside it; %zu rooms, %d sealed\n", lo.x, hi.x, lo.y, hi.y, lo.z, hi.z, box,
                m.regions.size(), Sealed( m ) );
            Check( ok && box < 0 && Sealed( m ) == Sealed( a ) && A >= 0 && DoorPortal( m, 1 ) && DoorPortal( m, 2 ),
                Fmt( "a pocket only the coarse cubes reach is left out: no room in it (%d), no sealed room more (%d against %d)", box, Sealed( m ), Sealed( a ) ) );

            // A prop's origin in it is a seed, not a place to be: still left out at this size (6 m3, under
            // kPocketSeedM3). With a person in it, it is a room (a closet, say), sealed or not.
            pf.seeds.push_back( inside );
            SoundMap withProp;
            const bool okP = BakeField( pf, withProp, ultra, 0, error );
            const int boxP = okP ? withProp.RegionAt( inside, 0 ) : -2;
            Check( okP && boxP < 0 && Sealed( withProp ) == Sealed( a ), Fmt( "  ... a prop in it doesn't make it a room (%d, %d sealed against %d)", boxP, Sealed( withProp ), Sealed( a ) ) );
            pf.people.push_back( inside );
            SoundMap withPerson;
            const bool okQ = BakeField( pf, withPerson, ultra, 0, error );
            const int boxQ = okQ ? withPerson.RegionAt( inside, 0 ) : -2;
            Check( okQ && boxQ >= 0, Fmt( "  ... a person in it does (room %d)", boxQ ) );
        }

        // No roof anywhere: the coarse bake alone.
        {
            Field open;
            MakeField( open, half, false );
            SoundMap m;
            const bool ok = BakeField( open, m, ultra, 0, error );
            Check( ok && m.coarseScale == 0 && m.voxel >= 36.0f && m.RegionAt( open.field ) >= 0, Fmt( "a field with no roof: Ultra is its coarse bake (%.0f-unit cubes)", m.voxel ) );
        }

        // A giant covered part (the canopy, as the air under gm_boreas' terrain): with it the zones
        // don't fit at 12, so it stays coarse and the building keeps its 12-unit cubes and its vent.
        {
            Field g;
            MakeField( g, half, true, true );
            SoundMap m;
            const bool ok = BakeField( g, m, ultra, 0, error );
            const Vec3 under{ 0, -800, 64 };
            bool coarseUnder = false;
            if ( ok && m.coarseScale > 0 )
            {
                const int x = int( std::floor( ( under.x - m.origin.x ) / m.voxel ) ), y = int( std::floor( ( under.y - m.origin.y ) / m.voxel ) ), z = int( std::floor( ( under.z - m.origin.z ) / m.voxel ) );
                uint16_t cubes[ kBrickVoxels ];
                m.GetBrick( x / kBrick, y / kBrick, z / kBrick, cubes );
                coarseUnder = !m.ZoneBrick( x / kBrick, y / kBrick, z / kBrick ) || cubes[ ( x % kBrick ) + kBrick * ( ( y % kBrick ) + kBrick * ( z % kBrick ) ) ] == SoundMap::kCoarseHere;
            }
            const int B = ok ? m.RegionAt( g.inB ) : -1, Cr = ok ? m.RegionAt( g.inC ) : -1, U = ok ? m.RegionAt( under ) : -1, F = ok ? m.RegionAt( g.field ) : -1;
            std::printf( "    with the canopy: %.0f/%.0f-unit cubes, air %llu (zones %llu), %zu rooms; under it room %d, field %d\n", m.voxel, m.coarseScale > 0 ? m.voxel * float( m.coarseScale ) : 0.0f,
                (unsigned long long)m.stats.airVoxels, (unsigned long long)m.stats.fineAirVoxels, m.regions.size(), U, F );
            Check( ok && m.coarseScale > 0 && m.voxel == fineSize, Fmt( "a giant covered part: the zones keep their %.0f-unit cubes (%.0f)", fineSize, m.voxel ) );
            Check( coarseUnder && U >= 0 && Reaches( m, U, F ), "  the air under the canopy is coarse, and open to the field" );
            Check( B >= 0 && Cr >= 0 && B != Cr && Reaches( m, B, Cr ) && DoorPortal( m, 1 ) && DoorPortal( m, 2 ) && DoorPortal( m, 3 ), "  the building's vent and doors as before" );
            // The estimate counts the zones as the bake picks them: without the canopy.
            BakeInput ein;
            ein.world = g.s.world.get();
            ein.materials = g.s.materials;
            ein.seeds = g.seeds;
            ein.seeds.push_back( g.field );
            ein.people = g.people;
            ein.settings.maxAirVoxels = ultra.maxAirVoxels;
            ein.settings.accurateVoxel = ultra.accurateVoxel;
            const AirEstimate e = EstimateAir( ein, 16.0f, 0, true );
            const double zoneFine = AirAt( double( e.zoneAirVoxels ), 16.0f, fineSize ) * kZoneFineSlack;
            std::printf( "    estimate with the canopy: %llu air at 16, %llu in the zones: %.0f fine cubes (baked %llu)\n", (unsigned long long)e.airVoxels, (unsigned long long)e.zoneAirVoxels,
                zoneFine, (unsigned long long)m.stats.fineAirVoxels );
            Check( zoneFine > 0.5 * double( m.stats.fineAirVoxels ) && zoneFine < 2.0 * double( m.stats.fineAirVoxels ), "  the estimate leaves the canopy out of the zones too" );
        }
    }

    //
    // Seams: where the zones end, in a scene built so that walls, a door and an outdoor room cross
    // the border. A hall (x 0..400, y 0..400, roof at 176) opens east onto the field (a doorway, no
    // door) and west through its front door (11) into a long courtyard x -1200..-16, y 120..280,
    // walled up to the sky. The air under a lintel is covered, so the front door and the north gate
    // (12, x -1000..-920) have zones of their own, and the courtyard between them is coarse. The
    // south gate (13, x -160..-80) is a slot up to the sky with a leaf as high (nothing covers it):
    // the zone's border as the margin draws it round the hall (x -112 at 48-unit cells, -124 at 36)
    // runs through it, and only the door rule (adaptive.cpp: a door at a zone lies wholly in it)
    // puts it in a zone.
    //
    struct Seams
    {
        Scene s;
        std::vector<Door> doors;
        Vec3 hall{ 200, 200, 64 }, courtNear{ -60, 200, 64 }, courtFar{ -1100, 200, 64 }, fieldSouth{ -120, 40, 64 }, fieldEast{ 700, 200, 64 }, fieldFar{ 1200, -1200, 64 },
            fieldNorth{ -960, 400, 64 };
    };

    void MakeSeams( Seams& f, float half )
    {
        Scene& s = f.s;
        const float top = 1500;
        SkyYard( s, half, top );
        s.Add( { -16, -16, 176 }, { 416, 416, 192 } );                                // the hall's roof
        s.Add( { -16, -16, 0 }, { 416, 0, 176 } );
        s.Add( { -16, 400, 0 }, { 416, 416, 176 } );
        s.Add( { 400, -16, 0 }, { 416, 160, 176 } );                                  // east, a doorway y 160..240, z 0..128
        s.Add( { 400, 240, 0 }, { 416, 416, 176 } );
        s.Add( { 400, 160, 128 }, { 416, 240, 176 } );
        s.Add( { -16, -16, 0 }, { 0, 104, 176 } );                                    // west, beside the courtyard
        s.Add( { -16, 296, 0 }, { 0, 416, 176 } );
        s.Add( { -16, 104, 0 }, { 0, 172, top } );                                    // west, the courtyard's end: front door y 172..228, z 0..104
        s.Add( { -16, 228, 0 }, { 0, 296, top } );
        s.Add( { -16, 172, 104 }, { 0, 228, top } );
        s.Add( { -1216, 104, 0 }, { -160, 120, top } );                               // the courtyard's south wall, gate 13 x -160..-80, up to the sky
        s.Add( { -80, 104, 0 }, { -16, 120, top } );
        s.Add( { -1216, 280, 0 }, { -1000, 296, top } );                              // north wall, gate 12 x -1000..-920
        s.Add( { -920, 280, 0 }, { -16, 296, top } );
        s.Add( { -1000, 280, 112 }, { -920, 296, top } );
        s.Add( { -1216, 104, 0 }, { -1200, 296, top } );                              // west end
        auto door = [ & ]( int id, Vec3 lo, Vec3 hi ) { Door d; d.entIndex = id; d.classname = "func_door"; d.mins = lo; d.maxs = hi; f.doors.push_back( d ); };
        door( 11, { -12, 172, 0 }, { -4, 228, 104 } );
        door( 12, { -1000, 284, 0 }, { -920, 292, 112 } );
        door( 13, { -160, 108, 0 }, { -80, 116, top } );
        s.Finish();
    }

    bool BakeSeams( Seams& f, SoundMap& m, BakeSettings set, std::string& error )
    {
        BakeInput in;
        in.world = f.s.world.get();
        in.materials = f.s.materials;
        in.seeds = { f.hall, f.courtNear, f.fieldFar };
        in.people = { f.fieldFar };
        in.doors = f.doors;
        in.settings = set;
        return soundmap::Bake( in, m, error );
    }

    // Fast, Normal and Accurate on a map too big for their cube size (beta12).
    void TestBigMapZones()
    {
        std::puts( "maps too big for the cube size asked: small cubes in and round buildings all the same (beta12)" );
        std::string error;
        BakeSettings set;                    // Normal, with room for a quarter of the field at 24 units
        set.voxel = 24.0f;
        set.maxAirVoxels = 300000;
        BakeSettings plain = set;
        plain.bigMapZones = false;
        Field f;
        MakeField( f, 1500.0f );
        SoundMap zoned, one;
        const bool ok = BakeField( f, one, plain, 0, error ) && BakeField( f, zoned, set, 0, error );
        const float open = zoned.coarseScale > 0 ? zoned.voxel * float( zoned.coarseScale ) : 0.0f;
        Check( ok && one.coarseScale == 0 && one.voxel > 1.1f * 24.0f && zoned.coarseScale >= 2 && zoned.voxel <= 1.1f * 24.0f && open >= one.voxel - 0.01f && open <= 48.01f &&
                   zoned.stats.airVoxels <= uint64_t( 1.1 * double( set.maxAirVoxels ) ),
            Fmt( "asked 24: one size gives %.1f everywhere (%llu k cubes); now %.1f in and round the building, %.1f in the open air (%llu k; %d k allowed) %s", one.voxel, (unsigned long long)one.stats.airVoxels / 1000,
                 zoned.voxel, open, (unsigned long long)zoned.stats.airVoxels / 1000, int( set.maxAirVoxels / 1000 ), error.c_str() ) );
        const int a = zoned.RegionAt( f.inA ), b = zoned.RegionAt( f.inB ), c = zoned.RegionAt( f.inC ), out = zoned.RegionAt( f.field );
        Check( a >= 0 && b >= 0 && c >= 0 && a != b && a != out && b != out && DoorPortal( zoned, 1 ) && DoorPortal( zoned, 2 ) && DoorPortal( zoned, 3 ) && Reaches( zoned, a, out ) && Reaches( zoned, c, out ),
            Fmt( "its rooms (%d, %d, %d), outdoors %d, all %u doors linked, and the room behind the vent is reached", a, b, c, out, zoned.stats.doorsLinked ) );

        // Nothing but open air, and nothing but building: one size, as without it.
        Field bare, roofed;
        MakeField( bare, 1500.0f, false );
        roofed.s.Shell( { -1500, -1500, 0 }, { 1500, 1500, 1500 } );
        roofed.s.Finish();
        roofed.people = { roofed.field };
        SoundMap m[ 4 ];
        const bool made = BakeField( bare, m[ 0 ], set, 0, error ) && BakeField( bare, m[ 1 ], plain, 0, error ) && BakeField( roofed, m[ 2 ], set, 0, error ) && BakeField( roofed, m[ 3 ], plain, 0, error );
        Check( made && m[ 0 ].coarseScale == 0 && m[ 2 ].coarseScale == 0 && m[ 0 ].voxel == m[ 1 ].voxel && m[ 2 ].voxel == m[ 3 ].voxel && m[ 0 ].stats.airVoxels == m[ 1 ].stats.airVoxels && m[ 2 ].stats.airVoxels == m[ 3 ].stats.airVoxels,
            Fmt( "a bare field and one huge hall bake at one size, as before (%.1f and %.1f) %s", m[ 0 ].voxel, m[ 2 ].voxel, error.c_str() ) );
        // A map that fits is not touched.
        set.maxAirVoxels = 20000000;
        SoundMap fits;
        Check( BakeField( f, fits, set, 0, error ) && fits.coarseScale == 0 && fits.voxel == 24.0f, Fmt( "a map that fits bakes at the size asked (%.1f)", fits.voxel ) );
    }

    void TestUltraSeams()
    {
        std::puts( "Ultra: the seams (walls, a door and a courtyard across a zone's border)" );
        const float half = 1500.0f;
        Seams uf, af;
        MakeSeams( uf, half );
        MakeSeams( af, half );
        std::string error;
        BakeSettings ultra;
        ultra.adaptive = true;
        ultra.voxel = 12.0f;
        ultra.accurateVoxel = 36.0f;   // 12/36, as the borders below are drawn
        ultra.maxAirVoxels = 400000;
        SoundMap a, u;
        const bool okA = BakeSeams( af, a, ultra, error );
        Check( okA && a.coarseScale > 0, Fmt( "Ultra bakes it with a coarse level (%s)", error.c_str() ) );
        if ( !okA || a.coarseScale == 0 ) return;
        const float fineSize = a.voxel, coarseSize = a.voxel * float( a.coarseScale );
        BakeSettings uniform;
        uniform.voxel = fineSize;
        uniform.maxVoxel = fineSize;
        uniform.maxAirVoxels = 20000000;
        const bool okU = BakeSeams( uf, u, uniform, error );
        Check( okU, Fmt( "the uniform %.0f-unit bake (%s)", fineSize, error.c_str() ) );
        if ( !okU ) return;
        std::printf( "    Ultra %.0f/%.0f: %zu rooms, %zu portals; uniform: %zu rooms, %zu portals\n", fineSize, coarseSize, a.regions.size(), a.portals.size(), u.regions.size(), u.portals.size() );
        for ( const SoundMap* m : { &u, &a } )
            for ( const Portal& p : m->portals )
                std::printf( "      %s portal %d-%d at (%.0f, %.0f, %.0f) facing (%.2f, %.2f, %.2f), %.0f x %.0f, %.2f m2%s\n", m == &a ? "Ultra" : "uniform", p.a, p.b, p.center.x, p.center.y, p.center.z, p.normal.x, p.normal.y, p.normal.z, p.width, p.height, p.area,
                    p.doors.empty() ? "" : Fmt( ", door %d", m->doors[ size_t( p.doors[ 0 ] ) ].entIndex ).c_str() );

        // Where the zones end along the courtyard: a cube the fine level answers for (a zone brick's,
        // not handed to the coarse grid) or not.
        auto zoneAt = [ & ]( Vec3 p )
        {
            const int x = int( std::floor( ( p.x - a.origin.x ) / a.voxel ) ), y = int( std::floor( ( p.y - a.origin.y ) / a.voxel ) ), z = int( std::floor( ( p.z - a.origin.z ) / a.voxel ) );
            if ( !a.ZoneBrick( x / kBrick, y / kBrick, z / kBrick ) ) return false;
            uint16_t cubes[ kBrickVoxels ];
            a.GetBrick( x / kBrick, y / kBrick, z / kBrick, cubes );
            return cubes[ ( x % kBrick ) + kBrick * ( ( y % kBrick ) + kBrick * ( z % kBrick ) ) ] != SoundMap::kCoarseHere;
        };
        std::vector<float> borders;   // x where the courtyard's middle line goes from fine to coarse or back
        for ( float x = -30; x > -1190; x -= 2 ) if ( zoneAt( { x, 200, 64 } ) != zoneAt( { x - 2, 200, 64 } ) ) borders.push_back( x - 1 );
        std::string list;
        for ( float b : borders ) list += Fmt( " %.0f", b );
        std::printf( "    the courtyard's middle line crosses a zone's border at x%s\n", list.c_str() );
        Check( borders.size() >= 2 && zoneAt( af.courtNear ) && !zoneAt( { -600, 200, 64 } ), Fmt( "zone borders cross the courtyard (%zu times), coarse in its middle", borders.size() ) );
        // The split gate: the margin round the hall alone would cut through its leaf; it lies in a zone,
        // with the air on both its sides.
        bool gateZoned = true;
        for ( float x = -156; x <= -84; x += 6 )
            for ( float z = 8; z <= 400; z += 24 ) gateZoned = gateZoned && zoneAt( { x, 100, z } ) && zoneAt( { x, 124, z } );
        Check( gateZoned, "gate 13, across the hall's margin, lies wholly in a zone (both its sides, up to 400 units)" );

        const Door* gates[ 2 ] = { &af.doors[ 1 ], &af.doors[ 2 ] };
        double levels[ 2 ][ 4 ] = {};
        for ( const SoundMap* m : { &u, &a } )
        {
            const int mi = m == &a ? 1 : 0;
            const char* name = mi ? "Ultra" : "uniform";
            const int H = m->RegionAt( af.hall ), Cn = m->RegionAt( af.courtNear ), Cf = m->RegionAt( af.courtFar ), Fs = m->RegionAt( af.fieldSouth ), Fe = m->RegionAt( af.fieldEast ),
                      Ff = m->RegionAt( af.fieldFar ), Fn = m->RegionAt( af.fieldNorth );
            std::printf( "    %s: hall %d, courtyard %d / %d, field %d / %d / %d / %d\n", name, H, Cn, Cf, Fs, Fe, Ff, Fn );
            // The courtyard, along its middle line across the border: its rooms (and spaces).
            std::vector<int> along;
            for ( float x = -1180; x <= -30; x += 10 )
            {
                const int r = m->RegionAt( { x, 200, 64 } );
                if ( r >= 0 && ( along.empty() || along.back() != r ) ) along.push_back( r );
            }
            std::vector<int> court( along );
            std::sort( court.begin(), court.end() );
            court.erase( std::unique( court.begin(), court.end() ), court.end() );
            auto inCourt = [ & ]( int r ) { return std::find( court.begin(), court.end(), r ) != court.end(); };
            std::printf( "    %s: the courtyard is %zu rooms along its length\n", name, court.size() );
            bool steps = true;
            for ( size_t i = 1; i < along.size(); i++ ) steps = steps && PortalBetween( *m, along[ i - 1 ], along[ i ] ) != nullptr;
            Check( !court.empty() && steps && Reaches( *m, Cn, Cf ), Fmt( "%s: the courtyard is whole across the border (%zu rooms, each next to the next)", name, court.size() ) );
            if ( mi ) Check( court.size() <= size_t( levels[ 0 ][ 3 ] + 0.5 ), Fmt( "Ultra: no fake room in the courtyard at the seam (%zu rooms against %.0f)", court.size(), levels[ 0 ][ 3 ] ) );
            levels[ mi ][ 3 ] = double( court.size() );
            // The field across the border (round the hall, and out to its far corner): one room.
            bool fieldOne = Fs >= 0 && Fs == Fe && Fs == Ff && Fs == Fn;
            for ( float x = -400; x <= 900 && fieldOne; x += 10 ) fieldOne = m->RegionAt( { x, -250, 64 } ) == Fs && m->RegionAt( { x, 650, 64 } ) == Fs;
            for ( float x = -1180; x <= -40 && fieldOne; x += 10 ) fieldOne = m->RegionAt( { x, 40, 64 } ) == Fs;
            Check( fieldOne, Fmt( "%s: the field is one room on both sides of the zones' border", name ) );
            Check( H >= 0 && !inCourt( H ) && H != Fs && !inCourt( Fs ), Fmt( "%s: the hall, the courtyard and the field are apart (no leak through the walls)", name ) );
            // Every doorway between the courtyard and the field is at a gate, between it and the hall
            // at the front door: none through the walls across the seam.
            int stray = 0, atGates = 0;
            for ( const Portal& p : m->portals )
            {
                const bool cf = ( inCourt( p.a ) && p.b == Fs ) || ( inCourt( p.b ) && p.a == Fs );
                const bool ch = ( inCourt( p.a ) && p.b == H ) || ( inCourt( p.b ) && p.a == H );
                if ( !cf && !ch ) continue;
                bool byDoor = false;
                for ( const Door& d : af.doors )
                {
                    const Vec3 c{ std::clamp( p.center.x, d.mins.x, d.maxs.x ), std::clamp( p.center.y, d.mins.y, d.maxs.y ), std::clamp( p.center.z, d.mins.z, d.maxs.z ) }, dd = p.center - c;
                    byDoor = byDoor || std::sqrt( Dot( dd, dd ) ) < 60.0f;
                }
                ( byDoor ? atGates : stray )++;
                if ( !byDoor ) std::printf( "      stray portal %d-%d at (%.0f, %.0f, %.0f) facing (%.1f, %.1f, %.1f), %.0f x %.0f, %.2f m2\n", p.a, p.b, p.center.x, p.center.y, p.center.z,
                    p.normal.x, p.normal.y, p.normal.z, p.width, p.height, p.area );
            }
            Check( stray == 0 && atGates >= 3, Fmt( "%s: the courtyard's doorways are its three doors (%d there, %d elsewhere)", name, atGates, stray ) );
            for ( int id : { 11, 12, 13 } )
            {
                const Portal* p = DoorPortal( *m, id );
                const int other = id == 11 ? H : Fs;
                Check( p && ( ( inCourt( p->a ) && p->b == other ) || ( inCourt( p->b ) && p->a == other ) ),
                    Fmt( "%s: door %d is linked, between the courtyard and the %s", name, id, id == 11 ? "hall" : "field" ) );
            }
            // Sound across the seam: the hall heard far down the courtyard (coarse air), through the
            // front door; the field heard from the courtyard by the split gate, both gates shut.
            Propagator open( *m ), frontShut( *m ), gatesShut( *m );
            for ( int id : { 11 } ) if ( const Portal* p = DoorPortal( *m, id ) ) for ( int k : p->doors ) frontShut.SetDoorOpen( k, 0.0f );
            for ( const Door* g : gates ) if ( const Portal* p = DoorPortal( *m, g->entIndex ) ) for ( int k : p->doors ) gatesShut.SetDoorOpen( k, 0.0f );
            const Vec3 courtBy{ -120, 200, 64 };
            levels[ mi ][ 0 ] = Hear( *m, af.courtFar, af.hall, &open ).total[ 1 ];
            levels[ mi ][ 1 ] = Hear( *m, af.courtFar, af.hall, &frontShut ).total[ 1 ];
            levels[ mi ][ 2 ] = Hear( *m, af.fieldSouth, courtBy, &gatesShut ).total[ 1 ] - Hear( *m, af.fieldSouth, courtBy, &open ).total[ 1 ];
            std::printf( "    %s: the hall far down the courtyard %.1f dB (front door shut %.1f); the field by gate 13 from the courtyard, gates shut: %+.1f dB\n", name,
                levels[ mi ][ 0 ], levels[ mi ][ 1 ], levels[ mi ][ 2 ] );
            Check( levels[ mi ][ 0 ] - levels[ mi ][ 1 ] > 6.0, Fmt( "%s: shutting the front door cuts the hall off from the courtyard (%.1f dB)", name, levels[ mi ][ 0 ] - levels[ mi ][ 1 ] ) );
            Check( levels[ mi ][ 2 ] < -6.0, Fmt( "%s: shutting the gates cuts the courtyard off from the field (%.1f dB)", name, levels[ mi ][ 2 ] ) );
        }
        Check( std::fabs( levels[ 1 ][ 0 ] - levels[ 0 ][ 0 ] ) < 6.0 && std::fabs( levels[ 1 ][ 1 ] - levels[ 0 ][ 1 ] ) < 6.0,
            Fmt( "Ultra hears the hall down the courtyard as the uniform bake does (%+.1f dB open, %+.1f dB shut)", levels[ 1 ][ 0 ] - levels[ 0 ][ 0 ], levels[ 1 ][ 1 ] - levels[ 0 ][ 1 ] ) );
        Check( std::fabs( levels[ 1 ][ 2 ] - levels[ 0 ][ 2 ] ) < 6.0, Fmt( "and the gates the same (%.1f against %.1f dB)", levels[ 1 ][ 2 ], levels[ 0 ][ 2 ] ) );
        // RegionAt right at the seam: a point and its neighbour a cube across agree wherever both are air
        // of the same room in the uniform bake (no room ends at the border that doesn't there).
        {
            int pairs = 0, split = 0;
            for ( float border : borders )
                for ( float y = 128; y <= 272; y += 12 )
                    for ( float z = 8; z <= 400; z += 24 )
                    {
                        const Vec3 p{ border + 0.5f * fineSize, y, z }, q{ border - 0.5f * fineSize, y, z };
                        const int up = u.RegionAt( p, 0 ), uq = u.RegionAt( q, 0 ), ap = a.RegionAt( p, 0 ), aq = a.RegionAt( q, 0 );
                        if ( up < 0 || uq < 0 || ap < 0 || aq < 0 || up != uq ) continue;
                        pairs++;
                        split += ap != aq ? 1 : 0;
                    }
            Check( pairs > 50 && split == 0, Fmt( "  at the border, %d of %d cube pairs that are one room in the uniform bake are two in Ultra", split, pairs ) );
        }
    }

    //
    // The file: an Ultra map damaged in its coarse level is refused, never half read.
    //
    void TestUltraFile()
    {
        std::puts( "Ultra: the coarse level in the file" );
        Field f;
        MakeField( f, 1500.0f );
        BakeSettings ultra;
        ultra.adaptive = true;
        ultra.voxel = 12.0f;
        ultra.accurateVoxel = 36.0f;
        ultra.maxAirVoxels = 400000;
        SoundMap a;
        std::string error;
        if ( !BakeField( f, a, ultra, 0, error ) || a.coarseScale == 0 ) { Check( false, Fmt( "Ultra bakes the field (%s)", error.c_str() ) ); return; }
        std::vector<uint8_t> bytes;
        a.Serialize( bytes );
        // The coarse section: "PBSC", scale, the coarse grid's size, the zone words, then its bricks.
        size_t at = std::string::npos;
        for ( size_t i = 0; i + 4 <= bytes.size(); i++ )
            if ( bytes[ i ] == 'P' && bytes[ i + 1 ] == 'B' && bytes[ i + 2 ] == 'S' && bytes[ i + 3 ] == 'C' ) at = i;   // the last: it is at the end
        Check( at != std::string::npos && at > bytes.size() / 4, Fmt( "the payload ends with the coarse level (%zu of %zu bytes)", bytes.size() - ( at == std::string::npos ? 0 : at ), bytes.size() ) );
        if ( at == std::string::npos ) return;
        {
            SoundMap b;
            const bool ok = b.Deserialize( bytes, error );
            Check( ok && b.coarseScale == a.coarseScale && b.Coarse() != nullptr, Fmt( "  read back whole (%s)", ok ? "ok" : error.c_str() ) );
        }
        auto refused = [ & ]( std::vector<uint8_t> damaged, const char* what )
        {
            SoundMap b;
            std::string why;
            const bool ok = b.Deserialize( damaged, why );
            Check( !ok, Fmt( "  %s: refused (%s)", what, ok ? "taken" : why.c_str() ) );
        };
        auto put32 = [ & ]( std::vector<uint8_t>& v, size_t i, uint32_t x ) { std::memcpy( v.data() + i, &x, 4 ); };
        { auto v = bytes; v.resize( at + 2 ); refused( v, "cut in its magic" ); }
        { auto v = bytes; v.resize( at + ( bytes.size() - at ) / 2 ); refused( v, "cut half way through" ); }
        { auto v = bytes; v.resize( bytes.size() - 1 ); refused( v, "its last byte missing" ); }
        { auto v = bytes; v[ at ] = 'X'; refused( v, "another magic" ); }
        { auto v = bytes; put32( v, at + 4, uint32_t( a.coarseScale + 1 ) ); refused( v, "a scale unlike the header's" ); }
        { auto v = bytes; put32( v, at + 8, uint32_t( a.Coarse()->nx + 1 ) ); refused( v, "a coarse grid of another size" ); }
        { auto v = bytes; put32( v, at + 20, 3 ); refused( v, "too few zone words" ); }
        { auto v = bytes; put32( v, at + 20, 0x7FFFFFFF ); refused( v, "a huge zone word count" ); }
        {
            // The brick count after the zone words.
            uint32_t words = 0;
            std::memcpy( &words, bytes.data() + at + 20, 4 );
            const size_t countAt = at + 24 + size_t( words ) * 8;
            auto v = bytes;
            put32( v, countAt, 0xFFFFFFF0u );
            refused( v, "a huge brick count" );
            // A coarse room id past the rooms, in the first brick (a whole brick of one value: kind 0).
            v = bytes;
            size_t i = countAt + 4;
            while ( i < v.size() && ( v[ i ] & 0x80 ) ) i++;   // the index gap (varint)
            i++;
            if ( i + 3 <= v.size() && v[ i ] == 0 ) { const uint16_t id = uint16_t( a.regions.size() + 5 ); std::memcpy( v.data() + i + 1, &id, 2 ); refused( v, "a room past the last in a coarse brick" ); }
            else if ( i + 3 <= v.size() && v[ i ] == 1 ) { const uint16_t id = uint16_t( a.regions.size() + 5 ); std::memcpy( v.data() + i + 3, &id, 2 ); refused( v, "a room past the last in a coarse brick" ); }
            else Check( false, "  the first coarse brick is where it should be" );
        }
        {
            // The header's scale (after the grid's size): 0 says "one grid", and the zone bricks' cubes
            // the coarse grid answers for are then no room; 17 is past the most.
            const int32_t h[ 4 ] = { a.nx, a.ny, a.nz, int32_t( a.coarseScale ) };
            const uint8_t* hb = reinterpret_cast<const uint8_t*>( h );
            const auto it = std::search( bytes.begin(), bytes.end(), hb, hb + 16 );
            if ( it == bytes.end() ) Check( false, "  the header's scale is where it should be" );
            else
            {
                const size_t scaleAt = size_t( it - bytes.begin() ) + 12;
                { auto v = bytes; put32( v, scaleAt, 0 ); refused( v, "the header's scale 0 (one grid)" ); }
                { auto v = bytes; put32( v, scaleAt, 17 ); refused( v, "the header's scale 17" ); }
            }
        }
        // Bytes flipped at random through the coarse level: refused or read, never out of bounds.
        {
            std::mt19937 rng( 7 );
            int refusedCount = 0, taken = 0, bad = 0;
            for ( int round = 0; round < 300; round++ )
            {
                auto v = bytes;
                std::uniform_int_distribution<size_t> pos( at, v.size() - 1 );
                for ( int flips = 0; flips < 1 + round % 4; flips++ ) v[ pos( rng ) ] ^= uint8_t( 1u << ( rng() % 8 ) );
                SoundMap b;
                std::string why;
                if ( !b.Deserialize( v, why ) ) { refusedCount++; continue; }
                taken++;
                for ( int i = 0; i < 400; i++ )
                {
                    const Vec3 p{ float( int( rng() % 3000 ) - 1500 ), float( int( rng() % 3000 ) - 1500 ), float( int( rng() % 1400 ) ) };
                    const int r = b.RegionAt( p, 0 );
                    bad += r >= int( b.regions.size() ) ? 1 : 0;
                }
            }
            Check( bad == 0, Fmt( "  300 damaged copies: %d refused, %d read (a zone bit or a room id moved), no answer out of bounds", refusedCount, taken ) );
        }
        // Ultra's fine grid spans the whole map at its fine size: gm_boreas at 12 units is 2,704 cubes a
        // side (2.0e10, past the 1.7e10 a file could hold before): it reads back.
        {
            auto coarse = std::make_shared<SoundMap>();
            SoundMap big;
            big.Allocate( 12.0f, { -16224, -16224, -16224 }, 2704, 2704, 2704 );
            big.regions.resize( 2 );
            big.SetVoxelRegion( 100, 200, 300, 1 );
            big.SetVoxelRegion( 2700, 2700, 2700, 2 );
            coarse->Allocate( 48.0f, big.origin, 676, 676, 676 );
            coarse->SetVoxelRegion( 600, 600, 600, 2 );
            big.AttachCoarse( coarse, 4 );
            big.MarkZoneBrick( 100 / kBrick, 200 / kBrick, 300 / kBrick );
            big.MarkZoneBrick( 2700 / kBrick, 2700 / kBrick, 2700 / kBrick );
            big.Compact();
            std::vector<uint8_t> v;
            big.Serialize( v );
            SoundMap back;
            std::string why;
            const bool ok = back.Deserialize( v, why );
            Check( ok && back.VoxelRegion( 100, 200, 300 ) == 1 && back.VoxelRegion( 2700, 2700, 2700 ) == 2 && back.VoxelRegion( 2401, 2402, 2403 ) == 2 && back.VoxelRegion( 10, 10, 10 ) == 0,
                Fmt( "  a 2,704-cube-a-side grid (gm_boreas at 12) reads back (%s, %zu KB)", ok ? "ok" : why.c_str(), v.size() / 1024 ) );
        }
        // Crafted files (a shared bake) whose grid is near INT_MAX cubes long, the product of its sides
        // within the limit: the brick and coarse sizes wrapped and Allocate threw std::length_error on the
        // load's worker, which ended the game (review 2026-11-23). Refused, nothing thrown.
        {
            auto refusedQuietly = [ & ]( const std::vector<uint8_t>& v, const char* what )
            {
                SoundMap b;
                std::string why;
                bool ok = false, threw = false;
                try { ok = b.Deserialize( v, why ); }
                catch ( const std::exception& e ) { threw = true; why = e.what(); }
                Check( !threw && !ok, Fmt( "  %s: refused, nothing thrown (%s%s)", what, threw ? "THREW " : ( ok ? "taken" : "" ), why.c_str() ) );
            };
            const int32_t h[ 4 ] = { a.nx, a.ny, a.nz, int32_t( a.coarseScale ) };
            const uint8_t* hb = reinterpret_cast<const uint8_t*>( h );
            const auto it = std::search( bytes.begin(), bytes.end(), hb, hb + 16 );
            if ( it == bytes.end() ) Check( false, "  the header's grid size is where it should be" );
            else
            {
                const size_t sizeAt = size_t( it - bytes.begin() );
                auto v = bytes;
                put32( v, sizeAt, uint32_t( INT32_MAX - 10 ) );
                put32( v, sizeAt + 4, 1 );
                put32( v, sizeAt + 8, 1 );
                put32( v, sizeAt + 12, 16 );
                put32( v, at + 4, 16 );
                put32( v, at + 8, uint32_t( -134217727 ) );   // ( nx + 15 ) / 16 wrapped round
                put32( v, at + 12, 1 );
                put32( v, at + 16, 1 );
                put32( v, at + 20, 4194304 );                  // the zone words of that grid
                refusedQuietly( v, "an Ultra header 2,147,483,637 cubes long, its coarse level's size wrapped" );
            }
            // Without a coarse level: the plain grid's brick count wrapped.
            SoundMap p;
            p.Allocate( 24.0f, { 0, 0, 0 }, 10, 11, 12 );
            p.regions.resize( 1 );
            p.SetVoxelRegion( 1, 2, 3, 1 );
            p.Compact();
            std::vector<uint8_t> pv;
            p.Serialize( pv );
            const int32_t ph[ 3 ] = { 10, 11, 12 };
            const uint8_t* phb = reinterpret_cast<const uint8_t*>( ph );
            const auto pit = std::search( pv.begin(), pv.end(), phb, phb + 12 );
            if ( pit == pv.end() ) Check( false, "  the plain header's grid size is where it should be" );
            else
            {
                put32( pv, size_t( pit - pv.begin() ), uint32_t( INT32_MAX ) );
                put32( pv, size_t( pit - pv.begin() ) + 4, 1 );
                put32( pv, size_t( pit - pv.begin() ) + 8, 1 );
                refusedQuietly( pv, "a plain header 2,147,483,647 cubes long" );
            }
            // The beta4 layout: its header, no rooms, portals or doors, its stats, then the brick table.
            std::vector<uint8_t> v2;
            auto put = [ & ]( const auto& x ) { const uint8_t* b = reinterpret_cast<const uint8_t*>( &x ); v2.insert( v2.end(), b, b + sizeof( x ) ); };
            put( uint32_t( kFormatVersion ) ); put( uint64_t( 0 ) ); put( 24.0f ); put( 0.0f ); put( 0.0f ); put( 0.0f );
            put( int32_t( INT32_MAX ) ); put( int32_t( 1 ) ); put( int32_t( 1 ) );
            put( uint32_t( 0 ) ); put( uint32_t( 0 ) ); put( uint32_t( 0 ) );
            put( 24.0f ); put( uint64_t( 0 ) ); put( uint64_t( 0 ) ); put( uint32_t( 0 ) ); put( 0.0 );
            put( uint32_t( 0 ) );
            refusedQuietly( v2, "a beta4 header 2,147,483,647 cubes long" );
            // Round 14: a beta4 brick table whose every entry names one stored brick with two values.
            // Each entry got its own 1 KB copy with no cap: 2.2 KB packed asked for 5 GB.
            {
                std::vector<uint8_t> bomb;
                auto add = [ & ]( const auto& x ) { const uint8_t* b = reinterpret_cast<const uint8_t*>( &x ); bomb.insert( bomb.end(), b, b + sizeof( x ) ); };
                const int side = 136, cubes = side * kBrick;   // 2,515,456 entries
                add( uint32_t( kFormatVersion ) ); add( uint64_t( 0 ) ); add( 24.0f ); add( 0.0f ); add( 0.0f ); add( 0.0f );
                add( int32_t( cubes ) ); add( int32_t( cubes ) ); add( int32_t( cubes ) );
                add( uint32_t( 1 ) );                                     // one room
                for ( int i = 0; i < 9 + 4 + 3 + 3 + 2; i++ ) add( 0.0f );
                add( uint32_t( 1 ) ); add( uint8_t( 0 ) ); add( int32_t( 0 ) ); add( uint32_t( 0 ) );
                add( uint32_t( 0 ) ); add( uint32_t( 0 ) );               // no portals, no doors
                add( 24.0f ); add( uint64_t( 0 ) ); add( uint64_t( 0 ) ); add( uint32_t( 0 ) ); add( 0.0 );
                const uint32_t entries = uint32_t( side ) * side * side;
                add( entries );
                bomb.resize( bomb.size() + size_t( entries ) * 4, 0 );   // every entry: stored brick 0
                add( uint32_t( 1 ) );
                add( uint16_t( 2 ) ); add( uint16_t( 1 ) ); add( uint16_t( 256 ) ); add( uint16_t( 0 ) ); add( uint16_t( 256 ) );
                const auto t0 = std::chrono::steady_clock::now();
                SoundMap b;
                std::string why;
                const bool ok = b.Deserialize( bomb, why );
                const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
                Check( !ok && why == "grid too big" && ms < 2000.0 && b.MemoryBytes() < ( uint64_t( 64 ) << 20 ),
                    Fmt( "  a beta4 table of 2.5 M entries naming one mixed brick: refused before it is built (%s, %.0f ms, %.0f MB held)", why.c_str(), ms, double( b.MemoryBytes() ) / 1048576.0 ) );
                // The same table naming one brick of a single value is cheap (no copies) and loads.
                std::vector<uint8_t> plain( bomb.begin(), bomb.end() - 10 );   // keep the count, swap the brick
                const uint16_t one[ 4 ] = { 1, 1, 512, 0 };
                plain.insert( plain.end(), reinterpret_cast<const uint8_t*>( one ), reinterpret_cast<const uint8_t*>( one ) + 6 );
                SoundMap c;
                std::string whyC;
                const bool okC = c.Deserialize( plain, whyC );
                Check( okC && c.MemoryBytes() < ( uint64_t( 256 ) << 20 ), Fmt( "  ... and naming one single-value brick it loads (%s, %.0f MB)", okC ? "ok" : whyC.c_str(), double( c.MemoryBytes() ) / 1048576.0 ) );
            }
        }
    }

    //
    // The sizes (round 13): Ultra's open air at Accurate's cube size for the map, never coarser, so its
    // open-air pass costs what Accurate's bake does; its zones a whole part of that cube, about 12 units
    // (8 or so where cheap). Two budgets on the field: 1 M cubes, where Accurate takes 21-unit cubes (the
    // zones then 10.7: two to a cube), and 3 M, where it keeps its 16 (the zones 8).
    //
    //
    // Round 14: the fine pass spans the coarse grid, the whole map's bounds, at k times the cubes. A
    // map as wide as gm_construct (its skybox included) made that over 50 M bricks, which the bake
    // refused as "too big" (a dense brick table of 242 MB), and Ultra quietly saved its coarse bake.
    // The field with two specks of solid far out in opposite corners: bounds 38,000 units a side.
    //
    void TestUltraWideBounds()
    {
        std::puts( "Ultra: the fine pass over a map's whole bounds, wider than 50 M bricks (round 14)" );
        Field f;
        MakeField( f, 1500.0f, true, false, []( Scene& s ) {
            s.Add( { -19000, -19000, -19000 }, { -18990, -18990, -18990 } );
            s.Add( { 18990, 18990, 18990 }, { 19000, 19000, 19000 } );
        } );
        BakeSettings ultra;   // TestUltraField's: 36-unit open air, 12-unit zones
        ultra.adaptive = true;
        ultra.voxel = 12.0f;
        ultra.accurateVoxel = 36.0f;
        ultra.maxAirVoxels = 400000;
        SoundMap a;
        std::string error;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = BakeField( f, a, ultra, 0, error );
        const double seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        const double bricks = double( ( a.nx + kBrick - 1 ) / kBrick ) * double( ( a.ny + kBrick - 1 ) / kBrick ) * double( ( a.nz + kBrick - 1 ) / kBrick );
        const int A = a.RegionAt( f.inA ), B = a.RegionAt( f.inB );
        Check( ok && a.coarseScale >= 2 && a.voxel <= 12.0f && bricks > 50e6 && a.stats.fineAirVoxels > 0,
            Fmt( "the fine pass runs on a grid of %.1f M bricks (%.0f/%.0f-unit cubes, %llu fine cubes, %.1f s; %s)", bricks / 1e6, a.voxel,
                a.coarseScale > 0 ? a.voxel * float( a.coarseScale ) : 0.0f, (unsigned long long)a.stats.fineAirVoxels, seconds, ok ? "ok" : error.c_str() ) );
        Check( A >= 0 && B >= 0 && A != B && DoorPortal( a, 2 ) != nullptr && a.MemoryBytes() < ( uint64_t( 64 ) << 20 ),
            Fmt( "  rooms A and B and their door as in the field (%d | %d), the grid it holds small (%.1f MB)", A, B, double( a.MemoryBytes() ) / 1e6 ) );
        std::vector<uint8_t> packed;
        a.Pack( packed );
        SoundMap back;
        const bool unpacked = back.Unpack( packed, error );
        Check( unpacked && back.coarseScale == a.coarseScale && back.RegionAt( f.inA ) == A && back.RegionAt( f.inB ) == B,
            Fmt( "  its file reads back (%s)", unpacked ? "ok" : error.c_str() ) );
    }

    void TestUltraSizes()
    {
        std::puts( "Ultra: the open air at Accurate's cube size, the zones a whole part of it" );
        std::string error;
        for ( uint64_t budget : { uint64_t( 1000000 ), uint64_t( 3000000 ) } )
        {
            Field cf, af;
            MakeField( cf, 1500.0f );
            MakeField( af, 1500.0f );
            BakeSettings accurate;   // as cl_soundmap.lua bakes Accurate (16 asked), with the same budget
            accurate.voxel = 16.0f;
            accurate.maxAirVoxels = budget;
            accurate.bigMapZones = false;   // at one size: the open air's (with zones it is as fine or coarser)
            BakeSettings ultra;
            ultra.adaptive = true;
            ultra.voxel = 12.0f;
            ultra.maxAirVoxels = budget;
            SoundMap c, a;
            const bool okC = BakeField( cf, c, accurate, 0, error );
            const bool okA = okC && BakeField( af, a, ultra, 0, error );
            const float open = a.coarseScale > 0 ? a.voxel * float( a.coarseScale ) : a.voxel;
            std::printf( "    budget %.0f M cubes: Accurate %.2f-unit cubes, air %llu; Ultra %.2f/%.2f (%d to a cube), air %llu (zones %llu, open air %llu)\n", double( budget ) / 1e6, c.voxel,
                (unsigned long long)c.stats.airVoxels, a.voxel, open, a.coarseScale, (unsigned long long)a.stats.airVoxels, (unsigned long long)a.stats.fineAirVoxels,
                (unsigned long long)a.stats.coarseAirVoxels );
            Check( okA && a.coarseScale >= 2 && std::fabs( open - c.voxel ) < 0.01f,
                Fmt( "budget %.0f M: Ultra's open air is Accurate's %.2f-unit cubes (%.2f; %s)", double( budget ) / 1e6, c.voxel, open, okA ? "ok" : error.c_str() ) );
            Check( a.coarseScale >= 2 && a.voxel >= 7.99f && a.voxel <= 1.1f * 12.0f + 0.01f && a.stats.coarseAirVoxels == c.stats.airVoxels,
                Fmt( "  its zones %.2f units (%d to a cube), about 12 or finer; its open-air pass baked Accurate's air (%llu)", a.voxel, a.coarseScale, (unsigned long long)c.stats.airVoxels ) );
            // The estimate (cl_soundmap.lua LevelEstimate: Accurate's line, then UltraSizes) predicts it.
            BakeInput in;
            in.world = af.s.world.get();
            in.materials = af.s.materials;
            in.seeds = af.seeds;
            in.seeds.push_back( af.field );
            in.people = af.people;
            in.settings.maxAirVoxels = budget;
            const AirEstimate e = EstimateAir( in, 16.0f, 0, true );
            const float ec = OpenAirVoxel( 16.0f, budget, double( e.airVoxels ) );
            const AdaptiveSizes es = PickFineVoxel( ec, 12.0f, budget, AirAt( double( e.zoneAirVoxels ), 16.0f, ec ) );
            Check( std::fabs( ec - open ) <= 0.1f * open && es.scale == a.coarseScale,
                Fmt( "  the estimate predicts it: %.2f/%.2f (%d to a cube)", es.fine, ec, es.scale ) );
        }
    }

    //
    // The zone masks (round 14): sparse, and the same sets as a plain array of cells. Random boxes set,
    // cleared, grown, added and removed on a grid whose sides are no whole number of tiles, checked cell
    // by cell; then a building's zone on gm_construct's coarse grid (1956 x 1924 x 1028 cells: 490 MB as
    // one dense bitset, five of them in Ultra's fine pass) takes a few MB.
    //
    void TestUltraZoneMask()
    {
        std::puts( "Ultra: the zone masks are sparse and hold what a plain array of cells would" );
        const int nx = 150, ny = 37, nz = 21;
        const size_t cells = size_t( nx ) * size_t( ny ) * size_t( nz );
        auto at = [ & ]( int x, int y, int z ) { return size_t( x ) + size_t( nx ) * ( size_t( y ) + size_t( ny ) * size_t( z ) ); };
        std::mt19937 rng( 1414 );
        auto pick = [ & ]( int n ) { return int( rng() % uint32_t( n ) ); };
        // Grows a plain array by `g` cells (a box), one axis after another.
        auto grow = [ & ]( std::vector<char>& r, int g )
        {
            const int n[ 3 ] = { nx, ny, nz };
            for ( int a = 0; a < 3; a++ )
            {
                std::vector<char> out( cells, 0 );
                for ( int z = 0; z < nz; z++ )
                    for ( int y = 0; y < ny; y++ )
                        for ( int x = 0; x < nx; x++ )
                        {
                            if ( !r[ at( x, y, z ) ] ) continue;
                            int p[ 3 ] = { x, y, z };
                            const int c = p[ a ];
                            for ( int d = std::max( 0, c - g ); d <= std::min( n[ a ] - 1, c + g ); d++ )
                            {
                                p[ a ] = d;
                                out[ at( p[ 0 ], p[ 1 ], p[ 2 ] ) ] = 1;
                            }
                        }
                r.swap( out );
            }
        };
        int differ = 0, rounds = 0;
        for ( ; rounds < 40; rounds++ )
        {
            ZoneMask a, b;
            a.Allocate( 1, nx, ny, nz );
            b.Allocate( 1, nx, ny, nz );
            std::vector<char> ra( cells, 0 ), rb( cells, 0 );
            auto box = [ & ]( ZoneMask& m, std::vector<char>& r, bool set )
            {
                const int x0 = pick( nx ), y0 = pick( ny ), z0 = pick( nz );
                const int x1 = std::min( nx - 1, x0 + pick( 70 ) ), y1 = std::min( ny - 1, y0 + pick( 12 ) ), z1 = std::min( nz - 1, z0 + pick( 9 ) );
                for ( int z = z0; z <= z1; z++ )
                    for ( int y = y0; y <= y1; y++ )
                        for ( int x = x0; x <= x1; x++ )
                        {
                            if ( set ) m.Set( x, y, z );
                            else m.Clear( x, y, z );
                            r[ at( x, y, z ) ] = set ? 1 : 0;
                        }
            };
            for ( int i = 0; i < 4; i++ ) box( a, ra, true );
            box( a, ra, false );
            for ( int i = 0; i < 3; i++ ) box( b, rb, true );
            const int g = pick( 4 );
            a.Dilate( g );
            grow( ra, g );
            const bool add = rounds % 2 == 1;
            if ( add ) a.Add( b );
            else a.Remove( b );
            uint64_t count = 0;
            for ( int z = 0; z < nz; z++ )
                for ( int y = 0; y < ny; y++ )
                    for ( int x = 0; x < nx; x++ )
                    {
                        char& v = ra[ at( x, y, z ) ];
                        v = add ? char( v | rb[ at( x, y, z ) ] ) : char( v && !rb[ at( x, y, z ) ] );
                        count += v ? 1 : 0;
                        differ += a.Cell( x, y, z ) != ( v != 0 ) ? 1 : 0;
                    }
            uint64_t seen = 0;
            bool stray = false;
            a.ForEachCell( [ & ]( int x, int y, int z ) { seen++; stray = stray || !ra[ at( x, y, z ) ]; } );
            if ( a.Count() != count || seen != count || stray || a.Empty() != ( count == 0 ) ) differ++;
        }
        Check( differ == 0, Fmt( "%d random rounds: every cell, the count and the walk as the plain array's (%d differ)", rounds, differ ) );

        ZoneMask big;
        big.Allocate( 1, 1956, 1924, 1028 );
        for ( int z = 100; z < 150; z++ )
            for ( int y = 500; y < 700; y++ )
                for ( int x = 800; x < 1000; x++ ) big.Set( x, y, z );
        big.Dilate( 6 );
        const double dense = double( ( 1956 + 63 ) / 64 ) * 1924.0 * 1028.0 * 8.0;
        Check( big.Count() == uint64_t( 212 ) * 212 * 62 && double( big.MemoryBytes() ) < 0.02 * dense,
            Fmt( "a building's zone on gm_construct's coarse grid: %.1f MB (%.0f MB dense)", double( big.MemoryBytes() ) / 1e6, dense / 1e6 ) );
    }

    //
    // RegionAt in the open air (review 2026-11-23): a point low in a coarse cube the bake counted as solid
    // (the ground under open air, a slab on it) is a coarse cube from the air above it, more than the two
    // fine cubes RegionAt looked round. A uniform bake at the open air's size finds its room within two of
    // its cubes, and so must Ultra, out of the zones. Slabs with no roof (tops 2-46 units high) in the
    // field's far corner, out of the building's zone.
    //
    void TestUltraGround()
    {
        std::puts( "Ultra: RegionAt just above the ground and slabs in the open air" );
        auto slabs = []( Scene& s )
        {
            for ( int i = 0; i < 23; i++ )
            {
                const float x0 = -1400.0f + float( i % 6 ) * 200.0f, y0 = -1400.0f + float( i / 6 ) * 200.0f;
                s.Add( { x0, y0, 0 }, { x0 + 160, y0 + 160, float( 2 + 2 * i ) } );
            }
        };
        std::string error;
        for ( float open : { 36.0f, 48.0f } )
        {
            Field af, cf;
            MakeField( af, 1500.0f, true, false, slabs );
            MakeField( cf, 1500.0f, true, false, slabs );
            BakeSettings ultra;
            ultra.adaptive = true;
            ultra.voxel = 12.0f;
            ultra.accurateVoxel = open;
            ultra.maxAirVoxels = 400000;
            BakeSettings uniform;
            uniform.voxel = open;
            uniform.maxVoxel = open;
            uniform.maxAirVoxels = 40000000;
            SoundMap a, c;
            const bool ok = BakeField( af, a, ultra, 0, error ) && BakeField( cf, c, uniform, 0, error );
            if ( !ok || a.coarseScale < 2 ) { Check( false, Fmt( "Ultra and a uniform %.0f-unit bake of the slabs (%s)", open, error.c_str() ) ); continue; }
            Propagator pa( a );
            int points = 0, missed = 0, uniformMissed = 0, invalid = 0;
            auto at = [ & ]( Vec3 p )
            {
                points++;
                const int ra = a.RegionAt( p ), rc = c.RegionAt( p );
                uniformMissed += rc < 0 ? 1 : 0;
                if ( rc >= 0 && ra < 0 ) missed++;
                if ( rc >= 0 && !pa.Compute( af.field, p ).valid ) invalid++;
            };
            for ( int i = 0; i < 23; i++ )
            {
                const float x0 = -1400.0f + float( i % 6 ) * 200.0f, y0 = -1400.0f + float( i / 6 ) * 200.0f;
                for ( float dz = 0.5f; dz < 40.0f; dz += 1.0f ) at( { x0 + 80.0f, y0 + 80.0f, float( 2 + 2 * i ) + dz } );
            }
            for ( float x : { -300.0f, -700.0f, -1100.0f } )
                for ( float z = 0.5f; z < 48.0f; z += 0.5f ) at( { x, 1300.0f, z } );
            Check( missed == 0 && invalid == 0, Fmt( "%.0f/%.0f: a room at each of %d points just above the ground and slabs where a uniform %.0f-unit bake finds one (%d without; "
                "the uniform bake %d), and the field's sound reaches them (%d not)", a.voxel, open, points, open, missed, uniformMissed, invalid ) );
        }
    }

    //
    // A vent that runs on past a zone's border (review 2026-11-23). Building E (open to the field) has a
    // 16-unit square vent (off the 12-unit grid: closed but for the gap rescue) running 384 units north to
    // D, a roofed room sealed but for it. The coarse cubes close the vent, so the coarse pass never finds
    // D, and E's zone (96 units round it) ends half way along the vent: only the fine pass's rescue walk,
    // going on under the vent's roof past the border, finds D, as a uniform 12-unit bake does.
    //
    void Vent( Scene& s )
    {
        // E: x -1200..-800, y -1200..-800, z 0..160, roof 160..176; a doorway in its west wall y -1050..-950, z 0..112.
        s.Add( { -1216, -1216, 160 }, { -784, -784, 176 } );
        s.Add( { -1216, -1216, 0 }, { -784, -1200, 160 } );
        s.Add( { -800, -1216, 0 }, { -784, -784, 160 } );
        s.Add( { -1216, -1200, 0 }, { -1200, -1050, 160 } );
        s.Add( { -1216, -950, 0 }, { -1200, -800, 160 } );
        s.Add( { -1216, -1050, 112 }, { -1200, -950, 160 } );
        // Its north wall, with the vent's hole x -1008..-992, z 72..88.
        s.Add( { -1216, -800, 0 }, { -1008, -784, 160 } );
        s.Add( { -992, -800, 0 }, { -784, -784, 160 } );
        s.Add( { -1008, -800, 0 }, { -992, -784, 72 } );
        s.Add( { -1008, -800, 88 }, { -992, -784, 160 } );
        // The vent, y -784..-416, on the ground (no air under it).
        s.Add( { -1024, -784, 0 }, { -976, -416, 72 } );
        s.Add( { -1024, -784, 88 }, { -976, -416, 104 } );
        s.Add( { -1024, -784, 72 }, { -1008, -416, 88 } );
        s.Add( { -992, -784, 72 }, { -976, -416, 88 } );
        // D: x -1200..-800, y -400..0, z 0..160, roofed; its south wall has the vent's hole.
        s.Add( { -1216, -416, 160 }, { -784, 16, 176 } );
        s.Add( { -1216, 0, 0 }, { -784, 16, 160 } );
        s.Add( { -1216, -416, 0 }, { -1200, 16, 160 } );
        s.Add( { -800, -416, 0 }, { -784, 16, 160 } );
        s.Add( { -1216, -416, 0 }, { -1008, -400, 160 } );
        s.Add( { -992, -416, 0 }, { -784, -400, 160 } );
        s.Add( { -1008, -416, 0 }, { -992, -400, 72 } );
        s.Add( { -1008, -416, 88 }, { -992, -400, 160 } );
    }

    void TestUltraVent()
    {
        std::puts( "Ultra: a vent that runs on past a zone's border" );
        Field af;
        MakeField( af, 1500.0f, true, false, Vent );
        BakeSettings ultra;
        ultra.adaptive = true;
        ultra.voxel = 12.0f;
        ultra.accurateVoxel = 36.0f;
        ultra.maxAirVoxels = 400000;
        SoundMap a;
        std::string error;
        const bool ok = BakeField( af, a, ultra, 0, error );
        const Vec3 inE{ -1000, -1000, 64 }, inD{ -1000, -200, 64 }, ventMid{ -1000, -600, 80 };
        const int E = ok ? a.RegionAt( inE ) : -1, D = ok ? a.RegionAt( inD ) : -1, V = ok ? a.RegionAt( ventMid, 0 ) : -1;
        std::printf( "    Ultra %.0f/%.0f: E %d, vent %d, D %d; %llu cubes rescued, %zu rooms\n", a.voxel, a.voxel * float( a.coarseScale ), E, V, D, (unsigned long long)a.stats.rescuedVoxels,
            a.regions.size() );
        Check( ok && a.coarseScale == 3, Fmt( "Ultra bakes it at 12/36 (%s)", error.c_str() ) );
        Check( E >= 0 && D >= 0 && V >= 0 && D != E && Reaches( a, E, D ) && a.stats.rescuedVoxels > 0,
            "  the vent is opened past the zone's border, and the room behind it found and reached from the building" );
    }

    //
    // Terrain over a ground brush (round 13). toska's displacements float 16 units over the ground brush
    // under them, their surface on a 24-unit cube's face: a gap the 12-unit cubes find and the 24-unit ones
    // close. The fine pass took the terrain above it for a roof and flooded the gap out of the zones, all
    // over the map: 210 slivers of rooms a cube thick that the stitch could not join (the terrain lies
    // between them and the open air; 553 rooms against a uniform 12-unit bake's 344). Here a ground brush
    // and terrain 24 units over it, on a coarse cube's face as on toska, south of the building: out of the
    // zones the gap stays the coarse grid's (closed).
    //
    void Terrain( Scene& s, float top )
    {
        s.Add( { -1400, -1400, 0 }, { 1400, -40, top - 24.0f } );
        s.world->terrain.AddPolygon( { { -1400, -1400, top }, { 1400, -1400, top }, { 1400, -40, top }, { -1400, -40, top } }, 0 );
        std::vector<Vec3> mins, maxs;
        for ( const auto& t : s.world->terrain.triangles )
        {
            Vec3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f };
            for ( int32_t k : t )
            {
                const Vec3 v = s.world->terrain.vertices[ size_t( k ) ];
                lo = { std::min( lo.x, v.x ), std::min( lo.y, v.y ), std::min( lo.z, v.z ) };
                hi = { std::max( hi.x, v.x ), std::max( hi.y, v.y ), std::max( hi.z, v.z ) };
            }
            mins.push_back( lo );
            maxs.push_back( hi );
        }
        s.world->terrainBvh.Build( mins, maxs );
    }

    void TestUltraTerrain()
    {
        std::puts( "Ultra: terrain over a ground brush, a gap only the zones' cubes find" );
        BakeSettings ultra;
        ultra.adaptive = true;
        ultra.voxel = 12.0f;
        ultra.accurateVoxel = 36.0f;
        ultra.maxAirVoxels = 400000;
        std::string error;
        // The field without the terrain first: its grid (the same bounds) puts the terrain on a coarse face.
        Field pf, tf;
        MakeField( pf, 1500.0f );
        SoundMap p, t;
        bool ok = BakeField( pf, p, ultra, 0, error ) && p.coarseScale >= 2;
        const float C = ok ? p.voxel * float( p.coarseScale ) : 36.0f;
        const float top = ok ? p.origin.z + C * std::ceil( ( 40.0f - p.origin.z ) / C ) : 48.0f;
        MakeField( tf, 1500.0f, true, false, [ & ]( Scene& s ) { Terrain( s, top ); } );
        ok = ok && BakeField( tf, t, ultra, 0, error );
        // The gap well out of the building's zone (it reaches about 100 units south of the building).
        int points = 0, inRoom = 0;
        if ( ok )
            for ( float x = -1350; x <= 1350; x += 30 )
                for ( float y = -1350; y <= -300; y += 30 )
                    for ( float z = top - 22.0f; z < top; z += 4.0f ) { points++; inRoom += t.RegionAt( { x, y, z }, 0 ) >= 0 ? 1 : 0; }
        const int above = ok ? t.RegionAt( { -700, -800, top + 40.0f } ) : -1, field = ok ? t.RegionAt( tf.field ) : -2;
        std::printf( "    Ultra %.0f/%.0f, the terrain at %.0f: %zu rooms (without the terrain %zu), fine air %llu; %d of %d points in the gap out of the zones in a room; "
                     "above the terrain room %d, the field %d\n", t.voxel, t.voxel * float( t.coarseScale ), top, t.regions.size(), p.regions.size(),
            (unsigned long long)t.stats.fineAirVoxels, inRoom, points, above, field );
        Check( ok && t.coarseScale == 3, Fmt( "Ultra bakes it at 12/36 (%s)", error.c_str() ) );
        Check( ok && points > 0 && inRoom == 0, "  out of the zones the gap under the terrain stays closed, as the coarse cubes have it (no fine air there)" );
        Check( t.regions.size() <= p.regions.size() + 1 && above >= 0 && above == field, "  no slivers of rooms under it: the rooms as without the terrain, the field over it one room" );
    }

    //
    // The peak memory cl_soundmap.lua shows for Accurate or Ultra before the bake (LevelEstimate, round
    // 14), from the estimate job's count with the default rates (SoundMap.RATES: BakeRates) and memory
    // to spare: the larger pass's air at bytesPerAir, Ultra's fine pass at fineBytes times that with
    // what it keeps of the coarse pass.
    //
    double ShownPeakBytes( bool ultra, double air, float counted, double zoneAir, uint64_t budget, double loaded = 0.0, float voxel = 16.0f )
    {
        const BakeRates r;
        const double base = r.baseBytes + ( loaded > 0.0 ? loaded : r.loadedBytes );   // beta9: what the baker holds with this map read
        const float c = OpenAirVoxel( voxel, budget, AirAt( air, counted, voxel ) );
        const double coarseAir = AirAt( air, counted, c ), coarseBytes = coarseAir * r.bytesPerAir;
        if ( !ultra ) return base + coarseBytes;
        const AdaptiveSizes s = PickFineVoxel( c, kUltraFineVoxel, budget, AirAt( zoneAir, counted, c ) );
        if ( s.scale < 2 ) return base + coarseBytes;
        const double fineAir = AirAt( zoneAir, counted, s.fine ) * kZoneFineSlack;
        const double held = r.heldPerAir * coarseAir + r.heldPerZoneAir * AirAt( zoneAir, counted, c );
        return base + std::max( coarseBytes, fineAir * r.bytesPerAir * r.fineBytes + held );
    }

    //
    // The estimate's constants (round 14): cl_soundmap.lua makes the figures the game shows, and learns
    // this PC's rates, with its own copies of BakeRates (SoundMap.RATES, FINE_BYTES, UltraHeld) and of
    // kZoneFineSlack (ZONE_SLACK); ShownPeakBytes and the module's checks use these. Read from the
    // addon's file: each the same as here.
    //
    void TestUltraEstimateRates()
    {
        std::puts( "Ultra: the estimate's constants in cl_soundmap.lua are the module's" );
        const std::string path = std::string( PBS_ADDON_LUA_DIR ) + "/client/cl_soundmap.lua";
        std::ifstream file( path, std::ios::binary );
        const std::string lua( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>() );
        // The number after `key` (past spaces and an `=`) at or after `from`, or NaN.
        auto number = [ & ]( const char* key, size_t from ) -> double
        {
            const size_t at = from == std::string::npos ? from : lua.find( key, from );
            if ( at == std::string::npos ) return std::nan( "" );
            const char* p = lua.c_str() + at + std::strlen( key );
            while ( *p == ' ' || *p == '=' ) p++;
            char* end = nullptr;
            const double v = std::strtod( p, &end );
            return end == p ? std::nan( "" ) : v;
        };
        auto same = []( double a, double b ) { return std::fabs( a - b ) <= 1e-9 * std::max( 1.0, std::fabs( b ) ); };
        const BakeRates r;
        const size_t rates = lua.find( "SoundMap.RATES = {" ), held = lua.find( "local function UltraHeld(" );
        const double bytesPerAir = number( "bytesPerAir", rates ), baseBytes = number( "baseBytes", rates );
        const double loadedBytes = number( "loadedBytes", rates );
        const double secondsPerAir = number( "secondsPerAir", rates ), baseSeconds = number( "baseSeconds", rates );
        const double fine = number( "local FINE_BYTES", 0 ), slack = number( "local ZONE_SLACK", 0 );
        const double perAir = number( "return", held ), perZone = number( "* coarseAir +", held );
        std::printf( "    %s (%zu bytes): RATES %g B, %g B base, %g s, %g s base; FINE_BYTES %g; UltraHeld %g, %g; ZONE_SLACK %g\n", path.c_str(), lua.size(),
            bytesPerAir, baseBytes, secondsPerAir, baseSeconds, fine, perAir, perZone, slack );
        Check( !lua.empty(), Fmt( "the addon's cl_soundmap.lua is read (%s)", path.c_str() ) );
        Check( same( bytesPerAir, r.bytesPerAir ) && same( baseBytes, r.baseBytes ) && same( loadedBytes, r.loadedBytes ) && same( secondsPerAir, r.secondsPerAir ) && same( baseSeconds, r.baseSeconds ),
            Fmt( "  SoundMap.RATES is BakeRates (%g B a cube, %g B base, %g s a cube, %g s base)", r.bytesPerAir, r.baseBytes, r.secondsPerAir, r.baseSeconds ) );
        Check( same( fine, r.fineBytes ), Fmt( "  FINE_BYTES is fineBytes (%g)", r.fineBytes ) );
        Check( same( perAir, r.heldPerAir ) && same( perZone, r.heldPerZoneAir ), Fmt( "  UltraHeld is heldPerAir and heldPerZoneAir (%g, %g)", r.heldPerAir, r.heldPerZoneAir ) );
        Check( same( slack, kZoneFineSlack ), Fmt( "  ZONE_SLACK is kZoneFineSlack (%g)", kZoneFineSlack ) );
    }

    //
    // The memory shown before a bake against what pbs_baker.exe then peaks at, as in the game: the
    // estimate and the four levels each in the baker's own process (pbs_soundmap_tests ultra <bsp> memory).
    //
    int MemoryMode( const std::string& path, const BakeInput& in )
    {
        const std::wstring exe = bakeprocess::ExeDir() + L"pbs_baker.exe", dir = bakeprocess::Scratch();
        const std::wstring jobPath = dir + L"memory.job", outPath = dir + L"memory.dat", statusPath = dir + L"memory.status";
        std::atomic<bool> cancel{ false };
        std::string error;
        auto run = [ & ]( BakeJob& job, BakeProcessStatus& last )
        {
            job.key = SoundMapKey( 1 );
            const bool ok = WriteBakeJob( jobPath, job, error ) && RunBaker( exe, jobPath, outPath, statusPath, cancel, nullptr, last, error ) == BakerResult::Done && last.step == "done";
            DeleteFileW( jobPath.c_str() ); DeleteFileW( outPath.c_str() ); DeleteFileW( statusPath.c_str() );
            if ( !ok ) std::printf( "%s: the baker FAILED: %s\n", path.c_str(), error.c_str() );
            return ok;
        };
        BakeJob count;
        count.estimate = true;
        count.input = in;
        BakeProcessStatus counted;
        if ( !run( count, counted ) ) return 1;
        struct Level { const char* name; float voxel; bool gaps; uint64_t maxAir; int rays; bool adaptive; };
        static const Level levels[] = { { "fast", 32, false, 40000000, 0, false }, { "normal", 24, true, 60000000, 0, false },
                                        { "accurate", 16, true, 100000000, 2000, false }, { "ultra", 12, true, 100000000, 4000, true } };
        for ( const Level& l : levels )
        {
            BakeJob job;
            job.input = in;
            job.input.settings.voxel = l.voxel;
            job.input.settings.gapRescue = l.gaps;
            job.input.settings.maxAirVoxels = l.maxAir;
            job.input.settings.adaptive = l.adaptive;
            job.input.reverbRays = l.rays;
            BakeProcessStatus last;
            if ( !run( job, last ) ) return 1;
            const double air = double( counted.airVoxels ), zones = double( counted.zoneAirVoxels ), peak = double( std::max<uint64_t>( 1, last.peakBytes ) );
            const float asked = l.adaptive ? 16.0f : l.voxel;
            const double before = ShownPeakBytes( l.adaptive, air, counted.voxel, zones, l.maxAir, 0.0, asked );
            const double shown = ShownPeakBytes( l.adaptive, air, counted.voxel, zones, l.maxAir, double( counted.loadedBytes ), asked );
            std::printf( "MEMORY %s %s: loaded %.0f MB, air %.1f M at %.1f; if the map's own size weren't known %.0f MB (%+.0f %%), shown %.0f MB (%+.0f %%), peak %.0f MB\n", path.c_str(), l.name,
                double( counted.loadedBytes ) / 1e6, double( last.airVoxels ) / 1e6, last.voxel, before / 1e6, ( before / peak - 1.0 ) * 100.0, shown / 1e6, ( shown / peak - 1.0 ) * 100.0, peak / 1e6 );
            if ( l.adaptive )
            {
                const float c = OpenAirVoxel( 16.0f, l.maxAir, AirAt( air, counted.voxel, 16.0f ) );
                const AdaptiveSizes z = PickFineVoxel( c, kUltraFineVoxel, l.maxAir, AirAt( zones, counted.voxel, c ) );
                std::printf( "  counted at %.1f: open air %.2f M at %.1f, of it zones %.2f M; zones %.2f M at %.1f before the slack\n", counted.voxel, AirAt( air, counted.voxel, c ) / 1e6, c,
                    AirAt( zones, counted.voxel, c ) / 1e6, AirAt( zones, counted.voxel, z.fine ) / 1e6, z.fine );
            }
            std::fflush( stdout );
        }
        return 0;
    }

    //
    // Real maps, one quality level (pbs_soundmap_tests ultra <bsp> <level>). Accurate and Ultra also
    // check the memory the game shows before the bake against the bake's peak: within a quarter.
    //
    int UltraMapMode( const std::string& path, const std::string& level, bool list = false )
    {
        const uint64_t peakStart = ProcessPeakBytes();
        std::ifstream file( path, std::ios::binary );
        if ( !file ) { std::printf( "no %s\n", path.c_str() ); return 2; }
        geo::Bsp bsp;
        std::string error;
        {
            const std::vector<uint8_t> bytes( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>() );
            if ( !geo::ParseBspFile( bytes, bsp, error ) ) { std::printf( "parse: %s\n", error.c_str() ); return 2; }
        }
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
        BakeInput in;
        in.world = world.get();
        in.materials = materials;
        for ( const Vec3& p : bsp.spawnPoints ) { in.seeds.push_back( p + Vec3{ 0, 0, 40 } ); in.people.push_back( p + Vec3{ 0, 0, 40 } ); }
        for ( const auto& prop : bsp.props ) in.seeds.push_back( prop.origin + Vec3{ 0, 0, 16 } );
        for ( const auto& e : bsp.brushEntities )
            if ( e.model > 0 && size_t( e.model ) < bsp.models.size() )
                in.seeds.push_back( ( bsp.models[ size_t( e.model ) ].mins + bsp.models[ size_t( e.model ) ].maxs ) * 0.5f + e.origin );
        for ( const Vec3& p : bsp.teleports ) in.teleports.push_back( p + Vec3{ 0, 0, 16 } );
        in.skyCameras = bsp.skyCameras;
        in.areaPortals = bsp.areaPortals;
        // The doors sv_doors.lua lists that a BSP shows (brush doors; prop doors come from the game).
        static const char* const kDoorClasses[] = { "func_door", "func_door_rotating", "func_movelinear", "func_breakable", "func_breakable_surf", "func_wall_toggle",
            "func_physbox", "func_physbox_multiplayer", "func_tracktrain", "func_train" };
        for ( size_t i = 0; i < bsp.brushEntities.size(); i++ )
        {
            const auto& e = bsp.brushEntities[ i ];
            bool listed = e.classname == "func_brush" && e.toggled;
            for ( const char* c : kDoorClasses ) listed = listed || e.classname == c;
            if ( !listed || e.model <= 0 || size_t( e.model ) >= bsp.models.size() ) continue;
            Door d;
            d.entIndex = int( i );
            d.classname = e.classname;
            d.mins = bsp.models[ size_t( e.model ) ].mins + e.origin;
            d.maxs = bsp.models[ size_t( e.model ) ].maxs + e.origin;
            in.doors.push_back( d );
        }
        // The levels as cl_soundmap.lua bakes them (maxAir: the level's cap; the game also keeps it under
        // 3/4 of the free memory).
        BakeSettings& set = in.settings;
        if ( level == "fast" ) { set.voxel = 32; set.gapRescue = false; set.maxAirVoxels = 40000000; }
        else if ( level == "normal" ) { set.voxel = 24; set.maxAirVoxels = 60000000; }
        else if ( level == "accurate" ) { set.voxel = 16; set.maxAirVoxels = 100000000; in.reverbRays = 2000; }
        else if ( level == "preview" ) { set.voxel = 12; set.maxAirVoxels = 160000000; in.reverbRays = 4000; }
        else if ( level == "ultra" ) { set.voxel = 12; set.maxAirVoxels = 100000000; in.reverbRays = 4000; set.adaptive = true; }
        // "ultra@24": Ultra with its open air baked as Accurate would with 24-unit cubes asked (round 13: 12/24
        // on toska, as before Ultra took Accurate's size).
        else if ( level.rfind( "ultra@", 0 ) == 0 ) { set.voxel = 12; set.maxAirVoxels = 100000000; in.reverbRays = 4000; set.adaptive = true; set.accurateVoxel = float( std::atof( level.c_str() + 6 ) ); }
        else if ( level == "estimate" ) { set.voxel = 12; set.maxAirVoxels = 100000000; }
        else if ( level == "memory" ) return MemoryMode( path, in );
        else if ( level != "doors" && level != "doors12" ) { std::printf( "level: fast, normal, accurate, preview (beta5 Ultra), ultra, ultra@N, doors, doors12, memory or estimate\n" ); return 2; }
        // "estimate": the estimate job's count (bake_process.cpp EstimateAirCount, with Ultra's zones) and
        // Ultra's cube sizes and air as cl_soundmap.lua UltraSizes predicts them from it.
        if ( level == "estimate" )
        {
            uint64_t air = 0, zoneAir = 0;
            float counted = 0.0f;
            const auto t0 = std::chrono::steady_clock::now();
            if ( !EstimateAirCount( in, air, counted, error, &zoneAir ) ) { std::printf( "estimate FAILED: %s\n", error.c_str() ); return 1; }
            const double seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
            const float c = OpenAirVoxel( set.accurateVoxel, set.maxAirVoxels, AirAt( double( air ), counted, set.accurateVoxel ) );
            const AdaptiveSizes s = PickFineVoxel( c, 12.0f, set.maxAirVoxels, AirAt( double( zoneAir ), counted, c ) );
            const double coarseAir = AirAt( double( air ), counted, c ), fineAir = AirAt( double( zoneAir ), counted, s.fine ) * kZoneFineSlack;
            std::printf( "ESTIMATE %s: counted at %.0f in %.1f s: air %.1f M (zones %.1f M); Ultra %.1f/%.1f: open air %.1f M + zones %.1f M = %.1f M\n", path.c_str(), counted, seconds,
                double( air ) / 1e6, double( zoneAir ) / 1e6, s.fine, c, coarseAir / 1e6, fineAir / 1e6, ( coarseAir + fineAir ) / 1e6 );
            return 0;
        }
        std::string lastStep;
        in.progress = [ & ]( const char* step, float ) { if ( lastStep != step ) { lastStep = step; std::printf( "  %s\n", step ); std::fflush( stdout ); } };
        // "doors": Accurate and Ultra (no rays), and the doors one links and the other doesn't;
        // "doors12": the same with a uniform 12-unit bake in Ultra's place.
        if ( level == "doors" || level == "doors12" )
        {
            BakeInput acc = in, ult = in;
            acc.settings.voxel = 16; acc.settings.maxAirVoxels = 100000000;
            ult.settings.voxel = 12; ult.settings.maxAirVoxels = 100000000; ult.settings.adaptive = level == "doors";
            if ( level == "doors12" ) { ult.settings.maxVoxel = 12; ult.settings.maxAirVoxels = 160000000; }
            SoundMap ma, mu;
            if ( !soundmap::Bake( acc, ma, error ) || !soundmap::Bake( ult, mu, error ) ) { std::printf( "bake FAILED: %s\n", error.c_str() ); return 1; }
            auto linked = []( const SoundMap& m )
            {
                std::vector<char> l( m.doors.size(), 0 );
                for ( const Portal& p : m.portals ) for ( int d : p.doors ) if ( d >= 0 && size_t( d ) < l.size() ) l[ size_t( d ) ] = 1;
                return l;
            };
            const auto la = linked( ma ), lu = linked( mu );
            auto fineAt = [ & ]( Vec3 p )
            {
                if ( mu.coarseScale == 0 ) return true;
                const int x = int( std::floor( ( p.x - mu.origin.x ) / mu.voxel ) ), y = int( std::floor( ( p.y - mu.origin.y ) / mu.voxel ) ), z = int( std::floor( ( p.z - mu.origin.z ) / mu.voxel ) );
                if ( x < 0 || y < 0 || z < 0 || x >= mu.nx || y >= mu.ny || z >= mu.nz || !mu.ZoneBrick( x / kBrick, y / kBrick, z / kBrick ) ) return false;
                uint16_t cubes[ kBrickVoxels ];
                mu.GetBrick( x / kBrick, y / kBrick, z / kBrick, cubes );
                return cubes[ ( x % kBrick ) + kBrick * ( ( y % kBrick ) + kBrick * ( z % kBrick ) ) ] != SoundMap::kCoarseHere;
            };
            int onlyA = 0, onlyU = 0;
            const std::vector<int> leafAxes = DoorLeafAxes( in.doors );
            for ( size_t i = 0; i < in.doors.size() && i < la.size() && i < lu.size(); i++ )
            {
                if ( la[ i ] == lu[ i ] ) continue;
                ( la[ i ] ? onlyA : onlyU )++;
                const Door& d = in.doors[ i ];
                const Vec3 c = ( d.mins + d.maxs ) * 0.5f;
                const int axis = i < leafAxes.size() ? leafAxes[ i ] : DoorLeafAxis( d );
                Vec3 n{ axis == 0 ? 24.0f : 0.0f, axis == 1 ? 24.0f : 0.0f, axis == 2 ? 24.0f : 0.0f };
                const Portal* closest = nullptr;
                float best = 1e30f;
                for ( const Portal& p : mu.portals ) { const Vec3 dd = p.center - c; const float dist = Dot( dd, dd ); if ( dist < best ) { best = dist; closest = &p; } }
                std::printf( "  door %d %s %.0f x %.0f x %.0f at (%.0f, %.0f, %.0f): %s; Ultra fine there %d, rooms %d | %d (Accurate %d | %d); Ultra's nearest portal %.0f away, %.0f x %.0f\n",
                    d.entIndex, d.classname.c_str(), d.maxs.x - d.mins.x, d.maxs.y - d.mins.y, d.maxs.z - d.mins.z, c.x, c.y, c.z, la[ i ] ? "Accurate only" : "Ultra only", fineAt( c ) ? 1 : 0,
                    mu.RegionAt( c - n ), mu.RegionAt( c + n ), ma.RegionAt( c - n ), ma.RegionAt( c + n ), std::sqrt( best ), closest ? closest->width : 0.0f, closest ? closest->height : 0.0f );
            }
            std::printf( "DOORS %s: Accurate links %u, Ultra %u; %d only Accurate, %d only Ultra\n", path.c_str(), ma.stats.doorsLinked, mu.stats.doorsLinked, onlyA, onlyU );
            return 0;
        }
        double shown = 0.0;
        bool memoryOff = false;
        if ( level == "accurate" || level == "ultra" )
        {
            uint64_t air = 0, zoneAir = 0;
            float counted = 0.0f;
            if ( EstimateAirCount( in, air, counted, error, &zoneAir ) ) shown = ShownPeakBytes( level == "ultra", double( air ), counted, double( zoneAir ), set.maxAirVoxels );
        }
        const uint64_t peakLoaded = ProcessPeakBytes();
        SoundMap m;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = soundmap::Bake( in, m, error );
        const double seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - t0 ).count();
        const uint64_t peakBake = ProcessPeakBytes();
        if ( !ok ) { std::printf( "%s %s: bake FAILED after %.1f s: %s\n", path.c_str(), level.c_str(), seconds, error.c_str() ); return 1; }
        int linkedPortals = 0, outdoor = 0;
        double outdoorVoxels = 0.0, allVoxels = 0.0;
        for ( const Portal& p : m.portals ) linkedPortals += p.doors.empty() ? 0 : 1;
        for ( const Region& r : m.regions ) { outdoor += r.outdoor ? 1 : 0; allVoxels += r.voxels; if ( r.outdoor ) outdoorVoxels += r.voxels; }
        std::vector<uint8_t> packed;
        m.Pack( packed );
        SoundMap back;
        const bool unpacked = back.Unpack( packed, error );
        const float coarse = m.coarseScale > 0 ? m.voxel * float( m.coarseScale ) : 0.0f;
        std::printf( "RESULT %s %s: cubes %.2f%s; air %.1f M (zones %.1f M, open air %.1f M); %zu rooms, %u spaces, %zu portals (%d with doors), doors %u of %zu linked, "
                     "%d sealed; outdoor share %.3f; %.1f s; peak %.0f MB (loaded %.0f MB, start %.0f MB); grid %.1f MB; file %.0f KB%s\n",
            path.c_str(), level.c_str(), m.voxel, coarse > 0.0f ? Fmt( "/%.2f", coarse ).c_str() : "", double( m.stats.airVoxels ) / 1e6, double( m.stats.fineAirVoxels ) / 1e6,
            double( m.stats.coarseAirVoxels ) / 1e6, m.regions.size(), m.stats.spaces, m.portals.size(), linkedPortals, m.stats.doorsLinked, m.doors.size(), Sealed( m ),
            allVoxels > 0.0 ? outdoorVoxels / allVoxels : 0.0, seconds, double( peakBake ) / 1e6, double( peakLoaded ) / 1e6, double( peakStart ) / 1e6,
            double( m.MemoryBytes() ) / 1e6, double( packed.size() ) / 1024.0, unpacked ? "" : ( " (UNPACK FAILED: " + error + ")" ).c_str() );
        std::printf( "  grid %d x %d x %d cubes (%.2g);", m.nx, m.ny, m.nz, double( m.nx ) * m.ny * m.nz );
        std::printf( " phases %.1f/%.1f/%.1f/%.1f/%.1f/%.1f/%.1f/%.2f s; %u door cuts, %u areaportals, %u ducts, %u indoor rooms, %llu rescued cubes; doorways the cubes closed: %u from doors, %u from gaps\n", m.stats.phaseSeconds[ 0 ],
            m.stats.phaseSeconds[ 1 ], m.stats.phaseSeconds[ 2 ], m.stats.phaseSeconds[ 3 ], m.stats.phaseSeconds[ 4 ], m.stats.phaseSeconds[ 5 ], m.stats.phaseSeconds[ 6 ],
            m.stats.phaseSeconds[ 7 ], m.stats.doorCuts, m.stats.areaportals, m.stats.ducts, m.stats.indoorRooms, (unsigned long long)m.stats.rescuedVoxels, m.stats.doorways, m.stats.gapDoorways );
        if ( shown > 0.0 )
        {
            const double off = shown / double( std::max<uint64_t>( 1, peakBake ) ) - 1.0;
            std::printf( "MEMORY %s %s: %.0f MB shown before the bake, peak %.0f MB (%+.0f %%)%s\n", path.c_str(), level.c_str(), shown / 1e6, double( peakBake ) / 1e6,
                off * 100.0, std::fabs( off ) <= 0.25 ? "" : ": OFF BY MORE THAN A QUARTER" );
            memoryOff = std::fabs( off ) > 0.25;
        }
        // "list": the biggest rooms (beta9: is the outdoors taken for outdoors?), then
        if ( list )
        {
            std::vector<const Region*> big;
            for ( const Region& r : m.regions ) big.push_back( &r );
            std::sort( big.begin(), big.end(), []( const Region* x, const Region* y ) { return x->voxels > y->voxels; } );
            for ( size_t i = 0; i < std::min<size_t>( 6, big.size() ); i++ )
                std::printf( "  big room %d: %.0f%% of the air, sky %.3f, %s%s, reverb %.2f/%.2f/%.2f s, free path %.0f m\n", int( big[ i ] - m.regions.data() ),
                    100.0 * big[ i ]->voxels / std::max( 1.0, allVoxels ), big[ i ]->skyFraction, big[ i ]->outdoor ? "outdoor" : "not outdoor", big[ i ]->indoor ? ", roofed" : "",
                    big[ i ]->reverbTime[ 0 ], big[ i ]->reverbTime[ 1 ], big[ i ]->reverbTime[ 2 ], big[ i ]->meanFreePath );
            for ( size_t i = 0; i < std::min<size_t>( 6, big.size() ); i++ )
            {
                const Region& r = *big[ i ];
                std::printf( "  its place %d: x %.0f..%.0f y %.0f..%.0f z %.0f..%.0f;", int( &r - m.regions.data() ), r.mins.x, r.maxs.x, r.mins.y, r.maxs.y, r.mins.z, r.maxs.z );
                for ( size_t k = 0; k < std::min<size_t>( 5, r.portals.size() ); k++ )
                {
                    const Portal& p = m.portals[ size_t( r.portals[ k ] ) ];
                    std::printf( " to %d by %.0f x %.0f at (%.0f, %.0f, %.0f)", p.a == int( &r - m.regions.data() ) ? p.b : p.a, p.width, p.height, p.center.x, p.center.y, p.center.z );
                }
                std::printf( "\n" );
            }
        }
        // the doors not linked to a doorway (their box, the rooms on both sides, the nearest
        // portal), then the rooms without one.
        if ( list )
        {
            std::vector<char> linked( m.doors.size(), 0 );
            for ( const Portal& p : m.portals ) for ( int d : p.doors ) if ( d >= 0 && size_t( d ) < linked.size() ) linked[ size_t( d ) ] = 1;
            const std::vector<int> axes = DoorLeafAxes( m.doors );
            for ( size_t d = 0; d < m.doors.size(); d++ )
            {
                if ( linked[ d ] ) continue;
                const Door& door = m.doors[ d ];
                const Vec3 c = ( door.mins + door.maxs ) * 0.5f;
                const int axis = d < axes.size() ? axes[ d ] : -1;
                const Vec3 n{ axis == 0 ? 32.0f : 0.0f, axis == 1 ? 32.0f : 0.0f, axis == 2 ? 32.0f : 0.0f };
                const Portal* closest = nullptr;
                float best = 1e30f;
                for ( const Portal& p : m.portals ) { const Vec3 dd = p.center - c; const float dist = Dot( dd, dd ); if ( dist < best ) { best = dist; closest = &p; } }
                std::printf( "  unlinked door %d %s %.0f x %.0f x %.0f at (%.0f, %.0f, %.0f) axis %d: rooms %d | %d; nearest portal %.0f away, %.0f x %.0f, normal (%.1f %.1f %.1f)\n",
                    door.entIndex, door.classname.c_str(), door.maxs.x - door.mins.x, door.maxs.y - door.mins.y, door.maxs.z - door.mins.z, c.x, c.y, c.z, axis,
                    axis >= 0 ? m.RegionAt( c - n ) : -2, axis >= 0 ? m.RegionAt( c + n ) : -2, std::sqrt( best ), closest ? closest->width : 0.0f, closest ? closest->height : 0.0f,
                    closest ? closest->normal.x : 0.0f, closest ? closest->normal.y : 0.0f, closest ? closest->normal.z : 0.0f );
            }
        }
        // ... the rooms without a doorway (where they are, how big, fine or coarse there).
        if ( list )
            for ( size_t r = 0; r < m.regions.size(); r++ )
            {
                const Region& g = m.regions[ r ];
                if ( !g.portals.empty() ) continue;
                const Vec3 c = g.centroid;
                const int x = int( std::floor( ( c.x - m.origin.x ) / m.voxel ) ), y = int( std::floor( ( c.y - m.origin.y ) / m.voxel ) ), z = int( std::floor( ( c.z - m.origin.z ) / m.voxel ) );
                bool fine = m.coarseScale == 0;
                if ( !fine && x >= 0 && y >= 0 && z >= 0 && x < m.nx && y < m.ny && z < m.nz && m.ZoneBrick( x / kBrick, y / kBrick, z / kBrick ) )
                {
                    uint16_t cubes[ kBrickVoxels ];
                    m.GetBrick( x / kBrick, y / kBrick, z / kBrick, cubes );
                    fine = cubes[ ( x % kBrick ) + kBrick * ( ( y % kBrick ) + kBrick * ( z % kBrick ) ) ] != SoundMap::kCoarseHere;
                }
                std::printf( "  sealed room %zu at (%.0f, %.0f, %.0f), %.0f x %.0f x %.0f, %u cubes, %.1f m3%s%s%s\n", r, c.x, c.y, c.z, g.maxs.x - g.mins.x, g.maxs.y - g.mins.y,
                    g.maxs.z - g.mins.z, g.voxels, g.volume, g.indoor ? ", indoors" : ", outdoors", g.duct ? ", duct" : "", fine ? ", fine there" : ", coarse there" );
            }
        return memoryOff ? 1 : 0;
    }
}
