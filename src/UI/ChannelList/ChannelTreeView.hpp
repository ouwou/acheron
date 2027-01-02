#pragma once

#include <QTreeView>
#include <QHash>
#include <QPersistentModelIndex>
#include <QTimer>

#include <functional>
#include <optional>

#include "Core/Snowflake.hpp"
#include "ChannelNode.hpp"
#include "UI/GuildSettings/ChannelManagement.hpp"
#include "UI/GuildSettings/GuildSettingsSection.hpp"

namespace Acheron {
namespace UI {

class MentionJumpIndicator;

class ChannelTreeView : public QTreeView
{
    Q_OBJECT
public:
    ChannelTreeView(QWidget *parent = nullptr);

    void setModel(QAbstractItemModel *m) override;
    void performDefaultExpansion();

    void setAccountVoiceChannel(Core::Snowflake accountId, Core::Snowflake channelId);
    [[nodiscard]] bool isAccountInVoice(Core::Snowflake accountId) const;
    void setGuildSettingsProvider(GuildSettingsAccess::SectionsProvider provider);
    void setManagementActions(ChannelManagement::ServerActions ofServer, ChannelManagement::ChannelActions ofChannel);
    void setMovable(std::function<bool(Core::Snowflake accountId, Core::Snowflake channelId)> canMove);
    void setMentionJumpEnabled(bool enabled);

signals:
    void markAsReadRequested(const QModelIndex &proxyIndex);
    void openInNewTabRequested(const QModelIndex &proxyIndex);
    void joinVoiceChannelRequested(const QModelIndex &proxyIndex);
    void disconnectVoiceRequested(const QModelIndex &proxyIndex);
    void joinThreadRequested(const QModelIndex &proxyIndex);
    void leaveThreadRequested(const QModelIndex &proxyIndex);
    void leaveGuildRequested(Core::Snowflake accountId, Core::Snowflake guildId);
    void guildSettingsRequested(Core::Snowflake accountId, Core::Snowflake guildId, GuildSettingsSection section);
    void voiceParticipantContextMenuRequested(const QModelIndex &proxyIndex, QPoint globalPos);
    void liveParticipantHoverChanged(const QModelIndex &proxyIndex);
    // as in the official client
    void watchStreamRequested(const QModelIndex &proxyIndex);
    void showCallVideoRequested(const QModelIndex &proxyIndex);
    void moveRequested(Core::Snowflake accountId, const ChannelMove &move);

protected:
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void paintEvent(QPaintEvent *event) override;

    struct Drop
    {
        ChannelMove move;
        int lineY = 0;
    };

    void startRowDrag();
    void setDrop(const std::optional<Drop> &next);
    [[nodiscard]] std::optional<Drop> dropAt(const QPoint &pos) const;
    [[nodiscard]] std::optional<Drop> categoryDropAt(const QModelIndex &over, int y) const;
    [[nodiscard]] std::optional<Drop> channelDropAt(const QModelIndex &over, int y) const;
    [[nodiscard]] QList<QModelIndex> childrenOfRank(const QModelIndex &parent, int rank) const;
    [[nodiscard]] int blockBottom(const QModelIndex &index) const; // with what's shown under it

    void setHoveredLiveParticipant(const QModelIndex &proxyIndex);
    void hideLiveHover();

    bool handleMouseEventForExpansion(QMouseEvent *event);

    void onRowsInserted(const QModelIndex &parent, int first, int last);

    Core::Snowflake findAccountIdForIndex(const QModelIndex &sourceIndex) const;

    [[nodiscard]] bool rowHasUnshownMentions(const QModelIndex &row) const;

    QHash<Core::Snowflake, Core::Snowflake> accountVoiceChannels; // accountId -> channelId
    MentionJumpIndicator *mentionJump = nullptr;

    QTimer liveHoverDelay;
    QPersistentModelIndex pendingLiveHover;
    QPersistentModelIndex shownLiveHover;
    GuildSettingsAccess::SectionsProvider guildSettingsProvider;
    ChannelManagement::ServerActions addServerActions;
    ChannelManagement::ChannelActions addChannelActions;

    std::function<bool(Core::Snowflake, Core::Snowflake)> canMove;
    QPersistentModelIndex pressed; // it can still become a drag, so nothing is done with it yet
    QPoint pressPos;
    QPersistentModelIndex dragged;
    std::optional<Drop> drop;
};

} // namespace UI
} // namespace Acheron
