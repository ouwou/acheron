#pragma once

#include <QKeySequence>
#include <QString>

namespace Acheron {
namespace UI {

// what's held for push-to-talk: a key, or one of the mouse buttons that can be spared
struct TalkKey
{
    QKeySequence key;
    Qt::MouseButton button = Qt::NoButton;

    static TalkKey fromString(const QString &stored);
    static TalkKey fromButton(Qt::MouseButton button); // empty for left, right and the like
    [[nodiscard]] QString toString() const;
    [[nodiscard]] QString buttonName() const;

    [[nodiscard]] bool isEmpty() const { return key.isEmpty() && button == Qt::NoButton; }
    bool operator==(const TalkKey &other) const { return key == other.key && button == other.button; }
    bool operator!=(const TalkKey &other) const { return !(*this == other); }
};

} // namespace UI
} // namespace Acheron
