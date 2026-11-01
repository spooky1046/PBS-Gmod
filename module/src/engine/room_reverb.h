#pragma once

// A room's reverberation (PBS 2, milestone 4): a feedback delay network (Jot and Chaigne 1991)
// set from the sound map's room: its reverb time per band (Eyring, baked) and its size (mean free
// path sets the delays). One per room you can hear: your own, all round you; the rooms next to
// yours, heard from their doorways (soundmap/propagation.h).
//
// 8 delay lines, a Householder feedback matrix (lossless, dense), per line a three-band
// absorption filter (crossovers 1 and 5 kHz, between the bands' centres) set so the decay matches
// the reverb time in each band; two allpass diffusers in front; two decorrelated outputs.
//
// Level: in the middle band a steady input of unit power gives a steady output of unit power (per
// output); the other bands come out louder or quieter by their reverb time against the middle
// one's, as a real room's reverberant energy does (it is proportional to the reverb time). So the
// caller sets the level by the send alone: the middle band's reverberant energy.
//
// Init reserves the buffers once; Configure then never allocates and is cheap, so the audio
// thread can set a reverb up for another room.

#include <array>
#include <cstdint>
#include <vector>

namespace pbs
{
    class RoomReverb
    {
    public:
        static constexpr int kLines = 8;

        // Reserves buffers for any room at this rate (not on the audio thread).
        void Init( int sampleRate );
        // reverbTime: seconds per band (low ~400 Hz, mid ~2.5 kHz, high ~10 kHz);
        // meanFreePath: metres (4V/S). Clears what was ringing. Allocation-free after Init.
        void Configure( const float reverbTime[ 3 ], float meanFreePath, uint32_t seed = 1 );
        // Init (when the rate changed) and Configure.
        void Configure( int sampleRate, const float reverbTime[ 3 ], float meanFreePath, uint32_t seed = 1 );
        // New reverb times for the same lines, keeping what rings (round 11: the late tail without a
        // sound map follows Steam Audio's estimate several times a second). Allocation-free.
        void Retune( const float reverbTime[ 3 ] );
        void Reset();

        // Adds the reverberated `in` (mono, n samples) to outL/outR (decorrelated).
        void Process( const float* in, float* outL, float* outR, int n );

        float ReverbTime( int band ) const { return m_t60[ band ]; }
        bool Silent() const { return m_energy < 1e-10f; }   // nothing left ringing (or never fed)
        float InputGain() const { return m_inputGain; }

    private:
        int NextPrime( int n ) const;
        void SetGains();   // per-line band gains and the input gain from m_t60 and the line lengths

        int m_rate = 0;
        int m_maxLine = 0;
        float m_t60[ 3 ] = { 1, 1, 1 };
        std::array<std::vector<float>, kLines> m_lines;
        std::array<int, kLines> m_length{};
        std::array<int, kLines> m_pos{};
        // Per line: gain per pass per band, and the two crossover lowpasses.
        std::array<float, kLines> m_gainLow{}, m_gainMid{}, m_gainHigh{}, m_lp1{}, m_lp5{};
        float m_lp1Coeff = 0.0f, m_lp5Coeff = 0.0f;
        // Input diffusers.
        std::array<std::vector<float>, 2> m_ap;
        std::array<int, 2> m_apPos{};
        float m_inputGain = 1.0f;
        float m_energy = 0.0f;
        std::vector<uint8_t> m_composite;   // sieve up to the longest line
    };
}
