#include "Core/SingleInstance.hpp"

#include <QDir>
#include <QFile>
#include <QHostInfo>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

using namespace Acheron::Core;

class TestSingleInstance : public QObject
{
    Q_OBJECT

    QString lockPath() const
    {
        return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(QStringLiteral("instance.lock"));
    }

    static qint64 finishedPid()
    {
        QProcess process;
#ifdef Q_OS_WINDOWS
        process.start(QStringLiteral("cmd"), { QStringLiteral("/c"), QStringLiteral("exit") });
#else
        process.start(QStringLiteral("true"), {});
#endif
        process.waitForStarted();
        const qint64 pid = process.processId();
        process.waitForFinished();
        return pid;
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("acheron-tests"));
        QCoreApplication::setApplicationName(QStringLiteral("SingleInstance-%1").arg(QCoreApplication::applicationPid()));
    }

    void cleanupTestCase()
    {
        QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).removeRecursively();
    }

    void secondOneAsksTheFirstToShow()
    {
        SingleInstance first;
        QVERIFY(first.claimOrShowRunning());
        QSignalSpy shown(&first, &SingleInstance::showRequested);

        SingleInstance second;
        QVERIFY(!second.claimOrShowRunning());
        QVERIFY(shown.wait(2000));
    }

    void lockIsFreeAfterTheFirstQuits()
    {
        {
            SingleInstance first;
            QVERIFY(first.claimOrShowRunning());
        }
        SingleInstance again;
        QVERIFY(again.claimOrShowRunning());
    }

    void lockLeftByACrashIsTakenOver()
    {
        QFile stale(lockPath());
        QVERIFY(stale.open(QIODevice::WriteOnly));
        stale.write(QStringLiteral("%1\n%2\n%3\n").arg(finishedPid()).arg(QCoreApplication::applicationName(), QHostInfo::localHostName()).toUtf8());
        stale.close();

        SingleInstance next;
        QVERIFY(next.claimOrShowRunning());
    }
};

QTEST_GUILESS_MAIN(TestSingleInstance)
#include "tst_SingleInstance.moc"
