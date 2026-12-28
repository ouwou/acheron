#include "GamingMode.hpp"

#include <QSettings>

#include "RunningPrograms.hpp"

namespace Acheron {
namespace Core {

static constexpr auto PROGRAMS_KEY = "gaming_mode/programs";

QStringList GamingMode::savedPrograms()
{
    return QSettings().value(PROGRAMS_KEY, QStringList{ "cs2.exe" }).toStringList();
}

void GamingMode::savePrograms(const QStringList &programs)
{
    QSettings().setValue(PROGRAMS_KEY, programs);
}

GamingMode::GamingMode(RunningCheck isAnyRunning, QObject *parent) : QObject(parent), isAnyRunning(std::move(isAnyRunning))
{
    checkTimer.setTimerType(Qt::VeryCoarseTimer);
    checkTimer.setInterval(CheckIntervalMs);
    connect(&checkTimer, &QTimer::timeout, this, &GamingMode::check);
}

void GamingMode::setOn(bool wanted)
{
    apply(wanted, false);
}

void GamingMode::setPrograms(const QStringList &names)
{
    programs.clear();
    for (const QString &name : names)
        programs.append(RunningPrograms::normalizedName(name));
    if (programs.isEmpty())
        checkTimer.stop();
    else
        checkTimer.start();
}

void GamingMode::check()
{
    const bool running = !programs.isEmpty() && isAnyRunning(programs);
    if (running == wasRunning)
        return;
    wasRunning = running;

    if (running && !on)
        apply(true, true);
    else if (!running && onForProgram)
        apply(false, false);
}

void GamingMode::apply(bool wanted, bool forProgram)
{
    onForProgram = wanted && forProgram;
    if (on == wanted)
        return;
    on = wanted;
    emit changed(on);
}

} // namespace Core
} // namespace Acheron
