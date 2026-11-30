#include <string>

#include <QApplication>
#include <QCoreApplication>
#include <QIcon>
#include <QImageWriter>
#include <QPixmap>
#include <QStringList>
#include <QTimer>

#include "main_window.h"
#include "v8/base/version.h"

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("v8designer"));
    // Единственный источник версии — CMake project(VERSION): CLI и
    // конфигуратор печатают одно и то же число.
    QCoreApplication::setApplicationVersion(
        QString::fromStdString(std::string(v8::base::kVersion)));
    application.setWindowIcon(QIcon(QStringLiteral(":/icons/v8toolkit_256.png")));

    MainWindow window;
    window.show();

    const QStringList arguments = QCoreApplication::arguments();

    // First non-option argument is the file to open, so the designer can be
    // started as `v8designer base.1CD` from a shell or a file manager.
    QString startupFile;
    for (int i = 1; i < arguments.size(); ++i) {
        const QString& argument = arguments.at(i);
        if (argument == QStringLiteral("--screenshot") || argument == QStringLiteral("--select")) {
            ++i;
            continue;
        }
        if (argument == QStringLiteral("--smoke-test")) {
            continue;
        }
        if (!argument.startsWith(QLatin1Char('-'))) {
            startupFile = argument;
            break;
        }
    }
    if (!startupFile.isEmpty()) {
        window.openFile(startupFile);
    }

    // `--select <текст>` highlights a metadata object and shows its palette, so
    // `--screenshot` can capture a known object instead of the empty tree.
    const int selectIndex = arguments.indexOf(QStringLiteral("--select"));
    if (selectIndex >= 0 && selectIndex + 1 < arguments.size()) {
        window.selectTreeNode(arguments.at(selectIndex + 1));
    }

    const int screenshotIndex = arguments.indexOf(QStringLiteral("--screenshot"));
    if (screenshotIndex >= 0 && screenshotIndex + 1 < arguments.size()) {
        const QString path = arguments.at(screenshotIndex + 1);
        QTimer::singleShot(600, &application, [&window, path] {
            const QPixmap pixmap = window.grab();
            QString failure;
            if (pixmap.isNull()) {
                failure = QStringLiteral("окно не отрисовано");
            } else {
                QImageWriter writer(path);
                if (!writer.write(pixmap.toImage())) {
                    failure = writer.errorString();
                }
            }
            if (!failure.isEmpty()) {
                // Молчаливая неудача хуже ошибки: снимок нужен для
                // документации, и понять, что он не записался, иначе нечем.
                qWarning("v8designer: снимок окна не записан в %s: %s",
                         qUtf8Printable(path), qUtf8Printable(failure));
            }
            QCoreApplication::quit();
        });
    } else if (arguments.contains(QStringLiteral("--smoke-test"))) {
        QTimer::singleShot(150, &application, &QCoreApplication::quit);
    }

    return application.exec();
}
