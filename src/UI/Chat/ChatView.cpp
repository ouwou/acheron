#include "ChatView.hpp"

#include <QMenu>
#include <QTextDocument>
#include <QTextCursor>
#include <QToolTip>

#include <algorithm>
#include <array>
#include <utility>

#include "Core/ImageManager.hpp"
#include "Core/Theme/Icons.hpp"
#include "Core/Theme/Manager.hpp"
#include "Discord/ChannelLink.hpp"
#include "UI/Chat/FrameAnimator.hpp"
#include "UI/Chat/GifPlayback.hpp"
#include "UI/Chat/InlineVideoController.hpp"
#include "UI/Chat/MediaTarget.hpp"
#include "UI/Dialogs/ConfirmPopup.hpp"
#include "UI/Emoji/EmojiGlyphs.hpp"
#include "UI/Emoji/EmojiPainting.hpp"
#include "UI/ImageViewer.hpp"
#include "UI/Input/EmojiAutocompletePopup.hpp"
#include "UI/Input/TextEdgeNavigation.hpp"
#include "UI/PlainToolTip.hpp"

namespace Acheron {
namespace UI {

struct MediaHit
{
    QUrl imageUrl;
    QPixmap preview;
    bool spoilerHidden = false;
    Snowflake attachmentId;

    QUrl fileUrl;
    QString filename;
    qint64 fileSizeBytes = -1;

    QUrl linkUrl;

    [[nodiscard]] bool isImage() const { return !imageUrl.isEmpty(); }
    [[nodiscard]] bool isFile() const { return !fileUrl.isEmpty(); }
    [[nodiscard]] bool hasLink() const { return !linkUrl.isEmpty() && !linkUrl.isLocalFile(); }
};

static MediaHit mediaAt(const ChatLayout::ResolvedLayout &resolved, const ChatLayout::HitRegion &region,
                        const ChatModel &chatModel)
{
    using Kind = ChatLayout::HitRegion::Kind;
    MediaHit hit;
    auto embedImage = [&hit](const QUrl &proxyUrl, const QUrl &originalUrl, const QPixmap &pixmap) {
        hit.imageUrl = proxyUrl;
        hit.preview = pixmap;
        hit.fileUrl = proxyUrl;
        hit.filename = QFileInfo(proxyUrl.path()).fileName();
        hit.linkUrl = originalUrl;
    };

    switch (region.kind) {
    case Kind::AttachmentImage:
    case Kind::AttachmentVideo:
    case Kind::AttachmentAudio:
    case Kind::AttachmentFile: {
        if (region.index < 0 || region.index >= resolved.ctx.attachments.size())
            break;
        const AttachmentData &att = resolved.ctx.attachments[region.index];
        if (att.isImage) {
            hit.imageUrl = att.proxyUrl;
            hit.preview = att.pixmap;
            hit.spoilerHidden = att.isSpoiler && !chatModel.isSpoilerRevealed(att.id);
        }
        hit.attachmentId = att.id;
        hit.fileUrl = att.originalUrl;
        hit.filename = att.filename;
        hit.fileSizeBytes = att.fileSizeBytes;
        hit.linkUrl = att.originalUrl;
        break;
    }
    case Kind::EmbedThumbnail: {
        if (region.index < 0 || region.index >= resolved.ctx.embeds.size())
            break;
        const EmbedData &embed = resolved.ctx.embeds[region.index];
        if (!embed.thumbnail.isNull())
            embedImage(embed.thumbnailUrl, embed.thumbnailOriginalUrl, embed.thumbnail);
        break;
    }
    case Kind::EmbedImage: {
        if (region.index < 0 || region.index >= resolved.ctx.embeds.size())
            break;
        const EmbedData &embed = resolved.ctx.embeds[region.index];
        if (region.subIndex >= 0 && region.subIndex < embed.images.size()) {
            const EmbedImageData &image = embed.images[region.subIndex];
            embedImage(image.url, image.originalUrl, image.pixmap);
        }
        break;
    }
    case Kind::Sticker: {
        if (region.index < 0 || region.index >= resolved.ctx.stickers.size())
            break;
        const StickerData &sticker = resolved.ctx.stickers[region.index];
        hit.linkUrl = sticker.isAnimated() ? sticker.animatedUrl : sticker.stillUrl;
        break;
    }
    default:
        break;
    }
    return hit;
}

static constexpr int LoadMoreThreshold = 200;

ChatView::ChatView(QWidget *parent) : QListView(parent), hoveredRow(-1), hoveredChar(-1)
{
    relativeTimeTimer.setSingleShot(true);
    connect(&relativeTimeTimer, &QTimer::timeout, this, &ChatView::refreshRelativeTimes);

    setMouseTracking(true);
    setSelectionMode(QAbstractItemView::NoSelection);
    setUniformItemSizes(false);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    verticalScrollBar()->setSingleStep(10);
    setAutoScroll(false);
    setFocusPolicy(Qt::StrongFocus);
    setAcceptDrops(true);
    viewport()->setAcceptDrops(true);

    inlineEditWidget = new QTextEdit(viewport());
    inlineEditWidget->setVisible(false);
    inlineEditWidget->setFrameStyle(QFrame::Box);
    inlineEditWidget->setLineWidth(2);
    inlineEditWidget->installEventFilter(this);
    editAutocomplete = new EmojiAutocomplete(inlineEditWidget, inlineEditWidget);

    video = new InlineVideoController(this);
    animator = new FrameAnimator(this);
    gifs = new GifPlayback(this, [this] {
        const auto *chatModel = qobject_cast<const ChatModel *>(model());
        return chatModel ? chatModel->getAccountId() : Core::Snowflake();
    });

    jumpToPresentBar = new JumpToPresentBar(this);
    jumpToPresentBar->setVisible(false);
    connect(jumpToPresentBar, &JumpToPresentBar::clicked, this, &ChatView::jumpToPresent);

    unreadBar = new UnreadBar(this);
    unreadBar->setVisible(false);
    connect(unreadBar, &UnreadBar::clicked, this, &ChatView::jumpToUnreadMarker);
    connect(unreadBar, &UnreadBar::markAsReadClicked, this, &ChatView::markUnreadAsReadRequested);

    actionBar = new MessageActionBar(viewport());
    connect(actionBar, &MessageActionBar::shiftHeldChanged, this, &ChatView::updateHoveredMessage);
    connect(actionBar, &MessageActionBar::triggered, this, &ChatView::onActionBarTriggered);
    connect(actionBar, &MessageActionBar::moreRequested, this, &ChatView::onActionBarMoreRequested);
    connect(actionBar, &MessageActionBar::quickReactionTriggered, this, &ChatView::onActionBarQuickReaction);
    connect(actionBar, &MessageActionBar::reactionPickerRequested, this, &ChatView::onActionBarReactionPickerRequested);

    auto *highlightFade = new QVariantAnimation(this);
    highlightFade->setDuration(1000);
    highlightFade->setStartValue(1.0);
    highlightFade->setEndValue(0.0);
    highlightFade->setEasingCurve(QEasingCurve::OutQuad);
    connect(highlightFade, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
        highlightAlpha = value.toReal();
        int row = highlightedRow();
        if (row >= 0)
            update(model()->index(row, 0));
    });

    highlightAnimation = new QSequentialAnimationGroup(this);
    highlightAnimation->addPause(1200);
    highlightAnimation->addAnimation(highlightFade);
    connect(highlightAnimation, &QAbstractAnimation::finished, this, [this]() {
        highlightedMessageId = Core::Snowflake::Invalid;
        highlightAlpha = 0.0;
        viewport()->update();
    });

    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &ChatView::onScrollBarValueChanged);
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, &ChatView::updateJumpToPresentBar);
    // the content can settle at the bottom without the scroll position moving, e.g. unreads that all fit
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this, [this](int, int max) {
        if (!atBottom && verticalScrollBar()->value() >= max && modelAtLatest())
            setAtBottom(true);
    });
}

void ChatView::setImageManager(Core::ImageManager *manager)
{
    imageManager = manager;
    gifs->setImageManager(manager);
}

void ChatView::setFavoriteGifs(Core::FavoriteGifs *favoriteGifs)
{
    gifs->setFavorites(favoriteGifs);
}

