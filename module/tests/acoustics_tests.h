#pragma once

// Round 12, stage B (the acoustics work): reverb times measured with rays in the bake
// (soundmap/room_rays.h) against analytic Eyring, and the duct model for ways (propagation.h,
// DuctSpread). Included by soundmap_tests.cpp, which provides Check, Fmt, Scene, Box and HallwayScene.

#include "soundmap/room_rays.h"

namespace r12acoustics
{
    constexpr float kU = 1.0f / 0.0254f;   // units per metre

    inline double EyringBox( double lx, double ly, double lz, double alpha )
    {
        const double v = lx * ly * lz, s = 2.0 * ( lx * ly + lx * lz + ly * lz );
        return 0.161 * v / ( -s * std::log( 1.0 - alpha ) + 4.0 * double( kAirEnergyPerMetre[ 1 ] ) * v );
    }

    // The bake of a scene with the ray reverb (Scene::Bake has no ray count).
    inline bool BakeRays( Scene& s, SoundMap& out, std::vector<Vec3> seeds, int rays, float voxel = 24.0f, float cap = 1024.0f )
    {
        s.Finish();
        BakeInput in;
        in.world = s.world.get();
        in.materials = s.materials;
        in.seeds = std::move( seeds );
        in.settings.voxel = voxel;
        in.settings.maxVoxel = voxel;
        in.settings.capHeight = cap;
        in.reverbRays = rays;
        std::string error;
        const bool ok = soundmap::Bake( in, out, error );
        if ( !ok ) std::printf( "    bake failed: %s\n", error.c_str() );
        return ok;
    }

    // A slab turned `deg` about z round (0, 0): local box lo..hi.
    inline geo::ConvexSolid TurnedBox( float deg, Vec3 lo, Vec3 hi )
    {
        const float a = deg * 3.14159265f / 180.0f, ca = std::cos( a ), sa = std::sin( a );
        const Vec3 ux{ ca, sa, 0 }, uy{ -sa, ca, 0 };
        geo::ConvexSolid b;
        b.planes = { { ux, hi.x }, { ux * -1.0f, -lo.x }, { uy, hi.y }, { uy * -1.0f, -lo.y }, { { 0, 0, 1 }, hi.z }, { { 0, 0, -1 }, -lo.z } };
        b.mins = { 1e9f, 1e9f, lo.z };
        b.maxs = { -1e9f, -1e9f, hi.z };
        for ( float x : { lo.x, hi.x } )
            for ( float y : { lo.y, hi.y } )
            {
                const Vec3 p = ux * x + uy * y;
                b.mins = { std::min( b.mins.x, p.x ), std::min( b.mins.y, p.y ), lo.z };
                b.maxs = { std::max( b.maxs.x, p.x ), std::max( b.maxs.y, p.y ), hi.z };
            }
        b.surface = 0;
        return b;
    }

