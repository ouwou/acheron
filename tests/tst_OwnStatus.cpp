#include "Core/Presence/OwnStatus.hpp"
#include "Discord/Enums.hpp"
#include "Discord/Outbound.hpp"

#include <QDateTime>
#include <QSignalSpy>
#include <QTest>

using namespace Acheron;
using namespace Acheron::Core;

namespace {

uint64_t nowMs()
{
    return static_cast<uint64_t>(QDateTime::currentMSecsSinceEpoch());
}

Proto::PreloadedUserSettings settingsFrom(const QByteArray &proto)
{
    return Proto::PreloadedUserSettings::fromBase64(QString::fromLatin1(proto.toBase64()));
}

Proto::PreloadedUserSettings withCustom(const Proto::CustomStatus &custom, const QString &status = "online")
{
    Proto::PreloadedUserSettings settings;
    settings.status = Proto::StatusSettings();
    settings.status->status = status;
    settings.status->customStatus = custom;
    return settings;
}

// dnd, custom status "hi" with unknown fields, games hidden, created at 5, unknown field 9
const QByteArray FullStatus = QByteArray::fromHex("5a19"
                                                  "0a050a03646e64"
                                                  "12080a02686938013801"
                                                  "1a00"
                                                  "2a020805"
                                                  "4807");

Discord::SettingsPatchResult ok()
{
    Discord::SettingsPatchResult result;
    result.success = true;
    return result;
}

} // namespace

class TestOwnStatus : public QObject
{
    Q_OBJECT

    QList<QByteArray> presences;
    QList<QPair<QByteArray, Discord::SettingsPatchCallback>> saves;

    OwnStatus::Outlet outlet()
    {
        return { [this](const Discord::UpdatePresence &presence) { presences.append(presence.toJson().toBytes()); },
                 [this](const QByteArray &patch, Discord::SettingsPatchCallback done) { saves.append({ patch, done }); },
                 [](Snowflake id) -> std::optional<Discord::CustomStatusEmoji> {
                     if (id != Snowflake(7))
                         return std::nullopt;
                     Discord::CustomStatusEmoji emoji;
                     emoji.id = id;
                     emoji.name = QStringLiteral("seven");
                     emoji.animated = true;
                     return emoji;
                 } };
    }

private slots:
    void init()
    {
        presences.clear();
        saves.clear();
    }

    void settingsRoundTripKeepsEverything()
    {
        const Proto::PreloadedUserSettings settings = settingsFrom(FullStatus);
        QVERIFY(settings.status);
        QCOMPARE(settings.status->toSettingsPatch().toHex(), FullStatus.toHex());
    }

    void partialUpdateReplacesTheWholeField()
    {
        Proto::PreloadedUserSettings settings = settingsFrom(FullStatus);
        settings.mergeFrom(settingsFrom(QByteArray::fromHex("5a070a050a03646e64")));
        QVERIFY(!settings.status->customStatus);
        QVERIFY(!settings.status->showCurrentGame);
        settings.mergeFrom(settingsFrom({}));
        QCOMPARE(*settings.status->status, QString("dnd"));
    }

    void settingAStatusKeepsTheRest()
    {
        OwnStatus own(outlet());
        own.handleReady(settingsFrom(FullStatus));
        own.setStatus("idle");

        QCOMPARE(saves.size(), 1);
        const Proto::StatusSettings sent = *settingsFrom(saves.first().first).status;
        QCOMPARE(*sent.status, QString("idle"));
        QCOMPARE(sent.customStatus->toProto().toHex(), QByteArray("0a02686938013801"));
        QVERIFY(sent.showCurrentGame == std::optional<bool>(false));
        QCOMPARE(sent.unknownFields.toHex(), QByteArray("4807"));
        QVERIFY(*sent.statusCreatedAtMs > 5);
    }

    void customStatusKeepsTheStatusAndEmoji()
    {
        Proto::CustomStatus custom;
        custom.emojiId = 7;
        custom.emojiName = "seven";
        custom.expiresAtMs = nowMs() + 60000;
        OwnStatus own(outlet());
        own.handleReady(withCustom(custom, "invisible"));

        own.setCustomStatus("", true);
        QVERIFY(saves.isEmpty());

        own.setCustomStatus("  hi ", true);
        QCOMPARE(saves.size(), 1);
        const Proto::StatusSettings sent = *settingsFrom(saves.first().first).status;
        QCOMPARE(*sent.status, QString("invisible"));
        QCOMPARE(sent.customStatus->text, QString("hi"));
        QCOMPARE(sent.customStatus->emojiId, uint64_t(7));
        QCOMPARE(sent.customStatus->expiresAtMs, uint64_t(0));
    }

