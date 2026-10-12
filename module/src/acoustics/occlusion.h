#pragma once

// Occlusion and transmission for every playing sound (plan A10, M4).
//
// PBS traces against its own map solids (geometry/world.h) rather than Steam Audio's
// simulator for the direct path, so occlusion and wall thickness come from the same closed
// brushes, results repeat exactly, and doors move without scene commits:
//  - occlusion: the fraction of rays from the listener to points on a small sphere around the
//    sound that reach it (volumetric occlusion, a fixed sample pattern);
//  - transmission: for each wall the direct line crosses, a per-band loss from its material
//    and thickness (mass law: +6 dB per doubling of thickness), multiplied over the walls.
//
// A worker thread recomputes all playing sounds at a fixed rate. Play() also gets a one-ray
// estimate on the game thread so a sound behind a wall never starts at full loudness.

#include "../engine/types.h"
#include "../geometry/world.h"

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
        // The least a blocked sound keeps, per band. A stand-in for sound finding its way
        // around obstacles until pathing exists (M5); 0 disables it.
        float floor[ 3 ] = { 0.18f, 0.08f, 0.03f };
    };

    struct DirectPath
    {
        float occlusion = 1.0f;          // 1 = fully visible, 0 = fully blocked
        float transmission[ 3 ] = { 1.0f, 1.0f, 1.0f };
    };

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
        // Full computation for one source (tests and the worker).
        DirectPath Compute( Vec3 listener, Vec3 source ) const;

        // Audio thread: the latest result for a voice, false when there is none for this
        // generation yet.
        bool Result( uint32_t slot, uint16_t generation, DirectPath& out ) const;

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
        };

        struct Slot
        {
            std::atomic<uint16_t> generation{ 0 };
            std::atomic<float> occlusion{ 1.0f };
            std::atomic<float> t0{ 1.0f }, t1{ 1.0f }, t2{ 1.0f };
            std::atomic<bool> valid{ false };
        };

        struct SourceInput
        {
            bool active = false;
            uint16_t generation = 0;
            Vec3 position;
        };

        Snapshot Take() const;
        DirectPath ComputeWith( const Snapshot& s, Vec3 listener, Vec3 source, int samples ) const;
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

        std::thread m_thread;
        std::condition_variable m_cv;
        bool m_stop = false;

        std::atomic<uint64_t> m_updates{ 0 };
        std::atomic<double> m_lastPassMs{ 0.0 };
        std::atomic<double> m_maxPassMs{ 0.0 };
        std::atomic<int> m_active{ 0 };
        std::atomic<bool> m_worldFlag{ false };
    };

    // Transmission through `metres` of a material, per band (mass law around its reference).
    void MaterialTransmission( const AcousticMaterial& m, float metres, float out[ 3 ] );
}
