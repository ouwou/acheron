#include "ChannelTreeModel.hpp"

#include <algorithm>
#include <functional>
#include <utility>

#include <Core/ClientInstance.hpp>
#include <Core/ForumManager.hpp>
#include <Core/Presence/PresenceBadge.hpp>
#include <Core/ReadStateManager.hpp>
#include <Core/Logging.hpp>
#include <Discord/CdnUrls.hpp>
#include <Discord/Enums.hpp>
#include <Storage/DatabaseManager.hpp>
#include <Storage/ChannelRepository.hpp>
#include <Storage/UserRepository.hpp>

#ifndef ACHERON_NO_VOICE
#include <Core/Audio/VoiceManager.hpp>
#endif

namespace Acheron {
namespace UI {

constexpr static int VoiceParticipantAvatarPx = 32;

static bool isChannelPrivate(const Discord::Channel &channel, Core::Snowflake guildId)
{
    if (!channel.permissionOverwrites.hasValue())
        return false;

    for (const auto &ow : channel.permissionOverwrites.get()) {
        if (ow.type.get() == Discord::PermissionOverwrite::Type::Role && ow.id.get() == guildId)
            return ow.deny->testFlag(Discord::Permission::VIEW_CHANNEL) ||
                   (channel.isVoice() && ow.deny->testFlag(Discord::Permission::CONNECT));
    }
    return false;
}

static std::optional<ChannelNode::Type> nodeTypeForChannel(Discord::ChannelType type)
{
    switch (type) {
    case Discord::ChannelType::GUILD_TEXT:
    case Discord::ChannelType::GUILD_NEWS:
        return ChannelNode::Type::Channel;
    case Discord::ChannelType::GUILD_VOICE:
    case Discord::ChannelType::GUILD_STAGE_VOICE:
        return ChannelNode::Type::VoiceChannel;
    case Discord::ChannelType::GUILD_FORUM:
        return ChannelNode::Type::Forum;
    case Discord::ChannelType::GUILD_CATEGORY:
        return ChannelNode::Type::Category;
    default:
        return std::nullopt;
    }
}

ChannelTreeModel::ChannelTreeModel(Session *session, QObject *parent)
    : QAbstractItemModel(parent), session(session)
{
    root = std::make_unique<ChannelNode>();
    root->name = "Root";
    root->type = ChannelNode::Type::Root;

    voiceMarkTimer.setSingleShot(true);
    connect(&voiceMarkTimer, &QTimer::timeout, this, &ChannelTreeModel::endVoiceMarks);

    connect(session, &Session::accountDetailsUpdated, this, [this](const Core::AccountInfo &info) {
        ChannelNode *node = accountNodes.value(info.id, nullptr);
        if (!node)
            return;

        node->name = info.displayName;

        QModelIndex index = indexForNode(node);
        emit dataChanged(index, index, { Qt::DisplayRole });
    });

    connect(session->getImageManager(), &Core::ImageManager::imageFetched, this,
            [this](const QUrl &url, const QSize &size, const QPixmap &pixmap) {
                avatarTracker.notify(url, [this](const QModelIndex &index) {
                    if (index.isValid())
                        emit dataChanged(index, index, { Qt::DecorationRole });
                });
            });
}

QModelIndex ChannelTreeModel::index(int row, int column, const QModelIndex &parentIndex) const
{
    if (!hasIndex(row, column, parentIndex))
        return {};

    ChannelNode *parentNode = nodeFromIndex(parentIndex);
    if (row >= (int)parentNode->children.size())
        return {};

    return createIndex(row, column, parentNode->children[row].get());
}

QModelIndex ChannelTreeModel::parent(const QModelIndex &childIndex) const
{
    if (!childIndex.isValid())
        return {};

    ChannelNode *node = nodeFromIndex(childIndex);
    ChannelNode *parentNode = node->parent;

    if (!parentNode || parentNode == root.get())
        return {};

    return indexForNode(parentNode);
}

int ChannelTreeModel::rowCount(const QModelIndex &parentIndex) const
{
    ChannelNode *parentNode = nodeFromIndex(parentIndex);
    return parentNode ? parentNode->children.size() : 0;
}

int ChannelTreeModel::columnCount(const QModelIndex &) const
{
    return 1;
}

QVariant ChannelTreeModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid())
        return {};
    ChannelNode *node = nodeFromIndex(index);

    if (role == Qt::DisplayRole)
        return node->name;

    if (role == Qt::DecorationRole) {
        ChannelNode *accountNode = getAccountNodeFor(node);
        const Snowflake avatarAccountId = accountNode ? accountNode->id : Snowflake();

        if (node->type == ChannelNode::Type::Server) {
            const QSize desiredSize(64, 64);
            QUrl iconUrl = Discord::Cdn::guildIcon(node->id, node->TEMP_iconHash, desiredSize.width());
            return avatarTracker.fetch(session->getImageManager(), iconUrl, desiredSize, index,
                                       avatarAccountId, Core::PinGroup::ChannelList);
        }

        if (node->type == ChannelNode::Type::DMChannel) {
            const QSize desiredSize(64, 64);
            QUrl avatarUrl;

            if (node->dmRecipientId.isValid()) {
                avatarUrl = Discord::Cdn::userAvatar(node->dmRecipientId, node->dmAvatarHash,
                                                     desiredSize.width());
            } else if (!node->TEMP_iconHash.isEmpty()) {
                avatarUrl = Discord::Cdn::channelIcon(node->id, node->TEMP_iconHash,
                                                      desiredSize.width());
            }

            if (!avatarUrl.isEmpty())
                return avatarTracker.fetch(session->getImageManager(), avatarUrl, desiredSize, index,
                                           avatarAccountId, Core::PinGroup::ChannelList);
        }

        if (node->type == ChannelNode::Type::VoiceParticipant &&
            node->dmRecipientId.isValid()) {
            const QSize desiredSize(VoiceParticipantAvatarPx, VoiceParticipantAvatarPx);
            return avatarTracker.fetch(session->getImageManager(),
                                       node->voiceParticipantAvatarUrl, desiredSize, index,
                                       avatarAccountId, Core::PinGroup::ChannelList);
        }

        return {};
    }

    if (role == IdRole)
        return static_cast<quint64>(node->id);
    if (role == TypeRole)
        return static_cast<int>(node->type);
    if (role == PositionRole)
        return node->position;
    if (role == LastMessageIdRole)
        return static_cast<quint64>(node->lastMessageId);
    if (role == IsUnreadRole)
        return node->isUnread;
    if (role == MentionCountRole)
        return node->mentionCount;
    if (role == OwnMentionCountRole)
        return node->self.mentionCount;
    if (role == IsMutedRole)
        return node->isMuted;
    if (role == CollapsedRole)
        return node->collapsed;
    if (role == VoiceParticipantCountRole)
        return node->voiceParticipantCount;
    if (role == UserLimitRole)
        return node->userLimit;
    if (role == IconHashRole)
        return node->TEMP_iconHash;
    if (role == FolderColorRole) {
        if (node->folderColor.has_value())
            return static_cast<quint64>(node->folderColor.value());
        return {};
    }
    if (role == OwnerIdRole)
        return static_cast<quint64>(node->ownerId);

    if (role == PresenceBadgeRole) {
        if ((node->type != ChannelNode::Type::DMChannel &&
             node->type != ChannelNode::Type::VoiceParticipant) ||
            !node->dmRecipientId.isValid())
            return QVariant::fromValue(Core::PresenceBadge());

        ChannelNode *accNode = getAccountNodeFor(node);
        auto *instance = accNode ? session->client(accNode->id) : nullptr;
        if (!instance)
            return QVariant::fromValue(Core::PresenceBadge());

        return QVariant::fromValue(instance->presences()->badge(node->dmRecipientId));
    }

    if (role == IsConnectedVoiceChannelRole) {
        if (!node->listsVoiceParticipants())
            return false;
        ChannelNode *accNode = getAccountNodeFor(node);
        if (!accNode)
            return false;
        auto it = accountVoiceChannels.constFind(accNode->id);
        return it != accountVoiceChannels.constEnd() && it.value() == node->id;
    }

    if (role == ThreadJoinedRole) {
        if (node->type != ChannelNode::Type::Thread ||
            !node->parent ||
            node->parent->type != ChannelNode::Type::Channel)
            return false;
        ChannelNode *accNode = getAccountNodeFor(node);
        if (!accNode)
            return false;
        auto *instance = session->client(accNode->id);
        return instance && instance->isThreadJoined(node->id);
    }