bool ChatView::hasTextSelection() const
{
    return selectionAnchor.isValid() && selectionHead.isValid() && selectionAnchor != selectionHead;
}

ChatCursor ChatView::selectionStart() const
{
    return (selectionAnchor < selectionHead) ? selectionAnchor : selectionHead;
}

ChatCursor ChatView::selectionEnd() const
{
    return (selectionAnchor < selectionHead) ? selectionHead : selectionAnchor;
}

void ChatView::setModel(QAbstractItemModel *model)
{
    QListView::setModel(model);

    video->attachModel(model);
    animator->attachModel(model);
    gifs->attachModel(model);

    connect(model, &QAbstractItemModel::modelReset, this, &ChatView::onModelReset);
    if (auto *chatModel = qobject_cast<ChatModel *>(model))
        connect(chatModel, &ChatModel::atLatestChanged, this, &ChatView::onAtLatestChanged);

    connect(model, &QAbstractItemModel::rowsAboutToBeInserted, this,
            &ChatView::onRowsAboutToBeInserted);
    connect(model, &QAbstractItemModel::rowsInserted, this, &ChatView::onRowsInserted);
    connect(model, &QAbstractItemModel::dataChanged, this, &ChatView::onDataChanged);
}

void ChatView::resizeEvent(QResizeEvent *event)
{
    video->invalidateRects();
    animator->invalidateRects();
    gifs->viewportMoved();

    QListView::resizeEvent(event);
    positionJumpToPresentBar();
    positionUnreadBar();
}

void ChatView::updateGeometries()
{
    QListView::updateGeometries();
    updateHoveredMessage();
}

void ChatView::paintEvent(QPaintEvent *event)
{
    video->setPaintDamage(event->rect());
    animator->setPaintDamage(event->region());
    gifs->setPaintDamage(event->region());
    QListView::paintEvent(event);
    video->setPaintDamage(QRect());
    animator->setPaintDamage(QRegion());
    gifs->setPaintDamage(QRegion());
    if (!relativeTimeTimer.isActive())
        relativeTimeTimer.start(int(nextRelativeTimeRefresh.remainingTime()));
}

void ChatView::refreshRelativeTimes()
{
    constexpr int RefreshMs = 1000;
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel || !isVisible())
        return;
    nextRelativeTimeRefresh.setRemainingTime(RefreshMs);
    const QModelIndex first = indexAt(viewport()->rect().topLeft());
    const QModelIndex last = indexAt(viewport()->rect().bottomLeft());
    if (chatModel->refreshRelativeTimes(first.isValid() ? first.row() : 0, last.isValid() ? last.row() : chatModel->rowCount() - 1))
        relativeTimeTimer.start(RefreshMs);
}

void ChatView::showEvent(QShowEvent *event)
{
    QListView::showEvent(event);
    animator->setViewVisible(true);
    gifs->setViewVisible(true);
}

void ChatView::hideEvent(QHideEvent *event)
{
    animator->setViewVisible(false);
    gifs->setViewVisible(false);
    QListView::hideEvent(event);
    updateHoveredMessage();
}

void ChatView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton) {
        QPoint pos = event->pos();
        if (gifs->isOverStar(pos)) {
            pressedGifStar = true;
            return;
        }

        QModelIndex idx = indexAt(pos);
        auto resolved = ChatLayout::resolveLayout(this, idx);
        auto region = ChatLayout::hitTest(resolved, pos);

        if (overEmbedRemoveButton(resolved, idx, pos)) {
            clearSelection();
            pressedEmbedRemove = true;
            return;
        }

        const auto target = region ? MediaTargets::forRegion(resolved, *region) : MediaTarget();
        if (target.isValid()) {
            clearSelection();
            video->press(target, pos);
            return;
        }

        int charPos = ChatLayout::hitTestCharIndex(resolved, pos);

        if (charPos >= 0) {
            selectionAnchor = { idx.row(), charPos };
            selectionHead = selectionAnchor;
            viewport()->update();
        } else {
            clearSelection();
        }
    }
    QListView::mousePressEvent(event);
}

void ChatView::mouseMoveEvent(QMouseEvent *event)
{
    QPoint pos = event->pos();

    if (video->dragging()) {
        video->updateDrag(pos);
        return;
    }

    actionBar->setShiftHeld(event->modifiers().testFlag(Qt::ShiftModifier));
    releaseHoverHold(event->globalPos());
    if (reactionTooltipPill && !reactionTooltipPill->rect.contains(pos))
        reactionTooltipPill.reset();
    if (hoveredMessage != messageUnderCursor(event->globalPos()))
        updateHoveredMessage();

    QModelIndex idx = indexAt(pos);

    bool inSelectionDrag = (event->buttons() & Qt::LeftButton) && selectionAnchor.isValid();
    if (inSelectionDrag) {
        int currentRow = idx.isValid() ? idx.row() : (model()->rowCount() - 1);
        if (currentRow < 0)
            return;

        if (!idx.isValid())
            idx = model()->index(currentRow, 0);
    }

    ChatLayout::ResolvedLayout resolved = ChatLayout::resolveLayout(this, idx);

    if (inSelectionDrag) {
        const QRect &textRect = resolved.layout.textRect;

        int newChar = -1;

        if (pos.y() < textRect.top()) {
            newChar = 0;
        } else if (pos.y() > textRect.bottom()) {
            newChar = ChatLayout::textLength(resolved);
        } else {
            if (pos.x() < textRect.left()) {
                newChar = 0;
            } else if (pos.x() > textRect.right()) {
                newChar = ChatLayout::textLength(resolved);
            } else {
                newChar = ChatLayout::hitTestCharIndex(resolved, pos);
            }
        }

        if (newChar >= 0) {
            selectionHead = { idx.row(), newChar };
            viewport()->update();
        }
    }

    auto region = ChatLayout::hitTest(resolved, pos);

    video->updateHover(region ? MediaTargets::forRegion(resolved, *region) : MediaTarget(), pos);
    gifs->updateHover(pos);

    Qt::CursorShape shape = Qt::ArrowCursor;
    int charPos = -1;
    if (region) {
        if (region->kind == ChatLayout::HitRegion::Kind::TextCursor) {
            shape = Qt::IBeamCursor;
            charPos = ChatLayout::hitTestCharIndex(resolved, pos);
        } else if (region->kind != ChatLayout::HitRegion::Kind::Sticker) {
            shape = Qt::PointingHandCursor;
        }
    }
    if (gifs->isOverStar(pos) || overEmbedRemoveButton(resolved, idx, pos))
        shape = Qt::PointingHandCursor;
    if (viewport()->cursor().shape() != shape)
        viewport()->setCursor(shape);

    bool overReplyBar = region && region->kind == ChatLayout::HitRegion::Kind::ReplyBar;
    std::optional<std::pair<DocCacheKey, MarkdownDecorations::Hovered>> overText;
    if (region && region->kind == ChatLayout::HitRegion::Kind::TextSpoiler)
        overText = { region->document, { region->index, std::nullopt } };
    else if (region && region->linkStart)
        overText = { region->document, { std::nullopt, region->linkStart } };
    if (hoveredRow != idx.row() || hoveredChar != charPos || hoveredReplyBar != overReplyBar || hoveredText != overText) {
        if (hoveredRow != -1)
            update(visualRect(model()->index(hoveredRow, 0)));
        hoveredRow = idx.row();
        hoveredChar = charPos;
        hoveredReplyBar = overReplyBar;
        hoveredText = overText;
        if (hoveredRow != -1)
            update(visualRect(idx));
    }

    QListView::mouseMoveEvent(event);
}

