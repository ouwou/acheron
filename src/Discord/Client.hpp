#pragma once

#include <QObject>
#include <QNetworkReply>
#include <QHash>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <QUrlQuery>

#include <optional>

#include "Core/Result.hpp"
#include "Core/Snowflake.hpp"
#include "Core/Enums.hpp"
#include "Core/ProxyConfig.hpp"
#include "Core/PendingAttachment.hpp"

#include "Proto/FrecencySettings.hpp"
#include "Proto/UserSettings.hpp"

#include "Gateway.hpp"
#include "GuildRequests.hpp"
#include "HttpClient.hpp"
#include "MessageQueue.hpp"
#include "SettingsPatch.hpp"
#include "ClientIdentity.hpp"

using Acheron::Core::Snowflake;

namespace Acheron {
namespace Discord {

class Client : public QObject
{
    Q_OBJECT
public:
    enum class MessageLoadType {
        Latest,
        History,
        Future,
        Jump,
        Created,
    };
    Q_ENUM(MessageLoadType)

    explicit Client(const QString &token, const QString &gatewayUrl, const QString &baseUrl,
                    const Core::ProxyConfig &proxy, CaptchaResolver *captchaResolver = nullptr,
                    QObject *parent = nullptr);
    ~Client() override;

    void start();
    void stop();

    [[nodiscard]] Core::ConnectionState getState() const;
    [[nodiscard]] const Core::ProxyConfig &getProxy() const { return proxyConfig; }

    using MessagesCallback = std::function<void(const Core::Result<QList<Message>> &)>;
    void fetchLatestMessages(Snowflake channelId, int limit, MessagesCallback callback);
    void fetchHistory(Snowflake channelId, Snowflake beforeId, int limit, MessagesCallback callback);
    void fetchMessagesAfter(Snowflake channelId, Snowflake afterId, int limit, MessagesCallback callback);
    void fetchMessagesAround(Snowflake channelId, Snowflake messageId, int limit, MessagesCallback callback);

    using ProfileCallback = std::function<void(const Core::Result<UserProfile> &)>;
    void fetchUserProfile(Snowflake userId, Snowflake guildId, ProfileCallback callback);

    // empty until its actually fetched
    [[nodiscard]] QString applicationIconHash(Snowflake applicationId);

    void setUserNote(Snowflake userId, const QString &note);

    using DmChannelCallback = std::function<void(const Core::Result<ChannelCreate> &)>;
    void openDmChannel(Snowflake userId, DmChannelCallback callback);

    struct ForumThreadSearchResult
    {
        QList<Channel> threads;
        QHash<Snowflake, Message> firstMessages; // (thread id, starter message)
        bool hasMore = false;
        bool indexNotReady = false; // 202
        int retryAfterSeconds = 0;
    };
    using ForumThreadsCallback = std::function<void(const Core::Result<ForumThreadSearchResult> &)>;
    // "last_message_time" / "creation_time"
    void searchForumThreads(Snowflake forumId, int offset, const QString &sortBy, ForumThreadsCallback callback);

    struct CreatedForumThread
    {
        Channel thread;
        std::optional<Message> starterMessage;
    };
    using ForumThreadCallback = std::function<void(const Core::Result<CreatedForumThread> &)>;
    void createForumThread(Snowflake forumId, const QString &name,
                           const QList<Snowflake> &appliedTags, const QString &content,
                           const QString &nonce,
                           const QList<Core::PendingAttachment> &attachments,
                           ForumThreadCallback callback);

    using ForumPostDataCallback = std::function<void(const Core::Result<QHash<Snowflake, Message>> &)>;
    void fetchForumPostData(Snowflake forumId, const QList<Snowflake> &threadIds, ForumPostDataCallback callback);

    void joinThread(Snowflake threadId);
    void leaveThread(Snowflake threadId);

    struct ThreadListResult
    {
        QList<Channel> threads;
        QList<ThreadMember> members;
        bool hasMore = false;
        bool indexNotReady = false; // 202
        int retryAfterSeconds = 0;
    };
    using ThreadListCallback = std::function<void(const Core::Result<ThreadListResult> &)>;
    void searchThreads(Snowflake channelId, bool archived, int offset, ThreadListCallback callback);

