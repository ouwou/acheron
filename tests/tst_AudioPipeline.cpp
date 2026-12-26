#include "Core/Audio/AudioPipeline.hpp"
#include "Core/Audio/IAudioBackend.hpp"

#include <QSignalSpy>
#include <QTest>

namespace Audio = Acheron::Core::Audio;

namespace {

class FakeBackend : public Audio::IAudioBackend
{
public:
    QList<Audio::AudioDeviceInfo> availableInputDevices() const override { return {}; }
    QList<Audio::AudioDeviceInfo> availableOutputDevices() const override { return {}; }
    QByteArray currentInputDevice() const override { return {}; }
    QByteArray currentOutputDevice() const override { return {}; }
    void setInputDevice(const QByteArray &) override {}
    void setOutputDevice(const QByteArray &) override {}
    bool startCapture() override { return capturing = true; }
    void stopCapture() override { capturing = false; }
    bool startPlayback() override { return true; }
    void stopPlayback() override {}
    bool isCapturing() const override { return capturing; }
    bool isPlaying() const override { return true; }
    int nativeCaptureChannels() const override { return 1; }
    void setInputGain(float) override {}
    void setOutputVolume(float) override {}
    bool pushPlaybackFrame(const int16_t *) override { return true; }
    void playSound(std::shared_ptr<const Audio::SoundClip>, float) override {}

    bool capturing = false;
};

QByteArray frameAt(int16_t level)
{
    QByteArray frame(Audio::AUDIO_FRAME_SIZE, '\0');
    auto *samples = reinterpret_cast<int16_t *>(frame.data());
    for (int i = 0; i < Audio::AUDIO_FRAME_SAMPLES * Audio::AUDIO_CHANNELS; i++)
        samples[i] = i % 4 < 2 ? level : static_cast<int16_t>(-level);
    return frame;
}

const QByteArray voice = frameAt(10000);
const QByteArray quiet = frameAt(0);

} // namespace

class TestAudioPipeline : public QObject
{
    Q_OBJECT
private slots:
    void init();
    void testSpeakingEndsAQuarterSecondAfterVoice();
    void testShortPauseKeepsSpeaking();
    void testPushToTalkSendsOnlyWhileHeld();
    void testPushToTalkReleaseDelay();
    void testSwitchingToPushToTalkStopsSending();

private:
    void capture(const QByteArray &frame);

    std::unique_ptr<FakeBackend> backend;
    std::unique_ptr<Audio::AudioPipeline> pipeline;
};

void TestAudioPipeline::init()
{
    pipeline.reset();
    backend = std::make_unique<FakeBackend>();
    pipeline = std::make_unique<Audio::AudioPipeline>();
    pipeline->setNoiseSuppressionEnabled(false);
    pipeline->setUseRnnoiseVad(false);
    pipeline->setAutomaticGainControlEnabled(false);
    pipeline->start(backend.get(), true);
}

void TestAudioPipeline::capture(const QByteArray &frame)
{
    emit backend->audioCaptured(frame);
    QCoreApplication::processEvents();
}

void TestAudioPipeline::testSpeakingEndsAQuarterSecondAfterVoice()
{
    QSignalSpy speaking(pipeline.get(), &Audio::AudioPipeline::speakingChanged);
    QSignalSpy packets(pipeline.get(), &Audio::AudioPipeline::encodedAudioReady);

    capture(voice);
    QCOMPARE(speaking.size(), 1);
    QCOMPARE(speaking.at(0).at(0).toBool(), true);

    int quietMs = 0;
    while (speaking.size() == 1 && quietMs < 1000) {
        capture(quiet);
        quietMs += Audio::AUDIO_FRAME_DURATION_MS;
    }
    QCOMPARE(speaking.size(), 2);
    QCOMPARE(speaking.at(1).at(0).toBool(), false);
    // the first 20 ms frame reaching past 250 ms of quiet ends it
    QCOMPARE(quietMs, 260);

    int sentFrames = 0;
    for (const QList<QVariant> &packet : packets)
        if (!Audio::isOpusSilence(packet.at(0).toByteArray()))
            sentFrames++;
    QCOMPARE(sentFrames, 1 + 12);
}

void TestAudioPipeline::testShortPauseKeepsSpeaking()
{
    QSignalSpy speaking(pipeline.get(), &Audio::AudioPipeline::speakingChanged);

    capture(voice);
    for (int i = 0; i < 12; i++)
        capture(quiet);
    capture(voice);
    for (int i = 0; i < 12; i++)
        capture(quiet);
    QCOMPARE(speaking.size(), 1);

    capture(quiet);
    QCOMPARE(speaking.size(), 2);
}

void TestAudioPipeline::testPushToTalkSendsOnlyWhileHeld()
{
    QSignalSpy speaking(pipeline.get(), &Audio::AudioPipeline::speakingChanged);
    QSignalSpy packets(pipeline.get(), &Audio::AudioPipeline::encodedAudioReady);
    pipeline->setPushToTalk(true, 0);

    for (int i = 0; i < 20; i++)
        capture(voice);
    QCOMPARE(speaking.size(), 0);
    QCOMPARE(packets.size(), 0);

    pipeline->setTalkKeyHeld(true);
    for (int i = 0; i < 20; i++)
        capture(quiet);
    QCOMPARE(speaking.size(), 1);
    QCOMPARE(packets.size(), 20);

    pipeline->setTalkKeyHeld(false);
    capture(voice);
    QCOMPARE(speaking.size(), 2);
    QCOMPARE(speaking.at(1).at(0).toBool(), false);
    const auto afterRelease = packets.size();
    capture(voice);
    QCOMPARE(packets.size(), afterRelease);
}

void TestAudioPipeline::testPushToTalkReleaseDelay()
{
    QSignalSpy speaking(pipeline.get(), &Audio::AudioPipeline::speakingChanged);
    pipeline->setPushToTalk(true, 400);

    // a long delay mustn't open the mic by itself
    capture(voice);
    QCOMPARE(speaking.size(), 0);

    pipeline->setTalkKeyHeld(true);
    capture(voice);
    pipeline->setTalkKeyHeld(false);
    for (int i = 0; i < 400 / Audio::AUDIO_FRAME_DURATION_MS; i++)
        capture(voice);
    QCOMPARE(speaking.size(), 1);
    capture(voice);
    QCOMPARE(speaking.size(), 2);
}

void TestAudioPipeline::testSwitchingToPushToTalkStopsSending()
{
    QSignalSpy speaking(pipeline.get(), &Audio::AudioPipeline::speakingChanged);
    capture(voice);
    QCOMPARE(speaking.size(), 1);

    pipeline->setPushToTalk(true, 2000);
    capture(voice);
    QCOMPARE(speaking.size(), 2);
    QCOMPARE(speaking.at(1).at(0).toBool(), false);
}

QTEST_GUILESS_MAIN(TestAudioPipeline)
#include "tst_AudioPipeline.moc"
