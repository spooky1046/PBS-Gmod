#pragma once

// A room's reverberation (PBS 2, milestone 4): a feedback delay network (Jot and Chaigne 1991)
// set from the sound map's room: its reverb time per band (Eyring, baked) and its size (mean free
// path sets the delays). One per room you can hear: your own, all round you; the rooms next to
// yours, heard from their doorways (soundmap/propagation.h).
//
// 8 delay lines, a Householder feedback matrix (lossless, dense), per line a two-band absorption
// filter set so the decay matches the reverb time at low and high frequencies; two allpass
// diffusers in front; two decorrelated outputs. Energy: a steady input of unit power gives a
// steady output of unit power (per output), so the caller sets the level by the send alone.

#include <array>
#include <cstdint>
#include <vector>

namespace pbs
{
    class RoomReverb
    {
    public:
        static constexpr int kLines = 8;

        // reverbTime: seconds per band (low ~400 Hz, mid ~2.5 kHz, high ~10 kHz);
        // meanFreePath: metres (4V/S).
        void Configure( int sampleRate, const float reverbTime[ 3 ], float meanFreePath, uint32_t seed = 1 );
        void Reset();

        // Adds the reverberated `in` (mono, n samples) to outL/outR (decorrelated).
        void Process( const float* in, float* outL, float* outR, int n );

        float ReverbTime( int band ) const { return m_t60[ band ]; }
        bool Silent() const { return m_energy < 1e-12f; }   // nothing left ringing

    private:
        int m_rate = 48000;
        float m_t60[ 3 ] = { 1, 1, 1 };
        std::array<std::vector<float>, kLines> m_lines;
        std::array<int, kLines> m_length{};
        std::array<int, kLines> m_pos{};
        std::array<float, kLines> m_gainLow{}, m_gainHigh{}, m_lp{}, m_lpCoeff{};
        // Input diffusers.
        std::array<std::vector<float>, 2> m_ap;
        std::array<int, 2> m_apPos{};
        float m_inputGain = 1.0f;
        float m_energy = 0.0f;
    };
}
