#pragma once

// Walls and floors that carry sound (plan P3; acoustics/wall_sound.h). Included by soundmap_tests.cpp.

#include "acoustics/wall_sound.h"
#include "acoustics/way_round.h"

namespace walltests
{
    // Four sealed rooms: yours (x 0..400, z 0..144), one behind the wall (x 416..816), and one over
    // each. Nothing joins them. `hollow`: the wall is two 8-unit ones, 16 units apart.
    Scene House( bool hollow = false )
    {
        Scene s( 0.1f );
        s.Shell( { 0, 0, 0 }, { 816, 400, 304 } );
        s.Add( { 0, 0, 144 }, { 816, 400, 160 } );
        for ( float z : { 0.0f, 160.0f } )
        {
            if ( hollow )
            {
                s.Add( { 392, 0, z }, { 400, 400, z + 144 } );
                s.Add( { 416, 0, z }, { 424, 400, z + 144 } );
            }
            else s.Add( { 400, 0, z }, { 416, 400, z + 144 } );
        }
        return s;
    }
    // The same house with real concrete, a doorway in each wall and a stairwell in the far corner:
    // everything can be reached, so a blocked sound keeps nothing but what the walls let through.
    Scene Joined()
    {
        Scene s( 0.07f );
        const float through[ 3 ] = { 0.015f, 0.002f, 0.001f };
        for ( int b = 0; b < 3; b++ ) s.materials[ 0 ].transmission[ b ] = through[ b ];
        s.materials[ 0 ].referenceMetres = 0.2f;
        s.Shell( { 0, 0, 0 }, { 816, 400, 304 } );
        s.Add( { 0, 0, 144 }, { 700, 400, 160 } );
        s.Add( { 700, 100, 144 }, { 816, 400, 160 } );
        for ( float z : { 0.0f, 160.0f } )
        {
            s.Add( { 400, 60, z }, { 416, 400, z + 144 } );
            s.Add( { 400, 0, z + 100 }, { 416, 60, z + 144 } );
        }
        return s;
    }
    const std::vector<Vec3> kSeeds{ { 200, 200, 64 }, { 600, 200, 64 }, { 200, 200, 224 }, { 600, 200, 224 } };

    float Degrees( Vec3 a, Vec3 b ) { return std::acos( std::clamp( Dot( a, b ) / std::sqrt( std::max( 1e-12f, Dot( a, a ) * Dot( b, b ) ) ), -1.0f, 1.0f ) ) * 57.29578f; }
    int SpaceOf( const SoundMap& m, Vec3 p ) { const int r = m.RegionAt( p ); return r < 0 ? -1 : m.regions[ size_t( r ) ].space; }

