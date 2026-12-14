#include "LinkTarget.hpp"

#include "JsRegex.hpp"

#include <QHash>
#include <QList>
#include <QStringList>
#include <QUrl>

#include <algorithm>
#include <array>
#include <climits>
#include <utility>

namespace Acheron {
namespace Core {
namespace Markdown {

namespace {

bool isAsciiAlpha(char32_t c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool isAsciiDigit(char32_t c)
{
    return c >= '0' && c <= '9';
}

int hexValue(QChar c)
{
    if (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
        return c.unicode() - '0';
    const ushort lower = c.unicode() | 0x20;
    return lower >= 'a' && lower <= 'f' ? lower - 'a' + 10 : -1;
}

// -1 when there is no %XX here
int percentByteAt(const QString &text, qsizetype index)
{
    if (index + 2 >= text.size() || text.at(index) != QLatin1Char('%'))
        return -1;
    const int high = hexValue(text.at(index + 1));
    const int low = hexValue(text.at(index + 2));
    return high < 0 || low < 0 ? -1 : high * 16 + low;
}

void appendPercentEncoded(QString &out, const QByteArray &bytes)
{
    static const char digits[] = "0123456789ABCDEF";
    for (const char byte : bytes) {
        out += QLatin1Char('%');
        out += QLatin1Char(digits[uchar(byte) >> 4]);
        out += QLatin1Char(digits[uchar(byte) & 0xF]);
    }
}

QString fromCodePoint(char32_t c)
{
    return QString::fromUcs4(&c, 1);
}

// each set is what the whatwg url standard encodes on top of controls and everything past ~
QString percentEncoded(const QString &text, QLatin1String alsoEncoded)
{
    QString out;
    out.reserve(text.size());
    const auto codePoints = text.toUcs4();
    for (const uint c : codePoints) {
        if (c > 0x7E || c <= 0x1F || alsoEncoded.contains(QLatin1Char(char(c))))
            appendPercentEncoded(out, fromCodePoint(c).toUtf8());
        else
            out += QLatin1Char(char(c));
    }
    return out;
}

const QLatin1String OnlyControls("");
const QLatin1String FragmentSet(" \"<>`");
const QLatin1String QuerySet(" \"#<>");
const QLatin1String SpecialQuerySet(" \"#<>'");
const QLatin1String PathSet(" \"#<>?^`{}");
const QLatin1String UserInfoSet(" \"#<>?^`{}/:;=@[\\]|");

QString fromUtf8(const QByteArray &bytes)
{
    // without the size qt 5 stops at a null byte
    return QString::fromUtf8(bytes.constData(), bytes.size());
}

std::optional<QString> decodedUtf8(const QByteArray &bytes)
{
    // fromUtf8 would put replacement characters where js throws
    const QString text = fromUtf8(bytes);
    return text.toUtf8() == bytes ? std::optional<QString>(text) : std::nullopt;
}

QString percentDecoded(const QString &text)
{
    QByteArray bytes;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const int byte = percentByteAt(text, i);
        if (byte >= 0) {
            bytes += char(byte);
            i += 2;
            continue;
        }
        if (text.at(i).isHighSurrogate() && i + 1 < text.size()) {
            bytes += text.mid(i, 2).toUtf8();
            ++i;
            continue;
        }
        bytes += QString(text.at(i)).toUtf8();
    }
    return fromUtf8(bytes);
}

std::optional<quint64> ipv4Number(const QString &part)
{
    if (part.isEmpty())
        return std::nullopt;
    int base = 10;
    QString digits = part;
    if (digits.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        base = 16;
        digits = digits.mid(2);
    } else if (digits.size() > 1 && digits.startsWith(QLatin1Char('0'))) {
        base = 8;
        digits = digits.mid(1);
    }
    if (digits.isEmpty())
        return 0;
    quint64 value = 0;
    for (const QChar c : std::as_const(digits)) {
        const int digit = hexValue(c);
        if (digit < 0 || digit >= base)
            return std::nullopt;
        value = std::min<quint64>(value * base + digit, quint64(1) << 40);
    }
    return value;
}

bool endsInANumber(const QString &host)
{
    QStringList parts = host.split(QLatin1Char('.'));
    if (parts.last().isEmpty()) {
        if (parts.size() == 1)
            return false;
        parts.removeLast();
    }
    const QString &last = parts.last();
    if (!last.isEmpty() && std::all_of(last.begin(), last.end(), [](QChar c) { return isAsciiDigit(c.unicode()); }))
        return true;
    return last.startsWith(QLatin1String("0x"), Qt::CaseInsensitive) && ipv4Number(last).has_value();
}

std::optional<QString> parsedIpv4(const QString &host)
{
    QStringList parts = host.split(QLatin1Char('.'));
    if (parts.last().isEmpty() && parts.size() > 1)
        parts.removeLast();
    if (parts.size() > 4)
        return std::nullopt;
    quint64 address = 0;
    for (qsizetype i = 0; i < parts.size(); ++i) {
        const std::optional<quint64> number = ipv4Number(parts[i]);
        if (!number)
            return std::nullopt;
        const bool last = i == parts.size() - 1;
        if (last ? *number >= (quint64(1) << (8 * (5 - parts.size()))) : *number > 255)
            return std::nullopt;
        address += last ? *number : *number << (8 * (3 - i));
    }
    return QStringLiteral("%1.%2.%3.%4").arg(address >> 24).arg((address >> 16) & 0xFF).arg((address >> 8) & 0xFF).arg(address & 0xFF);
}

std::optional<QString> parsedIpv6(const QString &text)
{
    std::array<uint, 8> pieces{};
    int piece = 0;
    int compress = -1;
    qsizetype i = 0;
    const auto at = [&text](qsizetype index) { return index < text.size() ? text.at(index) : QChar(); };

    if (at(0) == QLatin1Char(':')) {
        if (at(1) != QLatin1Char(':'))
            return std::nullopt;
        i = 2;
        compress = ++piece;
    }
    while (i < text.size()) {
        if (piece == 8)
            return std::nullopt;
        if (at(i) == QLatin1Char(':')) {
            if (compress >= 0)
                return std::nullopt;
            ++i;
            compress = ++piece;
            continue;
        }
        uint value = 0;
        int length = 0;
        while (length < 4 && hexValue(at(i)) >= 0) {
            value = value * 16 + hexValue(at(i));
            ++i;
            ++length;
        }
        if (at(i) == QLatin1Char('.')) {
            if (length == 0 || piece > 6)
                return std::nullopt;
            i -= length;
            const QStringList numbers = text.mid(i).split(QLatin1Char('.'));
            if (numbers.size() != 4)
                return std::nullopt;
            for (int n = 0; n < 4; ++n) {
                const QString &digits = numbers[n];
                const bool decimal = !digits.isEmpty() && digits.size() <= 3 && std::all_of(digits.begin(), digits.end(), [](QChar c) { return isAsciiDigit(c.unicode()); });
                if (!decimal || digits.toInt() > 255 || (digits.size() > 1 && digits.startsWith(QLatin1Char('0'))))
                    return std::nullopt;
                pieces[piece] = pieces[piece] * 256 + digits.toUInt();
                if (n == 1 || n == 3)
                    ++piece;
            }
            i = text.size();
            break;
        }
        if (at(i) == QLatin1Char(':')) {
            ++i;
            if (i >= text.size())
                return std::nullopt;
        } else if (i < text.size()) {
            return std::nullopt;
        }
        pieces[piece++] = value;
    }
    if (compress >= 0) {
        int swaps = piece - compress;
        piece = 7;
        while (piece != 0 && swaps > 0) {
            std::swap(pieces[piece], pieces[compress + swaps - 1]);
            --piece;
            --swaps;
        }
    } else if (piece != 8) {
        return std::nullopt;
    }

    int longestStart = -1;
    int longestLength = 1;
    for (int start = 0; start < 8; ++start) {
        int length = 0;
        while (start + length < 8 && pieces[start + length] == 0)
            ++length;
        if (length > longestLength) {
            longestStart = start;
            longestLength = length;
        }
        start += length;
    }
    QString out = QStringLiteral("[");
    for (int p = 0; p < 8; ++p) {
        if (p == longestStart) {
            out += p == 0 ? QLatin1String("::") : QLatin1String(":");
            p += longestLength - 1;
            continue;
        }
        out += QString::number(pieces[p], 16);
        if (p != 7)
            out += QLatin1Char(':');
    }
    return out + QLatin1Char(']');
}

// rfc 3492
QString punycode(const QString &label)
{
    constexpr uint Base = 36, TMin = 1, TMax = 26, Skew = 38, Damp = 700;
    const auto codePoints = label.toUcs4();
    QString out;
    for (const uint c : codePoints)
        if (c < 0x80)
            out += QLatin1Char(char(c));
    const uint basicCount = uint(out.size());
    if (basicCount > 0)
        out += QLatin1Char('-');

    uint n = 0x80, delta = 0, bias = 72;
    for (uint handled = basicCount; handled < uint(codePoints.size()); ++delta, ++n) {
        uint next = UINT_MAX;
        for (const uint c : codePoints)
            if (c >= n)
                next = std::min(next, c);
        delta += (next - n) * (handled + 1);
        n = next;
        for (const uint c : codePoints) {
            if (c < n)
                ++delta;
            if (c != n)
                continue;
            uint q = delta;
            for (uint k = Base;; k += Base) {
                const uint t = k <= bias ? TMin : std::min(k - bias, TMax);
                const uint digit = q < t ? q : t + (q - t) % (Base - t);
                out += QLatin1Char(char(digit < 26 ? 'a' + digit : '0' + digit - 26));
                if (q < t)
                    break;
                q = (q - t) / (Base - t);
            }
            delta = handled == basicCount ? delta / Damp : delta / 2;
            ++handled;
            delta += delta / handled;
            uint k = 0;
            for (; delta > (Base - TMin) * TMax / 2; k += Base)
                delta /= Base - TMin;
            bias = k + (Base - TMin + 1) * delta / (delta + Skew);
            delta = 0;
        }
    }
    return out;
}

#if QT_VERSION < QT_VERSION_CHECK(6, 3, 0)
// idna 2003 refuses everything newer than unicode 3.2, like most emoji
QString withoutNewerCharacters(const QString &domain)
{
    QString out;
    const auto codePoints = domain.toUcs4();
    for (const uint c : codePoints)
        out += QChar::unicodeVersion(c) > QChar::Unicode_3_2 ? QStringLiteral("a") : fromCodePoint(c);
    return out;
}

// and drops joiners, which browsers only take inside the scripts that need them
bool hasMisplacedJoiner(const QString &domain)
{
    static const QRegularExpression misplacedJoiner(QStringLiteral(R"((?:\A|[\x00-\x7F\p{S}\x{FE0F}])[\x{200C}\x{200D}])"));
    return misplacedJoiner.match(domain).hasMatch();
}
#endif

// qt refuses ascii a hostname shouldn't have next to other letters, browsers take most of it
std::optional<QString> asciiDomain(const QString &domain)
{
    static const QRegularExpression oddAscii(QStringLiteral(R"([\x00-\x2D\x2F\x3A-\x40\x5B-\x60\x7B-\x7F])"));
    const QString withPlainAscii = QString(domain).replace(oddAscii, QStringLiteral("a"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 3, 0)
    if (const QByteArray plain = QUrl::toAce(domain); !plain.isEmpty())
        return QString::fromLatin1(plain);
    if (QUrl::toAce(withPlainAscii).isEmpty())
        return std::nullopt;
#else
    if (hasMisplacedJoiner(domain) || QUrl::toAce(withoutNewerCharacters(withPlainAscii)).isEmpty())
        return std::nullopt;
#endif

    static const QRegularExpression dots(QStringLiteral(R"([.\x{3002}\x{FF0E}\x{FF61}])"));
    static const QRegularExpression ignored(QStringLiteral(R"([\x{AD}\x{200B}\x{2060}\x{FEFF}\x{FE00}-\x{FE0F}])"));
    QStringList labels;
    for (const QString &label : domain.split(dots)) {
        // not folded, a domain keeps its ß and ς
        const QString mapped = QString(label).remove(ignored).normalized(QString::NormalizationForm_KC).toLower().normalized(QString::NormalizationForm_KC);
        const bool ascii = std::all_of(mapped.begin(), mapped.end(), [](QChar c) { return c.unicode() < 0x80; });
        labels.append(ascii ? mapped : QStringLiteral("xn--") + punycode(mapped));
    }
    return labels.join(QLatin1Char('.'));
}

std::optional<QString> parsedHost(const QString &text, bool special)
{
    static const QRegularExpression forbiddenInHost(QStringLiteral(R"([\x00\t\n\r #/:<>?@\[\\\]^|])"));
    static const QRegularExpression forbiddenInDomain(QStringLiteral(R"([\x00-\x20#%/:<>?@\[\\\]^|\x7F])"));

    if (text.startsWith(QLatin1Char('[')))
        return text.endsWith(QLatin1Char(']')) ? parsedIpv6(text.mid(1, text.size() - 2)) : std::nullopt;
    if (!special)
        return forbiddenInHost.match(text).hasMatch() ? std::nullopt : std::optional<QString>(percentEncoded(text, OnlyControls));

    const QString decoded = percentDecoded(text);
    const bool ascii = std::all_of(decoded.begin(), decoded.end(), [](QChar c) { return c.unicode() < 0x80; });
    const std::optional<QString> domain = ascii ? decoded.toLower() : asciiDomain(decoded);
    if (!domain || domain->isEmpty() || forbiddenInDomain.match(*domain).hasMatch())
        return std::nullopt;
    return endsInANumber(*domain) ? parsedIpv4(*domain) : domain;
}

bool isSingleDot(const QString &segment)
{
    return segment == QLatin1String(".") || segment.compare(QLatin1String("%2e"), Qt::CaseInsensitive) == 0;
}

bool isDoubleDot(const QString &segment)
{
    static const QRegularExpression doubleDot(QStringLiteral(R"(\A(?:\.|%2e)(?:\.|%2e)\z)"), QRegularExpression::CaseInsensitiveOption);
    return doubleDot.match(segment).hasMatch();
}

QString parsedPath(const QString &text, bool special)
{
    QStringList path;
    QString segment;
    const auto isSlash = [special](QChar c) { return c == QLatin1Char('/') || (special && c == QLatin1Char('\\')); };
    qsizetype i = !text.isEmpty() && isSlash(text.at(0)) ? 1 : 0;
    for (;; ++i) {
        const bool end = i >= text.size();
        if (!end && !isSlash(text.at(i))) {
            segment += text.at(i);
            continue;
        }
        if (isDoubleDot(segment)) {
            if (!path.isEmpty())
                path.removeLast();
            if (end)
                path.append(QString());
        } else if (isSingleDot(segment)) {
            if (end)
                path.append(QString());
        } else {
            path.append(percentEncoded(segment, PathSet));
        }
        segment.clear();
        if (end)
            break;
    }
    return QLatin1Char('/') + path.join(QLatin1Char('/'));
}

int defaultPort(const QString &protocol)
{
    static const QHash<QString, int> ports = { { "http:", 80 }, { "https:", 443 }, { "ws:", 80 }, { "wss:", 443 }, { "ftp:", 21 } };
    return ports.value(protocol, -1);
}

bool parseAuthority(WebUrl &url, const QString &authority)
{
    const qsizetype at = authority.lastIndexOf(QLatin1Char('@'));
    if (at >= 0) {
        const QString credentials = authority.left(at);
        const qsizetype colon = credentials.indexOf(QLatin1Char(':'));
        url.username = percentEncoded(colon < 0 ? credentials : credentials.left(colon), UserInfoSet);
        url.password = colon < 0 ? QString() : percentEncoded(credentials.mid(colon + 1), UserInfoSet);
    }
    QString host = authority.mid(at + 1);

    const qsizetype portColon = host.indexOf(QLatin1Char(':'), host.startsWith(QLatin1Char('[')) ? std::max<qsizetype>(host.indexOf(QLatin1Char(']')), 0) : 0);
    QString port;
    if (portColon >= 0) {
        port = host.mid(portColon + 1);
        host.truncate(portColon);
        if (host.isEmpty() || !std::all_of(port.begin(), port.end(), [](QChar c) { return isAsciiDigit(c.unicode()); }))
            return false;
    }
    if (host.isEmpty())
        return !url.special && at < 0;

    const std::optional<QString> parsed = parsedHost(host, url.special);
    if (!parsed)
        return false;
    url.host = *parsed;
    if (port.isEmpty())
        return true;

    int number = 0;
    for (const QChar c : std::as_const(port)) {
        number = number * 10 + (c.unicode() - '0');
        if (number > 65535)
            return false;
    }
    if (number != defaultPort(url.protocol))
        url.host += QLatin1Char(':') + QString::number(number);
    return true;
}

} // namespace

std::optional<WebUrl> WebUrl::parse(const QString &text)
{
    static const QRegularExpression tabsAndNewlines(QStringLiteral(R"([\t\n\r])"));
    static const QRegularExpression surroundingControls(QStringLiteral(R"(\A[\x00-\x20]+|[\x00-\x20]+\z)"));
    static const QRegularExpression scheme(QStringLiteral(R"(\A([A-Za-z][A-Za-z0-9+.\-]*:))"));

    QString rest = text;
    rest.remove(surroundingControls);
    rest.remove(tabsAndNewlines);

    const QRegularExpressionMatch schemeMatch = scheme.match(rest);
    if (!schemeMatch.hasMatch())
        return std::nullopt;

    WebUrl url;
    url.protocol = schemeMatch.captured(1).toLower();
    url.special = defaultPort(url.protocol) >= 0;
    rest = rest.mid(schemeMatch.capturedLength(1));

    const qsizetype hashStart = rest.indexOf(QLatin1Char('#'));
    if (hashStart >= 0) {
        const QString fragment = rest.mid(hashStart + 1);
        if (!fragment.isEmpty())
            url.hash = QLatin1Char('#') + percentEncoded(fragment, FragmentSet);
        rest.truncate(hashStart);
    }
    const qsizetype queryStart = rest.indexOf(QLatin1Char('?'));
    if (queryStart >= 0) {
        const QString query = rest.mid(queryStart + 1);
        if (!query.isEmpty())
            url.search = QLatin1Char('?') + percentEncoded(query, url.special ? SpecialQuerySet : QuerySet);
        rest.truncate(queryStart);
    }

    const auto isSlash = [&url](QChar c) { return c == QLatin1Char('/') || (url.special && c == QLatin1Char('\\')); };
    qsizetype slashes = 0;
    while (slashes < rest.size() && isSlash(rest.at(slashes)) && (url.special || slashes < 2))
        ++slashes;

    if (!url.special && slashes < 2) {
        if (slashes == 1)
            url.pathname = parsedPath(rest, false);
        else
            url.pathname = percentEncoded(rest, OnlyControls);
        return url;
    }

    qsizetype authorityEnd = slashes;
    while (authorityEnd < rest.size() && !isSlash(rest.at(authorityEnd)))
        ++authorityEnd;
    url.hasAuthority = true;
    if (!parseAuthority(url, rest.mid(slashes, authorityEnd - slashes)))
        return std::nullopt;

    const QString path = rest.mid(authorityEnd);
    if (url.special || !path.isEmpty())
        url.pathname = parsedPath(path, url.special);
    return url;
}

QString WebUrl::href() const
{
    QString credentials = username;
    if (!password.isEmpty())
        credentials += QLatin1Char(':') + password;
    if (!credentials.isEmpty())
        credentials += QLatin1Char('@');
    return protocol + (hasAuthority ? QStringLiteral("//") : QString()) + credentials + host + pathname + search + hash;
}

QString trimmedLikeJs(const QString &text)
{
    static const QRegularExpression ends = jsRegex(QStringLiteral(R"(^\s+|\s+$)"));
    QString trimmed = text;
    return trimmed.remove(ends);
}

std::optional<QString> decodeUriComponent(const QString &text)
{
    QByteArray bytes;
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) != QLatin1Char('%'))
            continue;
        if (percentByteAt(text, i) < 0)
            return std::nullopt;
    }
    QString decoded;
    for (qsizetype i = 0; i < text.size();) {
        if (text.at(i) != QLatin1Char('%')) {
            decoded += text.at(i++);
            continue;
        }
        bytes.clear();
        while (i < text.size() && text.at(i) == QLatin1Char('%')) {
            bytes += char(percentByteAt(text, i));
            i += 3;
        }
        const std::optional<QString> run = decodedUtf8(bytes);
        if (!run)
            return std::nullopt;
        decoded += *run;
    }
    return decoded;
}

static QString encodeUriComponent(const QString &text)
{
    static const QString unreserved = QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.!~*'()");
    if (text.size() == 1 && unreserved.contains(text))
        return text;
    QString out;
    appendPercentEncoded(out, text.toUtf8());
    return out;
}

// 417964.js c: the characters that stay percent-encoded in a shown url
static bool staysEncoded(char32_t c)
{
    static constexpr std::pair<char32_t, char32_t> unsafe[] = {
        { 0x85, 0x85 }, { 0xA0, 0xA0 }, { 0xAD, 0xAD }, { 0x34F, 0x34F }, { 0x600, 0x605 }, { 0x61C, 0x61C }, { 0x6DD, 0x6DD }, { 0x70F, 0x70F },
        { 0x8E2, 0x8E2 }, { 0x115F, 0x1160 }, { 0x1680, 0x1680 }, { 0x17B4, 0x17B5 }, { 0x180B, 0x180E }, { 0x2000, 0x200F }, { 0x2028, 0x202F },
        { 0x205F, 0x206F }, { 0x2800, 0x2800 }, { 0x3000, 0x3000 }, { 0x3164, 0x3164 }, { 0xFE00, 0xFE0F }, { 0xFEFF, 0xFEFF }, { 0xFFA0, 0xFFA0 },
        { 0xFFF0, 0xFFFB }, { 0x110BD, 0x110BD }, { 0x110CD, 0x110CD }, { 0x13430, 0x13438 }, { 0x1BCA0, 0x1BCA3 }, { 0x1D173, 0x1D17A },
        { 0x1F50F, 0x1F510 }, { 0x1F512, 0x1F513 }, { 0xE0000, 0xE0FFF }
    };
    if (c < 0x80)
        return !isAsciiAlpha(c) && !isAsciiDigit(c) && !QLatin1String("\"-<>_~").contains(QLatin1Char(char(c)));
    return std::any_of(std::begin(unsafe), std::end(unsafe), [c](const auto &range) { return c >= range.first && c <= range.second; });
}

static QString characterAt(const QString &text, qsizetype index)
{
    const bool pair = text.at(index).isHighSurrogate() && index + 1 < text.size() && text.at(index + 1).isLowSurrogate();
    return text.mid(index, pair ? 2 : 1);
}

static char32_t codePoint(const QString &character)
{
    return character.size() == 2 ? QChar::surrogateToUcs4(character.at(0), character.at(1)) : character.at(0).unicode();
}

// 417964.js c, with the way it loses its place after a %25. nothing is when it throws there, which refuses the link
static std::optional<QString> shownUrlPart(const QString &part)
{
    const std::optional<QString> decoded = decodeUriComponent(part);
    if (!decoded)
        return part;

    QString shown;
    qsizetype raw = 0;
    qsizetype plain = 0;
    while (raw < part.size()) {
        if (plain >= decoded->size())
            return std::nullopt;
        const QString rawCharacter = characterAt(part, raw);
        const QString character = characterAt(*decoded, plain);
        if (rawCharacter == character) {
            shown += character;
            raw += character.size();
            plain += character.size();
            continue;
        }
        const QString encoded = encodeUriComponent(character);
        shown += staysEncoded(codePoint(character)) ? encoded : character;
        raw += encoded == character ? 3 : encoded.size();
        plain += character.size();
    }
    return shown;
}

// 417964.js nK
static std::optional<QString> shownUrl(const WebUrl &url)
{
    const std::optional<QString> path = shownUrlPart(url.pathname);
    const std::optional<QString> search = shownUrlPart(url.search);
    const std::optional<QString> hash = shownUrlPart(url.hash);
    if (!path || !search || !hash)
        return std::nullopt;

    WebUrl shown = url;
    shown.pathname = *path;
    shown.search = *search;
    shown.hash = *hash;
    if (!url.special && url.pathname.startsWith(QLatin1String("//")))
        return url.protocol + shown.pathname + shown.search + shown.hash;
    return shown.href();
}

QString withoutInvisibleCharacters(const QString &text)
{
    static const QRegularExpression invisible(QStringLiteral(R"([\p{Cf}\p{Zl}\p{Zp}\x{34F}\x{17B4}\x{17B5}\x{1160}\x{3164}\x{FFA0}]|[^\P{Cc}\n]|[^\P{Zs} ])"));
    QString visible = text;
    return visible.remove(invisible);
}

QString withoutUrlLookalikes(const QString &text)
{
    static const QHash<char32_t, QChar> lookalikes = [] {
        const std::pair<char, QList<char32_t>> table[] = {
            { 'h', { 0x48, 0x4BB, 0x570, 0x13C2, 0x210E, 0xFF48, 0x1D421, 0x1D489, 0x1D4BD, 0x1D4F1, 0x1D525, 0x1D559, 0x1D58D, 0x1D5C1, 0x1D5F5, 0x1D629, 0x1D65D, 0x1D691 } },
            { 't', { 0x54, 0x1D42D, 0x1D461, 0x1D495, 0x1D4C9, 0x1D4FD, 0x1D531, 0x1D565, 0x1D599, 0x1D5CD, 0x1D601, 0x1D635, 0x1D669, 0x1D69D } },
            { 'p', { 0x50, 0x3C1, 0x3F1, 0x440, 0x48F, 0x2374, 0x2CA3, 0xFF50, 0x1D429, 0x1D45D, 0x1D491, 0x1D4C5, 0x1D4F9, 0x1D52D, 0x1D561, 0x1D595, 0x1D5C9, 0x1D5FD, 0x1D631, 0x1D665, 0x1D699, 0x1D6D2, 0x1D6E0, 0x1D70C, 0x1D71A, 0x1D746, 0x1D754, 0x1D780, 0x1D78E, 0x1D7BA, 0x1D7C8 } },
            { 's', { 0x53, 0x1BD, 0x455, 0xA731, 0xABAA, 0xFF53, 0x10448, 0x118C1, 0x1D42C, 0x1D460, 0x1D494, 0x1D4C8, 0x1D4FC, 0x1D530, 0x1D564, 0x1D598, 0x1D5CC, 0x1D600, 0x1D634, 0x1D668, 0x1D69C } },
            { ':', { 0x3B, 0x2D0, 0x2F8, 0x37E, 0x589, 0x5C3, 0x703, 0x704, 0x903, 0xA83, 0x16EC, 0x1803, 0x1809, 0x205A, 0x2236, 0xA4FD, 0xA789, 0xFE30, 0xFF1A } },
            { '/', { 0x1735, 0x2041, 0x2044, 0x2215, 0x2571, 0x27CB, 0x29F8, 0x2CC6, 0x2F03, 0x3033, 0x30CE, 0x31D3, 0x4E3F, 0x1D23A } },
        };
        QHash<char32_t, QChar> byLookalike;
        for (const auto &[character, looksLikeIt] : table)
            for (const char32_t lookalike : looksLikeIt)
                byLookalike.insert(lookalike, QLatin1Char(character));
        return byLookalike;
    }();

    QString out;
    out.reserve(text.size());
    for (qsizetype i = 0; i < text.size();) {
        const QString character = characterAt(text, i);
        const auto plain = lookalikes.constFind(codePoint(character));
        if (plain != lookalikes.constEnd())
            out += plain.value();
        else
            out += character;
        i += character.size();
    }
    return out;
}

namespace {

struct DiscordUrl
{
    QString protocol;
    QString host;
    QString path;
    QString query;

