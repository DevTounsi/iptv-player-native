#include "ui/LogoCache.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <vector>

namespace {

constexpr int kLogoSizePx = 32;
constexpr int kMaxConcurrentDownloads = 4;
constexpr std::size_t kMaxPendingQueue = 64;
constexpr int kLogoDownloadTimeoutMs = 10000;

QImage scaleLogoImage(const QImage& source) {
    if (source.isNull()) {
        return {};
    }
    return source.scaled(kLogoSizePx, kLogoSizePx,
                         Qt::KeepAspectRatio, Qt::SmoothTransformation);
}

} // namespace

QString LogoCache::defaultCacheDir() {
    const QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    return QDir(cacheRoot).filePath(QStringLiteral("logos"));
}

LogoCache::LogoCache(const QString& cacheDir,
                     qint64 maxDiskBytes,
                     int maxMemoryItems,
                     QObject* parent)
    : QObject(parent),
      cacheDir_(cacheDir),
      maxDiskBytes_(std::max<qint64>(0, maxDiskBytes)),
      memoryCache_(std::max(1, maxMemoryItems)),
      networkManager_(new QNetworkAccessManager(this)) {
    QDir().mkpath(cacheDir_);
}

LogoCache::~LogoCache() {
    const auto replies = activeReplies_.keys();
    for (QNetworkReply* reply : replies) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    activeReplies_.clear();
    inFlightUrls_.clear();
    pendingQueue_.clear();
    queuedUrls_.clear();
}

QPixmap LogoCache::logoForUrl(const QString& url) {
    if (url.isEmpty()) {
        return {};
    }

    if (const QPixmap* cached = memoryCache_.object(url)) {
        return *cached;
    }

    const QString filePath = cacheFilePath(url);
    if (QFile::exists(filePath)) {
        QImage img;
        if (img.load(filePath)) {
            const QImage scaled = scaleLogoImage(img);
            const QPixmap pix = QPixmap::fromImage(scaled);
            if (!pix.isNull()) {
                memoryCache_.insert(url, new QPixmap(pix));
                return pix;
            }
        }
        QFile::remove(filePath);
    }

    const QUrl parsed(url);
    const QString scheme = parsed.scheme().toLower();
    if (!parsed.isValid() ||
        (scheme != QLatin1String("http") && scheme != QLatin1String("https"))) {
        return {};
    }

    if (failedUrls_.contains(url) || inFlightUrls_.contains(url) || queuedUrls_.contains(url)) {
        return {};
    }

    if (pendingQueue_.size() >= kMaxPendingQueue) {
        const QString dropped = pendingQueue_.front();
        pendingQueue_.pop_front();
        queuedUrls_.remove(dropped);
    }

    pendingQueue_.push_back(url);
    queuedUrls_.insert(url);
    pumpQueue();
    return {};
}

qint64 LogoCache::currentDiskUsageBytes() const {
    const QDir dir(cacheDir_);
    if (!dir.exists()) {
        return 0;
    }
    qint64 total = 0;
    const auto entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    for (const QFileInfo& info : entries) {
        total += info.size();
    }
    return total;
}

void LogoCache::enforceDiskLimit() {
    const QDir dir(cacheDir_);
    if (!dir.exists()) {
        return;
    }

    std::vector<QFileInfo> files;
    const auto entries = dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot);
    files.reserve(static_cast<std::size_t>(entries.size()));

    qint64 totalBytes = 0;
    for (const QFileInfo& info : entries) {
        totalBytes += info.size();
        files.push_back(info);
    }

    if (totalBytes <= maxDiskBytes_) {
        return;
    }

    std::sort(files.begin(), files.end(), [](const QFileInfo& a, const QFileInfo& b) {
        return a.lastModified() < b.lastModified();
    });

    for (const QFileInfo& info : files) {
        if (totalBytes <= maxDiskBytes_) {
            break;
        }
        const qint64 sz = info.size();
        if (QFile::remove(info.absoluteFilePath())) {
            totalBytes -= sz;
        }
    }
}

QString LogoCache::cacheFilePath(const QString& url) const {
    const QByteArray hash =
        QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex();
    return QDir(cacheDir_).filePath(QString::fromLatin1(hash) + QStringLiteral(".png"));
}

void LogoCache::pumpQueue() {
    while (activeReplies_.size() < kMaxConcurrentDownloads && !pendingQueue_.empty()) {
        const QString nextUrl = pendingQueue_.front();
        pendingQueue_.pop_front();
        queuedUrls_.remove(nextUrl);
        startDownload(nextUrl);
    }
}

void LogoCache::startDownload(const QString& url) {
    inFlightUrls_.insert(url);

    QNetworkRequest request{QUrl(url)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("player_iptv/0.1"));

    QNetworkReply* reply = networkManager_->get(request);
    activeReplies_.insert(reply, url);

    auto* timeoutTimer = new QTimer(reply);
    timeoutTimer->setSingleShot(true);
    connect(timeoutTimer, &QTimer::timeout, reply, [reply]() { reply->abort(); });
    timeoutTimer->start(kLogoDownloadTimeoutMs);

    connect(reply, &QNetworkReply::finished, this, [this, reply, timeoutTimer]() {
        timeoutTimer->stop();
        const QString finishedUrl = activeReplies_.take(reply);
        inFlightUrls_.remove(finishedUrl);

        const auto netErr = reply->error();
        const QByteArray rawBytes = (netErr == QNetworkReply::NoError) ? reply->readAll() : QByteArray{};
        reply->deleteLater();

        bool loadedOk = false;
        if (netErr == QNetworkReply::NoError && !rawBytes.isEmpty()) {
            QImage img;
            if (img.loadFromData(rawBytes)) {
                const QImage scaled = scaleLogoImage(img);
                const QPixmap pix = QPixmap::fromImage(scaled);
                if (!pix.isNull()) {
                    QDir().mkpath(cacheDir_);
                    QSaveFile out(cacheFilePath(finishedUrl));
                    if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        if (scaled.save(&out, "PNG")) {
                            out.commit();
                            enforceDiskLimit();
                        } else {
                            out.cancelWriting();
                        }
                    }
                    memoryCache_.insert(finishedUrl, new QPixmap(pix));
                    loadedOk = true;
                    emit logoReady(finishedUrl);
                }
            }
        }

        if (!loadedOk && !finishedUrl.isEmpty()) {
            failedUrls_.insert(finishedUrl);
        }

        pumpQueue();
    });
}
