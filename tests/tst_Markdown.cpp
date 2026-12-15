#include "Core/EmojiSegmenter.hpp"
#include "Core/Markdown/LinkTarget.hpp"
#include "Core/Markdown/Surfaces.hpp"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QTest>

using namespace Acheron::Core::Markdown;

class TestMarkdown : public QObject
{
    Q_OBJECT
private slots:
    void parsesLikeTheOfficialClient();
    void readsLinkTargetsLikeTheOfficialClient();
    void testNewlines();
    void testAutolink();
    void testUrl();
    void testSingleLink();
    void testEmojiSequences();
    void testMentions();
    void testHeadings();
    void testSubtext();
    void testCodeBlocks();
    void testBlockQuotes();
    void testLists();
    void testSpoilers();
    void testSpoileredLinks();
    void testInlineReply();
    void testTimestamps();
    void testMaskedLinks();
    void testOtherOfficialRules();
};

static const Acheron::Core::Snowflake Channel(910000000000000001ULL);

// what the chat gives a message sent after headings and lists came out
static ParseState messageState()
{
    return Surfaces::message({ Channel, false, true });
}

static QString render(const QString &source, const ParseState &state)
{
    Parser parser;
    return parser.toHtml(parser.parse(source, state));
}

static QString renderInline(const QString &source)
{
    return render(source, messageState());
}

// a link's tooltip is its text, and its address when that is something else
static QString link(const QString &address, const QString &text, const QString &tooltip)
{
    return QStringLiteral("<a href=\"%1\" title=\"%2\">%3</a>").arg(address, tooltip, text);
}

static QString bareLink(const QString &address)
{
    return link(address, address, address);
}

static QString renderOldMessage(const QString &source)
{
    return render(source, Surfaces::message({ Channel, false, false }));
}

static QJsonArray toJson(const QList<AstNode> &nodes);

static QJsonObject toJson(const AstNode &node)
{
    static const QHash<QString, QStringList> shownAttributes = {
        { "codeBlock", { "lang" } },
        { "customEmoji", { "name", "animated" } },
        { "mention", { "userId" } },
        { "channelMention", { "messageId" } },
        { "commandMention", { "commandId" } },
        { "staticRouteLink", { "id" } },
        { "timestamp", { "seconds", "style" } },
        { "link", { "href", "title" } },
        { "attachmentLink", { "href", "title" } },
        { "heading", { "level" } },
        { "list", { "ordered", "start" } },
    };
    static const QSet<QString> typesWithContent = { "text", "inlineCode", "codeBlock", "emoji", "customEmoji", "mention", "roleMention", "channelMention", "commandMention" };
    QJsonObject out{ { "type", node.type } };
    for (const QString &name : shownAttributes.value(node.type))
        if (const QString value = node.attributes.value(name).toString(); !value.isEmpty())
            out[name] = value;
    if (!node.content.isEmpty() && typesWithContent.contains(node.type) && !out.contains("userId"))
        out["content"] = node.content;
    if (out.value("ordered") == QLatin1String("false"))
        out.remove("start");
    if (!node.children.isEmpty())
        out["children"] = toJson(node.children);
    return out;
}

static QJsonArray toJson(const QList<AstNode> &nodes)
{
    QJsonArray array;
    for (AstNode node : nodes) {
        // an official text node as well
        if (node.type == QLatin1String("silentPrefix"))
            node.type = QStringLiteral("text");
        if (node.type == QLatin1String("text") && node.content.isEmpty())
            continue;
        QJsonObject object = toJson(node);
        const QJsonObject previous = array.isEmpty() ? QJsonObject() : array.last().toObject();
        if (object["type"] == QLatin1String("text") && previous["type"] == QLatin1String("text")) {
            object["content"] = previous["content"].toString() + object["content"].toString();
            array.removeLast();
        }
        array.append(object);
    }
    return array;
}

