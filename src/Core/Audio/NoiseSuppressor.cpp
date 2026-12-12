#include "NoiseSuppressor.hpp"
#include "IAudioBackend.hpp"

#ifdef ACHERON_HAVE_RNNOISE
#include <rnnoise.h>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace Acheron {
namespace Core {
namespace Audio {

#ifdef ACHERON_HAVE_RNNOISE
static int16_t floatToSample(float v)
{
    v = std::clamp(v, -32768.0f, 32767.0f);
    return static_cast<int16_t>(std::lrintf(v));
}
#endif

NoiseSuppressor::NoiseSuppressor() = default;

NoiseSuppressor::~NoiseSuppressor()
{
#ifdef ACHERON_HAVE_RNNOISE
    for (DenoiseState *s : states) {
        if (s)
            rnnoise_destroy(s);
    }
#endif
}

bool NoiseSuppressor::init()
{
#ifdef ACHERON_HAVE_RNNOISE
    states[0] = rnnoise_create(nullptr);
    return states[0] != nullptr;
#else
    return false;
#endif
}

void NoiseSuppressor::reconfigure(int channels)
{
#ifdef ACHERON_HAVE_RNNOISE
    const bool wantStereo = channels >= 2;
    const bool haveStereo = states[1] != nullptr;
    if (wantStereo == haveStereo)
        return;

    if (wantStereo) {
        states[1] = rnnoise_create(nullptr);
    } else {
        rnnoise_destroy(states[1]);
        states[1] = nullptr;
    }
#else
    (void)channels;
#endif
}

QByteArray NoiseSuppressor::process(const QByteArray &pcmFrame, VoiceProbabilities &outVoiceProbs)
{
    outVoiceProbs.fill(-1.0f);

#ifdef ACHERON_HAVE_RNNOISE
    if (!states[0] || pcmFrame.size() != AUDIO_FRAME_SIZE || rnnoise_get_frame_size() != BLOCK_SAMPLES)
        return pcmFrame;

    const auto *in = reinterpret_cast<const int16_t *>(pcmFrame.constData());

    QByteArray out(AUDIO_FRAME_SIZE, '\0');
    auto *outSamples = reinterpret_cast<int16_t *>(out.data());

    if (states[1]) {
        // stereo
        std::array<float, AUDIO_FRAME_SAMPLES> left;
        std::array<float, AUDIO_FRAME_SAMPLES> right;
        for (int i = 0; i < AUDIO_FRAME_SAMPLES; i++) {
            left[i] = static_cast<float>(in[i * AUDIO_CHANNELS]);
            right[i] = static_cast<float>(in[i * AUDIO_CHANNELS + 1]);
        }
        for (size_t block = 0; block < outVoiceProbs.size(); block++) {
            const size_t off = block * BLOCK_SAMPLES;
            float pl = rnnoise_process_frame(states[0], left.data() + off, left.data() + off);
            float pr = rnnoise_process_frame(states[1], right.data() + off, right.data() + off);
            outVoiceProbs[block] = std::max(pl, pr);
        }
        for (int i = 0; i < AUDIO_FRAME_SAMPLES; i++) {
            outSamples[i * AUDIO_CHANNELS] = floatToSample(left[i]);
            outSamples[i * AUDIO_CHANNELS + 1] = floatToSample(right[i]);
        }
    } else {
        // mono
        std::array<float, AUDIO_FRAME_SAMPLES> mono;
        for (int i = 0; i < AUDIO_FRAME_SAMPLES; i++)
            mono[i] = static_cast<float>(in[i * AUDIO_CHANNELS]);
        for (size_t block = 0; block < outVoiceProbs.size(); block++)
            outVoiceProbs[block] = rnnoise_process_frame(states[0], mono.data() + block * BLOCK_SAMPLES, mono.data() + block * BLOCK_SAMPLES);
        for (int i = 0; i < AUDIO_FRAME_SAMPLES; i++) {
            int16_t s = floatToSample(mono[i]);
            outSamples[i * AUDIO_CHANNELS] = s;
            outSamples[i * AUDIO_CHANNELS + 1] = s;
        }
    }

    return out;
#else
    return pcmFrame;
#endif
}

} // namespace Audio
} // namespace Core
} // namespace Acheron
