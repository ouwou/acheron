#include "GamingMode.hpp"

namespace Acheron {
namespace Core {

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

void GamingMode::setPrograms(const QStringList &normalizedNames)
{
    programs = normalizedNames;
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