    if (role == IsVoiceMutedRole || role == IsVoiceDeafenedRole || role == IsVoiceVideoRole || role == IsVoiceLiveRole) {
        if (node->type != ChannelNode::Type::VoiceParticipant)
            return false;
#ifndef ACHERON_NO_VOICE
        if (node->voiceMark == ChannelNode::VoiceMark::Left)
            return false;
        ChannelNode *accNode = getAccountNodeFor(node);
        if (!accNode)
            return false;
        auto *instance = session->client(accNode->id);
        if (!instance)
            return false;
        auto state = instance->voice()->voiceStateForUser(node->id);
        if (!state.has_value())
            return false;
        if (role == IsVoiceMutedRole)
            return state->selfMute.get() || state->mute.get();
        if (role == IsVoiceVideoRole)
            return state->selfVideo.get();
        if (role == IsVoiceLiveRole)
            return state->selfStream.valueOr(false);
        return state->selfDeaf.get() || state->deaf.get();
#else
        return false;
#endif
    }

    return {};
}

Qt::ItemFlags ChannelTreeModel::flags(const QModelIndex &index) const
{
    if (!index.isValid())
        return Qt::NoItemFlags;

    ChannelNode *node = nodeFromIndex(index);
    Qt::ItemFlags f = QAbstractItemModel::flags(index);

    if (node->opensChat())
        return f | Qt::ItemIsSelectable | Qt::ItemIsEnabled;

    // Folders should be enabled (for expansion) but not selectable
    if (node->type == ChannelNode::Type::Folder)
        return f | Qt::ItemIsEnabled;

    return f & ~Qt::ItemIsSelectable;
}

void ChannelTreeModel::addAccount(const Acheron::Core::AccountInfo &account)
{
    if (accountNodes.contains(account.id))
        return;

    auto *instance = session->client(account.id);

    beginInsertRows({}, root->children.size(), root->children.size());

    auto accNode = std::make_unique<ChannelNode>();
    accNode->id = account.id;
    accNode->name = account.displayName.isEmpty() ? account.username : account.displayName;
    accNode->type = ChannelNode::Type::Account;

    auto dmNode = std::make_unique<ChannelNode>();
    dmNode->name = "Direct Messages";
    dmNode->type = ChannelNode::Type::DMHeader;
    accNode->addChild(std::move(dmNode));

    accountNodes[account.id] = root->addChild(std::move(accNode));

    endInsertRows();
}

void ChannelTreeModel::removeAccount(Snowflake accountId)
{
    if (!accountNodes.contains(accountId))
        return;

    ChannelNode *nodeToRemove = accountNodes[accountId];
    QModelIndex idx = indexForNode(nodeToRemove);

    if (idx.isValid()) {
        beginRemoveRows(QModelIndex(), idx.row(), idx.row());
        root->children.erase(root->children.begin() + idx.row());
        accountNodes.remove(accountId);
        endRemoveRows();
    }
    accountVoiceChannels.remove(accountId);
    publishTotalMentionCount();
}

void ChannelTreeModel::populateFromReady(const Discord::Ready &ready)
{
    ChannelNode *accNode = accountNodes.value(ready.user->id, nullptr);
    if (!accNode)
        return;

    QModelIndex accIndex = indexForNode(accNode);

    auto *instance = session->client(ready.user->id);
    if (!instance)
        return;

    const auto &settings = instance->discord()->getSettings();

    QHash<Core::Snowflake, const Discord::GatewayGuild *> guildMap;
    for (const auto &guild : ready.guilds.get())
        guildMap.insert(guild.properties->id, &guild);

    // folders and unfolder'd guilds
    std::vector<std::unique_ptr<ChannelNode>> topLevelNodes;

    if (settings.guildFolders.has_value() && !settings.guildFolders->folders.isEmpty()) {
        const auto &folders = settings.guildFolders->folders;

        QSet<Core::Snowflake> guildIdsInFolders;
        for (const auto &folder : folders)
            for (const auto &guildId : folder.guildIds)
                guildIdsInFolders.insert(guildId);

        const auto &guilds = ready.guilds.get();
        for (auto it = guilds.rbegin(); it != guilds.rend(); ++it)
            if (!guildIdsInFolders.contains(it->properties->id))
                topLevelNodes.push_back(createGuildNode(*it, instance));

        for (const auto &folder : folders) {
            if (!folder.id.has_value()) {
                // folders with null ids are just guilds
                for (const auto &guildId : folder.guildIds)
                    if (guildMap.contains(guildId))
                        topLevelNodes.push_back(createGuildNode(*guildMap[guildId], instance));
            } else {
                auto folderNode = createFolderNode(folder);

                for (const auto &guildId : folder.guildIds)
                    if (guildMap.contains(guildId))
                        folderNode->addChild(createGuildNode(*guildMap[guildId], instance));

                if (!folderNode->children.empty())
                    topLevelNodes.push_back(std::move(folderNode));
            }
        }
    } else if (settings.guildFolders.has_value() &&
               !settings.guildFolders->guildPositions.isEmpty()) {
        const auto &positions = settings.guildFolders->guildPositions;
        QSet<Core::Snowflake> positioned;
        for (const auto &id : positions)
            positioned.insert(id);

        const auto &guilds = ready.guilds.get();
        for (auto it = guilds.rbegin(); it != guilds.rend(); ++it)
            if (!positioned.contains(it->properties->id))
                topLevelNodes.push_back(createGuildNode(*it, instance));

        for (const auto &guildId : positions)
            if (guildMap.contains(guildId))
                topLevelNodes.push_back(createGuildNode(*guildMap[guildId], instance));
    } else {
        const auto &guilds = ready.guilds.get();
        for (auto it = guilds.rbegin(); it != guilds.rend(); ++it)
            topLevelNodes.push_back(createGuildNode(*it, instance));
    }

    removeGuildsAndPrivateChannels(accNode);

    if (!topLevelNodes.empty()) {
        int startRow = accNode->children.size();
        int endRow = startRow + topLevelNodes.size() - 1;

        beginInsertRows(accIndex, startRow, endRow);
        for (auto &node : topLevelNodes)
            accNode->addChild(std::move(node));
        endInsertRows();
    }

    if (ready.privateChannels.hasValue() && !ready.privateChannels->isEmpty()) {
        ChannelNode *dmHeader = nullptr;
        for (const auto &child : accNode->children) {
            if (child->type == ChannelNode::Type::DMHeader) {
                dmHeader = child.get();
                break;
            }
        }

        if (!dmHeader)
            return;

        Storage::UserRepository userRepo(ready.user->id);

        const auto &dms = ready.privateChannels.get();

        QModelIndex dmHeaderIndex = indexForNode(dmHeader);
        int dmStartRow = 0;
        int dmEndRow = dms.size() - 1;

        beginInsertRows(dmHeaderIndex, dmStartRow, dmEndRow);
        for (const auto &channel : dms) {
            auto dmNode = std::make_unique<ChannelNode>();
            dmNode->id = channel.id;
            dmNode->type = ChannelNode::Type::DMChannel;
            dmNode->name = instance->users()->getPrivateChannelName(channel);
            dmNode->lastMessageId = channel.lastMessageId.hasValue()
                                            ? channel.lastMessageId.get()
                                            : channel.id.get();

            if (channel.recipients.hasValue()) {
                for (const auto &user : channel.recipients.get())
                    dmNode->recipientIds.append(user.id.get());
            } else if (channel.recipientIds.hasValue()) {
                dmNode->recipientIds = channel.recipientIds.get();
            }

            if (channel.type == Discord::ChannelType::DM && dmNode->recipientIds.size() == 1) {
                dmNode->dmRecipientId = dmNode->recipientIds.first();

                if (channel.recipients.hasValue() && !channel.recipients->isEmpty()) {
                    const auto &user = channel.recipients->first();
                    if (user.avatar.hasValue())
                        dmNode->dmAvatarHash = user.avatar.get();
                }

                if (dmNode->dmAvatarHash.isEmpty()) {
                    auto userOpt = userRepo.getUser(dmNode->dmRecipientId);
                    if (userOpt.has_value() && userOpt->avatar.hasValue())
                        dmNode->dmAvatarHash = userOpt->avatar.get();
                }
            } else if (channel.type == Discord::ChannelType::GROUP_DM) {
                if (channel.icon.hasValue())
                    dmNode->TEMP_iconHash = channel.icon.get();
            }

            dmHeader->addChild(std::move(dmNode));
        }
        endInsertRows();
    }

    refreshReadStates(accNode, instance);
    publishTotalMentionCount();
    showKnownVoiceParticipants(accNode);
}

bool ChannelTreeModel::listsGuildsOrPrivateChannels(Snowflake accountId) const
{
    const ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return false;

    return std::any_of(accNode->children.begin(), accNode->children.end(), [](const auto &child) {
        return child->type != ChannelNode::Type::DMHeader || !child->children.empty();
    });
}

