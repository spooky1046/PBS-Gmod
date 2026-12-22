#pragma once

// The only place that converts between Source and Steam Audio space (plan A10.1).
//
// Source:      X forward, Y left, Z up, 1 unit = 1 inch (hypothesis H-15, validated by the
//              scale test).
// Steam Audio: right-handed, +X right, +Y up, -Z ahead, metres.
//
// So: sa = s * ( -y, z, -x ) with s = 0.0254 m per unit.

#include "types.h"

#include <phonon.h>

#include <algorithm>

namespace pbs
{
    constexpr float kMetresPerUnit = 0.0254f;
    constexpr float kSpeedOfSound = 343.0f;   // m/s at 20 °C
    // What the air takes of a sound's energy per metre (ISO 9613-1, 20 °C, 50 % humidity) at the bands'
    // centres, 400 Hz, 2.5 kHz and 10 kHz. Everything that rings in a room uses these. (Until beta13
    // the values for 250 Hz, 1 kHz and 4 kHz: the treble of a hard hall hung on three times too long.)
    constexpr float kAirEnergyPerMetre[ 3 ] = { 0.00052f, 0.0031f, 0.037f };

    inline IPLVector3 ToSteamAudioPoint( Vec3 v )
    {
        return { -v.y * kMetresPerUnit, v.z * kMetresPerUnit, -v.x * kMetresPerUnit };
    }

    // Directions and velocities use the same axis mapping; velocities are scaled to m/s.
    inline IPLVector3 ToSteamAudioDirection( Vec3 v )
    {
        return { -v.y, v.z, -v.x };
    }

    inline IPLVector3 ToSteamAudioVelocity( Vec3 v )
    {
        return ToSteamAudioPoint( v );
    }

    // iplAudioBufferAllocate, silent. Steam Audio hands the memory over as it was left, and a buffer
    // that is added to (or only cleared once used) plays that: a click at up to 100 times full level
    // (beta10's first bounces). Allocate every audio buffer with this.
    inline IPLerror AllocateSilent( IPLContext context, int channels, int samples, IPLAudioBuffer* buffer )
    {
        const IPLerror error = iplAudioBufferAllocate( context, channels, samples, buffer );
        if ( error == IPL_STATUS_SUCCESS )
            for ( int c = 0; c < channels; c++ ) std::fill( buffer->data[ c ], buffer->data[ c ] + samples, 0.0f );
        return error;
    }

    inline float UnitsToMetres( float units ) { return units * kMetresPerUnit; }
}
