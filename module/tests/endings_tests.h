#pragma once

// Round 11, stage 3 ("it echoes and then just stops"): the endings probes of
// reports/raw/r11/endings.md as offline tests. Included by offline_tests.cpp (pbs_tests), which
// provides Check, Fmt, Rig, MakeWav, Noise and Sine.
//  P1  a stop travels at the speed of sound (F3)
//  P2  fades reach 0: no click (F5)
//  P4  rooms: leaving one, and a bus taken while ringing (F6)
//  P5  the far echo dies away (F2)
//  P6  no reverb cliff without a sound map: PBS's FDN carries the late tail (F1)

#include "acoustics/far_echo.h"
#include "acoustics/reflections.h"
#include "engine/room_reverb.h"
#include "soundmap/bake.h"

namespace endings
{
    // RMS envelope in windows of `frames` (dB, both ears).
    inline std::vector<double> Envelope( const std::vector<float>& st, int frames )
    {
        std::vector<double> db;
        for ( size_t f = 0; f + size_t( frames ) * 2 <= st.size(); f += size_t( frames ) * 2 )
        {
            double e = 0;
            for ( size_t i = f; i < f + size_t( frames ) * 2; i++ ) e += double( st[ i ] ) * st[ i ];
            db.push_back( 10.0 * std::log10( std::max( 1e-30, e / double( frames * 2 ) ) ) );
        }
        return db;
    }

    // How far a ringing tail falls at window i in 30 ms: three 10 ms windows before it against the three
    // after. (One window against the next: a tail wobbles by 2 dB there with nothing done to it, since
    // beta14, as its treble dies away first and what is left is a narrower noise.)
    inline double Falls( const std::vector<double>& env, size_t i )
    {
        double before = 0.0, after = 0.0;
        for ( size_t k = 0; k < 3; k++ )
        {
            before += std::pow( 10.0, env[ std::min( env.size() - 1, i + k ) ] / 10.0 );
            after += std::pow( 10.0, env[ std::min( env.size() - 1, i + 3 + k ) ] / 10.0 );
        }
        return 10.0 * std::log10( std::max( 1e-30, before ) / std::max( 1e-30, after ) );
    }

    // How long a sound is heard: first to last 1 ms window within 60 dB of the loudest.
    inline double HeardMs( const std::vector<float>& st, int rate )
    {
        const auto env = Envelope( st, rate / 1000 );
        double peak = -300;
        for ( double d : env ) peak = std::max( peak, d );
        if ( peak < -200.0 ) return 0.0;
        double on = -1, off = -1;
        for ( size_t i = 0; i < env.size(); i++ )
            if ( env[ i ] > peak - 60.0 ) { if ( on < 0 ) on = double( i ); off = double( i + 1 ); }
        return on < 0 ? 0.0 : off - on;
    }

    inline geo::ConvexSolid Box( Vec3 lo, Vec3 hi )
    {
        geo::ConvexSolid b;
        b.planes = { { { 1, 0, 0 }, hi.x }, { { -1, 0, 0 }, -lo.x }, { { 0, 1, 0 }, hi.y }, { { 0, -1, 0 }, -lo.y }, { { 0, 0, 1 }, hi.z }, { { 0, 0, -1 }, -lo.z } };
        b.mins = lo;
        b.maxs = hi;
        b.surface = 0;
        return b;
    }

    inline void BuildBvh( geo::World& w )
    {
        std::vector<Vec3> mins, maxs;
        for ( const auto& s : w.solids ) { mins.push_back( s.mins ); maxs.push_back( s.maxs ); }
        w.solidBvh.Build( mins, maxs );
    }

    inline AcousticMaterial Concrete( float a )
    {
        AcousticMaterial c;
        c.name = "concrete";
        for ( int b = 0; b < 3; b++ ) { c.absorption[ b ] = a; c.transmission[ b ] = 0.0f; }
        c.scattering = 0.5f;
        return c;
    }

    // P1: a level-140 sound 200 m away (0.583 s of flight), stopped `stopAt` s after it started.
    inline double DelayedStop( Rig& rig, SoundId sound, bool delayed, bool loop, float stopAt, float fade )
    {
        PlayParams p;
        p.sound = sound;
        p.position = { 200.0f / kMetresPerUnit, 0, 0 };
        p.level = 140;
        p.loop = loop;
        p.speedOfSoundDelay = delayed;
        const VoiceHandle h = rig.engine.Play( p );
        std::vector<float> all = rig.Render( stopAt );
        rig.engine.Stop( h, fade );
        const std::vector<float> rest = rig.Render( 2.5f );
        all.insert( all.end(), rest.begin(), rest.end() );
        rig.Render( 0.3f );
        return HeardMs( all, rig.rate );
    }

