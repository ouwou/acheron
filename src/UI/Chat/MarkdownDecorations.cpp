#include "MarkdownDecorations.hpp"

#include <QFontMetricsF>
#include <QList>
#include <QRectF>
#include <QPainter>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextLayout>
#include <QTextList>

#include <algorithm>
#include <cmath>
#include <utility>

#include "Core/Markdown/Parser.hpp"
#include "Core/Theme/Manager.hpp"

namespace Acheron {
namespace UI {
namespace MarkdownDecorations {

namespace {

constexpr qreal CornerRadius = 4.0;
constexpr qreal TextBackgroundRadius = 3.0;
constexpr int TextBackground = QTextFormat::UserProperty + 1;
constexpr int MarkerStyle = QTextFormat::UserProperty + 2;

using Core::Markdown::BlockMark::isCode;
using Core::Markdown::BlockMark::isQuoted;
using Core::Markdown::BlockMark::isQuotedInList;
using Core::Markdown::BlockMark::isQuoteLine;

QColor token(Core::Theme::Token token)
{
    return Core::Theme::Manager::instance().color(token);
}

// without the margin a code block has for its box
qreal contentLeft(const QTextBlock &block)
{
    return block.blockFormat().leftMargin() - (isCode(block.userState()) ? CodeBlockPadding : 0);
}

QRectF codeBox(const QTextDocument &doc, const QTextBlock &block)
{
    const QRectF text = doc.documentLayout()->blockBoundingRect(block);
    const qreal left = text.x() + block.blockFormat().leftMargin();
    return QRectF(left - CodeBlockPadding, text.y() - CodeBlockPadding, text.width() + 2 * CodeBlockPadding, text.height() + 2 * CodeBlockPadding);
}

void paintCodeBoxes(QPainter *painter, const QTextDocument &doc)
{
    const QColor background = token(Core::Theme::Token::CodeBg);
    const QColor border = token(Core::Theme::Token::Divider);
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
        if (!isCode(block.userState()))
            continue;
        painter->setPen(QPen(border, 1));
        painter->setBrush(background);
        painter->drawRoundedRect(codeBox(doc, block).adjusted(0.5, 0.5, -0.5, -0.5), CornerRadius, CornerRadius);
    }
}

void paintQuoteBars(QPainter *painter, const QTextDocument &doc)
{
    const QColor bar = token(Core::Theme::Token::QuoteBar);
    painter->setPen(Qt::NoPen);
    painter->setBrush(bar);

    std::optional<QRectF> run;
    const auto finishRun = [&] {
        if (run)
            painter->drawRoundedRect(*run, QuoteBarWidth / 2.0, QuoteBarWidth / 2.0);
        run.reset();
    };

    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
        if (!isQuoted(block.userState())) {
            finishRun();
            continue;
        }
        const QRectF text = doc.documentLayout()->blockBoundingRect(block);
        const QRectF covered = isCode(block.userState()) ? codeBox(doc, block) : text;
        // a list in the quote indents its text further, so the leftmost text says where the quote is
        const qreal left = isQuotedInList(block.userState()) ? contentLeft(block) - QuoteIndent : 0;
        const QRectF piece(text.x() + left, covered.top(), QuoteBarWidth, covered.height());
        if (run)
            run = QRectF(QPointF(std::min(run->left(), piece.left()), run->top()), QSizeF(QuoteBarWidth, piece.bottom() - run->top()));
        else
            run = piece;
    }
    finishRun();
}

// qt lays out lazily, a fresh doc's blocks have no lines yet
void ensureLaidOut(const QTextDocument &doc)
{
    doc.documentLayout()->documentSize();
}

// an item can start with a quote or a code block, qt would put its marker inside of that
bool startsItemWithBlock(const QTextBlock &block)
{
    return block.textList() && (isQuoteLine(block.userState()) || isCode(block.userState()));
}

void paintTakenOverMarkers(QPainter *painter, const QTextDocument &doc)
{
    const QColor color = token(Core::Theme::Token::PrimaryText);
    const QFontMetricsF metrics(doc.defaultFont());
    ensureLaidOut(doc);
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
        const QTextList *list = block.textList();
        if (!list || !list->format().hasProperty(MarkerStyle) || block.layout()->lineCount() == 0)
            continue;
        const QTextLine line = block.layout()->lineAt(0);
        const qreal itemLeft = contentLeft(block) - (isQuotedInList(block.userState()) && startsItemWithBlock(block) ? QuoteIndent : 0);
        const qreal right = doc.documentLayout()->blockBoundingRect(block).x() + itemLeft - metrics.horizontalAdvance(QLatin1Char(' '));
        const qreal baseline = block.layout()->position().y() + line.y() + line.ascent();
        const int style = list->format().intProperty(MarkerStyle);
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        if (style == QTextListFormat::ListDecimal) {
            const QString number = QStringLiteral("%1.").arg(list->format().start() + list->itemNumber(block));
            painter->setFont(doc.defaultFont());
            painter->setPen(color);
            painter->drawText(QPointF(right - metrics.horizontalAdvance(number), baseline), number);
            continue;
        }
#endif
        const qreal size = metrics.lineSpacing() / 3;
        const bool filled = style == QTextListFormat::ListDisc;
        painter->setPen(filled ? QPen(Qt::NoPen) : QPen(color));
        painter->setBrush(filled ? QBrush(color) : QBrush(Qt::NoBrush));
        painter->drawEllipse(QRectF(right - size, baseline - metrics.ascent() + (metrics.height() - size) / 2, size, size));
    }
}

struct LinePiece
{
    QTextLine line;
    QRectF rect;
};

QList<LinePiece> linePieces(const QTextBlock &block, const QTextFragment &fragment)
{
    QList<LinePiece> pieces;
    const QTextLayout *layout = block.layout();
    const int start = fragment.position() - block.position();
    const int end = start + fragment.length();
    for (int i = 0; i < layout->lineCount(); ++i) {
        const QTextLine line = layout->lineAt(i);
        const int from = std::max(start, line.textStart());
        const int to = std::min(end, line.textStart() + line.textLength());
        if (from >= to)
            continue;
        qreal x1 = line.cursorToX(from);
        qreal x2 = line.cursorToX(to);
        // a wrapped line keeps the spaces it broke at past its edge
        if (i < layout->lineCount() - 1) {
            const qreal textEnd = line.x() + line.naturalTextWidth();
            x1 = std::min(x1, textEnd);
            x2 = std::min(x2, textEnd);
            if (x1 >= x2)
                continue;
        }
        pieces.append({ line, QRectF(layout->position().x() + std::min(x1, x2), layout->position().y() + line.y(), std::abs(x2 - x1), line.height()) });
    }
    return pieces;
}

QRectF textBox(const LinePiece &piece, const QFontMetricsF &metrics)
{
    return QRectF(piece.rect.x(), piece.rect.y() + piece.line.ascent() - metrics.ascent(), piece.rect.width(), metrics.height());
}

struct TextLink
{
    bool isMention = false;
    QList<QTextFragment> fragments;

