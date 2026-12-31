#pragma once

#include <memory>

#include <QString>
#include <QStringList>
#include <QColor>
#include <QImage>
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>

#include "Enums.hpp"

#include "Core/Snowflake.hpp"
#include "Core/JsonUtils.hpp"
#include "CdnUrls.hpp"

namespace Acheron {
namespace Discord {

struct User : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<QString> username;
    Field<QString, false, true> globalName;
    Field<QString, false, true> avatar;
    Field<bool, true> bot;
    Field<QString, true, true> banner;
    Field<int, true, true> accentColor;
    Field<int, true> publicFlags;
    Field<PremiumType, true, true> premiumType;
    Field<QString, true> discriminator;
    Field<bool, true> mfaEnabled;
    Field<bool, true> system;

    static User fromJson(const QJsonObject &obj)
    {
        User user;
        get(obj, "id", user.id);
        get(obj, "username", user.username);
        get(obj, "global_name", user.globalName);
        get(obj, "avatar", user.avatar);
        get(obj, "bot", user.bot);
        get(obj, "banner", user.banner);
        get(obj, "accent_color", user.accentColor);
        get(obj, "public_flags", user.publicFlags);
        get(obj, "premium_type", user.premiumType);
        get(obj, "discriminator", user.discriminator);
        get(obj, "mfa_enabled", user.mfaEnabled);
        get(obj, "system", user.system);
        return user;
    }

    // the official client's name for system users and webhooks, which its "recently talked" mention suggestions skip
    [[nodiscard]] bool isNonUserBot() const
    {
        const QLatin1String webhookDiscriminator("0000");
        return system.valueOr(false) || (bot.valueOr(false) && discriminator.hasValue() && discriminator.get() == webhookDiscriminator);
    }

    QString tag() const
    {
        if (discriminator.hasValue() && !discriminator->isEmpty() && discriminator.get() != QLatin1String("0"))
            return username.get() + QLatin1Char('#') + discriminator.get();
        return username;
    }

    QString getDisplayName() const
    {
        if (globalName.hasValue() && !globalName->isEmpty())
            return globalName;
        return username;
    }
};

struct ActivityTimestamps : Core::JsonUtils::JsonObject
{
    // milliseconds
    Field<qint64, true> start;
    Field<qint64, true> end;

    static ActivityTimestamps fromJson(const QJsonObject &obj)
    {
        ActivityTimestamps timestamps;
        get(obj, "start", timestamps.start);
        get(obj, "end", timestamps.end);
        return timestamps;
    }

    bool operator==(const ActivityTimestamps &) const = default;
};

struct ActivityEmoji : Core::JsonUtils::JsonObject
{
    Field<QString, true> name;
    Field<Core::Snowflake, true, true> id;

    static ActivityEmoji fromJson(const QJsonObject &obj)
    {
        ActivityEmoji emoji;
        get(obj, "name", emoji.name);
        get(obj, "id", emoji.id);
        return emoji;
    }

    bool isUnicode() const { return !id.hasValue(); }

    QString nameText() const { return name.hasValue() ? name.get() : QString(); }

    QUrl stillImageUrl(int size) const
    {
        if (isUnicode())
            return {};
        return Cdn::emoji(*id, size, false);
    }

    bool operator==(const ActivityEmoji &) const = default;
};

struct ActivityParty : Core::JsonUtils::JsonObject
{
    int currentSize = 0;
    int maxSize = 0;

    static ActivityParty fromJson(const QJsonObject &obj)
    {
        ActivityParty party;

        const QJsonArray size = obj.value("size").toArray();
        if (size.size() >= 2) {
            party.currentSize = size[0].toInt();
            party.maxSize = size[1].toInt();
        }

        return party;
    }

    bool hasSize() const { return currentSize > 0; }

    bool operator==(const ActivityParty &) const = default;
};

struct ActivityAssets : Core::JsonUtils::JsonObject
{
    Field<QString, true> largeImage;
    Field<QString, true> largeText;
    Field<QString, true> smallImage;
    Field<QString, true> smallText;

    static ActivityAssets fromJson(const QJsonObject &obj)
    {
        ActivityAssets assets;
        get(obj, "large_image", assets.largeImage);
        get(obj, "large_text", assets.largeText);
        get(obj, "small_image", assets.smallImage);
        get(obj, "small_text", assets.smallText);
        return assets;
    }

    bool operator==(const ActivityAssets &) const = default;
};

struct Activity : Core::JsonUtils::JsonObject
{
    Field<QString, true> name;
    Field<ActivityType, true> type;
    Field<ActivityTimestamps, true> timestamps;
    Field<Core::Snowflake, true> applicationId;
    Field<StatusDisplayType, true, true> statusDisplayType;
    Field<QString, true, true> details;
    Field<QString, true, true> state;
    Field<ActivityFlags, true> flags;
    Field<ActivityEmoji, true, true> emoji;
    Field<ActivityParty, true> party;
    Field<ActivityAssets, true> assets;
    Field<qint64, true> createdAt;

    static Activity fromJson(const QJsonObject &obj)
    {
        Activity activity;
        get(obj, "name", activity.name);
        get(obj, "type", activity.type);
        get(obj, "timestamps", activity.timestamps);
        get(obj, "application_id", activity.applicationId);
        get(obj, "status_display_type", activity.statusDisplayType);
        get(obj, "details", activity.details);
        get(obj, "state", activity.state);
        get(obj, "flags", activity.flags);
        get(obj, "emoji", activity.emoji);
        get(obj, "party", activity.party);
        get(obj, "assets", activity.assets);
        get(obj, "created_at", activity.createdAt);
        return activity;
    }

    ActivityType kind() const
    {
        return type.hasValue() ? type.get() : ActivityType::PLAYING;
    }

    bool isCustom() const { return kind() == ActivityType::CUSTOM; }

    QString nameText() const { return name.hasValue() ? name.get() : QString(); }

    QString detailsText() const { return details.hasValue() ? details.get() : QString(); }

    QString stateText() const { return state.hasValue() ? state.get() : QString(); }

    qint64 createdAtMs() const { return createdAt.hasValue() ? createdAt.get() : 0; }

    qint64 startMs() const
    {
        if (timestamps.hasValue() && timestamps->start.hasValue())
            return timestamps->start.get();
        return createdAtMs();
    }

    qint64 endMs() const
    {
        if (timestamps.hasValue() && timestamps->end.hasValue())
            return timestamps->end.get();
        return 0;
    }

    bool operator==(const Activity &) const = default;

    bool hasFlag(ActivityFlag flag) const
    {
        return flags.hasValue() && flags->testFlag(flag);
    }
};

struct ClientStatus : Core::JsonUtils::JsonObject
{
    Field<QString, true> desktop;
    Field<QString, true> mobile;
    Field<QString, true> web;
    Field<QString, true> vr;

    static ClientStatus fromJson(const QJsonObject &obj)
    {
        ClientStatus status;
        get(obj, "desktop", status.desktop);
        get(obj, "mobile", status.mobile);
        get(obj, "web", status.web);
        get(obj, "vr", status.vr);
        return status;
    }

    bool isMobileOnly() const
    {
        auto isOnline = [](const auto &field) {
            return field.hasValue() && field.get() == "online";
        };
        return isOnline(mobile) && !isOnline(desktop) && !isOnline(vr);
    }
};

struct Presence : Core::JsonUtils::JsonObject
{
    // user might only hae an id
    Field<User, true> user;
    Field<Core::Snowflake, true> guildId;
    Field<QString, true> status;
    Field<QList<Activity>, true> activities;
    Field<ClientStatus, true> clientStatus;

    static Presence fromJson(const QJsonObject &obj)
    {
        Presence presence;
        get(obj, "user", presence.user);
        get(obj, "guild_id", presence.guildId);
        get(obj, "status", presence.status);
        get(obj, "activities", presence.activities);
        get(obj, "client_status", presence.clientStatus);

        if (!presence.user.hasValue() && obj.contains("user_id")) {
            User user;
            get(obj, "user_id", user.id);
            presence.user = user;
        }

        return presence;
    }

