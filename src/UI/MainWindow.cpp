#include "MainWindow.hpp"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QGuiApplication>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSystemTrayIcon>

#include <algorithm>
#include <utility>

#include "Chat/ChatModel.hpp"
#include "Chat/ChatDelegate.hpp"
#include "Chat/ChatView.hpp"
#include "Chat/FrameAnimator.hpp"
#include "Chat/GifPlayback.hpp"
#include "Chat/InlineVideoController.hpp"
#include "Input/MentionSuggestions.hpp"
#include "Forum/ForumBrowser.hpp"
#include "Forum/ForumPostModel.hpp"
#include "Forum/NewPostDialog.hpp"
#include "ThreadBrowser/ThreadBrowserPopup.hpp"
#include "PinnedMessages/PinnedMessagesPopup.hpp"
#include "Core/ForumManager.hpp"
#include "ChannelList/ChannelTreeModel.hpp"
#include "ChannelList/ChannelFilterProxyModel.hpp"
#include "ChannelList/ChannelDelegate.hpp"
#include "ChannelList/ChannelTreeView.hpp"
#include "ChannelList/ServerRailView.hpp"
#include "ChannelList/ServerRailModel.hpp"
#include "ChannelList/ServerRailDelegate.hpp"
#include "TabBar/TabBar.hpp"
#include "Accounts/AccountsWindow.hpp"
#include "Settings/SettingsWindow.hpp"
#include "GuildSettings/GuildSettingsWindow.hpp"
#include "GuildSettings/MemberModeration.hpp"
#include "Accounts/AccountsModel.hpp"
#include "Core/ClientInstance.hpp"
#include "Discord/ApiError.hpp"
#include "Core/AccountInfo.hpp"
#include "Core/Emoji/EmojiManager.hpp"
#include "Core/UserManager.hpp"
#include "Core/TypingTracker.hpp"
#include "Core/Logging.hpp"
#include "Core/ReadStateManager.hpp"
#include "Core/RelationshipManager.hpp"
#include "Core/Theme/Icons.hpp"
#include "Discord/Events.hpp"
#include "TypingIndicator.hpp"
#include "SlowModeIndicator.hpp"
#include "WindowPlacement.hpp"
#include "ConnectionBanner.hpp"
#include "ChannelTopicLine.hpp"
#include "TrayIcon.hpp"
#include "BrowserCaptchaResolver.hpp"
#include "Dialogs/ChannelTopicPopup.hpp"
#include "Dialogs/ReactionsPopup.hpp"
#include "Dialogs/ConfirmPopup.hpp"
#include "Dialogs/CustomStatusPopup.hpp"
#include "Dialogs/UserProfilePopup.hpp"
#include "StreamPreviewPopup.hpp"
#ifdef ACHERON_HAVE_VIDEO
#include "Call/CallVideoMenu.hpp"
#include "Call/CallView.hpp"
#include "Core/Streams/StreamWatcher.hpp"
#include "Core/Video/CallVideo.hpp"
#endif
#include "Core/Streams/StreamPreviews.hpp"
#include "Chat/ReactionTooltip.hpp"
#include "Discord/CdnUrls.hpp"
#include "Core/ImageManager.hpp"
#include "Core/MemberListManager.hpp"
#include "Core/Presence/PresenceManager.hpp"
#include "Core/Session.hpp"
#include "Core/Theme/Manager.hpp"
#ifndef ACHERON_NO_VOICE
#include "Core/Audio/VoiceManager.hpp"
#include "Core/Gaming/GamingMode.hpp"
#include "Core/Gaming/ProcessMemory.hpp"
#include "Core/Gaming/RunningPrograms.hpp"
#include "Storage/DatabaseManager.hpp"
#include "VoiceActions.hpp"
#include "VoiceStatusBar.hpp"
#endif

using namespace Acheron::Core;

