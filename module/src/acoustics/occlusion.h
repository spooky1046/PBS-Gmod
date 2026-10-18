#pragma once

// Occlusion and transmission for every playing sound (plan A10, M4).
//
// PBS traces against its own map solids (geometry/world.h) rather than Steam Audio's
// simulator for the direct path, so occlusion and wall thickness come from the same closed
// brushes, results repeat exactly, and doors move without scene commits:
//  - occlusion: the fraction of rays from the listener to points on a small sphere around the
//    sound that reach it (volumetric occlusion, a fixed sample pattern);
//  - transmission: for each wall the direct line crosses, a per-band loss from its material
//    and thickness (mass law: +6 dB per doubling of thickness), multiplied over the walls;
//  - bending (diffraction, test drop 7): the shortest way around the obstacles, via one or two
//    corners found by fanning rays out from the listener (and the sound), with the loss of
//    bending around an edge growing with the detour and the frequency (Maekawa's barrier
//    formula). No baking; the engine hears the bent part from the corner it comes round.
//
// A worker thread recomputes all playing sounds at a fixed rate. Play() also gets a one-ray
// estimate on the game thread so a sound behind a wall never starts at full loudness.

#include "../engine/types.h"
#include "../geometry/world.h"
#include "../soundmap/propagation.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace pbs
{
    // Acoustic material (Steam Audio's 3 bands: low, mid, high) plus the thickness its
    // transmission values describe.
    struct AcousticMaterial
    {
        std::string name;
        float absorption[ 3 ] = { 0.10f, 0.20f, 0.30f };
        float scattering = 0.05f;
        float transmission[ 3 ] = { 0.100f, 0.050f, 0.030f };
        float referenceMetres = 0.10f;   // thickness the transmission values are for
        bool open = false;               // grates, foliage: a crossing costs this much regardless of thickness
    };

    struct OcclusionSettings
    {
        bool enabled = true;
        bool thickness = true;
        int samples = 16;                // rays per sound (1 = a single line)
        float radiusMetres = 0.3f;       // size of the sound for volumetric occlusion
        float rateHz = 40.0f;
        // The least a blocked sound keeps, per band: energy that reaches you some other way
        // (reflections, paths too long to find); 0 disables it.
        float floor[ 3 ] = { 0.18f, 0.08f, 0.03f };
        bool bending = true;             // look for the way around corners
    };

    struct DirectPath
    {
        float occlusion = 1.0f;          // 1 = fully visible, 0 = fully blocked
        float transmission[ 3 ] = { 1.0f, 1.0f, 1.0f };
        // The way around: per-band amplitude of bending round the edges (distance not included),
        // the length of that path, and the corner it arrives from. bent is false when no way was
        // found (or none was looked for).
        bool bent = false;
        float bend[ 3 ] = { 0.0f, 0.0f, 0.0f };
        float bendLength = 0.0f;         // units
        Vec3 bendFrom;
    };

    // Loss in dB of bending round an edge with a detour of excessMetres, at a frequency
    // (Maekawa 1968, thin barrier: 10 log10( 3 + 20 N ), N = 2 * detour / wavelength), at most 25 dB.
    float EdgeLossDb( float excessMetres, float hz );

    struct OcclusionStats
    {
        bool worldLoaded = false;
        uint64_t updates = 0;            // per-sound results computed
        double lastPassMs = 0.0;         // time of the last pass over all sounds
        double maxPassMs = 0.0;
        int activeSources = 0;
        int objects = 0;
    };

    class Occlusion
    {
    public:
        explicit Occlusion( int slots );
        ~Occlusion();

        void Start();
        void Stop();

        // Game thread. The world must be fully built, with surfaceMaterial filled in.
        void SetWorld( std::shared_ptr<const geo::World> world, std::vector<AcousticMaterial> materials );
        void ClearWorld();
        bool HasWorld() const;
        bool WorldLoaded() const { return m_worldFlag.load( std::memory_order_relaxed ); }   // lock-free (audio thread)
        void SetSettings( const OcclusionSettings& settings );

        void SetListener( Vec3 ear );
        void SetSource( uint32_t slot, uint16_t generation, Vec3 position );
        void ClearSource( uint32_t slot );

        // Moving geometry: a brush model of the map (doors, trains) or a set of hulls, placed
        // by its entity's transform. key is the entity index.
        void SetModelObject( int key, int model, const geo::Transform& transform );
        void SetHullObject( int key, const std::vector<std::vector<Vec3>>& hulls, int material, const geo::Transform& transform );
        void MoveObject( int key, const geo::Transform& transform );
        void RemoveObject( int key );

        // A one-line estimate, safe on any thread (used when a sound starts).
        DirectPath Estimate( Vec3 listener, Vec3 source ) const;
        bool InWater( Vec3 p ) const;   // any thread
        // Full computation for one source, bending included (tests).
        DirectPath Compute( Vec3 listener, Vec3 source ) const;

        // Audio thread: the latest result for a voice, false when there is none for this
        // generation yet.
        bool Result( uint32_t slot, uint16_t generation, DirectPath& out ) const;

        // PBS 2: the baked sound map. With it, each sound's ways through the rooms and its echo
        // into yours are worked out as well (soundmap/propagation.h), and the bending search is
        // skipped for sounds in another room (the ways replace it). Game thread.
        void SetSoundMap( std::shared_ptr<const soundmap::SoundMap> map );
        void SetDoorOpen( int door, float open );   // the door's index in the sound map, 0 shut .. 1 open
        // Audio thread, lock-free: the latest for a voice (false: none yet, or no sound map).
        bool PropagationFor( uint32_t slot, uint16_t generation, soundmap::Propagation& out ) const;
        int ListenerRegion() const { return m_listenerRegion.load( std::memory_order_relaxed ); }

        OcclusionStats Stats() const;

        // Wall crossings along a line, for tests and the debug view: material and metres.
        struct Crossing { int material; float metres; };
        std::vector<Crossing> Crossings( Vec3 a, Vec3 b ) const;

    private:
        struct Object
        {
            int model = -1;                                    // brush model, or -1 for hulls
            std::shared_ptr<geo::ModelGeometry> hulls;         // when model < 0
            int material = -1;                                 // overrides the surfaces' materials
            geo::Transform transform;
        };

        struct Snapshot
        {
            std::shared_ptr<const geo::World> world;
            std::shared_ptr<const std::vector<AcousticMaterial>> materials;
            std::shared_ptr<const std::unordered_map<int, Object>> objects;
            OcclusionSettings settings;
            int grateMaterial = 0;
            std::shared_ptr<const soundmap::SoundMap> soundMap;
            std::vector<float> doorOpen;
        };

        struct Slot
        {
            std::atomic<uint16_t> generation{ 0 };
            std::atomic<float> occlusion{ 1.0f };
            std::atomic<float> t0{ 1.0f }, t1{ 1.0f }, t2{ 1.0f };
            std::atomic<bool> bent{ false };
            std::atomic<float> b0{ 0.0f }, b1{ 0.0f }, b2{ 0.0f }, bendLength{ 0.0f };
            std::atomic<float> fromX{ 0.0f }, fromY{ 0.0f }, fromZ{ 0.0f };
            std::atomic<bool> valid{ false };
        };

        // Worker: the last bending result per slot, reused between searches.
        struct BendCache { uint16_t generation = 0; bool has = false; DirectPath path; };

        struct SourceInput
        {
            bool active = false;
            uint16_t generation = 0;
            Vec3 position;
        };

        Snapshot Take() const;
        // floor: keep the settings' least for a blocked sound (energy that reaches you some other
        // way); off when the sound map carries that energy itself (ways through the openings).
        DirectPath ComputeWith( const Snapshot& s, Vec3 listener, Vec3 source, int samples, bool floor = true ) const;
        // Points the listener (or a sound) can see, fanned out up to 30 m, for the bending search.
        void Fan( const Snapshot& s, Vec3 origin, int azimuths, bool elevations, std::vector<Vec3>& out ) const;
        // Fills r.bent/bend/bendLength/bendFrom with the best way round, via one corner from
        // `near` (points the listener sees) or two (the second from a fan around the sound).
        void Bend( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& near, DirectPath& r ) const;
        float Visibility( const Snapshot& s, Vec3 a, Vec3 b ) const;      // 1 clear, 0 blocked
        void Transmission( const Snapshot& s, Vec3 a, Vec3 b, float out[ 3 ], std::vector<Crossing>* crossings ) const;
        void Worker();

        mutable std::mutex m_mutex;          // guards everything below up to the slots
        std::shared_ptr<const geo::World> m_world;
        std::shared_ptr<const std::vector<AcousticMaterial>> m_materials;
        std::shared_ptr<const std::unordered_map<int, Object>> m_objects;
        OcclusionSettings m_settings;
        int m_grateMaterial = 0;             // appended to the table: grates are mostly open
        Vec3 m_listener;
        std::vector<SourceInput> m_inputs;

        std::vector<Slot> m_slots;
        std::vector<Vec3> m_pattern;         // unit-sphere sample directions
        std::vector<BendCache> m_bendCache;  // worker

        std::thread m_thread;
        std::condition_variable m_cv;
        bool m_stop = false;

        std::atomic<uint64_t> m_updates{ 0 };
        std::atomic<double> m_lastPassMs{ 0.0 };
        std::atomic<double> m_maxPassMs{ 0.0 };
        std::atomic<int> m_active{ 0 };
        std::atomic<bool> m_worldFlag{ false };
        bool m_newSource = false;   // guarded by m_mutex: a sound started, run a pass now

        std::shared_ptr<const soundmap::SoundMap> m_soundMap;   // guarded by m_mutex
        std::vector<float> m_doorOpen;                          // guarded by m_mutex
        // Published per voice with a sequence count (writer: worker; reader: audio thread).
        struct PropagationSlot
        {
            std::atomic<uint32_t> sequence{ 0 };
            uint16_t generation = 0;
            soundmap::Propagation data;
        };
        std::unique_ptr<PropagationSlot[]> m_propagation;
        std::atomic<int> m_listenerRegion{ -1 };
    };

    // Transmission through `metres` of a material, per band (mass law around its reference).
    void MaterialTransmission( const AcousticMaterial& m, float metres, float out[ 3 ] );
}
