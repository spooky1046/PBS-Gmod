#pragma once

// The PBS audio engine for M2: voices with distance, air absorption, doppler, a
// speed-of-sound delay and HRTF, mixed into a master bus with a limiter, played on the
// default output device through miniaudio (WASAPI).
//
// Threads (plan A16):
//  - game thread: all public methods except Render(). Sends commands through a lock-free
//    queue and never waits for the audio thread.
//  - audio thread: Render(), called by the device. No locks, no allocation, no file IO.
//  - decoder thread: inside SoundBank.

#include "../acoustics/early_reflections.h"
#include "../acoustics/occlusion.h"
#include "../acoustics/reflections.h"
#include "../soundmap/propagation.h"
#include "distance.h"
#include "filters.h"
#include "limiter.h"
#include "room_reverb.h"
#include "sound_bank.h"
#include "spsc_queue.h"
#include "types.h"

#include <phonon.h>

#include <atomic>
#include <chrono>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace pbs
{
    struct EngineConfig
    {
        int sampleRate = 48000;
        int frameSize = 256;        // samples per processing block (5.3 ms at 48 kHz)
        int maxVoices = 64;         // sounds heard at once; when full, the quietest gives way
        int reserveVoices = 32;     // extra slots so voices that give way can fade out
        float limiterCeilingDb = -1.0f;
        bool openDevice = true;     // false for offline tests: call Render() yourself
    };

    struct PlayParams
    {
        SoundId sound = 0;
        Vec3 position;
        Vec3 velocity;
        float volume = 1.0f;
        float pitch = 1.0f;         // 1 = original
        int level = 75;             // Source SNDLVL
        uint32_t flags = 0;         // SoundFlags
        bool loop = false;
        bool speedOfSoundDelay = false;
        // Tone (physics impacts: heavier, sharper) and how much it feeds the reverb (less for
        // files with reverb recorded into them, SoundData::bakedReverb; the Lua side decides).
        float lowShelfDb = 0.0f;    // below ~200 Hz
        float highShelfDb = 0.0f;   // above ~3.5 kHz
        float reverbSend = 1.0f;
        // On top of that, for all that rings and echoes of it: a gun that points away from you is quieter
        // for you (its volume), but the room hears it from every side (beta15; Lua's Engine.Muzzle).
        float roomSend = 1.0f;
        // Above ~3.5 kHz too, but of the sound itself only, not of what the rooms and the echo get.
        float directHighDb = 0.0f;
        bool cabinExempt = false;   // part of the vehicle the listener sits in: never muffled by its cabin
        // Attached to the listener (your own gun, a blast that reached you): played at the
        // listener's position plus attachOffset (world axes), following the listener on the audio
        // thread. A sound placed at the eyes from game-thread data trails a moving listener by a
        // frame and swings to the side you move to (test drop 7 feedback).
        bool attached = false;
        Vec3 attachOffset;
        // The game says the sound is in water (brush entities like func_water_analog, which the
        // map geometry doesn't hold). Added to PBS's own check.
        bool inWater = false;
        // Over soft ground (grass, dirt) at a distance, the ground's reflection cancels the
        // middle tones: a dip of this many dB around 500 Hz (0 = none; Lua works it out).
        float groundDipDb = 0.0f;
        // A file with its own recorded echo, in a room that rings (round 11): its recorded tail
        // fades up to this many dB further after the onset, and the room's reverb carries the tail
        // instead (0 = untouched). How much of it applies follows the room's reverb time.
        float tailGateDb = 0.0f;
        // The thing it comes from (Occlusion::SetShapeObject): a car doesn't block its own engine.
        int group = 0;
        // Sounds add-ons play straight from a file (beta12, cl_files.lua): from this far into the file
        // (faded in over 5 ms; past the end of one that doesn't loop: nothing), and never looping, even
        // where the file has loop points (GMod's file channels loop only when told to).
        float startSeconds = 0.0f;
        bool once = false;
    };

    // A person or NPC, as a capsule (Source units): they block a little of what passes them.
    struct Body
    {
        Vec3 bottom, top;
        float radius = 16.0f;
    };

    struct EngineSettings
    {
        DistanceSettings distance;
        float masterGain = 1.0f;          // follows the game volume and focus
        float calibrationGain = 0.3258f;  // -9.74 dB: matches PBS loudness to vanilla (A/B calibration)
        float dopplerAmount = 1.0f;     // 0 = off
        bool hrtf = true;
        bool airAbsorption = true;
        // Direction emphasis on top of the HRTF (0 = natural, 1 = strongest): a sound to the
        // side is quieter in the far ear (up to 9 dB), one above brighter and one below duller
        // (up to 6 dB above 3.5 kHz).
        float widthBoost = 0.0f;
        float heightBoost = 0.0f;
        // Inside a closed vehicle (0 = open or on foot, 1 = fully closed): sounds outside it are
        // quieter (up to 8 dB) and muffled (up to 18 dB above 1.5 kHz).
        float cabinMuffle = 0.0f;
        float ringToneLevel = 0.126f;     // ear-ringing tone cap, -18 dBFS (plan A11)
        // Air rushing past your ears when you move fast (0..1, Lua works it out from your speed).
        float wind = 0.0f;
        // People and NPCs between you and a sound take a little of its treble (0 = off, 1 = full).
        float bodyBlock = 1.0f;
        // Sound from other rooms (the ways through the openings and the next room's reverb heard
        // through them): x0 .. x3 on top of PBS's own level, which is already 3 dB over the
        // physics (drop 9: "through a door too quiet").
        float otherRooms = 1.0f;
        // The first bounce off the walls (acoustics/early_reflections.h; which sounds get it is the
        // occlusion's setting): 1 as the surfaces reflect it, 0 off. It follows the reverb's strength.
        float earlyLevel = 1.0f;
        // Walls and floors that carry sound (acoustics/wall_sound.h; worked out only with the occlusion's
        // `walls` on): 1 as worked out, 0 off.
        float wallSound = 1.0f;
        // How much of a far sound the room it is in takes over (distance.h, ShareWithRoom): 0 none, 0.5 half
        // as much as in reality (in dB), 1 all of it.
        float farRoom = 0.5f;
        // Over everything PBS plays: what the game's player filter does to the rest (cl_engine.lua).
        Tone tone;
    };

    // Deafness after a blast (PBS 2, milestone 5; the player's numbers): after the bang itself,
    // near-total silence (70 dB down at depth 1) under the ringing tone, then hearing comes back,
    // the bass first and the treble last, the tone fading with it.
    struct DeafParams
    {
        float silence = 2.0f;     // s
        float recovery = 5.0f;    // s
        float tone = 1.0f;        // ringing tone, 0..1 of its level setting
        float depth = 1.0f;       // 1: 70 dB down; less is milder
    };

    struct EngineStats
    {
        uint32_t activeVoices = 0;
        uint32_t rejectedVoices = 0;    // full, and the new sound was the quietest
        uint32_t stolenVoices = 0;      // faded out to make room for a louder sound
        uint32_t droppedCommands = 0;   // command queue full
        uint32_t deferredCommands = 0;  // must-arrive commands waiting for room in the queue now
        uint32_t nonFiniteBlocks = 0;   // output blocks silenced because something in them was not finite
        uint32_t repairedVoices = 0;    // voice effects made anew after they put out a non-finite sample
        uint64_t blocks = 0;
        uint64_t lateBlocks = 0;        // processing took longer than the block lasts
        double lastBlockMs = 0.0;
        double maxBlockMs = 0.0;
        float limiterReductionDb = 0.0f;
        uint32_t deviceReroutes = 0;
        uint32_t deviceStops = 0;
        float ring = 0.0f;              // ear ringing right now, 0..1
        float hearing = 1.0f;           // how much you hear right now (mid band, 0..1; deafness)
        bool listenerInWater = false;
        bool deviceRunning = false;
        double deviceLatencyMs = 0.0;   // device buffering (periods x period size) + one engine block
        int deviceSampleRate = 0;
        size_t soundMemoryBytes = 0;
        // PBS 2: the sound map in use, the room you are in (-1: none or outside it) and the room
        // reverbs ringing.
        bool soundMap = false;
        int listenerRegion = -1;
        int roomReverbs = 0;
        uint32_t reverbsTaken = 0;      // times a room's reverb went to a louder room while it still rang
    };

    enum class PlayResult
    {
        Ok,
        NotReady,       // engine not running
        NotLoaded,      // sound not decoded (yet)
        Busy,           // every voice is louder than the new sound
        QueueFull,
    };

    class Engine
    {
    public:
        Engine();
        ~Engine();

        bool Init( const EngineConfig& config, std::string& error );
        void Shutdown();
        bool IsInitialised() const { return m_initialised; }

        SoundBank& Sounds() { return m_sounds; }
        Occlusion* GetOcclusion() { return m_occlusion.get(); }
        Reflections* GetReflections() { return m_reflections.get(); }
        IPLContext Context() const { return m_context; }
        IPLHRTF Hrtf() const { return m_hrtf; }

        VoiceHandle Play( const PlayParams& requested, PlayResult* result = nullptr );
        void Update( VoiceHandle voice, Vec3 position, Vec3 velocity, float volume, float pitch, bool inWater = false );
        void Stop( VoiceHandle voice, float fadeSeconds );
        void StopAll();
        void SetListener( const ListenerState& listener );
        void SetSettings( const EngineSettings& settings );
        void SetPaused( bool paused );
        // Ear ringing after an explosion (plan A12): everything muffled and a high tone that
        // fades over 2 to 7 s. intensity 0..1.
        void EarRing( float intensity, float tone = 1.0f );
        // Deafness (milestone 5). A new blast while deaf keeps whichever leaves you deaf longer.
        void Deafen( const DeafParams& params );
        // Ends a deafness early (respawned): hearing back over fadeSeconds.
        void EndDeafness( float fadeSeconds = 0.5f );
        // How much you hear right now, 0..1 (voice chat follows it in Lua). Any thread.
        float Hearing() const { return m_hearingShared.load( std::memory_order_relaxed ); }
        // People and NPCs near you, for bodyBlock. Game thread, once a frame.
        void SetBodies( const std::vector<Body>& bodies );
        // Diagnostics: the direction a voice was last heard from, in listener space (x right,
        // y up, z back, as Steam Audio's), and where the listener was. False when not playing.
        bool VoiceDirection( VoiceHandle voice, Vec3& direction, Vec3& listener ) const;
        // Tests: everything this voice has put in each ear so far (sum of squares, direct and
        // around-corner paths, before the master volume).
        bool VoiceEnergy( VoiceHandle voice, double out[ 4 ], float& occlusion, bool& pathing ) const;   // direct L/R, path L/R
        // Tests: PBS's own output so far, per ear: voices (dry) and reverb (wet) apart, as sums
        // of squares before the master volume, and the frames rendered. Cumulative.
        void Meter( double out[ 5 ] ) const;
        // True while the voice is still playing (not ended, stopped or stolen). Game thread.
        bool VoiceAlive( VoiceHandle voice );
        // The listener is in water the map doesn't know about (GWater2's fluid): heard as under
        // water, like map water. Game thread.
        void SetSubmerged( bool submerged ) { m_submerged = submerged; }

        // PBS 2: the baked sound map (null: none). With it, a sound in another room comes through
        // the openings between (its ways through the rooms, heard from where they enter yours),
        // every room you can hear rings with its own reverb (yours all round you, the next rooms
        // from their openings), and Steam Audio's reverb and pathing stop; the far echo stays.
        // Game thread. `built`: its Propagator made off the game thread (soundmap/handover.h; round 13),
        // copied here and by the occlusion worker; without it (or for another map) one is built here.
        void SetSoundMap( std::shared_ptr<const soundmap::SoundMap> map, std::shared_ptr<const soundmap::Propagator> built = nullptr );
        bool HasSoundMap() const { return m_soundMap != nullptr; }
        // A door of the sound map (its index there), 0 shut .. 1 open. Game thread.
        void SetDoorOpen( int door, float open );
        // How a sound at `source` travels to `listener` through the sound map (diagnostics,
        // pbs_why). Game thread.
        soundmap::Propagation Travel( Vec3 listener, Vec3 source, int level = 75 ) const
        {
            if ( !m_propagator ) return {};
            if ( !m_occlusion ) return m_propagator->Compute( listener, source );
            m_propagator->farCorners = m_occlusion->Settings().farCorners;
            return m_occlusion->Travel( *m_propagator, listener, source, nullptr, level );
        }

        // How much of a sound PBS doesn't play itself (voice chat, a video on a screen) reaches you:
        // 0..1 of what it is in plain view at that distance (mid band; straight, through walls, round
        // corners, through the rooms). Worked out in the background like a voice's, so ask again as
        // long as it sounds; key: whose it is (an entity), group: as PlayParams::group. Game thread.
        float HearOther( int key, Vec3 at, int group = 0 );

        // Restart the output device (after it was lost or the default device changed).
        bool RestartDevice( std::string& error );

        // Tests only (round 14): the voice's volume becomes NaN on the audio thread, past every check
        // at the boundary, to prove the audio thread's own guards.
        void SpoilVoiceForTest( VoiceHandle voice );
        // Tests only, from the thread that renders: how loud a room's reverb rings (dB; -200: it has none).
        float RoomRingDbForTest( int region ) const;

        EngineStats Stats();

        // Audio thread (or the test harness when openDevice is false).
        void Render( float* interleavedStereo, int frames );

        int SampleRate() const { return m_config.sampleRate; }
        int FrameSize() const { return m_config.frameSize; }

        // Device callbacks (internal).
        void OnDeviceNotification( int type );

    private:
        struct Command;
        struct Voice;
        struct Device;
        struct RoomBus;

        // A room's reverb settings, from the sound map (audio thread reads them).
        struct RegionAcoustic
        {
            float reverbTime[ 3 ] = { 0, 0, 0 };
            float ring = 1.0f;                      // times that it rings (soundmap::OutdoorRing)
            float meanFreePath = 3.0f;
            float reverberant[ 3 ] = { 0, 0, 0 };   // a sound in it: 16 pi / A, its reverberant energy re the direct sound at 1 m
            int bus = 0;                            // the room reverb it rings in: its space's first region (round 11: a hallway's pieces share one)
        };

        void ProcessCommands();
        void RenderBlock( float* left, float* right );
        void RenderVoice( Voice& v, float* left, float* right );
        void ReleaseVoice( Voice& v );
        void DrainFreedSlots();
        bool PushCommand( const Command& c );
        void FlushDeferred();                               // game thread: deferred commands first, in order
        void ResetMixState();                               // audio thread: after a non-finite block, every shared filter and reverb starts clean
        RoomBus* RoomBusFor( int region, float amp );       // audio thread: the reverb ringing for a room (set one up if needed)
        void RenderRoomBuses( float* left, float* right );  // audio thread
        float Loudness( float volume, int level, bool loops, Vec3 position, float reaches = 1.0f ) const;
        float HeardLoudness( size_t slot ) const;
        void MarkStopping( uint32_t slot );

        EngineConfig m_config;
        bool m_initialised = false;

        IPLContext m_context = nullptr;
        IPLHRTF m_hrtf = nullptr;
        SoundBank m_sounds;
        Limiter m_limiter;

        std::vector<std::unique_ptr<Voice>> m_voices;

        // Game-thread view of the slots: which are in use, and enough about each sound to
        // pick the quietest one when every voice is taken.
        struct SlotInfo
        {
            bool busy = false;
            bool stopping = false;    // fading out or ended: doesn't count as heard
            uint16_t generation = 0;
            float volume = 1.0f;
            int level = 75;
            bool loops = false;
            Vec3 position;
            uint64_t order = 0;       // start order, older first when equally quiet
            bool attached = false;    // follows the listener (PlayParams::attached)
            Vec3 attachOffset;
        };
        std::vector<SlotInfo> m_slots;
        uint32_t m_heard = 0;         // busy and not stopping
        uint64_t m_playOrder = 0;
        ListenerState m_gameListener;
        // HearOther: places in the occlusion's list after the voices' own. One not asked about for a
        // second is free again.
        static constexpr int kOthers = 16;
        struct Other { int key = 0; uint16_t generation = 0; bool used = false; std::chrono::steady_clock::time_point asked; };
        Other m_others[ kOthers ];
        DistanceSettings m_gameDistance;
        EngineSettings m_gameSettings;   // the last settings sent, every value finite (round 14)
        bool m_submerged = false;

        static constexpr size_t kCommandCapacity = 4096;
        // Latest-state commands (Update, Listener, Bodies) are refused once fewer than this many
        // places are left, so a Stop or a new sound map still fits while the audio thread is not
        // taking any (the output device is gone). Round 14.
        static constexpr size_t kCommandReserve = 256;
        static constexpr size_t kMaxDeferred = 1024;
        std::unique_ptr<SpscQueue<Command, kCommandCapacity>> m_commands;
        std::unique_ptr<SpscQueue<uint32_t, 1024>> m_freedSlots;
        // Game thread: commands that must arrive (Stop, StopAll, SoundMap, Settings, Pause, Ring)
        // and found the queue full; pushed first, in order, by the next call that sends one.
        std::unique_ptr<std::deque<Command>> m_deferred;
        // Per slot: its voice's direct effect put out a non-finite sample (Steam Audio's air
        // absorption keeps one through iplDirectEffectReset). The audio thread sets it; the game
        // thread makes the slot a new effect before the next sound uses it. Round 14.
        std::unique_ptr<std::atomic<bool>[]> m_poisoned;
        uint32_t m_repairedVoices = 0;
        // Per slot: how much of its voice reaches you right now, its volume left out (distance, walls,
        // the way round, its share of your room's reverb). The audio thread writes it, the game thread
        // picks the quietest voice by it when every one is taken (beta9; it went by distance alone, so
        // a sound behind two walls could push out one you heard).
        struct HeardNow { std::atomic<uint32_t> generation{ 0 }; std::atomic<float> gain{ 0.0f }; };
        std::unique_ptr<HeardNow[]> m_heardNow;
        std::atomic<uint32_t> m_nonFiniteBlocks{ 0 };
        IPLAudioSettings m_audioSettings{};

        // Audio-thread state.
        ListenerState m_listener;
        EngineSettings m_settings;
        bool m_paused = false;
        float m_pauseGain = 1.0f;
        int m_pauseFlush = 0;               // silent blocks still to go through the limiter
        float m_masterApplied = -1.0f;
        std::vector<float> m_mixL, m_mixR, m_pending;   // m_pending: leftover interleaved output
        int m_pendingFrames = 0;

        // Shared counters.
        std::atomic<uint32_t> m_activeVoices{ 0 };
        std::atomic<uint32_t> m_rejected{ 0 };
        std::atomic<uint32_t> m_stolen{ 0 };
        std::atomic<uint32_t> m_dropped{ 0 };
        std::atomic<uint64_t> m_blocks{ 0 };
        std::atomic<uint64_t> m_lateBlocks{ 0 };
        std::atomic<double> m_lastBlockMs{ 0.0 };
        std::atomic<double> m_maxBlockMs{ 0.0 };
        std::atomic<float> m_limiterDb{ 0.0f };
        std::atomic<uint32_t> m_reroutes{ 0 };
        std::atomic<uint32_t> m_deviceStops{ 0 };

        std::unique_ptr<Device> m_device;
        std::unique_ptr<Occlusion> m_occlusion;
        std::unique_ptr<Reflections> m_reflections;
        std::vector<float> m_send;    // reverb bus (mono), audio thread
        std::vector<float> m_farSend; // far echo bus (mono): loud sounds only
        std::vector<float> m_sendTone;   // a voice's send to a room's reverb while it is made
        std::vector<float> m_spotSend[ Reflections::kSpots ];   // reverb spot buses (experimental)

        // Water and ear ringing (audio thread unless noted).
        bool m_listenerInWater = false;
        std::atomic<bool> m_listenerInWaterShared{ false };
        DeafParams m_deaf;                // the current deafness
        bool m_deafActive = false;
        bool m_deafEnding = false;        // ending early
        float m_deafEndRate = 0.0f, m_deafEndProgress = 0.0f;
        float m_deafFrom[ 2 ] = { 1.0f, 1.0f }, m_deafToneFrom = 0.0f;   // hearing and tone when the last blast came
        float m_windState[ 4 ] = {};      // wind noise filters, per ear
        ToneFilter m_tone;
        uint32_t m_windSeed = 12345u;
        float m_windGust = 0.0f;
        static constexpr int kMaxBodies = 24;
        Body m_bodies[ kMaxBodies ];
        int m_bodyCount = 0;              // audio thread
        double m_deafSeconds = 1e9;       // since it started
        float m_hearApplied[ 2 ] = { 1.0f, 1.0f };   // low / high gain at the end of the last block
        float m_toneApplied = 0.0f;
        std::atomic<float> m_ringShared{ 0.0f };
        std::atomic<float> m_hearingShared{ 1.0f };
        struct DirectionProbe
        {
            std::atomic<uint32_t> generation{ 0 };
            std::atomic<float> x{ 0 }, y{ 0 }, z{ 0 }, lx{ 0 }, ly{ 0 }, lz{ 0 };
            std::atomic<double> energyLeft{ 0 }, energyRight{ 0 }, pathLeft{ 0 }, pathRight{ 0 };
            std::atomic<float> occlusion{ 1 };
            std::atomic<bool> pathing{ false };
        };
        std::atomic<double> m_meter[ 5 ] = {};   // dry L, dry R, wet L, wet R, frames (audio thread writes)
        std::vector<float> m_meterCopy[ 2 ];
        std::unique_ptr<DirectionProbe[]> m_directions;   // per slot, audio thread writes
        double m_ringPhase[ 2 ] = { 0.0, 0.0 };
        float m_ringShelfState[ 2 ] = { 0.0f, 0.0f };

        // PBS 2: the sound map. Game thread: the map and a propagator for a sound's travel the
        // moment it starts in your room (in another, and from then on, the occlusion thread works
        // it out; round 14). The room tables
        // handed to the audio thread are kept until shutdown, so it never reads a freed one.
        std::shared_ptr<const soundmap::SoundMap> m_soundMap;
        std::unique_ptr<soundmap::Propagator> m_propagator;
        std::vector<std::unique_ptr<std::vector<RegionAcoustic>>> m_regionTables;
        // Audio thread: the current table, and a few room reverbs, each ringing for one room.
        const RegionAcoustic* m_regions = nullptr;
        int m_regionCount = 0;
        int m_blockRegion = -1;                           // the room you are in, this block
        int m_lastBlockRegion = -1;                       // ... and last block (a change: you walked into another room)
        float m_roomLevel = 1.0f;                         // the reverb setting's loudness (0: off), this block
        float m_roomLevelApplied = -1.0f;
        static constexpr int kRoomBuses = 6;
        static constexpr int kRetireBuses = 2;            // after the room buses: tails that had to give theirs away, fading out
        std::unique_ptr<RoomBus[]> m_roomBuses;
        std::atomic<int> m_listenerRegionShared{ -1 };
        std::atomic<int> m_roomBusesShared{ 0 };
        std::atomic<uint32_t> m_reverbsTaken{ 0 };
        EarlyBus m_earlyBus;                              // the first bounces of every voice
        bool m_earlyNow = false;                          // ... wanted, this block
    };
}