    // B4: reverb times measured with rays (2,000 per space, about 24 mean free paths each).
    inline void TestRayReverb()
    {
        std::puts( "reverb times measured with rays (round 12, B4)" );
        // A closed office, 10 x 8 x 4 m, absorption 0.2, scattering 0.3 (the game's materials).
        {
            Scene s( 0.2f );
            s.materials[ 0 ].scattering = 0.3f;
            s.Shell( { 0, 0, 0 }, { 10 * kU, 8 * kU, 4 * kU } );
            SoundMap plain, rays, again;
            const Vec3 at{ 5 * kU, 4 * kU, 64 };
            const bool ok = s.Bake( plain, { at } ) && BakeRays( s, rays, { at }, 2000 ) && BakeRays( s, again, { at }, 2000 );
            const double eyring = EyringBox( 10, 8, 4, 0.2 );
            const float voxel = ok ? plain.regions[ 0 ].reverbTime[ 1 ] : 0.0f, ray = ok ? rays.regions[ 0 ].reverbTime[ 1 ] : 0.0f;
            Check( ok && std::fabs( ray - eyring ) / eyring < 0.10, Fmt( "a closed office rings %.2f s by rays (Eyring %.2f s, the cubes' Eyring %.2f s; a long ray trace 0.78 s)", ray, eyring, voxel ) );
            bool same = ok;
            for ( int b = 0; b < 3 && ok; b++ ) same = same && rays.regions[ 0 ].reverbTime[ b ] == again.regions[ 0 ].reverbTime[ b ];
            Check( same, "the same bake measures the same times (no dependence on threads)" );
        }
        // The same kind of room turned 30 degrees: every wall a staircase of cubes, which counts too
        // much surface, so the cubes' Eyring rings short; the rays see the real walls.
        {
            Scene s( 0.1f );
            s.materials[ 0 ].scattering = 0.3f;
            const float t = 16, hx = 5 * kU, hy = 4 * kU, h = 4 * kU;
            s.world->solids.push_back( TurnedBox( 30, { -hx - t, -hy - t, -t }, { hx + t, hy + t, 0 } ) );
            s.world->solids.push_back( TurnedBox( 30, { -hx - t, -hy - t, h }, { hx + t, hy + t, h + t } ) );
            s.world->solids.push_back( TurnedBox( 30, { -hx - t, -hy - t, 0 }, { -hx, hy + t, h } ) );
            s.world->solids.push_back( TurnedBox( 30, { hx, -hy - t, 0 }, { hx + t, hy + t, h } ) );
            s.world->solids.push_back( TurnedBox( 30, { -hx, -hy - t, 0 }, { hx, -hy, h } ) );
            s.world->solids.push_back( TurnedBox( 30, { -hx, hy, 0 }, { hx, hy + t, h } ) );
            SoundMap plain, rays;
            const Vec3 at{ 0, 0, 64 };
            const bool ok = s.Bake( plain, { at } ) && BakeRays( s, rays, { at }, 2000 );
            const double eyring = EyringBox( 10, 8, 4, 0.1 );
            const int r = ok ? rays.RegionAt( at ) : -1, rp = ok ? plain.RegionAt( at ) : -1;
            const double ray = r >= 0 ? rays.regions[ size_t( r ) ].reverbTime[ 1 ] : 0.0, voxel = rp >= 0 ? plain.regions[ size_t( rp ) ].reverbTime[ 1 ] : 0.0;
            const double eRay = std::fabs( ray - eyring ) / eyring, eVoxel = std::fabs( voxel - eyring ) / eyring;
            Check( ok && eRay < 0.06 && eRay < eVoxel, Fmt( "a room turned 30 degrees rings %.2f s by rays, %+.0f %% off Eyring %.2f s (the cubes: %.2f s, %+.0f %%)", ray, 100.0 * ( ray - eyring ) / eyring, eyring,
                voxel, 100.0 * ( voxel - eyring ) / eyring ) );
        }
        // A low garage, 30 x 30 x 3 m: hard floor and walls, an absorbing ceiling. Sound running
        // between the walls rarely meets the ceiling, so it rings longer than Eyring's even mix
        // says (a long ray trace: 1.57 s against 0.97).
        {
            Scene s( 0.05f );
            s.world->surfaces = { "walls", "sky", "floor", "ceiling" };
            s.world->surfaceMaterial = { 0, 1, 2, 3 };
            AcousticMaterial floor = s.materials[ 0 ], ceiling = s.materials[ 0 ];
            floor.name = "floor";
            ceiling.name = "ceiling";
            for ( int b = 0; b < 3; b++ ) { floor.absorption[ b ] = 0.02f; ceiling.absorption[ b ] = 0.4f; }
            s.materials.push_back( floor );
            s.materials.push_back( ceiling );
            for ( AcousticMaterial& m : s.materials ) m.scattering = m.name == "sky" ? 0.0f : 0.3f;
            const float L = 30 * kU, H = 3 * kU, t = 16;
            s.Add( { -t, -t, -t }, { L + t, L + t, 0 }, 2 );
            s.Add( { -t, -t, H }, { L + t, L + t, H + t }, 3 );
            s.Add( { -t, -t, 0 }, { 0, L + t, H }, 0 );
            s.Add( { L, -t, 0 }, { L + t, L + t, H }, 0 );
            s.Add( { 0, -t, 0 }, { L, 0, H }, 0 );
            s.Add( { 0, L, 0 }, { L, L + t, H }, 0 );
            SoundMap plain, rays;
            const Vec3 at{ L * 0.5f, L * 0.5f, 64 };
            const bool ok = s.Bake( plain, { at } ) && BakeRays( s, rays, { at }, 2000 );
            const double v = 30.0 * 30 * 3, sf = 900, sw = 4 * 30 * 3, area = 2 * sf + sw, a = ( sf * 0.02 + sf * 0.4 + sw * 0.05 ) / area;
            const double eyring = 0.161 * v / ( -area * std::log( 1 - a ) + 4 * double( kAirEnergyPerMetre[ 1 ] ) * v );
            const int r = ok ? rays.RegionAt( at ) : -1;
            const double ray = r >= 0 ? rays.regions[ size_t( r ) ].reverbTime[ 1 ] : 0.0;
            Check( ok && ray > 1.1 * eyring && ray < 1.9 * eyring, Fmt( "a low garage with an absorbing ceiling rings %.2f s by rays, longer than Eyring's %.2f s", ray, eyring ) );
        }
        // Open ground: the outdoors keeps its analytic time (rays there measure transit, not ringing).
        {
            Scene s;
            s.Add( { -4000, -4000, -64 }, { 4000, 4000, 0 } );
            s.Add( { -4100, -4100, -64 }, { -4000, 4100, 4000 }, 1 );
            s.Add( { 4000, -4100, -64 }, { 4100, 4100, 4000 }, 1 );
            s.Add( { -4000, -4100, -64 }, { 4000, -4000, 4000 }, 1 );
            s.Add( { -4000, 4000, -64 }, { 4000, 4100, 4000 }, 1 );
            s.Add( { -4100, -4100, 4000 }, { 4100, 4100, 4100 }, 1 );
            s.Add( { 0, 0, 0 }, { 400, 400, 300 } );
            BakeSettings set;
            set.capHeight = 512;
            SoundMap plain, rays;
            const bool ok = s.Bake( plain, { { -2000, -2000, 64 } }, {}, set ) && BakeRays( s, rays, { { -2000, -2000, 64 } }, 2000, 24.0f, 512.0f );
            bool kept = ok && plain.regions.size() == rays.regions.size();
            for ( size_t i = 0; kept && i < rays.regions.size(); i++ )
                if ( rays.regions[ i ].outdoor ) kept = rays.regions[ i ].reverbTime[ 1 ] == plain.regions[ i ].reverbTime[ 1 ];
            Check( kept, Fmt( "outdoors keeps its analytic time (%.2f s)", ok && !rays.regions.empty() ? rays.regions[ 0 ].reverbTime[ 1 ] : 0.0f ) );
        }
    }

