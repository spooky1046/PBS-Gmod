#include "sound_bank.h"

#include <miniaudio.h>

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
            samples.reserve( size_t( known ) * channels );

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

        out.channels = int( channels );
        out.frames = int64_t( samples.size() / channels );
        out.samples = std::move( samples );
        return true;
    }
}