    Core::Snowflake userId() const
    {
        if (user.hasValue() && user->id.hasValue())
            return user->id.get();
        return Core::Snowflake();
    }

    StatusType statusType() const
    {
        return parseStatus(status.hasValue() ? status.get() : QString());
    }
};

struct UserSession : Core::JsonUtils::JsonObject
{
    Field<QString, true> sessionId;
    Field<QString, true> status;
    Field<QList<Activity>, true> activities;
    Field<bool, true> active;

    static UserSession fromJson(const QJsonObject &obj)
    {
        UserSession session;
        get(obj, "session_id", session.sessionId);
        get(obj, "status", session.status);
        get(obj, "activities", session.activities);
        get(obj, "active", session.active);
        return session;
    }
};

struct Member : Core::JsonUtils::JsonObject
{
    Field<User, true> user;
    Field<QString, true, true> nick;
    Field<QString, true, true> avatar;
    Field<QList<Core::Snowflake>, true> roles;
    Field<QDateTime, true> joinedAt;
    Field<QDateTime, true, true> premiumSince;
    Field<bool, true> deaf;
    Field<bool, true> mute;
    Field<int, true> flags;
    Field<bool, true> pending;
    Field<QDateTime, true, true> communicationDisabledUntil;
    Field<QDateTime, true, true> unusualDmActivityUntil;
    Field<Core::Snowflake, true> userId; // supplemental
    Field<Presence, true> presence;

    static constexpr int FlagQuarantinedName = 1 << 7;

    static Member fromJson(const QJsonObject &obj)
    {
        Member member;
        get(obj, "user", member.user);
        get(obj, "nick", member.nick);
        get(obj, "avatar", member.avatar);
        get(obj, "roles", member.roles);
        get(obj, "joined_at", member.joinedAt);
        get(obj, "premium_since", member.premiumSince);
        get(obj, "deaf", member.deaf);
        get(obj, "mute", member.mute);
        get(obj, "flags", member.flags);
        get(obj, "pending", member.pending);
        get(obj, "communication_disabled_until", member.communicationDisabledUntil);
        get(obj, "unusual_dm_activity_until", member.unusualDmActivityUntil);
        get(obj, "user_id", member.userId);
        get(obj, "presence", member.presence);
        return member;
    }
};

struct MentionedUser : User
{
    Field<Member, true> member;

    static MentionedUser fromJson(const QJsonObject &obj)
    {
        MentionedUser mentioned;
        static_cast<User &>(mentioned) = User::fromJson(obj);
        get(obj, "member", mentioned.member);
        return mentioned;
    }
};

struct RoleColors : Core::JsonUtils::JsonObject
{
    Field<int> primaryColor;
    Field<int, false, true> secondaryColor;
    Field<int, false, true> tertiaryColor;

    static RoleColors fromJson(const QJsonObject &obj)
    {
        RoleColors colors;
        get(obj, "primary_color", colors.primaryColor);
        get(obj, "secondary_color", colors.secondaryColor);
        get(obj, "tertiary_color", colors.tertiaryColor);
        return colors;
    }

    Core::OrderedJson toJson() const
    {
        Core::OrderedJson obj;
        insert(obj, "primary_color", primaryColor);
        insert(obj, "secondary_color", secondaryColor);
        insert(obj, "tertiary_color", tertiaryColor);
        return obj;
    }

    static RoleColors solid(int color)
    {
        RoleColors colors;
        colors.primaryColor = color;
        colors.secondaryColor = nullptr;
        colors.tertiaryColor = nullptr;
        return colors;
    }
};

struct RoleTags : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake, true> botId;
    Field<Core::Snowflake, true> integrationId;
    Field<Core::Snowflake, true> subscriptionListingId;
    bool premiumSubscriber = false;
    bool guildConnections = false;

    static RoleTags fromJson(const QJsonObject &obj)
    {
        RoleTags tags;
        get(obj, "bot_id", tags.botId);
        get(obj, "integration_id", tags.integrationId);
        get(obj, "subscription_listing_id", tags.subscriptionListingId);
        tags.premiumSubscriber = obj.contains("premium_subscriber");
        tags.guildConnections = obj.contains("guild_connections");
        return tags;
    }
};

struct Role : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<QString> name;
    Field<Permissions> permissions;
    Field<int> position;
    Field<int, true> color;
    Field<RoleColors, true, true> colors;
    Field<bool, true> hoist;
    Field<QString, true, true> icon;
    Field<QString, true, true> unicodeEmoji;
    Field<bool, true> managed;
    Field<bool, true> mentionable;
    Field<int, true> flags;
    Field<RoleTags, true> tags;
    QString tagsJson;

    static Role fromJson(const QJsonObject &obj)
    {
        Role role;
        get(obj, "id", role.id);
        get(obj, "name", role.name);
        if (obj.contains("permissions")) {
            QString permStr = obj["permissions"].toString();
            role.permissions = Permissions::fromInt(permStr.toULongLong());
        }
        get(obj, "position", role.position);
        get(obj, "color", role.color);
        get(obj, "colors", role.colors);
        get(obj, "hoist", role.hoist);
        get(obj, "icon", role.icon);
        get(obj, "unicode_emoji", role.unicodeEmoji);
        get(obj, "managed", role.managed);
        get(obj, "mentionable", role.mentionable);
        get(obj, "flags", role.flags);
        get(obj, "tags", role.tags);
        if (obj.contains("tags"))
            role.tagsJson = QString::fromUtf8(QJsonDocument(obj.value("tags").toObject()).toJson(QJsonDocument::Compact));
        return role;
    }

    [[nodiscard]] bool isManaged() const { return managed.valueOr(false); }

    bool hasColor() const
    {
        return color.hasValue() && color.get() != 0;
    }

    QColor getColor() const
    {
        return hasColor() ? QColor::fromRgb(color.get()) : QColor();
    }
};

struct PermissionOverwrite : Core::JsonUtils::JsonObject
{
    enum class Type {
        Role = 0,
        Member = 1,
    };

    Field<Core::Snowflake> id;
    Field<Type> type;
    Field<Permissions> allow;
    Field<Permissions> deny;

    static PermissionOverwrite fromJson(const QJsonObject &obj)
    {
        PermissionOverwrite overwrite;
        get(obj, "id", overwrite.id);
        if (obj.contains("type"))
            overwrite.type = static_cast<Type>(obj["type"].toInt());
        if (obj.contains("allow")) {
            QString allowStr = obj["allow"].toString();
            overwrite.allow = Permissions::fromInt(allowStr.toULongLong());
        }
        if (obj.contains("deny")) {
            QString denyStr = obj["deny"].toString();
            overwrite.deny = Permissions::fromInt(denyStr.toULongLong());
        }
        return overwrite;
    }
};

struct ThreadMetadata : Core::JsonUtils::JsonObject
{
    Field<bool> archived;
    Field<bool, true> locked;
    Field<int, true> autoArchiveDuration; // minutes
    Field<QDateTime, true> archiveTimestamp; // when the archive status last changed

    static ThreadMetadata fromJson(const QJsonObject &obj)
    {
        ThreadMetadata meta;
        get(obj, "archived", meta.archived);
        get(obj, "locked", meta.locked);
        get(obj, "auto_archive_duration", meta.autoArchiveDuration);
        get(obj, "archive_timestamp", meta.archiveTimestamp);
        return meta;
    }
};

struct ForumTag : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<QString> name;
    Field<Core::Snowflake, false, true> emojiId;
    Field<QString, false, true> emojiName;

    static ForumTag fromJson(const QJsonObject &obj)
    {
        ForumTag tag;
        get(obj, "id", tag.id);
        get(obj, "name", tag.name);
        get(obj, "emoji_id", tag.emojiId);
        get(obj, "emoji_name", tag.emojiName);
        return tag;
    }
};