    // A room with a W x W duct leaving its east wall: runs of about 256 u, turning north, east,
    // north..., a dead end (corners.md part D). The source sits at the far end.
    struct Duct { Vec3 source, mouth; std::vector<Vec3> listeners; };
    inline Duct DuctScene( Scene& s, float W, int bends, float run = 256.0f )
    {
        Duct d;
        const float t = 16.0f, zv = 96.0f;
        const Vec3 lo{ -640, -320, 0 }, hi{ 0, 320, 224 };
        s.Add( { lo.x - t, lo.y - t, lo.z - t }, { hi.x + t, hi.y + t, lo.z } );
        s.Add( { lo.x - t, lo.y - t, hi.z }, { hi.x + t, hi.y + t, hi.z + t } );
        s.Add( { lo.x - t, lo.y - t, lo.z }, { lo.x, hi.y + t, hi.z } );
        s.Add( { lo.x, lo.y - t, lo.z }, { hi.x, lo.y, hi.z } );
        s.Add( { lo.x, hi.y, lo.z }, { hi.x, hi.y + t, hi.z } );
        s.Add( { 0, lo.y - t, lo.z - t }, { t, -W * 0.5f, hi.z + t } );
        s.Add( { 0, W * 0.5f, lo.z - t }, { t, hi.y + t, hi.z + t } );
        s.Add( { 0, -W * 0.5f, lo.z - t }, { t, W * 0.5f, zv } );
        s.Add( { 0, -W * 0.5f, zv + W }, { t, W * 0.5f, hi.z + t } );
        std::vector<std::pair<int, int>> cells{ { 0, 0 } };
        const int n = std::max( 1, int( std::lround( run / W ) ) );
        int ci = 0, cj = 0;
        for ( int seg = 0; seg <= bends; seg++ )
            for ( int k = 0; k < n; k++ )
            {
                ci += seg % 2 == 0 ? 1 : 0;
                cj += seg % 2 == 0 ? 0 : 1;
                cells.push_back( { ci, cj } );
            }
        auto has = [ & ]( int i, int j ) { return std::find( cells.begin(), cells.end(), std::make_pair( i, j ) ) != cells.end(); };
        for ( size_t k = 0; k < cells.size(); k++ )
        {
            const int i = cells[ k ].first, j = cells[ k ].second;
            const float x0 = float( i ) * W, x1 = x0 + W, y0 = ( float( j ) - 0.5f ) * W, y1 = y0 + W, z0 = zv, z1 = zv + W;
            s.Add( { x0 - t, y0 - t, z0 - t }, { x1 + t, y1 + t, z0 } );
            s.Add( { x0 - t, y0 - t, z1 }, { x1 + t, y1 + t, z1 + t } );
            if ( !has( i + 1, j ) ) s.Add( { x1, y0 - t, z0 }, { x1 + t, y1 + t, z1 } );
            if ( !has( i - 1, j ) && k != 0 ) s.Add( { x0 - t, y0 - t, z0 }, { x0, y1 + t, z1 } );
            if ( !has( i, j + 1 ) ) s.Add( { x0 - t, y1, z0 }, { x1 + t, y1 + t, z1 } );
            if ( !has( i, j - 1 ) ) s.Add( { x0 - t, y0 - t, z0 }, { x1 + t, y0, z1 } );
        }
        d.source = { ( float( cells.back().first ) + 0.5f ) * W, float( cells.back().second ) * W, zv + std::min( 10.0f, W * 0.3f ) };
        d.mouth = { 0, 0, zv + W * 0.5f };
        d.listeners = { { -48, 0, zv + W * 0.5f }, { -200, 0, 64 }, { -200, 250, 64 } };
        return d;
    }

