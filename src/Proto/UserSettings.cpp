#include "UserSettings.hpp"

#include "ProtoReader.hpp"
#include "ProtoWriter.hpp"
#include "Core/Logging.hpp"

#include <QtEndian>

namespace Acheron {
namespace Proto {

namespace {

// google.protobuf.StringValue
QByteArray stringValue(const QString &value)
{
    ProtoWriter writer;
    if (!value.isEmpty())
        writer.writeString(1, value);
    return writer.bytes();
}

// google.protobuf.BoolValue and UInt64Value
QByteArray varintValue(uint64_t value)
{
    ProtoWriter writer;
    if (value)
        writer.writeVarint(1, value);
    return writer.bytes();
}

// repeated fixed64
QByteArray packedIds(const QList<Core::Snowflake> &ids)
{
    QByteArray packed(ids.size() * 8, Qt::Uninitialized);
    for (int i = 0; i < ids.size(); ++i)
        qToLittleEndian<quint64>(ids[i], packed.data() + i * 8);
    return packed;
}

} // namespace

GuildFolder GuildFolder::fromProto(ProtoReader &reader)
{
    GuildFolder folder;
    Tag tag;

    for (size_t fieldStart = reader.position(); reader.readTag(tag); fieldStart = reader.position()) {
        switch (tag.fieldNumber) {
        // repeated fixed64 guild_ids
        case 1: {
            if (tag.wireType == WireType::FIXED64) {
                uint64_t id;
                if (reader.readFixed64(id))
                    folder.guildIds.append(Core::Snowflake(id));
            } else if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray packed;
                if (reader.readLengthDelimited(packed)) {
                    ProtoReader packedReader(packed);
                    uint64_t id;
                    while (!packedReader.atEnd() && packedReader.readFixed64(id))
                        folder.guildIds.append(Core::Snowflake(id));
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // optional google.protobuf.Int64Value id
        case 2: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    folder.id = readInt64Value(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // optional google.protobuf.StringValue name
        case 3: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    folder.name = readStringValue(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // optional google.protobuf.UInt64Value color
        case 4: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    folder.color = readUInt64Value(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        default:
            if (reader.skipField(tag.wireType))
                folder.unknownFields.append(reader.bytesSince(fieldStart));
            break;
        }
    }

    return folder;
}

QByteArray GuildFolder::toProto() const
{
    ProtoWriter writer;
    writer.writeBytes(1, packedIds(guildIds));
    if (id)
        writer.writeBytes(2, varintValue(static_cast<uint64_t>(*id)));
    if (name)
        writer.writeBytes(3, stringValue(*name));
    if (color)
        writer.writeBytes(4, varintValue(*color));
    return writer.bytes() + unknownFields;
}

GuildFolders GuildFolders::fromProto(ProtoReader &reader)
{
    GuildFolders guildFolders;
    Tag tag;

    for (size_t fieldStart = reader.position(); reader.readTag(tag); fieldStart = reader.position()) {
        switch (tag.fieldNumber) {
        // repeated GuildFolder folders
        case 1: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    guildFolders.folders.append(GuildFolder::fromProto(nestedReader));
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // repeated fixed64 guild_positions
        case 2: {
            if (tag.wireType == WireType::FIXED64) {
                uint64_t id;
                if (reader.readFixed64(id))
                    guildFolders.guildPositions.append(Core::Snowflake(id));
            } else if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray packed;
                if (reader.readLengthDelimited(packed)) {
                    ProtoReader packedReader(packed);
                    uint64_t id;
                    while (!packedReader.atEnd() && packedReader.readFixed64(id))
                        guildFolders.guildPositions.append(Core::Snowflake(id));
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        default:
            if (reader.skipField(tag.wireType))
                guildFolders.unknownFields.append(reader.bytesSince(fieldStart));
            break;
        }
    }

    return guildFolders;
}

QByteArray GuildFolders::toProto() const
{
    ProtoWriter writer;
    for (const GuildFolder &folder : folders)
        writer.writeBytes(1, folder.toProto());
    if (!guildPositions.isEmpty())
        writer.writeBytes(2, packedIds(guildPositions));
    return writer.bytes() + unknownFields;
}

QByteArray GuildFolders::toSettingsPatch() const
{
    ProtoWriter writer;
    writer.writeBytes(14, toProto());
    return writer.bytes();
}

CustomStatus CustomStatus::fromProto(ProtoReader &reader)
{
    CustomStatus custom;
    Tag tag;

    for (size_t fieldStart = reader.position(); reader.readTag(tag); fieldStart = reader.position()) {
        switch (tag.fieldNumber) {
        // string text
        case 1: {
            if (tag.wireType == WireType::LENGTH_DELIMITED)
                custom.text = readString(reader);
            else
                reader.skipField(tag.wireType);
            break;
        }
        // fixed64 emoji_id
        case 2: {
            uint64_t id;
            if (tag.wireType == WireType::FIXED64 && reader.readFixed64(id))
                custom.emojiId = id;
            else
                reader.skipField(tag.wireType);
            break;
        }
        // string emoji_name
        case 3: {
            if (tag.wireType == WireType::LENGTH_DELIMITED)
                custom.emojiName = readString(reader);
            else
                reader.skipField(tag.wireType);
            break;
        }
        // fixed64 expires_at_ms
        case 4: {
            uint64_t value;
            if (tag.wireType == WireType::FIXED64 && reader.readFixed64(value))
                custom.expiresAtMs = value;
            else
                reader.skipField(tag.wireType);
            break;
        }
        // fixed64 created_at_ms
        case 5: {
            uint64_t value;
            if (tag.wireType == WireType::FIXED64 && reader.readFixed64(value))
                custom.createdAtMs = value;
            else
                reader.skipField(tag.wireType);
            break;
        }
        // optional google.protobuf.StringValue label
        case 6: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    custom.label = readStringValue(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        default:
            if (reader.skipField(tag.wireType))
                custom.unknownFields.append(reader.bytesSince(fieldStart));
            break;
        }
    }

    return custom;
}

QByteArray CustomStatus::toProto() const
{
    ProtoWriter writer;
    if (!text.isEmpty())
        writer.writeString(1, text);
    if (emojiId)
        writer.writeFixed64(2, emojiId);
    if (!emojiName.isEmpty())
        writer.writeString(3, emojiName);
    if (expiresAtMs)
        writer.writeFixed64(4, expiresAtMs);
    if (createdAtMs)
        writer.writeFixed64(5, createdAtMs);
    if (label)
        writer.writeBytes(6, stringValue(*label));
    return writer.bytes() + unknownFields;
}

StatusSettings StatusSettings::fromProto(ProtoReader &reader)
{
    StatusSettings settings;
    Tag tag;

    for (size_t fieldStart = reader.position(); reader.readTag(tag); fieldStart = reader.position()) {
        switch (tag.fieldNumber) {
        // optional google.protobuf.StringValue status
        case 1: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.status = readStringValue(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // optional CustomStatus custom_status
        case 2: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.customStatus = CustomStatus::fromProto(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // optional google.protobuf.BoolValue show_current_game
        case 3: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.showCurrentGame = readBoolValue(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // fixed64 status_expires_at_ms
        case 4: {
            uint64_t value;
            if (tag.wireType == WireType::FIXED64 && reader.readFixed64(value))
                settings.statusExpiresAtMs = value;
            else
                reader.skipField(tag.wireType);
            break;
        }
        // optional google.protobuf.UInt64Value status_created_at_ms
        case 5: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.statusCreatedAtMs = readUInt64Value(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        default:
            if (reader.skipField(tag.wireType))
                settings.unknownFields.append(reader.bytesSince(fieldStart));
            break;
        }
    }

    return settings;
}

QByteArray StatusSettings::toProto() const
{
    ProtoWriter writer;
    if (status)
        writer.writeBytes(1, stringValue(*status));
    if (customStatus)
        writer.writeBytes(2, customStatus->toProto());
    if (showCurrentGame)
        writer.writeBytes(3, varintValue(*showCurrentGame ? 1 : 0));
    if (statusExpiresAtMs)
        writer.writeFixed64(4, statusExpiresAtMs);
    if (statusCreatedAtMs)
        writer.writeBytes(5, varintValue(*statusCreatedAtMs));
    return writer.bytes() + unknownFields;
}

QByteArray StatusSettings::toSettingsPatch() const
{
    ProtoWriter writer;
    writer.writeBytes(11, toProto());
    return writer.bytes();
}

VoiceAndVideoSettings VoiceAndVideoSettings::fromProto(ProtoReader &reader)
{
    VoiceAndVideoSettings settings;
    Tag tag;

    for (size_t fieldStart = reader.position(); reader.readTag(tag); fieldStart = reader.position()) {
        // optional google.protobuf.UInt32Value afk_timeout
        if (tag.fieldNumber == 6 && tag.wireType == WireType::LENGTH_DELIMITED) {
            QByteArray nested;
            if (reader.readLengthDelimited(nested)) {
                ProtoReader nestedReader(nested);
                settings.afkTimeoutSeconds = static_cast<uint32_t>(readUInt64Value(nestedReader).value_or(0));
            }
        } else if (reader.skipField(tag.wireType)) {
            settings.unknownFields.append(reader.bytesSince(fieldStart));
        }
    }

    return settings;
}

QByteArray VoiceAndVideoSettings::toProto() const
{
    ProtoWriter writer;
    if (afkTimeoutSeconds)
        writer.writeBytes(6, varintValue(*afkTimeoutSeconds));
    return unknownFields + writer.bytes();
}

QByteArray VoiceAndVideoSettings::toSettingsPatch() const
{
    ProtoWriter writer;
    writer.writeBytes(5, toProto());
    return writer.bytes();
}

LocalizationSettings LocalizationSettings::fromProto(ProtoReader &reader)
{
    LocalizationSettings settings;
    Tag tag;

    while (reader.readTag(tag)) {
        switch (tag.fieldNumber) {
        // optional google.protobuf.StringValue locale
        case 1: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.locale = readStringValue(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        default:
            reader.skipField(tag.wireType);
            break;
        }
    }

    return settings;
}

AppearanceSettings AppearanceSettings::fromProto(ProtoReader &reader)
{
    AppearanceSettings settings;
    Tag tag;

    while (reader.readTag(tag)) {
        switch (tag.fieldNumber) {
        // TimestampHourCycle timestamp_hour_cycle
        case 9: {
            uint64_t value = 0;
            if (tag.wireType != WireType::VARINT)
                reader.skipField(tag.wireType);
            else if (reader.readVarint(value) && (value == uint64_t(TimestampHourCycle::H12) || value == uint64_t(TimestampHourCycle::H23)))
                settings.timestampHourCycle = TimestampHourCycle(value);
            break;
        }
        default:
            reader.skipField(tag.wireType);
            break;
        }
    }

    return settings;
}

PreloadedUserSettings PreloadedUserSettings::fromProto(ProtoReader &reader)
{
    PreloadedUserSettings settings;
    Tag tag;

    while (reader.readTag(tag)) {
        switch (tag.fieldNumber) {
        // optional VoiceAndVideoSettings voice_and_video
        case 5: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.voiceAndVideo = VoiceAndVideoSettings::fromProto(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // optional StatusSettings status
        case 11: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.status = StatusSettings::fromProto(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // optional LocalizationSettings localization
        case 12: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.localization = LocalizationSettings::fromProto(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // optional AppearanceSettings appearance
        case 13: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.appearance = AppearanceSettings::fromProto(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        // optional GuildFolders guild_folders
        case 14: {
            if (tag.wireType == WireType::LENGTH_DELIMITED) {
                QByteArray nested;
                if (reader.readLengthDelimited(nested)) {
                    ProtoReader nestedReader(nested);
                    settings.guildFolders = GuildFolders::fromProto(nestedReader);
                }
            } else {
                reader.skipField(tag.wireType);
            }
            break;
        }
        default:
            reader.skipField(tag.wireType);
            break;
        }
    }

    return settings;
}

PreloadedUserSettings PreloadedUserSettings::fromBase64(const QString &base64)
{
    ProtoReader reader(QByteArray::fromBase64(base64.toUtf8()));
    return fromProto(reader);
}

void PreloadedUserSettings::mergeFrom(const PreloadedUserSettings &other)
{
    if (other.guildFolders.has_value())
        guildFolders = other.guildFolders;
    if (other.localization.has_value())
        localization = other.localization;
    if (other.appearance.has_value())
        appearance = other.appearance;
    if (other.status.has_value())
        status = other.status;
    if (other.voiceAndVideo.has_value())
        voiceAndVideo = other.voiceAndVideo;
}

} // namespace Proto
} // namespace Acheron
