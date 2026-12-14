#include "MessageTextBrowser.hpp"

#include <QAbstractTextDocumentLayout>
#include <QHelpEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QToolTip>

#include <cmath>
#include <utility>

#include "Core/Markdown/Parser.hpp"
#include "UI/Chat/ChatLayout.hpp"
#include "UI/Chat/MarkdownDecorations.hpp"
#include "UI/Chat/MessageTextDocument.hpp"

namespace Acheron {
namespace UI {

MessageTextBrowser::MessageTextBrowser(Core::ImageManager *images, Core::Snowflake accountId, QWidget *parent)
    : QTextBrowser(parent), messageDocument(new MessageTextDocument(images, accountId, this))
{
    setFrameShape(QFrame::NoFrame);
    viewport()->setAutoFillBackground(false);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setOpenLinks(false);
    setDocument(messageDocument);

    connect(messageDocument, &MessageTextDocument::imageLoaded, viewport(), qOverload<>(&QWidget::update));
    connect(this, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) { emit linkActivated(QString::fromUtf8(url.toEncoded())); });
}

void MessageTextBrowser::setMessageHtml(const QString &html, int textWidth)
{
    revealedSpoilers.clear();
    setHovered({});
    messageDocument->setMessageHtml(html, font(), textWidth);
}

QPointF MessageTextBrowser::scrollOffset() const
{
    return QPointF(horizontalScrollBar()->value(), verticalScrollBar()->value());
}

void MessageTextBrowser::setHovered(const MarkdownDecorations::Hovered &now)
{
    if (now == hovered)
        return;
    // qt only puts the cursor back when the hovered link changes
    if (now.spoiler && !hovered.spoiler)
        cursorBeforeSpoiler = viewport()->cursor();
    else if (hovered.spoiler && !now.spoiler)
        viewport()->setCursor(cursorBeforeSpoiler);
    hovered = now;

    QList<QTextEdit::ExtraSelection> mentions;
    if (const auto mention = MarkdownDecorations::hoveredMention(*document(), hovered))
        mentions.append({ mention->cursor, mention->format });
    setExtraSelections(mentions);
    viewport()->update();
}

void MessageTextBrowser::paintEvent(QPaintEvent *event)
{
    {
        QPainter painter(viewport());
        painter.translate(-scrollOffset());
        MarkdownDecorations::paintBehindText(&painter, *document(), revealedSpoilers, hovered);
    }
    QTextBrowser::paintEvent(event);
    QPainter painter(viewport());
    painter.translate(-scrollOffset());
    MarkdownDecorations::paintOverText(&painter, *document(), revealedSpoilers, hovered);
}

void MessageTextBrowser::mousePressEvent(QMouseEvent *event)
{
    const auto spoiler = event->button() == Qt::LeftButton ? MarkdownDecorations::hiddenSpoilerAt(*document(), event->pos() + scrollOffset(), revealedSpoilers) : std::nullopt;
    revealingPress = spoiler.has_value();
    if (!spoiler) {
        QTextBrowser::mousePressEvent(event);
        return;
    }
    revealedSpoilers.insert(*spoiler);
    setHovered({});
    event->accept();
}

void MessageTextBrowser::mouseReleaseEvent(QMouseEvent *event)
{
    // the press revealed a spoiler, so a link under it shouldn't open on the same click
    if (std::exchange(revealingPress, false)) {
        event->accept();
        return;
    }
    QTextBrowser::mouseReleaseEvent(event);
}

void MessageTextBrowser::mouseMoveEvent(QMouseEvent *event)
{
    QTextBrowser::mouseMoveEvent(event);
    const QPointF pos = event->pos() + scrollOffset();
    const auto spoiler = MarkdownDecorations::hiddenSpoilerAt(*document(), pos, revealedSpoilers);
    setHovered({ spoiler, spoiler ? std::nullopt : MarkdownDecorations::linkStartAt(*document(), pos) });
    if (spoiler)
        viewport()->setCursor(Qt::PointingHandCursor);
}

bool MessageTextBrowser::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::Leave)
        setHovered({});
    if (event->type() == QEvent::ToolTip) {
        const auto *help = static_cast<QHelpEvent *>(event);
        const QPointF pos = help->pos() + scrollOffset();
        const QString title = document()->documentLayout()->formatAt(pos).toCharFormat().toolTip();
        const bool hidden = MarkdownDecorations::hiddenSpoilerAt(*document(), pos, revealedSpoilers).has_value();
        QToolTip::showText(help->globalPos(), hidden ? QString() : Core::Markdown::tooltipOf(title), viewport());
        return true;
    }
    return QTextBrowser::viewportEvent(event);
}

QMimeData *MessageTextBrowser::createMimeDataFromSelection() const
{
    auto *copied = new QMimeData;
    copied->setText(ChatLayout::copiedText(textCursor()));
    return copied;
}

void MessageTextBrowser::fitHeightToDocument()
{
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(messageDocument->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this, [this](const QSizeF &size) { setFixedHeight(int(std::ceil(size.height()))); });
}

} // namespace UI
} // namespace Acheron
