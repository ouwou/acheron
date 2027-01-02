#pragma once

#include <QtWidgets>
#include <QCache>
#include <QTextDocument>
#include "Core/Gifs/FavoriteGifRules.hpp"
#include "Core/Markdown/Parser.hpp"
#include "Core/Session.hpp"
#include "Core/MessageManager.hpp"
#include "UI/AvatarRequestTracker.hpp"

using Acheron::Core::ClientInstance;

namespace Acheron {

namespace Core {
class ImageManager;
} // namespace Core

struct AttachmentData
{
    Snowflake id;
    QUrl proxyUrl;
    QUrl originalUrl;
    QUrl animatedUrl;
    Core::FavoriteGifCandidate favoriteGif;
    QSize displaySize;
    QPixmap pixmap;
    bool isLoading;
    bool isImage;
    bool isVideo = false;
    bool isAudio = false;
    bool isVoiceMessage = false;
    qint64 durationMs = 0;
    QString contentType;
    QString filename;
    qint64 fileSizeBytes;
    bool isSpoiler;
    qint64 uploadSent = -1;
    qint64 uploadTotal = -1;

    [[nodiscard]] bool isMedia() const { return isImage || isVideo; }
};

struct EmbedFieldData
{
    QString name;
    QString value;
    QString nameParsed;
    QString valueParsed;
    bool isInline = false;
};

struct EmbedImageData
{
    QUrl url;
    QUrl originalUrl;
    QUrl animatedUrl;
    Core::FavoriteGifCandidate favoriteGif;
    QPixmap pixmap;
    QSize displaySize;
};

enum class EmbedType {
    AgeVerificationSystemNotification,
    ApplicationNews,
    Article,
    AutoModerationMessage,
    AutoModerationNotification,
    Gift,
    Gifv,
    Image,
    Link,
    PollResult,
    PostPreview,
    Rich,
    SafetyPolicyNotice,
    SafetySystemNotification,
    Video,
};

inline constexpr int ReplyEmojiPx = 16;

struct ReplyData
{
    enum class State {
        None, // not a reply
        Present, // referenced message is available
        Deleted, // referenced message was deleted
        Unknown, // backend didn't fetch referenced message
    };

    State state = State::None;
    Core::Snowflake referencedMessageId;
    QString authorName;
    QColor authorColor;
    Core::Snowflake authorId;
    QString contentSnippet;
    QString contentHtml;
};

struct ForwardOriginData
{
    Core::Snowflake channelId;
    QString text;
    QUrl iconUrl;
    QPixmap icon;
};

struct ReactionData
{
    QString emojiName;
    Core::Snowflake emojiId;
    QUrl emojiUrl;
    bool emojiAnimated = false;
    int count = 0;
    bool me = false;
    bool isBurst = false;
    QPixmap emojiPixmap;
    bool isLoading = false;
    QColor burstTintColor;

    [[nodiscard]] Discord::Emoji emoji() const
    {
        return emojiId.isValid() ? Discord::Emoji::custom(emojiId, emojiName, emojiAnimated) : Discord::Emoji::unicode(emojiName);
    }
};

// a button or a menu of a bot
struct ComponentData
{
    Discord::MessageComponent component;
    int row = 0;
    bool usable = false;
    QPixmap emojiPixmap;

    [[nodiscard]] QString text() const;
};

struct StickerData
{
    static constexpr int DisplayPx = 160;

    Core::Snowflake id;
    QString name;
    QUrl stillUrl;
    QUrl animatedUrl;
    QPixmap still;
    bool unavailable = false;

    [[nodiscard]] bool isAnimated() const { return animatedUrl.isValid(); }
    [[nodiscard]] bool hasRasterStill() const { return stillUrl.isValid(); }
};

struct EmbedData
{
    EmbedType type = EmbedType::Rich; // should this be default idk
    QString title;
    QString description;
    QString titleParsed;
    QString descriptionParsed;
    QString url;
    QDateTime timestamp;
    QColor color;

