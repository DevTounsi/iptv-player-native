#include "core/PlaylistDownloader.h"
#include "core/AppConfig.h"

#include <QDir>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QVariant>

PlaylistDownloader::PlaylistDownloader(QObject* parent)
    : QObject(parent),
      networkManager_(new QNetworkAccessManager(this)),
      timeoutTimer_(new QTimer(this)) {
    timeoutTimer_->setSingleShot(true);
    connect(timeoutTimer_, &QTimer::timeout, this, &PlaylistDownloader::onTimeout);
}

PlaylistDownloader::~PlaylistDownloader() {
    cleanupTransfer();
}

void PlaylistDownloader::downloadToFile(const QUrl& url,
                                        const QString& destPath,
                                        int timeoutMs,
                                        const QString& userAgent) {
    if (isRunning()) {
        cleanupTransfer();
    }

    currentUrl_ = url;
    destPath_ = destPath;
    timeoutMs_ = timeoutMs > 0 ? timeoutMs : 30000;

    if (!url.isValid() || url.isEmpty()) {
        emit failed(QStringLiteral("Invalid playlist URL: %1")
                        .arg(AppConfig::redactUrl(url.toString())));
        return;
    }

    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        emit failed(QStringLiteral("Unsupported URL scheme for %1")
                        .arg(AppConfig::redactUrl(url.toString())));
        return;
    }

    const QFileInfo destInfo(destPath);
    if (!QDir().mkpath(destInfo.absolutePath())) {
        emit failed(QStringLiteral("Failed to create destination directory: %1")
                        .arg(destInfo.absolutePath()));
        return;
    }

    saveFile_ = std::make_unique<QSaveFile>(destPath);
    if (!saveFile_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString err = saveFile_->errorString();
        saveFile_.reset();
        emit failed(QStringLiteral("Failed to open destination file: %1").arg(err));
        return;
    }

    const QString effectiveUa = userAgent.trimmed().isEmpty()
        ? QStringLiteral("VLC/3.0.20 LibVLC/3.0.20")
        : userAgent.trimmed();
    QNetworkRequest request(url);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, effectiveUa);

    reply_ = networkManager_->get(request);
    connect(reply_, &QNetworkReply::readyRead, this, &PlaylistDownloader::onReadyRead);
    connect(reply_, &QNetworkReply::downloadProgress,
            this, &PlaylistDownloader::onDownloadProgress);
    connect(reply_, &QNetworkReply::finished, this, &PlaylistDownloader::onReplyFinished);

    timeoutTimer_->start(timeoutMs_);
}

void PlaylistDownloader::cancel() {
    cleanupTransfer();
}

bool PlaylistDownloader::isRunning() const {
    return reply_ != nullptr;
}

void PlaylistDownloader::onReadyRead() {
    if (!reply_ || !saveFile_) {
        return;
    }

    timeoutTimer_->start(timeoutMs_);

    const QByteArray chunk = reply_->readAll();
    if (!chunk.isEmpty()) {
        if (saveFile_->write(chunk) != chunk.size()) {
            const QString writeErr = saveFile_->errorString();
            cleanupTransfer();
            emit failed(QStringLiteral("Failed to write playlist chunk: %1").arg(writeErr));
        }
    }
}

void PlaylistDownloader::onDownloadProgress(qint64 bytesReceived, qint64 bytesTotal) {
    if (!reply_) {
        return;
    }
    timeoutTimer_->start(timeoutMs_);
    emit progress(bytesReceived, bytesTotal);
}

void PlaylistDownloader::onReplyFinished() {
    if (!reply_) {
        return;
    }

    timeoutTimer_->stop();

    QNetworkReply* finishedReply = reply_;
    reply_ = nullptr;
    finishedReply->disconnect(this);

    bool writeOk = true;
    QString writeError;
    if (saveFile_ && finishedReply->bytesAvailable() > 0) {
        const QByteArray tail = finishedReply->readAll();
        if (!tail.isEmpty() && saveFile_->write(tail) != tail.size()) {
            writeOk = false;
            writeError = saveFile_->errorString();
        }
    }

    const QNetworkReply::NetworkError netErr = finishedReply->error();
    const QString netErrText = sanitizeErrorText(finishedReply->errorString());
    const QVariant statusAttr = finishedReply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    const int httpStatus = statusAttr.isValid() ? statusAttr.toInt() : 0;
    const bool httpOk = !statusAttr.isValid() || (httpStatus >= 200 && httpStatus < 300);

    finishedReply->deleteLater();

    if (!writeOk) {
        if (saveFile_) {
            saveFile_->cancelWriting();
            saveFile_.reset();
        }
        emit failed(QStringLiteral("Failed to write playlist file: %1").arg(writeError));
        return;
    }

    if (netErr != QNetworkReply::NoError || !httpOk) {
        if (saveFile_) {
            saveFile_->cancelWriting();
            saveFile_.reset();
        }
        const QString redactedUrl = AppConfig::redactUrl(currentUrl_.toString());
        if (statusAttr.isValid() && !httpOk) {
            emit failed(QStringLiteral("HTTP %1 downloading %2: %3")
                            .arg(httpStatus)
                            .arg(redactedUrl)
                            .arg(netErrText));
        } else {
            emit failed(QStringLiteral("Network error downloading %1: %2")
                            .arg(redactedUrl)
                            .arg(netErrText));
        }
        return;
    }

    if (!saveFile_ || !saveFile_->commit()) {
        const QString commitErr =
            saveFile_ ? saveFile_->errorString() : QStringLiteral("No open output file");
        saveFile_.reset();
        emit failed(QStringLiteral("Failed to finalize playlist file: %1").arg(commitErr));
        return;
    }

    const QString savedPath = destPath_;
    saveFile_.reset();
    emit finished(savedPath);
}

void PlaylistDownloader::onTimeout() {
    if (!reply_) {
        return;
    }
    const QString redactedUrl = AppConfig::redactUrl(currentUrl_.toString());
    const int ms = timeoutMs_;
    cleanupTransfer();
    emit failed(QStringLiteral("Download timed out after %1 ms for %2").arg(ms).arg(redactedUrl));
}

void PlaylistDownloader::cleanupTransfer() {
    if (timeoutTimer_) {
        timeoutTimer_->stop();
    }
    if (reply_) {
        QNetworkReply* activeReply = reply_;
        reply_ = nullptr;
        activeReply->disconnect(this);
        activeReply->abort();
        activeReply->deleteLater();
    }
    if (saveFile_) {
        saveFile_->cancelWriting();
        saveFile_.reset();
    }
}

QString PlaylistDownloader::sanitizeErrorText(const QString& rawMessage) const {
    QString sanitized = rawMessage;
    const QString redacted = AppConfig::redactUrl(currentUrl_.toString());
    const QString rawStr = currentUrl_.toString();
    if (!rawStr.isEmpty()) {
        sanitized.replace(rawStr, redacted);
    }
    const QString encodedStr = QString::fromUtf8(currentUrl_.toEncoded());
    if (!encodedStr.isEmpty()) {
        sanitized.replace(encodedStr, redacted);
    }
    return sanitized;
}
