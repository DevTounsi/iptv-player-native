#include "player/MpvController.h"
#include "player/MpvVideoWidget.h"

#include <QApplication>
#include <QMainWindow>
#include <QStringList>
#include <QTimer>

#include <clocale>
#include <iostream>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    std::setlocale(LC_NUMERIC, "C");

    const QStringList args = QCoreApplication::arguments();
    const bool smokeTest = args.contains(QStringLiteral("--smoke-test"));

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("IPTV MPV Test"));
    window.resize(960, 540);

    MpvController controller;
    MpvOptions opts;
    opts.headlessNullOutput = smokeTest;

    QString initError;
    if (!controller.initialize(opts, &initError)) {
        std::cerr << "MPV_INIT_ERROR: " << initError.toStdString() << "\n";
        return 1;
    }

    auto* videoWidget = new MpvVideoWidget(&window);
    window.setCentralWidget(videoWidget);
    videoWidget->attachController(&controller);

    if (smokeTest) {
        QTimer::singleShot(0, &app, [&]() {
            videoWidget->detachController();
            controller.shutdown();
            std::cout << "MPV_WIDGET_SMOKE_OK\n";
            app.quit();
        });
    } else {
        window.show();
        for (int i = 1; i < args.size(); ++i) {
            if (!args.at(i).startsWith(QLatin1Char('-'))) {
                controller.playUrl(args.at(i));
                break;
            }
        }
    }

    const int exitCode = app.exec();
    videoWidget->detachController();
    controller.shutdown();
    return exitCode;
}
