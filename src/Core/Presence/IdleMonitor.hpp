#pragma once

#include <QObject>

#include <functional>

class QEvent;

namespace Acheron {
namespace Core {

class SystemEventWindow;

// time since the last input anywhere on the system, or in acheron's own windows when the platform can't say. lock and sleep only on windows
class IdleMonitor : public QObject
{
    Q_OBJECT
public:
    explicit IdleMonitor(QObject *parent = nullptr);
    ~IdleMonitor() override;

    // may answer later, d-bus is async
    void query(std::function<void(qint64 idleMs)> callback);

    [[nodiscard]] bool isScreenLocked() const { return screenLocked; }
    [[nodiscard]] bool isAsleep() const { return asleep; }

signals:
    // a click, scroll, key press or focus change in acheron, at most once a second like the official client
    void appInput();
    void systemStateChanged(bool screenLocked, bool asleep);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    friend class SystemEventWindow;
    void setSystemState(bool nowLocked, bool nowAsleep);
    [[nodiscard]] qint64 windowIdleMs() const;

    qint64 lastWindowInputMs;
    qint64 lastAppInputMs = 0;
    bool screenLocked = false;
    bool asleep = false;
#if defined(Q_OS_WIN)
    SystemEventWindow *systemEvents;
#elif defined(ACHERON_IDLE_DBUS)
    bool dbusIdleUnavailable = false;
#endif
};

} // namespace Core
} // namespace Acheron