    // P2: a 1 kHz tone 2 m ahead stopped with `fade`: the loudest 2.5 ms of energy above 4 kHz
    // around the stop, dB re the tone (the click), and when the output is gone for good.
    inline void Click( Rig& rig, SoundId tone, float fade, int phase, double& clickDb, double& silentMs )
    {
        PlayParams p;
        p.sound = tone;
        p.position = { 2.0f / kMetresPerUnit, 0, 0 };
        p.level = 75;
        p.loop = true;
        { std::vector<float> pad( size_t( 37 * phase + 1 ) * 2 ); rig.engine.Render( pad.data(), 37 * phase + 1 ); }
        const VoiceHandle h = rig.engine.Play( p );
        rig.Render( 0.3f );
        const auto before = rig.Render( 0.2f );
        rig.engine.Stop( h, fade );
        const auto after = rig.Render( 0.3f );
        std::vector<float> all = before;
        all.insert( all.end(), after.begin(), after.end() );
        const int rate = rig.rate;
        const float w = 6.2831853f * 4000.0f / float( rate ), alpha = std::sin( w ) / ( 2.0f * 0.7071f ), c = std::cos( w );
        const float a0 = 1 + alpha, b0 = ( 1 + c ) / 2 / a0, b1 = -( 1 + c ) / a0, b2 = ( 1 + c ) / 2 / a0, a1 = -2 * c / a0, a2 = ( 1 - alpha ) / a0;
        std::vector<float> hp = all;
        for ( int pass = 0; pass < 2; pass++ )
            for ( int ch = 0; ch < 2; ch++ )
            {
                float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
                for ( size_t i = size_t( ch ); i < hp.size(); i += 2 )
                {
                    const float in = hp[ i ];
                    const float y = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                    x2 = x1; x1 = in; y2 = y1; y1 = y;
                    hp[ i ] = y;
                }
            }
        const int win = rate / 400;
        const auto toneEnv = Envelope( before, win );
        double toneDb = 0;
        for ( double d : toneEnv ) toneDb += d;
        toneDb /= double( toneEnv.size() );
        const auto hpEnv = Envelope( hp, win );
        const size_t stopWin = before.size() / 2 / size_t( win );
        double click = -300;
        for ( size_t i = stopWin; i < std::min( hpEnv.size(), stopWin + 60 ); i++ ) click = std::max( click, hpEnv[ i ] );
        clickDb = click - toneDb;
        // Last sample that isn't silence (the voice released, its HRTF tail flushed).
        size_t last = 0;
        for ( size_t i = 0; i < after.size(); i++ ) if ( std::fabs( after[ i ] ) > 1e-7f ) last = i / 2;
        silentMs = double( last + 1 ) * 1000.0 / double( rate );
        rig.Render( 0.2f );
    }

    // P5: a 32 ms bang through FarEcho itself: open ground (horizon only), or with buildings.
    inline std::vector<double> FarTail( Rig& rig, bool buildings, std::vector<FarTap>& tapsOut )
    {
        auto world = std::make_shared<geo::World>();
        world->surfaces = { "concrete" };
        world->surfaceMaterial = { 0 };
        const std::vector<AcousticMaterial> materials = { Concrete( 0.05f ) };
        world->solids.push_back( Box( { -30000, -30000, -64 }, { 30000, 30000, 0 } ) );
        if ( buildings )
            for ( float m : { 60.0f, 120.0f, 250.0f } )
            {
                const float u = m / kMetresPerUnit;
                world->solids.push_back( Box( { u, -600, 0 }, { u + 400, 600, 1200 } ) );
            }
        BuildBvh( *world );
        const Vec3 listener{ 0, 0, 64 };
        tapsOut = FarEcho::Compute( *world, materials, listener, 1.0f );
        FarEcho fe;
        if ( !fe.Init( rig.engine.Context(), rig.engine.Hrtf(), rig.rate, 256 ) ) return {};
        fe.SetSettings( { 1.0f, 1.0f } );
        fe.Publish( tapsOut );
        ListenerState l;
        l.position = listener;
        std::vector<float> send( 256 ), L( 256 ), R( 256 ), all;
        uint32_t seed = 3u;
        for ( int k = 0; k < int( 5.0f * float( rig.rate ) ) / 256; k++ )
        {
            for ( int i = 0; i < 256; i++ )
            {
                seed = seed * 1664525u + 1013904223u;
                send[ size_t( i ) ] = k < 6 ? 0.5f * ( float( seed >> 8 ) / float( 1 << 24 ) * 2.0f - 1.0f ) : 0.0f;
            }
            std::fill( L.begin(), L.end(), 0.0f );
            std::fill( R.begin(), R.end(), 0.0f );
            fe.Process( send.data(), l, L.data(), R.data() );
            for ( int i = 0; i < 256; i++ ) { all.push_back( L[ size_t( i ) ] ); all.push_back( R[ size_t( i ) ] ); }
        }
        fe.Shutdown();
        auto env = Envelope( all, rig.rate / 10 );   // 100 ms windows
        double peak = -300;
        for ( double d : env ) peak = std::max( peak, d );
        for ( double& d : env ) d -= peak;
        return env;
    }