    struct MessagePinsPage
    {
        QList<MessagePin> newestFirst;
        bool hasMore = false;
    };
    using MessagePinsCallback = std::function<void(const Core::Result<MessagePinsPage> &)>;
    void fetchMessagePins(Snowflake channelId, int limit, std::optional<QDateTime> pinnedBefore, MessagePinsCallback callback);

    struct MessageSearchQuery
    {
        QString content;
        Snowflake guildId; // invalid: search the private channel `channelId`
        Snowflake channelId; // in a guild: limit to this channel, or invalid for the whole guild
        QStringList has; // link, image, file, video, embed, sound, sticker, poll
        int offset = 0;
    };
    struct MessageSearchPage
    {
        int totalResults = 0;
        QList<Message> messages; // newest first
        int indexingRetryMs = -1; // >= 0: Discord is still indexing, try again after this long
    };
    static constexpr int MessageSearchPageSize = 25;
    using MessageSearchCallback = std::function<void(const Core::Result<MessageSearchPage> &)>;
    void searchMessages(const MessageSearchQuery &search, MessageSearchCallback callback);

    using RefreshedUrlsCallback = std::function<void(const Core::Result<QHash<QUrl, QUrl>> &)>;
    void refreshAttachmentUrls(const QList<QUrl> &urls, RefreshedUrlsCallback callback);

    void sendMessage(Snowflake channelId, const QString &content, const QString &nonce,
                     Snowflake replyToMessageId = Snowflake::Invalid, bool mentionRepliedUser = true,
                     const QList<Core::PendingAttachment> &attachments = {});
    bool cancelMessageSend(const QString &nonce);
    void editMessage(Snowflake channelId, Snowflake messageId, const QString &content, bool keepReplyUnpinged = false);
    void deleteMessage(Snowflake channelId, Snowflake messageId);
    void suppressEmbeds(Snowflake channelId, Snowflake messageId, qint64 currentFlags);
    using PinCallback = std::function<void(const Core::Result<void> &)>;
    void pinMessage(Snowflake channelId, Snowflake messageId, PinCallback callback);
    void unpinMessage(Snowflake channelId, Snowflake messageId, PinCallback callback);

    enum class ThreadReopenResult {
        Reopened,
        TooManyThreads,
        TooManyAnnouncementThreads,
        RateLimited,
        Forbidden,
        Failed,
    };
    using ThreadReopenCallback = std::function<void(ThreadReopenResult)>;
    void reopenThread(Snowflake threadId, ThreadReopenCallback callback);

    void ackPins(Snowflake channelId, PinCallback callback);

    enum class ReactionLocation {
        HoverBar,
        InlineButton,
        ContextMenu,
        ReactionPicker,
        Message,
    };

    struct ReactionResult
    {
        bool success = false;
        int statusCode = 0;
        int errorCode = 0;
        int retryAfterSeconds = 0;
    };
    using ReactionCallback = std::function<void(const ReactionResult &)>;

    void addReaction(Snowflake channelId, Snowflake messageId, const QString &reactionKey, bool isBurst, ReactionLocation location, ReactionCallback callback);
    void removeReaction(Snowflake channelId, Snowflake messageId, const QString &reactionKey, bool isBurst, ReactionLocation location, std::optional<Snowflake> reactorUnlessMe, ReactionCallback callback);

    struct AckEntry
    {
        Snowflake channelId;
        Snowflake messageId;
        int readStateType = 0;
    };

    void ackMessage(Snowflake channelId, Snowflake messageId, int flags, int lastViewed);
    void ackBulk(const QList<AckEntry> &entries, std::function<void(bool success)> onFinished);

    // every update must say whether the camera is on
    void sendVoiceStateUpdate(Snowflake guildId, Snowflake channelId, bool selfMute, bool selfDeaf, bool selfVideo);

    void sendCallConnect(Snowflake channelId);

    void sendStreamCreate(const StreamKey &channel, const std::optional<QString> &preferredRegion);
    void sendStreamDelete(const QString &streamKey);
    void sendStreamWatch(const QString &streamKey);
    void sendStreamPing(const QString &streamKey);
    void sendStreamSetPaused(const QString &streamKey, bool paused);

