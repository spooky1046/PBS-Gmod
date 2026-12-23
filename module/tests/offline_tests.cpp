// Offline tests for the PBS engine (plan A19: "offline render tests"). They run the real
// engine without an audio device, render scenes into memory and check the numbers, so
// regressions are caught without anyone listening. A few renders are also written to WAV
// files for listening checks.
//
// Usage: pbs_tests.exe [output folder for WAVs]

#include "engine/coords.h"
#include "engine/distance.h"
#include "engine/engine.h"
#include "engine/filters.h"
#include "engine/sound_bank.h"
#include "engine/limiter.h"
#include "engine/loopback.h"
#include "engine/room_reverb.h"
#include "geometry/bsp.h"
#include "geometry/world.h"
#include "acoustics/occlusion.h"
#include "acoustics/reflections.h"
#include "cache/cache_file.h"

#include <windows.h>
#include <dbghelp.h>
#pragma comment( lib, "dbghelp.lib" )
#undef near   // windef.h's legacy macros clash with variable names here
#undef far

#include <phonon.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <limits>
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

    std::string Fmt( const char* f, double a, double b = 0.0, double c = 0.0, double d = 0.0 )
    {
        char buf[ 256 ];
        std::snprintf( buf, sizeof( buf ), f, a, b, c, d );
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

    // Appends a 'smpl' chunk with a single loop of the given dwType and sample range to a finished
    // WAV, and fixes up the RIFF size. Type 0/1/2 are Source loops; FL Studio exports one-shots
    // with type 0x400.
    void AddSmplLoop( std::vector<uint8_t>& wav, uint32_t type, uint32_t start, uint32_t end )
    {
        std::vector<uint8_t> c;
        PutTag( c, "smpl" );
        PutU32( c, 36 + 24 );                          // chunk body size (header + one loop)
        for ( int i = 0; i < 7; i++ ) PutU32( c, 0 );  // manufacturer .. SMPTE offset
        PutU32( c, 1 );                                // cSampleLoops
        PutU32( c, 0 );                                // sampler data
        PutU32( c, 0 );                                // loop: cue id
        PutU32( c, type );                             // loop: dwType
        PutU32( c, start );                            // loop: start
        PutU32( c, end );                              // loop: end
        PutU32( c, 0 );                                // loop: fraction
        PutU32( c, 0 );                                // loop: play count
        wav.insert( wav.end(), c.begin(), c.end() );
        const uint32_t riffSize = uint32_t( wav.size() - 8 );
        std::memcpy( &wav[ 4 ], &riffSize, 4 );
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

static void TestToneAndEmphasis( Rig& rig, SoundId noise )
{
    std::printf( "tone filters and direction emphasis\n" );
    auto gainDb = []( float hz, float shelfDb, bool high )
    {
        const int rate = 48000;
        std::vector<float> x = Sine( rate, rate, hz, 0.5f );
        const std::vector<float> dry = x;
        Shelf s;
        s.Process( x.data(), int( x.size() ), Shelf::Coefficient( high ? 3500.0f : 200.0f, rate ), shelfDb, high );
        double a = 0.0, b = 0.0;
        for ( size_t i = x.size() / 2; i < x.size(); i++ ) { a += double( x[ i ] ) * x[ i ]; b += double( dry[ i ] ) * dry[ i ]; }
        return 10.0 * std::log10( a / b );
    };
    const double low100 = gainDb( 100.0f, 6.0f, false ), low8k = gainDb( 8000.0f, 6.0f, false );
    const double high12k = gainDb( 12000.0f, 6.0f, true ), high100 = gainDb( 100.0f, 6.0f, true );
    Check( low100 > 4.0 && low100 < 6.5 && std::fabs( low8k ) < 1.0, Fmt( "a +6 dB low shelf (heavier): %.1f dB at 100 Hz, %.1f dB at 8 kHz", low100, low8k ) );
    Check( high12k > 4.5 && high12k < 6.5 && std::fabs( high100 ) < 0.5, Fmt( "a +6 dB high shelf (sharper): %.1f dB at 12 kHz, %.1f dB at 100 Hz", high12k, high100 ) );

    // Direction emphasis in the engine.
    ListenerState l;
    rig.engine.SetListener( l );
    auto measure = [ & ]( Vec3 pos, float width, float height )
    {
        rig.Settings( [ & ]( EngineSettings& s ) { s.airAbsorption = false; s.widthBoost = width; s.heightBoost = height; } );
        PlayParams p; p.sound = noise; p.position = pos; p.loop = true; p.level = 75;
        VoiceHandle h = rig.engine.Play( p );
        rig.Render( 0.1f );
        auto out = rig.Render( 0.8f );
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.05f );
        return std::pair<double, double>( Rms( out, 0 ), Rms( out, 1 ) );
    };
    const auto natural = measure( { 0.0f, -100.0f, 0.0f }, 0.0f, 0.0f ), wide = measure( { 0.0f, -100.0f, 0.0f }, 1.0f, 0.0f );
    const double ild0 = Db( natural.second ) - Db( natural.first ), ild1 = Db( wide.second ) - Db( wide.first );
    Check( ild1 - ild0 > 7.0 && ild1 - ild0 < 10.0 && std::fabs( Db( wide.second ) - Db( natural.second ) ) < 0.5,
           Fmt( "left/right emphasis 1: a sound on the right is %.1f dB more one-sided (%.1f -> %.1f dB), the near ear unchanged", ild1 - ild0, ild0, ild1 ) );
    const auto frontNatural = measure( { 100.0f, 0.0f, 0.0f }, 0.0f, 0.0f ), frontWide = measure( { 100.0f, 0.0f, 0.0f }, 1.0f, 0.0f );
    const double f0 = Db( frontNatural.first ) - Db( frontNatural.second ), f1 = Db( frontWide.first ) - Db( frontWide.second );
    Check( std::fabs( f1 - f0 ) < 0.5, Fmt( "a sound straight ahead is left as it was (left-right %.2f dB, natural %.2f dB)", f1, f0 ) );
    const auto above0 = measure( { 0.0f, 0.0f, 100.0f }, 0.0f, 0.0f ), above1 = measure( { 0.0f, 0.0f, 100.0f }, 0.0f, 1.0f );
    const auto below0 = measure( { 0.0f, 0.0f, -100.0f }, 0.0f, 0.0f ), below1 = measure( { 0.0f, 0.0f, -100.0f }, 0.0f, 1.0f );
    const double up = Db( above1.first ) - Db( above0.first ), down = Db( below1.first ) - Db( below0.first );
    Check( up > 0.5 && down < -0.5, Fmt( "above/below emphasis 1: a sound above gets brighter (%+.1f dB), one below duller (%+.1f dB)", up, down ) );
    rig.Settings( []( EngineSettings& ) {} );
}

static void TestAttached( Rig& rig, SoundId noise )
{
    std::printf( "sounds attached to the listener\n" );
    rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; } );
    ListenerState l;   // facing +X; right is -Y
    rig.engine.SetListener( l );
    PlayParams p; p.sound = noise; p.loop = true; p.level = 75; p.attached = true; p.attachOffset = { 0.0f, -60.0f, 0.0f };
    VoiceHandle h = rig.engine.Play( p );
    rig.Render( 0.1f );
    const auto here = rig.Render( 0.3f );
    // Walk 400 units to the right, a step per block, as a moving player would.
    std::vector<float> walking;
    for ( int i = 0; i < 40; i++ )
    {
        l.position.y -= 10.0f;
        rig.engine.SetListener( l );
        const auto part = rig.Render( 256.0f / float( rig.rate ) );
        walking.insert( walking.end(), part.begin(), part.end() );
    }
    rig.engine.Stop( h, 0.0f );
    rig.Render( 0.05f );
    const double side0 = Db( Rms( here, 1 ) ) - Db( Rms( here, 0 ) ), side1 = Db( Rms( walking, 1 ) ) - Db( Rms( walking, 0 ) );
    Check( side0 > 3.0 && std::fabs( side1 - side0 ) < 1.0, Fmt( "a sound attached 60 units to your right stays on your right while you walk (%.1f dB right, %.1f dB walking)", side0, side1 ) );

    PlayParams c; c.sound = noise; c.loop = true; c.level = 75; c.attached = true;
    h = rig.engine.Play( c );
    rig.Render( 0.1f );
    std::vector<float> centred;
    for ( int i = 0; i < 40; i++ )
    {
        l.position.y += 10.0f;
        rig.engine.SetListener( l );
        const auto part = rig.Render( 256.0f / float( rig.rate ) );
        centred.insert( centred.end(), part.begin(), part.end() );
    }
    rig.engine.Stop( h, 0.0f );
    rig.Render( 0.05f );
    const double bias = Db( Rms( centred, 0 ) ) - Db( Rms( centred, 1 ) );
    Check( std::fabs( bias ) < 3.0, Fmt( "your own gun (attached, no offset) stays centred while you walk sideways (%.1f dB left-right)", bias ) );
}

