#pragma once

#include <QRegularExpression>
#include <QString>

namespace Acheron {
namespace Core {
namespace Markdown {

// a regex as the official client writes it. js reads a few things differently from pcre:
// \s has the unicode spaces, $ is only the very end, . stops at every line terminator and [^] is anything
[[nodiscard]] inline QRegularExpression jsRegex(const QString &source, QRegularExpression::PatternOptions options = QRegularExpression::NoPatternOption)
{
    static const QString spaces = QStringLiteral(R"(\t\n\x{B}\f\r \x{A0}\x{1680}\x{2000}-\x{200A}\x{2028}\x{2029}\x{202F}\x{205F}\x{3000}\x{FEFF})");
    static const QString anything = QStringLiteral(R"([\x{0}-\x{10FFFF}])");
    static const QString lineStart = QStringLiteral(R"((?<![^\n\r\x{2028}\x{2029}]))");
    static const QString lineEnd = QStringLiteral(R"((?![^\n\r\x{2028}\x{2029}]))");

    QString pattern = source;
    pattern.replace(QLatin1String("[\\s\\S]"), anything);
    pattern.replace(QLatin1String("[^]"), anything);

    const bool multiline = options.testFlag(QRegularExpression::MultilineOption);
    QString out;
    bool inClass = false;
    for (qsizetype i = 0; i < pattern.size(); ++i) {
        const QChar c = pattern.at(i);
        if (c == QLatin1Char('\\') && i + 1 < pattern.size()) {
            const QChar escaped = pattern.at(++i);
            if (escaped == QLatin1Char('s'))
                out += inClass ? spaces : QLatin1Char('[') + spaces + QLatin1Char(']');
            else if (escaped == QLatin1Char('S') && !inClass)
                out += QStringLiteral("[^") + spaces + QLatin1Char(']');
            else
                out += QString(c) + escaped;
        } else if (inClass) {
            inClass = c != QLatin1Char(']');
            out += c;
        } else if (c == QLatin1Char('[')) {
            inClass = true;
            out += c;
        } else if (c == QLatin1Char('^') && multiline) {
            out += lineStart;
        } else if (c == QLatin1Char('$')) {
            out += multiline ? lineEnd : QStringLiteral("\\z");
        } else if (c == QLatin1Char('.')) {
            out += QLatin1String("[^\\n\\r\\x{2028}\\x{2029}]");
        } else {
            out += c;
        }
    }
    return QRegularExpression(out, options & ~QRegularExpression::PatternOptions(QRegularExpression::MultilineOption));
}

} // namespace Markdown
} // namespace Core
} // namespace Acheron
