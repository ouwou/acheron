#include "SingleInstance.hpp"

#include "Core/Logging.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>

#ifdef Q_OS_WINDOWS
#include <windows.h>
#endif

namespace Acheron {
namespace Core {

namespace {

constexpr int LockWaitMs = 100;
constexpr int ConnectAttempts = 20;
constexpr int ConnectWaitMs = 100;

QString makeDataDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return QDir(dir).absolutePath();
}

// local server names are machine-wide, so it's named after the data folder
QString serverNameFor(const QString &dataDir)
{
    const QByteArray hash = QCryptographicHash::hash(dataDir.toUtf8(), QCryptographicHash::Sha1).toHex().left(16);
    return QStringLiteral("acheron-") + QString::fromLatin1(hash);
}

} // namespace

SingleInstance::SingleInstance(QObject *parent)
    : QObject(parent), dataDir(makeDataDir()), serverName(serverNameFor(dataDir)), lock(QDir(dataDir).filePath(QStringLiteral("instance.lock")))
{
    // only taken over when the process that left it is gone, never by age
    lock.setStaleLockTime(0);
}

bool SingleInstance::claim()
{
    if (!lock.tryLock(LockWaitMs))
        return false;
    listen();
    return true;
}

bool SingleInstance::claimOrShowRunning()
{
    if (claim())
        return true;
    askRunningToShow();
    return false;
}

void SingleInstance::listen()
{
    server = new QLocalServer(this);
    QLocalServer::removeServer(serverName);
    server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(server, &QLocalServer::newConnection, this, [this]() {
        while (QLocalSocket *socket = server->nextPendingConnection()) {
            socket->deleteLater();
            emit showRequested();
        }
    });
    if (!server->listen(serverName))
        qCWarning(LogCore) << "Can't listen for later launches:" << server->errorString();
}

void SingleInstance::askRunningToShow()
{
#ifdef Q_OS_WINDOWS
    // windows won't let the running one take focus unless the new one hands it over, chromium does this too
    AllowSetForegroundWindow(ASFW_ANY);
#endif

    // it may still be starting up and not listening yet
    for (int attempt = 0; attempt < ConnectAttempts; ++attempt) {
        QLocalSocket socket;
        socket.connectToServer(serverName);
        if (socket.waitForConnected(ConnectWaitMs)) {
            socket.disconnectFromServer();
            return;
        }
        QThread::msleep(ConnectWaitMs);
    }
}

} // namespace Core
} // namespace Acheron
