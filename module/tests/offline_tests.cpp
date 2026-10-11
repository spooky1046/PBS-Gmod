// Offline tests for the PBS engine (plan A19: "offline render tests"). They run the real
// engine without an audio device, render scenes into memory and check the numbers, so
// regressions are caught without anyone listening. A few renders are also written to WAV
// files for listening checks.
//
// Usage: pbs_tests.exe [output folder for WAVs]

#include "engine/coords.h"
#include "engine/distance.h"
#include "engine/engine.h"
#include "engine/limiter.h"
#include "engine/loopback.h"

#include <phonon.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace pbs;

namespace
{
    int g_failures = 0;
    int g_checks = 0;
    std::string g_outDir;

    void Check( bool ok, const std::string& what )
    {
        g_checks++;
        if ( !ok ) g_failures++;
        std::printf( "  [%s] %s\n", ok ? "pass" : "FAIL", what.c_str() );
    }

    std::string Fmt( const char* f, double a, double b = 0.0, double c = 0.0 )
    {
        char buf[ 256 ];
        std::snprintf( buf, sizeof( buf ), f, a, b, c );
        return buf;
    }

    // --- WAV helpers -------------------------------------------------------------------

    void PutU16( std::vector<uint8_t>& b, uint16_t v ) { b.push_back( uint8_t( v ) ); b.push_back( uint8_t( v >> 8 ) ); }
    void PutU32( std::vector<uint8_t>& b, uint32_t v ) { for ( int i = 0; i < 4; i++ ) b.push_back( uint8_t( v >> ( 8 * i ) ) ); }
    void PutTag( std::vector<uint8_t>& b, const char* t ) { b.insert( b.end(), t, t + 4 ); }

    // format: 1 = PCM (8 or 16 bit), 3 = float32
    std::vector<uint8_t> MakeWav( const std::vector<float>& interleaved, int channels, int rate, int bits, int format )
    {
        std::vector<uint8_t> data;
        for ( float s : interleaved )
        {
            s = std::clamp( s, -1.0f, 1.0f );
            if ( format == 3 ) { uint32_t u; std::memcpy( &u, &s, 4 ); PutU32( data, u ); }
            else if ( bits == 16 ) PutU16( data, uint16_t( int16_t( s * 32767.0f ) ) );
            else data.push_back( uint8_t( int( s * 127.0f ) + 128 ) );
        }
        std::vector<uint8_t> w;
        PutTag( w, "RIFF" ); PutU32( w, uint32_t( 36 + data.size() ) ); PutTag( w, "WAVE" );
        PutTag( w, "fmt " ); PutU32( w, 16 ); PutU16( w, uint16_t( format ) ); PutU16( w, uint16_t( channels ) );
        PutU32( w, uint32_t( rate ) ); PutU32( w, uint32_t( rate * channels * bits / 8 ) );
        PutU16( w, uint16_t( channels * bits / 8 ) ); PutU16( w, uint16_t( bits ) );
        PutTag( w, "data" ); PutU32( w, uint32_t( data.size() ) );
        w.insert( w.end(), data.begin(), data.end() );
        return w;
    }

    void SaveWav( const std::string& name, const std::vector<float>& stereo, int rate )
    {
        if ( g_outDir.empty() ) return;
        auto bytes = MakeWav( stereo, 2, rate, 16, 1 );
        std::ofstream( g_outDir + "/" + name, std::ios::binary ).write( reinterpret_cast<const char*>( bytes.data() ), std::streamsize( bytes.size() ) );
    }

    std::vector<float> Noise( int frames, float amp, unsigned seed = 1 )
    {
        std::mt19937 rng( seed );
        std::uniform_real_distribution<float> d( -amp, amp );
        std::vector<float> v( frames );
        for ( float& x : v ) x = d( rng );
        return v;
    }

    std::vector<float> Sine( int frames, int rate, float freq, float amp )
    {
        std::vector<float> v( frames );
        for ( int i = 0; i < frames; i++ ) v[ i ] = amp * std::sin( 2.0f * 3.14159265f * freq * float( i ) / float( rate ) );
        return v;
    }

    // --- engine helpers ----------------------------------------------------------------

    struct Rig
    {
        Engine engine;
        int rate = 48000;

