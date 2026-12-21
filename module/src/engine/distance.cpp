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
        // The fall-off alone, without the fade at the edge of the audible range.
        float FallOff( float metres, int soundLevel, const DistanceSettings& settings )
        {
            const float d = std::max( 0.0f, metres ) / std::max( 0.01f, settings.distanceScale );
            const float d0 = settings.referenceMetres * std::pow( 10.0f, float( soundLevel - 75 ) * settings.levelCompression / 20.0f );
            return d <= d0 ? 1.0f : std::pow( d0 / d, settings.rolloff );
        }
    }

    float DistanceGain( float metres, int soundLevel, const DistanceSettings& settings )
    {
        if ( soundLevel <= 0 ) return 1.0f;
        return FallOff( metres, soundLevel, settings ) * DistanceFade( metres, soundLevel, settings );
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
