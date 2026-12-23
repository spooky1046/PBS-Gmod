// beta15: how loud far sounds are (distance.h, DistanceSettings::full) and what the room they are in takes
// of them (ShareWithRoom, EngineSettings::farRoom). docs/BETA14_PLAN.md, C and D. Included by
// soundmap_tests.cpp.

namespace fartests
{
    double Db( double amplitude ) { return 20.0 * std::log10( std::max( 1e-12, amplitude ) ); }

    void TestFarGuns()
    {
        std::puts( "guns get quieter with distance, the rest doesn't" );
        DistanceSettings on, off, half, twice, wide, wider;
        off.full = 0.0f;
        half.full = 0.5f;
        twice.full = 2.0f;
        wide.distanceScale = 2.0f;
        wider.distanceScale = 3.0f;
        // By hand: ( 6 / 10 )^0.5 = -2.2 dB, ( 6 / 30 )^0.5 = -7.0; at 100 m -12.2 and the fade of today (-1.7).
        const double at[ 4 ] = { Db( DistanceGain( 3, 140, on ) ), Db( DistanceGain( 10, 140, on ) ), Db( DistanceGain( 30, 140, on ) ), Db( DistanceGain( 100, 140, on ) ) };
        const double before = Db( DistanceGain( 100, 140, off ) );
        Check( std::fabs( at[ 0 ] ) < 0.01 && std::fabs( at[ 1 ] + 2.2 ) < 0.1 && std::fabs( at[ 2 ] + 7.0 ) < 0.1 && std::fabs( at[ 3 ] - before + 12.2 ) < 0.1 && before > -2.5,
            Fmt( "a gun at 3 / 10 / 30 / 100 m: %.1f / %.1f / %.1f / %.1f dB (100 m until now: %.1f)", at[ 0 ], at[ 1 ], at[ 2 ], at[ 3 ], before ) );
        const double scaled[ 2 ] = { Db( DistanceGain( 30, 140, wide ) ), Db( DistanceGain( 30, 140, wider ) ) };
        const double set[ 2 ] = { Db( DistanceGain( 30, 140, half ) ), Db( DistanceGain( 30, 140, twice ) ) };
        Check( std::fabs( scaled[ 0 ] + 4.0 ) < 0.1 && std::fabs( scaled[ 1 ] + 2.2 ) < 0.1, Fmt( "30 m with the Distance slider at 2 and 3: %.1f and %.1f dB", scaled[ 0 ], scaled[ 1 ] ) );
        Check( std::fabs( set[ 0 ] + 3.5 ) < 0.1 && std::fabs( set[ 1 ] + 14.0 ) < 0.1, Fmt( "30 m with its own slider at half and at double: %.1f and %.1f dB", set[ 0 ], set[ 1 ] ) );
        int changed = 0, louder = 0, risen = 0;
        for ( int level = 0; level <= 180; level += 5 )
            for ( float scale : { 0.5f, 1.0f, 3.0f } )
            {
                DistanceSettings a = on, b = off;
                a.distanceScale = b.distanceScale = scale;
                float last = 2.0f;
                for ( float d = 0.0f; d < 400.0f; d += 0.5f )
                {
                    const float now = DistanceGain( d, level, a ), game = DistanceGain( d, level, b );
                    changed += level <= 100 && now != game;
                    louder += now > game;
                    risen += now > last + 1e-6f;
                    last = now;
                    if ( GameDistanceGain( d, level, a ) != game ) changed++;
                    if ( WayGain( d, d * 1.5f + 1.0f, d * 1.5f + 1.0f, level, a ) > WayGain( d, d * 1.5f + 1.0f, d * 1.5f + 1.0f, level, b ) + 1e-6f ) louder++;
                }
            }
        Check( changed == 0 && louder == 0 && risen == 0, Fmt( "up to level 100 nothing changes (%d), nothing gets louder (%d), nor with distance (%d)", changed, louder, risen ) );
    }