    // P6: Steam Audio's reverb (no sound map) of a closed box room, with PBS's late tail. Returns
    // 50 ms windows re the 50-200 ms level; the room's Eyring time, and PBS's ray estimate of it.
    inline std::vector<double> SteamTail( Rig& rig, float L, float W, float H, float a, double& eyring, double& eyringHigh, float& estimate, float& late, float& lateHigh )
    {
        const float Lu = L / kMetresPerUnit, Wu = W / kMetresPerUnit, Hu = H / kMetresPerUnit, t = 16.0f;
        auto w = std::make_shared<geo::World>();
        w->surfaces = { "walls" };
        w->surfaceMaterial = { 0 };
        // Faces for Steam Audio, solids for PBS's own rays (as a map has both).
        w->mesh.AddPolygon( { { 0, 0, 0 }, { Lu, 0, 0 }, { Lu, Wu, 0 }, { 0, Wu, 0 } }, 0 );
        w->mesh.AddPolygon( { { 0, 0, Hu }, { 0, Wu, Hu }, { Lu, Wu, Hu }, { Lu, 0, Hu } }, 0 );
        w->mesh.AddPolygon( { { 0, 0, 0 }, { 0, Wu, 0 }, { 0, Wu, Hu }, { 0, 0, Hu } }, 0 );
        w->mesh.AddPolygon( { { Lu, 0, 0 }, { Lu, 0, Hu }, { Lu, Wu, Hu }, { Lu, Wu, 0 } }, 0 );
        w->mesh.AddPolygon( { { 0, 0, 0 }, { 0, 0, Hu }, { Lu, 0, Hu }, { Lu, 0, 0 } }, 0 );
        w->mesh.AddPolygon( { { 0, Wu, 0 }, { Lu, Wu, 0 }, { Lu, Wu, Hu }, { 0, Wu, Hu } }, 0 );
        w->solids.push_back( Box( { -t, -t, -t }, { Lu + t, Wu + t, 0 } ) );
        w->solids.push_back( Box( { -t, -t, Hu }, { Lu + t, Wu + t, Hu + t } ) );
        w->solids.push_back( Box( { -t, -t, 0 }, { 0, Wu + t, Hu } ) );
        w->solids.push_back( Box( { Lu, -t, 0 }, { Lu + t, Wu + t, Hu } ) );
        w->solids.push_back( Box( { 0, -t, 0 }, { Lu, 0, Hu } ) );
        w->solids.push_back( Box( { 0, Wu, 0 }, { Lu, Wu + t, Hu } ) );
        BuildBvh( *w );
        w->mins = { 0, 0, 0 };
        w->maxs = { Lu, Wu, Hu };
        const std::vector<AcousticMaterial> mats = { Concrete( a ) };
        const double V = double( L ) * W * H, S = 2.0 * ( double( L ) * W + double( L ) * H + double( W ) * H );
        eyring = 0.161 * V / ( -S * std::log( 1.0 - a ) + 4.0 * double( pbs::kAirEnergyPerMetre[ 1 ] ) * V );
        eyringHigh = 0.161 * V / ( -S * std::log( 1.0 - a ) + 4.0 * double( pbs::kAirEnergyPerMetre[ 2 ] ) * V );
        ListenerState lis;
        lis.position = { L * 0.43f / kMetresPerUnit, W * 0.55f / kMetresPerUnit, std::min( 1.7f, H * 0.6f ) / kMetresPerUnit };
        float room[ 3 ] = {};
        estimate = Reflections::EstimateRoom( *w, mats, lis.position, room ) ? room[ 1 ] : 0.0f;
        Reflections refl;
        std::string error;
        if ( !refl.Init( rig.engine.Context(), rig.engine.Hrtf(), rig.rate, 256, error, false ) ) return {};
        ReflectionSettings rs;
        rs.rays = 4096;
        rs.bounces = 64;
        rs.duration = 3.0f;     // as cl_map.lua sends them (round 11): the whole window simulated, 0.4 s convolved
        rs.transition = 0.4f;
        rs.farEcho = 0.0f;
        rs.lateTail = true;
        refl.SetSettings( rs );
        float rt[ 3 ] = {};
        if ( !refl.SimulateNow( w, mats, lis, rt, error ) ) { refl.Shutdown(); return {}; }
        late = refl.Stats().lateTimes[ 1 ];
        lateHigh = refl.Stats().lateTimes[ 2 ];
        std::vector<float> send( 256, 0.0f ), outL( 256 ), outR( 256 ), all;
        for ( int b = 0; b < int( 4.0f * float( rig.rate ) ) / 256; b++ )
        {
            std::fill( send.begin(), send.end(), 0.0f );
            if ( b == 0 ) send[ 0 ] = 1.0f;
            std::fill( outL.begin(), outL.end(), 0.0f );
            std::fill( outR.begin(), outR.end(), 0.0f );
            refl.BeginBlock();
            refl.Process( send.data(), nullptr, nullptr, outL.data(), outR.data(), lis );
            for ( int i = 0; i < 256; i++ ) { all.push_back( outL[ size_t( i ) ] ); all.push_back( outR[ size_t( i ) ] ); }
        }
        refl.Shutdown();
        // In the middle band, whose times these are (a click has as much treble as anything, which the
        // air takes first, and bass, which rings longest).
        const float w0 = 6.2831853f * 2500.0f / float( rig.rate ), alpha = std::sin( w0 ) / 2.8f, a0 = 1.0f + alpha;
        for ( size_t ch = 0; ch < 2; ch++ )
        {
            float x1 = 0, x2 = 0, y1 = 0, y2 = 0;
            for ( size_t i = ch; i < all.size(); i += 2 )
            {
                const float x = all[ i ], y = ( alpha * ( x - x2 ) + 2.0f * std::cos( w0 ) * y1 - ( 1.0f - alpha ) * y2 ) / a0;
                x2 = x1; x1 = x; y2 = y1; y1 = y;
                all[ i ] = y;
            }
        }
        auto env = Envelope( all, rig.rate / 20 );   // 50 ms windows
        double ref = -300;
        for ( size_t i = 1; i < std::min<size_t>( env.size(), 4 ); i++ ) ref = std::max( ref, env[ i ] );
        for ( double& d : env ) d -= ref;
        return env;
    }

