#pragma once
#include <QtWidgets>

#include <functional>
#include <optional>

#include <Core/Snowflake.hpp>
#include <optional>

#include "Core/Markdown/Parser.hpp"
#include "Core/MessageReactors.hpp"
#include "Emoji/ExpressionPicker.hpp"
#include "Input/MessageInput.hpp"
#include "MemberList/MemberListView.hpp"
#include "MemberList/MemberListModel.hpp"
#include "MemberList/MemberListDelegate.hpp"
#include "TabBar/TabBar.hpp"
#ifndef ACHERON_NO_VOICE
#include "GlobalHotkeys.hpp"
#include "WindowTalkKey.hpp"
#endif
#include "GuildSettings/GuildSettingsSection.hpp"
#include "Discord/Client.hpp"
#include "Discord/Entities.hpp"

namespace Acheron {
namespace Core {
class Session;
class ClientInstance;
class TypingTracker;
struct PickerEmoji;
} // namespace Core
namespace Discord {
struct TypingStart;
}
namespace UI {
class ChatView;
class ChatModel;
class MemberSearch;
class ForumBrowser;
class ForumPostModel;
class ThreadBrowserPopup;
class PinnedMessagesPopup;
class ChannelTreeModel;
class ChannelFilterProxyModel;
class AccountsWindow;
class AccountsModel;
class SettingsWindow;
class ChannelDelegate;
class ChannelTreeView;
class ServerRailView;
class ServerRailModel;
struct ChannelNode;
class TypingIndicator;
class SlowModeIndicator;
class ConnectionBanner;
class ChannelTopicLine;
class GuildSettingsWindow;
class TrayIcon;
#ifndef ACHERON_NO_VOICE
class VoiceStatusBar;
class StreamPreviewPopup;
class CallView;
#endif
} // namespace UI
} // namespace Acheron

namespace Acheron {
namespace UI {

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(Core::Session *session, QWidget *parent = nullptr);
    ~MainWindow() override;

