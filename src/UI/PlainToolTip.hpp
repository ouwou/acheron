#pragma once

#include <QString>
#include <QTextDocument>

namespace Acheron {
namespace UI {

// qt draws a tooltip that looks like html as html, and an <img> in it opens any file or network path.
// text other people wrote goes through this
[[nodiscard]] inline QString plainToolTip(const QString &text)
{
    return text.isEmpty() ? QString() : Qt::convertFromPlainText(text);
}

} // namespace UI
} // namespace Acheron
