#pragma once

#include <QLockFile>
#include <QObject>

class QLocalServer;

namespace Acheron {
namespace Core {

// one acheron per data folder, they'd share the database and settings (#187)
class SingleInstance : public QObject
{
    Q_OBJECT
public:
    explicit SingleInstance(QObject *parent = nullptr);

    // whether this is the first one
    [[nodiscard]] bool claim();
    [[nodiscard]] bool claimOrShowRunning();

signals:
    void showRequested();

private:
    void listen();
    void askRunningToShow();

    QString dataDir;
    QString serverName;
    QLockFile lock;
    QLocalServer *server = nullptr;
};

} // namespace Core
} // namespace Acheron
