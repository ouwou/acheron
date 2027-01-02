#pragma once

#include <QMap>
#include <QPointer>

#include "Discord/Entities.hpp"
#include "UI/Dialogs/BasePopup.hpp"

class QButtonGroup;
class QListWidget;
class QListWidgetItem;
class QPushButton;
class QVBoxLayout;

namespace Acheron {
namespace Core {
class ClientInstance;
} // namespace Core
namespace UI {

// what roles and members are allowed or denied in a channel or category
class ChannelPermissionsPopup : public BasePopup
{
    Q_OBJECT
public:
    ChannelPermissionsPopup(Core::ClientInstance *instance, const Discord::Channel &channel, QWidget *parent);

    [[nodiscard]] static bool canOpen(Core::ClientInstance *instance, Core::Snowflake channelId);

private:
    enum class Choice { Deny,
                        Default,
                        Allow };

    void addPermissionRows(QVBoxLayout *layout);
    void addPermissionRow(QVBoxLayout *layout, Discord::Permission permission);
    void rebuildTargets(Core::Snowflake selectedId);
    void showTarget(const QListWidgetItem *item);
    void choose(Discord::Permission permission, Choice choice);
    void addTarget();
    void removeTarget();
    void copyFromCategory();
    void save();

    [[nodiscard]] QString nameOf(const Discord::PermissionOverwrite &overwrite) const;
    [[nodiscard]] Discord::PermissionOverwrite *selected();
    [[nodiscard]] static QList<Discord::PermissionOverwrite> withEveryone(QList<Discord::PermissionOverwrite> overwrites, Core::Snowflake guildId);

    QPointer<Core::ClientInstance> instance;
    Discord::Channel channel;
    Core::Snowflake guildId;
    QList<Discord::PermissionOverwrite> original;
    QList<Discord::PermissionOverwrite> draft;
    Discord::Permissions changeable; // only what the account has itself can be given or taken

    QListWidget *targets;
    QPushButton *removeButton;
    QWidget *permissionList;
    QMap<Discord::Permission, QButtonGroup *> choices;
};

} // namespace UI
} // namespace Acheron
