#pragma once

// Early reflections (beta10, plan P1): the first bounce of a sound off the walls, floor and
// ceiling round you, each from its own direction and a moment after the sound itself. That is
// the slap of a shot in a corridor, and how you hear that a wall is close behind you. The room
// reverbs (engine/room_reverb.h) carry everything after it. Only with a sound map: without one
// Steam Audio's simulated reverb already holds the first bounces.
//
// Two halves:
//  - the occlusion worker finds the flat surfaces round the listener with a sphere of rays
//    (FindSurfaces, when you moved or four times a second), and for each sound works out which of
//    them mirror it to you (Reflect, about ten times a second): the mirror point must lie on the
//    surface, and both legs of the bounce must be clear. It hands over planes, not places;
//  - the audio thread mirrors the sound in those planes every block (EarlyVoice), so the delay and
//    the direction follow you and the sound smoothly between two results. Each voice keeps its last
//    0.17 s in a delay line; its echoes read from it and go into ten directions fixed in the world
//    (EarlyBus), each played with the HRTF once for all sounds.
//
// Nearer than kMinExcess of extra way the bounce melts into the sound (it only colours it), so it
// fades out there; farther than kReach the far echo (far_echo.h) takes over.

#include "../engine/distance.h"
#include "../engine/filters.h"
#include "../engine/types.h"
#include "../geometry/world.h"

#include <phonon.h>

#include <functional>
#include <memory>
#include <vector>

namespace pbs
{
    struct AcousticMaterial;

    // Which sounds get them (OcclusionSettings::early).
    enum EarlyMode { EARLY_OFF = 0, EARLY_NEAR = 1, EARLY_ALL = 2 };

    namespace early
    {
        constexpr float kReach = 800.0f;             // units (20 m): FarEcho::kMinUnits, where the far echo starts
        constexpr float kNearSounds = 480.0f;        // units (12 m): EARLY_NEAR is for sounds this close
        constexpr float kMinExcess = 0.3f, kFullExcess = 1.2f;   // m of extra way: silent .. full
        constexpr float kMaxExcess = 40.0f;          // m: the most a bounce off a surface in reach adds; it fades from 36
        constexpr int kMaxPaths = 6;                 // bounces per sound
        constexpr int kMaxSurfaces = 24;

        // A flat surface near the listener: dot( normal, p ) = dist, the listener on its front.
        struct Surface
        {
            Vec3 normal;
            float dist = 0.0f;
            int hits = 0;             // rays that found it the last time
            int missed = 0;           // searches since it was last found
        };

        // One bounce: the plane that mirrors the sound, and what it keeps of it (amplitude, per band:
        // a carpet keeps the bass and takes the rest).
        struct Path
        {
            Vec3 normal;
            float dist = 0.0f;
            float low = 0.0f, mid = 0.0f, high = 0.0f;
        };
        struct Paths
        {
            int count = 0;
            Path paths[ kMaxPaths ];
        };

        // Whether nothing blocks a line, the map and everything that moves (Occlusion's own check).
        using Clear = std::function<bool( Vec3, Vec3 )>;

        // The surfaces round the listener. `surfaces` keeps those found before while they are still
        // near: Reflect checks each one anew, and a small or far one (the end of a corridor) is only hit
        // now and then. turn: which of kTurns sets of rays; the next one each time.
        constexpr int kTurns = 7;
        void FindSurfaces( const geo::World& world, const std::vector<AcousticMaterial>& materials, Vec3 listener, std::vector<Surface>& surfaces, int turn = 0 );

        // The bounces that reach the listener, the loudest first.
        Paths Reflect( const geo::World& world, const std::vector<AcousticMaterial>& materials, const std::vector<Surface>& surfaces,
            Vec3 listener, Vec3 source, const Clear& clear );

        // Linear gain of a bounce that went `length` metres, the sound itself being `straight` metres
        // away: quieter than the sound by its spreading (6 dB per doubling from 1 m on, the same 1 m
        // the room reverbs count from), and never louder than the distance law allows there.
        float Gain( float straight, float length, int soundLevel, const DistanceSettings& settings );
    }

    // Audio thread: the ten directions the bounces are played from (eight round you, up and down),
    // fixed in the world.
    class EarlyBus
    {
    public:
        static constexpr int kDirections = 10;

        bool Init( IPLContext context, IPLHRTF hrtf, int sampleRate, int frameSize );
        void Shutdown();
        void Begin();                                   // a new block: nothing in it yet
        // How much of each direction a sound from `direction` (unit, world, listener -> where it
        // comes from) goes to.
        static void Shares( Vec3 direction, float shares[ kDirections ] );
        // Adds `x` (mono, one block), its shares going from one set to the other across the block.
        void Add( const float* x, const float from[ kDirections ], const float to[ kDirections ] );
        void Render( const ListenerState& listener, bool hrtf, float blend, float* left, float* right );
        void Reset();

    private:
        IPLContext m_context = nullptr;
        IPLHRTF m_hrtf = nullptr;
        int m_frameSize = 0;
        IPLBinauralEffect m_binaural[ kDirections ] = {};
        IPLAudioBuffer m_in[ kDirections ] = {};        // mono
        IPLAudioBuffer m_out{};                         // stereo
        bool m_fed[ kDirections ] = {};
        int m_ringing[ kDirections ] = {};              // blocks left for the filters to ring out
    };

    // Audio thread: one voice's delay line and its bounces.
    class EarlyVoice
    {
    public:
        static constexpr int kLine = 8192;              // samples (0.17 s at 48 kHz); a power of two

        void Init( int sampleRate, int frameSize );
        void Start();                                   // a new sound

        struct Block
        {
            const float* in = nullptr;                  // the voice's sound before distance and walls
            Vec3 source, listener;
            float straight = 0.0f;                      // m between them
            int level = 75;
            const DistanceSettings* distance = nullptr;
            float gain = 0.0f;                          // volume, fades and the reverb's settings
            bool air = true;                            // the air takes treble along the way
            float* sum = nullptr;                       // the bounces as they are played, all together, are added to this (null: not wanted)
        };
        // Writes the block into the line and plays the bounces into the bus. paths null: none now
        // (those playing fade out). Returns their summed energy at volume 1, middle tones.
        float Process( const Block& block, const early::Paths* paths, EarlyBus& bus );
        // Blocks until the last of a sound that ended has bounced (0: no bounces playing).
        int TailBlocks() const;

    private:
        struct Tap
        {
            bool used = false;
            Vec3 normal;
            float dist = 0.0f;
            float delay = -1.0f;                        // samples, eased (< 0: not started)
            float gain = 0.0f;                          // at the end of the last block
            float low = 0.0f, mid = 0.0f, high = 0.0f;
            float shares[ EarlyBus::kDirections ] = {}; // of the directions, eased (a step while you run past a wall buzzes)
            Shelf treble, bass;
        };
        static constexpr int kTaps = early::kMaxPaths + 4;   // some for those fading out

        std::vector<float> m_line, m_out;
        int64_t m_written = 0;                          // samples of this sound in the line
        bool m_dirty = false;
        float m_base = -1.0f;                           // Block::gain at the end of the last block (< 0: not started)
        Tap m_taps[ kTaps ];
        int m_sampleRate = 48000, m_frameSize = 256;
    };
}
