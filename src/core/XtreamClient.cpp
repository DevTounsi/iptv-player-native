#include "core/XtreamClient.h"
#include "core/AppConfig.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrlQuery>
#include <QVariant>

namespace {

QString cleanAttr(QString value) {
    value.replace(QLatin1Char('"'), QLatin1Char('\''));
    value.replace(QLatin1Char('\r'), QLatin1Char(' '));
    value.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return value.trimmed();
}

QString cleanText(QString value) {
    value.replace(QLatin1Char('\r'), QLatin1Char(' '));
    value.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return value.trimmed();
}

bool writeM3uLine(QSaveFile& file,
                  const QString& tvgId,
                  const QString& tvgName,
                  const QString& tvgLogo,
                  const QString& group,
                  const QString& title,
                  const QString& streamUrl) {
    const QString safeTitle = cleanText(title);
    const QString line = QStringLiteral(
        "#EXTINF:-1 tvg-id=\"%1\" tvg-name=\"%2\" tvg-logo=\"%3\" group-title=\"%4\",%5\n%6\n")
                             .arg(cleanAttr(tvgId),
                                  cleanAttr(tvgName),
                                  cleanAttr(tvgLogo),
                                  cleanAttr(group),
                                  safeTitle,
                                  cleanText(streamUrl));
    const QByteArray bytes = line.toUtf8();
    return file.write(bytes) == bytes.size();
}

} // namespace

XtreamClient::XtreamClient(QObject* parent)
    : QObject(parent),
      networkManager_(new QNetworkAccessManager(this)),
      timeoutTimer_(new QTimer(this)) {
    timeoutTimer_->setSingleShot(true);
    connect(timeoutTimer_, &QTimer::timeout, this, &XtreamClient::onTimeout);
}

XtreamClient::~XtreamClient() {
    cleanupTransfer();
}

std::optional<XtreamCredentials> XtreamClient::extractFromM3uUrl(const QUrl& url) {
    if (!url.isValid() || url.host().isEmpty()) {
        return std::nullopt;
    }
    const QString scheme = url.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) {
        return std::nullopt;
    }

    const QString path = url.path();
    const QString lowerPath = path.toLower();
    QString prefix;
    if (lowerPath.endsWith(QLatin1String("/get.php"))) {
        prefix = path.left(path.size() - 8);
    } else if (lowerPath.endsWith(QLatin1String("/player_api.php"))) {
        prefix = path.left(path.size() - 15);
    } else {
        return std::nullopt;
    }

    const QUrlQuery query(url);
    QString username;
    QString password;
    QString output;
    for (const auto& item : query.queryItems(QUrl::FullyDecoded)) {
        const QString key = item.first.toLower();
        if (key == QLatin1String("username")) {
            username = item.second;
        } else if (key == QLatin1String("password")) {
            password = item.second;
        } else if (key == QLatin1String("output")) {
            output = item.second.toLower();
        }
    }

    if (username.isEmpty() || password.isEmpty()) {
        return std::nullopt;
    }

    XtreamCredentials creds;
    creds.baseUrl = QStringLiteral("%1://%2").arg(scheme, url.host());
    if (url.port() > 0) {
        creds.baseUrl += QStringLiteral(":%1").arg(url.port());
    }
    if (!prefix.isEmpty()) {
        creds.baseUrl += prefix;
    }
    creds.username = username;
    creds.password = password;
    creds.outputExt = (output == QLatin1String("m3u8") || output == QLatin1String("hls"))
        ? QStringLiteral("m3u8")
        : QStringLiteral("ts");
    return creds;
}