static ParseState surfaceNamed(const QString &name)
{
    const Surfaces::Source source{ Channel, name == QLatin1String("webhook"), name != QLatin1String("old") };
    if (name == QLatin1String("reply"))
        return Surfaces::replyPreview(source);
    if (name == QLatin1String("topic"))
        return Surfaces::channelTopic(Channel);
    if (name == QLatin1String("bio"))
        return Surfaces::profileBio();
    if (name == QLatin1String("title"))
        return Surfaces::embedTitle(Channel, false);
    if (name == QLatin1String("titleWithUrl"))
        return Surfaces::embedTitle(Channel, true);
    if (name == QLatin1String("description"))
        return Surfaces::embedDescription(source);
    if (name == QLatin1String("field"))
        return Surfaces::embedFieldValue(source);
    return Surfaces::message(source);
}

static QJsonArray officialResults(const char *key)
{
    QFile file(QFINDTESTDATA("data/official-markdown.json"));
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object()[QLatin1String(key)].toArray() : QJsonArray();
}

// what the official client's own parser (canary 680300) made of each text
void TestMarkdown::parsesLikeTheOfficialClient()
{
    Parser parser;
    parser.setRoleResolver([](Acheron::Core::Snowflake role, Acheron::Core::Snowflake) -> std::optional<RoleMention> {
        const bool known = role == Acheron::Core::Snowflake(930000000000000001ULL) || role == Acheron::Core::Snowflake(930000000000000002ULL);
        return known ? std::optional(RoleMention{ QStringLiteral("mods") }) : std::nullopt;
    });
    const QJsonArray results = officialResults("messages");
    QVERIFY(results.size() > 500);
    for (const QJsonValue &value : results) {
        const QJsonObject item = value.toObject();
        const QJsonArray parsed = toJson(parser.parse(item["text"].toString(), surfaceNamed(item["surface"].toString())));
        if (parsed != item["nodes"].toArray())
            QFAIL(QJsonDocument(QJsonObject{ { "official", item }, { "ours", parsed } }).toJson().constData());
    }
}

void TestMarkdown::readsLinkTargetsLikeTheOfficialClient()
{
    const QJsonArray results = officialResults("urls");
    QVERIFY(results.size() > 200);
    for (const QJsonValue &value : results) {
        const QJsonObject item = value.toObject();
        const QString text = item["text"].toString();
        const auto target = checkedLinkTarget(text);
        QCOMPARE(text + QLatin1String(" -> ") + (target ? target->target : QString()), text + QLatin1String(" -> ") + item["target"].toString());
        QCOMPARE(target ? target->shown : QString(), item["shown"].toString());
    }
}

void TestMarkdown::testNewlines()
{
    Parser parser;

    auto nodes = parser.parse("i\nlove\n\ncats", messageState());
    auto html = parser.toHtml(nodes);

    QVERIFY(html == "i<br>love<br><br>cats");

    return;
}

void TestMarkdown::testAutolink()
{
    // `<url>` (embed suppression): the angle brackets are stripped from both the visible text and
    // the href. Regression test for the trailing `>` leaking into the opened URL. Note the "/" —
    // a host-only http(s) URL is normalized to have a "/" path, matching Discord.
    QCOMPARE(renderInline("<https://example.com>"),
             bareLink("https://example.com/"));

    // Autolink embedded in surrounding text.
    QCOMPARE(renderInline("a <https://example.com> b"),
             "a " + bareLink("https://example.com/") + " b");

    // A bare url (no brackets) is normalized the same way.
    QCOMPARE(renderInline("https://example.com"),
             bareLink("https://example.com/"));

    // A url that already has a path is left untouched.
    QCOMPARE(renderInline("<https://example.com/a/b>"),
             bareLink("https://example.com/a/b"));

    // Non-special scheme (discord): a valid link, but WHATWG does NOT add a "/" path to it.
    QCOMPARE(renderInline("<discord://foo>"),
             bareLink("discord://foo"));

    // Disallowed scheme: brackets are still removed, but it renders as plain text, not a link.
    QCOMPARE(renderInline("<ftp://example.com>"), QStringLiteral("ftp://example.com"));

    // http/https with no host is not a valid link target -> plain text.
    QCOMPARE(renderInline("<https://>"), QStringLiteral("https://"));
}