    void bringToFront();

protected:
    void closeEvent(QCloseEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;

private slots:
    void onChannelSelectionChanged(const QModelIndex &current, const QModelIndex &previous);
    void openForumPost(Core::Snowflake threadId, Core::Snowflake guildId);
    void onNewPostRequested();
    void onTypingStart(const Discord::TypingStart &event);
    void onChannelPermissionsChanged(Core::Snowflake channelId);
    void onSplitterMoved();
    void onTotalMentionCountChanged(int count, int previousCount);
    void onSessionReady(const Discord::Ready &ready);

private:
    void switchActiveInstance(Core::ClientInstance *instance);
    [[nodiscard]] QString renderMarkdown(const QString &text, const Core::Markdown::ParseState &surface, Core::Markdown::HtmlLayout layout) const;
    void applyMessageTimeFormat();
    void detachInstance(Core::Snowflake accountId);
    void setupPermanentConnections(Core::ClientInstance *instance);
    void switchToTabEntry(const TabEntry &entry);
    void activateChannel(const TabEntry &entry);
    void refreshTabReadStates();

    void saveWindowState();
    void restoreWindowState();
    void applyTreeState();
    void captureTreeState(QStringList &expanded,
                          QStringList &collapsed,
                          QStringList &collapsedCategories,
                          QSet<QString> &presentAccounts) const;
    void forEachSourceNode(const std::function<void(const QModelIndex &, ChannelNode *)> &fn) const;
    QString treeNodeKey(const ChannelNode *node) const;
    void keepLiveTreeState();
    void reselectAfterRepopulation(Core::Snowflake accountId);
    void maybeActivatePendingChannel(Core::Snowflake accountId);
    QColor resolveRoleColor(Core::Snowflake userId, Core::Snowflake guildId);
    void refreshGuildRoleData(Core::Snowflake guildId);
    void confirmAndLeaveGuild(Core::Snowflake accountId, Core::Snowflake guildId);
    [[nodiscard]] QList<GuildSettingsSection> guildSettingsSections(Core::Snowflake accountId, Core::Snowflake guildId);
    void openGuildSettings(Core::Snowflake accountId, Core::Snowflake guildId, GuildSettingsSection section);
    void showUserContextMenu(Core::ClientInstance *instance, Core::Snowflake userId, Core::Snowflake guildId, QPoint globalPos, const std::function<void(QMenu &)> &addLeadingEntries = {});
    void selectChannelInTree(Core::Snowflake accountId, Core::Snowflake channelId);

public:
    enum class ChannelListMode {
        Tree,
        Classic
    };
    void setChannelListMode(ChannelListMode mode);
    void applyChannelIndent();

private:
    void showChannelTopic(Core::ClientInstance *instance, Core::Snowflake channelId);
    void refreshChannelTopic();
    void openChannelTopicPopup();
    void showUserProfile(Core::ClientInstance *instance, Core::Snowflake userId, Core::Snowflake guildId, QWidget *aboveModalPopup = nullptr);
    QWidget *buildLeftSide();
    void onRailAccountHomeSelected(Core::Snowflake accountId);
    void onRailAccountHomeClicked(Core::Snowflake accountId);
    void onRailGuildSelected(Core::Snowflake accountId, Core::Snowflake guildId);
    void onRailGuildClicked(Core::Snowflake accountId, Core::Snowflake guildId);
    void selectInitialRailItem();
    void applyPendingRailSelection(Core::Snowflake accountId);
    Core::Snowflake resolveRailChannel(Core::Snowflake accountId, Core::Snowflake guildId);
    Core::Snowflake firstReadableChannel(Core::Snowflake accountId, Core::Snowflake guildId);
    bool channelReadable(Core::Snowflake accountId, Core::Snowflake guildId, Core::Snowflake channelId);
    void markIndexAsRead(Core::Snowflake accountId, const QModelIndex &sourceIndex);
    void recordLastViewedChannel(Core::Snowflake accountId, Core::Snowflake guildId, Core::Snowflake channelId);
#ifndef ACHERON_NO_VOICE
    void updateVoiceStatusLabel();
    [[nodiscard]] Core::ClientInstance *instanceInVoice() const;
    void revealCall();
    void openVoiceSettings();
    void applyVoiceHotkeys();
    void runVoiceHotkey(GlobalHotkeys::Action action);
    void updateTalkKeyHeld();
#endif
    void onLiveParticipantHoverChanged(const QModelIndex &proxyIndex);
    void onWatchStreamRequested(const QModelIndex &proxyIndex);
    void onShowCallVideoRequested(const QModelIndex &proxyIndex);

    struct ParticipantRow
    {
        Core::ClientInstance *instance = nullptr;
        Core::Snowflake userId;
        Core::Snowflake channelId;
        Core::Snowflake guildId;
    };
    [[nodiscard]] std::optional<ParticipantRow> participantRowAt(const QModelIndex &proxyIndex) const;

private:
    void setupUi();
    void setupMenu();
    void setupStatusMenu();
    void openCustomStatusPopup();

    [[nodiscard]] TabEntry makeTabEntry(ChannelNode *node, ChannelNode *accountNode) const;

    enum class ViewMode { TextChannel,
                          ForumBrowse,
                          ForumSplit,
                          ThreadPopout };
    void setViewMode(ViewMode mode);
    void setMemberListVisible(bool visible);
    void updateMemberListVisibility();
    void setChannelListHidden(bool hidden);
    void setMemberListHidden(bool hidden);
    void applyPaneCollapsed(int index, bool collapsed, int &restoreWidth, int defaultWidth);
    void syncPaneToggleActions();
    void openForumChannel(Core::ClientInstance *instance, Core::Snowflake forumId, Core::Snowflake guildId);
    void applyChannelChrome(Core::ClientInstance *instance, Core::Snowflake channelId, const QString &name, bool isDm, Core::Snowflake guildId);
    void switchChatChannel(Core::Snowflake channelId, Core::Snowflake guildId);

    void openThreadBrowser();
    void navigateToChannel(Core::Snowflake channelId);
    void jumpToMessageLink(Core::Snowflake channelId, Core::Snowflake messageId);
    void setChannelToolbarTargets(Core::Snowflake threadBrowserChannel, Core::Snowflake pinsChannel);
    void openPinnedMessages();
    void openPinnedMessagesOf(Core::Snowflake channelId);
    void onPinsReadStateChanged(Core::Snowflake channelId);
    void ackPinsIfUnread();
    void showPinFailure(Core::Snowflake channelId, int errorCode, const QString &errorMessage);
    void showThreadReopenFailure(Core::Snowflake threadId, Discord::Client::ThreadReopenResult result);
    void offerUnpinRetry(Core::Snowflake channelId, Core::Snowflake messageId);

    void openReactionPicker(Core::Snowflake channelId, Core::Snowflake messageId, const QRect &globalAnchor);
    void openReactors(Core::Snowflake channelId, Core::Snowflake messageId, const std::optional<Core::ReactionRef> &selected);
    void openChatPicker(ExpressionPicker::Tab tab, const QRect &globalAnchor);
    void onChatPickerTabShown(ExpressionPicker::Tab tab);
    void onEmojiPicked(const Core::PickerEmoji &emoji, bool pickerStaysOpen);
    void onGifPicked(const QString &url);
    void onExpressionPickerClosed();
    [[nodiscard]] ExpressionPicker *sharedExpressionPicker();
    bool sendFromChatInput(const QString &text, const QList<Core::PendingAttachment> &attachments);
    void showFavoriteGifLimit();

    struct ReactionPickerTarget
    {
        Core::Snowflake channelId;
        Core::Snowflake messageId;
    };
    ExpressionPicker *expressionPicker = nullptr;
    std::optional<ReactionPickerTarget> reactionPickerTarget;

    ChatView *chatView;
    ChatModel *chatModel;

    // forum/split state
    ViewMode viewMode = ViewMode::TextChannel;
    bool memberListWanted = false;
    QSplitter *centerSplitter = nullptr;
    QSplitter *callSplitter = nullptr;
    QWidget *callHost = nullptr;
    void updateCallHost();
    QWidget *threadPane = nullptr;
    QWidget *threadHeader = nullptr;
    QPushButton *popOutButton = nullptr;
    QPushButton *closeThreadButton = nullptr;
    ForumBrowser *forumBrowser = nullptr;
    ForumPostModel *forumModel = nullptr;
    Core::Snowflake currentForumId;
    Core::Snowflake currentForumGuildId;

    ChannelTreeView *channelTree;
    ChannelDelegate *channelDelegate = nullptr;
    ChannelTreeModel *channelTreeModel;
    ChannelFilterProxyModel *channelFilterProxy;

    ChannelListMode channelListMode = ChannelListMode::Tree;
    QWidget *leftSideWidget = nullptr;
    ServerRailView *serverRail = nullptr;
    ServerRailModel *serverRailModel = nullptr;
    QLabel *guildHeaderLabel = nullptr;

    AccountsModel *accountsModel;

    TabBar *tabBar;
    QWidget *channelToolbar = nullptr;
    QToolButton *threadBrowserButton = nullptr;
    QToolButton *pinsButton = nullptr;
    QWidget *pinsUnreadDot = nullptr;
    ChannelTopicLine *channelTopicLine = nullptr;
    Core::Snowflake channelTopicChannelId = Core::Snowflake::Invalid;
    ThreadBrowserPopup *threadBrowser = nullptr;
    Core::Snowflake threadBrowserChannelId = Core::Snowflake::Invalid;
    PinnedMessagesPopup *pinnedMessages = nullptr;
    Core::Snowflake pinsChannelId = Core::Snowflake::Invalid;

    struct PendingLinkJump
    {
        Core::Snowflake channelId;
        Core::Snowflake messageId;
    };
    std::optional<PendingLinkJump> pendingLinkJump;
    MessageInput *messageInput;
    TypingIndicator *typingIndicator;
    SlowModeIndicator *slowModeIndicator;
    ConnectionBanner *connectionBanner;
    MemberListView *memberListView;
    MemberListModel *memberListModel;
    Core::TypingTracker *typingTracker;

#ifndef ACHERON_NO_VOICE
    VoiceStatusBar *voiceStatusBar;
    StreamPreviewPopup *streamPreviewPopup = nullptr;
    QHash<Core::Snowflake, QPointer<CallView>> callViews;
    QAction *muteShortcut = nullptr;
    QAction *deafenShortcut = nullptr;
    GlobalHotkeys *globalHotkeys = nullptr;
    WindowTalkKey *windowTalkKey = nullptr;
    bool talkKeyHeldGlobally = false;
    bool talkKeyHeldInWindow = false;
    qint64 lastVoiceHotkeyMs[GlobalHotkeys::ActionCount] = {};
    CallView *ensureCallView(Core::ClientInstance *instance);
    void removeCallView(Core::Snowflake accountId);
#endif
    AccountsWindow *accountsWindow = nullptr;
    SettingsWindow *settingsWindow = nullptr;
    TrayIcon *trayIcon = nullptr;
    QHash<QPair<Core::Snowflake, Core::Snowflake>, QPointer<GuildSettingsWindow>> guildSettingsWindows;

private slots:
    void openAccountsWindow();
    void openSettingsWindow();
    void applyCloseToTray();
    void quitFromTray();

private:
    Core::Session *session;
    Core::ClientInstance *currentInstance = nullptr;

    Core::Snowflake cachedGuildId = Core::Snowflake::Invalid;
    MemberSearch *memberSearch = nullptr;
    QHash<Core::Snowflake, QColor> userColorCache; // current guild

    QSet<Core::Snowflake> instancesSignalsConnected;
    QSplitter *mainSplitter = nullptr;

    bool channelListHidden = false;
    bool memberListHidden = false;
    int channelListRestoreWidth = 0;
    int memberListRestoreWidth = 0;
    QAction *channelListToggle = nullptr;
    QAction *memberListToggle = nullptr;

    // restored-but-not-yet-activated channel. gotta wait for READY
    std::optional<TabEntry> pendingActiveEntry;
    // same thing for expansion state
    bool hasSavedTreeState = false;
    QSet<QString> savedExpandedNodes;
    QSet<QString> savedCollapsedNodes;
    QSet<QString> savedCollapsedCategories;

    bool railHasSelection = false;
    bool railSelectedIsHome = false;
    Core::Snowflake railSelectedAccountId;
    Core::Snowflake railSelectedGuildId;
    // keyed "accountId:guildId"
    QHash<QString, Core::Snowflake> lastViewedChannel;
    // also gotta wait for READY here
    bool hasSavedRailSelection = false;
    bool savedRailIsHome = true;
    Core::Snowflake savedRailAccountId;
    Core::Snowflake savedRailGuildId;
};

} // namespace UI
} // namespace Acheron