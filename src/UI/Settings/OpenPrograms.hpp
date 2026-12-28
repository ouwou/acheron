#pragma once

#include <QIcon>
#include <QList>
#include <QString>

namespace Acheron {
namespace UI {

struct OpenProgram
{
    QString title; // of its window, or empty
    QString program; // "cs2.exe"
    QIcon icon;
};

// the ones with a window where the system can tell, sorted by what's shown
[[nodiscard]] QList<OpenProgram> openPrograms();

} // namespace UI
} // namespace Acheron
