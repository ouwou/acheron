#pragma once

#include <QDateTime>
#include <QList>
#include <QString>

#include "Core/Snowflake.hpp"

namespace Acheron {
namespace Storage {

// who joined and left voice channels, in a file of its own: nothing is kept in memory,
// and unlike the cache it's still there after a restart
namespace VoiceHistory {

constexpr int DaysKept = 30;

struct Entry
{
    qint64 row = 0;
    QDateTime at;
    Core::Snowflake accountId;
    Core::Snowflake guildId;
    Core::Snowflake channelId;
    Core::Snowflake userId;
    QString userName; // at that time, empty if it wasn't known
    bool joined = false;
};

struct Filter
{
    Core::Snowflake accountId;
    Core::Snowflake guildId;
    Core::Snowflake channelId = Core::Snowflake::Invalid; // or all of the server's
    QString userName; // a part of it
};

void record(const Entry &entry);
// newest first, starting past the given row
[[nodiscard]] QList<Entry> page(const Filter &filter, qint64 beforeRow, int limit);
void clear(const Filter &filter);
void close();

} // namespace VoiceHistory

} // namespace Storage
} // namespace Acheron
