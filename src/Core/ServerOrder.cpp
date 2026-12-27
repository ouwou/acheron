#include "ServerOrder.hpp"

#include <algorithm>

namespace Acheron {
namespace Core {
namespace ServerOrder {

namespace {

using Folders = QList<Proto::GuildFolder>;

// one without an id only holds servers that are in no folder
Proto::GuildFolder looseServer(Snowflake guildId)
{
    Proto::GuildFolder entry;
    entry.guildIds.append(guildId);
    return entry;
}

bool isFolder(const Proto::GuildFolder &entry, Snowflake id)
{
    return entry.id.has_value() && Snowflake(static_cast<quint64>(*entry.id)) == id;
}

int indexOf(const Folders &entries, const Item &item)
{
    const auto found = std::find_if(entries.begin(), entries.end(), [&item](const Proto::GuildFolder &entry) {
        return item.isFolder ? isFolder(entry, item.id) : entry.guildIds.contains(item.id);
    });
    return found == entries.end() ? -1 : static_cast<int>(found - entries.begin());
}

// gives each server that's in no folder an entry of its own, so there's a place next to it
void splitLooseServers(Folders &entries)
{
    Folders split;
    for (const Proto::GuildFolder &entry : std::as_const(entries)) {
        if (entry.id.has_value() || entry.guildIds.size() < 2) {
            split.append(entry);
            continue;
        }
        for (Snowflake guildId : entry.guildIds)
            split.append(looseServer(guildId));
    }
    entries = split;
}

QList<Snowflake> flattened(const Folders &entries)
{
    QList<Snowflake> guildIds;
    for (const Proto::GuildFolder &entry : entries)
        guildIds.append(entry.guildIds);
    return guildIds;
}

} // namespace

Proto::GuildFolders completed(Proto::GuildFolders folders, const QList<Snowflake> &shownGuilds)
{
    if (folders.folders.isEmpty())
        for (Snowflake guildId : std::as_const(folders.guildPositions))
            folders.folders.append(looseServer(guildId));

    const QList<Snowflake> listed = flattened(folders.folders);
    Folders missing;
    for (Snowflake guildId : shownGuilds)
        if (!listed.contains(guildId))
            missing.append(looseServer(guildId));
    folders.folders = missing + folders.folders;
    return folders;
}

bool move(Proto::GuildFolders &folders, const Item &moved, const Item &anchor, Place place)
{
    const bool inside = place == Place::FirstInside || place == Place::LastInside;
    if (moved.isFolder == anchor.isFolder && moved.id == anchor.id)
        return false;
    if (inside && (moved.isFolder || !anchor.isFolder))
        return false;

    Folders entries = folders.folders;
    splitLooseServers(entries);
    const QList<Snowflake> flatBefore = flattened(entries);

    const int from = indexOf(entries, moved);
    if (from < 0 || indexOf(entries, anchor) < 0)
        return false;

    Proto::GuildFolder taken;
    if (moved.isFolder) {
        taken = entries.takeAt(from);
    } else {
        taken = looseServer(moved.id);
        if (entries[from].id.has_value())
            entries[from].guildIds.removeAll(moved.id);
        else
            taken = entries.takeAt(from);
    }

    // a folder goes next to the one its anchor is in, which may be the folder itself
    const int to = indexOf(entries, anchor);
    if (to < 0)
        return false;

    const int past = place == Place::After ? 1 : 0;
    const bool joinsFolder = inside || (!moved.isFolder && !anchor.isFolder && entries[to].id.has_value());
    if (joinsFolder) {
        QList<Snowflake> &guildIds = entries[to].guildIds;
        const int at = place == Place::FirstInside  ? 0
                       : place == Place::LastInside ? static_cast<int>(guildIds.size())
                                                    : static_cast<int>(guildIds.indexOf(anchor.id)) + past;
        guildIds.insert(at, moved.id);
    } else {
        entries.insert(to + past, taken);
    }

    // Discord has no empty folders
    entries.erase(std::remove_if(entries.begin(), entries.end(), [](const Proto::GuildFolder &entry) { return entry.guildIds.isEmpty(); }), entries.end());

    const auto folderSizes = [](const Folders &list) {
        QList<QPair<qint64, int>> sizes;
        for (const Proto::GuildFolder &entry : list)
            sizes.append({ entry.id.value_or(-1), static_cast<int>(entry.guildIds.size()) });
        return sizes;
    };
    Folders original = folders.folders;
    splitLooseServers(original);
    if (flattened(entries) == flatBefore && folderSizes(entries) == folderSizes(original))
        return false;

    folders.folders = entries;
    if (!folders.guildPositions.isEmpty())
        folders.guildPositions = flattened(entries);
    return true;
}

} // namespace ServerOrder
} // namespace Core
} // namespace Acheron