struct ThreadMember : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake, true> id; // thread id
    Field<Core::Snowflake, true> userId;
    Field<QDateTime> joinTimestamp;

    static ThreadMember fromJson(const QJsonObject &obj)
    {
        ThreadMember member;
        get(obj, "id", member.id);
        get(obj, "user_id", member.userId);
        get(obj, "join_timestamp", member.joinTimestamp);
        return member;
    }
};

struct Channel : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<ChannelType> type;
    Field<QString, true, true> name;
    Field<QString, true, true> topic;
    Field<int, true> position;
    Field<Core::Snowflake, true> guildId;
    Field<Core::Snowflake, true, true> parentId;
    Field<QList<PermissionOverwrite>, true> permissionOverwrites;
    Field<QList<User>, true> recipients;
    Field<QList<Core::Snowflake>, true> recipientIds;
    Field<Core::Snowflake, true, true> lastMessageId;
    Field<QDateTime, true, true> lastPinTimestamp;
    Field<QString, true, true> icon;
    Field<Core::Snowflake, true> ownerId;
    Field<int, true> rateLimitPerUser;
    Field<int, true> userLimit;
    Field<bool, true> isMessageRequest;
    Field<bool, true> isSpam;

    // forum/thread specific
    Field<ThreadMetadata, true> threadMetadata;
    Field<ThreadMember, true> member;
    Field<QList<ForumTag>, true> availableTags;
    Field<QList<Core::Snowflake>, true> appliedTags;
    Field<int, true> messageCount;
    Field<int, true> memberCount;
    Field<int, true> totalMessageSent;
    Field<ChannelFlags, true> flags;
    Field<int, true, true> defaultSortOrder;

    // available_tags persistence
    QString availableTagsJson;

    static Channel fromJson(const QJsonObject &obj)
    {
        Channel channel;
        get(obj, "id", channel.id);
        get(obj, "type", channel.type);
        get(obj, "name", channel.name);
        get(obj, "topic", channel.topic);
        get(obj, "position", channel.position);
        get(obj, "guild_id", channel.guildId);
        get(obj, "parent_id", channel.parentId);
        get(obj, "permission_overwrites", channel.permissionOverwrites);
        get(obj, "recipients", channel.recipients);
        get(obj, "recipient_ids", channel.recipientIds);
        get(obj, "last_message_id", channel.lastMessageId);
        get(obj, "last_pin_timestamp", channel.lastPinTimestamp);
        get(obj, "icon", channel.icon);
        get(obj, "owner_id", channel.ownerId);
        get(obj, "rate_limit_per_user", channel.rateLimitPerUser);
        get(obj, "user_limit", channel.userLimit);
        get(obj, "is_message_request", channel.isMessageRequest);
        get(obj, "is_spam", channel.isSpam);
        get(obj, "thread_metadata", channel.threadMetadata);
        get(obj, "member", channel.member);
        get(obj, "available_tags", channel.availableTags);
        get(obj, "applied_tags", channel.appliedTags);
        get(obj, "message_count", channel.messageCount);
        get(obj, "member_count", channel.memberCount);
        get(obj, "total_message_sent", channel.totalMessageSent);
        get(obj, "flags", channel.flags);
        get(obj, "default_sort_order", channel.defaultSortOrder);

        if (obj.contains("available_tags")) {
            QJsonDocument doc(obj.value("available_tags").toArray());
            channel.availableTagsJson = QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
        }

        return channel;
    }

    Core::Snowflake effectiveLastMessageId() const
    {
        if (lastMessageId.hasValue() && lastMessageId->isValid())
            return lastMessageId.get();
        return id.get();
    }

    bool isArchived() const
    {
        return threadMetadata.hasValue() && threadMetadata->archived.hasValue() && threadMetadata->archived.get();
    }

    bool isPinned() const { return flags.hasValue() && flags->testFlag(ChannelFlag::PINNED); }

    bool isThread() const { return type.hasValue() && isThreadType(type.get()); }

    bool isVoice() const { return type.hasValue() && isVoiceType(type.get()); }

    bool isPendingMessageRequest() const
    {
        return (isMessageRequest.hasValue() && isMessageRequest.get()) || (isSpam.hasValue() && isSpam.get());
    }
};

struct Emoji : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake, false, true> id; // null for unicode emojis
    Field<QString> name;
    Field<bool, true> animated;
    Field<QList<Core::Snowflake>, true> roles;
    Field<bool, true> managed;
    Field<bool, true> available;
    Field<User, true> user;

    static Emoji fromJson(const QJsonObject &obj)
    {
        Emoji emoji;
        get(obj, "id", emoji.id);
        get(obj, "name", emoji.name);
        get(obj, "animated", emoji.animated);
        get(obj, "roles", emoji.roles);
        get(obj, "managed", emoji.managed);
        get(obj, "available", emoji.available);
        get(obj, "user", emoji.user);
        return emoji;
    }

    static Emoji unicode(const QString &surrogates)
    {
        Emoji emoji;
        emoji.id = nullptr;
        emoji.name = surrogates;
        return emoji;
    }

    static Emoji custom(Core::Snowflake id, const QString &name, bool animated)
    {
        Emoji emoji;
        emoji.id = id;
        emoji.name = name;
        emoji.animated = animated;
        return emoji;
    }

    bool isUnicode() const { return !id.hasValue(); }

    bool isAnimated() const { return animated.hasValue() && *animated; }

    [[nodiscard]] bool sameEmoji(const Emoji &other) const
    {
        if (isUnicode() != other.isUnicode())
            return false;
        return isUnicode() ? name.get() == other.name.get() : id.get() == other.id.get();
    }

    QString reactionKey() const
    {
        return isUnicode() ? name.get() : name.get() + ":" + id.get().toString();
    }

    QUrl getImageUrl(bool animatedFrames = false) const
    {
        if (isUnicode())
            return {};
        return Cdn::emoji(*id, 48, animatedFrames);
    }
};

struct GuildPremiumFeatures : Core::JsonUtils::JsonObject
{
    Field<int, true> additionalEmojiSlots;
    Field<int, true> additionalStickerSlots;

    static GuildPremiumFeatures fromJson(const QJsonObject &obj)
    {
        GuildPremiumFeatures features;
        get(obj, "additional_emoji_slots", features.additionalEmojiSlots);
        get(obj, "additional_sticker_slots", features.additionalStickerSlots);
        return features;
    }
};

struct GuildIncidentsData : Core::JsonUtils::JsonObject
{
    Field<QDateTime, true, true> invitesDisabledUntil;
    Field<QDateTime, true, true> dmsDisabledUntil;
    Field<int, true, true> lockdownDurationHours;

    static GuildIncidentsData fromJson(const QJsonObject &obj)
    {
        GuildIncidentsData data;
        get(obj, "invites_disabled_until", data.invitesDisabledUntil);
        get(obj, "dms_disabled_until", data.dmsDisabledUntil);
        get(obj, "lockdown_duration_hours", data.lockdownDurationHours);
        return data;
    }
};