    // Two rooms of 300 x 300 x 128 units side by side, a doorway 60 x 100 between (F6), or seven
    // closed ones in a row (P4). Concrete.
    inline std::shared_ptr<soundmap::SoundMap> Rooms( Rig& rig, bool twoWithDoor, std::shared_ptr<geo::World>& worldOut )
    {
        auto world = std::make_shared<geo::World>();
        world->surfaces = { "concrete" };
        world->surfaceMaterial = { 0 };
        const std::vector<AcousticMaterial> materials = { Concrete( 0.05f ) };
        std::vector<Vec3> seeds;
        const float t = 16.0f;
        auto closedRoom = [ & ]( Vec3 lo, Vec3 hi )
        {
            world->solids.push_back( Box( { lo.x - t, lo.y - t, lo.z - t }, { hi.x + t, hi.y + t, lo.z } ) );
            world->solids.push_back( Box( { lo.x - t, lo.y - t, hi.z }, { hi.x + t, hi.y + t, hi.z + t } ) );
            world->solids.push_back( Box( { lo.x - t, lo.y - t, lo.z }, { lo.x, hi.y + t, hi.z } ) );
            world->solids.push_back( Box( { hi.x, lo.y - t, lo.z }, { hi.x + t, hi.y + t, hi.z } ) );
            world->solids.push_back( Box( { lo.x, lo.y - t, lo.z }, { hi.x, lo.y, hi.z } ) );
            world->solids.push_back( Box( { lo.x, hi.y, lo.z }, { hi.x, hi.y + t, hi.z } ) );
        };
        if ( twoWithDoor )
        {
            // Outer shell 0..616 x 0..300 x 0..128, a wall at x 300..316 with a doorway y 120..180, z 0..100.
            world->solids.push_back( Box( { -t, -t, -t }, { 616 + t, 300 + t, 0 } ) );
            world->solids.push_back( Box( { -t, -t, 128 }, { 616 + t, 300 + t, 128 + t } ) );
            world->solids.push_back( Box( { -t, -t, 0 }, { 0, 300 + t, 128 } ) );
            world->solids.push_back( Box( { 616, -t, 0 }, { 616 + t, 300 + t, 128 } ) );
            world->solids.push_back( Box( { 0, -t, 0 }, { 616, 0, 128 } ) );
            world->solids.push_back( Box( { 0, 300, 0 }, { 616, 300 + t, 128 } ) );
            world->solids.push_back( Box( { 300, 0, 0 }, { 316, 120, 128 } ) );
            world->solids.push_back( Box( { 300, 180, 0 }, { 316, 300, 128 } ) );
            world->solids.push_back( Box( { 300, 120, 100 }, { 316, 180, 128 } ) );
            seeds = { { 150, 150, 64 }, { 466, 150, 64 } };
        }
        else
        {
            for ( int k = 0; k < 7; k++ )
            {
                closedRoom( { float( k ) * 400.0f, 0, 0 }, { float( k ) * 400.0f + 300.0f, 300, 128 } );
                seeds.push_back( { float( k ) * 400.0f + 150, 150, 64 } );
            }
        }
        BuildBvh( *world );
        auto map = std::make_shared<soundmap::SoundMap>();
        soundmap::BakeInput in;
        in.world = world.get();
        in.materials = materials;
        in.seeds = seeds;
        std::string error;
        if ( !soundmap::Bake( in, *map, error ) ) { std::printf( "  bake failed: %s\n", error.c_str() ); return nullptr; }
        rig.engine.GetOcclusion()->SetWorld( world, materials );
        rig.engine.SetSoundMap( map );
        std::this_thread::sleep_for( std::chrono::milliseconds( 150 ) );
        worldOut = world;
        return map;
    }

