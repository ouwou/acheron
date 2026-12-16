#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QUrl>
#include <QCache>
#include <QPixmap>
#include <QTemporaryDir>
#include <QHash>
#include <QSet>
#include <qlabel.h>

#include <functional>
#include <type_traits>

#include "ProxyConfig.hpp"
#include "Snowflake.hpp"

class QNetworkAccessManager;

namespace Acheron {
namespace Core {

enum class PinGroup {
    None,
    ChannelList,
    ChatView,
};

inline size_t qHash(PinGroup key, size_t seed = 0) noexcept
{
    return ::qHash(static_cast<std::underlying_type_t<PinGroup>>(key), seed);
}

struct ImageRequestKey
{
    QUrl url;
    QSize size;

    bool operator==(const ImageRequestKey &other) const
    {
        return url == other.url && size == other.size;
    }
};

inline size_t qHash(const ImageRequestKey &key, size_t seed = 0)
{
    return qHashMulti(seed, key.url, key.size);
}

class ImageManager : public QObject
{
    Q_OBJECT
public:
    explicit ImageManager(QObject *parent = nullptr);

    static constexpr int MaxDisplayWidth = 400;
    static constexpr int MaxDisplayHeight = 300;
    static constexpr qint64 FailedFetchRetryMs = 60 * 1000;

    void setAccountProxy(Snowflake accountId, const ProxyConfig &proxy);
    [[nodiscard]] QNetworkAccessManager *networkManagerFor(Snowflake accountId) const;

    [[nodiscard]] bool isCached(const QUrl &url, const QSize &size);
    [[nodiscard]] bool isUnavailable(const ImageRequestKey &key) const;
    // Discord's media proxy won't make a preview of this image (it answers 415 Unsupported Media Type,
    // e.g. for a photo of over 100 megapixels), so it's shown as a file, like the official client does
    [[nodiscard]] bool hasNoPreview(const QUrl &url) const { return noPreview.contains(url); }
    [[nodiscard]] bool willNeverLoad(const ImageRequestKey &key) const;
    [[nodiscard]] QString rawDownloadPath(const QUrl &url, const QSize &size) const;
    void assign(QLabel *label, const QUrl &url, const QSize &size, Snowflake accountId);
    QPixmap get(const QUrl &url, const QSize &size, Snowflake accountId, PinGroup pin = PinGroup::None);
    QPixmap getIfCached(const QUrl &url, const QSize &size);
    void downloadToCache(const QUrl &url, const QSize &size, Snowflake accountId);
    [[nodiscard]] QPixmap placeholder(const QSize &size);

    void unpinGroup(PinGroup group);

    [[nodiscard]] static QSize calculateDisplaySize(const QSize &original);
    [[nodiscard]] static QUrl fullQualityUrl(const QUrl &proxyUrl);

    void fetch(const QUrl &url, Snowflake accountId, QObject *context, std::function<void(const QByteArray &)> done);
    void download(const QUrl &url, Snowflake accountId, const QString &path);

signals:
    void imageFetched(const QUrl &url, const QSize &size, const QPixmap &pixmap);
    void rawDownloadReady(const QUrl &url, const QSize &size);
    void imageUnavailable(const QUrl &url, const QSize &size);

private:
    QPixmap getImpl(const QUrl &url, const QSize &size, PinGroup pin, bool fetchIfNeeded, Snowflake accountId);
    enum class FetchPurpose {
        Pixmap,
        DownloadOnly,
    };

    void request(const QUrl &url, const QSize &size, PinGroup pin, Snowflake accountId, FetchPurpose purpose = FetchPurpose::Pixmap);
    [[nodiscard]] QString getCachePath(const QUrl &url, const QSize &size) const;
    [[nodiscard]] bool recentlyFailed(const ImageRequestKey &key) const;
    void fetchFromNetwork(const QUrl &url, const QSize &size, QNetworkAccessManager *nam, FetchPurpose purpose, int attempt = 1);
    void giveUpOn(const ImageRequestKey &key, int httpStatus);
    static bool isDiscordProxyUrl(const QUrl &url);
    static bool scalesToDevicePixels(const QUrl &url);
    static QUrl buildOptimizedUrl(const QUrl &proxyUrl, const QSize &displaySize, qreal dpr);

    QHash<Snowflake, QNetworkAccessManager *> networkManagers;
    QTemporaryDir tempDir;
    QElapsedTimer uptime;

    QSet<ImageRequestKey> requests;
    QSet<ImageRequestKey> downloadOnlyRequests;
    QHash<ImageRequestKey, qint64> failedAtMs;
    QSet<ImageRequestKey> undecodable;
    QSet<ImageRequestKey> refusedByServer;
    QSet<QUrl> noPreview;
    QHash<QSize, QPixmap> placeholders;
    QHash<ImageRequestKey, PinGroup> pendingPins;
    QCache<ImageRequestKey, QPixmap> cache;
    QHash<ImageRequestKey, QPixmap> pinnedImages;
    QMultiHash<PinGroup, ImageRequestKey> pinGroupKeys;
};

} // namespace Core
} // namespace Acheron