        bool Start( int maxVoices = 64 )
        {
            EngineConfig c;
            c.openDevice = false;
            c.maxVoices = maxVoices;
            std::string error;
            if ( !engine.Init( c, error ) ) { std::printf( "engine init failed: %s\n", error.c_str() ); return false; }
            rate = engine.SampleRate();
            return true;
        }

        SoundId Load( const std::string& name, const std::vector<uint8_t>& wav )
        {
            SoundId id = engine.Sounds().Request( name, wav );
            for ( int i = 0; i < 500 && engine.Sounds().State( id ) == SoundState::Pending; i++ )
                std::this_thread::sleep_for( std::chrono::milliseconds( 2 ) );
            return id;
        }

        std::vector<float> Render( float seconds )
        {
            const int frames = int( seconds * rate );
            std::vector<float> out( size_t( frames ) * 2 );
            engine.Render( out.data(), frames );
            return out;
        }

        void Settings( std::function<void( EngineSettings& )> edit )
        {
            EngineSettings s;
            edit( s );
            engine.SetSettings( s );
        }
    };

    double Rms( const std::vector<float>& stereo, int channel, size_t from = 0 )
    {
        double sum = 0; size_t n = 0;
        for ( size_t i = from * 2 + channel; i < stereo.size(); i += 2 ) { sum += double( stereo[ i ] ) * stereo[ i ]; n++; }
        return n ? std::sqrt( sum / double( n ) ) : 0.0;
    }

    double Db( double x ) { return 20.0 * std::log10( std::max( 1e-12, x ) ); }

    double PeakAbs( const std::vector<float>& v )
    {
        double p = 0; for ( float x : v ) p = std::max( p, double( std::fabs( x ) ) ); return p;
    }

    // Frequency estimate from zero crossings of one channel, from `from` frames on.
    double ZeroCrossingHz( const std::vector<float>& stereo, int channel, int rate, size_t from )
    {
        int crossings = 0; size_t first = 0, last = 0;
        for ( size_t f = from + 1; f < stereo.size() / 2; f++ )
        {
            const float a = stereo[ ( f - 1 ) * 2 + channel ], b = stereo[ f * 2 + channel ];
            if ( a <= 0.0f && b > 0.0f ) { if ( !crossings ) first = f; last = f; crossings++; }
        }
        if ( crossings < 2 ) return 0.0;
        return double( crossings - 1 ) * rate / double( last - first );
    }
}

// --- tests -------------------------------------------------------------------------------

static void TestCoordinates()
{
    std::printf( "coordinates\n" );
    const IPLVector3 ahead = ToSteamAudioPoint( { 100.0f, 0.0f, 0.0f } );
    const IPLVector3 right = ToSteamAudioPoint( { 0.0f, -100.0f, 0.0f } );
    const IPLVector3 up = ToSteamAudioPoint( { 0.0f, 0.0f, 100.0f } );
    Check( std::fabs( ahead.z + 2.54f ) < 1e-4f && ahead.x == 0.0f && ahead.y == 0.0f, "100 units forward -> 2.54 m along -Z (ahead)" );
    Check( std::fabs( right.x - 2.54f ) < 1e-4f, "Source right (-Y) -> Steam Audio +X" );
    Check( std::fabs( up.y - 2.54f ) < 1e-4f, "Source up (+Z) -> Steam Audio +Y" );
}

static void TestDistanceCurve()
{
    std::printf( "distance curve\n" );
    DistanceSettings s;
    float prev = 2.0f;
    bool monotonic = true;
    for ( float d = 0.5f; d < 200.0f; d *= 1.25f )
    {
        const float g = DistanceGain( d, 90, s );
        if ( g > prev + 1e-6f ) monotonic = false;
        prev = g;
    }
    Check( monotonic, "gain never rises with distance (level 90)" );

    const float g1 = DistanceGain( 8.0f, 75, s ), g2 = DistanceGain( 16.0f, 75, s );
    const double expect = -6.02 * s.rolloff;
    Check( std::fabs( Db( g2 ) - Db( g1 ) - expect ) < 0.1, Fmt( "beyond the full-volume zone, doubling 8 -> 16 m changes gain by %.2f dB (expect %.2f)", Db( g2 ) - Db( g1 ), expect ) );
    Check( DistanceGain( 30.0f, 140, s ) > DistanceGain( 30.0f, 75, s ), "a 140 dB gunshot carries further than a 75 dB footstep" );
    Check( DistanceGain( AudibleRangeMetres( 75, s ) * s.fadeEnd * 1.01f, 75, s ) == 0.0f, "silent beyond the end of the fade-out" );
    Check( DistanceGain( AudibleRangeMetres( 75, s ) * 1.2f, 75, s ) > 0.0f, "still faintly audible just past Source's nominal range, as vanilla is" );
    Check( DistanceGain( 1000.0f, 0, s ) == 1.0f, "level 0 plays everywhere" );
}

