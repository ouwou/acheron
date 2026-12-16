#pragma once

#include <QObject>
#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
#include <QVector>

#include <memory>
#include <optional>
#include <unordered_map>

#include <opus.h>

#include "Core/Snowflake.hpp"

class QTimer;

namespace Acheron {
namespace Core {
namespace Audio {

class IAudioBackend;
class OpusEncoder;
class OpusDecoder;
class JitterBuffer;
class NoiseSuppressor;
class AutomaticGainControl;

struct SpeakerState
{
    std::unique_ptr<OpusDecoder> decoder;
    std::unique_ptr<JitterBuffer> jitterBuffer;
    QVector<QByteArray> pendingFrames; // overflow from multi-frame Opus packets
};

class AudioPipeline : public QObject
{
    Q_OBJECT
public:
    static constexpr quint32 VOICE_CONNECTION_SOURCE = 0;

    explicit AudioPipeline(QObject *parent = nullptr);
    ~AudioPipeline() override;

    void onAudioReceived(quint32 ssrc, uint16_t sequence, uint32_t timestamp, const QByteArray &opusData, std::optional<int> speakingFlags);

public slots:
    void start(IAudioBackend *backend, bool capturing);
    void stop();

    void startCapture();
    void stopCapture();

    void onSourceAudioReceived(quint32 source, quint32 ssrc, uint16_t sequence, uint32_t timestamp, const QByteArray &opusData);
    void setSourceVolume(quint32 source, float volume);
    void removeSource(quint32 source);

    void setSsrcUserId(quint32 ssrc, Snowflake userId);
    void removeUser(Snowflake userId);
    void setDeafened(bool deafened);
    void setUserVolume(Snowflake userId, float volume);
    void setInputDevice(const QByteArray &deviceId);
    void setOutputDevice(const QByteArray &deviceId);
    void setInputGain(float gain);
    void setOutputVolume(float volume);
    void setVadThreshold(float threshold);
    void setNoiseSuppressionEnabled(bool enabled);
    void setUseRnnoiseVad(bool enabled);
    void setAutomaticGainControlEnabled(bool enabled);

    void setOpusApplication(int application);
    void setOpusBitrate(int bitrate);
    void setOpusComplexity(int complexity);
    void setOpusSignalType(int signalType);
    void setOpusFec(bool enabled);
    void setOpusPacketLossPercent(int percent);
    void setOpusDtx(bool enabled);
    void setOpusVbr(bool enabled);
    void setOpusVbrConstraint(bool enabled);
    void setOpusMaxBandwidth(int bandwidth);
    void setOpusFrameDuration(int duration);
    void setOpusLsbDepth(int depth);

signals:
    void encodedAudioReady(const QByteArray &opusData);
    void speakingChanged(bool speaking);
    void audioLevelChanged(float rms);
    void userAudioLevelChanged(Snowflake userId, float rms);
    void userSpeakingChanged(Snowflake userId, bool speaking);

private slots:
    void onAudioCaptured(const QByteArray &pcmData);
    void onMixTick();

private:
    bool detectVoiceActivity(const QByteArray &pcmFrame, float &outRms) const;
    void sendTrailingSilence();
    void noteSpeakingOf(quint32 ssrc, const QByteArray &opusData, std::optional<int> speakingFlags);
    void expireRemoteSpeaking();
    void stopSpeaking(Snowflake userId);
    void initializeEncoder();
    void reconfigureNoiseSuppressorChannels();

    IAudioBackend *audioBackend = nullptr;
    QTimer *mixTimer = nullptr;
    std::unique_ptr<OpusEncoder> encoder;
    std::unique_ptr<NoiseSuppressor> noiseSuppressor;
    std::unique_ptr<AutomaticGainControl> automaticGainControl;
    QByteArray inputDevice;
    std::unordered_map<quint64, SpeakerState> speakers;
    QHash<quint32, float> sourceVolumes;

    QHash<quint32, Snowflake> ssrcToUser;
    QHash<Snowflake, float> userVolumes;

    bool deafened = false;
    bool isSpeaking = false;
    float vadThreshold = 100.0f;
    int msSinceVoice = VOICE_HOLD_MS;

    bool noiseSuppressionEnabled = true;
#ifdef ACHERON_HAVE_RNNOISE
    bool useRnnoiseVad = true;
#else
    bool useRnnoiseVad = false;
#endif
    float vadProbabilityThreshold = 0.5f;
    bool automaticGainControlEnabled = true;

    int opusApplication = OPUS_APPLICATION_VOIP;
    int opusBitrate = 64000;
    int opusComplexity = 5;
    int opusSignalType = OPUS_SIGNAL_VOICE;
    bool opusFec = true;
    int opusPacketLossPercent = 0;
    bool opusDtx = false;
    bool opusVbr = true;
    bool opusVbrConstraint = true;
    int opusMaxBandwidth = OPUS_BANDWIDTH_FULLBAND;
    int opusFrameDuration = OPUS_FRAMESIZE_ARG;
    int opusLsbDepth = 16;

    QElapsedTimer rmsThrottleTimer;
    QElapsedTimer userRmsThrottleTimer;
    QHash<Snowflake, float> pendingUserRms;
    QElapsedTimer speakingClock;
    QHash<Snowflake, qint64> lastVoiceMs;

    static constexpr int TRAILING_SILENCE_FRAMES = 5;
    // the official client stops sending 250 ms after the last 10 ms of voice
    static constexpr int VOICE_HOLD_MS = 250;
    // packets come every 20 ms while someone talks, so this long without one means they vanished without the closing silence
    static constexpr qint64 REMOTE_SPEAKING_HOLD_MS = 500;
    static constexpr qint64 RMS_EMIT_INTERVAL_MS = 60;
};

} // namespace Audio
} // namespace Core
} // namespace Acheron