    QString authorName;
    QString authorUrl;
    QUrl authorIconUrl;
    QPixmap authorIcon;

    QString footerText;
    QUrl footerIconUrl;
    QPixmap footerIcon;

    QUrl thumbnailUrl;
    QUrl thumbnailOriginalUrl;
    QUrl thumbnailAnimatedUrl;
    QPixmap thumbnail;
    QSize thumbnailSize;

    QList<EmbedImageData> images;

    QUrl videoThumbnailUrl;
    QPixmap videoThumbnail;
    QSize videoThumbnailSize;

    QUrl videoUrl;
    bool videoPlayable = false;
    QUrl loopingVideoUrl;
    Core::FavoriteGifCandidate favoriteGif;

    QString providerName;
    QString providerUrl;

    QList<EmbedFieldData> fields;

    bool obscuredBySpoiler = false;
};

namespace UI {

struct DocCacheKey
{
    Snowflake messageId;
    // 0 = body, then embed/field sub-documents encoded as:
    // (embedIndex+1)*1000 + offset (0=title, 1=desc, 100+fieldIndex*2=fieldName, 100+fieldIndex*2+1=fieldValue)
    int subId = 0;

    bool operator==(const DocCacheKey &o) const
    {
        return messageId == o.messageId && subId == o.subId;
    }
};

inline size_t qHash(const DocCacheKey &k, size_t seed = 0)
{
    return qHashMulti(seed, quint64(k.messageId), k.subId);
}

inline DocCacheKey bodyDocKey(Snowflake msgId)
{
    return { msgId, 0 };
}
inline DocCacheKey replyDocKey(Snowflake msgId)
{
    return { msgId, -1 };
}
inline DocCacheKey embedTitleDocKey(Snowflake msgId, int embedIdx)
{
    return { msgId, (embedIdx + 1) * 1000 };
}
inline DocCacheKey embedDescDocKey(Snowflake msgId, int embedIdx)
{
    return { msgId, (embedIdx + 1) * 1000 + 1 };
}
inline DocCacheKey embedFieldNameDocKey(Snowflake msgId, int embedIdx, int fieldIdx)
{
    return { msgId, (embedIdx + 1) * 1000 + 100 + fieldIdx * 2 };
}
inline DocCacheKey embedFieldValueDocKey(Snowflake msgId, int embedIdx, int fieldIdx)
{
    return { msgId, (embedIdx + 1) * 1000 + 100 + fieldIdx * 2 + 1 };
}

class ChatModel : public QAbstractListModel
{
    Q_OBJECT
public:
    ChatModel(Core::ImageManager *imageManager, QObject *parent = nullptr);

    enum Roles {
        ContentRole = Qt::UserRole + 1,
        UsernameRole,
        UserIdRole,
        AvatarRole,
        TimestampRole,
        EditedTimestampRole,
        CachedSizeRole,
        ShowHeaderRole,
        DateSeparatorRole,
        HtmlRole,
        AttachmentsRole,
        EmbedsRole,
        IsPendingRole,
        IsErroredRole,
        UsernameColorRole,
        MessageIdRole,
        ReplyDataRole,
        ReactionsRole,
        ComponentsRole,
        IsSystemMessageRole,
        MessageTypeRole,
        IsForwardedRole,
        ForwardOriginRole,
        StickersRole,
        IsPinnedRole,
        IsMentionedRole,
        MessageFlagsRole,
    };

    void setAccount(Snowflake accountId);
    [[nodiscard]] Snowflake getAccountId() const { return currentAccountId; }

    using AvatarUrlResolver = std::function<QUrl(const Discord::User &author, Snowflake guildId)>;
    void setAvatarUrlResolver(AvatarUrlResolver resolver);

    using DisplayNameResolver = std::function<QString(const Discord::User &author, Snowflake guildId)>;
    void setDisplayNameResolver(DisplayNameResolver resolver);

