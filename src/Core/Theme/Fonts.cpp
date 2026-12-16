#include "Fonts.hpp"

#include <QApplication>
#include <QFontDatabase>

namespace Acheron {
namespace Core {
namespace Theme {

static QFont defaultCodeFont()
{
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
#ifdef Q_OS_WIN
    // qt says Courier New, the official client shows Consolas
    font.setFamily(QStringLiteral("Consolas"));
#endif
    return font;
}

const std::vector<FontDescriptor> &fontRegistry()
{
    static const std::vector<FontDescriptor> reg = {
        { FontRole::Ui, "font.ui", "Interface", QApplication::font() },
        { FontRole::Message, "font.message", "Messages", QApplication::font() },
        { FontRole::Code, "font.code", "Code", defaultCodeFont() },
    };
    return reg;
}

const FontDescriptor *findFontById(const QString &id)
{
    for (const FontDescriptor &d : fontRegistry()) {
        if (id == QLatin1String(d.id))
            return &d;
    }
    return nullptr;
}

const FontDescriptor &fontDescriptor(FontRole role)
{
    for (const FontDescriptor &d : fontRegistry()) {
        if (d.role == role)
            return d;
    }
    return fontRegistry().front(); // just in case
}

} // namespace Theme
} // namespace Core
} // namespace Acheron