void XtreamClient::fetchToM3uFile(const XtreamCredentials& creds,
                                  const QString& destM3uPath,
                                  int timeoutMs,
                                  const QString& userAgent) {
    if (isRunning()) {
        cleanupTransfer();
    }

    creds_ = creds;
    destPath_ = destM3uPath;
    timeoutMs_ = timeoutMs > 0 ? timeoutMs : 30000;
    userAgent_ = userAgent.trimmed().isEmpty()
        ? QStringLiteral("VLC/3.0.20 LibVLC/3.0.20")
        : userAgent.trimmed();
    liveCategories_.clear();
    vodCategories_.clear();
    liveWritten_ = 0;
    vodWritten_ = 0;

    if (creds_.baseUrl.isEmpty() || creds_.username.isEmpty() || creds_.password.isEmpty()) {
        emit failed(QStringLiteral("Identifiants Xtream incomplets"));
        return;
    }

    const QFileInfo destInfo(destPath_);
    if (!QDir().mkpath(destInfo.absolutePath())) {
        emit failed(QStringLiteral("Impossible de créer le dossier: %1")
                        .arg(destInfo.absolutePath()));
        return;
    }

    saveFile_ = std::make_unique<QSaveFile>(destPath_);
    if (!saveFile_->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        const QString err = saveFile_->errorString();
        saveFile_.reset();
        emit failed(QStringLiteral("Impossible d'ouvrir %1: %2").arg(destPath_, err));
        return;
    }

    if (saveFile_->write("#EXTM3U\n") != 8) {
        const QString err = saveFile_->errorString();
        saveFile_->cancelWriting();
        saveFile_.reset();
        emit failed(QStringLiteral("Erreur écriture M3U: %1").arg(err));
        return;
    }

    startStep(Step::LiveCategories);
}

void XtreamClient::cancel() {
    cleanupTransfer();
}

bool XtreamClient::isRunning() const {
    return step_ != Step::Idle;
}

void XtreamClient::startStep(Step step) {
    step_ = step;

    QString action;
    QString status;
    qint64 stepNum = 1;
    switch (step) {
    case Step::LiveCategories:
        action = QStringLiteral("get_live_categories");
        status = QStringLiteral("API Xtream (1/4) : catégories Live...");
        stepNum = 1;
        break;
    case Step::LiveStreams:
        action = QStringLiteral("get_live_streams");
        status = QStringLiteral("API Xtream (2/4) : chaînes Live...");
        stepNum = 2;
        break;
    case Step::VodCategories:
        action = QStringLiteral("get_vod_categories");
        status = QStringLiteral("API Xtream (3/4) : catégories Films...");
        stepNum = 3;
        break;
    case Step::VodStreams:
        action = QStringLiteral("get_vod_streams");
        status = QStringLiteral("API Xtream (4/4) : liste Films...");
        stepNum = 4;
        break;
    case Step::Idle:
        return;
    }

    emit statusMessage(status);
    emit progress(stepNum, 4);

    currentRequestUrl_ = QUrl(buildActionUrl(action));
    QNetworkRequest request(currentRequestUrl_);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setHeader(QNetworkRequest::UserAgentHeader, userAgent_);

    reply_ = networkManager_->get(request);
    connect(reply_, &QNetworkReply::finished, this, &XtreamClient::onReplyFinished);
    timeoutTimer_->start(timeoutMs_);
}