static void TestDirection( Rig& rig, SoundId noise )
{
    std::printf( "direction (HRTF)\n" );
    rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; } );
    ListenerState l;   // at origin, facing +X (Source forward), up +Z
    rig.engine.SetListener( l );

    auto measure = [ & ]( Vec3 pos, const char* wav )
    {
        PlayParams p; p.sound = noise; p.position = pos; p.loop = true; p.level = 75;
        VoiceHandle h = rig.engine.Play( p );
        rig.Render( 0.1f );
        auto out = rig.Render( 1.0f );
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.05f );
        if ( wav ) SaveWav( wav, out, rig.rate );
        return std::pair<double, double>( Rms( out, 0 ), Rms( out, 1 ) );
    };

    auto right = measure( { 0.0f, -100.0f, 0.0f }, "direction_right.wav" );
    auto left = measure( { 0.0f, 100.0f, 0.0f }, "direction_left.wav" );
    const double rightDiff = Db( right.second ) - Db( right.first );
    const double leftDiff = Db( left.first ) - Db( left.second );
    Check( rightDiff > 3.0, Fmt( "source on the listener's right is louder in the right ear (+%.1f dB)", rightDiff ) );
    Check( leftDiff > 3.0, Fmt( "source on the listener's left is louder in the left ear (+%.1f dB)", leftDiff ) );
    Check( std::fabs( rightDiff - leftDiff ) < 1.5, Fmt( "left/right symmetric within 1.5 dB (%.1f vs %.1f)", rightDiff, leftDiff ) );

    // Turning the listener 90 degrees to the right puts a source ahead on the left.
    ListenerState turned; turned.forward = { 0.0f, -1.0f, 0.0f };
    rig.engine.SetListener( turned );
    auto ahead = measure( { 100.0f, 0.0f, 0.0f }, nullptr );
    Check( Db( ahead.first ) - Db( ahead.second ) > 3.0, "after turning right, a source that was ahead is on the left" );
    rig.engine.SetListener( l );
}

static void TestScaleAndDistance( Rig& rig, SoundId noise )
{
    std::printf( "scale and distance\n" );
    rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; s.hrtf = false; } );
    rig.engine.SetListener( ListenerState{} );

    auto level = [ & ]( float units )
    {
        PlayParams p; p.sound = noise; p.position = { units, 0.0f, 0.0f }; p.loop = true; p.level = 75;
        VoiceHandle h = rig.engine.Play( p );
        rig.Render( 0.1f );
        auto out = rig.Render( 0.5f );
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.05f );
        return Rms( out, 0 );
    };

    DistanceSettings s;
    const double measured = Db( level( 800.0f ) ) - Db( level( 400.0f ) );
    const double expected = Db( DistanceGain( UnitsToMetres( 800.0f ), 75, s ) ) - Db( DistanceGain( UnitsToMetres( 400.0f ), 75, s ) );
    Check( std::fabs( measured - expected ) < 0.5, Fmt( "400 -> 800 units changes level by %.2f dB, model says %.2f dB (units are converted to metres)", measured, expected ) );
}

static void TestAirAbsorption()
{
    std::printf( "air absorption\n" );
    IPLContextSettings cs{}; cs.version = STEAMAUDIO_VERSION;
    IPLContext ctx = nullptr;
    iplContextCreate( &cs, &ctx );
    IPLAirAbsorptionModel model{}; model.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
    float bands[ 3 ] = {};
    iplAirAbsorptionCalculate( ctx, { 0, 0, -300 }, { 0, 0, 0 }, &model, bands );
    iplContextRelease( &ctx );
    Check( bands[ 0 ] > bands[ 1 ] && bands[ 1 ] > bands[ 2 ], Fmt( "at 300 m highs are absorbed more than lows (%.2f / %.2f / %.2f)", bands[ 0 ], bands[ 1 ], bands[ 2 ] ) );
}

