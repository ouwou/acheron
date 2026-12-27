#pragma once

#include "TalkKey.hpp"

#include <QObject>

namespace Acheron {
namespace UI {

// the push-to-talk key or mouse button while one of Acheron's own windows has focus. A shortcut only tells when a
// key goes down, and this also has to know when it's let go.
class WindowTalkKey : public QObject
{
    Q_OBJECT
public:
    explicit WindowTalkKey(QObject *parent = nullptr);

    void setKey(const TalkKey &key); // empty stops watching

    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void heldChanged(bool held);

private:
    void setHeld(bool nowHeld);

    TalkKey talkKey;
    int key = 0;
    Qt::KeyboardModifiers modifiers;
    bool held = false;
    quint32 heldScanCode = 0;
};

} // namespace UI
} // namespace Acheron
