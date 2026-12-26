#include "ClientInstance.hpp"
#include "ReadStateManager.hpp"
#ifndef ACHERON_NO_VOICE
#include "Core/Audio/VoiceManager.hpp"
#endif

#include <algorithm>

#include <QPointer>
#include <QSet>
#include <QTimer>

#include "Core/Logging.hpp"
#include "ForumManager.hpp"
#include "Calls/CallStore.hpp"
#include "Streams/StreamManager.hpp"
#include "Streams/StreamPreviews.hpp"
#ifdef ACHERON_HAVE_VIDEO
#include "Streams/StreamBroadcaster.hpp"
#include "Streams/StreamWatcher.hpp"
#include "Video/CameraSender.hpp"
#endif
#include "Discord/Enums.hpp"
#include "Storage/DatabaseManager.hpp"
#include "Storage/GuildRepository.hpp"
#include "Storage/ChannelRepository.hpp"
#include "Storage/RoleRepository.hpp"
#include "Storage/MemberRepository.hpp"
#include "Storage/Transaction.hpp"

namespace Acheron {
namespace Core {

namespace {

void removeBanOf(QList<Discord::Ban> &bans, Snowflake userId)
{
    bans.erase(std::remove_if(bans.begin(), bans.end(), [userId](const Discord::Ban &ban) { return ban.user->id.get() == userId; }), bans.end());
}

void removeInvite(QList<Discord::Invite> &invites, const QString &code)
{
    invites.erase(std::remove_if(invites.begin(), invites.end(), [&code](const Discord::Invite &invite) { return invite.code.get() == code; }), invites.end());
}

} // namespace

ClientInstance::ClientInstance(const AccountInfo &info,
                               Discord::CaptchaResolver *captchaResolver,
                               QObject *parent)
    : QObject(parent),
      account(info),
      roleRepo(info.id),
      guildRepo(info.id),
      channelRepo(info.id),
      memberRepo(info.id)
{
    client = new Discord::Client(info.token, info.gatewayUrl, info.restUrl, info.proxy, captchaResolver, this);
    connect(client, &Discord::Client::heartbeatSessionChanged, this, &ClientInstance::onHeartbeatSessionChanged);
    client->restoreHeartbeatSession(accountRepo.getHeartbeatSession(info.id));

    Storage::DatabaseManager::instance().openCacheDatabase(info.id);

    userManager = new UserManager(info.id, this);
    messageManager = new MessageManager(info.id, client, userManager, this);
    messageManager->setChannelLinkResolver([this](const Markdown::ChannelLinkRef &ref) {
        return channelLinkParts(ref);
    });
    messageManager->setRoleResolver([this](Snowflake roleId, Snowflake sourceChannelId) -> std::optional<Markdown::RoleMention> {
        const Snowflake guildId = client->getGuildIdForChannel(sourceChannelId);
        if (!guildId.isValid())
            return std::nullopt;
        auto role = roleRepo.getRole(guildId, roleId);
        if (!role || !role->name.hasValue())
            return std::nullopt;
        return Markdown::RoleMention{ role->name.get(), role->color.valueOr(0) };
    });

    permissionManager = new PermissionManager(info.id, this);
    messageManager->pins()->setThreadReopenRule([this](Snowflake channelId) {
        const std::optional<Discord::Channel> thread = getChannel(channelId);
        if (!thread || !thread->isThread() || !thread->isArchived())
            return false;
        const bool locked = thread->threadMetadata->locked.valueOr(false);
        const Snowflake permissionChannel = thread->parentId.hasValue() ? thread->parentId.get() : channelId;
        return !locked || permissionManager->hasChannelPermission(accountId(), permissionChannel, Discord::Permission::MANAGE_THREADS);
    });
    readStateManager = new ReadStateManager(info.id, permissionManager, this);
    forumManager = new ForumManager(client, channelRepo, readStateManager, this);
    memberListManager = new MemberListManager(channelRepo, roleRepo, this);
    relationshipManager = new RelationshipManager(this);
    userManager->setRelationshipManager(relationshipManager);
    presenceManager = new PresenceManager(this);
    emojiManager = new EmojiManager(client, this, this);
    favoriteGifManager = new FavoriteGifs(client, this);
    ownStatusManager = new OwnStatus(
            { [this](const Discord::UpdatePresence &presence) { client->sendPresenceUpdate(presence); },
              [this](const QByteArray &patch, Discord::SettingsPatchCallback done) { client->patchSettings(patch, std::move(done)); },
              [this](Snowflake emojiId) { return customStatusEmoji(emojiId); } },
            this);
    messageManager->setEmojiManager(emojiManager);

    callStore = new CallStore(this);
    connect(client, &Discord::Client::callCreated, this, &ClientInstance::onCallCreated);
    connect(client, &Discord::Client::callUpdated, callStore, &CallStore::handleCallUpdate);
    connect(client, &Discord::Client::callDeleted, this, &ClientInstance::onCallDeleted);

    streamManager = new StreamManager(this);
    connect(client, &Discord::Client::streamCreated, streamManager, &StreamManager::handleStreamCreate);
    connect(client, &Discord::Client::streamServerUpdated, streamManager, &StreamManager::handleStreamServerUpdate);
    connect(client, &Discord::Client::streamUpdated, streamManager, &StreamManager::handleStreamUpdate);
    connect(client, &Discord::Client::streamDeleted, streamManager, &StreamManager::handleStreamDelete);
    streamPreviewCache = new StreamPreviews(
            [this](const QString &streamKey, std::function<void(const Discord::StreamPreviewLookup &)> done) {
                client->fetchStreamPreview(streamKey, std::move(done));
            },
            this);
#ifndef ACHERON_NO_VOICE
    voiceManager = new Audio::VoiceManager(info.id, info.proxy, this);
    connect(voiceManager, &Audio::VoiceManager::voiceConnected, this, &ClientInstance::onVoiceConnected);
    connect(voiceManager, &Audio::VoiceManager::voiceDisconnected, this, &ClientInstance::onVoiceDisconnected);
    connect(voiceManager, &Audio::VoiceManager::selfAudioToggled, this, &ClientInstance::onSelfAudioToggled);
    connect(voiceManager, &Audio::VoiceManager::speakingChanged, this, [this](bool speaking) {
        if (speaking)
            ownStatusManager->noteActivity();
    });
    voiceManager->setChannelKindLookup([this](Snowflake channelId) {
        Audio::VoiceChannelKind kind;
        const std::optional<Discord::Channel> channel = getChannel(channelId);
        if (!channel)
            return kind;
        kind.stage = channel->type.get() == Discord::ChannelType::GUILD_STAGE_VOICE;
        if (channel->guildId.hasValue()) {
            const std::optional<Discord::Guild> guild = getGuild(channel->guildId.get());
            kind.afk = guild && guild->afkChannelId.hasValue() && guild->afkChannelId.get() == channelId;
        }
        return kind;
    });
#endif
#ifdef ACHERON_HAVE_VIDEO
    streamWatch = new StreamWatcher(client, streamManager, voiceManager, this);
    streamBroadcast = new StreamBroadcaster(client, streamManager, voiceManager, [this] { return screenShareTerms(); }, this);
    cameraSend = new CameraSender(client, voiceManager, streamBroadcast, [this] { return screenShareTerms().allowed; }, this);
#endif

    connect(client, &Discord::Client::stateChanged, this, &ClientInstance::stateChanged);
    connect(client, &Discord::Client::reconnecting, this, &ClientInstance::reconnecting);
    connect(client, &Discord::Client::authenticationFailed, this,
            [this]() { emit authenticationFailed(account); });

    connect(client, &Discord::Client::ready, this, [this](const Discord::Ready &ready) {
        gatewaySessionId = ready.sessionId;
        applyMessageTimeFormat();
#ifndef ACHERON_NO_VOICE
        voiceManager->setGatewaySessionId(gatewaySessionId);
#endif
        callStore->reset();
#ifdef ACHERON_HAVE_VIDEO
        streamWatch->reset();
        streamBroadcast->reset();
        cameraSend->reset();
#endif
        streamManager->reset();
        streamPreviewCache->clear();
        connectSelectedCall(CallConnect::Always);

        QString connName = Storage::DatabaseManager::instance().getCacheConnectionName(account.id);
        QSqlDatabase db = QSqlDatabase::database(connName);

        account.username = ready.user->username;
        account.displayName = ready.user->globalName;
        account.avatar = ready.user->avatar;

        QList<Snowflake> guildIds;
        guildIds.reserve(ready.guilds->size());

        permissionManager->setSelfMfaEnabled(ready.user->mfaEnabled.valueOr(true));

        Storage::Transaction txn(db);
        for (size_t i = 0; i < ready.guilds->size(); i++) {
            const auto &guild = ready.guilds->at(i);
            const QList<Discord::Member> *members = ready.mergedMembers.hasValue() ? &ready.mergedMembers->at(i) : nullptr;
            saveGuild(guild, members, ready.user->id.get(), db);
            guildIds.append(guild.properties->id);
        }

        userManager->saveUser(ready.user);

        if (ready.users.hasValue())
            userManager->saveUsers(ready.users.get());

        if (ready.relationships.hasValue())
            relationshipManager->loadFromReady(ready.relationships.get());
        userManager->loadNotesFromReady(ready.notes.get());

        if (ready.privateChannels.hasValue()) {
            for (const auto &channel : ready.privateChannels.get()) {
                channelRepo.saveChannel(channel, db);

                QList<Core::Snowflake> recipientIds;
                if (channel.recipients.hasValue()) {
                    for (const auto &user : channel.recipients.get()) {
                        userManager->saveUser(user);
                        recipientIds.append(user.id.get());
                    }
                } else if (channel.recipientIds.hasValue()) {
                    recipientIds = channel.recipientIds.get();
                }

                if (!recipientIds.isEmpty())
                    channelRepo.saveChannelRecipients(channel.id.get(), recipientIds, db);
            }
        }

        txn.commit();

        presenceManager->setSelfUserId(ready.user->id.get());
        presenceManager->setSelfSessionId(gatewaySessionId);
        presenceManager->reset();
        if (ready.mergedPresences.hasValue())
            presenceManager->loadMergedPresences(ready.mergedPresences.get(), guildIds);

        readStateManager->loadFromReady(
                ready.readState.hasValue() ? ready.readState.get()
                                           : QList<Discord::ReadStateEntry>{},
                ready.userGuildSettings.hasValue() ? ready.userGuildSettings.get()
                                                   : QList<Discord::UserGuildSettings>{},
                ready.notificationSettings.hasValue() && ready.notificationSettings->flags.hasValue()
                        ? ready.notificationSettings->flags.get()
                        : 0);

        for (const auto &guild : ready.guilds.get())
            initGuildReadState(guild);

        forumManager->loadFromReady(ready.guilds.get());

        if (ready.privateChannels.hasValue()) {
            for (const auto &channel : ready.privateChannels.get())
                readStateManager->registerPrivateChannel(channel);
        }

        ownStatusManager->handleReady(client->getSettings());

        emit detailsUpdated(account);
        emit this->ready(ready);
    });

    connect(client, &Discord::Client::readySupplemental, this,
            [this](const Discord::ReadySupplemental &data) {
                QString connName =
                        Storage::DatabaseManager::instance().getCacheConnectionName(account.id);
                QSqlDatabase db = QSqlDatabase::database(connName);

                Storage::Transaction txn(db);

                for (size_t i = 0; i < data.mergedMembers->size(); i++) {
                    const auto &guild = data.guilds->at(i);
                    const auto &members = data.mergedMembers->at(i);

                    for (const auto &member : members)
                        memberRepo.saveMember(guild.id, member.userId.get(), member);
                }

                txn.commit();

                if (data.mergedPresences.hasValue()) {
                    QList<Snowflake> guildIds;
                    guildIds.reserve(data.guilds->size());
                    for (const auto &guild : data.guilds.get())
                        guildIds.append(guild.id.get());
                    presenceManager->loadMergedPresences(data.mergedPresences.get(), guildIds);
                }

#ifndef ACHERON_NO_VOICE
                QList<Discord::VoiceState> voiceStates;
                for (const auto &guild : data.guilds.get()) {
                    if (!guild.voiceStates.hasValue())
                        continue;
                    for (auto vs : guild.voiceStates.get()) {
                        if (!vs.guildId.hasValue())
                            vs.guildId = guild.id.get();
                        voiceStates.append(vs);
                    }
                }
                voiceManager->handleVoiceStates(voiceStates);
#endif
            });

    connect(client, &Discord::Client::messageCreated, messageManager, &MessageManager::onMessageCreated);
    connect(client, &Discord::Client::messageUpdated, messageManager, &MessageManager::onMessageUpdated);
    connect(client, &Discord::Client::messageDeleted, messageManager, &MessageManager::onMessageDeleted);
    connect(client, &Discord::Client::messageSendFailed, messageManager, &MessageManager::onMessageSendFailed);
    connect(client, &Discord::Client::attachmentUploadProgress, messageManager, &MessageManager::attachmentUploadProgress);
    connect(client, &Discord::Client::messageReactionAdd, messageManager, &MessageManager::onReactionAdd);
    connect(client, &Discord::Client::messageReactionAddMany, messageManager, &MessageManager::onReactionAddMany);
    connect(client, &Discord::Client::messageReactionRemove, messageManager, &MessageManager::onReactionRemove);
    connect(client, &Discord::Client::messageReactionRemoveAll, messageManager, &MessageManager::onReactionRemoveAll);
    connect(client, &Discord::Client::messageReactionRemoveEmoji, messageManager, &MessageManager::onReactionRemoveEmoji);
    connect(client, &Discord::Client::relationshipAdded, relationshipManager, &RelationshipManager::onRelationshipAdded);
    connect(client, &Discord::Client::relationshipUpdated, relationshipManager, &RelationshipManager::onRelationshipUpdated);
    connect(client, &Discord::Client::relationshipRemoved, relationshipManager, &RelationshipManager::onRelationshipRemoved);
    connect(client, &Discord::Client::userNoteUpdated, this,
            [this](const Discord::UserNoteUpdate &event) {
                if (event.id.hasValue() && event.note.hasValue())
                    userManager->setCachedNote(event.id.get(), event.note.get());
            });

    connect(client, &Discord::Client::ready, emojiManager, &EmojiManager::onReady);
    connect(client, &Discord::Client::guildEmojisUpdated, emojiManager, &EmojiManager::onGuildEmojisUpdated);
    connect(client, &Discord::Client::userSettingsProtoUpdated, emojiManager, &EmojiManager::onUserSettingsProtoUpdated);
    connect(client, &Discord::Client::frecencySettingsReceived, emojiManager, &EmojiManager::onFrecencySettingsReceived);
    connect(client, &Discord::Client::userSettingsProtoUpdated, favoriteGifManager, &FavoriteGifs::onUserSettingsProtoUpdated);
    connect(client, &Discord::Client::frecencySettingsReceived, favoriteGifManager, &FavoriteGifs::onFrecencySettingsReceived);

    connect(client, &Discord::Client::settingsChanged, this, &ClientInstance::applyMessageTimeFormat);
    connect(client, &Discord::Client::settingsChanged, this, [this]() { ownStatusManager->handleSettingsChanged(client->getSettings()); });
    connect(client, &Discord::Client::resumed, ownStatusManager, &OwnStatus::handleResumed);
    connect(client, &Discord::Client::reconnecting, ownStatusManager, &OwnStatus::handleReconnecting);
    connect(client, &Discord::Client::guildEmojisUpdated, ownStatusManager, &OwnStatus::updatePresence);
    connect(ownStatusManager, &OwnStatus::changed, this, [this]() { presenceManager->applyOwnStatus(*ownStatusManager); });

    connect(client, &Discord::Client::presenceUpdated, presenceManager, &PresenceManager::onPresenceUpdate);
    connect(client, &Discord::Client::presencesReplaced, presenceManager, &PresenceManager::onPresencesReplace);
    connect(client, &Discord::Client::sessionsReplaced, presenceManager, &PresenceManager::onSessionsReplace);
    connect(client, &Discord::Client::guildCreated, presenceManager, &PresenceManager::onGuildCreated);
    connect(client, &Discord::Client::guildMembersChunk, presenceManager, &PresenceManager::onGuildMembersChunk);

    connect(client, &Discord::Client::guildCreated, this, &ClientInstance::onGuildCreated);
    connect(client, &Discord::Client::guildCreated, ownStatusManager, &OwnStatus::updatePresence);
    connect(client, &Discord::Client::guildUpdated, this, &ClientInstance::onGuildUpdated);
    connect(client, &Discord::Client::guildDeleted, this, &ClientInstance::onGuildDeleted);
    connect(client, &Discord::Client::channelCreated, this, &ClientInstance::onChannelCreated);
    connect(client, &Discord::Client::channelUpdated, this, &ClientInstance::onChannelUpdated);
    connect(client, &Discord::Client::channelRecipientAdded, this,
            [this](const Discord::ChannelRecipientUpdate &event) { onChannelRecipientChanged(event, true); });
    connect(client, &Discord::Client::channelRecipientRemoved, this,
            [this](const Discord::ChannelRecipientUpdate &event) { onChannelRecipientChanged(event, false); });
    connect(client, &Discord::Client::channelDeleted, this, &ClientInstance::onChannelDeleted);
    connect(client, &Discord::Client::guildRoleCreated, this, &ClientInstance::onGuildRoleCreated);
    connect(client, &Discord::Client::guildRoleUpdated, this, &ClientInstance::onGuildRoleUpdated);
    connect(client, &Discord::Client::guildRoleDeleted, this, &ClientInstance::onGuildRoleDeleted);
    connect(client, &Discord::Client::guildMembersChunk, this, &ClientInstance::onGuildMembersChunk);
    connect(client, &Discord::Client::guildMemberAdded, this, &ClientInstance::onGuildMemberAdded);
    connect(client, &Discord::Client::guildMemberUpdated, this, &ClientInstance::onGuildMemberUpdate);
    connect(client, &Discord::Client::guildMemberRemoved, this, &ClientInstance::onGuildMemberRemoved);
    connect(client, &Discord::Client::guildBanAdded, this, &ClientInstance::onGuildBanAdded);
    connect(client, &Discord::Client::guildBanRemoved, this, &ClientInstance::onGuildBanRemoved);
    connect(client, &Discord::Client::inviteCreated, this, &ClientInstance::onInviteCreated);
    connect(client, &Discord::Client::inviteRevoked, this, &ClientInstance::onInviteRevoked);
    connect(client, &Discord::Client::guildMemberListUpdate, presenceManager, &PresenceManager::onGuildMemberListUpdate);
    connect(client, &Discord::Client::guildMemberListUpdate, memberListManager, &MemberListManager::handleMemberListUpdate);
    connect(client, &Discord::Client::guildMemberListUpdate, this, &ClientInstance::onGuildMemberListUpdate);
    connect(memberListManager, &MemberListManager::subscriptionRequested, client, &Discord::Client::subscribeToGuildChannel);
    connect(messageManager, &MessageManager::messagesReceived, this, &ClientInstance::onMessagesReceived);
    connect(messageManager, &MessageManager::membersLearnedFromMessage, this, &ClientInstance::membersUpdated);

    connect(client, &Discord::Client::messageAcked, readStateManager, &ReadStateManager::onMessageAck);
    connect(client, &Discord::Client::channelPinsUpdated, readStateManager, &ReadStateManager::onChannelPinsUpdate);
    connect(client, &Discord::Client::channelPinsAcked, readStateManager, &ReadStateManager::onChannelPinsAck);
    connect(client, &Discord::Client::userGuildSettingsUpdated, readStateManager, &ReadStateManager::onUserGuildSettingsUpdate);
    connect(client, &Discord::Client::notificationSettingsUpdated, readStateManager, &ReadStateManager::onNotificationSettingsUpdate);

    connect(client, &Discord::Client::messageCreated, this, &ClientInstance::onMessageCreated);

    connect(client, &Discord::Client::threadCreated, forumManager, &ForumManager::onThreadCreated);
    connect(client, &Discord::Client::threadUpdated, forumManager, &ForumManager::onThreadUpdated);
    connect(client, &Discord::Client::threadDeleted, forumManager, &ForumManager::onThreadDeleted);
    connect(client, &Discord::Client::threadListSync, forumManager, &ForumManager::onThreadListSync);
    connect(client, &Discord::Client::threadMemberUpdated, forumManager, &ForumManager::onThreadMemberUpdate);
    connect(client, &Discord::Client::forumUnreads, forumManager, &ForumManager::onForumUnreads);
    connect(client, &Discord::Client::messageCreated, forumManager, &ForumManager::onMessageCreated);

    connect(client, &Discord::Client::threadCreated, this, &ClientInstance::onThreadCreated);
    connect(client, &Discord::Client::threadUpdated, this, &ClientInstance::onThreadUpdated);
    connect(client, &Discord::Client::threadDeleted, this, &ClientInstance::onThreadDeleted);
    connect(client, &Discord::Client::threadListSync, this, &ClientInstance::onThreadListSync);
    connect(client, &Discord::Client::threadMemberUpdated, this, &ClientInstance::onThreadMemberUpdate);
    connect(client, &Discord::Client::threadMembersUpdated, this, &ClientInstance::onThreadMembersUpdate);

    connect(forumManager, &ForumManager::badgeChanged, this, &ClientInstance::forumBadgeChanged);
    connect(forumManager, &ForumManager::joinedPostsChanged, this, &ClientInstance::forumJoinedPostsChanged);

    connect(readStateManager, &ReadStateManager::readStateUpdated, this, &ClientInstance::readStateChanged);
    connect(readStateManager, &ReadStateManager::guildSettingsUpdated, this, &ClientInstance::guildSettingsChanged);

    connect(readStateManager, &ReadStateManager::ackRequested, this, &ClientInstance::handleAckRequest);
    connect(readStateManager, &ReadStateManager::bulkAckRequested, this, &ClientInstance::handleBulkAckRequest);
    connect(readStateManager, &ReadStateManager::pinsAckRequested, this, &ClientInstance::handlePinsAckRequest);
    connect(readStateManager, &ReadStateManager::pinsReadStateChanged, this, &ClientInstance::pinsReadStateChanged);

    connect(client, &Discord::Client::voiceStateUpdated, this, &ClientInstance::onVoiceStateUpdated);

#ifndef ACHERON_NO_VOICE
    connect(client, &Discord::Client::voiceServerUpdated, this,
            [this](const Discord::VoiceServerUpdate &event) {
                qCInfo(LogVoice) << "VOICE_SERVER_UPDATE: guild" << event.guildId.get()
                                 << "endpoint" << (event.endpoint.isNull() ? "null" : event.endpoint.get())
                                 << "token" << event.token.get().left(8) + "...";

                voiceManager->handleVoiceServerUpdate(event);
            });
#endif
}

void ClientInstance::onVoiceStateUpdated(const Discord::VoiceState &event)
{
    qCInfo(LogVoice) << "VOICE_STATE_UPDATE: user" << event.userId.get()
                     << "channel" << (event.channelId.isNull() ? 0 : static_cast<quint64>(event.channelId.get()))
                     << "session" << event.sessionId.get()
                     << "mute" << event.selfMute.get()
                     << "deaf" << event.selfDeaf.get();

    if (event.userId.get() == account.id) {
        const bool left = !event.channel().isValid();
        const bool heldByThisSession = event.isHeldBy(gatewaySessionId);

        // only a voice state this gateway session holds puts this client in voice
        const bool takenByAnotherSession = !heldByThisSession && !left && currentVoiceChannelId.isValid();

        if (heldByThisSession && !left) {
            currentVoiceChannelId = event.channelId.get();
            currentVoiceGuildId = event.guildId.hasValue() ? event.guildId.get() : Snowflake::Invalid;
            emit voiceStateChanged(currentVoiceChannelId, currentVoiceGuildId);
        } else if (heldByThisSession || takenByAnotherSession) {
            currentVoiceChannelId = Snowflake::Invalid;
            currentVoiceGuildId = Snowflake::Invalid;
            emit voiceStateChanged(currentVoiceChannelId, currentVoiceGuildId);
        }
    }

    if (!event.selfStream.valueOr(false))
        streamPreviewCache->forgetOwner(event.userId.get());

#ifndef ACHERON_NO_VOICE
    voiceManager->handleVoiceStateUpdate(event);
#endif
}

void ClientInstance::onCallCreated(const Discord::CallCreate &event)
{
    callStore->handleCallCreate(event);

    if (!event.voiceStates.hasValue())
        return;

    for (Discord::VoiceState state : event.voiceStates.get()) {
        if (!state.channel().isValid())
            state.channelId = event.channelId.get();
        onVoiceStateUpdated(state);
    }
}

void ClientInstance::onCallDeleted(const Discord::CallDelete &event)
{
    callStore->handleCallDelete(event);
#ifndef ACHERON_NO_VOICE
    voiceManager->forgetChannelVoiceStates(event.channelId.get());
#endif
}

void ClientInstance::noteChannelSelected(Snowflake channelId)
{
    selectedChannelId = channelId;
    connectSelectedCall(CallConnect::OncePerChannel);
}

void ClientInstance::connectSelectedCall(CallConnect rule)
{
    if (!selectedChannelId.isValid() || gatewaySessionId.isEmpty())
        return;

    const auto channel = getChannel(selectedChannelId);
    if (!channel || (channel->type != Discord::ChannelType::DM && channel->type != Discord::ChannelType::GROUP_DM))
        return;

    if (callStore->claimConnect(selectedChannelId, rule))
        client->sendCallConnect(selectedChannelId);
}

void ClientInstance::onVoiceConnected()
{
    client->setVoiceConnected(true);
}

void ClientInstance::onVoiceDisconnected()
{
    client->setVoiceConnected(false);
}

void ClientInstance::onSelfAudioToggled()
{
    if (isInVoice())
        sendOwnVoiceState(currentVoiceGuildId, currentVoiceChannelId);
}

void ClientInstance::onHeartbeatSessionChanged(const Discord::HeartbeatSession &session)
{
    accountRepo.updateHeartbeatSession(account.id, session);
}

void ClientInstance::saveGuild(const Discord::GatewayGuild &guild, const QList<Discord::Member> *members, Snowflake myId, QSqlDatabase &db)
{
    Snowflake guildId = guild.properties->id.get();

    const Discord::Member *me = nullptr;
    if (members) {
        for (const auto &member : *members) {
            Snowflake memberId = member.userId.hasValue()
                                         ? member.userId.get()
                                         : (member.user.hasValue() ? member.user->id.get()
                                                                   : Snowflake::Invalid);
            if (!memberId.isValid())
                continue;
            if (member.user.hasValue())
                userManager->saveUser(member.user.get());
            memberRepo.saveMember(guildId, memberId, member);
            if (memberId == myId)
                me = &member;
        }
    }

    if (me && guild.roles.hasValue() && guild.channels.hasValue())
        permissionManager->precomputeGuildPermissions(guild.asGuild(), *me, guild.roles.get(), guild.channels.get(), myId);

    guildRepo.saveGuild(guild.asGuild(), db);

    if (guild.emojis.hasValue())
        emojiManager->setGuildEmojis(guildId, guild.emojis.get());

    if (guild.roles.hasValue())
        roleRepo.saveRoles(guildId, guild.roles.get(), db);

    if (guild.channels.hasValue()) {
        for (const auto &channel : guild.channels.get()) {
            // we dont get a guild_id from the gateway here
            Discord::Channel copy = channel;
            copy.guildId = guildId;
            channelRepo.saveChannel(copy, db);

            if (copy.permissionOverwrites.hasValue())
                channelRepo.savePermissionOverwrites(copy.id.get(), copy.permissionOverwrites.get(), db);
        }
    }
}

void ClientInstance::initGuildReadState(const Discord::GatewayGuild &guild)
{
    const Discord::Guild &props = guild.properties.get();
    Snowflake guildId = props.id.get();

    readStateManager->setGuildReadInfo(
            guildId,
            guild.joinedAt.hasValue() ? guild.joinedAt.get() : QDateTime(),
            props.defaultMessageNotifications.hasValue()
                    ? props.defaultMessageNotifications.get()
                    : Discord::MessageNotificationLevel::ALL_MESSAGES,
            props.hasFeature(QStringLiteral("COMMUNITY")));

    if (guild.channels.hasValue()) {
        for (const auto &channel : guild.channels.get()) {
            readStateManager->registerChannel(channel, guildId);
            if (channel.lastMessageId.hasValue())
                readStateManager->updateChannelLastMessageId(channel.id.get(), channel.lastMessageId.get());
        }
    }

    if (guild.threads.hasValue()) {
        for (const auto &thread : guild.threads.get()) {
            if (isForumParent(thread.parentId.hasValue() ? thread.parentId.get() : Snowflake()))
                registerThreadReadState(thread, guildId);
            else
                ingestThread(thread, guildId);
        }
    }
}

void ClientInstance::onGuildCreated(const Discord::GatewayGuild &guild)
{
    if (!guild.properties.hasValue())
        return;

    QString connName = Storage::DatabaseManager::instance().getCacheConnectionName(account.id);
    QSqlDatabase db = QSqlDatabase::database(connName);

    Storage::Transaction txn(db);
    saveGuild(
            guild,
            guild.members.hasValue() ? &guild.members.get() : nullptr,
            client->getMe().id.get(),
            db);
    txn.commit();

    initGuildReadState(guild);

    emit guildCreated(guild);
}

void ClientInstance::onGuildUpdated(const Discord::Guild &guild)
{
    const Snowflake guildId = guild.id.get();
    auto previous = guildRepo.getGuild(guildId);
    if (!previous)
        return;

    if (!runInCacheTransaction("guild update", [&](QSqlDatabase &db) { guildRepo.saveGuild(guild, db); }))
        return;

    if (previous->ownerId.get() != guild.ownerId.get() ||
        previous->mfaLevel.valueOr(Discord::MfaLevel::NONE) != guild.mfaLevel.valueOr(Discord::MfaLevel::NONE))
        permissionManager->invalidateUserGuildCache(account.id, guildId);

    readStateManager->updateGuildDefaults(
            guildId,
            guild.defaultMessageNotifications.valueOr(Discord::MessageNotificationLevel::ALL_MESSAGES),
            guild.hasFeature(QStringLiteral("COMMUNITY")));

    emit guildUpdated(guild);
}

void ClientInstance::onGuildDeleted(const Discord::GuildDelete &event)
{
    if (!event.id.hasValue() || !event.userRemoved())
        return;

    Snowflake guildId = event.id.get();

    qCInfo(LogCore) << "Removed from guild:" << guildId;

    presenceManager->onGuildRemoved(guildId);

    QList<Discord::Channel> channels = channelRepo.getChannelsForGuild(guildId);

    if (!runInCacheTransaction("guild deletion", [&](QSqlDatabase &db) {
            for (const auto &channel : channels)
                channelRepo.deleteChannel(channel.id.get(), db);
            roleRepo.deleteRolesForGuild(guildId, db);
            memberRepo.deleteMembersForGuild(guildId, db);
            guildRepo.deleteGuild(guildId, db);
        }))
        return;

    for (const auto &channel : channels) {
        Snowflake channelId = channel.id.get();
        permissionManager->invalidateChannelCache(channelId);
        forumParentCache.remove(channelId);
    }

    readStateManager->removeGuild(guildId);
    emojiManager->removeGuild(guildId);
    userManager->removeGuildMembers(guildId);
    memberListManager->clearGuild(guildId);
    permissionManager->invalidateUserGuildCache(account.id, guildId);
    rolesCacheByGuild.remove(guildId);
    observedBansByGuild.remove(guildId);
    createdInvitesByGuild.remove(guildId);

    emit guildRemoved(guildId);
}

void ClientInstance::onChannelCreated(const Discord::ChannelCreate &event)
{
    if (!event.channel.hasValue())
        return;

    const Discord::Channel &channel = event.channel.get();
    Core::Snowflake channelId = channel.id.get();

    QString connName = Storage::DatabaseManager::instance().getCacheConnectionName(account.id);
    QSqlDatabase db = QSqlDatabase::database(connName);

    Storage::Transaction txn(db);

    channelRepo.saveChannel(channel, db);

    if (channel.permissionOverwrites.hasValue())
        channelRepo.savePermissionOverwrites(channelId, channel.permissionOverwrites.get(), db);

    if (channel.type == Discord::ChannelType::DM || channel.type == Discord::ChannelType::GROUP_DM) {
        QList<Core::Snowflake> recipientIds;
        if (channel.recipients.hasValue()) {
            for (const auto &user : channel.recipients.get()) {
                userManager->saveUser(user);
                recipientIds.append(user.id.get());
            }
        } else if (channel.recipientIds.hasValue()) {
            recipientIds = channel.recipientIds.get();
        }

        if (!recipientIds.isEmpty())
            channelRepo.saveChannelRecipients(channelId, recipientIds, db);
    }

    txn.commit();

    if (channel.type == Discord::ChannelType::DM || channel.type == Discord::ChannelType::GROUP_DM) {
        readStateManager->registerPrivateChannel(channel);
    } else {
        if (channel.guildId.hasValue())
            readStateManager->registerChannel(channel, channel.guildId.get());
        if (channel.lastMessageId.hasValue())
            readStateManager->updateChannelLastMessageId(channelId, channel.lastMessageId.get());
    }

    forumParentCache.remove(channelId);

    emit channelCreated(event);
}

void ClientInstance::onChannelUpdated(const Discord::ChannelUpdate &event)
{
    if (!event.channel.hasValue())
        return;

    const Discord::Channel &channel = event.channel.get();
    Core::Snowflake channelId = channel.id.get();

    qCDebug(LogCore) << "Channel updated:" << channelId;

    QString connName = Storage::DatabaseManager::instance().getCacheConnectionName(account.id);
    QSqlDatabase db = QSqlDatabase::database(connName);

    Storage::Transaction txn(db);

    channelRepo.saveChannel(channel, db);

    if (channel.permissionOverwrites.hasValue())
        channelRepo.savePermissionOverwrites(channelId, channel.permissionOverwrites.get(), db);

    txn.commit();

    permissionManager->invalidateChannelCache(channelId);
    forumParentCache.remove(channelId);

    if (channel.guildId.hasValue()) {
        readStateManager->registerChannel(channel, channel.guildId.get());
        emit readStateChanged(channelId);
    } else if (channel.type == Discord::ChannelType::DM || channel.type == Discord::ChannelType::GROUP_DM) {
        readStateManager->registerPrivateChannel(channel);
        emit readStateChanged(channelId);
    }

    emit channelUpdated(event);
}

void ClientInstance::onChannelRecipientChanged(const Discord::ChannelRecipientUpdate &event, bool added)
{
    if (!event.channelId.hasValue() || !event.user.hasValue())
        return;

    const Snowflake channelId = event.channelId.get();
    const Discord::User &user = event.user.get();
    if (added)
        userManager->saveUser(user);

    QList<Snowflake> recipientIds = channelRepo.getChannelRecipientIds(channelId);
    const bool present = recipientIds.contains(user.id.get());
    if (added == present)
        return;
    if (added)
        recipientIds.append(user.id.get());
    else
        recipientIds.removeAll(user.id.get());

    QString connName = Storage::DatabaseManager::instance().getCacheConnectionName(account.id);
    QSqlDatabase db = QSqlDatabase::database(connName);
    Storage::Transaction txn(db);
    channelRepo.saveChannelRecipients(channelId, recipientIds, db);
    txn.commit();

    emit channelRecipientsChanged(channelId);
}

void ClientInstance::onChannelDeleted(const Discord::ChannelDelete &event)
{
    if (!event.id.hasValue())
        return;

    Core::Snowflake channelId = event.id.get();
    callStore->forget(channelId);

    qCDebug(LogCore) << "Channel deleted:" << channelId;

    QString connName = Storage::DatabaseManager::instance().getCacheConnectionName(account.id);
    QSqlDatabase db = QSqlDatabase::database(connName);

    Storage::Transaction txn(db);

    channelRepo.deleteChannel(channelId, db);

    txn.commit();

    permissionManager->invalidateChannelCache(channelId);
    forumParentCache.remove(channelId);

    emit channelDeleted(event);
}

bool ClientInstance::isForumParent(Snowflake parentId)
{
    if (!parentId.isValid())
        return false;
    auto it = forumParentCache.constFind(parentId);
    if (it != forumParentCache.constEnd())
        return it.value();
    auto ch = channelRepo.getChannel(parentId);
    bool isForum = ch && ch->type.hasValue() &&
                   (ch->type.get() == Discord::ChannelType::GUILD_FORUM ||
                    ch->type.get() == Discord::ChannelType::GUILD_MEDIA);
    forumParentCache.insert(parentId, isForum);
    return isForum;
}

void ClientInstance::registerThreadReadState(const Discord::Channel &thread, Snowflake guildId)
{
    if (guildId.isValid())
        readStateManager->registerChannelGuild(thread.id.get(), guildId);
    if (thread.parentId.hasValue())
        readStateManager->registerThreadParent(thread.id.get(), thread.parentId.get());
    if (thread.lastMessageId.hasValue())
        readStateManager->updateChannelLastMessageId(thread.id.get(), thread.lastMessageId.get());
    readStateManager->registerChannelLastPin(thread);
}

void ClientInstance::cacheThread(const Discord::Channel &thread, Snowflake guildId)
{
    Discord::Channel copy = thread;
    if (!copy.guildId.hasValue() && guildId.isValid())
        copy.guildId = guildId;
    threadCache.insert(copy.id.get(), copy);
    const Snowflake resolvedGuildId = copy.guildId.hasValue() ? copy.guildId.get() : guildId;
    client->registerChannelGuild(copy.id.get(), resolvedGuildId);
    registerThreadReadState(copy, resolvedGuildId);
}

void ClientInstance::ingestThread(const Discord::Channel &thread, Snowflake guildId)
{
    cacheThread(thread, guildId);
    if (thread.member.hasValue())
        joinedThreads.insert(thread.id.get());
}

void ClientInstance::onThreadCreated(const Discord::ChannelCreate &event)
{
    if (!event.channel.hasValue())
        return;
    const Discord::Channel &thread = event.channel.get();
    if (!thread.parentId.hasValue() || isForumParent(thread.parentId.get()))
        return;

    Snowflake threadId = thread.id.get();
    Snowflake guildId = thread.guildId.hasValue() ? thread.guildId.get() : Snowflake::Invalid;
    ingestThread(thread, guildId);

    bool isMember = thread.member.hasValue() || (thread.ownerId.hasValue() && thread.ownerId.get() == account.id);
    if (isMember) {
        joinedThreads.insert(threadId);
        emit threadCreated(thread);
    }
}

void ClientInstance::onThreadUpdated(const Discord::ChannelUpdate &event)
{
    if (!event.channel.hasValue())
        return;
    const Discord::Channel &thread = event.channel.get();
    if (!thread.parentId.hasValue() || isForumParent(thread.parentId.get()))
        return;

    Snowflake guildId = thread.guildId.hasValue() ? thread.guildId.get() : Snowflake::Invalid;
    ingestThread(thread, guildId);

    emit threadUpdated(thread);
}

void ClientInstance::onThreadDeleted(const Discord::ThreadDelete &event)
{
    if (!event.id.hasValue())
        return;
    Snowflake parentId = event.parentId.hasValue() ? event.parentId.get() : Snowflake::Invalid;
    if (isForumParent(parentId))
        return;

    Snowflake threadId = event.id.get();
    Snowflake guildId = event.guildId.hasValue() ? event.guildId.get() : Snowflake::Invalid;
    threadCache.remove(threadId);
    joinedThreads.remove(threadId);

    emit threadDeleted(threadId, parentId, guildId);
}

void ClientInstance::onThreadListSync(const Discord::ThreadListSync &event)
{
    Snowflake guildId = event.guildId.get();

    QList<Discord::Channel> textThreads;
    QSet<Snowflake> textThreadIds;
    if (event.threads.hasValue()) {
        for (const auto &thread : event.threads.get()) {
            if (!thread.parentId.hasValue() || isForumParent(thread.parentId.get()))
                continue;
            ingestThread(thread, guildId);
            textThreadIds.insert(thread.id.get());
            textThreads.append(thread);
        }
    }

    if (event.members.hasValue())
        for (const auto &member : event.members.get())
            if (member.id.hasValue() && textThreadIds.contains(member.id.get()))
                joinedThreads.insert(member.id.get());

    QList<Snowflake> parentIds =
            event.channelIds.hasValue() ? event.channelIds.get() : QList<Snowflake>{};
    emit threadListSynced(guildId, parentIds, textThreads);
}

void ClientInstance::onThreadMemberUpdate(const Discord::ThreadMemberUpdate &event)
{
    if (event.userId.hasValue() && event.userId.get() != account.id)
        return;
    if (!event.member.id.hasValue())
        return;
    Snowflake threadId = event.member.id.get();

    if (!threadCache.contains(threadId))
        return;

    joinedThreads.insert(threadId);
    emit threadMembershipChanged(threadId);
}

void ClientInstance::onThreadMembersUpdate(const Discord::ThreadMembersUpdate &event)
{
    if (!event.id.hasValue())
        return;
    Snowflake threadId = event.id.get();
    if (!threadCache.contains(threadId))
        return;

    bool changed = false;
    if (event.addedMembers.hasValue()) {
        for (const auto &member : event.addedMembers.get()) {
            if (member.userId.hasValue() && member.userId.get() == account.id &&
                !joinedThreads.contains(threadId)) {
                joinedThreads.insert(threadId);
                changed = true;
            }
        }
    }
    if (event.removedMemberIds.hasValue()) {
        for (Snowflake userId : event.removedMemberIds.get())
            if (userId == account.id && joinedThreads.remove(threadId))
                changed = true;
    }

    if (changed)
        emit threadMembershipChanged(threadId);
}

std::optional<Discord::Channel> ClientInstance::getChannel(Snowflake channelId)
{
    auto it = threadCache.constFind(channelId);
    if (it != threadCache.constEnd())
        return it.value();
    return channelRepo.getChannel(channelId);
}

bool ClientInstance::isThreadJoined(Snowflake threadId) const
{
    return joinedThreads.contains(threadId);
}

QList<Discord::Channel> ClientInstance::joinedActiveThreads(Snowflake guildId) const
{
    QList<Discord::Channel> threads;
    for (const Snowflake threadId : joinedThreads) {
        const auto it = threadCache.constFind(threadId);
        if (it != threadCache.constEnd() && it->guildId.hasValue() && it->guildId.get() == guildId && !it->isArchived())
            threads.append(it.value());
    }
    return threads;
}

void ClientInstance::fetchThreadList(Snowflake channelId, bool archived, int offset, ThreadListPageCallback callback)
{
    fetchThreadListAttempt(channelId, archived, offset, 0, std::move(callback));
}

void ClientInstance::fetchThreadListAttempt(Snowflake channelId, bool archived, int offset, int attempt, const ThreadListPageCallback &callback)
{
    static constexpr int kMaxRetries = 5;

    client->searchThreads(
            channelId, archived, offset,
            [this, channelId, archived, offset, attempt,
             callback](const Result<Discord::Client::ThreadListResult> &res) {
                if (!res.success()) {
                    callback(Result<ThreadListPage>::makeError(res.error));
                    return;
                }

                const auto &data = *res.value;
                if (data.indexNotReady) {
                    if (attempt >= kMaxRetries) {
                        qCWarning(LogCore)
                                << "Thread search index not ready after retries for" << channelId;
                        callback(Result<ThreadListPage>::makeError("Thread list is not ready yet"));
                        return;
                    }
                    int delayMs = qMax(1, data.retryAfterSeconds) * 1000;
                    QTimer::singleShot(delayMs, this,
                                       [this, channelId, archived, offset, attempt, callback]() {
                                           fetchThreadListAttempt(channelId, archived, offset, attempt + 1, callback);
                                       });
                    return;
                }

                Snowflake guildId = Snowflake::Invalid;
                if (auto ch = getChannel(channelId); ch && ch->guildId.hasValue())
                    guildId = ch->guildId.get();
                for (const auto &thread : data.threads)
                    ingestThread(thread, guildId);

                for (const auto &member : data.members)
                    if (member.id.hasValue())
                        joinedThreads.insert(member.id.get());

                ThreadListPage page;
                page.threads = data.threads;
                page.hasMore = data.hasMore;
                callback(Result<ThreadListPage>::makeOk(page));
            });
}

bool ClientInstance::runInCacheTransaction(const char *what,
                                           const std::function<void(QSqlDatabase &)> &op)
{
    QString connName = Storage::DatabaseManager::instance().getCacheConnectionName(account.id);
    QSqlDatabase db = QSqlDatabase::database(connName);

    Storage::Transaction txn(db);

    op(db);

    if (!txn.commit()) {
        qCWarning(LogCore) << "Failed to commit" << what;
        return false;
    }
    return true;
}

void ClientInstance::onGuildRoleCreated(const Discord::GuildRoleCreate &event)
{
    if (!event.guildId.hasValue() || !event.role.hasValue()) {
        qCWarning(LogCore) << "Invalid GUILD_ROLE_CREATE event: missing guildId or role";
        return;
    }

    Core::Snowflake guildId = event.guildId.get();
    const Discord::Role &role = event.role.get();

    if (!role.id.hasValue()) {
        qCWarning(LogCore) << "Invalid role in GUILD_ROLE_CREATE: missing role ID";
        return;
    }

    qCDebug(LogCore) << "Role created:" << role.id.get() << "in guild:" << guildId;

    if (!runInCacheTransaction("role creation",
                               [&](QSqlDatabase &db) { roleRepo.saveRole(guildId, role, db); }))
        return;

    rolesCacheByGuild.remove(guildId);
    permissionManager->invalidateUserGuildCache(account.id, guildId);
    memberListManager->handleRoleCreated(guildId, role);
    emit guildRoleCreated(event);
}

void ClientInstance::onGuildRoleUpdated(const Discord::GuildRoleUpdate &event)
{
    if (!event.guildId.hasValue() || !event.role.hasValue()) {
        qCWarning(LogCore) << "Invalid GUILD_ROLE_UPDATE event: missing guildId or role";
        return;
    }

    Core::Snowflake guildId = event.guildId.get();
    const Discord::Role &role = event.role.get();

    if (!role.id.hasValue()) {
        qCWarning(LogCore) << "Invalid role in GUILD_ROLE_UPDATE: missing role ID";
        return;
    }

    qCDebug(LogCore) << "Role updated:" << role.id.get() << "in guild:" << guildId;

    if (!runInCacheTransaction("role update",
                               [&](QSqlDatabase &db) { roleRepo.saveRole(guildId, role, db); }))
        return;

    rolesCacheByGuild.remove(guildId);
    permissionManager->invalidateUserGuildCache(account.id, guildId);
    memberListManager->handleRoleUpdated(guildId, role);
    emit guildRoleUpdated(event);
}

void ClientInstance::onGuildRoleDeleted(const Discord::GuildRoleDelete &event)
{
    if (!event.guildId.hasValue() || !event.roleId.hasValue()) {
        qCWarning(LogCore) << "Invalid GUILD_ROLE_DELETE event: missing guildId or roleId";
        return;
    }

    Core::Snowflake guildId = event.guildId.get();
    Core::Snowflake roleId = event.roleId.get();

    qCDebug(LogCore) << "Role deleted:" << roleId << "in guild:" << guildId;

    if (!runInCacheTransaction("role deletion",
                               [&](QSqlDatabase &db) { roleRepo.deleteRole(guildId, roleId, db); }))
        return;

    rolesCacheByGuild.remove(guildId);
    permissionManager->invalidateUserGuildCache(account.id, guildId);
    memberListManager->handleRoleDeleted(guildId, roleId);
    emit guildRoleDeleted(event);
}

void ClientInstance::onGuildMembersChunk(const Discord::GuildMembersChunk &chunk)
{
    Snowflake guildId = chunk.guildId.get();
    QList<Snowflake> updatedUserIds;

    for (const auto &member : chunk.members.get()) {
        Snowflake userId =
                member.userId.hasValue()
                        ? member.userId.get()
                        : (member.user.hasValue() ? member.user->id.get() : Snowflake::Invalid);
        if (!userId.isValid())
            continue;

        memberRepo.saveMember(guildId, userId, member);
        if (member.user.hasValue())
            userManager->saveUser(member.user.get());

        pendingMemberRequests.remove(qMakePair(guildId, userId));
        updatedUserIds.append(userId);
    }

    if (!updatedUserIds.isEmpty())
        emit membersUpdated(guildId, updatedUserIds);
}

void ClientInstance::onGuildMemberAdded(const Discord::GuildMemberAdd &event)
{
    const auto &member = event.member.get();
    if (!member.user.hasValue() || !member.user->id.get().isValid())
        return;

    Snowflake guildId = event.guildId.get();
    userManager->saveMemberWithUser(guildId, member);
    emit membersUpdated(guildId, { member.user->id.get() });
}

void ClientInstance::onGuildMemberRemoved(const Discord::GuildMemberRemove &event)
{
    Snowflake guildId = event.guildId.get();
    Snowflake userId = event.user->id.get();
    if (!userId.isValid())
        return;

    userManager->removeMember(guildId, userId);
    emit memberRemoved(guildId, userId);
}

QList<Discord::Ban> ClientInstance::observedBans(Snowflake guildId) const
{
    return observedBansByGuild.value(guildId);
}

QList<Discord::Invite> ClientInstance::createdInvites(Snowflake guildId) const
{
    QList<Discord::Invite> unexpired;
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (const Discord::Invite &invite : createdInvitesByGuild.value(guildId))
        if (!invite.hasExpired(now))
            unexpired.append(invite);
    return unexpired;
}

std::optional<RoleHierarchy> ClientInstance::selfRoleHierarchy(Snowflake guildId)
{
    const auto guild = getGuild(guildId);
    if (!guild)
        return std::nullopt;
    const auto selfRoles = userManager->getMemberRoles(guildId, account.id);
    return RoleHierarchy(guildId, guild->ownerId.get(), account.id, getRolesForGuild(guildId), selfRoles.value_or(QList<Snowflake>()));
}

void ClientInstance::onGuildBanAdded(const Discord::GuildBanEvent &event)
{
    const Snowflake userId = event.user->id.get();
    if (!userId.isValid())
        return;
    QList<Discord::Ban> &bans = observedBansByGuild[event.guildId.get()];
    removeBanOf(bans, userId);
    Discord::Ban ban;
    ban.user = event.user.get();
    ban.reason = nullptr;
    bans.append(ban);
}

void ClientInstance::onGuildBanRemoved(const Discord::GuildBanEvent &event)
{
    const auto bans = observedBansByGuild.find(event.guildId.get());
    if (bans != observedBansByGuild.end())
        removeBanOf(*bans, event.user->id.get());
}

void ClientInstance::onInviteCreated(const Discord::Invite &invite)
{
    Snowflake guildId = invite.guildId.hasValue() ? invite.guildId.get() : Snowflake();
    if (!guildId.isValid())
        if (const auto channel = getChannel(invite.resolvedChannelId()); channel && channel->guildId.hasValue())
            guildId = channel->guildId.get();
    if (!guildId.isValid())
        return;

    QList<Discord::Invite> &invites = createdInvitesByGuild[guildId];
    removeInvite(invites, invite.code.get());
    invites.append(invite);
}

void ClientInstance::onInviteRevoked(const QString &code)
{
    for (QList<Discord::Invite> &invites : createdInvitesByGuild)
        removeInvite(invites, code);
}

void ClientInstance::onGuildMemberUpdate(const Discord::GuildMemberUpdate &event)
{
    Snowflake guildId = event.guildId.get();
    const auto &member = event.member.get();

    Snowflake userId = member.user.hasValue() ? member.user->id.get() : Snowflake::Invalid;
    if (!userId.isValid())
        return;

    if (member.user.hasValue())
        userManager->saveUser(member.user.get());
    userManager->saveMember(guildId, userId, member);

    if (userId == account.id)
        permissionManager->invalidateUserGuildCache(userId, guildId);

    emit membersUpdated(guildId, { userId });
}

void ClientInstance::onGuildMemberListUpdate(const Discord::GuildMemberListUpdate &update)
{
    if (!update.guildId.hasValue() || !update.ops.hasValue())
        return;

    const Snowflake guildId = update.guildId.get();
    QList<Discord::User> users;
    QList<Discord::Member> members;

    auto persist = [&](const Discord::Member &member) {
        if (!member.user.hasValue() || !member.user->id.hasValue())
            return;
        users.append(member.user.get());
        members.append(member);
        members.last().presence.undefine();
    };

    for (const auto &op : update.ops.get()) {
        if (op.items.hasValue()) {
            for (const auto &item : op.items.get()) {
                if (item.member.hasValue())
                    persist(item.member.get());
            }
        }
        if (op.item.hasValue() && op.item.get().member.hasValue())
            persist(op.item.get().member.get());
    }

    if (!users.isEmpty())
        userManager->saveUsers(users);
    if (!members.isEmpty())
        userManager->saveMembers(guildId, members);
}

static Markdown::ChannelLinkPart channelLinkPart(const Discord::Channel &channel)
{
    using Discord::ChannelType;

    QString icon = "hash";
    if (channel.isThread()) {
        icon = "thread";
    } else if (channel.type.hasValue()) {
        switch (channel.type.get()) {
        case ChannelType::GUILD_FORUM:
        case ChannelType::GUILD_MEDIA:
            icon = "forum";
            break;
        case ChannelType::GUILD_VOICE:
        case ChannelType::GUILD_STAGE_VOICE:
            icon = "voice";
            break;
        case ChannelType::GUILD_NEWS:
            icon = "announcement";
            break;
        default:
            break;
        }
    }

    QString name = channel.name.hasValue() ? channel.name.get() : QString::number(channel.id.get());
    return { icon, name };
}

QList<Markdown::ChannelLinkPart> ClientInstance::channelLinkParts(const Markdown::ChannelLinkRef &ref)
{
    using Part = Markdown::ChannelLinkPart;
    using Discord::ChannelType;

    const auto source = getChannel(ref.sourceChannelId);
    const Snowflake sourceGuildId = source ? source->guildId.valueOr(Snowflake::Invalid) : Snowflake::Invalid;
    const bool hasMessage = ref.messageId.isValid();

    auto channel = getChannel(ref.channelId);
    if (!channel && ref.parentId.isValid())
        channel = getChannel(ref.parentId);
    if (!channel) {
        const Part unknown{ "hash", tr("unknown"), true };
        const auto guild = ref.guildId.isValid() && ref.guildId != sourceGuildId ? guildRepo.getGuild(ref.guildId) : std::nullopt;
        if (guild)
            return { { {}, guild->name.get() }, unknown };
        return { unknown };
    }

    const bool isPrivate = channel->type == ChannelType::DM || channel->type == ChannelType::GROUP_DM;
    if (isPrivate)
        return { { "hash", userManager->getPrivateChannelName(*channel) }, { "message", {} } };

    const Snowflake guildId = channel->guildId.valueOr(Snowflake::Invalid);
    const auto guild = guildId.isValid() ? guildRepo.getGuild(guildId) : std::nullopt;
    if (!guild)
        return {};

    if (!permissionManager->hasChannelPermission(accountId(), channel->id, Discord::Permission::VIEW_CHANNEL))
        return { { "locked", tr("No Access") } };

    if (channel->type == ChannelType::GUILD_CATEGORY)
        return { Part{ .text = QLatin1Char('#') + channel->name.valueOr(QString()), .plain = true } };

    const bool isForumPost = channel->isThread() && channel->parentId.hasValue() && isForumParent(channel->parentId.get());

    Part channelPart = channelLinkPart(*channel);
    if (isForumPost)
        channelPart.icon = "post";
    const Part messagePart{ isForumPost ? "post" : "message", {} };
    const Part guildPart{ {}, guild->name.get() };

    const bool sameGuild = guildId == sourceGuildId;
    if (sameGuild && hasMessage) {
        const auto forum = isForumPost ? getChannel(channel->parentId.get()) : std::nullopt;
        if (forum)
            return { channelLinkPart(*forum), channelPart };
        return { channelPart, messagePart };
    }
    if (sameGuild)
        return { channelPart };
    if (hasMessage)
        return { guildPart, isForumPost ? channelPart : messagePart };
    return { guildPart, channelPart };
}

void ClientInstance::applyMessageTimeFormat()
{
    messageManager->setMessageTimeFormat(MessageTimeFormat::forAccount(client->getSettings()));
}

void ClientInstance::onMessagesReceived(const MessageRequestResult &result)
{
    if (!result.success || result.messages.isEmpty())
        return;

    if (result.type == Discord::Client::MessageLoadType::Created)
        return;

    auto channelOpt = channelRepo.getChannel(result.channelId);
    if (!channelOpt || !channelOpt->guildId.hasValue())
        return;

    Snowflake guildId = channelOpt->guildId.get();
    QList<Snowflake> missingUserIds;

    for (const auto &msg : result.messages) {
        if (!msg.author.hasValue())
            continue;

        Snowflake userId = msg.author->id.get();

        if (pendingMemberRequests.contains(qMakePair(guildId, userId)))
            continue;

        if (userManager->getMember(guildId, userId))
            continue;

        pendingMemberRequests.insert(qMakePair(guildId, userId));
        missingUserIds.append(userId);
    }

    if (!missingUserIds.isEmpty())
        client->requestGuildMembers(guildId, missingUserIds);
}

void ClientInstance::onMessageCreated(const Discord::Message &msg)
{
    if (!msg.channelId.hasValue() || !msg.id.hasValue())
        return;

    Snowflake channelId = msg.channelId.get();
    Snowflake messageId = msg.id.get();

    // we can get a message in a thread without knowing the thread exists maybe
    if (msg.guildId.hasValue())
        readStateManager->registerChannelGuild(channelId, msg.guildId.get());

    bool fromSelf = msg.author.hasValue() && msg.author->id.get() == account.id;
    bool isMention = !fromSelf && isMessageMentioningMe(msg);
    readStateManager->handleMessageCreated(channelId, messageId, fromSelf, isMention);

    emit channelLastMessageUpdated(channelId, messageId);
}

bool ClientInstance::isMessageMentioningMe(const Discord::Message &msg) const
{
    if (msg.author.hasValue() && relationshipManager->isBlockedOrIgnored(msg.author->id.get()))
        return false;

    if (!msg.guildId.hasValue()) {
        if (msg.type.hasValue() && msg.type.get() == Discord::MessageType::RECIPIENT_REMOVE)
            return false;
        return !readStateManager->isChannelMuted(msg.channelId.get());
    }

    return mentionsAccount(msg, msg.guildId.get(), SuppressSettings::Honour);
}

bool ClientInstance::chatHighlightsAsMention(const Discord::Message &msg, Snowflake guildId) const
{
    // the official message highlight ignores the server's suppress @everyone / @roles settings, only notifications honour them
    return mentionsAccount(msg, guildId, SuppressSettings::Ignore);
}

bool ClientInstance::mentionsAccount(const Discord::Message &msg, Snowflake guildId, SuppressSettings suppress) const
{
    const bool honourSuppressSettings = suppress == SuppressSettings::Honour;
    if (msg.mentions.hasValue()) {
        for (const auto &user : msg.mentions.get())
            if (user.id.get() == account.id)
                return true;
    }

    if (!guildId.isValid())
        return false;

    if (msg.mentionEveryone.hasValue() && msg.mentionEveryone.get() &&
        !(honourSuppressSettings && readStateManager->isSuppressEveryone(guildId)))
        return true;

    if (!msg.mentionRoles.hasValue() || (honourSuppressSettings && readStateManager->isSuppressRoles(guildId)))
        return false;

    auto myRoles = userManager->getMemberRoles(guildId, account.id);
    if (!myRoles)
        return false;
    for (const auto &roleId : msg.mentionRoles.get())
        if (myRoles->contains(roleId))
            return true;

    return false;
}

void ClientInstance::handleAckRequest(Snowflake channelId, Snowflake messageId)
{
    auto channelOpt = channelRepo.getChannel(channelId);
    bool isGuildChannel = channelOpt && channelOpt->guildId.hasValue();
    if (!isGuildChannel)
        isGuildChannel = client->getGuildIdForChannel(channelId).isValid();
    int ackFlags = 0;
    if (channelOpt && channelOpt->isThread())
        ackFlags = static_cast<int>(Discord::ReadStateFlag::IS_THREAD);
    else if (isGuildChannel)
        ackFlags = static_cast<int>(Discord::ReadStateFlag::IS_GUILD_CHANNEL);
    int lastViewed = ReadStateManager::daysSinceDiscordEpoch();
    client->ackMessage(channelId, messageId, ackFlags, lastViewed);
}

void ClientInstance::handlePinsAckRequest(Snowflake channelId)
{
    sendPinsAck(channelId, 1);
}

// same retry schedule as the official client
void ClientInstance::sendPinsAck(Snowflake channelId, int attempt)
{
    constexpr int MaxAttempts = 3;
    constexpr int RetryDelayStepMs = 2000;
    const QPointer<ClientInstance> self(this);
    client->ackPins(channelId, [self, channelId, attempt](const Result<void> &result) {
        if (!self || result.success() || attempt >= MaxAttempts)
            return;
        QTimer::singleShot(attempt * RetryDelayStepMs, self, [self, channelId, attempt]() {
            if (self)
                self->sendPinsAck(channelId, attempt + 1);
        });
    });
}

bool ClientInstance::hasUnreadPins(Snowflake channelId)
{
    const std::optional<Discord::Channel> channel = getChannel(channelId);
    if (!channel)
        return false;
    const Snowflake guildId = client->getGuildIdForChannel(channelId);
    const Snowflake parentId = channel->parentId.hasValue() ? channel->parentId.get() : Snowflake::Invalid;
    const bool isThread = channel->isThread();
    return readStateManager->hasUnreadPins(channelId, guildId, parentId, isThread, isThread && isThreadJoined(channelId));
}

void ClientInstance::handleBulkAckRequest(const QList<QPair<Snowflake, Snowflake>> &pairs)
{
    for (const auto &[channelId, messageId] : pairs)
        queuedBulkAcks.append({ channelId, messageId, 0 });

    if (!bulkAckInFlight)
        sendNextBulkAckBatch();
}

void ClientInstance::sendNextBulkAckBatch()
{
    constexpr int maxPerRequest = 100;
    constexpr int delayBetweenRequestsMs = 1000;

    bulkAckInFlight = !queuedBulkAcks.isEmpty();
    if (!bulkAckInFlight)
        return;

    const auto batch = queuedBulkAcks.mid(0, maxPerRequest);
    queuedBulkAcks.erase(queuedBulkAcks.begin(), queuedBulkAcks.begin() + batch.size());

    client->ackBulk(batch, [this](bool success) {
        if (!success) {
            queuedBulkAcks.clear();
            bulkAckInFlight = false;
            return;
        }
        QTimer::singleShot(delayBetweenRequestsMs, this, [this]() { sendNextBulkAckBatch(); });
    });
}

QList<Snowflake> ClientInstance::markableChannelIds(Snowflake guildId, Snowflake categoryId)
{
    QList<Snowflake> ids;
    QSet<Snowflake> viewableParents;

    for (const auto &channel : channelRepo.getChannelsForGuild(guildId)) {
        if (!channel.type.hasValue() || channel.isThread() ||
            channel.type.get() == Discord::ChannelType::GUILD_CATEGORY)
            continue;
        if (categoryId.isValid() && (!channel.parentId.hasValue() || channel.parentId.get() != categoryId))
            continue;

        Snowflake channelId = channel.id.get();
        if (!permissionManager->hasChannelPermission(account.id, channelId, Discord::Permission::VIEW_CHANNEL))
            continue;
        if (channel.isVoice() &&
            !permissionManager->hasChannelPermission(account.id, channelId, Discord::Permission::CONNECT))
            continue;

        ids.append(channelId);
        viewableParents.insert(channelId);

        if (isForumParent(channelId))
            for (const auto &post : forumManager->joinedPosts(channelId))
                ids.append(post.id.get());
    }

    for (auto thread = threadCache.constBegin(); thread != threadCache.constEnd(); ++thread) {
        if (!thread->parentId.hasValue() || !viewableParents.contains(thread->parentId.get()))
            continue;

        bool activeJoined = joinedThreads.contains(thread.key()) && !thread->isArchived();
        if (activeJoined || readStateManager->getMentionCount(thread.key()) > 0)
            ids.append(thread.key());
    }

    return ids;
}

void ClientInstance::markGuildsAsRead(const QList<Snowflake> &guildIds)
{
    QList<Snowflake> channelIds;
    for (Snowflake guildId : guildIds)
        channelIds += markableChannelIds(guildId, Snowflake::Invalid);

    readStateManager->markChannelsAsRead(channelIds);
}

void ClientInstance::markCategoryAsRead(Snowflake guildId, Snowflake categoryId)
{
    readStateManager->markChannelsAsRead(markableChannelIds(guildId, categoryId));
}

ClientInstance::~ClientInstance()
{
#ifdef ACHERON_HAVE_VIDEO
    // these still use the voice manager as they go, which QObject would delete first
    delete cameraSend;
    cameraSend = nullptr;
    delete streamWatch;
    streamWatch = nullptr;
    delete streamBroadcast;
    streamBroadcast = nullptr;
#endif
    Storage::DatabaseManager::instance().closeCacheDatabase(account.id);
}

void ClientInstance::start()
{
    discord()->start();
}

void ClientInstance::stop()
{
    emojiManager->savePendingUsage();

    if (isInVoice()) {
        leaveVoice();
#ifndef ACHERON_NO_VOICE
        voiceManager->disconnect();
#endif
    }
    discord()->stop();
}

Discord::Client *ClientInstance::discord() const
{
    return client;
}

MessageManager *ClientInstance::messages() const
{
    return messageManager;
}

ForumManager *ClientInstance::forums() const
{
    return forumManager;
}

UserManager *ClientInstance::users() const
{
    return userManager;
}

PermissionManager *ClientInstance::permissions() const
{
    return permissionManager;
}

ReadStateManager *ClientInstance::readState() const
{
    return readStateManager;
}

RelationshipManager *ClientInstance::relationships() const
{
    return relationshipManager;
}

PresenceManager *ClientInstance::presences() const
{
    return presenceManager;
}

OwnStatus *ClientInstance::ownStatus() const
{
    return ownStatusManager;
}

std::optional<Discord::CustomStatusEmoji> ClientInstance::customStatusEmoji(Snowflake emojiId) const
{
    const std::optional<Discord::Emoji> found = emojiManager->usableCustomEmoji(emojiId);
    if (!found)
        return std::nullopt;

    Discord::CustomStatusEmoji emoji;
    emoji.id = emojiId;
    emoji.name = found->name.get();
    emoji.animated = found->animated.valueOr(false);
    return emoji;
}

MemberListManager *ClientInstance::memberList() const
{
    return memberListManager;
}

EmojiManager *ClientInstance::emojis() const
{
    return emojiManager;
}

FavoriteGifs *ClientInstance::favoriteGifs() const
{
    return favoriteGifManager;
}

CallStore *ClientInstance::calls() const
{
    return callStore;
}

StreamManager *ClientInstance::streams() const
{
    return streamManager;
}

StreamPreviews *ClientInstance::streamPreviews() const
{
    return streamPreviewCache;
}

#ifdef ACHERON_HAVE_VIDEO
StreamWatcher *ClientInstance::streamWatcher() const
{
    return streamWatch;
}

StreamBroadcaster *ClientInstance::streamBroadcaster() const
{
    return streamBroadcast;
}

CameraSender *ClientInstance::cameraSender() const
{
    return cameraSend;
}

ShareTerms ClientInstance::screenShareTerms()
{
    ShareTerms shareTerms;
    if (!currentVoiceChannelId.isValid())
        return shareTerms;

    const Discord::User &me = client->getMe();
    if (me.premiumType.hasValue())
        shareTerms.tier.premiumType = static_cast<int>(me.premiumType.get());

    if (!currentVoiceGuildId.isValid()) {
        shareTerms.allowed = true;
        if (const auto call = callStore->call(currentVoiceChannelId))
            shareTerms.preferredRegion = call->region;
        return shareTerms;
    }

    shareTerms.tier.guildBoostTier = static_cast<int>(client->getGuildPremiumTier(currentVoiceGuildId));

    // stage channels have rules of their own, not followed yet
    const auto channel = getChannel(currentVoiceChannelId);
    if (!channel || channel->type.get() != Discord::ChannelType::GUILD_VOICE)
        return shareTerms;
    const auto guild = getGuild(currentVoiceGuildId);
    if (guild && guild->afkChannelId.hasValue() && guild->afkChannelId.get() == currentVoiceChannelId)
        return shareTerms;

    shareTerms.allowed = permissionManager->hasChannelPermission(account.id, currentVoiceChannelId, Discord::Permission::STREAM | Discord::Permission::VIEW_CHANNEL | Discord::Permission::CONNECT);
    return shareTerms;
}
#endif

void ClientInstance::joinVoice(Snowflake guildId, Snowflake channelId)
{
#ifndef ACHERON_NO_VOICE
    // as the official client, a private call is joined unmuted and undeafened
    if (!guildId.isValid())
        voiceManager->resetSelfAudio();
#endif
    sendOwnVoiceState(guildId, channelId);
}

void ClientInstance::leaveVoice()
{
    sendOwnVoiceState(currentVoiceGuildId, Snowflake::Invalid);
}

void ClientInstance::sendOwnVoiceState(Snowflake guildId, Snowflake channelId)
{
#ifdef ACHERON_HAVE_VIDEO
    const bool cameraOn = cameraSend && cameraSend->isOnIn(channelId);
#else
    const bool cameraOn = false;
#endif
#ifndef ACHERON_NO_VOICE
    discord()->sendVoiceStateUpdate(guildId, channelId, voiceManager->isSelfMuted(), voiceManager->isSelfDeafened(), cameraOn);
#else
    discord()->sendVoiceStateUpdate(guildId, channelId, false, false, cameraOn);
#endif
}

#ifndef ACHERON_NO_VOICE
Audio::VoiceManager *ClientInstance::voice() const
{
    return voiceManager;
}
#endif

QList<Discord::Role> ClientInstance::getRolesForGuild(Snowflake guildId)
{
    auto it = rolesCacheByGuild.constFind(guildId);
    if (it != rolesCacheByGuild.constEnd())
        return it.value();

    auto roles = roleRepo.getRolesForGuild(guildId);
    rolesCacheByGuild.insert(guildId, roles);
    return roles;
}

QList<Discord::Role> ClientInstance::getMemberRolesSorted(Snowflake guildId, Snowflake userId)
{
    auto memberRoleIds = userManager->getMemberRoles(guildId, userId);
    if (!memberRoleIds || memberRoleIds->isEmpty())
        return {};

    QSet<Snowflake> memberRoleSet(memberRoleIds->begin(), memberRoleIds->end());
    QList<Discord::Role> result;
    result.reserve(memberRoleIds->size());
    for (const auto &role : getRolesForGuild(guildId)) {
        if (memberRoleSet.contains(role.id.get()))
            result.append(role);
    }

    std::sort(result.begin(), result.end(),
              [](const Discord::Role &a, const Discord::Role &b) {
                  return a.position.get() > b.position.get();
              });
    return result;
}

std::optional<Discord::Guild> ClientInstance::getGuild(Snowflake guildId)
{
    return guildRepo.getGuild(guildId);
}

QList<Discord::Channel> ClientInstance::getGuildChannels(Snowflake guildId)
{
    return channelRepo.getChannelsForGuild(guildId);
}

std::optional<Snowflake> ClientInstance::findDmChannelWithUser(Snowflake userId)
{
    return channelRepo.findDmChannelWithUser(userId);
}

void ClientInstance::openDmChannel(Snowflake userId, DmChannelCallback callback)
{
    if (auto existing = findDmChannelWithUser(userId)) {
        callback(Result<Snowflake>::makeOk(*existing));
        return;
    }

    client->openDmChannel(userId, [this, callback](const Result<Discord::ChannelCreate> &res) {
        if (!res.success()) {
            callback(Result<Snowflake>::makeError(res.error));
            return;
        }

        // idempotent so its ok
        onChannelCreated(*res.value);
        callback(Result<Snowflake>::makeOk(res.value->channel.get().id.get()));
    });
}

int ClientInstance::getChannelRateLimit(Snowflake channelId)
{
    auto channelOpt = getChannel(channelId);
    if (!channelOpt || !channelOpt->rateLimitPerUser.hasValue())
        return 0;
    return channelOpt->rateLimitPerUser.get();
}

ConnectionState ClientInstance::state() const
{
    return client->getState();
}

Snowflake ClientInstance::accountId() const
{
    return account.id;
}

const AccountInfo &ClientInstance::accountInfo() const
{
    return account;
}

Snowflake ClientInstance::voiceChannelId() const
{
    return currentVoiceChannelId;
}

Snowflake ClientInstance::voiceGuildId() const
{
    return currentVoiceGuildId;
}

bool ClientInstance::isInVoice() const
{
    return currentVoiceChannelId.isValid();
}

} // namespace Core
} // namespace Acheron