    void TestLook()
    {
        std::puts( "walls and floors: which rooms lie behind them" );
        Scene s = House();
        SoundMap m;
        if ( !s.Bake( m, kSeeds ) || m.regions.size() != 4 ) { Check( false, Fmt( "four sealed rooms (%zu)", m.regions.size() ) ); return; }
        const auto clear = [ & ]( Vec3 a, Vec3 b ) { return s.world->FirstHit( a, b ) >= 0.999f; };
        const Vec3 you{ 370, 330, 64 };
        const int mine = SpaceOf( m, you ), beside = SpaceOf( m, { 600, 200, 64 } ), above = SpaceOf( m, { 200, 200, 224 } );
        std::vector<walls::Ray> rays;
        const auto t0 = std::chrono::steady_clock::now();
        for ( int k = 0; k < 20; k++ ) walls::Look( *s.world, s.materials, m, you, mine, clear, rays );
        const double us = std::chrono::duration<double, std::micro>( std::chrono::steady_clock::now() - t0 ).count() / 20.0;
        int toBeside = 0, toAbove = 0, wrong = 0;
        float expect[ 3 ], worst = 0.0f;
        MaterialTransmission( s.materials[ 0 ], UnitsToMetres( 16.0f ), expect );
        for ( const walls::Ray& r : rays )
        {
            if ( r.space < 0 ) continue;
            if ( r.space == beside && r.normal.x < -0.9f ) toBeside++;
            else if ( r.space == above && r.normal.z < -0.9f ) toAbove++;
            else wrong++;
            worst = std::max( worst, std::fabs( r.passes[ 1 ] / expect[ 1 ] - 1.0f ) );
        }
        Check( toBeside > 15 && toAbove > 25 && wrong == 0 && worst < 0.02f && us < 2000.0,
            Fmt( "the room behind the wall by %d rays, the one above by %d, %d wrong; the wall lets through what 16 units do (within %.1f %%), %.0f us a look", toBeside, toAbove, wrong, worst * 100.0f, us ) );

        // A sound deep in the far corner next door: from the wall, not from the corner.
        const Vec3 corner{ 790, 30, 40 };
        const soundmap::WallSound next = walls::Hear( rays, beside, you, corner, clear );
        const float offWall = Degrees( next.dir, { 1, 0, 0 } ), offCorner = Degrees( next.dir, corner - you );
        Check( next.heard && offWall < 15.0f && offCorner > 20.0f && next.focus > 0.5f && next.focus < 0.95f && !next.contact,
            Fmt( "next door's ringing comes from the wall (%.0f degrees off it, %.0f off the sound itself), wide (focus %.2f)", offWall, offCorner, next.focus ) );

        // A step on the floor above, and a voice up there.
        const Vec3 step{ 250, 300, 162 };
        const soundmap::WallSound foot = walls::Hear( rays, above, you, step, clear ), voice = walls::Hear( rays, above, you, { 250, 300, 224 }, clear );
        const Vec3 off = foot.contactFrom - Vec3{ 250, 300, 144 };
        Check( foot.contact && std::sqrt( Dot( off, off ) ) < 0.5f && !voice.contact && voice.heard,
            Fmt( "a step above comes from the ceiling right under it (%.1f units off), a voice there only through the air", std::sqrt( Dot( off, off ) ) ) );
        const soundmap::WallSound none = walls::Hear( rays, mine, you, { 100, 100, 64 }, clear );
        Check( !none.heard && !none.contact, "a sound in your own room has no wall part" );

        // A hollow wall counts both its halves; a pillar in the room is no wall to another room.
        Scene h = House( true );
        h.Add( { 180, 180, 0 }, { 220, 220, 144 } );
        SoundMap hm;
        const bool baked = h.Bake( hm, kSeeds );
        const auto hclear = [ & ]( Vec3 a, Vec3 b ) { return h.world->FirstHit( a, b ) >= 0.999f; };
        std::vector<walls::Ray> hrays;
        if ( baked ) walls::Look( *h.world, h.materials, hm, you, SpaceOf( hm, you ), hclear, hrays );
        float half[ 3 ];
        MaterialTransmission( h.materials[ 0 ], UnitsToMetres( 8.0f ), half );
        int hollow = 0, pillar = 0;
        for ( const walls::Ray& r : hrays )
        {
            if ( r.space >= 0 && r.normal.x < -0.9f && r.layers == 2 && std::fabs( r.passes[ 1 ] / ( half[ 1 ] * half[ 1 ] ) - 1.0f ) < 0.02f ) hollow++;
            if ( r.space >= 0 && r.point.x > 170 && r.point.x < 230 && r.point.y > 170 && r.point.y < 230 && r.point.z > 1 && r.point.z < 143 ) pillar++;
        }
        Check( baked && hollow > 15 && pillar == 0, Fmt( "a hollow wall counts as two (%d rays), a pillar as none (%d)", hollow, pillar ) );
    }

