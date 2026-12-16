#include "Session.hpp"

#include <QDebug>
#include <QPointer>
#include <QSettings>

#include <algorithm>

#include "Discord/CurlUtils.hpp"
#include "Presence/IdleMonitor.hpp"
#include "ImageManager.hpp"
#include "Logging.hpp"
#include "TokenStore.hpp"

namespace Acheron {
namespace Core {

Session::Session(QObject *parent) : QObject(parent)
{
    imageManager = new ImageManager(this);
    animatedImageCache = new AnimatedImageCache(imageManager, this);

    for (const auto &acc : repo.getAllAccounts())
        imageManager->setAccountProxy(acc.id, acc.proxy);

    idleMonitor = new IdleMonitor(this);
    connect(idleMonitor, &IdleMonitor::appInput, this, [this]() {
        for (ClientInstance *instance : std::as_const(clients))
            instance->ownStatus()->noteActivity();
    });
    connect(idleMonitor, &IdleMonitor::systemStateChanged, this, [this](bool screenLocked, bool asleep) {
        for (ClientInstance *instance : std::as_const(clients))
            instance->ownStatus()->setSystemState(screenLocked, asleep);
    });
    connect(&idlePollTimer, &QTimer::timeout, this, &Session::pollIdle);
    idlePollTimer.start(IdlePollMs);
}

std::optional<qint64> Session::idleTimeoutMs()
{
    QSettings settings;
    if (!settings.value(AutoIdleKey, true).toBool())
        return std::nullopt;
    return qint64(std::clamp(settings.value(AutoIdleMinutesKey, DefaultIdleMinutes).toInt(), 1, MaxIdleMinutes)) * 60 * 1000;
}

void Session::pollIdle()
{
    const std::optional<qint64> timeoutMs = idleTimeoutMs();
    idleMonitor->query([this, timeoutMs](qint64 idleMs) {
        for (ClientInstance *instance : std::as_const(clients)) {
            instance->ownStatus()->setIdleTimeout(timeoutMs);
            instance->ownStatus()->setInputIdle(idleMs);
        }
    });
}

Session::~Session()
{
    shutdown();
}

void Session::start()
{
    qCDebug(LogCore) << "Session started";
}

void Session::shutdown()
{
    qCDebug(LogCore) << "Session shutdown";
    for (auto it = clients.begin(); it != clients.end(); ++it) {
        it.value()->stop();
    }
    qDeleteAll(clients);
    clients.clear();
}

void Session::connectAccount(Snowflake accountId)
{
    if (connectingAccounts.contains(accountId))
        return;

    if (clients.contains(accountId)) {
        ClientInstance *existing = clients.value(accountId);

        if (existing->state() != ConnectionState::Disconnected) {
            qCWarning(LogCore) << "Account already connected or connecting:" << accountId;
            return;
        }

        // were dead
        clients.take(accountId)->deleteLater();
    }

    AccountInfo acc = repo.getAccount(accountId);
    if (acc.id == 0) {
        qCWarning(LogCore) << "Account not found:" << accountId;
        return;
    }

    Result<QString> token = TokenStore::loadToken(accountId);
    if (!token.success()) {
        qCWarning(LogCore) << "No token found in keychain for account:" << accountId;
        emit connectFailed(accountId, token.error);
        return;
    }
    acc.token = *token.value;

    imageManager->setAccountProxy(acc.id, acc.proxy);

    connectingAccounts.insert(accountId);
    Discord::CurlUtils::ensureBuildNumber(
            imageManager->networkManagerFor(acc.id),
            [self = QPointer<Session>(this), acc]() {
                if (self && self->connectingAccounts.remove(acc.id))
                    self->startInstance(acc);
            });
}

void Session::startInstance(const AccountInfo &acc)
{
    const Snowflake accountId = acc.id;

    auto *instance = new ClientInstance(acc, captchaResolver, this);

    connect(instance, &ClientInstance::stateChanged, this,
            [this, accountId, instance](ConnectionState state) {
                emit connectionStateChanged(accountId, state);

                if (state == ConnectionState::Disconnected) {
                    if (clients.value(accountId) == instance) {
                        clients.take(accountId)->deleteLater();
                    }
                }
            });

    connect(instance, &ClientInstance::detailsUpdated, this, [this](const AccountInfo &info) {
        repo.saveAccount(info);
        emit accountDetailsUpdated(info);
    });

    connect(instance, &ClientInstance::ready, this,
            [this](const Discord::Ready &ready) { emit this->ready(ready); });

    clients.insert(accountId, instance);
    pollIdle();
    instance->ownStatus()->setSystemState(idleMonitor->isScreenLocked(), idleMonitor->isAsleep());

    instance->start();
}

void Session::autoConnectAccounts()
{
    for (const auto &acc : repo.getAllAccounts()) {
        if (acc.autoConnect)
            connectAccount(acc.id);
    }
}

void Session::setAccountProxy(Snowflake accountId, const ProxyConfig &proxy)
{
    repo.updateProxy(accountId, proxy);
    imageManager->setAccountProxy(accountId, proxy);
}

void Session::disconnectAccount(Snowflake accountId)
{
    // cancels a connect still waiting on the build-number fetch
    connectingAccounts.remove(accountId);

    if (!clients.contains(accountId))
        return;

    ClientInstance *instance = clients.take(accountId);

    instance->stop();
}

ClientInstance *Session::client(Snowflake accountId) const
{
    return clients.value(accountId, nullptr);
}

AccountInfo Session::getAccountInfo(Snowflake accountId)
{
    if (clients.contains(accountId)) {
        return clients[accountId]->accountInfo();
    }
    return repo.getAccount(accountId);
}

bool Session::hasActiveConnection() const
{
    for (auto *c : clients)
        if (c->state() == ConnectionState::Connected || c->state() == ConnectionState::Connecting)
            return true;
    return false;
}

} // namespace Core
} // namespace Acheron