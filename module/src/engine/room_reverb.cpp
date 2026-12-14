#include "room_reverb.h"

#include <algorithm>
#include <cmath>
#include <complex>

namespace pbs
{
    namespace
    {
        constexpr float kSpread[ RoomReverb::kLines ] = { 0.55f, 0.66f, 0.78f, 0.89f, 1.0f, 1.13f, 1.27f, 1.42f };
        constexpr float kSignL[ RoomReverb::kLines ] = { 1, -1, 1, -1, 1, -1, 1, -1 };
        constexpr float kSignR[ RoomReverb::kLines ] = { 1, 1, -1, -1, 1, 1, -1, -1 };
        constexpr float kMaxBase = 0.09f;         // s: the longest base delay (a big hall)
        constexpr float kMaxJitter = 1.18f;       // 1 + 0.03 * 6
        constexpr float kAllpass[ 2 ] = { 0.0053f, 0.0089f };   // s
        constexpr float kBandHz[ 3 ] = { 400.0f, 2500.0f, 10000.0f };

        // The absorption filter's gain at angular frequency w (radians per sample):
        // |high + (mid - high) LP5 + (low - mid) LP1|, LP a one-pole lowpass a / (1 - (1 - a) / z).
        float FilterGain( float low, float mid, float high, float a1, float a5, float w )
        {
            const std::complex<float> zi = std::polar( 1.0f, -w );
            const std::complex<float> lp1 = a1 / ( 1.0f - ( 1.0f - a1 ) * zi );
            const std::complex<float> lp5 = a5 / ( 1.0f - ( 1.0f - a5 ) * zi );
            return std::abs( high + ( mid - high ) * lp5 + ( low - mid ) * lp1 );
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
        for ( int k = 0; k < 2; k++ ) m_ap[ size_t( k ) ].assign( size_t( NextPrime( int( kAllpass[ k ] * float( sampleRate ) ) ) ), 0.0f );
        m_lp1Coeff = 1.0f - std::exp( -6.2831853f * 1000.0f / float( sampleRate ) );
        m_lp5Coeff = 1.0f - std::exp( -6.2831853f * 5000.0f / float( sampleRate ) );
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
        // room flutters fast and a hall slowly; kept between 7 and 90 ms.
        const float base = std::clamp( meanFreePath / 343.0f, 0.007f, kMaxBase );
        const float jitter = 1.0f + 0.03f * float( seed % 7 );
        const float rate = float( m_rate );
        for ( int i = 0; i < kLines; i++ )
        {
            const size_t k = size_t( i );
            m_length[ k ] = std::min( NextPrime( std::max( 31, int( base * kSpread[ i ] * jitter * rate ) ) ), int( m_lines[ k ].size() ) );
            m_pos[ k ] = 0;
        }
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
        double mid2 = 0.0;
        for ( int i = 0; i < kLines; i++ )
        {
            const size_t k = size_t( i );
            // Per pass of this line: -60 dB per reverb time, per band. The crossover filters are
            // gentle, so each band's gain leaks into its neighbours: the gains are corrected until
            // the filter's response at each band's centre is the target (a few rounds converge).
            const float len = float( m_length[ k ] );
            float target[ 3 ], g[ 3 ];
            for ( int b = 0; b < 3; b++ ) g[ b ] = target[ b ] = std::pow( 10.0f, -3.0f * len / ( m_t60[ b ] * rate ) );
            for ( int round = 0; round < 6; round++ )
                for ( int b = 0; b < 3; b++ )
                {
                    const float actual = FilterGain( g[ 0 ], g[ 1 ], g[ 2 ], m_lp1Coeff, m_lp5Coeff, w[ b ] );
                    g[ b ] = std::clamp( g[ b ] * target[ b ] / std::max( 1e-6f, actual ), 0.0f, 0.99995f );
                }
            m_gainLow[ k ] = g[ 0 ];
            m_gainMid[ k ] = g[ 1 ];
            m_gainHigh[ k ] = g[ 2 ];
            const float midGain = FilterGain( g[ 0 ], g[ 1 ], g[ 2 ], m_lp1Coeff, m_lp5Coeff, w[ 1 ] );
            mid2 += double( midGain ) * midGain;
        }
        // Level: the lossless mixing matrix spreads the energy over the lines, so each pass keeps
        // the mean of the lines' squared gains, g2, of it; all passes together hold g2 / (1 - g2)
        // of what went in, and each output (signs over the lines, / sqrt 8) carries an eighth of
        // that. Normalised for the middle band. The estimate counts a little more than the network
        // keeps: measured 0.8 to 1.6 dB over five rooms from a dry box to a church
        // (pbs_soundmap_tests), so 1.2 dB is added back.
        mid2 /= double( kLines );
        const double energy = mid2 / ( double( kLines ) * std::max( 1e-6, 1.0 - mid2 ) );
        m_inputGain = float( 1.148 / std::sqrt( std::max( 1e-9, energy ) ) );
    }

