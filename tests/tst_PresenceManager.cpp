#include "Core/Presence/OwnStatus.hpp"
#include "Core/Presence/PresenceManager.hpp"
#include "Discord/Outbound.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

using namespace Acheron;
using namespace Acheron::Core;

namespace {

const Snowflake Self(42);
const QString ThisSession = QStringLiteral("this");

Discord::UserSession session(const QString &id, const QString &status, bool active, const QStringList &games = {})
{
    QJsonArray activities;
    for (const QString &game : games)
        activities.append(QJsonObject{ { "name", game }, { "type", 0 } });
    return Discord::UserSession::fromJson(QJsonObject{ { "session_id", id }, { "status", status }, { "active", active }, { "activities", activities } });
}

Proto::PreloadedUserSettings withStatus(const QString &status, const QString &customText = {})
{
    Proto::PreloadedUserSettings settings;
    settings.status = Proto::StatusSettings();
    settings.status->status = status;
    if (!customText.isEmpty()) {
        Proto::CustomStatus custom;
        custom.text = customText;
        settings.status->customStatus = custom;
    }
    return settings;
}

OwnStatus::Outlet outlet()
{
    return { [](const Discord::UpdatePresence &) {}, [](const QByteArray &, Discord::SettingsPatchCallback) {}, [](Snowflake) -> std::optional<Discord::CustomStatusEmoji> { return std::nullopt; } };
}

QStringList activityNames(const PresenceManager &presences)
{
    QStringList names;
    for (const Discord::Activity &activity : presences.activities(Self))
        names.append(activity.isCustom() ? QStringLiteral("custom:") + activity.state.get() : activity.name.get());
    return names;
}

} // namespace

class TestPresenceManager : public QObject
{
    Q_OBJECT

    PresenceManager presences;
    OwnStatus own{ outlet() };

private slots:
    void init()
    {
        presences.setSelfUserId(Self);
        presences.setSelfSessionId(ThisSession);
        presences.reset();
        own.handleReady(withStatus("online"));
        presences.applyOwnStatus(own);
    }

    // #198
    void otherIdleSessionsDoNotMakeTheDotIdle()
    {
        presences.onSessionsReplace({ session("phone", "idle", false), session("other", "idle", false), session(ThisSession, "online", true) });
        QCOMPARE(presences.badge(Self).status, Discord::StatusType::ONLINE);
    }

    void theDotIsIdleWhileThisClientIsAway()
    {
        own.setInputIdle(11 * 60 * 1000);
        presences.applyOwnStatus(own);
        presences.onSessionsReplace({ session("other", "online", true) });
        QCOMPARE(presences.badge(Self).status, Discord::StatusType::IDLE);

        own.noteActivity();
        presences.applyOwnStatus(own);
        QCOMPARE(presences.badge(Self).status, Discord::StatusType::ONLINE);
    }

    void pickedStatusShowsAtOnce()
    {
        presences.onSessionsReplace({ session("all", "online", true), session(ThisSession, "online", true) });
        own.handleSettingsChanged(withStatus("dnd"));
        presences.applyOwnStatus(own);
        QCOMPARE(presences.badge(Self).status, Discord::StatusType::DND);
    }

    void activitiesComeFromTheOtherActiveSession()
    {
        own.handleSettingsChanged(withStatus("online", "hi"));
        presences.applyOwnStatus(own);
        presences.onSessionsReplace({ session(ThisSession, "online", true, { "here" }), session("phone", "idle", false, { "phone game" }), session("pc", "online", true, { "Deadlock" }) });
        QCOMPARE(activityNames(presences), QStringList({ "custom:hi", "Deadlock" }));

        presences.onSessionsReplace({ session(ThisSession, "online", true) });
        QCOMPARE(activityNames(presences), QStringList({ "custom:hi" }));
    }
};

QTEST_GUILESS_MAIN(TestPresenceManager)
#include "tst_PresenceManager.moc"
