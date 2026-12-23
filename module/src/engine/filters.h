#pragma once

// Small per-voice filters the engine applies itself, next to Steam Audio's effects (whose EQ
// has three fixed bands and only cuts).

#include <algorithm>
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

        // The gain going from one to the other over the block.
        void Process( float* x, int n, float coefficient, float fromDb, float toDb, bool high )
        {
            if ( fromDb == toDb ) { Process( x, n, coefficient, toDb, high ); return; }
            const float from = std::pow( 10.0f, fromDb / 20.0f ) - 1.0f, step = ( std::pow( 10.0f, toDb / 20.0f ) - 1.0f - from ) / float( n );
            for ( int i = 0; i < n; i++ )
            {
                state += coefficient * ( x[ i ] - state );
                x[ i ] += ( from + step * float( i + 1 ) ) * ( high ? x[ i ] - state : state );
            }
        }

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

    // The two ears in a room's reverb (beta14). Two outputs that share nothing are right for the
    // treble, but bass is much longer than a head is wide and reaches both ears nearly alike: with
    // none of it shared it sounds hollow and presses on the ears. A share 1 / (1 + (f / 300 Hz)^2)
    // in common, as loud as before in every band (0.9 at 100 Hz, 0.7 at 200, 0.1 at 900; close to
    // what is measured at people's ears in a diffuse field).
    struct EarsAlike
    {
        float l = 0.0f, r = 0.0f;

        void Reset() { l = r = 0.0f; }

        static float Coefficient( int sampleRate ) { return Shelf::Coefficient( 300.0f, sampleRate ); }

        void Process( float& left, float& right, float coefficient )
        {
            l += coefficient * ( left - l );
            r += coefficient * ( right - r );
            const float both = ( l + r ) * 0.70710678f;
            left += both - l;
            right += both - r;
        }
    };

    // Peaking (bell) filter, RBJ cookbook: a boost or dip of gainDb around hz, q wide.
    struct Bell
    {
        float x1 = 0, x2 = 0, y1 = 0, y2 = 0;

        void Reset() { x1 = x2 = y1 = y2 = 0.0f; }

        void Process( float* x, int n, float hz, float q, float gainDb, int sampleRate )
        {
            const float a = std::pow( 10.0f, gainDb / 40.0f );
            const float w = 6.2831853f * hz / float( sampleRate );
            const float alpha = std::sin( w ) / ( 2.0f * q );
            const float c = std::cos( w );
            const float a0 = 1.0f + alpha / a;
            const float b0 = ( 1.0f + alpha * a ) / a0, b1 = -2.0f * c / a0, b2 = ( 1.0f - alpha * a ) / a0;
            const float a1 = -2.0f * c / a0, a2 = ( 1.0f - alpha / a ) / a0;
            for ( int i = 0; i < n; i++ )
            {
                const float y = b0 * x[ i ] + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                x2 = x1; x1 = x[ i ];
                y2 = y1; y1 = y;
                x[ i ] = y;
            }
        }
    };

    // A filter over everything you hear (beta12): the game's player filters (dsp_player: muffled,
    // a small speaker, an overloaded microphone) don't reach what PBS plays, so it makes its own.
    // Lets through what lies between the two cuts (12 dB an octave), then drives it: quiet parts
    // come up by a third of the drive in dB, loud ones are squashed and distort. Fades in and out
    // over 10 ms; from one filter to the next it glides.
    struct Tone
    {
        float lowCutHz = 0.0f;    // 0: no low cut
        float highCutHz = 0.0f;   // 0: no high cut
        float driveDb = 0.0f;

        bool On() const { return lowCutHz > 0.0f || highCutHz > 0.0f || driveDb > 0.0f; }
    };

    class ToneFilter
    {
    public:
        void Reset() { *this = ToneFilter{}; }

        void Process( float* left, float* right, int n, const Tone& target, int sampleRate )
        {
            const bool on = target.On();
            if ( !on && m_wet <= 0.0f ) return;
            const float top = 0.45f * float( sampleRate );
            if ( on )
            {
                const float low = std::clamp( target.lowCutHz, 5.0f, top ), high = target.highCutHz > 0.0f ? std::clamp( target.highCutHz, 40.0f, top ) : top;
                const float drive = std::clamp( target.driveDb, 0.0f, 40.0f );
                if ( m_wet <= 0.0f )
                {
                    Reset();
                    m_low = low; m_high = high; m_drive = drive;
                }
                m_lowTo = low; m_highTo = high; m_driveTo = drive;
            }
            const float wetStep = ( on ? 1.0f : -1.0f ) / ( 0.010f * float( sampleRate ) );
            constexpr int kPart = 32;
            const float ease = 1.0f - std::exp( -float( kPart ) / ( 0.010f * float( sampleRate ) ) );
            float* ears[ 2 ] = { left, right };
            for ( int at = 0; at < n; at += kPart )
            {
                const int m = std::min( kPart, n - at );
                m_low *= std::pow( m_lowTo / m_low, ease );
                m_high *= std::pow( m_highTo / m_high, ease );
                const float driveFrom = m_drive;
                m_drive += ease * ( m_driveTo - m_drive );
                const Section cut( m_low, sampleRate ), stop( m_high, sampleRate );
                const float g0 = Push( driveFrom ), g1 = Push( m_drive ), lift0 = Lift( driveFrom ), lift1 = Lift( m_drive );
                float wet = m_wet;
                for ( int ear = 0; ear < 2; ear++ )
                {
                    float* x = ears[ ear ] + at;
                    wet = m_wet;
                    for ( int i = 0; i < m; i++ )
                    {
                        const float t = float( i + 1 ) / float( m );
                        const float g = g0 + ( g1 - g0 ) * t;
                        float y = stop.Low( cut.High( x[ i ], m_state[ ear ][ 0 ] ), m_state[ ear ][ 1 ] );
                        if ( g > 1e-3f ) y = std::tanh( g * y ) / g;
                        y *= lift0 + ( lift1 - lift0 ) * t;
                        wet = std::clamp( wet + wetStep, 0.0f, 1.0f );
                        x[ i ] += wet * ( y - x[ i ] );
                    }
                }
                m_wet = wet;
            }
        }

    private:
        struct State { float a = 0.0f, b = 0.0f; };

        // Second-order state variable filter (trapezoidal), which stands its corner being moved.
        struct Section
        {
            float a1, a2, a3;
            static constexpr float k = 1.41421356f;

            Section( float hz, int sampleRate )
            {
                const float g = std::tan( 3.14159265f * hz / float( sampleRate ) );
                a1 = 1.0f / ( 1.0f + g * ( g + k ) );
                a2 = g * a1;
                a3 = g * a2;
            }
            float Low( float x, State& s ) const { float band; return Step( x, s, band ); }
            float High( float x, State& s ) const { float band; const float low = Step( x, s, band ); return x - k * band - low; }

        private:
            float Step( float x, State& s, float& band ) const
            {
                const float v3 = x - s.b;
                band = a1 * s.a + a2 * v3;
                const float low = s.b + a2 * s.a + a3 * v3;
                s.a = 2.0f * band - s.a;
                s.b = 2.0f * low - s.b;
                return low;
            }
        };

        static float Push( float driveDb ) { return std::pow( 10.0f, driveDb / 20.0f ) - 1.0f; }
        static float Lift( float driveDb ) { return std::pow( 10.0f, driveDb / 60.0f ); }

        float m_wet = 0.0f;
        float m_low = 5.0f, m_high = 20000.0f, m_drive = 0.0f;
        float m_lowTo = 5.0f, m_highTo = 20000.0f, m_driveTo = 0.0f;
        State m_state[ 2 ][ 2 ];
    };
}