void ChatView::openLink(const QString &url)
{
    if (url.isEmpty())
        return;

    using IdLinkSignal = void (ChatView::*)(Core::Snowflake);
    static const std::array<std::pair<QLatin1String, IdLinkSignal>, 3> idLinks = { {
            { QLatin1String("acheron://channel/"), &ChatView::channelMentionClicked },
            { QLatin1String("acheron://user/"), &ChatView::userMentionClicked },
            { QLatin1String("acheron://pins/"), &ChatView::pinsLinkClicked },
    } };
    for (const auto &[prefix, clicked] : idLinks) {
        if (!url.startsWith(prefix))
            continue;
        bool ok = false;
        const quint64 id = url.mid(prefix.size()).toULongLong(&ok);
        if (ok)
            emit (this->*clicked)(Core::Snowflake(id));
        return;
    }

    if (auto link = Discord::ChannelLink::parse(url)) {
        if (link->messageId.isValid())
            emit messageLinkClicked(link->channelId, link->messageId);
        else
            emit channelMentionClicked(link->channelId);
        return;
    }

    auto *confirm = new ConfirmPopup(tr("External Link"), QString(tr("Are you sure you want to open <b>%1</b>?")).arg(url), tr("Open Link"), this);
    confirm->setAttribute(Qt::WA_DeleteOnClose);
    connect(confirm, &QDialog::accepted, this, [url]() { QDesktopServices::openUrl(QUrl(url)); });
    confirm->open();
}

void ChatView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton) {
        QListView::mouseReleaseEvent(event);
        return;
    }

    QPoint pos = event->pos();

    if (video->dragging()) {
        video->endDrag();
        return;
    }

    if (std::exchange(pressedGifStar, false)) {
        gifs->toggleFavoriteAt(pos);
        return;
    }

    QModelIndex idx = indexAt(pos);
    ChatLayout::ResolvedLayout resolved = ChatLayout::resolveLayout(this, idx);
    auto region = ChatLayout::hitTest(resolved, pos);

    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (std::exchange(pressedEmbedRemove, false) && chatModel && overEmbedRemoveButton(resolved, idx, pos)) {
        emit removeEmbedsRequested(chatModel->getActiveChannelId(), resolved.ctx.messageId, idx.data(ChatModel::MessageFlagsRole).toLongLong());
        return;
    }
    if (!region || !chatModel) {
        QListView::mouseReleaseEvent(event);
        return;
    }

    using Kind = ChatLayout::HitRegion::Kind;

    auto openImage = [this, chatModel](const MediaHit &hit) {
        auto *viewer = new ImageViewer(imageManager, chatModel->getAccountId(), window());
        viewer->showImage(hit.imageUrl, hit.preview);
    };

    switch (region->kind) {
    case Kind::Reaction: {
        if (hasTextSelection())
            break;
        if (const auto pill = reactionPill(idx, resolved, region))
            emit reactionToggleRequested(chatModel->getActiveChannelId(), pill->reaction.messageId, pill->reaction.emoji, pill->me, pill->reaction.isBurst, Discord::Client::ReactionLocation::InlineButton);
        break;
    }

    case Kind::AttachmentVideo:
    case Kind::AttachmentAudio: {
        const auto target = MediaTargets::forRegion(resolved, *region);
        if (!target.isValid())
            break;

        if (target.spoilered) {
            chatModel->revealSpoiler(target.attachmentId);
            break;
        }

        video->release(target, idx, pos);
        break;
    }

    case Kind::AttachmentImage:
    case Kind::AttachmentFile: {
        MediaHit hit = mediaAt(resolved, *region, *chatModel);
        if (hit.spoilerHidden) {
            chatModel->revealSpoiler(hit.attachmentId);
        } else if (hit.isImage()) {
            openImage(hit);
        } else if (hit.isFile()) {
            ConfirmPopup dialog(tr("Open File"),
                                QString(tr("Do you want to open <b>%1</b> (%2) in your browser?"))
                                        .arg(hit.filename)
                                        .arg(ChatLayout::formatFileSize(hit.fileSizeBytes)),
                                tr("Open"), this);
            if (dialog.exec() == QDialog::Accepted)
                QDesktopServices::openUrl(hit.fileUrl);
        }
        break;
    }

    case Kind::EmbedThumbnail: {
        MediaHit hit = mediaAt(resolved, *region, *chatModel);
        if (hit.isImage())
            openImage(hit);
        else
            openLink(region->url);
        break;
    }

    case Kind::EmbedImage: {
        MediaHit hit = mediaAt(resolved, *region, *chatModel);
        if (hit.isImage())
            openImage(hit);
        break;
    }

    case Kind::EmbedVideoThumbnail: {
        const auto target = MediaTargets::forRegion(resolved, *region);
        if (target.isValid())
            video->release(target, idx, pos);
        else
            openLink(region->url);
        break;
    }

    case Kind::EmbedAuthor:
    case Kind::EmbedTitle:
    case Kind::EmbedLink:
        openLink(region->url);
        break;

    case Kind::ForwardOrigin:
    case Kind::TextLink:
        openLink(region->url);
        break;

    case Kind::EmbedSpoiler:
        chatModel->revealEmbedSpoiler(resolved.ctx.messageId, region->index);
        break;

    case Kind::TextSpoiler:
        if (!hasTextSelection()) {
            chatModel->revealTextSpoiler(region->document, region->index);
            viewport()->update(visualRect(idx));
        }
        break;

    case Kind::ReplyBar:
        if (!hasTextSelection() && resolved.ctx.replyData.referencedMessageId.isValid())
            jumpToMessage(resolved.ctx.replyData.referencedMessageId);
        break;

    case Kind::Avatar:
    case Kind::UsernameHeader:
        if (!hasTextSelection())
            emit userMentionClicked(Core::Snowflake(idx.data(ChatModel::UserIdRole).toULongLong()));
        break;

    case Kind::TextCursor:
    case Kind::EmbedDescription:
    case Kind::EmbedFieldName:
    case Kind::EmbedFieldValue:
    case Kind::Sticker:
        break;
    }

    QListView::mouseReleaseEvent(event);
}

void ChatView::clearSelection()
{
    if (selectionAnchor.isValid()) {
        selectionAnchor = { -1, -1 };
        selectionHead = { -1, -1 };
        viewport()->update();
    }
}

void ChatView::leaveEvent(QEvent *event)
{
    bool needsUpdate = (hoveredRow != -1);
    hoveredRow = -1;
    hoveredChar = -1;
    hoveredReplyBar = false;
    hoveredText.reset();

    if (!video->dragging())
        video->clearHover();
    gifs->clearHover();

    if (needsUpdate) {
        viewport()->update();
    }

    viewport()->unsetCursor();
    QListView::leaveEvent(event);
}

void ChatView::wheelEvent(QWheelEvent *event)
{
    hoverHeldAt.reset();
    QListView::wheelEvent(event);
}

bool ChatView::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::Leave) {
        releaseHoverHold(QCursor::pos());
        updateHoveredMessage();
    }

    if (event->type() == QEvent::ToolTip) {
        auto *helpEvent = static_cast<QHelpEvent *>(event);
        QModelIndex idx = indexAt(helpEvent->pos());
        const ChatLayout::ResolvedLayout resolved = ChatLayout::resolveLayout(this, idx);

        const auto region = ChatLayout::hitTest(resolved, helpEvent->pos());
        if (const auto pill = reactionPill(idx, resolved, region)) {
            reactionTooltipPill = pill;
            showReactionTooltip(*pill, helpEvent->globalPos());
            return true;
        }
        if (region && region->kind == ChatLayout::HitRegion::Kind::Sticker) {
            QToolTip::showText(helpEvent->globalPos(), plainToolTip(resolved.ctx.stickers[region->index].name), viewport(), region->rect);
            return true;
        }

        if (const QString tooltip = ChatLayout::textTooltipAt(resolved, helpEvent->pos()); !tooltip.isEmpty()) {
            QToolTip::showText(helpEvent->globalPos(), plainToolTip(tooltip), viewport());
            return true;
        }

        const QDateTime sentTime = idx.data(ChatModel::TimestampRole).toDateTime();
        if (sentTime.isValid()) {
            const QString username = idx.data(ChatModel::UsernameRole).toString();
            if (const auto timeRect = ChatLayout::timestampRectAt(resolved, helpEvent->pos(), username, timeFormat.headerTime(sentTime))) {
                QToolTip::showText(helpEvent->globalPos(), timeFormat.fullDateTime(sentTime), viewport(), *timeRect);
                return true;
            }
        }

        QDateTime editedTime = idx.data(ChatModel::EditedTimestampRole).toDateTime();
        if (editedTime.isValid()) {
            auto markerRect = ChatLayout::editedMarkerRectAt(resolved, helpEvent->pos());
            if (markerRect) {
                QToolTip::showText(helpEvent->globalPos(),
                                   tr("Edited %1").arg(timeFormat.fullDateTime(editedTime)),
                                   viewport(), *markerRect);
                return true;
            }
        }
    }

    return QListView::viewportEvent(event);
}

