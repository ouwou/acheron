#include "ServerHeader.hpp"

#include <QPainter>

namespace Acheron {
namespace UI {

ServerHeader::ServerHeader(QWidget *parent) : QAbstractButton(parent)
{
    setAttribute(Qt::WA_Hover);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    QFont bold = font();
    bold.setBold(true);
    setFont(bold);
}

void ServerHeader::setTitle(const QString &title, bool hasMenu)
{
    setText(title);
    setAccessibleName(title);
    setToolTip(title);
    setEnabled(hasMenu);
    setFocusPolicy(hasMenu ? Qt::TabFocus : Qt::NoFocus);
    setCursor(hasMenu ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

QSize ServerHeader::sizeHint() const
{
    return { fontMetrics().horizontalAdvance(text()) + 3 * HorizontalMargin + ArrowSize, fontMetrics().height() + 2 * VerticalMargin };
}

QSize ServerHeader::minimumSizeHint() const
{
    return { 0, sizeHint().height() };
}

void ServerHeader::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    QPainter painter(this);

    if (isEnabled() && (underMouse() || isDown() || hasFocus())) {
        QColor hover = palette().color(QPalette::WindowText);
        hover.setAlpha(isDown() ? 40 : 22);
        painter.fillRect(rect(), hover);
    }

    QRect textRect = rect().adjusted(HorizontalMargin, 0, -HorizontalMargin, 0);
    // disabled only means there's no menu
    const QColor color = palette().color(QPalette::Active, QPalette::WindowText);
    if (isEnabled()) {
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const QPointF tip(textRect.right() - ArrowSize / 2.0, height() / 2.0 + ArrowSize / 4.0);
        const QPointF arrow[] = { tip + QPointF(-ArrowSize / 2.0, -ArrowSize / 2.0), tip, tip + QPointF(ArrowSize / 2.0, -ArrowSize / 2.0) };
        painter.drawPolyline(arrow, 3);
        textRect.adjust(0, 0, -(ArrowSize + HorizontalMargin), 0);
    }
    painter.setPen(color);
    painter.drawText(textRect, Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine, fontMetrics().elidedText(text(), Qt::ElideRight, textRect.width()));
}

} // namespace UI
} // namespace Acheron
