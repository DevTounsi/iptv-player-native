#pragma once

#include <QCache>
#include <QHash>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QString>

#include <deque>

class QNetworkAccessManager;
class QNetworkReply;

/**
 * @brief Lazy, bounded-memory and bounded-disk cache for channel logos.
 */
class LogoCache : public QObject {
    Q_OBJECT

public:
    static QString defaultCacheDir();

    explicit LogoCache(const QString& cacheDir = defaultCacheDir(),
                       qint64 maxDiskBytes = 50LL * 1024 * 1024,
                       int maxMemoryItems = 128,
                       QObject* parent = nullptr);
    ~LogoCache() override;

    QPixmap logoForUrl(const QString& url);
    qint64 currentDiskUsageBytes() const;
    void enforceDiskLimit();

signals:
    void logoReady(const QString& url);

private:
    QString cacheFilePath(const QString& url) const;
    void pumpQueue();
    void startDownload(const QString& url);

    QString cacheDir_;
    qint64 maxDiskBytes_ = 50LL * 1024 * 1024;
    QCache<QString, QPixmap> memoryCache_;
    QNetworkAccessManager* networkManager_ = nullptr;

    std::deque<QString> pendingQueue_;
    QSet<QString> queuedUrls_;
    QHash<QNetworkReply*, QString> activeReplies_;
    QSet<QString> inFlightUrls_;
    QSet<QString> failedUrls_;
};