void ChannelTreeModel::removeGuildsAndPrivateChannels(ChannelNode *accNode)
{
    if (temporaryThreadAccount == accNode->id) {
        temporaryThreadId = Snowflake::Invalid;
        temporaryThreadAccount = Snowflake::Invalid;
    }

    auto &children = accNode->children;
    const auto firstGuild = std::find_if(children.begin(), children.end(), [](const auto &child) { return child->type != ChannelNode::Type::DMHeader; });
    if (firstGuild != children.end()) {
        beginRemoveRows(indexForNode(accNode), static_cast<int>(firstGuild - children.begin()), static_cast<int>(children.size()) - 1);
        children.erase(firstGuild, children.end());
        endRemoveRows();
    }

    for (const auto &dmHeader : children) {
        if (dmHeader->children.empty())
            continue;
        beginRemoveRows(indexForNode(dmHeader.get()), 0, static_cast<int>(dmHeader->children.size()) - 1);
        dmHeader->children.clear();
        endRemoveRows();
    }
}

void ChannelTreeModel::showKnownVoiceParticipants(ChannelNode *accNode)
{
#ifndef ACHERON_NO_VOICE
    auto *instance = session->client(accNode->id);
    if (!instance)
        return;

    QList<Snowflake> channelIds;
    std::function<void(const ChannelNode *)> collect = [&](const ChannelNode *node) {
        if (node->listsVoiceParticipants()) {
            channelIds.append(node->id);
            return;
        }
        for (const auto &child : node->children)
            collect(child.get());
    };
    collect(accNode);

    for (Snowflake channelId : std::as_const(channelIds)) {
        updateVoiceCount(channelId, instance->voice()->channelVoiceUserCount(channelId), accNode->id);
        addKnownVoiceParticipants(channelId, accNode->id);
    }
#else
    Q_UNUSED(accNode);
#endif
}

ChannelNode *ChannelTreeModel::getAccountNodeFor(ChannelNode *node)
{
    ChannelNode *accountNode = node;
    while (accountNode && accountNode->type != ChannelNode::Type::Account)
        accountNode = accountNode->parent;
    return accountNode;
}

std::unique_ptr<ChannelNode> ChannelTreeModel::createGuildNode(const Discord::GatewayGuild &guild, Core::ClientInstance *instance)
{
    auto guildNode = std::make_unique<ChannelNode>();
    guildNode->id = guild.properties->id;
    guildNode->name = guild.properties->name;
    guildNode->type = ChannelNode::Type::Server;
    guildNode->TEMP_iconHash = guild.properties->icon;
    guildNode->ownerId = guild.properties->ownerId;
    guildNode->unavailable = guild.unavailable.hasValue() && guild.unavailable.get();
    if (guild.properties->rulesChannelId.hasValue() && guild.properties->rulesChannelId->isValid())
        guildNode->rulesChannelId = guild.properties->rulesChannelId.get();

    QHash<Snowflake, ChannelNode *> categoryMap;
    QHash<Snowflake, ChannelNode *> textChannelMap;
    std::vector<std::unique_ptr<ChannelNode>> categories;
    std::vector<std::unique_ptr<ChannelNode>> orphanChannels;

    for (const auto &channel : guild.channels.get()) {
        if (channel.type == Discord::ChannelType::GUILD_CATEGORY) {
            auto node = std::make_unique<ChannelNode>();
            node->id = channel.id;
            node->name = channel.name;
            node->type = ChannelNode::Type::Category;
            node->position = channel.position;
            node->parentId =
                    channel.parentId.hasValue() ? channel.parentId.get() : Core::Snowflake();
            categoryMap[channel.id] = node.get();
            categories.push_back(std::move(node));
        }
    }

    for (const auto &channel : guild.channels.get()) {
        auto nodeType = nodeTypeForChannel(channel.type);
        if (!nodeType || *nodeType == ChannelNode::Type::Category)
            continue;

        auto node = std::make_unique<ChannelNode>();
        node->id = channel.id;
        node->name = channel.name;
        node->type = *nodeType;
        node->position = channel.position;
        node->parentId = channel.parentId.hasValue() ? channel.parentId.get() : Core::Snowflake();
        node->isPrivate = isChannelPrivate(channel, guild.properties->id);
        node->isAnnouncement = channel.type == Discord::ChannelType::GUILD_NEWS;
        if (*nodeType == ChannelNode::Type::VoiceChannel && channel.userLimit.hasValue())
            node->userLimit = channel.userLimit.get();
        node->lastMessageId = channel.lastMessageId.hasValue() ? channel.lastMessageId.get()
                                                               : Core::Snowflake();

        ChannelNode *rawNode = node.get();
        bool placed = false;
        if (channel.parentId.hasValue() && channel.parentId->isValid()) {
            if (categoryMap.contains(channel.parentId.get())) {
                categoryMap[channel.parentId.get()]->addChild(std::move(node));
                placed = true;
            }
        } else {
            orphanChannels.push_back(std::move(node));
            placed = true;
        }
        if (placed && *nodeType == ChannelNode::Type::Channel)
            textChannelMap.insert(channel.id.get(), rawNode);
    }

    if (guild.threads.hasValue()) {
        for (const auto &thread : guild.threads.get()) {
            if (thread.isArchived() || !thread.parentId.hasValue())
                continue;
            if (instance && !instance->readState()->isThreadRelevant(thread))
                continue;
            auto it = textChannelMap.constFind(thread.parentId.get());
            if (it != textChannelMap.constEnd())
                it.value()->addChild(makeThreadNode(thread));
        }
        for (auto it = textChannelMap.begin(); it != textChannelMap.end(); ++it)
            std::sort(it.value()->children.begin(), it.value()->children.end(),
                      [](const auto &a, const auto &b) { return a->lastMessageId > b->lastMessageId; });
    }

    auto sorter = [](const auto &a, const auto &b) { return a->position < b->position; };

    std::sort(categories.begin(), categories.end(), sorter);
    std::sort(orphanChannels.begin(), orphanChannels.end(), sorter);
    for (const auto &category : categories)
        std::sort(category->children.begin(), category->children.end(), sorter);

    for (auto &node : orphanChannels)
        guildNode->addChild(std::move(node));
    for (auto &node : categories)
        guildNode->addChild(std::move(node));

    return guildNode;
}

std::unique_ptr<ChannelNode> ChannelTreeModel::makeThreadNode(const Discord::Channel &thread)
{
    auto node = std::make_unique<ChannelNode>();
    node->id = thread.id;
    node->name = thread.name.hasValue() ? thread.name.get() : QString();
    node->type = ChannelNode::Type::Thread;
    node->parentId = thread.parentId.hasValue() ? thread.parentId.get() : Core::Snowflake();
    node->isArchived = thread.isArchived();
    node->isPrivate = thread.type.hasValue() && thread.type.get() == Discord::ChannelType::PRIVATE_THREAD;
    node->lastMessageId = thread.effectiveLastMessageId();
    return node;
}

ChannelNode *ChannelTreeModel::insertThreadNode(const Discord::Channel &thread, Snowflake accountId, bool temporary)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode || !thread.parentId.hasValue())
        return nullptr;

    if (ChannelNode *existing = findChannelTreeNode(thread.id.get(), accNode))
        return existing;

    ChannelNode *parentChannel = findChannelTreeNode(thread.parentId.get(), accNode);
    if (!parentChannel || parentChannel->type != ChannelNode::Type::Channel)
        return nullptr;

    auto node = makeThreadNode(thread);
    node->isTemporary = temporary;
    ChannelNode *raw = node.get();

    int row = 0;
    for (; row < static_cast<int>(parentChannel->children.size()); ++row)
        if (parentChannel->children[row]->lastMessageId < node->lastMessageId)
            break;

    insertChildAt(parentChannel, row, std::move(node));

    if (auto *instance = session->client(accountId)) {
        setSelfReadState(raw, computeNodeReadState(raw, instance));
        updateNodeAggregates(parentChannel);
    }

    QModelIndex parentIdx = indexForNode(parentChannel);
    if (parentIdx.isValid())
        emit dataChanged(parentIdx, parentIdx);

    return raw;
}

void ChannelTreeModel::addThread(const Discord::Channel &thread, Snowflake accountId)
{
    if (thread.isArchived())
        return;

    auto *instance = session->client(accountId);
    if (!instance || !instance->isThreadJoined(thread.id.get()) ||
        !instance->readState()->isThreadRelevant(thread))
        return;
    insertThreadNode(thread, accountId);
}

void ChannelTreeModel::updateThread(const Discord::Channel &thread, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *node = findChannelTreeNode(thread.id.get(), accNode);

    if (thread.isArchived()) {
        if (!node)
            return;
        if (!node->isTemporary) {
            removeThread(thread.id.get(), accountId);
            return;
        }
        node->isArchived = true;
    } else if (!node) {
        addThread(thread, accountId);
        return;
    } else {
        node->isArchived = false;
    }

    if (thread.name.hasValue())
        node->name = thread.name.get();
    if (thread.lastMessageId.hasValue())
        node->lastMessageId = thread.effectiveLastMessageId();

    QModelIndex idx = indexForNode(node);
    if (idx.isValid())
        emit dataChanged(idx, idx, { Qt::DisplayRole, LastMessageIdRole });

    resortThread(node);
}