struct Guild : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<QString> name;
    Field<QString> icon;
    Field<Core::Snowflake> ownerId;
    Field<QList<Role>, true> roles;
    Field<PremiumTier, true> premiumTier;
    Field<int, true> premiumSubscriptionCount;
    Field<Core::Snowflake, false, true> rulesChannelId;
    Field<MessageNotificationLevel, true> defaultMessageNotifications;
    Field<QList<QString>, true> features;
    Field<QString, true, true> description;
    Field<QString, true, true> banner;
    Field<QString, true, true> splash;
    Field<Core::Snowflake, true, true> afkChannelId;
    Field<int, true> afkTimeout;
    Field<Core::Snowflake, true, true> systemChannelId;
    Field<SystemChannelFlags, true> systemChannelFlags;
    Field<VerificationLevel, true> verificationLevel;
    Field<ExplicitContentFilter, true> explicitContentFilter;
    Field<MfaLevel, true> mfaLevel;
    Field<bool, true> premiumProgressBarEnabled;
    Field<GuildPremiumFeatures, true, true> premiumFeatures;
    Field<GuildIncidentsData, true, true> incidentsData;

    static Guild fromJson(const QJsonObject &obj)
    {
        Guild guild;
        get(obj, "id", guild.id);
        get(obj, "name", guild.name);
        get(obj, "icon", guild.icon);
        get(obj, "owner_id", guild.ownerId);
        get(obj, "roles", guild.roles);
        get(obj, "premium_tier", guild.premiumTier);
        get(obj, "premium_subscription_count", guild.premiumSubscriptionCount);
        get(obj, "rules_channel_id", guild.rulesChannelId);
        get(obj, "default_message_notifications", guild.defaultMessageNotifications);
        get(obj, "features", guild.features);
        get(obj, "description", guild.description);
        get(obj, "banner", guild.banner);
        get(obj, "splash", guild.splash);
        get(obj, "afk_channel_id", guild.afkChannelId);
        get(obj, "afk_timeout", guild.afkTimeout);
        get(obj, "system_channel_id", guild.systemChannelId);
        get(obj, "system_channel_flags", guild.systemChannelFlags);
        get(obj, "verification_level", guild.verificationLevel);
        get(obj, "explicit_content_filter", guild.explicitContentFilter);
        get(obj, "mfa_level", guild.mfaLevel);
        get(obj, "premium_progress_bar_enabled", guild.premiumProgressBarEnabled);
        get(obj, "premium_features", guild.premiumFeatures);
        get(obj, "incidents_data", guild.incidentsData);
        return guild;
    }

    [[nodiscard]] bool hasFeature(const QString &feature) const
    {
        return features.hasValue() && features->contains(feature);
    }

    [[nodiscard]] bool invitesPaused() const
    {
        if (hasFeature(QStringLiteral("INVITES_DISABLED")))
            return true;
        return incidentsData.hasValue() &&
               incidentsData->invitesDisabledUntil.hasValue() &&
               incidentsData->invitesDisabledUntil.get() > QDateTime::currentDateTimeUtc();
    }
};

struct Sticker : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<QString> name;
    Field<QString, true, true> description;
    Field<QString, true> tags;
    Field<StickerFormatType> formatType;
    Field<bool, true> available;
    Field<Core::Snowflake, true> guildId;
    Field<User, true> user;

    static Sticker fromJson(const QJsonObject &obj)
    {
        Sticker sticker;
        get(obj, "id", sticker.id);
        get(obj, "name", sticker.name);
        get(obj, "description", sticker.description);
        get(obj, "tags", sticker.tags);
        get(obj, "format_type", sticker.formatType);
        get(obj, "available", sticker.available);
        get(obj, "guild_id", sticker.guildId);
        get(obj, "user", sticker.user);
        return sticker;
    }
};

struct Ban : Core::JsonUtils::JsonObject
{
    Field<User> user;
    Field<QString, false, true> reason;

    static Ban fromJson(const QJsonObject &obj)
    {
        Ban ban;
        get(obj, "user", ban.user);
        get(obj, "reason", ban.reason);
        return ban;
    }
};

struct Invite : Core::JsonUtils::JsonObject
{
    Field<QString> code;
    Field<Core::Snowflake, true> guildId;
    Field<Core::Snowflake, true> channelId;
    Field<Channel, true, true> channel;
    Field<User, true> inviter;
    Field<int, true> uses;
    Field<int, true> maxUses;
    Field<int, true> maxAge;
    Field<bool, true> temporary;
    Field<QDateTime, true> createdAt;
    Field<QDateTime, true, true> expiresAt;

    static Invite fromJson(const QJsonObject &obj)
    {
        Invite invite;
        get(obj, "code", invite.code);
        get(obj, "guild_id", invite.guildId);
        get(obj, "channel_id", invite.channelId);
        get(obj, "channel", invite.channel);
        get(obj, "inviter", invite.inviter);
        get(obj, "uses", invite.uses);
        get(obj, "max_uses", invite.maxUses);
        get(obj, "max_age", invite.maxAge);
        get(obj, "temporary", invite.temporary);
        get(obj, "created_at", invite.createdAt);
        get(obj, "expires_at", invite.expiresAt);
        return invite;
    }

    [[nodiscard]] Core::Snowflake resolvedChannelId() const
    {
        if (channelId.hasValue())
            return channelId.get();
        if (channel.hasValue())
            return channel->id.get();
        return {};
    }

    [[nodiscard]] QDateTime expiryTime() const
    {
        if (expiresAt.hasValue() && expiresAt->isValid())
            return expiresAt.get();
        if (maxAge.valueOr(0) > 0 && createdAt.hasValue())
            return createdAt->addSecs(maxAge.get());
        return {};
    }

    [[nodiscard]] bool hasExpired(const QDateTime &now) const
    {
        const QDateTime expiry = expiryTime();
        return expiry.isValid() && expiry <= now;
    }
};

struct VoiceState : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake, true> guildId;
    Field<Core::Snowflake, false, true> channelId;
    Field<Core::Snowflake> userId;
    Field<QString> sessionId;
    Field<bool> deaf;
    Field<bool> mute;
    Field<bool> selfDeaf;
    Field<bool> selfMute;
    Field<bool, true> selfStream;
    Field<bool> selfVideo;
    Field<bool> suppress;
    Field<QString, true> requestToSpeakTimestamp;

    [[nodiscard]] Core::Snowflake channel() const { return channelId.isNull() ? Core::Snowflake::Invalid : channelId.get(); }
    [[nodiscard]] bool isHeldBy(const QString &gatewaySessionId) const { return gatewaySessionId.isEmpty() || sessionId.get() == gatewaySessionId; }

    static VoiceState fromJson(const QJsonObject &obj)
    {
        VoiceState state;
        get(obj, "guild_id", state.guildId);
        get(obj, "channel_id", state.channelId);
        get(obj, "user_id", state.userId);
        get(obj, "session_id", state.sessionId);
        get(obj, "deaf", state.deaf);
        get(obj, "mute", state.mute);
        get(obj, "self_deaf", state.selfDeaf);
        get(obj, "self_mute", state.selfMute);
        get(obj, "self_stream", state.selfStream);
        get(obj, "self_video", state.selfVideo);
        get(obj, "suppress", state.suppress);
        get(obj, "request_to_speak_timestamp", state.requestToSpeakTimestamp);
        return state;
    }
};

struct GatewayGuild : Core::JsonUtils::JsonObject
{
    Field<Guild> properties;
    Field<QList<Channel>> channels;
    // active/joined
    Field<QList<Channel>, true> threads;
    Field<QList<Role>, true> roles;
    Field<QList<Emoji>, true> emojis;
    Field<QList<Member>, true> members;
    // only sometimes
    Field<QList<Presence>, true> presences;
    Field<QDateTime, true> joinedAt;
    Field<bool, true> unavailable;

    static GatewayGuild fromJson(const QJsonObject &obj)
    {
        GatewayGuild guild;
        get(obj, "properties", guild.properties);
        get(obj, "channels", guild.channels);
        get(obj, "threads", guild.threads);
        get(obj, "roles", guild.roles);
        get(obj, "emojis", guild.emojis);
        get(obj, "members", guild.members);
        get(obj, "presences", guild.presences);
        get(obj, "joined_at", guild.joinedAt);
        get(obj, "unavailable", guild.unavailable);
        if (obj.contains("premium_subscription_count"))
            get(obj, "premium_subscription_count", guild.properties->premiumSubscriptionCount);
        return guild;
    }

    Guild asGuild() const
    {
        Guild guild = properties;
        guild.roles = roles;
        return guild;
    }
};

struct EmbedFooter : Core::JsonUtils::JsonObject
{
    Field<QString> text;
    Field<QString, true> iconUrl;
    Field<QString, true> proxyIconUrl;

    static EmbedFooter fromJson(const QJsonObject &obj)
    {
        EmbedFooter footer;
        get(obj, "text", footer.text);
        get(obj, "icon_url", footer.iconUrl);
        get(obj, "proxy_icon_url", footer.proxyIconUrl);
        return footer;
    }
};

struct EmbedMedia : Core::JsonUtils::JsonObject
{
    static constexpr int IsAnimatedFlag = 1 << 5;