    using StreamPreviewCallback = std::function<void(const StreamPreviewLookup &)>;
    void fetchStreamPreview(const QString &streamKey, StreamPreviewCallback callback);
    void uploadStreamPreview(const QString &streamKey, const QString &thumbnail, std::function<void(bool uploaded)> callback);
    void setVoiceConnected(bool connected);

    void restoreHeartbeatSession(const std::optional<HeartbeatSession> &stored);

    void leaveGuild(Snowflake guildId);

    void debugForceReconnect();
    void debugForceReidentify();

    void subscribeToGuildChannel(Snowflake guildId, Snowflake channelId,
                                 const QList<QPair<int, int>> &ranges);
    void ensureSubscriptionByChannel(Snowflake channelId);
    void requestForumUnreads(Snowflake forumId, const QList<QPair<Snowflake, Snowflake>> &threads);
    void requestGuildMembers(Snowflake guildId, const QList<Snowflake> &userIds, bool presences = true);
    void queryGuildMembers(Snowflake guildId, const QString &query, int limit, bool presences = false);

    [[nodiscard]] Snowflake getGuildIdForChannel(Snowflake channelId) const;
    void registerChannelGuild(Snowflake channelId, Snowflake guildId);

    [[nodiscard]] PremiumTier getGuildPremiumTier(Snowflake guildId) const;
    [[nodiscard]] qint64 getMaxUploadSize(Snowflake channelId) const;

    using FrecencyCallback = std::function<void(const Core::Result<Proto::FrecencyUserSettings> &)>;
    void fetchFrecencySettings(FrecencyCallback callback);

    struct FrecencyPatchResult
    {
        bool success = false;
        bool rateLimited = false;
        bool outOfDate = false;
        QString error;
        std::optional<Proto::FrecencyUserSettings> settings; // server state after the patch
    };
    using FrecencyPatchCallback = std::function<void(const FrecencyPatchResult &)>;
    void patchFrecencySettings(const QByteArray &partialProto,
                               std::optional<uint32_t> requiredDataVersion,
                               FrecencyPatchCallback callback);

    [[nodiscard]] const Proto::PreloadedUserSettings &getSettings() const;

    // partialProto holds whole top-level fields, anything missing inside one is reset
    void patchSettings(const QByteArray &partialProto, SettingsPatchCallback callback);
    void sendPresenceUpdate(const UpdatePresence &presence);
    [[nodiscard]] const User &getMe() const;
    [[nodiscard]] bool isPremium() const;

    template <typename T>
    using ResultCallback = std::function<void(const Core::Result<T> &)>;
    using ActionCallback = ResultCallback<void>;

    void fetchReactors(Snowflake channelId, Snowflake messageId, const QString &reactionKey, bool isBurst, int limit, std::optional<Snowflake> after, ResultCallback<QList<User>> callback);

    void fetchGuildProfile(Snowflake guildId, ResultCallback<GuildProfileEdit> callback);
    void modifyGuildProfile(Snowflake guildId, const GuildProfileEdit &edit, ResultCallback<GuildProfileEdit> callback);
    void modifyGuild(Snowflake guildId, const GuildEdit &edit, const QMap<QString, QByteArray> &originalMd5s, ActionCallback callback);
    void deleteGuild(Snowflake guildId, ActionCallback callback);

    void createRole(Snowflake guildId, ResultCallback<Role> callback);
    void modifyRole(Snowflake guildId, Snowflake roleId, const RoleEdit &edit, ActionCallback callback);
    void modifyRolePositions(Snowflake guildId, const QList<QPair<Snowflake, int>> &positions, ActionCallback callback);
    void deleteRole(Snowflake guildId, Snowflake roleId, ActionCallback callback);
    void fetchRoleMemberCounts(Snowflake guildId, ResultCallback<QHash<Snowflake, int>> callback);
    void fetchRoleMemberIds(Snowflake guildId, Snowflake roleId, ResultCallback<QList<Snowflake>> callback);
    void addRoleMembers(Snowflake guildId, Snowflake roleId, const QList<Snowflake> &userIds, ResultCallback<QList<Snowflake>> callback);