void ChatView::setShowAllTimestamps(bool show)
{
    if (show == showAllTimestamps)
        return;
    showAllTimestamps = show;
    viewport()->update();
}

void ChatView::setMessageTimeFormat(const Core::MessageTimeFormat &format)
{
    timeFormat = format;
    viewport()->update();
}

std::optional<ChatView::ReactionPill> ChatView::reactionPill(const QModelIndex &index, const ChatLayout::ResolvedLayout &resolved, const std::optional<ChatLayout::HitRegion> &region)
{
    if (!region || region->kind != ChatLayout::HitRegion::Kind::Reaction || region->index < 0 || region->index >= resolved.ctx.reactions.size())
        return std::nullopt;

    const ReactionData &shown = resolved.ctx.reactions[region->index];
    const Core::Snowflake messageId = index.data(ChatModel::MessageIdRole).toULongLong();
    return ReactionPill{ { messageId, shown.emoji(), shown.isBurst }, shown.me, shown.count, region->rect };
}

std::optional<ChatView::ReactionPill> ChatView::reactionPillAt(const QPoint &viewportPos) const
{
    const QModelIndex index = indexAt(viewportPos);
    const ChatLayout::ResolvedLayout resolved = ChatLayout::resolveLayout(this, index);
    return reactionPill(index, resolved, ChatLayout::hitTest(resolved, viewportPos));
}

void ChatView::setReactionTooltip(ReactionTooltip tooltip)
{
    reactionTooltip = std::move(tooltip);
}

void ChatView::showReactionTooltip(const ReactionPill &pill, const QPoint &globalPos)
{
    const QString text = reactionTooltip ? reactionTooltip(pill.reaction, pill.count) : QString();
    QToolTip::showText(globalPos, plainToolTip(text), viewport(), pill.rect);
}

void ChatView::refreshReactionTooltip(Core::Snowflake messageId)
{
    if (!reactionTooltipPill || reactionTooltipPill->reaction.messageId != messageId)
        return;

    const QPoint globalPos = QCursor::pos();
    const auto hovered = viewport()->underMouse() ? reactionPillAt(viewport()->mapFromGlobal(globalPos)) : std::nullopt;
    if (!hovered || !hovered->reaction.sameReaction(reactionTooltipPill->reaction)) {
        reactionTooltipPill.reset();
        return;
    }
    showReactionTooltip(*hovered, globalPos);
}

void ChatView::onHistoryRequestFinished()
{
    isFetchingTop = false;
}

void ChatView::onFutureRequestFinished(bool loadedMore)
{
    isFetchingBottom = false;

    if (loadedMore)
        QTimer::singleShot(0, this, &ChatView::maybeRequestFuture);
}

void ChatView::maybeRequestFuture()
{
    auto *bar = verticalScrollBar();
    if (modelAtLatest() || isFetchingBottom || bar->maximum() - bar->value() >= LoadMoreThreshold)
        return;
    isFetchingBottom = true;
    emit futureRequested();
}

void ChatView::onModelReset()
{
    isFetchingTop = false;
    isFetchingBottom = false;
    anchorIndex = QPersistentModelIndex();

    auto *chatModel = qobject_cast<ChatModel *>(model());
    // the channel switch's empty reset, the unread page is still on its way
    if (pendingJumpIsUnread && chatModel && chatModel->rowCount() == 0) {
        updateJumpToPresentBar();
        return;
    }

    // the last read message may be gone, any unread after it will do
    bool hasJumpTarget = pendingJumpMessageId.isValid() && chatModel &&
                         (pendingJumpIsUnread ? chatModel->firstRowAfter(pendingJumpMessageId) >= 0
                                              : chatModel->rowForMessage(pendingJumpMessageId) >= 0);
    if (!hasJumpTarget) {
        pendingJumpMessageId = Core::Snowflake::Invalid;
        pendingJumpIsUnread = false;
    }

    setAtBottom(!hasJumpTarget && modelAtLatest());

    QTimer::singleShot(0, this, [this]() {
        Core::Snowflake target = pendingJumpMessageId;
        const bool toUnread = std::exchange(pendingJumpIsUnread, false);
        pendingJumpMessageId = Core::Snowflake::Invalid;
        if (target.isValid() && (toUnread ? scrollToUnreadMarker() : scrollToMessage(target))) {
            maybeRequestFuture();
            updateScrollState();
            return;
        }
        scrollToBottom();
        setAtBottom(modelAtLatest());
        updateJumpToPresentBar();
    });
}

void ChatView::onAtLatestChanged(bool atLatest)
{
    if (atLatest) {
        updateScrollState();
        // again once the new rows are laid out
        QTimer::singleShot(0, this, [this] {
            auto *bar = verticalScrollBar();
            if (!atBottom && bar->value() >= bar->maximum() && modelAtLatest())
                setAtBottom(true);
        });
        return;
    }
    setAtBottom(false);
    updateJumpToPresentBar();
}

void ChatView::onRowsAboutToBeInserted(const QModelIndex &parent, int start, int end)
{
    if (start == 0) {
        QPoint topPoint(5, 5);
        QModelIndex topVisible = indexAt(topPoint);

        if (topVisible.isValid()) {
            anchorIndex = QPersistentModelIndex(topVisible);
            anchorDistanceFromBottom = visualRect(topVisible).bottom();
        }
    }
}

void ChatView::onRowsInserted(const QModelIndex &parent, int start, int end)
{
    if (atBottom) {
        scrollToBottom();
    } else if (start == 0 && anchorIndex.isValid()) {
        setUpdatesEnabled(false);

        QTimer::singleShot(0, this, [this]() {
            if (!anchorIndex.isValid()) {
                setUpdatesEnabled(true);
                return;
            }

            scrollTo(anchorIndex, QAbstractItemView::PositionAtTop);
            QRect newRect = visualRect(anchorIndex);
            int diff = newRect.bottom() - anchorDistanceFromBottom;
            verticalScrollBar()->setValue(verticalScrollBar()->value() + diff);

            anchorIndex = QPersistentModelIndex();
            isFetchingTop = false;
            setUpdatesEnabled(true);
        });
    }
}

void ChatView::onDataChanged(const QModelIndex &topLeft, const QModelIndex &bottomRight)
{
    const bool hoveredMessageChanged = hoveredMessage.isValid() && topLeft.row() <= hoveredMessage.row() && hoveredMessage.row() <= bottomRight.row();
    if (hoveredMessageChanged)
        updateHoveredMessage();

    if (!atBottom)
        return;

    int lastRow = model()->rowCount() - 1;
    if (lastRow < 0 || bottomRight.row() < lastRow)
        return;

    scheduleDelayedItemsLayout();
    scrollToBottom();
}

void ChatView::setAtBottom(bool value)
{
    // nothing is the bottom until a pending unread jump has scrolled
    value = value && !pendingJumpIsUnread;
    if (atBottom == value)
        return;
    atBottom = value;
    emit atBottomChanged(value);
}

void ChatView::onScrollBarValueChanged(int)
{
    updateScrollState();
    updateHoveredMessage();

    gifs->viewportMoved();
    if (underMouse())
        video->refreshHoverAt(viewport()->mapFromGlobal(QCursor::pos()));
}

void ChatView::updateScrollState()
{
    auto *bar = verticalScrollBar();

    setAtBottom(bar->value() >= bar->maximum() && modelAtLatest());

    if (bar->value() < LoadMoreThreshold && !isFetchingTop) {
        isFetchingTop = true;
        emit historyRequested();
    }

    maybeRequestFuture();
    updateJumpToPresentBar();
}

bool ChatView::modelAtLatest() const
{
    auto *chatModel = qobject_cast<const ChatModel *>(model());
    return !chatModel || chatModel->isAtLatest();
}

int ChatView::highlightedRow() const
{
    if (!highlightedMessageId.isValid())
        return -1;
    auto *chatModel = qobject_cast<const ChatModel *>(model());
    return chatModel ? chatModel->rowForMessage(highlightedMessageId) : -1;
}

