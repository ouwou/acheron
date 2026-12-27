#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <optional>

#include "Core/Snowflake.hpp"

namespace Acheron {
namespace Proto {

class ProtoReader;

struct GuildFolder
{
    QList<Core::Snowflake> guildIds;
    std::optional<int64_t> id;
    std::optional<QString> name;
    std::optional<uint64_t> color;
    QByteArray unknownFields;

    static GuildFolder fromProto(ProtoReader &reader);
    QByteArray toProto() const;
};

struct GuildFolders
{
    QList<GuildFolder> folders;
    QList<Core::Snowflake> guildPositions;
    QByteArray unknownFields;

    static GuildFolders fromProto(ProtoReader &reader);
    QByteArray toProto() const;
    QByteArray toSettingsPatch() const;
};

struct CustomStatus
{
    QString text;
    uint64_t emojiId = 0;
    QString emojiName;
    uint64_t expiresAtMs = 0; // 0 never expires
    uint64_t createdAtMs = 0;
    std::optional<QString> label;
    QByteArray unknownFields;

    static CustomStatus fromProto(ProtoReader &reader);
    QByteArray toProto() const;

    bool hasEmoji() const { return emojiId != 0 || !emojiName.isEmpty(); }
    bool isEmpty() const { return text.isEmpty() && !hasEmoji(); }
};

struct StatusSettings
{
    std::optional<QString> status;
    std::optional<CustomStatus> customStatus;
    std::optional<bool> showCurrentGame;
    uint64_t statusExpiresAtMs = 0;
    std::optional<uint64_t> statusCreatedAtMs;
    QByteArray unknownFields;

    static StatusSettings fromProto(ProtoReader &reader);
    QByteArray toProto() const;
    // a PreloadedUserSettings with nothing else in it
    QByteArray toSettingsPatch() const;
};

struct VoiceAndVideoSettings
{
    std::optional<uint32_t> afkTimeoutSeconds;
    QByteArray unknownFields;

    static VoiceAndVideoSettings fromProto(ProtoReader &reader);
    QByteArray toProto() const;
    QByteArray toSettingsPatch() const;
};

struct LocalizationSettings
{
    std::optional<QString> locale;

    static LocalizationSettings fromProto(ProtoReader &reader);
};

enum class TimestampHourCycle {
    Auto = 0,
    H12 = 1,
    H23 = 2,
};

struct AppearanceSettings
{
    TimestampHourCycle timestampHourCycle = TimestampHourCycle::Auto;

    static AppearanceSettings fromProto(ProtoReader &reader);
};

struct PreloadedUserSettings
{
    std::optional<GuildFolders> guildFolders;
    std::optional<StatusSettings> status;
    std::optional<LocalizationSettings> localization;
    std::optional<AppearanceSettings> appearance;
    std::optional<VoiceAndVideoSettings> voiceAndVideo;

    static PreloadedUserSettings fromProto(ProtoReader &reader);
    static PreloadedUserSettings fromBase64(const QString &base64);

    // replaces each top-level field the other one has
    void mergeFrom(const PreloadedUserSettings &other);
};

} // namespace Proto
} // namespace Acheron
