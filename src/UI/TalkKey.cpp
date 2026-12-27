#include "TalkKey.hpp"

#include <QCoreApplication>

namespace Acheron {
namespace UI {

namespace {

struct ButtonInfo
{
    Qt::MouseButton button;
    const char *stored;
    const char *name;
};

// numbered the way games number them
constexpr ButtonInfo BUTTONS[] = {
    { Qt::MiddleButton, "Mouse3", QT_TRANSLATE_NOOP("Acheron::UI::TalkKey", "Middle mouse button") },
    { Qt::BackButton, "Mouse4", QT_TRANSLATE_NOOP("Acheron::UI::TalkKey", "Mouse 4") },
    { Qt::ForwardButton, "Mouse5", QT_TRANSLATE_NOOP("Acheron::UI::TalkKey", "Mouse 5") },
};

} // namespace

TalkKey TalkKey::fromString(const QString &stored)
{
    for (const ButtonInfo &info : BUTTONS) {
        if (stored == QLatin1String(info.stored))
            return { {}, info.button };
    }
    return { QKeySequence::fromString(stored, QKeySequence::PortableText), Qt::NoButton };
}

TalkKey TalkKey::fromButton(Qt::MouseButton button)
{
    for (const ButtonInfo &info : BUTTONS) {
        if (info.button == button)
            return { {}, button };
    }
    return {};
}

QString TalkKey::toString() const
{
    for (const ButtonInfo &info : BUTTONS) {
        if (info.button == button)
            return QLatin1String(info.stored);
    }
    return key.toString(QKeySequence::PortableText);
}

QString TalkKey::buttonName() const
{
    for (const ButtonInfo &info : BUTTONS) {
        if (info.button == button)
            return QCoreApplication::translate("Acheron::UI::TalkKey", info.name);
    }
    return {};
}

} // namespace UI
} // namespace Acheron
