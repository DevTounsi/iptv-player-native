#pragma once

#include <QString>

/**
 * @brief Persistent application configuration settings.
 */
struct AppConfigData {
    QString m3uUrl;
    QString hwdec = QStringLiteral("auto-copy");
    QString userAgent = QStringLiteral("VLC/3.0.20 LibVLC/3.0.20");
    int volume = 80;
    bool muted = false;
    QString lastChannelUrl;
    int networkCacheMb = 16;
    bool resumeLastChannel = true;
    bool enableHistory = true;
    bool lowResourceMode = true;
    bool antiStutterBuffer = true;
};

/**
 * @brief Loads, saves, and sanitizes local user configuration.
 */
class AppConfig {
public:
    static QString defaultConfigPath();

    static AppConfigData load(const QString& path = defaultConfigPath(),
                              QString* errorOut = nullptr);

    static bool save(const AppConfigData& data,
                     const QString& path = defaultConfigPath(),
                     QString* errorOut = nullptr);

    static QString redactUrl(const QString& url);
};
