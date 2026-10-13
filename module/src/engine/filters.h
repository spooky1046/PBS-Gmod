#pragma once

// Small per-voice filters the engine applies itself, next to Steam Audio's effects (whose EQ
// has three fixed bands and only cuts).

#include <cmath>

namespace pbs
{
    // One-pole shelving filter: everything below (low shelf) or above (high shelf) the corner
    // frequency is boosted or cut by a gain; the other side is left as it is.
    struct Shelf
    {
        float state = 0.0f;

        void Reset() { state = 0.0f; }

        static float Coefficient( float hz, int sampleRate ) { return 1.0f - std::exp( -6.2831853f * hz / float( sampleRate ) ); }

        void Process( float* x, int n, float coefficient, float gainDb, bool high )
        {
            const float g = std::pow( 10.0f, gainDb / 20.0f ) - 1.0f;
            for ( int i = 0; i < n; i++ )
            {
                state += coefficient * ( x[ i ] - state );
                x[ i ] += g * ( high ? x[ i ] - state : state );
            }
        }
    };

    // Peaking (bell) filter, RBJ cookbook: a boost or dip of gainDb around hz, q wide.
    struct Bell
    {
        float x1 = 0, x2 = 0, y1 = 0, y2 = 0;

        void Reset() { x1 = x2 = y1 = y2 = 0.0f; }

        void Process( float* x, int n, float hz, float q, float gainDb, int sampleRate )
        {
            const float a = std::pow( 10.0f, gainDb / 40.0f );
            const float w = 6.2831853f * hz / float( sampleRate );
            const float alpha = std::sin( w ) / ( 2.0f * q );
            const float c = std::cos( w );
            const float a0 = 1.0f + alpha / a;
            const float b0 = ( 1.0f + alpha * a ) / a0, b1 = -2.0f * c / a0, b2 = ( 1.0f - alpha * a ) / a0;
            const float a1 = -2.0f * c / a0, a2 = ( 1.0f - alpha / a ) / a0;
            for ( int i = 0; i < n; i++ )
            {
                const float y = b0 * x[ i ] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                x2 = x1; x1 = x[ i ];
                y2 = y1; y1 = y;
                x[ i ] = y;
            }
        }
    };
}
