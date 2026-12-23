#include "early_reflections.h"

#include "occlusion.h"
#include "../engine/coords.h"

#include <algorithm>
#include <cmath>

namespace pbs
{
    namespace early
    {
        namespace
        {
            constexpr int kRays = 96;
            constexpr int kForgetAfter = 3 * kTurns;   // searches a surface stays without being found again (5 s standing still)
            constexpr float kSamePlane = 3.0f;   // units: a hit this close to a known plane is on it

            float Length( Vec3 v ) { return std::sqrt( Dot( v, v ) ); }

            // kTurns x kRays evenly spread unit directions (Fibonacci sphere); a turn takes every
            // kTurns-th of them, spread over the whole sphere too, and all turns fill the gaps.
            const std::vector<Vec3>& Directions()
            {
                static const std::vector<Vec3> directions = []
                {
                    std::vector<Vec3> d;
                    const float golden = 3.14159265f * ( 3.0f - std::sqrt( 5.0f ) );
                    const int n = kRays * kTurns;
                    for ( int i = 0; i < n; i++ )
                    {
                        const float z = 1.0f - 2.0f * ( float( i ) + 0.5f ) / float( n );
                        const float r = std::sqrt( std::max( 0.0f, 1.0f - z * z ) );
                        d.push_back( { r * std::cos( golden * float( i ) ), r * std::sin( golden * float( i ) ), z } );
                    }
                    return d;
                }();
                return directions;
            }

            struct Hit
            {
                float t = 1.0f;          // fraction of the line; 1: nothing hit
                Vec3 normal;             // of the face hit, towards the line's start
                int surface = -1;
                bool valid = false;      // false: nothing hit, or the line starts inside a solid
            };

            // First blocking hit along a -> b, with the face it is on.
            Hit Trace( const geo::World& world, Vec3 a, Vec3 b )
            {
                Hit h;
                int solid = -1;
                h.t = world.FirstHit( a, b, &solid );
                if ( h.t >= 1.0f || h.t <= 0.0f ) return h;
                const Vec3 d = b - a;
                if ( solid >= 0 )
                {
                    const geo::ConvexSolid& s = world.solids[ size_t( solid ) ];
                    float enter = -1e30f;
                    for ( const auto& plane : s.planes )
                    {
                        const float facing = Dot( plane.normal, d );
                        if ( facing >= -1e-9f ) continue;
                        const float t = ( plane.dist - Dot( plane.normal, a ) ) / facing;
                        if ( t > enter ) { enter = t; h.normal = plane.normal; }
                    }
                    h.surface = s.surface;
                    h.valid = enter > 0.0f;
                    return h;
                }
                world.TraceTerrain( a, b, [ & ]( int tri, float t )
                {
                    if ( h.valid || std::fabs( t - h.t ) > 1e-6f ) return;
                    const auto& i = world.terrain.triangles[ size_t( tri ) ];
                    const Vec3 p0 = world.terrain.vertices[ size_t( i[ 0 ] ) ], p1 = world.terrain.vertices[ size_t( i[ 1 ] ) ], p2 = world.terrain.vertices[ size_t( i[ 2 ] ) ];
                    const Vec3 e1 = p1 - p0, e2 = p2 - p0;
                    Vec3 n{ e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x };
                    const float len = Length( n );
                    if ( len < 1e-6f ) return;
                    n = n * ( ( Dot( n, d ) > 0.0f ? -1.0f : 1.0f ) / len );
                    h.normal = n;
                    h.surface = world.terrain.surfaces[ size_t( tri ) ];
                    h.valid = true;
                } );
                return h;
            }

            const AcousticMaterial* MaterialOf( const geo::World& world, const std::vector<AcousticMaterial>& materials, int surface )
            {
                if ( materials.empty() ) return nullptr;
                const int m = surface >= 0 && size_t( surface ) < world.surfaceMaterial.size() ? world.surfaceMaterial[ size_t( surface ) ] : 0;
                return &materials[ m >= 0 && size_t( m ) < materials.size() ? size_t( m ) : 0 ];
            }

            // Sky brushes are solid in the map, but nothing comes back from the sky; nor off a fence or
            // leaves (open).
            bool Swallows( const AcousticMaterial& m ) { return m.open || m.name == "sky" || m.absorption[ 1 ] >= 0.99f; }
        }