    // The ways' part of RenderVoice for one band: energy sum, dB re the sound at 1 m.
    inline double WayDb( const Propagation& p, Vec3 l, Vec3 s, int level, int band )
    {
        const DistanceSettings ds;
        const Vec3 d = l - s;
        const float straight = std::max( 1.0f, std::sqrt( Dot( d, d ) ) );
        double e = 0.0;
        for ( int w = 0; w < p.wayCount; w++ )
        {
            const Way& way = p.ways[ w ];
            const float amp = WayGain( UnitsToMetres( straight ), UnitsToMetres( way.length ), UnitsToMetres( way.spread ), level, ds ) * std::min( 1.0f, 1.41f * std::pow( 10.0f, -way.loss[ band ] / 20.0f ) );
            e += double( amp ) * amp;
        }
        return 10.0 * std::log10( std::max( 1e-18, e ) );
    }

    // Marks the regions inside x0..x1 as a duct of cross-section S (where the bake didn't); returns
    // how many the bake had marked.
    inline int MarkDuct( SoundMap& m, float x0, float x1, float crossM2 )
    {
        int marked = 0;
        for ( Region& r : m.regions )
        {
            const bool inside = r.centroid.x > x0 && r.centroid.x < x1;
            marked += r.duct ? 1 : 0;
            r.duct = inside;
            if ( inside && r.crossSection <= 0.0f ) r.crossSection = crossM2;
        }
        return marked;
    }

