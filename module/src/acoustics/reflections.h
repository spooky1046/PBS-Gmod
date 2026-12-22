#pragma once

// Room reverb and outdoor echo (plan A10, M5): Steam Audio's reflection simulation.
//
// "Shared listener reverb": one simulated source sits at the listener, so the impulse
// response describes the space around you (Steam Audio guide, "listener-centric reverb";
// cost independent of the number of sounds). Every voice sends part of its signal to one
// reverb bus, which is convolved with that response (hybrid: convolution for the early part,
// so echoes stay echoes, a parametric tail after) and decoded binaurally.
//
// Threads (A16), as Steam Audio's guide lays them out:
//  - worker: builds and commits the scene and runs the reflection simulation, so no
//    simulation ever overlaps a commit;
//  - game thread: collects the results with iplSourceGetOutputs (Update(), once a frame);
//  - audio thread: applies them. The impulse response itself crosses over in Steam Audio's
//    triple buffer (core/src/core/simulation_data.h, ReflectionSimulationOutputs), which
//    allows one collecting thread only: collecting from two threads at once raced and left
//    the audio with an empty response (M5 test, 2026-10-12).

#include "../engine/distance.h"
#include "../engine/types.h"
#include "../geometry/world.h"
#include "far_echo.h"
#include "occlusion.h"

