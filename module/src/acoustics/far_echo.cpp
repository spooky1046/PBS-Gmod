#include "far_echo.h"

#include "../engine/coords.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>

namespace pbs
{
    namespace
    {
        constexpr int kAzimuths = 64;
        constexpr float kElevations[ 2 ] = { 2.0f, 12.0f };   // degrees above the horizon
        constexpr float kMaxUnits = 32768.0f;
        constexpr float kBinSeconds = 0.04f;
        constexpr float kReferenceMetres = 3.0f;   // a ray's echo from d metres: sqrt(R) * 3 / (2d)
        constexpr float kHorizonReflect = 0.15f;
        // The virtual land loses more with range than a wall in the open: ground, trees and air over
        // the long, grazing way (round 11, so its roll dies away instead of holding at -20 dB).
        constexpr float kHorizonLossDbPerKm = 20.0f;   // of the way there and back
        constexpr float kFadeSeconds = 0.25f;      // between old and new arrivals

        double Now()
        {
            return std::chrono::duration<double>( std::chrono::steady_clock::now().time_since_epoch() ).count();
        }

        Vec3 Normalized( Vec3 v )
        {
            const float l = std::sqrt( Dot( v, v ) );
            return l > 1e-6f ? v * ( 1.0f / l ) : Vec3{ 0.0f, 0.0f, 1.0f };
        }
    }

