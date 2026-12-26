#pragma once

#include <QAbstractNativeEventFilter>
#include <QObject>
#include <QSet>

class QWindow;

namespace Acheron {
namespace UI {

// Windows: with one monitor, Qt 6 works out a window's frame at the scale the monitor had when the
// program started. After a change of scale the window's size is then off by a few pixels, which leaves
// a strip along the right edge that's never painted, or cuts the content off there. When a window's
// size doesn't match what Windows says, this corrects the frame Qt goes by. The real one stays as is.
class WindowFrameCorrector : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
public:
    explicit WindowFrameCorrector(QObject *parent = nullptr);
    ~WindowFrameCorrector() override;

    bool eventFilter(QObject *watched, QEvent *event) override;
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;

private:
    [[nodiscard]] bool correct(QWindow *window);

    QSet<void *> corrected; // HWNDs
    bool correcting = false;
};

} // namespace UI
} // namespace Acheron
