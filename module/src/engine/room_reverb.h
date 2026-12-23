#pragma once

// A room's reverberation (PBS 2, milestone 4): a feedback delay network (Jot and Chaigne 1991)
// set from the sound map's room: its reverb time per band (Eyring, baked) and its size (mean free
// path sets the delays). One per room you can hear: your own, all round you; the rooms next to
// yours, heard from their doorways (soundmap/propagation.h).
//
// 16 delay lines (8 up to beta13), a Hadamard feedback matrix with some signs turned (lossless,
// every line reaches every other in one pass), per line a three-band absorption filter (crossovers
// 1 and 10 kHz) set so the decay matches the reverb time in each band; four allpass diffusers in
// front; two decorrelated outputs.
//
// Its start (beta14): a small room is thickest right after the first bounces and only fades from
// there. Diffusers hold sound back by their length, so they shrink with the room. A small room that
// rings long needs longer lines than it is wide, so those are fed at several places along the way,
// and something comes out from the first crossing on.
//
// Why 16 (beta14): a real room's tail is like noise. Eight lines had too few resonances: over seven
// rooms from a tiled bathroom to a hangar the tail's spectrum was 6.8 to 11.6 dB uneven (noise: 5.6)
// and a hard room rang like metal. Now 6.4 to 7.6 dB, and as dense as noise after 13 to 80 ms
// (39 to 178 before). It stands still, as a room does: a hum in it doesn't waver.
//
// Level: in the middle band a steady input of unit power gives a steady output of unit power (per
// output); the other bands come out louder or quieter by their reverb time against the middle
// one's, as a real room's reverberant energy does (it is proportional to the reverb time). So the
// caller sets the level by the send alone: the middle band's reverberant energy.
//
// Init reserves the buffers once; Configure then never allocates and is cheap, so the audio
// thread can set a reverb up for another room.

#include "filters.h"

#include <array>
#include <cstdint>
#include <vector>

namespace pbs
{
    class RoomReverb
    {
    public:
        static constexpr int kLines = 16;
        static constexpr int kTaps = 12;     // most places along a line where it is fed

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
        // For a room's own reverb: its loudness is that of an even fade that begins with the sound. This
        // one's first output comes a little later (half a crossing of a line, and the diffusers), so what
        // rang before then is left out, and is the first bounces' part. Without it all of the energy went
        // into the rest: 3 to 5 dB too loud in a street or a courtyard, where the ring dies about as
        // fast as sound crosses it. Set before Configure.
        void CountFromTheSound( bool on ) { m_fromTheSound = on; }

        // Adds the reverberated `in` (mono, n samples) to outL/outR (decorrelated). With `ears` they
        // are a listener's two ears in it: alike in the bass (filters.h, EarsAlike).
        void Process( const float* in, float* outL, float* outR, int n, bool ears = false );

        float ReverbTime( int band ) const { return m_t60[ band ]; }
        bool Silent() const { return m_energy < 1e-10f; }   // nothing left ringing (or never fed)
        float Energy() const { return m_energy; }            // how much rings now (leaky, about 50 ms)
        float InputGain() const { return m_inputGain; }

    private:
        int NextPrime( int n ) const;
        void SetGains();   // per-line band gains and the input gain from m_t60 and the line lengths

        int m_rate = 0;
        int m_maxLine = 0;
        int m_taps = 1;                      // places along each line where it is fed (1: only its start)
        int m_chunk = 256;                   // samples done at a time: no more than from one such place to the next
        float m_t60[ 3 ] = { 1, 1, 1 };
        std::array<std::vector<float>, kLines> m_lines;
        std::array<int, kLines> m_length{};
        std::array<int, kLines> m_pos{};
        // Per line and pass: how much of the line itself, of its 10 kHz lowpass (two after each other) and of
        // its 1 kHz one (together the gain per band); then those lowpasses.
        std::array<float, kLines> m_take{}, m_take5{}, m_take1{}, m_lp1{}, m_lp5{}, m_lp5b{};
        float m_lp1Coeff = 0.0f, m_lp5Coeff = 0.0f;
        // Input diffusers.
        std::array<std::vector<float>, 4> m_ap;
        std::array<int, 4> m_apPos{}, m_apLength{};
        std::array<std::array<float, kTaps>, kLines> m_tapGain{};
        std::array<std::array<int, kTaps>, kLines> m_tapAt{};     // how far before the line's end
        float m_inputGain = 1.0f;
        bool m_fromTheSound = false;
        float m_energy = 0.0f;
        EarsAlike m_ears;
        float m_earsCoeff = 0.0f;
        std::vector<uint8_t> m_composite;   // sieve up to the longest line
    };
}