namespace Acheron {
namespace UI {

namespace {

class UnreadDot : public QWidget
{
public:
    explicit UnreadDot(QWidget *parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFixedSize(7, 7);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().highlight());
        painter.drawEllipse(rect());
    }
};

constexpr int LeftPaneIndex = 0;
constexpr int CenterPaneIndex = 1;
constexpr int MemberPaneIndex = 2;
constexpr int DefaultChannelListWidth = 240;
constexpr auto GAMING_GEOMETRY_KEY = "layout/gamingGeometry";
constexpr int DefaultMemberListWidth = 200;
const QString CALL_VIEW_HEIGHT_KEY = QStringLiteral("video/call_view_height");

QString guildChannelKey(Core::Snowflake accountId, Core::Snowflake guildId)
{
    return QStringLiteral("%1:%2")
            .arg(static_cast<quint64>(accountId))
            .arg(static_cast<quint64>(guildId));
}

bool voiceChatLocked(Core::ClientInstance *instance, Core::Snowflake channelId)
{
    auto channel = instance->getChannel(channelId);
    if (!channel || !channel->isVoice())
        return false;
    return !instance->permissions()->hasChannelPermission(instance->accountId(), channelId, Discord::Permission::CONNECT);
}

bool isArchivedThread(const std::optional<Discord::Channel> &channel)
{
    return channel && channel->isThread() && channel->isArchived();
}

bool hasPermissionIn(Core::ClientInstance *instance, const std::optional<Discord::Channel> &channel, Core::Snowflake channelId, Discord::Permission permission)
{
    const bool inheritsFromParent = channel && channel->isThread() && channel->parentId.hasValue();
    return instance->permissions()->hasChannelPermission(instance->accountId(), inheritsFromParent ? channel->parentId.get() : channelId, permission);
}

bool canAddReactionsIn(Core::ClientInstance *instance, Core::Snowflake channelId, Core::Snowflake guildId)
{
    const std::optional<Discord::Channel> channel = instance->getChannel(channelId);
    if (isArchivedThread(channel))
        return false;
    return !guildId.isValid() || hasPermissionIn(instance, channel, channelId, Discord::Permission::ADD_REACTIONS);
}

// the official client keeps an edited reply from pinging its author when the original reply didn't
bool isUnpingedReply(const Discord::Message &message)
{
    if (!message.type.hasValue() || message.type.get() != Discord::MessageType::REPLY || !message.referencedMessage || !message.referencedMessage->author.hasValue())
        return false;
    const Core::Snowflake authorId = message.referencedMessage->author->id.get();
    const QList<Discord::MentionedUser> mentions = message.mentions.valueOr();
    return std::none_of(mentions.begin(), mentions.end(), [authorId](const Discord::MentionedUser &user) { return user.id.get() == authorId; });
}

ReactionsPopup::RemovableReactors removableReactorsIn(Core::ClientInstance *instance, Core::Snowflake channelId, Core::Snowflake guildId)
{
    const std::optional<Discord::Channel> channel = instance->getChannel(channelId);
    if (isArchivedThread(channel))
        return ReactionsPopup::RemovableReactors::None;

    const bool canManageMessages = guildId.isValid() && hasPermissionIn(instance, channel, channelId, Discord::Permission::MANAGE_MESSAGES);
    return canManageMessages ? ReactionsPopup::RemovableReactors::Anyone : ReactionsPopup::RemovableReactors::OwnOnly;
}

bool isPrivateChannel(Core::ClientInstance *instance, Core::Snowflake channelId)
{
    return !instance->discord()->getGuildIdForChannel(channelId).isValid();
}

bool canPinMessagesIn(Core::ClientInstance *instance, Core::Snowflake channelId)
{
    const std::optional<Discord::Channel> channel = instance->getChannel(channelId);
    if (!channel)
        return false;
    return isPrivateChannel(instance, channelId) || hasPermissionIn(instance, channel, channelId, Discord::Permission::PIN_MESSAGES);
}

void showReactionRejection(QWidget *parent, MessageManager::ReactionRejection reason)
{
    QString title;
    QString text;
    switch (reason) {
    case MessageManager::ReactionRejection::TooManyReactions:
        title = MainWindow::tr("We appreciate the enthusiasm, but...");
        text = MainWindow::tr("Your reaction was not added because there are too many reactions on this message.");
        break;
    case MessageManager::ReactionRejection::AlreadyReactedWithOtherType:
        title = MainWindow::tr("Oops!");
        text = MainWindow::tr("You can't react and super react with the same emoji. There's a lot of emoji to choose from, so maybe try another one.");
        break;
    }

    auto *box = new QMessageBox(QMessageBox::Information, title, text, QMessageBox::Ok, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

void applyGifSettings(GifPlayback *gifs)
{
    const QSettings settings;
    gifs->setPlayMode(gifPlayModeFromSetting(settings.value("chat/gif_playback").toString()));
    gifs->setMaxPlayingAtOnce(settings.value("chat/gif_max_playing", GifPlayback::DefaultPlayingAtOnce).toInt());
    gifs->setClipMemoryLimitMiB(settings.value("chat/gif_max_mb", GifPlayback::ClipMemoryLimit.fallback).toInt());
}
} // namespace

MainWindow::MainWindow(Session *session, QWidget *parent) : QMainWindow(parent), session(session)
{
    auto *captchaResolver = new BrowserCaptchaResolver(this, this);
    session->setCaptchaResolver(captchaResolver);

    chatModel = new ChatModel(session->getImageManager(), this);
    channelTreeModel = new ChannelTreeModel(session, this);
    channelFilterProxy = new ChannelFilterProxyModel(session, this);
    channelFilterProxy->setSourceModel(channelTreeModel);
    channelFilterProxy->setDynamicSortFilter(true);
    channelFilterProxy->sort(0);
    accountsModel = new AccountsModel(session, this);
    serverRailModel = new ServerRailModel(session, channelTreeModel, this);

    chatModel->setAvatarUrlResolver([this](const Discord::User &author, Snowflake guildId) -> QUrl {
        if (!currentInstance)
            return Discord::Cdn::userAvatar(author.id.get(), author.avatar.get(), 64);
        return currentInstance->users()->getAvatarUrl(author, guildId, 64);
    });

    chatModel->setDisplayNameResolver([this](const Discord::User &author, Snowflake guildId) -> QString {
        if (!currentInstance)
            return QString();
        return currentInstance->users()->getAuthorDisplayName(author, guildId);
    });

    chatModel->setRoleColorResolver(
            [this](Snowflake userId, Snowflake guildId) { return resolveRoleColor(userId, guildId); });

    chatModel->setMarkdownRenderer([this](const QString &text, const Core::Markdown::ParseState &surface, Core::Markdown::HtmlLayout layout) { return renderMarkdown(text, surface, layout); });

    chatModel->setMentionResolver([this](const Discord::Message &msg, Snowflake guildId) {
        return currentInstance && currentInstance->chatHighlightsAsMention(msg, guildId);
    });

    chatModel->setChannelNameResolver([this](Snowflake channelId) -> QString {
        if (!currentInstance)
            return QString();
        auto channel = currentInstance->getChannel(channelId);
        if (channel && channel->name.hasValue())
            return channel->name.get();
        return QString();
    });

    chatModel->setGuildInfoResolver([this](Snowflake guildId) -> QPair<QString, QUrl> {
        if (!currentInstance)
            return {};
        auto guild = currentInstance->getGuild(guildId);
        if (!guild || !guild->name.hasValue())
            return {};
        QUrl iconUrl;
        if (guild->icon.hasValue() && !guild->icon.get().isEmpty())
            iconUrl = Discord::Cdn::guildIcon(guildId, guild->icon.get(), 64);
        return { guild->name.get(), iconUrl };
    });

    typingTracker = new TypingTracker(this);
    memberListModel = new MemberListModel(session->getImageManager(), this);

    channelListMode = (QSettings().value("ui/channelListMode").toString() == "classic")
                              ? ChannelListMode::Classic
                              : ChannelListMode::Tree;

    setupUi();
    setupMenu();
    setupStatusMenu();
    applyCloseToTray();

    qApp->installEventFilter(this);

    typingIndicator->setRoleColorResolver(
            [this](Snowflake userId, Snowflake guildId) { return resolveRoleColor(userId, guildId); });

    connect(typingTracker, &TypingTracker::typersChanged, this,
            [this]() { typingIndicator->setTypers(typingTracker->getActiveTypers()); });

    connect(channelTreeModel, &ChannelTreeModel::totalMentionCountChanged, this,
            &MainWindow::onTotalMentionCountChanged);

    connect(session, &Session::ready, this, &MainWindow::onSessionReady);

    connect(accountsModel, &AccountsModel::dataChanged, this,
            [this, session](const QModelIndex &topLeft, const QModelIndex &bottomRight,
                            const QVector<int> &roles) {
                for (int row = topLeft.row(); row <= bottomRight.row(); ++row) {
                    QModelIndex idx = accountsModel->index(row, 0);
                    auto accPtr = idx.data(AccountsModel::AccountObjectRole).value<void *>();

                    Acheron::Core::AccountInfo acc =
                            *static_cast<Acheron::Core::AccountInfo *>(accPtr);

                    if (acc.state == Acheron::Core::ConnectionState::Connected) {
                        channelTreeModel->addAccount(acc);

                        ClientInstance *instance = session->client(acc.id);
                        if (instance)
                            setupPermanentConnections(instance);

                        for (int i = 0; i < channelFilterProxy->rowCount(QModelIndex()); ++i) {
                            QModelIndex proxyIdx = channelFilterProxy->index(i, 0, QModelIndex());
                            if (proxyIdx.data(ChannelTreeModel::IdRole).toULongLong() == acc.id) {
                                channelTree->expand(proxyIdx);
                                break;
                            }
                        }
                    } else if (acc.state == Acheron::Core::ConnectionState::Disconnected) {
                        detachInstance(acc.id);
                        bool wasShowing = channelListMode == ChannelListMode::Classic && railSelectedAccountId == acc.id;
                        channelTreeModel->removeAccount(acc.id);
                        instancesSignalsConnected.remove(acc.id);
                        if (wasShowing) {
                            railHasSelection = false;
                            channelTree->setRootIndex({});
                            selectInitialRailItem();
                        }
                    }
                }
            });

    for (const auto &instance : session->getClients()) {
        if (instance)
            setupPermanentConnections(instance);
    }

    restoreWindowState();
}

MainWindow::~MainWindow()
{
    for (const QPointer<GuildSettingsWindow> &window : std::as_const(guildSettingsWindows))
        delete window.data();
#ifdef ACHERON_HAVE_VIDEO
    // a popped-out view isnt a child of this one
    for (const QPointer<CallView> &view : std::as_const(callViews))
        delete view.data();
#endif
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    saveWindowState();

    const bool reachableFromTray = trayIcon && QSystemTrayIcon::isSystemTrayAvailable();
    qApp->setQuitOnLastWindowClosed(!reachableFromTray);
    hide();

    // if (session)
    //    session->shutdown();

    event->accept();
}

bool MainWindow::eventFilter(QObject *obj, QEvent *ev)
{
    if (ev->type() == QEvent::MouseButtonPress && isActiveWindow()) {
        auto *me = static_cast<QMouseEvent *>(ev);
        if (me->button() == Qt::BackButton) {
            tabBar->navigateBack();
            return true;
        }
        if (me->button() == Qt::ForwardButton) {
            tabBar->navigateForward();
            return true;
        }
    }
    return QMainWindow::eventFilter(obj, ev);
}

void MainWindow::onChannelSelectionChanged(const QModelIndex &current, const QModelIndex &previous)
{
    if (!current.isValid() || gaming)
        return;

    QModelIndex sourceIndex = channelFilterProxy->mapToSource(current);
    auto node = static_cast<ChannelNode *>(sourceIndex.internalPointer());

    if (!node || !node->opensChat())
        return;

    messageInput->emojiAutocomplete()->cancel();
    chatView->inlineEditAutocomplete()->cancel();

    ChannelNode *accountNode = channelTreeModel->getAccountNodeFor(node);
    if (!accountNode) {
        messageInput->setEnabled(false);
        return;
    }

    channelFilterProxy->setSelectedChannel(node->id, accountNode->id);
    channelTree->viewport()->update();

    ClientInstance *selectedInstance = session->client(accountNode->id);
    if (!selectedInstance) {
        messageInput->setEnabled(false);
        return;
    }

    if (selectedInstance != currentInstance)
        switchActiveInstance(selectedInstance);

    channelTreeModel->clearTemporaryThread(node->id);

    ChannelNode *forumNode = node->type == ChannelNode::Type::Thread ? node->parent : node;

    if (forumNode && forumNode->type == ChannelNode::Type::Forum) {
        ChannelNode *gNode = ChannelTreeModel::findGuildNode(node);
        Snowflake gId = gNode ? gNode->id : Snowflake::Invalid;

        setChannelToolbarTargets(Snowflake::Invalid, Snowflake::Invalid);
        openForumChannel(selectedInstance, forumNode->id, gId);
        tabBar->updateCurrentTab(makeTabEntry(forumNode, accountNode));

        if (gNode)
            recordLastViewedChannel(accountNode->id, gNode->id, forumNode->id);

        if (node->type == ChannelNode::Type::Thread)
            openForumPost(node->id, gId);
        return;
    }

    selectedInstance->readState()->setActiveChannel(node->id);
    selectedInstance->noteChannelSelected(node->id);
    setViewMode(ViewMode::TextChannel);

    ChannelNode *guildNode = ChannelTreeModel::findGuildNode(node);
    Snowflake guildId = guildNode ? guildNode->id : Snowflake::Invalid;
    bool isDm = node->type == ChannelNode::Type::DMChannel;

    applyChannelChrome(selectedInstance, node->id, node->name, isDm, guildId);
    switchChatChannel(node->id, guildId);
    selectedInstance->messages()->requestLoadChannel(node->id);

    tabBar->updateCurrentTab(makeTabEntry(node, accountNode));

    if ((node->type == ChannelNode::Type::Channel || node->type == ChannelNode::Type::VoiceChannel) && guildNode)
        recordLastViewedChannel(accountNode->id, guildNode->id, node->id);
    else if (isDm)
        recordLastViewedChannel(accountNode->id, Snowflake::Invalid, node->id);
}

void MainWindow::applyChannelChrome(Core::ClientInstance *instance, Core::Snowflake channelId,
                                    const QString &name, bool isDm, Core::Snowflake guildId)
{
    Snowflake userId = instance->accountId();
    messageInput->setMaxUploadSize(instance->discord()->getMaxUploadSize(channelId));

    Snowflake threadParentId = Snowflake::Invalid;
    bool archived = false;
    bool isVoice = false;
    if (auto ch = instance->getChannel(channelId); ch) {
        isVoice = ch->isVoice();
        if (ch->isThread()) {
            threadParentId = ch->parentId.hasValue() ? ch->parentId.get() : Snowflake::Invalid;
            archived = ch->isArchived();
        }
    }
    bool isThread = threadParentId.isValid();

    // voice channels cannot hold threads, and the official header has no pins button for them
    setChannelToolbarTargets(isDm || isVoice ? Snowflake::Invalid : (isThread ? threadParentId : channelId), isVoice ? Snowflake::Invalid : channelId);
    showChannelTopic(instance, channelId);

    if (isDm) {
        messageInput->setEnabled(true);
        messageInput->setSendBlocked(false);
        messageInput->setPlaceholder("Message @" + name);
        chatView->setCanPinMessages(true);
        chatView->setCanManageMessages(false);
        slowModeIndicator->setSlowMode(channelId, 0, false);
        setMemberListVisible(false);
        instance->memberList()->clear();
        return;
    }

    Snowflake permChannel = isThread ? threadParentId : channelId;
    Discord::Permission sendPerm = isThread ? Discord::Permission::SEND_MESSAGES_IN_THREADS : Discord::Permission::SEND_MESSAGES;

    bool voiceLocked = voiceChatLocked(instance, channelId);
    bool canSend = !voiceLocked && instance->permissions()->hasChannelPermission(userId, permChannel, sendPerm);
    bool canPin = canPinMessagesIn(instance, channelId);
    bool canManage = instance->permissions()->hasChannelPermission(userId, permChannel, Discord::Permission::MANAGE_MESSAGES);

    int rateLimit = instance->getChannelRateLimit(channelId);
    bool canBypass = instance->permissions()->hasChannelPermission(userId, permChannel, Discord::Permission::BYPASS_SLOWMODE);
    slowModeIndicator->setSlowMode(channelId, rateLimit, canBypass);

    bool onCooldown = rateLimit > 0 && !canBypass && slowModeIndicator->isOnCooldown(channelId);
    messageInput->setEnabled(canSend && !archived);
    messageInput->setSendBlocked(onCooldown);
    chatView->setCanPinMessages(canPin);
    chatView->setCanManageMessages(canManage);

    if (archived)
        messageInput->setPlaceholder("This thread is archived");
    else if (voiceLocked)
        messageInput->setPlaceholder("You do not have permission to connect to this channel");
    else if (!canSend)
        messageInput->setPlaceholder("You do not have permission to send messages");
    else if (onCooldown)
        messageInput->setPlaceholder("Slowmode is active");
    else
        messageInput->setPlaceholder((isThread ? "Message " : "Message #") + name);

    if (guildId.isValid()) {
        setMemberListVisible(true);
        instance->memberList()->setActiveChannel(guildId, isThread ? threadParentId : channelId);
    }
}

void MainWindow::switchChatChannel(Core::Snowflake channelId, Core::Snowflake guildId)
{
    if (channelId == chatModel->getActiveChannelId())
        return;

    if (guildId != cachedGuildId) {
        cachedGuildId = guildId;
        userColorCache.clear();
    }

    if (pendingLinkJump && pendingLinkJump->channelId != channelId)
        pendingLinkJump.reset();

    chatModel->setActiveChannel(channelId, guildId);
    typingTracker->setActiveChannel(channelId);
    messageInput->clearReplyTarget();
    chatView->setCanAddReactions(currentInstance && canAddReactionsIn(currentInstance, channelId, guildId));
}

// Session destroys a ClientInstance as soon as it reports Disconnected, so every
// pointer the UI holds into it has to be dropped while it is still alive.
void MainWindow::detachInstance(Core::Snowflake accountId)
{
    if (!currentInstance || currentInstance->accountId() != accountId)
        return;

    currentInstance->forums()->setCurrentForum({});

    auto *msgs = currentInstance->messages();
    disconnect(msgs, nullptr, chatModel, nullptr);
    disconnect(msgs, nullptr, this, nullptr);
    disconnect(msgs, nullptr, chatView, nullptr);
    disconnect(msgs->reactors(), nullptr, chatView, nullptr);
    disconnect(msgs->pins(), nullptr, this, nullptr);
    disconnect(currentInstance->discord(), &Discord::Client::typingStart, this, nullptr);
    disconnect(currentInstance->discord(), &Discord::Client::ready, this, &MainWindow::applyMessageTimeFormat);
    disconnect(currentInstance->discord(), &Discord::Client::settingsChanged, this, &MainWindow::applyMessageTimeFormat);
    disconnect(currentInstance->permissions(), nullptr, this, nullptr);
    disconnect(currentInstance, &Core::ClientInstance::membersUpdated, this, nullptr);
    disconnect(currentInstance, &Core::ClientInstance::pinsReadStateChanged, this, nullptr);
    disconnect(currentInstance->relationships(), nullptr, this, nullptr);
    disconnect(memberListView, nullptr, currentInstance->memberList(), nullptr);
    disconnect(currentInstance->forums(), nullptr, this, nullptr);

    memberListModel->setManager(nullptr);
    memberListModel->setPresenceManager(nullptr);
    forumModel->setManager(nullptr);
    typingTracker->clear();
    typingTracker->setUserManager(nullptr);
    if (expressionPicker)
        expressionPicker->hide();
    chatView->setEmojiManager(nullptr, Core::Snowflake());
    chatView->setFavoriteGifs(nullptr);

    currentInstance = nullptr;
}

QString MainWindow::renderMarkdown(const QString &text, const Core::Markdown::ParseState &surface, Core::Markdown::HtmlLayout layout) const
{
    return currentInstance ? currentInstance->messages()->markdownHtml(text, surface, layout) : text.toHtmlEscaped();
}

void MainWindow::applyMessageTimeFormat()
{
    if (currentInstance)
        chatView->setMessageTimeFormat(Core::MessageTimeFormat::forAccount(currentInstance->discord()->getSettings()));
}

void MainWindow::switchActiveInstance(Core::ClientInstance *newInstance)
{
    if (currentInstance) {
        currentInstance->forums()->setCurrentForum({});

        auto *msgs = currentInstance->messages();
        disconnect(msgs, nullptr, chatModel, nullptr);
        disconnect(msgs, nullptr, this, nullptr);
        disconnect(msgs, nullptr, chatView, nullptr);
        disconnect(msgs->reactors(), nullptr, chatView, nullptr);
        disconnect(msgs->pins(), nullptr, this, nullptr);
        disconnect(currentInstance->discord(), &Discord::Client::typingStart, this, nullptr);
        disconnect(currentInstance->discord(), &Discord::Client::ready, this, &MainWindow::applyMessageTimeFormat);
        disconnect(currentInstance->discord(), &Discord::Client::settingsChanged, this, &MainWindow::applyMessageTimeFormat);
        disconnect(currentInstance->permissions(), nullptr, this, nullptr);
        disconnect(currentInstance, &Core::ClientInstance::membersUpdated, this, nullptr);
        disconnect(currentInstance, &Core::ClientInstance::pinsReadStateChanged, this, nullptr);
        disconnect(currentInstance->relationships(), nullptr, this, nullptr);
        disconnect(memberListView, nullptr, currentInstance->memberList(), nullptr);
        disconnect(currentInstance->forums(), nullptr, this, nullptr);
    }

    if (expressionPicker)
        expressionPicker->hide();

    currentInstance = newInstance;
    auto *msgs = currentInstance->messages();

    memberListModel->setAccount(currentInstance->accountId());
    memberListModel->setPresenceManager(currentInstance->presences());
    memberListModel->setManager(currentInstance->memberList());

    if (auto *video = chatView->videoController())
        video->setProxy(currentInstance->discord()->getProxy());

    chatModel->setAccount(currentInstance->accountId());
    messageInput->emojiAutocomplete()->cancel();
    messageInput->emojiAutocomplete()->setImageManager(session->getImageManager(), currentInstance->accountId());
    memberSearch->setInstance(currentInstance);
    chatView->inlineEditAutocomplete()->cancel();
    chatView->inlineEditAutocomplete()->setImageManager(session->getImageManager(), currentInstance->accountId());

    forumModel->setAccount(currentInstance->accountId());
    forumModel->setManager(currentInstance->forums());
    connect(currentInstance->forums(), &Core::ForumManager::loadingChanged, this,
            [this](Core::Snowflake forumId, bool loading) {
                if (forumId == currentForumId)
                    forumBrowser->setLoading(loading);
            });
    connect(memberListView, &MemberListView::visibleRangeChanged,
            currentInstance->memberList(), &Core::MemberListManager::updateSubscriptionRange);

    chatView->setCurrentUserId(currentInstance->accountId());
    applyMessageTimeFormat();
    connect(currentInstance->discord(), &Discord::Client::ready, this, &MainWindow::applyMessageTimeFormat);
    connect(currentInstance->discord(), &Discord::Client::settingsChanged, this, &MainWindow::applyMessageTimeFormat);
    chatView->setEmojiManager(currentInstance->emojis(), currentInstance->accountId());
    chatView->setFavoriteGifs(currentInstance->favoriteGifs());
    connect(currentInstance->favoriteGifs(), &Core::FavoriteGifs::limitReached, this, &MainWindow::showFavoriteGifLimit, Qt::UniqueConnection);

    typingTracker->clear();
    typingTracker->setUserManager(currentInstance->users());
    typingTracker->setCurrentUserId(currentInstance->accountId());

    connect(msgs, &MessageManager::messagesReceived, chatModel, &ChatModel::handleIncomingMessages);
    connect(msgs, &MessageManager::messageErrored, chatModel, &ChatModel::handleMessageErrored);
    connect(msgs, &MessageManager::messageDeleted, chatModel, &ChatModel::handleMessageDeleted);
    connect(msgs, &MessageManager::attachmentUploadProgress, chatModel, &ChatModel::handleUploadProgress);
    connect(msgs, &MessageManager::reactionRejected, this, [this](MessageManager::ReactionRejection reason) { showReactionRejection(this, reason); }, Qt::QueuedConnection);
    connect(msgs->pins(), &Core::ChannelPins::pinFailed, this, &MainWindow::showPinFailure);
    connect(msgs->pins(), &Core::ChannelPins::unpinFailed, this, &MainWindow::offerUnpinRetry);
    connect(msgs->pins(), &Core::ChannelPins::threadReopenFailed, this, &MainWindow::showThreadReopenFailure);
    connect(currentInstance, &Core::ClientInstance::pinsReadStateChanged, this, &MainWindow::onPinsReadStateChanged);
    connect(msgs->reactors(), &Core::MessageReactors::reactorsChanged, chatView, &ChatView::refreshReactionTooltip);
    connect(msgs, &MessageManager::reactionsChanged, chatView, &ChatView::refreshReactionTooltip);
    connect(msgs, &MessageManager::messagesReceived, this,
            [this](const MessageRequestResult &result) {
                if (result.channelId != chatModel->getActiveChannelId())
                    return;
                if (result.type == Discord::Client::MessageLoadType::History) {
                    chatView->onHistoryRequestFinished();
                } else if (result.type == Discord::Client::MessageLoadType::Future) {
                    chatView->onFutureRequestFinished(!result.messages.isEmpty());
                } else if (result.type == Discord::Client::MessageLoadType::Latest) {
                    auto jump = std::exchange(pendingLinkJump, std::nullopt);
                    if (jump && result.success && jump->channelId == result.channelId)
                        chatView->jumpToMessage(jump->messageId);
                }
            });

    connect(currentInstance->discord(), &Discord::Client::typingStart, this,
            &MainWindow::onTypingStart);
    connect(currentInstance->discord(), &Discord::Client::messageCreated, this,
            [this](const Discord::Message &msg) {
                typingTracker->removeTyper(msg.channelId, msg.author->id);
            });

    connect(currentInstance->permissions(), &Core::PermissionManager::channelPermissionsChanged,
            this, &MainWindow::onChannelPermissionsChanged);

    connect(currentInstance, &Core::ClientInstance::membersUpdated, this,
            [this](Snowflake guildId, const QList<Snowflake> &userIds) {
                for (const auto &userId : userIds)
                    userColorCache.remove(userId);

                chatModel->refreshUsersInView(userIds);
                forumModel->refreshAuthors();
                if (guildId == chatModel->getActiveGuildId()) {
                    messageInput->emojiAutocomplete()->refreshResults();
                    chatView->inlineEditAutocomplete()->refreshResults();
                }
            });

    connect(currentInstance->relationships(), &Core::RelationshipManager::relationshipChanged, this,
            [this](Snowflake userId) { chatModel->refreshUsersInView({ userId }); });

#ifndef ACHERON_NO_VOICE
    updateVoiceStatusLabel();
#endif
}

void MainWindow::setViewMode(ViewMode mode)
{
    viewMode = mode;

    if (currentInstance)
        currentInstance->forums()->setCurrentForum(
                mode == ViewMode::TextChannel ? Core::Snowflake() : currentForumId);

    switch (mode) {
    case ViewMode::TextChannel:
        forumBrowser->setVisible(false);
        threadPane->setVisible(true);
        threadHeader->setVisible(false);
        break;
    case ViewMode::ForumBrowse:
        forumBrowser->setVisible(true);
        threadPane->setVisible(false);
        threadHeader->setVisible(false);
        break;
    case ViewMode::ForumSplit:
        forumBrowser->setVisible(true);
        threadPane->setVisible(true);
        threadHeader->setVisible(true);
        popOutButton->setText(tr("Open as channel"));
        break;
    case ViewMode::ThreadPopout:
        forumBrowser->setVisible(false);
        threadPane->setVisible(true);
        threadHeader->setVisible(true);
        popOutButton->setText(tr("Back to forum"));
        break;
    }

    updateMemberListVisibility();
}

void MainWindow::setMemberListVisible(bool visible)
{
    memberListWanted = visible;
    updateMemberListVisibility();
}

void MainWindow::updateMemberListVisibility()
{
    const bool applicable = memberListWanted && viewMode == ViewMode::TextChannel && !gaming;
    memberListView->setVisible(applicable);
    if (memberListToggle)
        memberListToggle->setEnabled(applicable);
    if (applicable)
        applyPaneCollapsed(MemberPaneIndex, memberListHidden, memberListRestoreWidth, DefaultMemberListWidth);
}

void MainWindow::setChannelListHidden(bool hidden)
{
    channelListHidden = hidden;
    applyPaneCollapsed(LeftPaneIndex, hidden, channelListRestoreWidth, DefaultChannelListWidth);
    syncPaneToggleActions();
}

void MainWindow::setMemberListHidden(bool hidden)
{
    memberListHidden = hidden;
    updateMemberListVisibility();
    syncPaneToggleActions();
}

void MainWindow::applyPaneCollapsed(int index, bool collapsed, int &restoreWidth, int defaultWidth)
{
    QList<int> sizes = mainSplitter->sizes();
    if (index >= sizes.size())
        return;

    if (collapsed) {
        if (sizes[index] > 0)
            restoreWidth = sizes[index];
        sizes[CenterPaneIndex] += sizes[index];
        sizes[index] = 0;
    } else {
        if (sizes[index] > 0)
            return;
        const int width = restoreWidth > 0 ? restoreWidth : defaultWidth;
        sizes[CenterPaneIndex] = qMax(0, sizes[CenterPaneIndex] - width);
        sizes[index] = width;
    }
    mainSplitter->setSizes(sizes);
}

void MainWindow::onSplitterMoved()
{
    const QList<int> sizes = mainSplitter->sizes();

    channelListHidden = sizes.value(LeftPaneIndex) == 0;
    if (!channelListHidden)
        channelListRestoreWidth = sizes.value(LeftPaneIndex);

    if (memberListView->isVisible()) {
        memberListHidden = sizes.value(MemberPaneIndex) == 0;
        if (!memberListHidden)
            memberListRestoreWidth = sizes.value(MemberPaneIndex);
    }

    syncPaneToggleActions();
}

void MainWindow::syncPaneToggleActions()
{
    if (channelListToggle) {
        QSignalBlocker blocker(channelListToggle);
        channelListToggle->setChecked(!channelListHidden);
    }
    if (memberListToggle) {
        QSignalBlocker blocker(memberListToggle);
        memberListToggle->setChecked(!memberListHidden);
    }
}

TabEntry MainWindow::makeTabEntry(ChannelNode *node, ChannelNode *accountNode) const
{
    ChannelNode *guildNode = ChannelTreeModel::findGuildNode(node);

    TabEntry entry;
    entry.channelId = node->id;
    entry.guildId = guildNode ? guildNode->id : Snowflake::Invalid;
    entry.accountId = accountNode->id;
    entry.name = node->name;
    entry.isDm = (node->type == ChannelNode::Type::DMChannel);
    entry.isForum = (node->type == ChannelNode::Type::Forum);
    if (guildNode && !guildNode->TEMP_iconHash.isEmpty())
        entry.iconUrl = Discord::Cdn::guildIcon(guildNode->id, guildNode->TEMP_iconHash, 64);
    return entry;
}

void MainWindow::openForumChannel(Core::ClientInstance *instance, Core::Snowflake forumId,
                                  Core::Snowflake guildId)
{
    Snowflake newestPost = instance->readState()->getChannelLastMessageId(forumId);
    if (newestPost.isValid())
        instance->readState()->markChannelAsRead(forumId, newestPost);
    instance->readState()->setActiveChannel(forumId);

    currentForumId = forumId;
    currentForumGuildId = guildId;
    forumBrowser->setSortMode(static_cast<int>(instance->forums()->sortMode(forumId)));
    forumModel->setForum(forumId, guildId);
    setViewMode(ViewMode::ForumBrowse);
    forumBrowser->setLoading(instance->forums()->isLoading(forumId));
}

void MainWindow::openForumPost(Core::Snowflake threadId, Core::Snowflake guildId)
{
    if (!currentInstance)
        return;

    setViewMode(ViewMode::ForumSplit);

    Core::Snowflake userId = currentInstance->accountId();
    bool canSend = currentInstance->permissions()->hasChannelPermission(userId, currentForumId, Discord::Permission::SEND_MESSAGES_IN_THREADS);
    messageInput->setEnabled(canSend);
    messageInput->setSendBlocked(false);
    messageInput->setMaxUploadSize(currentInstance->discord()->getMaxUploadSize(threadId));
    messageInput->setPlaceholder(canSend ? tr("Message this post")
                                         : tr("You do not have permission to send messages"));
    chatView->setCanPinMessages(false);
    chatView->setCanManageMessages(false);

    switchChatChannel(threadId, guildId);
    Snowflake lastMsgId = currentInstance->readState()->getChannelLastMessageId(threadId);
    currentInstance->readState()->markForumPostAsRead(threadId, lastMsgId.isValid() ? lastMsgId : threadId);
    currentInstance->readState()->setActiveChannel(threadId);
    currentInstance->messages()->requestLoadChannel(threadId);
}

void MainWindow::onNewPostRequested()
{
    if (!currentInstance || !currentForumId.isValid())
        return;

    Core::ClientInstance *instance = currentInstance;
    Core::Snowflake forumId = currentForumId;
    Core::Snowflake guildId = currentForumGuildId;

    auto *dialog = new NewPostDialog(instance->forums()->availableTags(forumId), instance->forums()->requiresTag(forumId), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setMaxUploadSize(instance->discord()->getMaxUploadSize(forumId));

    connect(dialog, &NewPostDialog::submitted, this, [this, dialog, instance, forumId, guildId]() {
        dialog->setBusy(true);

        QPointer<NewPostDialog> guard(dialog);
        instance->discord()->createForumThread(
                forumId, dialog->title(), dialog->selectedTagIds(), dialog->content(),
                Core::Snowflake::generateNonce().toString(), dialog->attachments(),
                [this, guard, instance, forumId,
                 guildId](const Core::Result<Discord::Client::CreatedForumThread> &res) {
                    if (!res.success()) {
                        qCWarning(LogUI) << "Failed to create forum post:" << res.error;
                        if (guard)
                            guard->showError(tr("Could not post: %1").arg(res.error));
                        return;
                    }

                    if (guard)
                        guard->accept();

                    Core::Snowflake threadId = res.value->thread.id.get();
                    if (res.value->starterMessage)
                        instance->forums()->addStarterMessage(threadId, *res.value->starterMessage);
                    if (currentInstance == instance && currentForumId == forumId)
                        openForumPost(threadId, guildId);
                });
    });

    dialog->open();
}

void MainWindow::confirmAndLeaveGuild(Snowflake accountId, Snowflake guildId)
{
    ClientInstance *instance = session->client(accountId);
    if (!instance)
        return;

    auto guild = instance->getGuild(guildId);
    QString guildName = guild.has_value() ? guild->name.get() : QString::number(guildId);

    ConfirmPopup dialog(tr("Leave Server"),
                        tr("Are you sure you want to leave <b>%1</b>?").arg(guildName.toHtmlEscaped()),
                        tr("Leave"), this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    instance->discord()->leaveGuild(guildId);
}

QList<GuildSettingsSection> MainWindow::guildSettingsSections(Snowflake accountId, Snowflake guildId)
{
    return GuildSettingsAccess::visibleSections(session->client(accountId), guildId);
}

void MainWindow::openGuildSettings(Snowflake accountId, Snowflake guildId, GuildSettingsSection section)
{
    ClientInstance *instance = session->client(accountId);
    if (!GuildSettingsAccess::canOpen(instance, guildId))
        return;

    QPointer<GuildSettingsWindow> &window = guildSettingsWindows[qMakePair(accountId, guildId)];
    if (!window) {
        window = new GuildSettingsWindow(session->getImageManager(), instance, guildId);
        connect(window, &GuildSettingsWindow::linkActivated, chatView, &ChatView::openLink);
    }
    window->openSection(section);
    window->setWindowState(window->windowState() & ~Qt::WindowMinimized);
    if (!window->isVisible())
        WindowPlacement::centerOver(window, this);
    window->show();
    window->raise();
    window->activateWindow();
}

void MainWindow::showUserProfile(Core::ClientInstance *instance, Snowflake userId, Snowflake guildId, QWidget *aboveModalPopup)
{
    auto *popup = new UserProfilePopup(session->getImageManager(), instance, userId, guildId, aboveModalPopup ? aboveModalPopup : this);
    connect(popup, &UserProfilePopup::linkActivated, chatView, &ChatView::openLink);
    popup->show();
}

void MainWindow::setupPermanentConnections(Core::ClientInstance *instance)
{
    if (!instance)
        return;

    if (instancesSignalsConnected.contains(instance->accountId()))
        return;
    instancesSignalsConnected.insert(instance->accountId());

    connect(instance, &Core::ClientInstance::guildCreated, this,
            [this, instance](const Discord::GatewayGuild &guild) {
                channelTreeModel->addGuild(guild, instance->accountId());
                if (channelListMode == ChannelListMode::Tree)
                    channelTree->performDefaultExpansion();
            });

    connect(instance, &Core::ClientInstance::guildUpdated, this, [this, instance](const Discord::Guild &guild) {
        channelTreeModel->updateGuild(guild, instance->accountId());
        if (railHasSelection && !railSelectedIsHome && railSelectedAccountId == instance->accountId() && railSelectedGuildId == guild.id.get())
            guildHeaderLabel->setText(guild.name);
    });

    connect(instance, &Core::ClientInstance::guildRemoved, this,
            [this, instance](Snowflake guildId) {
                channelTreeModel->removeGuild(instance->accountId(), guildId);
            });

    connect(instance->discord(), &Discord::Client::guildLeaveFailed, this,
            [this, instance](Snowflake guildId, const QString &error) {
                auto guild = instance->getGuild(guildId);
                QString guildName = guild.has_value() ? guild->name.get() : QString::number(guildId);
                QMessageBox::warning(this,
                                     tr("Failed to leave server"),
                                     tr("Could not leave <b>%1</b>.<br>Error: %2")
                                             .arg(guildName.toHtmlEscaped(), error));
            });

    connect(instance->ownStatus(), &Core::OwnStatus::saveFailed, this, [this](const QString &error) {
        QMessageBox::warning(this, tr("Failed to save status"), tr("Could not save your status.\nError: %1").arg(error));
    });

    connect(instance, &Core::ClientInstance::channelCreated, this,
            [this, instance](const Discord::ChannelCreate &event) {
                channelTreeModel->addChannel(event, instance->accountId());
            });

    connect(instance, &Core::ClientInstance::channelUpdated, this,
            [this, instance](const Discord::ChannelUpdate &update) {
                channelTreeModel->updateChannel(update, instance->accountId());

                if (!update.channel.hasValue())
                    return;
                const auto &ch = update.channel.get();
                if (!ch.id.hasValue() || ch.id.get() != chatModel->getActiveChannelId())
                    return;
                if (instance != currentInstance)
                    return;

                showChannelTopic(instance, ch.id.get());

                int rateLimit = ch.rateLimitPerUser.hasValue() ? ch.rateLimitPerUser.get() : 0;
                Snowflake userId = instance->accountId();
                bool canBypass = instance->permissions()->hasChannelPermission(
                        userId, ch.id.get(), Discord::Permission::BYPASS_SLOWMODE);
                slowModeIndicator->setSlowMode(ch.id.get(), rateLimit, canBypass);
            });

    connect(instance, &Core::ClientInstance::channelDeleted, this,
            [this, instance](const Discord::ChannelDelete &event) {
                channelTreeModel->deleteChannel(event, instance->accountId());
            });

    connect(instance, &Core::ClientInstance::threadCreated, this,
            [this, instance](const Discord::Channel &thread) {
                channelTreeModel->addThread(thread, instance->accountId());
            });
    connect(instance, &Core::ClientInstance::threadUpdated, this,
            [this, instance](const Discord::Channel &thread) {
                channelTreeModel->updateThread(thread, instance->accountId());
            });
    connect(instance, &Core::ClientInstance::threadDeleted, this,
            [this, instance](Core::Snowflake threadId, Core::Snowflake, Core::Snowflake) {
                channelTreeModel->removeThread(threadId, instance->accountId());
            });
    connect(instance, &Core::ClientInstance::threadListSynced, this,
            [this, instance](Core::Snowflake guildId, const QList<Core::Snowflake> &parentIds,
                             const QList<Discord::Channel> &threads) {
                channelTreeModel->syncThreads(guildId, parentIds, threads, instance->accountId());
            });
    connect(instance, &Core::ClientInstance::threadMembershipChanged, this,
            [this, instance](Core::Snowflake threadId) {
                Core::Snowflake acc = instance->accountId();
                if (instance->isThreadJoined(threadId)) {
                    if (channelTreeModel->findChannelTreeNode(threadId, acc))
                        channelTreeModel->promoteTemporaryThread(threadId);
                    else if (auto ch = instance->getChannel(threadId))
                        channelTreeModel->addThread(*ch, acc);
                    channelTreeModel->updateReadState(threadId, acc);
                } else if (chatModel->getActiveChannelId() == threadId) {
                    if (auto ch = instance->getChannel(threadId))
                        channelTreeModel->showTemporaryThread(*ch, acc);
                } else {
                    channelTreeModel->removeThread(threadId, acc);
                }
            });

    // todo: i dont really like the refresh users logic rn
    connect(instance, &Core::ClientInstance::guildRoleCreated, this,
            [this](const Discord::GuildRoleCreate &event) {
                if (event.guildId.hasValue())
                    refreshGuildRoleData(event.guildId.get());
            });

    connect(instance, &Core::ClientInstance::guildRoleUpdated, this,
            [this](const Discord::GuildRoleUpdate &event) {
                if (event.guildId.hasValue())
                    refreshGuildRoleData(event.guildId.get());
            });

    connect(instance, &Core::ClientInstance::guildRoleDeleted, this,
            [this](const Discord::GuildRoleDelete &event) {
                if (event.guildId.hasValue())
                    refreshGuildRoleData(event.guildId.get());
            });

    connect(instance, &Core::ClientInstance::readStateChanged, this,
            [this, instance](Core::Snowflake channelId) {
                channelTreeModel->updateReadState(channelId, instance->accountId());
                refreshTabReadStates();
                forumModel->refreshPost(channelId);
            });

    connect(instance->presences(), &Core::PresenceManager::presencesChanged, this,
            [this, instance](const QList<Core::Snowflake> &userIds) {
                channelTreeModel->updatePresence(instance->accountId(), userIds);
            });

    connect(instance, &Core::ClientInstance::forumBadgeChanged, this,
            [this, instance](Core::Snowflake forumId) {
                channelTreeModel->updateForumBadge(forumId, instance->accountId());
            });

    connect(instance, &Core::ClientInstance::forumJoinedPostsChanged, this,
            [this, instance](Core::Snowflake forumId) {
                channelTreeModel->updateForumThreads(forumId, instance->accountId());
            });

    connect(instance, &Core::ClientInstance::channelLastMessageUpdated, this,
            [this, instance](Core::Snowflake channelId, Core::Snowflake messageId) {
                channelTreeModel->updateChannelLastMessageId(channelId, messageId,
                                                             instance->accountId());
                refreshTabReadStates();
            });

    connect(instance, &Core::ClientInstance::guildSettingsChanged, this,
            [this, instance](Core::Snowflake guildId) {
                channelTreeModel->updateGuildSettings(guildId, instance->accountId());
            });

    connect(instance, &Core::ClientInstance::reconnecting, this,
            [this](int attempt) {
                connectionBanner->showReconnecting(attempt);
            });

    connect(instance, &Core::ClientInstance::stateChanged, this,
            [this](Core::ConnectionState state) {
                if (state == Core::ConnectionState::Connected)
                    connectionBanner->hide();
            });

    connect(instance, &Core::ClientInstance::authenticationFailed, this,
            [this](const Core::AccountInfo &info) {
                connectionBanner->hide();
                const QString accountLabel = info.displayName.isEmpty() ? info.username
                                                                        : info.displayName;
                QWidget *parent = (accountsWindow && accountsWindow->isVisible())
                                          ? static_cast<QWidget *>(accountsWindow)
                                          : static_cast<QWidget *>(this);
                auto *box = new QMessageBox(parent);
                box->setAttribute(Qt::WA_DeleteOnClose);
                box->setIcon(QMessageBox::Critical);
                box->setWindowTitle(tr("Authentication Failed"));
                box->setText(tr("Discord rejected the token for account \"%1\".").arg(accountLabel));
                box->setInformativeText(tr("Discord's gateway rejected your token. The stored token is invalid. Check or update your token and try again."));
                box->setStandardButtons(QMessageBox::Ok);
                box->setWindowModality(Qt::WindowModal);
                box->show();
            });

    connect(instance, &Core::ClientInstance::voiceStateChanged, this,
            [this, instance](Core::Snowflake channelId, Core::Snowflake) {
                channelTree->setAccountVoiceChannel(instance->accountId(), channelId);
                channelTreeModel->setAccountVoiceChannel(instance->accountId(), channelId);
#ifndef ACHERON_NO_VOICE
                updateVoiceStatusLabel();
#endif
            });

#ifndef ACHERON_NO_VOICE
    instance->messages()->keepFewInMemory(gaming);

    connect(instance->voice(), &Core::Audio::VoiceManager::voiceStateChanged,
            this, &MainWindow::updateVoiceStatusLabel);

    connect(instance->voice(), &Core::Audio::VoiceManager::channelVoiceMemberChanged,
            this, [this, instance](Core::Snowflake channelId, Core::Snowflake userId, bool joined) {
                int count = instance->voice()->channelVoiceUserCount(channelId);
                channelTreeModel->updateVoiceCount(channelId, count, instance->accountId());
                channelTreeModel->updateVoiceParticipant(channelId, userId, joined,
                                                         instance->accountId());
            });

    connect(instance->voice(), &Core::Audio::VoiceManager::participantVoiceStateChanged,
            this, [this, instance](Core::Snowflake channelId, Core::Snowflake userId) {
                channelTreeModel->updateVoiceParticipantState(channelId, userId,
                                                              instance->accountId());
            });

    connect(instance->voice(), &Core::Audio::VoiceManager::takenOverByAnotherSession,
            this, [this, instance = QPointer<ClientInstance>(instance)](Core::Snowflake channelId, Core::Snowflake guildId) {
                auto *box = new QMessageBox(QMessageBox::Information, tr("Voice Disconnected"),
                                            tr("Your voice has been disconnected because you connected at another location."),
                                            QMessageBox::Close, this);
                box->setAttribute(Qt::WA_DeleteOnClose);
                QPushButton *reconnect = box->addButton(tr("Reconnect"), QMessageBox::AcceptRole);
                connect(reconnect, &QPushButton::clicked, box, [instance, channelId, guildId]() {
                    if (instance)
                        instance->joinVoice(guildId, channelId);
                });
                box->open();
            });
#endif

#ifdef ACHERON_HAVE_VIDEO
    const Snowflake accountId = instance->accountId();
    connect(instance->voice(), &Core::Audio::VoiceManager::voiceConnected, this,
            [this, accountId, instance = QPointer<ClientInstance>(instance)] {
                if (!instance)
                    return;
                const CallView *existing = callViews.value(accountId);
                if (existing && existing->channelId() == instance->voiceChannelId())
                    return;
                removeCallView(accountId);
                ensureCallView(instance);
            });
    connect(instance->voice(), &Core::Audio::VoiceManager::voiceDisconnected, this, [this, accountId] { removeCallView(accountId); });
    connect(instance, &QObject::destroyed, this, [this, accountId] { removeCallView(accountId); });
    if (instance->isInVoice())
        ensureCallView(instance);

    connect(instance->streamWatcher(), &Core::StreamWatcher::sessionOpened, this,
            [this, instance = QPointer<ClientInstance>(instance)] {
                if (!instance)
                    return;
                if (CallView *view = ensureCallView(instance))
                    view->reveal();
            });
#endif
}

void MainWindow::updateCallHost()
{
#ifdef ACHERON_HAVE_VIDEO
    static constexpr int MIN_HEIGHT = 120;

    bool docked = false;
    bool open = false;
    int compactHeight = 0;
    for (auto it = callViews.constBegin(); it != callViews.constEnd(); ++it) {
        const CallView *view = it.value();
        if (!view || view->isPoppedOut())
            continue;
        docked = true;
        if (view->isCompact())
            compactHeight += view->maximumHeight();
        else
            open = true;
    }
    callHost->setVisible(docked);
    callHost->setMaximumHeight(docked && !open ? compactHeight : QWIDGETSIZE_MAX);
    if (!docked)
        return;

    // a splitter neither takes room from what shrank nor gives it back to what was made small
    const QList<int> sizes = callSplitter->sizes();
    if (sizes.size() != 2)
        return;
    const int total = sizes[0] + sizes[1];
    if (!open) {
        if (sizes[0] >= MIN_HEIGHT)
            QSettings().setValue(CALL_VIEW_HEIGHT_KEY, sizes[0]);
        callSplitter->setSizes({ compactHeight, qMax(0, total - compactHeight) });
        return;
    }
    if (sizes[0] >= MIN_HEIGHT)
        return;
    if (total < MIN_HEIGHT * 2) {
        callSplitter->setSizes({ 2, 3 });
        return;
    }
    const int wanted = qBound(MIN_HEIGHT, QSettings().value(CALL_VIEW_HEIGHT_KEY, total * 2 / 5).toInt(), total - MIN_HEIGHT);
    callSplitter->setSizes({ wanted, total - wanted });
#endif
}

#ifdef ACHERON_HAVE_VIDEO
void MainWindow::removeCallView(Snowflake accountId)
{
    if (CallView *view = callViews.take(accountId)) {
        view->hide();
        view->deleteLater();
    }
    updateCallHost();
}

CallView *MainWindow::ensureCallView(Core::ClientInstance *instance)
{
    if (CallView *existing = callViews.value(instance->accountId()))
        return existing;
    if (!instance->isInVoice() || gaming)
        return nullptr;

    QPointer<Core::UserManager> users = instance->users();
    const Snowflake guildId = instance->voiceGuildId();
    auto names = [users, guildId](Snowflake userId) {
        return users ? users->getDisplayName(userId, guildId) : QString::number(quint64(userId));
    };
    auto avatars = [users, guildId](Snowflake userId) -> QUrl {
        if (!users)
            return {};
        const auto user = users->getUser(userId);
        return user ? users->getAvatarUrl(*user, guildId, CallView::AVATAR_SIZE.width()) : QUrl();
    };

    ChannelNode *channel = channelTreeModel->findChannelTreeNode(instance->voiceChannelId());
    auto *view = new CallView(instance->voice(), instance->streamWatcher(), instance->streamBroadcaster(), instance->cameraSender(), session->getImageManager(), instance->accountId(), names, avatars, channel ? channel->name : tr("Call"), callHost);
    callViews.insert(instance->accountId(), view);
    connect(view, &CallView::presenceChanged, this, &MainWindow::updateCallHost);
    const QPointer<ClientInstance> guarded(instance);
    connect(view, &CallView::leaveRequested, this, [guarded] {
        if (guarded)
            guarded->leaveVoice();
    });
    connect(view, &CallView::voiceSettingsRequested, this, &MainWindow::openVoiceSettings);
    connect(view, &CallView::profileRequested, this, [this, guarded](Snowflake userId) {
        if (guarded)
            showUserProfile(guarded, userId, guarded->voiceGuildId());
    });
    updateCallHost();
    return view;
}
#endif

std::optional<MainWindow::ParticipantRow> MainWindow::participantRowAt(const QModelIndex &proxyIndex) const
{
    ChannelNode *node = channelTreeModel->nodeFromIndex(channelFilterProxy->mapToSource(proxyIndex));
    if (!node || node->type != ChannelNode::Type::VoiceParticipant || !node->parent)
        return std::nullopt;

    ChannelNode *accountNode = channelTreeModel->getAccountNodeFor(node);
    Core::ClientInstance *instance = accountNode ? session->client(accountNode->id) : nullptr;
    if (!instance)
        return std::nullopt;

    ChannelNode *guildNode = ChannelTreeModel::findGuildNode(node);
    return ParticipantRow{ instance, node->id, node->parent->id, guildNode ? guildNode->id : Snowflake::Invalid };
}

void MainWindow::onWatchStreamRequested(const QModelIndex &proxyIndex)
{
#ifdef ACHERON_HAVE_VIDEO
    const std::optional<ParticipantRow> row = participantRowAt(proxyIndex);
    if (!row || gaming || row->userId == row->instance->accountId())
        return;

    Core::StreamWatcher *watcher = row->instance->streamWatcher();
    const Discord::StreamKey key = Discord::StreamKey::forChannel(row->guildId, row->channelId, row->userId);
    const bool joinFirst = !watcher->canWatch(key);
    watcher->watchWhenConnected(key);
    if (joinFirst)
        emit channelTree->joinVoiceChannelRequested(proxyIndex.parent());
#else
    Q_UNUSED(proxyIndex);
#endif
}

void MainWindow::onShowCallVideoRequested(const QModelIndex &proxyIndex)
{
#ifdef ACHERON_HAVE_VIDEO
    const std::optional<ParticipantRow> row = participantRowAt(proxyIndex);
    if (row && row->instance->voiceChannelId() == row->channelId) {
        if (CallView *view = ensureCallView(row->instance))
            view->reveal();
    }
#else
    Q_UNUSED(proxyIndex);
#endif
}

void MainWindow::onLiveParticipantHoverChanged(const QModelIndex &proxyIndex)
{
#ifndef ACHERON_NO_VOICE
    if (!proxyIndex.isValid() || gaming) {
        if (streamPreviewPopup)
            streamPreviewPopup->dismiss();
        return;
    }

    const std::optional<ParticipantRow> row = participantRowAt(proxyIndex);
    if (!row)
        return;
    Core::ClientInstance *instance = row->instance;
    const Snowflake channelId = row->channelId;
    const Snowflake guildId = row->guildId;

    // as the official client
    const bool mayLook = instance->voiceChannelId() == channelId || !guildId.isValid() || instance->permissions()->hasChannelPermission(instance->accountId(), channelId, Discord::Permission::CONNECT);
    if (!mayLook) {
        if (streamPreviewPopup)
            streamPreviewPopup->dismiss();
        return;
    }

    if (!streamPreviewPopup)
        streamPreviewPopup = new StreamPreviewPopup(session->getImageManager(), this);

    const QRect rowArea = channelTree->visualRect(proxyIndex);
    const QRect rowOnScreen(channelTree->viewport()->mapToGlobal(rowArea.topLeft()), rowArea.size());
    streamPreviewPopup->showFor(instance->streamPreviews(), instance->accountId(), Discord::StreamKey::forChannel(guildId, channelId, row->userId).toString(), rowOnScreen);
#else
    Q_UNUSED(proxyIndex);
#endif
}

void MainWindow::setupUi()
{
    auto *central = new QWidget(this);
    auto *layout = new QHBoxLayout(central);

    channelTree = new ChannelTreeView(this);

#ifndef ACHERON_NO_VOICE
    voiceStatusBar = new VoiceStatusBar(this);
    connect(voiceStatusBar, &VoiceStatusBar::disconnectRequested, this, [this]() {
        if (ClientInstance *instance = instanceInVoice())
            instance->leaveVoice();
    });
    connect(voiceStatusBar, &VoiceStatusBar::callRevealRequested, this, &MainWindow::revealCall);
    connect(voiceStatusBar, &VoiceStatusBar::voiceSettingsRequested, this, &MainWindow::openVoiceSettings);
#endif

    serverRail = new ServerRailView(this);
    serverRail->setModel(serverRailModel);
    serverRail->setItemDelegate(new ServerRailDelegate(serverRail));
    serverRail->setFixedWidth(ServerRailDelegate::RailWidth);
    serverRail->hide();
    connect(serverRail, &ServerRailView::accountHomeClicked, this, &MainWindow::onRailAccountHomeClicked);
    connect(serverRail, &ServerRailView::guildClicked, this, &MainWindow::onRailGuildClicked);
    connect(serverRail, &ServerRailView::folderToggleClicked, this,
            [this](Snowflake accountId, Snowflake folderId) {
                serverRailModel->toggleFolder(accountId, folderId);
            });
    connect(serverRail, &ServerRailView::markAsReadRequested, this,
            [this](Snowflake accountId, Snowflake id, bool isFolder) {
                markIndexAsRead(accountId, isFolder ? channelTreeModel->folderIndex(accountId, id)
                                                    : channelTreeModel->serverIndex(accountId, id));
            });

    connect(serverRail, &ServerRailView::leaveGuildRequested, this, &MainWindow::confirmAndLeaveGuild);
    serverRail->setGuildSettingsProvider(std::bind_front(&MainWindow::guildSettingsSections, this));
    connect(serverRail, &ServerRailView::guildSettingsRequested, this, &MainWindow::openGuildSettings);

    guildHeaderLabel = new QLabel(this);
    guildHeaderLabel->setContentsMargins(12, 8, 12, 8);
    {
        QFont headerFont = guildHeaderLabel->font();
        headerFont.setBold(true);
        guildHeaderLabel->setFont(headerFont);
    }
    guildHeaderLabel->hide();

    auto *rightSideWidget = new QWidget(central);
    auto *rightLayout = new QVBoxLayout(rightSideWidget);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(0);

    connectionBanner = new ConnectionBanner(rightSideWidget);
    tabBar = new TabBar(session->getImageManager(), rightSideWidget);

    threadBrowserButton = new QToolButton(rightSideWidget);
    threadBrowserButton->setText(tr("Threads"));
    threadBrowserButton->setIcon(Core::Theme::Icons::icon(Core::Theme::Icons::Name::Spool, Core::Theme::Token::PrimaryText));
    threadBrowserButton->setIconSize(QSize(16, 16));
    threadBrowserButton->setToolTip(tr("Browse threads"));
    threadBrowserButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    threadBrowserButton->setAutoRaise(true);
    threadBrowserButton->setCursor(Qt::PointingHandCursor);
    connect(threadBrowserButton, &QToolButton::clicked, this, &MainWindow::openThreadBrowser);

    pinsButton = new QToolButton(rightSideWidget);
    pinsButton->setText(tr("Pins"));
    pinsButton->setIcon(Core::Theme::Icons::icon(Core::Theme::Icons::Name::Pin, Core::Theme::Token::PrimaryText));
    pinsButton->setIconSize(QSize(16, 16));
    pinsButton->setToolTip(tr("Pinned messages"));
    pinsButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    pinsButton->setAutoRaise(true);
    pinsButton->setCursor(Qt::PointingHandCursor);
    connect(pinsButton, &QToolButton::clicked, this, &MainWindow::openPinnedMessages);
    pinsUnreadDot = new UnreadDot(pinsButton);
    pinsUnreadDot->move(14, 2);
    pinsUnreadDot->hide();

    channelToolbar = new QWidget(rightSideWidget);
    channelToolbar->setObjectName("channelToolbar");
    channelToolbar->setAttribute(Qt::WA_StyledBackground, true);
    auto *channelToolbarLayout = new QHBoxLayout(channelToolbar);
    channelToolbarLayout->setContentsMargins(8, 3, 8, 3);
    channelToolbarLayout->setSpacing(4);
    channelTopicLine = new ChannelTopicLine(session->getImageManager(), channelToolbar);
    connect(channelTopicLine, &ChannelTopicLine::clicked, this, &MainWindow::openChannelTopicPopup);
    channelToolbarLayout->addWidget(channelTopicLine, 1);
    channelToolbarLayout->addWidget(threadBrowserButton, 0);
    channelToolbarLayout->addWidget(pinsButton, 0);
    channelToolbar->setStyleSheet(
            "#channelToolbar { border-bottom: 1px solid rgba(128, 128, 128, 0.25); }");
    channelToolbar->hide();

    chatView = new ChatView(rightSideWidget);
    chatView->setShowAllTimestamps(QSettings().value("chat/show_all_timestamps", false).toBool());
    chatView->setFont(Core::Theme::Manager::instance().font(Core::Theme::FontRole::Message));
    messageInput = new MessageInput(rightSideWidget);
    memberSearch = new MemberSearch(this);
    auto autocompleteProvider = [this](QChar trigger, const QString &query) -> QList<Core::EmojiMatch> {
        if (!currentInstance)
            return {};
        Snowflake channelId = chatModel->getActiveChannelId();
        if (!channelId.isValid())
            return {};
        if (trigger == '#')
            return MentionSuggestions::forChannel(currentInstance, channelId, query);
        if (trigger == '@')
            return MentionSuggestions::forMention(currentInstance, channelId, query, chatModel->messagesOldestFirst(), *memberSearch);
        return currentInstance->emojis()->search(query, channelId);
    };
    messageInput->emojiAutocomplete()->setProvider(autocompleteProvider);
    chatView->inlineEditAutocomplete()->setProvider(autocompleteProvider);
    typingIndicator = new TypingIndicator(rightSideWidget);
    slowModeIndicator = new SlowModeIndicator(rightSideWidget);

    auto *statusRow = new QWidget(rightSideWidget);
    auto *statusRowLayout = new QHBoxLayout(statusRow);
    statusRowLayout->setContentsMargins(0, 0, 0, 0);
    statusRowLayout->setSpacing(0);
    statusRowLayout->addWidget(typingIndicator, 1);
    statusRowLayout->addWidget(slowModeIndicator, 0);
    statusRow->setFixedHeight(typingIndicator->minimumHeight());

    connect(slowModeIndicator, &SlowModeIndicator::cooldownChanged, this,
            [this](bool onCooldown) {
                if (!currentInstance)
                    return;
                Snowflake channelId = chatModel->getActiveChannelId();
                if (!channelId.isValid())
                    return;
                messageInput->setSendBlocked(onCooldown);
                if (!onCooldown) {
                    QModelIndex current = channelTree->currentIndex();
                    if (current.isValid()) {
                        auto *node = channelTreeModel->nodeFromIndex(
                                channelFilterProxy->mapToSource(current));
                        if (node)
                            messageInput->setPlaceholder("Message #" + node->name);
                    }
                }
            });

    threadHeader = new QWidget(rightSideWidget);
    auto *threadHeaderLayout = new QHBoxLayout(threadHeader);
    threadHeaderLayout->setContentsMargins(8, 4, 8, 4);
    popOutButton = new QPushButton(tr("Open as channel"), threadHeader);
    closeThreadButton = new QPushButton(tr("Close"), threadHeader);
    threadHeaderLayout->addStretch(1);
    threadHeaderLayout->addWidget(popOutButton, 0);
    threadHeaderLayout->addWidget(closeThreadButton, 0);
    threadHeader->setVisible(false);

    connect(popOutButton, &QPushButton::clicked, this, [this]() {
        setViewMode(viewMode == ViewMode::ThreadPopout ? ViewMode::ForumSplit
                                                       : ViewMode::ThreadPopout);
    });
    connect(closeThreadButton, &QPushButton::clicked, this,
            [this]() { setViewMode(ViewMode::ForumBrowse); });

    threadPane = new QWidget(rightSideWidget);
    auto *threadPaneLayout = new QVBoxLayout(threadPane);
    threadPaneLayout->setContentsMargins(0, 0, 0, 0);
    threadPaneLayout->setSpacing(0);
    threadPaneLayout->addWidget(threadHeader, 0);
    threadPaneLayout->addWidget(chatView, 1);
    threadPaneLayout->addWidget(statusRow, 0);
    threadPaneLayout->addWidget(messageInput, 0);

    forumModel = new ForumPostModel(session->getImageManager(), this);
    forumModel->setDisplayNameResolver([this](const Discord::User &author, Snowflake guildId) -> QString {
        if (!currentInstance)
            return QString();
        return currentInstance->users()->getAuthorDisplayName(author, guildId);
    });
    forumModel->setRoleColorResolver([this](Snowflake userId, Snowflake guildId) { return resolveRoleColor(userId, guildId); });
    forumModel->setMarkdownRenderer([this](const QString &text, const Core::Markdown::ParseState &surface, Core::Markdown::HtmlLayout layout) { return renderMarkdown(text, surface, layout); });
    forumBrowser = new ForumBrowser(rightSideWidget);
    forumBrowser->setModel(forumModel);
    forumBrowser->setVisible(false);

    connect(forumBrowser, &ForumBrowser::postActivated, this, &MainWindow::openForumPost);
    connect(forumBrowser, &ForumBrowser::newPostRequested, this, &MainWindow::onNewPostRequested);
    connect(forumBrowser, &ForumBrowser::sortModeChanged, this, [this](int mode) {
        if (currentInstance && currentForumId.isValid())
            currentInstance->forums()->setSortMode(currentForumId, static_cast<Core::ForumSortMode>(mode));
    });

    centerSplitter = new QSplitter(Qt::Horizontal, rightSideWidget);
    centerSplitter->addWidget(forumBrowser);
    centerSplitter->addWidget(threadPane);
    centerSplitter->setStretchFactor(0, 1);
    centerSplitter->setStretchFactor(1, 1);
    centerSplitter->setSizes({ 350, 550 });

    rightLayout->addWidget(connectionBanner, 0);
    rightLayout->addWidget(tabBar, 0);
    rightLayout->addWidget(channelToolbar, 0);
    callHost = new QWidget(rightSideWidget);
    auto *callLayout = new QVBoxLayout(callHost);
    callLayout->setContentsMargins(0, 0, 0, 0);
    callLayout->setSpacing(0);
    callHost->hide();

    callSplitter = new QSplitter(Qt::Vertical, rightSideWidget);
    callSplitter->addWidget(callHost);
    callSplitter->addWidget(centerSplitter);
    callSplitter->setChildrenCollapsible(false);
    callSplitter->setStretchFactor(0, 0);
    callSplitter->setStretchFactor(1, 1);
    connect(callSplitter, &QSplitter::splitterMoved, this, [this] {
        const QList<int> sizes = callSplitter->sizes();
        if (callHost->isVisible() && callHost->maximumHeight() == QWIDGETSIZE_MAX && !sizes.isEmpty())
            QSettings().setValue(CALL_VIEW_HEIGHT_KEY, sizes[0]);
    });

    rightLayout->addWidget(callSplitter, 1);

    memberListView = new MemberListView(central);
    memberListView->setModel(memberListModel);
    memberListView->setItemDelegate(new MemberListDelegate(memberListView));

    connect(&Core::Theme::Manager::instance(), &Core::Theme::Manager::themeChanged, this, [this]() {
        chatModel->invalidateDocCache();
        chatView->viewport()->update();
        channelTree->viewport()->update();
        memberListView->viewport()->update();
        refreshChannelTopic();
    });

    connect(&Core::Theme::Manager::instance(), &Core::Theme::Manager::metricsChanged, this, [this]() {
        chatView->setFont(Core::Theme::Manager::instance().font(Core::Theme::FontRole::Message));
        chatModel->invalidateLayout();
        chatView->doItemsLayout();
        channelTree->viewport()->update();
        memberListView->viewport()->update();
        refreshChannelTopic();
    });

    connect(memberListView, &QWidget::customContextMenuRequested, this,
            [this](const QPoint &pos) {
                QModelIndex idx = memberListView->indexAt(pos);
                if (!idx.isValid())
                    return;
                if (idx.data(MemberListModel::ItemTypeRole).toInt() != static_cast<int>(Core::MemberListItem::Type::Member))
                    return;
                Snowflake userId = idx.data(MemberListModel::UserIdRole).toULongLong();
                Snowflake guildId = currentInstance
                                            ? currentInstance->memberList()->currentGuildId()
                                            : Snowflake::Invalid;
                showUserContextMenu(currentInstance, userId, guildId,
                                    memberListView->viewport()->mapToGlobal(pos));
            });

    leftSideWidget = buildLeftSide();

    mainSplitter = new QSplitter(this);
    mainSplitter->addWidget(leftSideWidget);
    mainSplitter->addWidget(rightSideWidget);
    mainSplitter->addWidget(memberListView);

    mainSplitter->setCollapsible(LeftPaneIndex, true);
    mainSplitter->setCollapsible(MemberPaneIndex, true);
    mainSplitter->setStretchFactor(0, 0);
    mainSplitter->setStretchFactor(1, 1);
    mainSplitter->setStretchFactor(2, 0);
    memberListView->setMinimumWidth(140);
    memberListView->setMaximumWidth(400);
    connect(mainSplitter, &QSplitter::splitterMoved, this, &MainWindow::onSplitterMoved);

    memberListView->hide();

    channelTree->setModel(channelFilterProxy);
    channelTree->setMentionJumpEnabled(channelListMode == ChannelListMode::Tree);
    channelTree->setHeaderHidden(true);
    channelTree->setIndentation(0);
    channelDelegate = new ChannelDelegate(channelFilterProxy, channelTree);
    channelTree->setItemDelegate(channelDelegate);
    applyChannelIndent();
    channelTree->setIconSize(QSize(24, 24));
    channelTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    channelTree->setFrameShape(QFrame::NoFrame);
    channelTree->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    channelTree->setExpandsOnDoubleClick(false);

    connect(channelTree, &ChannelTreeView::markAsReadRequested, this,
            [this](const QModelIndex &proxyIndex) {
                QModelIndex sourceIndex = channelFilterProxy->mapToSource(proxyIndex);
                auto *node = channelTreeModel->nodeFromIndex(sourceIndex);
                if (!node)
                    return;

                ChannelNode *accountNode = channelTreeModel->getAccountNodeFor(node);
                if (!accountNode)
                    return;

                markIndexAsRead(accountNode->id, sourceIndex);
            });

    chatView->videoController()->setUrlRefresher(
            [this](const QUrl &stale, std::function<void(const QUrl &)> done) {
                if (!currentInstance) {
                    done(QUrl());
                    return;
                }
                currentInstance->discord()->refreshAttachmentUrls(
                        { stale }, [stale, done](const Core::Result<QHash<QUrl, QUrl>> &result) {
                            done(result.success() ? result.value->value(stale) : QUrl());
                        });
            });

    chatView->setModel(chatModel);
    chatView->setImageManager(session->getImageManager());
    Core::AnimatedImageCache *animatedImages = session->getAnimatedImageCache();
    animatedImages->setCacheLimitMiB(QSettings().value("chat/animation_cache_mb", Core::AnimatedImageCache::CacheLimit.fallback).toInt());
    animatedImages->setAnimationLimitMiB(QSettings().value("chat/animation_max_mb", Core::AnimatedImageCache::AnimationLimit.fallback).toInt());
    chatView->frameAnimator()->setCache(animatedImages);
    chatView->frameAnimator()->setEmojiEnabled(QSettings().value("chat/animate_emoji", true).toBool());
    chatView->frameAnimator()->setStickersEnabled(QSettings().value("chat/animate_stickers", true).toBool());
    applyGifSettings(chatView->gifPlayback());
    chatView->setItemDelegate(new ChatDelegate(session->getImageManager(), chatView));
    chatView->setIconSize(QSize(24, 24));
    chatView->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    chatView->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    chatView->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    chatView->setUniformItemSizes(false);
    chatView->setWordWrap(true);
    chatView->setResizeMode(QListView::Adjust);

    connect(messageInput, &MessageInput::sendMessage, this, &MainWindow::sendFromChatInput);

    connect(messageInput, &MessageInput::editLastMessageRequested, chatView, &ChatView::editLastOwnMessage);
    connect(chatView, &ChatView::inlineEditFinished, messageInput, qOverload<>(&QWidget::setFocus));

    connect(chatView, &ChatView::historyRequested, this, [this]() {
        Snowflake oldestId = chatModel->getOldestMessageId();

        if (currentInstance && oldestId.isValid())
            currentInstance->messages()->requestLoadHistory(chatModel->getActiveChannelId(),
                                                            oldestId);
    });

    connect(chatView, &ChatView::futureRequested, this, [this]() {
        Snowflake newestId = chatModel->getNewestMessageId();

        if (currentInstance && newestId.isValid())
            currentInstance->messages()->requestLoadFuture(chatModel->getActiveChannelId(), newestId);
    });

    connect(chatView, &ChatView::jumpRequested, this, [this](Snowflake messageId) {
        if (currentInstance)
            currentInstance->messages()->requestLoadAround(chatModel->getActiveChannelId(), messageId);
    });

    connect(chatView, &ChatView::presentRequested, this, [this]() {
        if (currentInstance)
            currentInstance->messages()->requestLoadChannel(chatModel->getActiveChannelId());
    });

    connect(chatView, &ChatView::filesDropped, this, [this](const QList<QUrl> &urls) {
        messageInput->queueAttachments(urls);
    });

    connect(chatView, &ChatView::cancelUploadRequested, this,
            [this](Snowflake channelId, Snowflake messageId) {
                if (currentInstance)
                    currentInstance->messages()->cancelSend(channelId, QString::number(messageId));
            });

    connect(chatView, &ChatView::removeEmbedsRequested, this,
            [this](Snowflake channelId, Snowflake messageId, qint64 currentFlags) {
                if (!currentInstance)
                    return;

                if (QApplication::keyboardModifiers() & Qt::ShiftModifier) {
                    currentInstance->discord()->suppressEmbeds(channelId, messageId, currentFlags);
                    return;
                }

                ConfirmPopup dialog(tr("Remove Embeds"),
                                    tr("Are you sure you want to remove all embeds on this message? They'll be removed for everyone."),
                                    tr("Remove All Embeds"), this);
                if (dialog.exec() == QDialog::Accepted && currentInstance)
                    currentInstance->discord()->suppressEmbeds(channelId, messageId, currentFlags);
            });

    connect(chatView, &ChatView::deleteMessageRequested, this,
            [this](Snowflake channelId, Snowflake messageId) {
                if (!currentInstance)
                    return;

                if (QApplication::keyboardModifiers() & Qt::ShiftModifier) {
                    currentInstance->discord()->deleteMessage(channelId, messageId);
                    return;
                }

                ConfirmPopup dialog(tr("Delete Message"),
                                    tr("Are you sure you want to delete this message?"),
                                    tr("Delete"), this);
                if (dialog.exec() == QDialog::Accepted)
                    currentInstance->discord()->deleteMessage(channelId, messageId);
            });

    connect(chatView, &ChatView::pinMessageRequested, this,
            [this](Snowflake channelId, Snowflake messageId) {
                if (!currentInstance)
                    return;
                QString channelName;
                if (!isPrivateChannel(currentInstance, channelId))
                    if (const auto channel = currentInstance->getChannel(channelId))
                        channelName = channel->name.valueOr(QString());
                PinnedMessagesPopup::confirmPin(this, currentInstance->messages()->pins(), channelId, messageId, channelName);
            });

    connect(chatView, &ChatView::unpinMessageRequested, this,
            [this](Snowflake channelId, Snowflake messageId) {
                if (currentInstance)
                    PinnedMessagesPopup::confirmUnpin(this, currentInstance->messages()->pins(), channelId, messageId);
            });

    connect(chatView, &ChatView::editMessageRequested, this,
            [this](Snowflake channelId, Snowflake messageId, const QString &content) {
                if (!currentInstance)
                    return;
                const int row = chatModel->rowForMessage(messageId);
                const bool unpingedReply = row >= 0 && isUnpingedReply(chatModel->messagesOldestFirst()[row]);
                currentInstance->discord()->editMessage(channelId, messageId, content, unpingedReply);
            });

    connect(chatView, &ChatView::replyToMessageRequested, this,
            [this](Snowflake, Snowflake messageId) {
                const int row = chatModel->rowForMessage(messageId);
                const QModelIndex idx = row >= 0 ? chatModel->index(row, 0) : QModelIndex();
                const bool ownMessage = idx.isValid() && currentInstance && idx.data(ChatModel::UserIdRole).toULongLong() == currentInstance->accountId();
                // like the official client: a reply to your own message or started with Shift held doesn't ping, and DMs have no toggle
                const bool mentionAuthor = !ownMessage && !QGuiApplication::keyboardModifiers().testFlag(Qt::ShiftModifier);
                const bool showMentionToggle = !ownMessage && chatModel->getActiveGuildId().isValid();
                if (!idx.isValid()) {
                    messageInput->setReplyTarget(messageId, tr("Unknown"), QString(), mentionAuthor, showMentionToggle);
                    return;
                }
                messageInput->setReplyTarget(messageId, idx.data(ChatModel::UsernameRole).toString(), idx.data(ChatModel::ContentRole).toString(), mentionAuthor, showMentionToggle);
            });

    connect(chatView, &ChatView::reactionPickerRequested, this, &MainWindow::openReactionPicker);
    connect(messageInput, &MessageInput::emojiPickerRequested, this, [this](const QRect &globalAnchor) { openChatPicker(ExpressionPicker::Tab::Emoji, globalAnchor); });
    connect(messageInput, &MessageInput::gifPickerRequested, this, [this](const QRect &globalAnchor) { openChatPicker(ExpressionPicker::Tab::Gifs, globalAnchor); });

    connect(chatView, &ChatView::reactionToggleRequested, this,
            [this](Snowflake channelId, Snowflake messageId, const Discord::Emoji &emoji, bool currentlyReacted, bool isBurst, Discord::Client::ReactionLocation location) {
                if (!currentInstance)
                    return;
                if (currentlyReacted)
                    currentInstance->messages()->removeReaction(channelId, messageId, emoji, isBurst, location);
                else
                    currentInstance->messages()->addReaction(channelId, messageId, emoji, isBurst, location);
            });

    connect(chatView, &ChatView::reactorsRequested, this, &MainWindow::openReactors);
    chatView->setReactionTooltip([this](const Core::ReactionRef &reaction, int reactionCount) {
        return currentInstance ? reactionTooltip(currentInstance, chatModel->getActiveChannelId(), chatModel->getActiveGuildId(), reaction, reactionCount) : QString();
    });

    connect(chatView, &ChatView::userContextMenuRequested, this,
            [this](Snowflake userId, QPoint globalPos) {
                showUserContextMenu(currentInstance, userId, cachedGuildId, globalPos);
            });

    connect(chatView, &ChatView::channelMentionClicked, this, &MainWindow::navigateToChannel);
    connect(chatView, &ChatView::userMentionClicked, this, [this](Snowflake userId) {
        if (currentInstance)
            showUserProfile(currentInstance, userId, chatModel->getActiveGuildId());
    });
    chatView->setMentionNameResolver([this](MentionKind kind, Snowflake id) -> QString {
        if (!currentInstance)
            return {};
        const Snowflake guildId = chatModel->getActiveGuildId();
        if (kind == MentionKind::Channel) {
            auto channel = currentInstance->getChannel(id);
            return channel && channel->name.hasValue() ? QLatin1Char('#') + channel->name.get() : QString();
        }
        if (kind == MentionKind::Role) {
            for (const auto &role : currentInstance->getRolesForGuild(guildId))
                if (role.id.get() == id)
                    return QLatin1Char('@') + role.name.get();
            return {};
        }
        if (!currentInstance->users()->getUser(id))
            return {};
        return QLatin1Char('@') + currentInstance->users()->getDisplayName(id, guildId);
    });
    connect(chatView, &ChatView::messageLinkClicked, this, &MainWindow::jumpToMessageLink);
    connect(chatView, &ChatView::pinsLinkClicked, this, &MainWindow::openPinnedMessagesOf);
    connect(chatView, &ChatView::atBottomChanged, this, [this](bool atBottom) {
        if (currentInstance)
            currentInstance->readState()->setActiveChannelAtBottom(atBottom);
    });

    connect(channelTree->selectionModel(), &QItemSelectionModel::currentChanged, this,
            &MainWindow::onChannelSelectionChanged);

    connect(tabBar, &TabBar::tabChanged, this, &MainWindow::switchToTabEntry);

    connect(channelTree, &ChannelTreeView::voiceParticipantContextMenuRequested, this,
            [this](const QModelIndex &proxyIndex, QPoint globalPos) {
                QModelIndex sourceIndex = channelFilterProxy->mapToSource(proxyIndex);
                auto *node = channelTreeModel->nodeFromIndex(sourceIndex);
                if (!node || node->type != ChannelNode::Type::VoiceParticipant)
                    return;

                ChannelNode *accountNode = channelTreeModel->getAccountNodeFor(node);
                if (!accountNode)
                    return;

                ChannelNode *guildNode = ChannelTreeModel::findGuildNode(node);
                Snowflake guildId = guildNode ? guildNode->id : Snowflake::Invalid;

                ClientInstance *instance = session->client(accountNode->id);
                std::function<void(QMenu &)> leadingEntries;
#ifndef ACHERON_NO_VOICE
                const Snowflake userId = node->id;
                const bool other = instance && node->parent && userId != instance->accountId();
                const bool inOwnCall = other && instance->voiceChannelId() == node->parent->id;
                const QPointer<Core::Audio::VoiceManager> voice = inOwnCall ? instance->voice() : nullptr;
                const QString name = voice ? instance->users()->getDisplayName(userId, guildId) : QString();
#ifdef ACHERON_HAVE_VIDEO
                const bool live = other && proxyIndex.data(ChannelTreeModel::IsVoiceLiveRole).toBool();
                const QPointer<Core::CallVideo> video = inOwnCall ? instance->voice()->video() : nullptr;
                const bool camera = video && video->senders().contains(userId);
                const QString streamKey = live ? Discord::StreamKey::forChannel(guildId, node->parent->id, userId).toString() : QString();
                const QPersistentModelIndex row(proxyIndex);
                const QPointer<Core::StreamWatcher> watcher = live ? instance->streamWatcher() : nullptr;
#else
                const bool live = false;
                const bool camera = false;
#endif
                if (voice || live || camera) {
                    leadingEntries = [=, this](QMenu &menu) {
#ifdef ACHERON_HAVE_VIDEO
                        if (live && watcher) {
                            addStreamActions(&menu, watcher, streamKey, [this, row] {
                                if (row.isValid())
                                    onWatchStreamRequested(row);
                            });
                        }
                        if (camera && video)
                            addDisableVideoAction(&menu, video, userId);
#endif
                        if (voice)
                            VoiceActions::addUserActions(&menu, voice, userId, name);
                        menu.addSeparator();
                    };
                }
#endif
                showUserContextMenu(instance, node->id, guildId, globalPos, leadingEntries);
            });

    connect(channelTree, &ChannelTreeView::liveParticipantHoverChanged, this, &MainWindow::onLiveParticipantHoverChanged);
    connect(channelTree, &ChannelTreeView::watchStreamRequested, this, &MainWindow::onWatchStreamRequested);
    connect(channelTree, &ChannelTreeView::showCallVideoRequested, this, &MainWindow::onShowCallVideoRequested);

    connect(channelTree, &ChannelTreeView::openInNewTabRequested, this,
            [this](const QModelIndex &proxyIndex) {
                QModelIndex sourceIndex = channelFilterProxy->mapToSource(proxyIndex);
                auto *node = channelTreeModel->nodeFromIndex(sourceIndex);
                if (!node)
                    return;

                ChannelNode *accountNode = channelTreeModel->getAccountNodeFor(node);
                if (!accountNode)
                    return;

                tabBar->openNewTab(makeTabEntry(node, accountNode));
            });

    auto threadMembership = [this](const QModelIndex &proxyIndex, bool join) {
        QModelIndex sourceIndex = channelFilterProxy->mapToSource(proxyIndex);
        auto *node = channelTreeModel->nodeFromIndex(sourceIndex);
        if (!node || node->type != ChannelNode::Type::Thread)
            return;
        ChannelNode *accountNode = channelTreeModel->getAccountNodeFor(node);
        if (!accountNode)
            return;
        auto *instance = session->client(accountNode->id);
        if (!instance)
            return;
        if (join)
            instance->discord()->joinThread(node->id);
        else
            instance->discord()->leaveThread(node->id);
    };
    connect(channelTree, &ChannelTreeView::joinThreadRequested, this, [threadMembership](const QModelIndex &proxyIndex) { threadMembership(proxyIndex, true); });
    connect(channelTree, &ChannelTreeView::leaveThreadRequested, this, [threadMembership](const QModelIndex &proxyIndex) { threadMembership(proxyIndex, false); });

    connect(channelTree, &ChannelTreeView::leaveGuildRequested, this, &MainWindow::confirmAndLeaveGuild);
    channelTree->setGuildSettingsProvider(std::bind_front(&MainWindow::guildSettingsSections, this));
    connect(channelTree, &ChannelTreeView::guildSettingsRequested, this, &MainWindow::openGuildSettings);

#ifndef ACHERON_NO_VOICE
    connect(channelTree, &ChannelTreeView::joinVoiceChannelRequested, this,
            [this](const QModelIndex &proxyIndex) {
                QModelIndex sourceIndex = channelFilterProxy->mapToSource(proxyIndex);
                auto *node = channelTreeModel->nodeFromIndex(sourceIndex);
                if (!node)
                    return;

                bool isDM = (node->type == ChannelNode::Type::DMChannel);
                bool isVoice = (node->type == ChannelNode::Type::VoiceChannel);
                if (!isDM && !isVoice)
                    return;

                ChannelNode *accountNode = channelTreeModel->getAccountNodeFor(node);
                if (!accountNode)
                    return;

                ClientInstance *instance = session->client(accountNode->id);
                if (!instance)
                    return;

                if (!instance->discord()->getProxy().canRelayUdp()) {
                    QMessageBox::warning(this,
                                         tr("Voice unavailable"),
                                         tr("This account uses an HTTP proxy, which cannot carry "
                                            "voice traffic.<br>Switch it to a SOCKS5 proxy to use voice."));
                    return;
                }

                if (isDM) {
                    qCInfo(LogVoice) << "Joining DM call" << node->name << node->id;
                    instance->joinVoice(Snowflake::Invalid, node->id);
                } else {
                    ChannelNode *guildNode = ChannelTreeModel::findGuildNode(node);
                    if (!guildNode)
                        return;

                    qCInfo(LogVoice) << "Joining voice channel" << node->name << node->id
                                     << "in guild" << guildNode->id;
                    instance->joinVoice(guildNode->id, node->id);
                }
            });

    connect(channelTree, &ChannelTreeView::disconnectVoiceRequested, this,
            [this](const QModelIndex &proxyIndex) {
                QModelIndex sourceIndex = channelFilterProxy->mapToSource(proxyIndex);
                auto *node = channelTreeModel->nodeFromIndex(sourceIndex);
                if (!node)
                    return;

                ChannelNode *accountNode = channelTreeModel->getAccountNodeFor(node);
                if (!accountNode)
                    return;

                ClientInstance *instance = session->client(accountNode->id);
                if (!instance || !instance->isInVoice())
                    return;

                qCInfo(LogVoice) << "Disconnecting from voice";
                instance->leaveVoice();
            });
#endif

    layout->addWidget(mainSplitter);
    layout->setContentsMargins(0, 0, 4, 0);
    setCentralWidget(central);
}

QWidget *MainWindow::buildLeftSide()
{
    auto *container = new QWidget;

    if (channelListMode == ChannelListMode::Classic) {
        auto *h = new QHBoxLayout(container);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(0);

        serverRail->show();
        h->addWidget(serverRail, 0);

        auto *secondary = new QWidget(container);
        auto *v = new QVBoxLayout(secondary);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(0);
        v->addWidget(guildHeaderLabel, 0);
        guildHeaderLabel->setVisible(!guildHeaderLabel->text().isEmpty());
        channelTree->show();
        v->addWidget(channelTree, 1);
#ifndef ACHERON_NO_VOICE
        if (voiceStatusBar)
            v->addWidget(voiceStatusBar, 0);
#endif
        h->addWidget(secondary, 1);
    } else {
        auto *v = new QVBoxLayout(container);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(0);
        channelTree->show();
        v->addWidget(channelTree, 1);
#ifndef ACHERON_NO_VOICE
        if (voiceStatusBar)
            v->addWidget(voiceStatusBar, 0);
#endif
    }

    container->setMinimumWidth(200);
    return container;
}

void MainWindow::applyChannelIndent()
{
    channelDelegate->setIndentScopes(channelListMode == ChannelListMode::Tree ? ChannelIndent::activeScopes() : ChannelIndent::Scopes());
    channelTree->viewport()->update();
}

void MainWindow::setChannelListMode(ChannelListMode mode)
{
    if (channelListMode == mode)
        return;
    channelListMode = mode;
    QSettings().setValue("ui/channelListMode", mode == ChannelListMode::Classic ? "classic" : "tree");
    channelTree->setMentionJumpEnabled(mode == ChannelListMode::Tree);
    applyChannelIndent();

    QList<int> splitterSizes = mainSplitter ? mainSplitter->sizes() : QList<int>();
#ifndef ACHERON_NO_VOICE
    bool voiceVisible = voiceStatusBar && voiceStatusBar->isVisible();
#endif

    channelTree->setParent(this);
    channelTree->hide();
    serverRail->setParent(this);
    serverRail->hide();
    guildHeaderLabel->setParent(this);
    guildHeaderLabel->hide();
#ifndef ACHERON_NO_VOICE
    if (voiceStatusBar) {
        voiceStatusBar->setParent(this);
        voiceStatusBar->hide();
    }
#endif

    QWidget *newLeft = buildLeftSide();
    QWidget *old = mainSplitter->replaceWidget(0, newLeft);
    leftSideWidget = newLeft;
    if (old)
        old->deleteLater();

    mainSplitter->setCollapsible(LeftPaneIndex, true);
    mainSplitter->setStretchFactor(0, 0);
    if (splitterSizes.size() == mainSplitter->count()) {
        const int delta = (mode == ChannelListMode::Classic) ? ServerRailDelegate::RailWidth : -ServerRailDelegate::RailWidth;
        if (channelListHidden) {
            if (channelListRestoreWidth > 0)
                channelListRestoreWidth = qMax(0, channelListRestoreWidth + delta);
        } else {
            splitterSizes[0] = qMax(0, splitterSizes[0] + delta);
            if (splitterSizes.size() > 1)
                splitterSizes[1] = qMax(0, splitterSizes[1] - delta);
        }
        mainSplitter->setSizes(splitterSizes);
    }

#ifndef ACHERON_NO_VOICE
    if (voiceStatusBar)
        voiceStatusBar->setVisible(voiceVisible);
#endif

    if (mode == ChannelListMode::Tree) {
        channelTree->setRootIndex({});
        channelTree->performDefaultExpansion();
        applyTreeState();
    } else {
        serverRailModel->rebuild();
        railHasSelection = false;
        selectInitialRailItem();
    }
}

void MainWindow::onRailGuildSelected(Snowflake accountId, Snowflake guildId)
{
    QModelIndex src = channelTreeModel->serverIndex(accountId, guildId);
    if (!src.isValid())
        return;
    QModelIndex proxy = channelFilterProxy->mapFromSource(src);
    if (!proxy.isValid())
        return;

    channelTree->setRootIndex(proxy);
    channelTree->performDefaultExpansion();

    serverRailModel->setSelected(ServerRailModel::Kind::Server, accountId, guildId);
    QString guildName = src.data(Qt::DisplayRole).toString();
    guildHeaderLabel->setText(guildName);
    guildHeaderLabel->setVisible(!guildName.isEmpty());
    railHasSelection = true;
    railSelectedIsHome = false;
    railSelectedAccountId = accountId;
    railSelectedGuildId = guildId;

    QSettings s;
    s.setValue("ui/rail/lastAccountId", static_cast<qulonglong>(accountId));
    s.setValue("ui/rail/lastGuildId", static_cast<qulonglong>(guildId));
    s.setValue("ui/rail/lastIsHome", false);
}

void MainWindow::onRailAccountHomeSelected(Snowflake accountId)
{
    QModelIndex src = channelTreeModel->dmHeaderIndex(accountId);
    if (!src.isValid())
        return;
    QModelIndex proxy = channelFilterProxy->mapFromSource(src);
    if (!proxy.isValid())
        return;

    channelTree->setRootIndex(proxy);

    serverRailModel->setSelected(ServerRailModel::Kind::AccountHome, accountId, accountId);
    guildHeaderLabel->setText(tr("Direct Messages"));
    guildHeaderLabel->show();
    railHasSelection = true;
    railSelectedIsHome = true;
    railSelectedAccountId = accountId;
    railSelectedGuildId = Snowflake();

    QSettings s;
    s.setValue("ui/rail/lastAccountId", static_cast<qulonglong>(accountId));
    s.setValue("ui/rail/lastIsHome", true);
}

void MainWindow::onRailAccountHomeClicked(Snowflake accountId)
{
    onRailAccountHomeSelected(accountId);
    if (gaming)
        return;

    auto it = lastViewedChannel.constFind(guildChannelKey(accountId, Snowflake::Invalid));
    if (it == lastViewedChannel.cend())
        return;

    ChannelNode *node = channelTreeModel->findChannelTreeNode(it.value(), accountId);
    if (!node || node->type != ChannelNode::Type::DMChannel)
        return;

    channelFilterProxy->setSelectedChannel(node->id, accountId);
    QModelIndex proxy = channelFilterProxy->mapFromSource(channelTreeModel->indexForNode(node));
    if (proxy.isValid())
        channelTree->setCurrentIndex(proxy);
}

void MainWindow::selectInitialRailItem()
{
    if (currentInstance) {
        Snowflake channelId = chatModel->getActiveChannelId();
        if (channelId.isValid()) {
            Snowflake accountId = currentInstance->accountId();
            if (ChannelNode *node = channelTreeModel->findChannelTreeNode(channelId, accountId)) {
                if (node->type == ChannelNode::Type::DMChannel) {
                    onRailAccountHomeSelected(accountId);
                    return;
                }
                ChannelNode *guild = ChannelTreeModel::findGuildNode(node);
                if (guild) {
                    onRailGuildSelected(accountId, guild->id);
                    return;
                }
            }
        }
    }

    if (hasSavedRailSelection) {
        if (!savedRailIsHome &&
            channelTreeModel->serverIndex(savedRailAccountId, savedRailGuildId).isValid()) {
            onRailGuildSelected(savedRailAccountId, savedRailGuildId);
            return;
        }
        if (channelTreeModel->dmHeaderIndex(savedRailAccountId).isValid()) {
            onRailAccountHomeSelected(savedRailAccountId);
            return;
        }
    }

    for (int i = 0; i < channelTreeModel->rowCount({}); ++i) {
        QModelIndex accIdx = channelTreeModel->index(i, 0, {});
        if (static_cast<ChannelNode::Type>(accIdx.data(ChannelTreeModel::TypeRole).toInt()) == ChannelNode::Type::Account) {
            onRailAccountHomeSelected(Snowflake(accIdx.data(ChannelTreeModel::IdRole).toULongLong()));
            return;
        }
    }

    guildHeaderLabel->clear();
    guildHeaderLabel->hide();
}

void MainWindow::applyPendingRailSelection(Snowflake accountId)
{
    if (channelListMode != ChannelListMode::Classic)
        return;

    if (railHasSelection) {
        hasSavedRailSelection = false;
        return;
    }

    if (hasSavedRailSelection) {
        if (savedRailAccountId != accountId)
            return;
        hasSavedRailSelection = false;
        if (!savedRailIsHome &&
            channelTreeModel->serverIndex(accountId, savedRailGuildId).isValid())
            onRailGuildSelected(accountId, savedRailGuildId);
        else
            onRailAccountHomeSelected(accountId);
        return;
    }

    onRailAccountHomeSelected(accountId);
}

void MainWindow::onRailGuildClicked(Snowflake accountId, Snowflake guildId)
{
    onRailGuildSelected(accountId, guildId);
    if (gaming)
        return;

    Snowflake channelId = resolveRailChannel(accountId, guildId);
    if (!channelId.isValid())
        return;

    ChannelNode *node = channelTreeModel->findChannelTreeNode(channelId, accountId);
    if (!node)
        return;

    channelFilterProxy->setSelectedChannel(channelId, accountId);
    QModelIndex proxy = channelFilterProxy->mapFromSource(channelTreeModel->indexForNode(node));
    if (proxy.isValid())
        channelTree->setCurrentIndex(proxy);
}

Core::Snowflake MainWindow::resolveRailChannel(Snowflake accountId, Snowflake guildId)
{
    auto it = lastViewedChannel.constFind(guildChannelKey(accountId, guildId));
    if (it != lastViewedChannel.cend() && channelReadable(accountId, guildId, it.value()))
        return it.value();

    QModelIndex guildSrc = channelTreeModel->serverIndex(accountId, guildId);
    ChannelNode *guildNode = guildSrc.isValid() ? channelTreeModel->nodeFromIndex(guildSrc) : nullptr;
    if (guildNode && channelReadable(accountId, guildId, guildNode->rulesChannelId))
        return guildNode->rulesChannelId;

    return firstReadableChannel(accountId, guildId);
}

bool MainWindow::channelReadable(Snowflake accountId, Snowflake guildId, Snowflake channelId)
{
    if (!channelId.isValid())
        return false;
    ChannelNode *node = channelTreeModel->findChannelTreeNode(channelId, accountId);
    if (!node || (node->type != ChannelNode::Type::Channel && node->type != ChannelNode::Type::VoiceChannel))
        return false;
    ChannelNode *guild = ChannelTreeModel::findGuildNode(node);
    if (!guild || guild->id != guildId)
        return false;
    ClientInstance *instance = session->client(accountId);
    if (instance && instance->permissions())
        return instance->permissions()->hasChannelPermission(accountId, channelId, Discord::Permission::VIEW_CHANNEL);
    return true;
}

Core::Snowflake MainWindow::firstReadableChannel(Snowflake accountId, Snowflake guildId)
{
    QModelIndex guildSrc = channelTreeModel->serverIndex(accountId, guildId);
    if (!guildSrc.isValid())
        return {};
    ChannelNode *guildNode = channelTreeModel->nodeFromIndex(guildSrc);
    if (!guildNode)
        return {};

    ClientInstance *instance = session->client(accountId);
    auto *perms = instance ? instance->permissions() : nullptr;
    auto readable = [&](Snowflake ch) {
        return !perms || perms->hasChannelPermission(accountId, ch, Discord::Permission::VIEW_CHANNEL);
    };

    for (const auto &child : guildNode->children) {
        if (child->type == ChannelNode::Type::Category)
            break;
        if (child->type == ChannelNode::Type::Channel && readable(child->id))
            return child->id;
    }

    for (const auto &child : guildNode->children) {
        if (child->type != ChannelNode::Type::Category)
            continue;
        for (const auto &cc : child->children)
            if (cc->type == ChannelNode::Type::Channel && readable(cc->id))
                return cc->id;
    }
    return {};
}

void MainWindow::markIndexAsRead(Snowflake accountId, const QModelIndex &sourceIndex)
{
    ClientInstance *instance = session->client(accountId);
    if (!instance || !sourceIndex.isValid())
        return;

    ChannelNode *node = channelTreeModel->nodeFromIndex(sourceIndex);
    if (!node)
        return;

    switch (node->type) {
    case ChannelNode::Type::Server:
        instance->markGuildsAsRead({ node->id });
        break;
    case ChannelNode::Type::Folder: {
        QList<Snowflake> guildIds;
        for (const auto &child : node->children)
            if (child->type == ChannelNode::Type::Server)
                guildIds.append(child->id);
        instance->markGuildsAsRead(guildIds);
        break;
    }
    case ChannelNode::Type::Category:
        if (ChannelNode *guildNode = ChannelTreeModel::findGuildNode(node))
            instance->markCategoryAsRead(guildNode->id, node->id);
        break;
    default:
        instance->readState()->markChannelsAsRead(channelTreeModel->getMarkableChannelIds(sourceIndex));
        break;
    }
}

void MainWindow::recordLastViewedChannel(Snowflake accountId, Snowflake guildId, Snowflake channelId)
{
    lastViewedChannel.insert(guildChannelKey(accountId, guildId), channelId);
}

#ifndef ACHERON_NO_VOICE
void MainWindow::updateVoiceStatusLabel()
{
    using VState = Discord::Voice::VoiceClient::State;

    // Find any account that is in voice or has an active voice client
    Core::ClientInstance *voiceInstance = nullptr;
    for (const auto &inst : session->getClients()) {
        if (inst && (inst->isInVoice() || inst->voice()->clientState() != VState::Disconnected)) {
            voiceInstance = inst;
            break;
        }
    }

    voiceStatusBar->setVoiceManager(voiceInstance ? voiceInstance->voice() : nullptr);

    QString channelName;
    if (voiceInstance) {
        Core::Snowflake vcId = voiceInstance->voiceChannelId();
        if (vcId.isValid()) {
            ChannelNode *node = channelTreeModel->findChannelTreeNode(vcId);
            if (node) {
                bool isDm = (node->type == ChannelNode::Type::DMChannel);
                channelName = isDm ? node->name : ("#" + node->name);
            } else {
                channelName = QString::number(vcId);
            }
        }
    }
    voiceStatusBar->setChannelName(channelName);
}

Core::ClientInstance *MainWindow::instanceInVoice() const
{
    for (ClientInstance *instance : session->getClients()) {
        if (instance && instance->isInVoice())
            return instance;
    }
    return nullptr;
}

void MainWindow::revealCall()
{
#ifdef ACHERON_HAVE_VIDEO
    ClientInstance *instance = instanceInVoice();
    CallView *view = instance ? ensureCallView(instance) : nullptr;
    if (view)
        view->reveal();
#endif
}

void MainWindow::openVoiceSettings()
{
    openSettingsWindow();
    settingsWindow->showVoicePage();
}

void MainWindow::setupGamingMode(QMenu *viewMenu)
{
    gamingMode = new Core::GamingMode(Core::RunningPrograms::isAnyRunning, this);

    viewMenu->addSeparator();
    auto *toggle = viewMenu->addAction(tr("&Gaming Mode"));
    toggle->setCheckable(true);
    toggle->setToolTip(tr("Only voice, with as little memory as possible"));
    connect(toggle, &QAction::triggered, gamingMode, &Core::GamingMode::setOn); // not toggled, that isn't only by hand
    connect(gamingMode, &Core::GamingMode::changed, toggle, &QAction::setChecked);
    connect(gamingMode, &Core::GamingMode::changed, this, [this](bool on) {
        if (on)
            enterGamingMode();
        else
            leaveGamingMode();
    });
    applyGamingModeSettings();
}

void MainWindow::applyGamingModeSettings()
{
    using Core::GamingMode;
    const QSettings settings;
    const bool automatic = settings.value(GamingMode::AutomaticKey, false).toBool();
    gamingMode->setPrograms(automatic ? Core::RunningPrograms::parseList(settings.value(GamingMode::ProgramsKey, GamingMode::DefaultPrograms).toString()) : QStringList());
}

// nothing here may take the focus, a game could be starting
void MainWindow::enterGamingMode()
{
    static constexpr int DEFAULT_HEIGHT = 480;
    static constexpr int GIVE_BACK_AFTER_MS = 2000;

    saveWindowState();
    keepLiveTreeState();
    geometryBeforeGaming = saveGeometry();
    splitterBeforeGaming = mainSplitter->saveState();
    const int listWidth = qMax(mainSplitter->sizes().value(LeftPaneIndex), DefaultChannelListWidth);

    gaming = true;
    showOnlyVoice(true);
    freeForGaming();

    // or the window can't be made smaller yet
    centralWidget()->layout()->activate();
    layout()->activate();
    const QByteArray geometry = QSettings().value(GAMING_GEOMETRY_KEY).toByteArray();
    if (geometry.isEmpty()) {
        setWindowState(windowState() & ~(Qt::WindowMaximized | Qt::WindowFullScreen));
        resize(listWidth, DEFAULT_HEIGHT);
    } else {
        restoreGeometry(geometry);
    }

    // once everything that was let go is really gone
    QTimer::singleShot(GIVE_BACK_AFTER_MS, this, [this] {
        if (gaming)
            Core::ProcessMemory::giveBackUnused();
    });
}

void MainWindow::leaveGamingMode()
{
    saveWindowState();
    gaming = false;
    showOnlyVoice(false);
    restoreGeometry(geometryBeforeGaming);
    mainSplitter->restoreState(splitterBeforeGaming);
    syncPaneToggleActions();

    for (ClientInstance *instance : session->getClients()) {
        if (!instance)
            continue;
        instance->messages()->keepFewInMemory(false);
#ifdef ACHERON_HAVE_VIDEO
        ensureCallView(instance);
#endif
    }

    if (pendingActiveEntry) {
        // it was turned on before the account was ready
        const Snowflake accountId = pendingActiveEntry->accountId;
        if (channelTreeModel->listsGuildsOrPrivateChannels(accountId))
            maybeActivatePendingChannel(accountId);
    } else if (tabBar->activeTabIndex() >= 0 && tabBar->activeTabIndex() < tabBar->tabCount()) {
        switchToTabEntry(tabBar->tabEntry(tabBar->activeTabIndex()));
    }
}

void MainWindow::showOnlyVoice(bool only)
{
    {
        // or a neighbor of a row that goes away becomes current
        QSignalBlocker blocker(channelTree->selectionModel());
        channelTree->selectionModel()->clearSelection();
        channelTree->selectionModel()->clearCurrentIndex();
        channelFilterProxy->setVoiceOnly(only);
    }
    channelTree->setJoinsVoiceOnDoubleClick(only);
    mainSplitter->widget(CenterPaneIndex)->setVisible(!only);
    mainSplitter->setMinimumWidth(only ? leftSideWidget->minimumWidth() : 0); // it counts hidden panes too
    updateMemberListVisibility();
    channelListToggle->setEnabled(!only);

    if (!only) {
        channelTree->performDefaultExpansion();
        applyTreeState();
        setStatusBar(nullptr);
        return;
    }

    if (channelListMode == ChannelListMode::Classic) {
        const ClientInstance *instance = instanceInVoice();
        if (instance && instance->voiceGuildId().isValid())
            onRailGuildSelected(instance->accountId(), instance->voiceGuildId());
    }
    if (mainSplitter->sizes().value(LeftPaneIndex) == 0)
        mainSplitter->setSizes({ DefaultChannelListWidth, 0, 0 });

    auto *leave = new QPushButton(tr("Leave Gaming Mode"));
    leave->setFlat(true);
    connect(leave, &QPushButton::clicked, gamingMode, [this] { gamingMode->setOn(false); });
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addWidget(leave, 1);
}

void MainWindow::freeForGaming()
{
    for (ClientInstance *instance : session->getClients()) {
        if (!instance)
            continue;
        instance->messages()->keepFewInMemory(true);
        instance->readState()->setActiveChannel(Snowflake::Invalid);
#ifdef ACHERON_HAVE_VIDEO
        instance->streamWatcher()->stopAll();
        removeCallView(instance->accountId());
#endif
    }
    if (currentInstance) {
        currentInstance->forums()->setCurrentForum({});
        currentInstance->memberList()->clear();
    }
    typingTracker->clear();
    switchChatChannel(Snowflake::Invalid, Snowflake::Invalid);

    // these are made again when they're opened
    const auto closeUnused = [](auto *&window) {
        if (!window || window->isVisible())
            return;
        window->deleteLater();
        window = nullptr;
    };
    closeUnused(expressionPicker);
    closeUnused(settingsWindow);
    closeUnused(accountsWindow);
    closeUnused(streamPreviewPopup);

    session->getAnimatedImageCache()->dropAll();
    session->getImageManager()->dropUnpinned();
    QPixmapCache::clear();
    Storage::DatabaseManager::instance().releaseMemory();
}
#endif

void MainWindow::switchToTabEntry(const TabEntry &entry)
{
    if (!entry.channelId.isValid())
        return;

    activateChannel(entry);
}

void MainWindow::activateChannel(const TabEntry &entry)
{
    if (gaming)
        return; // the current tab is opened afterwards

    channelTreeModel->clearTemporaryThread(entry.channelId);

    // update the proxy selected channel so the delegate highlights correctly,
    // and clear the trees own selection so no stale highlight remains
    channelFilterProxy->setSelectedChannel(entry.channelId, entry.accountId);
    {
        QSignalBlocker blocker(channelTree->selectionModel());
        channelTree->selectionModel()->clearSelection();
        channelTree->selectionModel()->clearCurrentIndex();
    }
    channelTree->viewport()->update();

    if (channelListMode == ChannelListMode::Classic) {
        if (entry.isDm) {
            if (!(railSelectedIsHome && railSelectedAccountId == entry.accountId))
                onRailAccountHomeSelected(entry.accountId);
        } else if (entry.guildId.isValid()) {
            if (railSelectedIsHome || railSelectedAccountId != entry.accountId ||
                railSelectedGuildId != entry.guildId)
                onRailGuildSelected(entry.accountId, entry.guildId);
        }
    }

    ClientInstance *instance = session->client(entry.accountId);
    if (!instance) {
        messageInput->setEnabled(false);
        return;
    }

    if (instance != currentInstance)
        switchActiveInstance(instance);

    if (entry.isForum) {
        setChannelToolbarTargets(Snowflake::Invalid, Snowflake::Invalid);
        openForumChannel(instance, entry.channelId, entry.guildId);
        if (entry.guildId.isValid())
            recordLastViewedChannel(entry.accountId, entry.guildId, entry.channelId);
        refreshTabReadStates();
        return;
    }

    instance->readState()->setActiveChannel(entry.channelId);
    instance->noteChannelSelected(entry.channelId);
    setViewMode(ViewMode::TextChannel);

    if (!entry.isDm && entry.guildId.isValid())
        recordLastViewedChannel(entry.accountId, entry.guildId, entry.channelId);
    else if (entry.isDm)
        recordLastViewedChannel(entry.accountId, Snowflake::Invalid, entry.channelId);

    applyChannelChrome(instance, entry.channelId, entry.name, entry.isDm, entry.guildId);
    switchChatChannel(entry.channelId, entry.guildId);
    instance->messages()->requestLoadChannel(entry.channelId);

    refreshTabReadStates();
}

void MainWindow::refreshTabReadStates()
{
    for (int i = 0; i < tabBar->tabCount(); ++i) {
        const TabEntry &entry = tabBar->tabEntry(i);
        if (!entry.channelId.isValid())
            continue;

        ClientInstance *inst = session->client(entry.accountId);
        if (!inst)
            continue;

        auto *readState = inst->readState();
        auto state = entry.isDm ? readState->computeDMReadState(entry.channelId)
                                : readState->computeChannelReadState(entry.channelId, entry.guildId,
                                                                     Snowflake::Invalid);
        if (entry.isForum) {
            auto posts = inst->forums()->joinedPostsContribution(entry.channelId);
            state.isUnread = state.isUnread || posts.unread;
            state.mentionCount += posts.mentions;
        }
        tabBar->updateChannelReadState(entry.channelId, state.isUnread, state.mentionCount);
    }
}

void MainWindow::onTotalMentionCountChanged(int count, int previousCount)
{
    const QString appName = QGuiApplication::applicationDisplayName();
    setWindowTitle(count > 0 ? QStringLiteral("(%1) %2").arg(count).arg(appName) : appName);

    if (previousCount == 0 && count > 0)
        QApplication::alert(this);
}

namespace {

bool isNativeExpandable(ChannelNode::Type type)
{
    return type == ChannelNode::Type::Account ||
           type == ChannelNode::Type::DMHeader ||
           type == ChannelNode::Type::Folder ||
           type == ChannelNode::Type::Server;
}

// <accountId>:<type>:<nodeId>
QStringList mergeTreeKeys(const QStringList &previous, const QStringList &captured,
                          const QSet<QString> &presentAccounts)
{
    QStringList result;
    for (const QString &key : previous) {
        if (!presentAccounts.contains(key.section(':', 0, 0)))
            result.append(key);
    }
    result.append(captured);
    return result;
}

} // namespace

void MainWindow::forEachSourceNode(const std::function<void(const QModelIndex &, ChannelNode *)> &fn) const
{
    std::function<void(const QModelIndex &)> walk = [&](const QModelIndex &parent) {
        int rows = channelTreeModel->rowCount(parent);
        for (int i = 0; i < rows; ++i) {
            QModelIndex idx = channelTreeModel->index(i, 0, parent);
            if (ChannelNode *node = channelTreeModel->nodeFromIndex(idx))
                fn(idx, node);
            walk(idx);
        }
    };
    walk({});
}

QString MainWindow::treeNodeKey(const ChannelNode *node) const
{
    const ChannelNode *acct = node;
    while (acct && acct->type != ChannelNode::Type::Account)
        acct = acct->parent;

    quint64 acctId = acct ? static_cast<quint64>(acct->id) : 0;
    return QStringLiteral("%1:%2:%3")
            .arg(acctId)
            .arg(static_cast<int>(node->type))
            .arg(static_cast<quint64>(node->id));
}

void MainWindow::captureTreeState(QStringList &expanded,
                                  QStringList &collapsed,
                                  QStringList &collapsedCategories,
                                  QSet<QString> &presentAccounts) const
{
    forEachSourceNode([&](const QModelIndex &sourceIndex, ChannelNode *node) {
        if (node->type == ChannelNode::Type::Account)
            presentAccounts.insert(QString::number(static_cast<quint64>(node->id)));

        if (node->type == ChannelNode::Type::Category) {
            if (node->collapsed)
                collapsedCategories.append(treeNodeKey(node));
            return;
        }

        if (!isNativeExpandable(node->type))
            return;

        QModelIndex proxyIndex = channelFilterProxy->mapFromSource(sourceIndex);
        if (!proxyIndex.isValid())
            return;

        if (channelTree->isExpanded(proxyIndex))
            expanded.append(treeNodeKey(node));
        else
            collapsed.append(treeNodeKey(node));
    });
}

void MainWindow::applyTreeState()
{
    if (!hasSavedTreeState)
        return;

    // first restore the pseudo-collapsed stuff for categories
    forEachSourceNode([this](const QModelIndex &sourceIndex, ChannelNode *node) {
        if (node->type == ChannelNode::Type::Category)
            channelTreeModel->setCollapsed(sourceIndex, savedCollapsedCategories.contains(treeNodeKey(node)));
    });
    channelFilterProxy->invalidateFilter();

    // the rest
    forEachSourceNode([this](const QModelIndex &sourceIndex, ChannelNode *node) {
        if (!isNativeExpandable(node->type))
            return;

        QString key = treeNodeKey(node);
        QModelIndex proxyIndex = channelFilterProxy->mapFromSource(sourceIndex);
        if (!proxyIndex.isValid())
            return;

        if (savedExpandedNodes.contains(key))
            channelTree->expand(proxyIndex);
        else if (savedCollapsedNodes.contains(key))
            channelTree->collapse(proxyIndex);
    });
}

void MainWindow::keepLiveTreeState()
{
    QStringList expanded, collapsed, collapsedCategories;
    QSet<QString> presentAccounts;
    captureTreeState(expanded, collapsed, collapsedCategories, presentAccounts);

    const auto merged = [&presentAccounts](const QSet<QString> &previous, const QStringList &captured) {
        const QStringList keys = mergeTreeKeys(previous.values(), captured, presentAccounts);
        return QSet<QString>(keys.begin(), keys.end());
    };

    if (channelListMode == ChannelListMode::Tree) {
        savedExpandedNodes = merged(savedExpandedNodes, expanded);
        savedCollapsedNodes = merged(savedCollapsedNodes, collapsed);
    }
    savedCollapsedCategories = merged(savedCollapsedCategories, collapsedCategories);
    hasSavedTreeState = true;
}

void MainWindow::onSessionReady(const Discord::Ready &ready)
{
    const Snowflake accountId = ready.user->id;
    const bool repopulating = channelTreeModel->listsGuildsOrPrivateChannels(accountId);
    if (repopulating) {
        keepLiveTreeState();
        // otherwise qt makes a neighbor of the removed row current and that channel opens
        QSignalBlocker blocker(channelTree->selectionModel());
        channelTree->selectionModel()->clearSelection();
        channelTree->selectionModel()->clearCurrentIndex();
    }

    channelTreeModel->populateFromReady(ready);
    if (channelListMode == ChannelListMode::Tree)
        channelTree->performDefaultExpansion();
    applyTreeState();
    maybeActivatePendingChannel(accountId);
    refreshTabReadStates();
    if (channelListMode == ChannelListMode::Classic)
        applyPendingRailSelection(accountId);

    if (repopulating)
        reselectAfterRepopulation(accountId);
}

void MainWindow::reselectAfterRepopulation(Snowflake accountId)
{
    if (channelListMode == ChannelListMode::Classic && railHasSelection && railSelectedAccountId == accountId) {
        railHasSelection = false;
        if (railSelectedIsHome)
            onRailAccountHomeSelected(accountId);
        else
            onRailGuildSelected(accountId, railSelectedGuildId);
        if (!railHasSelection)
            selectInitialRailItem();
    }

    if (!currentInstance || currentInstance->accountId() != accountId)
        return;

    const Snowflake channelId = chatModel->getActiveChannelId();
    if (!channelId.isValid())
        return;

    if (channelTreeModel->findChannelTreeNode(channelId, accountId))
        return;
    const auto channel = currentInstance->getChannel(channelId);
    if (channel && channel->isThread())
        channelTreeModel->showTemporaryThread(*channel, accountId);
}

void MainWindow::maybeActivatePendingChannel(Core::Snowflake accountId)
{
    if (gaming || !pendingActiveEntry.has_value() || pendingActiveEntry->accountId != accountId)
        return;

    TabEntry entry = *pendingActiveEntry;
    pendingActiveEntry.reset();
    activateChannel(entry);
}

void MainWindow::saveWindowState()
{
    QSettings settings;

    if (gaming) {
        // the rest was saved before
        settings.setValue(GAMING_GEOMETRY_KEY, saveGeometry());
        return;
    }

    settings.setValue("layout/geometry", saveGeometry());
    if (mainSplitter)
        settings.setValue("layout/splitter", mainSplitter->saveState());
    settings.setValue("layout/channelListHidden", channelListHidden);
    settings.setValue("layout/memberListHidden", memberListHidden);
    settings.setValue("layout/channelListWidth", channelListRestoreWidth);
    settings.setValue("layout/memberListWidth", memberListRestoreWidth);

    const QList<TabEntry> all = tabBar->tabEntries();
    int activeIndex = tabBar->activeTabIndex();
    QList<TabEntry> valid;
    int newActive = 0;
    for (int i = 0; i < all.size(); ++i) {
        if (!all[i].channelId.isValid())
            continue;
        if (i == activeIndex)
            newActive = valid.size();
        valid.append(all[i]);
    }

    settings.remove("layout/tabs");
    settings.beginWriteArray("layout/tabs");
    for (int i = 0; i < valid.size(); ++i) {
        settings.setArrayIndex(i);
        const TabEntry &entry = valid[i];
        settings.setValue("channelId", static_cast<quint64>(entry.channelId));
        settings.setValue("guildId", static_cast<quint64>(entry.guildId));
        settings.setValue("accountId", static_cast<quint64>(entry.accountId));
        settings.setValue("name", entry.name);
        settings.setValue("iconUrl", entry.iconUrl);
        settings.setValue("isDm", entry.isDm);
        settings.setValue("isForum", entry.isForum);
    }
    settings.endArray();
    settings.setValue("layout/activeTab", newActive);

    QStringList expanded, collapsed, collapsedCategories;
    QSet<QString> presentAccounts;
    captureTreeState(expanded, collapsed, collapsedCategories, presentAccounts);

    if (channelListMode == ChannelListMode::Tree) {
        settings.setValue("layout/tree/expanded",
                          mergeTreeKeys(settings.value("layout/tree/expanded").toStringList(),
                                        expanded,
                                        presentAccounts));
        settings.setValue("layout/tree/collapsed",
                          mergeTreeKeys(settings.value("layout/tree/collapsed").toStringList(),
                                        collapsed,
                                        presentAccounts));
    }
    settings.setValue("layout/tree/collapsedCategories",
                      mergeTreeKeys(settings.value("layout/tree/collapsedCategories").toStringList(),
                                    collapsedCategories,
                                    presentAccounts));

    settings.setValue("ui/channelListMode", channelListMode == ChannelListMode::Classic ? "classic" : "tree");
    if (serverRailModel)
        settings.setValue("ui/rail/expandedFolders", serverRailModel->expandedFolderKeys());

    settings.remove("ui/rail/lastChannels");
    settings.beginWriteArray("ui/rail/lastChannels");
    int lastChannelIdx = 0;
    for (auto it = lastViewedChannel.cbegin(); it != lastViewedChannel.cend(); ++it) {
        settings.setArrayIndex(lastChannelIdx++);
        settings.setValue("key", it.key());
        settings.setValue("channel", static_cast<qulonglong>(it.value()));
    }
    settings.endArray();
}

void MainWindow::restoreWindowState()
{
    QSettings settings;

    if (settings.contains("layout/geometry"))
        restoreGeometry(settings.value("layout/geometry").toByteArray());
    if (mainSplitter && settings.contains("layout/splitter"))
        mainSplitter->restoreState(settings.value("layout/splitter").toByteArray());

    channelListHidden = settings.value("layout/channelListHidden", false).toBool();
    memberListHidden = settings.value("layout/memberListHidden", false).toBool();
    channelListRestoreWidth = settings.value("layout/channelListWidth", 0).toInt();
    memberListRestoreWidth = settings.value("layout/memberListWidth", 0).toInt();

    if (channelListHidden)
        applyPaneCollapsed(LeftPaneIndex, true, channelListRestoreWidth, DefaultChannelListWidth);
    syncPaneToggleActions();

    const auto toSet = [](const QStringList &list) {
        return QSet<QString>(list.cbegin(), list.cend());
    };
    savedExpandedNodes = toSet(settings.value("layout/tree/expanded").toStringList());
    savedCollapsedNodes = toSet(settings.value("layout/tree/collapsed").toStringList());
    savedCollapsedCategories = toSet(settings.value("layout/tree/collapsedCategories").toStringList());
    hasSavedTreeState = !savedExpandedNodes.isEmpty() ||
                        !savedCollapsedNodes.isEmpty() ||
                        !savedCollapsedCategories.isEmpty();

    savedRailAccountId = Core::Snowflake(settings.value("ui/rail/lastAccountId").toULongLong());
    savedRailGuildId = Core::Snowflake(settings.value("ui/rail/lastGuildId").toULongLong());
    savedRailIsHome = settings.value("ui/rail/lastIsHome", true).toBool();
    hasSavedRailSelection = settings.contains("ui/rail/lastAccountId");
    if (serverRailModel)
        serverRailModel->setExpandedFolderKeys(settings.value("ui/rail/expandedFolders").toStringList());

    int lastChannelCount = settings.beginReadArray("ui/rail/lastChannels");
    for (int i = 0; i < lastChannelCount; ++i) {
        settings.setArrayIndex(i);
        QString key = settings.value("key").toString();
        if (!key.isEmpty())
            lastViewedChannel.insert(key, Core::Snowflake(settings.value("channel").toULongLong()));
    }
    settings.endArray();

    QList<TabEntry> entries;
    int count = settings.beginReadArray("layout/tabs");
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        TabEntry entry;
        entry.channelId = Core::Snowflake(settings.value("channelId").toULongLong());
        entry.guildId = Core::Snowflake(settings.value("guildId").toULongLong());
        entry.accountId = Core::Snowflake(settings.value("accountId").toULongLong());
        entry.name = settings.value("name").toString();
        entry.iconUrl = settings.value("iconUrl").toUrl();
        entry.isDm = settings.value("isDm").toBool();
        entry.isForum = settings.value("isForum").toBool();
        if (entry.channelId.isValid())
            entries.append(entry);
    }
    settings.endArray();

    if (!entries.isEmpty()) {
        int activeTab = qBound(0, settings.value("layout/activeTab", 0).toInt(), entries.size() - 1);
        tabBar->restoreTabs(entries, activeTab);
        // wait for READY
        pendingActiveEntry = entries[activeTab];
    }
}

void MainWindow::setupMenu()
{
    auto *menuBar = this->menuBar();
    QMenu *viewMenu = menuBar->addMenu(tr("&View"));
    auto *accountsAction = new QAction(tr("&Accounts"), this);
    connect(accountsAction, &QAction::triggered, this, &MainWindow::openAccountsWindow);
    viewMenu->addAction(accountsAction);

    auto *settingsAction = new QAction(tr("&Settings"), this);
    connect(settingsAction, &QAction::triggered, this, &MainWindow::openSettingsWindow);
    viewMenu->addAction(settingsAction);

    viewMenu->addSeparator();

    channelListToggle = viewMenu->addAction(tr("Channel &List"));
    channelListToggle->setCheckable(true);
    channelListToggle->setChecked(!channelListHidden);
    channelListToggle->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    connect(channelListToggle, &QAction::toggled, this, [this](bool checked) { setChannelListHidden(!checked); });

    memberListToggle = viewMenu->addAction(tr("&Member List"));
    memberListToggle->setCheckable(true);
    memberListToggle->setChecked(!memberListHidden);
    memberListToggle->setEnabled(false);
    memberListToggle->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_U));
    connect(memberListToggle, &QAction::toggled, this, [this](bool checked) { setMemberListHidden(!checked); });

#ifndef ACHERON_NO_VOICE
    setupGamingMode(viewMenu);
#endif

    auto *emojiPickerShortcut = new QAction(this);
    emojiPickerShortcut->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_E));
    addAction(emojiPickerShortcut);
    connect(emojiPickerShortcut, &QAction::triggered, messageInput, &MessageInput::requestEmojiPicker);

