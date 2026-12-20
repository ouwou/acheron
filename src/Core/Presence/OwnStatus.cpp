#include "Core/Presence/OwnStatus.hpp"

#include <QDateTime>
#include <QPointer>

#include <algorithm>

#include "Core/Logging.hpp"

namespace Acheron {
namespace Core {

namespace {

constexpr int MaxRetryMs = 30 * 1000;
constexpr uint64_t MaxExpiryWaitMs = 24 * 60 * 60 * 1000;
// the official client's idle timeout, which also caps the push delay
constexpr qint64 OfficialIdleTimeoutMs = 10 * 60 * 1000;
constexpr uint32_t DefaultPushDelaySeconds = 60;

uint64_t nowMs()
{
    return static_cast<uint64_t>(QDateTime::currentMSecsSinceEpoch());
}

bool hasExpired(uint64_t expiresAtMs)
{
    return expiresAtMs != 0 && expiresAtMs <= nowMs();
}

} // namespace

OwnStatus::OwnStatus(Outlet outlet, QObject *parent)
    : QObject(parent), outlet(std::move(outlet)), lastActivityMs(QDateTime::currentMSecsSinceEpoch()), idleTimeoutMs(OfficialIdleTimeoutMs)
{
    for (QTimer *timer : { &retryTimer, &expiryTimer, &presenceTimer })
        timer->setSingleShot(true);
    connect(&retryTimer, &QTimer::timeout, this, &OwnStatus::save);
    connect(&expiryTimer, &QTimer::timeout, this, &OwnStatus::onChanged);
    connect(&presenceTimer, &QTimer::timeout, this, &OwnStatus::updatePresence);
}

QString OwnStatus::status() const
{
    const QString chosen = settings().status.value_or(QString());
    const bool known = chosen == "idle" || chosen == "dnd" || chosen == "invisible";
    return known && !hasExpired(settings().statusExpiresAtMs) ? chosen : QStringLiteral("online");
}

QString OwnStatus::presenceStatus() const
{
    const QString chosen = status();
    return chosen == "online" && idleSinceMs ? QStringLiteral("idle") : chosen;
}

std::optional<Proto::CustomStatus> OwnStatus::customStatus() const
{
    const std::optional<Proto::CustomStatus> &custom = settings().customStatus;
    if (!custom || custom->isEmpty() || hasExpired(custom->expiresAtMs))
        return std::nullopt;
    return custom;
}

void OwnStatus::setStatus(const QString &status)
{
    if (!loaded)
        return;

    Proto::StatusSettings next = settings();
    if (next.status != status || !next.statusCreatedAtMs)
        next.statusCreatedAtMs = nowMs();
    next.status = status;
    next.statusExpiresAtMs = 0;
    edit(next);
}

void OwnStatus::setCustomStatus(const QString &text, bool keepEmoji)
{
    if (!loaded)
        return;

    const Proto::CustomStatus current = customStatus().value_or(Proto::CustomStatus());
    const QString trimmed = text.trimmed();
    if (trimmed == current.text && (keepEmoji || !current.hasEmoji()))
        return;

    Proto::CustomStatus custom;
    custom.text = trimmed;
    if (keepEmoji) {
        custom.emojiId = current.emojiId;
        custom.emojiName = current.emojiName;
    }
    custom.createdAtMs = nowMs();

    Proto::StatusSettings next = settings();
    if (custom.isEmpty())
        next.customStatus.reset();
    else
        next.customStatus = custom;
    edit(next);
}

void OwnStatus::handleReady(const Proto::PreloadedUserSettings &settings)
{
    loaded = true;
    connected = true;
    saved = settings.status.value_or(Proto::StatusSettings());
    lastPresence.clear();
    voiceAndVideo = settings.voiceAndVideo.value_or(Proto::VoiceAndVideoSettings());
    updateAway();
    onChanged();
}

void OwnStatus::handleSettingsChanged(const Proto::PreloadedUserSettings &settings)
{
    if (!loaded)
        return;
    saved = settings.status.value_or(Proto::StatusSettings());
    voiceAndVideo = settings.voiceAndVideo.value_or(Proto::VoiceAndVideoSettings());
    updateAway();
    onChanged();
}

void OwnStatus::handleResumed()
{
    connected = true;
    lastPresence.clear();
    updatePresence();
}

void OwnStatus::handleReconnecting()
{
    connected = false;
}

void OwnStatus::setInputIdle(qint64 idleMs)
{
    const qint64 lastInputMs = QDateTime::currentMSecsSinceEpoch() - idleMs;
    if (!systemAwayAtMs || lastInputMs > *systemAwayAtMs) {
        systemAwayAtMs.reset();
        lastActivityMs = std::max(lastInputMs, lastNotedActivityMs);
    }
    if (updateAway())
        onChanged();
}

void OwnStatus::noteActivity()
{
    lastNotedActivityMs = QDateTime::currentMSecsSinceEpoch();
    lastActivityMs = lastNotedActivityMs;
    systemAwayAtMs.reset();
    if (updateAway())
        onChanged();
}

void OwnStatus::setSystemState(bool nowLocked, bool nowAsleep)
{
    if ((nowLocked && !screenLocked) || (nowAsleep && !asleep))
        systemAwayAtMs = QDateTime::currentMSecsSinceEpoch();
    screenLocked = nowLocked;
    asleep = nowAsleep;
    if (updateAway())
        onChanged();
}

void OwnStatus::setIdleTimeout(std::optional<qint64> timeoutMs)
{
    idleTimeoutMs = timeoutMs;
    if (updateAway())
        onChanged();
}

uint32_t OwnStatus::pushDelaySeconds() const
{
    return voiceAndVideo.afkTimeoutSeconds.value_or(DefaultPushDelaySeconds);
}

void OwnStatus::setPushDelay(uint32_t seconds)
{
    if (!loaded || seconds == pushDelaySeconds())
        return;

    const Proto::VoiceAndVideoSettings before = voiceAndVideo;
    voiceAndVideo.afkTimeoutSeconds = seconds;
    updateAway();
    onChanged();

    QPointer<OwnStatus> self(this);
    outlet.saveSettings(voiceAndVideo.toSettingsPatch(), [self, seconds, before](const Discord::SettingsPatchResult &result) {
        if (self)
            self->onPushDelaySaved(seconds, before, result);
    });
}

void OwnStatus::onPushDelaySaved(uint32_t sent, const Proto::VoiceAndVideoSettings &before, const Discord::SettingsPatchResult &result)
{
    if (result.success)
        return;

    // a later pick or a settings update from elsewhere wins over the rollback
    if (pushDelaySeconds() == sent) {
        voiceAndVideo = before;
        updateAway();
        onChanged();
    }
    emit pushDelaySaveFailed(result.rateLimited ? tr("Rate limited, try again in a moment.") : result.error);
}

// since is the last input, not when idle was noticed
bool OwnStatus::updateAway()
{
    const qint64 awayMs = QDateTime::currentMSecsSinceEpoch() - lastActivityMs;
    const qint64 pushDelayMs = qint64(pushDelaySeconds()) * 1000;
    const bool systemAway = screenLocked || asleep;
    const bool idle = idleTimeoutMs && (awayMs > *idleTimeoutMs || systemAway);
    const bool nextAfk = pushDelayMs == 0 || systemAway || systemAwayAtMs.has_value() || awayMs > std::min(pushDelayMs, OfficialIdleTimeoutMs);
    if (idle == idleSinceMs.has_value() && nextAfk == afk)
        return false;

    if (idle != idleSinceMs.has_value())
        idleSinceMs = idle ? std::optional<qint64>(lastActivityMs) : std::nullopt;
    afk = nextAfk;
    return true;
}

void OwnStatus::edit(const Proto::StatusSettings &settings)
{
    edited = settings;
    editedSinceSave = true;
    onChanged();
    if (!saveInFlight && !retryTimer.isActive())
        save();
}

void OwnStatus::save()
{
    editedSinceSave = false;
    saveInFlight = true;

    QPointer<OwnStatus> self(this);
    outlet.saveSettings(edited->toSettingsPatch(), [self](const Discord::SettingsPatchResult &result) {
        if (self)
            self->onSaved(result);
    });
}

void OwnStatus::onSaved(const Discord::SettingsPatchResult &result)
{
    saveInFlight = false;

    if (result.rateLimited) {
        qCWarning(LogCore) << "OwnStatus: save rate limited, retrying";
        retryTimer.start(std::clamp(result.retryAfterMs.value_or(MaxRetryMs), 0, MaxRetryMs));
        return;
    }

    if (editedSinceSave) {
        save();
        return;
    }

    if (result.success && !result.settingsReceived)
        saved = *edited;
    edited.reset();
    onChanged();

    if (!result.success)
        emit saveFailed(result.error);
}

void OwnStatus::onChanged()
{
    scheduleExpiry();
    updatePresence();
    emit changed();
}

void OwnStatus::scheduleExpiry()
{
    const uint64_t now = nowMs();
    const uint64_t customExpiresAt = settings().customStatus ? settings().customStatus->expiresAtMs : 0;
    uint64_t wait = MaxExpiryWaitMs;
    for (uint64_t expiresAt : { settings().statusExpiresAtMs, customExpiresAt })
        if (expiresAt > now)
            wait = std::min(wait, expiresAt - now);
    expiryTimer.start(static_cast<int>(wait));
}

void OwnStatus::updatePresence()
{
    if (!loaded || !connected)
        return;

    const Discord::UpdatePresence next = presence();
    const QByteArray bytes = next.toJson().toBytes();
    if (bytes == lastPresence) {
        presenceTimer.stop();
        return;
    }

    const auto wait = presenceLimiter.admit(Discord::PresenceLimiter::Clock::now());
    if (wait.count() > 0) {
        presenceTimer.start(static_cast<int>(wait.count()));
        return;
    }

    presenceTimer.stop();
    lastPresence = bytes;
    outlet.sendPresence(next);
}

Discord::UpdatePresence OwnStatus::presence() const
{
    Discord::UpdatePresence presence;
    presence.status = presenceStatus();
    presence.since = idleSinceMs.value_or(0);
    presence.afk = afk;

    const std::optional<Proto::CustomStatus> custom = customStatus();
    if (custom && status() != "invisible")
        presence.activities->append(activityFor(*custom));
    return presence;
}

Discord::CustomStatusActivity OwnStatus::activityFor(const Proto::CustomStatus &custom) const
{
    Discord::CustomStatusActivity activity;
    if (!custom.text.isEmpty())
        activity.state = custom.text;
    activity.expiresAtMs = static_cast<qint64>(custom.expiresAtMs);
    if (custom.label)
        activity.label = *custom.label;

    if (custom.emojiId) {
        if (const auto emoji = outlet.findCustomEmoji(Snowflake(custom.emojiId)))
            activity.emoji = *emoji;
    } else if (!custom.emojiName.isEmpty()) {
        Discord::CustomStatusEmoji emoji;
        emoji.id = nullptr;
        emoji.name = custom.emojiName;
        emoji.animated = false;
        activity.emoji = emoji;
    }
    return activity;
}

} // namespace Core
} // namespace Acheron