void ChannelTreeModel::removeThread(Snowflake threadId, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *node = findChannelTreeNode(threadId, accNode);
    if (!node || node->type != ChannelNode::Type::Thread)
        return;

    ChannelNode *parent = node->parent;
    if (!parent || parent->type != ChannelNode::Type::Channel)
        return;

    if (!removeChildRow(parent, node))
        return;

    updateNodeAggregates(parent);
    QModelIndex parentIdx = indexForNode(parent);
    if (parentIdx.isValid())
        emit dataChanged(parentIdx, parentIdx);
}

bool ChannelTreeModel::removeChildRow(ChannelNode *parent, ChannelNode *node)
{
    for (size_t i = 0; i < parent->children.size(); ++i) {
        if (parent->children[i].get() != node)
            continue;
        int row = static_cast<int>(i);
        beginRemoveRows(indexForNode(parent), row, row);
        parent->children.erase(parent->children.begin() + row);
        endRemoveRows();
        return true;
    }
    return false;
}

void ChannelTreeModel::resortThread(ChannelNode *node)
{
    ChannelNode *parent = node->parent;
    if (!parent || parent->type != ChannelNode::Type::Channel)
        return;

    auto &kids = parent->children;
    int row = -1;
    for (size_t i = 0; i < kids.size(); ++i)
        if (kids[i].get() == node) {
            row = static_cast<int>(i);
            break;
        }
    if (row == -1)
        return;

    int dest = static_cast<int>(kids.size());
    for (size_t i = 0; i < kids.size(); ++i) {
        if (static_cast<int>(i) == row)
            continue;
        if (kids[i]->lastMessageId < node->lastMessageId) {
            dest = static_cast<int>(i);
            break;
        }
    }
    if (dest == row || dest == row + 1)
        return;

    QModelIndex parentIdx = indexForNode(parent);
    if (!beginMoveRows(parentIdx, row, row, parentIdx, dest))
        return;
    auto moved = std::move(kids[row]);
    kids.erase(kids.begin() + row);
    kids.insert(kids.begin() + (dest > row ? dest - 1 : dest), std::move(moved));
    endMoveRows();
}

void ChannelTreeModel::syncThreads(Snowflake guildId, const QList<Snowflake> &parentIds,
                                   const QList<Discord::Channel> &threads, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;
    ChannelNode *guildNode = findGuildNodeById(guildId, accNode);
    if (!guildNode)
        return;

    auto *instance = session->client(accountId);

    for (const auto &thread : threads)
        updateThread(thread, accountId);

    QSet<Snowflake> parentFilter(parentIds.begin(), parentIds.end());
    QList<Snowflake> toRemove;
    std::function<void(ChannelNode *)> collect = [&](ChannelNode *node) {
        for (const auto &child : node->children) {
            if (child->type == ChannelNode::Type::Thread) {
                if (node->type != ChannelNode::Type::Channel)
                    continue;
                bool inScope = parentFilter.isEmpty() || parentFilter.contains(child->parentId);
                if (!inScope || child->isTemporary)
                    continue;
                bool keep = false;
                if (instance && instance->isThreadJoined(child->id)) {
                    auto ch = instance->getChannel(child->id);
                    keep = ch && instance->readState()->isThreadRelevant(*ch);
                }
                if (!keep)
                    toRemove.append(child->id);
            } else {
                collect(child.get());
            }
        }
    };
    collect(guildNode);

    for (Snowflake id : toRemove)
        removeThread(id, accountId);
}

void ChannelTreeModel::showTemporaryThread(const Discord::Channel &thread, Snowflake accountId)
{
    Snowflake threadId = thread.id.get();
    if (temporaryThreadId == threadId && temporaryThreadAccount == accountId)
        return;

    clearTemporaryThread();

    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *node = findChannelTreeNode(threadId, accNode);
    if (!node) {
        node = insertThreadNode(thread, accountId, true);
        if (!node)
            return;
    } else {
        node->isTemporary = true;
        QModelIndex idx = indexForNode(node);
        if (idx.isValid())
            emit dataChanged(idx, idx);
    }

    temporaryThreadId = threadId;
    temporaryThreadAccount = accountId;
}

void ChannelTreeModel::clearTemporaryThread(Snowflake exceptThreadId)
{
    if (!temporaryThreadId.isValid() || temporaryThreadId == exceptThreadId)
        return;

    Snowflake id = temporaryThreadId;
    Snowflake acc = temporaryThreadAccount;
    temporaryThreadId = Snowflake::Invalid;
    temporaryThreadAccount = Snowflake::Invalid;

    ChannelNode *accNode = accountNodes.value(acc, nullptr);
    if (!accNode)
        return;
    ChannelNode *node = findChannelTreeNode(id, accNode);
    if (node && node->type == ChannelNode::Type::Thread && node->isTemporary)
        removeThread(id, acc);
}

void ChannelTreeModel::promoteTemporaryThread(Snowflake threadId)
{
    if (temporaryThreadId == threadId) {
        temporaryThreadId = Snowflake::Invalid;
        temporaryThreadAccount = Snowflake::Invalid;
    }

    for (auto it = accountNodes.begin(); it != accountNodes.end(); ++it) {
        if (ChannelNode *node = findChannelTreeNode(threadId, it.value())) {
            node->isTemporary = false;
            return;
        }
    }
}

std::unique_ptr<ChannelNode> ChannelTreeModel::createFolderNode(const Proto::GuildFolder &folder)
{
    auto folderNode = std::make_unique<ChannelNode>();
    folderNode->type = ChannelNode::Type::Folder;
    folderNode->name = folder.name.value_or("Unnamed Folder");
    folderNode->folderName = folder.name;
    if (folder.color != Discord::BLURPLE)
        folderNode->folderColor = folder.color;
    folderNode->id = Core::Snowflake(folder.id.value());
    return folderNode;
}

ChannelNode *ChannelTreeModel::nodeFromIndex(const QModelIndex &index) const
{
    if (!index.isValid())
        return root.get();
    return static_cast<ChannelNode *>(index.internalPointer());
}
QModelIndex ChannelTreeModel::indexForNode(ChannelNode *node) const
{
    if (!node || node == root.get())
        return {};

    ChannelNode *parent = node->parent;
    if (!parent)
        parent = root.get();

    for (size_t i = 0; i < parent->children.size(); ++i) {
        if (parent->children[i].get() == node) {
            return createIndex(i, 0, node);
        }
    }
    return {};
}

ChannelNode *ChannelTreeModel::findChannelTreeNode(Snowflake channelId)
{
    return findChannelTreeNode(channelId, root.get());
}

ChannelNode *ChannelTreeModel::findChannelTreeNode(Snowflake channelId, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return nullptr;
    return findChannelTreeNode(channelId, accNode);
}

ChannelNode *ChannelTreeModel::findChannelTreeNode(Snowflake channelId, ChannelNode *searchRoot)
{
    if (!searchRoot)
        return nullptr;

    if (searchRoot->type != ChannelNode::Type::Server && searchRoot->id == channelId)
        return searchRoot;

    for (const auto &child : searchRoot->children) {
        if (ChannelNode *found = findChannelTreeNode(channelId, child.get()))
            return found;
    }

    return nullptr;
}

ChannelNode *ChannelTreeModel::findGuildNode(ChannelNode *node)
{
    while (node && node->type != ChannelNode::Type::Server)
        node = node->parent;
    return node;
}

ChannelNode *ChannelTreeModel::findCategoryNode(Snowflake categoryId, ChannelNode *guildNode)
{
    if (!guildNode || guildNode->type != ChannelNode::Type::Server)
        return nullptr;

    for (const auto &child : guildNode->children)
        if (child->type == ChannelNode::Type::Category && child->id == categoryId)
            return child.get();

    return nullptr;
}

QModelIndex ChannelTreeModel::serverIndex(Snowflake accountId, Snowflake guildId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return {};
    ChannelNode *guildNode = findGuildNodeById(guildId, accNode);
    return guildNode ? indexForNode(guildNode) : QModelIndex();
}

QModelIndex ChannelTreeModel::folderIndex(Snowflake accountId, Snowflake folderId)
{
    ChannelNode *folderNode = findFolderNodeById(accountNodes.value(accountId, nullptr), folderId);
    return folderNode ? indexForNode(folderNode) : QModelIndex();
}

QModelIndex ChannelTreeModel::dmHeaderIndex(Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return {};
    for (const auto &child : accNode->children)
        if (child->type == ChannelNode::Type::DMHeader)
            return indexForNode(child.get());
    return {};
}

