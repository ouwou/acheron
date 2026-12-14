#include "ChannelTopicLine.hpp"

#include <QMouseEvent>
#include <QPainter>

#include <cmath>

#include "Core/Markdown/Parser.hpp"
#include "UI/Chat/ChatLayout.hpp"
#include "UI/Chat/MarkdownDecorations.hpp"
#include "UI/Chat/MessageTextDocument.hpp"

namespace Acheron {
namespace UI {

ChannelTopicLine::ChannelTopicLine(Core::ImageManager *images, QWidget *parent)
    : QWidget(parent), images(images)
{
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setForegroundRole(QPalette::PlaceholderText);
    relativeTimeTimer.setInterval(1000);
    connect(&relativeTimeTimer, &QTimer::timeout, this, &ChannelTopicLine::refreshRelativeTimes);
}

void ChannelTopicLine::refreshRelativeTimes()
{
    const QString current = Core::Markdown::withCurrentRelativeTimes(topicHtml);
    if (current != topicHtml)
        setTopicHtml(current, accountId);
}

void ChannelTopicLine::setTopicHtml(const QString &html, Core::Snowflake forAccount)
{
    topicHtml = html;
    accountId = forAccount;
    if (!Core::Markdown::holdsRelativeTimes(html))
        relativeTimeTimer.stop();
    else if (!relativeTimeTimer.isActive())
        relativeTimeTimer.start();

    delete document;
    document = nullptr;
    if (!html.isEmpty()) {
        document = new MessageTextDocument(images, accountId, this);
        document->setMessageHtml(html, font(), ChatLayout::Unwrapped);
        connect(document, &MessageTextDocument::imageLoaded, this, qOverload<>(&QWidget::update));
    }
    setCursor(document ? Qt::PointingHandCursor : Qt::ArrowCursor);
    updateGeometry();
    update();
}

QSize ChannelTopicLine::sizeHint() const
{
    const int textHeight = fontMetrics().height();
    return QSize(0, document ? qMax(textHeight, int(std::ceil(document->size().height()))) : textHeight);
}

void ChannelTopicLine::paintEvent(QPaintEvent *)
{
    if (!document)
        return;

    QPainter painter(this);
    painter.translate(0, (height() - document->size().height()) / 2.0);
    // the topic opens in its popup, where a spoiler can be revealed
    MarkdownDecorations::paintElidedLine(&painter, *document, width(), palette().color(foregroundRole()));
}

void ChannelTopicLine::mouseReleaseEvent(QMouseEvent *event)
{
    if (document && event->button() == Qt::LeftButton && rect().contains(event->pos()))
        emit clicked();
    QWidget::mouseReleaseEvent(event);
}

} // namespace UI
} // namespace Acheron
