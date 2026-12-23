#pragma once

// Far echo (round 8): a loud sound outdoors comes back from distant buildings, cliffs and hills
// a second or more later, and rolls on. Steam Audio's reverb (reflections.h) has those
// reflections too, but only as far as its rays happen to reach and its impulse response lasts;
// on an open map it is little more than the ground's slap (gm_flatgrass: reverb time 0.1 s,
// echo test 2026-10-12), so a gunshot's echo stopped almost at once.
//
// Here the listener's surroundings are sampled directly: rays out to the map's edge, a little
// above the horizon. A ray that hits something far away (from 20 m on; nearer surfaces are the
// reverb's) is an echo arriving after the round trip at the speed of sound, from that direction,
// as loud as the surface reflects and duller the further it is. Rays into the sky are lost, as
// in reality; "horizon" adds what real open ground always has at its edge (tree lines, hills,
// buildings) where the map has only sky: a faint, dull roll from 150 m out, thinning with range
// (round 11: a uniform 150-460 m band ended the roll at a wall). Rays are grouped into 40 ms
// arrivals; past kMaxTaps the nearest-in-time neighbours merge, so the taps cover the whole delay
// span, not only the loudest. A small rumble (room_reverb.h, T60 3 s, fed the taps at -15 dB)
// carries the train down to silence instead of stopping after the last tap. Each tap is smeared a
// little, and rendered from its
// direction with the HRTF in one of 8 sectors around you (not through the reverb's first-order
// Ambisonics: decoded binaurally, that kept only 0.4 dB between the ears for an echo from the
// side in the far echo test).
//
// Fed by loud sounds only (the engine sends level >= 100: gunfire, explosions, hard impacts).
// Threads: Update() on the reverb worker; Process() on the audio thread (never waits).

#include "../engine/room_reverb.h"
#include "../engine/types.h"
#include "../geometry/world.h"
#include "occlusion.h"

#include <phonon.h>

#include <atomic>
#include <mutex>
#include <vector>

namespace pbs
{
    struct FarEchoSettings
    {
        float amount = 1.0f;    // 0 = off
        float horizon = 1.0f;   // the virtual edge where the map has only sky (0 = none)
    };

    struct FarTap
    {
        float delay = 0.0f;     // seconds
        float gain = 0.0f;      // amplitude
        Vec3 direction;         // from the listener, Source axes, unit
        float lowpassHz = 8000.0f;
    };

    class FarEcho
    {
    public:
        static constexpr int kMaxTaps = 32;
        static constexpr float kMaxDelay = 5.0f;          // seconds (the far side of a 32768-unit map and back)
        static constexpr float kMinUnits = 800.0f;        // ~20 m: nearer is the reverb's
        static constexpr float kHorizonNear = 6000.0f;    // the virtual land: from 150 m ...
        static constexpr float kHorizonFar = 18000.0f;    // ... thinning out with a scale of 460 - 150 m (exponential), a roll rather than one echo
        static constexpr float kRumbleT60 = 3.0f;         // s: the rumble tail after the taps
        static constexpr float kRumbleSend = 0.178f;      // -15 dB of the taps into it

        static constexpr int kSectors = 8;               // 45 degrees each

        bool Init( IPLContext context, IPLHRTF hrtf, int sampleRate, int frameSize );
        void Shutdown();

        // Reverb worker: re-sample the surroundings when the listener moved 200 units or 3 s passed
        // (force: now). Publishes new taps for the audio thread.
        void Update( const geo::World& world, const std::vector<AcousticMaterial>& materials, Vec3 listener, bool force = false );
        void Clear();
        void SetSettings( const FarEchoSettings& settings );

        // Audio thread: take this block's send (mono, frameSize) and add the echoes to left/right.
        void Process( const float* send, const ListenerState& listener, float* left, float* right );
        // Audio thread (round 14): every delay line and filter back to silence, after a block that
        // wasn't finite (one NaN in a tap's low-pass stayed there for good).
        void ResetAudio();

        // The arrivals found around a point (tests and diagnosis).
        static std::vector<FarTap> Compute( const geo::World& world, const std::vector<AcousticMaterial>& materials, Vec3 listener, float horizon );
        std::vector<FarTap> Taps() const;
        void Publish( std::vector<FarTap> taps );   // tests: use these arrivals

    private:
        struct Set
        {
            std::vector<FarTap> taps;
            std::vector<float> lowpass;     // per tap state
            std::vector<float> coeff;       // per tap
            std::vector<int> sector;        // per tap
        };
        void Adopt( std::vector<FarTap> taps );   // audio thread

        IPLContext m_context = nullptr;
        int m_sampleRate = 48000;
        int m_frameSize = 256;
        std::vector<float> m_ring;          // delay line of the send
        int64_t m_written = 0;              // samples written so far
        IPLHRTF m_hrtf = nullptr;
        IPLBinauralEffect m_binaural[ kSectors ] = {};
        IPLAudioBuffer m_sector[ kSectors ] = {};   // mono, per sector
        IPLAudioBuffer m_stereo{};
        int m_sectorLive[ kSectors ] = {};          // blocks left to run (HRTF tail)
        RoomReverb m_rumble;                        // the tail after the taps (audio thread after Init)
        std::vector<float> m_rumbleIn;              // mono, the taps' sum this block
        std::atomic<bool> m_rumbleReset{ false };   // Clear(): the audio thread resets it

        // Audio thread.
        Set m_sets[ 2 ];                    // current, previous (fading out)
        float m_fade = 1.0f;                // of the current set in
        float m_applied = 0.0f;             // amount, ramped

        // Worker -> audio.
        mutable std::mutex m_mutex;
        std::vector<FarTap> m_pending, m_published;
        bool m_hasPending = false;
        Vec3 m_lastAt;
        bool m_hasLast = false;
        double m_lastTime = 0.0;
        float m_lastHorizon = -1.0f;
        std::atomic<float> m_amount{ 1.0f }, m_horizon{ 1.0f };
    };
}
