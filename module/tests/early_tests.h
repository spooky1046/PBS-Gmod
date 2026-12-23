#pragma once

// The first bounce off the walls (beta10, plan P1; acoustics/early_reflections.h): which surfaces
// mirror a sound to you, and what that sounds like in the engine. Included by soundmap_tests.cpp.

#include "acoustics/early_reflections.h"

namespace earlytests
{
    // How far apart two ears' energies are, left minus right, dB.
    double Lean( const std::vector<float>& stereo )
    {
        double e[ 2 ] = { 0, 0 };
        for ( size_t i = 0; i < stereo.size(); i++ ) e[ i & 1 ] += double( stereo[ i ] ) * stereo[ i ];
        return 10.0 * std::log10( std::max( 1e-20, e[ 0 ] ) / std::max( 1e-20, e[ 1 ] ) );
    }

    // First sample frame louder than `share` of the loudest one.
    int Onset( const std::vector<float>& stereo, float share )
    {
        float peak = 0.0f;
        for ( float x : stereo ) peak = std::max( peak, std::fabs( x ) );
        for ( size_t i = 0; i < stereo.size(); i++ )
            if ( std::fabs( stereo[ i ] ) >= share * peak && peak > 0.0f ) return int( i / 2 );
        return -1;
    }

    void TestSurfaces()
    {
        std::puts( "first bounces: which walls mirror a sound" );
        auto metres = []( Vec3 a, Vec3 b ) { return UnitsToMetres( std::sqrt( Dot( a - b, a - b ) ) ); };
        auto lengthOf = [ & ]( const early::Path& p, Vec3 listener, Vec3 source )
        {
            return metres( source - p.normal * ( 2.0f * ( Dot( p.normal, source ) - p.dist ) ), listener );
        };
        {
            // A plain room, its left wall made of two brushes side by side.
            Scene s( 0.2f );
            s.Shell( { 0, 0, 0 }, { 600, 300, 128 } );
            s.world->solids.pop_back();
            s.Add( { 0, 300, 0 }, { 290, 316, 128 } );
            s.Add( { 290, 300, 0 }, { 600, 316, 128 } );
            s.Finish();
            const Vec3 you{ 150, 100, 64 }, sound{ 400, 200, 50 };
            std::vector<early::Surface> surfaces;
            const auto t0 = std::chrono::steady_clock::now();
            for ( int k = 0; k < 20; k++ ) { surfaces.clear(); early::FindSurfaces( *s.world, s.materials, you, surfaces ); }
            const double us = std::chrono::duration<double, std::micro>( std::chrono::steady_clock::now() - t0 ).count() / 20.0;
            Check( surfaces.size() == 6 && us < 1000.0, Fmt( "a room has 6 surfaces, one wall of it made of two pieces: %zu found in %.0f us", surfaces.size(), us ) );
            auto clear = [ & ]( Vec3 a, Vec3 b ) { return s.world->FirstHit( a, b ) >= 0.999f; };
            const early::Paths p = early::Reflect( *s.world, s.materials, surfaces, you, sound, clear );
            // By hand: the sound mirrored in each wall.
            const Vec3 images[ 6 ] = { { -400, 200, 50 }, { 800, 200, 50 }, { 400, -200, 50 }, { 400, 400, 50 }, { 400, 200, -50 }, { 400, 200, 206 } };
            int matched = 0;
            for ( const Vec3& image : images )
                for ( int k = 0; k < p.count; k++ )
                    if ( std::fabs( lengthOf( p.paths[ k ], you, sound ) - metres( image, you ) ) < 0.01f ) { matched++; break; }
            Check( p.count == 6 && matched == 6, Fmt( "each of them bounces the sound to you, as far as it goes by hand: %d of 6 (%d bounces)", matched, p.count ) );
            const float kept = std::sqrt( 0.8f * 0.95f );   // 20 % absorbed, 5 % scattered
            Check( p.count > 0 && std::fabs( p.paths[ 0 ].mid - kept ) < 0.01f, Fmt( "a wall that takes 20 %% gives back %.2f of it (expected %.2f)", p.paths[ 0 ].mid, kept ) );
            // A carpet takes the middle and the treble and leaves the bass (review 4: the bass went with
            // the middle, 4 dB too low, and a carpet's bounce kept the tone of a hard floor's).
            const float carpet[ 3 ] = { 0.24f, 0.69f, 0.73f };
            for ( int b = 0; b < 3; b++ ) s.materials[ 0 ].absorption[ b ] = carpet[ b ];
            const early::Paths soft = early::Reflect( *s.world, s.materials, surfaces, you, sound, clear );
            const float bassDb = soft.count > 0 ? 20.0f * std::log10( soft.paths[ 0 ].low / soft.paths[ 0 ].mid ) : 0.0f;
            Check( std::fabs( bassDb - 3.9f ) < 0.1f, Fmt( "off a carpet the bass comes back %.1f dB stronger than the middle (3.9)", bassDb ) );
        }
        {
            // Openings and things in the way. A long room; a doorway in its left wall just where the
            // bounce would be.
            const Vec3 you{ 100, 60, 64 }, sound{ 300, 60, 64 };
            auto fromLeft = [ & ]( Scene& s )
            {
                std::vector<early::Surface> surfaces;
                early::FindSurfaces( *s.world, s.materials, you, surfaces );
                const early::Paths p = early::Reflect( *s.world, s.materials, surfaces, you, sound, [ & ]( Vec3 a, Vec3 b ) { return s.world->FirstHit( a, b ) >= 0.999f; } );
                for ( int k = 0; k < p.count; k++ )
                    if ( p.paths[ k ].normal.y < -0.9f && std::fabs( p.paths[ k ].dist + 200.0f ) < 1.0f ) return true;
                return false;
            };
            Scene solid( 0.1f );
            solid.Shell( { 0, 0, 0 }, { 400, 200, 128 } );
            solid.Finish();
            Scene door( 0.1f );
            door.Shell( { 0, 0, 0 }, { 400, 200, 128 } );
            door.world->solids.pop_back();
            door.Add( { 0, 200, 0 }, { 170, 216, 128 } );
            door.Add( { 230, 200, 0 }, { 400, 216, 128 } );
            door.Finish();
            Scene pillar( 0.1f );
            pillar.Shell( { 0, 0, 0 }, { 400, 200, 128 } );
            pillar.Add( { 140, 110, 0 }, { 170, 140, 128 } );
            pillar.Finish();
            const bool a = fromLeft( solid ), b = fromLeft( door ), c = fromLeft( pillar );
            Check( a && !b && !c, Fmt( "the left wall bounces it (%s), its doorway doesn't (%s), nor with a pillar in the way (%s)", a ? "yes" : "no", b ? "bounces" : "right", c ? "bounces" : "right" ) );
        }
        {
            // A yard: four walls and a sky. A car (a moving object) parked in front of the left wall.
            Scene s( 0.1f );
            s.Shell( { 0, 0, 0 }, { 400, 400, 256 } );
            s.world->solids[ 1 ].surface = 1;   // the ceiling is sky
            s.Finish();
            Occlusion o( 4 );
            o.SetWorld( s.world, s.materials );
            const Vec3 you{ 100, 200, 64 }, sound{ 300, 200, 64 };
            auto facing = []( const early::Paths& p, Vec3 n ) { for ( int k = 0; k < p.count; k++ ) if ( Dot( p.paths[ k ].normal, n ) > 0.99f ) return true; return false; };
            const early::Paths open = o.ComputeEarly( you, sound );
            const Vec3 lo{ -30, -15, -40 }, hi{ 30, 15, 40 };
            std::vector<Vec3> soup;
            auto quad = [ & ]( Vec3 p, Vec3 q, Vec3 r, Vec3 t ) { for ( Vec3 v : { p, q, r, p, r, t } ) soup.push_back( v ); };
            quad( { lo.x, lo.y, lo.z }, { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, lo.y, lo.z } );
            quad( { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } );
            quad( { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z } );
            quad( { lo.x, hi.y, lo.z }, { lo.x, hi.y, hi.z }, { hi.x, hi.y, hi.z }, { hi.x, hi.y, lo.z } );
            quad( { lo.x, lo.y, lo.z }, { lo.x, lo.y, hi.z }, { lo.x, hi.y, hi.z }, { lo.x, hi.y, lo.z } );
            quad( { hi.x, lo.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { hi.x, lo.y, hi.z } );
            o.SetHullObject( 7, { soup }, -1, geo::Transform::FromAngles( { 200, 360, 64 }, { 0, 0, 0 } ) );
            const early::Paths parked = o.ComputeEarly( you, sound );
            Check( !facing( open, { 0, 0, -1 } ) && facing( open, { 0, -1, 0 } ) && !facing( parked, { 0, -1, 0 } ) && facing( parked, { 0, 1, 0 } ),
                Fmt( "outdoors nothing comes back from the sky, and a car in front of a wall keeps that wall's bounce from you (%d bounces, then %d)", open.count, parked.count ) );
        }
        {
            // Loudness: next to your ear and far away, against the straight sound.
            const DistanceSettings d;
            const float slap = 20.0f * std::log10( early::Gain( 0.0f, 2.0f, 140, d ) ), same = 20.0f * std::log10( early::Gain( 10.0f, 10.5f, 75, d ) / DistanceGain( 10.0f, 75, d ) );
            bool ordered = true;
            for ( int level : { 60, 75, 90, 110, 140 } )
                for ( float straight = 0.0f; straight < 40.0f; straight += 0.7f )
                    for ( float more = 0.5f; more < 40.0f; more += 1.3f )
                        if ( early::Gain( straight, straight + more, level, d ) > DistanceGain( straight, level, d ) + 1e-5f ) ordered = false;
            Check( std::fabs( slap + 6.0f ) < 0.1f && same > -1.5f && same < 0.0f && ordered, Fmt( "a wall a metre away slaps your own shot back at %.1f dB; a bounce hardly longer than the way itself is %.1f dB; never louder than the sound", slap, same ) );
        }
    }

    // A walk past walls with a steady tone: the echo's delay moves all the time, and nothing but the
    // tone (a little bent) may come out.
    void TestWalk( Engine& engine )
    {
        const int rate = engine.SampleRate(), n = engine.FrameSize();
        EarlyBus bus;
        EarlyVoice voice;
        voice.Init( rate, n );
        if ( !bus.Init( engine.Context(), engine.Hrtf(), rate, n ) ) { Check( false, "the bounces' directions can be made" ); return; }
        early::Paths both, one;
        both.count = 2;
        both.paths[ 0 ] = { { 0, -1, 0 }, -120.0f, 0.9f, 0.9f, 0.8f };   // a wall at y = 120, seen from below
        both.paths[ 1 ] = { { 0, 1, 0 }, -300.0f, 0.9f, 0.9f, 0.8f };    // and one at y = -300
        one = both;
        one.count = 1;
        const DistanceSettings distance;
        const float hz = 600.0f;
        std::vector<float> in( static_cast<size_t>( n ) ), l( static_cast<size_t>( n ) ), r( static_cast<size_t>( n ) ), out;
        const int blocks = rate * 4 / n;
        double phase = 0.0;
        for ( int b = 0; b < blocks; b++ )
        {
            // Running (300 units a second) past the sound, the game at 60 frames a second.
            const float seconds = std::floor( float( b * n ) / float( rate ) * 60.0f ) / 60.0f;
            const Vec3 you{ -600.0f + 300.0f * seconds, 40.0f * std::sin( seconds * 2.0f ), 64.0f }, sound{ 0, -60, 64 };
            for ( float& x : in ) { x = 0.25f * float( std::sin( phase ) ); phase += 6.283185307 * hz / rate; }
            EarlyVoice::Block block;
            block.in = in.data();
            block.source = sound;
            block.listener = you;
            block.straight = UnitsToMetres( std::sqrt( Dot( sound - you, sound - you ) ) );
            block.level = 90;
            block.distance = &distance;
            block.gain = 1.0f;
            // One wall ends for a while (its mirror point on a doorway).
            const early::Paths& now = ( b / 60 ) % 3 == 1 ? one : both;
            bus.Begin();
            voice.Process( block, &now, bus );
            std::fill( l.begin(), l.end(), 0.0f );
            std::fill( r.begin(), r.end(), 0.0f );
            ListenerState listener;
            listener.position = you;
            bus.Render( listener, false, 1.0f, l.data(), r.data() );
            for ( int i = 0; i < n; i++ ) { out.push_back( l[ size_t( i ) ] ); out.push_back( r[ size_t( i ) ] ); }
        }
        // Past the tone's own start: what is left above 4 kHz (three 12 dB/octave high-passes).
        const size_t from = size_t( rate );
        double all = 0.0, above = 0.0;
        {
            const float w = 6.2831853f * 4000.0f / float( rate ), alpha = std::sin( w ) / ( 2.0f * 0.7071f ), c = std::cos( w ), a0 = 1.0f + alpha;
            double x[ 3 ][ 4 ] = {};
            for ( size_t i = 0; i < out.size(); i += 2 )
            {
                double y = out[ i ];
                if ( i >= from ) all += y * y;
                for ( auto& s : x )
                {
                    const double z = ( ( 1.0 + c ) / 2.0 * ( y - 2.0 * s[ 0 ] + s[ 1 ] ) + 2.0 * c * s[ 2 ] - ( 1.0 - alpha ) * s[ 3 ] ) / a0;
                    s[ 1 ] = s[ 0 ]; s[ 0 ] = y; s[ 3 ] = s[ 2 ]; s[ 2 ] = z;
                    y = z;
                }
                if ( i >= from ) above += y * y;
            }
        }
        const double dirt = 10.0 * std::log10( std::max( 1e-20, above ) / std::max( 1e-20, all ) );
        float worst = 0.0f;
        for ( size_t i = from; i < out.size(); i += 2 ) worst = std::max( worst, std::fabs( out[ i ] - 2.0f * out[ i - 2 ] + out[ i - 4 ] ) );
        // A steady 600 Hz tone of this level bends by at most (2 pi f / rate)^2 of its height a sample.
        const float bend = 0.25f * 2.0f * std::pow( 6.2831853f * hz / float( rate ), 2.0f );
        Check( dirt < -50.0 && worst < bend * 1.5f, Fmt( "running past walls, a steady tone's echoes stay clean: %.0f dB of anything above 4 kHz, sharpest bend %.4f (the tone's own up to %.4f)", dirt, worst, bend ) );
        bus.Shutdown();
    }

    // Steam Audio's buffers come as the memory was left: the first bounce of a direction must not have
    // that under it (beta10 had: a click, once per direction and engine start).
    void TestCleanStart( Engine& engine )
    {
        const int n = engine.FrameSize();
        float loudest = 0.0f;
        bool made = true;
        for ( int round = 0; round < 20 && made; round++ )
        {
            // Memory of that size, used and given back.
            std::vector<std::vector<float>> used;
            for ( int k = 0; k < 64; k++ ) used.emplace_back( size_t( n ), 1.0f );
            used.clear();
            EarlyBus bus;
            made = bus.Init( engine.Context(), engine.Hrtf(), engine.SampleRate(), n );
            if ( made )
            {
                const std::vector<float> silence( size_t( n ), 0.0f );
                float all[ EarlyBus::kDirections ];
                std::fill( all, all + EarlyBus::kDirections, 1.0f );
                std::vector<float> l( size_t( n ), 0.0f ), r( size_t( n ), 0.0f );
                bus.Begin();
                bus.Add( silence.data(), all, all );
                bus.Render( ListenerState{}, false, 1.0f, l.data(), r.data() );
                for ( int i = 0; i < n; i++ ) if ( !( std::fabs( l[ size_t( i ) ] ) <= loudest ) ) loudest = std::isfinite( l[ size_t( i ) ] ) ? std::fabs( l[ size_t( i ) ] ) : 1e30f;
                // Leave something in them for the next round.
                const std::vector<float> loud( size_t( n ), 1.0f );
                bus.Add( loud.data(), all, all );
            }
            bus.Shutdown();
        }
        Check( made && loudest == 0.0f, Fmt( "silence bounces as silence from the first block on (loudest %.3g)", loudest ) );
    }

    // What a surface keeps of each band is what is heard of its bounce.
    void TestBounceTone( Engine& engine )
    {
        const int rate = engine.SampleRate(), n = engine.FrameSize();
        const DistanceSettings distance;
        double tone[ 2 ][ 3 ];
        for ( int soft = 0; soft < 2; soft++ )
        {
            EarlyBus bus;
            EarlyVoice voice;
            voice.Init( rate, n );
            if ( !bus.Init( engine.Context(), engine.Hrtf(), rate, n ) ) { Check( false, "the bounces' directions can be made" ); return; }
            early::Paths wall;
            wall.count = 1;
            wall.paths[ 0 ] = soft ? early::Path{ { 0, 0, 1 }, 0.0f, 0.87f, 0.56f, 0.52f } : early::Path{ { 0, 0, 1 }, 0.0f, 0.56f, 0.56f, 0.56f };
            std::mt19937 rng( 7 );
            std::normal_distribution<float> noise( 0.0f, 0.1f );
            std::vector<float> in( size_t( n ), 0.0f ), out;
            for ( int b = 0; b < rate * 2 / n; b++ )
            {
                for ( float& x : in ) x = noise( rng );
                EarlyVoice::Block block;
                block.in = in.data();
                block.source = { 80, 0, 64 };
                block.listener = { 0, 0, 64 };
                block.straight = UnitsToMetres( 80.0f );
                block.distance = &distance;
                block.gain = 1.0f;
                block.air = false;
                bus.Begin();
                voice.Process( block, &wall, bus );
                std::vector<float> l( size_t( n ), 0.0f ), r( size_t( n ), 0.0f );
                ListenerState listener;
                listener.position = block.listener;
                bus.Render( listener, false, 1.0f, l.data(), r.data() );
                if ( b * n > rate / 2 ) for ( int i = 0; i < n; i++ ) { out.push_back( l[ size_t( i ) ] ); out.push_back( r[ size_t( i ) ] ); }
            }
            const float hz[ 3 ] = { 250.0f, 2500.0f, 10000.0f };
            for ( int b = 0; b < 3; b++ ) tone[ soft ][ b ] = BandDb( out, hz[ b ], rate ).Both();
            bus.Shutdown();
        }
        const double low = tone[ 1 ][ 0 ] - tone[ 0 ][ 0 ], mid = tone[ 1 ][ 1 ] - tone[ 0 ][ 1 ], high = tone[ 1 ][ 2 ] - tone[ 0 ][ 2 ];
        Check( low > 2.8 && low < 4.0 && mid > -0.5 && mid < 1.2 && high < 0.2 && high > -1.2, Fmt( "a carpet's bounce against an even one of the same middle: bass %+.1f dB, middle %+.1f, treble %+.1f", low, mid, high ) );
    }

    void TestEarlyInEngine()
    {
        std::puts( "first bounces in the engine" );
        EngineRig rig;
        if ( !rig.Start() ) { Check( false, "engine starts" ); return; }
        TestCleanStart( rig.engine );
        TestWalk( rig.engine );
        TestBounceTone( rig.engine );
        const int rate = rig.engine.SampleRate();
        // A crack: 3 ms of noise with a hard start.
        SoundData crack;
        crack.channels = 1;
        crack.frames = rate * 3 / 1000;
        std::mt19937 rng( 5 );
        std::uniform_real_distribution<float> u( -0.5f, 0.5f );
        for ( int64_t i = 0; i < crack.frames; i++ ) crack.samples.push_back( ( i == 0 ? 0.5f : u( rng ) ) * std::exp( -float( i ) / 60.0f ) );
        const SoundId sound = rig.engine.Sounds().AddMade( "crack", crack );

        auto mode = [ & ]( int early )
        {
            OcclusionSettings o;
            o.early = early;
            rig.engine.GetOcclusion()->SetSettings( o );
            EngineSettings e;
            e.earlyLevel = early == EARLY_OFF ? 0.0f : 1.0f;
            rig.engine.SetSettings( e );
        };
        // The crack as heard, `seconds` of it, every earlier sound gone first. The occlusion thread gets
        // its time between Play and the first block, as it has in the game's real time.
        auto hear = [ & ]( Vec3 you, Vec3 at, bool own, float seconds, int level = 100, double* aliveFor = nullptr )
        {
            ListenerState l;
            l.position = you;
            rig.engine.SetListener( l );
            // Whole blocks only, so every play starts at the same place in one.
            std::vector<float> quiet( size_t( rig.engine.FrameSize() ) * 2 );
            for ( int i = 0; i < 3 * 120; i++ )
            {
                rig.engine.Render( quiet.data(), rig.engine.FrameSize() );
                if ( i % 120 == 0 ) std::this_thread::sleep_for( std::chrono::milliseconds( 40 ) );
            }
            PlayParams p;
            p.sound = sound;
            p.position = at;
            p.attached = own;
            p.level = level;
            const VoiceHandle h = rig.engine.Play( p );
            std::this_thread::sleep_for( std::chrono::milliseconds( 40 ) );
            std::vector<float> out;
            const int blocks = int( seconds * float( rate ) ) / rig.engine.FrameSize();
            for ( int b = 0; b < blocks; b++ )
            {
                rig.engine.Render( quiet.data(), rig.engine.FrameSize() );
                out.insert( out.end(), quiet.begin(), quiet.end() );
                if ( aliveFor && rig.engine.VoiceAlive( h ) ) *aliveFor = double( ( b + 1 ) * rig.engine.FrameSize() ) / rate;
            }
            return out;
        };
        auto minus = []( std::vector<float> a, const std::vector<float>& b ) { for ( size_t i = 0; i < a.size() && i < b.size(); i++ ) a[ i ] -= b[ i ]; return a; };

        // A long corridor 2.4 m wide, the floor and ceiling far enough to tell apart: your own shot,
        // 40 units (1 m) from the left wall and 56 from the right.
        Scene s( 0.1f );
        CorridorX( s, 0, 1300, true, true );
        auto map = std::make_shared<SoundMap>();
        s.Bake( *map, { { 600, 48, 64 } } );
        rig.Use( s, map );
        rig.ReverbLevel( 1.0f );
        const Vec3 you{ 600, 76, 64 };   // 20 units from the left wall (y = 96), 76 from the right
        mode( EARLY_OFF );
        const auto dry = hear( you, you, true, 0.25f );
        const auto again = hear( you, you, true, 0.25f );
        const double noise = TotalDb( minus( again, dry ) ) - TotalDb( dry );
        mode( EARLY_NEAR );
        const auto with = hear( you, you, true, 0.25f );
        const auto added = minus( with, dry );
        // The left wall's bounce alone: until the next one (floor and ceiling, 128 units of way) comes.
        const int start = Onset( dry, 0.2f ), first = Onset( added, 0.2f );
        const float leftWay = UnitsToMetres( 40.0f ), nextWay = UnitsToMetres( 128.0f );
        const double lateMs = 1000.0 * double( first - start ) / rate, expectMs = 1000.0 * leftWay / kSpeedOfSound;
        const size_t until = size_t( std::max( 0, start + int( nextWay / kSpeedOfSound * float( rate ) ) - 20 ) ) * 2;
        const std::vector<float> left( added.begin(), added.begin() + std::ptrdiff_t( std::min( until, added.size() ) ) );
        std::printf( "    your own shot in a corridor: twice the same without them %.0f dB; with them %.1f dB more in all; the nearest wall's %.2f ms after the shot (%.2f by hand), %.1f dB more in the ear on its side\n",
            noise, TotalDb( with ) - TotalDb( dry ), lateMs, expectMs, Lean( left ) );
        Check( first >= 0 && std::fabs( lateMs - expectMs ) < 0.6 && Lean( left ) > 4.0, Fmt( "the wall beside you slaps your shot back %.1f ms later, from its own side (%.1f dB)", lateMs, Lean( left ) ) );
        Check( TotalDb( added ) - TotalDb( dry ) > -14.0 && TotalDb( added ) - TotalDb( dry ) < 0.0, Fmt( "a corridor's slap is %.1f dB under the shot itself", TotalDb( added ) - TotalDb( dry ) ) );

        // Near sounds only, or all. (The side walls add too little way to hear apart from so far; the
        // corridor's end behind the shot answers.)
        const Vec3 away{ 1150, 40, 60 };
        const auto farNear = hear( you, away, false, 0.25f );
        mode( EARLY_OFF );
        const auto farOff = hear( you, away, false, 0.25f );
        mode( EARLY_ALL );
        const auto farAll = hear( you, away, false, 0.25f );
        const double nearDb = TotalDb( minus( farNear, farOff ) ) - TotalDb( farOff ), allDb = TotalDb( minus( farAll, farOff ) ) - TotalDb( farOff );
        Check( nearDb < -60.0 && allDb > -20.0, Fmt( "a shot 14 m down the corridor bounces only with \"All\": %.0f dB with \"Near sounds\", %.1f dB with \"All\"", std::max( -200.0, nearDb ), allDb ) );

        // A big hall: the far wall's bounce comes 75 ms after a 3 ms sound that has long ended.
        Scene hall( 0.1f );
        hall.Shell( { 0, 0, 0 }, { 1400, 1400, 600 } );
        auto hallMap = std::make_shared<SoundMap>();
        hall.Bake( *hallMap, { { 700, 700, 64 } } );
        rig.Use( hall, hallMap );
        const Vec3 middle{ 900, 700, 64 };   // 500 units from the nearest wall
        double aliveOff = 0.0, aliveOn = 0.0;
        mode( EARLY_OFF );
        const auto hallOff = hear( middle, middle, true, 0.3f, 100, &aliveOff );
        mode( EARLY_NEAR );
        const auto hallOn = hear( middle, middle, true, 0.3f, 100, &aliveOn );
        const auto hallAdded = minus( hallOn, hallOff );
        const int begin = Onset( hallOff, 0.2f ) + int( UnitsToMetres( 1000.0f ) / kSpeedOfSound * float( rate ) );
        double wall = 0.0, before = 0.0;
        for ( int i = begin - 40; i < begin + rate / 200; i++ ) wall += double( hallAdded[ size_t( i ) * 2 ] ) * hallAdded[ size_t( i ) * 2 ] + double( hallAdded[ size_t( i ) * 2 + 1 ] ) * hallAdded[ size_t( i ) * 2 + 1 ];
        for ( int i = begin - rate / 50; i < begin - rate / 100; i++ ) before += double( hallAdded[ size_t( i ) * 2 ] ) * hallAdded[ size_t( i ) * 2 ] + double( hallAdded[ size_t( i ) * 2 + 1 ] ) * hallAdded[ size_t( i ) * 2 + 1 ];
        Check( wall > 100.0 * before && wall > 0.0 && aliveOn > 0.08 && aliveOn < 0.2, Fmt( "in a big hall the wall 13 m away answers after the sound has ended (it stays %.0f ms for that, %.0f ms without)", 1000.0 * aliveOn, 1000.0 * aliveOff ) );

        // What it costs: 64 looping sounds, all of them bouncing.
        mode( EARLY_OFF );
        std::vector<VoiceHandle> voices;
        for ( int k = 0; k < 64; k++ )
        {
            PlayParams p;
            p.sound = rig.noise;
            p.position = { 500.0f + 12.0f * float( k ), 500.0f + 7.0f * float( ( k * 13 ) % 64 ), 64.0f };
            p.loop = true;
            p.level = 80;
            voices.push_back( rig.engine.Play( p ) );
        }
        auto cost = [ & ]()
        {
            for ( int i = 0; i < 20; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 15 ) ); }
            // The best of 20 tenths of a second: other work on the PC only ever makes it slower.
            double best = 1e9;
            for ( int k = 0; k < 20; k++ )
            {
                const auto t0 = std::chrono::steady_clock::now();
                rig.Render( 0.1f );
                best = std::min( best, std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count() / ( 0.1 * rate / rig.engine.FrameSize() ) );
            }
            return best;
        };
        const double msOff = cost();
        mode( EARLY_ALL );
        const double msOn = cost();
        const OcclusionStats st = rig.engine.GetOcclusion()->Stats();
        Check( msOn - msOff < 1.0 && st.earlyPaths > 64 && st.earlyMs < 10.0, Fmt( "64 sounds at once, %d bounces off %d surfaces: %.2f ms a block more on the audio thread (%.2f without; a block is 5.33 ms), %.2f ms a pass in the background", st.earlyPaths, st.earlySurfaces, msOn - msOff, msOff, st.earlyMs ) );
        for ( VoiceHandle h : voices ) rig.engine.Stop( h, 0.0f );
        rig.Render( 0.1f );
        const EngineStats last = rig.engine.Stats();
        Check( last.nonFiniteBlocks == 0 && last.activeVoices == 0, Fmt( "no bad samples (%u), and every sound's place is free again (%u left)", last.nonFiniteBlocks, last.activeVoices ) );
    }
}
