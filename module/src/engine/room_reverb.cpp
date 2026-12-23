#include "room_reverb.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <xmmintrin.h>

namespace pbs
{
    namespace
    {
        constexpr float kShare = 0.25f;           // 1 / sqrt( kLines )
        // The lines' lengths against the base delay, and the signs they are fed, mixed and heard
        // with, found by a search for the least repeats in the tail.
        constexpr float kSpread[ RoomReverb::kLines ] = { 0.55f, 0.60f, 0.655f, 0.71f, 0.765f, 0.825f, 0.885f, 0.945f, 1.0f, 1.06f, 1.12f, 1.18f, 1.24f, 1.305f, 1.375f, 1.45f };
        constexpr float kSignL[ RoomReverb::kLines ] = { 1, -1, 1, -1, -1, -1, -1, 1, 1, 1, 1, -1, -1, -1, 1, 1 };
        constexpr float kSignR[ RoomReverb::kLines ] = { -1, -1, -1, 1, -1, -1, 1, 1, 1, -1, 1, 1, -1, 1, -1, 1 };
        constexpr float kFlip[ RoomReverb::kLines ] = { 1, -1, 1, 1, -1, 1, -1, 1, -1, 1, 1, 1, -1, 1, 1, -1 };
        constexpr float kIn[ RoomReverb::kLines ] = { 1, 1, -1, 1, 1, -1, -1, 1, 1, -1, -1, -1, -1, 1, 1, -1 };
        constexpr float kMaxBase = 0.115f;        // s: the longest base delay (a big hall)
        constexpr float kMaxJitter = 1.18f;       // 1 + 0.03 * 6
        constexpr float kAllpass[ 4 ] = { 0.0031f, 0.0053f, 0.0089f, 0.0137f };   // s
        constexpr float kAllpassAll = 0.031f;     // s: together
        constexpr float kAllpassShare = 0.6f;     // ... at most this much of one crossing of the room
        constexpr float kBandHz[ 3 ] = { 400.0f, 2500.0f, 10000.0f };

        constexpr int kChunk = 256;
        // The sign with which line i is fed at place t (0 or kTaps: its start, kIn).
        float TapSign( int i, int t ) { return ( ( uint32_t( i * 37 + t * 101 + 11 ) * 2654435761u ) >> 31 ) ? -1.0f : 1.0f; }

        // The absorption filter's gain at angular frequency w (radians per sample):
        // |high + (mid - high) LP5^2 + (low - mid) LP1|, LP a one-pole lowpass a / (1 - (1 - a) / z).
        float FilterGain( float low, float mid, float high, float a1, float a5, float w )
        {
            const std::complex<float> zi = std::polar( 1.0f, -w );
            const std::complex<float> lp1 = a1 / ( 1.0f - ( 1.0f - a1 ) * zi );
            const std::complex<float> lp5 = a5 / ( 1.0f - ( 1.0f - a5 ) * zi );
            return std::abs( high + ( mid - high ) * lp5 * lp5 + ( low - mid ) * lp1 );
        }
    }

    void RoomReverb::Init( int sampleRate )
    {
        m_rate = sampleRate;
        m_maxLine = int( kMaxBase * kSpread[ kLines - 1 ] * kMaxJitter * float( sampleRate ) ) + 1;
        // Primes up to past the longest line (gaps between primes this small are under 100).
        const int limit = m_maxLine + 256;
        m_composite.assign( size_t( limit ), 0 );
        m_composite[ 0 ] = m_composite[ 1 ] = 1;
        for ( int p = 2; p * p < limit; p++ )
            if ( !m_composite[ size_t( p ) ] )
                for ( int q = p * p; q < limit; q += p ) m_composite[ size_t( q ) ] = 1;
        for ( auto& line : m_lines ) line.assign( size_t( limit ), 0.0f );
        for ( int k = 0; k < 4; k++ ) m_ap[ size_t( k ) ].assign( size_t( NextPrime( int( kAllpass[ k ] * float( sampleRate ) ) ) ), 0.0f );
        m_lp1Coeff = 1.0f - std::exp( -6.2831853f * 1000.0f / float( sampleRate ) );
        // (Up to beta13 one lowpass at 5 kHz: that gentle a filter takes 2.5 kHz down with the treble, and a
        // hangar whose middle rings 5 s and its treble 1 s got 3.9 s there. One at 8 kHz let 8 to 10 kHz
        // ring half as long again as the air does. Two after each other at 10 kHz follow the air, whose
        // loss grows with the square of the frequency, within a tenth up to 8 kHz.)
        m_lp5Coeff = 1.0f - std::exp( -6.2831853f * 10000.0f / float( sampleRate ) );
        m_earsCoeff = EarsAlike::Coefficient( sampleRate );
        m_length.fill( 0 );
    }

