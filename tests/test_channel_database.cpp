#include "core/ChannelDatabase.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class TestChannelDatabase : public QObject {
    Q_OBJECT

private:
    static bool importString(ChannelDatabase& db, const QByteArray& m3u, QString* error = nullptr) {
        QByteArray copy = m3u;
        QBuffer buf(&copy);
        if (!buf.open(QIODevice::ReadOnly)) {
            return false;
        }
        const M3uParseStats stats = db.importFromM3u(buf, error);
        return (!error || error->isEmpty()) && stats.entriesParsed > 0;
    }

private slots:
    void testOpenAndImportSmallPlaylist() {
        ChannelDatabase db;
        QString err;
        QVERIFY2(db.open(QStringLiteral(":memory:"), &err), qPrintable(err));
        QVERIFY(db.isOpen());

        const QByteArray m3u =
            "#EXTM3U\n"
            "#EXTINF:-1 tvg-id=\"tf1\" tvg-name=\"TF1 HD\" tvg-logo=\"http://cdn.example.invalid/tf1.png\" group-title=\"FR | Généraliste\",TF1 HD\n"
            "http://example.invalid/live/1.ts\n"
            "#EXTINF:-1 tvg-name=\"beIN Sport\" group-title=\"FR | Sport\",beIN Sport 1\n"
            "http://example.invalid/live/2.ts\n"
            "#EXTINF:-1 tvg-name=\"Inception\" group-title=\"VOD | Sci-Fi\",Inception\n"
            "http://example.invalid/movie/10.mkv\n"
            "#EXTINF:-1 tvg-name=\"Dark S01E01\" group-title=\"Séries\",Dark S01E01\n"
            "http://example.invalid/series/20.mp4\n";

        QVERIFY2(importString(db, m3u, &err), qPrintable(err));

        QCOMPARE(db.countChannels(ChannelQuery{}, &err), 4);
        QVERIFY2(err.isEmpty(), qPrintable(err));

        const auto all = db.queryChannels(ChannelQuery{}, 0, 10, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(all.size(), std::size_t(4));
        QCOMPARE(all[0].entry.name, QStringLiteral("TF1 HD"));
        QCOMPARE(all[0].entry.mediaType, MediaType::Live);
        QCOMPARE(all[2].entry.mediaType, MediaType::Movie);
        QCOMPARE(all[3].entry.mediaType, MediaType::Series);

        const auto groups = db.listGroups(std::nullopt, false, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(groups.size(), std::size_t(4));

        const auto liveGroups = db.listGroups(MediaType::Live, false, &err);
        QCOMPARE(liveGroups.size(), std::size_t(2));
    }

    void testFtsSearchAndSpecialCharacters() {
        ChannelDatabase db;
        QString err;
        QVERIFY(db.open(QStringLiteral(":memory:"), &err));

        const QByteArray m3u =
            "#EXTM3U\n"
            "#EXTINF:-1 tvg-name=\"Séries Cultes\" group-title=\"Séries\",Dark S01E01\n"
            "http://example.invalid/series/1.mp4\n"
            "#EXTINF:-1 tvg-name=\"Inception\" group-title=\"VOD | Sci-Fi\",Inception (2010)\n"
            "http://example.invalid/movie/2.mkv\n"
            "#EXTINF:-1 tvg-name=\"Canal+ Sport\" group-title=\"FR | Sport\",C+ Sport 100%\n"
            "http://example.invalid/live/3.ts\n";

        QVERIFY(importString(db, m3u, &err));

        // Diacritics-insensitive match: "series" matches "Séries"
        ChannelQuery qSeries;
        qSeries.searchText = QStringLiteral("series");
        const auto resSeries = db.queryChannels(qSeries, 0, 10, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(resSeries.size(), std::size_t(1));
        QCOMPARE(resSeries[0].entry.name, QStringLiteral("Dark S01E01"));

        // Prefix match: "incept" matches "Inception"
        ChannelQuery qPrefix;
        qPrefix.searchText = QStringLiteral("incept");
        const auto resPrefix = db.queryChannels(qPrefix, 0, 10, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(resPrefix.size(), std::size_t(1));
        QCOMPARE(resPrefix[0].entry.name, QStringLiteral("Inception (2010)"));

        // Multi-word search
        ChannelQuery qMulti;
        qMulti.searchText = QStringLiteral("canal sport");
        const auto resMulti = db.queryChannels(qMulti, 0, 10, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(resMulti.size(), std::size_t(1));

        // Special characters must never trigger FTS5 syntax errors
        for (const QString& special : {QStringLiteral("C+"),
                                       QStringLiteral("FR | Sport"),
                                       QStringLiteral("100%"),
                                       QStringLiteral("\"\"\"\"")}) {
            ChannelQuery qSpec;
            qSpec.searchText = special;
            const qint64 cnt = db.countChannels(qSpec, &err);
            QVERIFY2(err.isEmpty(), qPrintable(QStringLiteral("FTS failed for '%1': %2").arg(special, err)));
            Q_UNUSED(cnt);
            const auto rows = db.queryChannels(qSpec, 0, 10, &err);
            QVERIFY2(err.isEmpty(), qPrintable(QStringLiteral("FTS query failed for '%1': %2").arg(special, err)));
            Q_UNUSED(rows);
        }
    }

    void testPaginationAndFilters() {
        ChannelDatabase db;
        QString err;
        QVERIFY(db.open(QStringLiteral(":memory:"), &err));

        QByteArray m3u = "#EXTM3U\n";
        for (int i = 1; i <= 15; ++i) {
            const QByteArray grp = (i % 2 == 0) ? "Even" : "Odd";
            const QByteArray kind = (i <= 10) ? "live" : "movie";
            m3u += "#EXTINF:-1 group-title=\"" + grp + "\",Item " + QByteArray::number(i) + "\n";
            m3u += "http://example.invalid/" + kind + "/" + QByteArray::number(i) + ".ts\n";
        }
        QVERIFY(importString(db, m3u, &err));

        QVERIFY(db.setFavorite(QStringLiteral("http://example.invalid/live/2.ts"), true, &err));
        QVERIFY(db.setFavorite(QStringLiteral("http://example.invalid/movie/12.ts"), true, &err));

        // Pagination check
        const auto page1 = db.queryChannels(ChannelQuery{}, 0, 5, &err);
        const auto page2 = db.queryChannels(ChannelQuery{}, 5, 5, &err);
        QCOMPARE(page1.size(), std::size_t(5));
        QCOMPARE(page2.size(), std::size_t(5));
        QCOMPARE(page1[0].entry.name, QStringLiteral("Item 1"));
        QCOMPARE(page2[0].entry.name, QStringLiteral("Item 6"));

        // MediaType + Group filter
        ChannelQuery qLiveEven;
        qLiveEven.mediaType = MediaType::Live;
        qLiveEven.group = QStringLiteral("Even");
        QCOMPARE(db.countChannels(qLiveEven, &err), 5);
        const auto liveEven = db.queryChannels(qLiveEven, 0, 10, &err);
        QCOMPARE(liveEven.size(), std::size_t(5));
        QCOMPARE(liveEven[0].isFavorite, true);

        // FavoritesOnly + MediaType filter
        ChannelQuery qFavMovie;
        qFavMovie.favoritesOnly = true;
        qFavMovie.mediaType = MediaType::Movie;
        QCOMPARE(db.countChannels(qFavMovie, &err), 1);
        const auto favMovie = db.queryChannels(qFavMovie, 0, 10, &err);
        QCOMPARE(favMovie.size(), std::size_t(1));
        QCOMPARE(favMovie[0].entry.name, QStringLiteral("Item 12"));
    }

    void testFavoritesSurvivePlaylistRefresh() {
        ChannelDatabase db;
        QString err;
        QVERIFY(db.open(QStringLiteral(":memory:"), &err));

        const QByteArray m3u1 =
            "#EXTM3U\n"
            "#EXTINF:-1 group-title=\"FR\",Channel A\n"
            "http://example.invalid/live/a.ts\n"
            "#EXTINF:-1 group-title=\"FR\",Channel B\n"
            "http://example.invalid/live/b.ts\n";
        QVERIFY(importString(db, m3u1, &err));
        QVERIFY(db.setFavorite(QStringLiteral("http://example.invalid/live/b.ts"), true, &err));
        QVERIFY(db.isFavorite(QStringLiteral("http://example.invalid/live/b.ts")));

        // Re-import refreshed playlist
        const QByteArray m3u2 =
            "#EXTM3U\n"
            "#EXTINF:-1 group-title=\"FR HD\",Channel B HD\n"
            "http://example.invalid/live/b.ts\n"
            "#EXTINF:-1 group-title=\"FR\",Channel C\n"
            "http://example.invalid/live/c.ts\n";
        QVERIFY(importString(db, m3u2, &err));

        QVERIFY(db.isFavorite(QStringLiteral("http://example.invalid/live/b.ts")));
        ChannelQuery qFav;
        qFav.favoritesOnly = true;
        const auto favs = db.queryChannels(qFav, 0, 10, &err);
        QCOMPARE(favs.size(), std::size_t(1));
        QCOMPARE(favs[0].entry.name, QStringLiteral("Channel B HD"));
        QCOMPARE(favs[0].isFavorite, true);
    }

    void testHistoryOrderAndCap() {
        ChannelDatabase db;
        QString err;
        QVERIFY(db.open(QStringLiteral(":memory:"), &err));

        for (int i = 1; i <= 5; ++i) {
            QVERIFY2(db.recordHistory(QStringLiteral("http://example.invalid/live/%1.ts").arg(i),
                                      QStringLiteral("Ch %1").arg(i),
                                      QStringLiteral("Group"),
                                      3,
                                      &err),
                     qPrintable(err));
        }

        // Re-play Ch 1 so it moves to the top
        QVERIFY(db.recordHistory(QStringLiteral("http://example.invalid/live/1.ts"),
                                 QStringLiteral("Ch 1"),
                                 QStringLiteral("Group"),
                                 3,
                                 &err));

        const auto hist = db.listHistory(10, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(hist.size(), std::size_t(3));
        QCOMPARE(hist[0].entry.name, QStringLiteral("Ch 1"));
        QCOMPARE(hist[1].entry.name, QStringLiteral("Ch 5"));
        QCOMPARE(hist[2].entry.name, QStringLiteral("Ch 4"));
    }

    void testFindByUrlAndClearHistory() {
        ChannelDatabase db;
        QString err;
        QVERIFY(db.open(QStringLiteral(":memory:"), &err));

        const QByteArray m3u =
            "#EXTM3U\n"
            "#EXTINF:-1 group-title=\"FR\",France 2\n"
            "http://example.invalid/live/f2.ts\n";
        QVERIFY(importString(db, m3u, &err));
        QVERIFY(db.setFavorite(QStringLiteral("http://example.invalid/live/f2.ts"), true, &err));

        const auto found = db.findByUrl(QStringLiteral("http://example.invalid/live/f2.ts"), &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QVERIFY(found.has_value());
        QCOMPARE(found->entry.name, QStringLiteral("France 2"));
        QCOMPARE(found->isFavorite, true);

        const auto missing = db.findByUrl(QStringLiteral("http://example.invalid/live/missing.ts"), &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QVERIFY(!missing.has_value());

        QVERIFY(db.recordHistory(QStringLiteral("http://example.invalid/live/f2.ts"),
                                 QStringLiteral("France 2"),
                                 QStringLiteral("FR"),
                                 10,
                                 &err));
        QVERIFY(db.recordHistory(QStringLiteral("http://example.invalid/live/f3.ts"),
                                 QStringLiteral("France 3"),
                                 QStringLiteral("FR"),
                                 10,
                                 &err));
        QCOMPARE(db.listHistory(10, &err).size(), std::size_t(2));

        QVERIFY(db.removeFromHistory(QStringLiteral("http://example.invalid/live/f2.ts"), &err));
        QVERIFY2(err.isEmpty(), qPrintable(err));
        const auto afterRemove = db.listHistory(10, &err);
        QCOMPARE(afterRemove.size(), std::size_t(1));
        QCOMPARE(afterRemove[0].entry.url, QStringLiteral("http://example.invalid/live/f3.ts"));

        QVERIFY(db.clearHistory(&err));
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QVERIFY(db.listHistory(10, &err).empty());
    }

    void testBenchmark50kImportAndSearch() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString m3uPath = tempDir.filePath(QStringLiteral("playlist_50k.m3u"));
        {
            QFile out(m3uPath);
            QVERIFY(out.open(QIODevice::WriteOnly | QIODevice::Truncate));
            out.write("#EXTM3U\n");
            for (int i = 0; i < 50000; ++i) {
                const char* kind = (i % 5 == 0) ? "movie" : ((i % 7 == 0) ? "series" : "live");
                const QByteArray line = QByteArrayLiteral("#EXTINF:-1 tvg-id=\"id_") +
                    QByteArray::number(i) +
                    QByteArrayLiteral("\" tvg-name=\"Channel ") + QByteArray::number(i) +
                    QByteArrayLiteral("\" tvg-logo=\"http://cdn.example.invalid/logo_") +
                    QByteArray::number(i % 500) +
                    QByteArrayLiteral(".png\" group-title=\"Group ") +
                    QByteArray::number(i % 40) +
                    QByteArrayLiteral("\",Channel ") + QByteArray::number(i) +
                    QByteArrayLiteral("\nhttp://example.invalid/") + kind +
                    QByteArrayLiteral("/demo/pass/") + QByteArray::number(i) +
                    QByteArrayLiteral(".ts\n");
                out.write(line);
            }
        }

        ChannelDatabase db;
        QString err;
        const QString dbPath = tempDir.filePath(QStringLiteral("channels.db"));
        QVERIFY2(db.open(dbPath, &err), qPrintable(err));

        QFile in(m3uPath);
        QVERIFY(in.open(QIODevice::ReadOnly));

        QElapsedTimer importTimer;
        importTimer.start();
        const M3uParseStats stats = db.importFromM3u(in, &err);
        const qint64 importMs = importTimer.elapsed();

        qInfo() << "SQLite imported 50,000 M3U entries + FTS5 rebuild in" << importMs << "ms";
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(stats.entriesParsed, 50000);
        QCOMPARE(db.countChannels(ChannelQuery{}, &err), 50000);
        QVERIFY2(importMs < 15000,
                 qPrintable(QStringLiteral("50k import took %1 ms (>= 15000 ms)").arg(importMs)));

        ChannelQuery searchQ;
        searchQ.searchText = QStringLiteral("Channel 4242");

        QElapsedTimer searchTimer;
        searchTimer.start();
        const auto found = db.queryChannels(searchQ, 0, 50, &err);
        const qint64 searchMs = searchTimer.elapsed();

        qInfo() << "FTS5 search on 50,000 entries took" << searchMs << "ms, hits:" << found.size();
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QVERIFY(!found.empty());
        QCOMPARE(found[0].entry.name, QStringLiteral("Channel 4242"));
        QVERIFY2(searchMs < 250,
                 qPrintable(QStringLiteral("FTS5 search took %1 ms (>= 250 ms)").arg(searchMs)));
    }
};

QTEST_MAIN(TestChannelDatabase)
#include "test_channel_database.moc"