ChannelNode *ChannelTreeModel::findGuildNodeById(Snowflake guildId, ChannelNode *accountNode)
{
    if (!accountNode || accountNode->type != ChannelNode::Type::Account)
        return nullptr;

    for (const auto &child : accountNode->children) {
        if (child->type == ChannelNode::Type::Server && child->id == guildId)
            return child.get();

        if (child->type == ChannelNode::Type::Folder) {
            for (const auto &folderChild : child->children)
                if (folderChild->type == ChannelNode::Type::Server && folderChild->id == guildId)
                    return folderChild.get();
        }
    }

    return nullptr;
}

ChannelNode *ChannelTreeModel::findFolderNodeById(ChannelNode *accountNode, Snowflake folderId)
{
    if (!accountNode)
        return nullptr;

    for (const auto &child : accountNode->children)
        if (child->type == ChannelNode::Type::Folder && child->id == folderId)
            return child.get();

    return nullptr;
}

void ChannelTreeModel::insertChildAt(ChannelNode *parent, int row, std::unique_ptr<ChannelNode> node)
{
    QModelIndex parentIdx = indexForNode(parent);
    beginInsertRows(parentIdx, row, row);
    node->parent = parent;
    parent->children.insert(parent->children.begin() + row, std::move(node));
    endInsertRows();
}

void ChannelTreeModel::addGuild(const Discord::GatewayGuild &guild, Snowflake accountId)
{
    if (!guild.properties.hasValue())
        return;

    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    auto *instance = session->client(accountId);
    Snowflake guildId = guild.properties->id.get();

    auto guildNode = createGuildNode(guild, instance);
    ChannelNode *guildPtr = guildNode.get();

    // compute read state on the detached subtree so the views see final values on insert
    if (instance)
        refreshReadStates(guildPtr, instance);

    // handle a (potentially) unavailable guild coming back
    if (ChannelNode *existing = findGuildNodeById(guildId, accNode)) {
        QModelIndex existingIdx = indexForNode(existing);

        if (!existing->unavailable) {
            existing->name = guildPtr->name;
            existing->TEMP_iconHash = guildPtr->TEMP_iconHash;
            if (guildPtr->rulesChannelId.isValid())
                existing->rulesChannelId = guildPtr->rulesChannelId;
            if (existingIdx.isValid())
                emit dataChanged(existingIdx, existingIdx);
            return;
        }

        ChannelNode *parentNode = existing->parent;
        if (!parentNode || !existingIdx.isValid())
            return;

        int existingRow = existingIdx.row();

        if (!removeChildRow(parentNode, existing))
            return;

        insertChildAt(parentNode, existingRow, std::move(guildNode));

        updateNodeAggregates(parentNode);
        return;
    }

    placeGuildNode(accNode, guildId, std::move(guildNode), instance);
}

void ChannelTreeModel::updateGuild(const Discord::Guild &guild, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *node = findGuildNodeById(guild.id.get(), accNode);
    if (!node)
        return;

    const Snowflake previousRulesChannel = node->rulesChannelId;
    node->name = guild.name;
    node->TEMP_iconHash = guild.icon;
    node->ownerId = guild.ownerId;
    node->rulesChannelId = guild.rulesChannelId.hasValue() ? guild.rulesChannelId.get() : Snowflake();

    QModelIndex idx = indexForNode(node);
    if (idx.isValid())
        emit dataChanged(idx, idx);

    if (previousRulesChannel == node->rulesChannelId)
        return;
    for (Snowflake channelId : { previousRulesChannel, node->rulesChannelId }) {
        const QModelIndex channelIndex = indexForNode(findChannelTreeNode(channelId, node));
        if (channelIndex.isValid())
            emit dataChanged(channelIndex, channelIndex);
    }
}

void ChannelTreeModel::removeGuild(Snowflake accountId, Snowflake guildId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *guildNode = findGuildNodeById(guildId, accNode);
    if (!guildNode)
        return;

    ChannelNode *parent = guildNode->parent;
    if (!parent)
        return;

    if (removeChildRow(parent, guildNode))
        updateNodeAggregates(parent);
}

void ChannelTreeModel::placeGuildNode(ChannelNode *accNode, Snowflake guildId,
                                      std::unique_ptr<ChannelNode> guildNode,
                                      Core::ClientInstance *instance)
{
    auto topRow = [accNode] {
        int r = 0;
        while (r < static_cast<int>(accNode->children.size()) &&
               accNode->children[r]->type == ChannelNode::Type::DMHeader)
            r++;
        return r;
    };

    const Proto::GuildFolder *folder = nullptr;
    if (instance) {
        const auto &settings = instance->discord()->getSettings();
        if (settings.guildFolders.has_value())
            for (const auto &f : settings.guildFolders->folders)
                if (f.id.has_value() && f.guildIds.contains(guildId)) {
                    folder = &f;
                    break;
                }
    }

    ChannelNode *parent = accNode;
    int row = topRow();

    if (folder) {
        if (ChannelNode *folderNode = findFolderNodeById(accNode, Core::Snowflake(folder->id.value()))) {
            parent = folderNode;
            row = 0;
            for (Snowflake gid : folder->guildIds) {
                if (gid == guildId)
                    break;
                for (const auto &c : folderNode->children)
                    if (c->type == ChannelNode::Type::Server && c->id == gid) {
                        row++;
                        break;
                    }
            }
        } else {
            auto newFolder = createFolderNode(*folder);
            newFolder->addChild(std::move(guildNode));
            aggregateChildren(newFolder.get());
            guildNode = std::move(newFolder);
        }
    }

    insertChildAt(parent, row, std::move(guildNode));

    if (parent->type == ChannelNode::Type::Folder)
        updateNodeAggregates(parent);
}

void ChannelTreeModel::addChannel(const Discord::ChannelCreate &event, Snowflake accountId)
{
    if (!event.channel.hasValue())
        return;

    const auto &channel = event.channel.get();

    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    if (channel.type == Discord::ChannelType::DM || channel.type == Discord::ChannelType::GROUP_DM) {
        ChannelNode *dmHeader = nullptr;
        for (const auto &child : accNode->children) {
            if (child->type == ChannelNode::Type::DMHeader) {
                dmHeader = child.get();
                break;
            }
        }

        if (!dmHeader)
            return;

        if (findChannelTreeNode(channel.id, dmHeader))
            return;

        auto *instance = session->client(accountId);
        if (!instance)
            return;

        Storage::UserRepository userRepo(accountId);

        auto dmNode = std::make_unique<ChannelNode>();
        dmNode->id = channel.id;
        dmNode->type = ChannelNode::Type::DMChannel;
        dmNode->name = instance->users()->getPrivateChannelName(channel);
        dmNode->lastMessageId = channel.lastMessageId.hasValue()
                                        ? channel.lastMessageId.get()
                                        : channel.id.get();

        if (channel.recipients.hasValue()) {
            for (const auto &user : channel.recipients.get())
                dmNode->recipientIds.append(user.id.get());
        } else if (channel.recipientIds.hasValue()) {
            dmNode->recipientIds = channel.recipientIds.get();
        }

        if (channel.type == Discord::ChannelType::DM && dmNode->recipientIds.size() == 1) {
            dmNode->dmRecipientId = dmNode->recipientIds.first();

            if (channel.recipients.hasValue() && !channel.recipients->isEmpty()) {
                const auto &user = channel.recipients->first();
                if (user.avatar.hasValue())
                    dmNode->dmAvatarHash = user.avatar.get();
            }

            if (dmNode->dmAvatarHash.isEmpty()) {
                auto userOpt = userRepo.getUser(dmNode->dmRecipientId);
                if (userOpt.has_value() && userOpt->avatar.hasValue())
                    dmNode->dmAvatarHash = userOpt->avatar.get();
            }
        } else if (channel.type == Discord::ChannelType::GROUP_DM) {
            if (channel.icon.hasValue())
                dmNode->TEMP_iconHash = channel.icon.get();
        }

        insertChildAt(dmHeader, 0, std::move(dmNode));
        addKnownVoiceParticipants(channel.id, accountId);

        return;
    }

    auto nodeType = nodeTypeForChannel(channel.type);
    if (!nodeType)
        return;

    if (!channel.guildId.hasValue())
        return;

    Snowflake guildId = channel.guildId.get();
    ChannelNode *guildNode = findGuildNodeById(guildId, accNode);
    if (!guildNode)
        return;

    if (findChannelTreeNode(channel.id, guildNode))
        return;

    auto node = std::make_unique<ChannelNode>();
    node->id = channel.id;
    node->name = channel.name;
    node->position = channel.position;
    node->parentId = channel.parentId.hasValue() ? channel.parentId.get() : Core::Snowflake();
    if (channel.lastMessageId.hasValue())
        node->lastMessageId = channel.lastMessageId.get();

    node->type = *nodeType;
    if (*nodeType == ChannelNode::Type::Category) {
        insertChildAt(guildNode, static_cast<int>(guildNode->children.size()), std::move(node));
    } else {
        node->isPrivate = isChannelPrivate(channel, guildId);
        node->isAnnouncement = channel.type == Discord::ChannelType::GUILD_NEWS;
        if (*nodeType == ChannelNode::Type::VoiceChannel && channel.userLimit.hasValue())
            node->userLimit = channel.userLimit.get();

        ChannelNode *parentNode = nullptr;
        if (node->parentId.isValid())
            parentNode = findCategoryNode(node->parentId, guildNode);
        if (!parentNode)
            parentNode = guildNode;

        insertChildAt(parentNode, static_cast<int>(parentNode->children.size()), std::move(node));

        // notify proxy to re-check category visibility
        if (parentNode->type == ChannelNode::Type::Category) {
            QModelIndex parentIdx = indexForNode(parentNode);
            if (parentIdx.isValid())
                emit dataChanged(parentIdx, parentIdx);
        }
    }
}