    auto *gifPickerShortcut = new QAction(this);
    gifPickerShortcut->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_G));
    addAction(gifPickerShortcut);
    connect(gifPickerShortcut, &QAction::triggered, messageInput, &MessageInput::requestGifPicker);

#ifndef ACHERON_NO_VOICE
    auto *muteShortcut = new QAction(this);
    muteShortcut->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
    addAction(muteShortcut);
    connect(muteShortcut, &QAction::triggered, this, [this] {
        if (ClientInstance *instance = instanceInVoice())
            instance->voice()->toggleSelfMute();
    });

    auto *deafenShortcut = new QAction(this);
    deafenShortcut->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_D));
    addAction(deafenShortcut);
    connect(deafenShortcut, &QAction::triggered, this, [this] {
        if (ClientInstance *instance = instanceInVoice())
            instance->voice()->toggleSelfDeafen();
    });
#endif

    // DEBUG: Ctrl+Shift+R to force a Gateway reconnect
    auto *debugReconnect = new QAction(this);
    debugReconnect->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_R));
    addAction(debugReconnect);
    connect(debugReconnect, &QAction::triggered, this, [this]() {
        if (currentInstance)
            currentInstance->discord()->debugForceReconnect();
    });

    // DEBUG: Ctrl+Shift+Alt+R to drop the session so the next connect gets a fresh READY
    auto *debugReidentify = new QAction(this);
    debugReidentify->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::ALT | Qt::Key_R));
    addAction(debugReidentify);
    connect(debugReidentify, &QAction::triggered, this, [this]() {
        if (currentInstance)
            currentInstance->discord()->debugForceReidentify();
    });
}