    int RoomReverb::NextPrime( int n ) const
    {
        const int limit = int( m_composite.size() );
        n = std::max( 2, n );
        while ( n < limit && m_composite[ size_t( n ) ] ) n++;
        return std::min( n, limit - 1 );
    }

    void RoomReverb::Configure( int sampleRate, const float reverbTime[ 3 ], float meanFreePath, uint32_t seed )
    {
        if ( sampleRate != m_rate || m_composite.empty() ) Init( sampleRate );
        Configure( reverbTime, meanFreePath, seed );
    }

    void RoomReverb::Configure( const float reverbTime[ 3 ], float meanFreePath, uint32_t seed )
    {
        if ( m_composite.empty() ) return;   // Init first
        for ( int b = 0; b < 3; b++ ) m_t60[ b ] = std::clamp( reverbTime[ b ], 0.05f, 12.0f );
        // Delays around the time sound takes to cross the room once (mean free path), so a small
        // room flutters fast and a hall slowly; but all lines together at least 0.15 of the longest
        // reverb time, or a small room that rings long (a tiled bathroom) has too few resonances and
        // sounds like metal. Kept between 7 and 115 ms.
        const float longest = std::max( { m_t60[ 0 ], m_t60[ 1 ], m_t60[ 2 ] } );
        const float base = std::clamp( std::max( meanFreePath / 343.0f, 0.15f * longest / float( kLines ) ), 0.007f, kMaxBase );
        const float jitter = 1.0f + 0.03f * float( seed % 7 );
        const float rate = float( m_rate );
        for ( int i = 0; i < kLines; i++ )
        {
            const size_t k = size_t( i );
            m_length[ k ] = std::min( NextPrime( std::max( 31, int( base * kSpread[ i ] * jitter * rate ) ) ), int( m_lines[ k ].size() ) );
            m_pos[ k ] = 0;
        }
        const float crossing = std::max( 0.002f, meanFreePath / 343.0f );
        m_taps = std::clamp( int( std::lround( base / crossing ) ), 1, kTaps );
        m_chunk = kChunk;
        for ( int i = 0; i < kLines; i++ )
            for ( int t = 1; t < m_taps; t++ )
            {
                m_tapAt[ size_t( i ) ][ size_t( t ) ] = m_length[ size_t( i ) ] * t / m_taps;
                m_chunk = std::min( m_chunk, std::max( 1, m_length[ size_t( i ) ] / m_taps ) );
            }
        const float scale = std::min( 1.0f, kAllpassShare * crossing / kAllpassAll );
        for ( int k = 0; k < 4; k++ ) m_apLength[ size_t( k ) ] = std::min( NextPrime( std::max( 2, int( kAllpass[ k ] * scale * rate ) ) ), int( m_ap[ size_t( k ) ].size() ) );
        SetGains();
        Reset();
    }

    void RoomReverb::Retune( const float reverbTime[ 3 ] )
    {
        if ( m_composite.empty() || m_length[ 0 ] == 0 ) return;
        for ( int b = 0; b < 3; b++ ) m_t60[ b ] = std::clamp( reverbTime[ b ], 0.05f, 12.0f );
        SetGains();
    }

