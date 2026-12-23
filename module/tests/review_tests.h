#pragma once

// Beta14: one check for each mistake the review of beta13 found (walls, ways through the rooms, the
// engine's gains and reverbs). Included by soundmap_tests.cpp, after wall_tests.h and ultra_tests.h.

namespace reviewtests
{
    float Db( float amplitude ) { return 20.0f * std::log10( std::max( 1e-6f, amplitude ) ); }

    // Two materials against each other are one wall, the same from both sides; a slanted way through
    // a wall is no thicker wall.
    void TestLayers()
    {
        std::puts( "walls of several layers, and slanted ways through a wall" );
        auto scene = []( float brick, float wood )
        {
            Scene s( 0.1f );
            AcousticMaterial light = s.materials[ 0 ];
            for ( int b = 0; b < 3; b++ ) { s.materials[ 0 ].transmission[ b ] = 0.0004f; light.transmission[ b ] = 0.04f; }
            s.materials[ 0 ].referenceMetres = light.referenceMetres = UnitsToMetres( 8.0f );
            light.name = "wood";
            s.materials.push_back( light );
            s.world->surfaces.push_back( "wood" );
            s.world->surfaceMaterial.push_back( 2 );
            s.Shell( { 0, 0, 0 }, { 800, 800, 200 } );
            if ( brick > 0.0f ) s.Add( { 400, 0, 0 }, { 400 + brick, 800, 200 }, 0 );
            if ( wood > 0.0f ) s.Add( { 400 - wood, 0, 0 }, { 400, 800, 200 }, 2 );
            s.Finish();
            return s;
        };
        auto through = []( const Scene& s, Vec3 a, Vec3 b )
        {
            Occlusion o( 4 );
            OcclusionSettings settings;
            settings.floor[ 0 ] = settings.floor[ 1 ] = settings.floor[ 2 ] = 0.0f;
            o.SetSettings( settings );
            o.SetWorld( s.world, s.materials );
            return o.Compute( a, b ).transmission[ 1 ];
        };
        const Vec3 a{ 200, 400, 64 }, b{ 600, 400, 64 }, slantA{ 200, 200, 64 }, slantB{ 600, 600, 64 };
        const Scene both = scene( 8, 8 ), brick = scene( 8, 0 ), wood = scene( 0, 8 );
        const float ab = through( both, a, b ), ba = through( both, b, a ), alone = through( brick, a, b ), other = through( wood, a, b );
        const float expect = 1.0f / ( 1.0f / alone + 1.0f / other );   // their weights add up
        Check( std::fabs( Db( ab ) - Db( ba ) ) < 0.05f && std::fabs( Db( ab ) - Db( expect ) ) < 0.1f && ab < alone,
            Fmt( "brick (%.1f dB) against wood (%.1f dB): %.1f dB from one side, %.1f from the other (%.1f)", -Db( alone ), -Db( other ), -Db( ab ), -Db( ba ), -Db( expect ) ) );
        const float slanted = through( brick, slantA, slantB );
        Check( std::fabs( Db( slanted ) - Db( alone ) ) < 0.1f, Fmt( "through a wall at 45 degrees: %.1f dB, straight %.1f dB", -Db( slanted ), -Db( alone ) ) );
    }

    // A house in the open with its door on one side.
    Scene HouseOutside()
    {
        Scene s( 0.1f );
        s.Shell( { -1500, -1500, 0 }, { 1500, 1500, 1200 } );
        s.Add( { -200, -200, 144 }, { 200, 200, 160 } );      // roof
        s.Add( { -200, -200, 0 }, { -184, 200, 144 } );
        s.Add( { 184, -200, 0 }, { 200, 200, 144 } );
        s.Add( { -184, 184, 0 }, { 184, 200, 144 } );
        s.Add( { -184, -200, 0 }, { -24, -184, 144 } );       // the side with the door (x -24..24, z 0..108)
        s.Add( { 24, -200, 0 }, { 184, -184, 144 } );
        s.Add( { -24, -200, 108 }, { 24, -184, 144 } );
        return s;
    }

