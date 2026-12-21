#pragma once

#include <QtWidgets>
#include <QClipboard>
#include <QGuiApplication>

#include <optional>

#include "ChatLayout.hpp"
#include "ChatModel.hpp"
#include "MarkdownDecorations.hpp"
#include "MessageActionBar.hpp"
#include "Core/Emoji/EmojiManager.hpp"
#include "Core/Gifs/FavoriteGifs.hpp"
#include "Core/MessageReactors.hpp"
#include "Core/MessageTimeFormat.hpp"
#include "Core/Snowflake.hpp"
#include "Discord/Client.hpp"
#include "UI/Input/MentionText.hpp"

namespace Acheron {
namespace UI {

class EmojiAutocomplete;
class FrameAnimator;
class GifPlayback;
class ImageViewer;
class InlineVideoController;
struct ChatCursor
{
    int row = -1;
    int index = -1;

    bool isValid() const { return row >= 0 && index >= 0; }

    bool operator==(const ChatCursor &other) const
    {
        return row == other.row && index == other.index;
    }
    bool operator!=(const ChatCursor &other) const { return !(*this == other); }
    bool operator<(const ChatCursor &other) const
    {
        if (row != other.row)
            return row < other.row;
        return index < other.index;
    }
};

class UnreadBar : public QWidget
{
    Q_OBJECT
public:
    explicit UnreadBar(QWidget *parent = nullptr);
    void setSummary(int count, bool estimated, const QDateTime &since, const Core::MessageTimeFormat &timeFormat);

signals:
    void clicked();
    void markAsReadClicked();

protected:
    void mousePressEvent(QMouseEvent *event) override;

private:
    void applyTheme();

    QLabel *label = nullptr;
    QPushButton *button = nullptr;
};

class JumpToPresentBar : public QWidget
{
    Q_OBJECT
public:
    explicit JumpToPresentBar(QWidget *parent = nullptr);

signals:
    void clicked();

protected:
    void mousePressEvent(QMouseEvent *event) override;

private:
    void applyTheme();

    QLabel *label = nullptr;
    QPushButton *button = nullptr;
};

class ChatView : public QListView
{
    Q_OBJECT
public:
    ChatView(QWidget *parent = nullptr);

    void setImageManager(Core::ImageManager *manager);
    void setFavoriteGifs(Core::FavoriteGifs *favoriteGifs);
    void setEmojiManager(Core::EmojiManager *manager, Core::Snowflake accountId);

    int hoveredRowAtPaint() const { return hoveredRow; }
    int hoveredCharIndexAtPaint() const { return hoveredChar; }
    bool replyBarHoveredAtPaint() const { return hoveredReplyBar; }
    MarkdownDecorations::Hovered hoveredTextAtPaint(const DocCacheKey &document) const { return hoveredText && hoveredText->first == document ? hoveredText->second : MarkdownDecorations::Hovered(); }
    int hoveredMessageRowAtPaint() const { return hoveredMessage.isValid() ? hoveredMessage.row() : -1; }
    bool canRemoveEmbeds(const QModelIndex &index) const;
    int editingRow() const { return currentEditingIndex.isValid() ? currentEditingIndex.row() : -1; }

    void setShowAllTimestamps(bool show);
    [[nodiscard]] bool showsAllTimestamps() const { return showAllTimestamps; }
    void setMessageTimeFormat(const Core::MessageTimeFormat &format);
    [[nodiscard]] const Core::MessageTimeFormat &messageTimeFormat() const { return timeFormat; }

    // call before switching to the channel, so its empty reset doesn't count as reaching the bottom
    void expectUnreadJump(Core::Snowflake lastReadId);
    void jumpToUnread(Core::Snowflake lastReadId);
    bool scrollToUnreadMarker();
    void showUnreadBar(int count, bool estimated, const QDateTime &since);
    void hideUnreadBar();

    // jump flash
    int highlightedRow() const;
    qreal highlightOpacity() const { return highlightAlpha; }

    [[nodiscard]] InlineVideoController *videoController() const { return video; }
    [[nodiscard]] FrameAnimator *frameAnimator() const { return animator; }
    [[nodiscard]] GifPlayback *gifPlayback() const { return gifs; }

    static constexpr int InlineEditMinHeight = 60;

    bool hasTextSelection() const;

    ChatCursor selectionStart() const;
    ChatCursor selectionEnd() const;