    Field<QString> url;
    Field<QString, true> proxyUrl;
    Field<int, true> width;
    Field<int, true> height;
    Field<QString, true> contentType;
    Field<int, true> flags;

    static EmbedMedia fromJson(const QJsonObject &obj)
    {
        EmbedMedia image;
        get(obj, "url", image.url);
        get(obj, "proxy_url", image.proxyUrl);
        get(obj, "width", image.width);
        get(obj, "height", image.height);
        get(obj, "content_type", image.contentType);
        get(obj, "flags", image.flags);
        return image;
    }

    [[nodiscard]] bool isFlaggedAnimated() const { return flags.hasValue() && (*flags & IsAnimatedFlag); }
    [[nodiscard]] bool hasSize() const { return width.hasValue() && height.hasValue() && *width > 0 && *height > 0; }
};

struct EmbedProvider : Core::JsonUtils::JsonObject
{
    Field<QString, true> name;
    Field<QString, true> url;

    static EmbedProvider fromJson(const QJsonObject &obj)
    {
        EmbedProvider provider;
        get(obj, "name", provider.name);
        get(obj, "url", provider.url);
        return provider;
    }
};

struct EmbedAuthor : Core::JsonUtils::JsonObject
{
    Field<QString> name;
    Field<QString, true> url;
    Field<QString, true> iconUrl;
    Field<QString, true> proxyIconUrl;

    static EmbedAuthor fromJson(const QJsonObject &obj)
    {
        EmbedAuthor author;
        get(obj, "name", author.name);
        get(obj, "url", author.url);
        get(obj, "icon_url", author.iconUrl);
        get(obj, "proxy_icon_url", author.proxyIconUrl);
        return author;
    }
};

struct EmbedField : Core::JsonUtils::JsonObject
{
    Field<QString> name;
    Field<QString> value;
    Field<bool, true> isInline;

    static EmbedField fromJson(const QJsonObject &obj)
    {
        EmbedField field;
        get(obj, "name", field.name);
        get(obj, "value", field.value);
        get(obj, "inline", field.isInline);
        return field;
    }
};

struct Embed : Core::JsonUtils::JsonObject
{
    Field<QString, true> title;
    Field<QString, true> type;
    Field<QString, true> description;
    Field<QString, true> url;
    Field<QDateTime, true> timestamp;
    Field<int, true> color;
    Field<EmbedFooter, true> footer;
    Field<EmbedMedia, true> image;
    Field<EmbedMedia, true> thumbnail;
    Field<EmbedMedia, true> video;
    Field<EmbedProvider, true> provider;
    Field<EmbedAuthor, true> author;
    Field<QList<EmbedField>, true> fields;

    static Embed fromJson(const QJsonObject &obj)
    {
        Embed embed;
        get(obj, "title", embed.title);
        get(obj, "type", embed.type);
        get(obj, "description", embed.description);
        get(obj, "url", embed.url);
        get(obj, "timestamp", embed.timestamp);
        get(obj, "color", embed.color);
        get(obj, "footer", embed.footer);
        get(obj, "image", embed.image);
        get(obj, "thumbnail", embed.thumbnail);
        get(obj, "video", embed.video);
        get(obj, "provider", embed.provider);
        get(obj, "author", embed.author);
        get(obj, "fields", embed.fields);
        return embed;
    }

    [[nodiscard]] bool isBareMedia() const
    {
        const QString kind = type.hasValue() ? *type : QString();
        const bool isGifv = kind == QLatin1String("gifv");
        const bool isImage = kind == QLatin1String("image");
        if (!isGifv && !isImage)
            return false;

        const bool sizedThumbnail = thumbnail.hasValue() && thumbnail->hasSize();
        const bool sizedVideo = video.hasValue() && video->hasSize();
        const bool videoIsProxied = sizedVideo && video->proxyUrl.hasValue();
        const bool showsImage = (image.hasValue() && image->hasSize()) || (isImage && sizedThumbnail);
        const bool videoHasPoster = (isGifv && sizedThumbnail) || videoIsProxied;
        const bool showsVideo = sizedVideo && videoHasPoster && (videoIsProxied || video->url->startsWith(QLatin1String("https:"), Qt::CaseInsensitive));
        if (!showsImage && !showsVideo)
            return false;

        return isGifv || (!author.hasValue() && !title.hasValue());
    }
};

struct Attachment : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<QString> filename;
    Field<QString, true> contentType;
    Field<qint64> size;
    Field<QString> url;
    Field<QString> proxyUrl;
    Field<int, true> width;
    Field<int, true> height;
    Field<double, true> durationSecs;
    Field<AttachmentFlags, true> flags;

    // local preview of pasted bitmaps
    QImage localPreview;

    static Attachment fromJson(const QJsonObject &obj)
    {
        Attachment att;
        get(obj, "id", att.id);
        get(obj, "filename", att.filename);
        get(obj, "content_type", att.contentType);
        get(obj, "size", att.size);
        get(obj, "url", att.url);
        get(obj, "proxy_url", att.proxyUrl);
        get(obj, "width", att.width);
        get(obj, "height", att.height);
        get(obj, "duration_secs", att.durationSecs);
        get(obj, "flags", att.flags);
        return att;
    }

    bool isImage() const
    {
        if (!contentType.hasValue())
            return false;
        return contentType->startsWith("image/");
    }

    bool hasPictureSize() const
    {
        return width.hasValue() && *width > 0 && height.hasValue() && *height > 0;
    }

    bool isSpoiler() const
    {
        return flags.hasValue() && flags->testFlag(AttachmentFlag::IS_SPOILER);
    }

    [[nodiscard]] bool isFlaggedAnimated() const
    {
        return flags.hasValue() && flags->testFlag(AttachmentFlag::IS_ANIMATED);
    }
};

struct ReactionCountDetails : Core::JsonUtils::JsonObject
{
    Field<int> burst;
    Field<int> normal;

    static ReactionCountDetails fromJson(const QJsonObject &obj)
    {
        ReactionCountDetails details;
        get(obj, "burst", details.burst);
        get(obj, "normal", details.normal);
        return details;
    }
};

struct StickerItem : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<QString> name;
    Field<StickerFormatType> formatType;

    static StickerItem fromJson(const QJsonObject &obj)
    {
        StickerItem sticker;
        get(obj, "id", sticker.id);
        get(obj, "name", sticker.name);
        get(obj, "format_type", sticker.formatType);
        return sticker;
    }
};

struct Reaction : Core::JsonUtils::JsonObject
{
    Field<Emoji> emoji;
    Field<int> count;
    Field<ReactionCountDetails, true> countDetails;
    Field<bool> me;
    Field<bool, true> meBurst;
    Field<int, true> burstCount;
    Field<QList<QString>, true> burstColors;

    static Reaction fromJson(const QJsonObject &obj)
    {
        Reaction reaction;
        get(obj, "emoji", reaction.emoji);
        get(obj, "count", reaction.count);
        get(obj, "count_details", reaction.countDetails);
        get(obj, "me", reaction.me);
        get(obj, "me_burst", reaction.meBurst);
        get(obj, "burst_count", reaction.burstCount);
        get(obj, "burst_colors", reaction.burstColors);
        return reaction;
    }

    [[nodiscard]] int normalCount() const { return countDetails.hasValue() ? countDetails->normal.get() : count.get(); }
    [[nodiscard]] int superCount() const { return countDetails.hasValue() ? countDetails->burst.get() : 0; }

    QColor getBrightestBurstColor() const
    {
        if (!burstColors.hasValue() || burstColors->isEmpty())
            return {};

        QColor best;
        float maxSaturation = -1;

        for (const QString &hex : *burstColors) {
            QColor color(hex);
            if (!color.isValid())
                continue;
            if (color.saturationF() > maxSaturation) {
                maxSaturation = color.saturationF();
                best = color;
            }
        }

        return best;
    }
};

struct MessageReference : Core::JsonUtils::JsonObject
{
    Field<MessageReferenceType, true> type;
    Field<Core::Snowflake, true> messageId;
    Field<Core::Snowflake, true> channelId;
    Field<Core::Snowflake, true> guildId;

