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
//
// Loud sounds (beta15): that law keeps a gun at full volume for over 100 m, so you can't hear how far off
// it is. From level 100 on (all of it from 130) a sound is at most
//
//   gain = (referenceMetres / d)^q,   q = 0.5 * full   (-3 dB per doubling from 6 m on)
//
// whichever is less, so nothing gets louder by it. full = 0: the law above alone.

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
        float full = 1.0f;            // how much quieter loud sounds get with distance (0: as the normal game; the player's own setting)
    };

    // Source's audible range for a sound level, in metres (infinity for level 0).
    float AudibleRangeMetres( int soundLevel, const DistanceSettings& settings );

    // Linear gain for a sound `metres` away. Everything heard of a sound itself goes by this one.
    float DistanceGain( float metres, int soundLevel, const DistanceSettings& settings );

    // The same as the normal game has it, without `full`. Only for ShareWithRoom and what the room gets by
    // it: counted from DistanceGain, a room would ring with less the further off a gun is, or give back
    // as reverb what the distance took.
    float GameDistanceGain( float metres, int soundLevel, const DistanceSettings& settings );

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

    // The hall takes its share (beta15): in a real hall you mostly hear the hall when someone shoots at its
    // other end. PBS's law keeps the shot itself at full strength there, with a little hall under it. So a
    // far sound hands part of itself to the ringing of the room it is in, and all together stays as loud.
    //  - now: the room against the sound as they are. want: the room as it would be against a sound that
    //    falls off by itself (6 dB per doubling from 1 m on, times `strength`), less what a long way has
    //    already rung out by the time the sound arrives (Barron and Lee: 0.04 r / T).
    //  - The room never gets less than it has, nor more than kMostRoom times the sound (6 dB over it): with
    //    more, you can't tell any more where a sound comes from (hypothesis, to tune by ear).
    // gain: GameDistanceGain; fade: DistanceFade; ringing: the room's reverberant energy as it is heard
    // (16 pi / A times the square of all that turns the reverb up or down), ringTime in s; strength 0..1.
    constexpr float kMostRoom = 4.0f;
    struct RoomShare
    {
        float sound = 0.0f;     // of the sound's own energy, the part its room takes (0..1)
        float bounces = 1.0f;   // what the first bounces off the walls keep (amplitude): they are louder than
                                // they should be by as much as the sound itself is, and go with the room
    };
    RoomShare ShareWithRoom( float metres, float gain, float fade, float ringing, float ringTime, float strength );
}
