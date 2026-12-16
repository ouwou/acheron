#pragma once

#include "Core/Markdown/Parser.hpp"

namespace Acheron {
namespace Core {
namespace Markdown {

// which rules the official client reads each kind of text with
namespace Surfaces {

struct Source
{
    Snowflake channelId;
    bool fromWebhook = false;
    bool headingsAndLists = false;
};

[[nodiscard]] ParseState message(const Source &source);
[[nodiscard]] ParseState replyPreview(const Source &source);
[[nodiscard]] ParseState channelTopic(Snowflake channelId);
[[nodiscard]] ParseState profileBio();
// an embed with a url is a link itself, so its title holds none
[[nodiscard]] ParseState embedTitle(Snowflake channelId, bool embedHasUrl);
[[nodiscard]] ParseState embedDescription(const Source &source);
[[nodiscard]] ParseState embedFieldValue(const Source &source);

} // namespace Surfaces
} // namespace Markdown
} // namespace Core
} // namespace Acheron
