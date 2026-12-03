#pragma once

#include <QJsonObject>
#include <QString>
#include <QVariantMap>

#include <optional>

#include "Core/JsonUtils.hpp"
#include "Core/OrderedJson.hpp"

#ifdef compress // really bruh
#undef compress
#endif

namespace Acheron {
namespace Discord {

struct ClientProperties : Acheron::Core::JsonUtils::JsonObject
{
    Field<QString> os;
    Field<QString> browser;
    Field<QString> device;
    Field<QString> systemLocale;
    Field<bool> hasClientMods;
    Field<QString> browserUserAgent;
    Field<QString> browserVersion;
    Field<QString> osVersion;
    Field<QString> referrer;
    Field<QString> referringDomain;
    Field<QString> referrerCurrent;
    Field<QString> referringDomainCurrent;
    Field<QString> releaseChannel;
    Field<int> clientBuildNumber;
    Field<QString, false, true> clientEventSource;
    Field<QString> clientLaunchId;
    Field<QString> launchSignature;
    Field<QString> clientAppState;
    Field<bool, true> isFastConnect;
    Field<QString, true> gatewayConnectReasons;
    Field<QString, true> clientHeartbeatSessionId;

    Core::OrderedJson toJson() const
    {
        Core::OrderedJson obj;
        insert(obj, "os", os);
        insert(obj, "browser", browser);
        insert(obj, "device", device);
        insert(obj, "system_locale", systemLocale);
        insert(obj, "has_client_mods", hasClientMods);
        insert(obj, "browser_user_agent", browserUserAgent);
        insert(obj, "browser_version", browserVersion);
        insert(obj, "os_version", osVersion);
        insert(obj, "referrer", referrer);
        insert(obj, "referring_domain", referringDomain);
        insert(obj, "referrer_current", referrerCurrent);
        insert(obj, "referring_domain_current", referringDomainCurrent);
        insert(obj, "release_channel", releaseChannel);
        insert(obj, "client_build_number", clientBuildNumber);
        insert(obj, "client_event_source", clientEventSource);
        insert(obj, "client_launch_id", clientLaunchId);
        insert(obj, "launch_signature", launchSignature);
        insert(obj, "client_app_state", clientAppState);
        insert(obj, "client_heartbeat_session_id", clientHeartbeatSessionId);
        insert(obj, "is_fast_connect", isFastConnect);
        insert(obj, "gateway_connect_reasons", gatewayConnectReasons);

        return obj;
    }
};

struct CustomStatusEmoji : Acheron::Core::JsonUtils::JsonObject
{
    Field<Core::Snowflake, false, true> id; // null for unicode emojis
    Field<QString> name;
    Field<bool> animated;

    Core::OrderedJson toJson() const
    {
        Core::OrderedJson obj;
        insert(obj, "id", id);
        insert(obj, "name", name);
        insert(obj, "animated", animated);
        return obj;
    }
};

struct CustomStatusActivity : Acheron::Core::JsonUtils::JsonObject
{
    Field<QString, true> state;
    Field<CustomStatusEmoji, false, true> emoji = nullptr;
    Field<QString, true> label;
    qint64 expiresAtMs = 0; // 0 never expires

    Core::OrderedJson toJson() const
    {
        Core::OrderedJson obj;
        obj.insert("name", QStringLiteral("Custom Status"));
        obj.insert("type", 4);
        insert(obj, "state", state);
        if (expiresAtMs > 0)
            obj.insert("timestamps", Core::OrderedJson().insert("end", expiresAtMs));
        insert(obj, "emoji", emoji);
        insert(obj, "details", label);
        Core::OrderedJson metadata;
        insert(metadata, "label", label);
        obj.insert("metadata", metadata);
        return obj;
    }
};

struct UpdatePresence : Acheron::Core::JsonUtils::JsonObject
{
    Field<QString> status;
    // when the user went idle, in ms since the epoch; 0 if not
    Field<qint64> since;
    Field<QList<CustomStatusActivity>> activities;
    Field<bool> afk;

    Core::OrderedJson toJson() const
    {
        Core::OrderedJson obj;
        insert(obj, "status", status);
        insert(obj, "since", since);
        insert(obj, "activities", activities);
        insert(obj, "afk", afk);
        return obj;
    }
};

struct ClientState : Acheron::Core::JsonUtils::JsonObject
{
    // Map guild_versions;

    Core::OrderedJson toJson() const
    {
        Core::OrderedJson obj;
        obj.insert("guild_versions", Core::OrderedJson());
        return obj;
    }
};

} // namespace Discord
} // namespace Acheron
