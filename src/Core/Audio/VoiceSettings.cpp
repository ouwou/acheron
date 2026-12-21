#include "VoiceSettings.hpp"

#include <QSettings>

namespace Acheron {
namespace Core {
namespace Audio {

namespace {

const char *const INPUT_DEVICE_KEY = "voice/input_device";
const char *const OUTPUT_DEVICE_KEY = "voice/output_device";
const char *const INPUT_GAIN_KEY = "voice/input_gain";
const char *const OUTPUT_VOLUME_KEY = "voice/output_volume";
const char *const VAD_THRESHOLD_KEY = "voice/vad_threshold";
const char *const NOISE_SUPPRESSION_KEY = "voice/noise_suppression";
const char *const RNNOISE_VAD_KEY = "voice/rnnoise_vad";
const char *const AUTOMATIC_GAIN_CONTROL_KEY = "voice/automatic_gain_control";
const char *const OPUS_APPLICATION_KEY = "voice/codec/application";
const char *const OPUS_BITRATE_KEY = "voice/codec/bitrate";
const char *const OPUS_COMPLEXITY_KEY = "voice/codec/complexity";
const char *const OPUS_SIGNAL_TYPE_KEY = "voice/codec/signal_type";
const char *const OPUS_FEC_KEY = "voice/codec/fec";
const char *const OPUS_PACKET_LOSS_KEY = "voice/codec/packet_loss";
const char *const OPUS_DTX_KEY = "voice/codec/dtx";
const char *const OPUS_BITRATE_MODE_KEY = "voice/codec/bitrate_mode";
const char *const OPUS_MAX_BANDWIDTH_KEY = "voice/codec/max_bandwidth";
const char *const OPUS_FRAME_DURATION_KEY = "voice/codec/frame_duration";
const char *const OPUS_LSB_DEPTH_KEY = "voice/codec/lsb_depth";
const char *const JOIN_LEAVE_SOUNDS_KEY = "voice/join_leave_sounds";
const char *const USER_VOLUMES_GROUP = "voice/user_volumes";
const char *const USER_MUTES_GROUP = "voice/user_mutes";

// gains are kept as percentages of the signal, and older builds stored those as whole numbers
constexpr double STORED_PER_GAIN = 100.0;

float storedGain(const QSettings &stored, const QString &key)
{
    return static_cast<float>(stored.value(key, STORED_PER_GAIN).toDouble() / STORED_PER_GAIN);
}

double toStored(float gain)
{
    return gain * STORED_PER_GAIN;
}

} // namespace

VoiceSettings VoiceSettings::load()
{
    const QSettings stored;
    const VoiceSettings defaults;
    VoiceSettings settings;
    settings.inputDevice = stored.value(INPUT_DEVICE_KEY).toByteArray();
    settings.outputDevice = stored.value(OUTPUT_DEVICE_KEY).toByteArray();
    settings.inputGain = storedGain(stored, INPUT_GAIN_KEY);
    settings.outputVolume = storedGain(stored, OUTPUT_VOLUME_KEY);
    settings.vadThreshold = stored.value(VAD_THRESHOLD_KEY, defaults.vadThreshold).toInt();
    settings.noiseSuppression = stored.value(NOISE_SUPPRESSION_KEY, defaults.noiseSuppression).toBool();
    settings.rnnoiseVad = stored.value(RNNOISE_VAD_KEY, defaults.rnnoiseVad).toBool();
    settings.automaticGainControl = stored.value(AUTOMATIC_GAIN_CONTROL_KEY, defaults.automaticGainControl).toBool();
    settings.opusApplication = stored.value(OPUS_APPLICATION_KEY, defaults.opusApplication).toInt();
    settings.opusBitrateKbps = stored.value(OPUS_BITRATE_KEY, defaults.opusBitrateKbps).toInt();
    settings.opusComplexity = stored.value(OPUS_COMPLEXITY_KEY, defaults.opusComplexity).toInt();
    settings.opusSignalType = stored.value(OPUS_SIGNAL_TYPE_KEY, defaults.opusSignalType).toInt();
    settings.opusFec = stored.value(OPUS_FEC_KEY, defaults.opusFec).toBool();
    settings.opusPacketLossPercent = stored.value(OPUS_PACKET_LOSS_KEY, defaults.opusPacketLossPercent).toInt();
    settings.opusDtx = stored.value(OPUS_DTX_KEY, defaults.opusDtx).toBool();
    settings.opusBitrateMode = stored.value(OPUS_BITRATE_MODE_KEY, defaults.opusBitrateMode).toInt();
    settings.opusMaxBandwidth = stored.value(OPUS_MAX_BANDWIDTH_KEY, defaults.opusMaxBandwidth).toInt();
    settings.opusFrameDuration = stored.value(OPUS_FRAME_DURATION_KEY, defaults.opusFrameDuration).toInt();
    settings.opusLsbDepth = stored.value(OPUS_LSB_DEPTH_KEY, defaults.opusLsbDepth).toInt();
    settings.joinLeaveSounds = stored.value(JOIN_LEAVE_SOUNDS_KEY, defaults.joinLeaveSounds).toBool();
    return settings;
}

void VoiceSettings::saveAndApply() const
{
    QSettings stored;
    stored.setValue(INPUT_DEVICE_KEY, inputDevice);
    stored.setValue(OUTPUT_DEVICE_KEY, outputDevice);
    stored.setValue(INPUT_GAIN_KEY, toStored(inputGain));
    stored.setValue(OUTPUT_VOLUME_KEY, toStored(outputVolume));
    stored.setValue(VAD_THRESHOLD_KEY, vadThreshold);
    stored.setValue(NOISE_SUPPRESSION_KEY, noiseSuppression);
    stored.setValue(RNNOISE_VAD_KEY, rnnoiseVad);
    stored.setValue(AUTOMATIC_GAIN_CONTROL_KEY, automaticGainControl);
    stored.setValue(OPUS_APPLICATION_KEY, opusApplication);
    stored.setValue(OPUS_BITRATE_KEY, opusBitrateKbps);
    stored.setValue(OPUS_COMPLEXITY_KEY, opusComplexity);
    stored.setValue(OPUS_SIGNAL_TYPE_KEY, opusSignalType);
    stored.setValue(OPUS_FEC_KEY, opusFec);
    stored.setValue(OPUS_PACKET_LOSS_KEY, opusPacketLossPercent);
    stored.setValue(OPUS_DTX_KEY, opusDtx);
    stored.setValue(OPUS_BITRATE_MODE_KEY, opusBitrateMode);
    stored.setValue(OPUS_MAX_BANDWIDTH_KEY, opusMaxBandwidth);
    stored.setValue(OPUS_FRAME_DURATION_KEY, opusFrameDuration);
    stored.setValue(OPUS_LSB_DEPTH_KEY, opusLsbDepth);
    stored.setValue(JOIN_LEAVE_SOUNDS_KEY, joinLeaveSounds);
    VoiceSettingsNotifier *notifier = VoiceSettingsNotifier::instance();
    emit notifier->changed();
}

VoiceSettingsNotifier *VoiceSettingsNotifier::instance()
{
    static VoiceSettingsNotifier notifier;
    return &notifier;
}

QHash<Snowflake, float> savedUserVolumes()
{
    QSettings stored;
    stored.beginGroup(USER_VOLUMES_GROUP);
    QHash<Snowflake, float> volumes;
    for (const QString &key : stored.childKeys())
        volumes.insert(Snowflake(key.toULongLong()), storedGain(stored, key));
    return volumes;
}

void saveUserVolume(Snowflake userId, float gain)
{
    QSettings stored;
    stored.beginGroup(USER_VOLUMES_GROUP);
    const QString key = QString::number(static_cast<quint64>(userId));
    if (gain == 1.0f)
        stored.remove(key);
    else
        stored.setValue(key, toStored(gain));
}

QSet<Snowflake> savedUserMutes()
{
    QSettings stored;
    stored.beginGroup(USER_MUTES_GROUP);
    QSet<Snowflake> muted;
    for (const QString &key : stored.childKeys())
        muted.insert(Snowflake(key.toULongLong()));
    return muted;
}

void saveUserMuted(Snowflake userId, bool muted)
{
    QSettings stored;
    stored.beginGroup(USER_MUTES_GROUP);
    const QString key = QString::number(static_cast<quint64>(userId));
    if (muted)
        stored.setValue(key, true);
    else
        stored.remove(key);
}

} // namespace Audio
} // namespace Core
} // namespace Acheron
