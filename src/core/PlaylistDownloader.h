#pragma once

#include <QObject>
#include <QSaveFile>
#include <QString>
#include <QUrl>

#include <memory>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

/**
 * @brief Streams an HTTP/HTTPS playlist directly to disk with bounded RAM usage.
 */
class PlaylistDownloader : public QObject {
    Q_OBJECT

public:
    explicit PlaylistDownloader(QObject* parent = nullptr);
    ~PlaylistDownloader() override;

    void downloadToFile(const QUrl& url,
                        const QString& destPath,
                        int timeoutMs = 30000,
                        const QString& userAgent = QStringLiteral("VLC/3.0.20 LibVLC/3.0.20"));
    void cancel();
    bool isRunning() const;

signals:
    void progress(qint64 bytesReceived, qint64 bytesTotal);
    void finished(const QString& savedPath);
    void failed(const QString& errorMessage);

private slots:
    void onReadyRead();
    void onDownloadProgress(qint64 bytesReceived, qint64 bytesTotal);
    void onReplyFinished();
    void onTimeout();

private:
    void cleanupTransfer();
    QString sanitizeErrorText(const QString& rawMessage) const;

    QNetworkAccessManager* networkManager_ = nullptr;
    QNetworkReply* reply_ = nullptr;
    QTimer* timeoutTimer_ = nullptr;
    std::unique_ptr<QSaveFile> saveFile_;
    QUrl currentUrl_;
    QString destPath_;
    int timeoutMs_ = 30000;
};
