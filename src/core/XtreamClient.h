#pragma once

#include <QObject>
#include <QSaveFile>
#include <QString>
#include <QUrl>

#include <QHash>
#include <memory>
#include <optional>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

/**
 * @brief Xtream Codes endpoint and credentials extracted from an M3U URL.
 */
struct XtreamCredentials {
    QString baseUrl;
    QString username;
    QString password;
    QString outputExt = QStringLiteral("ts");
};

/**
 * @brief Sequential low-RAM Xtream Codes API client (player_api.php -> M3U file).
 */
class XtreamClient : public QObject {
    Q_OBJECT

public:
    explicit XtreamClient(QObject* parent = nullptr);
    ~XtreamClient() override;

    static std::optional<XtreamCredentials> extractFromM3uUrl(const QUrl& url);

    void fetchToM3uFile(const XtreamCredentials& creds,
                        const QString& destM3uPath,
                        int timeoutMs = 30000,
                        const QString& userAgent = QStringLiteral("VLC/3.0.20 LibVLC/3.0.20"));
    void cancel();
    bool isRunning() const;

signals:
    void statusMessage(const QString& message);
    void progress(qint64 step, qint64 totalSteps);
    void finished(const QString& savedM3uPath);
    void failed(const QString& errorMessage);

private slots:
    void onReplyFinished();
    void onTimeout();

private:
    enum class Step {
        Idle = 0,
        LiveCategories,
        LiveStreams,
        VodCategories,
        VodStreams,
    };

    void startStep(Step step);
    void cleanupTransfer();
    bool handleCategoriesJson(const QByteArray& raw, QHash<QString, QString>& outMap);
    bool writeLiveStreamsJson(const QByteArray& raw, QString* errorOut);
    bool writeVodStreamsJson(const QByteArray& raw, QString* errorOut);
    QString buildActionUrl(const QString& action) const;
    QString sanitizeErrorText(const QString& rawMessage, const QUrl& reqUrl) const;

    QNetworkAccessManager* networkManager_ = nullptr;
    QNetworkReply* reply_ = nullptr;
    QTimer* timeoutTimer_ = nullptr;
    std::unique_ptr<QSaveFile> saveFile_;

    XtreamCredentials creds_;
    QString destPath_;
    QString userAgent_;
    int timeoutMs_ = 30000;
    Step step_ = Step::Idle;
    QUrl currentRequestUrl_;

    QHash<QString, QString> liveCategories_;
    QHash<QString, QString> vodCategories_;
    qint64 liveWritten_ = 0;
    qint64 vodWritten_ = 0;
};
