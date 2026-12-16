#pragma once

#include <array>
#include <cstdint>

namespace Acheron {
namespace Core {
namespace Audio {

// webrtc's agc2 (adaptive digital gain, then its limiter) set up the way the official client sets it up
class AutomaticGainControl
{
public:
    // webrtc's agc works on 10 ms at a time
    static constexpr int BLOCK_SAMPLES = 480;
    static constexpr int MAX_CHANNELS = 2;

    AutomaticGainControl();

    // `interleaved` is 10 ms at 48 kHz, `speechProbability` a vad's verdict on the same 10 ms
    void process(int16_t *interleaved, int channels, float speechProbability);
    void reset();

    [[nodiscard]] float gainDb() const { return lastGainDb; }

private:
    using Block = std::array<std::array<float, BLOCK_SAMPLES>, MAX_CHANNELS>;

    struct SpeechLevelEstimator
    {
        struct State
        {
            int msToConfidence;
            float weightedLevelSum;
            float weightSum;
        };

        void reset();
        void update(float rmsDbfs, float speechProbability);

        State preliminary;
        State reliable;
        float levelDbfs;
        bool confident;
        int adjacentSpeechBlocks;
    };

    struct SaturationProtector
    {
        static constexpr int PEAK_HISTORY = 4;

        struct State
        {
            float headroomDb;
            std::array<float, PEAK_HISTORY> peaks;
            int peakCount;
            int nextPeak;
            float maxPeakDbfs;
            int msSincePush;
        };

        void reset();
        void analyze(float speechProbability, float peakDbfs, float speechLevelDbfs);

        State preliminary;
        State reliable;
        float headroomDb;
        int adjacentSpeechBlocks;
    };

    struct NoiseFloorEstimator
    {
        void reset();
        [[nodiscard]] float analyze(const Block &block, int channels);

        bool firstPeriod;
        bool preliminarySet;
        float preliminaryEnergy;
        float energy;
        int blocksLeftInPeriod;
    };

    struct Limiter
    {
        void reset();
        void process(Block &block, int channels);

        float envelope;
        float lastScalingFactor;
    };

    void adaptGain(Block &block, int channels, float speechProbability, float noiseDbfs);
    void applyGain(Block &block, int channels, float gainFactor);

    Block block = {};
    SpeechLevelEstimator speech;
    SaturationProtector saturation;
    NoiseFloorEstimator noise;
    Limiter limiter;
    float lastGainDb = 0.0f;
    float appliedGainFactor = 1.0f;
    int blocksUntilGainMayRise = 0;
};

} // namespace Audio
} // namespace Core
} // namespace Acheron
