#include "OpenPrograms.hpp"

#include <QHash>
#include <QSet>

#include <algorithm>

#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>

#include <QImage>
#include <QPixmap>
#elif defined(Q_OS_LINUX)
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <unistd.h>
#endif

namespace Acheron {
namespace UI {

#if defined(Q_OS_WIN)
namespace {

struct Found
{
    QHash<DWORD, QString> programOf;
    QSet<QString> seen;
    QList<OpenProgram> programs;
};

bool isPartOfWindows(const QString &program)
{
    static const QSet<QString> names = { "explorer.exe", "applicationframehost.exe", "textinputhost.exe", "systemsettings.exe", "shellexperiencehost.exe", "searchhost.exe", "startmenuexperiencehost.exe" };
    return names.contains(program.toLower());
}

QIcon iconOf(HWND window)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    static constexpr UINT TIMEOUT_MS = 50; // it may be hung
    DWORD_PTR icon = 0;
    SendMessageTimeoutW(window, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, TIMEOUT_MS, &icon);
    if (!icon)
        icon = GetClassLongPtrW(window, GCLP_HICONSM);
    if (!icon)
        icon = GetClassLongPtrW(window, GCLP_HICON);
    if (icon)
        return QPixmap::fromImage(QImage::fromHICON(reinterpret_cast<HICON>(icon)));
#else
    Q_UNUSED(window);
#endif
    return {};
}

BOOL CALLBACK addWindow(HWND window, LPARAM param)
{
    auto *found = reinterpret_cast<Found *>(param);
    if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
        return TRUE;

    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    const QString program = found->programOf.value(process);
    if (program.isEmpty() || process == GetCurrentProcessId() || isPartOfWindows(program) || found->seen.contains(program.toLower()))
        return TRUE;

    wchar_t title[256];
    const int length = GetWindowTextW(window, title, 256);
    if (length <= 0)
        return TRUE;
    found->seen.insert(program.toLower());
    found->programs.append({ QString::fromWCharArray(title, length), program, iconOf(window) });
    return TRUE;
}

} // namespace
#endif

QList<OpenProgram> openPrograms()
{
    QList<OpenProgram> programs;
#if defined(Q_OS_WIN)
    Found found;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return programs;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
        found.programOf.insert(entry.th32ProcessID, QString::fromWCharArray(entry.szExeFile));
    CloseHandle(snapshot);
    EnumWindows(addWindow, reinterpret_cast<LPARAM>(&found));
    programs = found.programs;
#elif defined(Q_OS_LINUX)
    QSet<QString> seen;
    const QFileInfoList processes = QDir("/proc").entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &process : processes) {
        if (!process.fileName().at(0).isDigit() || process.ownerId() != getuid() || process.fileName().toLongLong() == getpid())
            continue;
        QFile file(process.filePath() + "/comm");
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString program = QString::fromUtf8(file.readAll()).trimmed();
        if (program.isEmpty() || seen.contains(program))
            continue;
        seen.insert(program);
        programs.append({ {}, program, {} });
    }
#endif
    std::sort(programs.begin(), programs.end(), [](const OpenProgram &a, const OpenProgram &b) {
        return (a.title + a.program).compare(b.title + b.program, Qt::CaseInsensitive) < 0;
    });
    return programs;
}

} // namespace UI
} // namespace Acheron
