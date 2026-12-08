#include "player/MpvController.h"

#include <QHostAddress>
#include <QProcess>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <QFile>
#include <unistd.h>
#endif

namespace {

qint64 currentProcessRssBytes() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return static_cast<qint64>(pmc.WorkingSetSize);
    }
    return -1;
#else
    QFile f(QStringLiteral("/proc/self/statm"));
    if (f.open(QIODevice::ReadOnly)) {
        const QList<QByteArray> parts = f.readAll().trimmed().split(' ');
        if (parts.size() >= 2) {
            const qint64 pages = parts.at(1).toLongLong();
            return pages * sysconf(_SC_PAGESIZE);
        }
    }
    return -1;
#endif
}

} // namespace

class TestMpvController : public QObject {
    Q_OBJECT

private:
    static bool generateSampleTs(const QString& outputPath, int freqHz) {
        const QStringList args = {
            QStringLiteral("-y"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("testsrc=duration=2:size=160x120:rate=15"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("sine=frequency=%1:duration=2").arg(freqHz),
            QStringLiteral("-c:v"), QStringLiteral("libx264"),
            QStringLiteral("-preset"), QStringLiteral("ultrafast"),
            QStringLiteral("-pix_fmt"), QStringLiteral("yuv420p"),
            QStringLiteral("-c:a"), QStringLiteral("aac"),
            QStringLiteral("-f"), QStringLiteral("mpegts"),
            outputPath,
        };
        return QProcess::execute(QStringLiteral("ffmpeg"), args) == 0;
    }

private slots:
    void testInitializeAndShutdown() {
        MpvController ctrl;
        MpvOptions opts;
        opts.headlessNullOutput = true;

        QString err;
        QVERIFY2(ctrl.initialize(opts, &err), qPrintable(err));
        QVERIFY(err.isEmpty());
        QVERIFY(ctrl.isInitialized());
        QVERIFY(ctrl.handle() != nullptr);
        QCOMPARE(ctrl.state(), PlaybackState::Stopped);

        ctrl.shutdown();
        QVERIFY(!ctrl.isInitialized());
        QVERIFY(ctrl.handle() == nullptr);
        QCOMPARE(ctrl.state(), PlaybackState::Stopped);
    }

    void testVolumeMuteAndClamping() {
        MpvController ctrl;
        MpvOptions opts;
        opts.headlessNullOutput = true;

        QString err;
        QVERIFY2(ctrl.initialize(opts, &err), qPrintable(err));

        QSignalSpy volSpy(&ctrl, &MpvController::volumeChanged);
        ctrl.setVolume(-10);
        QCOMPARE(ctrl.volume(), 0);
        ctrl.setVolume(150);
        QCOMPARE(ctrl.volume(), 100);
        ctrl.setVolume(42);
        QCOMPARE(ctrl.volume(), 42);
        QVERIFY(volSpy.count() >= 3);

        QSignalSpy muteSpy(&ctrl, &MpvController::mutedChanged);
        ctrl.setMuted(true);
        QCOMPARE(ctrl.isMuted(), true);
        ctrl.setMuted(false);
        QCOMPARE(ctrl.isMuted(), false);
        QCOMPARE(muteSpy.count(), 2);
    }

    void testPlayRealMpegTsAndZap() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString ts1 = tempDir.filePath(QStringLiteral("stream1.ts"));
        const QString ts2 = tempDir.filePath(QStringLiteral("stream2.ts"));
        QVERIFY2(generateSampleTs(ts1, 440), "Failed to generate stream1.ts with ffmpeg");
        QVERIFY2(generateSampleTs(ts2, 880), "Failed to generate stream2.ts with ffmpeg");

        MpvController ctrl;
        MpvOptions opts;
        opts.headlessNullOutput = true;
        opts.maxReconnectAttempts = 0;

        QString err;
        QVERIFY2(ctrl.initialize(opts, &err), qPrintable(err));

        QSignalSpy errorSpy(&ctrl, &MpvController::errorOccurred);
        ctrl.playUrl(ts1);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.state(), PlaybackState::Playing, 5000);

        auto hasAudioTrack = [&]() {
            const auto list = ctrl.tracks();
            return std::any_of(list.begin(), list.end(), [](const TrackInfo& t) {
                return t.type == QLatin1String("audio");
            });
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasAudioTrack(), 3000);

        ctrl.setPaused(true);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.state(), PlaybackState::Paused, 3000);