    void clearingLeavesTheFieldOut()
    {
        OwnStatus own(outlet());
        own.handleReady(settingsFrom(FullStatus));
        own.setCustomStatus("", false);
        QCOMPARE(saves.size(), 1);
        const Proto::StatusSettings sent = *settingsFrom(saves.first().first).status;
        QVERIFY(!sent.customStatus);
        QCOMPARE(*sent.status, QString("dnd"));
    }

    void nothingIsSavedBeforeReady()
    {
        OwnStatus own(outlet());
        own.handleSettingsChanged(settingsFrom(FullStatus));
        own.setStatus("idle");
        own.setCustomStatus("hi", false);
        QVERIFY(saves.isEmpty());
        QVERIFY(presences.isEmpty());
    }

    void presencePayload()
    {
        Proto::CustomStatus custom;
        custom.text = "hi";
        custom.emojiId = 7;
        custom.emojiName = "seven";
        OwnStatus own(outlet());
        own.handleReady(withCustom(custom));
        QCOMPARE(presences.last(), QByteArray(R"({"status":"online","since":0,"activities":[{"name":"Custom Status","type":4,"state":"hi","emoji":{"id":"7","name":"seven","animated":true},"metadata":{}}],"afk":false})"));

        custom.emojiId = 8; // not usable
        custom.expiresAtMs = 33333333333000;
        custom.label = "l";
        own.handleSettingsChanged(withCustom(custom));
        QCOMPARE(presences.last(), QByteArray(R"({"status":"online","since":0,"activities":[{"name":"Custom Status","type":4,"state":"hi","timestamps":{"end":33333333333000},"emoji":null,"details":"l","metadata":{"label":"l"}}],"afk":false})"));

        Proto::CustomStatus unicode;
        unicode.emojiName = "x";
        own.handleSettingsChanged(withCustom(unicode, "idle"));
        QCOMPARE(presences.last(), QByteArray(R"({"status":"idle","since":0,"activities":[{"name":"Custom Status","type":4,"emoji":{"id":null,"name":"x","animated":false},"metadata":{}}],"afk":false})"));
    }

    void presenceOpcode()
    {
        Discord::PresenceUpdate update;
        update.status = QStringLiteral("dnd");
        update.since = qint64(0);
        update.afk = false;
        QCOMPARE(update.toJson().toBytes(), QByteArray(R"({"op":3,"d":{"status":"dnd","since":0,"activities":[],"afk":false}})"));
    }

    void invisibleSendsNoActivities()
    {
        Proto::CustomStatus custom;
        custom.text = "hi";
        OwnStatus own(outlet());
        own.handleReady(withCustom(custom, "invisible"));
        QCOMPARE(presences.size(), 1);
        QCOMPARE(presences.first(), QByteArray(R"({"status":"invisible","since":0,"activities":[],"afk":false})"));
    }

    void awayWhileOnlineShowsIdle()
    {
        OwnStatus own(outlet());
        own.handleReady(withCustom(Proto::CustomStatus()));
        own.setAway(1000);
        QCOMPARE(presences.last(), QByteArray(R"({"status":"idle","since":1000,"activities":[],"afk":true})"));
        own.setAway(0);
        QCOMPARE(presences.last(), QByteArray(R"({"status":"online","since":0,"activities":[],"afk":false})"));
    }

    void awayKeepsAChosenStatus()
    {
        OwnStatus own(outlet());
        own.handleReady(withCustom(Proto::CustomStatus(), "dnd"));
        own.setAway(1000);
        QCOMPARE(presences.last(), QByteArray(R"({"status":"dnd","since":1000,"activities":[],"afk":true})"));
    }

    void anotherSessionInUseKeepsOnline()
    {
        OwnStatus own(outlet());
        own.handleReady(withCustom(Proto::CustomStatus()));
        own.setAway(1000);
        QVERIFY(presences.last().startsWith(R"({"status":"idle")"));

        own.setOtherSessionInUse(true);
        QCOMPARE(presences.last(), QByteArray(R"({"status":"online","since":1000,"activities":[],"afk":true})"));

        own.setOtherSessionInUse(false);
        QVERIFY(presences.last().startsWith(R"({"status":"idle")"));
    }