void MainWindow::setupStatusMenu()
{
    QMenu *statusMenu = menuBar()->addMenu(tr("S&tatus"));
    auto *statusGroup = new QActionGroup(statusMenu);
    const std::pair<QString, QString> statuses[] = {
        { QStringLiteral("online"), tr("&Online") },
        { QStringLiteral("idle"), tr("&Idle") },
        { QStringLiteral("dnd"), tr("&Do Not Disturb") },
        { QStringLiteral("invisible"), tr("In&visible") },
    };
    for (const auto &[status, label] : statuses) {
        QAction *action = statusMenu->addAction(label);
        action->setCheckable(true);
        action->setData(status);
        statusGroup->addAction(action);
    }
    connect(statusGroup, &QActionGroup::triggered, this, [this](QAction *action) {
        if (currentInstance)
            currentInstance->ownStatus()->setStatus(action->data().toString());
    });

    statusMenu->addSeparator();
    QAction *customStatusAction = statusMenu->addAction(tr("Set &Custom Status..."));
    connect(customStatusAction, &QAction::triggered, this, &MainWindow::openCustomStatusPopup);

    connect(statusMenu, &QMenu::aboutToShow, this, [this, statusGroup, customStatusAction]() {
        const bool loaded = currentInstance && currentInstance->ownStatus()->isLoaded();
        const QString current = loaded ? currentInstance->ownStatus()->status() : QString();
        statusGroup->setEnabled(loaded);
        for (QAction *action : statusGroup->actions())
            action->setChecked(action->data().toString() == current);
        customStatusAction->setEnabled(loaded);
    });
}

