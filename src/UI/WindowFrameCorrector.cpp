#include "WindowFrameCorrector.hpp"

#include <QCoreApplication>
#include <QEvent>
#include <QWindow>
#include <qpa/qplatformwindow_p.h>

#include <qt_windows.h>

namespace Acheron {
namespace UI {

WindowFrameCorrector::WindowFrameCorrector(QObject *parent) : QObject(parent)
{
    QCoreApplication::instance()->installEventFilter(this);
    QCoreApplication::instance()->installNativeEventFilter(this);
}

WindowFrameCorrector::~WindowFrameCorrector()
{
    QCoreApplication::instance()->removeNativeEventFilter(this);
}

bool WindowFrameCorrector::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() != QEvent::Resize || !watched->isWindowType() || correcting)
        return false;
    return correct(static_cast<QWindow *>(watched)); // the right size follows
}

bool WindowFrameCorrector::correct(QWindow *window)
{
    if (!window->isTopLevel() || !window->handle() || window->flags().testFlag(Qt::FramelessWindowHint))
        return false;

    const HWND handle = reinterpret_cast<HWND>(window->winId());
    RECT client;
    if (IsIconic(handle) || !GetClientRect(handle, &client) || IsRectEmpty(&client))
        return false;

    const qreal scale = window->devicePixelRatio();
    const int excess = qRound(window->width() * scale) - client.right;
    if (qAbs(excess) <= scale) // only rounding
        return false;

    auto *native = window->nativeInterface<QNativeInterface::Private::QWindowsWindow>();
    if (!native)
        return false;

    // the sides and the bottom are equally wide, and Qt measures the top itself
    const int side = qRound(excess / 2.0);
    correcting = true;
    corrected.insert(handle);
    native->setCustomMargins(native->customMargins() + QMargins(side, 0, side, side));
    SendMessageW(handle, WM_SIZE, IsZoomed(handle) ? SIZE_MAXIMIZED : SIZE_RESTORED, MAKELPARAM(client.right, client.bottom));
    correcting = false;
    return true;
}

bool WindowFrameCorrector::nativeEventFilter(const QByteArray &, void *message, qintptr *result)
{
    const auto *msg = static_cast<MSG *>(message);
    switch (msg->message) {
    case WM_WINDOWPOSCHANGING:
        // setCustomMargins would resize the window to make room for them
        if (correcting && corrected.contains(msg->hwnd))
            reinterpret_cast<WINDOWPOS *>(msg->lParam)->flags |= SWP_NOSIZE | SWP_NOMOVE;
        return false;
    case WM_NCCALCSIZE:
        // and Qt would add them to the real frame
        if (!msg->wParam || !corrected.contains(msg->hwnd))
            return false;
        *result = DefWindowProcW(msg->hwnd, msg->message, msg->wParam, msg->lParam);
        return true;
    case WM_NCDESTROY:
        corrected.remove(msg->hwnd);
        return false;
    default:
        return false;
    }
}

} // namespace UI
} // namespace Acheron