    void followsOtherDevicesAndSkipsRepeats()
    {
        OwnStatus own(outlet());
        Proto::PreloadedUserSettings settings = settingsFrom(FullStatus);
        own.handleReady(settings);
        own.handleSettingsChanged(settings);
        QCOMPARE(presences.size(), 1);
        settings.status->status = "online";
        own.handleSettingsChanged(settings);
        QCOMPARE(presences.size(), 2);
        own.handleResumed();
        QCOMPARE(presences.size(), 3);
    }

    void nothingIsSentWhileReconnecting()
    {
        OwnStatus own(outlet());
        own.handleReady(settingsFrom(FullStatus));
        own.handleReconnecting();
        own.setStatus("idle");
        QCOMPARE(presences.size(), 1);
        own.handleResumed();
        QCOMPARE(presences.size(), 2);
        QVERIFY(presences.last().contains("idle"));
    }

    void expiryIsWithdrawn()
    {
        Proto::CustomStatus custom;
        custom.text = "hi";
        custom.expiresAtMs = nowMs() + 300;
        Proto::PreloadedUserSettings settings = withCustom(custom, "dnd");
        settings.status->statusExpiresAtMs = custom.expiresAtMs;
        OwnStatus own(outlet());
        own.handleReady(settings);
        QVERIFY(presences.last().contains("hi"));
        QTRY_COMPARE(presences.last(), QByteArray(R"({"status":"online","since":0,"activities":[],"afk":false})"));
        QVERIFY(saves.isEmpty());
    }

    void unknownStatusIsOnline()
    {
        OwnStatus own(outlet());
        own.handleReady(withCustom({}, "unknown"));
        QCOMPARE(own.status(), QString("online"));
    }

    void failureRollsBack()
    {
        OwnStatus own(outlet());
        QSignalSpy failed(&own, &OwnStatus::saveFailed);
        own.handleReady(settingsFrom(FullStatus));
        own.setStatus("idle");
        QCOMPARE(own.status(), QString("idle"));
        saves.takeFirst().second(Discord::SettingsPatchResult());
        QCOMPARE(own.status(), QString("dnd"));
        QCOMPARE(failed.size(), 1);
        QVERIFY(presences.last().contains("dnd"));
    }

    void rateLimitRetries()
    {
        OwnStatus own(outlet());
        own.handleReady(settingsFrom(FullStatus));
        own.setStatus("idle");
        Discord::SettingsPatchResult result;
        result.rateLimited = true;
        result.retryAfterMs = 30;
        saves.takeFirst().second(result);
        QCOMPARE(own.status(), QString("idle"));
        own.setCustomStatus("new", false);
        QVERIFY(saves.isEmpty());
        QTRY_COMPARE(saves.size(), 1);
        const Proto::StatusSettings sent = *settingsFrom(saves.first().first).status;
        QCOMPARE(*sent.status, QString("idle"));
        QCOMPARE(sent.customStatus->text, QString("new"));
    }

    void editDuringASaveIsSavedAfterIt()
    {
        OwnStatus own(outlet());
        own.handleReady(settingsFrom(FullStatus));
        own.setStatus("idle");
        own.setStatus("invisible");
        QCOMPARE(saves.size(), 1);

        const auto first = saves.takeFirst();
        own.handleSettingsChanged(settingsFrom(first.first));
        QCOMPARE(own.status(), QString("invisible"));
        first.second(ok());
        QCOMPARE(saves.size(), 1);
        saves.takeFirst().second(ok());
        QCOMPARE(own.status(), QString("invisible"));
        QVERIFY(saves.isEmpty());
        QCOMPARE(presences.size(), 3);
    }

    void fivePresencesThenAWait()
    {
        Discord::PresenceLimiter limiter;
        const auto start = Discord::PresenceLimiter::Clock::now();
        for (int i = 0; i < 5; i++)
            QVERIFY(limiter.admit(start + std::chrono::seconds(i)) == std::chrono::milliseconds(0));
        QVERIFY(limiter.admit(start + std::chrono::seconds(5)) == std::chrono::milliseconds(15000));
        QVERIFY(limiter.admit(start + std::chrono::seconds(20)) == std::chrono::milliseconds(0));
        QVERIFY(limiter.admit(start + std::chrono::seconds(20)) == std::chrono::milliseconds(1000));

        OwnStatus own(outlet());
        own.handleReady(settingsFrom(FullStatus));
        for (const char *status : { "idle", "dnd", "idle", "dnd", "idle", "dnd", "idle" })
            own.setStatus(status);
        QCOMPARE(presences.size(), 5);
        QCOMPARE(saves.size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestOwnStatus)
#include "tst_OwnStatus.moc"
