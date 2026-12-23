// beta15: the rooms next to yours answer (docs/BETA14_PLAN.md, F): a sound in your own room fills the
// room next door through its opening, and that rings back at you from there. Included by
// soundmap_tests.cpp.

namespace answertests
{
    // How loud the room that answers is heard, dB under the sound itself 1 m away.
    double AnswerDb( const Propagation& p, Vec3 you )
    {
        if ( !p.answers ) return -200.0;
        const double d = UnitsToMetres( std::sqrt( Dot( p.entryCenter - you, p.entryCenter - you ) ) );
        const double part = p.entryArea / ( 12.566371 * std::max( d * d, double( p.entryArea ) / 6.2831853 ) );
        return 10.0 * std::log10( std::max( 1e-20, p.neighborReverberant[ 1 ] * p.entryPasses[ 1 ] * part ) );
    }

    // 12 x 8 x 3 m inside, its front (x = 0) open 200 wide and 118 high, in a yard.
    bool Garage( Scene& s, SoundMap& m )
    {
        SkyYard( s, 1600, 1200 );
        s.Add( { 0, -173, 118 }, { 488, 173, 134 } );
        s.Add( { 472, -173, 0 }, { 488, 173, 118 } );
        s.Add( { 0, -173, 0 }, { 472, -157, 118 } );
        s.Add( { 0, 157, 0 }, { 472, 173, 118 } );
        s.Add( { 0, -157, 0 }, { 16, -100, 118 } );
        s.Add( { 0, 100, 0 }, { 16, 157, 118 } );
        return s.Bake( m, { { 200, 0, 64 }, { -400, 0, 64 } } ) && m.RegionAt( { 200, 0, 64 } ) != m.RegionAt( { -400, 0, 64 } );
    }

