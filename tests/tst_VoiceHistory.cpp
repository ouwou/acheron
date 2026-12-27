#include <QTest>

#include <QDir>
#include <QFile>
#include <QStandardPaths>

#include <limits>

#include "Storage/VoiceHistory.hpp"

using namespace Acheron;
using namespace Acheron::Storage;

class TestVoiceHistory : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanupTestCase();
    void testPagesNewestFirst();
    void testFilters();
    void testSurvivesAndExpires();
    void testClearsOnlyWhatIsListed();

private:
    static void add(int channel, int user, const QString &name, bool joined, int daysAgo = 0);
    static QString list(const VoiceHistory::Filter &filter, qint64 before = std::numeric_limits<qint64>::max(), int limit = 100);
    static VoiceHistory::Filter server(const QString &name = {});
    static VoiceHistory::Filter channel(int id);
};

void TestVoiceHistory::add(int channel, int user, const QString &name, bool joined, int daysAgo)
{
    VoiceHistory::Entry entry;
    entry.at = QDateTime::currentDateTimeUtc().addDays(-daysAgo);
    entry.accountId = 1;
    entry.guildId = 2;
    entry.channelId = channel;
    entry.userId = user;
    entry.userName = name;
    entry.joined = joined;
    VoiceHistory::record(entry);
}

// "+Ann" joined, "-7" is the user 7 leaving, with no name known
QString TestVoiceHistory::list(const VoiceHistory::Filter &filter, qint64 before, int limit)
{
    QStringList shown;
    for (const VoiceHistory::Entry &entry : VoiceHistory::page(filter, before, limit))
        shown.append((entry.joined ? "+" : "-") + (entry.userName.isEmpty() ? entry.userId.toString() : entry.userName));
    return shown.join(' ');
}

VoiceHistory::Filter TestVoiceHistory::server(const QString &name)
{
    VoiceHistory::Filter filter;
    filter.accountId = 1;
    filter.guildId = 2;
    filter.userName = name;
    return filter;
}

VoiceHistory::Filter TestVoiceHistory::channel(int id)
{
    VoiceHistory::Filter filter = server();
    filter.channelId = id;
    return filter;
}

void TestVoiceHistory::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
}

void TestVoiceHistory::init()
{
    VoiceHistory::clear(server());
}

void TestVoiceHistory::cleanupTestCase()
{
    VoiceHistory::close();
    const QDir folder(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    QFile::remove(folder.filePath("voice_history.sqlite"));
}

void TestVoiceHistory::testPagesNewestFirst()
{
    for (int i = 1; i <= 5; i++)
        add(10, i, QString(), i % 2);

    const QList<VoiceHistory::Entry> newest = VoiceHistory::page(channel(10), std::numeric_limits<qint64>::max(), 2);
    QCOMPARE(newest.size(), 2);
    QCOMPARE(newest.first().userId, Core::Snowflake(5));
    QVERIFY(qAbs(newest.first().at.secsTo(QDateTime::currentDateTime())) < 60);
    QCOMPARE(list(channel(10), newest.last().row), QString("+3 -2 +1"));
}

void TestVoiceHistory::testFilters()
{
    add(10, 1, "Ann", true);
    add(11, 2, "Joanna", true);
    add(10, 3, "Bob", true);
    add(10, 1, "Ann", false);

    QCOMPARE(list(channel(10)), QString("-Ann +Bob +Ann"));
    QCOMPARE(list(server()), QString("-Ann +Bob +Joanna +Ann"));
    QCOMPARE(list(server("ANN")), QString("-Ann +Joanna +Ann"));
    QCOMPARE(list(server("3")), QString("+Bob")); // by id
    QCOMPARE(list(server("%")), QString());

    VoiceHistory::Filter otherAccount = server();
    otherAccount.accountId = 9;
    QCOMPARE(list(otherAccount), QString());
}

void TestVoiceHistory::testSurvivesAndExpires()
{
    add(10, 1, "Old", true, VoiceHistory::DaysKept + 1);
    add(10, 2, "Recent", true, VoiceHistory::DaysKept - 1);
    QCOMPARE(list(channel(10)), QString("+Recent +Old"));

    VoiceHistory::close(); // as Acheron does when it exits
    QCOMPARE(list(channel(10)), QString("+Recent"));
}

void TestVoiceHistory::testClearsOnlyWhatIsListed()
{
    add(10, 1, "Ann", true);
    add(11, 2, "Bob", true);
    VoiceHistory::clear(channel(10));
    QCOMPARE(list(server()), QString("+Bob"));
}

QTEST_GUILESS_MAIN(TestVoiceHistory)
#include "tst_VoiceHistory.moc"