void XtreamClient::onReplyFinished() {
    if (!reply_) {
        return;
    }

    timeoutTimer_->stop();
    QNetworkReply* finishedReply = reply_;
    reply_ = nullptr;
    finishedReply->disconnect(this);

    const QNetworkReply::NetworkError netErr = finishedReply->error();
    const QString netErrText = sanitizeErrorText(finishedReply->errorString(), currentRequestUrl_);
    const QVariant statusAttr = finishedReply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    const int httpStatus = statusAttr.isValid() ? statusAttr.toInt() : 0;
    const bool httpOk = !statusAttr.isValid() || (httpStatus >= 200 && httpStatus < 300);
    const QByteArray payload = (netErr == QNetworkReply::NoError && httpOk)
        ? finishedReply->readAll()
        : QByteArray{};
    finishedReply->deleteLater();

    const Step currentStep = step_;
    const bool isVodStep =
        (currentStep == Step::VodCategories || currentStep == Step::VodStreams);

    if (netErr != QNetworkReply::NoError || !httpOk) {
        if (isVodStep && liveWritten_ > 0) {
            if (saveFile_ && saveFile_->commit()) {
                saveFile_.reset();
                const QString path = destPath_;
                cleanupTransfer();
                emit finished(path);
                return;
            }
        }
        const QString safeUrl = AppConfig::redactUrl(currentRequestUrl_.toString());
        cleanupTransfer();
        if (statusAttr.isValid() && !httpOk) {
            emit failed(QStringLiteral("HTTP %1 via Xtream API (%2): %3")
                            .arg(httpStatus)
                            .arg(safeUrl, netErrText));
        } else {
            emit failed(QStringLiteral("Erreur réseau Xtream API (%1): %2")
                            .arg(safeUrl, netErrText));
        }
        return;
    }

    if (currentStep == Step::LiveCategories) {
        handleCategoriesJson(payload, liveCategories_);
        startStep(Step::LiveStreams);
        return;
    }

    if (currentStep == Step::LiveStreams) {
        QString writeErr;
        if (!writeLiveStreamsJson(payload, &writeErr)) {
            cleanupTransfer();
            emit failed(writeErr);
            return;
        }
        startStep(Step::VodCategories);
        return;
    }

    if (currentStep == Step::VodCategories) {
        handleCategoriesJson(payload, vodCategories_);
        startStep(Step::VodStreams);
        return;
    }

    if (currentStep == Step::VodStreams) {
        QString writeErr;
        if (!writeVodStreamsJson(payload, &writeErr) && liveWritten_ == 0) {
            cleanupTransfer();
            emit failed(writeErr);
            return;
        }
        if (liveWritten_ + vodWritten_ == 0) {
            cleanupTransfer();
            emit failed(QStringLiteral("L'API Xtream n'a renvoyé aucune chaîne"));
            return;
        }
        if (!saveFile_ || !saveFile_->commit()) {
            const QString err =
                saveFile_ ? saveFile_->errorString() : QStringLiteral("Fichier M3U fermé");
            cleanupTransfer();
            emit failed(QStringLiteral("Erreur finalisation M3U: %1").arg(err));
            return;
        }
        saveFile_.reset();
        const QString saved = destPath_;
        cleanupTransfer();
        emit finished(saved);
    }
}

void XtreamClient::onTimeout() {
    if (!reply_) {
        return;
    }
    const QString safeUrl = AppConfig::redactUrl(currentRequestUrl_.toString());
    const int ms = timeoutMs_;
    const bool allowCommit = (step_ == Step::VodCategories || step_ == Step::VodStreams) &&
                             liveWritten_ > 0;
    if (allowCommit && saveFile_ && saveFile_->commit()) {
        saveFile_.reset();
        const QString saved = destPath_;
        cleanupTransfer();
        emit finished(saved);
        return;
    }
    cleanupTransfer();
    emit failed(QStringLiteral("Timeout API Xtream (%1 ms) pour %2").arg(ms).arg(safeUrl));
}

void XtreamClient::cleanupTransfer() {
    step_ = Step::Idle;
    if (timeoutTimer_) {
        timeoutTimer_->stop();
    }
    if (reply_) {
        QNetworkReply* active = reply_;
        reply_ = nullptr;
        active->disconnect(this);
        active->abort();
        active->deleteLater();
    }
    if (saveFile_) {
        saveFile_->cancelWriting();
        saveFile_.reset();
    }
}

bool XtreamClient::handleCategoriesJson(const QByteArray& raw, QHash<QString, QString>& outMap) {
    outMap.clear();
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) {
        return false;
    }
    const QJsonArray arr = doc.array();
    outMap.reserve(arr.size());
    for (const QJsonValue& val : arr) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        const QString id = obj.value(QStringLiteral("category_id")).toVariant().toString();
        const QString name = obj.value(QStringLiteral("category_name")).toString();
        if (!id.isEmpty() && !name.isEmpty()) {
            outMap.insert(id, name);
        }
    }
    return true;
}

