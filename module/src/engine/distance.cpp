#include "distance.h"
#include "coords.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pbs
{
    float AudibleRangeMetres( int soundLevel, const DistanceSettings& settings )
    {
        if ( soundLevel <= 0 ) return std::numeric_limits<float>::infinity();
        // SNDLVL_TO_ATTN from the Source SDK's soundflags.h.
        const float attenuation = soundLevel > 50 ? 20.0f / float( soundLevel - 50 ) : 4.0f;
        const float units = 2000.0f / attenuation;
        return UnitsToMetres( units ) * settings.maxRangeScale * settings.distanceScale;
    }

    namespace
    {
        // The fall-off alone, without the fade at the edge of the audible range. asGame: without `full`.
        float FallOff( float metres, int soundLevel, const DistanceSettings& settings, bool asGame = false )
        {
            const float d = std::max( 0.0f, metres ) / std::max( 0.01f, settings.distanceScale );
            const float d0 = settings.referenceMetres * std::pow( 10.0f, float( soundLevel - 75 ) * settings.levelCompression / 20.0f );
            const float gain = d <= d0 ? 1.0f : std::pow( d0 / d, settings.rolloff );
            const float q = asGame ? 0.0f : 0.5f * std::max( 0.0f, settings.full ) * std::clamp( float( soundLevel - 100 ) / 30.0f, 0.0f, 1.0f );
            if ( !( q > 0.0f ) || d <= settings.referenceMetres ) return gain;
            return std::min( gain, std::pow( settings.referenceMetres / d, q ) );
        }
    }

    float DistanceGain( float metres, int soundLevel, const DistanceSettings& settings )
    {
        if ( soundLevel <= 0 ) return 1.0f;
        return FallOff( metres, soundLevel, settings ) * DistanceFade( metres, soundLevel, settings );
    }

    float GameDistanceGain( float metres, int soundLevel, const DistanceSettings& settings )
    {
        if ( soundLevel <= 0 ) return 1.0f;
        return FallOff( metres, soundLevel, settings, true ) * DistanceFade( metres, soundLevel, settings );
    }

    RoomShare ShareWithRoom( float metres, float gain, float fade, float ringing, float ringTime, float strength )
    {
        RoomShare out;
        const float q = std::clamp( strength, 0.0f, 1.0f );
        if ( !( q > 0.0f ) || !( gain > 1e-6f ) || !( ringing > 0.0f ) ) return out;   // (nor for a NaN)
        const float r = std::max( 1.0f, metres );
        const float now = ringing * fade * fade / ( gain * gain );
        const float want = ringing * std::exp( -0.04f * r / std::max( 0.05f, ringTime ) ) * std::pow( r, 2.0f * q );
        const float after = std::max( now, std::min( want, kMostRoom ) );
        out.sound = std::clamp( 1.0f - ( 1.0f + now ) / ( 1.0f + after ), 0.0f, 1.0f );
        out.bounces = std::max( 0.001f, std::pow( std::max( 1.0f, gain * r ), -q ) );
        return out;
    }

    float WayGain( float straight, float length, float spread, int soundLevel, const DistanceSettings& settings )
    {
        if ( soundLevel <= 0 ) return 1.0f;
        length = std::max( 0.01f, length );
        spread = std::max( 0.01f, spread > 0.0f ? spread : length );
        // By the law: what it spread, and past its own length (a duct's mouth) as open air does.
        const float law = spread <= length ? FallOff( spread, soundLevel, settings ) : FallOff( length, soundLevel, settings ) * length / spread;
        // By the detour alone, from the straight line's loudness.
        const float from = std::min( std::max( straight, kNearMetres ), spread );
        const float detour = FallOff( from, soundLevel, settings ) * from / spread;
        const float least = law * std::pow( 10.0f, -kMaxDetourDb / 20.0f );
        return std::clamp( detour, least, law ) * DistanceFade( length, soundLevel, settings );
    }

    float DistanceFade( float metres, int soundLevel, const DistanceSettings& settings )
    {
        if ( soundLevel <= 0 ) return 1.0f;
        // Fade out between fadeStart and fadeEnd (fractions of the audible range).
        const float range = AudibleRangeMetres( soundLevel, settings );
        const float fadeEnd = range * std::max( 0.05f, settings.fadeEnd );
        if ( metres >= fadeEnd ) return 0.0f;
        const float fadeStart = std::min( range * settings.fadeStart, fadeEnd * 0.999f );
        if ( metres <= fadeStart ) return 1.0f;
        float t = ( metres - fadeStart ) / ( fadeEnd - fadeStart );
        t = t * t * ( 3.0f - 2.0f * t );   // smoothstep
        return 1.0f - t;
    }
}
