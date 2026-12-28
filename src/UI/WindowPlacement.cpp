#include "WindowPlacement.hpp"

#include <QLayout>
#include <QScreen>
#include <QWidget>
#include <QWindow>

namespace Acheron {
namespace UI {
namespace WindowPlacement {

// qt only does this for dialogs (QTBUG-52735), a window still on another screen scales its geometry by that screen's factor
static void adoptScreen(QWidget *window, const QWidget *anchorWindow)
{
    if (QWindow *handle = window->windowHandle())
        handle->setScreen(anchorWindow->screen());
}

void cover(QWidget *window, const QWidget *anchorWindow)
{
    adoptScreen(window, anchorWindow);
    window->setGeometry(anchorWindow->geometry());
}

void centerOver(QWidget *window, const QWidget *anchorWindow)
{
    adoptScreen(window, anchorWindow);
    // a window that's too small for its contents would only grow once it's shown, and end up too low
    window->ensurePolished();
    if (window->layout())
        window->layout()->activate();

    // its own frame isn't known until it's shown, but it will be like the other window's
    QRect placed(QPoint(), window->size() + anchorWindow->frameSize() - anchorWindow->size());
    placed.moveCenter(anchorWindow->frameGeometry().center());
    // the top left last, that's where the title bar is
    const QRect available = anchorWindow->screen()->availableGeometry();
    placed.moveRight(qMin(placed.right(), available.right()));
    placed.moveBottom(qMin(placed.bottom(), available.bottom()));
    placed.moveLeft(qMax(placed.left(), available.left()));
    placed.moveTop(qMax(placed.top(), available.top()));
    window->move(placed.topLeft());
}

} // namespace WindowPlacement
} // namespace UI
} // namespace Acheron
