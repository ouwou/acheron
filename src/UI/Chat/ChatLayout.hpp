#pragma once

#include <QFont>
#include <QRect>
#include <QPoint>
#include <QPalette>
#include <QTextDocument>
#include <QAbstractItemView>
#include <QModelIndex>

#include "ChatModel.hpp"

namespace Acheron {
namespace UI {
namespace ChatLayout {

constexpr int padding() noexcept
{
    return 8;
}
constexpr int blockTopPadding() noexcept
{
    return 14;
}
constexpr int avatarSize() noexcept
{
    return 32;
}
constexpr int gutterTimeWidth() noexcept
{
    return padding() + avatarSize() + padding() / 2;
}
constexpr int separatorHeight() noexcept
{
    return 24;
}
constexpr int systemIconSize() noexcept
{
    return 18;
}
constexpr int embedMaxWidth() noexcept
{
    return 400;
}
constexpr int embedBorderWidth() noexcept
{
    return 4;
}
constexpr int embedPadding() noexcept
{
    return 12;
}
constexpr int thumbnailSize() noexcept
{
    return 80;
}
constexpr int authorIconSize() noexcept
{
    return 24;
}
constexpr int footerIconSize() noexcept
{
    return 16;
}
constexpr int fieldSpacing() noexcept
{
    return 8;
}
constexpr int fileAttachmentHeight() noexcept
{
    return 48;
}
constexpr int voiceMessageWidth() noexcept
{
    return 300;
}
int attachmentBoxHeight(const AttachmentData &att);
QRect audioBarRect(const QRect &attachmentBox, bool voiceMessage);
constexpr int maxAttachmentWidth() noexcept
{
    return 400;
}
constexpr int replyBarHeight() noexcept
{
    return 18;
}
constexpr int replyBarSpacing() noexcept
{
    return 4;
}
constexpr int reactionPillHeight() noexcept
{
    return 22;
}
constexpr int reactionPillPadding() noexcept
{
    return 6;
}
constexpr int reactionEmojiSize() noexcept
{
    return 16;
}
constexpr int reactionSpacing() noexcept
{
    return 4;
}
constexpr int reactionRowSpacing() noexcept
{
    return 4;
}
constexpr int reactionTopMargin() noexcept
{
    return 4;
}
inline int componentHeight(const QFont &font)
{
    return QFontMetrics(font).height() + 14;
}
constexpr int componentPadding() noexcept
{
    return 12;
}
constexpr int componentSpacing() noexcept
{
    return 6;
}
constexpr int componentEmojiSize() noexcept
{
    return 16;
}
constexpr int menuMaxWidth() noexcept
{
    return 400;
}
constexpr int stickerSize() noexcept
{
    return StickerData::DisplayPx;
}
constexpr int stickerSpacing() noexcept
{
    return 8;
}
constexpr int stickerTopMargin() noexcept
{
    return 4;
}
constexpr int forwardOriginIconSize() noexcept
{
    return 16;
}
constexpr int forwardOriginIconGap() noexcept
{
    return 4;
}
inline QFont forwardOriginFont(const QFont &base)
{
    QFont font = base;
    font.setPointSizeF(base.pointSizeF() * 0.85);
    return font;
}

struct AttachmentGridCell
{
    int attachmentIndex;
    QRect rect;
};

struct AttachmentGridLayout
{
    QList<AttachmentGridCell> cells;
    int totalHeight;
};

AttachmentGridLayout calculateAttachmentGrid(int count, int maxWidth);

struct EmbedFieldLayout
{
    int fieldIndex;
    QRect nameRect;
    QRect valueRect;
};

struct EmbedImageLayout
{
    int imageIndex;
    QRect rect;
};

struct EmbedLayout
{
    QRect embedRect;
    QRect contentRect;
    int contentWidth;
    bool hasThumbnail;

    QRect thumbnailRect;
    QRect providerRect;
    QRect authorRect;
    QRect titleRect;
    QRect descriptionRect;
    QRect imagesRect;
    QRect footerRect;

    QList<EmbedFieldLayout> fieldLayouts;
    QList<EmbedImageLayout> imageLayouts;

    int totalHeight;
};

struct ReactionLayout
{
    int reactionIndex;
    QRect pillRect;
    QRect emojiRect;
    QRect countRect;
};

struct ComponentLayout
{
    int componentIndex;
    QRect rect;
};

struct AttachmentLayout
{
    QRect rect;
    int index;
};

struct StickerLayout
{
    int stickerIndex;
    QRect rect;
};

struct HitRegion
{
    enum class Kind {
        Avatar,
        UsernameHeader,
        ReplyBar,
        AttachmentImage,
        AttachmentVideo,
        AttachmentAudio,
        AttachmentFile,
        EmbedThumbnail,
        EmbedAuthor,
        EmbedTitle,
        EmbedImage,
        EmbedVideoThumbnail,
        EmbedSpoiler,
        EmbedDescription,
        EmbedFieldName,
        EmbedFieldValue,
        Reaction,
        Component,
        Sticker,

        TextLink,
        TextCursor,
        TextSpoiler,
        EmbedLink,

        ForwardOrigin,
    };

    Kind kind;
    QRect rect;
    int index = -1;
    int subIndex = -1;
    QString url;
    DocCacheKey document;
    std::optional<int> linkStart;
};

struct MessageLayout
{
    QRect rowRect;
    QRect separatorRect;
    QRect replyRect;
    QRect avatarRect;
    QRect headerRect;
    QRect textRect;
    QRect systemIconRect;

