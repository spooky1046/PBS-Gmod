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

    float DistanceGain( float metres, int soundLevel, const DistanceSettings& settings )
    {
        if ( soundLevel <= 0 ) return 1.0f;

        const float d = std::max( 0.0f, metres ) / std::max( 0.01f, settings.distanceScale );
        const float d0 = settings.referenceMetres * std::pow( 10.0f, float( soundLevel - 75 ) * settings.levelCompression / 20.0f );
        float gain = d <= d0 ? 1.0f : std::pow( d0 / d, settings.rolloff );

        return gain * DistanceFade( metres, soundLevel, settings );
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
