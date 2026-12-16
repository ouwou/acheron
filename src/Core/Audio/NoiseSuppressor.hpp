#pragma once

#include "IAudioBackend.hpp"

#include <QByteArray>

#include <array>

struct DenoiseState;

namespace Acheron {
namespace Core {
namespace Audio {

class NoiseSuppressor
{
public:
    NoiseSuppressor();
    ~NoiseSuppressor();

    NoiseSuppressor(const NoiseSuppressor &) = delete;
    NoiseSuppressor &operator=(const NoiseSuppressor &) = delete;

    bool init();

    void reconfigure(int channels);

    static constexpr int BLOCK_SAMPLES = 480;
    // rnnoise's speech probability for each 10 ms of a frame, -1 where it didn't run
    using VoiceProbabilities = std::array<float, AUDIO_FRAME_SAMPLES / BLOCK_SAMPLES>;

    // 960 samples stereo int16
    QByteArray process(const QByteArray &pcmFrame, VoiceProbabilities &outVoiceProbs);

private:
    DenoiseState *states[2] = { nullptr, nullptr };
};

} // namespace Audio
} // namespace Core
} // namespace Acheron