    // What a look round finds besides plain walls: a room beyond the one you see through a doorway, a
    // yard under the sky, and a wall clad on both sides.
    void TestLookFurther()
    {
        std::puts( "walls: through a doorway, outdoors, and clad on both sides" );
        {
            // You | doorway | the next room | shut off | the third.
            Scene s( 0.1f );
            s.Shell( { 0, 0, 0 }, { 1232, 400, 144 } );
            s.Add( { 400, 260, 0 }, { 416, 400, 144 } );
            s.Add( { 400, 0, 0 }, { 416, 200, 144 } );
            s.Add( { 400, 200, 100 }, { 416, 260, 144 } );
            s.Add( { 816, 0, 0 }, { 832, 400, 144 } );
            SoundMap m;
            if ( !s.Bake( m, { { 200, 200, 64 }, { 600, 200, 64 }, { 1000, 200, 64 } } ) ) { Check( false, "three rooms in a row" ); return; }
            const auto clear = [ & ]( Vec3 a, Vec3 b ) { return s.world->FirstHit( a, b ) >= 0.999f; };
            const Vec3 you{ 340, 230, 60 };
            const int mine = SpaceOf( m, you ), next = SpaceOf( m, { 600, 200, 64 } ), third = SpaceOf( m, { 1000, 200, 64 } );
            std::vector<walls::Ray> rays;
            walls::Look( *s.world, s.materials, m, you, mine, clear, rays );
            int seen = 0, wrong = 0;
            for ( const walls::Ray& r : rays )
            {
                if ( r.space == third ) { if ( r.point.x > 800.0f && r.area == 0.0f ) seen++; else wrong++; }
                else if ( r.space == next && r.area <= 0.0f ) wrong++;
            }
            const soundmap::WallSound beyond = walls::Hear( rays, third, you, { 1000, 200, 64 }, clear );
            Check( mine != next && next != third && seen > 0 && wrong == 0 && beyond.heard && beyond.share[ 1 ] > 0.0f && beyond.leak[ 1 ] == 0.0f,
                Fmt( "a wall seen through a doorway is heard from there (%d rays) but doesn't fill your room; %d wrong", seen, wrong ) );
        }
        {
            // A hut in a yard with the sky over it.
            Scene s( 0.1f );
            s.Add( { -16, -16, -16 }, { 1216, 1216, 0 } );
            s.Add( { -16, -16, 600 }, { 1216, 1216, 616 }, 1 );
            s.Add( { -16, -16, 0 }, { 0, 1216, 600 }, 1 );
            s.Add( { 1200, -16, 0 }, { 1216, 1216, 600 }, 1 );
            s.Add( { 0, -16, 0 }, { 1200, 0, 600 }, 1 );
            s.Add( { 0, 1200, 0 }, { 1200, 1216, 600 }, 1 );
            s.Shell( { 500, 500, 0 }, { 800, 800, 120 } );
            SoundMap m;
            if ( !s.Bake( m, { { 200, 600, 64 }, { 650, 650, 64 } } ) ) { Check( false, "a hut in a yard" ); return; }
            const auto clear = [ & ]( Vec3 a, Vec3 b ) { return s.world->FirstHit( a, b ) >= 0.999f; };
            const Vec3 outside{ 400, 650, 64 }, inside{ 560, 650, 64 };
            const int yard = SpaceOf( m, outside ), hut = SpaceOf( m, inside );
            std::vector<walls::Ray> out, in;
            walls::Look( *s.world, s.materials, m, outside, yard, clear, out );
            walls::Look( *s.world, s.materials, m, inside, hut, clear, in );
            int toHut = 0, toYard = 0, wrong = 0;
            for ( const walls::Ray& r : out )
            {
                if ( r.space == hut && r.normal.x < -0.9f && r.area > 0.0f ) toHut++;
                else if ( r.space >= 0 ) wrong++;   // the sky and the ground have nothing behind them
            }
            for ( const walls::Ray& r : in )
            {
                if ( r.space == yard && std::fabs( r.normal.z ) < 0.1f ) toYard++;
                else if ( r.space == yard && r.normal.z < -0.9f ) toYard++;   // the roof
                else if ( r.space >= 0 ) wrong++;
            }
            const soundmap::WallSound roof = walls::Hear( in, yard, inside, { 600, 650, 138 }, clear );
            Check( yard >= 0 && hut >= 0 && yard != hut && toHut > 10 && toYard > 60 && wrong == 0 && roof.contact,
                Fmt( "from the yard the hut by %d rays, from the hut the yard by %d, %d wrong; a step on its roof comes through the ceiling", toHut, toYard, wrong ) );
        }
        {
            // The wall of House, its two sides clad with 2 units of another material.
            float passes[ 2 ][ 3 ] = {}, bare = 0.0f, expect[ 3 ];
            int layers[ 2 ] = {};
            for ( const bool clad : { false, true } )
            {
                Scene s( 0.1f );
                AcousticMaterial board;
                board.name = "plaster";
                const float through[ 3 ] = { 0.056f, 0.056f, 0.004f };
                for ( int b = 0; b < 3; b++ ) { board.absorption[ b ] = 0.1f; board.transmission[ b ] = through[ b ]; }
                board.referenceMetres = 0.015f;
                s.materials.push_back( board );
                s.world->surfaces.push_back( "plaster" );
                s.world->surfaceMaterial.push_back( 2 );
                s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
                s.Add( { 402, 0, 0 }, { 414, 400, 144 } );
                if ( clad )
                {
                    s.Add( { 400, 0, 0 }, { 402, 400, 144 }, 2 );
                    s.Add( { 414, 0, 0 }, { 416, 400, 144 }, 2 );
                }
                SoundMap m;
                if ( !s.Bake( m, { { 200, 200, 64 }, { 600, 200, 64 } } ) ) { Check( false, "a clad wall" ); return; }
                const auto clear = [ & ]( Vec3 a, Vec3 b ) { return s.world->FirstHit( a, b ) >= 0.999f; };
                for ( int side = 0; side < 2; side++ )
                {
                    const Vec3 you = side ? Vec3{ 516, 200, 64 } : Vec3{ 300, 200, 64 };
                    std::vector<walls::Ray> rays;
                    walls::Look( *s.world, s.materials, m, you, SpaceOf( m, you ), clear, rays );
                    for ( const walls::Ray& r : rays )
                    {
                        if ( r.space < 0 || std::fabs( r.normal.x ) < 0.9f ) continue;
                        if ( !clad ) { bare = r.passes[ 1 ]; continue; }
                        layers[ side ] = std::max( layers[ side ], r.layers );
                        for ( int b = 0; b < 3; b++ ) passes[ side ][ b ] = r.passes[ b ];
                    }
                }
                if ( clad )
                {
                    const Layer three[ 3 ] = { { 0.0f, 0.125f, 2 }, { 0.125f, 0.875f, 0 }, { 0.875f, 1.0f, 2 } };
                    LayersTransmission( s.materials, three, 3, UnitsToMetres( 16.0f ), expect );
                }
            }
            float off = 0.0f;
            for ( int side = 0; side < 2; side++ ) for ( int b = 0; b < 3; b++ ) off = std::max( off, std::fabs( passes[ side ][ b ] / expect[ b ] - 1.0f ) );
            Check( layers[ 0 ] == 1 && layers[ 1 ] == 1 && off < 0.02f && passes[ 0 ][ 1 ] < bare,
                Fmt( "a clad wall is one wall from both sides (within %.1f %%), %.1f dB more than bare", off * 100.0f, 20.0f * std::log10( bare / std::max( 1e-9f, passes[ 0 ][ 1 ] ) ) ) );
        }
    }

