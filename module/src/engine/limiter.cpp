#include "limiter.h"

#include <algorithm>
#include <cmath>

namespace pbs
{
    void Limiter::Configure( int sampleRate, float ceilingDb, float lookaheadMs, float releaseMs )
    {
        m_ceiling = std::pow( 10.0f, std::min( 0.0f, ceilingDb ) / 20.0f );
        m_lookahead = std::max( 4, int( sampleRate * lookaheadMs / 1000.0f ) );
        m_releaseCoef = 1.0f - std::exp( -1.0f / ( sampleRate * releaseMs / 1000.0f ) );
        m_delayL.assign( m_lookahead, 0.0f );
        m_delayR.assign( m_lookahead, 0.0f );
        m_required.assign( m_lookahead, 1.0f );
        m_windowMin.assign( m_lookahead, 1.0f );
        Reset();
    }

    void Limiter::Reset()
    {
        std::fill( m_delayL.begin(), m_delayL.end(), 0.0f );
        std::fill( m_delayR.begin(), m_delayR.end(), 0.0f );
        std::fill( m_required.begin(), m_required.end(), 1.0f );
        std::fill( m_windowMin.begin(), m_windowMin.end(), 1.0f );
        m_windowMinSum = float( m_lookahead );
        m_pos = 0;
        m_gain = 1.0f;
        m_maxReduction = 1.0f;
        m_prevL = m_prevR = m_prev2L = m_prev2R = m_prev3L = m_prev3R = 0.0f;
    }

    // Estimate of the peak between the previous two samples (4-point midpoint interpolation),
    // a cheap stand-in for true-peak detection.
    static inline float MidPeak( float a, float b, float c, float d )
    {
        return std::fabs( ( -a + 9.0f * b + 9.0f * c - d ) * ( 1.0f / 16.0f ) );
    }

    void Limiter::Process( float* left, float* right, int frames )
    {
        const int n = m_lookahead;
        for ( int i = 0; i < frames; i++ )
        {
            const float inL = left[ i ];
            const float inR = right[ i ];

            float peak = std::max( std::fabs( inL ), std::fabs( inR ) );
            peak = std::max( peak, MidPeak( m_prev3L, m_prev2L, m_prevL, inL ) );
            peak = std::max( peak, MidPeak( m_prev3R, m_prev2R, m_prevR, inR ) );
            m_prev3L = m_prev2L; m_prev2L = m_prevL; m_prevL = inL;
            m_prev3R = m_prev2R; m_prev2R = m_prevR; m_prevR = inR;

            const float required = peak > m_ceiling ? m_ceiling / peak : 1.0f;
            m_required[ m_pos ] = required;

            // Minimum required gain over the look-ahead window.
            float windowMin = 1.0f;
            for ( int k = 0; k < n; k++ ) windowMin = std::min( windowMin, m_required[ k ] );

            // Average of the window minimums over the window (a linear ramp).
            m_windowMinSum += windowMin - m_windowMin[ m_pos ];
            m_windowMin[ m_pos ] = windowMin;
            const float target = std::min( 1.0f, m_windowMinSum / float( n ) );

            m_gain = target < m_gain ? target : m_gain + ( target - m_gain ) * m_releaseCoef;
            m_maxReduction = std::min( m_maxReduction, m_gain );

            // Output the sample that entered n - 1 samples ago.
            const int outPos = ( m_pos + 1 ) % n;
            const float outL = m_delayL[ outPos ] * m_gain;
            const float outR = m_delayR[ outPos ] * m_gain;
            m_delayL[ m_pos ] = inL;
            m_delayR[ m_pos ] = inR;

            left[ i ] = std::clamp( outL, -m_ceiling, m_ceiling );
            right[ i ] = std::clamp( outR, -m_ceiling, m_ceiling );
            m_pos = outPos;
        }
    }

    float Limiter::TakeMaxReductionDb()
    {
        const float db = 20.0f * std::log10( std::max( 1e-6f, m_maxReduction ) );
        m_maxReduction = 1.0f;
        return db;
    }
}
