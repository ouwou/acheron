#include "Surfaces.hpp"

namespace Acheron {
namespace Core {
namespace Markdown {
namespace Surfaces {

// 605275.js, the official omit lists as they are
static const QSet<QString> ReplyExcludedRules = { "blockQuote", "codeBlock", "br" };
static const QSet<QString> TopicExcludedRules = { "inlineCode", "codeBlock", "br", "blockQuote", "subtext", "soundboard" };
static const QSet<QString> BioExcludedRules = { "codeBlock", "br", "attachmentLink", "mention", "roleMention", "channel", "paragraph", "newline", "soundboard" };
static const QSet<QString> EmbedTitleExcludedRules = { "codeBlock", "br", "mention", "channel", "roleMention", "attachmentLink", "subtext", "soundboard", "gameMention" };
// 46054.js parseEmbedTitleWithoutLinks
static const QSet<QString> LinkRules = { "url", "autolink", "link", "mailto", "tel", "channelOrMessageUrl", "mediaPostLink" };

static ParseState inlineState(Snowflake channelId)
{
    ParseState state;
    state.isInline = true;
    state.sourceChannelId = channelId;
    return state;
}

ParseState message(const Source &source)
{
    ParseState state = inlineState(source.channelId);
    state.allowLinks = true;
    state.allowEmojiLinks = source.fromWebhook;
    state.allowHeading = source.headingsAndLists;
    state.allowList = source.headingsAndLists;
    state.showSourceWhenTooComplex = true;
    return state;
}

ParseState replyPreview(const Source &source)
{
    ParseState state = message(source);
    state.excludedRules = ReplyExcludedRules;
    state.codeBlocksAsInlineCode = true;
    return state;
}

ParseState channelTopic(Snowflake channelId)
{
    ParseState state = inlineState(channelId);
    state.allowLinks = true;
    state.excludedRules = TopicExcludedRules;
    return state;
}

ParseState profileBio()
{
    ParseState state = inlineState(Snowflake::Invalid);
    state.excludedRules = BioExcludedRules;
    return state;
}

ParseState embedTitle(Snowflake channelId, bool embedHasUrl)
{
    ParseState state = inlineState(channelId);
    state.excludedRules = embedHasUrl ? EmbedTitleExcludedRules + LinkRules : EmbedTitleExcludedRules;
    return state;
}

ParseState embedDescription(const Source &source)
{
    ParseState state = message(source);
    state.allowEmojiLinks = true;
    state.showSourceWhenTooComplex = false;
    return state;
}

ParseState embedFieldValue(const Source &source)
{
    ParseState state = embedDescription(source);
    state.allowHeading = false;
    return state;
}

} // namespace Surfaces
} // namespace Markdown
} // namespace Core
} // namespace Acheron