void TestMarkdown::testUrl()
{
    // Balanced parentheses inside a URL are kept (regression: the closing paren used to be dropped
    // from Wikipedia-style links). Mirrors Discord's `url` rule.
    QCOMPARE(
            renderInline("https://en.wikipedia.org/wiki/Django_(web_framework)"),
            bareLink("https://en.wikipedia.org/wiki/Django_(web_framework)"));

    // A URL wrapped in parens links only the URL; the unbalanced trailing `)` stays as text.
    // (The linked URL is then normalized to a "/" path.)
    QCOMPARE(renderInline("(https://example.com)"),
             "(" + bareLink("https://example.com/") + ")");

    // Only a single unbalanced trailing `)` is trimmed, matching Discord's scan exactly.
    QCOMPARE(renderInline("https://example.com))"),
             bareLink("https://example.com)/") + ")");

    // A host-only URL with a non-default port still gets the "/" path.
    QCOMPARE(renderInline("https://localhost:3000"),
             bareLink("https://localhost:3000/"));
}

static bool isSingleLink(const QString &source)
{
    Parser parser;
    return Parser::isSingleLink(parser.parse(source, messageState()));
}

void TestMarkdown::testSingleLink()
{
    QVERIFY(isSingleLink("https://klipy.com/gifs/cat-jump"));
    QVERIFY(isSingleLink("https://tenor.com/view/cat-gif-12345"));
    QVERIFY(isSingleLink("[a cat](https://klipy.com/gifs/cat-jump)"));

    QVERIFY(!isSingleLink("look https://klipy.com/gifs/cat-jump"));
    QVERIFY(!isSingleLink("https://klipy.com/gifs/cat-jump lol"));
    QVERIFY(!isSingleLink("https://klipy.com/gifs/a https://klipy.com/gifs/b"));
    QVERIFY(!isSingleLink("**https://klipy.com/gifs/cat-jump**"));
    QVERIFY(!isSingleLink("||https://klipy.com/gifs/cat-jump||"));
    QVERIFY(!isSingleLink("just text"));
    QVERIFY(!isSingleLink(""));
}

void TestMarkdown::testEmojiSequences()
{
    using Acheron::Core::extractEmojiSequences;

    const QString thumbsUpTone2 = QString::fromUtf8("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBC");
    const QString family = QString::fromUtf8("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7");
    const QString keycapOne = QString::fromUtf8("1\xEF\xB8\x8F\xE2\x83\xA3");

    // Tone modifiers, ZWJ chains and keycaps each come back as one intact sequence.
    QCOMPARE(extractEmojiSequences("hi " + thumbsUpTone2 + " and " + family + keycapOne + "!"),
             QStringList({ thumbsUpTone2, family, keycapOne }));
    QVERIFY(extractEmojiSequences("plain text <:pepe:123> 1 + 1").isEmpty());
}

void TestMarkdown::testMentions()
{
    QCOMPARE(renderInline("<@123>"),
             QStringLiteral("<a href=\"acheron://user/123\" class=\"mention\">@123</a>"));
    QCOMPARE(renderInline("<@!123>"),
             QStringLiteral("<a href=\"acheron://user/123\" class=\"mention\">@123</a>"));
    QCOMPARE(renderInline("<#456>"),
             QStringLiteral("#unknown-channel"));
    QCOMPARE(renderInline("hi <@&789>"),
             QStringLiteral("hi <span class=\"mention\">@789</span>"));
    QCOMPARE(renderInline("@everyone and @here"),
             QStringLiteral("<span class=\"mention\">@everyone</span> and <span class=\"mention\">@here</span>"));
    // the official rule has no word boundary after @here
    QCOMPARE(renderInline("@heretic"), QStringLiteral("<span class=\"mention\">@here</span>tic"));

    Parser parser;
    parser.setRoleResolver([](Acheron::Core::Snowflake roleId, Acheron::Core::Snowflake) -> std::optional<RoleMention> {
        if (roleId == Acheron::Core::Snowflake(789))
            return RoleMention{ QStringLiteral("mods & <admins>") };
        if (roleId == Acheron::Core::Snowflake(790))
            return RoleMention{ QStringLiteral("red"), 0xFF0000 };
        return std::nullopt;
    });
    const ParseState state = messageState();
    QCOMPARE(parser.toHtml(parser.parse("<@&789>", state)),
             QStringLiteral("<span class=\"mention\">@mods &amp; &lt;admins&gt;</span>"));
    QCOMPARE(parser.toHtml(parser.parse("<@&790>", state)),
             QStringLiteral("<span class=\"mention\" style=\"color: #ff0000; background-color: rgba(255, 0, 0, 0.1);\">@red</span>"));
    QCOMPARE(parser.toHtml(parser.parse("<@&791>", state)), QStringLiteral("@unknown-role"));

    // the official channel mention needs the # and a digit
    QCOMPARE(renderInline("<123>"), QStringLiteral("&lt;123&gt;"));
    QCOMPARE(renderInline("<#>"), QStringLiteral("&lt;#&gt;"));
}