    using RoleColorResolver = std::function<QColor(Snowflake userId, Snowflake guildId)>;
    void setRoleColorResolver(RoleColorResolver resolver);

    using ChannelNameResolver = std::function<QString(Snowflake channelId)>;
    void setChannelNameResolver(ChannelNameResolver resolver);

    using GuildInfoResolver = std::function<QPair<QString, QUrl>(Snowflake guildId)>;
    void setGuildInfoResolver(GuildInfoResolver resolver);

    using MentionResolver = std::function<bool(const Discord::Message &msg, Snowflake guildId)>;
    void setMentionResolver(MentionResolver resolver);

    void setMarkdownRenderer(Core::Markdown::RenderFn renderer);
    // whether any of these rows hold one
    bool refreshRelativeTimes(int firstRow, int lastRow);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;

    [[nodiscard]] Snowflake getOldestMessageId() const;
    [[nodiscard]] Snowflake getNewestMessageId() const;
    [[nodiscard]] int rowForMessage(Snowflake messageId) const;
    void setInteractionWaiting(std::function<bool(Snowflake messageId)> isWaiting);
    void refreshComponents(Snowflake messageId);
    [[nodiscard]] const QVector<Discord::Message> &messagesOldestFirst() const { return messages; }
    [[nodiscard]] Snowflake getActiveChannelId() const;
    [[nodiscard]] Snowflake getActiveGuildId() const;
    [[nodiscard]] bool isSpoilerRevealed(Snowflake attachmentId) const;
    [[nodiscard]] bool isEmbedHidden(Snowflake messageId, int embedIndex, const EmbedData &embed) const { return embed.obscuredBySpoiler && !revealedEmbedSpoilers.contains({ messageId, embedIndex }); }

    [[nodiscard]] bool isAtLatest() const { return atLatest; }

    void setVideoNativeSize(Snowflake attachmentId, const QSize &size);

    QTextDocument *getCachedDocument(const DocCacheKey &key) const;
    void cacheDocument(const DocCacheKey &key, QTextDocument *doc) const;

    [[nodiscard]] QSet<int> revealedTextSpoilers(const DocCacheKey &key) const { return textSpoilersRevealed.value(key); }
    void revealTextSpoiler(const DocCacheKey &key, int index) { textSpoilersRevealed[key].insert(index); }
    void invalidateDocCache();
    void invalidateDocCacheForMessage(Snowflake messageId);
    void invalidateLayout();

signals:
    void atLatestChanged(bool atLatest);

public slots:
    void setActiveChannel(Snowflake channelId, Snowflake guildId = Snowflake::Invalid);
    void handleIncomingMessages(const Core::MessageRequestResult &result);
    void handleMessageDeleted(Snowflake channelId, Snowflake messageId);
    void handleMessageErrored(const QString &nonce);
    void handleUploadProgress(const QString &nonce, int fileIndex, qint64 sent, qint64 total);
    void refreshUsersInView(const QList<Snowflake> &userIds);
    void revealSpoiler(Snowflake attachmentId);
    void revealEmbedSpoiler(Snowflake messageId, int embedIndex);

    void triggerResize(int row)
    {
        if (row < 0 || row >= rowCount())
            return;
        QModelIndex idx = index(row, 0);
        emit dataChanged(idx, idx, { CachedSizeRole });
    }

private:
    void resetMessages(const QVector<Discord::Message> &sortedIncoming);
    void appendMessages(const QVector<Discord::Message> &sortedIncoming);
    void setAtLatest(bool value);
    QString resolveAuthorName(const Discord::User &author) const;
    QColor resolveAuthorColor(const Discord::User &author) const;
    QString authorHtml(const Discord::User &author) const;
    ForwardOriginData forwardOrigin(const Discord::Message &msg) const;
    QPixmap localPixmap(const QUrl &url, const QSize &displaySize) const;
    QPixmap pixmapOrNullWhileLoading(const QUrl &url, const QSize &displaySize) const;
    QPixmap previewPixmap(Snowflake attachmentId, const QImage &image, const QSize &displaySize) const;
    void prunePreviewCaches(const Discord::Message &msg);
    void refreshRowsShowingSticker(const QUrl &stickerUrl);
    [[nodiscard]] QString embedTitleHtml(const Discord::Embed &embed, const QString &title) const;
    [[nodiscard]] QString embedTextHtml(const Discord::Embed &embed, const QString &text, const Core::Markdown::ParseState &surface) const;
    void refreshRowsShowingAttachment(const QUrl &proxyUrl);

