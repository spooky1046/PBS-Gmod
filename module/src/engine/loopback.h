#pragma once

// Loopback meter: records what this process (GMod, so both its own sound and PBS) sends to
// the output device, and reports its level. Used to match PBS's loudness
// to vanilla for the A/B switch (plan A11) and to measure real output, since nobody on the
// development side can listen.

#include <atomic>
#include <memory>
#include <string>

namespace pbs
{
    class LoopbackMeter
    {
    public:
        LoopbackMeter();
        ~LoopbackMeter();

        bool Start( std::string& error );
        void Stop();
        bool IsRunning() const;
        // True when only GMod's own audio is captured (Windows 10 2004+), false for the whole mix.
        bool IsProcessOnly() const { return m_processOnly; }

        // Start a new measurement window.
        void Reset();

        // Level of everything captured since the last Reset(): RMS over both channels and
        // sample peak, in dBFS, and the number of frames measured.
        void Read( double& rmsDb, double& peakDb, double& seconds ) const;
        // RMS per channel since the last Reset(), in dBFS.
        void ReadChannels( double& leftDb, double& rightDb ) const;

        void OnFrames( const float* interleavedStereo, unsigned frames );

    private:
        struct Device;
        std::unique_ptr<Device> m_device;
        std::atomic<double> m_sumSquares{ 0.0 };
        std::atomic<double> m_sumLeft{ 0.0 }, m_sumRight{ 0.0 };
        std::atomic<unsigned long long> m_frames{ 0 };
        std::atomic<float> m_peak{ 0.0f };
        unsigned m_sampleRate = 48000;
        bool m_processOnly = false;
    };
}