void MainWindow::openCustomStatusPopup()
{
    if (!currentInstance || !currentInstance->ownStatus()->isLoaded())
        return;

    const Proto::CustomStatus custom = currentInstance->ownStatus()->customStatus().value_or(Proto::CustomStatus());
    const QString emoji = custom.emojiId ? ":" + custom.emojiName + ":" : custom.emojiName;

    auto *popup = new CustomStatusPopup(custom.text, emoji, this);
    popup->setAttribute(Qt::WA_DeleteOnClose);
    connect(popup, &QDialog::accepted, this, [this, popup, accountId = currentInstance->accountId()]() {
        ClientInstance *instance = session->client(accountId);
        if (!instance || !instance->ownStatus()->isLoaded()) {
            QMessageBox::warning(this, tr("Failed to save status"), tr("This account is not connected."));
            return;
        }
        instance->ownStatus()->setCustomStatus(popup->text(), popup->keepsEmoji());
    });
    popup->open();
}

void MainWindow::openAccountsWindow()
{
    if (!accountsWindow) {
        accountsWindow = new AccountsWindow(session, accountsModel, this);
    }

    if (!accountsWindow->isVisible())
        WindowPlacement::centerOver(accountsWindow, this);
    accountsWindow->show();
    accountsWindow->raise();
    accountsWindow->activateWindow();
}

