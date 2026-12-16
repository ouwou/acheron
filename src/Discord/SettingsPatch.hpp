#pragma once

#include <QString>

#include <functional>
#include <optional>

namespace Acheron {
namespace Discord {

struct SettingsPatchResult
{
    bool success = false;
    // the response held the settings, settingsChanged has been emitted for them
    bool settingsReceived = false;
    bool rateLimited = false;
    std::optional<int> retryAfterMs;
    QString error;
};

using SettingsPatchCallback = std::function<void(const SettingsPatchResult &)>;

} // namespace Discord
} // namespace Acheron
