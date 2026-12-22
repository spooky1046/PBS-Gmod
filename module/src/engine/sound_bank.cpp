#include "sound_bank.h"

#include <miniaudio.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pbs
{
    void SoundBank::Start( int sampleRate )
    {
        m_sampleRate = sampleRate;
        m_stop = false;
        m_thread = std::thread( &SoundBank::Worker, this );
    }

    void SoundBank::Stop()
    {
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            m_stop = true;
            m_jobs.clear();
        }
        m_cv.notify_all();
        if ( m_thread.joinable() ) m_thread.join();

        std::lock_guard<std::mutex> lock( m_mutex );
        m_entries.clear();
        m_byName.clear();
        m_memoryBytes = 0;
    }

    SoundId SoundBank::Request( const std::string& name, std::vector<uint8_t> bytes )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        auto it = m_byName.find( name );
        if ( it != m_byName.end() ) return it->second;

        auto entry = std::make_unique<Entry>();
        entry->name = name;
        m_entries.push_back( std::move( entry ) );
        const SoundId id = SoundId( m_entries.size() );
        m_byName[ name ] = id;
        m_jobs.push_back( { id, std::move( bytes ) } );
        m_cv.notify_one();
        return id;
    }

    SoundId SoundBank::AddMade( const std::string& name, SoundData data )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        auto it = m_byName.find( name );
        if ( it != m_byName.end() ) return it->second;
        auto entry = std::make_unique<Entry>();
        entry->name = name;
        m_memoryBytes += data.samples.size() * sizeof( float );
        entry->data = std::make_unique<SoundData>( std::move( data ) );
        entry->state = int( SoundState::Ready );
        m_entries.push_back( std::move( entry ) );
        const SoundId id = SoundId( m_entries.size() );
        m_byName[ name ] = id;
        return id;
    }

    SoundData MakeBulletCrack( int sampleRate, unsigned seed )
    {
        SoundData d;
        d.channels = 1;
        const int n = sampleRate / 8;   // 125 ms
        d.samples.assign( size_t( n ), 0.0f );
        const float wave = 0.0005f * float( sampleRate );   // N-wave length in samples
        for ( int i = 0; i < int( wave ) + 1; i++ )
        {
            const float x = float( i ) / wave;   // 0..1: +1 down to -1
            d.samples[ size_t( i ) ] = 0.95f * ( 1.0f - 2.0f * std::min( 1.0f, x ) );
        }
        // The snap's tail: bright noise dying in a few milliseconds (first-difference filtered).
        unsigned state = seed * 2654435761u + 1u;
        float last = 0.0f;
        for ( int i = int( wave ) + 1; i < n; i++ )
        {
            state = state * 1664525u + 1013904223u;
            const float white = float( int( state >> 9 ) - ( 1 << 22 ) ) / float( 1 << 22 );
            const float bright = white - last;
            last = white;
            const float t = float( i ) / float( sampleRate );
            d.samples[ size_t( i ) ] = 0.18f * bright * std::exp( -t / 0.006f );
        }
        d.frames = n;
        return d;
    }

    SoundData MakeNoise( int sampleRate )
    {
        SoundData d;
        d.channels = 1;
        const int n = sampleRate * 2;
        d.samples.resize( size_t( n ) );
        uint32_t seed = 99991u;
        for ( auto& x : d.samples )
        {
            seed = seed * 1664525u + 1013904223u;
            x = 0.55f * ( float( seed >> 8 ) / float( 1 << 24 ) * 2.0f - 1.0f );
        }
        d.frames = n;
        return d;
    }

    SoundData MakeBlastThump( int sampleRate )
    {
        SoundData d;
        d.channels = 1;
        const int n = int( 0.7f * float( sampleRate ) );
        d.samples.assign( size_t( n ), 0.0f );
        float peak = 0.0f;
        for ( int i = 0; i < n; i++ )
        {
            const float t = float( i ) / float( sampleRate );
            // Friedlander pressure curve (positive phase 25 ms, then the suction), smoothed.
            const float tp = 0.025f;
            const float fried = ( 1.0f - t / tp ) * std::exp( -1.8f * t / tp );
            // The rumble after it: two low tones dying away.
            const float rumble = 0.6f * std::sin( 6.2831853f * 45.0f * t ) * std::exp( -t / 0.18f )
                               + 0.35f * std::sin( 6.2831853f * 68.0f * t + 1.0f ) * std::exp( -t / 0.11f );
            const float attack = std::min( 1.0f, t / 0.002f );
            d.samples[ size_t( i ) ] = attack * ( 0.8f * fried + rumble );
            peak = std::max( peak, std::fabs( d.samples[ size_t( i ) ] ) );
        }
        // Smooth it (a gentle low pass, it is all low end), then normalise.
        float s = 0.0f;
        const float a = 1.0f - std::exp( -6.2831853f * 180.0f / float( sampleRate ) );
        peak = 0.0f;
        for ( auto& x : d.samples ) { s += a * ( x - s ); x = s; peak = std::max( peak, std::fabs( x ) ); }
        if ( peak > 0.0f ) for ( auto& x : d.samples ) x *= 0.9f / peak;
        d.frames = n;
        return d;
    }

    SoundId SoundBank::DecodeNow( const std::string& name, const std::vector<uint8_t>& bytes )
    {
        SoundId id;
        {
            std::lock_guard<std::mutex> lock( m_mutex );
            auto it = m_byName.find( name );
            if ( it != m_byName.end() ) return it->second;
            auto entry = std::make_unique<Entry>();
            entry->name = name;
            m_entries.push_back( std::move( entry ) );
            id = SoundId( m_entries.size() );
            m_byName[ name ] = id;
        }

        // Decoded outside the lock; the entry stays Pending (and unused) until it's done.
        auto data = std::make_unique<SoundData>();
        std::string error;
        const bool ok = Decode( bytes, *data, error );

        std::lock_guard<std::mutex> lock( m_mutex );
        Entry& e = *m_entries[ id - 1 ];
        if ( ok )
        {
            m_memoryBytes += data->samples.size() * sizeof( float );
            e.data = std::move( data );
            e.state = int( SoundState::Ready );
        }
        else
        {
            e.error = error;
            e.state = int( SoundState::Failed );
        }
        return id;
    }

    SoundState SoundBank::State( SoundId id ) const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( id == 0 || id > m_entries.size() ) return SoundState::Missing;
        return SoundState( m_entries[ id - 1 ]->state.load() );
    }

    std::string SoundBank::Error( SoundId id ) const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( id == 0 || id > m_entries.size() ) return "unknown sound id";
        return m_entries[ id - 1 ]->error;
    }

    const SoundData* SoundBank::Get( SoundId id ) const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        if ( id == 0 || id > m_entries.size() ) return nullptr;
        const Entry& e = *m_entries[ id - 1 ];
        return e.state.load() == int( SoundState::Ready ) ? e.data.get() : nullptr;
    }

    void SoundBank::Worker()
    {
        for ( ;; )
        {
            Job job;
            {
                std::unique_lock<std::mutex> lock( m_mutex );
                m_cv.wait( lock, [ this ] { return m_stop || !m_jobs.empty(); } );
                if ( m_stop ) return;
                job = std::move( m_jobs.front() );
                m_jobs.pop_front();
            }

            auto data = std::make_unique<SoundData>();
            std::string error;
            const bool ok = Decode( job.bytes, *data, error );

            std::lock_guard<std::mutex> lock( m_mutex );
            if ( m_stop ) return;
            Entry& e = *m_entries[ job.id - 1 ];
            if ( ok )
            {
                m_memoryBytes += data->samples.size() * sizeof( float );
                e.data = std::move( data );
                e.state = int( SoundState::Ready );
            }
            else
            {
                e.error = error;
                e.state = int( SoundState::Failed );
            }
        }
    }

    bool SoundBank::Decode( const std::vector<uint8_t>& bytes, SoundData& out, std::string& error ) const
    {
        // Channels 0 keeps the file's own layout; more than two is folded to stereo.
        ma_decoder_config config = ma_decoder_config_init( ma_format_f32, 0, ma_uint32( m_sampleRate ) );
        ma_decoder decoder;
        if ( ma_decoder_init_memory( bytes.data(), bytes.size(), &config, &decoder ) != MA_SUCCESS )
        {
            error = "unsupported or corrupt audio file";
            return false;
        }

        ma_uint32 channels = decoder.outputChannels;
        if ( channels > 2 )
        {
            ma_decoder_uninit( &decoder );
            config = ma_decoder_config_init( ma_format_f32, 2, ma_uint32( m_sampleRate ) );
            if ( ma_decoder_init_memory( bytes.data(), bytes.size(), &config, &decoder ) != MA_SUCCESS )
            {
                error = "could not downmix to stereo";
                return false;
            }
            channels = 2;
        }

        // Length may be unknown for some MP3s; read in chunks either way.
        std::vector<float> samples;
        ma_uint64 known = 0;
        if ( ma_decoder_get_length_in_pcm_frames( &decoder, &known ) == MA_SUCCESS && known > 0 )
            samples.reserve( size_t( std::min<ma_uint64>( known, ma_uint64( 1 ) << 26 ) ) * channels );   // a broken header can claim any length

        float chunk[ 4096 ];
        const ma_uint64 chunkFrames = 4096 / channels;
        for ( ;; )
        {
            ma_uint64 read = 0;
            const ma_result r = ma_decoder_read_pcm_frames( &decoder, chunk, chunkFrames, &read );
            samples.insert( samples.end(), chunk, chunk + read * channels );
            if ( r != MA_SUCCESS || read < chunkFrames ) break;
        }
        ma_decoder_uninit( &decoder );

        if ( samples.empty() )
        {
            error = "file decoded to zero samples";
            return false;
        }
        // Round 14: a float WAV can hold NaN or infinite samples (any addon's file, or a server's).
        // One spoilt the voice's direct effect for good, and the reverbs it fed. Silence instead,
        // and nothing past +30 dBFS (no real sound; a huge value would overflow on the way).
        for ( float& s : samples ) s = std::isfinite( s ) ? std::clamp( s, -32.0f, 32.0f ) : 0.0f;

        out.channels = int( channels );
        out.frames = int64_t( samples.size() / channels );
        out.samples = std::move( samples );
        ReadLoopPoints( bytes, m_sampleRate, out );
        out.bakedReverb = BakedReverb( out, m_sampleRate, &out.tailStart );
        return true;
    }

    float BakedReverb( const SoundData& d, int sampleRate, int64_t* tailStart )
    {
        if ( tailStart ) *tailStart = -1;
        if ( d.Loops() || d.channels <= 0 ) return 0.0f;
        const int64_t frame = std::max( 1, sampleRate / 100 );   // 10 ms
        const int64_t count = d.frames / frame;
        if ( count < 40 ) return 0.0f;   // under 0.4 s: no room for a tail

        std::vector<float> db( static_cast<size_t>( count ) );
        for ( int64_t f = 0; f < count; f++ )
        {
            double e = 0.0;
            for ( int64_t i = f * frame; i < ( f + 1 ) * frame; i++ )
            {
                float m = 0.0f;
                for ( int c = 0; c < d.channels; c++ ) m += d.samples[ size_t( i * d.channels + c ) ];
                m /= float( d.channels );
                e += double( m ) * m;
            }
            db[ size_t( f ) ] = float( 10.0 * std::log10( std::max( 1e-12, e / double( frame ) ) ) );
        }
        int64_t peak = 0;
        for ( int64_t f = 1; f < count; f++ )
            if ( db[ size_t( f ) ] > db[ size_t( peak ) ] ) peak = f;
        if ( peak > std::max<int64_t>( 30, count / 4 ) ) return 0.0f;   // the loudest part isn't an onset
        const float top = db[ size_t( peak ) ];
        const float floorDb = top - 60.0f;   // below this, noise and silence don't count
        auto smooth = [ & ]( int64_t f )
        {
            f = std::clamp<int64_t>( f, 0, count - 1 );
            float sum = 0.0f;
            int n = 0;
            for ( int64_t k = std::max<int64_t>( 0, f - 2 ); k <= std::min( count - 1, f + 2 ); k++, n++ ) sum += std::max( floorDb, db[ size_t( k ) ] );
            return sum / float( n ) - top;
        };
        // A decay: from 100 ms after the peak, never 10 dB above the lowest point reached so far.
        float lowest = smooth( peak + 10 );
        for ( int64_t f = peak + 10; f < count; f++ )
        {
            const float s = smooth( f );
            if ( s > lowest + 10.0f ) return 0.0f;   // something new starts: speech, a second shot
            lowest = std::min( lowest, s );
        }
        const float at100 = smooth( peak + 10 ), at300 = smooth( peak + 30 );
        // A sustained sound (a held note, a word) stays level, then stops; a tail keeps falling.
        if ( at300 > at100 - 6.0f ) return 0.0f;
        if ( peak + 60 < count && smooth( peak + 60 ) > at300 - 3.0f ) return 0.0f;
        const float wet = std::clamp( ( at300 + 38.0f ) / 18.0f, 0.0f, 1.0f );
        if ( tailStart && wet > 0.0f ) *tailStart = ( peak + 10 ) * frame;
        return wet;
    }

    namespace
    {
        uint32_t U32( const uint8_t* p ) { return uint32_t( p[ 0 ] ) | ( uint32_t( p[ 1 ] ) << 8 ) | ( uint32_t( p[ 2 ] ) << 16 ) | ( uint32_t( p[ 3 ] ) << 24 ); }
    }

    // Source loops a WAV when it has a loop: a 'smpl' chunk loop (start and end), or a 'cue '
    // point, which loops from the cue to the end of the file. MP3s never loop.
    //
    // A 'smpl' loop only counts when its dwType is 0, 1 or 2 (forward / alternating / backward,
    // the types Source understands). FL Studio exports a whole-file loop of type 0x400 on one-shot
    // samples (Nosey's and Bon's footsteps, Bon_kill.wav); that is an editor marker, not a Source
    // loop, so it is ignored. Keep this in step with sh_rules.lua WaveLoops.
    void ReadLoopPoints( const std::vector<uint8_t>& bytes, int outputRate, SoundData& out )
    {
        const size_t n = bytes.size();
        if ( n < 12 || std::memcmp( bytes.data(), "RIFF", 4 ) != 0 || std::memcmp( bytes.data() + 8, "WAVE", 4 ) != 0 ) return;

        uint32_t fileRate = 0;
        int64_t cueStart = -1, smplStart = -1, smplEnd = -1;
        size_t pos = 12;
        while ( pos + 8 <= n )
        {
            const uint8_t* id = bytes.data() + pos;
            const uint32_t size = U32( id + 4 );
            const uint8_t* body = id + 8;
            const size_t avail = n - ( pos + 8 );
            if ( std::memcmp( id, "fmt ", 4 ) == 0 && size >= 8 && avail >= 8 )
                fileRate = U32( body + 4 );
            else if ( std::memcmp( id, "cue ", 4 ) == 0 && size >= 4 + 24 && avail >= 4 + 24 && U32( body ) > 0 )
                cueStart = int64_t( U32( body + 4 + 20 ) );   // first cue point's sample offset
            else if ( std::memcmp( id, "smpl", 4 ) == 0 && size >= 36 + 24 && avail >= 36 + 24 && U32( body + 28 ) > 0 )
            {
                const uint32_t loopType = U32( body + 36 + 4 );   // first loop's dwType
                if ( loopType <= 2 )   // 0/1/2 are Source loops; FL Studio's 0x400 marker is ignored
                {
                    smplStart = int64_t( U32( body + 36 + 8 ) );
                    smplEnd = int64_t( U32( body + 36 + 12 ) );
                }
            }
            pos += size_t( 8 ) + size + ( size & 1 );   // size_t: a broken file's size must not wrap round to 0 and loop for ever
        }

        if ( fileRate == 0 || ( cueStart < 0 && smplStart < 0 ) ) return;
        const double scale = double( outputRate ) / double( fileRate );
        const int64_t start = smplStart >= 0 ? smplStart : cueStart;
        const int64_t end = smplStart >= 0 && smplEnd > smplStart ? smplEnd + 1 : -1;
        out.loopStart = std::clamp<int64_t>( int64_t( double( start ) * scale + 0.5 ), 0, out.frames - 1 );
        out.loopEnd = end > 0 ? std::clamp<int64_t>( int64_t( double( end ) * scale + 0.5 ), out.loopStart + 1, out.frames ) : out.frames;
    }
}
