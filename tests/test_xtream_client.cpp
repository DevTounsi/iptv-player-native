#include "core/M3uParser.h"
#include "core/XtreamClient.h"

#include <QFile>
#include <QHostAddress>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <vector>

class TestXtreamClient : public QObject {
    Q_OBJECT

private slots:
    void testExtractFromM3uUrl() {
        const auto credsTs = XtreamClient::extractFromM3uUrl(QUrl(QStringLiteral(
            "http://demo.example.invalid/get.php?username=alice&password=pw123&type=m3u_plus&output=ts")));
        QVERIFY(credsTs.has_value());
        QCOMPARE(credsTs->baseUrl, QStringLiteral("http://demo.example.invalid"));
        QCOMPARE(credsTs->username, QStringLiteral("alice"));
        QCOMPARE(credsTs->password, QStringLiteral("pw123"));
        QCOMPARE(credsTs->outputExt, QStringLiteral("ts"));

        const auto credsHls = XtreamClient::extractFromM3uUrl(QUrl(QStringLiteral(
            "https://demo.example.invalid:8443/sub/GET.PHP?username=bob&password=pw2&output=m3u8")));
        QVERIFY(credsHls.has_value());
        QCOMPARE(credsHls->baseUrl, QStringLiteral("https://demo.example.invalid:8443/sub"));
        QCOMPARE(credsHls->username, QStringLiteral("bob"));
        QCOMPARE(credsHls->password, QStringLiteral("pw2"));
        QCOMPARE(credsHls->outputExt, QStringLiteral("m3u8"));

        const auto plain = XtreamClient::extractFromM3uUrl(
            QUrl(QStringLiteral("http://demo.example.invalid/playlist.m3u")));
        QVERIFY(!plain.has_value());
    }

    void testFetchToM3uFileStreamsLiveAndVod() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        connect(&server, &QTcpServer::newConnection, &server, [&]() {
            QTcpSocket* client = server.nextPendingConnection();
            connect(client, &QTcpSocket::readyRead, client, [client]() {
                const QByteArray req = client->readAll();
                QByteArray body = "[]";
                if (req.contains("action=get_live_categories")) {
                    body = "[{\"category_id\":\"10\",\"category_name\":\"FR | \\\"Généraliste\\\"\"}]";
                } else if (req.contains("action=get_live_streams")) {
                    body = "[{\"stream_id\":101,\"name\":\"TF1 HD\",\"category_id\":\"10\",\"epg_channel_id\":\"TF1.fr\",\"stream_icon\":\"http://cdn.example.invalid/tf1.png\"}]";
                } else if (req.contains("action=get_vod_categories")) {
                    body = "[{\"category_id\":\"20\",\"category_name\":\"VOD | Sci-Fi\"}]";
                } else if (req.contains("action=get_vod_streams")) {
                    body = "[{\"stream_id\":202,\"name\":\"Inception\",\"category_id\":\"20\",\"stream_icon\":\"http://cdn.example.invalid/inc.jpg\",\"container_extension\":\"mkv\"}]";
                }
                const QByteArray response =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: application/json\r\n"
                    "Content-Length: " + QByteArray::number(body.size()) + "\r\n"
                    "Connection: close\r\n\r\n" + body;
                client->write(response);
                client->flush();
                client->disconnectFromHost();
            });
            connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
        });

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString m3uDest = tempDir.filePath(QStringLiteral("xtream.m3u"));

        XtreamCredentials creds;
        creds.baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        creds.username = QStringLiteral("demo");
        creds.password = QStringLiteral("pass");
        creds.outputExt = QStringLiteral("ts");

        XtreamClient client;
        QSignalSpy finishedSpy(&client, &XtreamClient::finished);
        QSignalSpy failedSpy(&client, &XtreamClient::failed);

        client.fetchToM3uFile(creds, m3uDest, 5000);

        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == 1 || failedSpy.count() > 0, 5000);
        QCOMPARE(failedSpy.count(), 0);
        QCOMPARE(finishedSpy.count(), 1);
        QCOMPARE(finishedSpy.takeFirst().at(0).toString(), m3uDest);
        QVERIFY(!client.isRunning());

        QFile in(m3uDest);
        QVERIFY(in.open(QIODevice::ReadOnly));
        std::vector<ChannelEntry> entries;
        QString parseErr;
        const M3uParseStats stats = M3uParser::parse(
            in,
            [&](ChannelEntry&& e) {
                entries.push_back(std::move(e));
                return true;
            },
            &parseErr);

        QVERIFY2(parseErr.isEmpty(), qPrintable(parseErr));
        QCOMPARE(stats.entriesParsed, 2);
        QCOMPARE(stats.skippedMalformed, 0);

        QCOMPARE(entries[0].name, QStringLiteral("TF1 HD"));
        QCOMPARE(entries[0].group, QStringLiteral("FR | 'Généraliste'"));
        QCOMPARE(entries[0].tvgId, QStringLiteral("TF1.fr"));
        QCOMPARE(entries[0].mediaType, MediaType::Live);
        QCOMPARE(entries[0].url, QStringLiteral("%1/live/demo/pass/101.ts").arg(creds.baseUrl));

        QCOMPARE(entries[1].name, QStringLiteral("Inception"));
        QCOMPARE(entries[1].group, QStringLiteral("VOD | Sci-Fi"));
        QCOMPARE(entries[1].mediaType, MediaType::Movie);
        QCOMPARE(entries[1].url, QStringLiteral("%1/movie/demo/pass/202.mkv").arg(creds.baseUrl));
    }

    void testHttpErrorRedactsCredentials() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        connect(&server, &QTcpServer::newConnection, &server, [&]() {
            QTcpSocket* client = server.nextPendingConnection();
            connect(client, &QTcpSocket::readyRead, client, [client]() {
                client->readAll();
                const QByteArray response =
                    "HTTP/1.1 403 Forbidden\r\n"
                    "Content-Length: 9\r\n"
                    "Connection: close\r\n\r\n"
                    "Forbidden";
                client->write(response);
                client->flush();
                client->disconnectFromHost();
            });
            connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
        });

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString m3uDest = tempDir.filePath(QStringLiteral("fail.m3u"));

        XtreamCredentials creds;
        creds.baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
        creds.username = QStringLiteral("secretuser");
        creds.password = QStringLiteral("secretpass");

        XtreamClient client;
        QSignalSpy finishedSpy(&client, &XtreamClient::finished);
        QSignalSpy failedSpy(&client, &XtreamClient::failed);

        client.fetchToM3uFile(creds, m3uDest, 5000);

        QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() == 1 || finishedSpy.count() > 0, 5000);
        QCOMPARE(finishedSpy.count(), 0);
        QCOMPARE(failedSpy.count(), 1);
        QVERIFY(!QFile::exists(m3uDest));

        const QString errMsg = failedSpy.takeFirst().at(0).toString();
        QVERIFY(!errMsg.contains(QStringLiteral("secretuser")));
        QVERIFY(!errMsg.contains(QStringLiteral("secretpass")));
        QVERIFY(errMsg.contains(QStringLiteral("***")));
    }
};

QTEST_MAIN(TestXtreamClient)
#include "test_xtream_client.moc"