    void TestShare()
    {
        std::puts( "what a room takes of a far sound" );
        // By hand: a hall with E 0.56 and 3.15 s, a gun (its reverb at 0.42): 0.0988 of ringing against 1.
        // At 20 m a real one would have 20 x e^( -0.04 x 20 / 3.15 ) = 15.5 times that against the gun, 1.53:
        // the gun keeps ( 1 + 0.0988 ) / ( 1 + 1.53 ), so gives 0.566. Its bounces keep 1 / sqrt( 20 ).
        const RoomShare gun = ShareWithRoom( 20.0f, 1.0f, 1.0f, 0.42f * 0.42f * 0.56f, 3.15f, 0.5f );
        Check( std::fabs( gun.sound - 0.566f ) < 0.003f && std::fabs( gun.bounces - 0.2236f ) < 0.001f, Fmt( "a gun 20 m off in a hall gives it %.3f of itself (0.566 by hand), its bounces keep %.3f", gun.sound, gun.bounces ) );
        const RoomShare close = ShareWithRoom( 1.0f, 1.0f, 1.0f, 0.0988f, 3.15f, 0.5f ), none = ShareWithRoom( 20.0f, 1.0f, 1.0f, 0.0988f, 3.15f, 0.0f );
        const RoomShare odd = ShareWithRoom( 20.0f, 1.0f, 1.0f, std::nanf( "" ), 3.15f, 0.5f );
        Check( close.sound < 0.001f && close.bounces == 1.0f && none.sound == 0.0f && none.bounces == 1.0f && odd.sound == 0.0f, "nothing from a sound next to you, nor with the setting at 0, nor without a sensible room" );
        // The room never gets less than it has, nor more than four times the sound.
        int bad = 0;
        for ( float r = 0.0f; r < 200.0f; r += 1.0f )
            for ( float e : { 0.001f, 0.05f, 0.5f, 5.0f, 40.0f } )
                for ( float g : { 1.0f, 0.3f, 0.01f } )
                    for ( float q : { 0.25f, 0.5f, 1.0f } )
                    {
                        const RoomShare x = ShareWithRoom( r, g, 1.0f, e, 1.0f, q );
                        const float room = ( e + g * g * x.sound ) / std::max( 1e-12f, g * g * ( 1.0f - x.sound ) );
                        bad += !( x.sound >= 0.0f && x.sound < 1.0f && x.bounces > 0.0f && x.bounces <= 1.0f && room <= std::max( 4.0f, e / ( g * g ) ) * 1.01f );
                    }
        Check( bad == 0, "at most four times the sound, never less than it has" );
    }

    // A hall of 24 x 12 x 6 m, a pillar in it, and a room next door (door 72 wide, 96 high).
    bool Hall( Scene& s, SoundMap& m )
    {
        s.Shell( { 0, 0, 0 }, { 1361, 472, 236 } );
        s.Add( { 945, 0, 0 }, { 961, 200, 236 } );
        s.Add( { 945, 272, 0 }, { 961, 472, 236 } );
        s.Add( { 945, 200, 96 }, { 961, 272, 236 } );
        s.Add( { 460, 40, 0 }, { 500, 120, 236 } );
        return s.Bake( m, { { 400, 236, 64 }, { 1200, 236, 64 } } ) && m.RegionAt( { 400, 236, 64 } ) != m.RegionAt( { 1200, 236, 64 } );
    }

    void Set( EngineRig& rig, float farRoom, float full, float bounces = 1.0f )
    {
        EngineSettings es;
        es.farRoom = farRoom;
        es.distance.full = full;
        es.earlyLevel = bounces;
        rig.engine.SetSettings( es );
    }