static void TestBakedReverb( Rig& rig )
{
    std::printf( "reverb recorded into sound files\n" );
    const int rate = rig.rate;
    auto shot = [ & ]( float tailRt60, float tailDb, unsigned seed )
    {
        // A 20 ms crack, then a decaying noise tail (reverb time tailRt60, starting tailDb down).
        std::vector<float> s( size_t( rate ) * 2, 0.0f );
        const std::vector<float> n = Noise( int( s.size() ), 1.0f, seed );
        const float start = std::pow( 10.0f, tailDb / 20.0f );
        for ( size_t i = 0; i < s.size(); i++ )
        {
            const float t = float( i ) / float( rate );
            const float crack = t < 0.02f ? 0.8f : 0.0f;
            const float tail = t >= 0.02f ? start * std::pow( 10.0f, -3.0f * ( t - 0.02f ) / tailRt60 ) : 0.0f;
            s[ i ] = n[ i ] * ( crack + 0.8f * tail );
        }
        return s;
    };
    auto analyse = [ & ]( const std::vector<float>& s, bool loops = false )
    {
        SoundData d;
        d.channels = 1;
        d.frames = int64_t( s.size() );
        d.samples = s;
        if ( loops ) { d.loopStart = 0; d.loopEnd = d.frames; }
        return BakedReverb( d, rate );
    };
    const float dry = analyse( shot( 0.15f, -6.0f, 11 ) );
    const float wet = analyse( shot( 1.5f, -12.0f, 12 ) );
    const float wetLoop = analyse( shot( 1.5f, -12.0f, 12 ), true );
    std::vector<float> held( size_t( rate ), 0.0f );
    const std::vector<float> n = Noise( rate, 0.5f, 13 );
    for ( int i = 0; i < rate / 2; i++ ) held[ size_t( i ) ] = n[ size_t( i ) ];
    std::vector<float> bursts( size_t( rate ), 0.0f );
    for ( int b = 0; b < 3; b++ )
        for ( int i = 0; i < rate * 15 / 100; i++ ) bursts[ size_t( b * rate * 3 / 10 + i ) ] = n[ size_t( i ) ] * ( b == 0 ? 1.0f : 0.7f );
    const float heldValue = analyse( held ), burstValue = analyse( bursts );
    Check( dry < 0.2f, Fmt( "a dry shot reads as dry (%.2f)", dry ) );
    Check( wet > 0.6f, Fmt( "a shot with a 1.5 s tail recorded in reads as wet (%.2f)", wet ) );
    Check( wetLoop == 0.0f && heldValue == 0.0f && burstValue == 0.0f, Fmt( "loops, a held sound and separate bursts (speech) are not taken for reverb (%.2f, %.2f, %.2f)", wetLoop, heldValue, burstValue ) );
    const SoundId wetId = rig.Load( "wet_shot", MakeWav( shot( 1.5f, -12.0f, 12 ), 1, rate, 16, 1 ) );
    const SoundData* loaded = rig.engine.Sounds().Get( wetId );
    Check( loaded && loaded->bakedReverb > 0.6f, Fmt( "decoding a file measures it (%.2f)", loaded ? loaded->bakedReverb : -1.0f ) );
    // Round 11: where the recorded tail starts, for the room's reverb to take over from there.
    int64_t dryTail = 0;
    SoundData dryData;
    dryData.channels = 1;
    dryData.samples = shot( 0.15f, -6.0f, 11 );
    dryData.frames = int64_t( dryData.samples.size() );
    BakedReverb( dryData, rate, &dryTail );
    const double tailAt = loaded ? double( loaded->tailStart ) / double( rate ) : -1.0;
    Check( tailAt > 0.09 && tailAt < 0.15 && dryTail == -1, Fmt( "the recorded tail starts after the onset (%.3f s; a dry shot has none: %.0f)", tailAt, double( dryTail ) ) );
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
    // A gun that points away: its echo is 10 dB louder than the shot, and counts.
    PlayParams away = far;
    away.volume = 0.5f;
    const bool refused = rig.engine.Play( away, &result ) == kNoVoice && result == PlayResult::Busy;
    away.roomSend = 3.16f;
    const bool plays = rig.engine.Play( away, &result ) != kNoVoice;
    Check( refused && plays, Fmt( "a quieter sound is refused (%.0f), but not when its echo is louder than what plays (%.0f; theirs %.4f)", double( refused ), double( plays ), DistanceGain( UnitsToMetres( 3000.0f ), 75, DistanceSettings{} ) ) );
    rig.Render( 0.1f );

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
    rig.Render( 5.5f );   // earlier tests' far echoes (up to 5 s) die away first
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
    // Beta9: an addon that bends the pitch itself (LVS, WAC) isn't bent twice.
    p.flags = SOUND_OWNDOPPLER;
    h = rig.engine.Play( p );
    out = rig.Render( 1.0f );
    rig.engine.Stop( h, 0.0f );
    rig.Render( 0.05f );
    const double own = ZeroCrossingHz( out, 0, rig.rate, size_t( rig.rate / 10 ) );
    Check( std::fabs( own - 1000.0 ) < 10.0, Fmt( "the same with its addon's own doppler stays at %.0f Hz (expect 1000)", own ) );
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

// Round 14: a NaN or infinity from Lua must not poison a voice slot, the listener or the
// output for good (one used to leave every later sound in that slot non-finite).
static void TestNonFinite( Rig& rig, SoundId noise )
{
    std::printf( "non-finite input\n" );
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    auto finite = []( const std::vector<float>& v ) { for ( float x : v ) if ( !std::isfinite( x ) ) return false; return true; };
    rig.Settings( []( EngineSettings& ) {} );   // air absorption and HRTF on: the effects that kept a NaN
    rig.engine.SetListener( ListenerState{} );
    rig.Render( 0.05f );
    const uint32_t nonFinite0 = rig.engine.Stats().nonFiniteBlocks;

    PlayParams bad; bad.sound = noise; bad.position = { nan, 0.0f, 0.0f }; bad.loop = true;
    PlayResult result = PlayResult::Ok;
    Check( rig.engine.Play( bad, &result ) == kNoVoice && result == PlayResult::NotReady, "a sound at a NaN position is refused" );
    bad.position = { 50.0f, 0.0f, 0.0f }; bad.velocity = { 0.0f, inf, 0.0f };
    Check( rig.engine.Play( bad ) == kNoVoice, "... and one with an infinite velocity" );

    PlayParams p; p.sound = noise; p.position = { 200.0f, 0.0f, 0.0f }; p.loop = true;
    VoiceHandle h = rig.engine.Play( p );
    rig.Render( 0.1f );
    rig.engine.Update( h, { nan, nan, nan }, { 0.0f, 0.0f, 0.0f }, nan, nan );
    auto during = rig.Render( 0.2f );
    rig.engine.Update( h, { 200.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f }, 1.0f, 1.0f );
    auto after = rig.Render( 0.2f );
    Check( finite( during ) && finite( after ) && Rms( during, 0 ) > 1e-3 && Rms( after, 0 ) > 1e-3,
           "an Update with a NaN position, volume and pitch keeps the sound where and how it was" );

    ListenerState badListener; badListener.position = { nan, 0.0f, 0.0f };
    rig.engine.SetListener( badListener );
    auto listenerNan = rig.Render( 0.2f );
    rig.engine.SetListener( ListenerState{} );
    Check( finite( listenerNan ) && Rms( listenerNan, 0 ) > 1e-3, "a NaN listener is ignored: the sound plays on" );
    rig.engine.Stop( h, 0.0f );
    rig.Render( 0.1f );

    std::vector<Body> bodies( 2 );
    bodies[ 0 ].bottom = { 100.0f, 0.0f, -40.0f }; bodies[ 0 ].top = { 100.0f, 0.0f, 40.0f };
    bodies[ 1 ].bottom = { nan, 0.0f, 0.0f };
    rig.engine.SetBodies( bodies );
    rig.engine.SetDoorOpen( 0, nan );

    // A new sound in the same slot (the lowest free one) is clean.
    VoiceHandle again = rig.engine.Play( p );
    auto fresh = rig.Render( 0.3f );
    rig.engine.Stop( again, 0.0f );
    rig.engine.SetBodies( {} );
    rig.Render( 0.1f );
    Check( ( again & 0xFFFF ) == ( h & 0xFFFF ) && finite( fresh ) && Rms( fresh, 0 ) > 1e-3, "the next sound in that slot is clean and heard" );
    Check( rig.engine.Stats().nonFiniteBlocks == nonFinite0, Fmt( "no output block had to be silenced (%.0f)", double( rig.engine.Stats().nonFiniteBlocks - nonFinite0 ) ) );

    // A blast's numbers that aren't finite are refused (std::clamp keeps a NaN: the hearing curve
    // stayed NaN, and every block after it was silenced).
    DeafParams deaf;
    deaf.silence = nan;
    rig.engine.Deafen( deaf );
    rig.engine.EarRing( nan );
    rig.engine.EndDeafness( nan );
    VoiceHandle heard = rig.engine.Play( p );
    auto deafened = rig.Render( 0.3f );
    rig.engine.Stop( heard, 0.0f );
    rig.Render( 0.1f );
    Check( finite( deafened ) && Rms( deafened, 0 ) > 1e-3 && rig.engine.Hearing() > 0.999f && rig.engine.Stats().nonFiniteBlocks == nonFinite0,
           Fmt( "a deafness with NaN numbers is refused (hearing %.3f)", double( rig.engine.Hearing() ) ) );

    // A setting that isn't finite (a cvar set to "nan" reads as NaN) keeps its last value: it reached
    // every voice's gain and the reverbs.
    rig.Settings( [ nan ]( EngineSettings& s ) { s.distance.referenceMetres = nan; s.masterGain = nan; s.wind = nan; } );
    VoiceHandle nanSet = rig.engine.Play( p );
    auto nanSetOut = rig.Render( 0.3f );
    rig.engine.Stop( nanSet, 0.0f );
    rig.Settings( []( EngineSettings& ) {} );
    rig.Render( 0.1f );
    Check( finite( nanSetOut ) && Rms( nanSetOut, 0 ) > 1e-3 && rig.engine.Stats().nonFiniteBlocks == nonFinite0,
           Fmt( "settings with NaN keep their last values: the sound plays on (%.1f dB)", Db( Rms( nanSetOut, 0 ) ) ) );

    // A float WAV can hold NaN and infinite samples (any addon's file): they decode as silence.
    std::vector<float> wav = Sine( rig.rate, rig.rate, 440.0f, 0.5f );
    for ( size_t i = 0; i < wav.size(); i += 97 ) wav[ i ] = nan;
    const SoundId nanFile = rig.Load( "nan_float_wav", MakeWav( wav, 1, rig.rate, 32, 3 ) );
    PlayParams pf = p;
    pf.sound = nanFile;
    VoiceHandle fromFile = rig.engine.Play( pf );
    auto fileOut = rig.Render( 0.3f );
    rig.engine.Stop( fromFile, 0.0f );
    rig.Render( 0.1f );
    Check( fromFile != kNoVoice && finite( fileOut ) && Rms( fileOut, 0 ) > 1e-3 && rig.engine.Stats().nonFiniteBlocks == nonFinite0,
           Fmt( "a float WAV with NaN samples plays, finite and heard (%.1f dB)", Db( Rms( fileOut, 0 ) ) ) );

    // The audio thread's own guards, for whatever gets past the boundary: a voice whose volume turns
    // NaN there (a test hook) ends, the block it spoilt is silenced, the reverbs it fed start clean,
    // and the next sound in its slot gets a new direct effect (a reset kept the NaN) and is heard.
    const uint32_t repaired0 = rig.engine.Stats().repairedVoices;
    VoiceHandle spoilt = rig.engine.Play( p );
    rig.Render( 0.1f );
    rig.engine.SpoilVoiceForTest( spoilt );
    auto spoiltOut = rig.Render( 0.1f );
    const bool spoiltEnded = !rig.engine.VoiceAlive( spoilt ) && rig.engine.Stats().activeVoices == 0;
    const uint32_t silenced = rig.engine.Stats().nonFiniteBlocks;
    VoiceHandle mended = rig.engine.Play( p );
    auto mendedOut = rig.Render( 0.3f );
    rig.engine.Stop( mended, 0.0f );
    rig.Render( 0.1f );
    const auto st = rig.engine.Stats();
    char spoiltWhy[ 320 ];
    std::snprintf( spoiltWhy, sizeof( spoiltWhy ),
        "a voice spoilt past the boundary ends, its block silenced (%u), nothing after (%u); the next sound in its slot (%u, %u) gets a new effect (%u) and is heard (%.1f dB)",
        unsigned( silenced - nonFinite0 ), unsigned( st.nonFiniteBlocks - silenced ), unsigned( spoilt & 0xFFFF ), unsigned( mended & 0xFFFF ),
        unsigned( st.repairedVoices - repaired0 ), Db( Rms( mendedOut, 0 ) ) );
    Check( finite( spoiltOut ) && spoiltEnded && silenced - nonFinite0 <= 2 && ( spoilt & 0xFFFF ) == ( mended & 0xFFFF ) && st.repairedVoices > repaired0 &&
               st.nonFiniteBlocks == silenced && finite( mendedOut ) && Rms( mendedOut, 0 ) > 1e-3,
           spoiltWhy );

    // The room reverb lets go of a NaN instead of ringing it for good.
    RoomReverb reverb;
    reverb.Init( rig.rate );
    const float t60[ 3 ] = { 1.0f, 1.0f, 1.0f };
    reverb.Configure( t60, 5.0f );
    std::vector<float> in( 256, 0.0f ), l( 256, 0.0f ), r( 256, 0.0f );
    in[ 3 ] = nan;
    reverb.Process( in.data(), l.data(), r.data(), 256 );
    in[ 3 ] = 0.0f;
    std::fill( l.begin(), l.end(), 0.0f );
    std::fill( r.begin(), r.end(), 0.0f );
    for ( int k = 0; k < 20; k++ ) reverb.Process( in.data(), l.data(), r.data(), 256 );
    Check( finite( l ) && finite( r ) && reverb.Silent(), "a room reverb fed a NaN starts clean again" );
}

// Round 14: while the audio thread takes no commands (the output device is gone), the frame's
// listener and per-sound updates fill the queue; a Stop sent then must still arrive.
static void TestCommandQueueFull( Rig& rig, SoundId noise )
{
    std::printf( "command queue full\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; } );
    rig.engine.SetListener( ListenerState{} );
    PlayParams p; p.sound = noise; p.position = { 100.0f, 0.0f, 0.0f }; p.loop = true;
    VoiceHandle h = rig.engine.Play( p );
    const double playing = Rms( rig.Render( 0.1f ), 0 );
    const uint32_t dropped0 = rig.engine.Stats().droppedCommands;
    // 10 s at 60 fps with 15 sounds following: no Render, as with no output device.
    for ( int frame = 0; frame < 600; frame++ )
    {
        rig.engine.SetListener( ListenerState{} );
        for ( int k = 0; k < 15; k++ ) rig.engine.Update( h, p.position, {}, 1.0f, 1.0f );
    }
    const uint32_t dropped = rig.engine.Stats().droppedCommands - dropped0;
    rig.engine.Stop( h, 0.0f );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.masterGain = 0.5f; } );
    rig.engine.SetListener( ListenerState{} );   // more of the frame's commands: still no room
    const auto waiting = rig.engine.Stats();
    Check( dropped > 4000 && waiting.deferredCommands == 0, Fmt( "the full queue refused the updates (%.0f dropped), the Stop and settings still fit (%.0f waiting)", double( dropped ), double( waiting.deferredCommands ) ) );
    Check( !rig.engine.VoiceAlive( h ), "the stopped loop counts as stopping at once" );
    // The device comes back.
    auto back = rig.Render( 1.0f );
    const auto st = rig.engine.Stats();
    const size_t tail = back.size() / 2;
    std::vector<float> last( back.begin() + std::ptrdiff_t( tail ), back.end() );
    Check( st.activeVoices == 0 && playing > 1e-3 && Rms( last, 0 ) < playing * 0.01, Fmt( "after the device comes back the loop is gone (%.0f voices, %.1f dB)", double( st.activeVoices ), Db( Rms( last, 0 ) / playing ) ) );

    // Past the reserve too: a Stop waits on the game thread and goes first once there is room.
    VoiceHandle h2 = rig.engine.Play( p );
    rig.Render( 0.1f );
    for ( int k = 0; k < 4096; k++ ) rig.engine.Stop( 0xFFFF0000u | 1000u, 0.0f );   // stops for no voice fill the reserve
    rig.engine.Stop( h2, 0.0f );
    const auto full = rig.engine.Stats();
    rig.engine.SetListener( ListenerState{} );
    rig.Render( 0.1f );
    rig.engine.SetListener( ListenerState{} );   // sends what still waits
    auto back2 = rig.Render( 0.5f );
    std::vector<float> last2( back2.begin() + std::ptrdiff_t( back2.size() / 2 ), back2.end() );
    Check( full.deferredCommands > 0 && rig.engine.Stats().deferredCommands == 0 && rig.engine.Stats().activeVoices == 0 && Rms( last2, 0 ) < playing * 0.01,
           Fmt( "a Stop past the reserve waits (%.0f waiting) and still stops the loop", double( full.deferredCommands ) ) );
    rig.Settings( []( EngineSettings& ) {} );
    rig.Render( 0.05f );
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

// A 'smpl' loop counts only when its dwType is 0, 1 or 2. FL Studio stamps one-shot exports
// (Nosey's and Bon's footsteps, Bon_kill.wav) with a whole-file loop of type 0x400, which is an
// editor marker, not a Source loop, so it must be ignored.
static void TestLoopTypes( Rig& rig )
{
    std::printf( "smpl loop types\n" );
    auto decodes = [ & ]( const std::string& name, uint32_t type, uint32_t start, uint32_t end )
    {
        auto wav = MakeWav( Sine( 22050, 22050, 440.0f, 0.5f ), 1, 22050, 16, 1 );
        AddSmplLoop( wav, type, start, end );
        const SoundData* d = rig.engine.Sounds().Get( rig.Load( name, wav ) );
        return d && d->Loops();
    };
    Check( decodes( "smpl_type0", 0, 2205, 20000 ), "a type-0 smpl loop (forward) is a loop" );
    Check( decodes( "smpl_type1", 1, 2205, 20000 ), "a type-1 smpl loop (alternating) is a loop" );
    Check( decodes( "smpl_type2", 2, 2205, 20000 ), "a type-2 smpl loop (backward) is a loop" );
    // FL Studio's whole-file 0x400 marker: not a loop. (Matches Nosey's and Bon's real files.)
    Check( !decodes( "smpl_type400", 0x400, 0, 22049 ), "a type-0x400 smpl loop (FL Studio one-shot) is not a loop" );
    Check( !decodes( "smpl_type33", 33, 0, 22049 ), "an unknown smpl loop type is not a loop" );
}

// Broken files (beta14): a chunk that claims 4 GB sent the reader round and round, and a data chunk
// longer than the file asked for all that memory.
static void TestBrokenWavs( Rig& rig )
{
    std::printf( "broken WAV files\n" );
    const auto start = std::chrono::steady_clock::now();
    int read = 0;
    for ( const uint32_t claimed : { 0xFFFFFFF8u, 0xFFFFFFF7u, 0xFFFFFFFFu, 0x7FFFFFFFu } )
        for ( const bool data : { false, true } )
        {
            auto wav = MakeWav( Sine( 2205, 22050, 440.0f, 0.5f ), 1, 22050, 16, 1 );
            if ( data ) std::memcpy( &wav[ 40 ], &claimed, 4 );
            else { PutTag( wav, "junk" ); PutU32( wav, claimed ); PutU32( wav, 0 ); }
            const SoundData* d = rig.engine.Sounds().Get( rig.Load( Fmt( "broken_%.0f_%.0f", double( claimed ), double( data ) ), wav ) );
            if ( d && d->frames > 0 && d->frames < 10000 ) read++;
        }
    const double seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
    Check( seconds < 5.0, Fmt( "8 files with chunks of up to 4 GB on paper: read through in %.2f s, %.0f with what sound they have", seconds, read ) );
}

// Sounds add-ons play straight from a file (beta12): started partway in, and never looping unless told.
static void TestStartPartway( Rig& rig )
{
    std::printf( "starting partway into a file\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; } );
    rig.engine.SetListener( ListenerState{} );
    // 1 s: silence, then a tone from 0.6 s.
    auto tone = Sine( rig.rate, rig.rate, 440.0f, 0.5f );
    for ( int i = 0; i < rig.rate * 6 / 10; i++ ) tone[ size_t( i ) ] = 0.0f;
    const SoundId id = rig.Load( "partway", MakeWav( tone, 1, rig.rate, 16, 1 ) );
    auto play = [ & ]( SoundId sound, float start, bool loop, bool once )
    {
        PlayParams p; p.sound = sound; p.position = { 50.0f, 0.0f, 0.0f }; p.level = 0; p.startSeconds = start; p.loop = loop; p.once = once;
        return rig.engine.Play( p );
    };
    play( id, 0.0f, false, false );
    const auto whole = rig.Render( 0.2f );
    rig.engine.StopAll();
    rig.Render( 0.1f );
    play( id, 0.7f, false, false );
    const auto joined = rig.Render( 0.2f );
    rig.Render( 0.3f );
    Check( Rms( whole, 0 ) < 1e-5 && Rms( joined, 0 ) > 1e-3 && rig.engine.Stats().activeVoices == 0, Fmt( "from 0.7 s in, its tone is heard at once (%.4f; from the start %.5f), and it ends 0.3 s later", Rms( joined, 0 ), Rms( whole, 0 ) ) );
    double steady = 0, first = 0;
    for ( size_t f = 1; f < joined.size() / 2; f++ )
    {
        double& most = f < size_t( rig.rate / 100 ) ? first : steady;
        most = std::max( most, double( std::fabs( joined[ f * 2 ] - joined[ ( f - 1 ) * 2 ] ) ) );
    }
    Check( first <= steady * 1.1, Fmt( "it fades in: no step at its start larger than the tone's own (%.4f, %.4f)", first, steady ) );
    play( id, 5.0f, false, false );
    const auto past = rig.Render( 0.1f );
    Check( PeakAbs( past ) < 1e-6 && rig.engine.Stats().activeVoices == 0, "past the end of the file: nothing, and the voice is given back" );
    play( id, 5.7f, true, false );
    const auto wrapped = rig.Render( 0.2f );
    Check( Rms( wrapped, 0 ) > 1e-3, "past the end of a loop: as far round it" );
    rig.engine.StopAll();
    rig.Render( 0.1f );

    // A file with loop points: plays once when told to.
    auto wav = MakeWav( Sine( rig.rate / 2, rig.rate, 440.0f, 0.5f ), 1, rig.rate, 16, 1 );
    AddSmplLoop( wav, 0, 100, uint32_t( rig.rate / 2 - 100 ) );
    const SoundId looped = rig.Load( "partway_loop", wav );
    const VoiceHandle h = play( looped, 0.0f, false, false );
    rig.Render( 1.0f );
    const bool goesOn = rig.engine.VoiceAlive( h );
    rig.engine.StopAll();
    rig.Render( 0.1f );
    const VoiceHandle o = play( looped, 0.0f, false, true );
    rig.Render( 1.0f );
    Check( goesOn && !rig.engine.VoiceAlive( o ), "a file with loop points loops, but not when told to play once" );
}

// beta12 (C4): the filter over everything PBS plays, in place of the game's player filters.
static void TestToneFilter( Rig& rig )
{
    std::printf( "filter over everything\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; } );
    rig.engine.SetListener( ListenerState{} );
    const SoundId low = rig.Load( "tone_low", MakeWav( Sine( rig.rate * 2, rig.rate, 100.0f, 0.5f ), 1, rig.rate, 16, 1 ) );
    const SoundId mid = rig.Load( "tone_mid", MakeWav( Sine( rig.rate * 2, rig.rate, 1000.0f, 0.5f ), 1, rig.rate, 16, 1 ) );
    const SoundId high = rig.Load( "tone_high", MakeWav( Sine( rig.rate * 2, rig.rate, 8000.0f, 0.5f ), 1, rig.rate, 16, 1 ) );
    auto set = [ & ]( float lowCut, float highCut, float drive )
    {
        rig.Settings( [ & ]( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; s.tone.lowCutHz = lowCut; s.tone.highCutHz = highCut; s.tone.driveDb = drive; } );
    };
    auto level = [ & ]( SoundId id, float volume )
    {
        PlayParams p; p.sound = id; p.position = { 50.0f, 0.0f, 0.0f }; p.level = 0; p.volume = volume;
        rig.engine.Play( p );
        rig.Render( 0.1f );
        const auto out = rig.Render( 0.2f );
        rig.engine.StopAll();
        rig.Render( 0.1f );
        return 20.0 * std::log10( std::max( 1e-9, double( Rms( out, 0 ) ) ) );
    };
    set( 0, 0, 0 );
    const double l0 = level( low, 0.5f ), m0 = level( mid, 0.5f ), h0 = level( high, 0.5f ), q0 = level( mid, 0.02f ), f0 = level( mid, 1.0f );
    set( 0, 2000, 0 );
    const double l1 = level( low, 0.5f ), m1 = level( mid, 0.5f ), h1 = level( high, 0.5f );
    Check( std::fabs( l1 - l0 ) < 0.2 && std::fabs( m1 - m0 ) < 0.6 && h1 - h0 < -22 && h1 - h0 > -32, Fmt( "muffled: 100 Hz %+.1f dB, 1 kHz %+.1f dB, 8 kHz %+.1f dB", l1 - l0, m1 - m0, h1 - h0 ) );
    set( 300, 3500, 18 );
    const double l2 = level( low, 0.5f ), f2 = level( mid, 1.0f ), q2 = level( mid, 0.02f );
    Check( l2 - l0 < -8 && q2 - q0 > 4 && q2 - q0 < 7 && f2 - f0 < 1, Fmt( "overloaded: quiet sounds %+.1f dB, loud ones %+.1f dB, bass %+.1f dB", q2 - q0, f2 - f0, l2 - l0 ) );
    set( 0, 0, 0 );
    rig.Render( 0.1f );
    const double back = level( high, 0.5f );
    Check( std::fabs( back - h0 ) < 0.01, Fmt( "off again: as before (%+.3f dB)", back - h0 ) );

    // Switched between a camera's presets while a tone plays: no clicks.
    PlayParams p; p.sound = mid; p.position = { 50.0f, 0.0f, 0.0f }; p.level = 0; p.volume = 0.05f;
    rig.engine.Play( p );
    rig.Render( 0.1f );
    auto steepest = []( const std::vector<float>& x )
    {
        // A click is a jump in the slope: the second difference, which for a smooth tone stays small.
        double most = 0;
        for ( size_t f = 2; f < x.size() / 2; f++ ) most = std::max( most, double( std::fabs( x[ f * 2 ] - 2 * x[ ( f - 1 ) * 2 ] + x[ ( f - 2 ) * 2 ] ) ) );
        return most;
    };
    const double plain = steepest( rig.Render( 0.05f ) );
    double worst = 0;
    const float presets[][ 3 ] = { { 0, 2500, 0 }, { 300, 3500, 18 }, { 0, 2000, 0 }, { 0, 2500, 0 }, { 0, 0, 0 } };
    for ( const auto& s : presets ) { set( s[ 0 ], s[ 1 ], s[ 2 ] ); worst = std::max( worst, steepest( rig.Render( 0.06f ) ) ); }
    Check( worst < plain * 3.0, Fmt( "from one filter to the next without a click (%.2f times the tone's own bend; the loudest filter lifts it 2 times)", worst / plain ) );
    rig.engine.StopAll();
    rig.Render( 0.1f );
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
static geo::ConvexSolid Box( Vec3 lo, Vec3 hi )
{
    geo::ConvexSolid b;
    b.planes = { { { 1, 0, 0 }, hi.x }, { { -1, 0, 0 }, -lo.x }, { { 0, 1, 0 }, hi.y }, { { 0, -1, 0 }, -lo.y }, { { 0, 0, 1 }, hi.z }, { { 0, 0, -1 }, -lo.z } };
    b.mins = lo;
    b.maxs = hi;
    return b;
}

static void TestGeometryBasics()
{
    std::printf( "geometry basics\n" );
    const geo::ConvexSolid box = Box( { 0, 0, 0 }, { 100, 100, 100 } );
    float t0 = 0, t1 = 0;
    const bool hit = geo::ClipSegment( box, { -50, 50, 50 }, { 150, 50, 50 }, t0, t1 );
    Check( hit && std::fabs( t0 - 0.25f ) < 1e-5f && std::fabs( t1 - 0.75f ) < 1e-5f, Fmt( "a segment through a 100-unit box is inside from 0.25 to 0.75 (%.3f-%.3f)", t0, t1 ) );
    Check( !geo::ClipSegment( box, { -50, 150, 50 }, { 150, 150, 50 }, t0, t1 ), "a segment beside the box misses it" );

    // A cube as a triangle soup, like a physics hull.
    const Vec3 c[ 8 ] = { { 0, 0, 0 }, { 10, 0, 0 }, { 10, 10, 0 }, { 0, 10, 0 }, { 0, 0, 10 }, { 10, 0, 10 }, { 10, 10, 10 }, { 0, 10, 10 } };
    const int f[ 12 ][ 3 ] = { { 0, 1, 2 }, { 0, 2, 3 }, { 4, 6, 5 }, { 4, 7, 6 }, { 0, 4, 5 }, { 0, 5, 1 }, { 1, 5, 6 }, { 1, 6, 2 }, { 2, 6, 7 }, { 2, 7, 3 }, { 3, 7, 4 }, { 3, 4, 0 } };
    std::vector<Vec3> soup;
    for ( const auto& t : f ) for ( int k = 0; k < 3; k++ ) soup.push_back( c[ t[ k ] ] );
    geo::ConvexSolid hull;
    const bool hullOk = geo::SolidFromHull( soup, 0, hull );
    Check( hullOk && hull.planes.size() == 6, Fmt( "a cube hull becomes a solid with 6 planes (%.0f)", double( hull.planes.size() ) ) );
    Check( geo::PointInside( hull, { 5, 5, 5 } ) && !geo::PointInside( hull, { 15, 5, 5 } ), "the hull contains its centre and not a point outside" );

    const geo::Transform yaw90 = geo::Transform::FromAngles( {}, { 0, 90, 0 } );
    const Vec3 fwd = yaw90.Rotate( { 1, 0, 0 } );
    Check( std::fabs( fwd.y - 1.0f ) < 1e-5f && std::fabs( fwd.x ) < 1e-5f, "yaw 90 turns forward (+X) to the left (+Y), as in Source" );
    const geo::Transform pitch90 = geo::Transform::FromAngles( {}, { 90, 0, 0 } );
    Check( std::fabs( pitch90.Rotate( { 1, 0, 0 } ).z + 1.0f ) < 1e-5f, "pitch 90 looks down" );
    const geo::Transform any = geo::Transform::FromAngles( { 10, 20, 30 }, { 15, 40, 70 } );
    const Vec3 p{ 3, -7, 11 }, back = any.ApplyInverse( any.Apply( p ) );
    Check( std::fabs( back.x - p.x ) + std::fabs( back.y - p.y ) + std::fabs( back.z - p.z ) < 1e-4f, "a transform and its inverse round-trip" );
}

// A wall across the X axis from x0 to x1, effectively infinite in Y and Z.
static std::shared_ptr<geo::World> WallWorld( float x0, float x1, float halfWidth = 4000.0f )
{
    auto w = std::make_shared<geo::World>();
    w->surfaces = { "concrete" };
    w->surfaceMaterial = { 0 };
    geo::ConvexSolid wall = Box( { x0, -halfWidth, -4000 }, { x1, halfWidth, 4000 } );
    wall.surface = 0;
    w->solids.push_back( wall );
    w->solidBvh.Build( { wall.mins }, { wall.maxs } );
    w->mins = { -10000, -10000, -10000 };
    w->maxs = { 10000, 10000, 10000 };
    return w;
}

static AcousticMaterial Concrete()
{
    AcousticMaterial m;
    m.name = "concrete";
    m.transmission[ 0 ] = 0.015f; m.transmission[ 1 ] = 0.002f; m.transmission[ 2 ] = 0.001f;   // Steam Audio preset
    m.referenceMetres = 0.20f;
    return m;
}

static void TestOcclusion()
{
    std::printf( "occlusion and transmission\n" );
    Occlusion occ( 4 );
    OcclusionSettings settings;
    settings.floor[ 0 ] = settings.floor[ 1 ] = settings.floor[ 2 ] = 0.0f;   // raw values for these checks
    occ.SetSettings( settings );
    occ.SetWorld( WallWorld( 100, 116 ), { Concrete() } );

    const DirectPath clear = occ.Compute( { 0, 0, 0 }, { 0, 300, 0 } );
    Check( clear.occlusion == 1.0f, "nothing in the way: fully visible" );
    const DirectPath blocked = occ.Compute( { 0, 0, 0 }, { 300, 0, 0 } );
    Check( blocked.occlusion == 0.0f, Fmt( "behind a 16-unit wall: fully occluded (%.2f)", blocked.occlusion ) );
    float expect[ 3 ];
    MaterialTransmission( Concrete(), UnitsToMetres( 16.0f ), expect );
    Check( std::fabs( blocked.transmission[ 1 ] - expect[ 1 ] ) < 1e-4f,
           Fmt( "transmission through it matches the material at 0.41 m (mid %.4f, expect %.4f)", blocked.transmission[ 1 ], expect[ 1 ] ) );
    Check( blocked.transmission[ 0 ] > blocked.transmission[ 1 ] && blocked.transmission[ 1 ] > blocked.transmission[ 2 ],
           "lows get through better than highs (muffled)" );

    // Thicker walls let through less, in every band.
    float last[ 3 ] = { 2, 2, 2 };
    bool monotonic = true;
    for ( float thick : { 2.0f, 4.0f, 8.0f, 16.0f, 32.0f, 64.0f, 128.0f } )
    {
        Occlusion o( 1 );
        o.SetSettings( settings );
        o.SetWorld( WallWorld( 100, 100 + thick ), { Concrete() } );
        const DirectPath r = o.Compute( { 0, 0, 0 }, { 400, 0, 0 } );
        for ( int k = 0; k < 3; k++ )
        {
            if ( !( r.transmission[ k ] <= last[ k ] ) ) monotonic = false;
            last[ k ] = r.transmission[ k ];
        }
    }
    Check( monotonic, "transmission falls monotonically with wall thickness (2 to 128 units)" );

    // Two separate walls lose more than one wall of their combined thickness.
    {
        auto w = WallWorld( 100, 108 );
        geo::ConvexSolid second = Box( { 200, -4000, -4000 }, { 208, 4000, 4000 } );
        second.surface = 0;
        w->solids.push_back( second );
        w->solidBvh.Build( { w->solids[ 0 ].mins, second.mins }, { w->solids[ 0 ].maxs, second.maxs } );
        Occlusion o( 1 );
        o.SetSettings( settings );
        o.SetWorld( w, { Concrete() } );
        const DirectPath two = o.Compute( { 0, 0, 0 }, { 400, 0, 0 } );
        Check( two.transmission[ 1 ] < blocked.transmission[ 1 ], Fmt( "two 8-unit walls let through less than one 16-unit wall (%.4f vs %.4f)", two.transmission[ 1 ], blocked.transmission[ 1 ] ) );
        const auto crossings = o.Crossings( { 0, 0, 0 }, { 400, 0, 0 } );
        Check( crossings.size() == 2 && std::fabs( crossings[ 0 ].metres - UnitsToMetres( 8.0f ) ) < 1e-3f, Fmt( "the line crosses two walls of 0.20 m (%.0f crossings)", double( crossings.size() ) ) );
    }

    // Near the edge of a wall, part of the sound shows (volumetric).
    {
        Occlusion o( 1 );
        o.SetSettings( settings );
        o.SetWorld( WallWorld( 100, 116, 200 ), { Concrete() } );   // the wall ends at y = +-200
        const DirectPath again1 = o.Compute( { 0, 0, 0 }, { 300, 300, 0 } );
        const DirectPath again2 = o.Compute( { 0, 0, 0 }, { 300, 300, 0 } );
        Check( again1.occlusion == again2.occlusion, "the same setup gives exactly the same occlusion" );
        const DirectPath past = o.Compute( { 0, 0, 0 }, { 300, 700, 0 } );
        Check( past.occlusion == 1.0f, "a sound beyond the end of the wall is visible" );
        float frac = -1.0f;
        for ( float y = 300.0f; y < 700.0f; y += 2.0f )
        {
            const DirectPath r = o.Compute( { 0, 0, 0 }, { 300, y, 0 } );
            if ( r.occlusion > 0.0f && r.occlusion < 1.0f ) { frac = r.occlusion; break; }
        }
        Check( frac > 0.0f && frac < 1.0f, Fmt( "moving out from behind the wall passes through partial occlusion (%.2f)", frac ) );
    }

    // The floor: a blocked sound keeps at least this much.
    {
        Occlusion o( 1 );
        OcclusionSettings withFloor;
        o.SetSettings( withFloor );
        o.SetWorld( WallWorld( 100, 400 ), { Concrete() } );
        const DirectPath r = o.Compute( { 0, 0, 0 }, { 600, 0, 0 } );
        Check( r.transmission[ 0 ] >= withFloor.floor[ 0 ] && r.transmission[ 2 ] >= withFloor.floor[ 2 ], "with the floor on, a blocked sound keeps the floor" );
    }

    // Listener inside a wall (noclip): no occlusion rather than silence.
    {
        const DirectPath r = occ.Compute( { 108, 0, 0 }, { 300, 0, 0 } );
        Check( r.occlusion == 1.0f, "a listener inside a wall hears sounds unoccluded" );
    }
}

static void TestOcclusionInEngine( Rig& rig, SoundId noise )
{
    std::printf( "occlusion in the engine\n" );
    rig.Settings( []( EngineSettings& s ) { s.hrtf = false; s.airAbsorption = false; } );
    rig.engine.SetListener( ListenerState{} );
    rig.engine.StopAll();
    rig.Render( 0.1f );
    PlayParams p; p.sound = noise; p.position = { 300.0f, 0.0f, 0.0f }; p.loop = true;

    VoiceHandle h = rig.engine.Play( p );
    rig.Render( 0.3f );
    const double clear = Rms( rig.Render( 0.5f ), 0 );
    rig.engine.Stop( h, 0.0f );
    rig.Render( 0.05f );   // let the limiter's look-ahead empty

    rig.engine.GetOcclusion()->SetWorld( WallWorld( 100, 116 ), { Concrete() } );
    h = rig.engine.Play( p );
    const auto start = rig.Render( 0.02f );   // first blocks: the estimate made at Play
    rig.Render( 0.3f );
    const double blocked = Rms( rig.Render( 0.5f ), 0 );
    rig.engine.Stop( h, 0.0f );
    rig.Render( 0.05f );
    const double drop = Db( clear ) - Db( blocked );
    Check( drop > 12.0, Fmt( "a sound behind a concrete wall is %.1f dB quieter", drop ) );
    const double startDrop = Db( clear ) - Db( Rms( start, 0 ) );
    Check( startDrop > 10.0, Fmt( "and it starts quiet, not at full loudness (%.1f dB down in the first 20 ms)", startDrop ) );
    rig.engine.GetOcclusion()->ClearWorld();
}

// A closed box room, L x W x H metres, every surface facing inwards, one material.
static std::shared_ptr<geo::World> BoxRoom( float lm, float wm, float hm )
{
    const float L = lm / kMetresPerUnit, W = wm / kMetresPerUnit, H = hm / kMetresPerUnit;
    auto w = std::make_shared<geo::World>();
    w->surfaces = { "room" };
    w->surfaceMaterial = { 0 };
    const std::vector<std::vector<Vec3>> quads = {
        { { 0, 0, 0 }, { L, 0, 0 }, { L, W, 0 }, { 0, W, 0 } },   // floor, facing up
        { { 0, 0, H }, { 0, W, H }, { L, W, H }, { L, 0, H } },   // ceiling, facing down
        { { 0, 0, 0 }, { 0, W, 0 }, { 0, W, H }, { 0, 0, H } },   // x = 0, facing +x
        { { L, 0, 0 }, { L, 0, H }, { L, W, H }, { L, W, 0 } },   // x = L, facing -x
        { { 0, 0, 0 }, { 0, 0, H }, { L, 0, H }, { L, 0, 0 } },   // y = 0, facing +y
        { { 0, W, 0 }, { L, W, 0 }, { L, W, H }, { 0, W, H } },   // y = W, facing -y
    };
    for ( const auto& q : quads ) w->mesh.AddPolygon( q, 0 );
    w->mins = { 0, 0, 0 };
    w->maxs = { L, W, H };
    return w;
}

static void TestReverbSabine( Rig& rig )
{
    std::printf( "room reverb against Sabine\n" );
    struct Room { float l, w, h, alpha; int rays, bounces; float duration; };
    const Room rooms[] = { { 10, 8, 4, 0.20f, 16384, 64, 3.0f }, { 10, 8, 4, 0.10f, 16384, 64, 3.0f }, { 6, 5, 3, 0.25f, 16384, 64, 3.0f },
                           { 20, 15, 8, 0.15f, 16384, 64, 3.0f }, { 10, 8, 4, 0.20f, 4096, 64, 2.0f }, { 10, 8, 4, 0.10f, 2048, 64, 2.0f } };   // the last two: in-game settings
    for ( const Room& r : rooms )
    {
        Reflections refl;
        std::string error;
        if ( !refl.Init( rig.engine.Context(), rig.engine.Hrtf(), rig.rate, 256, error, false ) )
        {
            Check( false, "reflections start: " + error );
            return;
        }
        ReflectionSettings s;
        s.rays = r.rays;
        s.bounces = r.bounces;
        s.duration = r.duration;
        s.transition = 1.0f;
        refl.SetSettings( s );
        AcousticMaterial m;
        m.name = "room";
        for ( int b = 0; b < 3; b++ ) { m.absorption[ b ] = r.alpha; m.transmission[ b ] = 0.0f; }
        m.scattering = 0.5f;
        ListenerState l;
        l.position = { r.l * 0.43f / kMetresPerUnit, r.w * 0.55f / kMetresPerUnit, r.h * 0.45f / kMetresPerUnit };
        float rt[ 3 ] = { 0, 0, 0 };
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = refl.SimulateNow( BoxRoom( r.l, r.w, r.h ), { m }, l, rt, error );
        const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
        const double v = double( r.l ) * r.w * r.h;
        const double area = 2.0 * ( double( r.l ) * r.w + double( r.l ) * r.h + double( r.w ) * r.h );
        const double sabine = 0.161 * v / ( area * r.alpha );
        const double err = ( rt[ 1 ] - sabine ) / sabine;
        // Play the click through the reverb as the audio thread would.
        float win[ 6 ] = {};
        refl.RequestImpulse();
        std::vector<float> silence( 256, 0.0f ), outL( 256 ), outR( 256 );
        for ( int b = 0; b < int( 3.1 * rig.rate / 256 ) && !refl.ImpulseResult( win ); b++ ) { refl.BeginBlock(); refl.Process( silence.data(), nullptr, nullptr, outL.data(), outR.data(), l ); }
        if ( refl.ImpulseResult( win ) )
            std::printf( "    click energy by window (dB): %.1f %.1f %.1f %.1f %.1f %.1f\n", win[ 0 ], win[ 1 ], win[ 2 ], win[ 3 ], win[ 4 ], win[ 5 ] );
        Check( ok && std::fabs( err ) <= 0.25,
               Fmt( "%.0f m3 room, absorption %.2f: RT60 %.2f s, Sabine %.2f s", v, r.alpha, rt[ 1 ], sabine ) + Fmt( " (%+.0f %%, simulated in %.0f ms)", err * 100.0, ms ) );
        refl.Shutdown();
    }
}

// A moving object in the reverb scene: a closed room (as hull triangles, local space x 0..L,
// y 0..W, z 0..H) turned by yaw 90 and placed so that it surrounds the listener. If the
// transform were transposed or the translation in the wrong place, the listener would be
// outside it and hear no reverb.
static void TestReverbMovingObject( Rig& rig )
{
    std::printf( "moving objects in the reverb scene\n" );
    Reflections refl;
    std::string error;
    if ( !refl.Init( rig.engine.Context(), rig.engine.Hrtf(), rig.rate, 256, error, false ) )
    {
        Check( false, "reflections start: " + error );
        return;
    }
    ReflectionSettings s;
    s.rays = 4096;
    s.bounces = 64;
    s.duration = 2.0f;
    refl.SetSettings( s );
    AcousticMaterial m;
    m.name = "room";
    for ( int b = 0; b < 3; b++ ) { m.absorption[ b ] = 0.1f; m.transmission[ b ] = 0.0f; }
    m.scattering = 0.5f;

    // The room as a triangle soup.
    const auto room = BoxRoom( 10, 8, 4 );
    std::vector<std::vector<Vec3>> hulls( 1 );
    for ( const auto& t : room->mesh.triangles )
        for ( int k = 0; k < 3; k++ ) hulls[ 0 ].push_back( room->mesh.vertices[ size_t( t[ size_t( k ) ] ) ] );

    // Yaw 90 turns local +X into +Y: the room covers x -315..0, y 0..394 (units) around the
    // origin it is placed at. The listener stands inside that.
    const Vec3 at{ 5000, 5000, 0 };
    const geo::Transform placed = geo::Transform::FromAngles( at, { 0, 90, 0 } );
    ListenerState l;
    l.position = { at.x - 140, at.y + 200, 70 };
    refl.SetHullObject( 1, hulls, 0, placed );

    auto empty = std::make_shared<geo::World>();
    empty->mins = { -20000, -20000, -20000 };
    empty->maxs = { 20000, 20000, 20000 };
    float rt[ 3 ];
    auto tail = [ & ]() -> float
    {
        float win[ 6 ] = {};
        refl.RequestImpulse();
        std::vector<float> silence( 256, 0.0f ), outL( 256 ), outR( 256 );
        for ( int b = 0; b < int( 3.1 * rig.rate / 256 ) && !refl.ImpulseResult( win ); b++ ) { refl.BeginBlock(); refl.Process( silence.data(), nullptr, nullptr, outL.data(), outR.data(), l ); }
        return win[ 3 ];   // 0.5-1 s
    };
    const bool ok1 = refl.SimulateNow( empty, { m }, l, rt, error );
    const float inside = tail();
    Check( ok1 && refl.ObjectCount() == 1 && rt[ 1 ] > 0.8f, Fmt( "inside a turned, moved room object: RT60 %.2f s (Sabine 1.69 s)", rt[ 1 ] ) );

    refl.MoveObject( 1, geo::Transform::FromAngles( { -9000, -9000, 0 }, { 0, 90, 0 } ) );
    const bool ok2 = refl.SimulateNow( nullptr, { m }, l, rt, error );   // same scene: the transform update path
    const float outside = tail();
    Check( ok2 && inside - outside > 30.0f, Fmt( "moved away, the reverb is gone (%.0f dB less at 0.5-1 s)", inside - outside ) );

    refl.RemoveObject( 1 );
    refl.SimulateNow( nullptr, { m }, l, rt, error );
    Check( refl.ObjectCount() == 0, "removed objects leave the scene" );
    refl.Shutdown();
}

// A closed box with outward-facing sides (a wall slab), lo/hi in metres.
static void AddSlab( geo::TriangleMesh& mesh, Vec3 lo, Vec3 hi )
{
    const float s = 1.0f / kMetresPerUnit;
    const float x0 = lo.x * s, y0 = lo.y * s, z0 = lo.z * s, x1 = hi.x * s, y1 = hi.y * s, z1 = hi.z * s;
    const std::vector<std::vector<Vec3>> quads = {
        { { x0, y0, z0 }, { x0, y1, z0 }, { x1, y1, z0 }, { x1, y0, z0 } },   // bottom, facing down
        { { x0, y0, z1 }, { x1, y0, z1 }, { x1, y1, z1 }, { x0, y1, z1 } },   // top, facing up
        { { x0, y0, z0 }, { x0, y0, z1 }, { x0, y1, z1 }, { x0, y1, z0 } },   // x0, facing -x
        { { x1, y0, z0 }, { x1, y1, z0 }, { x1, y1, z1 }, { x1, y0, z1 } },   // x1, facing +x
        { { x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 } },   // y0, facing -y
        { { x0, y1, z0 }, { x0, y1, z1 }, { x1, y1, z1 }, { x1, y1, z0 } },   // y1, facing +y
    };
    for ( const auto& q : quads ) mesh.AddPolygon( q, 0 );
}

// Two rooms side by side (x 0..10 m and 10.2..20.2 m, 10 m deep, 4 m high), joined by a
// 3 m doorway at the far end of the wall between them (y 7..10 m).
static void TestPathing( Rig& rig )
{
    std::printf( "sound around corners (pathing)\n" );
    Reflections refl;
    std::string error;
    if ( !refl.Init( rig.engine.Context(), rig.engine.Hrtf(), rig.rate, 256, error, false, 4 ) )
    {
        Check( false, "reflections start: " + error );
        return;
    }
    auto world = BoxRoom( 20.2f, 10, 4 );
    if ( std::getenv( "PBS_NO_CEILING" ) )
    {
        // Debug: drop the ceiling (the second quad: triangles 2 and 3).
        world->mesh.triangles.erase( world->mesh.triangles.begin() + 2, world->mesh.triangles.begin() + 4 );
        world->mesh.surfaces.erase( world->mesh.surfaces.begin() + 2, world->mesh.surfaces.begin() + 4 );
    }
    AddSlab( world->mesh, { 10.0f, 0.0f, 0.0f }, { 10.2f, 7.0f, 4.0f } );
    AcousticMaterial m;
    m.name = "room";
    for ( int b = 0; b < 3; b++ ) { m.absorption[ b ] = 0.3f; m.transmission[ b ] = 0.0f; }

    PathingSettings ps;
    ps.enabled = true;
    ps.spacing = 1.0f;
    ps.height = 1.5f;
    ps.visRange = 30.0f;
    ps.pathRange = 60.0f;
    refl.SetPathingSettings( ps );
    refl.SetDistanceSettings( DistanceSettings{} );

    const float s = 1.0f / kMetresPerUnit;
    ListenerState l;
    l.position = { 5 * s, 3 * s, 1.6f * s };
    const Vec3 source{ 15 * s, 3 * s, 1.6f * s };
    float rt[ 3 ];
    refl.SimulateNow( world, { m }, l, rt, error );
    refl.SetListener( l );
    const auto t0 = std::chrono::steady_clock::now();
    const bool baked = refl.BakeNow( error );
    const double bakeMs = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
    const BakeStatus st = refl.GetBakeStatus();
    Check( baked && st.probes > 50, Fmt( "probes placed and paths baked (%.0f probes, %.0f ms)", st.probes, bakeMs ) + ( baked ? "" : ": " + error ) );
    if ( !baked ) return;

    refl.SetListener( l );
    refl.SetPathSource( 0, 1, source, 75 );
    refl.RunPathingNow();
    PathResult r;
    const bool got = refl.PathResultFor( 0, 1, r );
    Check( got && r.sh[ 0 ] > 0.0f, Fmt( "a sound in the other room has a path to the listener (W %.3f)", got ? r.sh[ 0 ] : -1.0f ) );

    // Arrival direction from the first-order sound field. ACN channels W, Y, Z, X are in the
    // Ambisonics axes (X front, Y left, Z up of the world), which are Source's axes as well.
    Vec3 dir{ r.sh[ 3 ], r.sh[ 1 ], r.sh[ 2 ] };
    const float len = std::sqrt( Dot( dir, dir ) );
    if ( len > 0 ) dir = dir * ( 1.0f / len );
    Vec3 toDoor = Vec3{ 10.1f * s, 8.5f * s, 1.6f * s } - l.position;
    toDoor = toDoor * ( 1.0f / std::sqrt( Dot( toDoor, toDoor ) ) );
    Vec3 toSource = source - l.position;
    toSource = toSource * ( 1.0f / std::sqrt( Dot( toSource, toSource ) ) );
    Check( Dot( dir, toDoor ) > 0.8f, Fmt( "it arrives from the doorway (direction %.2f %.2f, towards the door %.2f, straight at the source %.2f)",
                                             dir.x, dir.y, Dot( dir, toDoor ), Dot( dir, toSource ) ) );

    // Loudness: our distance model over the path's length (about 14.9 m via the doorway).
    const float pathMetres = 2.0f * std::sqrt( 5.1f * 5.1f + 5.5f * 5.5f );
    const float expect = DistanceGain( pathMetres, 75, DistanceSettings{} );
    const float straight = DistanceGain( 10.0f, 75, DistanceSettings{} );
    std::printf( "    path W %.4f, eq %.2f %.2f %.2f; model gain at %.1f m path %.4f, at 10 m straight %.4f\n", r.sh[ 0 ], r.eq[ 0 ], r.eq[ 1 ], r.eq[ 2 ], pathMetres, expect, straight );
    Check( r.eq[ 0 ] >= r.eq[ 2 ] && r.eq[ 2 ] > 0.0f, "bending around the door edge takes away highs, not lows" );
    const float pathGain = r.sh[ 0 ] / 0.28209479f;   // W = gain * Y00
    Check( std::fabs( pathGain - expect ) / expect < 0.3f, Fmt( "its loudness follows PBS's distance model over the path's length (%.3f, model %.3f)", pathGain, expect ) );

    // A source the listener can see: the path is the straight line.
    refl.SetPathSource( 1, 1, Vec3{ 5 * s, 8 * s, 1.6f * s }, 75 );
    refl.RunPathingNow();
    PathResult direct;
    const bool gotDirect = refl.PathResultFor( 1, 1, direct );
    Check( gotDirect && direct.sh[ 0 ] > r.sh[ 0 ], Fmt( "a sound in the same room, 5 m away, comes through louder than the one around the corner (W %.3f vs %.3f)", direct.sh[ 0 ], r.sh[ 0 ] ) );

    // The cache: a second bake of the same world loads instead of baking.
    refl.Shutdown();
    wchar_t tempDir[ MAX_PATH ];
    GetTempPathW( MAX_PATH, tempDir );
    const std::wstring cachePath = std::wstring( tempDir ) + L"pbs_pathing_test_" + std::to_wstring( GetCurrentProcessId() );   // prefix: + _<tile>.dat (per process: another run at once)
    auto deleteTiles = [ & ]()
    {
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileW( ( cachePath + L"_*.dat" ).c_str(), &fd );
        if ( f == INVALID_HANDLE_VALUE ) return;
        do { DeleteFileW( ( std::wstring( tempDir ) + fd.cFileName ).c_str() ); } while ( FindNextFileW( f, &fd ) );
        FindClose( f );
    };
    deleteTiles();
    double firstMs = 0, secondMs = 0;
    bool firstFromCache = true, secondFromCache = false;
    for ( int pass = 0; pass < 2; pass++ )
    {
        Reflections r2;
        r2.Init( rig.engine.Context(), rig.engine.Hrtf(), rig.rate, 256, error, false, 4 );
        r2.SetPathingSettings( ps );
        r2.SetCache( cachePath, 0 );
        r2.SetListener( l );
        r2.SimulateNow( world, { m }, l, rt, error );
        const auto b0 = std::chrono::steady_clock::now();
        r2.BakeNow( error );
        const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - b0 ).count();
        const BakeStatus bs = r2.GetBakeStatus();
        if ( pass == 0 ) { firstMs = ms; firstFromCache = bs.fromCache; }
        else { secondMs = ms; secondFromCache = bs.fromCache; }
        r2.Shutdown();
    }
    Check( !firstFromCache && secondFromCache, Fmt( "the second time the bake comes from the cache (%.0f ms, first bake %.0f ms)", secondMs, firstMs ) );
    deleteTiles();
}

static void TestReverbInEngine( Rig& rig, SoundId click )
{
    std::printf( "reverb in the engine\n" );
    Reflections* refl = rig.engine.GetReflections();
    if ( !refl ) { Check( false, "the engine has reflections" ); return; }
    rig.Settings( []( EngineSettings& s ) { s.hrtf = true; s.airAbsorption = true; } );
    ListenerState l;
    l.position = { 200, 160, 70 };
    rig.engine.SetListener( l );
    AcousticMaterial m;
    m.name = "room";
    for ( int b = 0; b < 3; b++ ) { m.absorption[ b ] = 0.1f; m.transmission[ b ] = 0.0f; }
    m.scattering = 0.5f;
    refl->SetWorld( BoxRoom( 10, 8, 4 ), { m } );
    for ( int i = 0; i < 300 && !refl->Active(); i++ ) std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
    Check( refl->Active(), "the reverb runs once the room is loaded" );
    rig.engine.SetListener( l );   // the game thread collects the results once a frame

    PlayParams p; p.sound = click; p.position = { 260, 160, 70 };
    rig.engine.Play( p );
    const auto out = rig.Render( 1.5f );
    const size_t f50 = size_t( rig.rate ) / 20;
    const double early = Rms( std::vector<float>( out.begin(), out.begin() + f50 * 2 ), 0 );
    const double tail = Rms( std::vector<float>( out.begin() + size_t( rig.rate ) * 2 * 3 / 10, out.begin() + size_t( rig.rate ) * 2 * 6 / 10 ), 0 );
    Check( tail > 1e-5, Fmt( "a click in a hard room rings on: level 0.3-0.6 s after it is %.1f dB below the click", Db( early ) - Db( tail ) ) );
    Check( PeakAbs( out ) < 1.0, "and the output stays under full scale" );
    refl->ClearWorld();
    rig.Render( 0.2f );
    const auto after = rig.Render( 0.5f );
    Check( PeakAbs( after ) < 1e-6, "with the room cleared the reverb stops" );
}

// A dead room (x 0..8 m) next to a hard hall (x 8.2..38.2 m), 12 m deep and 10 m high, joined
// by a 3 m doorway at the far end of the wall between them (y 9..12 m). Surface 0 is the hall,
// surface 1 the dead room's lining.
static std::shared_ptr<geo::World> HallAndDeadRoom()
{
    const float s = 1.0f / kMetresPerUnit;
    auto w = std::make_shared<geo::World>();
    w->surfaces = { "hall", "dead" };
    w->surfaceMaterial = { 0, 1 };
    auto quad = [ & ]( Vec3 a, Vec3 b, Vec3 c, Vec3 d, int surface ) { w->mesh.AddPolygon( { a * s, b * s, c * s, d * s }, surface ); };
    const float L = 38.2f, W = 12.0f, H = 10.0f, e = 0.02f, x0 = 8.0f, x1 = 8.2f, door = 9.0f;
    // The whole box, hard.
    quad( { 0, 0, 0 }, { L, 0, 0 }, { L, W, 0 }, { 0, W, 0 }, 0 );
    quad( { 0, 0, H }, { 0, W, H }, { L, W, H }, { L, 0, H }, 0 );
    quad( { 0, 0, 0 }, { 0, W, 0 }, { 0, W, H }, { 0, 0, H }, 0 );
    quad( { L, 0, 0 }, { L, 0, H }, { L, W, H }, { L, W, 0 }, 0 );
    quad( { 0, 0, 0 }, { 0, 0, H }, { L, 0, H }, { L, 0, 0 }, 0 );
    quad( { 0, W, 0 }, { L, W, 0 }, { L, W, H }, { 0, W, H }, 0 );
    // The wall between, with the doorway beside it: dead on the room's side.
    quad( { x0, 0, 0 }, { x0, 0, H }, { x0, door, H }, { x0, door, 0 }, 1 );
    quad( { x1, 0, 0 }, { x1, door, 0 }, { x1, door, H }, { x1, 0, H }, 0 );
    quad( { x0, door, 0 }, { x0, door, H }, { x1, door, H }, { x1, door, 0 }, 0 );
    // The dead room's lining, just inside the box.
    quad( { 0, 0, e }, { x0, 0, e }, { x0, W, e }, { 0, W, e }, 1 );
    quad( { 0, 0, H - e }, { 0, W, H - e }, { x0, W, H - e }, { x0, 0, H - e }, 1 );
    quad( { e, 0, 0 }, { e, W, 0 }, { e, W, H }, { e, 0, H }, 1 );
    quad( { 0, e, 0 }, { 0, e, H }, { x0, e, H }, { x0, e, 0 }, 1 );
    quad( { 0, W - e, 0 }, { x0, W - e, 0 }, { x0, W - e, H }, { 0, W - e, H }, 1 );
    w->mins = { 0, 0, 0 };
    w->maxs = { L * s, W * s, H * s };
    return w;
}

// Energy of a stereo signal in [from, to) seconds, in dB.
static double WindowDb( const std::vector<float>& stereo, int rate, double from, double to )
{
    double e = 0.0;
    const size_t a = size_t( from * rate ) * 2, b = std::min( stereo.size(), size_t( to * rate ) * 2 );
    for ( size_t i = a; i < b; i++ ) e += double( stereo[ i ] ) * stereo[ i ];
    return 10.0 * std::log10( std::max( 1e-20, e ) );
}

static void TestReverbSpots( Rig& rig, SoundId noise, SoundId click )
{
    std::printf( "reverb spots (experimental)\n" );
    const float s = 1.0f / kMetresPerUnit;
    AcousticMaterial hall, dead;
    hall.name = "hall";
    dead.name = "dead";
    for ( int b = 0; b < 3; b++ )
    {
        hall.absorption[ b ] = 0.08f; hall.transmission[ b ] = 0.0f;
        dead.absorption[ b ] = 0.6f; dead.transmission[ b ] = 0.0f;
    }
    hall.scattering = dead.scattering = 0.5f;
    const std::vector<AcousticMaterial> materials{ hall, dead };
    auto world = HallAndDeadRoom();
    ListenerState l;
    l.position = { 4 * s, 4 * s, 1.7f * s };
    const Vec3 shot{ 25 * s, 6 * s, 1.7f * s };

    // 1. The spots themselves, on the calling thread.
    {
        Reflections refl;
        std::string error;
        if ( !refl.Init( rig.engine.Context(), rig.engine.Hrtf(), rig.rate, 256, error, false, 4 ) )
        {
            Check( false, "reflections start: " + error );
            return;
        }
        ReflectionSettings rs;
        rs.perSource = true;
        refl.SetSettings( rs );
        refl.SetPathSource( 0, 1, shot, 140 );                              // a shot in the hall
        refl.SetPathSource( 1, 1, Vec3{ 32 * s, 2 * s, 1.7f * s }, 75 );   // a quiet sound elsewhere in it
        refl.SetPathSource( 2, 1, Vec3{ 6 * s, 6 * s, 1.7f * s }, 140 );   // a shot next to the listener
        float rt[ 3 ];
        refl.SimulateNow( world, materials, l, rt, error );
        refl.BeginBlock();
        const double withSpotMs = refl.Stats().lastSimMs;
        Check( refl.Stats().spots == 1, Fmt( "one spot: for the shot in the hall, not the quiet sound or the shot next to you (%.0f)", double( refl.Stats().spots ) ) );
        Check( refl.SpotFor( shot + Vec3{ 60, 0, 0 } ) >= 0, "a sound starting near the shot uses the spot" );
        Check( refl.SpotFor( Vec3{ 32 * s, 2 * s, 1.7f * s } ) < 0 && refl.SpotFor( l.position ) < 0, "sounds elsewhere use the shared reverb" );

        // The same click through the spot and through the shared reverb.
        const int blocks = int( 2.2 * rig.rate / 256 );
        auto respond = [ & ]( bool viaSpot, const ListenerState& at )
        {
            std::vector<float> zero( 256, 0.0f ), clickBlock( 256, 0.0f ), left( 256 ), right( 256 ), out;
            clickBlock[ 0 ] = 1.0f;
            for ( int b = 0; b < int( 3.5 * rig.rate / 256 ); b++ )   // let earlier tails ring out
            {
                const float* none[ Reflections::kSpots ] = { zero.data(), zero.data() };
                refl.BeginBlock();
                refl.Process( zero.data(), none, nullptr, left.data(), right.data(), at );
            }
            for ( int b = 0; b < blocks; b++ )
            {
                std::fill( left.begin(), left.end(), 0.0f );
                std::fill( right.begin(), right.end(), 0.0f );
                const float* spots[ Reflections::kSpots ] = { zero.data(), zero.data() };
                if ( viaSpot && b == 0 ) spots[ 0 ] = clickBlock.data();
                refl.BeginBlock();
                refl.Process( !viaSpot && b == 0 ? clickBlock.data() : zero.data(), spots, nullptr, left.data(), right.data(), at );
                for ( int i = 0; i < 256; i++ ) { out.push_back( left[ i ] ); out.push_back( right[ i ] ); }
            }
            return out;
        };
        const auto viaSpot = respond( true, l ), shared = respond( false, l );
        const double spotLate = WindowDb( viaSpot, rig.rate, 0.3, 1.0 ), sharedLate = WindowDb( shared, rig.rate, 0.3, 1.0 );
        std::printf( "    listener in the dead room: spot %.1f / %.1f / %.1f dB, shared %.1f / %.1f / %.1f dB (0-50 ms, 50-300 ms, 0.3-1 s)\n",
                     WindowDb( viaSpot, rig.rate, 0, 0.05 ), WindowDb( viaSpot, rig.rate, 0.05, 0.3 ), spotLate,
                     WindowDb( shared, rig.rate, 0, 0.05 ), WindowDb( shared, rig.rate, 0.05, 0.3 ), sharedLate );
        Check( spotLate > sharedLate + 6.0, Fmt( "from the dead room, a shot in the hall rings on with the hall: %.1f dB more late reverb than the dead room's own", spotLate - sharedLate ) );

        // In the hall with the shot, the spot and the shared reverb describe the same room.
        ListenerState inHall = l;
        inHall.position = { 14 * s, 4 * s, 1.7f * s };
        refl.SimulateNow( nullptr, materials, inHall, rt, error );
        refl.BeginBlock();
        const auto spotHall = respond( true, inHall ), sharedHall = respond( false, inHall );
        const double a = WindowDb( spotHall, rig.rate, 0.3, 1.0 ), b2 = WindowDb( sharedHall, rig.rate, 0.3, 1.0 );
        std::printf( "    listener in the hall: spot %.1f / %.1f / %.1f dB, shared %.1f / %.1f / %.1f dB\n",
                     WindowDb( spotHall, rig.rate, 0, 0.05 ), WindowDb( spotHall, rig.rate, 0.05, 0.3 ), a,
                     WindowDb( sharedHall, rig.rate, 0, 0.05 ), WindowDb( sharedHall, rig.rate, 0.05, 0.3 ), b2 );
        Check( std::fabs( a - b2 ) < 6.0, Fmt( "in the same hall the spot's late reverb matches the shared one within 6 dB (%.1f dB apart): no jump between them", a - b2 ) );

        if ( std::getenv( "PBS_SPOTS_DEBUG" ) )
        {
            const float spotsAt[][ 2 ] = { { 4, 4 }, { 4, 10.5f }, { 7, 10.5f }, { 9, 10.5f }, { 9, 4 }, { 14, 4 } };
            for ( const auto& at : spotsAt )
            {
                ListenerState d = l;
                d.position = { at[ 0 ] * s, at[ 1 ] * s, 1.7f * s };
                refl.SimulateNow( nullptr, materials, d, rt, error );
                refl.BeginBlock();
                const auto v = respond( true, d ), sh = respond( false, d );
                std::printf( "    debug listener at %.1f %.1f: spot %.1f / %.1f / %.1f, shared %.1f / %.1f / %.1f\n", at[ 0 ], at[ 1 ],
                             WindowDb( v, rig.rate, 0, 0.05 ), WindowDb( v, rig.rate, 0.05, 0.3 ), WindowDb( v, rig.rate, 0.3, 1.0 ),
                             WindowDb( sh, rig.rate, 0, 0.05 ), WindowDb( sh, rig.rate, 0.05, 0.3 ), WindowDb( sh, rig.rate, 0.3, 1.0 ) );
            }
        }

        rs.perSource = false;
        refl.SetSettings( rs );
        refl.SimulateNow( nullptr, materials, l, rt, error );
        refl.BeginBlock();
        Check( refl.Stats().spots == 0 && refl.SpotFor( shot ) < 0 && !refl.SpotLive( 0 ), "switched off, the spots end" );
        std::printf( "    simulation with the spot %.1f ms, without %.1f ms\n", withSpotMs, refl.Stats().lastSimMs );
    }

    // 2. In the engine: a loud sound in the hall makes a spot; a click there then rings with the hall.
    Reflections* refl = rig.engine.GetReflections();
    if ( !refl ) { Check( false, "the engine has reflections" ); return; }
    rig.Settings( []( EngineSettings& es ) { es.hrtf = true; es.airAbsorption = true; } );
    rig.engine.SetListener( l );
    refl->SetWorld( world, materials );
    for ( int i = 0; i < 300 && !refl->Active(); i++ ) std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
    auto run = [ & ]( float seconds )
    {
        std::vector<float> out;
        for ( int i = 0; i < int( seconds / 0.02f ); i++ )
        {
            const auto part = rig.Render( 0.02f );
            out.insert( out.end(), part.begin(), part.end() );
            rig.engine.SetListener( l );   // the game thread collects the results once a frame
            std::this_thread::sleep_for( std::chrono::milliseconds( 5 ) );
        }
        return out;
    };
    auto clickLate = [ & ]()
    {
        PlayParams c;
        c.sound = click;
        c.position = shot;
        c.level = 140;
        rig.engine.Play( c );
        const auto out = run( 1.2f );
        std::printf( "    engine click: %.1f / %.1f / %.1f dB (0-50 ms, 50-300 ms, 0.3-1 s)\n", WindowDb( out, rig.rate, 0, 0.05 ), WindowDb( out, rig.rate, 0.05, 0.3 ), WindowDb( out, rig.rate, 0.3, 1.0 ) );
        return WindowDb( out, rig.rate, 0.3, 1.0 );
    };
    ReflectionSettings rs;
    rs.perSource = true;
    refl->SetSettings( rs );
    PlayParams loud;
    loud.sound = noise;
    loud.position = shot;
    loud.level = 140;
    loud.loop = true;
    const VoiceHandle h = rig.engine.Play( loud );
    run( 0.8f );
    rig.engine.Stop( h, 0.0f );
    run( 2.6f );   // the noise's reverb rings out (the spot stays for 4 s)
    const int spots = refl->Stats().spots;
    Check( spots == 1, Fmt( "a loud sound in the hall made a spot (%.0f)", double( spots ) ) );
    const double on = clickLate();
    rs.perSource = false;
    refl->SetSettings( rs );
    run( 0.6f );
    run( 3.0f );   // the spot's tail rings out
    const double off = clickLate();
    std::printf( "    click in the hall heard from the dead room, 0.3-1 s: %.1f dB with spots, %.1f dB without\n", on, off );
    Check( on > off + 6.0, Fmt( "in the engine, the click rings with the hall's reverb (%.1f dB more late energy)", on - off ) );
    refl->ClearWorld();
    run( 0.3f );
}

// A pool: water from z -400 to 0 over x/y -2000..2000, nothing else.
static std::shared_ptr<geo::World> PoolWorld()
{
    auto w = std::make_shared<geo::World>();
    w->surfaces = { "water" };
    w->surfaceMaterial = { 0 };
    geo::ConvexSolid water = Box( { -2000, -2000, -400 }, { 2000, 2000, 0 } );
    water.surface = 0;
    water.kind = geo::SolidKind::Water;
    w->solids.push_back( water );
    w->solidBvh.Build( { water.mins }, { water.maxs } );
    w->mins = { -10000, -10000, -10000 };
    w->maxs = { 10000, 10000, 10000 };
    return w;
}

static void TestWaterCabinRinging( Rig& rig, SoundId noise )
{
    std::printf( "water, closed vehicles and ear ringing\n" );
    rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; } );
    rig.engine.GetOcclusion()->SetWorld( PoolWorld(), { AcousticMaterial{} } );
    auto level = [ & ]( Vec3 listenerAt, Vec3 source, std::function<void( EngineSettings& )> settings = nullptr )
    {
        if ( settings ) rig.Settings( [ & ]( EngineSettings& s ) { s.airAbsorption = false; settings( s ); } );
        ListenerState l;
        l.position = listenerAt;
        rig.engine.SetListener( l );
        PlayParams p; p.sound = noise; p.position = source; p.loop = true; p.level = 75;
        VoiceHandle h = rig.engine.Play( p );
        rig.Render( 0.2f );
        const auto out = rig.Render( 0.6f );
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.05f );
        return Db( Rms( out, 0 ) ) / 2 + Db( Rms( out, 1 ) ) / 2;
    };
    const Vec3 air{ 0, 0, 200 }, airSource{ 300, 0, 200 }, wet{ 0, 0, -200 }, wetSource{ 300, 0, -200 };
    const double airAir = level( air, airSource ), airWet = level( air, wetSource ), wetWet = level( wet, wetSource ), wetAir = level( wet, airSource );
    const bool listenerFlag = rig.engine.Stats().listenerInWater;
    Check( airAir - airWet > 15.0, Fmt( "a sound under water heard from the air is %.1f dB quieter", airAir - airWet ) );
    Check( wetWet - wetAir > 8.0 && listenerFlag, Fmt( "under water, a sound in the air is %.1f dB quieter than one in the water", wetWet - wetAir ) );
    Check( airAir - wetWet > 10.0, Fmt( "and with your head under water a sound in the water is dull too (%.1f dB)", airAir - wetWet ) );

    const double open = level( air, airSource, []( EngineSettings& ) {} );
    const double cabin = level( air, airSource, []( EngineSettings& s ) { s.cabinMuffle = 1.0f; } );
    const double inside = level( air, air + Vec3{ 60, 0, 0 }, []( EngineSettings& s ) { s.cabinMuffle = 1.0f; } );
    const double insideOpen = level( air, air + Vec3{ 60, 0, 0 }, []( EngineSettings& ) {} );
    Check( open - cabin > 10.0 && std::fabs( inside - insideOpen ) < 0.5, Fmt( "in a closed vehicle, a sound outside is %.1f dB quieter; one inside the vehicle stays (%.1f dB)", open - cabin, inside - insideOpen ) );
    rig.engine.GetOcclusion()->ClearWorld();

    // Ear ringing (PBS 2 deafness through the older call: a full blast is 4 s of silence and 15 s
    // back): the bang first, then near-silence under a tone, then a slow return.
    rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; s.ringToneLevel = 0.0f; } );   // tone checked on its own below
    ListenerState l;
    rig.engine.SetListener( l );
    PlayParams p; p.sound = noise; p.position = { 300, 0, 0 }; p.loop = true; p.level = 75;
    VoiceHandle h = rig.engine.Play( p );
    rig.Render( 0.2f );
    const auto before = rig.Render( 0.3f );
    rig.engine.EarRing( 1.0f );
    const auto bang = rig.Render( 0.15f );
    rig.Render( 0.45f );
    const auto silent = rig.Render( 0.5f );   // 0.6 - 1.1 s
    const float ringing = rig.engine.Stats().ring;
    rig.Render( 9.0f );
    const auto returning = rig.Render( 0.5f );   // 10.1 - 10.6 s: 6 s into the return
    rig.Render( 9.0f );
    const auto after = rig.Render( 0.3f );   // 19.6 s: back
    rig.engine.Stop( h, 0.0f );
    const double b0 = Db( Rms( before, 0 ) );
    Check( std::fabs( Db( Rms( bang, 0 ) ) - b0 ) < 1.0, Fmt( "the bang itself is heard first, untouched (%.1f dB in the first 0.15 s)", Db( Rms( bang, 0 ) ) - b0 ) );
    Check( b0 - Db( Rms( silent, 0 ) ) > 20.0 && ringing > 0.9f, Fmt( "then everything drops very quiet (%.1f dB down)", b0 - Db( Rms( silent, 0 ) ) ) );
    const double back = b0 - Db( Rms( returning, 0 ) );
    Check( back > 2.0 && back < b0 - Db( Rms( silent, 0 ) ) - 10.0, Fmt( "and comes back gradually (%.1f dB down after 10 s)", back ) );
    Check( std::fabs( Db( Rms( after, 0 ) ) - b0 ) < 1.0, Fmt( "after 19.6 s it has passed (%.1f dB)", Db( Rms( after, 0 ) ) - b0 ) );
    rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; } );
    rig.engine.EarRing( 1.0f );
    rig.Render( 0.5f );
    const auto toneOnly = rig.Render( 0.3f );
    const double tonePeak = PeakAbs( toneOnly );
    Check( tonePeak > 0.01 && tonePeak <= 0.1265, Fmt( "the tone alone peaks at %.3f, under the -18 dBFS cap (0.126)", tonePeak ) );
    rig.Render( 20.0f );
}