void ChannelTreeModel::updateChannel(const Discord::ChannelUpdate &update, Snowflake accountId)
{
    const auto &channel = update.channel.get();

    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *channelNode = findChannelTreeNode(channel.id, accNode);
    if (!channelNode)
        return;

    auto *instance = session->client(accountId);
    if (!instance)
        return;

    Core::Snowflake oldParentId = channelNode->parentId;
    Core::Snowflake newParentId =
            channel.parentId.hasValue() ? channel.parentId.get() : Core::Snowflake();

    bool parentChanged = oldParentId != newParentId;

    if (parentChanged) {
        ChannelNode *oldParent = channelNode->parent;
        ChannelNode *guildNode = findGuildNode(channelNode);

        if (!guildNode)
            return;

        QModelIndex oldParentIdx = indexForNode(oldParent);
        int oldRow = -1;
        for (size_t i = 0; i < oldParent->children.size(); ++i) {
            if (oldParent->children[i].get() == channelNode) {
                oldRow = i;
                break;
            }
        }

        if (oldRow == -1)
            return;

        beginRemoveRows(oldParentIdx, oldRow, oldRow);
        auto node = std::move(oldParent->children[oldRow]);
        oldParent->children.erase(oldParent->children.begin() + oldRow);
        endRemoveRows();

        node->name = channel.name.get();
        node->position = channel.position.get();
        node->parentId = newParentId;
        node->isPrivate = isChannelPrivate(channel, guildNode->id);
        node->isAnnouncement = channel.type == Discord::ChannelType::GUILD_NEWS;
        if (node->type == ChannelNode::Type::VoiceChannel && channel.userLimit.hasValue())
            node->userLimit = channel.userLimit.get();

        ChannelNode *newParent = nullptr;
        if (newParentId.isValid())
            newParent = findCategoryNode(newParentId, guildNode);
        else
            newParent = guildNode;

        if (!newParent) {
            qCWarning(LogUI) << "Could not find new parent for channel:" << channel.id.get();
            return;
        }

        // throw it wherever cuz the proxy will sort it
        int insertRow = newParent->children.size();

        QModelIndex newParentIdx = indexForNode(newParent);
        beginInsertRows(newParentIdx, insertRow, insertRow);
        node->parent = newParent;
        newParent->children.push_back(std::move(node));
        endInsertRows();

        // notify proxy to re-check category visibility
        if (oldParent->type == ChannelNode::Type::Category && oldParentIdx.isValid())
            emit dataChanged(oldParentIdx, oldParentIdx);
        if (newParent->type == ChannelNode::Type::Category && newParentIdx.isValid())
            emit dataChanged(newParentIdx, newParentIdx);
    } else {
        channelNode->name = channel.name.get();
        channelNode->position = channel.position.get();
        channelNode->parentId = newParentId;

        ChannelNode *guildNode = findGuildNode(channelNode);
        if (guildNode)
            channelNode->isPrivate = isChannelPrivate(channel, guildNode->id);
        channelNode->isAnnouncement = channel.type == Discord::ChannelType::GUILD_NEWS;

        if (channelNode->type == ChannelNode::Type::VoiceChannel && channel.userLimit.hasValue())
            channelNode->userLimit = channel.userLimit.get();

        QModelIndex idx = indexForNode(channelNode);
        if (idx.isValid())
            emit dataChanged(idx, idx, { Qt::DisplayRole, PositionRole });

        qCDebug(LogUI) << "Updated channel tree node:" << channel.id.get();
    }
}

void ChannelTreeModel::deleteChannel(const Discord::ChannelDelete &event, Snowflake accountId)
{
    if (!event.id.hasValue())
        return;

    Core::Snowflake channelId = event.id.get();

    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *channelNode = findChannelTreeNode(channelId, accNode);
    if (!channelNode)
        return;

    ChannelNode *parent = channelNode->parent;
    if (!parent)
        return;

    if (!removeChildRow(parent, channelNode))
        return;

    updateNodeAggregates(parent);

    // notify proxy to re-check category visibility
    QModelIndex parentIdx = indexForNode(parent);
    if (parent->type == ChannelNode::Type::Category && parentIdx.isValid())
        emit dataChanged(parentIdx, parentIdx);

    qCDebug(LogUI) << "Deleted channel tree node:" << channelId;
}

void ChannelTreeModel::invalidateGuildData(Snowflake guildId)
{
    for (auto it = accountNodes.begin(); it != accountNodes.end(); ++it) {
        ChannelNode *accountNode = it.value();
        ChannelNode *guildNode = findGuildNodeById(guildId, accountNode);
        if (guildNode) {
            QModelIndex guildIdx = indexForNode(guildNode);
            if (guildIdx.isValid()) {
                emitDataChangedRecursive(guildIdx);
            }
        }
    }
}

Core::ChannelReadState ChannelTreeModel::shownReadState(const ChannelNode *node)
{
    return { node->isUnread, node->mentionCount, node->isMuted, node->countsForGuildUnread };
}

bool ChannelTreeModel::notifyIfReadStateChanged(ChannelNode *node, const Core::ChannelReadState &before)
{
    if (shownReadState(node) == before)
        return false;

    QModelIndex idx = indexForNode(node);
    if (idx.isValid())
        emit dataChanged(idx, idx, { IsUnreadRole, MentionCountRole, IsMutedRole });
    return true;
}

void ChannelTreeModel::updateReadState(Snowflake channelId, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *channelNode = findChannelTreeNode(channelId, accNode);
    if (!channelNode)
        return;

    auto *instance = session->client(accountId);
    if (!instance)
        return;

    Core::ChannelReadState before = shownReadState(channelNode);
    setSelfReadState(channelNode, computeNodeReadState(channelNode, instance));
    if (notifyIfReadStateChanged(channelNode, before))
        updateNodeAggregates(channelNode->parent);
}

void ChannelTreeModel::updatePresence(Snowflake accountId, const QList<Snowflake> &userIds)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode || userIds.isEmpty())
        return;

    const QSet<Snowflake> changed(userIds.cbegin(), userIds.cend());

    std::function<void(ChannelNode *)> visit = [&](ChannelNode *node) {
        if ((node->type == ChannelNode::Type::DMChannel ||
             node->type == ChannelNode::Type::VoiceParticipant) &&
            node->dmRecipientId.isValid() && changed.contains(node->dmRecipientId)) {
            QModelIndex idx = indexForNode(node);
            if (idx.isValid())
                emit dataChanged(idx, idx, { PresenceBadgeRole });
        }

        for (const auto &child : node->children)
            visit(child.get());
    };

    visit(accNode);
}

void ChannelTreeModel::updateForumBadge(Snowflake forumId, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *node = findChannelTreeNode(forumId, accNode);
    if (!node || node->type != ChannelNode::Type::Forum)
        return;

    auto *instance = session->client(accountId);
    if (!instance)
        return;

    Core::ForumBadge badge = instance->forums()->badge(forumId);
    if (badge.count == node->forumBadgeCount && badge.isNew == node->forumBadgeIsNew)
        return;

    node->forumBadgeCount = badge.count;
    node->forumBadgeIsNew = badge.isNew;
    QModelIndex idx = indexForNode(node);
    if (idx.isValid())
        emit dataChanged(idx, idx);
}

