#include "MessageManager.hpp"

#include <QDateTime>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QUrl>

#include <functional>

#include "Discord/ApiError.hpp"
#include "Discord/Client.hpp"
#include "Emoji/EmojiManager.hpp"
#include "Markdown/Parser.hpp"
#include "Markdown/Surfaces.hpp"
#include "Logging.hpp"
#include "UserManager.hpp"

namespace Acheron {
namespace Core {

static QString resolveUserJoinMessage(const Discord::Message &msg, const QString &author)
{
    qint64 ms = msg.timestamp->toMSecsSinceEpoch();
    switch (ms % 13) {
    case 0:
        return author + QStringLiteral(" joined the party.");
    case 1:
        return author + QStringLiteral(" is here.");
    case 2:
        return QStringLiteral("Welcome, ") + author + QStringLiteral(". We hope you brought pizza.");
    case 3:
        return QStringLiteral("A wild ") + author + QStringLiteral(" appeared.");
    case 4:
        return author + QStringLiteral(" just landed.");
    case 5:
        return author + QStringLiteral(" just slid into the server.");
    case 6:
        return author + QStringLiteral(" just showed up!");
    case 7:
        return QStringLiteral("Welcome ") + author + QStringLiteral(". Say hi!");
    case 8:
        return author + QStringLiteral(" hopped into the server.");
    case 9:
        return QStringLiteral("Everyone welcome ") + author + QStringLiteral("!");
    case 10:
        return QStringLiteral("Glad you're here, ") + author + QStringLiteral(".");
    case 11:
        return QStringLiteral("Good to see you, ") + author + QStringLiteral(".");
    case 12:
        return QStringLiteral("Yay you made it, ") + author + QStringLiteral("!");
    default:
        return author + QStringLiteral(" joined the party.");
    }
}

static std::optional<QString> systemMessageText(const Discord::Message &msg, const std::function<QString()> &authorName)
{
    switch (static_cast<Discord::MessageType>(msg.type.get())) {
    case Discord::MessageType::CALL:
        return authorName() + QStringLiteral(" started a call.");
    case Discord::MessageType::USER_JOIN:
        return resolveUserJoinMessage(msg, authorName());
    default:
        return std::nullopt;
    }
}

MessageManager::MessageManager(Snowflake accountId, Discord::Client *client,
                               UserManager *userManager, QObject *parent)
    : QObject(parent), client(client), userManager(userManager), reactorStore(new MessageReactors(client, userManager, this)), pinStore(new ChannelPins(client, [this](Discord::Message &msg) { parseMessageContent(msg); }, this)), repo(accountId), parser(std::make_unique<Markdown::Parser>())
{
    messageCache.setMaxCost(1'000);

    parser->setUserResolver([this](Snowflake userId, Snowflake sourceChannelId) {
        return this->userManager->getUser(userId) ? std::optional(this->userManager->getDisplayName(userId, this->client->getGuildIdForChannel(sourceChannelId))) : std::nullopt;
    });

    // connect(client, &Discord::Client::messagesReceived, this, &MessageManager::onApiMessagesReceived);
    // connect(client, &Discord::Client::messagesFailed, this, &MessageManager::onMessagesFailed);
}

MessageManager::~MessageManager() {}

void MessageManager::parseMessageContent(Discord::Message &msg)
{
    auto authorName = [&] {
        return userManager->getAuthorDisplayName(msg.author.get(), client->getGuildIdForChannel(msg.channelId));
    };
    if (const auto systemText = systemMessageText(msg, authorName))
        msg.parsedContentCached = systemText->toHtmlEscaped();
    else
        cacheParsedContent(msg, msg.content, msg.channelId);

    if (msg.type.hasValue() && msg.type.get() == Discord::MessageType::THREAD_STARTER_MESSAGE &&
        msg.referencedMessage && msg.referencedMessage->content.hasValue() &&
        msg.referencedMessage->parsedContentCached.isEmpty())
        cacheParsedContent(*msg.referencedMessage, msg.referencedMessage->content.get(), msg.referencedMessage->channelId);

    if (msg.snapshotMessage && msg.snapshotMessage->content.hasValue() &&
        msg.snapshotMessage->parsedContentCached.isEmpty())
        cacheParsedContent(*msg.snapshotMessage, msg.snapshotMessage->content.get(), msg.channelId);

    if (msg.referencedMessage)
        cacheReplyPreview(*msg.referencedMessage);
}

static Markdown::Surfaces::Source markdownSource(const Discord::Message &msg, Snowflake channelId)
{
    return { channelId, msg.webhookId.hasValue(), msg.showsHeadingsAndLists() };
}

void MessageManager::cacheParsedContent(Discord::Message &msg, const QString &content, Snowflake channelId) const
{
    const auto ast = parser->parse(content, Markdown::Surfaces::message(markdownSource(msg, channelId)));
    msg.parsedContentCached = parser->toHtml(ast, Markdown::Parser::isEmojiOnly(ast) ? Markdown::HtmlLayout::LargeEmoji : Markdown::HtmlLayout::Blocks);
    msg.contentIsSingleLink = Markdown::Parser::isSingleLink(ast);
    msg.contentSpoilersALink = Markdown::Parser::spoilersALink(ast);
}

void MessageManager::cacheReplyPreview(Discord::Message &replied) const
{
    const Discord::Message &visible = replied.contentMessage();
    replied.replyPreviewCached = markdownHtml(visible.content.valueOr(QString()), Markdown::Surfaces::replyPreview(markdownSource(visible, replied.channelId)), Markdown::HtmlLayout::OneLine);
}

QString MessageManager::markdownHtml(const QString &text, const Markdown::ParseState &surface, Markdown::HtmlLayout layout) const
{
    return text.isEmpty() ? QString() : parser->toHtml(parser->parse(text, surface), layout);
}

QString MessageManager::channelTopicHtml(const QString &topic, Snowflake channelId, Markdown::HtmlLayout layout) const
{
    return markdownHtml(topic, Markdown::Surfaces::channelTopic(channelId), layout);
}

QString MessageManager::profileBioHtml(const QString &bio) const
{
    return markdownHtml(bio, Markdown::Surfaces::profileBio());
}

void MessageManager::setMessageTimeFormat(const MessageTimeFormat &format)
{
    parser->setTimeFormat(format);
}

void MessageManager::setChannelLinkResolver(Markdown::ChannelLinkResolverFn resolver)
{
    parser->setChannelLinkResolver(std::move(resolver));
}

void MessageManager::setRoleResolver(Markdown::RoleResolverFn resolver)
{
    parser->setRoleResolver(std::move(resolver));
}

void MessageManager::setEmojiManager(EmojiManager *manager)
{
    emojiManager = manager;
}

void MessageManager::requestLoadChannel(Snowflake channelId)
{
    if (pagesInFlight.contains({ channelId, LoadType::Latest }))
        return;

    if (fetchedChannels.contains(channelId)) {
        if (const auto *tail = segments[channelId].tail()) {
            int count = static_cast<int>(tail->ids.size());
            if (auto slice = cachedSlice(channelId, *tail, std::max(0, count - PageSize), count)) {
                emit messagesReceived({ .success = true,
                                        .type = LoadType::Latest,
                                        .channelId = channelId,
                                        .messages = *slice,
                                        .reachedLatest = true });
                return;
            }
        }
    }

    fetchPage(LoadType::Latest, channelId, Snowflake::Invalid, [this, channelId](Discord::Client::MessagesCallback done) {
        client->fetchLatestMessages(channelId, PageSize, std::move(done));
    });
}

void MessageManager::requestLoadHistory(Snowflake channelId, Snowflake beforeId)
{
    if (pagesInFlight.contains({ channelId, LoadType::History }))
        return;

    auto start = channelStartId.constFind(channelId);
    if (start != channelStartId.constEnd() && start.value() >= beforeId) {
        emit messagesReceived({ .success = true,
                                .type = LoadType::History,
                                .channelId = channelId,
                                .anchorId = beforeId });
        return;
    }

    if (auto pos = segments[channelId].find(beforeId); pos.run && pos.index > 0) {
        if (auto slice = cachedSlice(channelId, *pos.run, std::max(0, pos.index - PageSize), pos.index)) {
            emit messagesReceived({ .success = true,
                                    .type = LoadType::History,
                                    .channelId = channelId,
                                    .messages = *slice,
                                    .anchorId = beforeId });
            return;
        }
    }

    fetchPage(LoadType::History, channelId, beforeId, [this, channelId, beforeId](Discord::Client::MessagesCallback done) {
        client->fetchHistory(channelId, beforeId, PageSize, std::move(done));
    });
}

void MessageManager::requestLoadFuture(Snowflake channelId, Snowflake afterId)
{
    if (pagesInFlight.contains({ channelId, LoadType::Future }))
        return;

    if (auto pos = segments[channelId].find(afterId); pos.run) {
        int count = static_cast<int>(pos.run->ids.size());
        bool knowsWhatFollows = pos.index + 1 < count || pos.run->isTail;
        if (knowsWhatFollows) {
            int end = std::min(count, pos.index + 1 + PageSize);
            if (auto slice = cachedSlice(channelId, *pos.run, pos.index + 1, end)) {
                emit messagesReceived({ .success = true,
                                        .type = LoadType::Future,
                                        .channelId = channelId,
                                        .messages = *slice,
                                        .reachedLatest = pos.run->isTail && end == count,
                                        .anchorId = afterId });
                return;
            }
        }
    }

    fetchPage(LoadType::Future, channelId, afterId, [this, channelId, afterId](Discord::Client::MessagesCallback done) {
        client->fetchMessagesAfter(channelId, afterId, PageSize, std::move(done));
    });
}

void MessageManager::requestLoadAround(Snowflake channelId, Snowflake messageId)
{
    if (pagesInFlight.contains({ channelId, LoadType::Jump }))
        return;

    if (auto pos = segments[channelId].find(messageId); pos.run) {
        int count = static_cast<int>(pos.run->ids.size());
        int from = std::max(0, pos.index - JumpWindow / 2);
        int to = std::min(count, from + JumpWindow);
        if (auto slice = cachedSlice(channelId, *pos.run, from, to)) {
            emit messagesReceived({ .success = true,
                                    .type = LoadType::Jump,
                                    .channelId = channelId,
                                    .messages = *slice,
                                    .reachedLatest = pos.run->isTail && to == count });
            return;
        }
    }

    fetchPage(LoadType::Jump, channelId, messageId, [this, channelId, messageId](Discord::Client::MessagesCallback done) {
        client->fetchMessagesAround(channelId, messageId, JumpWindow, std::move(done));
    });
}

void MessageManager::fetchPage(LoadType type, Snowflake channelId, Snowflake anchorId, const PageFetcher &fetch)
{
    pagesInFlight.insert({ channelId, type });

    QPointer<MessageManager> guard = this;
    fetch([this, guard, type, channelId, anchorId](const Result<QList<Discord::Message>> &result) {
        if (!guard)
            return;

        pagesInFlight.remove({ channelId, type });

        if (!result.success()) {
            qCWarning(LogCore) << "Failed to load" << type << "page in" << channelId << result.error;
            emit messagesReceived({ .success = false,
                                    .type = type,
                                    .channelId = channelId,
                                    .anchorId = anchorId });
            return;
        }
        onApiMessagesReceived(result.value.value(), type, channelId, anchorId);
    });
}

std::optional<QList<Discord::Message>> MessageManager::cachedSlice(Snowflake channelId,
                                                                   const MessageSegments::Run &run,
                                                                   int from, int to)
{
    QList<Discord::Message> result;
    if (from >= to)
        return result;

    result.reserve(to - from);
    for (int i = from; i < to; i++) {
        auto *msg = messageCache.object(run.ids[i]);
        if (!msg) {
            result.clear();
            break;
        }
        result.append(*msg);
    }
    if (!result.isEmpty())
        return result;

    QList<Discord::Message> fromDisk = repo.getMessagesInRange(channelId, run.ids[from], run.ids[to - 1]);
    if (fromDisk.isEmpty())
        return std::nullopt;

    for (auto &msg : fromDisk)
        parseMessageContent(msg);
    return fromDisk;
}

static QList<Snowflake> idsOf(const QList<Discord::Message> &messages)
{
    QList<Snowflake> ids;
    ids.reserve(messages.size());
    for (const auto &msg : messages)
        ids.append(msg.id.get());
    return ids;
}

static bool sameNickAvatarAndRoles(const Discord::Member &a, const Discord::Member &b)
{
    return a.nick.valueOr() == b.nick.valueOr() &&
           a.avatar.valueOr() == b.avatar.valueOr() &&
           a.roles.valueOr() == b.roles.valueOr();
}

void MessageManager::cacheGatewayMembers(const Discord::Message &msg)
{
    if (!msg.guildId.hasValue())
        return;
    Snowflake guildId = msg.guildId.get();
    QList<Snowflake> changedUserIds;

    auto cache = [&](const Discord::User &user, Discord::Member member) {
        Snowflake userId = user.id.get();
        auto known = userManager->getMember(guildId, userId);
        if (known && sameNickAvatarAndRoles(*known, member))
            return;
        member.user = user;
        userManager->saveMemberWithUser(guildId, member);
        changedUserIds.append(userId);
    };

    if (msg.member.hasValue() && msg.author.hasValue())
        cache(msg.author.get(), msg.member.get());

    if (msg.mentions.hasValue()) {
        for (const auto &mentioned : msg.mentions.get())
            if (mentioned.member.hasValue())
                cache(mentioned, mentioned.member.get());
    }

    if (!changedUserIds.isEmpty())
        emit membersLearnedFromMessage(guildId, changedUserIds);
}

void MessageManager::onMessageCreated(const Discord::Message &message)
{
    if (message.guildId.hasValue())
        client->registerChannelGuild(message.channelId, message.guildId.get());

    cacheGatewayMembers(message);
    onApiMessagesReceived({ message }, Discord::Client::MessageLoadType::Created,
                          message.channelId);
}

void MessageManager::onMessageUpdated(const Discord::Message &message)
{
    cacheGatewayMembers(message);
    pinStore->applyMessageUpdate(message);

    Discord::Message merged;
    bool haveBaseline = false;

    if (auto *cached = messageCache.object(message.id)) {
        merged = *cached;
        haveBaseline = true;
    } else if (auto existing = repo.getMessage(message.id)) {
        merged = *existing;
        haveBaseline = true;
    }

    if (haveBaseline) {
        merged.applyUpdate(message);
    } else {
        if (!message.presentKeys.contains(QStringLiteral("content"))) {
            return;
        }
        merged = message;
    }

    parseMessageContent(merged);

    messageCache.insert(merged.id, new Discord::Message(merged));
    repo.updateMessageContent(merged);

    if (message.presentKeys.contains(QStringLiteral("reactions")))
        repo.updateReactionsJson(merged.id, merged.reactionsJson);

    emit messagesReceived({ true, Discord::Client::MessageLoadType::Created, merged.channelId, { merged } });
}

void MessageManager::onMessageDeleted(const Discord::MessageDelete &event)
{
    Snowflake channelId = event.channelId.get();
    Snowflake messageId = event.id.get();

    pinStore->forgetMessage(channelId, messageId);
    if (keepAsDeleted(channelId, messageId)) {
        emit messageKeptAsDeleted(channelId, messageId);
        return;
    }

    messageCache.remove(messageId);

    if (segments.contains(channelId))
        segments[channelId].remove(messageId);

    repo.markMessageDeleted(messageId);

    emit messageDeleted(channelId, messageId);
}

// for as long as Acheron runs, only what it had already received can be kept
bool MessageManager::keepAsDeleted(Snowflake channelId, Snowflake messageId)
{
    if (!QSettings().value("chat/keep_deleted_messages", false).toBool())
        return false;

    const Discord::Message *known = messageCache.object(messageId);
    std::optional<Discord::Message> message = known ? std::optional(*known) : repo.getMessage(messageId);
    // someone's own deletions are on purpose
    if (!message || message->author->id.get() == client->getMe().id.get())
        return false;

    if (!known)
        parseMessageContent(*message);
    message->isDeleted = true;
    messageCache.insert(messageId, new Discord::Message(*message));
    repo.markMessageDeleted(messageId, Storage::MessageRepository::Deletion::Shown);
    if (!keptMessages[channelId].contains(messageId))
        keptMessages[channelId].append(messageId);
    return true;
}

// Discord leaves them out of what it sends
void MessageManager::addKeptMessages(QList<Discord::Message> &sortedMessages, Snowflake channelId, Snowflake upTo)
{
    if (sortedMessages.isEmpty() || !keptMessages.contains(channelId))
        return;

    const Snowflake from = sortedMessages.first().id.get();
    QList<Snowflake> missing;
    for (Snowflake id : std::as_const(keptMessages[channelId])) {
        const bool present = std::any_of(sortedMessages.cbegin(), sortedMessages.cend(), [id](const Discord::Message &msg) { return msg.id.get() == id; });
        if (id < from || id > upTo || present)
            continue;
        const Discord::Message *cached = messageCache.object(id);
        std::optional<Discord::Message> message = cached ? std::optional(*cached) : repo.getMessage(id);
        if (!message)
            continue;
        if (!cached)
            parseMessageContent(*message);
        sortedMessages.append(*message);
        missing.append(id);
    }
    if (missing.isEmpty())
        return;

    const auto byId = [](const Discord::Message &a, const Discord::Message &b) { return a.id.get() < b.id.get(); };
    std::sort(sortedMessages.begin(), sortedMessages.end(), byId);
    std::sort(missing.begin(), missing.end());
    segments[channelId].merge(missing, from, false);
}

void MessageManager::onMessageSendFailed(const QString &nonce, const QString &error)
{
    qCWarning(LogCore) << "Message send failed for nonce" << nonce << ":" << error;

    emit messageErrored(nonce);
}

static bool hasOwnReactionOfOtherType(const Discord::Message &msg, const Discord::Emoji &emoji, bool isBurst)
{
    if (!msg.reactions.hasValue())
        return false;

    for (const Discord::Reaction &reaction : msg.reactions.get()) {
        if (reaction.emoji->sameEmoji(emoji))
            return isBurst ? reaction.me.get() : reaction.meBurst.valueOr(false);
    }
    return false;
}

void MessageManager::addReaction(Snowflake channelId, Snowflake messageId, const Discord::Emoji &emoji, bool isBurst, ReactionLocation location)
{
    const Discord::Message *cached = messageCache.object(messageId);
    if (cached && hasOwnReactionOfOtherType(*cached, emoji, isBurst)) {
        emit reactionRejected(ReactionRejection::AlreadyReactedWithOtherType);
        return;
    }

    sendReactionChange(ReactionOp::Add, { channelId, messageId, emoji, isBurst, location }, ReactionAttempt::First);
}

void MessageManager::removeReaction(Snowflake channelId, Snowflake messageId, const Discord::Emoji &emoji, bool isBurst, ReactionLocation location)
{
    sendReactionChange(ReactionOp::Remove, { channelId, messageId, emoji, isBurst, location }, ReactionAttempt::First);
}

void MessageManager::removeReactionOf(Snowflake reactorId, Snowflake channelId, const ReactionRef &reaction)
{
    sendReactionChange(ReactionOp::Remove, { channelId, reaction.messageId, reaction.emoji, reaction.isBurst, ReactionLocation::Message, reactorId }, ReactionAttempt::First);
}

void MessageManager::sendReactionChange(ReactionOp op, const ReactionChange &change, ReactionAttempt attempt)
{
    const QPointer<MessageManager> self(this);
    const auto onFinished = [self, op, change, attempt](const Discord::Client::ReactionResult &result) {
        if (self && !result.success)
            self->onReactionChangeFailed(op, change, attempt, result);
    };

    applyOptimistically(op, change);

    const QString reactionKey = change.emoji.reactionKey();
    if (op == ReactionOp::Add) {
        if (emojiManager)
            emojiManager->trackReaction(reactionKey);
        client->addReaction(change.channelId, change.messageId, reactionKey, change.isBurst, change.location, onFinished);
    } else {
        client->removeReaction(change.channelId, change.messageId, reactionKey, change.isBurst, change.location, change.reactorUnlessMe, onFinished);
    }
}

void MessageManager::onReactionChangeFailed(ReactionOp op, const ReactionChange &change, ReactionAttempt attempt, const Discord::Client::ReactionResult &result)
{
    constexpr int Forbidden = 403;
    constexpr int TooManyRequests = 429;

    const bool canRetry = attempt == ReactionAttempt::First;
    const auto retry = [this, op, change]() { sendReactionChange(op, change, ReactionAttempt::Retry); };

    if (result.statusCode == TooManyRequests) {
        if (canRetry) {
            QTimer::singleShot(result.retryAfterSeconds * 1000, this, retry);
            return;
        }
    } else if (result.statusCode == Forbidden) {
        if (result.errorCode == Discord::ApiError::TooManyReactions)
            emit reactionRejected(ReactionRejection::TooManyReactions);
    } else if (canRetry) {
        retry();
        return;
    }

    const ReactionOp undo = op == ReactionOp::Add ? ReactionOp::Remove : ReactionOp::Add;
    applyOptimistically(undo, change);
}

void MessageManager::sendMessage(Snowflake channelId, const QString &content,
                                 Snowflake replyToMessageId, bool mentionRepliedUser,
                                 const QList<PendingAttachment> &attachments)
{
    if (emojiManager)
        emojiManager->trackMessageEmojis(content);

    Snowflake nonceId = Snowflake::generateNonce();
    QString nonce = QString::number(nonceId);

    auto outgoing = attachments;

    Discord::Message preview;
    preview.id = nonceId; // temporary id, will be overwritten
    preview.nonce = nonce;
    preview.channelId = channelId;
    preview.content = content;
    preview.timestamp = QDateTime::currentDateTimeUtc();
    preview.author = client->getMe();
    preview.flags = Discord::MessageFlags(0);
    preview.isPendingOutbound = true;

    if (!outgoing.isEmpty()) {
        QList<Discord::Attachment> previewAttachments;
        for (int i = 0; i < outgoing.size(); i++) {
            const auto &att = outgoing[i];
            Discord::Attachment a;
            a.id = Snowflake(nonceId + i + 1);
            a.filename = att.filename;
            a.size = att.size;
            a.contentType = att.mimeType;
            if (!att.image.isNull()) {
                a.localPreview = att.image;
                a.width = att.image.width();
                a.height = att.image.height();
            } else if (att.mimeType.startsWith("image/") && !att.filePath.isEmpty()) {
                QString localUrl = QUrl::fromLocalFile(att.filePath).toString();
                a.url = localUrl;
                a.proxyUrl = localUrl;
                QSize dims = QImageReader(att.filePath).size();
                if (dims.isValid()) {
                    a.width = dims.width();
                    a.height = dims.height();
                }
            }
            if (att.isSpoiler)
                a.flags = Discord::AttachmentFlags(Discord::AttachmentFlag::IS_SPOILER);
            previewAttachments.append(a);
        }
        preview.attachments = previewAttachments;
    }

    if (replyToMessageId.isValid()) {
        preview.type = Discord::MessageType::REPLY;
        Discord::MessageReference ref;
        ref.messageId = replyToMessageId;
        ref.channelId = channelId;
        preview.messageReference = ref;
    } else {
        preview.type = Discord::MessageType::DEFAULT;
    }

    cacheParsedContent(preview, content, channelId);

    // get our fake preview in
    emit messagesReceived(
            { true, Discord::Client::MessageLoadType::Created, channelId, { preview } });

    for (const auto &att : outgoing) {
        if (att.data.isEmpty() && att.filePath.isEmpty()) {
            emit messageErrored(nonce);
            return;
        }
    }

    client->sendMessage(channelId, content, nonce, replyToMessageId, mentionRepliedUser, outgoing);
}

void MessageManager::cancelSend(Snowflake channelId, const QString &nonce)
{
    if (!client->cancelMessageSend(nonce))
        return;

    Snowflake nonceId(nonce.toULongLong());
    messageCache.remove(nonceId);
    if (segments.contains(channelId))
        segments[channelId].remove(nonceId);
    emit messageDeleted(channelId, nonceId);
}

// todo i dont like this here
static QString reactionsToJson(const QList<Discord::Reaction> &reactions)
{
    if (reactions.isEmpty())
        return {};

    QJsonArray arr;
    for (const auto &r : reactions) {
        QJsonObject emojiObj;
        if (!r.emoji->isUnicode())
            emojiObj["id"] = r.emoji->id->toString();
        else
            emojiObj["id"] = QJsonValue::Null;
        emojiObj["name"] = *r.emoji->name;
        if (r.emoji->animated.hasValue())
            emojiObj["animated"] = *r.emoji->animated;

        QJsonObject obj;
        obj["emoji"] = emojiObj;
        obj["count"] = *r.count;
        obj["me"] = *r.me;

        if (r.countDetails.hasValue()) {
            QJsonObject details;
            details["burst"] = *r.countDetails->burst;
            details["normal"] = *r.countDetails->normal;
            obj["count_details"] = details;
        }

        if (r.meBurst.hasValue())
            obj["me_burst"] = *r.meBurst;
        if (r.burstCount.hasValue())
            obj["burst_count"] = *r.burstCount;

        if (r.burstColors.hasValue()) {
            QJsonArray colors;
            for (const auto &c : *r.burstColors)
                colors.append(c);
            obj["burst_colors"] = colors;
        }

        arr.append(obj);
    }

    QJsonDocument doc(arr);
    return QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
}

static void rebuildReactionsJson(Discord::Message &msg)
{
    if (!msg.reactions.hasValue()) {
        msg.reactionsJson.clear();
        return;
    }
    msg.reactionsJson = reactionsToJson(*msg.reactions);
}

static QList<Discord::Reaction> reactionsFromJson(const QString &json)
{
    QList<Discord::Reaction> reactions;
    if (json.isEmpty())
        return reactions;

    QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (doc.isArray()) {
        for (const QJsonValue &val : doc.array())
            reactions.append(Discord::Reaction::fromJson(val.toObject()));
    }
    return reactions;
}

QList<Discord::Reaction> MessageManager::reactionsOf(Snowflake messageId)
{
    if (const Discord::Message *cached = messageCache.object(messageId))
        return cached->reactions.valueOr();
    return reactionsFromJson(repo.getReactionsJson(messageId));
}

void MessageManager::emitReactionUpdate(Discord::Message &msg)
{
    rebuildReactionsJson(msg);
    messageCache.insert(msg.id, new Discord::Message(msg));
    repo.saveMessages({ msg });
    emit messagesReceived({ true, Discord::Client::MessageLoadType::Created, msg.channelId, { msg } });
    emit reactionsChanged(msg.id);
}

static bool addToReactions(QList<Discord::Reaction> &reactions,
                           const Discord::Emoji &emoji, bool isBurst, bool isMe,
                           const QList<QString> &burstColors = {})
{
    bool found = false;
    for (auto &r : reactions) {
        if (r.emoji->sameEmoji(emoji)) {
            if (isMe && (isBurst ? r.meBurst.valueOr(false) : r.me.get()))
                return false;
            r.count = *r.count + 1;
            if (r.countDetails.hasValue()) {
                if (isBurst)
                    r.countDetails->burst = *r.countDetails->burst + 1;
                else
                    r.countDetails->normal = *r.countDetails->normal + 1;
            }
            if (isMe) {
                if (isBurst)
                    r.meBurst = true;
                else
                    r.me = true;
            }
            if (isBurst && !burstColors.isEmpty())
                r.burstColors = burstColors;
            found = true;
            break;
        }
    }

    if (!found) {
        Discord::Reaction newReaction;
        newReaction.emoji = emoji;
        newReaction.count = 1;
        newReaction.me = !isBurst && isMe;
        newReaction.meBurst = isBurst && isMe;
        newReaction.burstCount = isBurst ? 1 : 0;

        Discord::ReactionCountDetails details;
        details.burst = isBurst ? 1 : 0;
        details.normal = isBurst ? 0 : 1;
        newReaction.countDetails = details;

        if (isBurst && !burstColors.isEmpty())
            newReaction.burstColors = burstColors;

        reactions.append(newReaction);
    }
    return true;
}

void MessageManager::updateReactions(Snowflake messageId, const std::function<bool(QList<Discord::Reaction> &)> &mutate)
{
    auto *cached = messageCache.object(messageId);
    if (!cached) {
        QList<Discord::Reaction> reactions = reactionsFromJson(repo.getReactionsJson(messageId));
        if (mutate(reactions)) {
            repo.updateReactionsJson(messageId, reactionsToJson(reactions));
            emit reactionsChanged(messageId);
        }
        return;
    }

    Discord::Message msg = *cached;

    if (!msg.reactions.hasValue())
        msg.reactions = QList<Discord::Reaction>();

    if (mutate(*msg.reactions))
        emitReactionUpdate(msg);
}

void MessageManager::onReactionAdd(const Discord::MessageReactionAdd &event)
{
    bool isBurst = event.type.hasValue() && *event.type == 1;
    bool isMe = event.userId.get() == client->getMe().id.get();
    reactorStore->add({ event.messageId, event.emoji, isBurst }, event.userId);
    updateReactions(event.messageId, [&](QList<Discord::Reaction> &reactions) {
        return addToReactions(reactions, event.emoji, isBurst, isMe, event.burstColors.valueOr({}));
    });
}

static void applyReactionAddMany(QList<Discord::Reaction> &reactions,
                                 const Discord::MessageReactionAddMany &event, Snowflake myId)
{
    for (const auto &debounced : *event.reactions) {
        bool isMe = false;
        for (const auto &uid : *debounced.users) {
            if (uid == myId) {
                isMe = true;
                break;
            }
        }

        int addCount = debounced.users->size();
        bool found = false;
        for (auto &r : reactions) {
            if (r.emoji->sameEmoji(debounced.emoji)) {
                const bool ownAlreadyApplied = isMe && r.me.get();
                if (ownAlreadyApplied)
                    addCount--;
                r.count = *r.count + addCount;
                if (r.countDetails.hasValue())
                    r.countDetails->normal = *r.countDetails->normal + addCount;
                if (isMe)
                    r.me = true;
                found = true;
                break;
            }
        }

        if (!found) {
            Discord::Reaction newReaction;
            newReaction.emoji = debounced.emoji;
            newReaction.count = addCount;
            newReaction.me = isMe;
            newReaction.meBurst = false;
            newReaction.burstCount = 0;

            Discord::ReactionCountDetails details;
            details.burst = 0;
            details.normal = addCount;
            newReaction.countDetails = details;

            reactions.append(newReaction);
        }
    }
}

void MessageManager::onReactionAddMany(const Discord::MessageReactionAddMany &event)
{
    Snowflake myId = client->getMe().id;
    updateReactions(event.messageId, [&](QList<Discord::Reaction> &reactions) {
        applyReactionAddMany(reactions, event, myId);
        return true;
    });
}

static bool removeFromReactions(QList<Discord::Reaction> &reactions,
                                const Discord::Emoji &emoji, bool isBurst, bool isMe)
{
    for (int i = 0; i < reactions.size(); ++i) {
        auto &r = reactions[i];
        if (r.emoji->sameEmoji(emoji)) {
            if (isMe && !(isBurst ? r.meBurst.valueOr(false) : r.me.get()))
                return false;
            r.count = *r.count - 1;
            if (r.countDetails.hasValue()) {
                if (isBurst)
                    r.countDetails->burst = qMax(0, *r.countDetails->burst - 1);
                else
                    r.countDetails->normal = qMax(0, *r.countDetails->normal - 1);
            }
            if (isMe) {
                if (isBurst)
                    r.meBurst = false;
                else
                    r.me = false;
            }

            if (*r.count <= 0)
                reactions.removeAt(i);

            return true;
        }
    }
    return false;
}

void MessageManager::onReactionRemove(const Discord::MessageReactionRemove &event)
{
    bool isBurst = event.type.hasValue() && *event.type == 1;
    bool isMe = event.userId.get() == client->getMe().id.get();
    reactorStore->remove({ event.messageId, event.emoji, isBurst }, event.userId);
    updateReactions(event.messageId, [&](QList<Discord::Reaction> &reactions) {
        return removeFromReactions(reactions, event.emoji, isBurst, isMe);
    });
}

void MessageManager::applyOptimistically(ReactionOp op, const ReactionChange &change)
{
    const Snowflake myId = client->getMe().id.get();
    const Snowflake reactorId = change.reactorUnlessMe.value_or(myId);
    const ReactionRef reaction{ change.messageId, change.emoji, change.isBurst };
    if (op == ReactionOp::Add)
        reactorStore->add(reaction, reactorId);
    else
        reactorStore->remove(reaction, reactorId);

    const bool countsWaitForGateway = reactorId != myId;
    if (countsWaitForGateway)
        return;

    constexpr bool isMe = true;
    updateReactions(change.messageId, [&](QList<Discord::Reaction> &reactions) {
        return op == ReactionOp::Add ? addToReactions(reactions, change.emoji, change.isBurst, isMe) : removeFromReactions(reactions, change.emoji, change.isBurst, isMe);
    });
}

void MessageManager::onReactionRemoveAll(const Discord::MessageReactionRemoveAll &event)
{
    reactorStore->forgetReactors(event.messageId);

    auto *cached = messageCache.object(event.messageId);
    if (!cached) {
        repo.updateReactionsJson(event.messageId, {});
        emit reactionsChanged(event.messageId);
        return;
    }

    Discord::Message msg = *cached;
    msg.reactions = QList<Discord::Reaction>();

    emitReactionUpdate(msg);
}

void MessageManager::onReactionRemoveEmoji(const Discord::MessageReactionRemoveEmoji &event)
{
    reactorStore->forgetReactors(event.messageId, event.emoji);

    auto *cached = messageCache.object(event.messageId);
    if (!cached) {
        QList<Discord::Reaction> reactions =
                reactionsFromJson(repo.getReactionsJson(event.messageId));
        for (int i = 0; i < reactions.size(); ++i) {
            if (reactions[i].emoji->sameEmoji(event.emoji)) {
                reactions.removeAt(i);
                break;
            }
        }
        repo.updateReactionsJson(event.messageId, reactionsToJson(reactions));
        emit reactionsChanged(event.messageId);
        return;
    }

    Discord::Message msg = *cached;

    if (!msg.reactions.hasValue())
        return;

    for (int i = 0; i < msg.reactions->size(); ++i) {
        if ((*msg.reactions)[i].emoji->sameEmoji(event.emoji)) {
            msg.reactions->removeAt(i);
            break;
        }
    }

    emitReactionUpdate(msg);
}

void MessageManager::onApiMessagesReceived(const QList<Discord::Message> &messages, LoadType type,
                                           Snowflake channelId, Snowflake anchorId)
{
    repo.saveMessages(messages);

    auto sortedMessages = messages;
    std::sort(sortedMessages.begin(), sortedMessages.end(),
              [](const auto &a, const auto &b) { return a.id.get() < b.id.get(); });

    bool shortPage = sortedMessages.size() < PageSize;
    if (type == LoadType::History && shortPage)
        channelStartId[channelId] = sortedMessages.isEmpty() ? anchorId : sortedMessages.first().id.get();
    else if (type == LoadType::Latest && shortPage && !sortedMessages.isEmpty())
        channelStartId[channelId] = sortedMessages.first().id.get();

    for (auto &msg : sortedMessages)
        parseMessageContent(msg);

    for (const auto &msg : sortedMessages) {
        // cache owns its own copy
        Discord::Message *toCache = new Discord::Message(msg);
        messageCache.insert(toCache->id, toCache); // should remove old copies
    }

    auto &segs = segments[channelId];
    QList<Snowflake> ids = idsOf(sortedMessages);
    bool reachedLatest = false;

    switch (type) {
    case LoadType::Latest:
        fetchedChannels.insert(channelId);
        segs.setTail(ids);
        reachedLatest = true;
        break;
    case LoadType::Created:
        segs.merge(ids, Snowflake::Invalid, true);
        break;
    case LoadType::History:
        segs.merge(ids, anchorId, false);
        break;
    case LoadType::Future:
    case LoadType::Jump: {
        bool coversPresent = false;
        if (type == LoadType::Future) {
            coversPresent = sortedMessages.size() < PageSize;
        } else {
            int atOrAfterTarget = std::count_if(ids.cbegin(), ids.cend(),
                                                [&](Snowflake id) { return id >= anchorId; });
            coversPresent = atOrAfterTarget < JumpWindow / 2;
        }
        segs.merge(ids, anchorId, coversPresent);

        Snowflake newestLoaded = ids.isEmpty() ? anchorId : ids.last();
        auto pos = segs.find(newestLoaded);

        reachedLatest = pos.run ? pos.run->isTail : coversPresent;
        qCDebug(LogCore) << "Loaded" << ids.size() << "messages around/after" << anchorId << "in"
                         << channelId << "coversPresent" << coversPresent << "reachedLatest" << reachedLatest;

        if (pos.run && reachedLatest) {
            for (int i = pos.index + 1; i < static_cast<int>(pos.run->ids.size()); ++i) {
                auto *cached = messageCache.object(pos.run->ids[i]);
                if (!cached)
                    break;
                sortedMessages.append(*cached);
            }
        }
        break;
    }
    }

    if (type != LoadType::Created && !sortedMessages.isEmpty())
        addKeptMessages(sortedMessages, channelId, reachedLatest ? Snowflake::Invalid // which is past every id
                                                                            : (type == LoadType::History ? anchorId : sortedMessages.last().id.get()));

    emit messagesReceived({ .success = true,
                            .type = type,
                            .channelId = channelId,
                            .messages = sortedMessages,
                            .reachedLatest = reachedLatest,
                            .anchorId = anchorId });
}

} // namespace Core
} // namespace Acheron