// Round 8 real-life effects: the blast thump, the ground effect, wind, a blast's deafness (no
// tone) and people in the way.
static void TestRealLifeEffects( Rig& rig, SoundId noise )
{
    std::printf( "blast thump, ground effect, wind, deafness, bodies\n" );
    const int r = rig.rate;

    // The thump: all low end, under full scale.
    {
        const SoundData d = MakeBlastThump( r );
        std::vector<float> stereo( d.samples.size() * 2 );
        for ( size_t i = 0; i < d.samples.size(); i++ ) stereo[ i * 2 ] = stereo[ i * 2 + 1 ] = d.samples[ i ];
        const double hz = ZeroCrossingHz( stereo, 0, r, size_t( r * 0.03 ) );
        double peak = 0; for ( float x : d.samples ) peak = std::max( peak, double( std::fabs( x ) ) );
        Check( hz > 25.0 && hz < 120.0 && peak <= 0.91 && d.frames > r / 2, Fmt( "the blast thump is low (%.0f Hz), %.2f s long, peak %.2f", hz, double( d.frames ) / r, peak ) );
    }

    auto play = [ & ]( SoundId id, Vec3 at, std::function<void( PlayParams& )> edit = nullptr )
    {
        PlayParams p; p.sound = id; p.position = at; p.loop = true; p.level = 75;
        if ( edit ) edit( p );
        const VoiceHandle h = rig.engine.Play( p );
        rig.Render( 0.3f );
        const auto out = rig.Render( 0.5f );
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.05f );
        return Db( Rms( out, 0 ) ) / 2 + Db( Rms( out, 1 ) ) / 2;
    };
    rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; } );
    ListenerState l;
    rig.engine.SetListener( l );

    // Ground effect: a dip around 500 Hz, the highs left alone.
    {
        const SoundId mid = rig.Load( "sine500", MakeWav( Sine( r * 2, r, 500.0f, 0.5f ), 1, r, 16, 1 ) );
        const SoundId high = rig.Load( "sine4k", MakeWav( Sine( r * 2, r, 4000.0f, 0.5f ), 1, r, 16, 1 ) );
        const Vec3 at{ 400, 0, 0 };
        auto dip = []( PlayParams& p ) { p.groundDipDb = -10.0f; };
        const double midDrop = play( mid, at ) - play( mid, at, dip );
        const double highDrop = play( high, at ) - play( high, at, dip );
        Check( midDrop > 8.0 && midDrop < 11.0 && std::fabs( highDrop ) < 1.5, Fmt( "ground effect: 500 Hz %.1f dB down, 4 kHz %.1f dB", midDrop, highDrop ) );
    }

    // Wind: nothing when still, a rush when fast, louder the faster.
    {
        rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; s.wind = 0.0f; } );
        const auto none = rig.Render( 0.5f );
        rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; s.wind = 0.3f; } );
        rig.Render( 0.3f );
        const auto slow = rig.Render( 0.5f );
        rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; s.wind = 1.0f; } );
        rig.Render( 0.3f );
        const auto fast = rig.Render( 0.5f );
        const double fastDb = Db( Rms( fast, 0 ) ), slowDb = Db( Rms( slow, 0 ) );
        const double lr = Db( Rms( fast, 0 ) ) - Db( Rms( fast, 1 ) );
        Check( PeakAbs( none ) < 1e-6 && fastDb > -40.0 && fastDb < -6.0 && fastDb - slowDb > 6.0 && std::fabs( lr ) < 2.0,
            Fmt( "wind: silent when still, %.1f dB slow, %.1f dB fast (ears %.1f dB apart)", slowDb, fastDb, lr ) );
        rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; } );
        rig.Render( 0.1f );
    }

    // A blast's deafness: everything quiet for a moment, but no tone.
    {
        PlayParams p; p.sound = noise; p.position = { 300, 0, 0 }; p.loop = true; p.level = 75;
        const VoiceHandle h = rig.engine.Play( p );
        rig.Render( 0.3f );
        const auto before = rig.Render( 0.3f );
        rig.engine.EarRing( 0.6f, 0.0f );
        rig.Render( 0.6f );
        const auto deaf = rig.Render( 0.4f );
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.2f );
        const auto quiet = rig.Render( 0.3f );   // still deaf, nothing playing: no tone
        const double down = Db( Rms( before, 0 ) ) - Db( Rms( deaf, 0 ) );
        Check( down > 10.0 && PeakAbs( quiet ) < 1e-4, Fmt( "a blast's deafness: %.1f dB down, and no tone (peak %.6f)", down, PeakAbs( quiet ) ) );
        rig.Render( 15.0f );
    }

    // People in the way take a little treble; beside the line they don't.
    {
        const Vec3 at{ 400, 0, 0 };
        rig.Render( 0.1f );
        const double clear = play( noise, at );
        rig.engine.SetBodies( { Body{ { 200, 0, -40 }, { 200, 0, 40 }, 16.0f } } );
        const double one = play( noise, at );
        rig.engine.SetBodies( { Body{ { 200, 0, -40 }, { 200, 0, 40 }, 16.0f }, Body{ { 300, 0, -40 }, { 300, 0, 40 }, 16.0f } } );
        const double two = play( noise, at );
        rig.engine.SetBodies( { Body{ { 200, 120, -40 }, { 200, 120, 40 }, 16.0f } } );
        const double beside = play( noise, at );
        rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; s.bodyBlock = 0.0f; } );
        rig.engine.SetBodies( { Body{ { 200, 0, -40 }, { 200, 0, 40 }, 16.0f } } );
        const double off = play( noise, at );
        rig.engine.SetBodies( {} );
        rig.Settings( []( EngineSettings& s ) { s.airAbsorption = false; } );
        Check( clear - one > 1.0 && clear - one < 3.5 && two < one - 0.8 && std::fabs( clear - beside ) < 0.3 && std::fabs( clear - off ) < 0.3,
            Fmt( "people in the way: one %.1f dB, two %.1f dB, beside %.1f dB, option off %.1f dB", clear - one, clear - two, clear - beside, clear - off ) );
    }
}

