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
}
