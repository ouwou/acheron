#include "RunningPrograms.hpp"

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#elif defined(Q_OS_LINUX)
#include <QDir>
#include <QFile>
#endif

namespace Acheron {
namespace Core {
namespace RunningPrograms {

bool canBeListed()
{
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    return true;
#else
    return false;
#endif
}

QString normalizedName(const QString &program)
{
    QString name = program.trimmed().toLower();
    name.remove('"');
    name = name.mid(qMax(name.lastIndexOf('/'), name.lastIndexOf('\\')) + 1);
    if (name.endsWith(".exe"))
        name.chop(4);
    return name;
}

QStringList parseList(const QString &commaSeparated)
{
    QStringList names;
    for (const QString &program : commaSeparated.split(',')) {
        const QString name = normalizedName(program);
        if (!name.isEmpty() && !names.contains(name))
            names.append(name);
    }
    return names;
}

bool isAnyRunning(const QStringList &normalizedNames)
{
    if (normalizedNames.isEmpty())
        return false;

#if defined(Q_OS_WIN)
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    bool found = false;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry))
        // without threads it has exited, but it's listed for as long as another program holds on to it
        found = entry.cntThreads > 0 && normalizedNames.contains(normalizedName(QString::fromWCharArray(entry.szExeFile)));
    CloseHandle(snapshot);
    return found;
#elif defined(Q_OS_LINUX)
    static constexpr int MaxNameLength = 15; // linux cuts them off there
    const QStringList processes = QDir("/proc").entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &process : processes) {
        if (!process.at(0).isDigit())
            continue;
        QFile file("/proc/" + process + "/comm");
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString name = normalizedName(QString::fromUtf8(file.readAll()));
        for (const QString &wanted : normalizedNames) {
            if (name == wanted || (name.size() == MaxNameLength && wanted.startsWith(name)))
                return true;
        }
    }
    return false;
#else
    return false;
#endif
}

} // namespace RunningPrograms
} // namespace Core
} // namespace Acheron