// Far echo (round 8): a wall 2000 units (50.8 m) away answers after the round trip (0.296 s),
// from its side; an open world has nothing but the horizon's faint, late echo.
static void TestFarEcho( Rig& rig )
{
    std::printf( "far echo\n" );
    AcousticMaterial hard = Concrete();
    hard.absorption[ 0 ] = hard.absorption[ 1 ] = hard.absorption[ 2 ] = 0.05f;
    AcousticMaterial sky;
    sky.name = "sky";
    for ( int b = 0; b < 3; b++ ) sky.absorption[ b ] = 1.0f;
    auto wall = std::make_shared<geo::World>();
    wall->surfaces = { "concrete" };
    wall->surfaceMaterial = { 0 };
    geo::ConvexSolid w = Box( { 2000, -4000, -4000 }, { 2100, 4000, 4000 } );
    w.surface = 0;
    wall->solids.push_back( w );
    wall->solidBvh.Build( { w.mins }, { w.maxs } );
    AddSlab( wall->mesh, { 2000 * kMetresPerUnit, -4000 * kMetresPerUnit, -4000 * kMetresPerUnit }, { 2100 * kMetresPerUnit, 4000 * kMetresPerUnit, 4000 * kMetresPerUnit } );
    wall->mins = { -40000, -40000, -40000 };
    wall->maxs = { 40000, 40000, 40000 };

    const auto taps = FarEcho::Compute( *wall, { hard }, { 0, 0, 0 }, 0.0f );
    const FarTap* strongest = nullptr;
    for ( const FarTap& t : taps ) if ( !strongest || t.gain > strongest->gain ) strongest = &t;
    Check( strongest && std::fabs( strongest->delay - 0.296f ) < 0.03f && strongest->direction.x > 0.8f,
        strongest ? Fmt( "a wall 50 m away echoes after %.3f s from x %.2f (%d arrivals, the loudest %.1f dB)", strongest->delay, strongest->direction.x, int( taps.size() ), 20.0 * std::log10( strongest->gain ) ) : std::string( "a wall 50 m away echoes" ) );
    const auto open = FarEcho::Compute( geo::World{}, { hard }, { 0, 0, 0 }, 0.0f );
    const auto horizon = FarEcho::Compute( geo::World{}, { hard }, { 0, 0, 0 }, 1.0f );
    double horizonEnergy = 0.0; float first = 99.0f;
    for ( const FarTap& t : horizon ) { horizonEnergy += double( t.gain ) * t.gain; first = std::min( first, t.delay ); }
    Check( open.empty() && horizon.size() > 10 && first > 0.8f && 10.0 * std::log10( horizonEnergy ) < -20.0,
        Fmt( "open ground: no echo, or with the horizon a faint one (%.1f dB) from %.2f s", 10.0 * std::log10( std::max( 1e-12, horizonEnergy ) ), first ) );

    // One arrival from the side, for a listener facing various ways.
    {
        FarEcho fe;
        fe.Init( rig.engine.Context(), rig.engine.Hrtf(), rig.rate, 256 );
        auto trial = [ & ]( Vec3 forward, Vec3 tapDir )
        {
            FarTap t; t.delay = 0.02f; t.gain = 1.0f; t.direction = tapDir; t.lowpassHz = 8000.0f;
            fe.Publish( { t } );
            std::vector<float> click( 256, 0.0f ), zero( 256, 0.0f ), l( 256 ), r( 256 );
            click[ 0 ] = 1.0f;   // one sample: every frequency, so the ears differ as they would
            ListenerState ls; ls.forward = forward;
            double el = 0, er = 0;
            for ( int b = -80; b < 40; b++ )   // the first 80 blocks let the previous arrival fade out
            {
                std::fill( l.begin(), l.end(), 0.0f );
                std::fill( r.begin(), r.end(), 0.0f );
                fe.Process( b == 0 ? click.data() : zero.data(), ls, l.data(), r.data() );
                if ( b < 0 ) continue;
                for ( int i = 0; i < 256; i++ ) { el += double( l[ i ] ) * l[ i ]; er += double( r[ i ] ) * r[ i ]; }
            }
            return 10.0 * std::log10( std::max( 1e-15, el ) / std::max( 1e-15, er ) );
        };
        const double a = trial( { 1, 0, 0 }, { 0, 1, 0 } ), b = trial( { 0, -1, 0 }, { 1, 0, 0 } ), c = trial( { 0, 1, 0 }, { 1, 0, 0 } ), d = trial( { 1, 0, 0 }, { 1, 0, 0 } );
        Check( a > 6.0 && b > 6.0 && c < -6.0 && std::fabs( d ) < 3.0,
            Fmt( "an echo from the side is heard from that side as you turn (left %.1f, %.1f dB; right %.1f dB; ahead %.1f dB)", a, b, c, d ) );
        fe.Shutdown();
    }

    // Through the reverb's decode: facing -y, the wall (+x) is on the left.
    Reflections refl;
    std::string error;
    if ( !refl.Init( rig.engine.Context(), rig.engine.Hrtf(), rig.rate, 256, error, false ) ) { Check( false, "reflections start: " + error ); return; }
    ReflectionSettings rs;
    rs.rays = 1024;
    rs.duration = 1.0f;
    rs.horizon = 0.0f;
    refl.SetSettings( rs );
    ListenerState l;
    l.forward = { 0.0f, -1.0f, 0.0f };
    float rt[ 3 ];
    if ( !refl.SimulateNow( wall, { hard }, l, rt, error ) ) { Check( false, "far echo scene: " + error ); refl.Shutdown(); return; }
    std::vector<float> zero( 256, 0.0f ), click( 256, 0.0f ), outL( 256 ), outR( 256 );
    click[ 0 ] = 1.0f;   // one sample: every frequency, so the ears differ as they would
    {
        // The reverb's own echo off that wall (Steam Audio, first-order Ambisonics): which ear?
        double rl = 0, rr = 0;
        for ( int b = 0; b < int( 0.6 * rig.rate / 256 ); b++ )
        {
            std::fill( outL.begin(), outL.end(), 0.0f );
            std::fill( outR.begin(), outR.end(), 0.0f );
            refl.BeginBlock();
            refl.Process( b == 0 ? click.data() : zero.data(), nullptr, zero.data(), outL.data(), outR.data(), l );
            for ( int i = 0; i < 256; i++ )
            {
                const double t = double( b * 256 + i ) / rig.rate;
                if ( t > 0.25 && t < 0.4 ) { rl += double( outL[ i ] ) * outL[ i ]; rr += double( outR[ i ] ) * outR[ i ]; }
            }
        }
        std::printf( "    reverb's own wall echo: left/right %.1f dB%c", 10.0 * std::log10( std::max( 1e-15, rl ) / std::max( 1e-15, rr ) ), 10 );
        for ( int b = 0; b < int( 3.5 * rig.rate / 256 ); b++ ) { refl.BeginBlock(); refl.Process( zero.data(), nullptr, zero.data(), outL.data(), outR.data(), l ); }   // let it die away
    }
    double before = 0, atEchoL = 0, atEchoR = 0, after = 0;
    const int blocks = int( 0.8 * rig.rate / 256 );
    for ( int b = 0; b < blocks; b++ )
    {
        std::fill( outL.begin(), outL.end(), 0.0f );
        std::fill( outR.begin(), outR.end(), 0.0f );
        refl.BeginBlock();
        refl.Process( zero.data(), nullptr, b == 0 ? click.data() : zero.data(), outL.data(), outR.data(), l );
        for ( int i = 0; i < 256; i++ )
        {
            const double t = double( b * 256 + i ) / rig.rate;
            const double e = double( outL[ i ] ) * outL[ i ] + double( outR[ i ] ) * outR[ i ];
            if ( t < 0.2 ) before += e;
            else if ( t < 0.42 ) { atEchoL += double( outL[ i ] ) * outL[ i ]; atEchoR += double( outR[ i ] ) * outR[ i ]; }
            else after += e;
        }
    }
    const double echoDb = 10.0 * std::log10( std::max( 1e-15, atEchoL + atEchoR ) );
    Check( atEchoL + atEchoR > 1e-6 && echoDb - 10.0 * std::log10( std::max( 1e-15, before ) ) > 30.0 && atEchoL > atEchoR * 2.0,
        Fmt( "rendered: the echo arrives on time (%.1f dB vs %.1f dB before) and from the left (%.1f dB louder)", echoDb, 10.0 * std::log10( std::max( 1e-15, before ) ), 10.0 * std::log10( atEchoL / std::max( 1e-15, atEchoR ) ) ) );
    refl.Shutdown();
}

