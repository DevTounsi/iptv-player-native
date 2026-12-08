#include <QtTest>

#include <mpv/client.h>
#include <sqlite3.h>

class TestSmoke : public QObject {
    Q_OBJECT

private slots:
    void testDependenciesLinked() {
        QVERIFY(mpv_client_api_version() > 0);
        QVERIFY(sqlite3_libversion_number() > 0);
    }
};

QTEST_MAIN(TestSmoke)
#include "test_smoke.moc"
