#pragma once

// Walks through doorways in the engine (beta9): what a player hears while walking, dry sound and
// reverb apart, so a jump where the code changes from one kind of arrival to another (in sight,
// round the corner, through the openings) shows as one. Included by soundmap_tests.cpp, which
// provides Check, Fmt, Scene and EngineRig.

namespace walks
{
    // One 0.1 s step of a walk: where, and the energies heard (dB): the dry sound, the reverb.
    struct Step { Vec3 at; double dry, wet, total; int region; };

    // Walks `path` (points joined by straight lines) at `speed` u/s with a looping noise at `source`.
    inline std::vector<Step> Walk( EngineRig& rig, const std::vector<Vec3>& path, Vec3 source, int level, float speed = 150.0f )
    {
        auto listen = [ & ]( Vec3 at )
        {
            ListenerState l;
            l.position = at;
            rig.engine.SetListener( l );
        };
        listen( path[ 0 ] );
        for ( int i = 0; i < 4; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
        PlayParams p;
        p.sound = rig.noise;
        p.position = source;
        p.loop = true;
        p.level = level;
        const VoiceHandle h = rig.engine.Play( p );
        for ( int i = 0; i < 40; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
        auto db = []( double e ) { return 10.0 * std::log10( std::max( 1e-20, e ) ); };
        std::vector<Step> steps;
        double m0[ 5 ], m1[ 5 ];
        rig.engine.Meter( m0 );
        for ( size_t leg = 0; leg + 1 < path.size(); leg++ )
        {
            const Vec3 d = path[ leg + 1 ] - path[ leg ];
            const float len = std::sqrt( Dot( d, d ) );
            const int n = std::max( 1, int( std::lround( len / ( speed * 0.05f ) ) ) );
            for ( int i = 1; i <= n; i++ )
            {
                // Two ticks of 50 ms per step, the real time of the walk (the workers follow it).
                const Vec3 at = path[ leg ] + d * ( float( i ) / float( n ) );
                listen( at );
                for ( int k = 0; k < 5; k++ ) { rig.Render( 0.01f ); std::this_thread::sleep_for( std::chrono::milliseconds( 8 ) ); }
                if ( i % 2 != 0 && i != n ) continue;
                rig.engine.Meter( m1 );
                const double frames = std::max( 1.0, m1[ 4 ] - m0[ 4 ] );
                const double dry = ( ( m1[ 0 ] - m0[ 0 ] ) + ( m1[ 1 ] - m0[ 1 ] ) ) / frames, wet = ( ( m1[ 2 ] - m0[ 2 ] ) + ( m1[ 3 ] - m0[ 3 ] ) ) / frames;
                steps.push_back( { at, db( dry ), db( wet ), db( dry + wet ), rig.engine.Stats().listenerRegion } );
                std::copy( m1, m1 + 5, m0 );
            }
        }
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.5f );
        return steps;
    }

    inline double WorstStep( const std::vector<Step>& s, double Step::*what, size_t span = 1 )
    {
        double worst = 0.0;
        for ( size_t i = span; i < s.size(); i++ ) worst = std::max( worst, std::fabs( s[ i ].*what - s[ i - span ].*what ) );
        return worst;
    }

    inline void Print( const char* name, const std::vector<Step>& s )
    {
        std::printf( "    %s (x, y: dry / reverb / total dB, room)\n", name );
        for ( size_t i = 0; i < s.size(); i++ )
            std::printf( "      %5.0f %5.0f: %6.1f %6.1f %6.1f  %d\n", s[ i ].at.x, s[ i ].at.y, s[ i ].dry, s[ i ].wet, s[ i ].total, s[ i ].region );
    }

    // From a room into the next one through its doorway, the sound in sight all the way; then aside,
    // out of sight, along the wall.
    inline void TestDoorwayWalk( bool print = false )
    {
        std::puts( "walking through a doorway in the engine (beta9)" );
        EngineRig rig;
        if ( !rig.Start() ) { Check( false, "engine starts" ); return; }
        Scene s( 0.15f );
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 416, 172, 144 } );
        s.Add( { 400, 228, 0 }, { 416, 400, 144 } );
        s.Add( { 400, 172, 104 }, { 416, 228, 144 } );
        auto m = std::make_shared<SoundMap>();
        if ( !s.Bake( *m, { { 200, 200, 64 } } ) ) { Check( false, "the two rooms bake" ); return; }
        rig.Use( s, m );
        const Vec3 source{ 100, 200, 64 };
        // The dry sound alone is looked at here, so its room takes nothing of it: out of the room it would
        // get that back while all together falls (far_tests.h walks here with that on).
        EngineSettings es;
        es.farRoom = 0.0f;
        rig.engine.SetSettings( es );
        for ( int level : { 75, 140 } )
        {
            const auto through = Walk( rig, { { 300, 200, 64 }, { 620, 200, 64 } }, source, level );
            const auto aside = Walk( rig, { { 480, 200, 64 }, { 480, 60, 64 } }, source, level );
            if ( print ) { Print( Fmt( "level %d, straight through", level ).c_str(), through ); Print( Fmt( "level %d, aside behind the wall", level ).c_str(), aside ); }
            // In sight all the way: the dry sound only falls with the distance (5 m to 13 m: 9 dB at
            // level 75), no jump where the room changes. In beta8 it rose by 1.6 dB just past the door
            // (the sound in sight and its way through the opening both counted).
            double rise = 0.0, low = 1e9;
            for ( const Step& x : through ) { low = std::min( low, x.dry ); rise = std::max( rise, x.dry - low ); }
            Check( rise < 1.0, Fmt( "level %d: walking away from a sound through a doorway it never gets louder (at most %+.1f dB)", level, rise ) );
            Check( WorstStep( through, &Step::total ) < 3.0, Fmt( "level %d: and no step over 3 dB in 0.1 s (%.1f)", level, WorstStep( through, &Step::total ) ) );
            Check( WorstStep( aside, &Step::total ) < 3.0, Fmt( "level %d: stepping aside behind the wall: at most %.1f dB in 0.1 s, %.1f dB in all", level, WorstStep( aside, &Step::total ), aside.front().total - aside.back().total ) );
        }
        rig.engine.Shutdown();
    }

    // Every voice taken (beta9): the one that gives way is the one you hear least, walls included.
    // It went by the distance alone, so a sound behind a thick wall stayed and an audible one went.
    inline void TestGiveWay()
    {
        std::puts( "which voice gives way (beta9)" );
        EngineRig rig;
        if ( !rig.Start() ) { Check( false, "engine starts" ); return; }
        Scene s( 0.15f );
        s.Add( { -2000, -2000, -16 }, { 2000, 2000, 0 } );
        s.Add( { 100, -1500, 0 }, { 300, 1500, 1500 } );   // 5 m of concrete ahead
        s.Finish();
        rig.engine.GetOcclusion()->SetWorld( s.world, s.materials );
        ListenerState l;
        l.position = { 0, 0, 64 };
        rig.engine.SetListener( l );
        auto play = [ & ]( Vec3 at )
        {
            PlayParams p;
            p.sound = rig.noise;
            p.position = at;
            p.loop = true;
            p.level = 75;
            return rig.engine.Play( p );
        };
        auto settle = [ & ]( int n ) { for ( int i = 0; i < n; i++ ) { rig.Render( 0.02f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); } };
        const VoiceHandle behind = play( { 340, 0, 64 } );   // 8.6 m, behind the wall
        std::vector<VoiceHandle> open;
        for ( int i = 0; i < 63; i++ ) open.push_back( play( { -420.0f, -300.0f + 10.0f * float( i ), 64 } ) );   // 11 m and more, in the open
        settle( 30 );
        const uint32_t before = rig.engine.Stats().stolenVoices;
        const VoiceHandle fresh = play( { -400, 0, 64 } );
        settle( 10 );
        int left = 0;
        for ( VoiceHandle h : open ) left += rig.engine.VoiceAlive( h ) ? 1 : 0;
        Check( fresh != kNoVoice && rig.engine.Stats().stolenVoices == before + 1 && !rig.engine.VoiceAlive( behind ) && left == 63,
            Fmt( "the sound behind 5 m of concrete gives way, not one of the 63 further ones you hear (%d left)", left ) );
        rig.engine.StopAll();
        rig.engine.Shutdown();
    }
}