    bool showHeader;
    bool hasSeparator;
    bool hasReply = false;

    int textHeight;

    int attachmentsTop;
    QList<AttachmentLayout> imageLayouts;
    QList<AttachmentLayout> fileLayouts;
    AttachmentGridLayout imageGrid;
    int attachmentsTotalHeight;

    int embedsTop;
    QList<EmbedLayout> embedLayouts;
    int embedsTotalHeight;

    int stickersTop;
    QList<StickerLayout> stickerLayouts;
    int stickersTotalHeight;

    QRect forwardOriginRect;

    QList<ComponentLayout> componentLayouts;

    int reactionsTop;
    QList<ReactionLayout> reactionLayouts;
    int reactionsTotalHeight;

    int totalHeight;

    QList<HitRegion> hitRegions;
};

struct LayoutContext
{
    QFont font;
    int rowWidth;
    int rowTop = 0;

    // Data from model
    bool showHeader;
    QString username;
    bool hasSeparator;
    QString htmlContent;
    QList<AttachmentData> attachments;
    QList<EmbedData> embeds;
    QList<StickerData> stickers;
    QList<ReactionData> reactions;
    QList<ComponentData> components;
    ReplyData replyData;
    ForwardOriginData forwardOrigin;

    bool isSystemMessage = false;
    Discord::MessageType messageType = Discord::MessageType::DEFAULT;
    const ChatModel *model = nullptr;
    Core::Snowflake messageId;
};

const char *systemMessageIcon(Discord::MessageType type);

bool embedHasVideoArea(const EmbedData &embed);
bool embedHasPlayableVideo(const EmbedData &embed);
bool embedIsBareVideo(const EmbedData &embed);
QRect embedShownRect(const EmbedData &embed, const EmbedLayout &layout);
QList<QRect> embedRemoveRects(const QList<EmbedData> &embeds, const QList<EmbedLayout> &layouts);

MessageLayout calculateMessageLayout(const LayoutContext &ctx);

struct ResolvedLayout
{
    MessageLayout layout;
    LayoutContext ctx;
};

LayoutContext buildContext(const QModelIndex &index, const QFont &font, const QRect &rowRect,
                           const QPalette &palette);
ResolvedLayout resolveLayout(const QAbstractItemView *view, const QModelIndex &index);
EmbedLayout calculateEmbedLayout(const EmbedData &embed, const QFont &font, int maxWidth, int left,
                                 int top, const ChatModel *model = nullptr,
                                 Core::Snowflake messageId = Core::Snowflake::Invalid,
                                 int embedIndex = -1);
int calculateAttachmentsHeight(const QList<AttachmentData> &attachments, int textWidth);
int calculateEmbedsHeight(const QList<EmbedData> &embeds, const QFont &font, int textWidth);

QRect dateSeparatorRectForRow(const QRect &rowRect);

struct EmbedText
{
    DocCacheKey key;
    QString html;
    QFont font;
};

[[nodiscard]] EmbedText embedTitle(const EmbedData &embed, Core::Snowflake messageId, int embedIndex, const QFont &font);
[[nodiscard]] EmbedText embedDescription(const EmbedData &embed, Core::Snowflake messageId, int embedIndex, const QFont &font);
[[nodiscard]] EmbedText embedFieldName(const EmbedData &embed, Core::Snowflake messageId, int embedIndex, int fieldIndex, const QFont &font);
[[nodiscard]] EmbedText embedFieldValue(const EmbedData &embed, Core::Snowflake messageId, int embedIndex, int fieldIndex, const QFont &font);

inline constexpr int Unwrapped = -1;
void setupEmbedDocument(QTextDocument &doc, const QString &html, const QFont &font, int textWidth);
void setupDocument(QTextDocument &doc, const QString &htmlContent, const QFont &font,
                   int textWidth);
QRectF charRectInDocument(const QTextDocument &doc, int charIndex);

std::optional<HitRegion> hitTest(const ResolvedLayout &resolved, const QPoint &mousePos);

int hitTestCharIndex(const ResolvedLayout &resolved, const QPoint &viewportPos);
int textLength(const ResolvedLayout &resolved);
// emoji are copied by name
QString copiedText(const QTextCursor &selection);
QString textTooltipAt(const ResolvedLayout &resolved, const QPoint &mousePos);
std::optional<QRect> editedMarkerRectAt(const ResolvedLayout &resolved, const QPoint &mousePos);
int hitTestCharIndex(const QAbstractItemView *view, const QModelIndex &index, const QPoint &viewportPos);

QFont headerNameFont(const QFont &font);
QFont headerTimeFont(const QFont &font);
QRect headerNameRect(const MessageLayout &layout, const QFont &font, const QString &username);
QRect headerTimeRect(const MessageLayout &layout, const QFont &font, const QString &username, const QString &time);
QFont gutterTimeFont(const QFont &font, const QString &widestTime);
QRect gutterTimeRect(const MessageLayout &layout, const QFont &font);
std::optional<QRect> timestampRectAt(const ResolvedLayout &resolved, const QPoint &mousePos, const QString &username, const QString &headerTime);

QString formatFileSize(qint64 bytes);

[[nodiscard]] QRect centredCrop(const QSize &content, const QSize &target);
void drawCroppedPixmap(QPainter *painter, const QRect &targetRect, const QPixmap &pixmap);
QPixmap createBlurredPixmap(const QPixmap &source, int blurRadius = 30);

} // namespace ChatLayout
} // namespace UI
} // namespace Acheron
