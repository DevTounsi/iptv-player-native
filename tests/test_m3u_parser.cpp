#include "core/M3uParser.h"

#include <QBuffer>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <vector>

class TestM3uParser : public QObject {
    Q_OBJECT

private slots:
    void testParseValidXtreamEntries() {
        QByteArray data;
        data.append("\xEF\xBB\xBF");
        data.append("#EXTM3U\r\n");
        data.append("#EXTINF:-1 tvg-id=\"TF1.fr\" tvg-name=\"TF1 HD\" tvg-logo=\"http://cdn.example.invalid/tf1.png\" group-title=\"FR | Généraliste\",TF1 HD\r\n");
        data.append("#EXTVLCOPT:http-user-agent=VLC/3.0\r\n");
        data.append("http://example.invalid/live/demo/pass/101.ts\r\n");
        data.append("#EXTINF:-1 tvg-id=\"\" tvg-name=\"Inception\" tvg-logo=\"http://cdn.example.invalid/mov.jpg\" group-title=\"VOD | Sci-Fi\",Inception (2010)\r\n");
        data.append("http://example.invalid/movie/demo/pass/202.mkv\r\n");
        data.append("#EXTINF:-1 tvg-name=\"Breaking Bad S01E01\" group-title=\"Séries US\",Breaking Bad S01E01\r\n");
        data.append("http://example.invalid/series/demo/pass/303.mp4\r\n");

        QBuffer buffer(&data);
        QVERIFY(buffer.open(QIODevice::ReadOnly));

        std::vector<ChannelEntry> entries;
        QString error;
        const M3uParseStats stats = M3uParser::parse(
            buffer,
            [&](ChannelEntry&& entry) {
                entries.push_back(std::move(entry));
                return true;
            },
            &error);

        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(stats.entriesParsed, 3);
        QCOMPARE(stats.skippedMalformed, 0);
        QCOMPARE(entries.size(), std::size_t(3));

        QCOMPARE(entries[0].tvgId, QStringLiteral("TF1.fr"));
        QCOMPARE(entries[0].tvgName, QStringLiteral("TF1 HD"));
        QCOMPARE(entries[0].tvgLogo, QStringLiteral("http://cdn.example.invalid/tf1.png"));
        QCOMPARE(entries[0].group, QStringLiteral("FR | Généraliste"));
        QCOMPARE(entries[0].name, QStringLiteral("TF1 HD"));
        QCOMPARE(entries[0].url, QStringLiteral("http://example.invalid/live/demo/pass/101.ts"));
        QCOMPARE(entries[0].mediaType, MediaType::Live);

        QCOMPARE(entries[1].name, QStringLiteral("Inception (2010)"));
        QCOMPARE(entries[1].mediaType, MediaType::Movie);

        QCOMPARE(entries[2].name, QStringLiteral("Breaking Bad S01E01"));
        QCOMPARE(entries[2].mediaType, MediaType::Series);
    }

    void testParseCommasInsideQuotedAttributes() {
        QByteArray data(
            "#EXTM3U\n"
            "#EXTINF:-1 tvg-name=\"Show, The\" group-title=\"FR | Films, 4K, HDR\",Le Film, Partie 1\n"
            "http://example.invalid/vod/42.mp4\n");

        QBuffer buffer(&data);
        QVERIFY(buffer.open(QIODevice::ReadOnly));

        std::vector<ChannelEntry> entries;
        const M3uParseStats stats = M3uParser::parse(buffer, [&](ChannelEntry&& entry) {
            entries.push_back(std::move(entry));
            return true;
        });

        QCOMPARE(stats.entriesParsed, 1);
        QCOMPARE(stats.skippedMalformed, 0);
        QCOMPARE(entries[0].tvgName, QStringLiteral("Show, The"));
        QCOMPARE(entries[0].group, QStringLiteral("FR | Films, 4K, HDR"));
        QCOMPARE(entries[0].name, QStringLiteral("Le Film, Partie 1"));
        QCOMPARE(entries[0].mediaType, MediaType::Movie);
    }

    void testParseMalformedAndOrphanLines() {
        QByteArray data(
            "#EXTM3U\n"
            "http://example.invalid/orphan.ts\n"
            "#EXTINF:-1 group-title=\"News\",Missing URL Channel\n"
            "#EXTINF:-1,Fallback ExtGrp Channel\n"
            "#EXTGRP:Sports\n"
            "http://example.invalid/live/sports.ts\n"
            "#EXTINF:-1,Invalid Url Line\n"
            "not_a_valid_url_without_scheme\n"
            "#EXTINF:-1,Trailing Missing URL\n");

        QBuffer buffer(&data);
        QVERIFY(buffer.open(QIODevice::ReadOnly));

        std::vector<ChannelEntry> entries;
        const M3uParseStats stats = M3uParser::parse(buffer, [&](ChannelEntry&& entry) {
            entries.push_back(std::move(entry));
            return true;
        });

        QCOMPARE(stats.entriesParsed, 1);
        // 1 orphan URL + 1 replaced EXTINF + 1 invalid URL line + 1 trailing EXTINF
        QCOMPARE(stats.skippedMalformed, 4);
        QCOMPARE(entries.size(), std::size_t(1));
        QCOMPARE(entries[0].name, QStringLiteral("Fallback ExtGrp Channel"));
        QCOMPARE(entries[0].group, QStringLiteral("Sports"));
        QCOMPARE(entries[0].url, QStringLiteral("http://example.invalid/live/sports.ts"));
    }

    void testEarlyAbortCallback() {
        QByteArray data(
            "#EXTM3U\n"
            "#EXTINF:-1,Ch 1\nhttp://example.invalid/1.ts\n"
            "#EXTINF:-1,Ch 2\nhttp://example.invalid/2.ts\n"
            "#EXTINF:-1,Ch 3\nhttp://example.invalid/3.ts\n"
            "#EXTINF:-1,Ch 4\nhttp://example.invalid/4.ts\n");

        QBuffer buffer(&data);
        QVERIFY(buffer.open(QIODevice::ReadOnly));

        int count = 0;
        const M3uParseStats stats = M3uParser::parse(buffer, [&](ChannelEntry&&) {
            ++count;
            return count < 2;
        });

        QCOMPARE(count, 2);
        QCOMPARE(stats.entriesParsed, 2);
        QCOMPARE(stats.skippedMalformed, 0);
    }

    void testBenchmark50kEntries() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString path = tempDir.filePath(QStringLiteral("playlist_50k.m3u"));
        {
            QFile out(path);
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

        QFile in(path);
        QVERIFY(in.open(QIODevice::ReadOnly));

        QElapsedTimer timer;
        timer.start();

        qint64 count = 0;
        QString error;
        const M3uParseStats stats = M3uParser::parse(
            in,
            [&](ChannelEntry&& entry) {
                Q_UNUSED(entry);
                ++count;
                return true;
            },
            &error);

        const qint64 elapsedMs = timer.elapsed();
        qInfo() << "Parsed 50,000 M3U entries in" << elapsedMs << "ms";

        QVERIFY2(error.isEmpty(), qPrintable(error));
        QCOMPARE(count, 50000);
        QCOMPARE(stats.entriesParsed, 50000);
        QCOMPARE(stats.skippedMalformed, 0);
        QVERIFY2(elapsedMs < 5000,
                 qPrintable(QStringLiteral("Parsing 50k entries took %1 ms (>= 5000 ms)").arg(elapsedMs)));
    }
};

QTEST_MAIN(TestM3uParser)
#include "test_m3u_parser.moc"