    inline void Listener( Rig& rig, Vec3 at )
    {
        ListenerState l;
        l.position = at;
        rig.engine.SetListener( l );
    }

    // Render in 20 ms steps, giving the occlusion thread time to place the listener.
    inline void Step( Rig& rig, std::vector<float>& all, float seconds )
    {
        for ( float done = 0; done < seconds - 1e-4f; done += 0.02f )
        {
            const auto part = rig.Render( 0.02f );
            all.insert( all.end(), part.begin(), part.end() );
            std::this_thread::sleep_for( std::chrono::milliseconds( 12 ) );
        }
    }

    inline void WaitRegion( Rig& rig, std::vector<float>& all, const soundmap::SoundMap& map, Vec3 at )
    {
        for ( int w = 0; w < 50 && rig.engine.Stats().listenerRegion != map.RegionAt( at ); w++ ) Step( rig, all, 0.02f );
    }

    // F6: a burst in room A, then you walk into room B through the doorway (or stay). The 10 ms
    // envelope from the moment you cross (or the same moment), and that moment.
    inline std::vector<double> LeaveRoom( Rig& rig, SoundId burst, bool walk, size_t& crossWindow )
    {
        std::shared_ptr<geo::World> world;
        auto map = Rooms( rig, true, world );
        if ( !map ) return {};
        std::vector<float> all;
        const Vec3 start{ 150, 150, 64 };
        Listener( rig, start );
        WaitRegion( rig, all, *map, start );
        all.clear();
        PlayParams p;
        p.sound = burst;
        p.position = { 220, 150, 64 };
        p.level = 90;
        rig.engine.Play( p );
        Step( rig, all, 0.15f );
        const int roomA = map->RegionAt( start );
        crossWindow = 0;
        for ( int k = 0; k < 16; k++ )
        {
            if ( walk ) Listener( rig, { std::min( 466.0f, 150.0f + 20.0f * float( k + 1 ) ), 150, 64 } );
            Step( rig, all, 0.02f );
            if ( !crossWindow && rig.engine.Stats().listenerRegion != roomA ) crossWindow = all.size() / 2 / size_t( rig.rate / 100 );
        }
        if ( !crossWindow ) crossWindow = all.size() / 2 / size_t( rig.rate / 100 );   // stayed: the same moment
        Step( rig, all, 0.8f );
        rig.engine.SetSoundMap( nullptr );
        rig.Render( 0.1f );
        return Envelope( all, rig.rate / 100 );
    }