    bool FarEcho::Init( IPLContext context, IPLHRTF hrtf, int sampleRate, int frameSize )
    {
        m_context = context;
        m_hrtf = hrtf;
        m_sampleRate = sampleRate;
        m_frameSize = frameSize;
        m_ring.assign( size_t( kMaxDelay * float( sampleRate ) ) + size_t( frameSize ) * 4, 0.0f );
        m_written = 0;
        IPLAudioSettings audio{ sampleRate, frameSize };
        IPLBinauralEffectSettings bs{ hrtf };
        for ( int k = 0; k < kSectors; k++ )
        {
            if ( iplBinauralEffectCreate( context, &audio, &bs, &m_binaural[ k ] ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( context, 1, frameSize, &m_sector[ k ] ) != IPL_STATUS_SUCCESS )
            {
                Shutdown();
                return false;
            }
        }
        if ( AllocateSilent( context, 2, frameSize, &m_stereo ) != IPL_STATUS_SUCCESS )
        {
            Shutdown();
            return false;
        }
        // The rumble: long, slow lines (a big open space), duller as it goes (air and ground).
        const float rumbleT60[ 3 ] = { kRumbleT60 * 1.2f, kRumbleT60, kRumbleT60 * 0.5f };
        m_rumble.Init( sampleRate );
        m_rumble.Configure( rumbleT60, 30.0f, 11u );
        m_rumbleIn.assign( size_t( frameSize ), 0.0f );
        return true;
    }

    void FarEcho::Shutdown()
    {
        for ( int k = 0; k < kSectors; k++ )
        {
            if ( m_binaural[ k ] ) iplBinauralEffectRelease( &m_binaural[ k ] );
            m_binaural[ k ] = nullptr;
            if ( m_context && m_sector[ k ].data ) iplAudioBufferFree( m_context, &m_sector[ k ] );
            m_sector[ k ] = {};
        }
        if ( m_context && m_stereo.data ) iplAudioBufferFree( m_context, &m_stereo );
        m_stereo = {};
        m_context = nullptr;
    }

    void FarEcho::SetSettings( const FarEchoSettings& settings )
    {
        m_amount.store( std::clamp( settings.amount, 0.0f, 2.0f ), std::memory_order_relaxed );
        m_horizon.store( std::clamp( settings.horizon, 0.0f, 2.0f ), std::memory_order_relaxed );
    }

    std::vector<FarTap> FarEcho::Compute( const geo::World& world, const std::vector<AcousticMaterial>& materials, Vec3 listener, float horizon )
    {
        struct Bin { double energy = 0.0; Vec3 direction; double metres = 0.0; };
        std::map<int, Bin> bins;
        for ( float elevation : kElevations )
        {
            const float el = elevation * 3.14159265f / 180.0f;
            for ( int a = 0; a < kAzimuths; a++ )
            {
                const float az = 6.2831853f * ( float( a ) + ( elevation > 5.0f ? 0.5f : 0.0f ) ) / float( kAzimuths );
                const Vec3 dir{ std::cos( el ) * std::cos( az ), std::cos( el ) * std::sin( az ), std::sin( el ) };
                int solid = -1;
                const float t = world.FirstHit( listener, listener + dir * kMaxUnits, &solid );
                float units = t * kMaxUnits;
                float reflect = 0.6f;   // terrain (displacements): earth and rock
                bool sky = t >= 1.0f, land = false;
                if ( !sky && solid >= 0 )
                {
                    const geo::ConvexSolid& s = world.solids[ size_t( solid ) ];
                    const int surface = s.surface;
                    const int material = surface >= 0 && size_t( surface ) < world.surfaceMaterial.size() ? world.surfaceMaterial[ size_t( surface ) ] : -1;
                    if ( material >= 0 && size_t( material ) < materials.size() )
                    {
                        const AcousticMaterial& m = materials[ size_t( material ) ];
                        sky = m.name == "sky" || m.absorption[ 1 ] >= 0.99f;
                        reflect = 1.0f - m.absorption[ 1 ];
                    }
                }
                if ( sky )
                {
                    // Open sky: lost, except low rays meeting the virtual edge of the land.
                    if ( horizon <= 0.0f || elevation > 6.0f ) continue;
                    // Land at many distances (each ray its own, fixed), so it rolls on instead of
                    // answering once; fewer and fainter the further out (an exponential spread from
                    // the near edge), so the roll thins out instead of ending at a wall.
                    const float h = std::sin( float( a ) * 12.9898f + elevation * 78.233f ) * 43758.5453f;
                    const float u = std::clamp( h - std::floor( h ), 0.0f, 0.995f );
                    units = std::min( kMaxUnits, kHorizonNear - ( kHorizonFar - kHorizonNear ) * std::log( 1.0f - u ) );
                    reflect = kHorizonReflect * horizon;
                    land = true;
                }
                if ( units < kMinUnits ) continue;
                const float metres = units * kMetresPerUnit;
                const float delay = 2.0f * metres / kSpeedOfSound;
                if ( delay > kMaxDelay - 0.2f ) continue;   // room for the smear in the delay line
                float amplitude = std::sqrt( std::max( 0.0f, reflect ) ) * kReferenceMetres / ( 2.0f * metres );
                if ( land ) amplitude *= std::pow( 10.0f, -kHorizonLossDbPerKm * 2.0f * metres / 1000.0f / 20.0f );
                const double energy = double( amplitude ) * amplitude;
                Bin& b = bins[ int( delay / kBinSeconds ) ];
                b.energy += energy;
                b.direction = b.direction + dir * float( energy );
                b.metres += metres * energy;
            }
        }
        // Arrivals in delay order (the map keeps the bins sorted), as energy sums.
        struct Arrival { double energy = 0.0, delay = 0.0, lowpass = 0.0; Vec3 direction; };
        std::vector<Arrival> arrivals;
        for ( const auto& [ index, b ] : bins )
        {
            if ( b.energy <= 0.0 ) continue;
            const float metres = float( b.metres / b.energy );
            Arrival a;
            a.energy = b.energy;
            a.delay = double( 2.0f * metres / kSpeedOfSound ) * b.energy;
            // Air takes the highs of a long way: ~8 kHz left at 50 m, ~2 kHz at 300 m.
            a.lowpass = double( std::clamp( 8000.0f * std::pow( 50.0f / std::max( 1.0f, metres ), 0.7f ), 500.0f, 8000.0f ) ) * b.energy;
            a.direction = b.direction;
            arrivals.push_back( a );
        }
        // Too many: merge the two neighbours closest in time (energies add), until kMaxTaps are
        // left. The taps then cover the whole delay span, the late faint roll included, instead
        // of only the loudest (which dropped the end of the roll and stopped it dead).
        while ( arrivals.size() > size_t( kMaxTaps ) )
        {
            size_t best = 0;
            double gap = 1e30;
            for ( size_t i = 0; i + 1 < arrivals.size(); i++ )
            {
                const double d = arrivals[ i + 1 ].delay / arrivals[ i + 1 ].energy - arrivals[ i ].delay / arrivals[ i ].energy;
                if ( d < gap ) { gap = d; best = i; }
            }
            Arrival& a = arrivals[ best ];
            const Arrival& b = arrivals[ best + 1 ];
            a.energy += b.energy;
            a.delay += b.delay;
            a.lowpass += b.lowpass;
            a.direction = a.direction + b.direction;
            arrivals.erase( arrivals.begin() + std::ptrdiff_t( best + 1 ) );
        }
        std::vector<FarTap> taps;
        for ( const Arrival& a : arrivals )
        {
            FarTap tap;
            tap.delay = float( a.delay / a.energy );
            tap.gain = float( std::sqrt( a.energy ) );
            tap.direction = Normalized( a.direction );
            tap.lowpassHz = float( a.lowpass / a.energy );
            taps.push_back( tap );
        }
        return taps;
    }

    void FarEcho::Update( const geo::World& world, const std::vector<AcousticMaterial>& materials, Vec3 listener, bool force )
    {
        const float horizon = m_horizon.load( std::memory_order_relaxed );
        const double now = Now();
        if ( !force && m_hasLast && horizon == m_lastHorizon )
        {
            const Vec3 d = listener - m_lastAt;
            if ( Dot( d, d ) < 200.0f * 200.0f && now - m_lastTime < 3.0 ) return;
        }
        std::vector<FarTap> taps = Compute( world, materials, listener, horizon );
        m_lastAt = listener;
        m_hasLast = true;
        m_lastTime = now;
        m_lastHorizon = horizon;
        std::lock_guard<std::mutex> lock( m_mutex );
        m_published = taps;
        m_pending = std::move( taps );
        m_hasPending = true;
    }

    void FarEcho::Publish( std::vector<FarTap> taps )
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_published = taps;
        m_pending = std::move( taps );
        m_hasPending = true;
    }