    void setModel(QAbstractItemModel *model) override;

    void setCurrentUserId(Core::Snowflake userId);
    void setMentionNameResolver(MentionNameResolver resolver);
    [[nodiscard]] EmojiAutocomplete *inlineEditAutocomplete() const { return editAutocomplete; }
    void setCanPinMessages(bool canPin);
    void setCanManageMessages(bool canManage);
    void setCanAddReactions(bool canReact);
    void setReactionPickerOpen(bool open);

    using ReactionTooltip = std::function<QString(const Core::ReactionRef &reaction, int reactionCount)>;
    void setReactionTooltip(ReactionTooltip tooltip);

protected:
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;
    void clearSelection();
    void leaveEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void updateGeometries() override;

signals:
    void historyRequested();
    void futureRequested();
    void jumpRequested(Core::Snowflake messageId);
    void presentRequested();
    void atBottomChanged(bool atBottom);
    void markUnreadAsReadRequested();
    void editMessageRequested(Core::Snowflake channelId, Core::Snowflake messageId, const QString &currentContent);
    void deleteMessageRequested(Core::Snowflake channelId, Core::Snowflake messageId);
    void removeEmbedsRequested(Core::Snowflake channelId, Core::Snowflake messageId, qint64 currentFlags);
    void pinMessageRequested(Core::Snowflake channelId, Core::Snowflake messageId);
    void unpinMessageRequested(Core::Snowflake channelId, Core::Snowflake messageId);
    void replyToMessageRequested(Core::Snowflake channelId, Core::Snowflake messageId);
    void reactionPickerRequested(Core::Snowflake channelId, Core::Snowflake messageId, const QRect &globalAnchor);
    void cancelUploadRequested(Core::Snowflake channelId, Core::Snowflake messageId);
    void filesDropped(const QList<QUrl> &urls);
    void reactionToggleRequested(Core::Snowflake channelId, Core::Snowflake messageId, const Acheron::Discord::Emoji &emoji, bool currentlyReacted, bool isBurst, Acheron::Discord::Client::ReactionLocation location);
    void reactorsRequested(Core::Snowflake channelId, Core::Snowflake messageId, const std::optional<Acheron::Core::ReactionRef> &selected);
    void channelMentionClicked(Core::Snowflake channelId);
    void userMentionClicked(Core::Snowflake userId);
    void messageLinkClicked(Core::Snowflake channelId, Core::Snowflake messageId);
    void pinsLinkClicked(Core::Snowflake channelId);
    void userContextMenuRequested(Core::Snowflake userId, QPoint globalPos);
    void inlineEditFinished();

public slots:
    void onHistoryRequestFinished();
    void onFutureRequestFinished(bool loadedMore);
    void editLastOwnMessage();
    void jumpToMessage(Core::Snowflake messageId);
    void openLink(const QString &url);
    void jumpToPresent();
    void refreshReactionTooltip(Core::Snowflake messageId);

private slots:
    void refreshRelativeTimes();
    void onScrollBarValueChanged(int value);
    void onModelReset();
    void onAtLatestChanged(bool atLatest);
    void onRowsAboutToBeInserted(const QModelIndex &parent, int start, int end);
    void onRowsInserted(const QModelIndex &parent, int start, int end);
    void onDataChanged(const QModelIndex &topLeft, const QModelIndex &bottomRight);
    void onActionBarTriggered(MessageActionBar::Action action);
    void onActionBarMoreRequested(const QPoint &buttonTopLeft);
    void onActionBarQuickReaction(const Core::PickerEmoji &emoji, bool reacted);
    void onActionBarReactionPickerRequested();

private:
    void copySelectedText();
    void copyMessageContent(const QModelIndex &index);
    static void copyMessageId(Core::Snowflake messageId);
    void copyMessageLink(Core::Snowflake messageId);
    void copyImage(const QUrl &proxyUrl, const QPixmap &preview);
    void saveMedia(const QUrl &url, const QString &filename);
    void startInlineEdit(const QModelIndex &index);
    void commitInlineEdit();
    void cancelInlineEdit();
    bool scrollToMessage(Core::Snowflake messageId);
    void flashMessage(Core::Snowflake messageId);
    bool modelAtLatest() const;
    void updateScrollState();
    void maybeRequestFuture();
    void positionJumpToPresentBar();
    void updateJumpToPresentBar();
    bool canShowActionBar(const QModelIndex &index) const;
    bool canDeleteMessage(const QModelIndex &index) const;
    bool overEmbedRemoveButton(const ChatLayout::ResolvedLayout &resolved, const QModelIndex &index, const QPoint &pos) const;
    QModelIndex messageUnderCursor(const QPoint &globalPos) const;
    QPoint actionBarPosition(const QModelIndex &index) const;
    void updateHoveredMessage();
    void addMessageAction(QMenu &menu, MessageActionBar::Action action, Core::Snowflake messageId);
    void addMessageMenuItems(QMenu &menu, const QModelIndex &index, const ChatLayout::ResolvedLayout &resolved, const std::optional<ChatLayout::HitRegion> &region);
    void triggerMessageAction(MessageActionBar::Action action, Core::Snowflake messageId);
    void execMessageMenu(QMenu &menu, const QPoint &globalPos);
    [[nodiscard]] bool canReactTo(const QModelIndex &index) const;
    [[nodiscard]] QList<MessageActionBar::QuickReaction> quickReactionsFor(const QModelIndex &index) const;
    [[nodiscard]] QIcon reactionMenuIcon(const Core::PickerEmoji &emoji) const;
    void addReactionMenu(QMenu &menu, Core::Snowflake messageId);
    void requestReactionPicker(Core::Snowflake messageId);
    void releaseHoverHold(const QPoint &globalPos);