    void TestLegs()
    {
        std::puts( "ways through the rooms go round what stands in them" );
        Scene s = HouseOutside();
        SoundMap m;
        if ( !s.Bake( m, { { 0, 0, 64 }, { 0, -900, 64 } } ) ) { Check( false, "the house bakes" ); return; }
        Occlusion o( 4 );
        o.SetWorld( s.world, s.materials );
        const Propagator rooms( m );
        const Vec3 you{ 0, 0, 64 };
        struct Try { const char* what; Vec3 at; } tries[] = { { "in front of the door", { 0, -600, 64 } }, { "on the roof over you", { 0, 0, 162 } }, { "behind the house", { 0, 600, 64 } } };
        float before[ 3 ] = {}, after[ 3 ] = {}, length[ 3 ] = {}, longer[ 3 ] = {};
        for ( int i = 0; i < 3; i++ )
        {
            const Propagation p = rooms.Compute( you, tries[ i ].at ), t = o.Travel( rooms, you, tries[ i ].at );
            if ( p.wayCount == 0 || t.wayCount == 0 || p.sourceRegion == p.listenerRegion ) { Check( false, Fmt( "%s: another room with a way to you", tries[ i ].what ) ); return; }
            before[ i ] = p.ways[ 0 ].loss[ 1 ]; after[ i ] = t.ways[ 0 ].loss[ 1 ];
            length[ i ] = p.ways[ 0 ].length; longer[ i ] = t.ways[ 0 ].length;
            std::printf( "    %s: %.1f dB over %.0f u; with the walls %.1f dB over %.0f u\n", tries[ i ].what, before[ i ], length[ i ], after[ i ], longer[ i ] );
        }
        Check( after[ 0 ] == before[ 0 ] && longer[ 0 ] == length[ 0 ], "in front of the open door nothing changes" );
        // Over the roof's rim and down to the door; round two of the house's corners to it.
        Check( longer[ 1 ] > length[ 1 ] + 40.0f && longer[ 1 ] < 600.0f && after[ 1 ] > 5.0f, Fmt( "on the roof over you: over its edge and in by the door, %.0f units and %.1f dB (straight through the roof %.0f units)", longer[ 1 ], after[ 1 ], length[ 1 ] ) );
        Check( longer[ 2 ] > length[ 2 ] + 60.0f && longer[ 2 ] < 1200.0f && after[ 2 ] > 6.0f, Fmt( "behind the house: round it, %.0f units and %.1f dB (straight through the house %.0f units)", longer[ 2 ], after[ 2 ], length[ 2 ] ) );

        // The same with the places swapped, and the worker's results for playing sounds.
        const Propagation in = o.Travel( rooms, tries[ 1 ].at, you );
        const float swapped = in.wayCount ? in.ways[ 0 ].loss[ 1 ] : 0.0f;
        Check( std::fabs( swapped - after[ 1 ] ) < 2.0f, Fmt( "you on the roof and the sound in the house: %.1f dB, as the other way round (%.1f)", swapped, after[ 1 ] ) );
        EngineRig rig;
        if ( !rig.Start() ) { Check( false, "engine starts" ); return; }
        rig.Use( s, std::make_shared<SoundMap>( m ) );
        ListenerState l;
        l.position = you;
        rig.engine.SetListener( l );
        PlayParams p;
        p.sound = rig.noise;
        p.position = tries[ 1 ].at;
        p.loop = true;
        const VoiceHandle h = rig.engine.Play( p );
        for ( int i = 0; i < 10; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
        Propagation heard;
        const bool got = rig.engine.GetOcclusion()->PropagationFor( ( h & 0xFFFF ) - 1, uint16_t( h >> 16 ), heard );
        Check( got && heard.wayCount > 0 && std::fabs( heard.ways[ 0 ].loss[ 1 ] - after[ 1 ] ) < 1.5f, Fmt( "a playing sound gets the same: %.1f dB", heard.wayCount ? heard.ways[ 0 ].loss[ 1 ] : 0.0f ) );
        rig.engine.Shutdown();
    }

    // Round 2: walking round a house with a sound in it (and the other way round), the way is found
    // everywhere, and nothing jumps from one step to the next.
    void TestRoundTheHouse()
    {
        std::puts( "a walk round the house" );
        Scene s = HouseOutside();
        SoundMap m;
        if ( !s.Bake( m, { { 0, 0, 64 }, { 0, -900, 64 } } ) ) { Check( false, "the house bakes" ); return; }
        Occlusion o( 4 );
        OcclusionSettings settings;
        settings.floor[ 0 ] = 0.07f; settings.floor[ 1 ] = 0.03f; settings.floor[ 2 ] = 0.01f;   // as in the game (cl_map.lua)
        o.SetSettings( settings );
        o.SetWorld( s.world, s.materials );
        const Propagator rooms( m );
        const Vec3 inHouse{ 0, 0, 64 };
        const auto level = []( const Propagation& p ) { return p.wayCount ? -p.ways[ 0 ].loss[ 1 ] - 20.0f * std::log10( std::max( 1.0f, p.ways[ 0 ].spread ) ) : -200.0f; };
        int places = 0, lost = 0;
        float jump = 0.0f, uneven = 0.0f, most = 0.0f;
        Vec3 jumpAt, unevenAt;
        // The same walk with what was held from the step before (the game's worker), one way round and
        // back: nothing of a corner already passed is left in it.
        float stale = 0.0f, astray = 0.0f;
        Vec3 staleAt, astrayAt;
        const auto from = []( const Propagation& p, Vec3 ear ) { const Vec3 d = p.ways[ 0 ].from - ear; return d * ( 1.0f / std::max( 1e-3f, std::sqrt( Dot( d, d ) ) ) ); };
        const auto start = std::chrono::steady_clock::now();
        for ( const float r : { 260.0f, 330.0f, 400.0f, 600.0f, 900.0f } )
        {
            float last = 0.0f;
            const int steps = int( 8.0f * r / 16.0f );
            const auto placeOf = [ & ]( int i )
            {
                // Round the square, from the middle of its front.
                const float along = 8.0f * r * float( i ) / float( steps ), side = std::fmod( along + r, 2.0f * r ) - r;
                const int edge = int( ( along + r ) / ( 2.0f * r ) ) % 4;
                return edge == 0 ? Vec3{ side, -r, 64 } : edge == 1 ? Vec3{ r, side, 64 } : edge == 2 ? Vec3{ -side, r, 64 } : Vec3{ -r, -side, 64 };
            };
            for ( const bool back : { false, true } )
            {
                std::shared_ptr<Occlusion::Walk> ear, source;
                for ( int i = 0; i <= steps; i++ )
                {
                    const Vec3 at = placeOf( back ? steps - i : i );
                    const Propagation held = o.Travel( rooms, at, inHouse, &ear ), fresh = o.Travel( rooms, at, inHouse ), moving = o.Travel( rooms, inHouse, at, &source );
                    const float worse = std::max( level( fresh ) - level( held ), level( fresh ) - level( moving ) );
                    if ( worse > stale ) { stale = worse; staleAt = at; }
                    // Which side it comes from may stay what it was while both are about as long.
                    const float off = Dot( from( held, at ), from( fresh, at ) ) < 0.0f && level( fresh ) - level( held ) > 1.0f ? worse : 0.0f;
                    if ( off > astray ) { astray = off; astrayAt = at; }
                }
            }
            for ( int i = 0; i <= steps; i++ )
            {
                const Vec3 at = placeOf( i );
                const Propagation out = o.Travel( rooms, at, inHouse ), in = o.Travel( rooms, inHouse, at );
                const float a = level( out ), b = level( in );
                places++;
                if ( out.wayCount && out.ways[ 0 ].loss[ 1 ] > 29.0f ) lost++;
                most = std::max( most, out.wayCount ? out.ways[ 0 ].loss[ 1 ] : 99.0f );
                if ( i > 0 && std::fabs( a - last ) > jump ) { jump = std::fabs( a - last ); jumpAt = at; }
                if ( std::fabs( a - b ) > uneven ) { uneven = std::fabs( a - b ); unevenAt = at; }
                last = a;
            }
        }
        const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - start ).count();
        std::printf( "    %d places: no way round found from %d, at most %.1f dB, %.2f ms each\n", places, lost, most, ms / double( places * 2 ) );
        Check( lost == 0, Fmt( "a way round is found from everywhere (not from %d of %d)", lost, places ) );
        Check( stale < 2.0f && astray == 0.0f, Fmt( "walking there step by step it is at most %.1f dB weaker than looked for anew (at %.0f %.0f), and never from behind instead (%.1f dB, at %.0f %.0f)",
            stale, staleAt.x, staleAt.y, astray, astrayAt.x, astrayAt.y ) );
        Check( jump < 3.0f, Fmt( "the biggest jump in 16 units is %.1f dB, at %.0f %.0f", jump, jumpAt.x, jumpAt.y ) );
        Check( uneven < 3.0f, Fmt( "you and the sound swapped: %.1f dB apart at most, at %.0f %.0f", uneven, unevenAt.x, unevenAt.y ) );
    }

    // The string itself (way_round.h): a wall in the open, a room with no way out, a crate in a nook.
    void TestString()
    {
        std::puts( "a string round what stands in the way" );
        Scene s( 0.1f );
        s.Shell( { -800, -800, 0 }, { 800, 800, 600 } );
        s.Add( { -200, -8, 0 }, { 200, 8, 200 } );                                        // a free wall, 200 high
        s.Add( { 500, 500, 0 }, { 700, 516, 160 } ); s.Add( { 500, 684, 0 }, { 700, 700, 160 } );   // a shed with no door
        s.Add( { 500, 516, 0 }, { 516, 684, 160 } ); s.Add( { 684, 516, 0 }, { 700, 684, 160 } );
        s.Add( { 500, 500, 160 }, { 700, 700, 176 } );
        s.Add( { -700, 300, 0 }, { -620, 700, 200 } ); s.Add( { -608, 300, 0 }, { -528, 700, 200 } );   // a gap of 12 units
        SoundMap m;
        if ( !s.Bake( m, { { 0, -400, 64 } } ) ) { Check( false, "the yard bakes" ); return; }
        way::Search search;
        std::vector<Vec3> way, back;
        const auto length = []( Vec3 a, const std::vector<Vec3>& c, Vec3 b ) { float l = 0.0f; for ( const Vec3& x : c ) { l += std::sqrt( Dot( x - a, x - a ) ); a = x; } return l + std::sqrt( Dot( b - a, b - a ) ); };
        // Straight over the wall is the shortest from its middle: 2 x sqrt( 100^2 + 136^2 ) and its 16 units.
        const Vec3 a{ 0, -108, 64 }, b{ 0, 108, 64 };
        const int yard = m.RegionAt( a );
        const way::End there = search.Find( *s.world, m, yard, a, b, 1500.0f, way );
        const float got = search.Units();
        for ( const Vec3& c : way ) std::printf( "    corner %.0f %.0f %.0f\n", c.x, c.y, c.z );
        const way::End again = search.Find( *s.world, m, yard, b, a, 1500.0f, back );
        const float want = 2.0f * std::sqrt( 100.0f * 100.0f + 136.0f * 136.0f ) + 16.0f, other = search.Units();
        Check( there == way::End::Found && again == way::End::Found && got > want - 1.0f && got < want * 1.06f && std::fabs( got - other ) < 0.03f * want, Fmt( "over a free wall: %.0f units, back %.0f (geometry says %.0f), %zu corners", got, other, want, way.size() ) );
        Check( search.Find( *s.world, m, yard, a, { 0, -500, 64 }, 1500.0f, way ) == way::End::Straight && way.empty(), "in plain view there are no corners" );
        Check( search.Find( *s.world, m, yard, a, { 600, 600, 64 }, 1500.0f, way ) == way::End::Shut, "into a shed without a door there is no way" );
        Check( search.Find( *s.world, m, yard, a, b, 40.0f, way ) == way::End::TooLong, "a way longer than asked for isn't given" );
        // In a gap narrower than a cube, near its open end.
        const Vec3 nook{ -614, 330, 64 };
        const way::End out = search.Find( *s.world, m, yard, { -400, 500, 64 }, nook, 1500.0f, way );
        Check( out == way::End::Found && length( { -400, 500, 64 }, way, nook ) < 500.0f, Fmt( "into a gap 12 units wide: %s, %.0f units", out == way::End::Found ? "found" : "not found", length( { -400, 500, 64 }, way, nook ) ) );
        // How much comes through walls is the player's to say.
        Occlusion o( 4 );
        OcclusionSettings settings;
        settings.bending = false;
        for ( float& f : settings.floor ) f = 0.0f;
        o.SetSettings( settings );
        o.SetWorld( s.world, s.materials );
        const float before = o.Compute( a, { 0, 40, 30 } ).transmission[ 1 ];
        settings.through = 2.0f;
        o.SetSettings( settings );
        const float after = o.Compute( a, { 0, 40, 30 } ).transmission[ 1 ];
        Check( before > 0.0f && std::fabs( after / before - 2.0f ) < 0.01f, Fmt( "\"Through walls\" at 2: %.1f times as much through the wall", after / std::max( 1e-9f, before ) ) );
    }