    void FarEcho::Clear()
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        m_pending.clear();
        m_published.clear();
        m_hasPending = true;
        m_hasLast = false;
        m_rumbleReset = true;
    }

    std::vector<FarTap> FarEcho::Taps() const
    {
        std::lock_guard<std::mutex> lock( m_mutex );
        return m_published;
    }

    void FarEcho::Adopt( std::vector<FarTap> taps )
    {
        m_sets[ 1 ] = std::move( m_sets[ 0 ] );
        Set& s = m_sets[ 0 ];
        s.taps = std::move( taps );
        s.lowpass.assign( s.taps.size(), 0.0f );
        s.coeff.resize( s.taps.size() );
        s.sector.resize( s.taps.size() );
        for ( size_t i = 0; i < s.taps.size(); i++ )
        {
            s.coeff[ i ] = 1.0f - std::exp( -6.2831853f * s.taps[ i ].lowpassHz / float( m_sampleRate ) );
            const float az = std::atan2( s.taps[ i ].direction.y, s.taps[ i ].direction.x );   // world, Source axes
            const int k = int( std::lround( az / ( 6.2831853f / float( kSectors ) ) ) ) % kSectors;
            s.sector[ i ] = k < 0 ? k + kSectors : k;
        }
        m_fade = m_sets[ 1 ].taps.empty() ? 1.0f : 0.0f;
    }

    void FarEcho::ResetAudio()
    {
        std::fill( m_ring.begin(), m_ring.end(), 0.0f );
        for ( Set& s : m_sets ) std::fill( s.lowpass.begin(), s.lowpass.end(), 0.0f );
        m_rumble.Reset();
        for ( int k = 0; k < kSectors; k++ )
        {
            if ( m_binaural[ k ] ) iplBinauralEffectReset( m_binaural[ k ] );
            m_sectorLive[ k ] = 0;
        }
    }

    void FarEcho::Process( const float* send, const ListenerState& listener, float* left, float* right )
    {
        if ( m_ring.empty() || !m_stereo.data ) return;
        const int n = m_frameSize;
        const int64_t size = int64_t( m_ring.size() );
        int64_t w = m_written % size;
        for ( int i = 0; i < n; i++ )
        {
            m_ring[ size_t( w ) ] = send[ i ];
            if ( ++w == size ) w = 0;
        }
        m_written += n;

        {
            std::unique_lock<std::mutex> lock( m_mutex, std::try_to_lock );
            // (Not in the middle of a cross-fade: the set fading out would be cut off.)
            if ( lock.owns_lock() && m_hasPending && m_fade >= 1.0f )
            {
                m_hasPending = false;
                std::vector<FarTap> taps = std::move( m_pending );
                lock.unlock();
                Adopt( std::move( taps ) );
            }
        }

        const float target = m_amount.load( std::memory_order_relaxed );
        const float amountStart = m_applied;
        m_applied = target;
        if ( target <= 0.0f && amountStart <= 0.0f ) return;
        const float fadeStep = float( n ) / ( kFadeSeconds * float( m_sampleRate ) );
        const float fadeStart = m_fade;
        m_fade = std::min( 1.0f, m_fade + fadeStep );

        bool fed[ kSectors ] = {};
        for ( int k = 0; k < kSectors; k++ ) std::fill( m_sector[ k ].data[ 0 ], m_sector[ k ].data[ 0 ] + n, 0.0f );
        for ( int k = 0; k < 2; k++ )
        {
            Set& s = m_sets[ k ];
            if ( s.taps.empty() ) continue;
            // Current set fades in, previous out; both follow the amount.
            const float f0 = k == 0 ? fadeStart : 1.0f - fadeStart;
            const float f1 = k == 0 ? m_fade : 1.0f - m_fade;
            if ( f0 <= 0.0f && f1 <= 0.0f ) continue;
            for ( size_t t = 0; t < s.taps.size(); t++ )
            {
                const FarTap& tap = s.taps[ t ];
                // Smeared over three reads (rough ground and many surfaces at nearly one distance),
                // wider for later arrivals.
                const int base = int( tap.delay * float( m_sampleRate ) );
                const int spread = int( ( 0.012f + 0.02f * tap.delay ) * float( m_sampleRate ) );
                const float g0 = tap.gain * amountStart * f0 * 0.8165f, g1 = tap.gain * target * f1 * 0.8165f;
                float* out = m_sector[ s.sector[ t ] ].data[ 0 ];
                float lp = s.lowpass[ t ];
                const float c = s.coeff[ t ];
                // Read positions (the line starts silent, so wrapping before the first lap reads zeros).
                const int delays[ 3 ] = { base - spread, base, base + spread };
                int64_t idx[ 3 ];
                for ( int r = 0; r < 3; r++ )
                {
                    idx[ r ] = ( m_written - n - delays[ r ] ) % size;
                    if ( idx[ r ] < 0 ) idx[ r ] += size;
                }
                const float* ring = m_ring.data();
                for ( int i = 0; i < n; i++ )
                {
                    const float x = 0.5f * ring[ idx[ 0 ] ] + ring[ idx[ 1 ] ] + 0.5f * ring[ idx[ 2 ] ];
                    for ( auto& r : idx ) if ( ++r == size ) r = 0;
                    const float g = g0 + ( g1 - g0 ) * float( i + 1 ) / float( n );
                    lp += c * ( x * g - lp );
                    out[ i ] += lp;
                }
                s.lowpass[ t ] = lp;
                fed[ s.sector[ t ] ] = true;
            }
        }
        if ( m_fade >= 1.0f && !m_sets[ 1 ].taps.empty() ) m_sets[ 1 ] = Set{};

        // The rumble: the taps' sum at -15 dB into a long FDN, heard all round (no direction), so
        // the train dies away instead of stopping after its last tap.
        if ( m_rumbleReset.exchange( false ) ) m_rumble.Reset();
        bool anyFed = false;
        for ( int k = 0; k < kSectors; k++ ) anyFed = anyFed || fed[ k ];
        if ( int( m_rumbleIn.size() ) >= n && ( anyFed || !m_rumble.Silent() ) )
        {
            std::fill( m_rumbleIn.begin(), m_rumbleIn.begin() + n, 0.0f );
            for ( int k = 0; k < kSectors; k++ )
            {
                if ( !fed[ k ] ) continue;
                const float* x = m_sector[ k ].data[ 0 ];
                for ( int i = 0; i < n; i++ ) m_rumbleIn[ size_t( i ) ] += x[ i ] * kRumbleSend;
            }
            m_rumble.Process( m_rumbleIn.data(), left, right, n, true );
        }

        // Each sector from its direction as you face now, a little above the horizon.
        const Vec3 f = listener.forward, u = listener.up;
        const Vec3 r{ f.y * u.z - f.z * u.y, f.z * u.x - f.x * u.z, f.x * u.y - f.y * u.x };   // right = forward x up (Source axes)
        for ( int k = 0; k < kSectors; k++ )
        {
            if ( fed[ k ] ) m_sectorLive[ k ] = 4;
            else if ( m_sectorLive[ k ] > 0 ) m_sectorLive[ k ]--;
            else continue;
            const float az = 6.2831853f * float( k ) / float( kSectors );
            const Vec3 d{ std::cos( az ) * 0.996f, std::sin( az ) * 0.996f, 0.087f };
            IPLBinauralEffectParams bp{};
            bp.direction = { Dot( d, r ), Dot( d, u ), -Dot( d, f ) };   // listener space: x right, y up, -z ahead
            bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
            bp.spatialBlend = 1.0f;
            bp.hrtf = m_hrtf;
            iplBinauralEffectApply( m_binaural[ k ], &bp, &m_sector[ k ], &m_stereo );
            for ( int i = 0; i < n; i++ )
            {
                left[ i ] += m_stereo.data[ 0 ][ i ];
                right[ i ] += m_stereo.data[ 1 ][ i ];
            }
        }
    }
}
