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
        Check( after[ 1 ] > before[ 1 ] + 4.0f && longer[ 1 ] >= length[ 1 ], Fmt( "on the roof over you: over its edge and in by the door, %.1f dB (straight through the roof it was %.1f)", after[ 1 ], before[ 1 ] ) );
        Check( after[ 2 ] > before[ 2 ] + 4.0f, Fmt( "behind the house: round it, %.1f dB (straight through the house %.1f)", after[ 2 ], before[ 2 ] ) );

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

    void All()
    {
        TestLayers();
        TestLegs();
        TestBesideAWall();
        TestLevelNextDoor();
        TestTwoDoorways();
        TestOnTheGround();
        TestSwitches();
        TestReverbsGiveWay();
        TestLeavingTheMap();
    }
}