    // A sound on a floor or against a wall is on its own side of it, wherever you are.
    void TestOnTheFloor()
    {
        std::puts( "a sound that touches a floor or a wall stays on its side of it" );
        for ( float thick : { 4.0f, 16.0f, 40.0f } )
        {
            Scene s( 0.1f );
            s.Shell( { 0, 0, 0 }, { 400, 400, 400 } );
            s.Add( { 0, 0, 200 - thick }, { 400, 400, 200 } );    // a floor
            s.Add( { 200, 0, 200 }, { 200 + thick, 400, 400 } );  // and a wall upstairs
            s.Finish();
            Occlusion o( 4 );
            o.SetWorld( s.world, s.materials );
            const Vec3 below{ 100, 100, 64 }, upstairs{ 60, 300, 264 }, beyond{ 340, 300, 264 };
            float through = 0.0f, same = 1.0f;
            // Feet on the floor, sunk a little into it, a can on it, and something against the wall.
            for ( float up : { 0.03f, -0.5f, -2.0f, 3.0f } )
            {
                through = std::max( through, o.Compute( below, { 100, 180, 200 + up } ).occlusion );
                same = std::min( same, o.Compute( upstairs, { 100, 180, 200 + up } ).occlusion );
            }
            for ( float off : { 0.0f, 1.0f, 6.0f } )
            {
                through = std::max( through, o.Compute( beyond, { 200 - off, 200, 230 } ).occlusion );
                same = std::min( same, o.Compute( upstairs, { 200 - off, 200, 230 } ).occlusion );
            }
            Check( through == 0.0f && same > 0.99f, Fmt( "a floor and a wall %.0f units thick: from the other side %.0f %% of it is in sight (0), from its own %.0f %% (100)", thick, through * 100.0f, same * 100.0f ) );
        }
    }