    struct MemberSearchPage
    {
        QList<MemberSearchResult> members;
        int totalResultCount = 0;
        std::optional<int> indexingRetryAfterSeconds;
    };
    void searchGuildMembers(Snowflake guildId, const MemberSearchQuery &query, ResultCallback<MemberSearchPage> callback);
    void setMemberRoles(Snowflake guildId, Snowflake userId, const QList<Snowflake> &roleIds,
                        const QList<Snowflake> &added, const QList<Snowflake> &removed, ActionCallback callback);
    void setMemberNickname(Snowflake guildId, Snowflake userId, const QString &nick, ActionCallback callback);
    void setMemberTimeout(Snowflake guildId, Snowflake userId, const QDateTime &until, const std::optional<QString> &reason, ActionCallback callback);
    void kickMember(Snowflake guildId, Snowflake userId, const QString &reason, ActionCallback callback);
    void banMember(Snowflake guildId, Snowflake userId, int deleteMessageSeconds, const QString &reason, ActionCallback callback);
    void unbanMember(Snowflake guildId, Snowflake userId, ActionCallback callback);
    void requestPruneCount(Snowflake guildId, int days, const QList<Snowflake> &includeRoles, ActionCallback callback);
    void pruneMembers(Snowflake guildId, int days, const QList<Snowflake> &includeRoles, ActionCallback callback);
    void setMemberUpdatesSubscription(Snowflake guildId, bool subscribed);

    void fetchBans(Snowflake guildId, Snowflake after, ResultCallback<QList<Ban>> callback);
    void searchBans(Snowflake guildId, const QString &query, const QList<Snowflake> &userIds, ResultCallback<QList<Ban>> callback);

    void fetchGuildInvites(Snowflake guildId, ResultCallback<QList<Invite>> callback);
    void createInvite(Snowflake channelId, int maxAgeSeconds, int maxUses, bool temporary, ResultCallback<Invite> callback);
    void revokeInvite(const QString &code, ActionCallback callback);
    void setIncidentActions(Snowflake guildId, const QDateTime &invitesDisabledUntil, const QDateTime &dmsDisabledUntil,
                            std::optional<int> lockdownHours, ActionCallback callback);

    void fetchGuildEmojis(Snowflake guildId, ResultCallback<QList<Emoji>> callback);
    void createGuildEmoji(Snowflake guildId, const QString &name, const QString &imageDataUri, const QByteArray &originalMd5, ResultCallback<Emoji> callback);
    void renameGuildEmoji(Snowflake guildId, Snowflake emojiId, const QString &name, ActionCallback callback);
    void deleteGuildEmoji(Snowflake guildId, Snowflake emojiId, ActionCallback callback);

    void fetchGuildStickers(Snowflake guildId, ResultCallback<QList<Sticker>> callback);
    void createGuildSticker(Snowflake guildId, const QString &name, const QString &tags, const QString &description,
                            const FileUpload &file, const QByteArray &originalMd5, ResultCallback<Sticker> callback);
    void modifyGuildSticker(Snowflake guildId, Snowflake stickerId, const QString &name, const QString &tags,
                            const QString &description, ActionCallback callback);
    void deleteGuildSticker(Snowflake guildId, Snowflake stickerId, ActionCallback callback);

