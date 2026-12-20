#pragma once

#include <QObject>
#include <QString>
#include <QTimer>

#include <functional>
#include <optional>

#include "Core/Snowflake.hpp"
#include "Discord/Objects.hpp"
#include "Discord/PresenceLimiter.hpp"
#include "Discord/SettingsPatch.hpp"
#include "Proto/UserSettings.hpp"

namespace Acheron {
namespace Core {

class OwnStatus : public QObject
{
    Q_OBJECT
public:
    struct Outlet
    {
        std::function<void(const Discord::UpdatePresence &)> sendPresence;
        std::function<void(const QByteArray &, Discord::SettingsPatchCallback)> saveSettings;
        std::function<std::optional<Discord::CustomStatusEmoji>(Snowflake)> findCustomEmoji;
    };

    explicit OwnStatus(Outlet outlet, QObject *parent = nullptr);

    [[nodiscard]] bool isLoaded() const { return loaded; }
    // includes an edit that isn't saved yet
    [[nodiscard]] const Proto::StatusSettings &settings() const { return edited ? *edited : saved; }
    // online, idle, dnd or invisible
    [[nodiscard]] QString status() const;
    // status() with online turned idle while away from the computer
    [[nodiscard]] QString presenceStatus() const;
    [[nodiscard]] std::optional<Proto::CustomStatus> customStatus() const;

    void setStatus(const QString &status);
    void setCustomStatus(const QString &text, bool keepEmoji);

    void handleReady(const Proto::PreloadedUserSettings &settings);
    void handleSettingsChanged(const Proto::PreloadedUserSettings &settings);
    void handleResumed();
    void handleReconnecting();
    void updatePresence();

    void setInputIdle(qint64 idleMs);
    void noteActivity();
    // nullopt never goes idle, afk still follows the push delay
    void setIdleTimeout(std::optional<qint64> timeoutMs);
    // idle and afk at once while locked or asleep, like the official client
    void setSystemState(bool screenLocked, bool asleep);

    // the account's "mobile push notification delay", 0 means always
    [[nodiscard]] uint32_t pushDelaySeconds() const;
    void setPushDelay(uint32_t seconds);

signals:
    void changed();
    void saveFailed(const QString &error);
    void pushDelaySaveFailed(const QString &error);

private:
    void edit(const Proto::StatusSettings &settings);
    void save();
    void onSaved(const Discord::SettingsPatchResult &result);
    void onChanged();
    void scheduleExpiry();
    void onPushDelaySaved(uint32_t sent, const Proto::VoiceAndVideoSettings &before, const Discord::SettingsPatchResult &result);
    bool updateAway();
    [[nodiscard]] Discord::UpdatePresence presence() const;
    [[nodiscard]] Discord::CustomStatusActivity activityFor(const Proto::CustomStatus &custom) const;

    Outlet outlet;
    Proto::StatusSettings saved;
    std::optional<Proto::StatusSettings> edited;
    bool loaded = false;
    bool connected = false;
    bool saveInFlight = false;
    bool editedSinceSave = false;
    QTimer retryTimer;
    QTimer expiryTimer;
    QTimer presenceTimer;
    Discord::PresenceLimiter presenceLimiter;
    QByteArray lastPresence;

    qint64 lastActivityMs;
    qint64 lastNotedActivityMs = 0;
    std::optional<qint64> idleSinceMs;
    // input from before the last lock or sleep doesn't end afk
    std::optional<qint64> systemAwayAtMs;
    bool screenLocked = false;
    bool asleep = false;
    bool afk = false;
    std::optional<qint64> idleTimeoutMs;
    Proto::VoiceAndVideoSettings voiceAndVideo;
};

} // namespace Core
} // namespace Acheron
