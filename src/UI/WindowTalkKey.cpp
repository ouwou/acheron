#include "WindowTalkKey.hpp"

#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>

namespace Acheron {
namespace UI {

WindowTalkKey::WindowTalkKey(QObject *parent) : QObject(parent)
{
    // the release goes to whichever program has focus by then
    connect(qGuiApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive)
            setHeld(false);
    });
}

void WindowTalkKey::setKey(const TalkKey &wanted)
{
    if (wanted == talkKey)
        return;
    setHeld(false);
    if (talkKey.isEmpty())
        qGuiApp->installEventFilter(this);
    talkKey = wanted;
    key = 0;
    modifiers = {};
    if (talkKey.isEmpty()) {
        qGuiApp->removeEventFilter(this);
        return;
    }
    const QKeySequence &sequence = talkKey.key;
    if (sequence.isEmpty())
        return; // a mouse button
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    key = sequence[0].key();
    modifiers = sequence[0].keyboardModifiers();
#else
    key = sequence[0] & ~int(Qt::KeyboardModifierMask);
    modifiers = Qt::KeyboardModifiers(sequence[0] & int(Qt::KeyboardModifierMask));
#endif
}

bool WindowTalkKey::eventFilter(QObject *watched, QEvent *event)
{
    if (talkKey.button != Qt::NoButton) {
        const bool pressed = event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick;
        if ((pressed || event->type() == QEvent::MouseButtonRelease) && static_cast<QMouseEvent *>(event)->button() == talkKey.button)
            setHeld(pressed);
    } else if (event->type() == QEvent::KeyPress) {
        const auto *press = static_cast<QKeyEvent *>(event);
        // more modifiers than asked for are fine: shift may be held for something else
        if (!held && !press->isAutoRepeat() && press->key() == key && (press->modifiers() & modifiers) == modifiers) {
            heldScanCode = press->nativeScanCode();
            setHeld(true);
        }
    } else if (event->type() == QEvent::KeyRelease) {
        const auto *release = static_cast<QKeyEvent *>(event);
        // by scan code: with shift let go first, the same key is released under another name
        const bool sameKey = heldScanCode ? release->nativeScanCode() == heldScanCode : release->key() == key;
        if (held && !release->isAutoRepeat() && sameKey)
            setHeld(false);
    }
    return QObject::eventFilter(watched, event);
}

void WindowTalkKey::setHeld(bool nowHeld)
{
    if (nowHeld == held)
        return;
    held = nowHeld;
    emit heldChanged(held);
}

} // namespace UI
} // namespace Acheron