        void FindSurfaces( const geo::World& world, const std::vector<AcousticMaterial>& materials, Vec3 listener, std::vector<Surface>& surfaces, int turn )
        {
            for ( Surface& s : surfaces ) { s.hits = 0; s.missed++; }
            const std::vector<Vec3>& directions = Directions();
            for ( size_t i = size_t( ( turn % kTurns + kTurns ) % kTurns ); i < directions.size(); i += size_t( kTurns ) )
            {
                const Vec3 dir = directions[ i ];
                const Hit h = Trace( world, listener, listener + dir * kReach );
                if ( !h.valid ) continue;
                const AcousticMaterial* m = MaterialOf( world, materials, h.surface );
                if ( !m || Swallows( *m ) ) continue;
                const Vec3 at = listener + dir * ( kReach * h.t );
                Surface* known = nullptr;
                for ( Surface& s : surfaces )
                    if ( Dot( s.normal, h.normal ) > 0.9995f && std::fabs( Dot( s.normal, at ) - s.dist ) < kSamePlane ) { known = &s; break; }
                if ( !known )
                {
                    surfaces.push_back( { h.normal, Dot( h.normal, at ) } );
                    known = &surfaces.back();
                }
                known->hits++;
                known->missed = 0;
            }
            surfaces.erase( std::remove_if( surfaces.begin(), surfaces.end(), [ & ]( const Surface& s )
            {
                const float away = Dot( s.normal, listener ) - s.dist;
                return s.missed > kForgetAfter || away < 0.0f || away > kReach;
            } ), surfaces.end() );
            if ( surfaces.size() > size_t( kMaxSurfaces ) )
            {
                // The nearest are the loudest; one that only a stray ray found goes first.
                auto worth = [ & ]( const Surface& s ) { return ( s.hits > 0 ? 1.0f + 0.1f * float( std::min( s.hits, 10 ) ) : 0.5f ) / std::max( 16.0f, Dot( s.normal, listener ) - s.dist ); };
                std::stable_sort( surfaces.begin(), surfaces.end(), [ & ]( const Surface& a, const Surface& b ) { return worth( a ) > worth( b ); } );
                surfaces.resize( size_t( kMaxSurfaces ) );
            }
        }

        Paths Reflect( const geo::World& world, const std::vector<AcousticMaterial>& materials, const std::vector<Surface>& surfaces, Vec3 listener, Vec3 source, const Clear& clear )
        {
            Paths out;
            const float straight = Length( source - listener );
            struct Candidate { const Surface* s; Vec3 image; float length, share; };
            std::vector<Candidate> candidates;
            candidates.reserve( surfaces.size() );
            for ( const Surface& s : surfaces )
            {
                const float ds = Dot( s.normal, source ) - s.dist, dl = Dot( s.normal, listener ) - s.dist;
                if ( ds < 1.0f || dl < 1.0f ) continue;   // behind it, or on it: no bounce to tell apart
                const Vec3 image = source - s.normal * ( 2.0f * ds );
                const float length = Length( image - listener );
                const float excess = UnitsToMetres( length - straight );
                if ( excess < kMinExcess || excess > kMaxExcess ) continue;
                candidates.push_back( { &s, image, length, dl / ( dl + ds ) } );
            }
            std::sort( candidates.begin(), candidates.end(), []( const Candidate& a, const Candidate& b ) { return a.length < b.length; } );
            int tried = 0;
            for ( const Candidate& c : candidates )
            {
                if ( out.count == kMaxPaths || ++tried > 14 ) break;
                const Surface& s = *c.s;
                const Vec3 way = ( c.image - listener ) * ( 1.0f / c.length );
                const Vec3 at = listener + ( c.image - listener ) * c.share;
                // The mirror point must be on the surface itself: a line there and a little past it
                // hits this plane, not a window, a doorway or the end of the wall.
                const float past = Length( at - listener ) + 8.0f;
                const Hit h = Trace( world, listener, listener + way * past );
                if ( !h.valid || Dot( h.normal, s.normal ) < 0.99f ) continue;
                if ( std::fabs( Dot( s.normal, listener + way * ( past * h.t ) ) - s.dist ) > 2.0f ) continue;
                const AcousticMaterial* m = MaterialOf( world, materials, h.surface );
                if ( !m || Swallows( *m ) ) continue;
                // Both legs clear, a unit off the surface; the last 8 units to the sound don't count
                // (the thing that makes it is there).
                const Vec3 off = at + s.normal;
                const Vec3 leg = source - off;
                const float legLength = Length( leg );
                const Vec3 beside = off + leg * std::max( 0.5f, 1.0f - 8.0f / std::max( 8.0f, legLength ) );
                if ( !clear( listener, off ) || !clear( off, beside ) ) continue;
                // What comes back as from a mirror: not absorbed, not scattered (the rooms' reverb has that).
                const float kept = 1.0f - std::clamp( m->scattering, 0.0f, 1.0f );
                Path& p = out.paths[ out.count ];
                p.normal = s.normal;
                p.dist = s.dist;
                p.low = std::sqrt( kept * std::clamp( 1.0f - m->absorption[ 0 ], 0.0f, 1.0f ) );
                p.mid = std::sqrt( kept * std::clamp( 1.0f - m->absorption[ 1 ], 0.0f, 1.0f ) );
                p.high = std::sqrt( kept * std::clamp( 1.0f - m->absorption[ 2 ], 0.0f, 1.0f ) );
                if ( p.mid > 0.05f ) out.count++;
            }
            return out;
        }