void MainWindow::openSettingsWindow()
{
    if (!settingsWindow) {
        settingsWindow = new SettingsWindow(session, this);
        connect(settingsWindow, &SettingsWindow::channelListModeChanged, this, [this](bool classic) {
            setChannelListMode(classic ? ChannelListMode::Classic : ChannelListMode::Tree);
        });
        connect(settingsWindow, &SettingsWindow::channelListIndentChanged, this, &MainWindow::applyChannelIndent);
        connect(settingsWindow, &SettingsWindow::showAllTimestampsChanged, chatView, &ChatView::setShowAllTimestamps);
        connect(settingsWindow, &SettingsWindow::closeToTrayChanged, this, &MainWindow::applyCloseToTray);
        connect(settingsWindow, &SettingsWindow::animateEmojiChanged, this, [this](bool enabled) {
            chatView->frameAnimator()->setEmojiEnabled(enabled);
            if (expressionPicker)
                expressionPicker->setAnimationEnabled(enabled);
        });
        connect(settingsWindow, &SettingsWindow::animateStickersChanged, this, [this](bool enabled) {
            chatView->frameAnimator()->setStickersEnabled(enabled);
        });
#ifndef ACHERON_NO_VOICE
        connect(settingsWindow, &SettingsWindow::gamingModeSettingsChanged, this, [this] {
            applyGamingModeSettings();
            gamingMode->check();
        });
#endif
        connect(settingsWindow, &SettingsWindow::gifSettingsChanged, this, [this]() {
            applyGifSettings(chatView->gifPlayback());
            if (expressionPicker)
                applyGifSettings(expressionPicker->gifPlayback());
        });
        connect(settingsWindow, &SettingsWindow::animationCacheLimitChanged, session->getAnimatedImageCache(),
                &Core::AnimatedImageCache::setCacheLimitMiB);
        connect(settingsWindow, &SettingsWindow::animationSizeLimitChanged, session->getAnimatedImageCache(),
                &Core::AnimatedImageCache::setAnimationLimitMiB);
    }

    if (currentInstance)
        settingsWindow->selectAccount(currentInstance->accountId());
    if (!settingsWindow->isVisible())
        WindowPlacement::centerOver(settingsWindow, this);
    settingsWindow->show();
    settingsWindow->raise();
    settingsWindow->activateWindow();
}