    // A steady noise's middle band (dB), once nothing rings from before.
    double Loud( EngineRig& rig, Vec3 you, Vec3 source, int level, uint32_t flags = 0 )
    {
        ListenerState l;
        l.position = you;
        rig.engine.SetListener( l );
        for ( int i = 0; i < 200 && ( i < 5 || rig.engine.Stats().roomReverbs > 0 ); i++ ) { rig.Render( 0.1f ); if ( i < 5 ) std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); }
        PlayParams p;
        p.sound = rig.noise;
        p.position = source;
        p.loop = true;
        p.level = level;
        p.flags = flags;
        p.reverbSend = level >= 120 ? 0.6f : 1.0f;   // as the addon sends them
        const VoiceHandle h = rig.engine.Play( p );
        for ( int i = 0; i < 40; i++ ) { rig.Render( 0.08f ); std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) ); }
        const double heard = BandDb( rig.Render( 1.5f ), 2500.0f ).Both();
        rig.engine.Stop( h, 0.0f );
        return heard;
    }

    void TestHallTakesItsShare()
    {
        std::puts( "the hall takes its share, all together stays as loud" );
        Scene s( 0.08f );
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !Hall( s, *m ) || !rig.Start() ) { Check( false, "the hall and the room next to it bake, the engine starts" ); return; }
        rig.Use( s, m );
        const Vec3 gun{ 60, 330, 64 };
        // (Within 1 dB: a head hears a sound in front up to 0.9 dB louder than the same energy from all round,
        // 0.4 to 0.6 from the sides and behind; measured at 20 m here.)
        const struct { const char* where; Vec3 you, from; double most; } spots[] = {
            { "20 m off in plain view", { 847, 330, 64 }, gun, 1.0 },
            { "10 m off", { 454, 330, 64 }, gun, 1.0 },
            { "behind a pillar", { 860, 80, 64 }, { 100, 80, 64 }, 1.0 },
            { "through the wall", { 1200, 60, 64 }, { 300, 80, 64 }, 1.0 },
            { "3 m outside its open door", { 1079, 236, 64 }, { 200, 236, 64 }, 1.0 } };
        for ( int level : { 140, 100 } )
            for ( const auto& spot : spots )
            {
                Set( rig, 0.0f, 0.0f );
                const double game = Loud( rig, spot.you, spot.from, level );
                Set( rig, 0.5f, 0.0f );
                const double shared = Loud( rig, spot.you, spot.from, level );
                // (A gun's distance takes from the sound itself, not from what it gave the hall.)
                Set( rig, 0.5f, 1.0f );
                const double with = level > 100 ? Loud( rig, spot.you, spot.from, level ) : shared;
                Check( std::fabs( shared - game ) < spot.most && with < shared + 0.3, Fmt( "level %d, %s: %+.1f dB in all, %+.1f with the distance's part", level, spot.where, shared - game, with - game ) );
            }
        // Sounds without a direction keep what they have.
        Set( rig, 0.0f, 1.0f );
        const double plain = Loud( rig, { 847, 330, 64 }, gun, 100, SOUND_OMNI );
        Set( rig, 1.0f, 1.0f );
        const double taken = Loud( rig, { 847, 330, 64 }, gun, 100, SOUND_OMNI );
        Check( std::fabs( taken - plain ) < 0.1, Fmt( "a sound without a direction: %+.2f dB", taken - plain ) );

        // The shot itself and its ring apart, a burst of 50 ms. By hand, with the hall's E 0.44 and 1.2 s: at 20 m
        // it gives 0.56 of itself (-3.6 dB, less what already rings in those 50 ms) and its ring gets
        // 1 + 0.56 / 0.158 = 6.6 dB more.
        auto noise = MakeNoise( rig.engine.SampleRate() );
        noise.frames = rig.engine.SampleRate() / 20;
        noise.samples.resize( size_t( noise.frames * noise.channels ) );
        const SoundId burst = rig.engine.Sounds().AddMade( "burst", std::move( noise ) );
        double ring[ 2 ] = {}, shot[ 2 ] = {};
        for ( int k = 0; k < 2; k++ )
        {
            Set( rig, k ? 0.5f : 0.0f, 0.0f, 0.0f );
            for ( int i = 0; i < 200 && ( i < 5 || rig.engine.Stats().roomReverbs > 0 ); i++ ) rig.Render( 0.1f );
            PlayParams p;
            p.sound = burst;
            p.position = gun;
            p.level = 140;
            p.reverbSend = 0.6f;
            const VoiceHandle h = rig.engine.Play( p );
            Propagation way;   // (it waits for its way: that has to be here before these 50 ms are over)
            for ( int i = 0; i < 400 && !rig.engine.GetOcclusion()->PropagationFor( ( h & 0xFFFF ) - 1, uint16_t( h >> 16 ), way ); i++ ) std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
            shot[ k ] = BandDb( rig.Render( 0.05f ), 2500.0f ).Both();
            rig.Render( 0.1f );
            ring[ k ] = BandDb( rig.Render( 0.4f ), 2500.0f ).Both();
        }
        const Region& hall = m->regions[ size_t( m->RegionAt( gun ) ) ];
        const float e = Propagator( *m ).Compute( gun, gun ).reverberant[ 1 ];
        Check( shot[ 1 ] < shot[ 0 ] - 1.0 && shot[ 1 ] > shot[ 0 ] - 5.0 && std::fabs( ring[ 1 ] - ring[ 0 ] - 6.6 ) < 1.0,
            Fmt( "a shot 20 m off: itself %+.1f dB, its ring %+.1f dB (the hall: E %.2f, %.1f s)", shot[ 1 ] - shot[ 0 ], ring[ 1 ] - ring[ 0 ], e, hall.reverbTime[ 1 ] ) );
        rig.engine.Shutdown();
    }

    // A gun 20 m off that points away from you: 10 dB quieter for you, and the hall rings as loud
    // (PlayParams::roomSend; docs/BETA14_PLAN.md, E). The shares of the room and the distance are on.
    void TestGunPointsAway()
    {
        std::puts( "a gun that points away: quieter, its echo isn't" );
        Scene s( 0.08f );
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !Hall( s, *m ) || !rig.Start() ) { Check( false, "the hall bakes, the engine starts" ); return; }
        rig.Use( s, m );
        auto noise = MakeNoise( rig.engine.SampleRate() );
        noise.frames = rig.engine.SampleRate() / 20;
        noise.samples.resize( size_t( noise.frames * noise.channels ) );
        const SoundId burst = rig.engine.Sounds().AddMade( "burst", std::move( noise ) );
        double shot[ 2 ] = {}, ring[ 2 ] = {}, shotHigh[ 2 ] = {}, ringHigh[ 2 ] = {};
        for ( int k = 0; k < 4; k++ )   // at you and away; without rooms for the shot itself, then with them
        {
            const bool away = k % 2 == 1, rooms = k >= 2;
            Set( rig, 0.5f, 1.0f, 0.0f );
            rig.ReverbLevel( rooms ? 0.42f : 0.0f );
            ListenerState l;
            l.position = { 847, 330, 64 };
            rig.engine.SetListener( l );
            for ( int i = 0; i < 200 && ( i < 5 || rig.engine.Stats().roomReverbs > 0 ); i++ ) { rig.Render( 0.1f ); if ( i < 5 ) std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); }
            PlayParams p;
            p.sound = burst;
            p.position = { 60, 330, 64 };
            p.level = 140;
            p.reverbSend = 0.6f;
            p.volume = away ? std::pow( 10.0f, -0.5f ) : 1.0f;
            p.roomSend = 1.0f / p.volume;
            p.directHighDb = away ? -6.0f : 0.0f;
            const VoiceHandle h = rig.engine.Play( p );
            Propagation way;
            for ( int i = 0; i < 400 && !rig.engine.GetOcclusion()->PropagationFor( ( h & 0xFFFF ) - 1, uint16_t( h >> 16 ), way ); i++ ) std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
            const std::vector<float> first = rig.Render( 0.05f );
            rig.Render( 0.1f );
            const std::vector<float> after = rig.Render( 0.4f );
            if ( !rooms ) { shot[ away ] = BandDb( first, 1000.0f ).Both(); shotHigh[ away ] = BandDb( first, 10000.0f ).Both(); }
            else { ring[ away ] = BandDb( after, 1000.0f ).Both(); ringHigh[ away ] = BandDb( after, 10000.0f ).Both(); }
        }
        // (The shelf starts at 3.5 kHz: of its 6 dB about 4 are there in the band round 10 kHz, 0.3 at 1 kHz.)
        Check( std::fabs( shotHigh[ 0 ] - shotHigh[ 1 ] - 14.0 ) < 1.0 && std::fabs( ringHigh[ 0 ] - ringHigh[ 1 ] ) < 0.5, Fmt( "its treble: the shot itself %+.1f dB, the hall's ring %+.1f", shotHigh[ 1 ] - shotHigh[ 0 ], ringHigh[ 1 ] - ringHigh[ 0 ] ) );
        Check( std::fabs( shot[ 0 ] - shot[ 1 ] - 10.3 ) < 0.5 && std::fabs( ring[ 0 ] - ring[ 1 ] ) < 0.5, Fmt( "pointing away: the shot itself %+.1f dB, the hall's ring %+.1f", shot[ 1 ] - shot[ 0 ], ring[ 1 ] - ring[ 0 ] ) );
        rig.engine.Shutdown();
    }

    // Outside there is no room to give anything to; and what distance takes doesn't come back as reverb.
    void TestInTheOpen()
    {
        std::puts( "in the open a far gun is only quieter" );
        Scene s( 0.05f );
        SkyYard( s, 2200, 1200 );
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        BakeSettings bake;
        bake.voxel = 48.0f;
        if ( !s.Bake( *m, { { 0, 0, 64 } }, {}, bake ) || !rig.Start() ) { Check( false, "the yard bakes, the engine starts" ); return; }
        rig.Use( s, m );
        const Vec3 you{ -1950, 0, 64 };
        for ( float metres : { 30.0f, 97.0f } )
        {
            const Vec3 at{ you.x + metres / kMetresPerUnit, 0, 64 };
            Set( rig, 0.0f, 0.0f );
            const double game = Loud( rig, you, at, 140 );
            Set( rig, 0.0f, 1.0f );
            const double less = Loud( rig, you, at, 140 );
            Set( rig, 0.5f, 1.0f );
            const double both = Loud( rig, you, at, 140 );
            const double want = 10.0 * std::log10( 6.0 / metres );
            Check( std::fabs( both - less ) < 0.5 && std::fabs( less - game - want ) < 1.0, Fmt( "%.0f m: %.1f dB against the normal game (%.1f by hand), %+.1f more by the yard's share", metres, less - game, want, both - less ) );
        }
        rig.engine.Shutdown();
    }

    // Out of a hall with a sound in it, through the door and away: all together never gets louder.
    void TestWalkOut()
    {
        std::puts( "walking out of a hall while something plays in it" );
        Scene s( 0.08f );
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !Hall( s, *m ) || !rig.Start() ) { Check( false, "the hall bakes, the engine starts" ); return; }
        rig.Use( s, m );
        for ( int level : { 75, 140 } )
        {
            const auto out = walks::Walk( rig, { { 500, 236, 64 }, { 1300, 236, 64 } }, { 100, 236, 64 }, level );
            double low = 1e9, rise = 0.0;
            for ( const auto& x : out ) { low = std::min( low, x.total ); rise = std::max( rise, x.total - low ); }
            Check( rise < 1.5 && walks::WorstStep( out, &walks::Step::total ) < 3.0, Fmt( "level %d: at most %+.1f dB louder on the way, no step over %.1f dB in 0.1 s", level, rise, walks::WorstStep( out, &walks::Step::total ) ) );
        }
        rig.engine.Shutdown();
    }

    void RunFarTests()
    {
        TestFarGuns();
        TestShare();
        TestHallTakesItsShare();
        TestGunPointsAway();
        TestInTheOpen();
        TestWalkOut();
    }
}