    static MessageReference fromJson(const QJsonObject &obj)
    {
        MessageReference ref;
        get(obj, "type", ref.type);
        get(obj, "message_id", ref.messageId);
        get(obj, "channel_id", ref.channelId);
        get(obj, "guild_id", ref.guildId);
        return ref;
    }
};

struct SelectOption
{
    QString label;
    QString value;
    QString description;
    bool chosen = false;
};

// a button or a menu on a bot's message
struct MessageComponent : Core::JsonUtils::JsonObject
{
    enum class Type {
        ActionRow = 1,
        Button = 2,
        StringSelect = 3,
        UserSelect = 5,
        ChannelSelect = 8,
        Section = 9,
        Container = 17,
    };

    enum class Style {
        Primary = 1,
        Secondary = 2,
        Success = 3,
        Danger = 4,
        Link = 5,
        Premium = 6,
    };

    Type type = Type::Button;
    Style style = Style::Secondary;
    QString customId;
    QString label; // or the placeholder of a menu
    QString url;
    bool disabled = false;
    Field<Emoji, true> emoji;
    QList<SelectOption> options;
    int minValues = 1;
    int maxValues = 1;

    [[nodiscard]] bool isMenu() const { return type != Type::Button; }

    static MessageComponent fromJson(const QJsonObject &obj)
    {
        MessageComponent component;
        component.type = static_cast<Type>(obj.value("type").toInt());
        component.style = static_cast<Style>(obj.value("style").toInt(static_cast<int>(Style::Secondary)));
        component.customId = obj.value("custom_id").toString();
        component.label = obj.value(component.isMenu() ? "placeholder" : "label").toString();
        component.url = obj.value("url").toString();
        component.disabled = obj.value("disabled").toBool();
        get(obj, "emoji", component.emoji);
        for (const QJsonValue &value : obj.value("options").toArray()) {
            const QJsonObject option = value.toObject();
            component.options.append({ option.value("label").toString(), option.value("value").toString(), option.value("description").toString(), option.value("default").toBool() });
        }
        component.minValues = obj.value("min_values").toInt(1);
        component.maxValues = obj.value("max_values").toInt(1);
        return component;
    }

    // the rows of buttons and menus, also of those inside of something else
    static QList<QList<MessageComponent>> rowsFromJson(const QJsonArray &components)
    {
        const auto isShown = [](const QJsonObject &obj) {
            const auto type = static_cast<Type>(obj.value("type").toInt());
            if (type == Type::Button)
                return static_cast<Style>(obj.value("style").toInt()) != Style::Premium;
            return type == Type::StringSelect || (type >= Type::UserSelect && type <= Type::ChannelSelect);
        };

        QList<QList<MessageComponent>> rows;
        for (const QJsonValue &value : components) {
            const QJsonObject obj = value.toObject();
            const auto type = static_cast<Type>(obj.value("type").toInt());
            QList<MessageComponent> row;
            if (type == Type::Container) {
                rows += rowsFromJson(obj.value("components").toArray());
            } else if (type == Type::ActionRow) {
                for (const QJsonValue &child : obj.value("components").toArray()) {
                    if (isShown(child.toObject()))
                        row.append(fromJson(child.toObject()));
                }
            } else if (type == Type::Section && isShown(obj.value("accessory").toObject())) {
                row.append(fromJson(obj.value("accessory").toObject()));
            }
            if (!row.isEmpty())
                rows.append(row);
        }
        return rows;
    }
};

struct Message : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<QString, true> nonce;
    Field<Core::Snowflake> channelId;
    Field<User> author;
    Field<QString> content;
    Field<QDateTime> timestamp;
    Field<QDateTime, false, true> editedTimestamp;
    Field<MessageType> type;
    Field<MessageFlags> flags;
    Field<QList<Attachment>, true> attachments;
    Field<QList<Embed>, true> embeds;
    Field<Member, true> member;
    Field<QList<MentionedUser>, true> mentions;
    Field<QList<Core::Snowflake>, true> mentionRoles;
    Field<bool, true> mentionEveryone;
    Field<QList<Reaction>, true> reactions;
    Field<QList<StickerItem>, true> stickerItems;
    Field<bool, true> pinned;
    Field<Core::Snowflake, true> webhookId;
    Field<Core::Snowflake, true> applicationId;
    QList<QList<MessageComponent>> componentRows;

    Field<MessageReference, true> messageReference;

    // tri-state for referenced_message:
    //   nullptr + referencedMessageNull=false  -> backend didn't fetch (unknown)
    //   nullptr + referencedMessageNull=true   -> referenced message was deleted
    //   non-null                               -> referenced message is present
    std::shared_ptr<Message> referencedMessage;
    bool referencedMessageNull = false;

    std::shared_ptr<Message> snapshotMessage;

    // TRANSIENT for MESSAGE_UPDATE
    Field<Core::Snowflake, true> guildId;
    Field<ChannelType, true> channelType;

    // cached data
    QString parsedContentCached;
    bool contentIsSingleLink = false;
    bool contentSpoilersALink = false;
    QString replyPreviewCached;
    QString embedsJson;
    QString reactionsJson;
    QString stickersJson;
    QString componentsJson;
    QString snapshotJson;

    // sent
    bool isPendingOutbound = false;

    // track for MESSAGE_UPDATE
    QSet<QString> presentKeys;

    [[nodiscard]] bool isPinned() const { return pinned.hasValue() && pinned.get(); }

    // as the official client, a message last sent or edited before headings and lists came out shows them as text
    [[nodiscard]] bool showsHeadingsAndLists() const
    {
        static const QDateTime introduced = Core::Snowflake(1088216706570268682ULL).toDateTime();
        const QDateTime shown = editedTimestamp.hasValue() && editedTimestamp->isValid() ? editedTimestamp.get() : timestamp.get();
        return !shown.isValid() || shown >= introduced;
    }

    [[nodiscard]] bool isForwarded() const
    {
        return messageReference.hasValue() &&
               messageReference->type.hasValue() &&
               messageReference->type.get() == MessageReferenceType::FORWARD;
    }

    [[nodiscard]] const Message &contentMessage() const
    {
        return isForwarded() && snapshotMessage ? *snapshotMessage : *this;
    }

    [[nodiscard]] bool hidesLinkBehindItsEmbed() const
    {
        return contentIsSingleLink && embeds.hasValue() && embeds->size() == 1 && embeds->first().isBareMedia();
    }

    void setSnapshot(const QJsonObject &snapshotObj)
    {
        snapshotMessage = std::make_shared<Message>(fromJson(snapshotObj));
        snapshotJson = QString::fromUtf8(QJsonDocument(snapshotObj).toJson(QJsonDocument::Compact));
    }

    static QString compactArrayJson(const QJsonObject &obj, const QString &key)
    {
        const auto found = obj.constFind(key);
        if (found == obj.constEnd())
            return {};
        return QString::fromUtf8(QJsonDocument(found.value().toArray()).toJson(QJsonDocument::Compact));
    }

    static Message fromJson(const QJsonObject &obj)
    {
        Message message;

        const QStringList keys = obj.keys();
        message.presentKeys = QSet<QString>(keys.cbegin(), keys.cend());

        get(obj, "id", message.id);
        get(obj, "nonce", message.nonce);
        get(obj, "channel_id", message.channelId);
        get(obj, "author", message.author);
        get(obj, "content", message.content);
        get(obj, "timestamp", message.timestamp);
        get(obj, "edited_timestamp", message.editedTimestamp);
        get(obj, "type", message.type);
        get(obj, "flags", message.flags);
        get(obj, "attachments", message.attachments);
        get(obj, "embeds", message.embeds);
        get(obj, "member", message.member);
        get(obj, "mentions", message.mentions);
        get(obj, "mention_roles", message.mentionRoles);
        get(obj, "mention_everyone", message.mentionEveryone);
        get(obj, "reactions", message.reactions);
        get(obj, "sticker_items", message.stickerItems);
        get(obj, "pinned", message.pinned);
        get(obj, "webhook_id", message.webhookId);
        get(obj, "message_reference", message.messageReference);
        get(obj, "guild_id", message.guildId);
        get(obj, "channel_type", message.channelType);

        const QJsonArray snapshots = obj.value("message_snapshots").toArray();
        if (!snapshots.isEmpty())
            message.setSnapshot(snapshots.first().toObject().value("message").toObject());

        // referenced_message: manually handle tri-state (absent / null / object)
        auto refIt = obj.find("referenced_message");
        if (refIt != obj.end()) {
            if (refIt.value().isNull()) {
                message.referencedMessageNull = true;
            } else {
                message.referencedMessage =
                        std::make_shared<Message>(fromJson(refIt.value().toObject()));
            }
        }

        message.embedsJson = compactArrayJson(obj, "embeds");
        message.reactionsJson = compactArrayJson(obj, "reactions");
        message.stickersJson = compactArrayJson(obj, "sticker_items");
        get(obj, "application_id", message.applicationId);
        const QJsonArray components = obj.value("components").toArray();
        if (!components.isEmpty()) {
            message.componentRows = MessageComponent::rowsFromJson(components);
            message.componentsJson = compactArrayJson(obj, "components");
        }

        return message;
    }

    void applyUpdate(const Message &update)
    {
        const QSet<QString> &present = update.presentKeys;

        if (present.contains(QStringLiteral("content")))
            content = update.content;
        if (present.contains(QStringLiteral("edited_timestamp")))
            editedTimestamp = update.editedTimestamp;
        if (present.contains(QStringLiteral("author")))
            author = update.author;
        if (present.contains(QStringLiteral("timestamp")))
            timestamp = update.timestamp;
        if (present.contains(QStringLiteral("type")))
            type = update.type;
        if (present.contains(QStringLiteral("flags")))
            flags = update.flags;
        if (present.contains(QStringLiteral("mentions")))
            mentions = update.mentions;
        if (present.contains(QStringLiteral("mention_roles")))
            mentionRoles = update.mentionRoles;
        if (present.contains(QStringLiteral("mention_everyone")))
            mentionEveryone = update.mentionEveryone;
        if (present.contains(QStringLiteral("attachments")))
            attachments = update.attachments;
        if (present.contains(QStringLiteral("message_reference")))
            messageReference = update.messageReference;
        if (present.contains(QStringLiteral("pinned")))
            pinned = update.pinned;

        if (present.contains(QStringLiteral("message_snapshots"))) {
            snapshotMessage = update.snapshotMessage;
            snapshotJson = update.snapshotJson;
        }

        if (present.contains(QStringLiteral("embeds"))) {
            embeds = update.embeds;
            embedsJson = update.embedsJson;
        }

        if (present.contains(QStringLiteral("reactions"))) {
            reactions = update.reactions;
            reactionsJson = update.reactionsJson;
        }

        if (present.contains(QStringLiteral("sticker_items"))) {
            stickerItems = update.stickerItems;
            stickersJson = update.stickersJson;
        }

        if (present.contains(QStringLiteral("components"))) {
            componentRows = update.componentRows;
            componentsJson = update.componentsJson;
        }
    }
};