        float Gain( float straight, float length, int soundLevel, const DistanceSettings& settings )
        {
            if ( soundLevel <= 0 ) return 0.0f;
            const float from = std::max( 1.0f, straight );
            length = std::max( from, length );
            const float fadeFrom = DistanceFade( from, soundLevel, settings );
            if ( fadeFrom <= 1e-6f ) return 0.0f;
            const float spread = DistanceGain( from, soundLevel, settings ) / fadeFrom * from / length * DistanceFade( length, soundLevel, settings );
            return std::min( spread, DistanceGain( length, soundLevel, settings ) );
        }
    }

    //
    // The ten directions.
    //

    namespace
    {
        constexpr int kRound = 8;                 // directions round you, 45 degrees apart; then up and down
        constexpr int kRingBlocks = 4;            // blocks the HRTF filters ring on
        constexpr float kAirHighDbPerMetre = 0.158f;   // Steam Audio's default air absorption above 8 kHz (0.0182 / m)

        Vec3 DirectionOf( int k )
        {
            if ( k == kRound ) return { 0.0f, 0.0f, 1.0f };
            if ( k == kRound + 1 ) return { 0.0f, 0.0f, -1.0f };
            const float a = 6.2831853f * float( k ) / float( kRound );
            return { std::cos( a ), std::sin( a ), 0.0f };
        }
    }

    // Mostly the nearest direction alone: two HRTFs of one sound added up comb each other, so they
    // only blend in a narrow band between them.
    void EarlyBus::Shares( Vec3 d, float w[ kDirections ] )
    {
        std::fill( w, w + kDirections, 0.0f );
        const float elevation = std::asin( std::clamp( d.z, -1.0f, 1.0f ) ) / 1.5707963f;   // -1 .. 1
        const float v = std::clamp( ( std::fabs( elevation ) - 0.5f ) / 0.12f + 0.5f, 0.0f, 1.0f );
        const float level = std::cos( v * 1.5707963f ), upright = std::sin( v * 1.5707963f );
        if ( upright > 1e-3f ) w[ d.z > 0.0f ? kRound : kRound + 1 ] = upright;
        if ( level <= 1e-3f ) return;
        float a = std::atan2( d.y, d.x ) / 6.2831853f * float( kRound );
        if ( a < 0.0f ) a += float( kRound );
        const int k = int( a ) % kRound;
        const float f = std::clamp( ( a - std::floor( a ) - 0.5f ) / 0.2f + 0.5f, 0.0f, 1.0f );
        w[ k ] += level * std::cos( f * 1.5707963f );
        w[ ( k + 1 ) % kRound ] += level * std::sin( f * 1.5707963f );
    }

