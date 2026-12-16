#pragma once

#include <QObject>
#include <QMap>
#include <QSet>
#include <QTimer>
#include <memory>
#include <optional>

#include "ClientInstance.hpp"
#include "Storage/AccountRepository.hpp"
#include "Core/Enums.hpp"
#include "Core/AnimatedImageCache.hpp"
#include "Core/ImageManager.hpp"

namespace Acheron {
namespace Core {

class IdleMonitor;

class Session : public QObject
{
    Q_OBJECT
public:
    explicit Session(QObject *parent = nullptr);
    ~Session() override;

    void start();
    void shutdown();

    void connectAccount(Snowflake accountId);
    void disconnectAccount(Snowflake accountId);

    void autoConnectAccounts();

    void setAccountProxy(Snowflake accountId, const ProxyConfig &proxy);

    [[nodiscard]] QList<ClientInstance *> getClients() const { return clients.values(); }
    [[nodiscard]] ClientInstance *client(Snowflake accountId) const;
    [[nodiscard]] AccountInfo getAccountInfo(Snowflake accountId);
    [[nodiscard]] ImageManager *getImageManager() { return imageManager; }
    [[nodiscard]] AnimatedImageCache *getAnimatedImageCache() { return animatedImageCache; }
    [[nodiscard]] bool hasActiveConnection() const;

    static constexpr auto AutoIdleKey = "presence/auto_idle";
    static constexpr auto AutoIdleMinutesKey = "presence/auto_idle_minutes";
    static constexpr int DefaultIdleMinutes = 10;
    static constexpr int MaxIdleMinutes = 720;
    [[nodiscard]] static std::optional<qint64> idleTimeoutMs();
    // reads the idle settings again too
    void pollIdle();

    void setCaptchaResolver(Discord::CaptchaResolver *resolver) { captchaResolver = resolver; }
    [[nodiscard]] Discord::CaptchaResolver *getCaptchaResolver() const { return captchaResolver; }

signals:
    void connectionStateChanged(Snowflake accountId, Core::ConnectionState newState);
    void connectFailed(Snowflake accountId, const QString &reason);
    void accountDetailsUpdated(const Core::AccountInfo &info);

    void ready(const Discord::Ready &ready);

private:
    void startInstance(const AccountInfo &acc);

    static constexpr int IdlePollMs = 10 * 1000;

    ImageManager *imageManager;
    AnimatedImageCache *animatedImageCache;
    Storage::AccountRepository repo;
    QMap<Snowflake, ClientInstance *> clients;
    QSet<Snowflake> connectingAccounts;
    Discord::CaptchaResolver *captchaResolver = nullptr;
    IdleMonitor *idleMonitor;
    QTimer idlePollTimer;
};

} // namespace Core
} // namespace Acheron