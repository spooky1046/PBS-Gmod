#pragma once

// Distance model: how loud a sound is at a given distance, from its Source sound level.
//
// The sample files in games are normalised, so the level (Source's SNDLVL, roughly dB SPL
// near the source) decides how far a sound carries, not how loud it is up close:
//
//   gain = 1                         while d <= d0(level)
//   gain = (d0(level) / d)^rolloff   beyond that (rolloff 1 = -6 dB per doubling)
//   d0(level) = referenceMetres * 10^((level - 75) * levelCompression / 20)
//
// levelCompression = 1 is the physical relation; lower values squeeze the 75 dB footstep
// to 140 dB gunshot range the way games usually do. Sounds fade to silence before Source's
// own audible range (2000 / SNDLVL_TO_ATTN units, as in CPASAttenuationFilter), scaled by
// maxRangeScale. All parameters are settings; the defaults are a starting point to be
// matched against vanilla in the A/B calibration (M2c).

namespace pbs
{
    struct DistanceSettings
    {
        float referenceMetres = 1.5f;
        float levelCompression = 0.5f;
        float rolloff = 1.0f;
        float distanceScale = 1.0f;   // > 1 makes everything carry further
        float maxRangeScale = 1.0f;
    };

    // Source's audible range for a sound level, in metres (infinity for level 0).
    float AudibleRangeMetres( int soundLevel, const DistanceSettings& settings );

    // Linear gain for a sound `metres` away.
    float DistanceGain( float metres, int soundLevel, const DistanceSettings& settings );
}
