#pragma once

#include <chrono>
#include <deque>

namespace Acheron {
namespace Discord {

// 5 presence updates per 20 seconds, like the official client
class PresenceLimiter
{
public:
    using Clock = std::chrono::steady_clock;

    static constexpr size_t maxUpdates = 5;
    static constexpr auto window = std::chrono::seconds(20);

    // how long to wait, zero counts as sent
    std::chrono::milliseconds admit(Clock::time_point now)
    {
        while (!freeAt.empty() && freeAt.front() <= now)
            freeAt.pop_front();
        if (freeAt.size() >= maxUpdates)
            return std::chrono::ceil<std::chrono::milliseconds>(freeAt.front() - now);
        freeAt.push_back(now + window);
        return std::chrono::milliseconds(0);
    }

private:
    std::deque<Clock::time_point> freeAt;
};

} // namespace Discord
} // namespace Acheron
