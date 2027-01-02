#pragma once

#include <QString>
#include <QUrl>

#include <memory>
#include <vector>

#include "Core/ChannelReadState.hpp"
#include "Core/Snowflake.hpp"

namespace Acheron {
namespace UI {

struct ChannelNode
{
    enum class Type {
        Root,
        Account,
        DMHeader,
        Folder,
        Server,
        Category,
        Channel,
        Forum,
        Thread,
        VoiceChannel,
        VoiceParticipant,
        DMChannel,
    };

    Core::Snowflake id;
    QString name;
    Type type;
    int position = 0;
    Core::ChannelReadState self; // before descendants
    bool isUnread = false;
    int mentionCount = 0;
    bool isMuted = false;
    bool countsForGuildUnread = false;
    bool collapsed = false;
    bool unavailable = false;
    bool isArchived = false;
    bool isTemporary = false;
    bool isAnnouncement = false;
    Core::Snowflake parentId;
    Core::Snowflake rulesChannelId;
    Core::Snowflake ownerId;
    QString TEMP_iconHash;
    std::optional<QString> folderName;
    std::optional<uint64_t> folderColor;
    QList<Core::Snowflake> recipientIds;
    QString dmAvatarHash;
    Core::Snowflake dmRecipientId;
    QUrl voiceParticipantAvatarUrl;
    Core::Snowflake lastMessageId;
    bool isPrivate = false;
    int voiceParticipantCount = 0;
    int userLimit = 0;
    int forumBadgeCount = 0;
    bool forumBadgeIsNew = false;

    std::vector<std::unique_ptr<ChannelNode>> children;
    ChannelNode *parent = nullptr;

    [[nodiscard]] bool listsVoiceParticipants() const
    {
        return type == Type::VoiceChannel || type == Type::DMChannel;
    }

    [[nodiscard]] bool opensChat() const
    {
        return type == Type::Channel ||
               type == Type::VoiceChannel ||
               type == Type::DMChannel ||
               type == Type::Forum ||
               type == Type::Thread;
    }

    // text, then voice, then the categories, each by position
    [[nodiscard]] static int sortRank(Type type)
    {
        if (type == Type::Channel || type == Type::Forum)
            return 0;
        return type == Type::VoiceChannel ? 1 : 2;
    }

    ChannelNode *addChild(std::unique_ptr<ChannelNode> node)
    {
        node->parent = this;
        children.push_back(std::move(node));
        return children.back().get();
    }
};

// where a channel or category goes. Without an anchor it's first or last of its kind there
struct ChannelMove
{
    Core::Snowflake channelId;
    Core::Snowflake parentId; // invalid outside of the categories
    Core::Snowflake anchorId;
    bool after = false;
};

} // namespace UI
} // namespace Acheron