    // B3: the duct model. Ways inside a duct don't spread, lose a little per metre and per bend,
    // and follow the duct; ordinary rooms are unchanged.
    inline void TestDuctWays()
    {
        std::puts( "the duct model (round 12, B3; corners.md F8)" );
        {
            const DuctLegSpread fromInside[ 2 ] = { { 400.0f, 10.0f }, { 100.0f, 0.0f } };
            const DuctLegSpread intoIt[ 2 ] = { { 50.0f, 0.0f }, { 400.0f, 10.0f } };
            const DuctLegSpread through[ 3 ] = { { 50.0f, 0.0f }, { 400.0f, 10.0f }, { 100.0f, 0.0f } };
            const DuctLegSpread open[ 2 ] = { { 50.0f, 0.0f }, { 100.0f, 0.0f } };
            const float a = DuctSpread( fromInside, 2 ), b = DuctSpread( intoIt, 2 ), c = DuctSpread( through, 3 ), o = DuctSpread( open, 2 );
            Check( a == 110.0f && b == 50.0f && std::fabs( c - 550.0f ) < 0.01f && o == 150.0f,
                Fmt( "spreading: from inside a duct r0 + mouth distance (%.0f), into one the distance to its mouth (%.0f), through one d1 (r0 + d2) / r0 (%.0f), open air the length (%.0f)", a, b, c, o ) );
        }
        // The grenade at the end of a 48-unit duct with 2 bends (19.5 m), you in the room.
        for ( float voxel : { 16.0f, 24.0f } )
        {
            Scene s( 0.05f );
            const float W = 48.0f;
            const Duct d = DuctScene( s, W, 2 );
            BakeSettings set;
            set.voxel = voxel;
            set.maxVoxel = voxel;
            SoundMap map;
            if ( !s.Bake( map, { { -320, 0, 64 } }, {}, set ) ) { Check( false, "duct scene bakes" ); continue; }
            SoundMap plain = map, ducts = map;
            for ( Region& r : plain.regions ) r.duct = false;
            const int bakeMarked = MarkDuct( ducts, 8.0f, 1e9f, UnitsToMetres( W ) * UnitsToMetres( W ) );
            const Propagator before( plain ), after( ducts );
            const Vec3 l = d.listeners[ 0 ];
            const Propagation pb = before.Compute( l, d.source ), pa = after.Compute( l, d.source );
            if ( !pb.valid || !pa.valid || pb.wayCount == 0 || pa.wayCount == 0 ) { Check( false, Fmt( "voxel %.0f: the duct has ways (sound room %d)", voxel, pb.sourceRegion ) ); continue; }
            const Way& wb = pb.ways[ 0 ];
            const Way& wa = pa.ways[ 0 ];
            const double b75 = WayDb( pb, l, d.source, 75, 1 ), a75 = WayDb( pa, l, d.source, 75, 1 ), b140 = WayDb( pb, l, d.source, 140, 1 ), a140 = WayDb( pa, l, d.source, 140, 1 );
            const double b140h = WayDb( pb, l, d.source, 140, 2 ), a140h = WayDb( pa, l, d.source, 140, 2 );
            std::printf( "    voxel %.0f: %zu rooms (%d marked as ducts by the bake); way %.1f -> %.1f m long, spreading %.1f -> %.1f m, loss mid %.1f -> %.1f dB, high %.1f -> %.1f dB\n", voxel, map.regions.size(), bakeMarked,
                UnitsToMetres( wb.length ), UnitsToMetres( wa.length ), UnitsToMetres( wb.spread ), UnitsToMetres( wa.spread ), wb.loss[ 1 ], wa.loss[ 1 ], wb.loss[ 2 ], wa.loss[ 2 ] );
            Check( a75 - b75 >= 6.0 && wa.spread < 0.5f * wb.spread, Fmt( "voxel %.0f: a level-75 grenade 1.2 m from the vent's mouth: %.1f -> %.1f dB (no spreading in the duct)", voxel, b75, a75 ) );
            Check( wa.length >= wb.length && UnitsToMetres( wa.length ) >= 18.0f, Fmt( "voxel %.0f: the way follows the duct: %.1f m (was %.1f m, through its walls; the duct is 19.5 m)", voxel, UnitsToMetres( wa.length ), UnitsToMetres( wb.length ) ) );
            Check( wa.loss[ 1 ] > 3.0f && wa.loss[ 1 ] < 12.0f && wa.loss[ 2 ] < 16.0f, Fmt( "voxel %.0f: its 2 bends and 19 m cost %.1f dB mid, %.1f dB high (level 140: %.1f -> %.1f dB mid, %.1f -> %.1f dB high)", voxel, wa.loss[ 1 ], wa.loss[ 2 ],
                b140, a140, b140h, a140h ) );
            // The other way round: the sound in the room, you at the duct's far end.
            const Vec3 src{ -200, 0, 64 };
            const Propagation qb = before.Compute( d.source, src ), qa = after.Compute( d.source, src );
            if ( qb.wayCount && qa.wayCount )
            {
                const double q75b = WayDb( qb, d.source, src, 75, 1 ), q75a = WayDb( qa, d.source, src, 75, 1 );
                const Vec3 toMouth = d.mouth - src;
                Check( qa.ways[ 0 ].spread <= std::sqrt( Dot( toMouth, toMouth ) ) + 4.0f * voxel && q75a - q75b >= 6.0,
                    Fmt( "voxel %.0f: you at the duct's end hear a level-75 sound 5 m from its mouth at %.1f dB (was %.1f): it spreads %.1f m, to the mouth", voxel, q75a, q75b, UnitsToMetres( qa.ways[ 0 ].spread ) ) );
            }
        }
        // Room to room through a 64-unit duct, 13 m long (TestBakeScenes' sealed rooms): the mouth
        // takes only what reaches it, so this carries less than an open way of that length would.
        {
            Scene t;
            const float g = 64, cy = 200, cz = 88;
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
            SoundMap plain = m, ducts = m;
            for ( Region& r : plain.regions ) r.duct = false;
            MarkDuct( ducts, 400.0f, 928.0f, UnitsToMetres( g ) * UnitsToMetres( g ) );
            const Propagator before( plain ), after( ducts );
            const Vec3 l{ 1128, 200, 64 }, src{ 200, 200, 64 };
            const Propagation pb = before.Compute( l, src ), pa = after.Compute( l, src );
            const bool ways = ok && pb.wayCount > 0 && pa.wayCount > 0;
            Check( ways && pa.ways[ 0 ].spread > pa.ways[ 0 ].length, Fmt( "room to room through a vent: spreading %.1f m for a %.1f m way (level 75: %.1f -> %.1f dB, level 140: %.1f -> %.1f dB)",
                ways ? UnitsToMetres( pa.ways[ 0 ].spread ) : 0.0f, ways ? UnitsToMetres( pa.ways[ 0 ].length ) : 0.0f, ways ? WayDb( pb, l, src, 75, 1 ) : 0.0, ways ? WayDb( pa, l, src, 75, 1 ) : 0.0,
                ways ? WayDb( pb, l, src, 140, 1 ) : 0.0, ways ? WayDb( pa, l, src, 140, 1 ) : 0.0 ) );
            // How much quieter than an open way of the same length: what the small mouth catches
            // (20 log10 of the spreading over the length), once. Until beta8 a level-75 sound paid it
            // more than twice (by the steeper distance law, the detour and the range fade: 24 dB).
            const double expected = ways ? 20.0 * std::log10( pa.ways[ 0 ].spread / pa.ways[ 0 ].length ) : 0.0;
            const double cost75 = ways ? WayDb( pb, l, src, 75, 1 ) - WayDb( pa, l, src, 75, 1 ) : 0.0, cost140 = ways ? WayDb( pb, l, src, 140, 1 ) - WayDb( pa, l, src, 140, 1 ) : 0.0;
            Check( ways && std::fabs( cost75 - expected ) < 3.0 && std::fabs( cost140 - expected ) < 3.0,
                Fmt( "the vent's mouth costs a voice %.1f dB and a gunshot %.1f dB (physics: %.1f dB)", cost75, cost140, expected ) );
            // The reverberant sound: what the first room puts into its mouth comes out of the other,
            // less the duct's 0.15 dB/m.
            if ( ways )
            {
                const Region* duct = nullptr;
                for ( const Region& r : ducts.regions ) if ( r.duct ) duct = &r;
                const double source = pa.sourceRoomReverberant[ 1 ], mouth = pa.neighborReverberant[ 1 ];
                const double lossDb = 10.0 * std::log10( source / std::max( 1e-12, mouth ) ), beforeDb = 10.0 * std::log10( pb.sourceRoomReverberant[ 1 ] / std::max( 1e-12f, pb.neighborReverberant[ 1 ] ) );
                Check( duct && lossDb > 0.5 && lossDb < 4.0, Fmt( "the first room's reverb comes out of the vent %.1f dB down (as a small room: %.1f dB); your room gets %.1f dB of it (was %.1f)",
                    lossDb, beforeDb, 10.0 * std::log10( std::max( 1e-12f, pa.reverberant[ 1 ] ) / source ), 10.0 * std::log10( std::max( 1e-12f, pb.reverberant[ 1 ] ) / pb.sourceRoomReverberant[ 1 ] ) ) );
            }
        }
        // Ordinary rooms: no ducts, and every way spreads over its length, as before.
        {
            Scene t( 0.1f );
            HallwayScene( t, 1600, 5 );
            SoundMap m;
            const bool ok = t.Bake( m, { { 200, 200, 64 }, { 2232, 200, 64 } } );
            const Propagator p( m );
            int ducts = 0, ways = 0, same = 0;
            for ( size_t r = 0; r < m.regions.size(); r++ ) ducts += p.IsDuct( int( r ) ) ? 1 : 0;
            for ( const Vec3 l : { Vec3{ 2232, 200, 64 }, Vec3{ 1000, 200, 64 }, Vec3{ 900, 400, 64 } } )
            {
                const Propagation r = p.Compute( l, { 200, 200, 64 } );
                for ( int w = 0; w < r.wayCount; w++ ) { ways++; same += r.ways[ w ].spread == r.ways[ w ].length ? 1 : 0; }
            }
            Check( ok && ducts == 0 && ways > 0 && same == ways, Fmt( "a hallway with side rooms has no ducts, and its %d ways spread over their own length (%d)", ways, same ) );
        }
    }
}
