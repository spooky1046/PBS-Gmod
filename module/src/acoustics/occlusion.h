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
//    corners found by fanning rays out from the listener (and the sound) and from the edges of
//    the brushes, doors and props in the way, with the loss of bending around an edge growing
//    with the detour and the frequency (Maekawa's barrier formula). A corner once found is held
//    and re-checked with a few rays, and grows into a chain (up to 3 corners, 5 when thorough)
//    as the listener walks round further corners (round 11). No baking; the engine hears the
//    bent part from the corner it comes round.
//
// A worker thread recomputes all playing sounds at a fixed rate. Play() also gets a one-ray
// estimate on the game thread so a sound behind a wall never starts at full loudness.

#include "../engine/types.h"
#include "../geometry/world.h"
#include "../soundmap/propagation.h"
#include "early_reflections.h"
#include "way_round.h"

#include <atomic>
#include <condition_variable>
#include <memory>
#include <unordered_map>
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
        // The transmission above lets far more through than a real wall. A gun keeps that, or a shot next
        // door would be gone; a voice or a step gets what a real one lets through (WallPasses): amplitude
        // at referenceMetres, per band. Below zero: the same for every sound.
        float quiet[ 3 ] = { -1.0f, -1.0f, -1.0f };
        float most = 0.0f;               // ... thicker than this many times the reference counts as that much (0: no limit)
        // What a step puts into a floor of it goes by its weight (wall_sound.h). skin: a thin layer on a
        // slab (carpet, tiles) whose brush is the whole slab: all of it counts, at the slab's weight.
        float density = 1000.0f;         // kg/m^3
        bool skin = false;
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
        // What comes through walls, times this (amplitude; the player's own setting). 1: as worked out.
        float through = 1.0f;
        bool bending = true;             // look for the way around corners
        // Corner search effort: 0 normal (hold a found corner, brush edges, chains up to 3),
        // 1 thorough (bigger candidate budgets and chains up to 5).
        int cornerSearch = 0;
        // The first bounce off the walls (early_reflections.h), with a sound map: EarlyMode.
        int early = EARLY_OFF;
        // How much cars, props and contraptions muffle what is behind them (ThingLossDb): 1 normal, 2 strong.
        float things = 1.0f;
        // Which rooms lie behind the walls round you and what those let through (wall_sound.h).
        bool walls = false;
        // Walls take from quiet sounds what real ones do (AcousticMaterial::quiet). Only together with
        // `walls` and a sound map: without them nothing would be left of a step on the floor above.
        bool blocks = true;
        // Buildings and hills between you and a sound out in the open take what a barrier takes
        // (soundmap::OutdoorEdgeDb), with a sound map: 1, or 0 as until beta14.
        float farCorners = 1.0f;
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
        // What `bend` is made of, dB: edges indoors (and things), and edges out in the open before their
        // limit for a whole way and the sound's level.
        float bendIn[ 3 ] = { 0.0f, 0.0f, 0.0f }, bendOut[ 3 ] = { 0.0f, 0.0f, 0.0f };
    };

    // Loss in dB of bending round an edge with a detour of excessMetres, at a frequency
    // (Maekawa 1968, thin barrier: 10 log10( 3 + 20 N ), N = 2 * detour / wavelength), at most 25 dB.
    float EdgeLossDb( float excessMetres, float hz );

    // Loss in dB of the way round a car, a prop or a contraption (not a wall or a door): in the open
    // no walls bring the sound round to you as they do at a corner (TurnLossCapDb), so an edge costs
    // more. 4 dB under a single edge's (Maekawa), as sound comes over it and round both sides at
    // once; at most 3 / 6 / 12 dB (low, mid, high) times `strength`, and all of that only 25 degrees
    // into its shadow, so nothing steps at the edge. The most it takes is to be tuned by ear.
    float ThingLossDb( float excessMetres, float turnDegrees, int band, float strength );

    struct OcclusionStats
    {
        bool worldLoaded = false;
        uint64_t updates = 0;            // per-sound results computed
        double lastPassMs = 0.0;         // time of the last pass over all sounds
        double maxPassMs = 0.0;
        double earlyMs = 0.0;            // ... of which the first bounces (early_reflections.h)
        double wallMs = 0.0;             // the last look at the walls round you (wall_sound.h; at most 4 to 8 a second)
        int earlySurfaces = 0;           // flat surfaces round the listener
        int earlyPaths = 0;              // bounces reaching you now, all sounds together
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
        OcclusionSettings Settings() const { std::lock_guard<std::mutex> lock( m_mutex ); return m_settings; }

        void SetListener( Vec3 ear );
        // group: what the sound belongs to (see SetShapeObject). -1: what it was (nothing, for a new generation).
        // level: its SNDLVL, for what walls let through of it (WallPasses). -1: what it was (75 for a new generation).
        void SetSource( uint32_t slot, uint16_t generation, Vec3 position, int group = -1, int level = -1 );
        void ClearSource( uint32_t slot );

        // Moving geometry: a brush model of the map (doors, trains) or a set of hulls, placed
        // by its entity's transform. key is the entity index.
        // group: as a thing's (below): a door never blocks its own creaking.
        void SetModelObject( int key, int model, const geo::Transform& transform, int group = 0 );
        void SetHullObject( int key, const std::vector<std::vector<Vec3>>& hulls, int material, const geo::Transform& transform );
        void MoveObject( int key, const geo::Transform& transform );
        void RemoveObject( int key );
        // Cars, props and contraptions (beta10): the shape of a model once, then any number of objects
        // with it. group: the entity it belongs to (a car's body and all that is parented to it; 0 =
        // none). A thing never blocks the sounds of its own group, and the vehicle you sit in
        // (SetOwnGroup) blocks nothing: its cabin's muffling stands for it.
        void SetShape( const std::string& name, const std::vector<std::vector<Vec3>>& hulls, int material );
        bool SetShapeObject( int key, const std::string& name, int group, const geo::Transform& transform );   // false: SetShape first
        void SetOwnGroup( int group );

        // A one-line estimate, safe on any thread (used when a sound starts).
        DirectPath Estimate( Vec3 listener, Vec3 source, int group = 0, int level = 75 ) const;
        bool InWater( Vec3 p ) const;   // any thread
        // Full computation for one source, bending included (tests).
        DirectPath Compute( Vec3 listener, Vec3 source, int group = 0, int level = 75 ) const;

        // Like Compute, but it keeps the corner(s) found on the previous call while their legs stay
        // clear, and grows the chain when the listener walks past a new corner (the worker's
        // per-voice behaviour, exposed for tests). Reset `hold` for a new sound or a teleport.
        // How broad what hides a sound is (Broad) and how far outside the way round it goes, kept from pass
        // to pass: looked at again every fourth one and followed gently (about 0.3 s). Among railings and
        // along a porch both can be another thing at every step.
        struct Width { float value = -1.0f, place = 1.0f, seen = 0.0f, seenPlace = 1.0f; int pass = 0, looked = 0, followed = 0; };
        struct BendHold { std::vector<Vec3> corners; bool has = false; Width width; };
        // full: a fresh search (else only the held corners are re-checked, as on the worker's
        // passes between searches).
        DirectPath ComputeHold( Vec3 listener, Vec3 source, BendHold& hold, bool full = true ) const;

        // Audio thread: the latest result for a voice, false when there is none for this
        // generation yet.
        bool Result( uint32_t slot, uint16_t generation, DirectPath& out ) const;

        // PBS 2: the baked sound map. With it, each sound's ways through the rooms and its echo
        // into yours are worked out as well (soundmap/propagation.h), and the bending search is
        // skipped for sounds in another room (the ways replace it). Game thread. `built`: the map's
        // Propagator made off the game thread (round 13): the worker copies it instead of building one.
        void SetSoundMap( std::shared_ptr<const soundmap::SoundMap> map, std::shared_ptr<const soundmap::Propagator> built = nullptr );
        void SetDoorOpen( int door, float open );   // the door's index in the sound map, 0 shut .. 1 open
        // Audio thread, lock-free: the latest for a voice (false: none yet, or no sound map).
        bool PropagationFor( uint32_t slot, uint16_t generation, soundmap::Propagation& out ) const;
        // Audio thread, lock-free: a voice's first bounces off the walls (false: none worked out yet).
        bool EarlyFor( uint32_t slot, uint16_t generation, early::Paths& out ) const;
        // The bounces between two places now (tests, pbs_why); any thread.
        early::Paths ComputeEarly( Vec3 listener, Vec3 source ) const;
        int ListenerRegion() const { return m_listenerRegion.load( std::memory_order_relaxed ); }

        OcclusionStats Stats() const;

        // A sound's travel through the rooms with what stands in its ways (BendLegs), worked out on
        // the spot: for tests and the debug view. walk: what one that moves keeps from step to step, as
        // the worker does (made at the first call).
        struct Walk;
        soundmap::Propagation Travel( const soundmap::Propagator& rooms, Vec3 listener, Vec3 source, std::shared_ptr<Walk>* walk = nullptr, int level = 75, int searches = 1 << 30 ) const;
        // Wall crossings along a line, for tests and the debug view: material and metres.
        struct Crossing { int material; float metres; };
        std::vector<Crossing> Crossings( Vec3 a, Vec3 b ) const;

    private:
        struct Object
        {
            int key = 0, group = 0;
            int model = -1;                                    // brush model, or -1 for hulls
            std::shared_ptr<const geo::ModelGeometry> hulls;   // when model < 0
            int material = -1;                                 // overrides the surfaces' materials
            geo::Transform transform;
            // Round 14: its solids' box in its own space, and that box placed by the transform (in
            // the world, a unit wider): a ray that misses it skips the object's own tests.
            Vec3 localMins, localMaxs, mins, maxs;
            // The box round it and everything that touches it (a wall of crates, a contraption): the
            // way round is round all of it. Its own box when it stands alone.
            Vec3 clusterMins, clusterMaxs;
            bool clustered = false;
            bool thing = false;                                // SetShapeObject: not a door or a part of the map
        };
        static void Place( Object& o, const geo::Transform& transform );
        // All of them, read-only once made (beta10: a list with a box tree; a ray looked at every
        // object before, too dear for a few hundred props).
        struct ObjectSet
        {
            std::vector<Object> items;
            geo::Bvh bvh;
            void Finish();   // the tree and the clusters, once the items are in place
            int Find( int key ) const;
        };
        struct Shape { std::shared_ptr<const geo::ModelGeometry> hulls; Vec3 mins, maxs; int material = -1; };
        static bool MakeShape( const std::vector<std::vector<Vec3>>& hulls, int material, Shape& out );
        void PutObject( Object&& o );   // m_mutex held: adds it, or replaces the one with its key

        struct Snapshot
        {
            std::shared_ptr<const geo::World> world;
            std::shared_ptr<const std::vector<AcousticMaterial>> materials;
            std::shared_ptr<const ObjectSet> objects;
            OcclusionSettings settings;
            int grateMaterial = 0;
            int ownGroup = 0;                // the vehicle you sit in
            std::shared_ptr<const soundmap::SoundMap> soundMap;
            std::vector<float> doorOpen;
            std::shared_ptr<const soundmap::Propagator> builtPropagator;
            // For the sound at hand (Aim): what it belongs to, and the objects either end is inside of.
            int group = 0, level = 75;
            std::vector<int> inside;
            bool blocks = false;             // OcclusionSettings::blocks, with all it needs
            std::shared_ptr<const std::vector<float>> outdoors;   // soundmap::OutdoorPlaces of soundMap
            mutable Width* width = nullptr;          // of the sound being worked on, while its held way is looked at
        };
        // Puts both ends out of what they are stuck in (the ear only when it is in a wall).
        static void Aim( Snapshot& s, Vec3& listener, Vec3& source, int group );
        static float FirstHit( const Snapshot& s, Vec3 a, Vec3 b );
        static Vec3 ProbePoint( const Snapshot& s, Vec3 listener, Vec3 source, float radius );
        // Calls visit( object, its geometry ) for the objects whose box the line a-b passes, without
        // those that don't count for the sound at hand.
        template <class F> static void EachCrossed( const Snapshot& s, Vec3 a, Vec3 b, F&& visit );
        static bool InsideObject( const Snapshot& s, Vec3 p );
        // Something on the line a-b, and nothing but things players brought (no wall, no door).
        static bool OnlyThings( const Snapshot& s, Vec3 a, Vec3 b );
        // What stands on the line a-b, each obstacle from where to where (fractions, in order), cars and
        // crates left out: whether there are any (a player's, or the map's own small props) is returned.
        static bool Blockers( const Snapshot& s, Vec3 a, Vec3 b, std::vector<std::pair<float, float>>& out );
        // How much of a building the broadest of them is, 0 to 1, by how far it goes to the sides, or up and
        // down when that is less: up to 1 m (a trunk, a lamp post, a railing's beam) nothing, as sound comes
        // past both sides of it; from 4 m on all. corner: where the way round was found.
        float Broad( const Snapshot& s, Vec3 a, Vec3 b, Vec3 corner, const std::vector<std::pair<float, float>>& blockers ) const;
        void StandIn( const Snapshot& s, Vec3 listener, Vec3 source, DirectPath& r ) const;
        // The same through Snapshot::width, if there is one, and with it place (0 to 1, how far outside).
        float BroadHeld( const Snapshot& s, Vec3 a, Vec3 b, Vec3 corner, const std::vector<std::pair<float, float>>& blockers, float& place ) const;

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
        struct BendCache { uint16_t generation = 0; bool searched = false; bool hasCorner = false; std::vector<Vec3> corners; Width width; };

        struct SourceInput
        {
            bool active = false;
            uint16_t generation = 0;
            Vec3 position;
            int group = 0;
            int level = 75;
        };

        Snapshot Take( bool fold = true ) const;
        // m_mutex held: the objects with every recorded move in them (one copy for all of them).
        std::shared_ptr<const ObjectSet> Objects() const;
        // floor: keep the settings' least for a blocked sound (energy that reaches you some other
        // way); off when the sound map carries that energy itself (ways through the openings).
        DirectPath ComputeWith( const Snapshot& s, Vec3 listener, Vec3 source, int samples, int level, bool floor = true ) const;
        // Points the listener (or a sound) can see, fanned out up to 30 m, for the bending search.
        void Fan( const Snapshot& s, Vec3 origin, int azimuths, bool elevations, std::vector<Vec3>& out ) const;
        // Fills r.bent/bend/bendLength/bendFrom with the best way round, via one corner from
        // `near` (points the listener sees) or two (the second from a fan around the sound).
        // Finds the shortest way round via one or two corners and fills r.bend*; the corners it
        // keeps (each pushed a little into the open) are written to foundCorners when given.
        void Bend( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& near, DirectPath& r, std::vector<Vec3>* foundCorners = nullptr ) const;
        // Loss of a way round a known chain of corners (listener -> corners... -> source).
        void Finish( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& corners, DirectPath& r, std::vector<Vec3>* foundCorners, float open = -1.0f ) const;
        // Re-check a held chain's legs (2-3 rays); recompute the loss when every leg is still clear.
        bool Rebend( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& corners, DirectPath& r, float open = -1.0f ) const;
        // Grow a held chain by one corner when the listener walks past it (cap on the corner count).
        bool ExtendChain( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& near, std::vector<Vec3>& held, DirectPath& r, int cap, float direct ) const;
        // One search step that holds the previous corner(s): a fresh search (full) or a cheap re-check.
        void HeldBend( const Snapshot& s, Vec3 listener, Vec3 source, const std::vector<Vec3>& near, std::vector<Vec3>& held, bool& has, DirectPath& r, bool full ) const;
        float Visibility( const Snapshot& s, Vec3 a, Vec3 b ) const;      // 1 clear, 0 blocked
        void Transmission( const Snapshot& s, Vec3 a, Vec3 b, float out[ 3 ], std::vector<Crossing>* crossings, float* quiet = nullptr ) const;
        // The legs of ways through the rooms that meet a wall inside a room (beta14). The rooms only
        // say that two openings lie in the same one: outdoors that is the whole outdoors, and the way
        // from the roof to the front door went straight down through the house. Such a leg goes round
        // what is in between, as a sound behind a corner does (Bend); where no way round is found, it
        // is as quiet as any sound behind something in your own room (OcclusionSettings::floor).
        // Only the map itself counts: doors have their own loss at the opening. What was found is
        // kept by opening and place (to 16 units), as the map doesn't move; and the corners last found
        // from an opening to you or to a sound are held while you or it move on, as HeldBend does.
        static constexpr int kLegCorners = 12;
        struct LegBend
        {
            float loss[ 3 ] = { 0, 0, 0 };       // dB
            float outdoor[ 3 ] = { 0, 0, 0 };    // dB at edges out in the open (Way::outdoor)
            float extra = 0.0f;                  // units it is longer than the straight line
            Vec3 corners[ kLegCorners ];         // from the leg's free end (you, the sound) to the opening
            int count = 0;                       // 0: no way round found
        };
        struct LegHold { LegBend last; bool known = false; };
        // An opening seen from one of its rooms: places in it that aren't in a wall, and one just in
        // front of it in that room.
        struct Mouth { std::vector<Vec3> spots; Vec3 front; };
        struct LegCache
        {
            std::unordered_map<uint64_t, LegBend> legs, older;   // the older half goes when the newer is full
            std::unordered_map<uint64_t, LegBend> rough;         // this pass only: checked with no time left to search
            std::unordered_map<uint64_t, LegHold> holds;         // by opening and whose end it is
            std::unordered_map<int, Mouth> mouths;               // by opening * 2 + side
            way::Search search;
            void Clear() { legs.clear(); older.clear(); rough.clear(); holds.clear(); mouths.clear(); }
        };
        // The way round from a leg's free end to an opening's mouth in that room (way_round.h); the
        // corners held from before are kept unless the new way is clearly shorter.
        bool LegRound( const Snapshot& bare, const soundmap::SoundMap& map, int region, Vec3 end, Vec3 mouth, const LegBend* held, way::Search& search, float open, LegBend& out ) const;
        bool LegAlong( const Snapshot& bare, Vec3 end, Vec3 mouth, const Vec3* corners, int count, float open, LegBend& out ) const;   // by these corners (a few rays), if they are clear
        // bare: a snapshot of the map alone. who: the sound (its slot and generation). searches: what
        // looking for ways round may still cost, in cubes of air (a thousand take about half a millisecond).
        void BendLegs( const Snapshot& bare, const soundmap::Propagator& rooms, Vec3 listener, Vec3 source, soundmap::WayLegs& legs, soundmap::Propagation& prop, LegCache& cache, uint32_t who, int level, int& searches ) const;
        void Worker();

        mutable std::mutex m_mutex;          // guards everything below up to the slots
        std::shared_ptr<const geo::World> m_world;
        std::shared_ptr<const std::vector<AcousticMaterial>> m_materials;
        mutable std::shared_ptr<const ObjectSet> m_objects;
        std::unordered_map<std::string, Shape> m_shapes;
        int m_ownGroup = 0;
        bool m_running = false;              // the worker folds the moves in
        // Moves not yet in m_objects (round 14): MoveObject copied the whole table for each move
        // (8 us at 200 objects, for every door and prop that moves, up to 20 times a second each);
        // now it records the transform and the next reader (Objects) folds them all in at once.
        mutable std::unordered_map<int, geo::Transform> m_moved;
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
        std::atomic<bool> m_newSource{ false };   // set under m_mutex: a sound started, run a pass now (or take it in mid-pass)

        std::shared_ptr<const soundmap::SoundMap> m_soundMap;   // guarded by m_mutex
        std::shared_ptr<const std::vector<float>> m_outdoors;   // ... and how far its rooms are out in the open
        std::shared_ptr<const soundmap::Propagator> m_builtPropagator;   // guarded by m_mutex: m_soundMap's, or null
        std::vector<float> m_doorOpen;                          // guarded by m_mutex
        // Published per voice with a sequence count (writer: worker; reader: audio thread).
        struct PropagationSlot
        {
            std::atomic<uint32_t> sequence{ 0 };
            uint16_t generation = 0;
            soundmap::Propagation data;
        };
        std::unique_ptr<PropagationSlot[]> m_propagation;
        struct EarlySlot
        {
            std::atomic<uint32_t> sequence{ 0 };
            uint16_t generation = 0;
            early::Paths data;
        };
        std::unique_ptr<EarlySlot[]> m_early;
        std::atomic<double> m_earlyMs{ 0.0 }, m_wallMs{ 0.0 };
        std::atomic<int> m_earlySurfaces{ 0 }, m_earlyPaths{ 0 };
        std::atomic<int> m_listenerRegion{ -1 };
    };

    // Transmission through `metres` of a material, per band (mass law around its reference). quiet: what a
    // real wall of it lets through (AcousticMaterial::quiet).
    void MaterialTransmission( const AcousticMaterial& m, float metres, float out[ 3 ], bool quiet = false );
    // What walls let through of a sound of this level: `loud` of a gun or a blast (140 and up), `quiet` of
    // speech and steps (75 and less), in between by the level (in dB); never more than `loud`. through: the
    // player's "Through walls" (OcclusionSettings::through): times that for loud ones; for quiet ones above 1
    // it divides the loss (twice as much through 54 dB is still nothing). out may be loud or quiet itself.
    float LoudShare( int level );   // 0: 75 and less, 1: 140 and up
    void WallPasses( const float loud[ 3 ], const float quiet[ 3 ], float loudShare, float through, float out[ 3 ] );
    // A stretch of one material along a line, as fractions of it. square: geo::Squareness.
    struct Layer
    {
        float t0, t1;
        int material;
        float square = 1.0f;
    };
    // What a wall of touching layers lets through (amplitude, per band), however they are ordered: their
    // weights add up, as one wall's (mass law). Where two overlap, the one that blocks more counts.
    // metres: the line's length. count > 0.
    void LayersTransmission( const std::vector<AcousticMaterial>& materials, const Layer* layers, size_t count, float metres, float out[ 3 ], bool quiet = false );
}
