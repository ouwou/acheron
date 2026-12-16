#include "BasePopup.hpp"

#include <QVBoxLayout>
#include <QGraphicsDropShadowEffect>
#include <QPainter>
#include <QMouseEvent>
#include <QEvent>

#include "UI/WindowPlacement.hpp"

namespace Acheron {
namespace UI {

BasePopup::BasePopup(QWidget *parent) : QDialog(parent, Qt::FramelessWindowHint | Qt::Dialog)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setModal(true);

    auto *overlayLayout = new QVBoxLayout(this);
    overlayLayout->setAlignment(Qt::AlignCenter);
    overlayLayout->setContentsMargins(20, 20, 20, 20);

    // an effect on the container itself leaves stale pixel rows in its content when it scrolls at 125%/150%/175%
    shadowCaster = new QWidget(this);
    shadowCaster->setAutoFillBackground(true);
    auto *shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(25);
    shadow->setXOffset(0);
    shadow->setYOffset(8);
    shadow->setColor(QColor(0, 0, 0, 100));
    shadowCaster->setGraphicsEffect(shadow);

    container = new QFrame(this);
    container->setObjectName("ContentFrame");
    container->setAutoFillBackground(true);
    container->setFrameShape(QFrame::StyledPanel);
    container->setFrameShadow(QFrame::Raised);

    container->setMinimumWidth(300);
    container->setMaximumWidth(600);
    container->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    container->installEventFilter(this);

    overlayLayout->addWidget(container);
}

void BasePopup::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor(0, 0, 0, 110));
}

void BasePopup::mousePressEvent(QMouseEvent *event)
{
    if (!container->geometry().contains(event->pos())) {
        reject();
    } else {
        QDialog::mousePressEvent(event);
    }
}

void BasePopup::showEvent(QShowEvent *event)
{
    if (parentWidget() && parentWidget()->window()) {
        QWidget *topLevel = parentWidget()->window();
        WindowPlacement::cover(this, topLevel);
        topLevel->installEventFilter(this);
    }
    QDialog::showEvent(event);
}

bool BasePopup::eventFilter(QObject *obj, QEvent *event)
{
    if (obj == container && (event->type() == QEvent::Resize || event->type() == QEvent::Move))
        shadowCaster->setGeometry(container->geometry());
    if (parentWidget() && obj == parentWidget()->window()) {
        if (event->type() == QEvent::Resize || event->type() == QEvent::Move) {
            WindowPlacement::cover(this, parentWidget()->window());
        }
    }
    return QDialog::eventFilter(obj, event);
}

} // namespace UI
} // namespace Acheron