    int start() const { return fragments.first().position(); }
    int end() const { return fragments.last().position() + fragments.last().length(); }
};

// formatting splits a link into fragments
QList<TextLink> linksIn(const QTextBlock &block)
{
    const QRgb mentionBackground = token(Core::Theme::Token::MentionBg).rgb();
    QList<TextLink> links;
    QString previousTarget;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextCharFormat format = it.fragment().charFormat();
        const QString target = format.anchorHref();
        if (!target.isEmpty()) {
            if (target != previousTarget)
                links.append(TextLink{ format.hasProperty(TextBackground) && format.colorProperty(TextBackground).rgb() == mentionBackground, {} });
            links.last().fragments.append(it.fragment());
        }
        previousTarget = target;
    }
    return links;
}

std::optional<TextLink> hoveredLink(const QTextDocument &doc, const Hovered &hovered)
{
    if (!hovered.link)
        return std::nullopt;
    for (const TextLink &link : linksIn(doc.findBlock(*hovered.link)))
        if (link.start() == *hovered.link)
            return link;
    return std::nullopt;
}

void paintTextBackgrounds(QPainter *painter, const QTextDocument &doc, const Hovered &hovered)
{
    const QRgb code = token(Core::Theme::Token::CodeBg).rgb();
    const QPen codeBorder(token(Core::Theme::Token::Divider), 1);
    const std::optional<TextLink> link = hoveredLink(doc, hovered);

    QColor color;
    QString target;
    QRectF run;
    const auto finishRun = [&] {
        if (!run.isNull()) {
            const bool isCode = color.rgb() == code;
            painter->setPen(isCode ? codeBorder : QPen(Qt::NoPen));
            painter->setBrush(color);
            const qreal inset = isCode ? 0.5 : 0;
            painter->drawRoundedRect(run.adjusted(inset - 1, inset, 1 - inset, -inset), TextBackgroundRadius, TextBackgroundRadius);
        }
        run = QRectF();
    };

    ensureLaidOut(doc);
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat format = it.fragment().charFormat();
            if (!format.hasProperty(TextBackground))
                continue;
            QColor background = format.colorProperty(TextBackground);
            if (link && link->isMention && it.fragment().position() >= link->start() && it.fragment().position() < link->end())
                background.setAlpha(255);
            const QFontMetricsF metrics(format.font());
            for (const LinePiece &piece : linePieces(block, it.fragment())) {
                const QRectF rect = textBox(piece, metrics);
                const bool continuesRun = background == color && format.anchorHref() == target && std::abs(run.right() - rect.left()) < 0.5 && run.intersects(rect.adjusted(-1, 0, 1, 0));
                if (!continuesRun)
                    finishRun();
                color = background;
                target = format.anchorHref();
                run = continuesRun ? run.united(rect) : rect;
            }
        }
        finishRun();
    }
}