bool ChatView::scrollToMessage(Core::Snowflake messageId)
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel)
        return false;

    int row = chatModel->rowForMessage(messageId);
    if (row < 0)
        return false;

    scrollTo(chatModel->index(row, 0), QAbstractItemView::PositionAtCenter);
    flashMessage(messageId);
    return true;
}

void ChatView::flashMessage(Core::Snowflake messageId)
{
    highlightedMessageId = messageId;
    highlightAlpha = 1.0;
    highlightAnimation->stop();
    highlightAnimation->start();
    viewport()->update();
}

void ChatView::jumpToMessage(Core::Snowflake messageId)
{
    if (!messageId.isValid() || scrollToMessage(messageId))
        return;

    pendingJumpMessageId = messageId;
    pendingJumpIsUnread = false;
    emit jumpRequested(messageId);
}

void ChatView::expectUnreadJump(Core::Snowflake lastReadId)
{
    if (lastReadId.isValid()) {
        pendingJumpMessageId = lastReadId;
        pendingJumpIsUnread = true;
        setAtBottom(false);
    } else if (std::exchange(pendingJumpIsUnread, false)) {
        pendingJumpMessageId = Core::Snowflake::Invalid;
    }
}

void ChatView::jumpToUnreadMarker()
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (chatModel && !scrollToUnreadMarker())
        jumpToUnread(chatModel->unreadMarker());
}

void ChatView::jumpToUnread(Core::Snowflake lastReadId)
{
    if (!lastReadId.isValid())
        return;
    pendingJumpMessageId = lastReadId;
    pendingJumpIsUnread = true;
    emit jumpRequested(lastReadId);
}

bool ChatView::scrollToUnreadMarker()
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel || !chatModel->unreadMarker().isValid())
        return false;

    const int row = chatModel->firstRowAfter(chatModel->unreadMarker());
    if (row < 0)
        return false;

    scrollTo(chatModel->index(row, 0), QAbstractItemView::PositionAtTop);
    auto *bar = verticalScrollBar();
    // all of it fits, so stay at the bottom where it counts as read
    if (bar->value() >= bar->maximum())
        return true;
    bar->setValue(bar->value() - viewport()->height() / 6);
    return true;
}

void ChatView::showUnreadBar(int count, bool estimated, const QDateTime &since)
{
    unreadBar->setSummary(count, estimated, since, timeFormat);
    positionUnreadBar();
    unreadBar->raise();
    unreadBar->show();
}

void ChatView::hideUnreadBar()
{
    unreadBar->hide();
}

void ChatView::positionUnreadBar()
{
    constexpr int SideMargin = 16;
    constexpr int TopMargin = 8;

    unreadBar->ensurePolished();
    const QSize hint = unreadBar->sizeHint();
    const QRect area = viewport()->geometry();
    unreadBar->setGeometry(area.left() + SideMargin, area.top() + TopMargin,
                           std::max(0, area.width() - 2 * SideMargin), hint.height());
}

void ChatView::jumpToPresent()
{
    pendingJumpMessageId = Core::Snowflake::Invalid;
    pendingJumpIsUnread = false;

    if (modelAtLatest())
        scrollToBottom();
    else
        emit presentRequested();
}

void ChatView::positionJumpToPresentBar()
{
    constexpr int MinWidth = 284;
    constexpr int SideMargin = 16;
    constexpr int BottomMargin = 8;

    jumpToPresentBar->ensurePolished();
    QSize hint = jumpToPresentBar->sizeHint();
    QRect area = viewport()->geometry();
    int width = qBound(qMin(MinWidth, area.width() - 2 * SideMargin),
                       qMax(MinWidth, hint.width()),
                       area.width() - 2 * SideMargin);
    jumpToPresentBar->setGeometry(area.left() + (area.width() - width) / 2,
                                  area.bottom() + 1 - hint.height() - BottomMargin,
                                  width,
                                  hint.height());
}

void ChatView::updateJumpToPresentBar()
{
    constexpr int ScrolledUpThreshold = 120;

    auto *bar = verticalScrollBar();
    bool scrolledUp = bar->maximum() - bar->value() > ScrolledUpThreshold;
    bool show = !modelAtLatest() || scrolledUp;
    if (show == jumpToPresentBar->isVisible())
        return;
    if (show) {
        positionJumpToPresentBar();
        jumpToPresentBar->raise();
    }
    jumpToPresentBar->setVisible(show);
}

bool ChatView::canShowActionBar(const QModelIndex &index) const
{
    return index.isValid() &&
           index.row() != editingRow() &&
           !index.data(ChatModel::IsPendingRole).toBool() &&
           !index.data(ChatModel::IsErroredRole).toBool();
}

bool ChatView::canDeleteMessage(const QModelIndex &index) const
{
    Core::Snowflake authorId = index.data(ChatModel::UserIdRole).toULongLong();
    return authorId == currentUserId || canManageMessages;
}

bool ChatView::canRemoveEmbeds(const QModelIndex &index) const
{
    const bool ephemeral = index.data(ChatModel::MessageFlagsRole).toLongLong() & static_cast<qint64>(Discord::MessageFlag::EPHEMERAL);
    return canShowActionBar(index) && !index.data(ChatModel::IsSystemMessageRole).toBool() && !ephemeral && canDeleteMessage(index);
}

bool ChatView::overEmbedRemoveButton(const ChatLayout::ResolvedLayout &resolved, const QModelIndex &index, const QPoint &pos) const
{
    if (resolved.layout.embedLayouts.isEmpty() || !canRemoveEmbeds(index))
        return false;
    const QList<QRect> rects = ChatLayout::embedRemoveRects(resolved.ctx.embeds, resolved.layout.embedLayouts);
    return std::any_of(rects.cbegin(), rects.cend(), [&pos](const QRect &rect) { return rect.contains(pos); });
}

QModelIndex ChatView::messageUnderCursor(const QPoint &globalPos) const
{
    if (!isVisible())
        return {};

    if (QApplication::activePopupWidget() || hoverHeldAt)
        return hoveredMessage;
    if (QApplication::activeModalWidget())
        return {};

    QWidget *under = QApplication::widgetAt(globalPos);
    if (!under || !viewport()->isAncestorOf(under))
        return {};
    if (actionBar->isAncestorOf(under))
        return hoveredMessage;
    return indexAt(viewport()->mapFromGlobal(globalPos));
}

QPoint ChatView::actionBarPosition(const QModelIndex &index) const
{
    constexpr int AboveHeader = 16;
    constexpr int AboveLine = 25;
    constexpr int RightInset = 14;

    const ChatLayout::MessageLayout layout = ChatLayout::resolveLayout(this, index).layout;
    int top = layout.textRect.top() - AboveLine;
    if (layout.hasReply)
        top = layout.replyRect.top() - AboveLine;
    else if (layout.showHeader)
        top = layout.avatarRect.top() - AboveHeader;

    const QRect bounds = viewport()->rect();
    const QSize size = actionBar->size();
    const int left = qMax(bounds.left(), layout.rowRect.right() + 1 - RightInset - size.width());
    top = qMax(bounds.top(), qMin(top, bounds.bottom() + 1 - size.height()));
    return QPoint(left, top);
}

void ChatView::updateHoveredMessage()
{
    if (!actionBar)
        return;

    const QModelIndex hovered = messageUnderCursor(QCursor::pos());
    if (hoveredMessage != hovered) {
        update(hoveredMessage);
        hoveredMessage = hovered;
        update(hoveredMessage);
    }

    if (!canShowActionBar(hovered)) {
        actionBarMessageId = Core::Snowflake::Invalid;
        actionBar->hide();
        return;
    }

    actionBarMessageId = hovered.data(ChatModel::MessageIdRole).toULongLong();
    actionBar->setCanDelete(canDeleteMessage(hovered));
    actionBar->setReactions(canReactTo(hovered), quickReactionsFor(hovered));
    actionBar->adjustSize();
    actionBar->move(actionBarPosition(hovered));
    actionBar->show();
    actionBar->raise();
}

void ChatView::addMessageAction(QMenu &menu, MessageActionBar::Action action, Core::Snowflake messageId)
{
    QAction *menuAction = menu.addAction(MessageActionBar::label(action));
    connect(menuAction, &QAction::triggered, this, [this, action, messageId]() {
        triggerMessageAction(action, messageId);
    });
}