    void TestWallsInEngine()
    {
        std::puts( "walls and floors in the engine" );
        Scene s = House(), joined = Joined();
        auto m = std::make_shared<SoundMap>(), jm = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !s.Bake( *m, kSeeds ) || !joined.Bake( *jm, kSeeds ) || !rig.Start() ) { Check( false, "the scenes bake and the engine starts" ); return; }
        rig.Use( s, m );
        const int rate = rig.engine.SampleRate();
        auto mode = [ & ]( bool on )
        {
            OcclusionSettings o;
            o.walls = on;
            rig.engine.GetOcclusion()->SetSettings( o );
        };
        struct Heard { double db = 0, bassDb = 0; Vec3 dir; };
        // A steady noise; what is heard of it once it has settled, and the part under 500 Hz.
        auto hear = [ & ]( Vec3 you, Vec3 at, uint32_t flags )
        {
            ListenerState l;
            l.position = you;
            rig.engine.SetListener( l );
            PlayParams p;
            p.sound = rig.noise;
            p.position = at;
            p.level = 75;
            p.flags = flags;
            p.loop = true;
            const VoiceHandle h = rig.engine.Play( p );
            for ( int i = 0; i < 8; i++ ) { rig.Render( 0.2f ); std::this_thread::sleep_for( std::chrono::milliseconds( 40 ) ); }
            const std::vector<float> out = rig.Render( 1.0f );
            Heard r;
            Vec3 from;
            rig.engine.VoiceDirection( h, r.dir, from );
            double all = 0, bass = 0;
            const double a = 1.0 - std::exp( -6.2831853 * 500.0 / rate );
            for ( int e = 0; e < 2; e++ )
            {
                double y[ 3 ] = { 0, 0, 0 };
                for ( size_t i = size_t( e ); i < out.size(); i += 2 )
                {
                    double x = out[ i ];
                    all += x * x;
                    for ( double& z : y ) { z += a * ( x - z ); x = z; }
                    bass += x * x;
                }
            }
            r.db = 10.0 * std::log10( std::max( 1e-20, all / double( out.size() ) ) );
            r.bassDb = 10.0 * std::log10( std::max( 1e-20, bass / double( out.size() ) ) );
            rig.engine.StopAll();
            rig.Render( 3.0f );
            return r;
        };
        auto side = []( Vec3 d ) { return std::atan2( d.x, -d.z ) * 57.29578f; };   // degrees right of ahead (+x)
        const Vec3 you{ 370, 330, 64 }, corner{ 790, 30, 40 }, by{ 440, 330, 64 }, step{ 250, 300, 162 };
        mode( false );
        const Heard cornerOff = hear( you, corner, 0 ), byOff = hear( you, by, 0 ), stepOff = hear( you, step, SOUND_CONTACT );
        mode( true );
        const Heard cornerOn = hear( you, corner, 0 ), byOn = hear( you, by, 0 ), stepOn = hear( you, step, SOUND_CONTACT ), voiceOn = hear( you, step, 0 );
        Check( cornerOn.db - cornerOff.db > 6.0 && cornerOn.db - cornerOff.db < 15.0 && side( cornerOn.dir ) < side( cornerOff.dir ) - 6.0f && byOn.db - byOff.db > 0.0 && byOn.db - byOff.db < 6.0,
            Fmt( "deep in the next room: %.1f dB louder and from the wall (%.0f to %.0f degrees to the side); right behind the wall %+.1f dB", cornerOn.db - cornerOff.db, side( cornerOff.dir ), side( cornerOn.dir ), byOn.db - byOff.db ) );
        rig.Use( joined, jm );
        mode( false );
        const Heard here = hear( you, { 250, 300, 2 }, SOUND_CONTACT ), jOff = hear( you, step, SOUND_CONTACT );
        mode( true );
        const Heard jOn = hear( you, step, SOUND_CONTACT ), jVoice = hear( you, step, 0 ), hereOn = hear( you, { 250, 300, 2 }, SOUND_CONTACT );
        const float up = std::asin( std::clamp( jOn.dir.y, -1.0f, 1.0f ) ) * 57.29578f;
        Check( here.db - jOff.db > 20.0, Fmt( "in a house with stairs, a step on the floor above is %.0f dB quieter than one on yours (it was 0)", here.db - jOff.db ) );
        Check( jOn.bassDb - jVoice.bassDb > 4.0 && jOn.bassDb < here.bassDb - 8.0 && up > 20.0f,
            Fmt( "its thump comes through the ceiling: %.1f dB more bass than a voice there, %.0f dB under a step on your floor, from %.0f degrees up", jOn.bassDb - jVoice.bassDb, here.bassDb - jOn.bassDb, up ) );
        Check( std::fabs( hereOn.db - here.db ) < 0.3, Fmt( "a step in your own room is as before (%+.2f dB)", hereOn.db - here.db ) );
        std::printf( "    joined house: step above %.1f (off) %.1f (on), bass %.1f %.1f; voice %.1f, bass %.1f\n", jOff.db, jOn.db, jOff.bassDb, jOn.bassDb, jVoice.db, jVoice.bassDb );
        std::printf( "    far corner next door %.1f -> %.1f dB, %.0f -> %.0f degrees right; right behind the wall %.1f -> %.1f dB; a step above %.1f -> %.1f dB (bass %.1f -> %.1f), the same without contact %.1f (bass %.1f)\n",
            cornerOff.db, cornerOn.db, side( cornerOff.dir ), side( cornerOn.dir ), byOff.db, byOn.db, stepOff.db, stepOn.db, stepOff.bassDb, stepOn.bassDb, voiceOn.db, voiceOn.bassDb );
        const OcclusionStats st = rig.engine.GetOcclusion()->Stats();
        std::printf( "    looking at the walls took %.2f ms\n", st.wallMs );
    }

    // "walls <bsp> [voxel]": a real map. In up to 200 of its rooms: what a look round costs, what lies
    // behind the walls, and how many steps on the floors above are heard as if there were no floor.
    int WallMapMode( const std::string& path, float voxel )
    {
        geo::Bsp bsp;
        auto world = std::make_shared<geo::World>();
        std::vector<AcousticMaterial> materials;
        std::vector<Vec3> seeds;
        if ( !bakeprocess::LoadWorld( path, bsp, *world, materials, seeds ) ) return 1;
        BakeInput in;
        in.world = world.get();
        in.materials = materials;
        in.seeds = seeds;
        in.settings.voxel = voxel;
        SoundMap m;
        std::string error;
        if ( !soundmap::Bake( in, m, error ) ) { std::printf( "bake failed: %s\n", error.c_str() ); return 1; }
        Occlusion o( 4 );
        o.SetWorld( world, materials );
        const auto clear = [ & ]( Vec3 a, Vec3 b ) { return world->FirstHit( a, b ) >= 0.999f; };
        int rooms = 0, withNeighbour = 0, steps = 0, open = 0, hollow = 0, through = 0;
        double sum = 0.0, most = 0.0;
        const size_t stride = std::max<size_t>( 1, m.regions.size() / 200 );
        for ( size_t r = 0; r < m.regions.size(); r += stride )
        {
            const Vec3 you = m.regions[ r ].centroid;
            if ( m.regions[ r ].outdoor || m.RegionAt( you ) != int( r ) || world->InsideBlockingSolid( you ) ) continue;
            rooms++;
            std::vector<walls::Ray> rays;
            const auto t0 = std::chrono::steady_clock::now();
            walls::Look( *world, materials, m, you, m.regions[ r ].space, clear, rays );
            const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
            sum += ms;
            most = std::max( most, ms );
            bool any = false;
            for ( const walls::Ray& ray : rays )
            {
                if ( ray.space < 0 ) continue;
                any = true;
                through++;
                if ( ray.layers > 1 ) hollow++;
                // Someone's feet on the floor above.
                if ( ray.normal.z > -0.9f ) continue;
                const Vec3 feet = ray.point - ray.normal * ( ray.depth + 0.03f );
                steps++;
                if ( o.Compute( you, feet ).occlusion > 0.05f ) open++;
            }
            withNeighbour += any;
        }
        std::printf( "%d rooms looked at (%zu in the map): %.2f ms a look, %.2f at most; %d have a room behind a wall, %d rays reach one (%d through a hollow wall)\n",
            rooms, m.regions.size(), rooms ? sum / rooms : 0.0, most, withNeighbour, through, hollow );
        std::printf( "steps on the floor above: %d tried, %d in plain hearing\n", steps, open );

        // Standing in each room: what is made on the floor (or roof) right over you, and what brings it.
        soundmap::Propagator travel( m );
        for ( size_t r = 0; r < m.regions.size(); r += stride )
        {
            const Vec3 middle = m.regions[ r ].centroid;
            if ( m.regions[ r ].outdoor || m.RegionAt( middle ) != int( r ) || world->InsideBlockingSolid( middle ) ) continue;
            const Vec3 you = middle + Vec3{ 0, 0, -400.0f * world->FirstHit( middle, middle + Vec3{ 0, 0, -400 } ) + 64.0f };
            const float up = 600.0f * world->FirstHit( you, you + Vec3{ 0, 0, 600 } );
            if ( up >= 599.0f ) continue;
            Vec3 feet{ 0, 0, 0 };
            for ( float d = 8.0f; d <= 72.0f && feet.z == 0.0f; d += 8.0f )
            {
                const Vec3 p = you + Vec3{ 0, 0, up + d + 40.0f };
                if ( world->InsideBlockingSolid( p ) || m.RegionAt( p ) < 0 ) continue;
                feet = p + Vec3{ 0, 0, -120.0f * world->FirstHit( p, p + Vec3{ 0, 0, -120 } ) };
            }
            if ( feet.z == 0.0f || m.RegionAt( feet + Vec3{ 0, 0, 40 } ) == int( r ) ) continue;
            const DirectPath d = o.Compute( you, feet );
            const soundmap::Propagation plain = travel.Compute( you, feet );
            const auto t0 = std::chrono::steady_clock::now();
            const soundmap::Propagation w = o.Travel( travel, you, feet );
            const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
            const float straight = feet.z - you.z;
            std::printf( "  room %zu (%.0f %.0f %.0f), feet %.0f up in room %d: %.0f %% in sight, through %.0f dB, bend %s %.0f dB over %.0f u; %d ways", r + 1, you.x, you.y, you.z, straight, w.sourceRegion + 1,
                d.occlusion * 100.0f, 20.0 * std::log10( std::max( 1e-6f, d.transmission[ 1 ] ) ), d.bent ? "yes" : "no", d.bent ? 20.0 * std::log10( std::max( 1e-6f, d.bend[ 1 ] ) ) : 0.0, d.bent ? d.bendLength : 0.0f, w.wayCount );
            for ( int k = 0; k < w.wayCount; k++ ) std::printf( "%s -%.0f dB over %.0f u by opening %d", k ? "," : ":", w.ways[ k ].loss[ 1 ], w.ways[ k ].length, w.ways[ k ].entry );
            if ( plain.wayCount > 0 ) std::printf( "; without walls in the rooms -%.0f dB over %.0f u; %.1f ms", plain.ways[ 0 ].loss[ 1 ], plain.ways[ 0 ].length, ms );
            std::printf( "\n" );
        }
        return 0;
    }

    // "round <bsp> [voxel]": a real map. Between places in the same room that don't see each other: how
    // often the way round is found, what it costs, and how steady it is over a walk of 16-unit steps.
    int RoundMapMode( const std::string& path, float voxel )
    {
        geo::Bsp bsp;
        auto world = std::make_shared<geo::World>();
        std::vector<AcousticMaterial> materials;
        std::vector<Vec3> seeds;
        if ( !bakeprocess::LoadWorld( path, bsp, *world, materials, seeds ) ) return 1;
        BakeInput in;
        in.world = world.get();
        in.materials = materials;
        in.seeds = seeds;
        in.settings.voxel = voxel;
        SoundMap m;
        std::string error;
        if ( !soundmap::Bake( in, m, error ) ) { std::printf( "bake failed: %s\n", error.c_str() ); return 1; }
        uint32_t seed = 12345;
        auto random = [ & ] { seed = seed * 1664525u + 1013904223u; return float( seed >> 8 ) / 16777216.0f; };
        auto clear = [ & ]( Vec3 a, Vec3 b ) { return !world->Blocked( a, b, 0.999f ); };
        auto length = []( Vec3 v ) { return std::sqrt( Dot( v, v ) ); };
        // Somewhere in a room: from one of its openings, twice as far as it goes some way.
        auto place = [ & ]( int region, Vec3& at )
        {
            const auto& portals = m.regions[ size_t( region ) ].portals;
            if ( portals.empty() ) return false;
            const soundmap::Portal& p = m.portals[ size_t( portals[ size_t( random() * float( portals.size() ) ) % portals.size() ] ) ];
            at = p.center + p.normal * ( p.b == region ? 16.0f : -16.0f );
            for ( int hop = 0; hop < 2; hop++ )
            {
                const float yaw = random() * 6.2831853f, pitch = ( random() - 0.5f ) * 0.6f;
                const Vec3 d{ std::cos( yaw ) * std::cos( pitch ), std::sin( yaw ) * std::cos( pitch ), std::sin( pitch ) };
                at = at + d * ( std::max( 0.0f, world->FirstHit( at, at + d * 1500.0f ) * 1500.0f - 24.0f ) * random() );
            }
            return m.RegionAt( at ) == region && !world->InsideBlockingSolid( at );
        };
        auto total = [ & ]( Vec3 from, const std::vector<Vec3>& c, Vec3 to ) { float l = 0.0f; Vec3 at = from; for ( const Vec3& x : c ) { l += length( x - at ); at = x; } return l + length( to - at ); };
        // What finding the openings on the way costs: from everywhere to everywhere, and for someone in
        // a room with openings that lead nowhere else (closets), for its three ways and for the six
        // whose legs are looked at (WayLegs).
        {
            const soundmap::Propagator rooms( m );
            std::vector<int> some;
            for ( size_t r = 0; r < m.regions.size(); r++ ) if ( !m.regions[ r ].portals.empty() ) some.push_back( int( r ) );
            std::vector<double> three, six;
            for ( int i = 0; i < 400 && !some.empty(); i++ )
            {
                Vec3 a, b;
                const int ra = some[ size_t( random() * float( some.size() ) ) % some.size() ], rb = some[ size_t( random() * float( some.size() ) ) % some.size() ];
                if ( ra == rb || !place( ra, a ) || !place( rb, b ) ) continue;
                const auto t0 = std::chrono::steady_clock::now();
                const soundmap::Propagation p = rooms.Compute( a, b, ra, rb );
                const auto t1 = std::chrono::steady_clock::now();
                soundmap::WayLegs legs;
                const soundmap::Propagation q = rooms.Compute( a, b, ra, rb, &legs );
                const auto t2 = std::chrono::steady_clock::now();
                if ( p.wayCount == 0 && q.wayCount == 0 ) continue;
                three.push_back( std::chrono::duration<double, std::milli>( t1 - t0 ).count() );
                six.push_back( std::chrono::duration<double, std::milli>( t2 - t1 ).count() );
            }
            for ( auto* v : { &three, &six } )
            {
                std::sort( v->begin(), v->end() );
                double all = 0.0;
                for ( double x : *v ) all += x;
                if ( !v->empty() ) std::printf( "  %zu rooms, %zu openings: the %s shortest ways of %zu sounds: %.2f ms each, one in twenty over %.2f, the worst %.2f\n", m.regions.size(), m.portals.size(),
                    v == &three ? "three" : "six", v->size(), all / double( v->size() ), ( *v )[ v->size() * 19 / 20 ], v->back() );
            }
        }
        way::Search search;
        way::End end = way::End::Found;
        constexpr float kDetour = 1500.0f;   // as on a way through the rooms (occlusion.cpp)
        for ( const bool outdoor : { true, false } )
        {
            double longer = 0.0;
            seed = 12345;
            int tried = 0, found = 0, uneven = 0, corners[ 10 ] = {}, steps = 0, jumps = 0, lost = 0, ends[ 5 ] = {}, mostCubes = 0;
            double rays = 0.0, looked = 0.0, sum = 0.0;
            std::vector<double> ms;
            const auto round = [ & ]( int region, Vec3 a, Vec3 b, std::vector<Vec3>& way )
            {
                end = search.Find( *world, m, region, a, b, kDetour, way );
                return end == way::End::Found;
            };
            for ( size_t r = 0; r < m.regions.size(); r++ )
            {
                if ( ( m.regions[ r ].skyFraction > 0.1f ) != outdoor ) continue;
                const int pairs = outdoor ? 400 : 12;
                for ( int i = 0; i < pairs; i++ )
                {
                    Vec3 a, b;
                    if ( !place( int( r ), a ) || !place( int( r ), b ) || clear( a, b ) || length( b - a ) > 2500.0f ) continue;
                    std::vector<Vec3> way, back;
                    const auto t0 = std::chrono::steady_clock::now();
                    const bool ok = round( int( r ), a, b, way );
                    ms.push_back( std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count() );
                    ends[ int( end ) ]++;
                    if ( !ok ) std::printf( "    not found (%d, %d cubes): %.0f %.0f %.0f to %.0f %.0f %.0f, room %d\n", int( end ), search.Cubes(), a.x, a.y, a.z, b.x, b.y, b.z, int( r ) );
                    if ( ok ) longer += total( a, way, b );
                    rays += search.Rays();
                    looked += search.Cubes();
                    mostCubes = std::max( mostCubes, search.Cubes() );
                    const bool okBack = round( int( r ), b, a, back );
                    tried++;
                    found += ok;
                    if ( ok ) corners[ std::min<size_t>( way.size(), 9 ) ]++;
                    if ( ok != okBack ) uneven++;
                    if ( ok && okBack ) { const float x = total( a, way, b ), y = total( b, back, a ); if ( std::fabs( x - y ) > 0.1f * std::min( x, y ) ) uneven++; }
                    // A walk from a, 16 units a step.
                    const float yaw = random() * 6.2831853f;
                    const Vec3 d{ std::cos( yaw ), std::sin( yaw ), 0.0f };
                    const float far_ = std::min( 256.0f, world->FirstHit( a, a + d * 300.0f ) * 300.0f - 24.0f );
                    float last = ok ? total( a, way, b ) : -1.0f;
                    for ( float s = 16.0f; s < far_; s += 16.0f )
                    {
                        const Vec3 at = a + d * s;
                        const bool sees = clear( at, b ), now = !sees && round( int( r ), at, b, way );
                        const float l = sees ? length( b - at ) : now ? total( at, way, b ) : -1.0f;
                        steps++;
                        if ( ( l < 0.0f ) != ( last < 0.0f ) ) lost++;
                        else if ( l > 0.0f && std::fabs( l - last ) > 0.2f * std::min( l, last ) + 32.0f ) jumps++;
                        last = l;
                    }
                }
            }
            if ( tried == 0 ) continue;
            std::sort( ms.begin(), ms.end() );
            for ( double x : ms ) sum += x;
            std::printf( "%s: %d pairs that don't see each other, a way found for %.1f %%; %.2f ms each (95 %% under %.2f, at most %.2f); corners 1: %d, 2: %d, 3: %d, 4: %d, 5: %d, 6: %d, 7: %d, 8: %d, more: %d\n", outdoor ? "under the sky" : "indoors",
                tried, 100.0 * found / tried, sum / double( tried ), ms[ ms.size() * 95 / 100 ], ms.back(), corners[ 1 ], corners[ 2 ], corners[ 3 ], corners[ 4 ], corners[ 5 ], corners[ 6 ], corners[ 7 ], corners[ 8 ], corners[ 9 ] );
            std::printf( "  from the other end another result: %d; walking 16 units: %d steps, %d times found on one side only, %d times much longer or shorter\n", uneven, steps, lost, jumps );
            std::printf( "  %.0f units on average\n", longer / std::max( 1, found ) );
            std::printf( "  %.0f cubes (at most %d) and %.0f rays each; not found: shut %d, too long %d, gave up %d\n", looked / tried, mostCubes, rays / tried, ends[ int( way::End::Shut ) ], ends[ int( way::End::TooLong ) ], ends[ int( way::End::GaveUp ) ] );
        }
        return 0;
    }
}
