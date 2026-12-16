#pragma once

#include <QAbstractTextDocumentLayout>
#include <QColor>
#include <QPointF>
#include <QSet>

#include <optional>

class QColor;
class QPainter;
class QTextDocument;

namespace Acheron {
namespace UI {
namespace MarkdownDecorations {

// the room the stylesheet leaves around a code block for its box
inline constexpr int CodeBlockPadding = 7;
inline constexpr int CodeBlockGapAbove = 6;
inline constexpr int CodeBlockGapBelow = 2;
inline constexpr int QuoteBarWidth = 4;
inline constexpr int QuoteIndent = 16;

// moves what qt would draw differently from the official client to paintBehindText, for a document that just got its html
void takeOverDrawing(QTextDocument &doc);

struct Hovered
{
    std::optional<int> spoiler;
    // where the link's text starts in the document, mentions are links too
    std::optional<int> link;

    bool operator==(const Hovered &) const = default;
};

[[nodiscard]] std::optional<int> hiddenSpoilerAt(const QTextDocument &doc, const QPointF &pos, const QSet<int> &revealed);
[[nodiscard]] std::optional<int> linkStartAt(const QTextDocument &doc, const QPointF &pos);
[[nodiscard]] QString tooltipAt(const QTextDocument &doc, const QPointF &pos, const QSet<int> &revealedSpoilers);
[[nodiscard]] qreal firstBaseline(const QTextDocument &doc);
[[nodiscard]] QColor mixed(const QColor &from, const QColor &to, qreal amount);

// the painter in document coordinates, behind before the layout draws and over after
void paintBehindText(QPainter *painter, const QTextDocument &doc, const QSet<int> &revealedSpoilers, const Hovered &hovered = {});
void paintOverText(QPainter *painter, const QTextDocument &doc, const QSet<int> &revealedSpoilers, const Hovered &hovered = {});
// the text color of a hovered mention, for the layout to draw
[[nodiscard]] std::optional<QAbstractTextDocumentLayout::Selection> hoveredMention(const QTextDocument &doc, const Hovered &hovered);

// an unwrapped document cut off with an ellipsis, spoilers kept hidden
void paintElidedLine(QPainter *painter, const QTextDocument &doc, qreal width, const QColor &textColor);

} // namespace MarkdownDecorations
} // namespace UI
} // namespace Acheron