// A wall at x 100..116 with a doorway at y -64..64 (2000 units tall, 8000 wide).
static std::shared_ptr<geo::World> DoorwayWorld()
{
    auto w = std::make_shared<geo::World>();
    w->surfaces = { "concrete" };
    w->surfaceMaterial = { 0 };
    geo::ConvexSolid a = Box( { 100, 64, -1000 }, { 116, 4000, 1000 } ), b = Box( { 100, -4000, -1000 }, { 116, -64, 1000 } );
    a.surface = b.surface = 0;
    w->solids = { a, b };
    w->solidBvh.Build( { a.mins, b.mins }, { a.maxs, b.maxs } );
    w->mins = { -10000, -10000, -10000 };
    w->maxs = { 10000, 10000, 10000 };
    return w;
}

static void TestBending( Rig& rig, SoundId noise )
{
    std::printf( "sound bending around corners\n" );
    Occlusion occ( 4 );
    occ.SetSettings( OcclusionSettings{} );
    occ.SetWorld( DoorwayWorld(), { Concrete() } );
    // Behind the wall, just past the doorway's edge: a short detour.
    const DirectPath r = occ.Compute( { -200, 100, 0 }, { 300, 100, 0 } );
    const double low = Db( r.bend[ 0 ] ), mid = Db( r.bend[ 1 ] ), high = Db( r.bend[ 2 ] );
    const float edge = std::sqrt( ( r.bendFrom.x - 108 ) * ( r.bendFrom.x - 108 ) + ( r.bendFrom.y - 64 ) * ( r.bendFrom.y - 64 ) );
    Check( r.occlusion < 0.2f && r.bent, "a sound behind the wall next to a doorway has a way round" );
    // Round the edge by a small turn (about 17 degrees here): at most 3 / 6 / 12 dB per 90 degrees
    // of turn (PBS 2), so no step at the shadow line; the treble still loses the most.
    Check( low >= mid && mid > high && low > -2.0 && high > -6.0 && high < -0.5, Fmt( "bending round the edge costs %.1f / %.1f / %.1f dB (low / mid / high): a small turn, a little, the treble most", low, mid, high ) );
    // Deeper behind the wall (the way turns more): more loss, the treble the most.
    const DirectPath deep = occ.Compute( { -200, 300, 0 }, { 300, 300, 0 } );
    if ( deep.bent )
        Check( Db( deep.bend[ 2 ] ) < high && Db( deep.bend[ 2 ] ) < Db( deep.bend[ 0 ] ) - 3.0,
            Fmt( "a sharper turn costs more: %.1f / %.1f / %.1f dB", Db( deep.bend[ 0 ] ), Db( deep.bend[ 1 ] ), Db( deep.bend[ 2 ] ) ) );
    Check( edge < 40.0f, Fmt( "it comes round the doorway's edge (%.0f units from it)", edge ) );
    OcclusionSettings off;
    off.bending = false;
    occ.SetSettings( off );
    Check( !occ.Compute( { -200, 100, 0 }, { 300, 100, 0 } ).bent, "with bending off, none is looked for" );

    // In the engine: louder with bending, and heard from the doorway's side.
    rig.Settings( []( EngineSettings& es ) { es.airAbsorption = false; } );
    auto measure = [ & ]( bool bending, Vec3 listenerAt, Vec3 source )
    {
        OcclusionSettings os;
        os.bending = bending;
        rig.engine.GetOcclusion()->SetSettings( os );
        rig.engine.GetOcclusion()->SetWorld( DoorwayWorld(), { Concrete() } );
        ListenerState l;
        l.position = listenerAt;
        rig.engine.SetListener( l );
        PlayParams p; p.sound = noise; p.position = source; p.loop = true; p.level = 75;
        VoiceHandle h = rig.engine.Play( p );
        for ( int i = 0; i < 20; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
        const auto out = rig.Render( 0.5f );
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.05f );
        return std::pair<double, double>( Db( Rms( out, 0 ) ), Db( Rms( out, 1 ) ) );
    };
    const auto withBend = measure( true, { -200, 100, 0 }, { 300, 100, 0 } ), without = measure( false, { -200, 100, 0 }, { 300, 100, 0 } );
    const double gain = ( withBend.first + withBend.second - without.first - without.second ) / 2;
    Check( gain > 3.0, Fmt( "in the engine the sound round the corner is %.1f dB louder than through the wall alone", gain ) );
    // The doorway off to the listener's right (facing +X, right is -Y): heard more from the right.
    const auto sideBend = measure( true, { -200, 250, 0 }, { 300, 250, 0 } ), sideWall = measure( false, { -200, 250, 0 }, { 300, 250, 0 } );
    const double lean = ( sideBend.second - sideBend.first ) - ( sideWall.second - sideWall.first );
    Check( lean > 1.0, Fmt( "and it is heard from the doorway's side (%.1f dB more to the right)", lean ) );
    // A sound that starts behind the corner is heard round it from its first moment: it waits for
    // the occlusion thread's first result instead of starting muffled (grenades, round 9 feedback).
    {
        rig.engine.GetOcclusion()->SetSettings( OcclusionSettings{} );
        rig.engine.GetOcclusion()->SetWorld( DoorwayWorld(), { Concrete() } );
        ListenerState l;
        l.position = { -200, 100, 0 };
        rig.engine.SetListener( l );
        for ( int i = 0; i < 4; i++ ) { rig.Render( 0.02f ); std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) ); }
        PlayParams p; p.sound = noise; p.position = { 300, 100, 0 }; p.loop = true; p.level = 75;
        VoiceHandle h = rig.engine.Play( p );
        std::vector<float> out;
        for ( int i = 0; i < 40; i++ )   // 0.4 s in 10 ms steps, in about real time
        {
            const auto part = rig.Render( 0.01f );
            out.insert( out.end(), part.begin(), part.end() );
            std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
        }
        rig.engine.Stop( h, 0.0f );
        rig.Render( 0.05f );
        size_t onset = 0;
        while ( onset < out.size() / 2 && std::fabs( out[ onset * 2 ] ) < 1e-6f && std::fabs( out[ onset * 2 + 1 ] ) < 1e-6f ) onset++;
        const size_t w = size_t( rig.rate / 10 );   // 100 ms
        auto energy = [ & ]( size_t from )
        {
            double e = 0.0;
            for ( size_t i = from; i < from + w && i < out.size() / 2; i++ ) e += double( out[ i * 2 ] ) * out[ i * 2 ] + double( out[ i * 2 + 1 ] ) * out[ i * 2 + 1 ];
            return 10.0 * std::log10( std::max( 1e-20, e ) );
        };
        const double first = energy( onset ), later = energy( onset + 2 * w );
        Check( later - first < 2.0 && double( onset ) / rig.rate < 0.08, Fmt( "a sound starting behind the corner: its first 0.1 s is %.1f dB under its steady level (it starts %.0f ms late, waiting for its way round)",
            later - first, 1000.0 * double( onset ) / rig.rate ) );
    }
    rig.engine.GetOcclusion()->SetSettings( OcclusionSettings{} );
    rig.engine.GetOcclusion()->ClearWorld();
}

