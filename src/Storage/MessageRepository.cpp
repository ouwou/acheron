#include "MessageRepository.hpp"

#include <QJsonDocument>
#include <QJsonArray>

#include "DatabaseManager.hpp"
#include "Transaction.hpp"

#include "Core/Logging.hpp"

namespace Acheron {
namespace Storage {

MessageRepository::MessageRepository(Core::Snowflake accountId)
    : BaseRepository(DatabaseManager::getCacheConnectionName(accountId)), userRepository(accountId)
{
}

void MessageRepository::saveMessages(const QList<Discord::Message> &messages)
{
    auto db = getDb();
    saveMessages(messages, db);
}

void MessageRepository::saveMessages(const QList<Discord::Message> &messages, QSqlDatabase &db)
{
    if (messages.isEmpty())
        return;

    Transaction txn(db);
    QSqlQuery qMsg(db);
    qMsg.prepare(R"(
        INSERT OR REPLACE INTO messages
		(id, channel_id, author_id, content, timestamp, edited_timestamp, type, flags, embeds, reactions, stickers, deleted,
		 referenced_message_id, reference_type, reference_channel_id, reference_guild_id, snapshot, context_only, pinned, webhook_id, application_id, components)
		VALUES (:id, :channel_id, :author_id, :content, :timestamp, :edited_timestamp, :type, :flags, :embeds, :reactions, :stickers, 0,
		        :ref_msg_id, :ref_type, :ref_channel_id, :ref_guild_id, :snapshot, 0, :pinned, :webhook_id, :application_id, :components)
    )");

    QSqlQuery qAtt(db);
    qAtt.prepare(R"(
        INSERT OR REPLACE INTO attachments
        (id, message_id, filename, content_type, size, url, proxy_url, width, height, duration_secs, flags)
        VALUES (:id, :message_id, :filename, :content_type, :size, :url, :proxy_url, :width, :height, :duration_secs, :flags)
    )");

    // Collect referenced messages to save as their own rows
    QList<Discord::Message> referencedMessages;

    for (const auto &message : messages) {
        qMsg.bindValue(":id", static_cast<qint64>(message.id.get()));
        qMsg.bindValue(":channel_id", static_cast<qint64>(message.channelId.get()));
        qMsg.bindValue(":author_id", static_cast<qint64>(message.author->id.get()));
        qMsg.bindValue(":content", message.content);
        qMsg.bindValue(":timestamp", message.timestamp);
        qMsg.bindValue(":edited_timestamp", message.editedTimestamp);
        qMsg.bindValue(":type", static_cast<qint64>(message.type.get()));
        qMsg.bindValue(":flags", static_cast<qint64>(message.flags.get()));
        qMsg.bindValue(":embeds", message.embedsJson.isEmpty() ? QVariant() : message.embedsJson);
        qMsg.bindValue(":reactions", message.reactionsJson.isEmpty() ? QVariant() : message.reactionsJson);
        qMsg.bindValue(":stickers", message.stickersJson.isEmpty() ? QVariant() : message.stickersJson);
        qMsg.bindValue(":pinned", message.isPinned());
        qMsg.bindValue(":webhook_id", message.webhookId.hasValue() ? QVariant(static_cast<qint64>(message.webhookId.get())) : QVariant());

        qMsg.bindValue(":application_id", message.applicationId.hasValue() ? QVariant(static_cast<qint64>(message.applicationId.get())) : QVariant());
        qMsg.bindValue(":components", message.componentsJson.isEmpty() ? QVariant() : message.componentsJson);

        if (message.referencedMessage) {
            qMsg.bindValue(":ref_msg_id", static_cast<qint64>(message.referencedMessage->id.get()));
            referencedMessages.append(*message.referencedMessage);
        } else if (message.messageReference.hasValue() && message.messageReference->messageId.hasValue()) {
            qMsg.bindValue(":ref_msg_id", static_cast<qint64>(message.messageReference->messageId.get()));
        } else {
            qMsg.bindValue(":ref_msg_id", QVariant());
        }

        const Discord::MessageReference *reference = message.messageReference.hasValue() ? &*message.messageReference : nullptr;
        qMsg.bindValue(":ref_type", reference && reference->type.hasValue()
                                            ? QVariant(static_cast<int>(reference->type.get()))
                                            : QVariant());
        qMsg.bindValue(":ref_channel_id", reference && reference->channelId.hasValue()
                                                  ? QVariant(static_cast<qint64>(reference->channelId.get()))
                                                  : QVariant());
        qMsg.bindValue(":ref_guild_id", reference && reference->guildId.hasValue()
                                                ? QVariant(static_cast<qint64>(reference->guildId.get()))
                                                : QVariant());
        qMsg.bindValue(":snapshot", message.snapshotJson.isEmpty() ? QVariant() : message.snapshotJson);

        execLogged(qMsg, "MessageRepository: Save messages");

        userRepository.saveUser(message.author.get(), db);

        if (message.attachments.hasValue()) {
            for (const auto &att : *message.attachments) {
                qAtt.bindValue(":id", static_cast<qint64>(att.id.get()));
                qAtt.bindValue(":message_id", static_cast<qint64>(message.id.get()));
                qAtt.bindValue(":filename", att.filename);
                qAtt.bindValue(":content_type", att.contentType);
                qAtt.bindValue(":size", static_cast<qint64>(att.size.get()));
                qAtt.bindValue(":url", att.url);
                qAtt.bindValue(":proxy_url", att.proxyUrl);
                bindOptional(qAtt, ":width", att.width);
                bindOptional(qAtt, ":height", att.height);
                bindOptional(qAtt, ":duration_secs", att.durationSecs);
                qAtt.bindValue(":flags", att.flags.hasValue() ? QVariant(static_cast<int>(*att.flags)) : QVariant());

                execLogged(qAtt, "MessageRepository: Save attachment");
            }
        }
    }

    // Save referenced messages as their own rows (INSERT OR IGNORE to not overwrite
    // a potentially more complete version already in the DB)
    if (!referencedMessages.isEmpty()) {
        QSqlQuery qRef(db);
        qRef.prepare(R"(
            INSERT OR IGNORE INTO messages
            (id, channel_id, author_id, content, timestamp, edited_timestamp, type, flags, embeds, stickers, deleted,
             reference_type, snapshot, webhook_id, context_only)
            VALUES (:id, :channel_id, :author_id, :content, :timestamp, :edited_timestamp, :type, :flags, :embeds, :stickers, 0,
                    :ref_type, :snapshot, :webhook_id, 1)
        )");

        for (const auto &ref : referencedMessages) {
            qRef.bindValue(":id", static_cast<qint64>(ref.id.get()));
            qRef.bindValue(":channel_id", static_cast<qint64>(ref.channelId.get()));
            qRef.bindValue(":author_id", static_cast<qint64>(ref.author->id.get()));
            qRef.bindValue(":content", ref.content);
            qRef.bindValue(":timestamp", ref.timestamp);
            qRef.bindValue(":edited_timestamp", ref.editedTimestamp);
            qRef.bindValue(":type", static_cast<qint64>(ref.type.get()));
            qRef.bindValue(":flags", static_cast<qint64>(ref.flags.get()));
            qRef.bindValue(":embeds", ref.embedsJson.isEmpty() ? QVariant() : ref.embedsJson);
            qRef.bindValue(":stickers", ref.stickersJson.isEmpty() ? QVariant() : ref.stickersJson);

            qRef.bindValue(":ref_type", ref.messageReference.hasValue() && ref.messageReference->type.hasValue()
                                                ? QVariant(static_cast<int>(ref.messageReference->type.get()))
                                                : QVariant());
            qRef.bindValue(":snapshot", ref.snapshotJson.isEmpty() ? QVariant() : ref.snapshotJson);
            qRef.bindValue(":webhook_id", ref.webhookId.hasValue() ? QVariant(static_cast<qint64>(ref.webhookId.get())) : QVariant());

            execLogged(qRef, "MessageRepository: Save referenced message");

            userRepository.saveUser(ref.author.get(), db);
        }
    }

    txn.commit();
}

void MessageRepository::markMessageDeleted(Core::Snowflake messageId)
{
    auto db = getDb();
    QSqlQuery q(db);
    q.prepare(R"(
        UPDATE messages SET deleted = 1 WHERE id = :id
    )");
    q.bindValue(":id", static_cast<qint64>(messageId));

    execLogged(q, "MessageRepository: Mark message deleted");
}

void MessageRepository::updateMessageContent(const Discord::Message &message)
{
    auto db = getDb();
    QSqlQuery q(db);
    q.prepare(R"(
        UPDATE messages
        SET content = :content, edited_timestamp = :edited_timestamp, embeds = :embeds, flags = :flags, snapshot = :snapshot, pinned = :pinned, components = :components
        WHERE id = :id
    )");
    q.bindValue(":content", message.content);
    q.bindValue(":edited_timestamp", message.editedTimestamp);
    q.bindValue(":embeds", message.embedsJson.isEmpty() ? QVariant() : message.embedsJson);
    q.bindValue(":components", message.componentsJson.isEmpty() ? QVariant() : message.componentsJson);
    q.bindValue(":flags", static_cast<qint64>(message.flags.get()));
    q.bindValue(":snapshot", message.snapshotJson.isEmpty() ? QVariant() : message.snapshotJson);
    q.bindValue(":pinned", message.isPinned());
    q.bindValue(":id", static_cast<qint64>(message.id.get()));

    execLogged(q, "MessageRepository: Update message content");
}

void MessageRepository::updateReactionsJson(Core::Snowflake messageId, const QString &reactionsJson)
{
    auto db = getDb();
    QSqlQuery q(db);
    q.prepare(R"(
        UPDATE messages SET reactions = :reactions WHERE id = :id
    )");
    q.bindValue(":reactions", reactionsJson.isEmpty() ? QVariant() : reactionsJson);
    q.bindValue(":id", static_cast<qint64>(messageId));

    execLogged(q, "MessageRepository: Update reactions");
}

QString MessageRepository::getReactionsJson(Core::Snowflake messageId)
{
    auto db = getDb();
    QSqlQuery q(db);
    q.prepare(R"(
        SELECT reactions FROM messages WHERE id = :id
    )");
    q.bindValue(":id", static_cast<qint64>(messageId));

    if (!q.exec() || !q.next())
        return {};

    return q.value(0).toString();
}

std::optional<Discord::Message> MessageRepository::getMessage(Core::Snowflake messageId)
{
    auto db = getDb();
    QSqlQuery q(db);
    q.prepare(R"(
		SELECT m.id, m.channel_id, m.author_id, m.content, m.timestamp, m.edited_timestamp, m.type, m.flags, m.embeds, m.reactions,
			   u.id, u.username, u.global_name, u.avatar, u.bot,
			   m.referenced_message_id,
			   rm.id, rm.channel_id, rm.author_id, rm.content, rm.timestamp, rm.edited_timestamp, rm.type, rm.flags, rm.embeds,
			   ru.id, ru.username, ru.global_name, ru.avatar, ru.bot,
			   m.reference_type, m.reference_channel_id, m.reference_guild_id, m.snapshot, rm.reference_type, rm.snapshot,
			   m.stickers, rm.stickers, m.pinned, m.webhook_id, rm.webhook_id, m.application_id, m.components
		FROM messages m
		INNER JOIN users u ON m.author_id = u.id
		LEFT JOIN messages rm ON m.referenced_message_id = rm.id
		LEFT JOIN users ru ON rm.author_id = ru.id
		WHERE m.id = :id
	)");
    q.bindValue(":id", static_cast<qint64>(messageId));

    if (!execLogged(q, "MessageRepository: Get message") || !q.next())
        return std::nullopt;

    QList<Discord::Message> single{ readMessageFromQuery(q) };
    loadAttachmentsForMessages(single, db);
    return single.first();
}

QList<Discord::Message> MessageRepository::getMessagesInRange(Core::Snowflake channelId, Core::Snowflake fromId, Core::Snowflake toId)
{
    auto db = getDb();

    QList<Discord::Message> messages;
    QSqlQuery q(db);
    q.prepare(R"(
		SELECT m.id, m.channel_id, m.author_id, m.content, m.timestamp, m.edited_timestamp, m.type, m.flags, m.embeds, m.reactions,
			   u.id, u.username, u.global_name, u.avatar, u.bot,
			   m.referenced_message_id,
			   rm.id, rm.channel_id, rm.author_id, rm.content, rm.timestamp, rm.edited_timestamp, rm.type, rm.flags, rm.embeds,
			   ru.id, ru.username, ru.global_name, ru.avatar, ru.bot,
			   m.reference_type, m.reference_channel_id, m.reference_guild_id, m.snapshot, rm.reference_type, rm.snapshot,
			   m.stickers, rm.stickers, m.pinned, m.webhook_id, rm.webhook_id, m.application_id, m.components
		FROM messages m
		INNER JOIN users u ON m.author_id = u.id
		LEFT JOIN messages rm ON m.referenced_message_id = rm.id
		LEFT JOIN users ru ON rm.author_id = ru.id
		WHERE m.channel_id = :channel_id AND m.id >= :from_id AND m.id <= :to_id AND m.deleted = 0 AND m.context_only = 0
		ORDER BY m.id ASC
	)");

    q.bindValue(":channel_id", static_cast<qint64>(channelId));
    q.bindValue(":from_id", static_cast<qint64>(fromId));
    q.bindValue(":to_id", static_cast<qint64>(toId));

    if (!execLogged(q, "MessageRepository: Get messages"))
        return messages;

    while (q.next()) {
        Discord::Message message = readMessageFromQuery(q);
        messages.append(message);
    }

    loadAttachmentsForMessages(messages, db);

    return messages;
}

template <typename Entity>
static QList<Entity> parseEntityArray(const QString &json)
{
    QList<Entity> entities;
    for (const QJsonValue &val : QJsonDocument::fromJson(json.toUtf8()).array())
        entities.append(Entity::fromJson(val.toObject()));
    return entities;
}

static void readEmbeds(Discord::Message &message, const QString &embedsJson)
{
    if (embedsJson.isEmpty())
        return;
    message.embedsJson = embedsJson;
    message.embeds = parseEntityArray<Discord::Embed>(embedsJson);
}

static void readReactions(Discord::Message &message, const QString &reactionsJson)
{
    if (reactionsJson.isEmpty())
        return;
    message.reactionsJson = reactionsJson;
    message.reactions = parseEntityArray<Discord::Reaction>(reactionsJson);
}

static void readStickers(Discord::Message &message, const QString &stickersJson)
{
    if (stickersJson.isEmpty())
        return;
    message.stickersJson = stickersJson;
    message.stickerItems = parseEntityArray<Discord::StickerItem>(stickersJson);
}

static void readComponents(Discord::Message &message, const QString &componentsJson)
{
    if (componentsJson.isEmpty())
        return;
    message.componentsJson = componentsJson;
    message.componentRows = Discord::MessageComponent::rowsFromJson(QJsonDocument::fromJson(componentsJson.toUtf8()).array());
}

Discord::Message MessageRepository::readMessageFromQuery(const QSqlQuery &q)
{
    // Columns 0-8: m.id, m.channel_id, m.author_id, m.content, m.timestamp, m.edited_timestamp, m.type, m.flags, m.embeds
    // Column 9: m.reactions
    // Columns 10-14: u.id, u.username, u.global_name, u.avatar, u.bot
    // Column 15: m.referenced_message_id
    // Columns 16-24: rm.id, rm.channel_id, rm.author_id, rm.content, rm.timestamp, rm.edited_timestamp, rm.type, rm.flags, rm.embeds
    // Columns 25-29: ru.id, ru.username, ru.global_name, ru.avatar, ru.bot
    // Columns 30-35: m.reference_type, m.reference_channel_id, m.reference_guild_id, m.snapshot, rm.reference_type, rm.snapshot
    // Columns 36-37: m.stickers, rm.stickers
    // Column 38: m.pinned
    // Columns 39-42: m.webhook_id, rm.webhook_id, m.application_id, m.components

    Discord::Message message;
    message.id = static_cast<Core::Snowflake>(q.value(0).toLongLong());
    message.channelId = static_cast<Core::Snowflake>(q.value(1).toLongLong());
    message.content = q.value(3).toString();
    message.timestamp = q.value(4).toDateTime();
    message.editedTimestamp = q.value(5).toDateTime();
    message.type = static_cast<Discord::MessageType>(q.value(6).toLongLong());
    message.flags = static_cast<Discord::MessageFlags>(static_cast<int>(q.value(7).toLongLong()));

    readEmbeds(message, q.value(8).toString());
    readReactions(message, q.value(9).toString());
    readStickers(message, q.value(36).toString());
    message.pinned = q.value(38).toBool();
    if (!q.value(39).isNull())
        message.webhookId = static_cast<Core::Snowflake>(q.value(39).toLongLong());
    if (!q.value(41).isNull())
        message.applicationId = static_cast<Core::Snowflake>(q.value(41).toLongLong());
    readComponents(message, q.value(42).toString());

    message.author->id = static_cast<Core::Snowflake>(q.value(10).toLongLong());
    message.author->username = q.value(11).toString();
    message.author->globalName = q.value(12).toString();
    message.author->avatar = q.value(13).toString();
    message.author->bot = q.value(14).toBool();

    QString snapshotJson = q.value(33).toString();
    if (!snapshotJson.isEmpty())
        message.setSnapshot(QJsonDocument::fromJson(snapshotJson.toUtf8()).object());

    // Load referenced message from the self-join
    if (!q.value(15).isNull()) {
        Discord::MessageReference ref;
        ref.messageId = static_cast<Core::Snowflake>(q.value(15).toLongLong());
        if (!q.value(30).isNull())
            ref.type = static_cast<Discord::MessageReferenceType>(q.value(30).toInt());
        ref.channelId = q.value(31).isNull()
                                ? message.channelId.get()
                                : static_cast<Core::Snowflake>(q.value(31).toLongLong());
        if (!q.value(32).isNull())
            ref.guildId = static_cast<Core::Snowflake>(q.value(32).toLongLong());
        message.messageReference = ref;

        // If the joined message row exists (rm.id is not null), reconstruct it
        if (!q.value(16).isNull()) {
            auto refMsg = std::make_shared<Discord::Message>();
            refMsg->id = static_cast<Core::Snowflake>(q.value(16).toLongLong());
            refMsg->channelId = static_cast<Core::Snowflake>(q.value(17).toLongLong());
            refMsg->content = q.value(19).toString();
            refMsg->timestamp = q.value(20).toDateTime();
            refMsg->editedTimestamp = q.value(21).toDateTime();
            refMsg->type = static_cast<Discord::MessageType>(q.value(22).toLongLong());
            refMsg->flags = static_cast<Discord::MessageFlags>(static_cast<int>(q.value(23).toLongLong()));
            if (!q.value(40).isNull())
                refMsg->webhookId = static_cast<Core::Snowflake>(q.value(40).toLongLong());

            readEmbeds(*refMsg, q.value(24).toString());
            readStickers(*refMsg, q.value(37).toString());

            if (!q.value(25).isNull()) {
                refMsg->author->id = static_cast<Core::Snowflake>(q.value(25).toLongLong());
                refMsg->author->username = q.value(26).toString();
                refMsg->author->globalName = q.value(27).toString();
                refMsg->author->avatar = q.value(28).toString();
                refMsg->author->bot = q.value(29).toBool();
            }

            if (!q.value(34).isNull()) {
                Discord::MessageReference refRef;
                refRef.type = static_cast<Discord::MessageReferenceType>(q.value(34).toInt());
                refMsg->messageReference = refRef;
            }

            QString refSnapshotJson = q.value(35).toString();
            if (!refSnapshotJson.isEmpty())
                refMsg->setSnapshot(QJsonDocument::fromJson(refSnapshotJson.toUtf8()).object());

            message.referencedMessage = refMsg;
        }
    }

    return message;
}

void MessageRepository::loadAttachmentsForMessages(QList<Discord::Message> &messages,
                                                   QSqlDatabase &db)
{
    if (messages.isEmpty())
        return;

    QHash<qint64, int> messageIndexMap;
    for (int i = 0; i < messages.size(); ++i) {
        messageIndexMap.insert(static_cast<qint64>(messages[i].id.get()), i);
    }

    QSqlQuery q(db);

    QStringList placeholders;
    for (const auto &msg : messages) {
        placeholders.append(QString::number(static_cast<qint64>(msg.id.get())));
    }

    QString query = QString(R"(
        SELECT id, message_id, filename, content_type, size, url, proxy_url, width, height, duration_secs, flags
        FROM attachments
        WHERE message_id IN (%1)
    )")
                            .arg(placeholders.join(", "));

    if (!q.exec(query)) {
        qCWarning(LogDB) << "MessageRepository: Load attachments failed:" << q.lastError().text();
        return;
    }

    while (q.next()) {
        qint64 messageId = q.value(1).toLongLong();
        int idx = messageIndexMap.value(messageId, -1);
        if (idx < 0)
            continue;

        Discord::Attachment att;
        att.id = static_cast<Core::Snowflake>(q.value(0).toLongLong());
        att.filename = q.value(2).toString();
        att.contentType = q.value(3).toString();
        att.size = q.value(4).toLongLong();
        att.url = q.value(5).toString();
        att.proxyUrl = q.value(6).toString();
        if (!q.value(7).isNull())
            att.width = q.value(7).toInt();
        if (!q.value(8).isNull())
            att.height = q.value(8).toInt();
        if (!q.value(9).isNull())
            att.durationSecs = q.value(9).toDouble();
        if (!q.value(10).isNull())
            att.flags = static_cast<Discord::AttachmentFlags>(q.value(10).toInt());

        if (!messages[idx].attachments.hasValue())
            messages[idx].attachments = QList<Discord::Attachment>();
        messages[idx].attachments->append(att);
    }
}

} // namespace Storage
} // namespace Acheron