void paintLinkUnderline(QPainter *painter, const QTextDocument &doc, const TextLink &link)
{
    const QTextBlock block = doc.findBlock(link.start());
    for (const QTextFragment &fragment : link.fragments) {
        const QTextCharFormat format = fragment.charFormat();
        const QFontMetricsF metrics(format.font());
        painter->setPen(QPen(format.foreground().color(), metrics.lineWidth()));
        for (const LinePiece &piece : linePieces(block, fragment)) {
            const qreal y = std::floor(piece.rect.y() + piece.line.ascent() + metrics.underlinePos()) + 0.5;
            painter->drawLine(QPointF(piece.rect.left(), y), QPointF(piece.rect.right(), y));
        }
    }
}

struct Spoiler
{
    int index = -1;
    QList<QRectF> rects;
    qreal lastLineTop = -1;
};

QList<Spoiler> spoilers(const QTextDocument &doc)
{
    ensureLaidOut(doc);
    QList<Spoiler> found;
    const auto spoilerFor = [&found](int index) -> Spoiler & {
        for (Spoiler &spoiler : found)
            if (spoiler.index == index)
                return spoiler;
        found.append(Spoiler{ index, {} });
        return found.last();
    };

    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
        const QTextLayout *layout = block.layout();
        if (!layout || layout->lineCount() == 0)
            continue;

        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            const std::optional<int> index = Core::Markdown::spoilerIndexOf(fragment.charFormat().toolTip());
            if (!index)
                continue;

            Spoiler &spoiler = spoilerFor(*index);
            // a code block is all spoiler or none of it, so hide its whole box
            if (isCode(block.userState())) {
                spoiler.rects.append(codeBox(doc, block));
                break;
            }

            const QFontMetricsF metrics(fragment.charFormat().font());
            const bool isEmoji = fragment.charFormat().isImageFormat();
            for (const LinePiece &piece : linePieces(block, fragment)) {
                // an emoji sticks out past the text, so it gets the whole line
                const QRectF cover = isEmoji ? piece.rect : textBox(piece, metrics);
                // formatting splits a spoiler into fragments, one box per line reads as one spoiler
                if (!spoiler.rects.isEmpty() && qFuzzyCompare(spoiler.lastLineTop, piece.rect.top()))
                    spoiler.rects.last() = spoiler.rects.last().united(cover);
                else
                    spoiler.rects.append(cover);
                spoiler.lastLineTop = piece.rect.top();
            }
        }
    }
    return found;
}

} // namespace

