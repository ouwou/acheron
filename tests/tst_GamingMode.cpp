#include <QTest>

#include <QCoreApplication>

#include "Core/Gaming/GamingMode.hpp"
#include "Core/Gaming/RunningPrograms.hpp"

using namespace Acheron::Core;

class TestGamingMode : public QObject
{
    Q_OBJECT

private slots:
    void testNames();
    void testFindsRunningPrograms();
    void testFollowsTheProgram();
    void testTurnedOffByHandWhileRunning();
    void testTurnedOnByHandStaysOn();
    void testTurningAutomaticOff();
};

void TestGamingMode::testNames()
{
    QCOMPARE(RunningPrograms::parseList(" CS2.exe, C:\\Games\\Valorant.EXE,,cs2 , /usr/bin/factorio"), QStringList({ "cs2", "valorant", "factorio" }));
    QCOMPARE(RunningPrograms::parseList(" , "), QStringList());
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