    // F6 / P4: a burst in each of six closed rooms as you walk through them, then into a seventh,
    // which takes a bus still ringing. The most reverbs ringing just after, the biggest 10 ms drop.
    inline void TakeRingingBus( Rig& rig, SoundId burst, int& mostRinging, double& biggestDrop )
    {
        std::shared_ptr<geo::World> world;
        auto map = Rooms( rig, false, world );
        mostRinging = 0;
        biggestDrop = 99.0;
        if ( !map ) return;
        std::vector<float> all;
        for ( int k = 0; k < 6; k++ )
        {
            const Vec3 at{ float( k ) * 400.0f + 100.0f, 150, 64 };
            Listener( rig, at );
            WaitRegion( rig, all, *map, at );
            PlayParams p;
            p.sound = burst;
            p.position = at + Vec3{ 100, 0, 0 };
            p.level = 90;
            rig.engine.Play( p );
            Step( rig, all, 0.3f );
        }
        const Vec3 last{ 6 * 400.0f + 150.0f, 150, 64 };
        const size_t enter = all.size() / 2 / size_t( rig.rate / 100 );
        Listener( rig, last );
        for ( int k = 0; k < 20; k++ )
        {
            Step( rig, all, 0.02f );
            mostRinging = std::max( mostRinging, rig.engine.Stats().roomReverbs );
        }
        const auto env = Envelope( all, rig.rate / 100 );
        biggestDrop = 0.0;
        for ( size_t i = enter; i + 6 < std::min( env.size(), enter + 40 ); i++ ) biggestDrop = std::max( biggestDrop, Falls( env, i ) );
        rig.engine.SetSoundMap( nullptr );
        rig.Render( 0.1f );
    }
}

