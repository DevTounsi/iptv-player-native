#include "ui/LogoCache.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QImage>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

class TestLogoCache : public QObject {
    Q_OBJECT

private slots:
    void testDownloadAndCacheLogo() {
        QImage img(16, 16, QImage::Format_ARGB32);
        img.fill(Qt::red);
        QByteArray pngBytes;
        {
            QBuffer buf(&pngBytes);
            QVERIFY(buf.open(QIODevice::WriteOnly));
            QVERIFY(img.save(&buf, "PNG"));
        }

        QTcpServer server;
        QVERIFY(server.listen(QHostAddress::LocalHost, 0));

        int requestCount = 0;
        connect(&server, &QTcpServer::newConnection, &server, [&]() {
            QTcpSocket* client = server.nextPendingConnection();
            ++requestCount;
            connect(client, &QTcpSocket::readyRead, client, [client, pngBytes]() {
                client->readAll();
                const QByteArray response =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: image/png\r\n"
                    "Content-Length: " + QByteArray::number(pngBytes.size()) + "\r\n"
                    "Connection: close\r\n\r\n" + pngBytes;
                client->write(response);
                client->flush();
                client->disconnectFromHost();
            });
            connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
        });

        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        LogoCache cache(tempDir.path(), 1024 * 1024, 32);
        QSignalSpy readySpy(&cache, &LogoCache::logoReady);

        const QString logoUrl =
            QStringLiteral("http://127.0.0.1:%1/logo.png").arg(server.serverPort());

        QVERIFY(cache.logoForUrl(logoUrl).isNull());
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1, 5000);
        QCOMPARE(readySpy.takeFirst().at(0).toString(), logoUrl);
        QCOMPARE(requestCount, 1);

        const QPixmap cachedPix = cache.logoForUrl(logoUrl);
        QVERIFY(!cachedPix.isNull());
        QCOMPARE(requestCount, 1);

        const auto files = QDir(tempDir.path()).entryList(QStringList{QStringLiteral("*.png")}, QDir::Files);
        QCOMPARE(files.size(), 1);
    }

    void testDiskCacheEvictionRespectsLimit() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        LogoCache cache(tempDir.path(), 1024, 32);
        const QDateTime baseTime = QDateTime::currentDateTimeUtc().addSecs(-600);

        for (int i = 0; i < 4; ++i) {
            QFile f(tempDir.filePath(QStringLiteral("logo_%1.png").arg(i)));
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(QByteArray(500, 'x'));
            f.flush();
            f.setFileTime(baseTime.addSecs(i * 60), QFileDevice::FileModificationTime);
            f.close();
        }

        QCOMPARE(cache.currentDiskUsageBytes(), qint64(2000));
        cache.enforceDiskLimit();
        QVERIFY(cache.currentDiskUsageBytes() <= 1024);
        QCOMPARE(cache.currentDiskUsageBytes(), qint64(1000));
    }
};

QTEST_MAIN(TestLogoCache)
#include "test_logo_cache.moc"