    void RoomReverb::SetGains()
    {
        const float rate = float( m_rate );
        float w[ 3 ];
        for ( int b = 0; b < 3; b++ ) w[ b ] = 6.2831853f * std::min( kBandHz[ b ], 0.45f * rate ) / rate;
        double mid2 = 0.0, first2 = 0.0, begins = 0.0;
        const float share = kShare / std::sqrt( float( m_taps ) );
        for ( int i = 0; i < kLines; i++ )
        {
            const size_t k = size_t( i );
            // Per pass of this line: -60 dB per reverb time, per band. The crossover filters are
            // gentle, so each band's gain leaks into its neighbours: the gains are corrected until
            // the filter's response at each band's centre is the target (a few rounds converge).
            const float len = float( m_length[ k ] );
            begins += double( len ) / double( 2 * m_taps * kLines );
            float target[ 3 ], g[ 3 ];
            for ( int b = 0; b < 3; b++ ) g[ b ] = target[ b ] = std::pow( 10.0f, -3.0f * len / ( m_t60[ b ] * rate ) );
            for ( int round = 0; round < 6; round++ )
                for ( int b = 0; b < 3; b++ )
                {
                    const float actual = FilterGain( g[ 0 ], g[ 1 ], g[ 2 ], m_lp1Coeff, m_lp5Coeff, w[ b ] );
                    g[ b ] = std::clamp( g[ b ] * target[ b ] / std::max( 1e-6f, actual ), 0.0f, 0.99995f );
                }
            m_take[ k ] = g[ 2 ];
            m_take5[ k ] = g[ 1 ] - g[ 2 ];
            m_take1[ k ] = g[ 0 ] - g[ 1 ];
            const float midGain = FilterGain( g[ 0 ], g[ 1 ], g[ 2 ], m_lp1Coeff, m_lp5Coeff, w[ 1 ] );
            mid2 += double( midGain ) * midGain;
            // Fed at several places: what goes in halfway has only half the line's loss before it, so it
            // goes in stronger by the other half.
            for ( int t = 1; t < m_taps; t++ )
            {
                const float part = std::pow( std::max( 1e-3f, midGain ), float( t ) / float( m_taps ) );
                m_tapGain[ k ][ size_t( t ) ] = share * TapSign( i, t ) * part / std::max( 1e-3f, midGain );
                first2 += double( part ) * part;
            }
            first2 += double( midGain ) * midGain;
        }
        // Level: the lossless mixing matrix spreads the energy over the lines, so each pass keeps
        // the mean of the lines' squared gains, g2, of it; all passes together hold g2 / (1 - g2)
        // of what went in, and each output (signs over the lines, / 4) carries a sixteenth of that.
        // Normalised for the middle band. The estimate counts a little more than the network keeps:
        // measured -0.1 to 0.6 dB over five rooms from a dry box to a church (pbs_soundmap_tests), so
        // 0.3 dB is added back.
        mid2 /= double( kLines );
        first2 /= double( kLines ) * double( m_taps );   // (what comes out the first time; the same as mid2 when fed at the start only)
        const double energy = first2 / ( double( kLines ) * std::max( 1e-6, 1.0 - mid2 ) );
        m_inputGain = float( 1.035 / std::sqrt( std::max( 1e-9, energy ) ) );
        if ( m_fromTheSound )
        {
            for ( int n : m_apLength ) begins += double( n );
            m_inputGain *= float( std::exp( -0.5 * 13.8155 / m_t60[ 1 ] * begins / rate ) );
        }
    }

