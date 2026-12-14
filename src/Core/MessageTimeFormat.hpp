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
    // each %1 the date and %2 the time
    struct DateTimePatterns
    {
        QString shortDate;
        QString longDate;
        QString fullDate;
    };

    MessageTimeFormat();
    MessageTimeFormat(const QLocale &formatLocale, Proto::TimestampHourCycle hourCycle);

    static MessageTimeFormat forAccount(const Proto::PreloadedUserSettings &settings);

    QString shortTime(const QDateTime &timestamp) const;
    QString headerTime(const QDateTime &timestamp, const QDateTime &now = QDateTime::currentDateTime()) const;
    QString fullDateTime(const QDateTime &timestamp) const;
    // the letter of a <t:...:R>, nothing is f
    QString markdownTimestamp(const QDateTime &timestamp, const QString &style, const QDateTime &now = QDateTime::currentDateTime()) const;
    static QString relativeTime(const QDateTime &timestamp, const QDateTime &now);
    QString widestShortTime() const { return widestTime; }

private:
    QLocale locale;
    QString timeFormat;
    QString timeWithSecondsFormat;
    QString longDateFormat;
    DateTimePatterns patterns;
    QString widestTime;
};

} // namespace Core
} // namespace Acheron
