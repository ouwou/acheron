#pragma once

#include <QDateTime>
#include <QLocale>
#include <QString>

#include "Proto/UserSettings.hpp"

namespace Acheron {
namespace Core {

class MessageTimeFormat
{
public:
    MessageTimeFormat();
    MessageTimeFormat(const QLocale &formatLocale, Proto::TimestampHourCycle hourCycle);

    static MessageTimeFormat forAccount(const Proto::PreloadedUserSettings &settings);

    QString shortTime(const QDateTime &timestamp) const;
    QString headerTime(const QDateTime &timestamp, const QDateTime &now = QDateTime::currentDateTime()) const;
    QString fullDateTime(const QDateTime &timestamp) const;
    QString widestShortTime() const { return widestTime; }

private:
    QLocale locale;
    QString timeFormat;
    QString widestTime;
};

} // namespace Core
} // namespace Acheron