    struct AuditLogQuery
    {
        static constexpr int PageSize = 50;
        Snowflake before;
        Snowflake userId;
        std::optional<AuditLogAction> actionType;
    };
    void fetchAuditLog(Snowflake guildId, const AuditLogQuery &query, ResultCallback<AuditLog> callback);

signals:
    void stateChanged(Core::ConnectionState state);
    void ready(const Ready &data);
    void readySupplemental(const ReadySupplemental &data);
    void messageCreated(const Message &msg);
    void messageUpdated(const Message &msg);
    void messageDeleted(const MessageDelete &event);
    void typingStart(const TypingStart &event);
    void channelCreated(const ChannelCreate &event);
    void channelUpdated(const ChannelUpdate &event);
    void channelDeleted(const ChannelDelete &event);
    void channelPinsUpdated(const ChannelPinsUpdate &event);
    void channelPinsAcked(const ChannelPinsAck &event);
    void threadCreated(const ChannelCreate &event);
    void threadUpdated(const ChannelUpdate &event);
    void threadDeleted(const ThreadDelete &event);
    void threadListSync(const ThreadListSync &event);
    void threadMemberUpdated(const ThreadMemberUpdate &event);
    void threadMembersUpdated(const ThreadMembersUpdate &event);
    void forumUnreads(const ForumUnreads &event);
    void guildCreated(const GatewayGuild &guild);
    void guildUpdated(const Guild &guild);
    void guildDeleted(const GuildDelete &event);
    void guildMembersChunk(const GuildMembersChunk &chunk);
    void guildMemberAdded(const GuildMemberAdd &event);
    void guildMemberUpdated(const GuildMemberUpdate &event);
    void guildMemberRemoved(const GuildMemberRemove &event);
    void guildRoleCreated(const GuildRoleCreate &event);
    void guildRoleUpdated(const GuildRoleUpdate &event);
    void guildRoleDeleted(const GuildRoleDelete &event);
    void roleMemberCountChanged(Snowflake guildId, Snowflake roleId, int delta);
    void guildEmojisUpdated(const GuildEmojisUpdate &event);
    void guildStickersUpdated(const GuildStickersUpdate &event);
    void guildBanAdded(const GuildBanEvent &event);
    void guildBanRemoved(const GuildBanEvent &event);
    void inviteCreated(const Invite &invite);
    void inviteRevoked(const QString &code);
    void guildPruneUpdated(const GuildPruneUpdate &event);
    void messageAcked(const MessageAck &event);
    void messageReactionAdd(const MessageReactionAdd &event);
    void messageReactionAddMany(const MessageReactionAddMany &event);
    void messageReactionRemove(const MessageReactionRemove &event);
    void messageReactionRemoveAll(const MessageReactionRemoveAll &event);
    void messageReactionRemoveEmoji(const MessageReactionRemoveEmoji &event);
    void userGuildSettingsUpdated(const UserGuildSettings &settings);
    void notificationSettingsUpdated(const NotificationSettings &settings);
    void guildMemberListUpdate(const GuildMemberListUpdate &event);
    void voiceStateUpdated(const VoiceState &event);
    void voiceServerUpdated(const VoiceServerUpdate &event);
    void callCreated(const CallCreate &event);
    void callUpdated(const CallUpdate &event);
    void callDeleted(const CallDelete &event);
    void streamCreated(const StreamCreate &event);
    void streamServerUpdated(const StreamServerUpdate &event);
    void streamUpdated(const StreamUpdate &event);
    void streamDeleted(const StreamDelete &event);
    void relationshipAdded(const Relationship &event);
    void relationshipUpdated(const RelationshipPartial &event);
    void relationshipRemoved(const RelationshipPartial &event);
    void userNoteUpdated(const UserNoteUpdate &event);
    void userSettingsProtoUpdated(const UserSettingsProtoUpdate &event);
    void frecencySettingsReceived(const Proto::FrecencyUserSettings &settings);
    void settingsChanged();
    void applicationIconResolved(Snowflake applicationId);
    void presenceUpdated(const Presence &event);
    void presencesReplaced(const QList<Presence> &presences);
    void sessionsReplaced(const QList<UserSession> &sessions);
    void messageSendFailed(const QString &nonce, const QString &error);
    void guildLeaveFailed(Core::Snowflake guildId, const QString &error);
    void attachmentUploadProgress(const QString &nonce, int fileIndex, qint64 sent, qint64 total);

    void reconnecting(int attempt);
    void resumed();
    void errorOccurred(const QString &errorStr);
    void authenticationFailed();
    void heartbeatSessionChanged(const HeartbeatSession &session);

private slots:
    void onConnected();
    void onHeartbeatSessionTimer();
    void onDisconnected(CloseCode code, const QString &reason);