    void RoomReverb::Reset()
    {
        for ( int i = 0; i < kLines; i++ ) std::fill( m_lines[ size_t( i ) ].begin(), m_lines[ size_t( i ) ].begin() + m_length[ size_t( i ) ], 0.0f );
        for ( auto& a : m_ap ) std::fill( a.begin(), a.end(), 0.0f );
        m_lp1.fill( 0.0f );
        m_lp5.fill( 0.0f );
        m_apPos.fill( 0 );
        m_energy = 0.0f;
    }

    void RoomReverb::Process( const float* in, float* outL, float* outR, int n )
    {
        if ( m_length[ 0 ] == 0 ) return;
        float energy = 0.0f;
        for ( int s = 0; s < n; s++ )
        {
            // Diffuse the input (two Schroeder allpasses).
            float x = in[ s ] * m_inputGain;
            for ( int k = 0; k < 2; k++ )
            {
                auto& buf = m_ap[ size_t( k ) ];
                int& p = m_apPos[ size_t( k ) ];
                const float delayed = buf[ size_t( p ) ];
                const float v = x + 0.6f * delayed;
                buf[ size_t( p ) ] = v;
                x = delayed - 0.6f * v;
                if ( ++p >= int( buf.size() ) ) p = 0;
            }
            // Read the lines, absorb per band, mix (Householder), write back with the input.
            float out[ kLines ];
            float sum = 0.0f;
            for ( int i = 0; i < kLines; i++ )
            {
                const size_t k = size_t( i );
                const float y = m_lines[ k ][ size_t( m_pos[ k ] ) ];
                m_lp1[ k ] += m_lp1Coeff * ( y - m_lp1[ k ] );
                m_lp5[ k ] += m_lp5Coeff * ( y - m_lp5[ k ] );
                out[ i ] = m_gainHigh[ k ] * y + ( m_gainMid[ k ] - m_gainHigh[ k ] ) * m_lp5[ k ] + ( m_gainLow[ k ] - m_gainMid[ k ] ) * m_lp1[ k ];
                sum += out[ i ];
            }
            const float householder = sum * ( 2.0f / float( kLines ) );
            float l = 0.0f, r = 0.0f;
            const float inject = x * 0.35355339f;   // 1 / sqrt(8)
            for ( int i = 0; i < kLines; i++ )
            {
                const size_t k = size_t( i );
                l += kSignL[ i ] * out[ i ];
                r += kSignR[ i ] * out[ i ];
                m_lines[ k ][ size_t( m_pos[ k ] ) ] = out[ i ] - householder + inject;
                if ( ++m_pos[ k ] >= m_length[ k ] ) m_pos[ k ] = 0;
            }
            l *= 0.35355339f;
            r *= 0.35355339f;
            outL[ s ] += l;
            outR[ s ] += r;
            energy += l * l + r * r + x * x;
        }
        // Rough "still ringing" measure (decays with the tail).
        m_energy = 0.9f * m_energy + energy / float( std::max( 1, n ) );
        // Round 14: a non-finite input would ring in the lines for good (and Silent() is false for
        // NaN, so the bus would never be let go): start clean instead.
        if ( !std::isfinite( m_energy ) ) Reset();
    }
}