#include <phonon.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace pbs
{
    struct ReflectionSettings
    {
        bool enabled = true;
        int rays = 4096;                 // per simulation
        int bounces = 64;                // fewer cuts the tail short (16 bounces: RT60 -41 % in the box-room test)
        float duration = 2.0f;           // seconds of impulse response
        float transition = 1.0f;         // hybrid: convolution up to here, parametric after
        float rateHz = 8.0f;             // simulations per second
        float level = 1.0f;              // reverb loudness
        // Experimental: reverb spots. Where loud sounds play (shots, explosions, hard impacts),
        // the reflections are also simulated from there, so a shot in a hall carries the hall's
        // reverb even when you're outside it. Sounds starting near a spot use its reverb instead
        // of the shared one around you.
        bool perSource = false;
        // Far echo (far_echo.h): loud sounds come back from distant buildings, terrain and, where
        // the map has only sky, the horizon. 0 = off.
        float farEcho = 1.0f;
        float horizon = 1.0f;
        // Round 11: PBS's own FDN (room_reverb.h) carries the late tail. With 64 bounces Steam
        // Audio's response runs dry after 0.6-0.7 s in small or hard rooms (a cliff into silence,
        // endings.md P6); the convolution is kept for the first `transition` seconds (the early
        // reflections) and the FDN, fed by it, rings on at the room's reverb time.
        bool lateTail = true;
    };

    // Sound finding its way around obstacles (plan A10 "Pathing", experimental in M5): Steam
    // Audio's baked pathing. Probes sit at head height above every floor; the paths between
    // them are baked once per map (and cached), and at run time each blocked sound is heard
    // along its shortest path, from the direction it arrives from.
    struct PathingSettings
    {
        bool enabled = false;            // experimental until it passes its own tests
        float spacing = 3.0f;            // metres between probes
        float height = 1.5f;             // metres above floors
        float visRange = 50.0f;          // metres: probes further apart never see each other
        float pathRange = 150.0f;        // metres: longer paths are dropped
        float rateHz = 15.0f;            // pathing updates per second
        bool validation = true;          // re-check baked paths against doors and moving objects
        // Probes are baked for a tile around the listener (a whole big map at a useful spacing
        // is too much: gm_construct at 3 m would be ~300,000 probes, and Steam Audio exits the
        // process). Moving on bakes the next tile in the background; tiles are cached.
        float tileSize = 160.0f;         // metres, square
        float tileHeight = 100.0f;       // metres, centred on the listener's height (skyboxes, roofs far above don't count)
        int maxProbes = 8000;            // a tile needing more gets a wider spacing (up to 4 tries), never a bake that big
    };

    // First-order result for one sound: EQ of the bends along the path, and the arriving
    // sound field (ACN order W, Y, Z, X; Ambisonics axes X front, Y left, Z up of the world,
    // the same as Source's axes; verified by the pathing test's door direction).
    struct PathResult
    {
        float eq[ 3 ] = { 1, 1, 1 };
        float sh[ 4 ] = { 0, 0, 0, 0 };
    };

    struct BakeStatus
    {
        std::string phase = "idle";      // idle, loading, probes, baking, saving, ready, failed, cancelled
        float progress = 0.0f;
        int probes = 0;
        double seconds = 0.0;
        bool fromCache = false;
        std::string error;
        std::string cacheNote;           // why the cache wasn't used, if it wasn't
        int tileX = 0, tileY = 0, tileZ = 0;   // which tile (grid of half tiles around the origin)
        Vec3 probeMins, probeMaxs;       // where the probes ended up (Source units)
        float spacing = 0.0f;            // the spacing actually used (wider than asked when the tile was crowded)
    };

    // What the pathing distance callback needs for one sound.
    struct PathCallbackData
    {
        int level = 75;
        const DistanceSettings* distance = nullptr;
    };

    struct ReflectionStats
    {
        int spots = 0;                   // reverb spots in use
        bool sceneLoaded = false;
        bool embree = false;
        uint64_t simulations = 0;
        double lastSimMs = 0.0;
        double maxSimMs = 0.0;
        double lastBuildMs = 0.0;
        float reverbTimes[ 3 ] = { 0, 0, 0 };   // latest RT60 estimate per band (s)
        float roomTimes[ 3 ] = { 0, 0, 0 };     // Eyring from PBS's own rays around you (0: open air, not measured)
        float lateTimes[ 3 ] = { 0, 0, 0 };     // what the late tail rings with (s)
        int farTaps = 0;                 // far echo arrivals around the listener
        float farFirst = 0.0f;           // the first one's delay (s)
        float farDb = -120.0f;           // all of them together, dB re the sound
    };

    class Reflections
    {
    public:
        static constexpr int kSpots = 2;
        static constexpr float kSpotRadius = 160.0f;        // units (~4 m): sounds starting this close use a spot
        static constexpr float kSpotMinDistance = 320.0f;   // units (~8 m): nearer the listener, the shared reverb is the spot
        static constexpr int kSpotLevel = 80;               // sounds this loud make spots
        Reflections();
        ~Reflections();

        // slots: one pathing source per engine voice (0: no pathing).
        bool Init( IPLContext context, IPLHRTF hrtf, int sampleRate, int frameSize, std::string& error, bool startWorker = true, int slots = 0 );
        void Shutdown();

        // Game thread.
        void SetWorld( std::shared_ptr<const geo::World> world, const std::vector<AcousticMaterial>& materials );
        void ClearWorld();
        void SetListener( const ListenerState& listener );
        void SetSettings( const ReflectionSettings& settings );
        void Update();   // collect the latest results; game thread only
        // PBS 2: with a sound map the engine's room reverbs replace the shared reverb simulation and
        // the baked pathing; only the far echo keeps running. Any thread.
        void SetSoundMapMode( bool on );
        bool SoundMapMode() const { return m_soundMapMode.load( std::memory_order_relaxed ); }

        // Pathing (game thread unless noted).
        void SetPathingSettings( const PathingSettings& settings );
        void SetCache( const std::wstring& path, uint64_t mapChecksum );   // before SetWorld; empty = no cache
        void SetDistanceSettings( const DistanceSettings& settings );
        void SetPathSource( uint32_t slot, uint16_t generation, Vec3 position, int level );
        void ClearPathSource( uint32_t slot );
        bool PathResultFor( uint32_t slot, uint16_t generation, PathResult& out ) const;   // audio thread, lock-free
        bool PathingReady() const { return m_pathingReady.load( std::memory_order_acquire ); }
        BakeStatus GetBakeStatus() const;
        void CancelBake();
        // Tests (worker not running): bake for the current scene, then run pathing once.
        bool BakeNow( std::string& error );
        void RunPathingNow();

        // Moving geometry, mirroring Occlusion: brush models of the map (doors, trains) and
        // prop hulls, placed where their entities are and rebuilt when they move.
        void SetModelObject( int key, int model, const geo::Transform& transform );
        void SetHullObject( int key, const std::vector<std::vector<Vec3>>& hulls, int material, const geo::Transform& transform );
        void MoveObject( int key, const geo::Transform& transform );
        void RemoveObject( int key );
        int ObjectCount() const;
        void SaveObj( const std::string& path );   // the current scene, for diagnosis (worker not running)

        // Audio thread, at the start of each block: take over the latest results.
        void BeginBlock();
        // Audio thread: the reverb spot for a sound starting at `position` (-1: the shared reverb),
        // and whether a spot still runs.
        int SpotFor( Vec3 position ) const;
        bool SpotLive( int spot ) const { return spot >= 0 && spot < kSpots && m_spotAudio[ spot ].active; }
        // Audio thread: convolve the shared reverb bus and the spot buses (mono; spotSends may be
        // null), decode once and add to left/right.
        void Process( const float* send, const float* const* spotSends, const float* farSend, float* left, float* right, const ListenerState& listener );
        // Round 14: after a block that wasn't finite, every effect, tail and delay line starts clean
        // with the next Process (a NaN fed to them stayed in their state for good). Any thread.
        void ResetAudio() { m_resetEffect = true; m_resetFar = true; }
        std::vector<FarTap> FarTaps() const { return m_farEcho.Taps(); }
        bool Active() const { return m_ready.load( std::memory_order_acquire ) && m_enabled.load( std::memory_order_relaxed ); }
        // The reverb settings' on/off and loudness (the sound map's room reverbs follow them too).
        bool Enabled() const { return m_enabled.load( std::memory_order_relaxed ); }
        float Level() const { return m_level.load( std::memory_order_relaxed ); }

        // Tests: build the scene (or keep the current one when world is null), apply moving
        // objects and run one simulation now, on the calling thread (the worker must not be
        // running). Returns the reverb times per band.
        bool SimulateNow( std::shared_ptr<const geo::World> world, const std::vector<AcousticMaterial>& materials,
                          const ListenerState& listener, float reverbTimes[ 3 ], std::string& error );

        ReflectionStats Stats() const;

        // The room around a point by a short diffuse ray walk through the solids (Kuttruff): mean
        // free path and mean absorption per band (a ray escaping to the sky counts as absorbed),
        // then Eyring per band. False in the open (most rays escape). Any thread; tests.
        static bool EstimateRoom( const geo::World& world, const std::vector<AcousticMaterial>& materials, Vec3 at, float eyring[ 3 ] );
        // The late tail's reverb time per band from Steam Audio's estimate and the room's Eyring time:
        // Steam's x the shortfall, held between x1 and x1.7 (64 bounces fall 0-40 % short, reverb_rays.md),
        // and what the air takes.
        static void LateTimes( const float steam[ 3 ], const float eyring[ 3 ], bool measured, float out[ 3 ] );

        // Sends a unit click into the reverb on the audio thread and measures what comes out:
        // energy in 0-50 ms, 50-200 ms, 200-500 ms, 0.5-1 s, 1-2 s and 2-3 s relative to the
        // click, in dB. Measured where the audio is made, since only one thread may read the
        // response. ImpulseResult is false until the 3 s are over.
        void RequestImpulse();
        bool ImpulseResult( float windowsDb[ 6 ] ) const;

    private:
        bool BuildScene( const geo::World& world, const std::vector<AcousticMaterial>& materials, std::string& error );
        void ReleaseScene();
        void ApplyObjects();   // worker: place, move and remove object meshes, then commit
        void StartBake( int tileX, int tileY, int tileZ );   // worker: bake (or load) the tile around a grid point
        void StopBake();       // cancel and join the bake, drop its results
        void BakeJob( IPLScene scene, PathingSettings settings, std::wstring cachePath, uint64_t checksum, geo::World const* world, Vec3 boxMins, Vec3 boxMaxs );
        bool TileFor( const ListenerState& listener, const PathingSettings& settings, int& x, int& y, int& z ) const;
        void UpdateTiles( const ListenerState& listener, const PathingSettings& settings );   // worker
        void AdoptProbes();    // worker: take a finished bake into the simulator
        void DropProbes();     // worker
        void RunPathing();     // worker
        void UpdateSpots( const ListenerState& listener, const ReflectionSettings& settings );   // worker, before a simulation
        static std::wstring BakerPath();
        void RunOnce( const ListenerState& listener, const ReflectionSettings& settings );
        void Worker();

        IPLContext m_context = nullptr;
        IPLHRTF m_hrtf = nullptr;
        IPLEmbreeDevice m_embree = nullptr;
        IPLSceneType m_sceneType = IPL_SCENETYPE_DEFAULT;
        IPLSimulator m_simulator = nullptr;
        IPLSource m_source = nullptr;
        IPLScene m_scene = nullptr;
        IPLStaticMesh m_mesh = nullptr;
        IPLReflectionEffect m_effect = nullptr;
        IPLAmbisonicsDecodeEffect m_decode = nullptr;
        IPLAudioBuffer m_in{}, m_ambi{}, m_out{};
        // The late tail (round 11). Worker: the room's Eyring time; game thread (Update): the tail's
        // reverb times and feed; audio thread: the FDN, fed by the convolution's omni channel.
        RoomReverb m_late;
        std::vector<float> m_lateIn;
        std::atomic<float> m_eyring[ 3 ] = { 0.0f, 0.0f, 0.0f };   // 0: open air
        std::atomic<float> m_lateT60[ 3 ] = { 1.0f, 1.0f, 1.0f };
        std::atomic<float> m_lateFeed{ 0.0f };                     // amplitude of the convolution into the FDN
        std::atomic<bool> m_lateOn{ false };
        float m_lateApplied[ 3 ] = { 0.0f, 0.0f, 0.0f };           // audio thread: the times the FDN has
        float m_lateFeedApplied = 0.0f;
        FarEcho m_farEcho;
        bool m_farReady = false;
        int m_sampleRate = 48000;
        int m_frameSize = 256;
        int m_irSize = 0;
        static constexpr float kMaxDuration = 3.0f;
        static constexpr int kMaxRays = 16384;

        struct Object
        {
            // Wanted state (game thread, under m_mutex).
            int model = -1;
            std::vector<std::vector<Vec3>> hulls;
            int material = 0;
            geo::Transform transform;
            bool moved = true;
            bool removed = false;
            // Steam Audio object (worker only): the object's triangles placed in world space.
            // Instanced meshes would avoid rebuilding on every move, but rotated instances
            // reflect wrongly with Embree (moving-object test, 2026-10-12: RT60 0.28 s instead
            // of 1.46 s; Steam Audio's own tracer gets it right but is 2.5x slower).
            IPLStaticMesh mesh = nullptr;
        };

        // Worker input (game thread -> worker).
        mutable std::mutex m_mutex;
        std::unordered_map<int, Object> m_objects;   // guarded; Steam Audio handles touched by the worker only
        std::shared_ptr<const geo::World> m_world;   // the world the scene was built from (worker)
        std::vector<AcousticMaterial> m_materials;   // its materials (worker)
        std::condition_variable m_cv;
        std::shared_ptr<const geo::World> m_pendingWorld;
        std::vector<AcousticMaterial> m_pendingMaterials;
        bool m_worldChanged = false;
        bool m_clear = false;
        ListenerState m_listener;
        ReflectionSettings m_settings;
        bool m_stop = false;
        std::thread m_thread;

        // Shared.
        std::atomic<bool> m_ready{ false };      // a simulation has run for the current scene
        std::atomic<bool> m_enabled{ true };
        std::atomic<float> m_level{ 1.0f };
        std::atomic<bool> m_resetEffect{ false };
        std::atomic<bool> m_resetFar{ false };   // ResetAudio: the far echo too
        std::atomic<uint64_t> m_simulations{ 0 };
        std::atomic<double> m_lastSimMs{ 0.0 }, m_maxSimMs{ 0.0 }, m_lastBuildMs{ 0.0 };
        std::atomic<float> m_rt0{ 0 }, m_rt1{ 0 }, m_rt2{ 0 };
        std::atomic<bool> m_sceneLoaded{ false };
        std::atomic<bool> m_soundMapMode{ false };

        // Reverb spots (experimental). The worker places them and simulates them with the shared
        // reverb; the game thread collects their results with the shared one (one collecting
        // thread, see the top of this file); the audio thread applies them.
        struct Spot { bool active = false; Vec3 position; };
        struct SpotState { bool active = false; Vec3 position; std::chrono::steady_clock::time_point used{}; };
        SpotState m_spots[ kSpots ];                                  // worker
        IPLSource m_spotSource[ kSpots ] = {};
        bool m_spotAdded[ kSpots ] = {};                              // worker
        IPLReflectionEffect m_spotEffect[ kSpots ] = {};
        IPLAudioBuffer m_spotIn[ kSpots ] = {}, m_spotAmbi[ kSpots ] = {};
        Spot m_spotSimulated[ kSpots ];                               // guarded by m_paramsMutex: what the last simulation was for
        uint64_t m_spotSequence = 0;                                  // guarded: simulations finished
        IPLReflectionEffectParams m_spotParams[ kSpots ] = {};        // guarded, collected by Update()
        Spot m_spotPublished[ kSpots ];                               // guarded
        IPLReflectionEffectParams m_spotAudioParams[ kSpots ] = {};   // audio thread
        Spot m_spotAudio[ kSpots ];                                   // audio thread
        int m_spotTail[ kSpots ] = {};                                // audio thread: samples of reverb tail left after a spot ends
        std::atomic<int> m_spotCount{ 0 };

        // Pathing.
        struct PathSlot
        {
            std::atomic<uint16_t> generation{ 0 };
            std::atomic<bool> valid{ false };
            std::atomic<float> eq[ 3 ];
            std::atomic<float> sh[ 4 ];
        };
        struct PathInput
        {
            bool active = false;
            uint16_t generation = 0;
            Vec3 position;
            int level = 75;
        };
        int m_slots = 0;
        std::unique_ptr<PathSlot[]> m_pathSlots;          // results, audio thread reads
        std::vector<PathInput> m_pathInputs;              // guarded by m_mutex
        std::vector<IPLSource> m_pathSources;             // worker
        std::vector<char> m_pathAdded;                    // worker
        // Per slot (worker): which voice the Steam Audio source belongs to, and the last
        // result with where it was computed. Steam Audio leaves a source's previous result in
        // place when it finds no path, so a new voice gets a fresh source, and a result that
        // doesn't change while the sound or listener moves is treated as "no path".
        std::vector<uint16_t> m_pathGeneration;
        struct LastPath { float values[ 7 ] = {}; Vec3 source, listener; bool has = false; bool stale = false; };
        std::vector<LastPath> m_lastPath;
        std::vector<PathCallbackData> m_callbackData;     // worker
        DistanceSettings m_distance;                      // guarded
        DistanceSettings m_workerDistance;                // worker copy, read by the callback
        PathingSettings m_pathing;                        // guarded
        std::wstring m_cachePath;                         // guarded: file name prefix, without the tile and .dat
        uint64_t m_mapChecksum = 0;                       // guarded
        IPLProbeBatch m_probes = nullptr;                 // worker
        static constexpr int kNoTile = -2147483647;
        int m_tileX = kNoTile, m_tileY = kNoTile, m_tileZ = kNoTile;          // worker: tile of m_probes
        int m_bakingX = kNoTile, m_bakingY = kNoTile, m_bakingZ = kNoTile;    // worker: tile being baked
        int m_failedX = kNoTile, m_failedY = kNoTile, m_failedZ = kNoTile;    // worker: last tile that failed (not retried)
        std::atomic<bool> m_pathingReady{ false };
        std::chrono::steady_clock::time_point m_lastReflections{};

        // The bake thread (A16) runs pbs_baker.exe and waits for it; the bake itself happens
        // in that process, on its own copy of the scene (see bake_job.h).
        std::thread m_bakeThread;
        std::atomic<bool> m_baking{ false };
        std::atomic<bool> m_bakeCancel{ false };
        mutable std::mutex m_bakeMutex;
        BakeStatus m_bakeStatus;                          // guarded by m_bakeMutex
        IPLProbeBatch m_bakedProbes = nullptr;            // guarded by m_bakeMutex: finished, not yet adopted
        float m_appliedLevel = -1.0f;            // audio thread

        // Results handed from the game thread to the audio thread.
        std::mutex m_paramsMutex;
        IPLReflectionEffectParams m_params{};    // guarded
        bool m_hasParams = false;                // guarded
        IPLReflectionEffectParams m_audioParams{};   // audio thread's copy
        bool m_audioHasParams = false;

        // Click measurement (audio thread fills, any thread reads once done).
        std::atomic<bool> m_probeRequest{ false };
        std::atomic<bool> m_probeDone{ false };
        bool m_probeActive = false;
        int64_t m_probeSample = 0;
        double m_probeEnergy[ 6 ] = {};
        std::atomic<float> m_probeDb[ 6 ];
    };
}