    void onGatewayReady(const Ready &data);
    void onGatewayReadySupplemental(const ReadySupplemental &data);
    void onGatewayMessageCreate(const Message &msg);
    void onGatewayMessageUpdate(const Message &msg);
    void onGatewayMessageDelete(const MessageDelete &event);
    void onGatewayChannelCreate(const ChannelCreate &event);
    void onGatewayChannelUpdate(const ChannelUpdate &event);
    void onGatewayChannelDelete(const ChannelDelete &event);
    void onGatewayChannelPinsUpdate(const ChannelPinsUpdate &event);
    void onGatewayChannelPinsAck(const ChannelPinsAck &event);
    void onGatewayThreadCreate(const ChannelCreate &event);
    void onGatewayThreadUpdate(const ChannelUpdate &event);
    void onGatewayThreadDelete(const ThreadDelete &event);
    void onGatewayThreadListSync(const ThreadListSync &event);
    void onGatewayGuildCreate(const GatewayGuild &guild);
    void onGatewayGuildUpdate(const Guild &guild);
    void onGatewayGuildDelete(const GuildDelete &event);
    void onGatewayGuildRoleCreate(const GuildRoleCreate &event);
    void onGatewayGuildRoleUpdate(const GuildRoleUpdate &event);
    void onGatewayGuildRoleDelete(const GuildRoleDelete &event);
    void onGatewayUserSettingsProtoUpdate(const UserSettingsProtoUpdate &event);

private:
    void fetchMessages(Snowflake channelId, QUrlQuery query, int limit, MessagesCallback callback);
    void indexGuildMappings(const GatewayGuild &guild);
    void replaceSettings(Proto::PreloadedUserSettings updated);
    void applyDiscordLocale();
    void updateActiveState();
    void syncHeartbeatSession();
    void removeGuildMappings(Snowflake guildId);

    struct UploadState
    {
        Snowflake channelId;
        QString nonce;
        QList<Core::PendingAttachment> attachments;
        QStringList uploadFilenames;
        QList<bool> uploaded;
        int remaining = 0;
        bool failed = false;
        std::shared_ptr<std::atomic<bool>> cancelFlag;

        std::function<void(const QJsonArray &attachmentsJson)> onUploaded;
        std::function<void(const QString &error)> onFailed;
    };

    void setState(Core::ConnectionState state);
    void uploadAttachmentsAndSend(const std::shared_ptr<UploadState> &state);
    void finishUpload(const std::shared_ptr<UploadState> &state);
    void failUpload(const std::shared_ptr<UploadState> &state, const QString &error);
    void postForumThread(Snowflake forumId, const QString &name,
                         const QList<Snowflake> &appliedTags,
                         const QJsonObject &message,
                         ForumThreadCallback callback);
    void cleanupUploadedSlots(const std::shared_ptr<UploadState> &state);
    void settleUpload(const std::shared_ptr<UploadState> &state);

    HttpCallback applyThen(std::function<void(const QJsonDocument &)> apply, HttpCallback finish);
    HttpCallback memberUpdateHandler(Snowflake guildId, const char *what, ActionCallback callback);
    HttpCallback memberRemovalHandler(Snowflake guildId, Snowflake userId, const char *what, ActionCallback callback);

private:
    Core::ConnectionState state = Core::ConnectionState::Disconnected;

    QString baseUrl;
    Core::ProxyConfig proxyConfig;
    QString token;

    ClientIdentity identity;
    HttpClient *httpClient;
    MessageQueue *messageQueue;
    Gateway *gateway;

    QHash<Snowflake, Snowflake> channelToGuild; // todo prob move this somewhere or just a cache
    QHash<Snowflake, PremiumTier> guildPremiumTiers;
    QSet<Snowflake> subscribedGuilds;
    QHash<QString, std::shared_ptr<UploadState>> activeUploads; // by nonce

    QHash<Snowflake, QString> applicationIcons;
    QSet<Snowflake> applicationIconRequests;

    Proto::PreloadedUserSettings settings;
    User me;

    bool appFocused = true;
    bool voiceConnected = false;
    QTimer *heartbeatSessionTimer;
};

#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
inline uint qHash(Client::MessageLoadType type, uint seed = 0) noexcept
{
    return ::qHash(static_cast<int>(type), seed);
}
#endif

} // namespace Discord
} // namespace Acheron