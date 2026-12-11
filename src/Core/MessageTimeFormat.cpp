#include "MessageTimeFormat.hpp"

#include <QCoreApplication>

namespace Acheron {
namespace Core {

namespace {

bool isHour(QChar c)
{
    return c == QLatin1Char('h') || c == QLatin1Char('H');
}

bool isMeridiem(QChar c)
{
    return c == QLatin1Char('a') || c == QLatin1Char('A');
}

bool hasMeridiem(const QString &format)
{
    bool quoted = false;
    for (QChar c : format) {
        if (c == QLatin1Char('\''))
            quoted = !quoted;
        else if (!quoted && isMeridiem(c))
            return true;
    }
    return false;
}

// what Intl's hourCycle option does to the locale's own short time
QString withHourCycle(const QString &format, Proto::TimestampHourCycle cycle)
{
    const bool twelveHour = cycle == Proto::TimestampHourCycle::H12;
    if (cycle == Proto::TimestampHourCycle::Auto || hasMeridiem(format) == twelveHour)
        return format;

    QString rewritten;
    bool quoted = false;
    for (QString::size_type i = 0; i < format.size(); ++i) {
        const QChar c = format[i];
        if (c == QLatin1Char('\''))
            quoted = !quoted;
        if (quoted || c == QLatin1Char('\'')) {
            rewritten += c;
        } else if (isHour(c)) {
            while (i + 1 < format.size() && isHour(format[i + 1]))
                ++i;
            rewritten += QLatin1String(twelveHour ? "h" : "HH");
        } else if (isMeridiem(c)) {
            if (i + 1 < format.size() && format[i + 1].toLower() == QLatin1Char('p'))
                ++i;
        } else {
            rewritten += c;
        }
    }
    return twelveHour ? rewritten + QLatin1String(" AP") : rewritten.trimmed();
}

} // namespace

MessageTimeFormat::MessageTimeFormat()
    : MessageTimeFormat(QLocale::system(), Proto::TimestampHourCycle::Auto)
{
}

MessageTimeFormat::MessageTimeFormat(const QLocale &formatLocale, Proto::TimestampHourCycle hourCycle)
    : locale(formatLocale)
    , timeFormat(withHourCycle(formatLocale.timeFormat(QLocale::ShortFormat), hourCycle))
    , widestTime(formatLocale.toString(QTime(23, 59), timeFormat))
{
}

MessageTimeFormat MessageTimeFormat::forAccount(const Proto::PreloadedUserSettings &settings)
{
    const Proto::TimestampHourCycle hourCycle = settings.appearance ? settings.appearance->timestampHourCycle : Proto::TimestampHourCycle::Auto;
    QLocale locale = QLocale::system();
    // the official client keeps the system's formats only while the account's language is the system's
    if (settings.localization && settings.localization->locale) {
        const QLocale account(QString(*settings.localization->locale).replace(QLatin1Char('-'), QLatin1Char('_')));
        if (account.language() != QLocale::C && account.language() != locale.language())
            locale = account;
    }
    return MessageTimeFormat(locale, hourCycle);
}

QString MessageTimeFormat::shortTime(const QDateTime &timestamp) const
{
    return locale.toString(timestamp.toLocalTime().time(), timeFormat);
}

QString MessageTimeFormat::headerTime(const QDateTime &timestamp, const QDateTime &now) const
{
    const QDate day = timestamp.toLocalTime().date();
    const qint64 daysAgo = day.daysTo(now.toLocalTime().date());
    if (daysAgo > 1)
        return locale.toString(day, QLocale::ShortFormat) + QLatin1Char(' ') + shortTime(timestamp);
    if (daysAgo == 1)
        return QCoreApplication::translate("MessageTimeFormat", "Yesterday at %1").arg(shortTime(timestamp));
    if (daysAgo == 0)
        return shortTime(timestamp);
    if (daysAgo == -1)
        return QCoreApplication::translate("MessageTimeFormat", "Tomorrow at %1").arg(shortTime(timestamp));
    return locale.toString(day, QLocale::ShortFormat);
}

QString MessageTimeFormat::fullDateTime(const QDateTime &timestamp) const
{
    return QCoreApplication::translate("MessageTimeFormat", "%1 at %2").arg(locale.toString(timestamp.toLocalTime().date(), QLocale::LongFormat), shortTime(timestamp));
}

} // namespace Core
} // namespace Acheron
