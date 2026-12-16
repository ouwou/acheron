#include "WindowPlacement.hpp"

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
    window->move(anchorWindow->geometry().center() - window->rect().center());
}

} // namespace WindowPlacement
} // namespace UI
} // namespace Acheron
