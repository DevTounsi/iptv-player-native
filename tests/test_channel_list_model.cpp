#include "core/ChannelDatabase.h"
#include "ui/ChannelListModel.h"

#include <QAbstractItemModelTester>
#include <QBuffer>
#include <QSignalSpy>
#include <QtTest>

class TestChannelListModel : public QObject {
    Q_OBJECT

private slots:
    void testQtAbstractItemModelTester() {
        ChannelDatabase db;
        QString err;
        QVERIFY2(db.open(QStringLiteral(":memory:"), &err), qPrintable(err));

        QByteArray m3u =
            "#EXTM3U\n"
            "#EXTINF:-1 group-title=\"News\",France Info\nhttp://example.invalid/live/1.ts\n"
            "#EXTINF:-1 group-title=\"Sport\",Channel 2\nhttp://example.invalid/live/2.ts\n"
            "#EXTINF:-1 group-title=\"VOD\",Movie 1\nhttp://example.invalid/movie/3.mkv\n";
        QBuffer buf(&m3u);
        QVERIFY(buf.open(QIODevice::ReadOnly));
        db.importFromM3u(buf, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));

        ChannelListModel model(&db);
        model.refresh();

        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
        Q_UNUSED(tester);

        QCOMPARE(model.rowCount(), 3);
        model.notifyFavoriteChanged(QStringLiteral("http://example.invalid/live/1.ts"), true);
        QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
                 QStringLiteral("★ France Info"));

        ChannelQuery q;
        q.mediaType = MediaType::Movie;
        model.setQuery(q);
        QCOMPARE(model.rowCount(), 1);
    }

    void testVirtualizedPaginationOn10kRows() {
        ChannelDatabase db;
        QString err;
        QVERIFY2(db.open(QStringLiteral(":memory:"), &err), qPrintable(err));

        QByteArray m3u;
        m3u.reserve(900000);
        m3u.append("#EXTM3U\n");
        for (int i = 0; i < 10000; ++i) {
            m3u.append("#EXTINF:-1 group-title=\"Group ");
            m3u.append(QByteArray::number(i % 20));
            m3u.append("\",Channel ");
            m3u.append(QByteArray::number(i));
            m3u.append("\nhttp://example.invalid/live/");
            m3u.append(QByteArray::number(i));
            m3u.append(".ts\n");
        }
        QBuffer buf(&m3u);
        QVERIFY(buf.open(QIODevice::ReadOnly));
        const M3uParseStats stats = db.importFromM3u(buf, &err);
        QVERIFY2(err.isEmpty(), qPrintable(err));
        QCOMPARE(stats.entriesParsed, 10000);

        ChannelListModel model(&db);
        model.refresh();
        QCOMPARE(model.rowCount(), 10000);

        QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
                 QStringLiteral("Channel 0"));
        QCOMPARE(model.data(model.index(5000, 0), Qt::DisplayRole).toString(),
                 QStringLiteral("Channel 5000"));
        QCOMPARE(model.data(model.index(9999, 0), Qt::DisplayRole).toString(),
                 QStringLiteral("Channel 9999"));
        QCOMPARE(model.data(model.index(5000, 0), ChannelListModel::UrlRole).toString(),
                 QStringLiteral("http://example.invalid/live/5000.ts"));

        // Touch more distinct pages than kMaxCachedPages (6) and verify bound holds.
        for (int row : {0, 1000, 2000, 3000, 4000, 5000, 6000, 7000, 8000, 9000}) {
            QVERIFY(!model.data(model.index(row, 0), Qt::DisplayRole).toString().isEmpty());
        }
        QVERIFY(model.cachedPageCount() <= ChannelListModel::kMaxCachedPages);

        QSignalSpy changedSpy(&model, &QAbstractItemModel::dataChanged);
        model.notifyFavoriteChanged(QStringLiteral("http://example.invalid/live/9000.ts"), true);
        QCOMPARE(changedSpy.count(), 1);
        QCOMPARE(model.data(model.index(9000, 0), ChannelListModel::IsFavoriteRole).toBool(), true);

        ChannelQuery searchQ;
        searchQ.searchText = QStringLiteral("Channel 7777");
        model.setQuery(searchQ);
        QCOMPARE(model.rowCount(), 1);
        QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
                 QStringLiteral("Channel 7777"));
    }

    void testHistoryModeAndSearch() {
        ChannelDatabase db;
        QString err;
        QVERIFY2(db.open(QStringLiteral(":memory:"), &err), qPrintable(err));

        QByteArray m3u =
            "#EXTM3U\n"
            "#EXTINF:-1 group-title=\"News\",France Info\nhttp://example.invalid/live/1.ts\n"
            "#EXTINF:-1 group-title=\"Sport\",beIN 1\nhttp://example.invalid/live/2.ts\n"
            "#EXTINF:-1 group-title=\"Cinema\",Action HD\nhttp://example.invalid/live/3.ts\n";
        QBuffer buf(&m3u);
        QVERIFY(buf.open(QIODevice::ReadOnly));
        db.importFromM3u(buf, &err);

        QVERIFY(db.recordHistory(QStringLiteral("http://example.invalid/live/1.ts"),
                                 QStringLiteral("France Info"), QStringLiteral("News"), 10, &err));
        QVERIFY(db.recordHistory(QStringLiteral("http://example.invalid/live/2.ts"),
                                 QStringLiteral("beIN 1"), QStringLiteral("Sport"), 10, &err));
        QVERIFY(db.recordHistory(QStringLiteral("http://example.invalid/live/3.ts"),
                                 QStringLiteral("Action HD"), QStringLiteral("Cinema"), 10, &err));

        ChannelListModel model(&db);
        QAbstractItemModelTester tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal);
        Q_UNUSED(tester);

        model.setHistoryMode(true);
        QVERIFY(model.isHistoryMode());
        QCOMPARE(model.rowCount(), 3);
        QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
                 QStringLiteral("Action HD"));
        QCOMPARE(model.data(model.index(1, 0), Qt::DisplayRole).toString(),
                 QStringLiteral("beIN 1"));
        QCOMPARE(model.data(model.index(2, 0), Qt::DisplayRole).toString(),
                 QStringLiteral("France Info"));

        ChannelQuery filterQ;
        filterQ.searchText = QStringLiteral("bein");
        model.setQuery(filterQ);
        QCOMPARE(model.rowCount(), 1);
        QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
                 QStringLiteral("beIN 1"));

        model.setQuery(ChannelQuery{});
        model.setHistoryMode(false);
        QVERIFY(!model.isHistoryMode());
        QCOMPARE(model.rowCount(), 3);
    }
};

QTEST_MAIN(TestChannelListModel)
#include "test_channel_list_model.moc"
