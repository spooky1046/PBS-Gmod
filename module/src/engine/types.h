#pragma once

// Basic types shared by the engine. Positions and directions in this header are in
// Source units and Source axes (X forward, Y left, Z up) unless a name says otherwise;
// coords.h is the only place that converts to Steam Audio's space.

#include <cstdint>

namespace pbs
{
    struct Vec3
    {
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };

    inline Vec3 operator+( Vec3 a, Vec3 b ) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    inline Vec3 operator-( Vec3 a, Vec3 b ) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
    inline Vec3 operator*( Vec3 a, float s ) { return { a.x * s, a.y * s, a.z * s }; }
    inline float Dot( Vec3 a, Vec3 b ) { return a.x * b.x + a.y * b.y + a.z * b.z; }

    // The listener (the player's view). forward/up are unit vectors; velocity is in units/s.
    struct ListenerState
    {
        Vec3 position;
        Vec3 forward{ 1.0f, 0.0f, 0.0f };
        Vec3 up{ 0.0f, 0.0f, 1.0f };
        Vec3 velocity;
    };

    // Source sound characters that change how a file is spatialised (soundchars.h).
    enum SoundFlags : uint32_t
    {
        SOUND_DISTVARIANT = 1u << 0,    // '^' left = near, right = far
        SOUND_DRYMIX = 1u << 1,         // '#' no reverb send
        SOUND_OMNI = 1u << 2,           // '@' no direction
        SOUND_SPATIALSTEREO = 1u << 3,  // ')' spatialised stereo
        SOUND_DOPPLERSTEREO = 1u << 4,  // '>' left = incoming, right = outgoing
        SOUND_DIRECTIONAL = 1u << 5,    // '<' left = front, right = rear
        SOUND_OWNDOPPLER = 1u << 6,     // no character: the addon that plays it bends its pitch itself
        SOUND_CONTACT = 1u << 7,        // no character: a step or an impact, which goes into the floor too
    };

    using SoundId = uint32_t;
    using VoiceHandle = uint32_t;   // generation << 16 | slot; 0 is "no voice"

    constexpr VoiceHandle kNoVoice = 0;
}
