#include "Parser.hpp"
#include "JsRegex.hpp"
#include "LinkTarget.hpp"
#include "Core/Emoji/UnicodeEmojiIndex.hpp"
#include "Discord/CdnUrls.hpp"

#include <QDateTime>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QStringList>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

namespace Acheron {
namespace Core {
namespace Markdown {

namespace {
constexpr int InlineEmojiCdnPx = 64;
constexpr int JumboEmojiCdnPx = 128;
constexpr int MaxParseDepth = 1000;
// twemoji draws wider than its font's size
constexpr int JumboEmojiFontPx = 41;

// simple-markdown's default orders, the official rules place theirs relative to these
namespace Order {
constexpr double Heading = 0;
constexpr double CodeBlock = 4;
constexpr double BlockQuote = 6;
constexpr double List = 7;
constexpr double Newline = 10;
constexpr double Paragraph = 11;
constexpr double Escape = 12;
constexpr double Autolink = 14;
constexpr double Mailto = 15;
constexpr double Url = 16;
constexpr double Link = 17;
constexpr double Em = 21;
constexpr double Strong = 21;
constexpr double U = 21;
constexpr double InlineCode = 23;
constexpr double Br = 24;
constexpr double Text = 25;
} // namespace Order
} // namespace

Parser::Parser()
{
    setupDefaultRules();
    sortRules();
}

static AstNode textNode(const QString &content)
{
    AstNode node;
    node.type = "text";
    node.content = content;
    return node;
}

// 919535.js rI: a node directly inside one of its own type gives up its children to it, and neighbouring texts join
static QList<AstNode> flattened(const QList<AstNode> &nodes, const QString &parentType)
{
    QList<AstNode> flat;
    const auto append = [&flat](const AstNode &node) {
        if (node.type == QLatin1String("text") && !flat.isEmpty() && flat.last().type == QLatin1String("text"))
            flat.last().content += node.content;
        else
            flat.append(node);
    };
    for (AstNode node : nodes) {
        if (node.type == QLatin1String("inlineCode"))
            node.children.clear();
        node.children = flattened(node.children, node.type == QLatin1String("list") ? QString() : node.type);
        if (node.type != parentType) {
            append(node);
            continue;
        }
        for (const AstNode &child : std::as_const(node.children))
            append(child);
    }
    return flat;
}

// 919535.js Ae: past 200 nodes the rest is dropped. returns whether anything was
static bool dropNodesPastLimit(QList<AstNode> &nodes, int &remaining)
{
    bool dropped = false;
    for (qsizetype i = 0; i < nodes.size(); ++i) {
        AstNode &node = nodes[i];
        if (node.type == QLatin1String("text"))
            continue;
        if (node.type != QLatin1String("listItem") && --remaining <= 0) {
            nodes.erase(nodes.begin() + i, nodes.end());
            return true;
        }
        // its content is a node as well there
        if (node.type == QLatin1String("channelMention") && --remaining <= 0)
            dropped = true;
        if (dropNodesPastLimit(node.children, remaining))
            dropped = true;
    }
    return dropped;
}

// styles in styles are the only thing that nests without a low limit
static bool couldNestDeeply(const QString &text)
{
    constexpr int StyleMarksForTheUsualStack = 128;
    return std::count_if(text.begin(), text.end(), [](QChar c) { return c == QLatin1Char('*') || c == QLatin1Char('_') || c == QLatin1Char('~') || c == QLatin1Char('|'); }) > StyleMarksForTheUsualStack;
}

static void runWithLargeStack(const std::function<void()> &work)
{
    constexpr uint StackSize = 64 * 1024 * 1024;
    const std::unique_ptr<QThread> thread(QThread::create(work));
    thread->setStackSize(StackSize);
    thread->start();
    thread->wait();
}

QHash<Snowflake, RoleMention> Parser::rolesMentionedIn(const QString &source, Snowflake sourceChannelId) const
{
    static const QRegularExpression mention(QStringLiteral(R"(<@&(\d+)>)"));
    QHash<Snowflake, RoleMention> roles;
    for (auto it = mention.globalMatch(source); it.hasNext();) {
        const QString id = it.next().captured(1);
        const Snowflake roleId(id.toULongLong());
        if (const auto role = roleResolver ? roleResolver(roleId, sourceChannelId) : RoleMention{ id })
            roles.insert(roleId, *role);
    }
    return roles;
}

QList<AstNode> Parser::parse(const QString &source, const ParseState &surface) const
{
    ParseState state = surface;
    state.knownRoles = rolesMentionedIn(source, state.sourceChannelId);
    if (!couldNestDeeply(source))
        return parseAll(source, state);
    QList<AstNode> nodes;
    runWithLargeStack([&] { nodes = parseAll(source, state); });
    return nodes;
}

QList<AstNode> Parser::parseAll(const QString &source, ParseState state) const
{
    static const QRegularExpression carriageReturns(QStringLiteral(R"(\r\n?)"));
    constexpr int NodeLimit = 200;

    QString text = source.isValidUtf16() ? source : QString::fromUtf8(source.toUtf8());
    text.replace(carriageReturns, QStringLiteral("\n"));
    text.remove(QLatin1Char('\f'));
    text.replace(QLatin1Char('\t'), QLatin1String("    "));

    state.prevCapture.clear();
    QList<AstNode> nodes = flattened(parseNested(text, state), QString());
    int remaining = NodeLimit;
    if (dropNodesPastLimit(nodes, remaining) && state.showSourceWhenTooComplex)
        return { textNode(source) };
    return nodes;
}

QList<AstNode> Parser::parseNested(QString source, ParseState state) const
{
    QList<AstNode> result;
    if (++state.parseDepth > MaxParseDepth) {
        if (!source.isEmpty())
            result.append(textNode(source));
        return result;
    }

    const auto nestedParse = [this](const QString &nested, const ParseState &nestedState) -> QList<AstNode> {
        return parseNested(nested, nestedState);
    };

    while (!source.isEmpty()) {
        const MarkdownRule *bestRule = nullptr;
        Capture bestCapture;
        double bestOrder = 1e5;
        double bestQuality = -1e5;

        // as simple-markdown: rules that name the first character go first, a tie keeps the first match
        const auto firstCharacterRules = rulesByFirstCharacter.constFind(source.at(0));
        const QList<const MarkdownRule *> *groups[] = { firstCharacterRules != rulesByFirstCharacter.constEnd() ? &firstCharacterRules.value() : nullptr, &rulesForAnyCharacter };
        for (const QList<const MarkdownRule *> *group : groups) {
            if (!group)
                continue;
            for (const MarkdownRule *rule : *group) {
                if (rule->order > bestOrder)
                    break;
                if (state.excludedRules.contains(rule->name))
                    continue;

                const Capture capture = rule->match(source, state);
                if (!capture.hasMatch())
                    continue;

                const double quality = rule->quality ? rule->quality(capture) : 0.0;
                if (rule->order < bestOrder || quality > bestQuality) {
                    bestRule = rule;
                    bestCapture = capture;
                    bestOrder = rule->order;
                    bestQuality = quality;
                }
            }
        }

        const QString captured = bestRule ? bestCapture.captured(0) : QString();
        if (captured.isEmpty()) {
            state.prevCapture = source.left(1);
            result.append(textNode(state.prevCapture));
            source.remove(0, 1);
            continue;
        }

        for (AstNode node : bestRule->parse(bestCapture, nestedParse, state)) {
            if (node.type.isEmpty())
                node.type = bestRule->name;
            result.append(node);
        }
        state.prevCapture = captured;
        source.remove(0, captured.length());
    }

    return result;
}

static const QString SpoilerTitlePrefix = QStringLiteral("spoiler:");

QString spoilerTitle(int index)
{
    return SpoilerTitlePrefix + QString::number(index);
}

std::optional<int> spoilerIndexOf(const QString &title)
{
    if (!title.startsWith(SpoilerTitlePrefix))
        return std::nullopt;
    bool ok = false;
    const int index = title.mid(SpoilerTitlePrefix.size()).section(QLatin1Char('\n'), 0, 0).toInt(&ok);
    return ok ? std::optional<int>(index) : std::nullopt;
}

QString tooltipOf(const QString &title)
{
    return spoilerIndexOf(title) ? title.section(QLatin1Char('\n'), 1) : title;
}

static bool isBlockNode(const AstNode &node)
{
    static const QSet<QString> blockTypes = { "blockQuote", "codeBlock", "heading", "subtext", "list", "paragraph" };
    return blockTypes.contains(node.type);
}

// the official html is pre-wrap, where a newline that ends a block draws nothing. a <br> there leaves a blank line in qt
static QString dropLineBreaksEndingBlocks(QString html)
{
    static const QRegularExpression endingBreak(R"(<br>((?:</(?:strong|em|u|s|span|a)>)*)(?=(?:<(?:strong|em|u|s|span|a)(?: [^>]*)?>)*<(?:blockquote|ul|ol|li|p|div)[ >]|</(?:blockquote|ul|ol|li|p|div)>|\z))");
    return html.replace(endingBreak, QStringLiteral("\\1"));
}

QString Parser::toHtml(const QList<AstNode> &nodes, HtmlLayout htmlLayout)
{
    nextSpoilerIndex = 0;
    spoilerBeingWritten.reset();
    quoteDepth = 0;
    listDepth = 0;
    layout = htmlLayout;
    return dropLineBreaksEndingBlocks(toHtmlInternal(nodes));
}

QString Parser::blockStateAttribute(int mark) const
{
    if (quoteDepth > 0)
        mark |= quoteIsInList ? BlockMark::Quote | BlockMark::QuoteInList : BlockMark::Quote;
    return mark ? QStringLiteral(" style=\"-qt-user-state: %1\"").arg(mark) : QString();
}

// 354777.js s, which messages get large emoji
bool Parser::isEmojiOnly(const QList<AstNode> &nodes)
{
    constexpr int MaxLargeEmojis = 30;
    int emojis = 0;
    for (const AstNode &node : nodes) {
        if (node.type == QLatin1String("emoji") || node.type == QLatin1String("customEmoji"))
            ++emojis;
        else if (node.type != QLatin1String("text") || !trimmedLikeJs(node.content).isEmpty())
            return false;
    }
    return emojis > 0 && emojis <= MaxLargeEmojis;
}

static bool isLinkNode(const AstNode &node)
{
    return node.type == QLatin1String("link") || node.type == QLatin1String("attachmentLink");
}

bool Parser::isSingleLink(const QList<AstNode> &nodes)
{
    return nodes.size() == 1 && isLinkNode(nodes.first());
}

static bool containsNode(const QList<AstNode> &nodes, const std::function<bool(const AstNode &)> &matches)
{
    return std::any_of(nodes.begin(), nodes.end(), [&](const AstNode &node) { return matches(node) || containsNode(node.children, matches); });
}

bool Parser::spoilersALink(const QList<AstNode> &nodes)
{
    return containsNode(nodes, [](const AstNode &node) { return node.type == "spoiler" && containsNode(node.children, isLinkNode); });
}

QString Parser::escapedText(const QString &text) const
{
    static const QRegularExpression lineBreak(QStringLiteral(R"( *\n\s*)"));
    if (layout == HtmlLayout::OneLine)
        return QString(text).replace(lineBreak, QStringLiteral(" ")).toHtmlEscaped();
    return text.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>"));
}

static QString mentionIconHtml(const QString &icon)
{
    return QStringLiteral("<img src=\"acheron-icon:mention-%1\" width=\"14\" height=\"14\" style=\"vertical-align: middle\" />").arg(icon);
}

static QString textOf(const QList<AstNode> &nodes)
{
    QString text;
    for (const AstNode &node : nodes)
        text += node.children.isEmpty() ? node.content : textOf(node.children);
    return text;
}

// 665911.js
static QString linkTooltip(const AstNode &link)
{
    constexpr int MaxLength = 1024;
    const QString target = link.attributes["href"].toString();
    QString tooltip = link.attributes["title"].toString();
    if (tooltip.isEmpty())
        tooltip = textOf(link.children);
    if (tooltip == target)
        return tooltip;

    const QString shownTarget = QStringLiteral("\n\n(%1)").arg(target);
    if (tooltip.size() + shownTarget.size() > MaxLength)
        tooltip = tooltip.left(std::max<qsizetype>(0, MaxLength - shownTarget.size() - 3)).trimmed() + QStringLiteral("...");
    return tooltip + shownTarget;
}

static Snowflake snowflakeOf(const QVariant &id)
{
    return id.isValid() ? Snowflake(id.toULongLong()) : Snowflake();
}

QString Parser::toHtmlInternal(const QList<AstNode> &nodes, bool startsParent)
{
    const auto renderChildren = [this](const QList<AstNode> &children) { return toHtmlInternal(children); };
    QString html;
    for (qsizetype i = 0; i < nodes.size(); ++i) {
        const AstNode &node = nodes[i];
        const MarkdownRule *rule = rulesByName.value(node.type);
        writingFirstChild = startsParent && i == 0;
        html += rule && rule->html ? rule->html(node, renderChildren) : escapedText(node.content);
    }
    return html;
}

// a spoiler is found by its text's title, so a tooltip inside one goes behind the spoiler's
QString Parser::titleAttribute(const QString &tooltip) const
{
    QString title = tooltip;
    if (spoilerBeingWritten)
        title = spoilerTitle(*spoilerBeingWritten) + (tooltip.isEmpty() ? QString() : QLatin1Char('\n') + tooltip);
    return title.isEmpty() ? QString() : QStringLiteral(" title=\"%1\"").arg(title.toHtmlEscaped());
}

QString Parser::blockQuoteHtml(const AstNode &node, const RenderChildrenFn &renderChildren)
{
    if (quoteDepth++ == 0)
        quoteIsInList = listDepth > 0;
    const QString attribute = blockStateAttribute(0);
    // qt drops the quote's margin and state from text that follows a block in it, so each run of text gets a paragraph
    QString inner;
    QList<AstNode> textRun;
    const auto finishTextRun = [&] {
        if (!textRun.isEmpty())
            inner += QStringLiteral("<p class=\"quoteline\"%1>%2</p>").arg(blockStateAttribute(BlockMark::QuoteLine), renderChildren(textRun));
        textRun.clear();
    };
    for (const AstNode &child : node.children) {
        if (!isBlockNode(child)) {
            textRun.append(child);
            continue;
        }
        finishTextRun();
        inner += toHtmlInternal({ child }, inner.isEmpty());
    }
    finishTextRun();
    --quoteDepth;
    return QStringLiteral("<blockquote%1>%2</blockquote>").arg(attribute, inner);
}

QString Parser::listHtml(const AstNode &node, const RenderChildrenFn &renderChildren)
{
    const bool ordered = node.attributes["ordered"].toBool();
    const qint64 start = node.attributes["start"].toLongLong();
    ++listDepth;
    const auto leaveList = qScopeGuard([this] { --listDepth; });
    if (layout == HtmlLayout::OneLine) {
        QString line;
        for (qsizetype i = 0; i < node.children.size(); ++i) {
            const QString bullet = ordered ? QStringLiteral("%1. ").arg(start + i) : QString(QChar(listDepth > 1 ? 0x25E6 : 0x2022)) + QLatin1Char(' ');
            line += bullet + renderChildren(node.children[i].children) + QChar(0x2002);
        }
        return line;
    }
    QString items;
    if (!ordered) {
        for (const AstNode &item : node.children)
            items += QStringLiteral("<li%1>%2</li>").arg(blockStateAttribute(0), renderChildren(item.children));
        return QStringLiteral("<ul>%1</ul>").arg(items);
    }

    // the longest number decides the indent
    const qsizetype digits = QString::number(start + node.children.size() - 1).size();
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    for (const AstNode &item : node.children)
        items += QStringLiteral("<li%1>%2</li>").arg(blockStateAttribute(0), renderChildren(item.children));
    return QStringLiteral("<ol start=\"%1\" class=\"digits%2\">%3</ol>").arg(start).arg(digits).arg(items);
#else
    // qt before 6.6 ignores <ol start>
    for (qsizetype i = 0; i < node.children.size(); ++i)
        items += QStringLiteral("<li class=\"digits%1\"%2>%3. %4</li>").arg(digits).arg(blockStateAttribute(0)).arg(start + i).arg(renderChildren(node.children[i].children));
    return QStringLiteral("<ul class=\"numbered digits%1\">%2</ul>").arg(digits).arg(items);
#endif
}

QString Parser::customEmojiHtml(const AstNode &node) const
{
    const QUrl url = Discord::Cdn::emoji(Snowflake(node.content.toULongLong()), layout == HtmlLayout::LargeEmoji ? JumboEmojiCdnPx : InlineEmojiCdnPx, node.attributes["animated"].toBool());
    return QStringLiteral("<img src=\"%1\" alt=\":%2:\" width=\"%3\" height=\"%3\" style=\"vertical-align: middle;\" />")
            .arg(url.toString().toHtmlEscaped(), node.attributes["name"].toString().toHtmlEscaped())
            .arg(layout == HtmlLayout::LargeEmoji ? JumboEmojiPx : InlineEmojiPx);
}

QString Parser::mentionHtml(const AstNode &node) const
{
    static const QRegularExpression looksLikeAUserId(QStringLiteral(R"(\A\d{17,19}\z)"));
    const QString id = node.attributes["userId"].toString();
    if (id.isEmpty())
        return QStringLiteral("<span class=\"mention\">%1</span>").arg(node.content.toHtmlEscaped());

    const QString name = userResolver ? userResolver(Snowflake(id.toULongLong()), snowflakeOf(node.attributes["sourceChannelId"])) : id;
    QString shown = QLatin1Char('@') + name;
    if (name.isEmpty())
        shown = looksLikeAUserId.match(id).hasMatch() ? QStringLiteral("@unknown-user") : node.content;
    return QStringLiteral("<a href=\"acheron://user/%1\" class=\"mention\">%2</a>").arg(id, shown.toHtmlEscaped());
}

QString Parser::roleMentionHtml(const AstNode &node) const
{
    const int color = node.attributes["color"].toInt();
    QString style;
    if (color != 0)
        style = QStringLiteral(" style=\"color: #%1; background-color: rgba(%2, %3, %4, 0.1);\"")
                        .arg(color, 6, 16, QLatin1Char('0'))
                        .arg((color >> 16) & 0xFF)
                        .arg((color >> 8) & 0xFF)
                        .arg(color & 0xFF);
    return QStringLiteral("<span class=\"mention\"%1>@%2</span>").arg(style, node.attributes["name"].toString().toHtmlEscaped());
}

QString Parser::channelMentionHtml(const AstNode &node) const
{
    const Snowflake channelId(node.content.toULongLong());
    const QString url = node.attributes["href"].toString();
    QList<ChannelLinkPart> parts;
    if (channelLinkResolver)
        parts = channelLinkResolver({ snowflakeOf(node.attributes["guildId"]), channelId, snowflakeOf(node.attributes["messageId"]), snowflakeOf(node.attributes["sourceChannelId"]), snowflakeOf(node.attributes["parentId"]) });
    if (parts.size() == 1 && parts[0].plain)
        return parts[0].text.toHtmlEscaped();
    if (parts.isEmpty())
        return url.isEmpty() ? QStringLiteral("#unknown-channel") : QStringLiteral("<a href=\"%1\">%1</a>").arg(url.toHtmlEscaped());

    QString inner;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        if (i > 0)
            inner += mentionIconHtml("chevron");
        if (!parts[i].icon.isEmpty())
            inner += mentionIconHtml(parts[i].icon);
        const QString text = parts[i].text.toHtmlEscaped();
        inner += parts[i].italic ? QStringLiteral("<i>%1</i>").arg(text) : text;
    }
    const QString target = url.isEmpty() ? QStringLiteral("acheron://channel/%1").arg(channelId.toString()) : url;
    return QStringLiteral("<a href=\"%1\" class=\"mention\">%2</a>").arg(target.toHtmlEscaped(), inner);
}

void Parser::setUserResolver(UserResolverFn resolver)
{
    userResolver = std::move(resolver);
}

void Parser::setRoleResolver(RoleResolverFn resolver)
{
    roleResolver = std::move(resolver);
}

void Parser::setChannelLinkResolver(ChannelLinkResolverFn resolver)
{
    channelLinkResolver = std::move(resolver);
}

void Parser::setTimeFormat(const MessageTimeFormat &format)
{
    timeFormat = format;
}

static Capture matchAtStart(const QRegularExpression &regex, const QString &source)
{
    // parse() already made sure it is valid utf-16
    return regex.match(source, 0, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption | QRegularExpression::DontCheckSubjectStringMatchOption);
}

static MatchFn anyScopeRegex(const QString &pattern)
{
    return [regex = jsRegex(pattern)](const QString &source, const ParseState &) -> Capture { return matchAtStart(regex, source); };
}

static MatchFn inlineRegex(const QString &pattern)
{
    return [match = anyScopeRegex(pattern)](const QString &source, const ParseState &state) -> Capture { return state.isInline ? match(source, state) : Capture(); };
}

static MatchFn blockRegex(const QString &pattern)
{
    return [match = anyScopeRegex(pattern)](const QString &source, const ParseState &state) -> Capture { return state.isInline ? Capture() : match(source, state); };
}

static Capture wholeMatch(const QString &text)
{
    static const QRegularExpression whole = jsRegex(QStringLiteral(R"(^([\s\S]*))"));
    return whole.match(text);
}

static QString unescapeUrl(QString url)
{
    static const QRegularExpression escaped = jsRegex(QStringLiteral(R"(\\([^0-9A-Za-z\s]))"));
    return url.replace(escaped, QStringLiteral("\\1"));
}

static AstNode linkNode(const QList<AstNode> &content, const QString &target)
{
    AstNode node;
    node.type = QStringLiteral("link");
    node.children = content;
    node.attributes["href"] = target;
    return node;
}

// 605275.js es, for <url> and a bare url
static AstNode linkTargetNode(const QString &target)
{
    const std::optional<LinkTarget> checked = checkedLinkTarget(target);
    return checked ? linkNode({ textNode(checked->shown) }, checked->target) : textNode(target);
}

static QString trimUnbalancedTrailingParens(QString url)
{
    int searchFrom = 0;
    for (int i = url.length() - 1; i >= 0 && url.at(i) == QLatin1Char(')'); --i) {
        int open = url.indexOf(QLatin1Char('('), searchFrom);
        if (open == -1) {
            url.chop(1);
            break;
        }
        searchFrom = open + 1;
    }
    return url;
}

// the regex takes forever to find out there isn't one
static bool hasClosingBackticks(const QString &source)
{
    qsizetype opening = 0;
    while (opening < source.size() && source.at(opening) == QLatin1Char('`'))
        ++opening;
    qsizetype run = 0;
    for (qsizetype i = opening; i <= source.size(); ++i) {
        if (i < source.size() && source.at(i) == QLatin1Char('`')) {
            ++run;
            continue;
        }
        if (run > 0 && run <= opening)
            return true;
        run = 0;
    }
    return false;
}

static bool startsLine(const QString &prevCapture)
{
    return prevCapture.isEmpty() || prevCapture.endsWith(QLatin1Char('\n'));
}

static MatchFn lineRegex(const QString &pattern, bool ParseState::*allowed)
{
    return [match = anyScopeRegex(pattern), allowed](const QString &source, const ParseState &state) -> Capture { return state.*allowed && startsLine(state.prevCapture) ? match(source, state) : Capture(); };
}

// 873879.js
static const QString ListBullet = QStringLiteral(R"((?:[*-]|\d+\.))");
static constexpr int MaxListLevel = 11;

static Capture matchList(const QString &source, const ParseState &state)
{
    static const QRegularExpression list = jsRegex(QStringLiteral(R"(^( *)(%1) [\s\S]+?(?:\n(?! )(?!\1%1 )|$))").arg(ListBullet));
    static const QRegularExpression listAfterNewline = jsRegex(QStringLiteral(R"(^\n( *)(%1) [\s\S]+?(?:\n(?! )(?!\1%1 )|$))").arg(ListBullet));
    static const QRegularExpression endsInBlankLine = jsRegex(QStringLiteral(R"(\n *$)"));
    static const QRegularExpression lineSoFar = jsRegex(QStringLiteral(R"((?:^|\n)( *)$)"));

    if (!state.allowList || state.listLevel >= MaxListLevel)
        return {};

    const QString &prev = state.prevCapture;
    if (source.startsWith(QLatin1Char('\n')))
        return prev.isEmpty() || endsInBlankLine.match(prev).hasMatch() ? Capture() : matchAtStart(listAfterNewline, source);

    const Capture line = lineSoFar.match(prev);
    const bool onlySpacesBefore = line.capturedLength(0) > 0 && !line.captured(0).startsWith(QLatin1Char('\n'));
    return line.hasMatch() && !onlySpacesBefore ? matchAtStart(list, source) : Capture();
}

static qint64 orderedListStart(const QString &bullet)
{
    constexpr qint64 MaxStart = 1000000000;
    bool ok = false;
    const qint64 number = bullet.chopped(1).toLongLong(&ok);
    return ok ? std::clamp<qint64>(number, 1, MaxStart) : MaxStart;
}

static AstNode parseList(const Capture &match, const NestedParseFn &nestedParse, const ParseState &state)
{
    static const QRegularExpression firstBullet = jsRegex(QStringLiteral(R"(^( *)(%1) +)").arg(ListBullet));
    static const QRegularExpression leadingNewline = jsRegex(QStringLiteral(R"(^\n)"));
    static const QRegularExpression trailingBlankLines = jsRegex(QStringLiteral(R"(\n{2,}$)"));
    static const QRegularExpression trailingNewline = jsRegex(QStringLiteral(R"( *\n$)"));
    static const QRegularExpression trailingWhitespace = jsRegex(QStringLiteral(R"(\n+\s*$)"));

    const QString bullet = match.captured(2);
    const bool ordered = bullet.size() > 1;

    QString list = match.captured(0);
    list.replace(leadingNewline, QString());
    list.replace(trailingBlankLines, QStringLiteral("\n"));

    const Capture first = firstBullet.match(list);
    const int prefixLength = int(first.capturedLength(0));
    const int indent = int(first.capturedLength(1));
    const QString itemIndent = QStringLiteral(" {%1,%2}").arg(indent).arg(indent + 1);
    const QRegularExpression itemPattern = jsRegex(QStringLiteral(R"((%1)(%2) +[^\n]*(?:\n(?!%1%2 )[^\n]*)*(\n|$))").arg(itemIndent, ListBullet), QRegularExpression::MultilineOption);
    const QRegularExpression continuationIndent = jsRegex(QStringLiteral("^ {1,%1}").arg(std::max(prefixLength, 1)), QRegularExpression::MultilineOption);

    QStringList itemSources;
    for (auto it = itemPattern.globalMatch(list); it.hasNext();)
        itemSources.append(it.next().captured(0));

    AstNode node;
    node.attributes["ordered"] = ordered;
    if (ordered)
        node.attributes["start"] = orderedListStart(bullet);

    bool previousWasLoose = false;
    for (qsizetype i = 0; i < itemSources.size(); ++i) {
        QString item = itemSources[i];
        item.replace(firstBullet, QString());
        item.replace(continuationIndent, QString());

        const bool loose = item.contains(QLatin1String("\n\n")) || (i == itemSources.size() - 1 && previousWasLoose);
        previousWasLoose = loose;
        item.replace(trailingNewline, loose ? QStringLiteral("\n\n") : QString());

        ParseState itemState = state;
        itemState.isInline = !loose;
        itemState.allowHeading = false;
        itemState.listLevel = state.listLevel + 1;

        AstNode itemNode;
        itemNode.type = QStringLiteral("listItem");
        itemNode.children = nestedParse(item, itemState);
        for (AstNode &child : itemNode.children)
            if (child.type == QLatin1String("text"))
                child.content.replace(trailingWhitespace, QString());
        node.children.append(itemNode);
    }
    return node;
}

static AstNode parseBlockQuote(const Capture &match, const NestedParseFn &nestedParse, const ParseState &state)
{
    static const QRegularExpression multiLineMarker = jsRegex(QStringLiteral(R"(^ *>>> ?)"));
    static const QRegularExpression lineMarker = jsRegex(QStringLiteral(R"(^ *> ?)"), QRegularExpression::MultilineOption);

    QString quoted = match.captured(0);
    const bool multiLine = multiLineMarker.match(quoted).hasMatch();
    quoted.replace(multiLine ? multiLineMarker : lineMarker, QString());

    ParseState quoteState = state;
    quoteState.inQuote = true;
    if (!multiLine)
        quoteState.isInline = true;

    AstNode node;
    node.children = nestedParse(quoted, quoteState);
    if (node.children.isEmpty())
        node.children.append(textNode(QStringLiteral(" ")));
    return node;
}

// 694403.js: the node types a masked link's text and title may hold, the text only has emoji in a webhook's message
static const QSet<QString> LinkTextTypes = { "text", "u", "strong", "em", "s", "inlineCode", "spoiler", "br", "timestamp" };
static const QSet<QString> LinkBlockTypes = { "list", "heading", "blockQuote", "subtext" };
static const QSet<QString> LinkEmojiTypes = { "emoji", "customEmoji" };

static bool onlyHoldsTypes(const QList<AstNode> &nodes, const QSet<QString> &allowed, const QSet<QString> &alsoInCode = {})
{
    return std::all_of(nodes.begin(), nodes.end(), [&](const AstNode &node) {
        if (!allowed.contains(node.type))
            return false;
        if (node.type == QLatin1String("inlineCode"))
            return onlyHoldsTypes(node.children, allowed + alsoInCode);
        // the official check never looks into a list's items
        return node.type == QLatin1String("list") || onlyHoldsTypes(node.children, allowed);
    });
}

static QString linkPlainText(const QList<AstNode> &nodes)
{
    QString text;
    for (const AstNode &node : nodes) {
        if (node.type == QLatin1String("text") || node.type == QLatin1String("inlineCode") || node.type == QLatin1String("emoji"))
            text += node.content;
        else if (node.type == QLatin1String("customEmoji"))
            text += QLatin1Char(':') + node.attributes["name"].toString() + QLatin1Char(':');
        else if (node.type == QLatin1String("br"))
            text += QLatin1Char('\n');
        else if (node.type == QLatin1String("timestamp"))
            text += QStringLiteral("<timestamp>");
        else if (LinkBlockTypes.contains(node.type))
            text += QStringLiteral("<%1Content>").arg(node.type);
        else
            text += linkPlainText(node.children);
    }
    return text;
}

static bool exceedsLinkNesting(const QString &source)
{
    int brackets = 0;
    int parens = 0;
    int deepCharacters = 0;
    for (const QChar c : source) {
        if (brackets >= 2) {
            if (++deepCharacters > 100)
                return true;
        } else {
            deepCharacters = 0;
        }
        if (c == QLatin1Char(')')) {
            parens = 0;
            continue;
        }
        if (c == QLatin1Char('[')) {
            if (++brackets > 10)
                return true;
        } else if (c == QLatin1Char(']')) {
            if (brackets > 0)
                brackets--;
        } else if (c != QLatin1Char('(')) {
            continue;
        }
        if (++parens > 200)
            return true;
    }
    return false;
}

// 694403.js, nothing when the whole thing stays text
std::optional<AstNode> Parser::parseMaskedLink(const Capture &match, const NestedParseFn &nestedParse, const ParseState &state) const
{
    const QString rawText = match.captured(1);
    const QString rawTarget = match.captured(2);
    const QString rawTitle = match.captured(3);

    if (state.foundNestedMaskedLink) {
        *state.foundNestedMaskedLink = true;
        return std::nullopt;
    }
    if (isSuspiciousLinkTarget(rawTarget))
        return std::nullopt;

    const QString visibleText = withoutInvisibleCharacters(rawText);
    const QString plainText = withoutUrlLookalikes(visibleText);
    const QString visibleTitle = withoutInvisibleCharacters(rawTitle);
    if (trimmedLikeJs(rawTarget).isEmpty() || trimmedLikeJs(plainText).isEmpty())
        return std::nullopt;
    const std::optional<LinkTarget> target = checkedLinkTarget(unescapeUrl(rawTarget));
    if (!target || holdsDiscordLink(withoutUrlLookalikes(rawTitle)))
        return std::nullopt;

    bool foundNestedMaskedLink = false;
    ParseState contentState = state;
    contentState.allowEscape = false;
    contentState.parseInlineCodeContent = true;
    ParseState checkState = contentState;
    checkState.foundNestedMaskedLink = &foundNestedMaskedLink;

    const QSet<QString> textTypes = state.allowEmojiLinks ? LinkTextTypes + LinkEmojiTypes : LinkTextTypes;
    const QSet<QString> checkedTypes = textTypes + LinkBlockTypes;
    const QSet<QString> inCode = { QStringLiteral("emoji") };

    const QList<AstNode> textNodes = nestedParse(plainText, checkState);
    const QList<AstNode> titleNodes = nestedParse(withoutUrlLookalikes(visibleTitle), checkState);
    if (foundNestedMaskedLink || !onlyHoldsTypes(textNodes, checkedTypes, inCode) || !onlyHoldsTypes(titleNodes, LinkTextTypes + LinkEmojiTypes + LinkBlockTypes))
        return std::nullopt;

    const QString shownText = linkPlainText(textNodes);
    if (trimmedLikeJs(shownText).isEmpty() || holdsDiscordLink(shownText))
        return std::nullopt;
    if (shownText != plainText) {
        if (holdsDiscordLink(plainText))
            return std::nullopt;
        const QList<AstNode> shownNodes = nestedParse(shownText, checkState);
        if (foundNestedMaskedLink || !onlyHoldsTypes(shownNodes, checkedTypes + inCode))
            return std::nullopt;
    }

    // the text is parsed again with only the rules for those types
    for (const MarkdownRule &rule : std::as_const(rules))
        if (!textTypes.contains(rule.name))
            contentState.excludedRules.insert(rule.name);
    contentState.prevCapture.clear();

    AstNode link = linkNode(nestedParse(visibleText, contentState), target->target);
    link.attributes["title"] = visibleTitle;
    return link;
}

// 605275.js w, k and F: a channel or message link, <#id> is one without a message
static AstNode channelNode(const QString &guildId, const QString &channelId, const QString &messageId, const QString &url, const ParseState &state)
{
    AstNode node;
    node.type = QStringLiteral("channelMention");
    node.content = channelId;
    if (!guildId.isEmpty() && guildId != QLatin1String("@me"))
        node.attributes["guildId"] = guildId;
    if (!messageId.isEmpty())
        node.attributes["messageId"] = messageId;
    if (!url.isEmpty())
        node.attributes["href"] = url;
    node.attributes["sourceChannelId"] = QVariant::fromValue(quint64(state.sourceChannelId));
    return node;
}

// 7584.js A, what that client takes for one character
static const QString CombiningMark = QStringLiteral(R"([\x{300}-\x{36F}\x{FE20}-\x{FE2F}\x{20D0}-\x{20FF}])");
static const QString AstralCharacter = QStringLiteral(R"((?:[\x{1F1E6}-\x{1F1FF}]{2}|[\x{10000}-\x{10FFFF}]))");
static const QString CharacterTail = QStringLiteral(R"([\x{FE0E}\x{FE0F}]?(?:%1|[\x{1F3FB}-\x{1F3FF}])?(?:\x{200D}(?:[\x{0}-\x{FFFF}]|%2)[\x{FE0E}\x{FE0F}]?(?:%1|[\x{1F3FB}-\x{1F3FF}])?)*)").arg(CombiningMark, AstralCharacter);

// 7584.js P, where a text holds unicode emoji the official client knows
static QList<AstNode> splitEmoji(const QString &text)
{
    static const QRegularExpression mayHoldEmoji(QStringLiteral(R"([\x{10000}-\x{10FFFF}\x{300}-\x{36F}\x{200D}\x{20D0}-\x{20FF}\x{231A}\x{231B}\x{23E9}-\x{23EC}\x{23F0}\x{23F3}\x{25FD}\x{25FE}\x{2614}\x{2615}\x{2648}-\x{2653}\x{267F}\x{2693}\x{26A1}\x{26A7}\x{26AA}\x{26AB}\x{26BD}\x{26BE}\x{26C4}\x{26C5}\x{26CE}\x{26D4}\x{26EA}\x{26F2}\x{26F3}\x{26F5}\x{26FA}\x{26FD}\x{2705}\x{270A}\x{270B}\x{2728}\x{274C}\x{274E}\x{2753}-\x{2755}\x{2757}\x{2795}-\x{2797}\x{27B0}\x{27BF}\x{2B1B}\x{2B1C}\x{2B50}\x{2B55}\x{FE0E}\x{FE0F}\x{FE20}-\x{FE2F}])"));
    static const QRegularExpression character(QStringLiteral(R"([\x{1F3FB}-\x{1F3FF}](?=[\x{1F3FB}-\x{1F3FF}])|(?:[\x{0}-\x{FFFF}]%1?|%2)%3)").arg(CombiningMark, AstralCharacter, CharacterTail));
    static const QRegularExpression tagLetter(QStringLiteral(R"(\A[\x{E0061}-\x{E007A}]\z)"));
    static const QString blackFlag = QString::fromUcs4(U"\U0001F3F4");
    static const QString tagEnd = QString::fromUcs4(U"\U000E007F");

    if (!mayHoldEmoji.match(text).hasMatch())
        return { textNode(text) };

    QList<AstNode> nodes;
    const auto append = [&nodes](const QString &piece) {
        const UnicodeEmoji *emoji = UnicodeEmojiIndex::instance().bySurrogate(piece);
        if (!emoji && !nodes.isEmpty() && nodes.last().type == QLatin1String("text")) {
            nodes.last().content += piece;
            return;
        }
        AstNode node = textNode(piece);
        if (emoji) {
            node.type = QStringLiteral("emoji");
            node.attributes["name"] = UnicodeEmojiIndex::primaryName(*emoji);
        }
        nodes.append(node);
    };

    // a flag of a region is a black flag, letters as tags and an end tag
    QString flag;
    for (auto it = character.globalMatch(text); it.hasNext();) {
        QString piece = it.next().captured(0);
        if (!flag.isEmpty()) {
            if (piece == tagEnd) {
                piece = flag + piece;
            } else if (tagLetter.match(piece).hasMatch()) {
                flag += piece;
                continue;
            } else {
                append(flag);
            }
            flag.clear();
        } else if (piece == blackFlag) {
            flag = piece;
            continue;
        }
        append(piece);
    }
    if (!flag.isEmpty())
        append(flag);
    return nodes;
}

static HtmlOutputFn wrappedIn(const QString &tag)
{
    return [tag](const AstNode &node, const RenderChildrenFn &renderChildren) { return QStringLiteral("<%1>%2</%1>").arg(tag, renderChildren(node.children)); };
}

static HtmlOutputFn pill(const QString &prefix = {})
{
    return [prefix](const AstNode &node, const RenderChildrenFn &) { return QStringLiteral("<span class=\"mention\">%1</span>").arg((prefix + node.content).toHtmlEscaped()); };
}

static QString lineBreakHtml(const AstNode &, const RenderChildrenFn &)
{
    return QStringLiteral("<br>");
}

static const QString RelativeTimeStart = QStringLiteral("<!--relative:");

static QString relativeTimeHtml(const QString &seconds)
{
    return QStringLiteral("%1%2-->%3<!---->").arg(RelativeTimeStart, seconds, MessageTimeFormat::relativeTime(QDateTime::fromMSecsSinceEpoch(seconds.toLongLong() * 1000), QDateTime::currentDateTime()));
}

bool holdsRelativeTimes(const QString &html)
{
    return html.contains(RelativeTimeStart);
}

QString withCurrentRelativeTimes(QString html)
{
    static const QRegularExpression relativeTime(QStringLiteral(R"(<!--relative:(-?\d+)-->[^<]*<!---->)"));
    if (!holdsRelativeTimes(html))
        return html;
    for (auto match = relativeTime.match(html); match.hasMatch(); match = relativeTime.match(html, match.capturedStart() + 1))
        html.replace(match.capturedStart(), match.capturedLength(), relativeTimeHtml(match.captured(1)));
    return html;
}

static QList<AstNode> parseAsIs(const Capture &match, const NestedParseFn &, const ParseState &)
{
    AstNode node;
    node.content = match.captured(0);
    return { node };
}

static ParseFn parseInline(int group)
{
    return [group](const Capture &match, const NestedParseFn &nestedParse, ParseState state) -> QList<AstNode> {
        state.isInline = true;
        AstNode node;
        node.children = nestedParse(match.captured(group), state);
        return { node };
    };
}

static QualityFn lengthAnd(double advantage)
{
    return [advantage](const Capture &match) { return double(match.capturedLength(0)) + advantage; };
}

void Parser::setupDefaultRules()
{
    rules.append({ .name = "heading",
                   .order = Order::Heading,
                   .firstCharacters = " #",
                   .match = lineRegex(R"(^ *(#{1,3})(?:\s+)((?!\s*#{1,3}\s)[^\n]+?)#*\s*(?:\n|$))", &ParseState::allowHeading),
                   .parse = [](const Capture &match, const NestedParseFn &nestedParse, ParseState state) -> QList<AstNode> {
                       state.isInline = true;
                       AstNode node;
                       node.attributes["level"] = int(match.capturedLength(1));
                       node.children = nestedParse(trimmedLikeJs(match.captured(2)), state);
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &renderChildren) -> QString {
                       if (layout == HtmlLayout::OneLine)
                           return QStringLiteral("<span style=\"font-weight: 600\">%1</span>").arg(renderChildren(node.children)) + QChar(0x2003);
                       const int level = node.attributes["level"].toInt();
                       // a stand-in for h1:first-child, which qt's css doesn't know
                       const QString position = writingFirstChild ? QStringLiteral(" first") : QString();
                       // not a real <h1>, qt sizes those on its own
                       return QStringLiteral("<p class=\"h%1%2\"%3>%4</p>").arg(level).arg(position, blockStateAttribute(0), renderChildren(node.children));
                   } });

    rules.append({ .name = "subtext",
                   .order = Order::Heading,
                   .firstCharacters = "-",
                   .match = lineRegex(R"(^ *-# +((?!-#)[^\n]+)(?:\n|$))", &ParseState::allowSubtext),
                   .parse = [](const Capture &match, const NestedParseFn &nestedParse, ParseState state) -> QList<AstNode> {
                       state.isInline = true;
                       state.allowSubtext = false;
                       AstNode node;
                       node.children = nestedParse(trimmedLikeJs(match.captured(1)), state);
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &renderChildren) -> QString {
                       if (layout == HtmlLayout::OneLine)
                           return renderChildren(node.children) + QLatin1Char(' ');
                       return QStringLiteral("<p class=\"subtext\"%1>%2</p>").arg(blockStateAttribute(0), renderChildren(node.children));
                   } });

    const MatchFn matchCodeBlock = anyScopeRegex(R"(^```(?:([a-zA-Z0-9_+\-.#]+?)\n)?\n*([^\n][^]*?)\n*```)");
    rules.append({ .name = "codeBlock",
                   .order = Order::CodeBlock,
                   .firstCharacters = "`",
                   .match = matchCodeBlock,
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> {
                       AstNode node;
                       node.content = match.captured(2);
                       node.attributes["lang"] = match.captured(1);
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &) -> QString {
                       return QStringLiteral("<p class=\"codeblock\"%1>%2</p>").arg(blockStateAttribute(BlockMark::Code), escapedText(node.content));
                   } });

    rules.append({ .name = "customEmoji",
                   .order = Order::CodeBlock,
                   .firstCharacters = "<",
                   .match = anyScopeRegex(R"(^<(a)?:(\w+):(\d+)>)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> {
                       AstNode node;
                       node.content = match.captured(3);
                       node.attributes["name"] = match.captured(2);
                       node.attributes["animated"] = match.capturedLength(1) > 0;
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &) { return customEmojiHtml(node); } });

    rules.append({ .name = "blockQuote",
                   .order = Order::BlockQuote,
                   .firstCharacters = " >",
                   .match = [match = anyScopeRegex(R"(^( *>>> +([\s\S]*))|^( *>(?!>>) +[^\n]*(\n *>(?!>>) +[^\n]*)*\n?))")](const QString &source, const ParseState &state) -> Capture {
                       static const QRegularExpression lineStart = jsRegex(QStringLiteral(R"(^$|\n *$)"));
                       return !state.inQuote && lineStart.match(state.prevCapture).hasMatch() ? match(source, state) : Capture();
                   },
                   .parse = [](const Capture &match, const NestedParseFn &nestedParse, const ParseState &state) -> QList<AstNode> { return { parseBlockQuote(match, nestedParse, state) }; },
                   .html = [this](const AstNode &node, const RenderChildrenFn &renderChildren) { return blockQuoteHtml(node, renderChildren); } });

    rules.append({ .name = "list",
                   .order = Order::List,
                   .firstCharacters = "\n *-0123456789",
                   .match = matchList,
                   .parse = [](const Capture &match, const NestedParseFn &nestedParse, const ParseState &state) -> QList<AstNode> { return { parseList(match, nestedParse, state) }; },
                   .html = [this](const AstNode &node, const RenderChildrenFn &renderChildren) { return listHtml(node, renderChildren); } });

    rules.append({ .name = "newline",
                   .order = Order::Newline,
                   .firstCharacters = "\n",
                   .match = blockRegex(R"(^(?:\n *)*\n)"),
                   .parse = parseAsIs,
                   .html = lineBreakHtml });

    rules.append({ .name = "paragraph",
                   .order = Order::Paragraph,
                   .match = blockRegex(R"(^((?:[^\n]|\n(?! *\n))+)(?:\n *)+\n)"),
                   .parse = parseInline(1),
                   .html = [this](const AstNode &node, const RenderChildrenFn &renderChildren) -> QString {
                       return QStringLiteral("<p class=\"paragraph\"%1>%2</p>").arg(blockStateAttribute(0), renderChildren(node.children));
                   } });

    rules.append({ .name = "escape",
                   .order = Order::Escape,
                   .firstCharacters = "\\",
                   // js escapes half of an emoji, and what is left of it is text
                   .match = [match = inlineRegex(QStringLiteral(R"(^\\([\x{10000}-\x{10FFFF}]%1|[^0-9A-Za-z\s]))").arg(CharacterTail))](const QString &source, const ParseState &state) -> Capture { return state.allowEscape ? match(source, state) : Capture(); },
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> { return { textNode(match.captured(1)) }; } });

    rules.append({ .name = "autolink",
                   .order = Order::Autolink,
                   .firstCharacters = "<",
                   .match = inlineRegex(R"(^<([^: >]+:\/[^ >]+)>)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> { return { linkTargetNode(match.captured(1)) }; } });

    rules.append({ .name = "mailto",
                   .order = Order::Mailto,
                   .firstCharacters = "<",
                   .match = inlineRegex(R"(^<([^\s<>@]+@[^\s<>@]+\.[^\s<>@]+)>)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> {
                       const QString address = match.captured(1);
                       return { linkNode({ textNode(address) }, address.startsWith(QLatin1String("mailto:")) ? address : QStringLiteral("mailto:") + address) };
                   } });

    rules.append({ .name = "tel",
                   .order = Order::Mailto,
                   .firstCharacters = "<",
                   .match = inlineRegex(R"(^<((?:(?:tel|sms):\+?|\+)(?:(?:[0-9]|\([0-9]+\)))(?:[- .\/]?(?:[0-9]|\([0-9]+\)))+)>)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> {
                       static const QRegularExpression separators = jsRegex(QStringLiteral(R"([ \/]+)"));
                       const QString number = match.captured(1);
                       QString target = number;
                       target.replace(separators, QStringLiteral("-"));
                       if (!target.startsWith(QLatin1String("tel:")) && !target.startsWith(QLatin1String("sms:")))
                           target.prepend(QStringLiteral("tel:"));
                       return { linkNode({ textNode(number) }, target) };
                   } });

    rules.append({ .name = "attachmentLink",
                   .order = Order::Url - 0.5,
                   .firstCharacters = "h",
                   .match = anyScopeRegex(R"(^https://(?:[A-Za-z0-9-]+\.)*(?:(?:media|images)(?:-[A-Za-z0-9]+)?\.discordapp\.net|(?:cdn(?:-[A-Za-z0-9]+)?\.discordapp\.com))/(?:attachments|ephemeral-attachments)/\d+/\d+/([A-Za-z0-9._-]*[A-Za-z0-9_-])(?:[?][a-zA-Z0-9?&=_-]*)?)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> {
                       AstNode node;
                       node.children.append(textNode(match.captured(1)));
                       node.attributes["href"] = match.captured(0);
                       return { node };
                   },
                   .html = [](const AstNode &node, const RenderChildrenFn &renderChildren) -> QString {
                       return QStringLiteral("<a href=\"%1\" class=\"mention\">%2%3</a>").arg(node.attributes["href"].toString().toHtmlEscaped(), mentionIconHtml("attachment"), renderChildren(node.children));
                   } });

    static const QString ChannelSite = QStringLiteral(R"(^https://(?:(?:canary\.|ptb\.)?discord(?:app)?.com|staging\.discord\.co)/channels/)");
    rules.append({ .name = "channelOrMessageUrl",
                   .order = Order::Url - 0.5,
                   .firstCharacters = "h",
                   .match = [match = anyScopeRegex(ChannelSite + QStringLiteral(R"((\d+|@me)(?:/(\d+|[a-zA-Z-]+))?(?:/(\d+|[a-zA-Z-]+))?(?:\?([\w%=&+-]+))?)"))](const QString &source, const ParseState &state) -> Capture {
                       static const QRegularExpression notANumber(QStringLiteral(R"(\D)"));
                       const Capture link = match(source, state);
                       return notANumber.match(link.captured(2)).hasMatch() || notANumber.match(link.captured(3)).hasMatch() ? Capture() : link;
                   },
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &state) -> QList<AstNode> {
                       const QString url = match.captured(0);
                       if (match.capturedLength(2) <= 0)
                           return { linkNode({ textNode(url) }, url) };
                       return { channelNode(match.captured(1), match.captured(2), match.captured(3), url, state) };
                   } });

    rules.append({ .name = "mediaPostLink",
                   .order = Order::Url - 0.5,
                   .firstCharacters = "h",
                   .match = anyScopeRegex(ChannelSite + QStringLiteral(R"((\d+)(?:/)(\d+)(?:/threads/)(\d+)(?:/)(\d+))")),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &state) -> QList<AstNode> {
                       AstNode node = channelNode(match.captured(1), match.captured(3), match.captured(4), match.captured(0), state);
                       node.attributes["parentId"] = match.captured(2);
                       return { node };
                   } });

    rules.append({ .name = "url",
                   .order = Order::Url,
                   .firstCharacters = "hs",
                   .match = [match = inlineRegex(R"(^((?:https?|steam):\/\/[^\s<]+[^<.,:;"'\]\s]))")](const QString &source, const ParseState &state) -> Capture {
                       const Capture url = match(source, state);
                       return url.hasMatch() ? wholeMatch(trimUnbalancedTrailingParens(url.captured(0))) : url;
                   },
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> { return { linkTargetNode(match.captured(1)) }; } });

    rules.append({ .name = "link",
                   .order = Order::Link,
                   .firstCharacters = "[",
                   .match = [match = inlineRegex(R"(^\[((?:\[[^\]]*\]|[^\[\]]|\](?=[^\[]*\]))*)\]\(\s*<?((?:\([^)]*\)|[^\s\\()]|\\.)*?)>?(?:\s+['"]([\s\S]*?)['"])?\s*\))")](const QString &source, const ParseState &state) -> Capture {
                       return state.allowLinks && source.contains(QLatin1String("](")) && !exceedsLinkNesting(source) ? match(source, state) : Capture();
                   },
                   .parse = [this](const Capture &match, const NestedParseFn &nestedParse, const ParseState &state) -> QList<AstNode> { return { parseMaskedLink(match, nestedParse, state).value_or(textNode(match.captured(0))) }; },
                   .html = [this](const AstNode &node, const RenderChildrenFn &renderChildren) -> QString {
                       return QStringLiteral("<a href=\"%1\"%2>%3</a>").arg(node.attributes["href"].toString().toHtmlEscaped(), titleAttribute(linkTooltip(node)), renderChildren(node.children));
                   } });

    rules.append({ .name = "em",
                   .order = Order::Em,
                   .match = inlineRegex(R"(^\b_((?:__|\\[\s\S]|[^\\_])+?)_\b|^\*(?=\S)((?:\*\*|\\[\s\S]|\s+(?:\\[\s\S]|[^\s\*\\]|\*\*)|[^\s\*\\])+?)\*(?!\*))"),
                   .parse = [](const Capture &match, const NestedParseFn &nestedParse, const ParseState &state) -> QList<AstNode> {
                       AstNode node;
                       node.children = nestedParse(match.captured(match.capturedLength(2) > 0 ? 2 : 1), state);
                       return { node };
                   },
                   .html = wrappedIn("em"),
                   .quality = lengthAnd(0.2) });

    rules.append({ .name = "looseEm",
                   .order = Order::Em,
                   .match = inlineRegex(R"(^\*(?=\S)((?:\*\*|\\[\s\S]|\s+(?:\\[\s\S]|[^\s\*\\]|\*\*)|[^\s\*\\])+?) {1,2}\*(?!\*))"),
                   .parse = [](const Capture &match, const NestedParseFn &nestedParse, const ParseState &state) -> QList<AstNode> {
                       AstNode node;
                       node.type = QStringLiteral("em");
                       node.children = nestedParse(match.captured(1), state);
                       return { node };
                   },
                   .quality = lengthAnd(0.2) });

    rules.append({ .name = "strong", .order = Order::Strong, .firstCharacters = "*", .match = inlineRegex(R"(^\*\*((?:\\[\s\S]|[^\\])+?)\*\*(?!\*))"), .parse = parseInline(1), .html = wrappedIn("strong"), .quality = lengthAnd(0.1) });
    rules.append({ .name = "u", .order = Order::U, .firstCharacters = "_", .match = inlineRegex(R"(^__((?:\\[\s\S]|[^\\])+?)__(?!_))"), .parse = parseInline(1), .html = wrappedIn("u"), .quality = lengthAnd(0) });
    rules.append({ .name = "s", .order = Order::U, .firstCharacters = "~", .match = inlineRegex(R"(^~~([\s\S]+?)~~(?!_))"), .parse = parseInline(1), .html = wrappedIn("s") });

    rules.append({ .name = "inlineCode",
                   .order = Order::InlineCode,
                   .firstCharacters = "`",
                   .match = [matchCodeBlock, match = inlineRegex(R"(^(`+)([\s\S]*?[^`])\1(?!`))")](const QString &source, const ParseState &state) -> Capture {
                       const Capture block = state.codeBlocksAsInlineCode ? matchCodeBlock(source, state) : Capture();
                       if (block.hasMatch())
                           return block;
                       return hasClosingBackticks(source) ? match(source, state) : Capture();
                   },
                   .parse = [](const Capture &match, const NestedParseFn &nestedParse, const ParseState &state) -> QList<AstNode> {
                       static const QRegularExpression padding = jsRegex(QStringLiteral(R"(^ (?= *`)|(` *) $)"));
                       static const QRegularExpression ansi(QStringLiteral(R"(\x1B\[(\d+(?:[:;]\d+)*)m)"));
                       AstNode node;
                       node.content = match.captured(2);
                       if (state.codeBlocksAsInlineCode && match.captured(1).compare(QLatin1String("ansi"), Qt::CaseInsensitive) == 0)
                           node.content.remove(ansi);
                       node.content.replace(padding, QStringLiteral("\\1"));
                       if (state.parseInlineCodeContent)
                           node.children = nestedParse(node.content, state);
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &) { return QStringLiteral("<code>%1</code>").arg(escapedText(node.content)); } });

    rules.append({ .name = "br",
                   .order = Order::Br,
                   .firstCharacters = " ",
                   .match = anyScopeRegex(R"(^ {2,}\n)"),
                   .parse = parseAsIs,
                   .html = lineBreakHtml });

    rules.append({ .name = "timestamp",
                   .order = Order::Text - 1,
                   .firstCharacters = "<",
                   .match = anyScopeRegex(R"(^<t:(-?\d{1,17})(?::(t|T|d|D|f|F|s|S|R))?>)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> {
                       constexpr qint64 MaxJsDateSeconds = 8640000000000;
                       const qint64 seconds = match.captured(1).toLongLong();
                       if (std::abs(seconds) > MaxJsDateSeconds)
                           return { textNode(match.captured(0)) };
                       AstNode node;
                       node.attributes["seconds"] = seconds;
                       node.attributes["style"] = match.captured(2);
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &) -> QString {
                       const QString seconds = node.attributes["seconds"].toString();
                       const QString style = node.attributes["style"].toString();
                       const QDateTime time = QDateTime::fromMSecsSinceEpoch(seconds.toLongLong() * 1000);
                       const QString shown = style == QLatin1String("R") ? relativeTimeHtml(seconds) : timeFormat.markdownTimestamp(time, style).toHtmlEscaped();
                       return QStringLiteral("<span class=\"timestamp\"%1>%2</span>").arg(titleAttribute(timeFormat.fullDateTime(time)), shown);
                   } });

    rules.append({ .name = "spoiler",
                   .order = Order::Text,
                   .firstCharacters = "|",
                   .match = anyScopeRegex(R"(^\|\|([\s\S]+?)\|\|)"),
                   .parse = [](const Capture &match, const NestedParseFn &nestedParse, const ParseState &state) -> QList<AstNode> {
                       AstNode node;
                       node.children = nestedParse(match.captured(1), state);
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &renderChildren) -> QString {
                       const std::optional<int> outer = std::exchange(spoilerBeingWritten, nextSpoilerIndex++);
                       const QString html = QStringLiteral("<span%1>%2</span>").arg(titleAttribute(), renderChildren(node.children));
                       spoilerBeingWritten = outer;
                       return html;
                   } });

    rules.append({ .name = "mention",
                   .order = Order::Text,
                   .firstCharacters = "<@",
                   .match = anyScopeRegex(R"(^<@!?(\d+)>|^(@(?:everyone|here)))"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &state) -> QList<AstNode> {
                       AstNode node;
                       node.content = match.captured(0);
                       if (match.capturedLength(1) > 0) {
                           node.attributes["userId"] = match.captured(1);
                           node.attributes["sourceChannelId"] = QVariant::fromValue(quint64(state.sourceChannelId));
                       }
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &) { return mentionHtml(node); } });

    rules.append({ .name = "silentPrefix",
                   .order = Order::Text,
                   .firstCharacters = "@",
                   .match = [match = anyScopeRegex(R"(^(@silent(?![^\s])))")](const QString &source, const ParseState &state) -> Capture { return state.prevCapture.isEmpty() ? match(source, state) : Capture(); },
                   .parse = parseAsIs });

    rules.append({ .name = "roleMention",
                   .order = Order::Text,
                   .firstCharacters = "<",
                   .match = anyScopeRegex(R"(^<@&(\d+)>)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &state) -> QList<AstNode> {
                       const auto role = state.knownRoles.constFind(Snowflake(match.captured(1).toULongLong()));
                       if (role == state.knownRoles.constEnd())
                           return { textNode(QStringLiteral("@unknown-role")) };
                       AstNode node;
                       node.content = match.captured(1);
                       node.attributes["name"] = role->name;
                       node.attributes["color"] = role->color;
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &) { return roleMentionHtml(node); } });

    rules.append({ .name = "channelMention",
                   .order = Order::Text,
                   .firstCharacters = "<",
                   .match = anyScopeRegex(R"(^<#(\d+)>)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &state) -> QList<AstNode> { return { channelNode({}, match.captured(1), {}, {}, state) }; },
                   .html = [this](const AstNode &node, const RenderChildrenFn &) { return channelMentionHtml(node); } });

    // js's \p{sc=Deva} and \p{sc=Thai} in full, pcre versions disagree on what \p{Devanagari} holds
    static const QString CommandWord = QStringLiteral(R"([-_\p{L}\p{N}\x{900}-\x{950}\x{955}-\x{963}\x{966}-\x{97F}\x{A8E0}-\x{A8FF}\x{11B00}-\x{11B09}\x{E01}-\x{E3A}\x{E40}-\x{E5B}]{1,32})");
    rules.append({ .name = "commandMention",
                   .order = Order::Text,
                   .firstCharacters = "<",
                   .match = anyScopeRegex(QStringLiteral(R"(^<\/(%1(?: %1)?(?: %1)?):(\d+)>)").arg(CommandWord)),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> {
                       AstNode node;
                       node.content = match.captured(1);
                       node.attributes["commandId"] = match.captured(2);
                       return { node };
                   },
                   .html = pill("/") });

    rules.append({ .name = "staticRouteLink",
                   .order = Order::Text,
                   .firstCharacters = "<",
                   .match = anyScopeRegex(R"(^<id:(home|browse|customize|guide|linked-roles)(?::(\d+))?>)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> {
                       static const QHash<QString, QString> names = { { "home", "Server Guide" }, { "guide", "Server Guide" }, { "browse", "Browse Channels" }, { "customize", "Channels & Roles" }, { "linked-roles", "Linked Roles" } };
                       AstNode node;
                       node.content = names.value(match.captured(1));
                       node.attributes["id"] = match.captured(1);
                       return { node };
                   },
                   .html = pill() });

    // the official client also shows a sound it can't play as its text
    rules.append({ .name = "soundboard",
                   .order = Order::Text,
                   .firstCharacters = "<",
                   .match = anyScopeRegex(R"(^<sound:(\d+):(\d+)>)"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> { return { textNode(match.captured(0)) }; } });

    rules.append({ .name = "emoticon",
                   .order = Order::Text,
                   .firstCharacters = QString(QChar(0x00AF)),
                   .match = anyScopeRegex(R"(^(\x{AF}\\_\(\x{30C4}\)_\/\x{AF}))"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> { return { textNode(match.captured(1)) }; } });

    rules.append({ .name = "emoji",
                   .order = Order::Text,
                   .firstCharacters = ":",
                   .match = [match = anyScopeRegex(R"(^:([^\s:]+?(?:::skin-tone-\d)?):)")](const QString &source, const ParseState &state) -> Capture {
                       const Capture name = match(source, state);
                       return name.hasMatch() && UnicodeEmojiIndex::instance().byName(name.captured(1)) ? name : Capture();
                   },
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> {
                       AstNode node;
                       node.content = UnicodeEmojiIndex::instance().byName(match.captured(1))->surrogates;
                       node.attributes["name"] = match.captured(1);
                       return { node };
                   },
                   .html = [this](const AstNode &node, const RenderChildrenFn &) -> QString {
                       return layout == HtmlLayout::LargeEmoji ? QStringLiteral("<span style=\"font-size: %1px;\">%2</span>").arg(JumboEmojiFontPx).arg(node.content) : node.content;
                   } });

    rules.append({ .name = "text",
                   .order = Order::Text,
                   .match = anyScopeRegex(R"(^[\s\S]+?(?=[^0-9A-Za-z\s\x{C0}-\x{10FFFF}]|\n\n| {2,}\n|\w+:\S|[0-9]+\.|$))"),
                   .parse = [](const Capture &match, const NestedParseFn &, const ParseState &) -> QList<AstNode> { return splitEmoji(match.captured(0)); } });
}

void Parser::sortRules()
{
    // simple-markdown's order: by order, rules with a quality first, then by name
    std::sort(rules.begin(), rules.end(), [](const MarkdownRule &a, const MarkdownRule &b) {
        if (a.order != b.order)
            return a.order < b.order;
        if (bool(a.quality) != bool(b.quality))
            return bool(a.quality);
        return a.name < b.name;
    });

    for (const MarkdownRule &rule : std::as_const(rules)) {
        rulesByName[rule.name] = &rule;
        if (rule.firstCharacters.isEmpty()) {
            rulesForAnyCharacter.append(&rule);
            continue;
        }
        for (const QChar c : rule.firstCharacters)
            rulesByFirstCharacter[c].append(&rule);
    }
}

} // namespace Markdown
} // namespace Core
} // namespace Acheron