void ChatView::triggerMessageAction(MessageActionBar::Action action, Core::Snowflake messageId)
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel)
        return;

    switch (action) {
    case MessageActionBar::Action::CopyId:
        copyMessageId(messageId);
        break;
    case MessageActionBar::Action::CopyLink:
        copyMessageLink(messageId);
        break;
    case MessageActionBar::Action::Reply:
        emit replyToMessageRequested(chatModel->getActiveChannelId(), messageId);
        break;
    case MessageActionBar::Action::Delete:
        emit deleteMessageRequested(chatModel->getActiveChannelId(), messageId);
        break;
    }
}

void ChatView::onActionBarTriggered(MessageActionBar::Action action)
{
    triggerMessageAction(action, actionBarMessageId);
}

void ChatView::onActionBarMoreRequested(const QPoint &buttonTopLeft)
{
    constexpr int MenuGap = 4;

    const QModelIndex index = hoveredMessage;
    if (!index.isValid())
        return;

    QMenu menu(this);
    menu.setAttribute(Qt::WA_NoMouseReplay);
    addMessageMenuItems(menu, index, ChatLayout::resolveLayout(this, index), std::nullopt);

    actionBar->setMoreButtonDown(true);

    execMessageMenu(menu, buttonTopLeft - QPoint(menu.sizeHint().width() + MenuGap, 0));
    actionBar->setMoreButtonDown(false);
}

void ChatView::onActionBarQuickReaction(const Core::PickerEmoji &emoji, bool reacted)
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel || !actionBarMessageId.isValid())
        return;
    emit reactionToggleRequested(chatModel->getActiveChannelId(), actionBarMessageId, emoji.toReactionEmoji(), reacted, false, Discord::Client::ReactionLocation::HoverBar);
}

void ChatView::onActionBarReactionPickerRequested()
{
    requestReactionPicker(actionBarMessageId);
}

bool ChatView::canReactTo(const QModelIndex &index) const
{
    return canAddReactions && emojis && canShowActionBar(index);
}

QList<MessageActionBar::QuickReaction> ChatView::quickReactionsFor(const QModelIndex &index) const
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel || !canReactTo(index))
        return {};

    const auto reactions = index.data(ChatModel::ReactionsRole).value<QList<ReactionData>>();
    const auto ownReactionMatches = [&reactions](const Core::PickerEmoji &emoji) {
        return std::any_of(reactions.cbegin(), reactions.cend(), [&emoji](const ReactionData &reaction) {
            if (!reaction.me || reaction.isBurst)
                return false;
            return emoji.isCustom() ? reaction.emojiId == emoji.customId : (!reaction.emojiId.isValid() && reaction.emojiName == emoji.surrogates);
        });
    };

    QList<MessageActionBar::QuickReaction> quick;
    for (const Core::PickerEmoji &emoji : emojis->quickReactions(chatModel->getActiveChannelId(), MessageActionBar::QuickReactionCount))
        quick.append({ emoji, ownReactionMatches(emoji) });
    return quick;
}

QIcon ChatView::reactionMenuIcon(const Core::PickerEmoji &emoji) const
{
    constexpr int IconPx = 18;
    if (!emoji.isCustom())
        return QIcon(EmojiGlyphs::pixmap(emoji.surrogates, IconPx, devicePixelRatioF()));

    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel || !imageManager)
        return {};

    const QUrl url = emojiStillUrl(emoji.customId, devicePixelRatioF());
    const QSize size(IconPx, IconPx);
    const bool downloaded = imageManager->isCached(url, size);
    const QPixmap pixmap = imageManager->get(url, size, chatModel->getAccountId());
    return downloaded ? QIcon(pixmap) : QIcon();
}

void ChatView::addReactionMenu(QMenu &menu, Core::Snowflake messageId)
{
    constexpr int SuggestedReactions = 12;
    using Location = Discord::Client::ReactionLocation;

    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel || !emojis)
        return;
    const Core::Snowflake channelId = chatModel->getActiveChannelId();

    QMenu *reactionMenu = menu.addMenu(tr("Add Reaction"));
    for (const Core::PickerEmoji &emoji : emojis->frequentlyUsed(channelId, Core::EmojiIntention::Reaction).mid(0, SuggestedReactions)) {
        QAction *action = reactionMenu->addAction(reactionMenuIcon(emoji), ":" + emoji.name + ":");
        connect(action, &QAction::triggered, this, [this, channelId, messageId, emoji]() {
            emit reactionToggleRequested(channelId, messageId, emoji.toReactionEmoji(), false, false, Location::ContextMenu);
        });
    }

    reactionMenu->addSeparator();
    QAction *viewMore = reactionMenu->addAction(tr("View More"));
    connect(viewMore, &QAction::triggered, this, [this, messageId]() {
        QMetaObject::invokeMethod(this, [this, messageId]() { requestReactionPicker(messageId); }, Qt::QueuedConnection);
    });
}

void ChatView::requestReactionPicker(Core::Snowflake messageId)
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel || !messageId.isValid())
        return;

    const bool barOnMessage = actionBar->isVisible() && actionBarMessageId == messageId;
    const QRect globalAnchor = barOnMessage ? actionBar->reactionPickerButtonGlobalRect() : QRect(QCursor::pos(), QSize(1, 1));
    emit reactionPickerRequested(chatModel->getActiveChannelId(), messageId, globalAnchor);
}

void ChatView::setReactionPickerOpen(bool open)
{
    actionBar->setReactionPickerOpen(open);
    if (open)
        return;

    hoverHeldAt = QCursor::pos();
    updateHoveredMessage();
}

void ChatView::execMessageMenu(QMenu &menu, const QPoint &globalPos)
{
    hoverHeldAt = QCursor::pos();
    menu.exec(globalPos);
    hoverHeldAt = QCursor::pos();
    updateHoveredMessage();
}

void ChatView::releaseHoverHold(const QPoint &globalPos)
{
    if (hoverHeldAt && *hoverHeldAt != globalPos && !QApplication::activePopupWidget())
        hoverHeldAt.reset();
}

UnreadBar::UnreadBar(QWidget *parent) : QWidget(parent)
{
    setObjectName("unreadBar");
    setAttribute(Qt::WA_StyledBackground);
    setCursor(Qt::PointingHandCursor);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 4, 6, 4);
    layout->setSpacing(12);

    label = new QLabel(this);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout->addWidget(label, 1);

    button = new QPushButton(tr("Mark As Read"), this);
    button->setObjectName("unreadBarButton");
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(button, 0);
    connect(button, &QPushButton::clicked, this, &UnreadBar::markAsReadClicked);

    applyTheme();
    connect(&Core::Theme::Manager::instance(), &Core::Theme::Manager::themeChanged, this, &UnreadBar::applyTheme);
}

void UnreadBar::setSummary(int count, bool estimated, const QDateTime &since, const Core::MessageTimeFormat &timeFormat)
{
    const QString time = timeFormat.markdownTimestamp(since, QStringLiteral("t"));
    const QString amount = estimated ? tr("%1+ new messages").arg(count) : count == 1 ? tr("1 new message") : tr("%1 new messages").arg(count);
    if (since.toLocalTime().date() == QDate::currentDate())
        label->setText(tr("%1 since %2").arg(amount, time));
    else
        label->setText(tr("%1 since %2 on %3").arg(amount, time, timeFormat.markdownTimestamp(since, QStringLiteral("D"))));
}

void UnreadBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        emit clicked();
    QWidget::mousePressEvent(event);
}

void UnreadBar::applyTheme()
{
    using namespace Core::Theme;
    const auto &theme = Manager::instance();
    QColor accent = theme.color(Token::Highlight);
    QColor accentText = theme.color(Token::HighlightedText);

    setStyleSheet(QStringLiteral(
                          "#unreadBar { background: %1; border-radius: 6px; }"
                          "#unreadBar QLabel { color: %2; font-weight: 600; background: transparent; }"
                          "#unreadBarButton { background: transparent; color: %2; border: none; padding: 2px 8px; font-weight: 600; }"
                          "#unreadBarButton:hover { text-decoration: underline; }")
                          .arg(accent.name(), accentText.name()));
    adjustSize();
}