void TestMarkdown::testHeadings()
{
    QCOMPARE(renderInline("# big\ntext"), QStringLiteral("<p class=\"h1 first\">big</p>text"));
    QCOMPARE(renderInline("## mid ##"), QStringLiteral("<p class=\"h2 first\">mid</p>"));
    QCOMPARE(renderInline("before\n### small **bold**"), QStringLiteral("before<p class=\"h3\">small <strong>bold</strong></p>"));
    QCOMPARE(renderInline(">>> text\n# big").count(QLatin1String("class=\"h1 first\"")), 0);
    QCOMPARE(renderInline(">>> # big\n# again").count(QLatin1String("class=\"h1 first\"")), 1);
    QCOMPARE(renderInline("#### four"), QStringLiteral("#### four"));
    QCOMPARE(renderInline("#nospace"), QStringLiteral("#nospace"));
    QCOMPARE(renderInline("mid # line"), QStringLiteral("mid # line"));
    QCOMPARE(renderOldMessage("# big"), QStringLiteral("# big"));
}

void TestMarkdown::testSubtext()
{
    QCOMPARE(renderInline("-# small print"), QStringLiteral("<p class=\"subtext\">small print</p>"));
    QCOMPARE(renderInline("line\n-# small\nafter"), QStringLiteral("line<p class=\"subtext\">small</p>after"));
    // no date gate on subtext
    QCOMPARE(renderOldMessage("-# small"), QStringLiteral("<p class=\"subtext\">small</p>"));
    QCOMPARE(renderInline("-#nospace"), QStringLiteral("-#nospace"));
}

void TestMarkdown::testCodeBlocks()
{
    const QString open = QStringLiteral("<p class=\"codeblock\" style=\"-qt-user-state: 2\">");
    QCOMPARE(renderInline("```cpp\nint a;\n  b\n```"), open + "int a;<br>  b</p>");
    QCOMPARE(renderInline("```x```"), open + "x</p>");
    QCOMPARE(renderInline("text\n```\n<b>&\n```\nafter"), "text" + open + "&lt;b&gt;&amp;</p><br>after");
    QCOMPARE(renderInline("```**no**```"), open + "**no**</p>");
}

void TestMarkdown::testBlockQuotes()
{
    const QString open = QStringLiteral("<blockquote style=\"-qt-user-state: 1\">");
    const auto quoted = [&open](const QString &lines) { return open + "<p class=\"quoteline\" style=\"-qt-user-state: 9\">" + lines + "</p></blockquote>"; };
    QCOMPARE(renderInline("> a\n> b\nc"), quoted("a<br>b") + "c");
    QCOMPARE(renderInline(">>> all\nof this"), quoted("all<br>of this"));
    QCOMPARE(renderInline("before\n> **q**"), "before" + quoted("<strong>q</strong>"));
    QCOMPARE(renderInline(">no space"), QStringLiteral("&gt;no space"));
    QCOMPARE(renderInline("a > b"), QStringLiteral("a &gt; b"));
    // the official rule never nests quotes
    QCOMPARE(renderInline("> > inner"), quoted("&gt; inner"));
    QCOMPARE(renderInline("> ```x```"), open + "<p class=\"codeblock\" style=\"-qt-user-state: 3\">x</p></blockquote>");
    QCOMPARE(renderInline(">>> a\n```x```\nb"), open + "<p class=\"quoteline\" style=\"-qt-user-state: 9\">a</p><p class=\"codeblock\" style=\"-qt-user-state: 3\">x</p><p class=\"quoteline\" style=\"-qt-user-state: 9\"><br>b</p></blockquote>");
}