static void takeOverMarkers(QTextDocument &doc)
{
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
        if (!startsItemWithBlock(block) || block.textList()->format().hasProperty(MarkerStyle))
            continue;
        QTextListFormat format = block.textList()->format();
        if (format.style() == QTextListFormat::ListStyleUndefined)
            continue;
        format.setProperty(MarkerStyle, int(format.style()));
        format.setStyle(QTextListFormat::ListStyleUndefined);
        block.textList()->setFormat(format);
    }
}

static void takeOverTextBackgrounds(QTextDocument &doc)
{
    struct Run
    {
        int start;
        int end;
        QTextCharFormat format;
    };
    QList<Run> runs;
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            QTextCharFormat format = fragment.charFormat();
            if (format.background().style() == Qt::NoBrush)
                continue;
            format.setProperty(TextBackground, format.background().color());
            format.clearBackground();
            runs.append({ fragment.position(), fragment.position() + fragment.length(), format });
        }
    }

    QTextCursor cursor(&doc);
    cursor.beginEditBlock();
    for (const Run &run : std::as_const(runs)) {
        cursor.setPosition(run.start);
        cursor.setPosition(run.end, QTextCursor::KeepAnchor);
        cursor.setCharFormat(run.format);
    }
    cursor.endEditBlock();
}

void takeOverDrawing(QTextDocument &doc)
{
    takeOverMarkers(doc);
    takeOverTextBackgrounds(doc);
}

std::optional<int> hiddenSpoilerAt(const QTextDocument &doc, const QPointF &pos, const QSet<int> &revealed)
{
    for (const Spoiler &spoiler : spoilers(doc)) {
        if (revealed.contains(spoiler.index))
            continue;
        for (const QRectF &rect : spoiler.rects)
            if (rect.contains(pos))
                return spoiler.index;
    }
    return std::nullopt;
}

std::optional<int> linkStartAt(const QTextDocument &doc, const QPointF &pos)
{
    ensureLaidOut(doc);
    for (QTextBlock block = doc.begin(); block.isValid(); block = block.next())
        for (const TextLink &link : linksIn(block))
            for (const QTextFragment &fragment : link.fragments)
                for (const LinePiece &piece : linePieces(block, fragment))
                    if (piece.rect.contains(pos))
                        return link.start();
    return std::nullopt;
}

QString tooltipAt(const QTextDocument &doc, const QPointF &pos, const QSet<int> &revealedSpoilers)
{
    if (hiddenSpoilerAt(doc, pos, revealedSpoilers))
        return {};
    return Core::Markdown::tooltipOf(doc.documentLayout()->formatAt(pos).toCharFormat().toolTip());
}

static std::optional<QTextLine> firstLine(const QTextDocument &doc)
{
    ensureLaidOut(doc);
    const QTextLayout *layout = doc.firstBlock().layout();
    return layout && layout->lineCount() > 0 ? std::optional(layout->lineAt(0)) : std::nullopt;
}

qreal firstBaseline(const QTextDocument &doc)
{
    const std::optional<QTextLine> line = firstLine(doc);
    return line ? doc.documentLayout()->blockBoundingRect(doc.firstBlock()).top() + line->y() + line->ascent() : 0;
}

QColor mixed(const QColor &from, const QColor &to, qreal amount)
{
    return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * amount, from.greenF() + (to.greenF() - from.greenF()) * amount, from.blueF() + (to.blueF() - from.blueF()) * amount);
}

