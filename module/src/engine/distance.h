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
// maxRangeScale. All parameters are settings. The defaults were fitted to vanilla GMod
// loudness recorded at 29 distance/level points from 1.3 m to 163 m, including beyond
// Source's nominal range, where vanilla keeps fading rather than cutting off
// (tools/fit-vanilla.mjs, RMS error 0.66 dB, worst 1.8 dB).

namespace pbs
{
    struct DistanceSettings
    {
        float referenceMetres = 6.0f;
        float levelCompression = 0.62f;
        float rolloff = 1.35f;
        float distanceScale = 1.0f;   // > 1 makes everything carry further
        float maxRangeScale = 1.0f;
        float fadeStart = 0.35f;      // fraction of the audible range where the fade-out begins
        float fadeEnd = 1.85f;        // fraction of the audible range where it reaches silence
    };

    // Source's audible range for a sound level, in metres (infinity for level 0).
    float AudibleRangeMetres( int soundLevel, const DistanceSettings& settings );

    // Linear gain for a sound `metres` away.
    float DistanceGain( float metres, int soundLevel, const DistanceSettings& settings );

    // Only the fade towards the edge of the audible range (1 inside, 0 beyond it), without the
    // fall-off: what is left of a sound's reverb that far away (its room's reverberant energy is
    // the same everywhere in it, but a sound out of hearing range is out of hearing range).
    float DistanceFade( float metres, int soundLevel, const DistanceSettings& settings );

    // Linear gain of a sound that comes some other way than straight (through the rooms, along a
    // vent, off a wall): it travels `length` metres and spreads as open air would over `spread`
    // metres (the same, except through ducts: soundmap/propagation.h, DuctSpread), while the
    // straight line is `straight` metres long.
    //  - The distance law by the length, plus what a duct's mouth adds by spreading more than the
    //    way is long; in a duct, only the little it does spread.
    //  - At least the spreading that a detour costs physically (20 log10( way / straight ), from
    //    kNearMetres on): the law is flat close by, and for loud sounds a long way out. The larger
    //    of the two costs, not both (until beta8 they added up, so footsteps and voices round a
    //    corner or out of a vent lost it twice), and at most kMaxDetourDb beyond the law: a long way
    //    round through real rooms also gathers what their walls reflect along it.
    //  - The fade-out at the edge of the audible range by the length alone: how far it has
    //    travelled, not how thinly it spread.
    constexpr float kNearMetres = 2.0f;
    constexpr float kMaxDetourDb = 10.0f;   // hypothesis, to tune by ear
    float WayGain( float straight, float length, float spread, int soundLevel, const DistanceSettings& settings );
}
