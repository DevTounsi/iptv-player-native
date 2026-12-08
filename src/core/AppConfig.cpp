#include "core/AppConfig.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>

namespace {

constexpr int kMinVolume = 0;
constexpr int kMaxVolume = 100;
constexpr int kMinCacheMb = 4;
constexpr int kMaxCacheMb = 64;

int clampVolume(int value) {
    return std::clamp(value, kMinVolume, kMaxVolume);
}

int clampCacheMb(int value) {
    return std::clamp(value, kMinCacheMb, kMaxCacheMb);
}

const QSet<QString>& sensitiveQueryKeys() {
    static const QSet<QString> keys = {
        QStringLiteral("username"),
        QStringLiteral("user"),
        QStringLiteral("password"),
        QStringLiteral("pass"),
        QStringLiteral("token"),
        QStringLiteral("key"),
        QStringLiteral("apikey"),
    };
    return keys;
}

} // namespace

QString AppConfig::defaultConfigPath() {
    const QString configDir =
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    return QDir(configDir).filePath(QStringLiteral("config.json"));
}

AppConfigData AppConfig::load(const QString& path, QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }

    AppConfigData defaults;
    QFile file(path);
    if (!file.exists()) {
        return defaults;
    }

    if (!file.open(QIODevice::ReadOnly)) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to open config file: %1").arg(file.errorString());
        }
        return defaults;
    }

    const QByteArray raw = file.readAll();
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut) {
            *errorOut = parseError.error != QJsonParseError::NoError
                ? QStringLiteral("Invalid config JSON: %1").arg(parseError.errorString())
                : QStringLiteral("Invalid config JSON: root must be an object");
        }
        return defaults;
    }

    const QJsonObject obj = doc.object();
    AppConfigData data;

    if (obj.contains(QStringLiteral("m3uUrl")) && obj.value(QStringLiteral("m3uUrl")).isString()) {
        data.m3uUrl = obj.value(QStringLiteral("m3uUrl")).toString();
    }
    if (obj.contains(QStringLiteral("hwdec")) && obj.value(QStringLiteral("hwdec")).isString()) {
        const QString hwdec = obj.value(QStringLiteral("hwdec")).toString();
        if (!hwdec.isEmpty()) {
            data.hwdec = hwdec;
        }
    }
    if (obj.contains(QStringLiteral("userAgent")) &&
        obj.value(QStringLiteral("userAgent")).isString()) {
        const QString ua = obj.value(QStringLiteral("userAgent")).toString().trimmed();
        if (!ua.isEmpty()) {
            data.userAgent = ua;
        }
    }
    if (obj.contains(QStringLiteral("volume")) && obj.value(QStringLiteral("volume")).isDouble()) {
        data.volume = clampVolume(obj.value(QStringLiteral("volume")).toInt(defaults.volume));
    }
    if (obj.contains(QStringLiteral("muted")) && obj.value(QStringLiteral("muted")).isBool()) {
        data.muted = obj.value(QStringLiteral("muted")).toBool(defaults.muted);
    }
    if (obj.contains(QStringLiteral("lastChannelUrl")) &&
        obj.value(QStringLiteral("lastChannelUrl")).isString()) {
        data.lastChannelUrl = obj.value(QStringLiteral("lastChannelUrl")).toString();
    }
    if (obj.contains(QStringLiteral("networkCacheMb")) &&
        obj.value(QStringLiteral("networkCacheMb")).isDouble()) {
        data.networkCacheMb =
            clampCacheMb(obj.value(QStringLiteral("networkCacheMb")).toInt(defaults.networkCacheMb));
    }
    if (obj.contains(QStringLiteral("resumeLastChannel")) &&
        obj.value(QStringLiteral("resumeLastChannel")).isBool()) {
        data.resumeLastChannel =
            obj.value(QStringLiteral("resumeLastChannel")).toBool(defaults.resumeLastChannel);
    }
    if (obj.contains(QStringLiteral("enableHistory")) &&
        obj.value(QStringLiteral("enableHistory")).isBool()) {
        data.enableHistory =
            obj.value(QStringLiteral("enableHistory")).toBool(defaults.enableHistory);
    }
    if (obj.contains(QStringLiteral("lowResourceMode")) &&
        obj.value(QStringLiteral("lowResourceMode")).isBool()) {
        data.lowResourceMode =
            obj.value(QStringLiteral("lowResourceMode")).toBool(defaults.lowResourceMode);
    }
    if (obj.contains(QStringLiteral("antiStutterBuffer")) &&
        obj.value(QStringLiteral("antiStutterBuffer")).isBool()) {
        data.antiStutterBuffer =
            obj.value(QStringLiteral("antiStutterBuffer")).toBool(defaults.antiStutterBuffer);
    }

    return data;
}

bool AppConfig::save(const AppConfigData& data, const QString& path, QString* errorOut) {
    if (errorOut) {
        errorOut->clear();
    }

    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath())) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to create config directory: %1")
                            .arg(info.absolutePath());
        }
        return false;
    }

    QJsonObject obj;
    obj.insert(QStringLiteral("m3uUrl"), data.m3uUrl);
    obj.insert(QStringLiteral("hwdec"), data.hwdec);
    obj.insert(QStringLiteral("userAgent"),
               data.userAgent.trimmed().isEmpty() ? QStringLiteral("VLC/3.0.20 LibVLC/3.0.20")
                                                  : data.userAgent.trimmed());
    obj.insert(QStringLiteral("volume"), clampVolume(data.volume));
    obj.insert(QStringLiteral("muted"), data.muted);
    obj.insert(QStringLiteral("lastChannelUrl"), data.lastChannelUrl);
    obj.insert(QStringLiteral("networkCacheMb"), clampCacheMb(data.networkCacheMb));
    obj.insert(QStringLiteral("resumeLastChannel"), data.resumeLastChannel);
    obj.insert(QStringLiteral("enableHistory"), data.enableHistory);
    obj.insert(QStringLiteral("lowResourceMode"), data.lowResourceMode);
    obj.insert(QStringLiteral("antiStutterBuffer"), data.antiStutterBuffer);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to open config file for writing: %1")
                            .arg(file.errorString());
        }
        return false;
    }

    const QByteArray payload = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (file.write(payload) != payload.size()) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to write config file: %1").arg(file.errorString());
        }
        file.cancelWriting();
        return false;
    }

    if (!file.commit()) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to commit config file: %1").arg(file.errorString());
        }
        return false;
    }

    return true;
}

QString AppConfig::redactUrl(const QString& url) {
    if (url.isEmpty()) {
        return url;
    }

    QUrl parsed(url);
    if (!parsed.isValid()) {
        return url;
    }

    bool modified = false;
    const QString redaction = QStringLiteral("***");

    if (!parsed.userName().isEmpty()) {
        parsed.setUserName(redaction);
        modified = true;
    }
    if (!parsed.password().isEmpty()) {
        parsed.setPassword(redaction);
        modified = true;
    }

    if (parsed.hasQuery()) {
        QUrlQuery query(parsed);
        auto items = query.queryItems(QUrl::FullyDecoded);
        const QSet<QString>& keys = sensitiveQueryKeys();
        for (auto& item : items) {
            if (keys.contains(item.first.toLower())) {
                item.second = redaction;
                modified = true;
            }
        }
        if (modified) {
            query.setQueryItems(items);
            parsed.setQuery(query);
        }
    }

    return modified ? parsed.toString(QUrl::PrettyDecoded) : url;
}
