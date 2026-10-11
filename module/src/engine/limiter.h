#pragma once

// Master limiter (plan A11): the last stage before the output device.
//
// Look-ahead peak limiter. For every input sample it computes the gain needed to keep that
// sample (and an estimate of the peak between it and its neighbour) under the ceiling.
// The gain applied to the delayed output is the average, over the look-ahead window, of
// the window-minimum of those required gains, so it ramps down smoothly and is already at
// or below the required gain when the loud sample comes out. Release is exponential.
// A final clamp at the ceiling guarantees the sample peak never exceeds it.
//
// Software limiting is not hearing protection.

#include <vector>

namespace pbs
{
    class Limiter
    {
    public:
        void Configure( int sampleRate, float ceilingDb, float lookaheadMs = 1.5f, float releaseMs = 120.0f );
        void Reset();

        // In place, stereo, non-interleaved.
        void Process( float* left, float* right, int frames );

        float CeilingLinear() const { return m_ceiling; }
        // Deepest gain reduction since the last call, in dB (<= 0).
        float TakeMaxReductionDb();

    private:
        int m_lookahead = 72;
        float m_ceiling = 0.891f;
        float m_releaseCoef = 0.0f;
        float m_gain = 1.0f;
        float m_maxReduction = 1.0f;

        // Ring buffers of length m_lookahead.
        std::vector<float> m_delayL, m_delayR, m_required, m_windowMin;
        int m_pos = 0;
        float m_windowMinSum = 0.0f;
        float m_prevL = 0.0f, m_prevR = 0.0f, m_prev2L = 0.0f, m_prev2R = 0.0f, m_prev3L = 0.0f, m_prev3R = 0.0f;
    };
}