JumpToPresentBar::JumpToPresentBar(QWidget *parent) : QWidget(parent)
{
    setObjectName("jumpToPresentBar");
    setAttribute(Qt::WA_StyledBackground);
    setCursor(Qt::PointingHandCursor);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(12, 6, 6, 6);
    layout->setSpacing(12);

    label = new QLabel(tr("You're viewing older messages"), this);
    label->setAttribute(Qt::WA_TransparentForMouseEvents);
    layout->addWidget(label, 1);

    button = new QPushButton(tr("Jump To Present"), this);
    button->setObjectName("jumpToPresentButton");
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    layout->addWidget(button, 0);
    connect(button, &QPushButton::clicked, this, &JumpToPresentBar::clicked);

    applyTheme();
    connect(&Core::Theme::Manager::instance(), &Core::Theme::Manager::themeChanged, this, &JumpToPresentBar::applyTheme);
}

void JumpToPresentBar::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        emit clicked();
    QWidget::mousePressEvent(event);
}

void JumpToPresentBar::applyTheme()
{
    using namespace Core::Theme;
    const auto &theme = Manager::instance();
    QColor surface = theme.color(Token::ButtonBg);
    QColor border = theme.color(Token::Divider);
    QColor text = theme.color(Token::PrimaryText);
    QColor accent = theme.color(Token::Highlight);
    QColor accentText = theme.color(Token::HighlightedText);

    button->setIcon(Icons::icon(Icons::Name::ArrowDown, Token::HighlightedText));
    setStyleSheet(QStringLiteral(
                          "#jumpToPresentBar { background: %1; border: 1px solid %2; border-radius: 8px; }"
                          "#jumpToPresentBar QLabel { color: %3; font-weight: 500; background: transparent; }"
                          "#jumpToPresentButton { background: %4; color: %5; border: none; border-radius: 4px; padding: 4px 10px; font-weight: 600; }"
                          "#jumpToPresentButton:hover { background: %6; }")
                          .arg(surface.name(), border.name(), text.name(), accent.name(), accentText.name(), accent.lighter(115).name()));
    adjustSize();
}

void ChatView::setCurrentUserId(Core::Snowflake userId)
{
    currentUserId = userId;
}

void ChatView::setMentionNameResolver(MentionNameResolver resolver)
{
    mentionNameResolver = std::move(resolver);
}

void ChatView::setCanPinMessages(bool canPin)
{
    canPinMessages = canPin;
}

void ChatView::setCanManageMessages(bool canManage)
{
    canManageMessages = canManage;
}

void ChatView::setCanAddReactions(bool canReact)
{
    canAddReactions = canReact;
    updateHoveredMessage();
}

void ChatView::setEmojiManager(Core::EmojiManager *manager, Core::Snowflake accountId)
{
    emojis = manager;
    actionBar->setImageSource(imageManager, accountId);
    updateHoveredMessage();
}

void ChatView::contextMenuEvent(QContextMenuEvent *event)
{
    QModelIndex index = indexAt(event->pos());
    if (!index.isValid())
        return;

    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel)
        return;

    ChatLayout::ResolvedLayout resolved = ChatLayout::resolveLayout(this, index);
    auto region = ChatLayout::hitTest(resolved, event->pos());
    if (region && (region->kind == ChatLayout::HitRegion::Kind::Avatar || region->kind == ChatLayout::HitRegion::Kind::UsernameHeader)) {
        emit userContextMenuRequested(index.data(ChatModel::UserIdRole).toULongLong(), event->globalPos());
        return;
    }

    QMenu menu(this);

    MediaHit hit = region ? mediaAt(resolved, *region, *chatModel) : MediaHit();
    if (hit.isImage() && !hit.spoilerHidden) {
        QAction *copyImageAction = menu.addAction(tr("Copy Image"));
        connect(copyImageAction, &QAction::triggered, this, [this, hit]() {
            copyImage(hit.imageUrl, hit.preview);
        });
    }
    if (hit.isFile()) {
        QAction *saveAction = menu.addAction(tr("Save As..."));
        connect(saveAction, &QAction::triggered, this, [this, hit]() {
            saveMedia(hit.fileUrl, hit.filename);
        });
    }
    QString linkUrl = region ? region->url : QString();
    if (hit.hasLink())
        linkUrl = hit.linkUrl.toString(QUrl::FullyEncoded);
    if (!linkUrl.isEmpty() && !linkUrl.startsWith(QLatin1String("acheron://"))) {
        const bool onSticker = region && region->kind == ChatLayout::HitRegion::Kind::Sticker;
        const QString copyLinkLabel = onSticker ? tr("Copy Sticker Link") : hit.isImage() ? tr("Copy Image Link")
                                                                                          : tr("Copy Link");
        QAction *copyLinkAction = menu.addAction(copyLinkLabel);
        connect(copyLinkAction, &QAction::triggered, this, [linkUrl]() {
            QGuiApplication::clipboard()->setText(linkUrl);
        });
    }
    if (!menu.isEmpty())
        menu.addSeparator();

    addMessageMenuItems(menu, index, resolved, region);
    execMessageMenu(menu, event->globalPos());
}

void ChatView::addMessageMenuItems(QMenu &menu, const QModelIndex &index, const ChatLayout::ResolvedLayout &resolved, const std::optional<ChatLayout::HitRegion> &region)
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel)
        return;

    const Core::Snowflake messageId = index.data(ChatModel::MessageIdRole).toULongLong();
    const Core::Snowflake channelId = chatModel->getActiveChannelId();
    const bool isOwnMessage = index.data(ChatModel::UserIdRole).toULongLong() == currentUserId;

    QAction *copyAction = menu.addAction(tr("Copy Text"));
    copyAction->setShortcut(QKeySequence::Copy);
    if (hasTextSelection()) {
        connect(copyAction, &QAction::triggered, this, [this]() {
            copySelectedText();
        });
    } else {
        connect(copyAction, &QAction::triggered, this, [this, index]() {
            copyMessageContent(index);
        });
    }

    menu.addSeparator();

    addMessageAction(menu, MessageActionBar::Action::Reply, messageId);

    if (isOwnMessage && !index.data(ChatModel::IsSystemMessageRole).toBool() &&
        !index.data(ChatModel::IsForwardedRole).toBool()) {
        QAction *editAction = menu.addAction(tr("Edit Message"));
        connect(editAction, &QAction::triggered, this, [this, index]() {
            startInlineEdit(index);
        });
    }

    if (canDeleteMessage(index))
        addMessageAction(menu, MessageActionBar::Action::Delete, messageId);

    menu.addSeparator();

    if (canPinMessages && index.data(ChatModel::IsPinnedRole).toBool()) {
        QAction *unpinAction = menu.addAction(tr("Unpin Message"));
        connect(unpinAction, &QAction::triggered, this, [this, channelId, messageId]() {
            emit unpinMessageRequested(channelId, messageId);
        });
    } else if (canPinMessages) {
        QAction *pinAction = menu.addAction(tr("Pin Message"));
        connect(pinAction, &QAction::triggered, this, [this, channelId, messageId]() {
            emit pinMessageRequested(channelId, messageId);
        });
    }

    if (canReactTo(index))
        addReactionMenu(menu, messageId);

    if (!resolved.ctx.reactions.isEmpty()) {
        const auto pill = reactionPill(index, resolved, region);
        const std::optional<Core::ReactionRef> selected = pill ? std::optional(pill->reaction) : std::nullopt;
        QAction *viewReactionsAction = menu.addAction(tr("View Reactions"));
        connect(viewReactionsAction, &QAction::triggered, this, [this, channelId, messageId, selected]() {
            emit reactorsRequested(channelId, messageId, selected);
        });
    }

    bool isPending = index.data(ChatModel::IsPendingRole).toBool();
    bool hasAttachments = !index.data(ChatModel::AttachmentsRole).isNull();
    if (isOwnMessage && isPending && hasAttachments) {
        menu.addSeparator();
        QAction *cancelAction = menu.addAction(tr("Cancel Upload"));
        connect(cancelAction, &QAction::triggered, this, [this, channelId, messageId]() {
            emit cancelUploadRequested(channelId, messageId);
        });
    }

    menu.addSeparator();
    addMessageAction(menu, MessageActionBar::Action::CopyLink, messageId);
    addMessageAction(menu, MessageActionBar::Action::CopyId, messageId);
}

