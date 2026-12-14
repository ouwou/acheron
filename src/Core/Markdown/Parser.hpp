#pragma once

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QVariantMap>

#include <functional>
#include <optional>

#include "Core/MessageTimeFormat.hpp"
#include "Core/Snowflake.hpp"

namespace Acheron {
namespace Core {
namespace Markdown {

inline constexpr int InlineEmojiPx = 22;
inline constexpr int JumboEmojiPx = 48;

struct AstNode
{
    QString type;
    QString content;
    QList<AstNode> children;
    QVariantMap attributes;
};

struct RoleMention
{
    QString name;
    int color = 0; // 0xRRGGBB like Discord's role colour, 0 when the role has none
};

struct ParseState
{
    bool isInline = false;
    bool allowLinks = false;
    bool allowEmojiLinks = false;
    bool allowEscape = true;
    bool allowHeading = false;
    bool allowList = false;
    bool allowSubtext = true;
    bool inQuote = false;
    // 605275.js INLINE_REPLY_RULES, where inline code also takes a code block
    bool codeBlocksAsInlineCode = false;
    bool parseInlineCodeContent = false;
    // 354777.js, a message with too many nodes is shown as it was typed
    bool showSourceWhenTooComplex = false;
    // set while a masked link's text is checked
    bool *foundNestedMaskedLink = nullptr;
    int listLevel = 0;
    int parseDepth = 0;
    QString prevCapture;
    Snowflake sourceChannelId;
    QSet<QString> excludedRules;
    QHash<Snowflake, RoleMention> knownRoles;
};

using Capture = QRegularExpressionMatch;

// clang-format off
using NestedParseFn = std::function<QList<AstNode>(const QString &, const ParseState &)>;
using MatchFn = std::function<Capture(const QString &, const ParseState &)>;
using ParseFn = std::function<QList<AstNode>(const Capture &, const NestedParseFn &, const ParseState &)>;
using QualityFn = std::function<double(const Capture &)>;
using RenderChildrenFn = std::function<QString(const QList<AstNode> &)>;
using HtmlOutputFn = std::function<QString(const AstNode &, const RenderChildrenFn &)>;
// clang-format on

struct MarkdownRule
{
    QString name;
    double order = 0;
    QString firstCharacters;
    MatchFn match;
    ParseFn parse;
    HtmlOutputFn html = nullptr;
    QualityFn quality = nullptr;
};

// an unknown user has no name
using UserResolverFn = std::function<QString(Snowflake userId, Snowflake sourceChannelId)>;
using RoleResolverFn = std::function<std::optional<RoleMention>(Snowflake roleId, Snowflake sourceChannelId)>;

struct ChannelLinkRef
{
    Snowflake guildId; // invalid for DM links
    Snowflake channelId;
    Snowflake messageId; // invalid for plain channel links
    Snowflake sourceChannelId; // channel the message containing the link was posted in
    Snowflake parentId; // only in a media post's link
};

struct ChannelLinkPart
{
    QString icon;
    QString text;
    bool italic = false;
    // a category can't be opened, so it is only its name
    bool plain = false;
};

using ChannelLinkResolverFn = std::function<QList<ChannelLinkPart>(const ChannelLinkRef &)>;

// qt keeps no class on an imported block, so the views find quotes and code blocks by its user state
namespace BlockMark {
inline constexpr int Quote = 1;
inline constexpr int Code = 2;
inline constexpr int QuoteInList = 4;
inline constexpr int QuoteLine = 8;

[[nodiscard]] inline bool isQuoted(int userState) { return userState > 0 && (userState & Quote); }
[[nodiscard]] inline bool isCode(int userState) { return userState > 0 && (userState & Code); }
[[nodiscard]] inline bool isQuotedInList(int userState) { return userState > 0 && (userState & QuoteInList); }
[[nodiscard]] inline bool isQuoteLine(int userState) { return userState > 0 && (userState & QuoteLine); }
} // namespace BlockMark

// and a spoiler's text by its title, which holds what the text's own tooltip would be after that
[[nodiscard]] QString spoilerTitle(int index);
[[nodiscard]] std::optional<int> spoilerIndexOf(const QString &title);
[[nodiscard]] QString tooltipOf(const QString &title);

// <t:...:R> says how long ago it is, which the html is too old for after a while
[[nodiscard]] bool holdsRelativeTimes(const QString &html);
[[nodiscard]] QString withCurrentRelativeTimes(QString html);

enum class HtmlLayout {
    Blocks,
    LargeEmoji,
    OneLine,
};

using RenderFn = std::function<QString(const QString &, const ParseState &, HtmlLayout)>;

class Parser
{
public:
    Parser();
    Parser(const Parser &) = delete;
    Parser &operator=(const Parser &) = delete;

    [[nodiscard]] QList<AstNode> parse(const QString &source, const ParseState &state = {}) const;
    QString toHtml(const QList<AstNode> &nodes, HtmlLayout htmlLayout = HtmlLayout::Blocks);

    void setUserResolver(UserResolverFn resolver);
    void setRoleResolver(RoleResolverFn resolver);
    void setChannelLinkResolver(ChannelLinkResolverFn resolver);
    void setTimeFormat(const MessageTimeFormat &format);

    static bool isEmojiOnly(const QList<AstNode> &nodes);
    static bool isSingleLink(const QList<AstNode> &nodes);
    // 354777.js, a message whose spoiler holds a link hides its embeds
    static bool spoilersALink(const QList<AstNode> &nodes);

private:
    void setupDefaultRules();
    void sortRules();

    [[nodiscard]] QHash<Snowflake, RoleMention> rolesMentionedIn(const QString &source, Snowflake sourceChannelId) const;
    [[nodiscard]] QList<AstNode> parseAll(const QString &source, ParseState state) const;
    [[nodiscard]] QList<AstNode> parseNested(QString source, ParseState state) const;
    [[nodiscard]] std::optional<AstNode> parseMaskedLink(const Capture &match, const NestedParseFn &nestedParse, const ParseState &state) const;

    QString toHtmlInternal(const QList<AstNode> &nodes, bool startsParent = true);
    [[nodiscard]] QString blockStateAttribute(int mark) const;
    [[nodiscard]] QString titleAttribute(const QString &tooltip = {}) const;
    [[nodiscard]] QString escapedText(const QString &text) const;
    QString blockQuoteHtml(const AstNode &node, const RenderChildrenFn &renderChildren);
    QString listHtml(const AstNode &node, const RenderChildrenFn &renderChildren);
    [[nodiscard]] QString customEmojiHtml(const AstNode &node) const;
    [[nodiscard]] QString mentionHtml(const AstNode &node) const;
    [[nodiscard]] QString roleMentionHtml(const AstNode &node) const;
    [[nodiscard]] QString channelMentionHtml(const AstNode &node) const;

private:
    // of the html being written
    int nextSpoilerIndex = 0;
    std::optional<int> spoilerBeingWritten;
    int quoteDepth = 0;
    bool quoteIsInList = false;
    bool writingFirstChild = false;
    HtmlLayout layout = HtmlLayout::Blocks;
    int listDepth = 0;

    QList<MarkdownRule> rules;
    QHash<QString, const MarkdownRule *> rulesByName;
    QHash<QChar, QList<const MarkdownRule *>> rulesByFirstCharacter;
    QList<const MarkdownRule *> rulesForAnyCharacter;
    UserResolverFn userResolver;
    RoleResolverFn roleResolver;
    ChannelLinkResolverFn channelLinkResolver;
    MessageTimeFormat timeFormat;
};

} // namespace Markdown
} // namespace Core
} // namespace Acheron
