#pragma once

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>

#include <opus.h>

#include "Core/Snowflake.hpp"

namespace Acheron {
namespace Core {
namespace Audio {

struct VoiceSettings
{
    QByteArray inputDevice;
    QByteArray outputDevice;
    float inputGain = 1.0f;
    float outputVolume = 1.0f;
    int vadThreshold = 100;
    bool noiseSuppression = true;
    bool rnnoiseVad = true;
    bool automaticGainControl = true;
    int opusApplication = OPUS_APPLICATION_VOIP;
    int opusBitrateKbps = 64;
    int opusComplexity = 5;
    int opusSignalType = OPUS_SIGNAL_VOICE;
    bool opusFec = true;
    int opusPacketLossPercent = 0;
    // in QKeySequence::PortableText; empty turns the hotkey off
    QString muteHotkey = QStringLiteral("Ctrl+Shift+M");
    QString deafenHotkey = QStringLiteral("Ctrl+Shift+D");
    bool globalHotkeys = true; // also while another program has focus
    bool pushToTalk = false; // instead of sending when there's voice
    QString pushToTalkHotkey;
    int pushToTalkReleaseMs = 20;
    bool joinLeaveSounds = true;

    [[nodiscard]] static VoiceSettings load();
    void saveAndApply() const;

    static constexpr int MAX_VAD_THRESHOLD = 2000;
    static constexpr int MAX_PUSH_TO_TALK_RELEASE_MS = 2000;
};

class VoiceSettingsNotifier : public QObject
{
    Q_OBJECT
public:
    [[nodiscard]] static VoiceSettingsNotifier *instance();

signals:
    void changed();

private:
    VoiceSettingsNotifier() = default;
};

[[nodiscard]] QHash<Snowflake, float> savedUserVolumes();
void saveUserVolume(Snowflake userId, float gain);
[[nodiscard]] QSet<Snowflake> savedUserMutes();
void saveUserMuted(Snowflake userId, bool muted);

} // namespace Audio
} // namespace Core
} // namespace Acheron