static void TestEndings()
{
    std::printf( "endings (round 11): sounds that echo and then just stop\n" );
    Rig rig;   // its own engine: no reverb or listener left over from the other tests
    if ( !rig.Start() ) { Check( false, "endings: engine starts" ); return; }
    const int r = rig.rate;
    const SoundId noise = rig.Load( "end_noise", MakeWav( Noise( r * 2, 0.3f, 11 ), 1, r, 16, 1 ) );
    const SoundId tone = rig.Load( "end_tone", MakeWav( Sine( r * 2, r, 1000.0f, 0.5f ), 1, r, 16, 1 ) );
    const SoundId burst = rig.Load( "end_burst", MakeWav( Noise( r / 20, 0.5f, 13 ), 1, r, 16, 1 ) );
    rig.Render( 0.05f );

    // P1 (F3): a stop travels at the speed of sound. Before: 19 ms, 0 ms and 419 ms heard.
    {
        const double replaced = endings::DelayedStop( rig, noise, true, false, 0.10f, 0.02f );
        const double cut = endings::DelayedStop( rig, noise, true, false, 0.10f, 0.0f );
        const double loop = endings::DelayedStop( rig, noise, true, true, 0.90f, 0.10f );
        const double nearby = endings::DelayedStop( rig, noise, false, false, 0.10f, 0.02f );
        Check( replaced > 100.0 && replaced < 140.0, Fmt( "P1: a far shot (200 m) replaced 0.1 s after it started still plays 0.1 s here (%.0f ms heard; was 19)", replaced ) );
        Check( cut > 95.0 && cut < 125.0, Fmt( "P1: ... and one stopped with fade 0 too (%.0f ms; was 0)", cut ) );
        Check( loop > 950.0 && loop < 1060.0, Fmt( "P1: a far loop stopped after 0.9 s keeps its last 0.58 s (%.0f ms heard; was 419)", loop ) );
        Check( nearby > 100.0 && nearby < 140.0, Fmt( "P1: without the speed-of-sound delay nothing changes (%.0f ms; was 117)", nearby ) );
    }

    // P2 (F5): fades reach 0 and the HRTF tail flushes, so stops don't click.
    {
        const float fades[ 3 ] = { 0.0f, 0.02f, 0.05f };
        const double limits[ 3 ] = { -30.0, -44.0, -47.0 };   // before: -21, -41 (worst -31), -47 (worst -42)
        const double was[ 3 ] = { -21.2, -40.9, -47.2 };
        for ( int f = 0; f < 3; f++ )
        {
            double worst = -300, sum = 0, silent = 0;
            for ( int k = 0; k < 4; k++ )
            {
                double c, s;
                endings::Click( rig, tone, fades[ f ], k, c, s );
                worst = std::max( worst, c );
                sum += c;
                silent = std::max( silent, s );
            }
            Check( worst < limits[ f ], Fmt( "P2: a stop with fade %.3f s: treble burst %.1f dB re the tone at worst (mean %.1f; was %.1f mean)", fades[ f ], worst, sum / 4.0, was[ f ] ) );
            Check( silent < 1000.0 * fades[ f ] + 40.0, Fmt( "P2: ... and the output is silent %.0f ms after the stop (fade %.0f ms + the HRTF tail)", silent, 1000.0 * fades[ f ] ) );
        }
    }

    // P5 (F2): the far echo dies away instead of stopping dead (before: -30 dB, then silence at 2.8 s).
    for ( int b = 0; b < 2; b++ )
    {
        std::vector<FarTap> taps;
        const auto env = endings::FarTail( rig, b == 1, taps );
        float lastDelay = 0.0f;
        for ( const FarTap& t : taps ) lastDelay = std::max( lastDelay, t.delay );
        // The end of the train: from 0.5 s after the loudest window (a near building's single echo
        // may fall fast after itself, as it should), the biggest 100 ms fall while above -60 dB.
        size_t peakAt = 0;
        for ( size_t i = 0; i < env.size(); i++ ) if ( env[ i ] == 0.0 ) { peakAt = i; break; }
        double biggest = 0.0;
        for ( size_t i = peakAt + 5; i + 1 < env.size() && env[ i ] > -60.0; i++ ) biggest = std::max( biggest, env[ i ] - std::max( -60.0, env[ i + 1 ] ) );
        const double end = env.empty() ? 0.0 : env.back();
        std::string line;
        for ( size_t i = 0; i < env.size(); i++ ) { char s[ 16 ]; std::snprintf( s, sizeof( s ), " %.0f", env[ i ] < -120 ? -120.0 : env[ i ] ); line += s; }
        std::printf( "     P5 %s, 100 ms windows 0-5 s:%s\n", b ? "buildings" : "open ground", line.c_str() );
        Check( biggest <= 10.0, Fmt( b ? "P5 with buildings: the echo dies away, no 100 ms fall over 10 dB above -60 dB (%.1f dB)" : "P5 open ground: the echo dies away, no 100 ms fall over 10 dB above -60 dB (%.1f dB)", biggest ) );
        Check( end < -50.0, Fmt( "P5: ... and has faded by 5 s (%.0f dB re the loudest window)", end ) );
        if ( b == 0 ) Check( taps.size() <= size_t( FarEcho::kMaxTaps ) && lastDelay > 3.0f, Fmt( "P5: the taps (%.0f) reach past 460 m (last at %.2f s; was 2.62)", double( taps.size() ), lastDelay ) );
    }

    // P6 (F1): no cliff without a sound map; the tail decays at the room's (Eyring) time.
    {
        struct Room { const char* name; float L, W, H, a; } rooms[] = {
            { "small hard room 6x5x3, a 0.05", 6, 5, 3, 0.05f },
            { "corridor 40x2.5x3, a 0.10", 40, 2.5f, 3, 0.10f },
            { "office 10x8x4, a 0.20", 10, 8, 4, 0.20f },
            { "concrete hall 40x30x12, a 0.05", 40, 30, 12, 0.05f },
        };
        for ( const Room& room : rooms )
        {
            double eyring = 0.0, eyringHigh = 0.0;
            float estimate = 0.0f, late = 0.0f, lateHigh = 0.0f;
            const auto env = endings::SteamTail( rig, room.L, room.W, room.H, room.a, eyring, eyringHigh, estimate, late, lateHigh );
            if ( env.empty() ) { Check( false, std::string( "P6: Steam Audio runs for the " ) + room.name ); continue; }
            // Biggest 50 ms drop from 0.1 s on while above -60 dB; the tail's decay from 0.5 s to
            // -50 dB (or 3.8 s), as a T60 by a least-squares line.
            double drop = 0.0;
            size_t dropAt = 0;
            for ( size_t i = 2; i + 1 < env.size() && env[ i ] > -60.0; i++ )
                if ( env[ i ] - std::max( -60.0, env[ i + 1 ] ) > drop ) { drop = env[ i ] - std::max( -60.0, env[ i + 1 ] ); dropAt = i; }
            double sx = 0, sy = 0, sxx = 0, sxy = 0;
            int n = 0;
            for ( size_t i = 10; i < env.size() && env[ i ] > -50.0; i++ )
            {
                const double x = ( double( i ) + 0.5 ) * 0.05;
                sx += x; sy += env[ i ]; sxx += x * x; sxy += x * env[ i ]; n++;
            }
            const double slope = n > 2 ? ( n * sxy - sx * sy ) / ( n * sxx - sx * sx ) : 0.0;
            const double t60 = slope < 0.0 ? -60.0 / slope : 99.0;
            std::string line;
            for ( size_t i = 0; i < env.size(); i += 2 ) { char s[ 16 ]; std::snprintf( s, sizeof( s ), " %.0f", env[ i ] < -120 ? -120.0 : env[ i ] ); line += s; }
            std::printf( "     P6 %s: Eyring %.2f s, PBS's rays %.2f s, late tail %.2f s; 50 ms windows (every 0.1 s):%s\n", room.name, eyring, double( estimate ), double( late ), line.c_str() );
            Check( std::fabs( double( estimate ) / eyring - 1.0 ) < 0.15, Fmt( "P6: PBS's ray walk finds the room's Eyring time within 15 %% (%.2f s vs %.2f s)", double( estimate ), eyring ) );
            Check( drop <= 6.0, std::string( "P6 " ) + room.name + Fmt( ": no drop over 6 dB in 50 ms (biggest %.1f dB at %.2f s; was a cliff of 50+ dB)", drop, ( double( dropAt ) + 1.0 ) * 0.05 ) );
            Check( std::fabs( t60 / eyring - 1.0 ) <= 0.2, std::string( "P6 " ) + room.name + Fmt( ": the tail decays within 20 %% of Eyring (T60 %.2f s vs %.2f s)", t60, eyring ) );
            Check( std::fabs( double( lateHigh ) / eyringHigh - 1.0 ) <= 0.2, std::string( "P6 " ) + room.name + Fmt( ": its treble dies with the air (%.2f s, Eyring %.2f s)", double( lateHigh ), eyringHigh ) );
        }
    }

    // F6: walking out of a ringing room, its tail goes to the doorway behind you over 0.4 s.
    {
        // Three different bursts together, from the moment of crossing: one tail alone wobbles by nearly
        // as much as the limit (1.9 to 2.0 dB from run to run).
        std::vector<double> test, control;
        for ( uint32_t k = 0; k < 3; k++ )
        {
            const SoundId other = k == 0 ? burst : rig.Load( Fmt( "end_burst%.0f", double( k ) ).c_str(), MakeWav( Noise( r / 20, 0.5f, 13 + 100 * k ), 1, r, 16, 1 ) );
            for ( bool walk : { true, false } )
            {
                size_t cross = 0;
                const auto env = endings::LeaveRoom( rig, other, walk, cross );
                auto& sum = walk ? test : control;
                const size_t n = env.size() > cross ? env.size() - cross : 0;
                if ( k == 0 ) sum.assign( n, 0.0 );
                sum.resize( std::min( sum.size(), n ) );
                for ( size_t i = 0; i < sum.size(); i++ ) sum[ i ] += std::pow( 10.0, env[ cross + i ] / 10.0 );
            }
        }
        for ( auto* sum : { &test, &control } )
            for ( double& e : *sum ) e = 10.0 * std::log10( std::max( 1e-30, e / 3.0 ) );
        if ( test.empty() || control.empty() ) Check( false, "F6: the two rooms bake" );
        else
        {
            double biggest = 0.0;
            for ( size_t i = 0; i + 6 < std::min( { test.size(), control.size(), size_t( 60 ) } ); i++ )
                biggest = std::max( biggest, endings::Falls( test, i ) - std::max( 0.0, endings::Falls( control, i ) ) );
            const size_t at = 60;
            const double fromDoor = test[ std::min( test.size() - 1, at ) ] - control[ std::min( control.size() - 1, at ) ];
            Check( biggest <= 2.0, Fmt( "F6: walking out of a ringing room, its tail never drops by more than 2 dB at once beyond its own decay (%.1f dB)", biggest ) );
            Check( fromDoor < -6.0, Fmt( "F6: ... 0.6 s on it is heard from the doorway behind you, %.1f dB under staying in it", fromDoor ) );
        }
        int most = 0;
        double drop = 0.0;
        endings::TakeRingingBus( rig, burst, most, drop );
        Check( most >= 6, Fmt( "F6: a 7th room takes a ringing reverb: its tail rings on in a retiring bus (%.0f reverbs ringing; 5 before)", double( most ) ) );
        Check( drop <= 2.5, Fmt( "F6: ... with no step (it falls by at most %.1f dB at once, 0.9 of it its own decay)", drop ) );
    }
    rig.engine.Shutdown();
}
