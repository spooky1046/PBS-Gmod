#include "room_reverb.h"

#include <algorithm>
#include <cmath>

namespace pbs
{
    namespace
    {
        bool IsPrime( int n )
        {
            if ( n < 2 ) return false;
            for ( int d = 2; d * d <= n; d++ )
                if ( n % d == 0 ) return false;
            return true;
        }
        int NextPrime( int n )
        {
            while ( !IsPrime( n ) ) n++;
            return n;
        }

        constexpr float kSpread[ RoomReverb::kLines ] = { 0.55f, 0.66f, 0.78f, 0.89f, 1.0f, 1.13f, 1.27f, 1.42f };
        constexpr float kSignL[ RoomReverb::kLines ] = { 1, -1, 1, -1, 1, -1, 1, -1 };
        constexpr float kSignR[ RoomReverb::kLines ] = { 1, 1, -1, -1, 1, 1, -1, -1 };
        constexpr float kCrossoverHz = 1800.0f;   // between the mid and high bands
    }

    void RoomReverb::Configure( int sampleRate, const float reverbTime[ 3 ], float meanFreePath, uint32_t seed )
    {
        m_rate = sampleRate;
        for ( int b = 0; b < 3; b++ ) m_t60[ b ] = std::clamp( reverbTime[ b ], 0.05f, 12.0f );
        // Delays around the time sound takes to cross the room once (mean free path), so a small
        // room flutters fast and a hall slowly; kept between 7 and 90 ms.
        const float base = std::clamp( meanFreePath / 343.0f, 0.007f, 0.09f );
        const float jitter = 1.0f + 0.03f * float( seed % 7 );
        for ( int i = 0; i < kLines; i++ )
        {
            m_length[ size_t( i ) ] = NextPrime( std::max( 31, int( base * kSpread[ i ] * jitter * float( sampleRate ) ) ) );
            m_lines[ size_t( i ) ].assign( size_t( m_length[ size_t( i ) ] ), 0.0f );
            m_pos[ size_t( i ) ] = 0;
            // Per pass of this line: -60 dB per reverb time.
            m_gainLow[ size_t( i ) ] = std::pow( 10.0f, -3.0f * float( m_length[ size_t( i ) ] ) / ( m_t60[ 0 ] * float( sampleRate ) ) );
            m_gainHigh[ size_t( i ) ] = std::pow( 10.0f, -3.0f * float( m_length[ size_t( i ) ] ) / ( m_t60[ 2 ] * float( sampleRate ) ) );
            m_lpCoeff[ size_t( i ) ] = 1.0f - std::exp( -6.2831853f * kCrossoverHz / float( sampleRate ) );
            m_lp[ size_t( i ) ] = 0.0f;
        }
        const int ap[ 2 ] = { NextPrime( int( 0.0053f * float( sampleRate ) ) ), NextPrime( int( 0.0089f * float( sampleRate ) ) ) };
        for ( int k = 0; k < 2; k++ )
        {
            m_ap[ size_t( k ) ].assign( size_t( ap[ k ] ), 0.0f );
            m_apPos[ size_t( k ) ] = 0;
        }

        // Normalise: the impulse response's energy per output to 1, so a steady input of unit
        // power gives unit power out. Measured on this very network (up to 3 reverb times).
        m_inputGain = 1.0f;
        Reset();
        const int n = int( std::min( 6.0f, 3.0f * std::max( m_t60[ 0 ], m_t60[ 1 ] ) + 0.2f ) * float( sampleRate ) );
        std::vector<float> in( 512, 0.0f ), l( 512 ), r( 512 );
        double energy = 0.0;
        for ( int done = 0; done < n; done += 512 )
        {
            std::fill( l.begin(), l.end(), 0.0f );
            std::fill( r.begin(), r.end(), 0.0f );
            in[ 0 ] = done == 0 ? 1.0f : 0.0f;
            Process( in.data(), l.data(), r.data(), 512 );
            for ( int i = 0; i < 512; i++ ) energy += 0.5 * ( double( l[ size_t( i ) ] ) * l[ size_t( i ) ] + double( r[ size_t( i ) ] ) * r[ size_t( i ) ] );
        }
        m_inputGain = energy > 1e-12 ? float( 1.0 / std::sqrt( energy ) ) : 1.0f;
        Reset();
    }

    void RoomReverb::Reset()
    {
        for ( auto& line : m_lines ) std::fill( line.begin(), line.end(), 0.0f );
        for ( auto& a : m_ap ) std::fill( a.begin(), a.end(), 0.0f );
        m_lp.fill( 0.0f );
        m_energy = 0.0f;
    }

    void RoomReverb::Process( const float* in, float* outL, float* outR, int n )
    {
        if ( m_lines[ 0 ].empty() ) return;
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
            // Read the lines, absorb, mix (Householder), write back with the input.
            float out[ kLines ];
            float sum = 0.0f;
            for ( int i = 0; i < kLines; i++ )
            {
                const float y = m_lines[ size_t( i ) ][ size_t( m_pos[ size_t( i ) ] ) ];
                float& lp = m_lp[ size_t( i ) ];
                lp += m_lpCoeff[ size_t( i ) ] * ( y - lp );
                out[ i ] = m_gainHigh[ size_t( i ) ] * y + ( m_gainLow[ size_t( i ) ] - m_gainHigh[ size_t( i ) ] ) * lp;
                sum += out[ i ];
            }
            const float householder = sum * ( 2.0f / float( kLines ) );
            float l = 0.0f, r = 0.0f;
            const float inject = x * 0.35355339f;   // 1 / sqrt(8)
            for ( int i = 0; i < kLines; i++ )
            {
                l += kSignL[ i ] * out[ i ];
                r += kSignR[ i ] * out[ i ];
                m_lines[ size_t( i ) ][ size_t( m_pos[ size_t( i ) ] ) ] = out[ i ] - householder + inject;
                if ( ++m_pos[ size_t( i ) ] >= m_length[ size_t( i ) ] ) m_pos[ size_t( i ) ] = 0;
            }
            l *= 0.35355339f;
            r *= 0.35355339f;
            outL[ s ] += l;
            outR[ s ] += r;
            energy += l * l + r * r;
        }
        // Rough "still ringing" measure (decays with the tail).
        m_energy = 0.9f * m_energy + energy / float( std::max( 1, n ) );
    }
}