    // Steps beside a wall shared with you aren't made on that wall; what leans on it is.
    void TestBesideAWall()
    {
        std::puts( "what is made on a wall between two rooms, and what only near it" );
        Scene s = walltests::House();
        SoundMap m;
        if ( !s.Bake( m, walltests::kSeeds ) ) { Check( false, "the house bakes" ); return; }
        const auto clear = [ & ]( Vec3 a, Vec3 b ) { return s.world->FirstHit( a, b ) >= 0.999f; };
        const Vec3 you{ 300, 200, 64 };
        const int mine = walltests::SpaceOf( m, you ), beside = walltests::SpaceOf( m, { 600, 200, 64 } );
        std::vector<walls::Ray> rays;
        walls::Look( *s.world, s.materials, m, you, mine, clear, rays );
        const bool step = walls::Hear( rays, beside, you, { 436, 200, 10 }, clear ).contact, leaning = walls::Hear( rays, beside, you, { 420, 200, 40 }, clear ).contact;
        Check( !step && leaning, Fmt( "a step half a metre from the wall thumps out of it: %s; a thud 4 units from it: %s", step ? "yes" : "no", leaning ? "yes" : "no" ) );
    }

    // Two rooms with a wall between: the level in yours is the other's, less the wall, plus
    // 10 lg( wall / your room's absorption ), as building acoustics has it (ISO 10140).
    void TestLevelNextDoor()
    {
        std::puts( "how loud the next room is through the wall" );
        Scene s = walltests::House();
        for ( int b = 0; b < 3; b++ ) s.materials[ 0 ].transmission[ b ] = 0.001f;   // 30 dB
        s.materials[ 0 ].referenceMetres = UnitsToMetres( 16.0f );
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !s.Bake( *m, walltests::kSeeds ) || !rig.Start() ) { Check( false, "the house bakes and the engine starts" ); return; }
        rig.Use( s, m );
        OcclusionSettings o;
        o.walls = true;
        for ( float& f : o.floor ) f = 0.0f;
        rig.engine.GetOcclusion()->SetSettings( o );
        const Vec3 source{ 780, 30, 40 }, inThere{ 440, 370, 64 }, you{ 60, 200, 64 };
        const double there = TotalDb( rig.Hear( inThere, source ) ), here = TotalDb( rig.Hear( you, source ) );
        const Propagator rooms( *m );
        const float absorption = rooms.Absorption( m->RegionAt( you ), 1 ), wall = 400.0f * 144.0f * 0.0254f * 0.0254f;
        const double expect = 30.0 - 10.0 * std::log10( wall / absorption );
        Check( std::fabs( there - here - expect ) < 3.5, Fmt( "%.1f dB quieter than in the room itself; building acoustics says %.1f (a 30 dB wall of %.0f m2, %.0f m2 of absorption)", there - here, expect, wall, absorption ) );
        rig.engine.Shutdown();
    }

    // Two doorways between two rooms bring in twice the energy of one.
    void TestTwoDoorways()
    {
        std::puts( "two doorways into the same room" );
        auto energy = []( bool second )
        {
            Scene s( 0.2f );
            s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
            s.Add( { 400, 0, 0 }, { 416, 60, 144 } );
            s.Add( { 400, 124, 0 }, { 416, 276, 144 } );
            s.Add( { 400, 340, 0 }, { 416, 400, 144 } );
            s.Add( { 400, 60, 108 }, { 416, 124, 144 } );
            s.Add( { 400, 276, second ? 108.0f : 0.0f }, { 416, 340, 144 } );
            SoundMap m;
            if ( !s.Bake( m, { { 200, 200, 64 }, { 600, 200, 64 } } ) || m.regions.size() != 2 ) return -1.0f;
            const Propagator rooms( m );
            const int you = m.RegionAt( { 200, 200, 64 } );
            // The openings are absorbers too: put back what the second one takes from both rooms.
            const Propagation p = rooms.Compute( { 200, 200, 64 }, { 600, 200, 64 } );
            return p.reverberant[ 1 ] * rooms.Absorption( you, 1 ) * rooms.Absorption( p.sourceRegion, 1 );
        };
        const float one = energy( false ), two = energy( true );
        Check( one > 0.0f && std::fabs( two / one - 2.0f ) < 0.15f, Fmt( "%.2f times the energy of one (2)", one > 0.0f ? two / one : 0.0f ) );
    }

    // Feet on terrain: heard like feet on a floor, wherever rounding puts them.
    void TestOnTheGround()
    {
        std::puts( "steps and impacts on terrain" );
        Scene s( 0.1f );
        s.Shell( { -1500, -1500, -400 }, { 1500, 1500, 1200 } );
        s.Add( { 200, -200, 40 }, { 216, 200, 300 } );   // a wall to be behind
        ultra::Terrain( s, 40.0f );
        s.Finish();
        Occlusion o( 4 );
        o.SetWorld( s.world, s.materials );
        const Vec3 you{ 0, -600, 104 };
        float least = 1.0f, most = 0.0f;
        for ( const float up : { -0.5f, -0.25f, 0.0f, 0.03f, 1.0f } )
        {
            least = std::min( least, o.Compute( you, { 300, -700, 40 + up } ).occlusion );
            most = std::max( most, o.Compute( { -100, -120, 104 }, { 500, -120, 40 + up } ).occlusion );
        }
        Check( least > 0.99f && most < 0.05f, Fmt( "in the open %.0f %% in sight at least (100), behind a wall %.0f %% at most (0)", least * 100.0f, most * 100.0f ) );
    }

    // A room's ringing is as loud as its ring time says, in every band: 312 T / V against the sound itself
    // at 1 m (Barron and Lee). The air counts in both.
    void TestRingAndLevel()
    {
        std::puts( "how loud a room rings and for how long" );
        struct { float x, y, z, absorbs; const char* what; } halls[] = { { 2362, 1575, 472, 0.03f, "hangar, 60 x 40 x 12 m" }, { 787, 787, 236, 0.03f, "hall, 20 x 20 x 6 m" }, { 236, 157, 98, 0.1f, "office, 6 x 4 x 2.5 m" } };
        for ( const auto& hall : halls )
        {
            Scene s( hall.absorbs );
            s.Shell( { 0, 0, 0 }, { hall.x, hall.y, hall.z } );
            SoundMap m;
            BakeSettings coarse;
            coarse.voxel = 32.0f;
            if ( !s.Bake( m, { { 100, 100, 50 } }, {}, coarse ) || m.regions.empty() ) { Check( false, "the hall bakes" ); return; }
            const Propagator rooms( m );
            const Propagation p = rooms.Compute( { 100, 100, 50 }, { 140, 60, 50 }, 0, 0 );
            float worst = 0.0f, off[ 3 ];
            for ( int b = 0; b < 3; b++ ) { off[ b ] = 10.0f * std::log10( p.reverberant[ b ] / ( 312.0f * m.regions[ 0 ].reverbTime[ b ] / m.regions[ 0 ].volume ) ); worst = std::max( worst, std::fabs( off[ b ] ) ); }
            Check( worst < 1.5f, Fmt( "%s: rings %.2f / %.2f / %.2f s, its level fits that within %.1f dB (%.1f / %.1f / %.1f)", hall.what, m.regions[ 0 ].reverbTime[ 0 ], m.regions[ 0 ].reverbTime[ 1 ], m.regions[ 0 ].reverbTime[ 2 ], worst, off[ 0 ], off[ 1 ], off[ 2 ] ) );
        }
    }

    // A sound in the middle of a wall is heard on both its sides alike, one a little into its face on
    // that side only; an ear in a wall (noclip, a camera) hears what is next to it; feet a little into
    // a lift's floor are on it, not under it.
    void TestInsideWalls()
    {
        std::puts( "sounds and ears inside walls and lift floors" );
        Scene s( 0.1f );
        s.Shell( { -800, -800, 0 }, { 800, 800, 600 } );
        s.Add( { -32, -800, 0 }, { 32, 800, 600 } );   // a wall 64 thick from side to side
        s.Finish();
        Occlusion o( 4 );
        o.SetWorld( s.world, s.materials );
        const Vec3 left{ -300, 10, 64 }, right{ 300, 10, 64 };
        const float middle[ 2 ] = { o.Compute( left, { 0, 0, 64 } ).occlusion, o.Compute( right, { 0, 0, 64 } ).occlusion };
        Check( std::fabs( middle[ 0 ] - middle[ 1 ] ) < 0.02f, Fmt( "in the middle of a wall: %.0f %% in sight from the left, %.0f %% from the right", middle[ 0 ] * 100.0f, middle[ 1 ] * 100.0f ) );
        const float mine = o.Compute( left, { -29, 0, 64 } ).occlusion, theirs = o.Compute( right, { -29, 0, 64 } ).occlusion;
        Check( mine > 0.95f && theirs < 0.05f, Fmt( "3 units into its left face: %.0f %% in sight from the left, %.0f %% from the right", mine * 100.0f, theirs * 100.0f ) );
        const float ear[ 2 ] = { o.Compute( { -4, 0, 64 }, left ).occlusion, o.Compute( { -28, 0, 64 }, left ).occlusion };
        Check( ear[ 0 ] > 0.95f && ear[ 1 ] > 0.95f, Fmt( "an ear in the wall hears what is beside it: %.0f %% deep inside, %.0f %% near its face", ear[ 0 ] * 100.0f, ear[ 1 ] * 100.0f ) );

        // A lift: a floor of 12 units, 200 up, that isn't part of the map.
        Occlusion lift( 4 );
        lift.SetWorld( s.world, s.materials );
        lift.SetShape( "lift", BoxHull( { -100, -100, 0 }, { 100, 100, 12 } ), 0 );
        const bool there = lift.SetShapeObject( 7, "lift", 0, geo::Transform::FromAngles( { -400, 0, 200 }, { 0, 0, 0 } ) );
        const Vec3 feet{ -400, 0, 209 };   // 3 units into it
        const float on = lift.Compute( { -440, 20, 276 }, feet ).occlusion, under = lift.Compute( { -400, 20, 64 }, feet ).occlusion;
        Check( there && on > 0.95f && under < 0.05f, Fmt( "feet 3 units into a lift's floor: %.0f %% in sight on it, %.0f %% under it", on * 100.0f, under * 100.0f ) );
    }

    // A steady tone; the worst step between two samples' slopes over a time in which something
    // switches, against the same while nothing does.
    SoundData Tone( int rate, float hz )
    {
        SoundData d;
        d.channels = 1;
        d.frames = rate;
        d.samples.resize( size_t( rate ) );
        for ( int i = 0; i < rate; i++ ) d.samples[ size_t( i ) ] = 0.5f * std::sin( 6.2831853f * hz * float( i ) / float( rate ) );
        return d;
    }
    double Roughest( const std::vector<float>& stereo )
    {
        double worst = 0.0;
        for ( size_t i = 6; i < stereo.size(); i++ ) worst = std::max( worst, std::fabs( double( stereo[ i ] ) - 3.0 * stereo[ i - 2 ] + 3.0 * stereo[ i - 4 ] - stereo[ i - 6 ] ) );
        return worst;
    }

    void TestSwitches()
    {
        std::puts( "switching without a click, and a second blast" );
        EngineRig rig;
        if ( !rig.Start() ) { Check( false, "engine starts" ); return; }
        const SoundId tone = rig.engine.Sounds().AddMade( "tone", Tone( rig.engine.SampleRate(), 200.0f ) );
        rig.engine.SetListener( ListenerState{} );
        PlayParams p;
        p.sound = tone;
        p.position = { 300, 0, 0 };
        p.loop = true;
        rig.engine.Play( p );
        rig.Render( 0.5f );
        const double steady = Roughest( rig.Render( 0.5f ) );
        EngineSettings es;
        auto cabin = [ & ]( float on ) { es.cabinMuffle = on; rig.engine.SetSettings( es ); return Roughest( rig.Render( 0.4f ) ); };
        const double in = cabin( 1.0f ), out = cabin( 0.0f );
        Check( std::max( in, out ) < steady * 3.0 + 1e-5, Fmt( "getting into a closed car and out: %.1f and %.1f times as rough as the steady tone (3)", in / steady, out / steady ) );

        // Paused in the middle of it: faded, silent, and nothing left over to come out later.
        rig.engine.SetPaused( true );
        const double pausing = Roughest( rig.Render( 0.1f ) );
        const auto paused = rig.Render( 0.3f );
        rig.engine.SetPaused( false );
        const double resuming = Roughest( rig.Render( 0.1f ) );
        double left = 0.0;
        for ( float x : paused ) left = std::max( left, double( std::fabs( x ) ) );
        std::printf( "    pausing: %.1f times as rough, resuming %.1f\n", pausing / steady, resuming / steady );
        Check( left == 0.0 && std::max( pausing, resuming ) < steady * 40.0, Fmt( "paused it is silent (%.6f)", left ) );

        // A second blast while deaf: not a moment of full hearing.
        es.ringToneLevel = 0.0f;
        rig.engine.SetSettings( es );
        rig.Render( 0.3f );
        const double before = TotalDb( rig.Render( 0.1f ) );
        DeafParams d;
        d.silence = 2.0f;
        d.recovery = 5.0f;
        rig.engine.Deafen( d );
        rig.Render( 1.0f );
        rig.engine.Deafen( d );
        const double again = TotalDb( rig.Render( 0.1f ) );
        Check( before - again > 55.0, Fmt( "a second blast in the silence of the first: still %.0f dB down", before - again ) );
        rig.engine.Shutdown();
    }

    // Seven rooms along a hallway, faint loops in all but one: a loud noise in that one still rings.
    void TestReverbsGiveWay()
    {
        std::puts( "more rooms sounding than there are reverbs" );
        Scene s( 0.05f );
        s.Shell( { 0, 0, 0 }, { 2800, 716, 144 } );
        std::vector<Vec3> seeds{ { 1400, 100, 64 } };
        for ( int i = 0; i < 9; i++ )
        {
            const float x = 300.0f * float( i );
            seeds.push_back( { x + 150, 500, 64 } );
            if ( i > 0 ) s.Add( { x, 216, 0 }, { x + 16, 716, 144 } );
            s.Add( { x + 16, 200, 0 }, { x + 126, 216, 144 } );   // the hallway's wall with its doorway
            s.Add( { x + 174, 200, 0 }, { x + 316, 216, 144 } );
            s.Add( { x + 126, 200, 108 }, { x + 174, 216, 144 } );
        }
        auto m = std::make_shared<SoundMap>();
        if ( !s.Bake( *m, seeds ) ) { Check( false, "the hallway bakes" ); return; }
        auto tail = [ & ]( bool faint )
        {
            EngineRig rig;
            if ( !rig.Start() ) return -200.0;
            rig.Use( s, m );
            ListenerState l;
            l.position = { 1350, 100, 64 };
            rig.engine.SetListener( l );
            PlayParams p;
            p.sound = rig.noise;
            p.loop = true;
            p.volume = 0.004f;
            for ( int i = 0; faint && i < 9; i++ )
            {
                if ( i == 4 ) continue;
                p.position = { 300.0f * float( i ) + 150, 500, 64 };
                rig.engine.Play( p );
            }
            for ( int i = 0; i < 20; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
            p.position = { 1350, 600, 64 };
            p.volume = 1.0f;
            const VoiceHandle h = rig.engine.Play( p );
            for ( int i = 0; i < 20; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
            rig.engine.Stop( h, 0.0f );
            rig.Render( 0.05f );
            const double db = TotalDb( rig.Render( 0.2f ) );
            rig.engine.Shutdown();
            return db;
        };
        const double alone = tail( false ), among = tail( true );
        Check( m->regions.size() >= 9 && std::fabs( alone - among ) < 1.5, Fmt( "%zu rooms, faint loops in eight: the ninth's ring is %+.1f dB of what it is alone", m->regions.size(), among - alone ) );

        // Loops in all the rooms, 6 dB apart: two rooms don't take a reverb from each other every block.
        EngineRig rig;
        if ( !rig.Start() ) { Check( false, "engine starts" ); return; }
        rig.Use( s, m );
        ListenerState l;
        l.position = { 1350, 100, 64 };
        rig.engine.SetListener( l );
        PlayParams p;
        p.sound = rig.noise;
        p.loop = true;
        for ( int i : { 0, 1, 2, 3, 5, 6, 7, 8, 4 } )
        {
            p.position = { 300.0f * float( i ) + 150, 500, 64 };
            p.volume = i == 4 ? 0.5f : 0.25f;
            rig.engine.Play( p );
        }
        for ( int i = 0; i < 40; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
        const uint32_t before = rig.engine.Stats().reverbsTaken;
        rig.Render( 2.0f );
        const uint32_t taken = rig.engine.Stats().reverbsTaken - before;
        Check( taken < 5, Fmt( "nine rooms with steady loops: a reverb changes hands %u times in 2 s", taken ) );
        rig.engine.Shutdown();
    }

    // What gets into your room through a shut door has lost more treble than bass, and rings in here
    // in that tone (beta14, review 3's N8; until then every band rang as its middle one did).
    void TestTheTonePassesOn()
    {
        std::puts( "the next room's sound rings in yours in its own tone" );
        Scene s( 0.06f );
        for ( int b = 0; b < 3; b++ ) s.materials[ 0 ].transmission[ b ] = 0.0001f;
        s.materials[ 0 ].referenceMetres = UnitsToMetres( 16.0f );
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 160, 144 } );
        s.Add( { 400, 240, 0 }, { 416, 400, 144 } );
        Door d;
        d.entIndex = 7;
        d.classname = "prop_door_rotating";
        d.mins = { 400, 160, 0 };
        d.maxs = { 416, 240, 144 };
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !s.Bake( *m, { { 200, 200, 64 }, { 600, 200, 64 } }, { d } ) || !rig.Start() ) { Check( false, "the rooms bake and the engine starts" ); return; }
        rig.Use( s, m );
        for ( size_t k = 0; k < m->doors.size(); k++ ) rig.engine.SetDoorOpen( int( k ), 0.0f );
        EngineSettings es;
        es.otherRooms = es.wallSound = 0.0f;   // only what rings in here
        rig.engine.SetSettings( es );
        const Vec3 you{ 200, 60, 64 }, here{ 300, 300, 64 }, there{ 600, 60, 64 };
        auto ring = [ & ]( Vec3 at, double out[ 3 ] )
        {
            rig.Hear( you, at );   // (2 s to fill, then stopped)
            rig.Render( 0.03f );
            const auto tail = rig.Render( 0.3f );
            const float hz[ 3 ] = { 400.0f, 2500.0f, 10000.0f };
            for ( int b = 0; b < 3; b++ ) out[ b ] = BandDb( tail, hz[ b ] ).Both();
            rig.Render( 4.0f );
        };
        double own[ 3 ], next[ 3 ], want[ 3 ];
        ring( here, own );
        ring( there, next );
        Propagator shut( *m );
        for ( size_t k = 0; k < m->doors.size(); k++ ) shut.SetDoorOpen( int( k ), 0.0f );
        const Propagation prop = shut.Compute( you, there );
        for ( int b = 0; b < 3; b++ ) want[ b ] = 10.0 * std::log10( std::max( 1e-12, double( prop.reverberant[ b ] ) * shut.Absorption( m->RegionAt( you ), b ) / 50.265482 ) );
        const double low = ( next[ 0 ] - own[ 0 ] ) - ( next[ 1 ] - own[ 1 ] ), high = ( next[ 2 ] - own[ 2 ] ) - ( next[ 1 ] - own[ 1 ] );
        // (These wide bands take in some of their neighbours: +10.6 and -9.2 read +9.2 and -8.5, and a
        // ring this short wavers by about 1 dB.)
        Check( want[ 0 ] - want[ 1 ] > 8.0 && std::fabs( low - ( want[ 0 ] - want[ 1 ] ) + 1.4 ) < 2.5 && std::fabs( high - ( want[ 2 ] - want[ 1 ] ) - 0.7 ) < 2.5 && std::fabs( next[ 1 ] - own[ 1 ] - want[ 1 ] ) < 3.0,
            Fmt( "through a shut door: %.1f dB against a sound in here (%.1f expected), its bass %+.1f dB more (%+.1f), its treble %+.1f (%+.1f)", next[ 1 ] - own[ 1 ], want[ 1 ], low, want[ 0 ] - want[ 1 ], high, want[ 2 ] - want[ 1 ] ) );
        rig.engine.Shutdown();
    }

    // Your own room's reverb at your two ears (beta14, filters.h): alike in the bass, apart in the
    // treble, as loud as before.
    void TestTwoEars()
    {
        std::puts( "a room's reverb at your two ears" );
        const int rate = 48000, n = rate * 6;
        const float t60[ 3 ] = { 2.0f, 1.5f, 0.8f };
        std::mt19937 rng( 5 );
        std::normal_distribution<float> noise( 0.0f, 1.0f );
        std::vector<float> in( size_t( n ), 0.0f ), out[ 2 ];
        for ( float& x : in ) x = noise( rng );
        for ( int k = 0; k < 2; k++ )
        {
            RoomReverb reverb;
            reverb.Init( rate );
            reverb.Configure( t60, 3.0f );
            std::vector<float> l( size_t( n ), 0.0f ), r( size_t( n ), 0.0f );
            reverb.Process( in.data(), l.data(), r.data(), n, k == 1 );
            for ( size_t i = 0; i < l.size(); i++ ) { out[ k ].push_back( l[ i ] ); out[ k ].push_back( r[ i ] ); }
        }
        // How alike two ears are in a band: their sum against their difference.
        auto alike = [ & ]( const std::vector<float>& ears, float hz )
        {
            std::vector<float> x( ears.size() );
            for ( size_t i = 0; i < ears.size(); i += 2 ) { x[ i ] = ears[ i ] + ears[ i + 1 ]; x[ i + 1 ] = ears[ i ] - ears[ i + 1 ]; }
            const EarsDb d = BandDb( x, hz, rate );
            const double sum = std::pow( 10.0, d.left / 10.0 ), apart = std::pow( 10.0, d.right / 10.0 );
            return ( sum - apart ) / ( sum + apart );
        };
        const double bass = alike( out[ 1 ], 100.0f ), mid = alike( out[ 1 ], 300.0f ), treble = alike( out[ 1 ], 2500.0f ), before = alike( out[ 0 ], 100.0f );
        double louder = 0.0;
        for ( float hz : { 100.0f, 300.0f, 1000.0f, 4000.0f } ) louder = std::max( louder, std::fabs( BandDb( out[ 1 ], hz, rate ).Both() - BandDb( out[ 0 ], hz, rate ).Both() ) );
        Check( bass > 0.7 && mid > 0.3 && mid < 0.75 && std::fabs( treble ) < 0.2 && louder < 1.0,
            Fmt( "alike %.2f at 100 Hz (without it %.2f), %.2f at 300 Hz, %.2f at 2.5 kHz; loudness within %.1f dB", bass, before, mid, treble, louder ) );
    }

    // Middle band, filtered (or another one, narrower with a higher q).
    template <class T>
    std::vector<double> Middle( const std::vector<T>& x, int rate, double hz = 2500.0, double q = 1.0 )
    {
        const double w = 6.283185307 * hz / rate, alpha = std::sin( w ) / ( 2.0 * q ), c = std::cos( w ), a0 = 1.0 + alpha;
        std::vector<double> y( x.size() );
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for ( size_t i = 0; i < x.size(); i++ )
        {
            y[ i ] = ( alpha * x[ i ] - alpha * x2 + 2.0 * c * y1 - ( 1.0 - alpha ) * y2 ) / a0;
            x2 = x1; x1 = x[ i ]; y2 = y1; y1 = y[ i ];
        }
        return y;
    }

    // A room's ring starts with the room and only fades from there (review 4: every tail came 31 ms late,
    // and one in a small room that rings long up to 34 ms later still: a hole after the first bounces, then
    // a swell). And a big hall rings in the middle as long as it should, however short its treble.
    void TestWhenTheRingStarts()
    {
        std::puts( "when a room's ring starts" );
        const int rate = 48000, n = rate * 4;
        struct { const char* what; float t[ 3 ], path; } rooms[] = {
            { "a carpeted bedroom", { 0.6f, 0.41f, 0.31f }, 2.4f }, { "a tiled bathroom", { 1.3f, 1.02f, 0.55f }, 1.8f },
            { "the same with no way out", { 6.6f, 2.8f, 0.83f }, 1.8f }, { "a street", { 0.55f, 0.43f, 0.3f }, 9.5f }, { "a steel hangar", { 3.8f, 5.3f, 1.0f }, 16.0f } };
        for ( const auto& room : rooms )
        {
            std::vector<double> heard( size_t( n ), 0.0 ), treble( size_t( n ), 0.0 );
            for ( uint32_t seed = 1; seed <= 6; seed++ )
            {
                RoomReverb reverb;
                reverb.Init( rate );
                reverb.CountFromTheSound( true );
                reverb.Configure( room.t, room.path, seed );
                std::vector<float> in( size_t( n ), 0.0f ), l( size_t( n ), 0.0f ), r( size_t( n ), 0.0f );
                in[ 0 ] = 1.0f;
                for ( int at = 0; at + 256 <= n; at += 256 ) reverb.Process( in.data() + at, l.data() + at, r.data() + at, 256 );
                for ( const auto* ear : { &l, &r } )
                {
                    const auto y = Middle( *ear, rate );
                    for ( size_t i = 0; i < y.size(); i++ ) heard[ i ] += y[ i ] * y[ i ];
                    if ( room.path < 10.0f ) continue;
                    const auto high = Middle( Middle( Middle( *ear, rate, 8000.0, 8.0 ), rate, 8000.0, 8.0 ), rate, 8000.0, 8.0 );
                    for ( size_t i = 0; i < high.size(); i++ ) treble[ i ] += high[ i ] * high[ i ];
                }
            }
            // How loud it is once it is there, against an even fade that began with the sound (its whole
            // energy 1 per ear and seed: the level's own rule).
            {
                std::vector<float> click( size_t( rate / 10 ), 0.0f );
                click[ 0 ] = 1.0f;
                double made = 0.0;
                for ( double y : Middle( click, rate ) ) made += y * y;
                const double k = 13.8155 / room.t[ 1 ], from = room.path < 10.0f ? 0.1 : 0.3;
                double late = 0.0;
                for ( int i = int( from * rate ); i < int( ( from + 0.1 ) * rate ); i++ ) late += heard[ size_t( i ) ];
                const double off = 10.0 * std::log10( late / 12.0 / made / ( std::exp( -k * from ) - std::exp( -k * ( from + 0.1 ) ) ) );
                Check( std::fabs( off ) < 1.5, Fmt( "%s: %.1f to %.1f s after the sound it is %+.1f dB off an even fade", room.what, from, from + 0.1, off ) );
            }
            double all = 0.0, centre = 0.0;
            for ( size_t i = 0; i < heard.size(); i++ ) { all += heard[ i ]; centre += heard[ i ] * double( i ) / rate; }
            centre /= all;
            if ( room.path > 5.0f && room.path < 10.0f ) continue;   // (its first 28 ms are the first bounces' own)
            if ( room.path < 5.0f )
            {
                // Against an even fade from the start.
                double early = 0.0;
                for ( int i = rate / 100; i < rate / 50; i++ ) early += heard[ size_t( i ) ];
                const double k = 13.8155 / room.t[ 1 ], even = std::exp( -k * 0.01 ) - std::exp( -k * 0.02 ), off = 10.0 * std::log10( early / all / even );
                Check( std::fabs( off ) < 2.5 && std::fabs( centre - 1.0 / k ) < std::max( 0.012, 0.05 / k ), Fmt( "%s: 10 to 20 ms after the sound its ring is %+.1f dB off an even fade; its middle at %.0f ms (%.0f)", room.what, off, centre * 1000.0, 1000.0 / k ) );
                continue;
            }
            // The time to fall by 60 dB, from -5 to -15 dB of what is left to come.
            auto ringTime = [ & ]( std::vector<double>& e )
            {
                double left = 0.0;
                for ( size_t i = e.size(); i-- > 0; ) { left += e[ i ]; e[ i ] = left; }
                size_t a = 0, b = 0;
                while ( e[ a ] > e[ 0 ] * 0.316 ) a++;
                while ( e[ b ] > e[ 0 ] * 0.0316 ) b++;
                return 6.0 * double( b - a ) / rate;
            };
            const double rings = ringTime( heard ), high = ringTime( treble );
            // The air's loss grows with the square of the frequency: at 8 kHz it lies between the two so.
            const double air = ( 1.0 / room.t[ 2 ] - 1.0 / room.t[ 1 ] ) / ( 100.0 - 6.25 ), want = 1.0 / ( 1.0 / room.t[ 1 ] + air * ( 64.0 - 6.25 ) );
            Check( std::fabs( high / want - 1.0 ) < 0.15, Fmt( "%s: at 8 kHz it rings %.2f s (%.2f in air that takes the treble)", room.what, high, want ) );
            Check( std::fabs( rings / room.t[ 1 ] - 1.0 ) < 0.1, Fmt( "%s set to %.1f s in the middle and %.1f in the treble rings %.1f s in the middle", room.what, room.t[ 1 ], room.t[ 2 ], rings ) );
        }
    }

    // Streets and courtyards ring as rays say: their walls send sound to and fro, the open sky takes it.
    // (60,000 rays through a box without a lid, walls and ground taking 5 %, a third scattered; the energy
    // 1.5 m above the ground in each stretch of time, a direct sound 1 m away being 0 dB.)
    void TestInTheStreet()
    {
        std::puts( "a street and a courtyard against rays" );
        struct { const char* what; Vec3 size; double rays[ 3 ]; } places[] = {
            { "a street, 12 x 60 x 9 m", { 472, 2362, 354 }, { -17.8, -20.5, -25.0 } }, { "a courtyard, 20 x 20 x 10 m", { 787, 787, 394 }, { -14.9, -17.8, -22.2 } } };
        for ( const auto& place : places )
        {
            Scene s( 0.05f );
            const Vec3 z = place.size;
            s.Add( { -16, -16, -16 }, { z.x + 16, z.y + 16, 0 } );
            s.Add( { -16, -16, 0 }, { 0, z.y + 16, z.z } );
            s.Add( { z.x, -16, 0 }, { z.x + 16, z.y + 16, z.z } );
            s.Add( { 0, -16, 0 }, { z.x, 0, z.z } );
            s.Add( { 0, z.y, 0 }, { z.x, z.y + 16, z.z } );
            s.Add( { -16, -16, z.z }, { z.x + 16, z.y + 16, z.z + 16 }, 1 );
            const Vec3 at{ z.x * 0.4f, z.y * 0.45f, 60 }, you{ z.x * 0.6f, z.y * 0.5f, 64 };
            auto m = std::make_shared<SoundMap>();
            EngineRig rig;
            const int region = s.Bake( *m, { you } ) ? m->RegionAt( you ) : -1;
            if ( region < 0 || !m->regions[ size_t( region ) ].outdoor || !rig.Start() ) { Check( false, Fmt( "%s bakes as a place outdoors and the engine starts", place.what ) ); return; }
            const Region& r = m->regions[ size_t( region ) ];
            const Propagator p( *m );
            const double rings = r.reverbTime[ 1 ] * OutdoorRing( r ), k = 13.8155 / rings, whole = p.Compute( you, at ).reverberant[ 1 ];
            const double from[ 4 ] = { 0.03, 0.1, 0.2, 0.3 };
            double off[ 3 ];
            for ( int i = 0; i < 3; i++ ) off[ i ] = 10.0 * std::log10( whole * ( std::exp( -k * from[ i ] ) - std::exp( -k * from[ i + 1 ] ) ) ) - place.rays[ i ];
            Check( std::fabs( off[ 0 ] ) < 4.0 && std::fabs( off[ 1 ] ) < 2.0 && std::fabs( off[ 2 ] ) < 3.5, Fmt( "%s: rings %.2f s, %+.1f / %+.1f / %+.1f dB off the rays after 30, 100 and 200 ms", place.what, rings, off[ 0 ], off[ 1 ], off[ 2 ] ) );
            // ... and the engine's reverb does so.
            rig.Use( s, m );
            ListenerState l;
            l.position = you;
            rig.engine.SetListener( l );
            for ( int i = 0; i < 20; i++ ) { rig.Render( 0.02f ); std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) ); }
            auto noise = MakeNoise( rig.engine.SampleRate() );
            noise.frames = rig.engine.SampleRate() / 20;
            noise.samples.resize( size_t( noise.frames * noise.channels ) );
            PlayParams shot;
            shot.sound = rig.engine.Sounds().AddMade( "burst", std::move( noise ) );
            shot.position = at;
            shot.level = 140;
            rig.engine.Play( shot );
            rig.Render( 0.3f );
            const double early = rig.engine.RoomRingDbForTest( region );
            rig.Render( 0.3f );
            const double fell = early - rig.engine.RoomRingDbForTest( region );
            Check( std::fabs( fell * rings / 18.0 - 1.0 ) < 0.2, Fmt( "%s: its reverb falls by %.1f dB in 0.3 s (%.1f)", place.what, fell, 18.0 / rings ) );
            rig.engine.Shutdown();
        }
    }

    // A sound in the open just outside a building's opening goes in by the opening itself, not only by
    // what rings out there (nothing does). Friends, NPCs and grenades sound at their feet, on ground that
    // lies anywhere in the bake's cubes; and the closer, the more goes in, up to a half in the opening.
    void TestInFrontOfAGarage()
    {
        std::puts( "a sound in front of an open garage makes it ring" );
        double most = 0.0, falls = 0.0;
        int heights = 0;
        for ( int k = 0; k < 8; k++ )
        {
            Scene s( 0.05f );
            SkyYard( s, 1600, 1200 );
            s.Add( { -200, -200, -67.0f - 3.0f * float( k ) }, { 200, 200, -16 } );   // (its underside is the lowest of all, where the cubes begin)
            // 12 x 8 x 3 m inside, its front (x = 0) open 200 wide and 118 high.
            s.Add( { 0, -173, 118 }, { 488, 173, 134 } );
            s.Add( { 472, -173, 0 }, { 488, 173, 118 } );
            s.Add( { 0, -173, 0 }, { 472, -157, 118 } );
            s.Add( { 0, 157, 0 }, { 472, 173, 118 } );
            s.Add( { 0, -157, 0 }, { 16, -100, 118 } );
            s.Add( { 0, 100, 0 }, { 16, 157, 118 } );
            SoundMap m;
            if ( !s.Bake( m, { { 200, 0, 64 }, { -400, 0, 64 } } ) ) { Check( false, "the garage bakes" ); return; }
            const Vec3 you{ 240, 0, 64 }, front{ -197, 0, 64 }, beside{ -20, 700, 64 }, inside{ 120, 60, 64 };
            const Propagator p( m );
            const int in = m.RegionAt( you ), out = m.RegionAt( front );
            const Portal* door = in >= 0 && out >= 0 ? PortalBetween( m, in, out ) : nullptr;
            if ( in == out || !door ) { Check( false, "the garage is a room of its own" ); return; }
            // By hand: what of a sphere round the sound the opening takes, added up in small pieces.
            auto byHand = [ & ]( Vec3 at )
            {
                double part = 0.0;
                const float w = door->width, h = door->height;
                for ( int a = 0; a < 60; a++ )
                    for ( int b = 0; b < 60; b++ )
                    {
                        const Vec3 to = door->center + door->axisU * ( w * ( ( float( a ) + 0.5f ) / 60.0f - 0.5f ) ) + door->axisV * ( h * ( ( float( b ) + 0.5f ) / 60.0f - 0.5f ) ) - at;
                        const double d2 = Dot( to, to );
                        part += w * h / 3600.0 * std::fabs( Dot( to, door->normal ) ) / ( d2 * std::sqrt( d2 ) ) / 12.566371;
                    }
                return part * door->area / ( UnitsToMetres( w ) * UnitsToMetres( h ) ) + door->area / p.Absorption( out, 1 );
            };
            const float own = p.Compute( you, inside ).reverberant[ 1 ];
            auto under = [ & ]( Vec3 at ) { return 10.0 * std::log10( std::max( 1e-9f, p.Compute( you, at ).reverberant[ 1 ] / own ) ); };
            if ( k == 0 )
            {
                const double ring = under( front ), round = under( beside ), hand = 10.0 * std::log10( byHand( front ) );
                Check( std::fabs( ring - hand ) < 0.5 && ring > round + 10.0, Fmt( "%.1f m in front of it: %.1f dB under the same sound inside (%.1f by hand); round the corner %.1f", UnitsToMetres( door->center.x - front.x ), -ring, -hand, -round ) );
            }
            for ( float z : { 0.03f, 64.0f } )
            {
                const Vec3 at{ -197, 0, z };
                most = std::max( most, std::fabs( under( at ) - 10.0 * std::log10( byHand( at ) ) ) );
                double last = -99.0;
                for ( float d = 118.0f; d > 3.0f; d *= 0.8f )
                {
                    const double now = under( { door->center.x - d, 60, z } );
                    falls = std::max( falls, last - now );
                    last = now;
                }
                falls = std::max( falls, -3.5 - last );   // (in the opening half of it goes in)
            }
            heights++;
        }
        Check( heights == 8 && most < 1.0, Fmt( "on the ground or at a head's height, for 8 heights of the ground: at most %.1f dB off by hand", most ) );
        Check( falls < 0.3, Fmt( "from 3 m to the opening it only rises, to nearly a half (falls %.1f dB at most)", std::max( 0.0, falls ) ) );
    }

    // A room's reverb that has gone silent takes its new place at once: the room you walked into without a
    // sound is all round you, the one you left comes from its doorway, from the very first shot.
    void TestFirstShotInARoom()
    {
        std::puts( "the first shot after a quiet walk into another room" );
        Scene s( 0.05f );
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 160, 144 } );
        s.Add( { 400, 240, 0 }, { 416, 400, 144 } );
        auto m = std::make_shared<SoundMap>();
        if ( !s.Bake( *m, { { 200, 200, 64 }, { 600, 200, 64 } } ) || m->RegionAt( { 200, 60, 64 } ) == m->RegionAt( { 600, 60, 64 } ) ) { Check( false, "the two rooms bake" ); return; }
        const Vec3 one{ 200, 60, 64 }, two{ 600, 60, 64 }, shot{ 700, 330, 64 };
        // Walks through `places`, a shot in the second room from each; the last one's tail.
        auto tail = [ & ]( std::initializer_list<Vec3> places )
        {
            EngineRig rig;
            if ( !rig.Start() ) return -200.0;
            rig.Use( s, m );
            auto noise = MakeNoise( rig.engine.SampleRate() );
            noise.frames = rig.engine.SampleRate() / 20;
            noise.samples.resize( size_t( noise.frames * noise.channels ) );
            const SoundId burst = rig.engine.Sounds().AddMade( "burst", std::move( noise ) );
            double heard = -200.0;
            for ( Vec3 at : places )
            {
                ListenerState l;
                l.position = at;
                rig.engine.SetListener( l );
                for ( int i = 0; i < 20 || ( i < 400 && rig.engine.GetOcclusion()->ListenerRegion() != m->RegionAt( at ) ); i++ ) { rig.Render( 0.02f ); std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) ); }
                PlayParams p;
                p.sound = burst;
                p.position = shot;
                p.level = 140;
                const VoiceHandle h = rig.engine.Play( p );
                // (These seconds pass in no time: the worker's answer has to be here before they do.)
                Propagation way;
                for ( int i = 0; i < 400 && !rig.engine.GetOcclusion()->PropagationFor( ( h & 0xFFFF ) - 1, uint16_t( h >> 16 ), way ); i++ ) std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
                rig.Render( 0.2f );
                heard = TotalDb( rig.Render( 0.2f ) );
                rig.Render( 1.0f );
                for ( int i = 0; i < 400 && rig.engine.Stats().roomReverbs > 0; i++ ) rig.Render( 0.1f );   // until nothing rings
            }
            rig.engine.Shutdown();
            return heard;
        };
        const double into = tail( { one, two } ), there = tail( { two } ), out = tail( { two, one } ), never = tail( { one } );
        Check( std::fabs( into - there ) < 1.5 && std::fabs( out - never ) < 1.5 && there > never + 3.0,
            Fmt( "in the room you walked into %.1f dB (%.1f for one who was always there), from the one you left %.1f (%.1f)", into, there, out, never ) );
    }

    // Into another room while something plays in the old one: the new room rings with what gets in there,
    // not with a slice of what was all round you a moment ago.
    void TestIntoAnotherRoom()
    {
        std::puts( "into another room while something plays" );
        Scene s( 0.04f );
        for ( int b = 0; b < 3; b++ ) s.materials[ 0 ].transmission[ b ] = 0.0001f;
        s.materials[ 0 ].referenceMetres = UnitsToMetres( 16.0f );
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 160, 144 } );
        s.Add( { 400, 240, 0 }, { 416, 400, 144 } );
        Door d;
        d.entIndex = 7;
        d.classname = "prop_door_rotating";
        d.mins = { 400, 160, 0 };
        d.maxs = { 416, 240, 144 };
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !s.Bake( *m, { { 200, 200, 64 }, { 600, 200, 64 } }, { d } ) || !rig.Start() ) { Check( false, "the rooms bake and the engine starts" ); return; }
        rig.Use( s, m );
        for ( size_t k = 0; k < m->doors.size(); k++ ) rig.engine.SetDoorOpen( int( k ), 0.0f );
        EngineSettings es;
        es.otherRooms = es.wallSound = 0.0f;   // only what rings in the room you are in
        rig.engine.SetSettings( es );
        const int there = m->RegionAt( { 600, 60, 64 } );
        ListenerState l;
        l.position = { 200, 60, 64 };
        rig.engine.SetListener( l );
        PlayParams p;
        p.sound = rig.noise;
        p.position = { 300, 300, 64 };
        p.loop = true;
        rig.engine.Play( p );
        for ( int i = 0; i < 40; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
        l.position = { 600, 60, 64 };
        rig.engine.SetListener( l );
        double loudest = -200.0;
        for ( int i = 0; i < 60; i++ )
        {
            rig.Render( 0.0054f );
            std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
            loudest = std::max( loudest, double( rig.engine.RoomRingDbForTest( there ) ) );
        }
        for ( int i = 0; i < 60; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) ); }
        double after = 0.0;
        for ( int i = 0; i < 20; i++ ) { rig.Render( 0.05f ); after += std::pow( 10.0, rig.engine.RoomRingDbForTest( there ) / 10.0 ) / 20.0; }
        after = 10.0 * std::log10( std::max( 1e-20, after ) );
        Check( loudest < after + 6.0, Fmt( "the new room's ring never gets louder than it is later: %.1f dB at most in the first moments, %.1f after", loudest, after ) );
        rig.engine.Shutdown();
    }

    // A sound that turns into no number at all and leaves that in the room's reverb (the test hook does
    // both): PBS is heard again at once.
    void TestBadSampleInARoom()
    {
        std::puts( "a bad sample in a room" );
        Scene s( 0.05f );
        s.Shell( { 0, 0, 0 }, { 400, 400, 144 } );
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !s.Bake( *m, { { 200, 200, 64 } } ) || !rig.Start() ) { Check( false, "the room bakes and the engine starts" ); return; }
        rig.Use( s, m );
        ListenerState l;
        l.position = { 100, 100, 64 };
        rig.engine.SetListener( l );
        PlayParams p;
        p.sound = rig.noise;
        p.position = { 300, 300, 64 };
        p.loop = true;
        const VoiceHandle bad = rig.engine.Play( p );
        rig.engine.Play( p );   // plays on beside it
        for ( int i = 0; i < 20; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
        rig.engine.SpoilVoiceForTest( bad );
        rig.Render( 0.1f );
        const uint32_t silenced = rig.engine.Stats().nonFiniteBlocks;
        const double after = TotalDb( rig.Render( 0.5f ) );
        Check( silenced >= 1 && silenced <= 3 && rig.engine.Stats().nonFiniteBlocks == silenced && after > -20.0, Fmt( "%.0f blocks silenced, none after; then %.1f dB", double( silenced ), after ) );
        rig.engine.Shutdown();
    }

    // Out of the map (noclip through the wall, a plane over it): the last way in is over.
    void TestLeavingTheMap()
    {
        std::puts( "leaving the sound map" );
        Scene s( 0.1f );
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 160, 144 } );
        s.Add( { 400, 240, 0 }, { 416, 400, 144 } );
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !s.Bake( *m, { { 200, 200, 64 } } ) || !rig.Start() ) { Check( false, "the rooms bake and the engine starts" ); return; }
        rig.Use( s, m );
        ListenerState l;
        l.position = { 200, 60, 64 };
        rig.engine.SetListener( l );
        PlayParams p;
        p.sound = rig.noise;
        p.position = { 600, 60, 64 };
        p.loop = true;
        rig.engine.Play( p );
        auto run = [ & ]( int n ) { for ( int i = 0; i < n; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); } };
        run( 20 );
        const double inside = TotalDb( rig.Render( 0.3f ) );
        l.position = { 200, 60, 3000 };
        rig.engine.SetListener( l );
        run( 60 );
        const double outside = TotalDb( rig.Render( 0.3f ) );
        Check( inside - outside > 15.0, Fmt( "70 m over the house its sound is %.0f dB quieter than through the doorway", inside - outside ) );
        rig.engine.Shutdown();
    }

    // Voice chat and videos, which the game plays: how loud they may be.
    void TestHearOther()
    {
        std::puts( "sounds the game plays itself: how much of them reaches you" );
        Scene s( 0.1f );
        for ( int b = 0; b < 3; b++ ) s.materials[ 0 ].transmission[ b ] = 0.0001f;
        s.materials[ 0 ].referenceMetres = UnitsToMetres( 16.0f );
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 160, 144 } );
        s.Add( { 400, 240, 0 }, { 416, 400, 144 } );
        Door d;
        d.entIndex = 7;
        d.classname = "prop_door_rotating";
        d.mins = { 400, 160, 0 };
        d.maxs = { 416, 240, 144 };
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !s.Bake( *m, { { 200, 200, 64 }, { 600, 200, 64 } }, { d } ) || !rig.Start() ) { Check( false, "the rooms bake and the engine starts" ); return; }
        rig.Use( s, m );
        ListenerState l;
        l.position = { 200, 60, 64 };
        auto hear = [ & ]( Vec3 at )
        {
            float f = 1.0f;
            for ( int i = 0; i < 12; i++ ) { rig.engine.SetListener( l ); f = rig.engine.HearOther( 3, at ); rig.Render( 0.02f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
            return Db( f );
        };
        const float beside = hear( { 300, 100, 64 } );
        // (The way through the door is found beside the game, later on a busy PC.)
        float next = hear( { 600, 60, 64 } );
        int asked = 1;
        for ( ; asked < 10 && next < -25.0f; asked++ ) next = hear( { 600, 60, 64 } );
        for ( size_t k = 0; k < m->doors.size(); k++ ) rig.engine.SetDoorOpen( int( k ), 0.0f );
        const float shut = hear( { 600, 60, 64 } );
        Check( beside > -0.5f && next < -3.0f && next > -20.0f && shut < next - 10.0f, Fmt( "in your room %.1f dB, in the next through the open door %.1f (asked %.0f times), the door shut %.1f", beside, next, double( asked ), shut ) );
        rig.engine.Shutdown();

        // Behind a wall that stands free, with a way round both its ends: quieter, not gone.
        Scene yard( 0.1f );
        for ( int b = 0; b < 3; b++ ) yard.materials[ 0 ].transmission[ b ] = 0.0001f;
        yard.materials[ 0 ].referenceMetres = UnitsToMetres( 16.0f );
        yard.Shell( { 0, 0, 0 }, { 1600, 1600, 800 } );
        yard.Add( { 792, 500, 0 }, { 808, 1100, 200 } );
        auto open = std::make_shared<SoundMap>();
        EngineRig out;
        if ( !yard.Bake( *open, { { 400, 800, 64 } } ) || !out.Start() ) { Check( false, "the yard bakes and the engine starts" ); return; }
        out.Use( yard, open );
        l.position = { 650, 800, 64 };
        auto there = [ & ]( Vec3 at )
        {
            float f = 1.0f;
            for ( int i = 0; i < 12; i++ ) { out.engine.SetListener( l ); f = out.engine.HearOther( 4, at ); out.Render( 0.02f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
            return Db( f );
        };
        const float seen = there( { 500, 800, 64 } ), behind = there( { 950, 800, 64 } );
        Check( seen > -0.5f && behind < -3.0f && behind > -20.0f, Fmt( "in the open %.1f dB, behind a free-standing wall %.1f", seen, behind ) );
        out.engine.Shutdown();
    }

    void All()
    {
        TestLayers();
        TestLegs();
        TestRoundTheHouse();
        TestString();
        TestInsideWalls();
        TestRingAndLevel();
        TestBesideAWall();
        TestLevelNextDoor();
        TestTwoDoorways();
        TestOnTheGround();
        TestSwitches();
        TestReverbsGiveWay();
        TestTheTonePassesOn();
        TestTwoEars();
        TestWhenTheRingStarts();
        TestInTheStreet();
        TestInFrontOfAGarage();
        TestFirstShotInARoom();
        TestIntoAnotherRoom();
        TestBadSampleInARoom();
        TestLeavingTheMap();
        TestHearOther();
    }
}
