#include "Core/Presence/IdleMonitor.hpp"

#include <QCoreApplication>
#include <QEvent>
#include <QSignalSpy>
#include <QTest>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wtsapi32.h>
#endif

using namespace Acheron::Core;

class TestIdleMonitor : public QObject
{
    Q_OBJECT

    static void sendInput(QEvent::Type type)
    {
        QObject target;
        QEvent event(type);
        QCoreApplication::sendEvent(&target, &event);
    }

#ifdef Q_OS_WIN
    // this thread's windows only, so an acheron that's running never sees these messages
    static HWND systemEventWindow()
    {
        HWND found = nullptr;
        EnumThreadWindows(
            GetCurrentThreadId(),
            [](HWND hwnd, LPARAM out) -> BOOL {
                wchar_t name[64];
                if (GetClassNameW(hwnd, name, 64) && wcscmp(name, L"AcheronSystemEvents") == 0) {
                    *reinterpret_cast<HWND *>(out) = hwnd;
                    return FALSE;
                }
                return TRUE;
            },
            LPARAM(&found));
        return found;
    }
#endif

private slots:
    void appInputAtMostOnceASecond()
    {
        IdleMonitor monitor;
        QSignalSpy input(&monitor, &IdleMonitor::appInput);
        sendInput(QEvent::KeyPress);
        QCOMPARE(input.size(), 1);
        sendInput(QEvent::Wheel);
        sendInput(QEvent::MouseButtonRelease);
        QCOMPARE(input.size(), 1);
        QTest::qWait(1100);
        sendInput(QEvent::KeyPress);
        QCOMPARE(input.size(), 2);
    }

    void mouseMovesAreNotAppInput()
    {
        IdleMonitor monitor;
        QSignalSpy input(&monitor, &IdleMonitor::appInput);
        sendInput(QEvent::MouseMove);
        QCOMPARE(input.size(), 0);
    }

#ifdef Q_OS_WIN
    void lockAndSleepReachTheMonitor()
    {
        IdleMonitor monitor;
        QSignalSpy state(&monitor, &IdleMonitor::systemStateChanged);
        const HWND hwnd = systemEventWindow();
        QVERIFY(hwnd);

        SendMessageW(hwnd, WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK, 0);
        QVERIFY(monitor.isScreenLocked());
        SendMessageW(hwnd, WM_POWERBROADCAST, PBT_APMSUSPEND, 0);
        QVERIFY(monitor.isAsleep());
        SendMessageW(hwnd, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0);
        SendMessageW(hwnd, WM_POWERBROADCAST, PBT_APMRESUMESUSPEND, 0);
        SendMessageW(hwnd, WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK, 0);
        QVERIFY(!monitor.isScreenLocked());
        QVERIFY(!monitor.isAsleep());

        QCOMPARE(state.size(), 4);
        QCOMPARE(state.at(1), QVariantList({ true, true }));
        QCOMPARE(state.at(2), QVariantList({ true, false }));
    }
#endif
};

QTEST_GUILESS_MAIN(TestIdleMonitor)
#include "tst_IdleMonitor.moc"