static void TestLimiter( Rig& rig, SoundId loudNoise )
{
    std::printf( "limiter\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; s.masterGain = 2.0f; } );
    rig.engine.SetListener( ListenerState{} );
    PlayParams p; p.sound = loudNoise; p.position = { 10.0f, 0.0f, 0.0f }; p.level = 0; p.volume = 1.0f; p.loop = true;
    // Several overlapping voices: about +20 dB over full scale.
    std::vector<VoiceHandle> hs;
    for ( int i = 0; i < 8; i++ ) hs.push_back( rig.engine.Play( p ) );
    rig.Render( 0.1f );
    auto out = rig.Render( 1.0f );
    for ( auto h : hs ) rig.engine.Stop( h, 0.0f );
    rig.Render( 0.05f );

    const double ceiling = std::pow( 10.0, -1.0 / 20.0 );
    const double peak = PeakAbs( out );
    Check( peak <= ceiling + 1e-6, Fmt( "sample peak %.4f stays under the -1 dBFS ceiling (%.4f)", peak, ceiling ) );

    // True-peak estimate: 4x oversampled cubic interpolation.
    double truePeak = 0;
    for ( int ch = 0; ch < 2; ch++ )
        for ( size_t f = 1; f + 2 < out.size() / 2; f++ )
            for ( int k = 1; k < 4; k++ )
            {
                const float t = k / 4.0f;
                const float a = out[ ( f - 1 ) * 2 + ch ], b = out[ f * 2 + ch ], c = out[ ( f + 1 ) * 2 + ch ], d = out[ ( f + 2 ) * 2 + ch ];
                const float v = b + 0.5f * t * ( c - a + t * ( 2 * a - 5 * b + 4 * c - d + t * ( 3 * ( b - c ) + d - a ) ) );
                truePeak = std::max( truePeak, double( std::fabs( v ) ) );
            }
    Check( Db( truePeak ) <= -1.0 + 1.0, Fmt( "true-peak estimate %.2f dBFS stays within 1 dB of the ceiling", Db( truePeak ) ) );
    Check( Rms( out, 0 ) > 0.05, "the limited signal is still there (not muted)" );
    SaveWav( "limiter_overload.wav", out, rig.rate );
    rig.Settings( []( EngineSettings& ) {} );
}

static void TestVoices( Rig& rig, SoundId shortNoise )
{
    std::printf( "voice limits and lifecycle\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; } );
    rig.engine.SetListener( ListenerState{} );
    rig.Render( 0.2f );
    const auto before = rig.engine.Stats();
    PlayParams p; p.sound = shortNoise; p.position = { 50.0f, 0.0f, 0.0f };
    int played = 0;
    for ( int i = 0; i < 70; i++ ) if ( rig.engine.Play( p ) ) played++;
    const auto during = rig.engine.Stats();
    Check( played == 64, Fmt( "64 voices start, the rest are refused (%.0f started)", played ) );
    Check( during.rejectedVoices - before.rejectedVoices == 6, "6 refusals are counted" );
    rig.Render( 0.6f );   // the 0.25 s sound ends, tails finish, slots come back
    const auto after = rig.engine.Stats();
    Check( after.activeVoices == 0, Fmt( "all voices end on their own (%.0f still active)", after.activeVoices ) );
    Check( rig.engine.Play( p ) != kNoVoice, "a freed slot can be used again" );
    rig.Render( 0.6f );
}

static void TestVoiceStealing( Rig& rig, SoundId noise )
{
    std::printf( "voice stealing\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; } );
    rig.engine.SetListener( ListenerState{} );
    rig.engine.StopAll();
    rig.Render( 0.2f );
    const auto before = rig.engine.Stats();

    PlayParams far; far.sound = noise; far.position = { 3000.0f, 0.0f, 0.0f };
    int started = 0;
    for ( int i = 0; i < 64; i++ ) if ( rig.engine.Play( far ) ) started++;
    Check( started == 64, Fmt( "64 distant voices fill the mix (%.0f)", double( started ) ) );

    PlayParams near = far; near.position = { 50.0f, 0.0f, 0.0f }; near.level = 100;
    PlayResult result;
    Check( rig.engine.Play( near, &result ) != kNoVoice && result == PlayResult::Ok, "a loud nearby sound still starts when the mix is full" );
    Check( rig.engine.Stats().stolenVoices - before.stolenVoices == 1, "one distant voice gave way for it" );

    PlayParams farther = far; farther.position = { 4000.0f, 0.0f, 0.0f };
    Check( rig.engine.Play( farther, &result ) == kNoVoice && result == PlayResult::Busy, "a sound quieter than everything playing is refused as busy" );

    rig.Render( 0.1f );
    Check( rig.engine.Stats().activeVoices == 64, Fmt( "the voice that gave way is gone after its fade (%.0f active)", double( rig.engine.Stats().activeVoices ) ) );

    // Without rendering, voices that give way can't finish fading: the reserve limits how many
    // can start at once.
    int burst = 0;
    for ( int i = 0; i < 40; i++ ) if ( rig.engine.Play( near ) ) burst++;
    Check( burst == 32, Fmt( "a burst of loud sounds starts as many as the 32 reserve slots allow (%.0f)", double( burst ) ) );
    rig.Render( 0.1f );
    Check( rig.engine.Play( near ) != kNoVoice, "after the fades, loud sounds start again" );

    // A loop slightly further away than 63 one-shots: the one-shots still give way first.
    rig.engine.StopAll();
    rig.Render( 0.1f );
    PlayParams loop = far; loop.loop = true;
    const VoiceHandle loopHandle = rig.engine.Play( loop );
    PlayParams closer = far; closer.position = { 2900.0f, 0.0f, 0.0f };
    for ( int i = 0; i < 63; i++ ) rig.engine.Play( closer );
    PlayParams closest = far; closest.position = { 2800.0f, 0.0f, 0.0f };
    rig.engine.Play( closest );
    rig.Render( 0.1f );
    rig.engine.Stop( loopHandle, 0.0f );
    rig.Render( 0.05f );
    Check( rig.engine.Stats().activeVoices == 63, "a loop is kept over slightly louder one-shots (one-shots give way first)" );

    rig.engine.StopAll();
    rig.Render( 0.2f );
    Check( rig.engine.Stats().activeVoices == 0, "everything stops" );
}

static void TestSpeedOfSoundDelay( Rig& rig, SoundId click )
{
    std::printf( "speed-of-sound delay\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; } );
    rig.engine.SetListener( ListenerState{} );
    const float units = 343.0f / kMetresPerUnit;   // 343 m away
    PlayParams p; p.sound = click; p.position = { units, 0.0f, 0.0f }; p.level = 0; p.speedOfSoundDelay = true;
    rig.engine.Play( p );
    auto out = rig.Render( 1.5f );
    size_t first = 0;
    for ( size_t f = 0; f < out.size() / 2; f++ ) if ( std::fabs( out[ f * 2 ] ) > 1e-3f ) { first = f; break; }
    const double seconds = double( first ) / rig.rate;
    Check( std::fabs( seconds - 1.0 ) < 0.02, Fmt( "a sound 343 m away starts after %.3f s (expect 1.000)", seconds ) );
}

static void TestDoppler( Rig& rig, SoundId sine )
{
    std::printf( "doppler\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; } );
    rig.engine.SetListener( ListenerState{} );
    const float speed = 50.0f / kMetresPerUnit;   // 50 m/s towards the listener
    PlayParams p; p.sound = sine; p.position = { 2000.0f, 0.0f, 0.0f }; p.velocity = { -speed, 0.0f, 0.0f }; p.level = 0; p.loop = true;
    VoiceHandle h = rig.engine.Play( p );
    auto out = rig.Render( 1.0f );
    rig.engine.Stop( h, 0.0f );
    rig.Render( 0.05f );
    const double hz = ZeroCrossingHz( out, 0, rig.rate, size_t( rig.rate / 10 ) );
    const double expected = 1000.0 * 343.0 / ( 343.0 - 50.0 );
    Check( std::fabs( hz - expected ) / expected < 0.01, Fmt( "1 kHz source approaching at 50 m/s is heard at %.0f Hz (expect %.0f)", hz, expected ) );
    SaveWav( "doppler_approach.wav", out, rig.rate );
}

static void TestPause( Rig& rig, SoundId noise )
{
    std::printf( "pause\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; } );
    rig.engine.SetListener( ListenerState{} );
    PlayParams p; p.sound = noise; p.position = { 50.0f, 0.0f, 0.0f }; p.loop = true;
    VoiceHandle h = rig.engine.Play( p );
    rig.Render( 0.1f );
    rig.engine.SetPaused( true );
    auto paused = rig.Render( 0.3f );
    rig.engine.SetPaused( false );
    auto resumed = rig.Render( 0.3f );
    rig.engine.Stop( h, 0.0f );
    rig.Render( 0.05f );
    // The pause takes effect at the next block and fades over one block.
    const std::vector<float> afterFade( paused.begin() + 3 * 2 * rig.engine.FrameSize(), paused.end() );
    Check( PeakAbs( afterFade ) == 0.0, "paused output is silent after a one-block fade" );
    Check( Rms( resumed, 0 ) > 1e-3, "the voice continues after resuming" );
    Check( rig.engine.Stats().activeVoices == 0, "the voice can still be stopped" );
}

// Volume changes and the A/B switch must ramp, not jump (a jump is an audible click).
static void TestGainRamp( Rig& rig, SoundId sine )
{
    std::printf( "gain changes ramp\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; } );
    rig.engine.SetListener( ListenerState{} );
    PlayParams p; p.sound = sine; p.position = { 50.0f, 0.0f, 0.0f }; p.level = 0; p.loop = true;
    VoiceHandle h = rig.engine.Play( p );
    auto before = rig.Render( 0.2f );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; s.masterGain = 0.0f; } );
    auto after = rig.Render( 0.05f );
    rig.engine.Stop( h, 0.0f );
    rig.Settings( []( EngineSettings& ) {} );
    rig.Render( 0.05f );

    // Largest sample-to-sample step across the switch, relative to the sine's own largest step.
    double steadyStep = 0, switchStep = 0;
    for ( size_t f = 1; f < before.size() / 2; f++ ) steadyStep = std::max( steadyStep, double( std::fabs( before[ f * 2 ] - before[ ( f - 1 ) * 2 ] ) ) );
    std::vector<float> joined( before.end() - 2 * 64, before.end() );
    joined.insert( joined.end(), after.begin(), after.end() );
    for ( size_t f = 1; f < joined.size() / 2; f++ ) switchStep = std::max( switchStep, double( std::fabs( joined[ f * 2 ] - joined[ ( f - 1 ) * 2 ] ) ) );
    Check( switchStep <= steadyStep * 1.1, Fmt( "muting causes no step larger than the signal's own (%.4f vs %.4f)", switchStep, steadyStep ) );
    Check( PeakAbs( std::vector<float>( after.end() - 2 * 256, after.end() ) ) < 1e-6, "and it is silent afterwards" );
}

static void TestDecoding( Rig& rig )
{
    std::printf( "decoding\n" );
    struct Case { const char* name; int channels, rate, bits, format; };
    const Case cases[] = {
        { "pcm8_mono_11025", 1, 11025, 8, 1 },
        { "pcm16_stereo_22050", 2, 22050, 16, 1 },
        { "pcm16_mono_44100", 1, 44100, 16, 1 },
        { "float32_mono_44100", 1, 44100, 32, 3 },
    };
    for ( const Case& c : cases )
    {
        const int frames = c.rate / 2;   // 0.5 s
        std::vector<float> s = Sine( frames * c.channels, c.rate, 440.0f, 0.5f );
        SoundId id = rig.Load( c.name, MakeWav( s, c.channels, c.rate, c.bits, c.format ) );
        const SoundData* d = rig.engine.Sounds().Get( id );
        const bool ok = d && std::abs( int( d->frames ) - rig.rate / 2 ) < 64 && d->channels == c.channels;
        Check( ok, std::string( c.name ) + Fmt( " decodes to %.0f frames at 48 kHz", d ? double( d->frames ) : -1.0 ) );
    }
    const SoundId now = rig.engine.Sounds().DecodeNow( "decode_now", MakeWav( Sine( 4800, 48000, 440.0f, 0.5f ), 1, 48000, 16, 1 ) );
    Check( rig.engine.Sounds().State( now ) == SoundState::Ready, "a small WAV decoded on the spot is ready immediately" );
    Check( rig.engine.Sounds().DecodeNow( "decode_now", {} ) == now, "decoding the same name again returns the same sound" );
    SoundId bad = rig.Load( "garbage", std::vector<uint8_t>( 100, 7 ) );
    Check( rig.engine.Sounds().State( bad ) == SoundState::Failed, "garbage data fails cleanly" );
}

// Source loops WAVs that carry a 'cue ' point (from the cue to the end) or a 'smpl' loop.
static void TestLoopPoints( Rig& rig )
{
    std::printf( "loop points\n" );
    // 1 s at 22050 Hz with a cue point at sample 11025 (0.5 s).
    auto wav = MakeWav( Sine( 22050, 22050, 440.0f, 0.5f ), 1, 22050, 16, 1 );
    std::vector<uint8_t> cue;
    PutTag( cue, "cue " ); PutU32( cue, 4 + 24 ); PutU32( cue, 1 );
    PutU32( cue, 1 ); PutU32( cue, 11025 ); PutTag( cue, "data" ); PutU32( cue, 0 ); PutU32( cue, 0 ); PutU32( cue, 11025 );
    wav.insert( wav.end(), cue.begin(), cue.end() );
    const uint32_t riffSize = uint32_t( wav.size() - 8 );
    std::memcpy( &wav[ 4 ], &riffSize, 4 );
    SoundId id = rig.Load( "cue_loop", wav );
    const SoundData* d = rig.engine.Sounds().Get( id );
    Check( d && d->Loops() && std::abs( int( d->loopStart ) - 24000 ) <= 1, Fmt( "cue at 0.5 s becomes a loop start at frame %.0f (expect 24000 at 48 kHz)", d ? double( d->loopStart ) : -1.0 ) );

    // It keeps playing well past its 1 s length.
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; } );
    rig.engine.SetListener( ListenerState{} );
    PlayParams p; p.sound = id; p.position = { 50.0f, 0.0f, 0.0f }; p.level = 0;
    VoiceHandle h = rig.engine.Play( p );
    rig.Render( 2.0f );
    auto late = rig.Render( 0.5f );
    Check( Rms( late, 0 ) > 1e-3, "a looping file is still playing after 2.5 s" );
    rig.engine.Stop( h, 0.0f );
    rig.Render( 0.05f );

    // A plain file without loop points does not loop.
    SoundId plain = rig.Load( "no_loop", MakeWav( Sine( 22050, 22050, 440.0f, 0.5f ), 1, 22050, 16, 1 ) );
    rig.engine.Play( PlayParams{ plain, { 50.0f, 0.0f, 0.0f } } );
    rig.Render( 1.5f );
    Check( rig.engine.Stats().activeVoices == 0, "a file without loop points ends by itself" );
}

static void TestDistanceVariant( Rig& rig )
{
    std::printf( "distance variant (^)\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; } );
    rig.engine.SetListener( ListenerState{} );
    // Left channel (near) = noise, right channel (far) = silence.
    const int frames = rig.rate;
    std::vector<float> st( size_t( frames ) * 2, 0.0f );
    auto n = Noise( frames, 0.5f, 7 );
    for ( int i = 0; i < frames; i++ ) st[ size_t( i ) * 2 ] = n[ i ];
    SoundId id = rig.Load( "distvariant", MakeWav( st, 2, rig.rate, 16, 1 ) );

    DistanceSettings ds;
    auto relative = [ & ]( float units )
    {
        PlayParams p; p.sound = id; p.position = { units, 0.0f, 0.0f }; p.level = 140; p.flags = SOUND_DISTVARIANT; p.loop = true;
        VoiceHandle h = rig.engine.Play( p );
        rig.Render( 0.1f );
        auto out = rig.Render( 0.4f );
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.05f );
        return Rms( out, 0 ) / std::max( 1e-9f, DistanceGain( UnitsToMetres( units ), 140, ds ) );
    };
    const double near = relative( 100.0f );
    const double far = relative( 0.8f * AudibleRangeMetres( 140, ds ) / kMetresPerUnit );
    Check( near > 10.0 * far, Fmt( "near channel dominates up close and fades out far away (%.3f vs %.4f)", near, far ) );
}

// Plays half a second of quiet noise on the real output device and checks that the loopback
// meter hears it (pbs_tests.exe --loopback).
static int LoopbackCheck()
{
    LoopbackMeter meter;
    std::string error;
    if ( !meter.Start( error ) ) { std::printf( "loopback: %s\n", error.c_str() ); return 1; }
    std::printf( "loopback mode: %s\n", meter.IsProcessOnly() ? "process" : "system" );

    Engine engine;
    EngineConfig c;
    if ( !engine.Init( c, error ) ) { std::printf( "engine: %s\n", error.c_str() ); return 1; }
    SoundId id = engine.Sounds().Request( "noise", MakeWav( Noise( 48000, 0.2f ), 1, 48000, 16, 1 ) );
    while ( engine.Sounds().State( id ) == SoundState::Pending ) std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );

    std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) );
    meter.Reset();
    std::this_thread::sleep_for( std::chrono::milliseconds( 300 ) );
    double silentRms, peak, secs;
    meter.Read( silentRms, peak, secs );

    PlayParams p; p.sound = id; p.position = { 100.0f, 0.0f, 0.0f }; p.level = 75;
    engine.Play( p );
    std::this_thread::sleep_for( std::chrono::milliseconds( 150 ) );
    meter.Reset();
    std::this_thread::sleep_for( std::chrono::milliseconds( 400 ) );
    double rms;
    meter.Read( rms, peak, secs );
    const EngineStats st = engine.Stats();
    std::printf( "device: %d Hz, latency %.1f ms (device buffer + one engine block)\n", st.deviceSampleRate, st.deviceLatencyMs );
    engine.Shutdown();
    meter.Stop();
    std::printf( "loopback: silence %.1f dB, playing %.1f dB over %.2f s\n", silentRms, rms, secs );
    const bool ok = rms > silentRms + 20.0 && secs > 0.2;
    std::printf( "  [%s] the loopback meter hears PBS output\n", ok ? "pass" : "FAIL" );
    return ok ? 0 : 1;
}

