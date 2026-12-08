#include "core/PlaylistDownloader.h"

#include <QFile>
#include <QHostAddress>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

class TestPlaylistDownloader : public QObject {
    Q_OBJECT

private slots:
    void testDownloadSuccessStreamsToFile() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        const QByteArray part1 =
            "#EXTM3U\n#EXTINF:-1 group-title=\"FR\",Channel 1\nhttp://example.invalid/1.ts\n";
        const QByteArray part2 =
            "#EXTINF:-1 group-title=\"FR\",Channel 2\nhttp://example.invalid/2.ts\n";
        const QByteArray fullBody = part1 + part2;

        QByteArray capturedRequest;
        connect(&server, &QTcpServer::newConnection, &server, [&]() {
            QTcpSocket* client = server.nextPendingConnection();
            connect(client, &QTcpSocket::readyRead, client, [client, &capturedRequest, part1, part2, fullBody]() {
                capturedRequest.append(client->readAll());
                const QByteArray headers =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: audio/x-mpegurl\r\n"
                    "Content-Length: " + QByteArray::number(fullBody.size()) + "\r\n"
                    "Connection: close\r\n\r\n";
                client->write(headers);
                client->write(part1);
                client->flush();

                QTimer::singleShot(25, client, [client, part2]() {
                    client->write(part2);
                    client->flush();
                    client->disconnectFromHost();
                });
            });
            connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
        });

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString destPath = tempDir.filePath(QStringLiteral("sub/playlist.m3u"));

        PlaylistDownloader downloader;
        QSignalSpy progressSpy(&downloader, &PlaylistDownloader::progress);
        QSignalSpy finishedSpy(&downloader, &PlaylistDownloader::finished);
        QSignalSpy failedSpy(&downloader, &PlaylistDownloader::failed);

        const QUrl url(QStringLiteral("http://127.0.0.1:%1/playlist.m3u").arg(server.serverPort()));
        downloader.downloadToFile(url, destPath, 5000);

        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == 1 || failedSpy.count() > 0, 5000);
        QCOMPARE(failedSpy.count(), 0);
        QCOMPARE(finishedSpy.count(), 1);
        QVERIFY(progressSpy.count() >= 1);
        QVERIFY(!downloader.isRunning());
        QCOMPARE(finishedSpy.takeFirst().at(0).toString(), destPath);
        QVERIFY(capturedRequest.contains("User-Agent: VLC/3.0.20 LibVLC/3.0.20"));

        QFile file(destPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), fullBody);
    }

    void testDownloadHttp404FailsAndRedactsCredentials() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        connect(&server, &QTcpServer::newConnection, &server, [&]() {
            QTcpSocket* client = server.nextPendingConnection();
            connect(client, &QTcpSocket::readyRead, client, [client]() {
                client->readAll();
                const QByteArray response =
                    "HTTP/1.1 404 Not Found\r\n"
                    "Content-Length: 9\r\n"
                    "Connection: close\r\n\r\n"
                    "Not Found";
                client->write(response);
                client->flush();
                client->disconnectFromHost();
            });
            connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
        });

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString destPath = tempDir.filePath(QStringLiteral("missing.m3u"));

        PlaylistDownloader downloader;
        QSignalSpy finishedSpy(&downloader, &PlaylistDownloader::finished);
        QSignalSpy failedSpy(&downloader, &PlaylistDownloader::failed);

        const QUrl url(QStringLiteral(
            "http://127.0.0.1:%1/get.php?username=secretuser&password=secretpass&type=m3u_plus")
                           .arg(server.serverPort()));
        downloader.downloadToFile(url, destPath, 5000);

        QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() == 1 || finishedSpy.count() > 0, 5000);
        QCOMPARE(finishedSpy.count(), 0);
        QCOMPARE(failedSpy.count(), 1);
        QVERIFY(!downloader.isRunning());
        QVERIFY(!QFile::exists(destPath));

        const QString errMsg = failedSpy.takeFirst().at(0).toString();
        QVERIFY(!errMsg.contains(QStringLiteral("secretuser")));
        QVERIFY(!errMsg.contains(QStringLiteral("secretpass")));
        QVERIFY(errMsg.contains(QStringLiteral("***")));
    }

    void testDownloadTimeoutFailsCleanly() {
        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        QTcpSocket* heldSocket = nullptr;
        connect(&server, &QTcpServer::newConnection, &server, [&]() {
            heldSocket = server.nextPendingConnection();
            // Intentionally never respond so the download times out.
        });

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());
        const QString destPath = tempDir.filePath(QStringLiteral("timeout.m3u"));

        PlaylistDownloader downloader;
        QSignalSpy finishedSpy(&downloader, &PlaylistDownloader::finished);
        QSignalSpy failedSpy(&downloader, &PlaylistDownloader::failed);

        const QUrl url(QStringLiteral("http://127.0.0.1:%1/slow.m3u").arg(server.serverPort()));
        downloader.downloadToFile(url, destPath, 200);

        QTRY_VERIFY_WITH_TIMEOUT(failedSpy.count() == 1 || finishedSpy.count() > 0, 3000);
        QCOMPARE(finishedSpy.count(), 0);
        QCOMPARE(failedSpy.count(), 1);
        QVERIFY(!downloader.isRunning());
        QVERIFY(!QFile::exists(destPath));

        if (heldSocket) {
            heldSocket->close();
            heldSocket->deleteLater();
        }
    }
};

QTEST_MAIN(TestPlaylistDownloader)
#include "test_playlist_downloader.moc"