static void TestCacheFiles()
{
    std::printf( "cache files\n" );
    wchar_t tempDir[ MAX_PATH ];
    GetTempPathW( MAX_PATH, tempDir );
    const std::wstring path = std::wstring( tempDir ) + L"pbs_cache_test_" + std::to_wstring( GetCurrentProcessId() ) + L".dat";   // per process: another run at once
    DeleteFileW( path.c_str() );
    DeleteFileW( ( path + L".tmp" ).c_str() );

    cache::Key key{ "pathing", 0x1234567890abcdefull, 7, 40801 };
    std::vector<uint8_t> payload( 300000 );
    for ( size_t i = 0; i < payload.size(); i++ ) payload[ i ] = uint8_t( ( i * 2654435761u ) >> 13 );
    std::string error;
    std::vector<uint8_t> back;
    Check( cache::Write( path, key, payload, error ) && cache::Read( path, key, back, error ) && back == payload, "a written cache reads back identical" );

    cache::Key otherMap = key;
    otherMap.mapChecksum ^= 1;
    bool refused = !cache::Read( path, otherMap, back, error );
    Check( refused && error.find( "map" ) != std::string::npos, "a cache for another version of the map is refused (" + error + ")" );
    cache::Key otherSettings = key;
    otherSettings.settingsVersion++;
    refused = !cache::Read( path, otherSettings, back, error );
    Check( refused, "a cache made with other settings is refused (" + error + ")" );

    // Interrupted write: the good file stays, the half-written temp file is left behind.
    std::vector<uint8_t> newer( payload.rbegin(), payload.rend() );
    Check( !cache::Write( path, key, newer, error, cache::Fault::Interrupt ), "an interrupted write reports failure" );
    Check( cache::Read( path, key, back, error ) && back == payload, "after an interrupted write the previous cache is still intact" );
    Check( GetFileAttributesW( ( path + L".tmp" ).c_str() ) != INVALID_FILE_ATTRIBUTES, "the half-written temp file never replaced it" );

    // Disk full: same, and the temp file is cleaned up.
    Check( !cache::Write( path, key, newer, error, cache::Fault::DiskFull ), "a write onto a full disk reports failure" );
    Check( cache::Read( path, key, back, error ) && back == payload, "after a full disk the previous cache is still intact" );
    Check( GetFileAttributesW( ( path + L".tmp" ).c_str() ) == INVALID_FILE_ATTRIBUTES, "and no temp file is left" );

    // A later good write replaces it.
    Check( cache::Write( path, key, newer, error ) && cache::Read( path, key, back, error ) && back == newer, "the next good write replaces the cache" );

    // Corruption: one flipped byte, then a truncated file.
    {
        HANDLE h = CreateFileW( path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr );
        SetFilePointer( h, 1000, nullptr, FILE_BEGIN );
        uint8_t b = 0;
        DWORD n = 0;
        ReadFile( h, &b, 1, &n, nullptr );
        b ^= 0x40;
        SetFilePointer( h, 1000, nullptr, FILE_BEGIN );
        WriteFile( h, &b, 1, &n, nullptr );
        CloseHandle( h );
    }
    refused = !cache::Read( path, key, back, error );
    Check( refused && error.find( "corrupt" ) != std::string::npos, "one flipped byte is caught (" + error + ")" );
    {
        HANDLE h = CreateFileW( path.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr );
        SetFilePointer( h, 5000, nullptr, FILE_BEGIN );
        SetEndOfFile( h );
        CloseHandle( h );
    }
    refused = !cache::Read( path, key, back, error );
    Check( refused && error.find( "corrupt" ) != std::string::npos, "a truncated file is caught (" + error + ")" );
    Check( !cache::Read( path + L".missing", key, back, error ) && error == "missing", "a missing file is reported as missing" );
    DeleteFileW( path.c_str() );
    DeleteFileW( ( path + L".tmp" ).c_str() );

    // The map's version hashed lump by lump as the lumps arrive (round 14, map_bindings.cpp): the
    // same value as all of them at once, and a part out of order or sent again is noticed.
    const std::vector<std::vector<uint8_t>> parts = { { 1, 2, 3 }, {}, { 4, 5 }, { 6, 7, 8, 9 } };
    uint64_t whole = 0x5042534D41503031ull;
    for ( size_t i = 0; i < parts.size(); i++ )
        if ( !parts[ i ].empty() ) whole = cache::Hash( parts[ i ].data(), parts[ i ].size(), whole ^ uint64_t( i ) );
    cache::HashChain chain, again, swapped;
    chain.Start( 0x5042534D41503031ull );
    again.Start( 0x5042534D41503031ull );
    swapped.Start( 0x5042534D41503031ull );
    for ( size_t i = 0; i < parts.size(); i++ ) chain.Add( int( i ), parts[ i ].data(), parts[ i ].size() );
    again.Add( 0, parts[ 0 ].data(), parts[ 0 ].size() );
    again.Add( 0, parts[ 0 ].data(), parts[ 0 ].size() );
    swapped.Add( 2, parts[ 2 ].data(), parts[ 2 ].size() );
    swapped.Add( 0, parts[ 0 ].data(), parts[ 0 ].size() );
    Check( chain.ordered && chain.value == whole && !again.ordered && !swapped.ordered,
           "the map's version hashed part by part equals it hashed at once; a part again or out of order is noticed" );
}

