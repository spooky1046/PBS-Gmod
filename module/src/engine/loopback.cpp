#include "loopback.h"

#include <miniaudio.h>

#include <windows.h>

#include <objbase.h>

#include <algorithm>
#include <cmath>
#include <thread>

namespace pbs
{
    struct LoopbackMeter::Device
    {
        ma_device device{};
        bool initialised = false;
    };

    namespace
    {
        void LoopbackCallback( ma_device* device, void*, const void* input, ma_uint32 frames )
        {
            if ( input ) static_cast<LoopbackMeter*>( device->pUserData )->OnFrames( static_cast<const float*>( input ), frames );
        }
    }

    LoopbackMeter::LoopbackMeter() = default;

    LoopbackMeter::~LoopbackMeter()
    {
        Stop();
    }

    bool LoopbackMeter::Start( std::string& error )
    {
        if ( IsRunning() ) return true;

        // Process loopback (only GMod's own audio) is activated asynchronously by Windows and
        // needs a multithreaded COM apartment, which GMod's main thread is not. Initialise the
        // device on a short-lived MTA thread; fall back to capturing the whole output mix.
        auto tryInit = [ this ]( bool processOnly ) -> bool
        {
            m_device = std::make_unique<Device>();
            bool ok = false;
            std::thread worker( [ & ]
            {
                CoInitializeEx( nullptr, COINIT_MULTITHREADED );
                ma_device_config cfg = ma_device_config_init( ma_device_type_loopback );
                cfg.capture.format = ma_format_f32;
                cfg.capture.channels = 2;
                cfg.sampleRate = m_sampleRate;
                cfg.dataCallback = LoopbackCallback;
                cfg.pUserData = this;
                if ( processOnly ) cfg.wasapi.loopbackProcessID = GetCurrentProcessId();
                ma_backend backends[] = { ma_backend_wasapi };   // loopback is WASAPI-only
                ok = ma_device_init_ex( backends, 1, nullptr, &cfg, &m_device->device ) == MA_SUCCESS;
            } );
            worker.join();
            if ( !ok ) { m_device.reset(); return false; }
            m_device->initialised = true;
            m_processOnly = processOnly;
            return true;
        };

        if ( !tryInit( true ) && !tryInit( false ) )
        {
            error = "could not open a loopback capture of the output device";
            return false;
        }
        if ( ma_device_start( &m_device->device ) != MA_SUCCESS )
        {
            error = "could not start the loopback capture";
            Stop();
            return false;
        }
        Reset();
        return true;
    }

    void LoopbackMeter::Stop()
    {
        if ( m_device && m_device->initialised ) ma_device_uninit( &m_device->device );
        m_device.reset();
    }

    bool LoopbackMeter::IsRunning() const
    {
        return m_device && m_device->initialised && ma_device_is_started( &m_device->device );
    }

    void LoopbackMeter::Reset()
    {
        m_sumSquares = 0.0;
        m_sumLeft = 0.0;
        m_sumRight = 0.0;
        m_frames = 0;
        m_peak = 0.0f;
    }

    void LoopbackMeter::OnFrames( const float* in, unsigned frames )
    {
        double sum = 0.0, left = 0.0, right = 0.0;
        float peak = 0.0f;
        for ( unsigned i = 0; i < frames * 2; i++ )
        {
            const double sq = double( in[ i ] ) * double( in[ i ] );
            sum += sq;
            ( i % 2 == 0 ? left : right ) += sq;
            peak = std::max( peak, std::fabs( in[ i ] ) );
        }
        m_sumSquares.fetch_add( sum );
        m_sumLeft.fetch_add( left );
        m_sumRight.fetch_add( right );
        m_frames.fetch_add( frames );
        float prev = m_peak.load();
        while ( peak > prev && !m_peak.compare_exchange_weak( prev, peak ) ) {}
    }

    void LoopbackMeter::ReadChannels( double& leftDb, double& rightDb ) const
    {
        const unsigned long long frames = m_frames.load();
        leftDb = 10.0 * std::log10( std::max( 1e-20, frames ? m_sumLeft.load() / double( frames ) : 0.0 ) );
        rightDb = 10.0 * std::log10( std::max( 1e-20, frames ? m_sumRight.load() / double( frames ) : 0.0 ) );
    }

    void LoopbackMeter::Read( double& rmsDb, double& peakDb, double& seconds ) const
    {
        const unsigned long long frames = m_frames.load();
        const double meanSquare = frames ? m_sumSquares.load() / double( frames * 2 ) : 0.0;
        rmsDb = 10.0 * std::log10( std::max( 1e-20, meanSquare ) );
        peakDb = 20.0 * std::log10( std::max( 1e-10f, m_peak.load() ) );
        seconds = double( frames ) / double( m_sampleRate );
    }
}