void TestMarkdown::testLists()
{
    QCOMPARE(renderInline("- a\n- b"), QStringLiteral("<ul><li>a</li><li>b</li></ul>"));
    QCOMPARE(renderInline("* a\nafter"), QStringLiteral("<ul><li>a</li></ul>after"));
    QCOMPARE(renderInline("hello\n- a"), QStringLiteral("hello<ul><li>a</li></ul>"));
    QCOMPARE(renderInline("- a\n  - b"), QStringLiteral("<ul><li>a<ul><li>b</li></ul></li></ul>"));
    QCOMPARE(renderInline("- a\n  more"), QStringLiteral("<ul><li>a<br>more</li></ul>"));
    QCOMPARE(renderInline("not - a list"), QStringLiteral("not - a list"));
    QCOMPARE(renderInline("-nospace"), QStringLiteral("-nospace"));
    QCOMPARE(renderOldMessage("- a"), QStringLiteral("- a"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    QCOMPARE(renderInline("3. x\n4. y"), QStringLiteral("<ol start=\"3\" class=\"digits1\"><li>x</li><li>y</li></ol>"));
    QCOMPARE(renderInline("0. zero"), QStringLiteral("<ol start=\"1\" class=\"digits1\"><li>zero</li></ol>"));
    QCOMPARE(renderInline("9. x\n1. y"), QStringLiteral("<ol start=\"9\" class=\"digits2\"><li>x</li><li>y</li></ol>"));
#else
    QCOMPARE(renderInline("3. x\n4. y"), QStringLiteral("<ul class=\"numbered digits1\"><li class=\"digits1\">3. x</li><li class=\"digits1\">4. y</li></ul>"));
#endif
}

void TestMarkdown::testSpoilers()
{
    QCOMPARE(renderInline("a ||secret|| b ||two||"), QStringLiteral("a <span title=\"spoiler:0\">secret</span> b <span title=\"spoiler:1\">two</span>"));
    QCOMPARE(renderInline("||**bold** <@1>||"), QStringLiteral("<span title=\"spoiler:0\"><strong>bold</strong> <a href=\"acheron://user/1\" class=\"mention\">@1</a></span>"));
    QCOMPARE(renderInline("|| ||"), QStringLiteral("<span title=\"spoiler:0\"> </span>"));
    QCOMPARE(renderInline("||||"), QStringLiteral("||||"));
    QVERIFY(!renderInline("||```\nx\n```||\n||> q||\n||# h||").contains(QLatin1String("<br>")));
    QCOMPARE(spoilerIndexOf(spoilerTitle(7)), std::optional<int>(7));
    QCOMPARE(spoilerIndexOf(QStringLiteral("a title")), std::optional<int>());
}

static bool spoilersALink(const QString &source)
{
    Parser parser;
    return Parser::spoilersALink(parser.parse(source, messageState()));
}

void TestMarkdown::testSpoileredLinks()
{
    QVERIFY(spoilersALink("look ||https://example.com||"));
    QVERIFY(spoilersALink("||[masked](https://example.com)||"));
    QVERIFY(spoilersALink("**||<https://example.com>||**"));
    QVERIFY(spoilersALink("||https://cdn.discordapp.com/attachments/1/2/cat.png||"));
    QVERIFY(!spoilersALink("https://example.com ||secret||"));
    QVERIFY(!spoilersALink("||`https://example.com`||"));
}

static QString renderReply(const QString &source)
{
    Parser parser;
    return parser.toHtml(parser.parse(source, Surfaces::replyPreview({ Channel, false, true })), HtmlLayout::OneLine);
}

void TestMarkdown::testInlineReply()
{
    QCOMPARE(renderReply("one\ntwo ||three\nfour||"), QStringLiteral("one two <span title=\"spoiler:0\">three four</span>"));
    QCOMPARE(renderReply("```js\nconst a = 1;\n```"), QStringLiteral("<code>const a = 1;</code>"));
    QCOMPARE(renderReply("> not a quote"), QStringLiteral("&gt; not a quote"));
    QCOMPARE(renderReply("- a\n  \n  second\n- b"), QStringLiteral("\u2022 a second \u2002\u2022 b\u2002"));
    QCOMPARE(renderReply("We need **snacks**\n- chips"), QStringLiteral("We need <strong>snacks</strong>\u2002\u2022 chips\u2002"));
    QCOMPARE(renderReply("- one\n  - two"), QStringLiteral("\u2022 one\u2002\u25E6 two\u2002\u2002"));
}

void TestMarkdown::testTimestamps()
{
    const Acheron::Core::MessageTimeFormat format(QLocale(QLocale::English, QLocale::UnitedStates), Acheron::Proto::TimestampHourCycle::H12);
    Parser parser;
    parser.setTimeFormat(format);
    const auto html = [&parser](const QString &source) { return parser.toHtml(parser.parse(source, messageState())); };
    const QDateTime moment(QDate(2023, 11, 14), QTime(22, 13, 20));
    const auto shown = [&](const QString &style) { return html(QStringLiteral("<t:%1%2>").arg(moment.toSecsSinceEpoch()).arg(style)); };
    // cldr puts a narrow space before PM, and qt 5 a usual one
    const auto expected = [&](const QString &text) { return QStringLiteral("<span class=\"timestamp\" title=\"%1\">%2</span>").arg(format.fullDateTime(moment), QString(text).replace(QLatin1String(" PM"), format.shortTime(moment).mid(5))); };
    QCOMPARE(shown(""), expected("November 14, 2023 at 10:13 PM"));
    QCOMPARE(shown(":f"), expected("November 14, 2023 at 10:13 PM"));
    QCOMPARE(shown(":F"), expected(format.fullDateTime(moment)));
    QCOMPARE(shown(":D"), expected("November 14, 2023"));
    QCOMPARE(shown(":d"), expected("11/14/23"));
    QCOMPARE(shown(":t"), expected("10:13 PM"));
    QCOMPARE(shown(":T"), expected("10:13:20 PM"));
    QCOMPARE(html("<t:99999999999999999>"), QStringLiteral("&lt;t:99999999999999999&gt;"));
    QCOMPARE(html("<t:1:x>"), QStringLiteral("&lt;t:1:x&gt;"));

    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const QString inTenMinutes = html(QStringLiteral("<t:%1:R>").arg(now + 600));
    QVERIFY(inTenMinutes.contains(QLatin1String(">in 10 minutes<")));
    QVERIFY(holdsRelativeTimes(inTenMinutes));
    QVERIFY(!holdsRelativeTimes(shown("")));
    QCOMPARE(withCurrentRelativeTimes(inTenMinutes), inTenMinutes);
    const QString old = QString(inTenMinutes).replace(QLatin1String("in 10 minutes"), QLatin1String("in 3 hours"));
    QCOMPARE(withCurrentRelativeTimes("a " + old + " b " + old), "a " + inTenMinutes + " b " + inTenMinutes);

    using Acheron::Core::MessageTimeFormat;
    const auto relative = [&moment](qint64 seconds) { return MessageTimeFormat::relativeTime(moment.addSecs(seconds), moment); };
    QCOMPARE(relative(0), QStringLiteral("0 seconds ago"));
    QCOMPARE(relative(59), QStringLiteral("in 59 seconds"));
    QCOMPARE(relative(-60), QStringLiteral("a minute ago"));
    QCOMPARE(relative(-59 * 60), QStringLiteral("59 minutes ago"));
    QCOMPARE(relative(-3600), QStringLiteral("an hour ago"));
    QCOMPARE(relative(21 * 3600), QStringLiteral("in 21 hours"));
    QCOMPARE(relative(22 * 3600), QStringLiteral("in a day"));
    QCOMPARE(relative(-25 * 86400), QStringLiteral("25 days ago"));
    QCOMPARE(relative(-26 * 86400), QStringLiteral("a month ago"));
    QCOMPARE(relative(-365 * 86400), QStringLiteral("a year ago"));
}

void TestMarkdown::testMaskedLinks()
{
    QCOMPARE(renderInline("[text](https://example.com)"), link("https://example.com/", "text", "text\n\n(https://example.com/)"));
    QCOMPARE(renderInline("[**bold**](https://example.com/a)"), link("https://example.com/a", "<strong>bold</strong>", "bold\n\n(https://example.com/a)"));

    QCOMPARE(renderInline("[text](https://example.com 'a \"title\"')"), link("https://example.com/", "text", "a &quot;title&quot;\n\n(https://example.com/)"));
    QCOMPARE(renderInline("||[text](https://example.com)||"), "<span title=\"spoiler:0\">" + link("https://example.com/", "text", "spoiler:0\ntext\n\n(https://example.com/)") + "</span>");
    QCOMPARE(tooltipOf(QStringLiteral("spoiler:0\ntext\n\n(https://example.com/)")), QStringLiteral("text\n\n(https://example.com/)"));
    QCOMPARE(tooltipOf(QStringLiteral("spoiler:0")), QString());
    QCOMPARE(spoilerIndexOf(QStringLiteral("spoiler:3\ntext")), std::optional<int>(3));

    ParseState noLinks = messageState();
    noLinks.allowLinks = false;
    QCOMPARE(render("[text](https://example.com)", noLinks), "[text](" + bareLink("https://example.com/") + ")");

    // the official link refuses mentions and urls in its text, and emoji outside webhook messages
    QCOMPARE(renderInline("[<@1>](https://example.com)"), QStringLiteral("[&lt;@1&gt;](https://example.com)"));
    QCOMPARE(renderInline("[https://a.com](https://example.com)"), QStringLiteral("[https://a.com](https://example.com)"));
    const QString thumbsUp = QString::fromUtf8("\xF0\x9F\x91\x8D");
    QCOMPARE(renderInline("[" + thumbsUp + "](https://example.com)"), "[" + thumbsUp + "](https://example.com)");
    const ParseState webhook = Surfaces::message({ Channel, true, true });
    QCOMPARE(render("[" + thumbsUp + "](https://example.com)", webhook), link("https://example.com/", thumbsUp, thumbsUp + "\n\n(https://example.com/)"));

    QCOMPARE(renderInline("[ ](https://example.com)"), QStringLiteral("[ ](https://example.com)"));
    QCOMPARE(renderInline("[x](ftp://example.com)"), QStringLiteral("[x](ftp://example.com)"));
    QCOMPARE(renderInline("[x](https://ex%61mple.com)"), QStringLiteral("[x](https://ex%61mple.com)"));
}

void TestMarkdown::testOtherOfficialRules()
{
    const QString shrug = QString::fromUtf8("\xC2\xAF\\_(\xE3\x83\x84)_/\xC2\xAF");
    QCOMPARE(renderInline(shrug), shrug);
    QCOMPARE(renderInline("\\*not em\\*"), QStringLiteral("*not em*"));

    QCOMPARE(renderInline("*loose *"), QStringLiteral("<em>loose</em>"));
    QCOMPARE(renderInline("~~gone~~"), QStringLiteral("<s>gone</s>"));
    QCOMPARE(renderInline("line  \nbreak"), QStringLiteral("line<br>break"));

    QCOMPARE(renderInline("<someone@example.com>"), link("mailto:someone@example.com", "someone@example.com", "someone@example.com\n\n(mailto:someone@example.com)"));
    QCOMPARE(renderInline("<+1 555 1234>"), link("tel:+1-555-1234", "+1 555 1234", "+1 555 1234\n\n(tel:+1-555-1234)"));
    QCOMPARE(renderInline("steam://run/1"), QStringLiteral("steam://run/1"));
    QCOMPARE(renderInline("https://cdn.discordapp.com/attachments/1/2/cat.png"), QStringLiteral("<a href=\"https://cdn.discordapp.com/attachments/1/2/cat.png\" class=\"mention\"><img src=\"acheron-icon:mention-attachment\" width=\"14\" height=\"14\" style=\"vertical-align: middle\" />cat.png</a>"));
    QVERIFY(isSingleLink("https://cdn.discordapp.com/attachments/1/2/cat.png"));
    QCOMPARE(renderInline("</ping:123>"), QStringLiteral("<span class=\"mention\">/ping</span>"));
    QCOMPARE(renderInline("https://user:pw@example.com/x"), link("https://user:pw@example.com/x", "https://example.com/x", "https://example.com/x\n\n(https://user:pw@example.com/x)"));

    Parser parser;
    QCOMPARE(parser.toHtml(parser.parse(":wave: :nope:", messageState())), QString::fromUtf8("\xF0\x9F\x91\x8B :nope:"));
    QVERIFY(Parser::isEmojiOnly(parser.parse(":wave:", messageState())));
}

QTEST_MAIN(TestMarkdown)
#include "tst_Markdown.moc"