std::optional<QAbstractTextDocumentLayout::Selection> hoveredMention(const QTextDocument &doc, const Hovered &hovered)
{
    const std::optional<TextLink> link = hoveredLink(doc, hovered);
    if (!link || !link->isMention)
        return std::nullopt;
    QAbstractTextDocumentLayout::Selection selection;
    selection.cursor = QTextCursor(doc.findBlock(link->start()));
    selection.cursor.setPosition(link->start());
    selection.cursor.setPosition(link->end(), QTextCursor::KeepAnchor);
    selection.format.setForeground(Qt::white);
    return selection;
}

void paintBehindText(QPainter *painter, const QTextDocument &doc, const QSet<int> &revealedSpoilers, const Hovered &hovered)
{
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    paintCodeBoxes(painter, doc);
    paintQuoteBars(painter, doc);
    paintTakenOverMarkers(painter, doc);
    paintTextBackgrounds(painter, doc, hovered);

    QColor revealed = token(Core::Theme::Token::PrimaryText);
    revealed.setAlpha(26);
    painter->setPen(Qt::NoPen);
    painter->setBrush(revealed);
    for (const Spoiler &spoiler : spoilers(doc))
        if (revealedSpoilers.contains(spoiler.index))
            for (const QRectF &rect : spoiler.rects)
                painter->drawRoundedRect(rect.adjusted(-1, 0, 1, 0), CornerRadius, CornerRadius);
    painter->restore();
}

void paintOverText(QPainter *painter, const QTextDocument &doc, const QSet<int> &revealedSpoilers, const Hovered &hovered)
{
    const QColor hidden = token(Core::Theme::Token::SpoilerBg);
    const QColor hiddenHovered = mixed(hidden, token(Core::Theme::Token::PrimaryText), 0.05);

    painter->save();
    if (const auto link = hoveredLink(doc, hovered); link && !link->isMention)
        paintLinkUnderline(painter, doc, *link);
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    for (const Spoiler &spoiler : spoilers(doc)) {
        if (revealedSpoilers.contains(spoiler.index))
            continue;
        painter->setBrush(spoiler.index == hovered.spoiler ? hiddenHovered : hidden);
        // an underline can be just below its line
        for (const QRectF &rect : spoiler.rects)
            painter->drawRoundedRect(rect.adjusted(-1, 0, 1, 1), CornerRadius, CornerRadius);
    }
    painter->restore();
}

void paintElidedLine(QPainter *painter, const QTextDocument &doc, qreal width, const QColor &textColor)
{
    const QString ellipsis = QStringLiteral("…");
    const std::optional<QTextLine> line = firstLine(doc);
    const bool overflows = line && line->naturalTextWidth() > width;
    qreal visibleWidth = width;
    if (overflows) {
        const int firstHiddenCharacter = line->xToCursor(width - QFontMetricsF(doc.defaultFont()).horizontalAdvance(ellipsis), QTextLine::CursorOnCharacter);
        visibleWidth = line->cursorToX(firstHiddenCharacter);
    }

    painter->save();
    // a spoiler or code at the start reaches a little past the text
    constexpr qreal BoxOverhang = 2;
    painter->setClipRect(QRectF(-BoxOverhang, 0, visibleWidth + BoxOverhang, doc.size().height()), Qt::IntersectClip);
    painter->setRenderHint(QPainter::Antialiasing, true);
    paintTextBackgrounds(painter, doc, {});
    QAbstractTextDocumentLayout::PaintContext context;
    context.palette.setColor(QPalette::Text, textColor);
    doc.documentLayout()->draw(painter, context);
    paintOverText(painter, doc, {});
    painter->restore();

    if (overflows) {
        painter->save();
        painter->setFont(doc.defaultFont());
        painter->setPen(textColor);
        painter->drawText(QPointF(visibleWidth, firstBaseline(doc)), ellipsis);
        painter->restore();
    }
}

} // namespace MarkdownDecorations
} // namespace UI
} // namespace Acheron