    bool EarlyBus::Init( IPLContext context, IPLHRTF hrtf, int sampleRate, int frameSize )
    {
        std::fill( m_fed, m_fed + kDirections, false );
        std::fill( m_ringing, m_ringing + kDirections, 0 );
        m_context = context;
        m_hrtf = hrtf;
        m_frameSize = frameSize;
        IPLAudioSettings audio{ sampleRate, frameSize };
        IPLBinauralEffectSettings settings{ hrtf };
        for ( int k = 0; k < kDirections; k++ )
            if ( iplBinauralEffectCreate( context, &audio, &settings, &m_binaural[ k ] ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( context, 1, frameSize, &m_in[ k ] ) != IPL_STATUS_SUCCESS ) return false;
        return AllocateSilent( context, 2, frameSize, &m_out ) == IPL_STATUS_SUCCESS;
    }

    void EarlyBus::Shutdown()
    {
        for ( int k = 0; k < kDirections; k++ )
        {
            if ( m_binaural[ k ] ) iplBinauralEffectRelease( &m_binaural[ k ] );
            if ( m_in[ k ].data ) iplAudioBufferFree( m_context, &m_in[ k ] );
            m_binaural[ k ] = nullptr;
            m_in[ k ] = {};
        }
        if ( m_out.data ) iplAudioBufferFree( m_context, &m_out );
        m_out = {};
        m_context = nullptr;
    }

    void EarlyBus::Begin()
    {
        for ( int k = 0; k < kDirections; k++ )
        {
            if ( m_fed[ k ] ) std::fill( m_in[ k ].data[ 0 ], m_in[ k ].data[ 0 ] + m_frameSize, 0.0f );
            m_fed[ k ] = false;
        }
    }

    void EarlyBus::Add( const float* x, const float from[ kDirections ], const float to[ kDirections ] )
    {
        for ( int k = 0; k < kDirections; k++ )
        {
            if ( from[ k ] <= 0.0f && to[ k ] <= 0.0f ) continue;
            float* sum = m_in[ k ].data[ 0 ];
            const float start = from[ k ], step = ( to[ k ] - start ) / float( m_frameSize );
            for ( int i = 0; i < m_frameSize; i++ ) sum[ i ] += x[ i ] * ( start + step * float( i + 1 ) );
            m_fed[ k ] = true;
        }
    }

    void EarlyBus::Render( const ListenerState& listener, bool hrtf, float blend, float* left, float* right )
    {
        for ( int k = 0; k < kDirections; k++ )
        {
            if ( m_fed[ k ] ) m_ringing[ k ] = kRingBlocks;
            else if ( m_ringing[ k ] <= 0 ) continue;
            else m_ringing[ k ]--;
            const float* in = m_in[ k ].data[ 0 ];   // silence when nothing fed it (Begin cleared it)
            if ( !hrtf )
            {
                for ( int i = 0; i < m_frameSize; i++ )
                {
                    left[ i ] += in[ i ] * 0.70710678f;
                    right[ i ] += in[ i ] * 0.70710678f;
                }
                continue;
            }
            IPLBinauralEffectParams p{};
            p.direction = iplCalculateRelativeDirection( m_context, ToSteamAudioPoint( listener.position + DirectionOf( k ) * 100.0f ), ToSteamAudioPoint( listener.position ),
                ToSteamAudioDirection( listener.forward ), ToSteamAudioDirection( listener.up ) );
            p.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
            p.spatialBlend = blend;
            p.hrtf = m_hrtf;
            p.peakDelays = nullptr;
            iplBinauralEffectApply( m_binaural[ k ], &p, &m_in[ k ], &m_out );
            for ( int i = 0; i < m_frameSize; i++ )
            {
                left[ i ] += m_out.data[ 0 ][ i ];
                right[ i ] += m_out.data[ 1 ][ i ];
            }
        }
    }

    void EarlyBus::Reset()
    {
        for ( int k = 0; k < kDirections; k++ )
        {
            if ( m_binaural[ k ] ) iplBinauralEffectReset( m_binaural[ k ] );
            if ( m_in[ k ].data ) std::fill( m_in[ k ].data[ 0 ], m_in[ k ].data[ 0 ] + m_frameSize, 0.0f );
            m_fed[ k ] = false;
            m_ringing[ k ] = 0;
        }
    }

    //
    // One voice.
    //

    void EarlyVoice::Init( int sampleRate, int frameSize )
    {
        m_sampleRate = sampleRate;
        m_frameSize = frameSize;
        m_line.assign( size_t( kLine ), 0.0f );
        m_out.assign( size_t( frameSize ), 0.0f );
        m_dirty = false;
        Start();
    }

    void EarlyVoice::Start()
    {
        if ( m_dirty ) std::fill( m_line.begin(), m_line.end(), 0.0f );
        m_dirty = false;
        m_written = 0;
        m_base = -1.0f;
        for ( Tap& t : m_taps ) t = Tap{};
    }

    int EarlyVoice::TailBlocks() const
    {
        float longest = 0.0f;
        for ( const Tap& t : m_taps )
            if ( t.used && t.gain > 1e-4f ) longest = std::max( longest, t.delay );
        return longest > 0.0f ? int( std::ceil( longest / float( m_frameSize ) ) ) + 1 : 0;
    }

    float EarlyVoice::Process( const Block& block, const early::Paths* paths, EarlyBus& bus )
    {
        constexpr int64_t mask = kLine - 1;
        const int n = m_frameSize;
        const float rate = float( m_sampleRate );
        for ( int i = 0; i < n; i++ ) m_line[ size_t( ( m_written + i ) & mask ) ] = block.in[ i ];
        m_dirty = true;

        // This result's bounces: those already playing go on, new ones take a free place.
        bool wanted[ kTaps ] = {};
        for ( int k = 0; paths && k < paths->count; k++ )
        {
            const early::Path& p = paths->paths[ k ];
            const float away = Dot( p.normal, block.listener ) - p.dist;
            int at = -1;
            for ( int t = 0; t < kTaps && at < 0; t++ )
                if ( m_taps[ t ].used && !wanted[ t ] && Dot( m_taps[ t ].normal, p.normal ) > 0.999f &&
                     std::fabs( Dot( m_taps[ t ].normal, block.listener ) - m_taps[ t ].dist - away ) < 4.0f ) at = t;
            for ( int t = 0; t < kTaps && at < 0; t++ )
                if ( !m_taps[ t ].used ) { m_taps[ t ] = Tap{}; at = t; }
            if ( at < 0 ) continue;   // every place still fading out: with the next block
            Tap& tap = m_taps[ at ];
            tap.used = true;
            tap.normal = p.normal;
            tap.dist = p.dist;
            tap.low = p.low;
            tap.mid = p.mid;
            tap.high = p.high;
            wanted[ at ] = true;
        }

        const float baseStart = m_base < 0.0f ? block.gain : m_base;
        m_base = block.gain;
        const float easeGain = 1.0f - std::exp( -float( n ) / ( rate * 0.015f ) );
        const float easeDelay = 1.0f - std::exp( -float( n ) / ( rate * 0.03f ) );
        const float trebleCoefficient = Shelf::Coefficient( 5000.0f, m_sampleRate ), bassCoefficient = Shelf::Coefficient( 1000.0f, m_sampleRate );
        float energy = 0.0f;
        for ( int t = 0; t < kTaps; t++ )
        {
            Tap& tap = m_taps[ t ];
            if ( !tap.used ) continue;
            // The sound mirrored in the plane, from where both are now.
            const float ds = Dot( tap.normal, block.source ) - tap.dist, dl = Dot( tap.normal, block.listener ) - tap.dist;
            const Vec3 to = block.source - tap.normal * ( 2.0f * ds ) - block.listener;
            const float units = std::sqrt( Dot( to, to ) );
            const float length = UnitsToMetres( units );
            const float excess = length - block.straight;
            float target = 0.0f;
            if ( wanted[ t ] && ds > 0.0f && dl > 0.0f )
            {
                float in = std::clamp( ( excess - early::kMinExcess ) / ( early::kFullExcess - early::kMinExcess ), 0.0f, 1.0f );
                in = in * in * ( 3.0f - 2.0f * in );
                const float out = std::clamp( ( early::kMaxExcess - excess ) / 4.0f, 0.0f, 1.0f );
                target = early::Gain( block.straight, length, block.level, *block.distance ) * tap.mid * in * out;
            }
            const float wantedDelay = std::clamp( std::round( excess / kSpeedOfSound * rate ), 1.0f, float( kLine - 2 * n - 4 ) );
            float d0 = tap.delay, g0 = tap.gain;
            float shares[ EarlyBus::kDirections ], before[ EarlyBus::kDirections ];
            EarlyBus::Shares( units > 1.0f ? to * ( 1.0f / units ) : tap.normal * -1.0f, shares );
            for ( int k = 0; k < EarlyBus::kDirections; k++ )
            {
                before[ k ] = d0 < 0.0f ? shares[ k ] : tap.shares[ k ];
                tap.shares[ k ] = before[ k ] + ( shares[ k ] - before[ k ] ) * easeGain;
                if ( shares[ k ] <= 0.0f && tap.shares[ k ] < 1e-3f ) tap.shares[ k ] = 0.0f;
            }
            if ( d0 < 0.0f )
            {
                // New. The sound hasn't bounced yet (its start is still on the way): the echo is there
                // from its first sample. Else it fades in.
                d0 = wantedDelay;
                g0 = float( m_written ) <= d0 ? target : 0.0f;
            }
            float d1 = d0;
            if ( std::fabs( wantedDelay - d0 ) > 0.01f * rate ) target = 0.0f;   // a jump (a teleport): fade out, then start again there
            else
            {
                const float limit = 0.2f * float( n );
                d1 = d0 + std::clamp( ( wantedDelay - d0 ) * easeDelay, -limit, limit );
                if ( std::fabs( wantedDelay - d1 ) < 0.5f ) d1 = wantedDelay;    // whole samples at rest: no interpolation, no loss of treble
            }
            float g1 = g0 + ( target - g0 ) * easeGain;
            if ( target <= 0.0f && g1 < 1e-4f ) g1 = 0.0f;
            tap.delay = d1;
            tap.gain = g1;
            energy += g1 * g1;

            const float a0 = g0 * baseStart, a1 = g1 * m_base;
            if ( a0 > 1e-6f || a1 > 1e-6f )
            {
                float* out = m_out.data();
                const float step = ( a1 - a0 ) / float( n );
                if ( d0 == d1 && d0 == std::floor( d0 ) )
                {
                    const int64_t from = m_written - int64_t( d0 );
                    for ( int i = 0; i < n; i++ ) out[ i ] = m_line[ size_t( ( from + i ) & mask ) ] * ( a0 + step * float( i + 1 ) );
                }
                else
                {
                    const float turn = ( d1 - d0 ) / float( n );
                    for ( int i = 0; i < n; i++ )
                    {
                        const float back = d0 + turn * float( i + 1 );
                        const int whole = int( back );
                        const float part = back - float( whole );
                        const int64_t at = m_written + i - whole;
                        const float x = m_line[ size_t( at & mask ) ] * ( 1.0f - part ) + m_line[ size_t( ( at - 1 ) & mask ) ] * part;
                        out[ i ] = x * ( a0 + step * float( i + 1 ) );
                    }
                }
                const float ratio = tap.mid > 1e-4f ? std::clamp( tap.high / tap.mid, 0.05f, 1.0f ) : 1.0f;
                const float trebleDb = 20.0f * std::log10( ratio ) - ( block.air ? kAirHighDbPerMetre * length : 0.0f );
                tap.treble.Process( out, n, trebleCoefficient, std::max( -30.0f, trebleDb ), true );
                // Carpet and curtains leave the bass (0.3 dB is nothing: most walls don't need it).
                const float bassDb = tap.mid > 1e-4f && tap.low > 1e-4f ? std::clamp( 20.0f * std::log10( tap.low / tap.mid ), -12.0f, 12.0f ) : 0.0f;
                if ( std::fabs( bassDb ) > 0.3f ) tap.bass.Process( out, n, bassCoefficient, bassDb, false );
                bus.Add( out, before, tap.shares );
                for ( int i = 0; block.sum && i < n; i++ ) block.sum[ i ] += out[ i ];
            }
            if ( g1 <= 0.0f && target <= 0.0f )
            {
                if ( wanted[ t ] ) tap.delay = -1.0f;   // it jumped: from its new place next
                else tap = Tap{};
            }
        }
        m_written += n;
        return energy;
    }
}