int main( int argc, char** argv )
{
    if ( argc > 1 && std::string( argv[ 1 ] ) == "--loopback" ) return LoopbackCheck();
    if ( argc > 1 ) g_outDir = argv[ 1 ];

    TestCoordinates();
    TestDistanceCurve();
    TestAirAbsorption();

    Rig rig;
    if ( !rig.Start() ) return 2;
    const int r = rig.rate;
    SoundId noise = rig.Load( "noise", MakeWav( Noise( r * 2, 0.3f ), 1, r, 16, 1 ) );
    SoundId loud = rig.Load( "loud", MakeWav( Noise( r * 2, 0.9f, 3 ), 1, r, 16, 1 ) );
    SoundId shortNoise = rig.Load( "short", MakeWav( Noise( r / 4, 0.3f, 5 ), 1, r, 16, 1 ) );
    SoundId sine = rig.Load( "sine1k", MakeWav( Sine( r * 2, r, 1000.0f, 0.5f ), 1, r, 16, 1 ) );
    std::vector<float> click( r / 10, 0.0f ); for ( int i = 0; i < 48; i++ ) click[ i ] = 0.8f;
    SoundId clickId = rig.Load( "click", MakeWav( click, 1, r, 16, 1 ) );

    TestDirection( rig, noise );
    TestScaleAndDistance( rig, noise );
    TestLimiter( rig, loud );
    TestVoices( rig, shortNoise );
    TestVoiceStealing( rig, noise );
    TestSpeedOfSoundDelay( rig, clickId );
    TestDoppler( rig, sine );
    TestPause( rig, noise );
    TestGainRamp( rig, sine );
    TestDecoding( rig );
    TestDistanceVariant( rig );
    TestLoopPoints( rig );

    const auto stats = rig.engine.Stats();
    std::printf( "\nblocks %llu, late %llu, worst block %.3f ms\n", (unsigned long long)stats.blocks, (unsigned long long)stats.lateBlocks, stats.maxBlockMs );
    rig.engine.Shutdown();

    std::printf( "\n%d checks, %d failed\n", g_checks, g_failures );
    return g_failures == 0 ? 0 : 1;
}
