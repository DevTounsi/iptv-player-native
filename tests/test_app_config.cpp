#include "core/AppConfig.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class TestAppConfig : public QObject {
    Q_OBJECT

private slots:
    void testLoadMissingFileReturnsDefaults() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString missingPath = tempDir.filePath(QStringLiteral("missing.json"));
        QString error;
        const AppConfigData data = AppConfig::load(missingPath, &error);

        QVERIFY(error.isEmpty());
        QVERIFY(data.m3uUrl.isEmpty());
        QCOMPARE(data.hwdec, QStringLiteral("auto-copy"));
        QCOMPARE(data.userAgent, QStringLiteral("VLC/3.0.20 LibVLC/3.0.20"));
        QCOMPARE(data.volume, 80);
        QCOMPARE(data.muted, false);
        QVERIFY(data.lastChannelUrl.isEmpty());
        QCOMPARE(data.networkCacheMb, 16);
        QCOMPARE(data.resumeLastChannel, true);
        QCOMPARE(data.enableHistory, true);
        QCOMPARE(data.lowResourceMode, true);
        QCOMPARE(data.antiStutterBuffer, true);
    }

    void testSaveAndLoadRoundTrip() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString configPath =
            QDir(tempDir.path()).filePath(QStringLiteral("nested/config.json"));

        AppConfigData input;
        input.m3uUrl = QStringLiteral("http://example.invalid/get.php?username=demo&password=secret");
        input.hwdec = QStringLiteral("vaapi");
        input.userAgent = QStringLiteral("IPTVSmartersPlayer");
        input.volume = 65;
        input.muted = true;
        input.lastChannelUrl = QStringLiteral("http://example.invalid/live/1.ts");
        input.networkCacheMb = 32;
        input.resumeLastChannel = false;
        input.enableHistory = false;
        input.lowResourceMode = false;
        input.antiStutterBuffer = false;

        QString saveError;
        QVERIFY2(AppConfig::save(input, configPath, &saveError), qPrintable(saveError));
        QVERIFY(saveError.isEmpty());

        QString loadError;
        const AppConfigData loaded = AppConfig::load(configPath, &loadError);
        QVERIFY2(loadError.isEmpty(), qPrintable(loadError));
        QCOMPARE(loaded.m3uUrl, input.m3uUrl);
        QCOMPARE(loaded.hwdec, input.hwdec);
        QCOMPARE(loaded.userAgent, input.userAgent);
        QCOMPARE(loaded.volume, input.volume);
        QCOMPARE(loaded.muted, input.muted);
        QCOMPARE(loaded.lastChannelUrl, input.lastChannelUrl);
        QCOMPARE(loaded.networkCacheMb, input.networkCacheMb);
        QCOMPARE(loaded.resumeLastChannel, false);
        QCOMPARE(loaded.enableHistory, false);
        QCOMPARE(loaded.lowResourceMode, false);
        QCOMPARE(loaded.antiStutterBuffer, false);
    }

    void testCorruptJsonReturnsDefaultsAndSetsError() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString corruptPath = tempDir.filePath(QStringLiteral("corrupt.json"));
        QFile file(corruptPath);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write("{ invalid json ");
        file.close();

        QString error;
        const AppConfigData data = AppConfig::load(corruptPath, &error);

        QVERIFY(!error.isEmpty());
        QCOMPARE(data.hwdec, QStringLiteral("auto-copy"));
        QCOMPARE(data.volume, 80);
        QCOMPARE(data.networkCacheMb, 16);
    }

    void testValueClamping() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString lowPath = tempDir.filePath(QStringLiteral("low.json"));
        {
            QFile file(lowPath);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(R"({"volume": -10, "networkCacheMb": 0})");
        }
        QString errorLow;
        const AppConfigData low = AppConfig::load(lowPath, &errorLow);
        QVERIFY(errorLow.isEmpty());
        QCOMPARE(low.volume, 0);
        QCOMPARE(low.networkCacheMb, 4);

        const QString highPath = tempDir.filePath(QStringLiteral("high.json"));
        {
            QFile file(highPath);
            QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
            file.write(R"({"volume": 200, "networkCacheMb": 500})");
        }
        QString errorHigh;
        const AppConfigData high = AppConfig::load(highPath, &errorHigh);
        QVERIFY(errorHigh.isEmpty());
        QCOMPARE(high.volume, 100);
        QCOMPARE(high.networkCacheMb, 64);
    }

    void testRedactUrlHidesCredentials() {
        const QString xtreamUrl = QStringLiteral(
            "http://example.invalid/get.php?username=alice_demo&password=supersecret&type=m3u_plus&output=ts");
        const QString redactedXtream = AppConfig::redactUrl(xtreamUrl);
        QVERIFY(!redactedXtream.contains(QStringLiteral("alice_demo")));
        QVERIFY(!redactedXtream.contains(QStringLiteral("supersecret")));
        QVERIFY(redactedXtream.contains(QStringLiteral("username=***")));
        QVERIFY(redactedXtream.contains(QStringLiteral("password=***")));
        QVERIFY(redactedXtream.contains(QStringLiteral("type=m3u_plus")));

        const QString authUrl = QStringLiteral("http://bob:hunter2@stream.example.invalid:8080/live/1.ts?Token=abc123&apiKey=xyz");
        const QString redactedAuth = AppConfig::redactUrl(authUrl);
        QVERIFY(!redactedAuth.contains(QStringLiteral("bob")));
        QVERIFY(!redactedAuth.contains(QStringLiteral("hunter2")));
        QVERIFY(!redactedAuth.contains(QStringLiteral("abc123")));
        QVERIFY(!redactedAuth.contains(QStringLiteral("xyz")));
        QVERIFY(redactedAuth.contains(QStringLiteral("***:***")));

        const QString plainUrl = QStringLiteral("http://stream.example.invalid/live/channel1.ts");
        QCOMPARE(AppConfig::redactUrl(plainUrl), plainUrl);
    }
};

QTEST_MAIN(TestAppConfig)
#include "test_app_config.moc"
