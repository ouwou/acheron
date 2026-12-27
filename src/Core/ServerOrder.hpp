#pragma once

#include "Proto/UserSettings.hpp"

namespace Acheron {
namespace Core {

// edits to the order of an account's servers and folders, as Discord keeps it
namespace ServerOrder {

struct Item
{
    bool isFolder = false;
    Snowflake id;
};

enum class Place {
    Before,
    After,
    FirstInside, // of a folder
    LastInside,
};

// with every server that's shown listed too, as those in no folder or position yet are shown first
[[nodiscard]] Proto::GuildFolders completed(Proto::GuildFolders folders, const QList<Snowflake> &shownGuilds);

// a server next to one in a folder joins that folder, false if nothing changes
bool move(Proto::GuildFolders &folders, const Item &moved, const Item &anchor, Place place);

} // namespace ServerOrder

} // namespace Core
} // namespace Acheron
