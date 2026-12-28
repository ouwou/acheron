#pragma once

#include <QObject>
#include <QStringList>
#include <QTimer>

#include <functional>

namespace Acheron {
namespace Core {

// whether gaming mode is on: by hand, or for as long as one of the chosen programs runs
class GamingMode : public QObject
{
    Q_OBJECT
public:
    using RunningCheck = std::function<bool(const QStringList &programs)>;
    explicit GamingMode(RunningCheck isAnyRunning, QObject *parent = nullptr);

    static constexpr auto AutomaticKey = "gaming_mode/automatic";
    static constexpr auto ProgramsKey = "gaming_mode/programs";
    static constexpr auto DefaultPrograms = "cs2.exe";

    [[nodiscard]] bool isOn() const { return on; }
    // by hand. turned off while the program runs, it stays off until the program is started again
    void setOn(bool wanted);

    // none turns the automatic part off
    void setPrograms(const QStringList &normalizedNames);
    void check();

signals:
    void changed(bool on);

private:
    void apply(bool wanted, bool forProgram);

    static constexpr int CheckIntervalMs = 5 * 1000;

    RunningCheck isAnyRunning;
    QStringList programs;
    QTimer checkTimer;
    bool on = false;
    bool onForProgram = false;
    bool wasRunning = false;
};

} // namespace Core
} // namespace Acheron
