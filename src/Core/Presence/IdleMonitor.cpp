#include "IdleMonitor.hpp"

#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wtsapi32.h>
#elif defined(Q_OS_MACOS)
#include <CoreGraphics/CoreGraphics.h>
#elif defined(ACHERON_IDLE_DBUS)
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#endif

namespace Acheron {
namespace Core {

namespace {

constexpr qint64 AppInputThrottleMs = 1000;

} // namespace

#if defined(Q_OS_WIN)
// hidden but top-level, message-only windows don't get power broadcasts
class SystemEventWindow
{
public:
    static constexpr wchar_t ClassName[] = L"AcheronSystemEvents";

    explicit SystemEventWindow(IdleMonitor *monitor) : monitor(monitor)
    {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = windowProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = ClassName;
        RegisterClassW(&windowClass);
        hwnd = CreateWindowExW(0, ClassName, L"", 0, 0, 0, 0, 0, nullptr, nullptr, windowClass.hInstance, nullptr);
        if (!hwnd)
            return;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, LONG_PTR(this));
        WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION);
        // modern standby only sends PBT_APMSUSPEND to windows that register, chromium does this too. windows 8+ so it's looked up
        if (const auto registerSuspendResume = reinterpret_cast<RegisterSuspendResumeFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "RegisterSuspendResumeNotification")))
            suspendResumeNotification = registerSuspendResume(hwnd, DEVICE_NOTIFY_WINDOW_HANDLE);
    }

    ~SystemEventWindow()
    {
        if (!hwnd)
            return;
        if (suspendResumeNotification) {
            if (const auto unregisterSuspendResume = reinterpret_cast<UnregisterSuspendResumeFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "UnregisterSuspendResumeNotification")))
                unregisterSuspendResume(suspendResumeNotification);
        }
        WTSUnRegisterSessionNotification(hwnd);
        DestroyWindow(hwnd);
    }

private:
    using RegisterSuspendResumeFn = PVOID(WINAPI *)(HANDLE recipient, DWORD flags);
    using UnregisterSuspendResumeFn = BOOL(WINAPI *)(PVOID handle);

    static LRESULT CALLBACK windowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (auto *self = reinterpret_cast<SystemEventWindow *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)))
            self->handle(message, wParam);
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }

    void handle(UINT message, WPARAM wParam)
    {
        if (message == WM_WTSSESSION_CHANGE && (wParam == WTS_SESSION_LOCK || wParam == WTS_SESSION_UNLOCK))
            monitor->setSystemState(wParam == WTS_SESSION_LOCK, monitor->asleep);
        else if (message == WM_POWERBROADCAST && wParam == PBT_APMSUSPEND)
            monitor->setSystemState(monitor->screenLocked, true);
        else if (message == WM_POWERBROADCAST && wParam == PBT_APMRESUMEAUTOMATIC)
            monitor->setSystemState(monitor->screenLocked, false);
    }

    IdleMonitor *monitor;
    HWND hwnd = nullptr;
    PVOID suspendResumeNotification = nullptr;
};
#endif

IdleMonitor::IdleMonitor(QObject *parent) : QObject(parent), lastWindowInputMs(QDateTime::currentMSecsSinceEpoch())
{
    QCoreApplication::instance()->installEventFilter(this);
#if defined(Q_OS_WIN)
    systemEvents = new SystemEventWindow(this);
#endif
}

IdleMonitor::~IdleMonitor()
{
#if defined(Q_OS_WIN)
    delete systemEvents;
#endif
}

void IdleMonitor::setSystemState(bool nowLocked, bool nowAsleep)
{
    if (nowLocked == screenLocked && nowAsleep == asleep)
        return;
    screenLocked = nowLocked;
    asleep = nowAsleep;
    emit systemStateChanged(screenLocked, asleep);
}

bool IdleMonitor::eventFilter(QObject *, QEvent *event)
{
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::MouseButtonRelease:
    case QEvent::Wheel:
    case QEvent::ApplicationStateChange:
        lastWindowInputMs = QDateTime::currentMSecsSinceEpoch();
        if (lastWindowInputMs - lastAppInputMs >= AppInputThrottleMs) {
            lastAppInputMs = lastWindowInputMs;
            emit appInput();
        }
        break;
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::TouchBegin:
        lastWindowInputMs = QDateTime::currentMSecsSinceEpoch();
        break;
    default:
        break;
    }
    return false;
}

qint64 IdleMonitor::windowIdleMs() const
{
    return QDateTime::currentMSecsSinceEpoch() - lastWindowInputMs;
}

void IdleMonitor::query(std::function<void(qint64 idleMs)> callback)
{
#if defined(Q_OS_WIN)
    LASTINPUTINFO info{};
    info.cbSize = sizeof(info);
    if (GetLastInputInfo(&info)) {
        callback(qint64(DWORD(GetTickCount() - info.dwTime))); // wraps fine every 49.7 days
        return;
    }
#elif defined(Q_OS_MACOS)
    const double seconds = CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, kCGAnyInputEventType);
    if (seconds >= 0) {
        callback(qint64(seconds * 1000));
        return;
    }
#elif defined(ACHERON_IDLE_DBUS)
    if (!dbusIdleUnavailable) {
        // gnome answers in ms, the screensaver service in seconds
        const QDBusMessage mutter = QDBusMessage::createMethodCall(QStringLiteral("org.gnome.Mutter.IdleMonitor"), QStringLiteral("/org/gnome/Mutter/IdleMonitor/Core"), QStringLiteral("org.gnome.Mutter.IdleMonitor"), QStringLiteral("GetIdletime"));
        auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(mutter), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, callback](QDBusPendingCallWatcher *w) {
            w->deleteLater();
            const QDBusPendingReply<qulonglong> reply = *w;
            if (!reply.isError()) {
                callback(qint64(reply.value()));
                return;
            }
            const QDBusMessage screensaver = QDBusMessage::createMethodCall(QStringLiteral("org.freedesktop.ScreenSaver"), QStringLiteral("/org/freedesktop/ScreenSaver"), QStringLiteral("org.freedesktop.ScreenSaver"), QStringLiteral("GetSessionIdleTime"));
            auto *second = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(screensaver), this);
            connect(second, &QDBusPendingCallWatcher::finished, this, [this, callback](QDBusPendingCallWatcher *w2) {
                w2->deleteLater();
                const QDBusPendingReply<uint> seconds = *w2;
                if (!seconds.isError()) {
                    callback(qint64(seconds.value()) * 1000);
                    return;
                }
                dbusIdleUnavailable = true;
                callback(windowIdleMs());
            });
        });
        return;
    }
#endif
    callback(windowIdleMs());
}

} // namespace Core
} // namespace Acheron
