#include <QTest>
#include <QTemporaryDir>

#include <QCoreApplication>
#include <QSettings>

#include "Core/Gaming/GamingMode.hpp"
#include "Core/Gaming/RunningPrograms.hpp"

using namespace Acheron::Core;

class TestGamingMode : public QObject
{
    Q_OBJECT

private slots:
    void testNames();
    void testSavedPrograms();
    void testFindsRunningPrograms();
    void testFollowsTheProgram();
    void testTurnedOffByHandWhileRunning();
    void testTurnedOnByHandStaysOn();
    void testTurningAutomaticOff();
};

void TestGamingMode::testNames()
{
    QCOMPARE(RunningPrograms::normalizedName(" CS2.exe"), QString("cs2"));
    QCOMPARE(RunningPrograms::normalizedName("C:\\Games\\Valorant.EXE"), QString("valorant"));
    QCOMPARE(RunningPrograms::normalizedName("/usr/bin/factorio"), QString("factorio"));
}

void TestGamingMode::testSavedPrograms()
{
    QTemporaryDir folder;
    QCoreApplication::setOrganizationName("AcheronTest");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, folder.path());

    QCOMPARE(GamingMode::savedPrograms(), QStringList{ "cs2.exe" });
    const QList<QStringList> lists = { { "a.exe", "one, two.exe" }, { "one, two.exe" }, {} };
    for (const QStringList &programs : lists) {
        GamingMode::savePrograms(programs);
        QCOMPARE(GamingMode::savedPrograms(), programs);
    }
}

void TestGamingMode::testFindsRunningPrograms()
{
    if (!RunningPrograms::canBeListed())
        QSKIP("not on this platform");
    const QString self = RunningPrograms::normalizedName(QCoreApplication::applicationFilePath());
    QVERIFY(RunningPrograms::isAnyRunning({ "surely-not-running", self }));
    QVERIFY(!RunningPrograms::isAnyRunning({ "surely-not-running" }));
    QVERIFY(!RunningPrograms::isAnyRunning({}));
}

namespace {

struct Fixture
{
    bool running = false;
    int changes = 0;
    GamingMode mode;

    Fixture() : mode([this](const QStringList &) { return running; })
    {
        QObject::connect(&mode, &GamingMode::changed, &mode, [this] { changes++; });
        mode.setPrograms({ "cs2" });
    }

    bool after(bool nowRunning)
    {
        running = nowRunning;
        mode.check();
        return mode.isOn();
    }
};

} // namespace

void TestGamingMode::testFollowsTheProgram()
{
    Fixture f;
    QVERIFY(!f.after(false));
    QVERIFY(f.after(true));
    QVERIFY(f.after(true));
    QVERIFY(!f.after(false));
    QCOMPARE(f.changes, 2);
}

void TestGamingMode::testTurnedOffByHandWhileRunning()
{
    Fixture f;
    QVERIFY(f.after(true));
    f.mode.setOn(false);
    QVERIFY(!f.after(true));
    QVERIFY(!f.after(false));
    QVERIFY(f.after(true));
}

void TestGamingMode::testTurnedOnByHandStaysOn()
{
    Fixture f;
    f.mode.setOn(true);
    QVERIFY(f.after(true));
    QVERIFY(f.after(false));
    QCOMPARE(f.changes, 1);
}

void TestGamingMode::testTurningAutomaticOff()
{
    Fixture f;
    QVERIFY(f.after(true));
    f.mode.setPrograms({});
    f.mode.check();
    QVERIFY(!f.mode.isOn());
}

QTEST_GUILESS_MAIN(TestGamingMode)
#include "tst_GamingMode.moc"
