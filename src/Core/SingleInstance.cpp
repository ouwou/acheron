#include "SingleInstance.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QThread>

namespace Acheron {
namespace Core {

static QString dataDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir;
}

SingleInstance::SingleInstance(QObject *parent)
    : QObject(parent),
      // local server names are shared by everyone on the machine, so tell copies apart by their data folder
      serverName(QStringLiteral("acheron-") +
                 QString::fromLatin1(QCryptographicHash::hash(QDir(dataDir()).absolutePath().toUtf8(),
                                                              QCryptographicHash::Sha1)
                                             .toHex()
                                             .left(16))),
      lock(QDir(dataDir()).filePath(QStringLiteral("instance.lock")))
{
    lock.setStaleLockTime(0); // only ever taken over from a copy that is no longer running
}

bool SingleInstance::claim()
{
    if (lock.tryLock(100)) {
        server = new QLocalServer(this);
        QLocalServer::removeServer(serverName); // left behind by a copy that crashed
        server->setSocketOptions(QLocalServer::UserAccessOption);
        connect(server, &QLocalServer::newConnection, this, [this]() {
            while (QLocalSocket *socket = server->nextPendingConnection()) {
                connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                emit showRequested();
            }
        });
        server->listen(serverName);
        return true;
    }

    // the running one may still be starting up, so give it a moment to start listening
    for (int attempt = 0; attempt < 20; ++attempt) {
        QLocalSocket socket;
        socket.connectToServer(serverName);
        if (socket.waitForConnected(100)) {
            socket.disconnectFromServer();
            return false;
        }
        QThread::msleep(100);
    }
    return false;
}

} // namespace Core
} // namespace Acheron