struct MessagePin : Core::JsonUtils::JsonObject
{
    Field<QDateTime> pinnedAt;
    Field<Message> message;

    static MessagePin fromJson(const QJsonObject &obj)
    {
        MessagePin pin;
        get(obj, "pinned_at", pin.pinnedAt);
        get(obj, "message", pin.message);
        return pin;
    }
};

struct NotificationSettings : Core::JsonUtils::JsonObject
{
    Field<int, true> flags;

    static NotificationSettings fromJson(const QJsonObject &obj)
    {
        NotificationSettings settings;
        get(obj, "flags", settings.flags);
        return settings;
    }
};

struct MuteConfig : Core::JsonUtils::JsonObject
{
    Field<QString, true, true> endTime;
    Field<int, true> selectedTimeWindow;

    static MuteConfig fromJson(const QJsonObject &obj)
    {
        MuteConfig config;
        get(obj, "end_time", config.endTime);
        get(obj, "selected_time_window", config.selectedTimeWindow);
        return config;
    }
};

struct ChannelOverride : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> channelId;
    Field<bool, true> collapsed;
    Field<int, true> flags;
    Field<MessageNotificationLevel, true> messageNotifications;
    Field<bool, true> muted;
    Field<MuteConfig, true, true> muteConfig;

    static ChannelOverride fromJson(const QJsonObject &obj)
    {
        ChannelOverride co;
        get(obj, "channel_id", co.channelId);
        get(obj, "collapsed", co.collapsed);
        get(obj, "flags", co.flags);
        get(obj, "message_notifications", co.messageNotifications);
        get(obj, "muted", co.muted);
        get(obj, "mute_config", co.muteConfig);
        return co;
    }
};

struct UserGuildSettings : Core::JsonUtils::JsonObject
{
    Field<QList<ChannelOverride>, true> channelOverrides;
    Field<int, true> flags;
    Field<Core::Snowflake, false, true> guildId;
    Field<bool, true> hideMutedChannels;
    Field<MessageNotificationLevel, true> messageNotifications;
    Field<bool, true> mobilePush;
    Field<bool, true> muteScheduledEvents;
    Field<bool, true> muted;
    Field<MuteConfig, true, true> muteConfig;
    Field<int, true> notifyHighlights;
    Field<bool, true> suppressEveryone;
    Field<bool, true> suppressRoles;
    Field<int, true> version;

    static UserGuildSettings fromJson(const QJsonObject &obj)
    {
        UserGuildSettings s;
        get(obj, "channel_overrides", s.channelOverrides);
        get(obj, "flags", s.flags);
        get(obj, "guild_id", s.guildId);
        get(obj, "hide_muted_channels", s.hideMutedChannels);
        get(obj, "message_notifications", s.messageNotifications);
        get(obj, "mobile_push", s.mobilePush);
        get(obj, "mute_scheduled_events", s.muteScheduledEvents);
        get(obj, "muted", s.muted);
        get(obj, "mute_config", s.muteConfig);
        get(obj, "notify_highlights", s.notifyHighlights);
        get(obj, "suppress_everyone", s.suppressEveryone);
        get(obj, "suppress_roles", s.suppressRoles);
        get(obj, "version", s.version);
        return s;
    }
};

struct GuildFolderEntry : Core::JsonUtils::JsonObject
{
    Field<QList<Core::Snowflake>> guildIds;
    Field<qint64, false, true> id;
    Field<QString, false, true> name;
    Field<qint64, false, true> color;

    static GuildFolderEntry fromJson(const QJsonObject &obj)
    {
        GuildFolderEntry entry;
        get(obj, "guild_ids", entry.guildIds);
        get(obj, "id", entry.id);
        get(obj, "name", entry.name);
        get(obj, "color", entry.color);
        return entry;
    }
};

struct UserSettings : Core::JsonUtils::JsonObject
{
    Field<QList<GuildFolderEntry>, true> guildFolders;

    static UserSettings fromJson(const QJsonObject &obj)
    {
        UserSettings settings;
        get(obj, "guild_folders", settings.guildFolders);
        return settings;
    }
};

struct Relationship : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<RelationshipType> type;
    Field<User> user;
    Field<QString, false, true> nickname;
    Field<bool> userIgnored;
    Field<bool, true> isSpamRequest;
    Field<bool, true> strangerRequest;
    Field<QDateTime, true> since;

    static Relationship fromJson(const QJsonObject &obj)
    {
        Relationship r;
        get(obj, "id", r.id);
        get(obj, "type", r.type);
        get(obj, "user", r.user);
        get(obj, "nickname", r.nickname);
        get(obj, "user_ignored", r.userIgnored);
        get(obj, "is_spam_request", r.isSpamRequest);
        get(obj, "stranger_request", r.strangerRequest);
        get(obj, "since", r.since);
        return r;
    }
};