    void RoomReverb::Reset()
    {
        for ( int i = 0; i < kLines; i++ ) std::fill( m_lines[ size_t( i ) ].begin(), m_lines[ size_t( i ) ].begin() + m_length[ size_t( i ) ], 0.0f );
        for ( int k = 0; k < 4; k++ ) std::fill( m_ap[ size_t( k ) ].begin(), m_ap[ size_t( k ) ].begin() + m_apLength[ size_t( k ) ], 0.0f );
        m_lp1.fill( 0.0f );
        m_lp5.fill( 0.0f );
        m_lp5b.fill( 0.0f );
        m_apPos.fill( 0 );
        m_ears.Reset();
        m_energy = 0.0f;
    }

    void RoomReverb::Process( const float* in, float* outL, float* outR, int n, bool ears )
    {
        if ( m_length[ 0 ] == 0 ) return;
        float energy = 0.0f;
        const __m128 c1 = _mm_set1_ps( m_lp1Coeff ), c5 = _mm_set1_ps( m_lp5Coeff );
        const __m128 alternate = _mm_setr_ps( 1.0f, -1.0f, 1.0f, -1.0f ), halves = _mm_setr_ps( 1.0f, 1.0f, -1.0f, -1.0f );
        const float feed = kShare / std::sqrt( float( m_taps ) );
        float diffused[ kChunk ];
        for ( int from = 0; from < n; from += m_chunk )
        {
        const int count = std::min( m_chunk, n - from );
        // Diffuse the input (four Schroeder allpasses).
        for ( int s = 0; s < count; s++ ) diffused[ s ] = in[ from + s ] * m_inputGain;
        for ( int k = 0; k < 4; k++ )
        {
            float* buf = m_ap[ size_t( k ) ].data();
            const int length = m_apLength[ size_t( k ) ];
            int p = m_apPos[ size_t( k ) ];
            for ( int s = 0; s < count; s++ )
            {
                const float delayed = buf[ p ];
                const float v = diffused[ s ] + 0.6f * delayed;
                buf[ p ] = v;
                diffused[ s ] = delayed - 0.6f * v;
                if ( ++p >= length ) p = 0;
            }
            m_apPos[ size_t( k ) ] = p;
        }
        // Feed the lines along the way: a chunk is shorter than the way from one place to the next, so
        // nothing written here is read or written over before its time.
        for ( int i = 0; i < kLines && m_taps > 1; i++ )
        {
            const size_t k = size_t( i );
            float* line = m_lines[ k ].data();
            for ( int t = 1; t < m_taps; t++ )
            {
                const float g = m_tapGain[ k ][ size_t( t ) ];
                int at = m_pos[ k ] + m_tapAt[ k ][ size_t( t ) ];
                if ( at >= m_length[ k ] ) at -= m_length[ k ];
                const int run = std::min( count, m_length[ k ] - at );
                for ( int s = 0; s < run; s++ ) line[ at + s ] += diffused[ s ] * g;
                for ( int s = run; s < count; s++ ) line[ s - run ] += diffused[ s ] * g;
            }
        }
        for ( int s = 0; s < count; s++ )
        {
            const float x = diffused[ s ];
            // Read the lines, absorb per band, mix them evenly (a Hadamard matrix), write back with the
            // input. Four lines at a time.
            float y[ kLines ];
            for ( int i = 0; i < kLines; i++ ) y[ i ] = m_lines[ size_t( i ) ][ size_t( m_pos[ size_t( i ) ] ) ];
            __m128 v[ 4 ], left = _mm_setzero_ps(), right = _mm_setzero_ps();
            for ( int q = 0; q < 4; q++ )
            {
                const int i = q * 4;
                const __m128 in4 = _mm_loadu_ps( y + i );
                __m128 lp1 = _mm_loadu_ps( &m_lp1[ size_t( i ) ] ), lp5 = _mm_loadu_ps( &m_lp5[ size_t( i ) ] ), lp5b = _mm_loadu_ps( &m_lp5b[ size_t( i ) ] );
                lp1 = _mm_add_ps( lp1, _mm_mul_ps( c1, _mm_sub_ps( in4, lp1 ) ) );
                lp5 = _mm_add_ps( lp5, _mm_mul_ps( c5, _mm_sub_ps( in4, lp5 ) ) );
                _mm_storeu_ps( &m_lp1[ size_t( i ) ], lp1 );
                _mm_storeu_ps( &m_lp5[ size_t( i ) ], lp5 );
                lp5b = _mm_add_ps( lp5b, _mm_mul_ps( c5, _mm_sub_ps( lp5, lp5b ) ) );
                _mm_storeu_ps( &m_lp5b[ size_t( i ) ], lp5b );
                const __m128 o = _mm_add_ps( _mm_mul_ps( _mm_loadu_ps( &m_take[ size_t( i ) ] ), in4 ),
                    _mm_add_ps( _mm_mul_ps( _mm_loadu_ps( &m_take5[ size_t( i ) ] ), lp5b ), _mm_mul_ps( _mm_loadu_ps( &m_take1[ size_t( i ) ] ), lp1 ) ) );
                left = _mm_add_ps( left, _mm_mul_ps( o, _mm_loadu_ps( kSignL + i ) ) );
                right = _mm_add_ps( right, _mm_mul_ps( o, _mm_loadu_ps( kSignR + i ) ) );
                // Within the four: sums and differences of neighbours, then of pairs.
                const __m128 a = _mm_shuffle_ps( o, o, _MM_SHUFFLE( 2, 2, 0, 0 ) ), b = _mm_shuffle_ps( o, o, _MM_SHUFFLE( 3, 3, 1, 1 ) );
                const __m128 t = _mm_add_ps( a, _mm_mul_ps( b, alternate ) );   // o0+o1, o0-o1, o2+o3, o2-o3
                v[ q ] = _mm_add_ps( _mm_movelh_ps( t, t ), _mm_mul_ps( _mm_movehl_ps( t, t ), halves ) );
            }
            const __m128 s0 = _mm_add_ps( v[ 0 ], v[ 1 ] ), s1 = _mm_sub_ps( v[ 0 ], v[ 1 ] ), s2 = _mm_add_ps( v[ 2 ], v[ 3 ] ), s3 = _mm_sub_ps( v[ 2 ], v[ 3 ] );
            const __m128 mixed[ 4 ] = { _mm_add_ps( s0, s2 ), _mm_add_ps( s1, s3 ), _mm_sub_ps( s0, s2 ), _mm_sub_ps( s1, s3 ) };
            const __m128 inject = _mm_set1_ps( x * feed ), share = _mm_set1_ps( kShare );
            for ( int q = 0; q < 4; q++ )
                _mm_storeu_ps( y + q * 4, _mm_add_ps( _mm_mul_ps( _mm_mul_ps( mixed[ q ], share ), _mm_loadu_ps( kFlip + q * 4 ) ), _mm_mul_ps( inject, _mm_loadu_ps( kIn + q * 4 ) ) ) );
            for ( int i = 0; i < kLines; i++ )
            {
                const size_t k = size_t( i );
                m_lines[ k ][ size_t( m_pos[ k ] ) ] = y[ i ];
                if ( ++m_pos[ k ] >= m_length[ k ] ) m_pos[ k ] = 0;
            }
            const auto total = []( __m128 q ) { const __m128 t = _mm_add_ps( q, _mm_movehl_ps( q, q ) ); return _mm_cvtss_f32( _mm_add_ss( t, _mm_shuffle_ps( t, t, 1 ) ) ); };
            float l = total( left ) * kShare, r = total( right ) * kShare;
            if ( ears ) m_ears.Process( l, r, m_earsCoeff );
            outL[ from + s ] += l;
            outR[ from + s ] += r;
            energy += l * l + r * r + x * x;
        }
        }
        // Rough "still ringing" measure (decays with the tail).
        m_energy = 0.9f * m_energy + energy / float( std::max( 1, n ) );
        // Round 14: a non-finite input would ring in the lines for good (and Silent() is false for
        // NaN, so the bus would never be let go): start clean instead.
        if ( !std::isfinite( m_energy ) ) Reset();
    }
}