// Runs on a real map when the GMod install is there (skipped otherwise).
static void TestMapGeometry()
{
    const char* env = std::getenv( "PBS_TEST_MAP" );
    const std::string path = env ? env : "C:/Program Files (x86)/Steam/steamapps/common/GarrysMod/garrysmod/maps/gm_construct.bsp";
    std::ifstream file( path, std::ios::binary );
    if ( !file )
    {
        std::printf( "map geometry: skipped (no %s)\n", path.c_str() );
        return;
    }
    std::printf( "map geometry (%s)\n", path.c_str() );
    const std::vector<uint8_t> bytes( ( std::istreambuf_iterator<char>( file ) ), std::istreambuf_iterator<char>() );
    geo::Bsp bsp;
    std::string error;
    const auto t0 = std::chrono::steady_clock::now();
    const bool parsed = geo::ParseBspFile( bytes, bsp, error );
    Check( parsed, "the BSP parses" + ( error.empty() ? std::string() : ": " + error ) );
    if ( !parsed ) return;
    std::printf( "    %zu brushes, %zu sides, %zu models, %zu displacements, %zu static props (%zu models, version %d), %zu brush entities\n",
                 bsp.brushes.size(), bsp.sides.size(), bsp.models.size(), bsp.dispInfos.size(), bsp.props.size(), bsp.propModels.size(),
                 bsp.staticPropVersion, bsp.brushEntities.size() );
    size_t inModels = 0;
    for ( const auto& m : bsp.modelBrushes ) inModels += m.size();
    Check( inModels > 0 && inModels <= bsp.brushes.size(), Fmt( "brushes are found through the models' trees (%.0f of %.0f)", double( inModels ), double( bsp.brushes.size() ) ) );

    geo::World world;
    geo::BuildInput in;
    in.bsp = &bsp;
    const bool built = geo::BuildWorld( in, world, error );
    const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
    Check( built, "the world builds" + ( error.empty() ? std::string() : ": " + error ) );
    if ( !built ) return;
    const auto& st = world.stats;
    std::printf( "    built in %.0f ms: %d blocking, %d grate, %d water, %d skipped brushes; %d displacements; %d static and %d moving brush entities; %d triangles, %zu surfaces\n",
                 ms, st.brushesBlock, st.brushesGrate, st.brushesWater, st.brushesSkipped, st.displacements, st.staticEntities, st.dynamicModels, st.triangles, world.surfaces.size() );
    Vec3 lo, hi;
    world.mesh.Bounds( lo, hi );
    const float slack = 2.0f;
    Check( lo.x >= world.mins.x - slack && lo.y >= world.mins.y - slack && lo.z >= world.mins.z - slack &&
           hi.x <= world.maxs.x + slack && hi.y <= world.maxs.y + slack && hi.z <= world.maxs.z + slack,
           Fmt( "the triangles stay inside the map's bounds (x %.0f..%.0f, map %.0f..%.0f)", lo.x, hi.x, world.mins.x, world.maxs.x ) );

    // Straight down through the middle of the map hits something before the bottom.
    const Vec3 mid = ( world.mins + world.maxs ) * 0.5f;
    const float down = world.FirstHit( { mid.x, mid.y, world.maxs.z - 1 }, { mid.x, mid.y, world.mins.z + 1 } );
    Check( down < 1.0f, Fmt( "a line straight down through the map hits a surface (at %.2f of the way)", down ) );

    // Segment queries are fast enough for the simulation thread.
    std::mt19937 rng( 7 );
    std::uniform_real_distribution<float> ux( world.mins.x, world.maxs.x ), uy( world.mins.y, world.maxs.y ), uz( world.mins.z, world.maxs.z );
    const auto q0 = std::chrono::steady_clock::now();
    int hits = 0;
    for ( int i = 0; i < 2000; i++ )
    {
        const Vec3 a{ ux( rng ), uy( rng ), uz( rng ) }, b{ ux( rng ), uy( rng ), uz( rng ) };
        if ( world.FirstHit( a, b ) < 1.0f ) hits++;
    }
    const double us = std::chrono::duration<double, std::micro>( std::chrono::steady_clock::now() - q0 ).count() / 2000.0;
    Check( us < 200.0, Fmt( "a random segment query takes %.1f us (budget 200 us)", us ) );
    std::printf( "    %d of 2000 random segments hit geometry\n", hits );

    // Shutting down while a bake runs, at random moments (opt-in: PBS_TEST_MAP_SHUTDOWN=n).
    if ( const char* rounds = std::getenv( "PBS_TEST_MAP_SHUTDOWN" ) )
    {
        auto shared = std::make_shared<geo::World>( world );
        shared->surfaceMaterial.assign( shared->surfaces.size(), 0 );
        std::mt19937 rr( 5 );
        std::uniform_int_distribution<int> waitMs( 0, 3000 );
        for ( int round = 0; round < std::atoi( rounds ); round++ )
        {
            Rig rig2;
            if ( !rig2.Start() ) return;
            Reflections* refl = rig2.engine.GetReflections();
            PathingSettings ps;
            ps.enabled = std::getenv( "PBS_SHUTDOWN_NOPATH" ) == nullptr;
            refl->SetPathingSettings( ps );
            ListenerState l;
            l.position = { -1890, -1800, -80 };
            rig2.engine.SetListener( l );
            refl->SetWorld( shared, { AcousticMaterial{} } );
            const char* fixed = std::getenv( "PBS_SHUTDOWN_MS" );
            const int wait = fixed ? std::atoi( fixed ) : waitMs( rr );
            std::this_thread::sleep_for( std::chrono::milliseconds( wait ) );
            const BakeStatus bs = refl->GetBakeStatus();
            std::fprintf( stderr, "    round %d: shutting down after %d ms during '%s'\n", round, wait, bs.phase.c_str() );
            if ( std::getenv( "PBS_SHUTDOWN_CANCEL_FIRST" ) )
            {
                refl->CancelBake();
                std::fprintf( stderr, "    cancelled; waiting 3 s\n" );
                std::this_thread::sleep_for( std::chrono::milliseconds( 3000 ) );
                std::fprintf( stderr, "    after cancel: '%s'\n", refl->GetBakeStatus().phase.c_str() );
            }
            const auto s0 = std::chrono::steady_clock::now();
            rig2.engine.Shutdown();
            std::printf( "    round %d: shut down after %d ms during '%s', took %.0f ms\n", round, wait, bs.phase.c_str(),
                         std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - s0 ).count() );
            std::fflush( stdout );
        }
    }

    // Pathing bake on the real map (opt-in: PBS_TEST_MAP_BAKE=1; can take long).
    if ( std::getenv( "PBS_TEST_MAP_BAKE" ) )
    {
        Rig bakeRig;
        if ( !bakeRig.Start() ) return;
        auto shared = std::make_shared<geo::World>( std::move( world ) );
        shared->surfaceMaterial.assign( shared->surfaces.size(), 0 );
        Reflections refl;
        std::string e2;
        refl.Init( bakeRig.engine.Context(), bakeRig.engine.Hrtf(), bakeRig.rate, 256, e2, false, 16 );
        PathingSettings ps;
        ps.enabled = true;
        const char* spacing = std::getenv( "PBS_TEST_MAP_BAKE_SPACING" );
        if ( spacing ) ps.spacing = float( std::atof( spacing ) );
        refl.SetPathingSettings( ps );
        ListenerState l;
        l.position = { -1890, -1800, -80 };   // gm_construct: inside the building near spawn (from the M5 spot search)
        if ( const char* at = std::getenv( "PBS_TEST_MAP_BAKE_AT" ) ) std::sscanf( at, "%f %f %f", &l.position.x, &l.position.y, &l.position.z );
        float rt[ 3 ];
        refl.SimulateNow( shared, { AcousticMaterial{} }, l, rt, e2 );
        refl.SetListener( l );
        std::printf( "    baking pathing for the map (spacing %.1f m)...\n", ps.spacing );
        std::fflush( stdout );
        const auto b0 = std::chrono::steady_clock::now();
        const bool ok = refl.BakeNow( e2 );
        const BakeStatus bakeStatus = refl.GetBakeStatus();
        std::printf( "    bake %s: %d probes in %.1f s %s\n", ok ? "ok" : "FAILED", bakeStatus.probes,
                     std::chrono::duration<double>( std::chrono::steady_clock::now() - b0 ).count(), e2.c_str() );
        if ( ok )
        {
            // Sounds behind walls from the listener: do they get paths?
            refl.SetDistanceSettings( DistanceSettings{} );
            std::mt19937 r2( 11 );
            std::uniform_real_distribution<float> dx( -1500, 1500 ), dz( -100, 200 );
            const Vec3 ear = l.position;
            int tried = 0, withPath = 0, slot = 0;
            for ( int i = 0; i < 2000 && tried < 12; i++ )
            {
                const Vec3 p{ ear.x + dx( r2 ), ear.y + dx( r2 ), ear.z + dz( r2 ) };
                if ( shared->InsideBlockingSolid( p ) || shared->FirstHit( ear, p ) >= 1.0f ) continue;
                tried++;
                refl.SetPathSource( uint32_t( slot ), 1, p, 85 );
                refl.RunPathingNow();
                if ( std::getenv( "PBS_PATH_TWICE" ) ) refl.RunPathingNow();
                PathResult pr;
                const bool got = refl.PathResultFor( uint32_t( slot ), 1, pr );
                if ( got && pr.sh[ 0 ] > 0.0f ) withPath++;
                std::printf( "      sound %.0f %.0f %.0f (%.0f units away): %s W %.4f eq %.2f %.2f %.2f\n", p.x, p.y, p.z,
                             std::sqrt( Dot( p - ear, p - ear ) ), got ? "result" : "none", pr.sh[ 0 ], pr.eq[ 0 ], pr.eq[ 1 ], pr.eq[ 2 ] );
                refl.ClearPathSource( uint32_t( slot ) );
                slot = ( slot + 1 ) % ( std::getenv( "PBS_PATH_UNIQUE" ) ? 16 : 4 );
            }
            std::printf( "    %d of %d sounds behind walls have a path\n", withPath, tried );
        }
        refl.Shutdown();
    }
}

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