    void TestGarageAnswers()
    {
        std::puts( "a garage answers a shot in front of it" );
        Scene s( 0.08f );
        auto m = std::make_shared<SoundMap>();
        if ( !Garage( s, *m ) ) { Check( false, "the garage bakes" ); return; }
        const Propagator p( *m );
        const int garage = m->RegionAt( { 200, 0, 64 } );
        // By hand: the door's 15.2 m2 take 3.9 % of the shot (its solid angle from 5 m) and what the yard
        // rings with; walls of 8 % and the open door leave 42.6 m2 to swallow it; back out, spread over 5 m.
        // The yard's walls take little here, so the shot itself is most of it: -26.2 to -27.4 dB, by where in the
        // front wall the bake puts the opening.
        const Vec3 you{ -197, 0, 64 };
        const Propagation front = p.Compute( you, you );
        const double answers = AnswerDb( front, you );
        Check( front.answers && front.neighborRegion == garage && std::fabs( answers + 26.8 ) < 1.0 && front.wayCount == 0 && front.reverberantEntry < 0,
            Fmt( "5 m in front of it, your own shot comes back at %.1f dB (-26.8 by hand)", answers ) );
        const double off = AnswerDb( p.Compute( you, { -500, 300, 64 } ), you );
        Check( off < answers - 1.0 && off > -45.0, Fmt( "someone else's shot, 13 m from it: %.1f dB", off ) );
        // Behind the building you don't see its door.
        const Propagation behind = p.Compute( { 700, 0, 64 }, { 700, 100, 64 } );
        Check( !behind.answers, "behind it nothing answers" );
        // Into sight round its corner: from nothing to the whole in steps, never more than from in front.
        double most = -200.0;
        int steps = 0;
        double last = -200.0;
        for ( float y = 500.0f; y >= 0.0f; y -= 8.0f )
        {
            const Vec3 at{ 40.0f - y * 0.4f, y, 64 };
            const double now = AnswerDb( p.Compute( { std::min( at.x, -20.0f ), y, 64 }, { -300, 0, 64 } ), { std::min( at.x, -20.0f ), y, 64 } );
            most = std::max( most, now );
            if ( last > -100.0 && now > -100.0 && std::fabs( now - last ) > 6.0 ) steps++;
            last = now;
        }
        Check( steps == 0 && most < -10.0, Fmt( "walking along its front: at most %.1f dB, no step over 6 dB while it is heard", most ) );
        // In it, the yard is what could answer: it takes everything and gives next to nothing back.
        const double yard = AnswerDb( p.Compute( { 240, 0, 64 }, { 300, 60, 64 } ), { 240, 0, 64 } );
        Check( yard < -40.0, Fmt( "in the garage the yard doesn't answer (%.0f dB)", yard ) );

        // As heard: the garage's reverb rings, from its door, and "Other rooms" at 0 takes it away.
        auto tail = [ & ]( float otherRooms, double& left, double& right )
        {
            EngineRig rig;
            if ( !rig.Start() ) return -200.0;
            EngineSettings es;
            es.otherRooms = otherRooms;
            rig.engine.SetSettings( es );
            rig.Use( s, m );
            ListenerState l;
            l.position = you;
            l.forward = { 0, 1, 0 };   // the garage is on your right
            rig.engine.SetListener( l );
            for ( int i = 0; i < 20; i++ ) { rig.Render( 0.02f ); std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) ); }
            auto noise = MakeNoise( rig.engine.SampleRate() );
            noise.frames = rig.engine.SampleRate() / 20;
            noise.samples.resize( size_t( noise.frames * noise.channels ) );
            PlayParams shot;
            shot.sound = rig.engine.Sounds().AddMade( "burst", std::move( noise ) );
            shot.position = you;
            shot.level = 140;
            rig.engine.Play( shot );
            const double bang = TotalDb( rig.Render( 0.05f ) );
            rig.Render( 0.1f );
            const EarsDb e = BandDb( rig.Render( 0.3f ), 2500.0f );
            left = e.left;
            right = e.right;
            const double ring = rig.engine.RoomRingDbForTest( garage );
            rig.engine.Shutdown();
            (void)bang;
            return ring;
        };
        double l1 = 0, r1 = 0, l0 = 0, r0 = 0;
        const double with = tail( 1.0f, l1, r1 ), without = tail( 0.0f, l0, r0 );
        Check( with > -100.0 && without < -150.0 && r1 > r0 + 1.0 && r1 - l1 > r0 - l0 + 1.0,
            Fmt( "in the game's mix: 0.15 to 0.45 s after the shot %.1f dB more on the garage's side, %.1f on the other", r1 - r0, l1 - l0 ) );
    }

    // A small room with a hall behind one open door and a closet behind the other: the hall comes out once
    // the room's own short ring is over; the closet, shorter still, never does.
    void TestHallAnswers()
    {
        std::puts( "a hall behind an open door answers" );
        Scene s( 0.11f );
        // The room x 0 to 200, the hall (20 x 20 x 7 m) beyond 216, the closet beyond -16.
        s.Add( { -176, -316, -16 }, { 1032, 516, 0 } );
        s.Add( { 200, -316, 280 }, { 1032, 516, 296 } );                                      // the hall's roof and walls
        s.Add( { 216, -316, 0 }, { 1032, -300, 280 } );
        s.Add( { 216, 500, 0 }, { 1032, 516, 280 } );
        s.Add( { 1016, -300, 0 }, { 1032, 500, 280 } );
        s.Add( { -176, -16, 128 }, { 200, 216, 144 } );                                       // the small rooms' roof and walls
        s.Add( { -176, -16, 0 }, { 200, 0, 128 } );
        s.Add( { -176, 200, 0 }, { 200, 216, 128 } );
        s.Add( { -176, 0, 0 }, { -160, 200, 128 } );
        s.Add( { -160, 0, 0 }, { -16, 28, 128 } );
        s.Add( { -160, 172, 0 }, { -16, 200, 128 } );
        auto wall = [ & ]( float x, float y0, float y1, float top )   // with a doorway 48 wide and 96 high
        {
            s.Add( { x, y0, 0 }, { x + 16, 76, top } );
            s.Add( { x, 124, 0 }, { x + 16, y1, top } );
            s.Add( { x, 76, 96 }, { x + 16, 124, top } );
        };
        wall( 200, -316, 516, 280 );
        wall( -16, 0, 200, 128 );
        SoundMap m;
        if ( !s.Bake( m, { { 100, 100, 64 }, { 600, 100, 64 }, { -90, 100, 64 } } ) ) { Check( false, "the rooms bake" ); return; }
        Propagator p( m );
        const int room = m.RegionAt( { 100, 100, 64 } ), hall = m.RegionAt( { 600, 100, 64 } ), closet = m.RegionAt( { -90, 100, 64 } );
        const Vec3 you{ 90, 100, 64 };
        const Propagation both = p.Compute( you, you );
        const double level = AnswerDb( both, you );
        Check( room != hall && room != closet && both.answers && both.neighborRegion == hall && std::fabs( level + 29.2 ) < 2.0,
            Fmt( "a shot in the small room: the hall answers at %.1f dB (-29.2 by hand), not the closet", level ) );
        // Nothing changes for the room's own ring, nor for a sound in the hall.
        Check( both.reverberant[ 1 ] == both.sourceRoomReverberant[ 1 ] && !p.Compute( you, { 600, 100, 64 } ).answers, "only for a sound in your own room" );
    }

    // "answers <bsp> [voxel]": a real map. For someone making a noise in the middle of each room and 3 m in
    // front of each opening: how often a room answers, how loud, and what finding out costs.
    int MapMode( const std::string& path, float voxel )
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
        const Propagator p( m );
        std::vector<std::pair<Vec3, int>> spots;
        size_t doors = 0;
        for ( size_t r = 0; r < m.regions.size(); r++ )
        {
            doors = std::max( doors, m.regions[ r ].portals.size() );
            if ( m.RegionAt( m.regions[ r ].centroid, 0 ) == int( r ) ) spots.push_back( { m.regions[ r ].centroid, int( r ) } );
        }
        for ( const Portal& o : m.portals )
            for ( float side : { -118.0f, 118.0f } )
            {
                const Vec3 at = o.center + o.normal * side;
                const int r = side < 0.0f ? o.a : o.b;
                if ( m.RegionAt( at, 0 ) == r ) spots.push_back( { at, r } );
            }
        struct Heard { double db, own; int room, next; Vec3 at; };
        std::vector<Heard> heard;
        std::vector<double> us;
        for ( const auto& [ at, r ] : spots )
        {
            double best = 1e9;
            Propagation t;
            for ( int k = 0; k < 3; k++ )
            {
                const auto t0 = std::chrono::steady_clock::now();
                t = p.Compute( at, at, r, r );
                best = std::min( best, std::chrono::duration<double, std::micro>( std::chrono::steady_clock::now() - t0 ).count() );
            }
            us.push_back( best );
            if ( t.answers ) heard.push_back( { AnswerDb( t, at ), 10.0 * std::log10( std::max( 1e-9f, t.reverberant[ 1 ] ) ), r, t.neighborRegion, at } );
        }
        if ( us.empty() ) return 1;
        std::sort( us.begin(), us.end() );
        std::sort( heard.begin(), heard.end(), []( const Heard& a, const Heard& b ) { return a.db > b.db; } );
        std::printf( "%s: %zu rooms, %zu openings (%zu of one room), %zu spots: a room answers at %zu; %.1f us typical, %.1f at most\n", path.substr( path.find_last_of( "/\\" ) + 1 ).c_str(), m.regions.size(), m.portals.size(), doors, us.size(), heard.size(), us[ us.size() / 2 ], us.back() );
        for ( size_t i = 0; i < heard.size(); i += std::max<size_t>( 1, heard.size() / 8 ) )
        {
            const Heard& h = heard[ i ];
            const Region &own = m.regions[ size_t( h.room ) ], &next = m.regions[ size_t( h.next ) ];
            std::printf( "    %6.1f dB from a room of %5.0f m3 ringing %.2f s%s; yours: %6.1f dB, %5.0f m3, %.2f s%s (at %.0f %.0f %.0f)\n", h.db, next.volume, next.reverbTime[ 1 ] * OutdoorRing( next ), next.outdoor ? " outdoors" : "",
                h.own, own.volume, own.reverbTime[ 1 ] * OutdoorRing( own ), own.outdoor ? " outdoors" : "", h.at.x, h.at.y, h.at.z );
        }
        return 0;
    }

    void All()
    {
        TestGarageAnswers();
        TestHallAnswers();
    }
}
