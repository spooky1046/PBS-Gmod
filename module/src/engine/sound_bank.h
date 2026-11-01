#pragma once

// Decoded sounds. Lua hands over the raw file bytes (read through GMod's file system); a
// worker thread decodes them to 32-bit float at the engine's sample rate. Nothing here runs
// on the audio thread except reading finished, immutable sound data.

#include "types.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace pbs
{
    struct SoundData
    {
        int channels = 0;              // 1 or 2
        int64_t frames = 0;
        std::vector<float> samples;    // interleaved
        int64_t loopStart = -1;        // loops back to here (frames) when the file has a loop
        int64_t loopEnd = -1;          // loop end, exclusive (frames)
        float bakedReverb = 0.0f;      // reverb recorded into the file: 0 dry, 1 a long tail (BakedReverb)
        int64_t tailStart = -1;        // where that recorded tail begins (frames, 100 ms after the onset; -1: none)

        bool Loops() const { return loopStart >= 0; }
    };

    // A supersonic bullet's crack as it passes: the shock wave's N-wave (a sharp rise, a linear
    // fall through zero, a sharp return; 0.5 ms for a rifle bullet at a few metres), then a
    // short, bright decay. Mono, at sampleRate.
    SoundData MakeBulletCrack( int sampleRate, unsigned seed );

    // A big blast's pressure wave as it passes you: a sharp positive push, a longer pull, and the
    // low thump that follows (40-70 Hz, half a second). Mono, at sampleRate.
    SoundData MakeBlastThump( int sampleRate );

    // Two seconds of white noise at -10 dBFS RMS (tests: every frequency, so direction shows).
    SoundData MakeNoise( int sampleRate );

    // How much reverb a one-shot has recorded into it, 0 (dry) to 1, so PBS's own reverb doesn't
    // stack on it. It looks for one onset that decays like a room does: the loudest moment near
    // the start, a steady fall afterwards that never comes back up like a new sound would, and
    // 300 ms after the peak still within 20 to 38 dB of it.
    float BakedReverb( const SoundData& d, int sampleRate, int64_t* tailStart = nullptr );

    // Reads a WAV's loop points ('smpl' loop or 'cue ' point) into out, scaled to outputRate.
    void ReadLoopPoints( const std::vector<uint8_t>& bytes, int outputRate, SoundData& out );

    enum class SoundState : int
    {
        Missing = -2,
        Failed = -1,
        Pending = 0,
        Ready = 1,
    };

    class SoundBank
    {
    public:
        void Start( int sampleRate );
        void Stop();   // joins the worker; pending requests are dropped

        // Queue a decode. The same name returns the existing id. Called on the game thread.
        SoundId Request( const std::string& name, std::vector<uint8_t> bytes );

        // Decode right away on the calling thread (small files, so a sound's first play isn't
        // a miss). The same name returns the existing id, decoded or not.
        SoundId DecodeNow( const std::string& name, const std::vector<uint8_t>& bytes );

        SoundState State( SoundId id ) const;
        std::string Error( SoundId id ) const;

        // Finished data, or nullptr. The pointer stays valid until Stop().
        const SoundData* Get( SoundId id ) const;

        // A sound made here rather than read from a file (the same name returns the existing
        // id). Game thread.
        SoundId AddMade( const std::string& name, SoundData data );

        size_t MemoryBytes() const { return m_memoryBytes.load(); }

    private:
        struct Entry
        {
            std::string name;
            std::atomic<int> state{ int( SoundState::Pending ) };
            std::string error;
            std::unique_ptr<SoundData> data;
        };

        struct Job
        {
            SoundId id;
            std::vector<uint8_t> bytes;
        };

        void Worker();
        bool Decode( const std::vector<uint8_t>& bytes, SoundData& out, std::string& error ) const;

        int m_sampleRate = 48000;
        mutable std::mutex m_mutex;
        std::condition_variable m_cv;
        std::deque<Job> m_jobs;
        std::unordered_map<std::string, SoundId> m_byName;
        std::vector<std::unique_ptr<Entry>> m_entries;   // index = id - 1
        std::thread m_thread;
        bool m_stop = false;
        std::atomic<size_t> m_memoryBytes{ 0 };
    };
}