struct ReadStateEntry : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<int, true> readStateType;
    Field<Core::Snowflake, true, true> lastMessageId;
    Field<int, true> mentionCount;
    Field<int, true> flags;
    Field<int, true, true> lastViewed;
    Field<QString, true, true> lastPinTimestamp;

    static ReadStateEntry fromJson(const QJsonObject &obj)
    {
        ReadStateEntry entry;
        get(obj, "id", entry.id);
        get(obj, "read_state_type", entry.readStateType);
        get(obj, "last_message_id", entry.lastMessageId);
        get(obj, "mention_count", entry.mentionCount);
        get(obj, "flags", entry.flags);
        get(obj, "last_viewed", entry.lastViewed);
        get(obj, "last_pin_timestamp", entry.lastPinTimestamp);
        return entry;
    }
};

struct ConnectedAccount : Core::JsonUtils::JsonObject
{
    Field<QString> id;
    Field<QString> type;
    Field<QString> name;
    Field<bool> verified;

    static ConnectedAccount fromJson(const QJsonObject &obj)
    {
        ConnectedAccount c;
        get(obj, "id", c.id);
        get(obj, "type", c.type);
        get(obj, "name", c.name);
        get(obj, "verified", c.verified);
        return c;
    }
};

struct MutualGuildEntry : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<QString, false, true> nick;

    static MutualGuildEntry fromJson(const QJsonObject &obj)
    {
        MutualGuildEntry m;
        get(obj, "id", m.id);
        get(obj, "nick", m.nick);
        return m;
    }
};

struct UserProfileBadge : Core::JsonUtils::JsonObject
{
    Field<QString> id;
    Field<QString> description;
    Field<QString> icon;
    Field<QString, true> link;

    static UserProfileBadge fromJson(const QJsonObject &obj)
    {
        UserProfileBadge b;
        get(obj, "id", b.id);
        get(obj, "description", b.description);
        get(obj, "icon", b.icon);
        get(obj, "link", b.link);
        return b;
    }
};

struct UserProfileData : Core::JsonUtils::JsonObject
{
    Field<QString, true> bio;
    Field<int, true, true> accentColor;
    Field<QString, true, true> banner;
    Field<QString> pronouns;

    static UserProfileData fromJson(const QJsonObject &obj)
    {
        UserProfileData p;
        get(obj, "bio", p.bio);
        get(obj, "accent_color", p.accentColor);
        get(obj, "banner", p.banner);
        get(obj, "pronouns", p.pronouns);
        return p;
    }
};

struct GuildMemberProfile : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake, true> guildId;
    Field<QString, true> bio;
    Field<int, true, true> accentColor;
    Field<QString, true, true> banner;
    Field<QString> pronouns;

    static GuildMemberProfile fromJson(const QJsonObject &obj)
    {
        GuildMemberProfile p;
        get(obj, "guild_id", p.guildId);
        get(obj, "bio", p.bio);
        get(obj, "accent_color", p.accentColor);
        get(obj, "banner", p.banner);
        get(obj, "pronouns", p.pronouns);
        return p;
    }
};

struct UserProfile : Core::JsonUtils::JsonObject
{
    Field<User> user;
    Field<UserProfileData> userProfile;
    Field<PremiumType, false, true> premiumType;
    Field<QDateTime, false, true> premiumSince;
    Field<QDateTime, false, true> premiumGuildSince;
    Field<QList<ConnectedAccount>> connectedAccounts;
    Field<QList<MutualGuildEntry>, true> mutualGuilds;
    Field<QList<User>, true> mutualFriends;
    Field<int, true> mutualFriendsCount;
    Field<Member, true> guildMember;
    Field<GuildMemberProfile, true> guildMemberProfile;
    Field<QList<UserProfileBadge>> badges;
    Field<QString, true, true> legacyUsername;

    static UserProfile fromJson(const QJsonObject &obj)
    {
        UserProfile p;
        get(obj, "user", p.user);
        get(obj, "user_profile", p.userProfile);
        get(obj, "premium_type", p.premiumType);
        get(obj, "premium_since", p.premiumSince);
        get(obj, "premium_guild_since", p.premiumGuildSince);
        get(obj, "connected_accounts", p.connectedAccounts);
        get(obj, "mutual_guilds", p.mutualGuilds);
        get(obj, "mutual_friends", p.mutualFriends);
        get(obj, "mutual_friends_count", p.mutualFriendsCount);
        get(obj, "guild_member", p.guildMember);
        get(obj, "guild_member_profile", p.guildMemberProfile);
        get(obj, "badges", p.badges);
        get(obj, "legacy_username", p.legacyUsername);
        return p;
    }
};

struct AuditLogChange
{
    QString key;
    QJsonValue oldValue = QJsonValue(QJsonValue::Undefined);
    QJsonValue newValue = QJsonValue(QJsonValue::Undefined);
};

struct AuditLogEntry : Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake> id;
    Field<AuditLogAction> actionType;
    Field<Core::Snowflake, false, true> userId;
    Field<Core::Snowflake, false, true> targetId;
    Field<QString, true, true> reason;
    QList<AuditLogChange> changes;
    QJsonObject options;

    static AuditLogEntry fromJson(const QJsonObject &obj)
    {
        AuditLogEntry entry;
        get(obj, "id", entry.id);
        get(obj, "action_type", entry.actionType);
        get(obj, "user_id", entry.userId);
        get(obj, "target_id", entry.targetId);
        get(obj, "reason", entry.reason);
        for (const QJsonValue &value : obj.value("changes").toArray()) {
            const QJsonObject change = value.toObject();
            entry.changes.append({ change.value("key").toString(), change.value("old_value"), change.value("new_value") });
        }
        entry.options = obj.value("options").toObject();
        return entry;
    }
};

struct AuditLog
{
    QList<AuditLogEntry> entries;
    QList<User> users;
    QJsonArray integrations;
    QJsonArray webhooks;
    QJsonArray guildScheduledEvents;
    QJsonArray autoModerationRules;
    QJsonArray threads;
    QJsonArray applicationCommands;

    static AuditLog fromJson(const QJsonObject &obj)
    {
        AuditLog log;
        for (const QJsonValue &value : obj.value("audit_log_entries").toArray())
            log.entries.append(AuditLogEntry::fromJson(value.toObject()));
        for (const QJsonValue &value : obj.value("users").toArray())
            log.users.append(User::fromJson(value.toObject()));
        log.integrations = obj.value("integrations").toArray();
        log.webhooks = obj.value("webhooks").toArray();
        log.guildScheduledEvents = obj.value("guild_scheduled_events").toArray();
        log.autoModerationRules = obj.value("auto_moderation_rules").toArray();
        log.threads = obj.value("threads").toArray();
        log.applicationCommands = obj.value("application_commands").toArray();
        return log;
    }
};

enum class JoinSourceType {
    UNSPECIFIED = 0,
    BOT = 1,
    INTEGRATION = 2,
    DISCOVERY = 3,
    HUB = 4,
    INVITE = 5,
    VANITY_URL = 6,
    MANUAL_MEMBER_VERIFICATION = 7,
    LINKED_CHANNEL = 8,
};

struct MemberSearchResult : Core::JsonUtils::JsonObject
{
    Field<Member> member;
    Field<QString, true, true> sourceInviteCode;
    Field<JoinSourceType, true, true> joinSourceType;
    Field<Core::Snowflake, true, true> inviterId;

    static MemberSearchResult fromJson(const QJsonObject &obj)
    {
        MemberSearchResult result;
        get(obj, "member", result.member);
        get(obj, "source_invite_code", result.sourceInviteCode);
        get(obj, "join_source_type", result.joinSourceType);
        get(obj, "inviter_id", result.inviterId);
        return result;
    }

    [[nodiscard]] JoinSourceType resolvedJoinSource() const
    {
        const JoinSourceType type = joinSourceType.valueOr(JoinSourceType::UNSPECIFIED);
        if (type == JoinSourceType::UNSPECIFIED && sourceInviteCode.hasValue() && !sourceInviteCode->isEmpty())
            return JoinSourceType::INVITE;
        return type;
    }
};

} // namespace Discord
} // namespace Acheron