void ChatView::keyPressEvent(QKeyEvent *event)
{
    if (event->matches(QKeySequence::Copy)) {
        copySelectedText();
        return;
    }
    QListView::keyPressEvent(event);
}

static bool hasLocalFiles(const QMimeData *mime)
{
    if (!mime->hasUrls())
        return false;
    const auto urls = mime->urls();
    return std::any_of(urls.begin(), urls.end(),
                       [](const QUrl &url) { return url.isLocalFile(); });
}

void ChatView::dragEnterEvent(QDragEnterEvent *event)
{
    if (hasLocalFiles(event->mimeData()))
        event->acceptProposedAction();
}

void ChatView::dragMoveEvent(QDragMoveEvent *event)
{
    if (hasLocalFiles(event->mimeData()))
        event->acceptProposedAction();
}

void ChatView::dropEvent(QDropEvent *event)
{
    if (!hasLocalFiles(event->mimeData()))
        return;
    event->acceptProposedAction();
    emit filesDropped(event->mimeData()->urls());
}

void ChatView::copySelectedText()
{
    if (!hasTextSelection())
        return;

    ChatCursor start = selectionStart();
    ChatCursor end = selectionEnd();

    QString selectedText;
    for (int row = start.row; row <= end.row; row++) {
        QModelIndex idx = model()->index(row, 0);
        QString html = idx.data(ChatModel::HtmlRole).toString();

        // has to count its characters like the document that was clicked on
        QTextDocument doc;
        ChatLayout::setupDocument(doc, html, font(), ChatLayout::Unwrapped);

        int docLength = doc.characterCount() - 1;
        int startChar = (row == start.row) ? start.index : 0;
        int endChar = (row == end.row) ? end.index : docLength;

        startChar = qBound(0, startChar, docLength);
        endChar = qBound(0, endChar, docLength);

        if (startChar >= endChar && row == start.row && row == end.row)
            continue;

        QTextCursor cursor(&doc);
        cursor.setPosition(startChar);
        cursor.setPosition(endChar, QTextCursor::KeepAnchor);

        if (!selectedText.isEmpty())
            selectedText += '\n';
        selectedText += ChatLayout::copiedText(cursor);
    }

    if (!selectedText.isEmpty())
        QGuiApplication::clipboard()->setText(selectedText);
}

void ChatView::copyMessageContent(const QModelIndex &index)
{
    QString content = index.data(ChatModel::ContentRole).toString();
    if (!content.isEmpty())
        QGuiApplication::clipboard()->setText(content);
}

void ChatView::copyMessageId(Core::Snowflake messageId)
{
    QGuiApplication::clipboard()->setText(QString::number(quint64(messageId)));
}

void ChatView::copyMessageLink(Core::Snowflake messageId)
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel)
        return;

    Discord::ChannelLink link{ chatModel->getActiveGuildId(), chatModel->getActiveChannelId(), messageId };
    QGuiApplication::clipboard()->setText(link.toUrl());
}

void ChatView::copyImage(const QUrl &proxyUrl, const QPixmap &preview)
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel)
        return;

    QUrl fullQualityUrl = Core::ImageManager::fullQualityUrl(proxyUrl);
    imageManager->fetch(fullQualityUrl, chatModel->getAccountId(), this, [preview](const QByteArray &data) {
        QImage image = QImage::fromData(data);
        if (image.isNull())
            image = preview.toImage();
        if (!image.isNull())
            QGuiApplication::clipboard()->setImage(image);
    });
}

void ChatView::saveMedia(const QUrl &url, const QString &filename)
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel)
        return;

    QString downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    QString path = QFileDialog::getSaveFileName(this, tr("Save As"), QDir(downloads).filePath(filename));
    if (!path.isEmpty())
        imageManager->download(url, chatModel->getAccountId(), path);
}

void ChatView::startInlineEdit(const QModelIndex &index)
{
    if (!index.isValid())
        return;

    QString content = index.data(ChatModel::ContentRole).toString();
    Core::Snowflake messageId = index.data(ChatModel::MessageIdRole).toULongLong();

    currentEditingMessageId = messageId;
    currentEditingIndex = index;

    // Invalidate cached size so sizeHint returns the enlarged height
    auto *m = const_cast<QAbstractItemModel *>(index.model());
    m->setData(index, QSize(), ChatModel::CachedSizeRole);

    // Force the view to re-query sizeHint for this row
    scheduleDelayedItemsLayout();

    // Position the edit widget after layout recalculates
    QTimer::singleShot(0, this, [this, content]() {
        if (!currentEditingIndex.isValid())
            return;

        QRect itemRect = visualRect(currentEditingIndex);
        ChatLayout::ResolvedLayout resolved = ChatLayout::resolveLayout(this, currentEditingIndex);
        const QRect &textRect = resolved.layout.textRect;

        int editHeight = qMax(InlineEditMinHeight, itemRect.bottom() - textRect.top() - 4);
        QRect editRect(textRect.left(), textRect.top(), textRect.width(), editHeight);

        inlineEditWidget->setGeometry(editRect);
        inlineEditWidget->setFont(resolved.ctx.font);
        inlineEditWidget->clear();
        editAutocomplete->insertTextWithMentions(content, mentionNameResolver);
        inlineEditWidget->setVisible(true);
        inlineEditWidget->setFocus();
        inlineEditWidget->selectAll();

        scrollTo(currentEditingIndex, QAbstractItemView::EnsureVisible);
    });
}

void ChatView::editLastOwnMessage()
{
    auto *chatModel = qobject_cast<ChatModel *>(model());
    if (!chatModel || !currentUserId.isValid())
        return;

    for (int row = chatModel->rowCount() - 1; row >= 0; --row) {
        QModelIndex index = chatModel->index(row, 0);
        if (index.data(ChatModel::UserIdRole).toULongLong() != currentUserId)
            continue;
        if (index.data(ChatModel::IsPendingRole).toBool())
            continue;
        if (index.data(ChatModel::IsSystemMessageRole).toBool())
            continue;
        if (index.data(ChatModel::IsForwardedRole).toBool())
            continue;
        startInlineEdit(index);
        return;
    }
}

void ChatView::commitInlineEdit()
{
    if (!currentEditingIndex.isValid())
        return;

    QString newContent = toMessageText(inlineEditWidget->document()).trimmed();
    QString oldContent = currentEditingIndex.data(ChatModel::ContentRole).toString();

    auto *chatModel = qobject_cast<ChatModel *>(model());
    Core::Snowflake channelId = chatModel ? chatModel->getActiveChannelId() : Core::Snowflake::Invalid;
    Core::Snowflake messageId = currentEditingMessageId;

    cancelInlineEdit();

    if (newContent.isEmpty())
        emit deleteMessageRequested(channelId, messageId);
    else if (newContent != oldContent)
        emit editMessageRequested(channelId, messageId, newContent);
}

void ChatView::cancelInlineEdit()
{
    bool wasEditing = currentEditingIndex.isValid();
    inlineEditWidget->setVisible(false);

    QModelIndex editedIndex = currentEditingIndex;
    currentEditingMessageId = Core::Snowflake::Invalid;
    currentEditingIndex = QModelIndex();

    if (wasEditing)
        emit inlineEditFinished();

    // Invalidate cached size so sizeHint returns the normal height
    if (editedIndex.isValid()) {
        auto *m = const_cast<QAbstractItemModel *>(editedIndex.model());
        m->setData(editedIndex, QSize(), ChatModel::CachedSizeRole);
        scheduleDelayedItemsLayout();
    }
}

bool ChatView::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == inlineEditWidget && event->type() == QEvent::KeyPress) {
        QKeyEvent *keyEvent = static_cast<QKeyEvent *>(event);
        if (keyEvent->key() == Qt::Key_Return && !(keyEvent->modifiers() & Qt::ShiftModifier)) {
            commitInlineEdit();
            return true;
        }
        if (keyEvent->key() == Qt::Key_Escape) {
            cancelInlineEdit();
            return true;
        }
        if (moveCursorToTextEdgeFromOuterLine(inlineEditWidget, keyEvent))
            return true;
    }
    return QListView::eventFilter(obj, event);
}

} // namespace UI
} // namespace Acheron
