#include "MessageTimeFormat.hpp"

#include <QCoreApplication>
#include <QHash>
#include <QRegularExpression>

#include <cmath>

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

QString withSeconds(QString format)
{
    const auto minutes = format.indexOf(QLatin1String("mm"));
    if (minutes <= 0)
        return format;
    const QChar separator = format.at(minutes - 1);
    return format.insert(minutes + 2, (separator.isPunct() && separator != QLatin1Char('\'') ? QString(separator) : QStringLiteral(":")) + QStringLiteral("ss"));
}

// Intl's long date is the full one without the weekday
QString withoutWeekday(QString format)
{
    static const QRegularExpression weekday(QStringLiteral(R"(dddd[,.\x{60C}]?\s*)"));
    static const QRegularExpression trailingPunctuation(QStringLiteral(R"([\s,]+\z)"));
    return format.remove(weekday).remove(trailingPunctuation);
}

// how Intl puts a date and a time together in the official client's languages, qt knows only a space
MessageTimeFormat::DateTimePatterns dateTimePatterns(const QLocale &locale)
{
    static const QHash<QString, MessageTimeFormat::DateTimePatterns> patterns = {
        { "da", { "%1, %2", "%1 kl. %2", "%1 kl. %2" } },
        { "de", { "%1, %2", "%1 um %2", "%1 um %2" } },
        { "es", { "%1, %2", "%1 a las %2", "%1, %2" } },
        { "fr", { "%1 %2", "%1 à %2", "%1 à %2" } },
        { "hr", { "%1 %2", "%1 u %2", "%1 u %2" } },
        { "it", { "%1, %2", "%1 alle ore %2", "%1 alle ore %2" } },
        { "lt", { "%1 %2", "%1 %2", "%1 %2" } },
        { "hu", { "%1 %2", "%1 %2", "%1 %2" } },
        { "nl", { "%1, %2", "%1 om %2", "%1 om %2" } },
        { "nb", { "%1, %2", "%1 kl. %2", "%1 kl. %2" } },
        { "no", { "%1, %2", "%1 kl. %2", "%1 kl. %2" } },
        { "pl", { "%1, %2", "%1 %2", "%1 %2" } },
        { "pt", { "%1, %2", "%1 às %2", "%1 às %2" } },
        { "ro", { "%1, %2", "%1 la %2", "%1 la %2" } },
        { "fi", { "%1 klo %2", "%1 klo %2", "%1 klo %2" } },
        { "sv", { "%1 %2", "%1 kl. %2", "%1 kl. %2" } },
        { "vi", { "%2 %1", "lúc %2 %1", "lúc %2 %1" } },
        { "tr", { "%1 %2", "%1 %2", "%1 %2" } },
        { "cs", { "%1 %2", "%1 v %2", "%1 v %2" } },
        { "el", { "%1, %2", "%1 στις %2", "%1 στις %2" } },
        { "bg", { "%1, %2", "%1 в %2", "%1 в %2" } },
        { "ru", { "%1, %2", "%1 в %2", "%1 в %2" } },
        { "uk", { "%1, %2", "%1 о %2", "%1 о %2" } },
        { "hi", { "%1, %2", "%1 को %2 बजे", "%1 को %2 बजे" } },
        { "th", { "%1 %2", "%1 เวลา %2", "%1 เวลา %2" } },
        { "zh", { "%1 %2", "%1 %2", "%1 %2" } },
        { "ja", { "%1 %2", "%1 %2", "%1 %2" } },
        { "ko", { "%1 %2", "%1 %2", "%1 %2" } },
    };
    static const MessageTimeFormat::DateTimePatterns english = { "%1, %2", "%1 at %2", "%1 at %2" };
    return patterns.value(locale.name().section(QLatin1Char('_'), 0, 0), english);
}

} // namespace

