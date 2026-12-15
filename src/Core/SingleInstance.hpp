#pragma once

#include <QLockFile>
#include <QObject>

class QLocalServer;

namespace Acheron {
namespace Core {

// One Acheron per data folder (#187): they would share the same database and settings. Opening it
// again brings the running window forward instead, the way the official client does.
class SingleInstance : public QObject
{
    Q_OBJECT
public:
    explicit SingleInstance(QObject *parent = nullptr);

    // true when this is the first one; otherwise the running one has been asked to show itself
    [[nodiscard]] bool claim();

signals:
    void showRequested();

private:
    QString serverName;
    QLockFile lock;
    QLocalServer *server = nullptr;
};

} // namespace Core
} // namespace Acheron
