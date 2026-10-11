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

namespace pbs
{
    constexpr float kMetresPerUnit = 0.0254f;
    constexpr float kSpeedOfSound = 343.0f;   // m/s at 20 °C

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

    inline float UnitsToMetres( float units ) { return units * kMetresPerUnit; }
}
