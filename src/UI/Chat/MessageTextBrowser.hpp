#pragma once

#include <QCursor>
#include <QSet>
#include <QTextBrowser>

#include <optional>

#include "MarkdownDecorations.hpp"
#include "Core/Snowflake.hpp"

namespace Acheron {
namespace Core {
class ImageManager;
}
namespace UI {

class MessageTextDocument;

class MessageTextBrowser : public QTextBrowser
{
    Q_OBJECT
public:
    MessageTextBrowser(Core::ImageManager *images, Core::Snowflake accountId, QWidget *parent = nullptr);

    void setMessageHtml(const QString &html, int textWidth);
    void fitHeightToDocument();

signals:
    void linkActivated(const QString &url);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    QMimeData *createMimeDataFromSelection() const override;

private:
    [[nodiscard]] QPointF scrollOffset() const;
    void setHovered(const MarkdownDecorations::Hovered &now);

    MessageTextDocument *messageDocument;
    QSet<int> revealedSpoilers;
    MarkdownDecorations::Hovered hovered;
    QCursor cursorBeforeSpoiler;
    bool revealingPress = false;
};

} // namespace UI
} // namespace Acheron
