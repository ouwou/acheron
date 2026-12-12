#include "Core/Audio/AutomaticGainControl.hpp"

#include <QTest>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

using namespace Acheron::Core::Audio;

namespace {

constexpr int BLOCK = AutomaticGainControl::BLOCK_SAMPLES;
constexpr int CHANNELS = 2;
using Block = std::array<int16_t, BLOCK * CHANNELS>;

float amplitudeOf(float dbfs)
{
    return 32768.0f * std::pow(10.0f, dbfs / 20.0f);
}

struct Talk
{
    float speechDbfs;
    float hissDbfs = -75.0f;
    int talkBlocks = 80;
    int pauseBlocks = 40;
};

struct Heard
{
    float lastSpellDbfs = -100.0f;
    float lowestGainDb = 100.0f;
    float highestGainDb = -100.0f;
};

// a tone while talking and faint hiss throughout, the vad sure of which is which
Heard listen(AutomaticGainControl &agc, const Talk &talk, int seconds)
{
    Heard heard;
    const float toneAmplitude = amplitudeOf(talk.speechDbfs) * std::numbers::sqrt2_v<float>;
    const float hissAmplitude = amplitudeOf(talk.hissDbfs) * std::numbers::sqrt3_v<float>;
    uint32_t seed = 1;
    int64_t sampleIndex = 0;
    double spellEnergy = 0.0;
    int spellSamples = 0;
    Block block;
    for (int b = 0; b < seconds * 100; b++) {
        const int inCycle = b % (talk.talkBlocks + talk.pauseBlocks);
        const bool talking = inCycle < talk.talkBlocks;
        if (talking && inCycle == 0) {
            spellEnergy = 0.0;
            spellSamples = 0;
        }
        for (int i = 0; i < BLOCK; i++, sampleIndex++) {
            seed = seed * 1664525u + 1013904223u;
            const float hiss = (static_cast<float>(seed >> 8) / 16777216.0f * 2.0f - 1.0f) * hissAmplitude;
            const float tone = talking ? toneAmplitude * std::sin(2.0f * std::numbers::pi_v<float> * 220.0f * static_cast<float>(sampleIndex % 48000) / 48000.0f) : 0.0f;
            const auto sample = static_cast<int16_t>(std::lrint(std::clamp(tone + hiss, -32768.0f, 32767.0f)));
            block[i * CHANNELS] = sample;
            block[i * CHANNELS + 1] = sample;
        }
        agc.process(block.data(), CHANNELS, talking ? 1.0f : 0.0f);
        heard.lowestGainDb = std::min(heard.lowestGainDb, agc.gainDb());
        heard.highestGainDb = std::max(heard.highestGainDb, agc.gainDb());
        if (talking) {
            for (int i = 0; i < BLOCK; i++)
                spellEnergy += static_cast<double>(block[i * CHANNELS]) * block[i * CHANNELS];
            spellSamples += BLOCK;
        }
    }
    heard.lastSpellDbfs = static_cast<float>(10.0 * std::log10(spellEnergy / spellSamples / (32768.0 * 32768.0)));
    return heard;
}

} // namespace

class TestAutomaticGainControl : public QObject
{
    Q_OBJECT
private slots:
    void startsAtTheOfficialInitialGain()
    {
        AutomaticGainControl agc;
        QCOMPARE(agc.gainDb(), 15.0f);

        Block block;
        block.fill(10);
        agc.process(block.data(), CHANNELS, 0.0f);
        for (int16_t sample : block)
            QCOMPARE(sample, int16_t(56));
    }

    void bringsAQuietSpeakerUp()
    {
        AutomaticGainControl agc;
        const Heard heard = listen(agc, { .speechDbfs = -40.0f }, 40);
        // speech + headroom ends up at -5 dBFS, and a tone's peaks sit so close to its rms that the headroom bottoms out at 12 dB
        QVERIFY2(std::abs(heard.lastSpellDbfs + 17.0f) < 1.0f, qPrintable(QString::number(heard.lastSpellDbfs)));
        QVERIFY2(agc.gainDb() > 21.0f && agc.gainDb() <= 23.0f, qPrintable(QString::number(agc.gainDb())));
    }

    void leavesALoudSpeakerAlone()
    {
        AutomaticGainControl agc;
        const Heard heard = listen(agc, { .speechDbfs = -8.0f }, 10);
        QCOMPARE(agc.gainDb(), 0.0f);
        QVERIFY2(std::abs(heard.lastSpellDbfs + 8.0f) < 0.5f, qPrintable(QString::number(heard.lastSpellDbfs)));
    }

    void keepsHissUnderTheNoiseCap()
    {
        AutomaticGainControl agc;
        // -50 dBFS of noise at most, so hiss at -60 allows 10 dB; the floor is the quietest 10 ms, a little under the hiss's average
        listen(agc, { .speechDbfs = -40.0f, .hissDbfs = -60.0f }, 20);
        QVERIFY2(agc.gainDb() <= 11.0f, qPrintable(QString::number(agc.gainDb())));
    }

    void ignoresShortBursts()
    {
        AutomaticGainControl agc;
        const Heard heard = listen(agc, { .speechDbfs = -40.0f, .talkBlocks = 10, .pauseBlocks = 20 }, 20);
        QVERIFY2(heard.highestGainDb <= 15.0f, qPrintable(QString::number(heard.highestGainDb)));
    }

    void limiterStopsTheBoostFromWrapping()
    {
        AutomaticGainControl agc;
        int64_t sampleIndex = 0;
        for (int b = 0; b < 20; b++) {
            Block in;
            for (int i = 0; i < BLOCK; i++, sampleIndex++) {
                const auto sample = static_cast<int16_t>(30000.0f * std::sin(2.0f * std::numbers::pi_v<float> * 220.0f * static_cast<float>(sampleIndex) / 48000.0f));
                in[i * CHANNELS] = sample;
                in[i * CHANNELS + 1] = sample;
            }
            Block out = in;
            agc.process(out.data(), CHANNELS, 0.0f);
            for (size_t i = 0; i < in.size(); i++) {
                if (std::abs(in[i]) > 1000)
                    QVERIFY2((in[i] > 0) == (out[i] > 0), qPrintable(QStringLiteral("block %1 sample %2: %3 -> %4").arg(b).arg(i).arg(in[i]).arg(out[i])));
            }
        }
    }

    void resetGoesBackToTheInitialGain()
    {
        AutomaticGainControl agc;
        listen(agc, { .speechDbfs = -8.0f }, 5);
        QVERIFY(agc.gainDb() < 15.0f);
        agc.reset();
        QCOMPARE(agc.gainDb(), 15.0f);
    }
};

QTEST_GUILESS_MAIN(TestAutomaticGainControl)
#include "tst_AutomaticGainControl.moc"