    Core::ImageManager *imageManager;
    QVector<Discord::Message> messages;
    std::function<bool(Snowflake)> interactionWaiting;
    mutable QHash<Snowflake, QSize> sizeCache;
    mutable QHash<Snowflake, QList<EmbedData>> embedCache;
    mutable QHash<Snowflake, ForwardOriginData> forwardOriginCache;
    mutable QCache<DocCacheKey, QTextDocument> docCache{ 500 };
    // as the official client, a revealed spoiler stays revealed until the channel is left
    QHash<DocCacheKey, QSet<int>> textSpoilersRevealed;
    mutable int docCacheWidth = 0;

    Snowflake currentChannelId = Snowflake::Invalid;
    Snowflake currentGuildId = Snowflake::Invalid;
    Snowflake currentAccountId;
    bool atLatest = true;

    AvatarUrlResolver avatarUrlResolver;
    DisplayNameResolver displayNameResolver;
    RoleColorResolver roleColorResolver;
    ChannelNameResolver channelNameResolver;
    GuildInfoResolver guildInfoResolver;
    MentionResolver mentionResolver;
    Core::Markdown::RenderFn markdownRenderer;

    mutable AvatarRequestTracker<QPersistentModelIndex> avatarTracker;
    QSet<QString> pendingNonces;
    QSet<QString> erroredNonces;
    QHash<QString, QVector<QPair<qint64, qint64>>> uploadProgress; // by nonce
    mutable QHash<QUrl, QPixmap> localPixmapCache; // file previews
    mutable QHash<Snowflake, QPixmap> previewPixmapCache; // pasted bitmap previews by attachment id
    mutable QSet<Snowflake> revealedSpoilers;
    QSet<std::pair<Snowflake, int>> revealedEmbedSpoilers;
    QHash<Snowflake, QSize> videoNativeSizes;

    struct MediaFlags
    {
        bool isImage = false;
        bool isVideo = false;
        bool isAudio = false;
        bool isVoiceMessage = false;
        qint64 durationMs = 0;
        QString contentType;
    };

    [[nodiscard]] MediaFlags mediaFlagsFor(const Discord::Attachment &attachment, const Discord::Message &message) const;

    mutable QHash<Snowflake, MediaFlags> mediaFlagsCache;
    mutable bool suppressImageFetch = false;

    friend class ChatDelegate;
};
} // namespace UI
} // namespace Acheron

Q_DECLARE_METATYPE(Acheron::ReplyData)
Q_DECLARE_METATYPE(Acheron::ForwardOriginData)
Q_DECLARE_METATYPE(Acheron::AttachmentData)
Q_DECLARE_METATYPE(QList<Acheron::AttachmentData>)
Q_DECLARE_METATYPE(Acheron::EmbedFieldData)
Q_DECLARE_METATYPE(Acheron::EmbedImageData)
Q_DECLARE_METATYPE(Acheron::EmbedData)
Q_DECLARE_METATYPE(QList<Acheron::EmbedData>)
Q_DECLARE_METATYPE(Acheron::StickerData)
Q_DECLARE_METATYPE(QList<Acheron::StickerData>)
Q_DECLARE_METATYPE(Acheron::ReactionData)
Q_DECLARE_METATYPE(QList<Acheron::ReactionData>)
Q_DECLARE_METATYPE(QList<Acheron::ComponentData>)
