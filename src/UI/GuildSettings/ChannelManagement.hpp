#pragma once

#include <functional>

#include <QList>

#include "Core/Snowflake.hpp"
#include "Discord/GuildRequests.hpp"

class QMenu;
class QWidget;

namespace Acheron {
namespace Core {
class ClientInstance;
} // namespace Core
namespace UI {
namespace ChannelManagement {

// only what the account may do is added, for a server or for one of its channels or categories
using ServerActions = std::function<void(QMenu *menu, Core::Snowflake accountId, Core::Snowflake guildId)>;
using ChannelActions = std::function<void(QMenu *menu, Core::Snowflake accountId, Core::Snowflake channelId)>;

void addServerActions(QMenu *menu, QWidget *dialogParent, Core::ClientInstance *instance, Core::Snowflake guildId);
[[nodiscard]] bool canMove(Core::ClientInstance *instance, Core::Snowflake channelId);
void move(QWidget *dialogParent, Core::ClientInstance *instance, Core::Snowflake guildId, QList<Discord::ChannelPosition> positions);
void addChannelActions(QMenu *menu, QWidget *dialogParent, Core::ClientInstance *instance, Core::Snowflake channelId, int userLimit);

} // namespace ChannelManagement
} // namespace UI
} // namespace Acheron
