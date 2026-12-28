#pragma once

#include <QStringList>

namespace Acheron {
namespace Core {
namespace RunningPrograms {

[[nodiscard]] bool canBeListed();

// "C:\Games\CS2.exe" and "cs2" are the same program
[[nodiscard]] QString normalizedName(const QString &program);
[[nodiscard]] QStringList parseList(const QString &commaSeparated);

// by the names the system lists, the programs themselves aren't opened: anti-cheats don't like that
[[nodiscard]] bool isAnyRunning(const QStringList &normalizedNames);

} // namespace RunningPrograms
} // namespace Core
} // namespace Acheron
