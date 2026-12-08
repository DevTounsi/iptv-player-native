#include "core/AppConfig.h"
#include "core/ChannelDatabase.h"

#include <QBuffer>
#include <QTemporaryDir>
#include <QtTest>

class TestSessionPersistence : public QObject {
    Q_OBJECT

private slots:
    void testRestartPreservesFavoritesHistoryAndResumeTarget() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString configPath = tempDir.filePath(QStringLiteral("config.json"));
        const QString dbPath = tempDir.filePath(QStringLiteral("channels.db"));

        // Session 1: import playlist, mark favorite, play channels, save config.
        {
            ChannelDatabase db;
            QString err;
            QVERIFY2(db.open(dbPath, &err), qPrintable(err));

            QByteArray m3u =
                "#EXTM3U\n"
                "#EXTINF:-1 group-title=\"FR\",TF1\nhttp://example.invalid/live/1.ts\n"
                "#EXTINF:-1 group-title=\"FR\",Arte HD\nhttp://example.invalid/live/2.ts\n"
                "#EXTINF:-1 group-title=\"Sport\",EuroSport\nhttp://example.invalid/live/3.ts\n";
            QBuffer buf(&m3u);
            QVERIFY(buf.open(QIODevice::ReadOnly));
            const M3uParseStats stats = db.importFromM3u(buf, &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QCOMPARE(stats.entriesParsed, 3);

            QVERIFY(db.setFavorite(QStringLiteral("http://example.invalid/live/2.ts"), true, &err));
            QVERIFY(db.recordHistory(QStringLiteral("http://example.invalid/live/1.ts"),
                                     QStringLiteral("TF1"), QStringLiteral("FR"), 50, &err));
            QVERIFY(db.recordHistory(QStringLiteral("http://example.invalid/live/2.ts"),
                                     QStringLiteral("Arte HD"), QStringLiteral("FR"), 50, &err));

            AppConfigData cfg;
            cfg.m3uUrl = QStringLiteral("http://example.invalid/get.php?username=demo&password=pw");
            cfg.volume = 55;
            cfg.muted = true;
            cfg.resumeLastChannel = true;
            cfg.lastChannelUrl = QStringLiteral("http://example.invalid/live/2.ts");
            QVERIFY2(AppConfig::save(cfg, configPath, &err), qPrintable(err));
        }

        // Session 2: reopen config and database from disk.
        {
            QString err;
            const AppConfigData loadedCfg = AppConfig::load(configPath, &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QCOMPARE(loadedCfg.volume, 55);
            QCOMPARE(loadedCfg.muted, true);
            QCOMPARE(loadedCfg.resumeLastChannel, true);
            QCOMPARE(loadedCfg.lastChannelUrl, QStringLiteral("http://example.invalid/live/2.ts"));

            ChannelDatabase db;
            QVERIFY2(db.open(dbPath, &err), qPrintable(err));

            const std::optional<ChannelRecord> resumeRec = db.findByUrl(loadedCfg.lastChannelUrl, &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QVERIFY(resumeRec.has_value());
            QCOMPARE(resumeRec->entry.name, QStringLiteral("Arte HD"));
            QCOMPARE(resumeRec->isFavorite, true);

            const auto hist = db.listHistory(10, &err);
            QVERIFY2(err.isEmpty(), qPrintable(err));
            QCOMPARE(hist.size(), std::size_t(2));
            QCOMPARE(hist[0].entry.name, QStringLiteral("Arte HD"));
            QCOMPARE(hist[0].isFavorite, true);
            QCOMPARE(hist[1].entry.name, QStringLiteral("TF1"));
        }
    }
};

QTEST_MAIN(TestSessionPersistence)
#include "test_session_persistence.moc"