void ChannelTreeModel::updateForumThreads(Snowflake forumId, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *forumNode = findChannelTreeNode(forumId, accNode);
    if (!forumNode || forumNode->type != ChannelNode::Type::Forum)
        return;

    auto *instance = session->client(accountId);
    if (!instance)
        return;

    const QList<Discord::Channel> posts = instance->forums()->joinedPosts(forumId);

    if (posts.size() == static_cast<int>(forumNode->children.size())) {
        bool same = true;
        for (int i = 0; i < posts.size() && same; i++)
            same = forumNode->children[i]->id == posts[i].id.get();
        if (same) {
            for (int i = 0; i < posts.size(); i++) {
                ChannelNode *child = forumNode->children[i].get();
                child->lastMessageId = posts[i].effectiveLastMessageId();
                const QString name = posts[i].name.hasValue() ? posts[i].name.get() : QString();
                if (child->name == name)
                    continue;
                child->name = name;
                QModelIndex idx = indexForNode(child);
                if (idx.isValid())
                    emit dataChanged(idx, idx);
            }
            return;
        }
    }

    QModelIndex forumIdx = indexForNode(forumNode);
    if (!forumIdx.isValid())
        return;

    if (!forumNode->children.empty()) {
        beginRemoveRows(forumIdx, 0, static_cast<int>(forumNode->children.size()) - 1);
        forumNode->children.clear();
        endRemoveRows();
    }

    if (!posts.isEmpty()) {
        beginInsertRows(forumIdx, 0, posts.size() - 1);
        for (const auto &post : posts) {
            auto node = std::make_unique<ChannelNode>();
            node->id = post.id.get();
            node->name = post.name.hasValue() ? post.name.get() : QString();
            node->type = ChannelNode::Type::Thread;
            node->parentId = forumId;
            node->lastMessageId = post.effectiveLastMessageId();
            ChannelNode *added = forumNode->addChild(std::move(node));
            setSelfReadState(added, computeNodeReadState(added, instance));
        }
        endInsertRows();
    }

    updateNodeAggregates(forumNode);
}

void ChannelTreeModel::updateGuildSettings(Snowflake guildId, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    auto *instance = session->client(accountId);
    if (!instance)
        return;

    ChannelNode *targetNode = nullptr;
    if (guildId == Snowflake(0)) {
        for (const auto &child : accNode->children) {
            if (child->type == ChannelNode::Type::DMHeader) {
                targetNode = child.get();
                break;
            }
        }
    } else {
        targetNode = findGuildNodeById(guildId, accNode);
    }

    if (!targetNode)
        return;

    refreshReadStates(targetNode, instance);
    QModelIndex targetIdx = indexForNode(targetNode);
    if (targetIdx.isValid())
        emitDataChangedRecursive(targetIdx);
    updateNodeAggregates(targetNode->parent);
}

Core::ChannelReadState ChannelTreeModel::computeNodeReadState(ChannelNode *node, Core::ClientInstance *instance)
{
    auto *readState = instance->readState();
    ChannelNode *guildNode = findGuildNode(node);
    Snowflake guildId = guildNode ? guildNode->id : Snowflake::Invalid;

    Core::ChannelReadState state;
    switch (node->type) {
    case ChannelNode::Type::Server:
        state.isMuted = readState->isGuildMuted(node->id);
        break;
    case ChannelNode::Type::Category:
        state.isMuted = readState->isChannelMuted(node->id);
        break;
    case ChannelNode::Type::Channel:
    case ChannelNode::Type::Forum:
        return readState->computeChannelReadState(node->id, guildId, node->parentId);
    case ChannelNode::Type::VoiceChannel:
        state = readState->computeChannelReadState(node->id, guildId, node->parentId);

        if (instance->voiceChannelId() != node->id)
            state.isUnread = false;
        return state;
    case ChannelNode::Type::DMChannel:
        return readState->computeDMReadState(node->id);
    case ChannelNode::Type::Thread: {
        Snowflake categoryId = node->parent ? node->parent->parentId : Snowflake::Invalid;
        if (node->parent && node->parent->type == ChannelNode::Type::Forum)
            return readState->computeForumPostReadState(node->id, guildId, node->parent->id, categoryId);
        return readState->computeThreadReadState(node->id, guildId, node->parentId, categoryId, instance->isThreadJoined(node->id));
    }
    default:
        break;
    }
    return state;
}

void ChannelTreeModel::setSelfReadState(ChannelNode *node, const Core::ChannelReadState &state)
{
    node->self = state;
    node->isMuted = state.isMuted;
    aggregateChildren(node);
}

void ChannelTreeModel::aggregateChildren(ChannelNode *node)
{
    node->isUnread = node->self.isUnread;
    node->mentionCount = node->self.mentionCount;
    node->countsForGuildUnread = node->self.countsForGuildUnread;
    for (const auto &child : node->children) {
        if (child->isUnread && !child->isMuted)
            node->isUnread = true;
        if (child->countsForGuildUnread)
            node->countsForGuildUnread = true;
        node->mentionCount += child->mentionCount;
    }

    if (node->type == ChannelNode::Type::Server || node->type == ChannelNode::Type::Folder ||
        node->type == ChannelNode::Type::DMHeader)
        node->isUnread = node->countsForGuildUnread;
}

void ChannelTreeModel::refreshReadStates(ChannelNode *node, Core::ClientInstance *instance)
{
    for (const auto &child : node->children)
        refreshReadStates(child.get(), instance);
    setSelfReadState(node, computeNodeReadState(node, instance));
}

void ChannelTreeModel::updateNodeAggregates(ChannelNode *node)
{
    for (; node && node != root.get(); node = node->parent) {
        Core::ChannelReadState before = shownReadState(node);
        aggregateChildren(node);
        if (!notifyIfReadStateChanged(node, before))
            return;
    }
    publishTotalMentionCount();
}

void ChannelTreeModel::publishTotalMentionCount()
{
    int total = 0;
    for (const auto &account : root->children)
        total += account->mentionCount;

    if (total == publishedMentionCount)
        return;

    int previous = std::exchange(publishedMentionCount, total);
    emit totalMentionCountChanged(total, previous);
}

void ChannelTreeModel::emitDataChangedRecursive(const QModelIndex &index)
{
    if (!index.isValid())
        return;

    emit dataChanged(index, index);

    int rows = rowCount(index);
    for (int i = 0; i < rows; ++i) {
        QModelIndex child = this->index(i, 0, index);
        if (child.isValid())
            emitDataChangedRecursive(child);
    }
}

void ChannelTreeModel::toggleCollapsed(const QModelIndex &index)
{
    ChannelNode *node = nodeFromIndex(index);
    if (!node)
        return;

    setCollapsed(index, !node->collapsed);
}

void ChannelTreeModel::setCollapsed(const QModelIndex &index, bool collapsed)
{
    ChannelNode *node = nodeFromIndex(index);
    if (!node || node->collapsed == collapsed)
        return;

    node->collapsed = collapsed;
    emit dataChanged(index, index, { CollapsedRole });
}

void ChannelTreeModel::updateChannelLastMessageId(Snowflake channelId, Snowflake messageId,
                                                  Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *channelNode = findChannelTreeNode(channelId, accNode);
    if (!channelNode)
        return;

    if (channelNode->lastMessageId.isValid() && messageId <= channelNode->lastMessageId)
        return;

    channelNode->lastMessageId = messageId;
    updateReadState(channelId, accountId);
}

void ChannelTreeModel::setAccountVoiceChannel(Snowflake accountId, Snowflake channelId)
{
    Snowflake previous = Snowflake::Invalid;
    if (auto it = accountVoiceChannels.constFind(accountId); it != accountVoiceChannels.constEnd())
        previous = it.value();
    if (previous == channelId)
        return;

    if (channelId.isValid())
        accountVoiceChannels.insert(accountId, channelId);
    else
        accountVoiceChannels.remove(accountId);

    if (previous.isValid())
        updateReadState(previous, accountId);
    if (channelId.isValid())
        updateReadState(channelId, accountId);
}

void ChannelTreeModel::updateVoiceCount(Snowflake channelId, int count, Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *channelNode = findChannelTreeNode(channelId, accNode);
    if (!channelNode || !channelNode->listsVoiceParticipants())
        return;

    if (channelNode->voiceParticipantCount == count)
        return;

    channelNode->voiceParticipantCount = count;

    QModelIndex idx = indexForNode(channelNode);
    if (idx.isValid())
        emit dataChanged(idx, idx, { VoiceParticipantCountRole });
}

