#include <QApplication>
#include <QCoreApplication>
#include <QIcon>
#include <QPixmap>
#include <QStringList>
#include <QTimer>

#include "main_window.h"

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("v8designer"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    application.setWindowIcon(QIcon(QStringLiteral(":/icons/v8toolkit_256.png")));

    MainWindow window;
    window.show();

    const QStringList arguments = QCoreApplication::arguments();
    const int screenshotIndex = arguments.indexOf(QStringLiteral("--screenshot"));
    if (screenshotIndex >= 0 && screenshotIndex + 1 < arguments.size()) {
        const QString path = arguments.at(screenshotIndex + 1);
        QTimer::singleShot(600, &application, [&window, path] {
            window.grab().save(path);
            QCoreApplication::quit();
        });
    } else if (arguments.contains(QStringLiteral("--smoke-test"))) {
        QTimer::singleShot(150, &application, &QCoreApplication::quit);
    }

    return application.exec();
}