        ctrl.setPaused(false);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.state(), PlaybackState::Playing, 3000);

        // Zap directly to the second .ts stream
        ctrl.playUrl(ts2);
        QCOMPARE(ctrl.currentUrl(), ts2);
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.state(), PlaybackState::Playing, 5000);

        ctrl.stop();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.state(), PlaybackState::Stopped, 3000);
        QCOMPARE(errorSpy.count(), 0);
    }

    void testAutoReconnectAndCredentialRedaction() {
        QTcpServer probe;
        QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
        const quint16 closedPort = probe.serverPort();
        probe.close();

        MpvController ctrl;
        MpvOptions opts;
        opts.headlessNullOutput = true;
        opts.maxReconnectAttempts = 2;
        opts.reconnectDelayMs = 100;

        QString err;
        QVERIFY2(ctrl.initialize(opts, &err), qPrintable(err));

        QSignalSpy reconnectSpy(&ctrl, &MpvController::reconnecting);
        QSignalSpy errorSpy(&ctrl, &MpvController::errorOccurred);

        const QString urlWithSecrets = QStringLiteral(
            "http://127.0.0.1:%1/live/test.ts?username=secretuser&password=secretpass")
                                           .arg(closedPort);
        ctrl.playUrl(urlWithSecrets);

        QTRY_VERIFY_WITH_TIMEOUT(errorSpy.count() == 1, 10000);
        QCOMPARE(reconnectSpy.count(), 2);
        QCOMPARE(reconnectSpy.at(0).at(0).toInt(), 1);
        QCOMPARE(reconnectSpy.at(0).at(1).toInt(), 2);
        QCOMPARE(reconnectSpy.at(1).at(0).toInt(), 2);
        QCOMPARE(reconnectSpy.at(1).at(1).toInt(), 2);
        QCOMPARE(ctrl.state(), PlaybackState::Error);

        const QString errorMessage = errorSpy.takeFirst().at(0).toString();
        QVERIFY(!errorMessage.contains(QStringLiteral("secretuser")));
        QVERIFY(!errorMessage.contains(QStringLiteral("secretpass")));
        QVERIFY(errorMessage.contains(QStringLiteral("***")));
    }

    void testZapStability12Switches() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString ts1 = tempDir.filePath(QStringLiteral("zap1.ts"));
        const QString ts2 = tempDir.filePath(QStringLiteral("zap2.ts"));
        QVERIFY2(generateSampleTs(ts1, 440), "Failed to generate zap1.ts with ffmpeg");
        QVERIFY2(generateSampleTs(ts2, 660), "Failed to generate zap2.ts with ffmpeg");

        MpvController ctrl;
        MpvOptions opts;
        opts.headlessNullOutput = true;
        opts.maxReconnectAttempts = 0;

        QString err;
        QVERIFY2(ctrl.initialize(opts, &err), qPrintable(err));

        QSignalSpy errorSpy(&ctrl, &MpvController::errorOccurred);
        const qint64 rssBefore = currentProcessRssBytes();

        for (int i = 0; i < 12; ++i) {
            const QString& target = (i % 2 == 0) ? ts1 : ts2;
            ctrl.playUrl(target);
            QTRY_COMPARE_WITH_TIMEOUT(ctrl.state(), PlaybackState::Playing, 5000);
        }

        ctrl.stop();
        QTRY_COMPARE_WITH_TIMEOUT(ctrl.state(), PlaybackState::Stopped, 3000);
        QCOMPARE(errorSpy.count(), 0);

        const qint64 rssAfter = currentProcessRssBytes();
        qInfo() << "RSS before 12 zaps:" << (rssBefore / (1024.0 * 1024.0)) << "MiB,"
                << "after 12 zaps:" << (rssAfter / (1024.0 * 1024.0)) << "MiB";
        QVERIFY(rssBefore > 0);
        QVERIFY(rssAfter > 0);
    }
};

QTEST_MAIN(TestMpvController)
#include "test_mpv_controller.moc"
