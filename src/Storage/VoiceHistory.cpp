#include "VoiceHistory.hpp"

#include "Core/Logging.hpp"

#include <QDir>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QVariant>

namespace Acheron {
namespace Storage {
namespace VoiceHistory {

namespace {

constexpr auto ConnectionName = "Acheron_VoiceHistory";
constexpr int RecordsBetweenCleanups = 1000;

int recordsSinceCleanup = 0;

bool run(QSqlQuery &query, const char *what)
{
    if (query.exec())
        return true;
    qCWarning(LogDB) << "VoiceHistory:" << what << "failed:" << query.lastError().text();
    return false;
}

void removeOld(const QSqlDatabase &db)
{
    recordsSinceCleanup = 0;
    QSqlQuery query(db);
    query.prepare("DELETE FROM voice_history WHERE at < :oldest");
    query.bindValue(":oldest", QDateTime::currentDateTimeUtc().addDays(-DaysKept).toMSecsSinceEpoch());
    run(query, "Clean up");
}

// opened the first time it's needed
QSqlDatabase database()
{
    if (QSqlDatabase::contains(ConnectionName))
        return QSqlDatabase::database(ConnectionName);

    const QDir folder(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
    folder.mkpath(".");
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", ConnectionName);
    db.setDatabaseName(folder.filePath("voice_history.sqlite"));
    if (!db.open()) {
        qCWarning(LogDB) << "VoiceHistory: Open failed:" << db.lastError().text();
        return db;
    }

    QSqlQuery query(db);
    query.exec("PRAGMA journal_mode = WAL");
    query.exec("PRAGMA synchronous = NORMAL");
    query.exec("PRAGMA cache_size = -256"); // KiB
    query.exec(R"(
        CREATE TABLE IF NOT EXISTS voice_history (
            id INTEGER PRIMARY KEY,
            at INTEGER NOT NULL,
            account_id INTEGER NOT NULL,
            guild_id INTEGER NOT NULL,
            channel_id INTEGER NOT NULL,
            user_id INTEGER NOT NULL,
            user_name TEXT NOT NULL,
            joined INTEGER NOT NULL
        )
    )");
    query.exec("CREATE INDEX IF NOT EXISTS idx_voice_history_guild ON voice_history(account_id, guild_id)");
    removeOld(db);
    return db;
}

QString conditions(const Filter &filter)
{
    QString sql = "account_id = :account_id AND guild_id = :guild_id";
    if (filter.channelId.isValid())
        sql += " AND channel_id = :channel_id";
    if (!filter.userName.isEmpty())
        sql += " AND (instr(lower(user_name), lower(:user_name)) > 0 OR user_id = :user_id)";
    return sql;
}

void bind(QSqlQuery &query, const Filter &filter)
{
    query.bindValue(":account_id", static_cast<qint64>(filter.accountId));
    query.bindValue(":guild_id", static_cast<qint64>(filter.guildId));
    if (filter.channelId.isValid())
        query.bindValue(":channel_id", static_cast<qint64>(filter.channelId));
    if (!filter.userName.isEmpty()) {
        query.bindValue(":user_name", filter.userName);
        query.bindValue(":user_id", filter.userName.toLongLong());
    }
}

} // namespace

void record(const Entry &entry)
{
    const QSqlDatabase db = database();
    if (!db.isOpen())
        return;

    QSqlQuery query(db);
    query.prepare(R"(
        INSERT INTO voice_history (at, account_id, guild_id, channel_id, user_id, user_name, joined)
        VALUES (:at, :account_id, :guild_id, :channel_id, :user_id, :user_name, :joined)
    )");
    query.bindValue(":at", entry.at.toMSecsSinceEpoch());
    query.bindValue(":account_id", static_cast<qint64>(entry.accountId));
    query.bindValue(":guild_id", static_cast<qint64>(entry.guildId));
    query.bindValue(":channel_id", static_cast<qint64>(entry.channelId));
    query.bindValue(":user_id", static_cast<qint64>(entry.userId));
    query.bindValue(":user_name", entry.userName.isNull() ? QString("") : entry.userName);
    query.bindValue(":joined", entry.joined ? 1 : 0);
    run(query, "Record");

    if (++recordsSinceCleanup >= RecordsBetweenCleanups)
        removeOld(db);
}

QList<Entry> page(const Filter &filter, qint64 beforeRow, int limit)
{
    QList<Entry> entries;
    const QSqlDatabase db = database();
    if (!db.isOpen())
        return entries;

    QSqlQuery query(db);
    query.setForwardOnly(true);
    query.prepare(QString("SELECT id, at, channel_id, user_id, user_name, joined FROM voice_history WHERE %1 AND id < :before ORDER BY id DESC LIMIT :limit")
                          .arg(conditions(filter)));
    bind(query, filter);
    query.bindValue(":before", beforeRow);
    query.bindValue(":limit", limit);
    if (!run(query, "Read"))
        return entries;

    while (query.next()) {
        Entry entry;
        entry.row = query.value(0).toLongLong();
        entry.at = QDateTime::fromMSecsSinceEpoch(query.value(1).toLongLong());
        entry.accountId = filter.accountId;
        entry.guildId = filter.guildId;
        entry.channelId = Core::Snowflake(static_cast<quint64>(query.value(2).toLongLong()));
        entry.userId = Core::Snowflake(static_cast<quint64>(query.value(3).toLongLong()));
        entry.userName = query.value(4).toString();
        entry.joined = query.value(5).toBool();
        entries.append(entry);
    }
    return entries;
}

void clear(const Filter &filter)
{
    const QSqlDatabase db = database();
    if (!db.isOpen())
        return;

    QSqlQuery query(db);
    query.prepare("DELETE FROM voice_history WHERE " + conditions(filter));
    bind(query, filter);
    run(query, "Clear");
}

void close()
{
    if (!QSqlDatabase::contains(ConnectionName))
        return;
    QSqlDatabase::database(ConnectionName, false).close();
    QSqlDatabase::removeDatabase(ConnectionName);
}

} // namespace VoiceHistory
} // namespace Storage
} // namespace Acheron
