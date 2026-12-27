#include <QTest>

#include "Core/ServerOrder.hpp"
#include "Proto/ProtoReader.hpp"
#include "Proto/ProtoWriter.hpp"

using namespace Acheron;
using namespace Acheron::Core::ServerOrder;

class TestServerOrder : public QObject
{
    Q_OBJECT

private slots:
    void testMoves_data();
    void testMoves();
    void testShownServersThatAreNotListed();
    void testKeepsWhatItDoesNotUnderstand();
};

namespace {

// "1 2 90[3 4] 5" is the servers 1, 2 and 5 and a folder 90 with 3 and 4
Proto::GuildFolders parse(const QString &text)
{
    Proto::GuildFolders folders;
    bool inFolder = false;
    for (QString word : text.split(' ', Qt::SkipEmptyParts)) {
        const bool closes = word.endsWith(']');
        word.remove(']');
        if (const int bracket = word.indexOf('['); bracket >= 0) {
            Proto::GuildFolder folder;
            folder.id = word.left(bracket).toLongLong();
            folder.name = "name";
            folders.folders.append(folder);
            word = word.mid(bracket + 1);
            inFolder = true;
        } else if (!inFolder) {
            folders.folders.append(Proto::GuildFolder());
        }
        folders.folders.last().guildIds.append(word.toULongLong());
        if (closes)
            inFolder = false;
    }
    return folders;
}

QString print(const Proto::GuildFolders &folders)
{
    QStringList words;
    for (const Proto::GuildFolder &folder : folders.folders) {
        QStringList ids;
        for (Core::Snowflake id : folder.guildIds)
            ids.append(QString::number(quint64(id)));
        words.append(folder.id ? QString("%1[%2]").arg(*folder.id).arg(ids.join(' ')) : ids.join('+'));
    }
    return words.join(' ');
}

Item item(int id)
{
    return { id >= 90, Core::Snowflake(id) };
}

} // namespace

void TestServerOrder::testMoves_data()
{
    QTest::addColumn<int>("moved");
    QTest::addColumn<int>("anchor");
    QTest::addColumn<int>("place");
    QTest::addColumn<QString>("expected"); // empty if nothing changes

    const int before = int(Place::Before), after = int(Place::After), first = int(Place::FirstInside), last = int(Place::LastInside);
    // of 1 2 90[3 4] 5 91[6]
    QTest::newRow("up") << 5 << 1 << before << "5 1 2 90[3 4] 91[6]";
    QTest::newRow("down") << 1 << 5 << after << "2 90[3 4] 5 1 91[6]";
    QTest::newRow("within a folder") << 4 << 3 << before << "1 2 90[4 3] 5 91[6]";
    QTest::newRow("into a folder") << 1 << 3 << after << "2 90[3 1 4] 5 91[6]";
    QTest::newRow("first in a folder") << 5 << 90 << first << "1 2 90[5 3 4] 91[6]";
    QTest::newRow("last in a folder") << 1 << 90 << last << "2 90[3 4 1] 5 91[6]";
    QTest::newRow("out of a folder") << 3 << 1 << before << "3 1 2 90[4] 5 91[6]";
    QTest::newRow("out, just past its folder") << 4 << 90 << after << "1 2 90[3] 4 5 91[6]";
    QTest::newRow("the last one out removes the folder") << 6 << 1 << after << "1 6 2 90[3 4] 5";
    QTest::newRow("the last one out, next to its folder") << 6 << 91 << before << "1 2 90[3 4] 5 6";
    QTest::newRow("folder") << 90 << 1 << before << "90[3 4] 1 2 5 91[6]";
    QTest::newRow("folder past a folder") << 90 << 91 << after << "1 2 5 91[6] 90[3 4]";
    QTest::newRow("onto itself") << 2 << 2 << after << "";
    QTest::newRow("where it was") << 2 << 1 << after << "";
    QTest::newRow("folder where it was") << 90 << 5 << before << "";
    QTest::newRow("folder into a folder") << 90 << 91 << last << "";
    QTest::newRow("next to an unknown one") << 1 << 77 << after << "";
}

void TestServerOrder::testMoves()
{
    QFETCH(int, moved);
    QFETCH(int, anchor);
    QFETCH(int, place);
    QFETCH(QString, expected);

    const QString start = "1 2 90[3 4] 5 91[6]";
    Proto::GuildFolders folders = parse(start);
    folders.guildPositions = { 1, 2, 3, 4, 5, 6 };
    QCOMPARE(move(folders, item(moved), item(anchor), Place(place)), !expected.isEmpty());
    QCOMPARE(print(folders), expected.isEmpty() ? start : expected);

    QList<Core::Snowflake> flat;
    for (const Proto::GuildFolder &folder : std::as_const(folders.folders))
        flat.append(folder.guildIds);
    QCOMPARE(folders.guildPositions, flat);
}

void TestServerOrder::testShownServersThatAreNotListed()
{
    // left servers stay listed, as Discord has them
    QCOMPARE(print(completed(parse("1 90[3 4]"), { 8, 7, 1, 3 })), QString("8 7 1 90[3 4]"));

    Proto::GuildFolders onlyPositions;
    onlyPositions.guildPositions = { 2, 1 };
    QCOMPARE(print(completed(onlyPositions, { 3, 2, 1 })), QString("3 2 1"));
}

void TestServerOrder::testKeepsWhatItDoesNotUnderstand()
{
    Proto::ProtoWriter unknown;
    unknown.writeString(9, "new");

    Proto::GuildFolders folders = parse("1 90[3 4]");
    folders.folders[1].id = -5; // ten bytes long
    folders.folders[1].color = 0xff0000;
    folders.folders[1].unknownFields = unknown.bytes();
    folders.unknownFields = unknown.bytes();
    folders.guildPositions = { 1, 3, 4 };

    const auto settings = Proto::PreloadedUserSettings::fromBase64(QString::fromLatin1(folders.toSettingsPatch().toBase64()));
    QVERIFY(settings.guildFolders.has_value());
    QVERIFY(!settings.status.has_value());
    QCOMPARE(settings.guildFolders->toProto().toHex(), folders.toProto().toHex());
    QCOMPARE(settings.guildFolders->folders.size(), 2);
    const Proto::GuildFolder &folder = settings.guildFolders->folders[1];
    QCOMPARE(folder.id.value_or(0), qint64(-5));
    QCOMPARE(folder.name.value_or(QString()), QString("name"));
    QCOMPARE(folder.color.value_or(0), quint64(0xff0000));
    QCOMPARE(folder.guildIds, (QList<Core::Snowflake>{ 3, 4 }));
    QCOMPARE(folder.unknownFields, unknown.bytes());
}

QTEST_GUILESS_MAIN(TestServerOrder)
#include "tst_ServerOrder.moc"