// Crash reports for the tests: the faulting frame and a stack with file:line (dbghelp).
static LONG WINAPI CrashHandler( EXCEPTION_POINTERS* ep )
{
    HANDLE process = GetCurrentProcess(), thread = GetCurrentThread();
    SymSetOptions( SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS );
    SymInitialize( process, nullptr, TRUE );
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 frame{};
    frame.AddrPC.Offset = ctx.Rip;   frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp; frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp; frame.AddrStack.Mode = AddrModeFlat;
    std::fprintf( stderr, "CRASH: exception 0x%08lX at %p (thread %lu)\n", ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress, GetCurrentThreadId() );
    for ( int i = 0; i < 32 && StackWalk64( IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &ctx, nullptr, SymFunctionTableAccess64, SymGetModuleBase64, nullptr ); i++ )
    {
        char buffer[ sizeof( SYMBOL_INFO ) + 256 ] = {};
        auto* sym = reinterpret_cast<SYMBOL_INFO*>( buffer );
        sym->SizeOfStruct = sizeof( SYMBOL_INFO );
        sym->MaxNameLen = 255;
        DWORD64 disp = 0;
        IMAGEHLP_LINE64 line{};
        line.SizeOfStruct = sizeof( line );
        DWORD lineDisp = 0;
        char module[ MAX_PATH ] = "?";
        const DWORD64 base = SymGetModuleBase64( process, frame.AddrPC.Offset );
        if ( base ) GetModuleFileNameA( HMODULE( base ), module, MAX_PATH );
        const bool named = SymFromAddr( process, frame.AddrPC.Offset, &disp, sym );
        const bool lined = SymGetLineFromAddr64( process, frame.AddrPC.Offset, &lineDisp, &line );
        const char* slash = std::strrchr( module, '\\' );
        std::fprintf( stderr, "  #%d %s!%s +0x%llx %s:%lu\n", i, slash ? slash + 1 : module,
                      named ? sym->Name : "?", (unsigned long long)disp, lined ? line.FileName : "", lined ? line.LineNumber : 0 );
    }
    std::fflush( stderr );
    return EXCEPTION_EXECUTE_HANDLER;
}

#include "endings_tests.h"   // round 11, stage 3

void AskForFullSpeed();   // full_speed.cpp

int main( int argc, char** argv )
{
    SetUnhandledExceptionFilter( CrashHandler );
    AskForFullSpeed();
    if ( argc > 1 && std::string( argv[ 1 ] ) == "--loopback" ) return LoopbackCheck();
    if ( argc > 1 ) g_outDir = argv[ 1 ];

    TestCoordinates();
    TestDistanceCurve();
    TestGeometryBasics();
    TestMapGeometry();
    TestOcclusion();
    TestCacheFiles();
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
    TestToneAndEmphasis( rig, noise );
    TestBakedReverb( rig );
    TestAttached( rig, noise );
    TestBending( rig, noise );
    TestWaterCabinRinging( rig, noise );
    TestRealLifeEffects( rig, noise );
    TestScaleAndDistance( rig, noise );
    TestLimiter( rig, loud );
    TestVoices( rig, shortNoise );
    TestVoiceStealing( rig, noise );
    TestOcclusionInEngine( rig, noise );
    TestReverbSabine( rig );
    TestReverbInEngine( rig, clickId );
    TestReverbMovingObject( rig );
    TestPathing( rig );
    TestReverbSpots( rig, noise, clickId );
    TestFarEcho( rig );
    TestSpeedOfSoundDelay( rig, clickId );
    TestDoppler( rig, sine );
    TestPause( rig, noise );
    TestNonFinite( rig, noise );
    TestCommandQueueFull( rig, noise );
    TestGainRamp( rig, sine );
    TestDecoding( rig );
    TestDistanceVariant( rig );
    TestLoopPoints( rig );
    TestLoopTypes( rig );
    TestBrokenWavs( rig );
    TestStartPartway( rig );
    TestToneFilter( rig );
    TestEndings();

    const auto stats = rig.engine.Stats();
    std::printf( "\nblocks %llu, late %llu, worst block %.3f ms\n", (unsigned long long)stats.blocks, (unsigned long long)stats.lateBlocks, stats.maxBlockMs );
    rig.engine.Shutdown();

    std::printf( "\n%d checks, %d failed\n", g_checks, g_failures );
    return g_failures == 0 ? 0 : 1;
}
