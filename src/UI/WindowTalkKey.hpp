#pragma once

#include <QKeySequence>
#include <QObject>

namespace Acheron {
namespace UI {

// the push-to-talk key while one of Acheron's own windows has focus. A shortcut only tells when a
// key goes down, and this also has to know when it's let go.
class WindowTalkKey : public QObject
{
    Q_OBJECT
public:
    explicit WindowTalkKey(QObject *parent = nullptr);

    void setKey(const QKeySequence &sequence); // empty stops watching

    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void heldChanged(bool held);

private:
    void setHeld(bool nowHeld);

    QKeySequence sequence;
    int key = 0;
    Qt::KeyboardModifiers modifiers;
    bool held = false;
    quint32 heldScanCode = 0;
};

} // namespace UI
} // namespace Acheron