    [[nodiscard]] bool isHttp() const { return protocol == QLatin1String("http:") || protocol == QLatin1String("https:"); }
};

void setPathAndQuery(DiscordUrl &url, const QString &rest)
{
    const qsizetype query = rest.indexOf(QLatin1Char('?'));
    url.path = query < 0 ? rest : rest.left(query);
    url.query = query < 0 ? QString() : rest.mid(query + 1);
}

qsizetype firstOf(const QString &text, QLatin1String characters)
{
    const auto found = std::find_if(text.begin(), text.end(), [characters](QChar c) { return characters.contains(c); });
    return found == text.end() ? -1 : found - text.begin();
}

// the part of a host before its first character that can't be in one, and what is after it
std::pair<QString, QString> splitAtBadHostCharacter(const QString &hostname)
{
    static const QRegularExpression label = jsRegex(QStringLiteral(R"(^[+a-z0-9A-Z_-]{0,63}$)"));
    static const QRegularExpression labelStart = jsRegex(QStringLiteral(R"(^([+a-z0-9A-Z_-]{0,63})(.*)$)"));

    const QStringList labels = hostname.split(QLatin1Char('.'));
    for (qsizetype i = 0; i < labels.size(); ++i) {
        QString ascii = labels[i];
        std::replace_if(ascii.begin(), ascii.end(), [](QChar c) { return c.unicode() > 127; }, QLatin1Char('x'));
        if (label.match(ascii).hasMatch())
            continue;
        QStringList before = labels.mid(0, i);
        QStringList after = labels.mid(i + 1);
        if (const QRegularExpressionMatch start = labelStart.match(labels[i]); start.hasMatch()) {
            before.append(start.captured(1));
            after.prepend(start.captured(2));
        }
        return { before.join(QLatin1Char('.')), after.join(QLatin1Char('.')) };
    }
    return { hostname, QString() };
}

// 567243.js, node's old url module. the official client looks for its own links with that and not with the browser's reader
std::optional<DiscordUrl> parsedDiscordUrl(const QString &text)
{
    static const QRegularExpression onlyPath = jsRegex(QStringLiteral(R"(^(\/\/?(?!\/)[^?\s]*)(\?[^\s]*)?$)"));
    static const QRegularExpression protocolStart = jsRegex(QStringLiteral(R"(^[a-z0-9.+-]+:)"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression loginStart = jsRegex(QStringLiteral(R"(^\/\/[^@/]+@[^@/]+)"));
    static const QRegularExpression portEnd = jsRegex(QStringLiteral(R"(:[0-9]*$)"));
    static const QRegularExpression otherDots(QStringLiteral(R"([\x{3002}\x{FF0E}\x{FF61}])"));
    static const QStringList protocolsWithSlashes = { "http:", "https:", "ftp:", "gopher:", "file:" };
    static const QString escaped = QStringLiteral("'{}|\\^`<>\" \r\n\t");
    constexpr int MaxHostLength = 255;

    const qsizetype query = text.indexOf(QLatin1Char('?'));
    const qsizetype hash = text.indexOf(QLatin1Char('#'));
    const qsizetype slashesEnd = query >= 0 && query < hash ? query : hash;
    QString rest = slashesEnd < 0 ? text : text.left(slashesEnd);
    rest.replace(QLatin1Char('\\'), QLatin1Char('/'));
    rest = trimmedLikeJs(rest + (slashesEnd < 0 ? QString() : text.mid(slashesEnd)));

    DiscordUrl url;
    if (hash < 0 && onlyPath.match(rest).hasMatch()) {
        setPathAndQuery(url, rest);
        return url;
    }

    const QRegularExpressionMatch protocol = protocolStart.match(rest);
    url.protocol = protocol.captured(0).toLower();
    rest.remove(0, protocol.capturedLength(0));
    const bool isScript = url.protocol == QLatin1String("javascript:");
    const bool hasSlashes = !isScript && rest.startsWith(QLatin1String("//")) && (protocol.hasMatch() || loginStart.match(rest).hasMatch());
    if (hasSlashes)
        rest.remove(0, 2);

    if (hasSlashes || (protocol.hasMatch() && !isScript && !protocolsWithSlashes.contains(url.protocol))) {
        const qsizetype loginEnd = rest.lastIndexOf(QLatin1Char('@'), firstOf(rest, QLatin1String("/?#")));
        if (loginEnd >= 0) {
            if (!decodeUriComponent(rest.left(loginEnd)))
                return std::nullopt;
            rest.remove(0, loginEnd + 1);
        }

        const qsizetype hostEnd = firstOf(rest, QLatin1String("%/?;#'{}|\\^`<>\" \r\n\t"));
        QString hostname = hostEnd < 0 ? rest : rest.left(hostEnd);
        rest = hostEnd < 0 ? QString() : rest.mid(hostEnd);
        QString port = portEnd.match(hostname).captured(0);
        hostname.chop(port.size());
        if (port.size() == 1)
            port.clear();

        if (!hostname.startsWith(QLatin1Char('[')) || !hostname.endsWith(QLatin1Char(']'))) {
            const auto [host, afterHost] = splitAtBadHostCharacter(hostname);
            hostname = host.size() > MaxHostLength ? QString() : host.toLower();
            hostname.replace(otherDots, QStringLiteral("."));
            if (!afterHost.isEmpty())
                rest.prepend(QLatin1Char('/') + afterHost);
        }
        url.host = hostname + port;
    }

    for (const QChar c : isScript ? QString() : escaped)
        rest.replace(c, QStringLiteral("%%1").arg(int(c.unicode()), 2, 16, QLatin1Char('0')).toUpper());
    setPathAndQuery(url, rest.section(QLatin1Char('#'), 0, 0));
    if (url.path.isEmpty() && !url.host.isEmpty() && protocolsWithSlashes.contains(url.protocol))
        url.path = QStringLiteral("/");
    if (url.host.startsWith(QLatin1String("www.")))
        url.host.remove(0, 4);
    return url;
}

const QString InviteHost = QStringLiteral("discord.gg");
const QString TemplateHost = QStringLiteral("discord.new");

bool isPrimaryHost(const QString &host)
{
    static const QStringList hosts = { "discord.com", "canary.discord.com", "ptb.discord.com", "discordapp.com" };
    return hosts.contains(host);
}

QStringList queryValues(const QString &query, const QString &key)
{
    QStringList values;
    const QStringList pairs = query.split(QLatin1Char('&'));
    for (const QString &pair : pairs) {
        const qsizetype equals = pair.indexOf(QLatin1Char('='));
        if (decodeUriComponent(equals < 0 ? pair : pair.left(equals)).value_or(QString()) == key)
            values.append(equals < 0 ? QString() : decodeUriComponent(pair.mid(equals + 1)).value_or(pair.mid(equals + 1)));
    }
    return values;
}

// an app that only asks for its commands is shown as a card
bool isAppInstallQuery(const QString &query)
{
    if (query.isEmpty() || queryValues(query, QStringLiteral("client_id")).value(0).isEmpty())
        return false;
    const QStringList scopes = queryValues(query, QStringLiteral("scope")).value(0).replace(QLatin1Char('+'), QLatin1Char(' ')).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    return std::all_of(scopes.begin(), scopes.end(), [](const QString &scope) { return scope == QLatin1String("applications.commands"); });
}

bool namesASku(const QString &query)
{
    static const QRegularExpression number(QStringLiteral(R"(\A[0-9]+\z)"));
    const QStringList lists = queryValues(query, QStringLiteral("skuIds"));
    return std::any_of(lists.begin(), lists.end(), [](const QString &list) {
        const QStringList skus = list.split(QLatin1Char(','));
        return std::any_of(skus.begin(), skus.end(), [](const QString &sku) { return number.match(sku).hasMatch(); });
    });
}

// 780788.js ei, whether one url in the text is a link discord opens itself
bool isDiscordLink(const QString &candidate)
{
    static const QRegularExpression code = jsRegex(QStringLiteral(R"(^\/([a-zA-Z0-9-]+)$)"));
    static const QRegularExpression inviteOrTemplate = jsRegex(QStringLiteral(R"(^\/(invite|template)\/([a-zA-Z0-9-]+)\/?\.?$)"));
    static const QRegularExpression event = jsRegex(QStringLiteral(R"(^/events/(\d+)(?:/)(\d+))"));
    static const QRegularExpression conjure = jsRegex(QStringLiteral(R"(^\/([0-9]{17,20})\/[a-z0-9-]{1,48}(?:\/([A-Za-z0-9_-]{16,200}\.[A-Za-z0-9_-]{16,64}))?\/?$)"));
    static const QRegularExpression oauth = jsRegex(QStringLiteral(R"(^\/oauth2\/authorize)"));
    static const QRegularExpression gameShop = jsRegex(QStringLiteral(R"(^(?:\/game-shop\/([0-9]+)(?:\/([0-9]+)(?:\/[^/]+)?)?|\/channels\/([0-9]+)\/game-shop(?:\/([0-9]+)(?:\/([0-9]+)(?:\/[^/]+)?)?)?)\/?$)"));
    static const QList<QRegularExpression> pages = {
        jsRegex(QStringLiteral(R"(^\/channels\/([0-9]+|@me)\/([0-9]+)$)")),
        jsRegex(QStringLiteral(R"(^\/(application-directory|discovery\/applications)\/([0-9-]+)\/?((about|images|privacy)\/?)?$)")),
        jsRegex(QStringLiteral(R"(^\/(application-directory|discovery\/applications)\/([0-9-]+)\/store\/?([0-9-]+)?\/?$)")),
        jsRegex(QStringLiteral(R"(^\/activities\/([0-9-]+)\/?$)")),
        jsRegex(QStringLiteral(R"(^\/channels\/([0-9]+)\/shop\/([0-9]+)$)")),
        jsRegex(QStringLiteral(R"(^\/channels\/([0-9]+)\/shop$)")),
        jsRegex(QStringLiteral(R"(^\/quests\/([0-9-]+)\/?$)")),
        jsRegex(QStringLiteral(R"(^\/game-servers\/share\/([A-Za-z0-9_-]+)$)")),
        jsRegex(QStringLiteral(R"(^\/game-organizations\/invite\/([A-Za-z0-9_-]+)\/?$)")),
        jsRegex(QStringLiteral(R"(^\/games\/([0-9]+)(?:\/[A-Za-z0-9-]*)?\/?$)")),
        jsRegex(QStringLiteral(R"(^\/users\/([0-9]+)\/?$)")),
        jsRegex(QStringLiteral(R"(^\/shop$)")),
    };

    const std::optional<DiscordUrl> url = parsedDiscordUrl(candidate);
    if (!url)
        return false;
    const bool hasBackslash = candidate.contains(QLatin1Char('\\'));
    if (url->host == InviteHost && url->isHttp() && code.match(url->path).hasMatch() && !hasBackslash)
        return true;
    if (url->host == TemplateHost && code.match(url->path).hasMatch())
        return true;
    if (event.match(url->path).hasMatch())
        return true;
    if (url->isHttp() && (url->host == QLatin1String("conjure.town") || url->host == QLatin1String("conjure.city")) && conjure.match(url->path).hasMatch())
        return true;
    if (!isPrimaryHost(url->host))
        return false;

    const QRegularExpressionMatch invite = inviteOrTemplate.match(url->path);
    if (invite.hasMatch() && (invite.captured(1) == QLatin1String("template") || !hasBackslash))
        return true;
    const QString query = url->query.size() <= 1000 ? url->query : QString();
    if (oauth.match(url->path).hasMatch() && isAppInstallQuery(query))
        return true;
    const QRegularExpressionMatch shop = gameShop.match(url->path);
    if (shop.hasMatch() && (shop.captured(3).isEmpty() || !shop.captured(4).isEmpty()) && (!shop.captured(2).isEmpty() || !shop.captured(5).isEmpty() || namesASku(query)))
        return true;
    return std::any_of(pages.begin(), pages.end(), [&url](const QRegularExpression &page) { return page.match(url->path).hasMatch(); });
}

// 780788.js en, a backslash that a browser would read as a slash into discord
bool hidesADiscordLink(const QString &target)
{
    if (!target.contains(QLatin1Char('\\')))
        return false;
    const std::optional<DiscordUrl> url = parsedDiscordUrl(target);
    if (!url)
        return false;
    return url->host == InviteHost || (isPrimaryHost(url->host) && url->path.contains(QLatin1String("INVITE"), Qt::CaseInsensitive));
}

} // namespace

bool holdsDiscordLink(const QString &text)
{
    static const QRegularExpression bareHost = jsRegex(QStringLiteral(R"(((https?://[^ ]*)|^|\s)(discord\.gg|discord\.new|discordapp\.com|discord\.com))"));
    static const QRegularExpression codeSpans = jsRegex(QStringLiteral(R"(`{3,}[\s\S]*?(?:`{3,}|$)|(`{1,2})[^`]+\1(?!`))"));
    static const QRegularExpression url = jsRegex(QStringLiteral(R"((?:(?:(?:https?:)?//)|www\.)(?:[^\s:@]+(?::[^\s@]*)?@)?(?:localhost|%1|(?:[a-z\x{A1}-\x{FFFF}0-9-_]+\.)+(?:(?:[a-z\x{A1}-\x{FFFF}]{2,})))(?::\d{2,5})?(?:[/?#][^\s"()\[\]<>]*)?)")
                                                          .arg(QStringLiteral(R"((?:25[0-5]|2[0-4]\d|1\d\d|[1-9]\d|\d)(?:\.(?:25[0-5]|2[0-4]\d|1\d\d|[1-9]\d|\d)){3})")),
                                                  QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression trailingPunctuation = jsRegex(QStringLiteral(R"([.,;:?'*_~|]+$)"));

    QString linked;
    qsizetype from = 0;
    for (auto it = bareHost.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch match = it.next();
        linked += text.mid(from, match.capturedStart() - from);
        linked += match.captured(2).isEmpty() ? match.captured(1) + QStringLiteral("http://") + match.captured(3) : match.captured(0);
        from = match.capturedEnd();
    }
    linked += text.mid(from);
    linked.replace(codeSpans, QStringLiteral(" "));

    for (auto it = url.globalMatch(linked); it.hasNext();) {
        QString candidate = it.next().captured(0);
        if (isDiscordLink(candidate.remove(trailingPunctuation)))
            return true;
    }
    return false;
}

// 694403.js C
bool isSuspiciousLinkTarget(const QString &target)
{
    if (hidesADiscordLink(target) || withoutInvisibleCharacters(target) != target)
        return true;
    const std::optional<WebUrl> url = WebUrl::parse(target);
    if (!url)
        return true;
    if (url->protocol != QLatin1String("http:") && url->protocol != QLatin1String("https:"))
        return false;
    const QStringList parts = target.split(QLatin1Char('/'));
    return parts.size() < 3 || !parts[1].isEmpty() || decodeUriComponent(parts[2]) != parts[2];
}

// 694403.js O
std::optional<LinkTarget> checkedLinkTarget(const QString &target)
{
    static const QStringList allowedProtocols = { "http:", "https:", "discord:", "tel:", "sms:", "mailto:" };

    if (isSuspiciousLinkTarget(target))
        return std::nullopt;
    std::optional<WebUrl> url = WebUrl::parse(target);
    if (!allowedProtocols.contains(url->protocol))
        return std::nullopt;
    const std::optional<QString> withCredentials = shownUrl(*url);
    url->username.clear();
    url->password.clear();
    const std::optional<QString> withoutCredentials = shownUrl(*url);
    if (!withCredentials || !withoutCredentials)
        return std::nullopt;
    return LinkTarget{ *withCredentials, *withoutCredentials };
}

} // namespace Markdown
} // namespace Core
} // namespace Acheron