void MainWindow::applyCloseToTray()
{
    const bool wanted = QSettings().value("general/close_to_tray", false).toBool();
    if (wanted == (trayIcon != nullptr))
        return;

    if (!wanted) {
        if (isHidden())
            bringToFront();
        delete trayIcon;
        trayIcon = nullptr;
        return;
    }

    trayIcon = new TrayIcon(this);
    trayIcon->setToolTip(windowTitle());
    connect(this, &QWidget::windowTitleChanged, trayIcon, &TrayIcon::setToolTip);
    connect(trayIcon, &TrayIcon::showWindowRequested, this, &MainWindow::bringToFront);
    connect(trayIcon, &TrayIcon::quitRequested, this, &MainWindow::quitFromTray);
}

void MainWindow::bringToFront()
{
    setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    raise();
    activateWindow();
}

void MainWindow::quitFromTray()
{
    saveWindowState();
    qApp->quit();
}

void MainWindow::onTypingStart(const Discord::TypingStart &event)
{
    if (gaming)
        return;

    // todo im not really sure if i like having this handled here but its not that complex so oh well maybe later
    if (!currentInstance)
        return;

    if (event.member.hasValue() && event.guildId.hasValue()) {
        currentInstance->users()->saveMemberWithUser(event.guildId.get(), event.member.get());
    }

    std::optional<Snowflake> guildId =
            event.guildId.hasValue() ? std::optional(event.guildId.get()) : std::nullopt;

    typingTracker->addTyper(event.channelId.get(), event.userId.get(), guildId);
}

void MainWindow::onChannelPermissionsChanged(Core::Snowflake channelId)
{
    if (chatModel->getActiveChannelId() != channelId)
        return;

    if (!currentInstance)
        return;

    Core::Snowflake userId = currentInstance->accountId();
    bool voiceLocked = voiceChatLocked(currentInstance, channelId);
    bool canSend = !voiceLocked && currentInstance->permissions()->hasChannelPermission(userId, channelId, Discord::Permission::SEND_MESSAGES);
    bool canPin = currentInstance->permissions()->hasChannelPermission(
            userId, channelId, Discord::Permission::PIN_MESSAGES);
    bool canManage = currentInstance->permissions()->hasChannelPermission(
            userId, channelId, Discord::Permission::MANAGE_MESSAGES);

    int rateLimit = currentInstance->getChannelRateLimit(channelId);
    bool canBypass = currentInstance->permissions()->hasChannelPermission(
            userId, channelId, Discord::Permission::BYPASS_SLOWMODE);
    slowModeIndicator->setSlowMode(channelId, rateLimit, canBypass);

    bool onCooldown = rateLimit > 0 && !canBypass && slowModeIndicator->isOnCooldown(channelId);
    messageInput->setEnabled(canSend);
    messageInput->setSendBlocked(onCooldown);
    chatView->setCanPinMessages(canPin);
    chatView->setCanManageMessages(canManage);
    chatView->setCanAddReactions(canAddReactionsIn(currentInstance, channelId, chatModel->getActiveGuildId()));

    if (voiceLocked) {
        messageInput->setPlaceholder("You do not have permission to connect to this channel");
    } else if (!canSend) {
        messageInput->setPlaceholder("You do not have permission to send messages");
    } else if (onCooldown) {
        messageInput->setPlaceholder("Slowmode is active");
    } else {
        QString channelName;
        QModelIndex current = channelTree->currentIndex();
        if (current.isValid()) {
            auto *node = channelTreeModel->nodeFromIndex(channelFilterProxy->mapToSource(current));
            if (node)
                channelName = node->name;
        }
        if (channelName.isEmpty())
            channelName = tabBar->activeTabName();
        if (!channelName.isEmpty())
            messageInput->setPlaceholder("Message #" + channelName);
    }
}

QColor MainWindow::resolveRoleColor(Snowflake userId, Snowflake guildId)
{
    if (!currentInstance || guildId == Snowflake::Invalid)
        return QColor();

    if (cachedGuildId == guildId && userColorCache.contains(userId))
        return userColorCache.value(userId);

    QColor result;
    for (const auto &role : currentInstance->getMemberRolesSorted(guildId, userId)) {
        if (role.hasColor()) {
            result = role.getColor();
            break;
        }
    }

    if (cachedGuildId == guildId)
        userColorCache[userId] = result;

    return result;
}

void MainWindow::refreshGuildRoleData(Snowflake guildId)
{
    channelTreeModel->invalidateGuildData(guildId);

    if (cachedGuildId == guildId) {
        userColorCache.clear();
        chatModel->refreshUsersInView({});
        forumModel->refreshAuthors();
    }
}