void ChannelTreeModel::updateVoiceParticipant(Snowflake channelId, Snowflake userId, bool joined,
                                              Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *channelNode = findChannelTreeNode(channelId, accNode);
    if (!channelNode || !channelNode->listsVoiceParticipants())
        return;

    int existingRow = -1;
    for (size_t i = 0; i < channelNode->children.size(); ++i) {
        if (channelNode->children[i]->type == ChannelNode::Type::VoiceParticipant &&
            channelNode->children[i]->id == userId) {
            existingRow = static_cast<int>(i);
            break;
        }
    }

    QModelIndex channelIndex = indexForNode(channelNode);

    if (joined && existingRow != -1) {
        ChannelNode *existing = channelNode->children[existingRow].get();
        if (existing->voiceMark != ChannelNode::VoiceMark::Left)
            return;
        removeChildRow(channelNode, existing); // back before that went away
    }

    if (joined) {

        auto *instance = session->client(accountId);
        if (!instance)
            return;

        ChannelNode *guildNode = findGuildNode(channelNode);
        Snowflake guildId = guildNode ? guildNode->id : Snowflake::Invalid;

        QString displayName;
        QUrl avatarUrl = Discord::Cdn::defaultUserAvatar(userId, VoiceParticipantAvatarPx);
        auto user = instance->users()->getUser(userId);
        if (user) {
            displayName = instance->users()->getDisplayName(userId, guildId);
            avatarUrl = instance->users()->getAvatarUrl(*user, guildId, VoiceParticipantAvatarPx);
        }
        if (displayName.isEmpty())
            displayName = QString::number(static_cast<quint64>(userId));

        int insertRow = 0;
        for (size_t i = 0; i < channelNode->children.size(); ++i) {
            const auto &child = channelNode->children[i];
            if (child->type != ChannelNode::Type::VoiceParticipant)
                continue;
            if (QString::compare(child->name, displayName, Qt::CaseInsensitive) < 0)
                insertRow = static_cast<int>(i) + 1;
            else
                break;
        }

        auto participantNode = std::make_unique<ChannelNode>();
        participantNode->id = userId;
        participantNode->parentId = channelId;
        participantNode->type = ChannelNode::Type::VoiceParticipant;
        participantNode->name = displayName;
        participantNode->dmRecipientId = userId;
        participantNode->voiceParticipantAvatarUrl = avatarUrl;
        participantNode->parent = channelNode;

        beginInsertRows(channelIndex, insertRow, insertRow);
        channelNode->children.insert(channelNode->children.begin() + insertRow,
                                     std::move(participantNode));
        endInsertRows();
    } else {
        if (existingRow == -1)
            return;
        beginRemoveRows(channelIndex, existingRow, existingRow);
        channelNode->children.erase(channelNode->children.begin() + existingRow);
        endRemoveRows();
    }
}

void ChannelTreeModel::refreshVoiceParticipants(Snowflake accountId, Snowflake guildId, const QList<Snowflake> &userIds)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    Core::ClientInstance *instance = session->client(accountId);
    ChannelNode *guildNode = accNode ? findGuildNodeById(guildId, accNode) : nullptr;
    if (!guildNode || !instance)
        return;

    QList<QPair<Snowflake, Snowflake>> outdated; // channel, user
    std::function<void(ChannelNode *)> collect = [&](ChannelNode *node) {
        for (const auto &child : node->children) {
            if (child->type != ChannelNode::Type::VoiceParticipant) {
                collect(child.get());
                continue;
            }
            if (!userIds.contains(child->id) || child->voiceMark == ChannelNode::VoiceMark::Left)
                continue;
            const auto user = instance->users()->getUser(child->id);
            if (user && (child->name != instance->users()->getDisplayName(child->id, guildId) ||
                         child->voiceParticipantAvatarUrl != instance->users()->getAvatarUrl(*user, guildId, VoiceParticipantAvatarPx)))
                outdated.append({ node->id, child->id });
        }
    };
    collect(guildNode);

    // added again, as they're sorted by name
    for (const auto &[channelId, userId] : std::as_const(outdated)) {
        const ChannelNode *before = findVoiceParticipant(accountId, channelId, userId);
        const auto mark = before->voiceMark;
        const qint64 ends = before->voiceMarkEnds;
        updateVoiceParticipant(channelId, userId, false, accountId);
        updateVoiceParticipant(channelId, userId, true, accountId);
        if (mark != ChannelNode::VoiceMark::None)
            markVoiceParticipant(findVoiceParticipant(accountId, channelId, userId), mark, ends);
    }
}

ChannelNode *ChannelTreeModel::findVoiceParticipant(Snowflake accountId, Snowflake channelId, Snowflake userId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    ChannelNode *channelNode = accNode ? findChannelTreeNode(channelId, accNode) : nullptr;
    if (!channelNode)
        return nullptr;
    for (const auto &child : channelNode->children) {
        if (child->type == ChannelNode::Type::VoiceParticipant && child->id == userId)
            return child.get();
    }
    return nullptr;
}

void ChannelTreeModel::voiceParticipantChanged(Snowflake channelId, Snowflake userId, bool joined, Snowflake accountId)
{
    using VoiceMark = ChannelNode::VoiceMark;
    const qint64 ends = QDateTime::currentMSecsSinceEpoch() + recentVoiceSeconds * 1000LL;
    const bool isMarked = recentVoiceSeconds > 0 && userId != accountId;

    if (!joined && isMarked) {
        ChannelNode *node = findVoiceParticipant(accountId, channelId, userId);
        if (node && node->voiceMark != VoiceMark::Left)
            markVoiceParticipant(node, VoiceMark::Left, ends);
        return;
    }

    updateVoiceParticipant(channelId, userId, joined, accountId);
    if (joined && isMarked) {
        if (ChannelNode *node = findVoiceParticipant(accountId, channelId, userId))
            markVoiceParticipant(node, VoiceMark::Joined, ends);
    }
}

void ChannelTreeModel::markVoiceParticipant(ChannelNode *node, ChannelNode::VoiceMark mark, qint64 ends)
{
    node->voiceMark = mark;
    node->voiceMarkEnds = ends;
    const QModelIndex index = indexForNode(node);
    emit dataChanged(index, index);

    const int wait = static_cast<int>(qMax<qint64>(0, ends - QDateTime::currentMSecsSinceEpoch()));
    if (!voiceMarkTimer.isActive() || voiceMarkTimer.remainingTime() > wait)
        voiceMarkTimer.start(wait);
}

void ChannelTreeModel::endVoiceMarks()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    qint64 next = 0;
    QList<ChannelNode *> ended;
    std::function<void(ChannelNode *)> visit = [&](ChannelNode *node) {
        for (const auto &child : node->children) {
            if (child->type != ChannelNode::Type::VoiceParticipant)
                visit(child.get());
            else if (child->voiceMark != ChannelNode::VoiceMark::None && child->voiceMarkEnds <= now)
                ended.append(child.get());
            else if (child->voiceMark != ChannelNode::VoiceMark::None)
                next = next == 0 ? child->voiceMarkEnds : qMin(next, child->voiceMarkEnds);
        }
    };
    visit(root.get());

    for (ChannelNode *node : std::as_const(ended)) {
        if (node->voiceMark == ChannelNode::VoiceMark::Left) {
            removeChildRow(node->parent, node);
            continue;
        }
        node->voiceMark = ChannelNode::VoiceMark::None;
        const QModelIndex index = indexForNode(node);
        emit dataChanged(index, index);
    }
    if (next > 0)
        voiceMarkTimer.start(static_cast<int>(next - now));
}

void ChannelTreeModel::addKnownVoiceParticipants(Snowflake channelId, Snowflake accountId)
{
#ifndef ACHERON_NO_VOICE
    auto *instance = session->client(accountId);
    if (!instance)
        return;

    const QList<Snowflake> userIds = instance->voice()->channelVoiceUsers(channelId);
    for (Snowflake userId : userIds)
        updateVoiceParticipant(channelId, userId, true, accountId);
#else
    Q_UNUSED(channelId);
    Q_UNUSED(accountId);
#endif
}

void ChannelTreeModel::updateVoiceParticipantState(Snowflake channelId, Snowflake userId,
                                                   Snowflake accountId)
{
    ChannelNode *accNode = accountNodes.value(accountId, nullptr);
    if (!accNode)
        return;

    ChannelNode *channelNode = findChannelTreeNode(channelId, accNode);
    if (!channelNode || !channelNode->listsVoiceParticipants())
        return;

    for (auto &child : channelNode->children) {
        if (child->type == ChannelNode::Type::VoiceParticipant && child->id == userId) {
            QModelIndex idx = indexForNode(child.get());
            if (idx.isValid())
                emit dataChanged(idx, idx, { IsVoiceMutedRole, IsVoiceDeafenedRole, IsVoiceVideoRole, IsVoiceLiveRole });
            return;
        }
    }
}

void ChannelTreeModel::collectMarkableChannelIds(ChannelNode *node, QList<Snowflake> &out)
{
    if (node->opensChat())
        out.append(node->id);
    for (auto &child : node->children)
        collectMarkableChannelIds(child.get(), out);
}

QList<Snowflake> ChannelTreeModel::getMarkableChannelIds(const QModelIndex &index)
{
    QList<Snowflake> result;
    ChannelNode *node = nodeFromIndex(index);
    if (node)
        collectMarkableChannelIds(node, result);
    return result;
}

} // namespace UI
} // namespace Acheron
