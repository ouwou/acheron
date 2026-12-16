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
    [[nodiscard]] std::optional<Proto::CustomStatus> customStatus() const;

    void setStatus(const QString &status);
    void setCustomStatus(const QString &text, bool keepEmoji);

    void handleReady(const Proto::PreloadedUserSettings &settings);
    void handleSettingsChanged(const Proto::PreloadedUserSettings &settings);
    void handleResumed();
    void handleReconnecting();
    void updatePresence();

signals:
    void changed();
    void saveFailed(const QString &error);

private:
    void edit(const Proto::StatusSettings &settings);
    void save();
    void onSaved(const Discord::SettingsPatchResult &result);
    void onChanged();
    void scheduleExpiry();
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
};

} // namespace Core
} // namespace Acheron