MessageTimeFormat::MessageTimeFormat()
    : MessageTimeFormat(QLocale::system(), Proto::TimestampHourCycle::Auto)
{
}

MessageTimeFormat::MessageTimeFormat(const QLocale &formatLocale, Proto::TimestampHourCycle hourCycle)
    : locale(formatLocale)
    , timeFormat(withHourCycle(formatLocale.timeFormat(QLocale::ShortFormat), hourCycle))
    , timeWithSecondsFormat(withSeconds(timeFormat))
    , longDateFormat(withoutWeekday(formatLocale.dateFormat(QLocale::LongFormat)))
    , patterns(dateTimePatterns(formatLocale))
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
        return patterns.shortDate.arg(locale.toString(day, QLocale::ShortFormat), shortTime(timestamp));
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
    return patterns.fullDate.arg(locale.toString(timestamp.toLocalTime().date(), QLocale::LongFormat), shortTime(timestamp));
}

// 379418.js
QString MessageTimeFormat::markdownTimestamp(const QDateTime &timestamp, const QString &style, const QDateTime &now) const
{
    const QDateTime local = timestamp.toLocalTime();
    const QChar letter = style.isEmpty() ? QLatin1Char('f') : style.at(0);
    switch (letter.unicode()) {
    case 't':
        return shortTime(timestamp);
    case 'T':
        return locale.toString(local.time(), timeWithSecondsFormat);
    case 'd':
        return locale.toString(local.date(), QLocale::ShortFormat);
    case 'D':
        return locale.toString(local.date(), longDateFormat);
    case 'F':
        return fullDateTime(timestamp);
    case 's':
        return patterns.shortDate.arg(locale.toString(local.date(), QLocale::ShortFormat), shortTime(timestamp));
    case 'S':
        return patterns.shortDate.arg(locale.toString(local.date(), QLocale::ShortFormat), locale.toString(local.time(), timeWithSecondsFormat));
    case 'R':
        return relativeTime(timestamp, now);
    default:
        return patterns.longDate.arg(locale.toString(local.date(), longDateFormat), shortTime(timestamp));
    }
}

// moment's fromNow with the official thresholds: seconds up to a minute, minutes up to an hour
QString MessageTimeFormat::relativeTime(const QDateTime &timestamp, const QDateTime &now)
{
    const qint64 difference = now.msecsTo(timestamp);
    const double ms = std::abs(double(difference));
    const double days = ms / 86400000.0;
    const qint64 seconds = qRound64(ms / 1000.0);
    const qint64 minutes = qRound64(ms / 60000.0);
    const qint64 hours = qRound64(ms / 3600000.0);
    const qint64 wholeDays = qRound64(days);
    const qint64 months = qRound64(days * 4800.0 / 146097.0);
    const qint64 years = qRound64(days * 400.0 / 146097.0);

    QString phrase;
    if (seconds < 60)
        phrase = QStringLiteral("%1 seconds").arg(seconds);
    else if (minutes <= 1)
        phrase = QStringLiteral("a minute");
    else if (minutes < 60)
        phrase = QStringLiteral("%1 minutes").arg(minutes);
    else if (hours <= 1)
        phrase = QStringLiteral("an hour");
    else if (hours < 22)
        phrase = QStringLiteral("%1 hours").arg(hours);
    else if (wholeDays <= 1)
        phrase = QStringLiteral("a day");
    else if (wholeDays < 26)
        phrase = QStringLiteral("%1 days").arg(wholeDays);
    else if (months <= 1)
        phrase = QStringLiteral("a month");
    else if (months < 11)
        phrase = QStringLiteral("%1 months").arg(months);
    else if (years <= 1)
        phrase = QStringLiteral("a year");
    else
        phrase = QStringLiteral("%1 years").arg(years);

    return difference > 0 ? QStringLiteral("in %1").arg(phrase) : QStringLiteral("%1 ago").arg(phrase);
}

} // namespace Core
} // namespace Acheron
