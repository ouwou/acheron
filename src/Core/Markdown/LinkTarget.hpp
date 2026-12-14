#pragma once

#include <QString>

#include <optional>

namespace Acheron {
namespace Core {
namespace Markdown {

// a url as browsers read it (the whatwg parser), in the pieces js's URL has
struct WebUrl
{
    QString protocol; // with its colon
    QString username;
    QString password;
    QString host; // with its port
    QString pathname;
    QString search;
    QString hash;
    bool special = false;
    bool hasAuthority = false;

    [[nodiscard]] static std::optional<WebUrl> parse(const QString &text);
    [[nodiscard]] QString href() const;
};

struct LinkTarget
{
    QString target;
    // without the credentials
    QString shown;
};

// js's trim, \s and decodeURIComponent
[[nodiscard]] QString trimmedLikeJs(const QString &text);
[[nodiscard]] std::optional<QString> decodeUriComponent(const QString &text);

// the official client's checks on where a link goes (694403.js, 417964.js, 780788.js)
[[nodiscard]] QString withoutInvisibleCharacters(const QString &text);
[[nodiscard]] QString withoutUrlLookalikes(const QString &text);
[[nodiscard]] bool isSuspiciousLinkTarget(const QString &target);
[[nodiscard]] std::optional<LinkTarget> checkedLinkTarget(const QString &target);
// an invite, channel, event, shop or other link that discord itself opens, with or without its https://
[[nodiscard]] bool holdsDiscordLink(const QString &text);

} // namespace Markdown
} // namespace Core
} // namespace Acheron