namespace {

QWidget *buildUserMenuHeader(QMenu *parent, Core::Session *session, Snowflake accountId,
                             const QString &displayName, const QString &username,
                             const QUrl &avatarUrl)
{
    auto *header = new QWidget(parent);
    auto *layout = new QHBoxLayout(header);
    layout->setContentsMargins(10, 10, 16, 10);
    layout->setSpacing(12);

    constexpr QSize avatarSize(64, 64);
    auto *avatar = new QLabel(header);
    avatar->setFixedSize(avatarSize);
    session->getImageManager()->assign(avatar, avatarUrl, avatarSize, accountId);

    layout->addWidget(avatar);

    auto *textLayout = new QVBoxLayout;
    textLayout->setContentsMargins(0, 0, 0, 0);
    textLayout->setSpacing(2);

    auto *displayLabel = new QLabel(displayName, header);
    QFont displayFont = displayLabel->font();
    displayFont.setBold(true);
    displayFont.setPointSize(displayFont.pointSize() + 2);
    displayLabel->setFont(displayFont);
    textLayout->addWidget(displayLabel);

    if (!username.isEmpty() && username != displayName) {
        auto *usernameLabel = new QLabel(username, header);
        usernameLabel->setStyleSheet(QStringLiteral("color: palette(placeholder-text);"));
        textLayout->addWidget(usernameLabel);
    }
    textLayout->addStretch();
    layout->addLayout(textLayout, 1);

    return header;
}

QWidget *buildRoleChip(const Discord::Role &role, QWidget *parent)
{
    auto *label = new QLabel(role.name.get(), parent);
    label->setContentsMargins(24, 4, 24, 4);
    if (role.hasColor())
        label->setStyleSheet(QStringLiteral("color: %1;").arg(role.getColor().name()));
    return label;
}

} // namespace

void MainWindow::showUserContextMenu(ClientInstance *instance, Snowflake userId, Snowflake guildId,
                                     QPoint globalPos, const std::function<void(QMenu &)> &addLeadingEntries)
{
    QMenu menu(this);
    QPointer<ClientInstance> instanceGuard(instance);

    if (instance) {
        auto user = instance->users()->getUser(userId);
        QString displayName = instance->users()->getDisplayName(userId, guildId);
        QString username = (user && user->username.hasValue()) ? user->username.get() : QString();
        QUrl avatarUrl = user ? instance->users()->getAvatarUrl(*user, guildId, 128)
                              : Discord::Cdn::defaultUserAvatar(userId, 128);

        auto *header = buildUserMenuHeader(&menu, session, instance->accountId(),
                                           displayName, username, avatarUrl);
        auto *headerAction = new QWidgetAction(&menu);
        headerAction->setDefaultWidget(header);
        menu.addAction(headerAction);
        menu.addSeparator();
    }

    if (addLeadingEntries)
        addLeadingEntries(menu);

    QAction *profileAction = menu.addAction(tr("Profile"));
    connect(profileAction, &QAction::triggered, this, [this, instanceGuard, userId, guildId]() {
        showUserProfile(instanceGuard, userId, guildId);
    });

    QAction *mentionAction = menu.addAction(tr("Mention"));
    mentionAction->setEnabled(instance == currentInstance);
    connect(mentionAction, &QAction::triggered, this, [this, instanceGuard, userId, guildId]() {
        if (!instanceGuard)
            return;
        messageInput->insertMention(QLatin1Char('@') + instanceGuard->users()->getDisplayName(userId, guildId),
                                    QStringLiteral("<@%1>").arg(quint64(userId)));
    });

    QAction *openDmAction = menu.addAction(tr("Open DM"));
    openDmAction->setEnabled(instance && userId != instance->accountId());
    connect(openDmAction, &QAction::triggered, this, [this, instanceGuard, userId]() {
        if (!instanceGuard)
            return;
        Snowflake accountId = instanceGuard->accountId();
        instanceGuard->openDmChannel(userId, [this, accountId](const Core::Result<Snowflake> &res) {
            if (res.success())
                selectChannelInTree(accountId, *res.value);
        });
    });

    if (guildId.isValid() && instance) {
        const auto target = MemberModeration::targetFor(instance, guildId, userId);
        const bool moderationAddsRolesMenu = target && MemberModeration::canEditRoles(instance, *target);
        if (!moderationAddsRolesMenu) {
            QMenu *rolesMenu = menu.addMenu(tr("Roles"));
            const auto memberRoles = instance->getMemberRolesSorted(guildId, userId);
            if (memberRoles.isEmpty()) {
                rolesMenu->addAction(tr("No roles"))->setEnabled(false);
            } else {
                for (const auto &role : memberRoles) {
                    auto *action = new QWidgetAction(rolesMenu);
                    action->setDefaultWidget(buildRoleChip(role, rolesMenu));
                    rolesMenu->addAction(action);
                }
            }
        }
        if (target)
            MemberModeration::addModerationActions(&menu, this, instance, *target);
    }

    menu.addSeparator();
    QAction *copyIdAction = menu.addAction(tr("Copy User ID"));
    connect(copyIdAction, &QAction::triggered, this, [userId]() {
        QGuiApplication::clipboard()->setText(QString::number(quint64(userId)));
    });

    menu.exec(globalPos);
}

void MainWindow::selectChannelInTree(Snowflake accountId, Snowflake channelId)
{
#ifndef ACHERON_NO_VOICE
    gamingMode->setOn(false);
#endif

    ChannelNode *node = channelTreeModel->findChannelTreeNode(channelId, accountId);
    if (!node)
        return;

    if (channelListMode == ChannelListMode::Classic) {
        if (node->type == ChannelNode::Type::DMChannel) {
            onRailAccountHomeSelected(accountId);
        } else {
            ChannelNode *guild = ChannelTreeModel::findGuildNode(node);
            if (guild)
                onRailGuildSelected(accountId, guild->id);
        }
    }

    QModelIndex sourceIndex = channelTreeModel->indexForNode(node);
    if (!sourceIndex.isValid())
        return;
    QModelIndex proxyIndex = channelFilterProxy->mapFromSource(sourceIndex);
    if (proxyIndex.isValid())
        channelTree->setCurrentIndex(proxyIndex);
}

void MainWindow::showChannelTopic(Core::ClientInstance *instance, Core::Snowflake channelId)
{
    channelTopicChannelId = channelId;
    const auto channel = instance->getChannel(channelId);
    const QString topic = channel ? channel->topic.valueOr(QString()).trimmed() : QString();
    channelTopicLine->setTopicHtml(instance->messages()->channelTopicHtml(topic, channelId, Core::Markdown::HtmlLayout::OneLine), instance->accountId());
}

void MainWindow::refreshChannelTopic()
{
    if (currentInstance && channelTopicChannelId.isValid())
        showChannelTopic(currentInstance, channelTopicChannelId);
}

void MainWindow::openReactionPicker(Core::Snowflake channelId, Core::Snowflake messageId, const QRect &globalAnchor)
{
    if (!currentInstance)
        return;

    reactionPickerTarget = ReactionPickerTarget{ channelId, messageId };
    chatView->setReactionPickerOpen(true);
    sharedExpressionPicker()->openForReaction(currentInstance->emojis(), currentInstance->accountId(), channelId, globalAnchor);
}

void MainWindow::openChatPicker(ExpressionPicker::Tab tab, const QRect &globalAnchor)
{
    if (!currentInstance)
        return;
    const Snowflake channelId = chatModel->getActiveChannelId();
    if (!channelId.isValid())
        return;

    reactionPickerTarget.reset();
    messageInput->setFocus();
    sharedExpressionPicker()->openForChat(currentInstance->emojis(), currentInstance->favoriteGifs(), currentInstance->accountId(), channelId, tab, globalAnchor);
}

void MainWindow::onChatPickerTabShown(ExpressionPicker::Tab tab)
{
    messageInput->setEmojiPickerOpen(tab == ExpressionPicker::Tab::Emoji);
    messageInput->setGifPickerOpen(tab == ExpressionPicker::Tab::Gifs);
}

ExpressionPicker *MainWindow::sharedExpressionPicker()
{
    if (expressionPicker)
        return expressionPicker;

    expressionPicker = new ExpressionPicker(session->getImageManager(), session->getAnimatedImageCache(), this);
    expressionPicker->setAnimationEnabled(QSettings().value("chat/animate_emoji", true).toBool());
    applyGifSettings(expressionPicker->gifPlayback());
    connect(expressionPicker, &ExpressionPicker::emojiPicked, this, &MainWindow::onEmojiPicked);
    connect(expressionPicker, &ExpressionPicker::gifPicked, this, &MainWindow::onGifPicked);
    connect(expressionPicker, &ExpressionPicker::chatTabShown, this, &MainWindow::onChatPickerTabShown);
    connect(expressionPicker, &ExpressionPicker::closed, this, &MainWindow::onExpressionPickerClosed);
    return expressionPicker;
}

void MainWindow::onEmojiPicked(const Core::PickerEmoji &emoji, bool pickerStaysOpen)
{
    if (!currentInstance)
        return;

    if (reactionPickerTarget)
        currentInstance->messages()->addReaction(reactionPickerTarget->channelId, reactionPickerTarget->messageId, emoji.toReactionEmoji(), false, Discord::Client::ReactionLocation::ReactionPicker);
    else
        messageInput->insertText(pickerStaysOpen ? emoji.messageText() : emoji.messageText() + " ");
}

void MainWindow::onGifPicked(const QString &url)
{
    if (sendFromChatInput(url, {}))
        messageInput->clearReplyTarget();
    messageInput->setFocus();
}

void MainWindow::onExpressionPickerClosed()
{
    reactionPickerTarget.reset();
    chatView->setReactionPickerOpen(false);
    messageInput->setEmojiPickerOpen(false);
    messageInput->setGifPickerOpen(false);
}

bool MainWindow::sendFromChatInput(const QString &text, const QList<Core::PendingAttachment> &attachments)
{
    if (!currentInstance) {
        qCWarning(LogCore) << "Cannot send message: no active instance";
        return false;
    }

    Snowflake channelId = chatModel->getActiveChannelId();
    if (!channelId.isValid()) {
        qCWarning(LogCore) << "Cannot send message: no active channel";
        return false;
    }

    if (messageInput->isSendBlocked()) {
        qCDebug(LogCore) << "Cannot send message: slowmode cooldown active";
        return false;
    }

    Snowflake replyTo = messageInput->replyTargetMessageId();
    if (!chatModel->isAtLatest())
        chatView->jumpToPresent();
    currentInstance->messages()->sendMessage(channelId, text, replyTo, messageInput->replyMentionsAuthor(), attachments);

    int rateLimit = currentInstance->getChannelRateLimit(channelId);
    Snowflake userId = currentInstance->accountId();
    bool canBypass = currentInstance->permissions()->hasChannelPermission(
            userId, channelId, Discord::Permission::BYPASS_SLOWMODE);
    if (rateLimit > 0 && !canBypass) {
        slowModeIndicator->startCooldown(channelId, rateLimit);
        messageInput->setSendBlocked(true);
        messageInput->setPlaceholder("Slowmode is active");
    }
    return true;
}

void MainWindow::showFavoriteGifLimit()
{
    auto *box = new QMessageBox(QMessageBox::Information, tr("Oh no!"), tr("You cannot have more favorites."), QMessageBox::Ok, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

void MainWindow::openReactors(Snowflake channelId, Snowflake messageId, const std::optional<Core::ReactionRef> &selected)
{
    if (!currentInstance)
        return;

    const Snowflake guildId = chatModel->getActiveGuildId();
    auto *popup = new ReactionsPopup(session->getImageManager(), currentInstance, channelId, guildId, messageId, selected, removableReactorsIn(currentInstance, channelId, guildId), this);
    connect(popup, &ReactionsPopup::userActivated, this, [this, popup, instance = QPointer<Core::ClientInstance>(currentInstance), guildId](Snowflake userId) {
        if (instance)
            showUserProfile(instance, userId, guildId, popup);
    });
    popup->open();
}

void MainWindow::openChannelTopicPopup()
{
    if (!currentInstance)
        return;
    const auto channel = currentInstance->getChannel(channelTopicChannelId);
    const QString topic = channel ? channel->topic.valueOr(QString()) : QString();
    if (topic.trimmed().isEmpty())
        return;

    auto *popup = new ChannelTopicPopup(channel->name.valueOr(QString()), currentInstance->messages()->channelTopicHtml(topic, channelTopicChannelId), session->getImageManager(), currentInstance->accountId(), this);
    popup->setAttribute(Qt::WA_DeleteOnClose);
    connect(popup, &ChannelTopicPopup::linkActivated, this, [this, popup](const QString &url) {
        popup->close();
        chatView->openLink(url);
    });
    popup->open();
}

void MainWindow::setChannelToolbarTargets(Core::Snowflake threadBrowserChannel, Core::Snowflake pinsChannel)
{
    threadBrowserChannelId = threadBrowserChannel;
    pinsChannelId = pinsChannel;
    threadBrowserButton->setVisible(threadBrowserChannel.isValid());
    pinsButton->setVisible(pinsChannel.isValid());
    channelToolbar->setVisible(threadBrowserChannel.isValid() || pinsChannel.isValid());
    onPinsReadStateChanged(pinsChannel);
}

void MainWindow::onPinsReadStateChanged(Core::Snowflake channelId)
{
    if (channelId != pinsChannelId)
        return;
    if (pinnedMessages && pinnedMessages->isVisible())
        ackPinsIfUnread();
    pinsUnreadDot->setVisible(currentInstance && pinsChannelId.isValid() && currentInstance->hasUnreadPins(pinsChannelId));
}

void MainWindow::ackPinsIfUnread()
{
    if (currentInstance && currentInstance->hasUnreadPins(pinsChannelId))
        currentInstance->readState()->ackPins(pinsChannelId);
}

void MainWindow::openPinnedMessagesOf(Core::Snowflake channelId)
{
    if (channelId != chatModel->getActiveChannelId())
        navigateToChannel(channelId);
    if (channelId == pinsChannelId)
        openPinnedMessages();
}

void MainWindow::openPinnedMessages()
{
    if (!currentInstance || !pinsChannelId.isValid())
        return;

    if (!pinnedMessages) {
        pinnedMessages = new PinnedMessagesPopup(session->getImageManager(), this);
        connect(pinnedMessages, &PinnedMessagesPopup::messageActivated, this, &MainWindow::jumpToMessageLink);
        connect(pinnedMessages, &PinnedMessagesPopup::linkActivated, chatView, &ChatView::openLink);
    }

    QString name;
    if (auto ch = currentInstance->getChannel(pinsChannelId); ch && ch->name.hasValue())
        name = ch->name.get();

    pinnedMessages->configure(currentInstance, pinsChannelId, name, canPinMessagesIn(currentInstance, pinsChannelId));
    pinnedMessages->show();
    pinnedMessages->raise();
    ackPinsIfUnread();
}

void MainWindow::showPinFailure(Core::Snowflake channelId, int errorCode, const QString &errorMessage)
{
    if (!currentInstance)
        return;
    const auto channel = currentInstance->getChannel(channelId);
    const bool isPrivate = isPrivateChannel(currentInstance, channelId);

    const bool hasApiCode = errorCode != 0;
    QString title = hasApiCode ? tr("The Pin Broke") : tr("Error");
    QString text = hasApiCode && !errorMessage.isEmpty() ? errorMessage : tr("An error occurred, please try again.");
    switch (errorCode) {
    case Discord::ApiError::TooManyPinsInChannel:
        text = isPrivate ? tr("Discord is unable to pin that message. You may have hit the limit of %1 pins in this channel.").arg(Core::ChannelPins::MaxPerChannel)
                         : tr("Discord is unable to pin that message. You may have hit the limit of %1 pins in channel #%2.").arg(Core::ChannelPins::MaxPerChannel).arg(channel ? channel->name.valueOr(QString()) : QString());
        break;
    case Discord::ApiError::InvalidAccess:
        title = tr("No Access");
        text = tr("You do not have permission to pin messages in this channel.");
        break;
    case Discord::ApiError::InvalidPinMessageChannel:
        title = tr("Invalid Channel Type");
        text = tr("This message cannot be pinned in this channel.");
        break;
    case Discord::ApiError::InvalidThreadArchiveState:
        title = tr("Invalid Thread Archive State");
        text = tr("This message cannot be pinned in an archived thread.");
        break;
    case Discord::ApiError::InvalidActionSystemMessage:
        title = tr("Invalid Message Type");
        text = tr("This message is a system message and cannot be pinned.");
        break;
    case Discord::ApiError::UnknownMessage:
        title = tr("Unknown Message");
        text = tr("The message you are trying to pin does not exist.");
        break;
    }

    auto *box = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, this);
    box->setTextFormat(Qt::PlainText);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

void MainWindow::showThreadReopenFailure(Core::Snowflake threadId, Discord::Client::ThreadReopenResult result)
{
    if (!currentInstance)
        return;
    const auto thread = currentInstance->getChannel(threadId);
    const bool isPost = thread && thread->parentId.hasValue() && currentInstance->isForumParent(thread->parentId.get());

    using Result = Discord::Client::ThreadReopenResult;
    QString title = isPost ? tr("Cannot reopen post") : tr("Cannot reopen thread");
    QString text;
    switch (result) {
    case Result::TooManyThreads:
        text = isPost ? tr("This server has reached the maximum number of active posts. Free up space by archiving a post.")
                      : tr("This server has reached the maximum number of active threads. Free up space by archiving a thread.");
        break;
    case Result::TooManyAnnouncementThreads:
        title = tr("Cannot reopen thread");
        text = tr("This server has reached the maximum number of active announcement threads. Free up space by archiving a thread.");
        break;
    case Result::RateLimited:
        text = tr("You are being rate limited.");
        break;
    case Result::Forbidden:
        text = isPost ? tr("This post is archived.") : tr("This thread is archived.");
        break;
    case Result::Reopened:
    case Result::Failed:
        title = tr("Error");
        text = tr("An error occurred, please try again.");
        break;
    }

    auto *box = new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, this);
    box->setTextFormat(Qt::PlainText);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->open();
}

void MainWindow::offerUnpinRetry(Core::Snowflake channelId, Core::Snowflake messageId)
{
    auto *box = new QMessageBox(QMessageBox::Warning, tr("The Pin Is Stuck!"), tr("Discord failed to unpin that message for some reason. Sorry about that."), QMessageBox::Cancel, this);
    QPushButton *retry = box->addButton(tr("Try Again"), QMessageBox::AcceptRole);
    box->setAttribute(Qt::WA_DeleteOnClose);
    const QPointer<Core::ChannelPins> pins(currentInstance ? currentInstance->messages()->pins() : nullptr);
    connect(box, &QMessageBox::buttonClicked, this, [retry, pins, channelId, messageId](QAbstractButton *clicked) {
        if (clicked == retry && pins)
            pins->unpin(channelId, messageId);
    });
    box->open();
}

void MainWindow::openThreadBrowser()
{
    if (!currentInstance || !threadBrowserChannelId.isValid())
        return;

    if (!threadBrowser) {
        threadBrowser = new ThreadBrowserPopup(this);
        connect(threadBrowser, &ThreadBrowserPopup::threadActivated, this,
                &MainWindow::navigateToChannel);
    }

    QString name;
    if (auto ch = currentInstance->getChannel(threadBrowserChannelId); ch && ch->name.hasValue())
        name = ch->name.get();

    threadBrowser->configure(currentInstance, threadBrowserChannelId, name);
    threadBrowser->show();
    threadBrowser->raise();
}

void MainWindow::navigateToChannel(Core::Snowflake channelId)
{
    if (!currentInstance)
        return;
    Core::Snowflake acc = currentInstance->accountId();

    if (!channelTreeModel->findChannelTreeNode(channelId, acc)) {
        auto chOpt = currentInstance->getChannel(channelId);
        if (chOpt && chOpt->isThread())
            channelTreeModel->showTemporaryThread(*chOpt, acc);
    }
    selectChannelInTree(acc, channelId);
}

void MainWindow::jumpToMessageLink(Core::Snowflake channelId, Core::Snowflake messageId)
{
    if (channelId == chatModel->getActiveChannelId()) {
        chatView->jumpToMessage(messageId);
        return;
    }

    pendingLinkJump = { channelId, messageId };
    navigateToChannel(channelId);
}

} // namespace UI
} // namespace Acheron
