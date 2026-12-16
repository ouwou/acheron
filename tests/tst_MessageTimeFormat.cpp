#include "Core/MessageTimeFormat.hpp"
#include "Proto/ProtoWriter.hpp"

#include <QTest>

using namespace Acheron;
using Core::MessageTimeFormat;
using Proto::TimestampHourCycle;

namespace {

const QLocale UnitedStates(QLocale::English, QLocale::UnitedStates);
const QLocale Germany(QLocale::German, QLocale::Germany);

QDateTime at(int month, int day, int hour, int minute, int second = 0)
{
    return QDateTime(QDate(2026, month, day), QTime(hour, minute, second));
}

Proto::PreloadedUserSettings settingsWith(const QString &locale, std::optional<uint64_t> hourCycle)
{
    Proto::ProtoWriter appearance;
    if (hourCycle)
        appearance.writeVarint(9, *hourCycle);
    Proto::ProtoWriter localization;
    if (!locale.isEmpty()) {
        Proto::ProtoWriter value;
        value.writeString(1, locale);
        localization.writeBytes(1, value.bytes());
    }
    Proto::ProtoWriter settings;
    settings.writeBytes(12, localization.bytes());
    settings.writeBytes(13, appearance.bytes());
    return Proto::PreloadedUserSettings::fromBase64(QString::fromLatin1(settings.bytes().toBase64()));
}

} // namespace

class TestMessageTimeFormat : public QObject
{
    Q_OBJECT

private slots:
    void theHourCycleComesFromTheAppearanceSettings();
    void anUnknownHourCycleIsAuto();
    void anAppearanceUpdateReplacesTheHourCycle();
    void autoKeepsTheLocalesOwnShortTime();
    void twentyFourHoursDropsTheMeridiemAndPadsTheHour();
    void twelveHoursAddsTheMeridiem();
    void aCycleTheLocaleAlreadyUsesChangesNothing();
    void theHeaderNamesTodayYesterdayAndOlderDays();
    void theHeaderGoesByCalendarDayNotByHours();
    void theFullTimeHasTheLongDateAndTheShortTime();
    void dateAndTimeAreJoinedTheLanguagesWay();
    void theAccountsLanguageWinsOnlyWhenItIsNotTheSystems();
};

void TestMessageTimeFormat::theHourCycleComesFromTheAppearanceSettings()
{
    const Proto::PreloadedUserSettings settings = settingsWith({}, 2);
    QVERIFY(settings.appearance.has_value());
    QCOMPARE(settings.appearance->timestampHourCycle, TimestampHourCycle::H23);
    QCOMPARE(settingsWith({}, 1).appearance->timestampHourCycle, TimestampHourCycle::H12);
}

void TestMessageTimeFormat::anUnknownHourCycleIsAuto()
{
    QCOMPARE(settingsWith({}, 7).appearance->timestampHourCycle, TimestampHourCycle::Auto);
    QCOMPARE(settingsWith({}, std::nullopt).appearance->timestampHourCycle, TimestampHourCycle::Auto);
}

void TestMessageTimeFormat::anAppearanceUpdateReplacesTheHourCycle()
{
    Proto::PreloadedUserSettings settings = settingsWith({}, 2);
    settings.mergeFrom(settingsWith({}, std::nullopt));
    QCOMPARE(settings.appearance->timestampHourCycle, TimestampHourCycle::Auto);

    Proto::PreloadedUserSettings withoutAppearance;
    settings = settingsWith({}, 1);
    settings.mergeFrom(withoutAppearance);
    QCOMPARE(settings.appearance->timestampHourCycle, TimestampHourCycle::H12);
}

void TestMessageTimeFormat::autoKeepsTheLocalesOwnShortTime()
{
    const MessageTimeFormat format(UnitedStates, TimestampHourCycle::Auto);
    QCOMPARE(format.shortTime(at(12, 10, 15, 45)), UnitedStates.toString(QTime(15, 45), QLocale::ShortFormat));
}

void TestMessageTimeFormat::twentyFourHoursDropsTheMeridiemAndPadsTheHour()
{
    const MessageTimeFormat format(UnitedStates, TimestampHourCycle::H23);
    QCOMPARE(format.shortTime(at(12, 10, 15, 45)), QStringLiteral("15:45"));
    QCOMPARE(format.shortTime(at(12, 10, 9, 5)), QStringLiteral("09:05"));
    QCOMPARE(format.shortTime(at(12, 10, 0, 30)), QStringLiteral("00:30"));
}

void TestMessageTimeFormat::twelveHoursAddsTheMeridiem()
{
    const MessageTimeFormat format(Germany, TimestampHourCycle::H12);
    QCOMPARE(format.shortTime(at(12, 10, 15, 45)), QStringLiteral("3:45 ") + Germany.pmText());
    QCOMPARE(format.shortTime(at(12, 10, 0, 30)), QStringLiteral("12:30 ") + Germany.amText());
}