bool XtreamClient::writeLiveStreamsJson(const QByteArray& raw, QString* errorOut) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) {
        if (errorOut) {
            *errorOut = QStringLiteral("Réponse JSON invalide pour get_live_streams");
        }
        return false;
    }

    const QString userEnc = QString::fromUtf8(QUrl::toPercentEncoding(creds_.username));
    const QString passEnc = QString::fromUtf8(QUrl::toPercentEncoding(creds_.password));

    const QJsonArray arr = doc.array();
    for (const QJsonValue& val : arr) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        const QString streamId = obj.value(QStringLiteral("stream_id")).toVariant().toString();
        if (streamId.isEmpty() || streamId == QLatin1String("0")) {
            continue;
        }
        QString name = obj.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) {
            name = QStringLiteral("Channel %1").arg(streamId);
        }
        const QString catId = obj.value(QStringLiteral("category_id")).toVariant().toString();
        const QString group = liveCategories_.value(catId, QStringLiteral("Live TV"));
        const QString epgId = obj.value(QStringLiteral("epg_channel_id")).toString();
        const QString logo = obj.value(QStringLiteral("stream_icon")).toString();
        const QString streamUrl = QStringLiteral("%1/live/%2/%3/%4.%5")
                                      .arg(creds_.baseUrl, userEnc, passEnc, streamId, creds_.outputExt);

        if (!writeM3uLine(*saveFile_, epgId, name, logo, group, name, streamUrl)) {
            if (errorOut) {
                *errorOut = QStringLiteral("Erreur écriture flux Live: %1").arg(saveFile_->errorString());
            }
            return false;
        }
        ++liveWritten_;
    }
    return true;
}

bool XtreamClient::writeVodStreamsJson(const QByteArray& raw, QString* errorOut) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) {
        if (errorOut) {
            *errorOut = QStringLiteral("Réponse JSON invalide pour get_vod_streams");
        }
        return false;
    }

    const QString userEnc = QString::fromUtf8(QUrl::toPercentEncoding(creds_.username));
    const QString passEnc = QString::fromUtf8(QUrl::toPercentEncoding(creds_.password));

    const QJsonArray arr = doc.array();
    for (const QJsonValue& val : arr) {
        if (!val.isObject()) {
            continue;
        }
        const QJsonObject obj = val.toObject();
        const QString streamId = obj.value(QStringLiteral("stream_id")).toVariant().toString();
        if (streamId.isEmpty() || streamId == QLatin1String("0")) {
            continue;
        }
        QString name = obj.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) {
            name = QStringLiteral("Movie %1").arg(streamId);
        }
        const QString catId = obj.value(QStringLiteral("category_id")).toVariant().toString();
        const QString group = vodCategories_.value(catId, QStringLiteral("VOD"));
        const QString logo = obj.value(QStringLiteral("stream_icon")).toString();
        QString ext = obj.value(QStringLiteral("container_extension")).toString().trimmed();
        if (ext.isEmpty()) {
            ext = QStringLiteral("mp4");
        }
        const QString streamUrl = QStringLiteral("%1/movie/%2/%3/%4.%5")
                                      .arg(creds_.baseUrl, userEnc, passEnc, streamId, ext);

        if (!writeM3uLine(*saveFile_, QString(), name, logo, group, name, streamUrl)) {
            if (errorOut) {
                *errorOut = QStringLiteral("Erreur écriture VOD: %1").arg(saveFile_->errorString());
            }
            return false;
        }
        ++vodWritten_;
    }
    return true;
}

QString XtreamClient::buildActionUrl(const QString& action) const {
    QUrl url(creds_.baseUrl + QStringLiteral("/player_api.php"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("username"), creds_.username);
    query.addQueryItem(QStringLiteral("password"), creds_.password);
    query.addQueryItem(QStringLiteral("action"), action);
    url.setQuery(query);
    return url.toString();
}

QString XtreamClient::sanitizeErrorText(const QString& rawMessage, const QUrl& reqUrl) const {
    QString sanitized = rawMessage;
    const QString redacted = AppConfig::redactUrl(reqUrl.toString());
    const QString rawStr = reqUrl.toString();
    if (!rawStr.isEmpty()) {
        sanitized.replace(rawStr, redacted);
    }
    const QString encodedStr = QString::fromUtf8(reqUrl.toEncoded());
    if (!encodedStr.isEmpty()) {
        sanitized.replace(encodedStr, redacted);
    }
    return sanitized;
}
