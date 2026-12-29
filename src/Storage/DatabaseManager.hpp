#pragma once

#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QStandardPaths>
#include <QDir>
#include <QDebug>

#include "Core/Snowflake.hpp"

namespace Acheron {
namespace Storage {
class DatabaseManager
{
public:
    static constexpr char const *PERSISTENT_CONN_NAME = "Acheron_Persistent";
    static constexpr char const *CACHE_CONN_NAME = "Acheron_Cache";

    static DatabaseManager &instance();

    bool init();
    void shutdown();
    // another Acheron already uses the cache files, so this one keeps its own in memory
    void setCacheShared(bool shared) { cacheShared = shared; }

    QString openCacheDatabase(Core::Snowflake accountId);
    void closeCacheDatabase(Core::Snowflake accountId);
    static QString getCacheConnectionName(Core::Snowflake accountId);

private:
    void setupPersistentTables();
    void setupCacheTables(const QString &connName);

    bool cacheShared = false;
    QSqlDatabase persistentDb;
    QString persistentPath;
};
} // namespace Storage
} // namespace Acheron