void TestMessageTimeFormat::aCycleTheLocaleAlreadyUsesChangesNothing()
{
    QCOMPARE(MessageTimeFormat(UnitedStates, TimestampHourCycle::H12).shortTime(at(12, 10, 9, 5)), UnitedStates.toString(QTime(9, 5), QLocale::ShortFormat));
    QCOMPARE(MessageTimeFormat(Germany, TimestampHourCycle::H23).shortTime(at(12, 10, 9, 5)), Germany.toString(QTime(9, 5), QLocale::ShortFormat));
}

void TestMessageTimeFormat::theHeaderNamesTodayYesterdayAndOlderDays()
{
    const MessageTimeFormat format(Germany, TimestampHourCycle::Auto);
    const QDateTime now = at(12, 10, 12, 0);

    QCOMPARE(format.headerTime(at(12, 10, 9, 5), now), QStringLiteral("09:05"));
    QCOMPARE(format.headerTime(at(12, 9, 23, 59), now), QStringLiteral("Yesterday at 23:59"));
    QCOMPARE(format.headerTime(at(12, 8, 15, 45), now), Germany.toString(QDate(2026, 12, 8), QLocale::ShortFormat) + QStringLiteral(", 15:45"));
    QCOMPARE(format.headerTime(at(12, 11, 8, 0), now), QStringLiteral("Tomorrow at 08:00"));
    QCOMPARE(format.headerTime(at(12, 14, 8, 0), now), Germany.toString(QDate(2026, 12, 14), QLocale::ShortFormat));
}

void TestMessageTimeFormat::theHeaderGoesByCalendarDayNotByHours()
{
    const MessageTimeFormat format(Germany, TimestampHourCycle::Auto);
    QCOMPARE(format.headerTime(at(12, 9, 23, 59, 59), at(12, 10, 0, 0, 1)), QStringLiteral("Yesterday at 23:59"));
    QCOMPARE(format.headerTime(at(12, 10, 0, 0, 1), at(12, 10, 23, 59, 59)), QStringLiteral("00:00"));
    QCOMPARE(format.headerTime(at(12, 8, 23, 59), at(12, 10, 0, 1)), Germany.toString(QDate(2026, 12, 8), QLocale::ShortFormat) + QStringLiteral(", 23:59"));
}

void TestMessageTimeFormat::theFullTimeHasTheLongDateAndTheShortTime()
{
    const MessageTimeFormat format(UnitedStates, TimestampHourCycle::H23);
    QCOMPARE(format.fullDateTime(at(12, 10, 15, 45, 12)), UnitedStates.toString(QDate(2026, 12, 10), QLocale::LongFormat) + QStringLiteral(" at 15:45"));
    QVERIFY(format.fullDateTime(at(12, 10, 15, 45)).startsWith(QStringLiteral("Thursday, December 10, 2026")));
}

void TestMessageTimeFormat::dateAndTimeAreJoinedTheLanguagesWay()
{
    const QDateTime time = at(11, 14, 22, 13, 20);
    const MessageTimeFormat english(UnitedStates, TimestampHourCycle::H23);
    QCOMPARE(english.markdownTimestamp(time, QStringLiteral("s")), UnitedStates.toString(time.date(), QLocale::ShortFormat) + QStringLiteral(", 22:13"));
    QCOMPARE(english.markdownTimestamp(time, QStringLiteral("S")), UnitedStates.toString(time.date(), QLocale::ShortFormat) + QStringLiteral(", 22:13:20"));
    QCOMPARE(english.markdownTimestamp(time, QStringLiteral("f")), QStringLiteral("November 14, 2026 at 22:13"));

    const MessageTimeFormat german(Germany, TimestampHourCycle::Auto);
    QCOMPARE(german.markdownTimestamp(time, QStringLiteral("f")), QStringLiteral("14. November 2026 um 22:13"));
    const QLocale france(QLocale::French, QLocale::France);
    QCOMPARE(MessageTimeFormat(france, TimestampHourCycle::Auto).markdownTimestamp(time, QStringLiteral("s")), france.toString(time.date(), QLocale::ShortFormat) + QStringLiteral(" 22:13"));
}

void TestMessageTimeFormat::theAccountsLanguageWinsOnlyWhenItIsNotTheSystems()
{
    const QLocale system = QLocale::system();
    const QLocale other = system.language() == QLocale::German ? UnitedStates : Germany;
    const QDateTime time = at(12, 10, 9, 5);

    QCOMPARE(MessageTimeFormat::forAccount(settingsWith(other.bcp47Name(), std::nullopt)).shortTime(time), other.toString(QTime(9, 5), QLocale::ShortFormat));
    if (system.language() != QLocale::C)
        QCOMPARE(MessageTimeFormat::forAccount(settingsWith(system.bcp47Name(), std::nullopt)).shortTime(time), system.toString(QTime(9, 5), QLocale::ShortFormat));
    QCOMPARE(MessageTimeFormat::forAccount(settingsWith({}, std::nullopt)).shortTime(time), system.toString(QTime(9, 5), QLocale::ShortFormat));
    QCOMPARE(MessageTimeFormat::forAccount(settingsWith(QStringLiteral("not a locale"), std::nullopt)).shortTime(time), system.toString(QTime(9, 5), QLocale::ShortFormat));
}

QTEST_GUILESS_MAIN(TestMessageTimeFormat)
#include "tst_MessageTimeFormat.moc"
