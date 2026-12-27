#pragma once

#include <QListView>
#include <QPersistentModelIndex>

#include "Core/ServerOrder.hpp"
#include "Core/Snowflake.hpp"
#include "UI/GuildSettings/GuildSettingsSection.hpp"

#include <optional>

namespace Acheron {
namespace UI {

class MentionJumpIndicator;

class ServerRailView : public QListView
{
    Q_OBJECT
public:
    explicit ServerRailView(QWidget *parent = nullptr);

    void setModel(QAbstractItemModel *model) override;
    void setGuildSettingsProvider(GuildSettingsAccess::SectionsProvider provider);

signals:
    void accountHomeClicked(Core::Snowflake accountId);
    void guildClicked(Core::Snowflake accountId, Core::Snowflake guildId);
    void folderToggleClicked(Core::Snowflake accountId, Core::Snowflake folderId);
    void markAsReadRequested(Core::Snowflake accountId, Core::Snowflake id, bool isFolder);
    void leaveGuildRequested(Core::Snowflake accountId, Core::Snowflake guildId);
    void moveRequested(Core::Snowflake accountId, const Core::ServerOrder::Item &moved, const Core::ServerOrder::Item &anchor, Core::ServerOrder::Place place);
    void guildSettingsRequested(Core::Snowflake accountId, Core::Snowflake guildId, GuildSettingsSection section);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    struct Row
    {
        Core::Snowflake accountId;
        Core::ServerOrder::Item item;
    };
    struct Drop
    {
        Core::ServerOrder::Item anchor;
        Core::ServerOrder::Place place = Core::ServerOrder::Place::Before;
        QRect mark; // a line between two rows, or around the folder it goes in
    };

    static std::optional<Row> rowFor(const QModelIndex &index); // a server or folder
    void click(const QModelIndex &index);
    void startRowDrag();
    [[nodiscard]] std::optional<Drop> dropAt(const QPoint &pos) const;
    void setDrop(const std::optional<Drop> &next);

    QPoint pressPos;
    QPersistentModelIndex pressed;
    std::optional<Row> dragged;
    std::optional<Drop> drop;

    GuildSettingsAccess::SectionsProvider guildSettingsProvider;
    MentionJumpIndicator *mentionJump = nullptr;
};

} // namespace UI
} // namespace Acheron