    struct ReactionPill
    {
        Core::ReactionRef reaction;
        bool me;
        int count;
        QRect rect;
    };
    [[nodiscard]] static std::optional<ReactionPill> reactionPill(const QModelIndex &index, const ChatLayout::ResolvedLayout &resolved, const std::optional<ChatLayout::HitRegion> &region);
    [[nodiscard]] std::optional<ReactionPill> reactionPillAt(const QPoint &viewportPos) const;
    void showReactionTooltip(const ReactionPill &pill, const QPoint &globalPos);

    InlineVideoController *video = nullptr;
    FrameAnimator *animator = nullptr;
    GifPlayback *gifs = nullptr;
    bool pressedGifStar = false;
    bool pressedEmbedRemove = false;
    Core::ImageManager *imageManager = nullptr;
    QPointer<Core::EmojiManager> emojis;

    QTextEdit *inlineEditWidget = nullptr;
    EmojiAutocomplete *editAutocomplete = nullptr;
    MentionNameResolver mentionNameResolver;
    Core::Snowflake currentEditingMessageId = Core::Snowflake::Invalid;
    QModelIndex currentEditingIndex;

    JumpToPresentBar *jumpToPresentBar = nullptr;
    MessageActionBar *actionBar = nullptr;
    QPersistentModelIndex hoveredMessage;
    bool showAllTimestamps = false;
    Core::MessageTimeFormat timeFormat;
    QTimer relativeTimeTimer;
    QDeadlineTimer nextRelativeTimeRefresh;
    std::optional<QPoint> hoverHeldAt;
    Core::Snowflake actionBarMessageId = Core::Snowflake::Invalid;
    Core::Snowflake pendingJumpMessageId = Core::Snowflake::Invalid;
    bool pendingJumpIsUnread = false;
    UnreadBar *unreadBar = nullptr;
    void positionUnreadBar();
    void jumpToUnreadMarker();
    Core::Snowflake highlightedMessageId = Core::Snowflake::Invalid;
    qreal highlightAlpha = 0.0;
    QSequentialAnimationGroup *highlightAnimation = nullptr;

    int hoveredRow;
    int hoveredChar;
    bool hoveredReplyBar = false;
    std::optional<std::pair<DocCacheKey, MarkdownDecorations::Hovered>> hoveredText;

    ChatCursor selectionAnchor;
    ChatCursor selectionHead;

    bool isFetchingTop = false;
    bool isFetchingBottom = false;

    QPersistentModelIndex anchorIndex;
    int anchorDistanceFromBottom = 0;

    void setAtBottom(bool value);
    bool atBottom = true;

    Core::Snowflake currentUserId = Core::Snowflake::Invalid;
    bool canPinMessages = false;
    bool canManageMessages = false;
    bool canAddReactions = false;

    ReactionTooltip reactionTooltip;
    std::optional<ReactionPill> reactionTooltipPill;
};
} // namespace UI
} // namespace Acheron
