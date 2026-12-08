#include "ui/MainWindow.h"

#include <QApplication>
#include <QStringList>
#include <QTimer>

#include <clocale>
#include <iostream>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C");

    QCoreApplication::setOrganizationName(QStringLiteral("player_iptv"));
    QCoreApplication::setApplicationName(QStringLiteral("player_iptv"));

    const QStringList args = QCoreApplication::arguments();
    const bool smokeTest = args.contains(QStringLiteral("--smoke-test"));

    MainWindow window(smokeTest);
    if (smokeTest) {
        QTimer::singleShot(0, &app, [&]() {
            std::cout << "SMOKE_OK\n";
            app.quit();
        });
    } else {
        window.show();
    }

    return app.exec();
}
