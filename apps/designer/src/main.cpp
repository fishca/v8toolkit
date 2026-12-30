#include <cstdio>
#include <string>
#include <string_view>

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#endif

#include <QApplication>
#include <QAction>
#include <QByteArray>
#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QIcon>
#include <QImageWriter>
#include <QLabel>
#include <QLibraryInfo>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QScrollArea>
#include <QStatusBar>
#include <QStringList>
#include <QTabWidget>
#include <QTableWidget>
#include <QTimer>
#include <QTranslator>
#include <QTreeWidget>
#include <QTreeWidgetItem>

#include "catalog_attribute_dialog.h"
#include "form_decoration_dialog.h"
#include "form_field_dialog.h"
#include "form_pages_dialog.h"
#include "formdesign/form_designer.h"
#include "formdesign/form_inspector.h"
#include "formui/form_style.h"
#include "formui/form_theme.h"
#include "formui/gallery.h"
#include "main_window.h"
#include "mxledit/mxl_editor.h"
#include "object_dialog.h"
#include "object_inspector.h"
#include "open_file_texts.h"
#include "shell/build_info.h"
#include "shell/theme.h"
#include "template_dialog.h"
#include "v8/base/version.h"

namespace {

/// Печатает подпись сборки в stdout.  У оконного приложения Windows своей
/// консоли нет, но вывод может быть перенаправлен в файл или канал: тогда
/// пишем туда.  Если stdout недействителен, подключаемся к консоли оболочки —
/// иначе `v8designer --version` из cmd промолчит.  При запуске из проводника
/// консоли нет вовсе, и подпись остаётся в строке состояния и в «О программе».
void printBuildInfo(const QByteArray& line) {
#ifdef _WIN32
    if (_get_osfhandle(1) == -1 && ::AttachConsole(ATTACH_PARENT_PROCESS) != 0) {
        FILE* console = nullptr;
        if (freopen_s(&console, "CONOUT$", "w", stdout) != 0 || console == nullptr) {
            return;
        }
    }
#endif
    std::fwrite(line.constData(), 1, static_cast<std::size_t>(line.size()), stdout);
    std::fflush(stdout);
}

} // namespace

int main(int argc, char** argv) {
    // `--version` отвечает до создания QApplication: GUI-приложению не нужен
    // ни экран, ни тема, чтобы назвать свою сборку (ADR-0128).
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--version") {
            printBuildInfo((v8::shell::buildInfoLine() + QLatin1Char('\n')).toUtf8());
            return 0;
        }
    }

    QApplication application(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("v8designer"));
    // Стандартные кнопки и подписи Qt («Отмена», «Да», «Нет», «Открыть»)
    // должны быть русскими, как и весь интерфейс: без перевода Qt оставляет
    // английские строки в диалогах ввода имени, открытия файла и вопросов.
    // Qt 6 зовёт файл qtbase_ru.qm, но в развёрнутых сборках встречается и
    // старое имя qt_ru.qm — пробуем оба, чтобы кнопки диалогов не оставались
    // английскими.
    QTranslator qtBaseTranslator;
    bool translated = false;
    const QString translationsPath = QLibraryInfo::path(QLibraryInfo::TranslationsPath);
    for (const QString& location :
         {translationsPath, QCoreApplication::applicationDirPath() + QStringLiteral("/translations")}) {
        for (const QString& name : {QStringLiteral("qtbase_ru"), QStringLiteral("qt_ru")}) {
            if (qtBaseTranslator.load(name, location)) {
                translated = true;
                break;
            }
        }
        if (translated) {
            break;
        }
    }
    if (translated) {
        application.installTranslator(&qtBaseTranslator);
    } else {
        qWarning("v8designer: русский перевод Qt не найден (%s)", qUtf8Printable(translationsPath));
    }
    // Единственный источник версии — CMake project(VERSION): CLI и
    // конфигуратор печатают одно и то же число.
    QCoreApplication::setApplicationVersion(
        QString::fromStdString(std::string(v8::base::kVersion)));
    application.setWindowIcon(QIcon(QStringLiteral(":/icons/v8toolkit_256.png")));

    const QStringList arguments = QCoreApplication::arguments();

    // Гамма и светлая/тёмная половина — сохранённые пользователем; параметры
    // --theme и --appearance переопределяют их для одного запуска (снимки
    // документации и smoke-прогоны).
    v8::formui::setTheme(v8::formui::savedThemeId());
    const int themeIndex = arguments.indexOf(QStringLiteral("--theme"));
    if (themeIndex >= 0 && themeIndex + 1 < arguments.size()) {
        const QString theme = arguments.at(themeIndex + 1);
        if (!v8::formui::setTheme(theme)) {
            qWarning("v8designer: неизвестная гамма формы: %s", qUtf8Printable(theme));
        }
    }

    v8::formui::setAppearance(v8::formui::savedAppearance());
    const int appearanceIndex = arguments.indexOf(QStringLiteral("--appearance"));
    if (appearanceIndex >= 0 && appearanceIndex + 1 < arguments.size()) {
        const QString mode = arguments.at(appearanceIndex + 1);
        if (mode == QStringLiteral("dark")) {
            v8::formui::setAppearance(v8::formui::Appearance::Dark);
        } else if (mode == QStringLiteral("light")) {
            v8::formui::setAppearance(v8::formui::Appearance::Light);
        } else {
            qWarning("v8designer: неизвестное оформление: %s", qUtf8Printable(mode));
        }
    } else if (arguments.contains(QStringLiteral("--dark"))) {
        v8::formui::setAppearance(v8::formui::Appearance::Dark);
    }

    // Единственный стиль интерфейса — Qlementine (ADR-0124): он рисует и
    // стандартные контролы, и оболочку.  Тема собирается после выбора
    // светлой/тёмной половины: цвета, акцент и метрики — из Qlementine.
    v8::shell::setTreeRowHeight(v8::shell::savedTreeRowHeight(), false);
    const int styleIndex = arguments.indexOf(QStringLiteral("--ui-style"));
    if (styleIndex >= 0 && styleIndex + 1 < arguments.size() &&
        arguments.at(styleIndex + 1).compare(QStringLiteral("qlementine"),
                                             Qt::CaseInsensitive) != 0) {
        // Ключ оставлен ради прежних скриптов снимков: других стилей нет.
        qWarning("v8designer: стили Qt больше не переключаются, интерфейс собран на Qlementine");
    }
    v8::shell::apply();
    // Шрифт управляемой формы — системный Segoe UI: под offscreen-платформой
    // (снимки превью, таблица раскладки, тесты) Qt не видит каталог шрифтов
    // Windows и подставляет Inter из Qlementine (ADR-0162).
    v8::formui::style::ensureFormFonts();
    // Диагностика для smoke-прогонов: какой стиль реально создан.  Без этого
    // проверить сборку можно только глазами по скриншоту.
    if (arguments.contains(QStringLiteral("--print-style"))) {
        const QString styleName = v8::shell::currentInterfaceStyle();
        // У GUI-приложения Windows нет наследуемого stdout при запуске из
        // проводника; файл рядом с текущим каталогом читают smoke-прогоны.
        QFile styleFile(QStringLiteral("v8designer-style.txt"));
        if (styleFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            styleFile.write(styleName.toUtf8());
            styleFile.write("\n");
        }
        return 0;
    }

    // Снимки документации и smoke-прогоны должны видеть стартовую раскладку
    // доков и размер окна, а не то, что пользователь оставил на этой машине:
    // иначе один и тот же снимок получается разным на разных машинах.
    const bool automatedRun =
        arguments.contains(QStringLiteral("--screenshot")) ||
        arguments.contains(QStringLiteral("--form-preview-screenshot")) ||
        arguments.contains(QStringLiteral("--mxl-preview-screenshot")) ||
        arguments.contains(QStringLiteral("--mxl-print-preview-screenshot")) ||
        arguments.contains(QStringLiteral("--gallery-screenshot")) ||
        arguments.contains(QStringLiteral("--dialog-screenshot")) ||
        arguments.contains(QStringLiteral("--menu-screenshot")) ||
        arguments.contains(QStringLiteral("--smoke-test")) ||
        arguments.contains(QStringLiteral("--designer-smoke"));
    if (automatedRun) {
        qputenv("V8DESIGNER_NO_UI_RESTORE", "1");
    }

    MainWindow window;
    window.show();
    // Тёмная шапка ставится после показа: до создания нативного окна DWM
    // атрибут применить некуда.
    v8::shell::applyWindowFrame(&window);
    // `--window-size <ширина>x<высота>` фиксирует окно для снимков рабочего
    // места на экране конкретного размера, не меняя сохранённую раскладку.
    const int windowSizeIndex = arguments.indexOf(QStringLiteral("--window-size"));
    if (windowSizeIndex >= 0 && windowSizeIndex + 1 < arguments.size()) {
        const QStringList size =
            arguments.at(windowSizeIndex + 1).split(QLatin1Char('x'), Qt::SkipEmptyParts);
        bool widthOk = false;
        bool heightOk = false;
        if (size.size() == 2) {
            const int width = size.at(0).toInt(&widthOk);
            const int height = size.at(1).toInt(&heightOk);
            if (widthOk && heightOk && width > 0 && height > 0) {
                window.resize(width, height);
            }
        }
    }

    // Смоук-переключатель темы: включает тот же пункт меню, что и пользователь,
    // поэтому проверяет полный путь «пункт → перекраска → пересборка» (ADR-0169).
    if (arguments.contains(QStringLiteral("--toggle-appearance"))) {
        QTimer::singleShot(250, &window, [&window] {
            if (auto* action = window.findChild<QAction*>(QStringLiteral("darkAppearanceAction"))) {
                action->trigger();
            }
        });
    }

    // Первый аргумент, не являющийся опцией, — это файл, который нужно открыть; 
    // таким образом, дизайнер можно запустить из командной оболочки или файлового менеджера 
    // командой `v8designer base.1CD`.    
    QString startupFile;
    for (int i = 1; i < arguments.size(); ++i) {
        const QString& argument = arguments.at(i);
        if (argument == QStringLiteral("--screenshot") || argument == QStringLiteral("--select") ||
            argument == QStringLiteral("--theme") || argument == QStringLiteral("--appearance") ||
            argument == QStringLiteral("--ui-style") ||
            argument == QStringLiteral("--gallery-screenshot") ||
            // Снимок поверхности формы и таблица её геометрии — тоже с путём:
            // без этого путь попадал в «файл для открытия» и просмотрщик
            // пытался открыть PNG или TSV как элемент конфигурации.
            argument == QStringLiteral("--form-preview-screenshot") ||
            argument == QStringLiteral("--form-preview-dump") ||
            // Модель формы: таблица разбора — тоже со значением.
            argument == QStringLiteral("--form-model-dump") ||
            // Меню командной панели: подпись кнопки, снимок и таблица строк
            // меню — тоже со значениями (ADR-0212).
            argument == QStringLiteral("--form-preview-menu") ||
            argument == QStringLiteral("--form-preview-menu-shot") ||
            argument == QStringLiteral("--form-preview-menu-dump") ||
            // Макет MXL: путь снимка и таблицы раскладки — тоже со значением.
            argument == QStringLiteral("--open-mxl") ||
            argument == QStringLiteral("--mxl-cell") ||
            argument == QStringLiteral("--mxl-save") ||
            argument == QStringLiteral("--mxl-preview-screenshot") ||
            argument == QStringLiteral("--mxl-dump") ||
            argument == QStringLiteral("--mxl-print-preview-screenshot") ||
            argument == QStringLiteral("--designer-select") ||
            argument == QStringLiteral("--designer-filter") ||
            argument == QStringLiteral("--inspector-tab") ||
            argument == QStringLiteral("--form-event") ||
            argument == QStringLiteral("--form-header") ||
            argument == QStringLiteral("--form-filter") ||
            argument == QStringLiteral("--form-preview-width") ||
            argument == QStringLiteral("--window-size")) {
            ++i;
            continue;
        }
        if (argument == QStringLiteral("--menu-screenshot")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--dialog-screenshot")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--open-form") ||
            argument == QStringLiteral("--open-template")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--mxl-set")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--add-catalog")) {
            ++i;
            continue;
        }
        if (argument == QStringLiteral("--rename-catalog")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--set-module")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--open-module")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--set-root-module")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--add-session-param")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--add-object-kind")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--add-inforegister")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--add-accumregister")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--add-accountingregister")) {
            i += 5;
            continue;
        }
        if (argument == QStringLiteral("--open-form-xml")) {
            ++i;
            continue;
        }
        if (argument == QStringLiteral("--open-template-xml")) {
            ++i;
            continue;
        }
        if (argument == QStringLiteral("--form-save")) {
            continue;
        }
        if (argument == QStringLiteral("--form-page") ||
            argument == QStringLiteral("--form-item") ||
            argument == QStringLiteral("--form-title")) {
            ++i;
            continue;
        }
        if (argument == QStringLiteral("--add-attribute")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--add-document-attribute")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--add-document-tabular")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--add-document-form")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--add-form-field")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--form-add-button")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--form-add-group")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--form-remove-item")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--form-add-pages")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--form-add-page")) {
            i += 4;
            continue;
        }
        if (argument == QStringLiteral("--form-move-field-group")) {
            i += 4;
            continue;
        }
        if (argument == QStringLiteral("--form-move-field-out")) {
            i += 3;
            // Имя группы (страницы) необязательно: пропускаем его, только если
            // это не следующий параметр (ADR-0182).
            if (i + 1 < arguments.size() &&
                !arguments.at(i + 1).startsWith(QStringLiteral("--"))) {
                ++i;
            }
            continue;
        }
        if (argument == QStringLiteral("--form-move-field-in-group")) {
            i += 5;
            continue;
        }
        if (argument == QStringLiteral("--form-move-item")) {
            i += 4;
            continue;
        }
        if (argument == QStringLiteral("--form-tab")) {
            ++i;
            continue;
        }
        if (argument == QStringLiteral("--form-command-rename") ||
            argument == QStringLiteral("--form-command-action")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--form-command-remove") ||
            argument == QStringLiteral("--form-attribute-remove")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--add-journal-column")) {
            i += 3;
            continue;
        }
        if (argument == QStringLiteral("--add-tabsection")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--remove-tabsection")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--add-ts-attribute")) {
            i += 4;
            continue;
        }
        if (argument == QStringLiteral("--smoke-test")) {
            continue;
        }
        if (argument == QStringLiteral("--new-external")) {
            i += 2;
            continue;
        }
        if (argument == QStringLiteral("--add-module")) {
            i += 1;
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

    // `--set-module <объект> <object|manager> <файл>` пишет модуль тем же
    // путём, что и Ctrl+S на вкладке модуля (ADR-0040).
    const int setModuleIndex = arguments.indexOf(QStringLiteral("--set-module"));
    bool catalogFailed = false;
    // `--new-external <файл.epf|.erf> <имя>` создаёт файл тем же путём, что и
    // пункты «Файл → Создать внешнюю обработку…» / «…внешний отчёт…», но без
    // диалогов.  Вид определяется расширением, как у `v8tool ext new`.
    const int newExternalIndex = arguments.indexOf(QStringLiteral("--new-external"));
    if (newExternalIndex >= 0 && newExternalIndex + 2 < arguments.size()) {
        const QString path = arguments.at(newExternalIndex + 1);
        if (!window.createExternalObjectFile(
                path, path.endsWith(QStringLiteral(".erf"), Qt::CaseInsensitive),
                arguments.at(newExternalIndex + 2), QString(), QString(), false)) {
            catalogFailed = true;
        }
    }
    if (setModuleIndex >= 0 && setModuleIndex + 3 < arguments.size()) {
        catalogFailed = !window.saveModuleFile(arguments.at(setModuleIndex + 1),
                                               arguments.at(setModuleIndex + 2),
                                               arguments.at(setModuleIndex + 3));
    }

    const int addSessionParamIndex = arguments.indexOf(QStringLiteral("--add-session-param"));
    if (addSessionParamIndex >= 0 && addSessionParamIndex + 2 < arguments.size()) {
        if (!window.addSessionParameterByName(arguments.at(addSessionParamIndex + 1),
                                              arguments.at(addSessionParamIndex + 2))) {
            catalogFailed = true;
        }
    }

    // `--add-object-kind <вид> <имя>` пишет объект тем же путём, что и пункт
    // меню ветки, и проверяет обновление дерева (ADR-0103).
    const int addObjectKindIndex = arguments.indexOf(QStringLiteral("--add-object-kind"));
    if (addObjectKindIndex >= 0 && addObjectKindIndex + 2 < arguments.size()) {
        if (!window.addObjectKindByName(arguments.at(addObjectKindIndex + 1),
                                        arguments.at(addObjectKindIndex + 2))) {
            catalogFailed = true;
        }
    }

    // `--add-inforegister <имя> <измерение:тип> <ресурс:тип>`: тот же путь,
    // что у диалога создания регистра (ADR-0118).
    const int addInfoRegisterIndex = arguments.indexOf(QStringLiteral("--add-inforegister"));
    if (addInfoRegisterIndex >= 0 && addInfoRegisterIndex + 3 < arguments.size()) {
        if (!window.addInformationRegisterByName(arguments.at(addInfoRegisterIndex + 1),
                                                 arguments.at(addInfoRegisterIndex + 2),
                                                 arguments.at(addInfoRegisterIndex + 3))) {
            catalogFailed = true;
        }
    }

    // `--add-accumregister <имя> <документ> <ресурс:тип>`: тот же путь, что у
    // диалога создания регистра накопления (ADR-0119).
    const int addAccumRegisterIndex =
        arguments.indexOf(QStringLiteral("--add-accumregister"));
    if (addAccumRegisterIndex >= 0 && addAccumRegisterIndex + 3 < arguments.size()) {
        if (!window.addAccumulationRegisterByName(arguments.at(addAccumRegisterIndex + 1),
                                                  arguments.at(addAccumRegisterIndex + 2),
                                                  arguments.at(addAccumRegisterIndex + 3))) {
            catalogFailed = true;
        }
    }

    // `--add-accountingregister <имя> <план> <документ> <измерение:тип>
    // <ресурс:тип>`: тот же путь, что у диалога создания регистра
    // бухгалтерии (ADR-0121).
    const int addAccountingRegisterIndex =
        arguments.indexOf(QStringLiteral("--add-accountingregister"));
    if (addAccountingRegisterIndex >= 0 && addAccountingRegisterIndex + 5 < arguments.size()) {
        if (!window.addAccountingRegisterByName(
                arguments.at(addAccountingRegisterIndex + 1),
                arguments.at(addAccountingRegisterIndex + 2),
                arguments.at(addAccountingRegisterIndex + 3),
                arguments.at(addAccountingRegisterIndex + 4),
                arguments.at(addAccountingRegisterIndex + 5))) {
            catalogFailed = true;
        }
    }

    const int setRootModuleIndex = arguments.indexOf(QStringLiteral("--set-root-module"));
    if (setRootModuleIndex >= 0 && setRootModuleIndex + 2 < arguments.size()) {
        if (!window.setRootModuleFile(arguments.at(setRootModuleIndex + 1),
                                      arguments.at(setRootModuleIndex + 2))) {
            catalogFailed = true;
        }
    }

    // `--add-catalog <имя>` writes a catalog through the same code path as the
    // context menu item, but without dialogs: smoke runs check the real write
    // and the tree refresh, not a separate branch of code (ADR-0032).
    const bool smokeTest = arguments.contains(QStringLiteral("--smoke-test"));
    window.setQuietUpdates(smokeTest);
    const bool applyDb = arguments.contains(QStringLiteral("--apply-db"));
    const int addAttributeIndex = arguments.indexOf(QStringLiteral("--add-attribute"));
    if (addAttributeIndex >= 0 && addAttributeIndex + 3 < arguments.size()) {
        if (!window.addAttributeByName(arguments.at(addAttributeIndex + 1),
                                       arguments.at(addAttributeIndex + 2),
                                       arguments.at(addAttributeIndex + 3))) {
            catalogFailed = true;
        }
    }

    const int addDocumentAttributeIndex =
        arguments.indexOf(QStringLiteral("--add-document-attribute"));
    if (addDocumentAttributeIndex >= 0 && addDocumentAttributeIndex + 3 < arguments.size()) {
        if (!window.addDocumentAttributeByName(
                arguments.at(addDocumentAttributeIndex + 1),
                arguments.at(addDocumentAttributeIndex + 2),
                arguments.at(addDocumentAttributeIndex + 3))) {
            catalogFailed = true;
        }
    }

    // `--add-document-tabular <документ> <ТЧ>`: создание табличной части
    // документа тем же путём, что и пункт меню (ADR-0116).
    const int addDocumentTabularIndex =
        arguments.indexOf(QStringLiteral("--add-document-tabular"));
    if (addDocumentTabularIndex >= 0 && addDocumentTabularIndex + 2 < arguments.size()) {
        if (!window.addDocumentTabularByName(arguments.at(addDocumentTabularIndex + 1),
                                             arguments.at(addDocumentTabularIndex + 2))) {
            catalogFailed = true;
        }
    }

    // `--add-document-form <документ> <имя> <синоним>`: пустая форма документа
    // тем же писателем, что и пункт «Создать форму в базе…» (ADR-0165).
    const int addDocumentFormIndex =
        arguments.indexOf(QStringLiteral("--add-document-form"));
    if (addDocumentFormIndex >= 0 && addDocumentFormIndex + 3 < arguments.size()) {
        if (!window.addDocumentFormByName(arguments.at(addDocumentFormIndex + 1),
                                          arguments.at(addDocumentFormIndex + 2),
                                          arguments.at(addDocumentFormIndex + 3))) {
            catalogFailed = true;
        }
    }

    // `--add-form-field <объект> <форма> <поле> [<реквизит>] [<заголовок>]`:
    // поле ввода в форму справочника или документа тем же путём, что кнопка
    // «Добавить поле…» у формы из базы (ADR-0063, ADR-0165).
    const int addFormFieldIndex = arguments.indexOf(QStringLiteral("--add-form-field"));
    if (addFormFieldIndex >= 0 && addFormFieldIndex + 3 < arguments.size()) {
        const auto optional = [&arguments, addFormFieldIndex](int offset) {
            if (addFormFieldIndex + offset >= arguments.size()) {
                return QString();
            }
            const QString value = arguments.at(addFormFieldIndex + offset);
            // Дальше в командной строке идут флаги: их позиционными
            // аргументами считать нельзя, иначе «--smoke-test» станет группой.
            return value.startsWith(QStringLiteral("--")) ? QString() : value;
        };
        if (!window.addFormFieldByName(arguments.at(addFormFieldIndex + 1),
                                       arguments.at(addFormFieldIndex + 2),
                                       arguments.at(addFormFieldIndex + 3),
                                       optional(4), optional(5), optional(6))) {
            catalogFailed = true;
        }
    }

    // `--form-add-button <объект> <форма> <кнопка> [<заголовок>] [<команда>]
    // [<обработчик>]`: кнопка с командой формы — тем же писателем, что пункт
    // «Добавить кнопку…» у формы из базы (ADR-0177).
    const int formAddButtonIndex = arguments.indexOf(QStringLiteral("--form-add-button"));
    if (formAddButtonIndex >= 0 && formAddButtonIndex + 3 < arguments.size()) {
        const auto optional = [&arguments, formAddButtonIndex](int offset) {
            if (formAddButtonIndex + offset >= arguments.size()) {
                return QString();
            }
            const QString value = arguments.at(formAddButtonIndex + offset);
            return value.startsWith(QStringLiteral("--")) ? QString() : value;
        };
        if (!window.addFormButtonByName(arguments.at(formAddButtonIndex + 1),
                                        arguments.at(formAddButtonIndex + 2),
                                        arguments.at(formAddButtonIndex + 3), optional(4),
                                        optional(5), optional(6), optional(7))) {
            catalogFailed = true;
        }
    }

    // `--form-add-decoration <объект> <форма> <надпись> [<заголовок>]
    // [<контейнер>]`: надпись тем же писателем, что пункт «Добавить надпись…»
    // у формы из базы; контейнер — группа или страница, пусто — верхний
    // уровень (ADR-0179).
    const int formAddDecorationIndex =
        arguments.indexOf(QStringLiteral("--form-add-decoration"));
    if (formAddDecorationIndex >= 0 && formAddDecorationIndex + 3 < arguments.size()) {
        const auto optional = [&arguments, formAddDecorationIndex](int offset) {
            if (formAddDecorationIndex + offset >= arguments.size()) {
                return QString();
            }
            const QString value = arguments.at(formAddDecorationIndex + offset);
            return value.startsWith(QStringLiteral("--")) ? QString() : value;
        };
        if (!window.addFormDecorationByName(
                arguments.at(formAddDecorationIndex + 1),
                arguments.at(formAddDecorationIndex + 2),
                arguments.at(formAddDecorationIndex + 3), optional(4), optional(5))) {
            catalogFailed = true;
        }
    }

    // `--form-add-group <объект> <форма> <группа> [<заголовок>] [<ориентация 0..3>]`:
    // группа тем же писателем, что пункт «Добавить группу…» у формы из базы;
    // ориентация — 0 вертикальная, 1 горизонтальная, 2 всегда горизонтальная,
    // 3 горизонтальная «если помещается», по умолчанию вертикальная (ADR-0184).
    const int formAddGroupIndex = arguments.indexOf(QStringLiteral("--form-add-group"));
    if (formAddGroupIndex >= 0 && formAddGroupIndex + 3 < arguments.size()) {
        const auto optional = [&arguments, formAddGroupIndex](int offset) {
            if (formAddGroupIndex + offset >= arguments.size()) {
                return QString();
            }
            const QString value = arguments.at(formAddGroupIndex + offset);
            return value.startsWith(QStringLiteral("--")) ? QString() : value;
        };
        const QString orientationText = optional(5);
        bool orientationOk = true;
        const int orientation = orientationText.isEmpty() ? 0 : orientationText.toInt(&orientationOk);
        if (!orientationOk || orientation < 0 || orientation > 3) {
            qWarning("v8designer: --form-add-group ждёт ориентацию 0..3, получено: %s",
                     qUtf8Printable(orientationText));
            catalogFailed = true;
        } else if (!window.addFormGroupByName(arguments.at(formAddGroupIndex + 1),
                                             arguments.at(formAddGroupIndex + 2),
                                             arguments.at(formAddGroupIndex + 3),
                                             optional(4), orientation)) {
            catalogFailed = true;
        }
    }

    // `--form-add-pages <объект> <форма> <страницы> [<заголовок>]
    // [<контейнер>]` и `--form-add-page <объект> <форма> <страницы> <страница>
    // [<заголовок>]`: страницы тем же писателем, что пункты «Добавить
    // страницы…» и «Добавить страницу…» (ADR-0180).
    const int formAddPagesIndex = arguments.indexOf(QStringLiteral("--form-add-pages"));
    if (formAddPagesIndex >= 0 && formAddPagesIndex + 3 < arguments.size()) {
        const auto optional = [&arguments, formAddPagesIndex](int offset) {
            if (formAddPagesIndex + offset >= arguments.size()) {
                return QString();
            }
            const QString value = arguments.at(formAddPagesIndex + offset);
            return value.startsWith(QStringLiteral("--")) ? QString() : value;
        };
        if (!window.addFormPagesByName(arguments.at(formAddPagesIndex + 1),
                                       arguments.at(formAddPagesIndex + 2),
                                       arguments.at(formAddPagesIndex + 3), optional(4),
                                       optional(5))) {
            catalogFailed = true;
        }
    }
    const int formAddPageIndex = arguments.indexOf(QStringLiteral("--form-add-page"));
    if (formAddPageIndex >= 0 && formAddPageIndex + 4 < arguments.size()) {
        const auto optional = [&arguments, formAddPageIndex](int offset) {
            if (formAddPageIndex + offset >= arguments.size()) {
                return QString();
            }
            const QString value = arguments.at(formAddPageIndex + offset);
            return value.startsWith(QStringLiteral("--")) ? QString() : value;
        };
        if (!window.addFormPageByName(arguments.at(formAddPageIndex + 1),
                                      arguments.at(formAddPageIndex + 2),
                                      arguments.at(formAddPageIndex + 3),
                                      arguments.at(formAddPageIndex + 4), optional(5))) {
            catalogFailed = true;
        }
    }

    // `--form-move-field-group <объект> <форма> <поле> <группа|страница>`:
    // перенос поля тем же путём, что и пункт «Поле в группу…» (ADR-0181).
    const int formMoveFieldGroupIndex =
        arguments.indexOf(QStringLiteral("--form-move-field-group"));
    if (formMoveFieldGroupIndex >= 0 && formMoveFieldGroupIndex + 4 < arguments.size()) {
        if (!window.moveFormFieldToGroupByName(
                arguments.at(formMoveFieldGroupIndex + 1),
                arguments.at(formMoveFieldGroupIndex + 2),
                arguments.at(formMoveFieldGroupIndex + 3),
                arguments.at(formMoveFieldGroupIndex + 4))) {
            catalogFailed = true;
        }
    }

    // `--form-move-field-out <объект> <форма> <поле> [<группа|страница>]` и
    // `--form-move-field-in-group <объект> <форма> <группа|страница> <поле>
    // <up|down>`: те же пути, что у пунктов «Поле из группы…» и «Поле в группе
    // выше/ниже…» (ADR-0182).
    const int formMoveFieldOutIndex =
        arguments.indexOf(QStringLiteral("--form-move-field-out"));
    if (formMoveFieldOutIndex >= 0 && formMoveFieldOutIndex + 3 < arguments.size()) {
        const auto optionalGroup = [&arguments](int offset) {
            if (offset >= arguments.size()) {
                return QString();
            }
            const QString value = arguments.at(offset);
            return value.startsWith(QStringLiteral("--")) ? QString() : value;
        };
        if (!window.moveFormFieldOutOfGroupByName(
                arguments.at(formMoveFieldOutIndex + 1),
                arguments.at(formMoveFieldOutIndex + 2),
                arguments.at(formMoveFieldOutIndex + 3),
                optionalGroup(formMoveFieldOutIndex + 4))) {
            catalogFailed = true;
        }
    }
    const int formMoveFieldInGroupIndex =
        arguments.indexOf(QStringLiteral("--form-move-field-in-group"));
    if (formMoveFieldInGroupIndex >= 0 && formMoveFieldInGroupIndex + 5 < arguments.size()) {
        const QString direction = arguments.at(formMoveFieldInGroupIndex + 5);
        if (!window.moveFormFieldInGroupByName(
                arguments.at(formMoveFieldInGroupIndex + 1),
                arguments.at(formMoveFieldInGroupIndex + 2),
                arguments.at(formMoveFieldInGroupIndex + 3),
                arguments.at(formMoveFieldInGroupIndex + 4),
                direction.compare(QStringLiteral("down"), Qt::CaseInsensitive) != 0)) {
            catalogFailed = true;
        }
    }

    // `--form-remove-item <объект> <форма> <элемент>` удаляет элемент формы из
    // базы, `--form-move-item <объект> <форма> <элемент> <up|down>` меняет
    // порядок внутри контейнера — те же пути, что у Del и Ctrl+Up/Down в дереве
    // структуры (ADR-0177).
    const int formRemoveItemIndex = arguments.indexOf(QStringLiteral("--form-remove-item"));
    if (formRemoveItemIndex >= 0 && formRemoveItemIndex + 3 < arguments.size()) {
        if (!window.removeFormItemByName(arguments.at(formRemoveItemIndex + 1),
                                         arguments.at(formRemoveItemIndex + 2),
                                         arguments.at(formRemoveItemIndex + 3))) {
            catalogFailed = true;
        }
    }
    const int formMoveItemIndex = arguments.indexOf(QStringLiteral("--form-move-item"));
    if (formMoveItemIndex >= 0 && formMoveItemIndex + 4 < arguments.size()) {
        const QString direction = arguments.at(formMoveItemIndex + 4);
        if (!window.moveFormItemByName(
                arguments.at(formMoveItemIndex + 1), arguments.at(formMoveItemIndex + 2),
                arguments.at(formMoveItemIndex + 3),
                direction.compare(QStringLiteral("down"), Qt::CaseInsensitive) != 0)) {
            catalogFailed = true;
        }
    }

    // `--form-command-rename <форма> <команда> <новое имя>` и
    // `--form-command-action <форма> <команда> <обработчик>`: правка команды
    // внешней формы тем же писателем, что диалог вкладки «Команды»;
    // `--form-command-remove <форма> <команда>` удаляет команду без кнопок.
    const int formCommandRenameIndex =
        arguments.indexOf(QStringLiteral("--form-command-rename"));
    if (formCommandRenameIndex >= 0 && formCommandRenameIndex + 3 < arguments.size()) {
        if (!window.setExternalFormCommand(arguments.at(formCommandRenameIndex + 1),
                                           arguments.at(formCommandRenameIndex + 2),
                                           arguments.at(formCommandRenameIndex + 3),
                                           QString(), QString())) {
            catalogFailed = true;
        }
    }
    const int formCommandActionIndex =
        arguments.indexOf(QStringLiteral("--form-command-action"));
    if (formCommandActionIndex >= 0 && formCommandActionIndex + 3 < arguments.size()) {
        if (!window.setExternalFormCommand(arguments.at(formCommandActionIndex + 1),
                                           arguments.at(formCommandActionIndex + 2),
                                           QString(), QString(),
                                           arguments.at(formCommandActionIndex + 3))) {
            catalogFailed = true;
        }
    }
    const int formCommandRemoveIndex =
        arguments.indexOf(QStringLiteral("--form-command-remove"));
    if (formCommandRemoveIndex >= 0 && formCommandRemoveIndex + 2 < arguments.size()) {
        QString error;
        if (!window.removeExternalFormCommand(arguments.at(formCommandRemoveIndex + 1),
                                              arguments.at(formCommandRemoveIndex + 2),
                                              false, &error)) {
            if (!error.isEmpty()) {
                qWarning("v8designer: %s", qUtf8Printable(error));
            }
            catalogFailed = true;
        }
    }
    // `--form-attribute-remove <форма> <реквизит>`: удаление реквизита формы
    // внешнего объекта тем же методом, что кнопка вкладки «Реквизиты».
    const int formAttributeRemoveIndex =
        arguments.indexOf(QStringLiteral("--form-attribute-remove"));
    if (formAttributeRemoveIndex >= 0 && formAttributeRemoveIndex + 2 < arguments.size()) {
        QString error;
        if (!window.removeExternalFormAttribute(arguments.at(formAttributeRemoveIndex + 1),
                                                arguments.at(formAttributeRemoveIndex + 2),
                                                false, &error)) {
            if (!error.isEmpty()) {
                qWarning("v8designer: %s", qUtf8Printable(error));
            }
            catalogFailed = true;
        }
    }

    // `--add-journal-column <журнал> <имя> <ссылки>`: создание графы журнала
    // тем же путём, что и пункт меню (ADR-0117).
    const int addJournalColumnIndex =
        arguments.indexOf(QStringLiteral("--add-journal-column"));
    if (addJournalColumnIndex >= 0 && addJournalColumnIndex + 3 < arguments.size()) {
        if (!window.addDocumentJournalColumnByName(arguments.at(addJournalColumnIndex + 1),
                                                   arguments.at(addJournalColumnIndex + 2),
                                                   arguments.at(addJournalColumnIndex + 3))) {
            catalogFailed = true;
        }
    }

    const int addTsIndex = arguments.indexOf(QStringLiteral("--add-tabsection"));
    if (addTsIndex >= 0 && addTsIndex + 2 < arguments.size()) {
        if (!window.addTabularSectionByName(arguments.at(addTsIndex + 1),
                                            arguments.at(addTsIndex + 2))) {
            catalogFailed = true;
        }
    }
    const int removeTsIndex = arguments.indexOf(QStringLiteral("--remove-tabsection"));
    if (removeTsIndex >= 0 && removeTsIndex + 2 < arguments.size()) {
        if (!window.removeTabularSectionByName(arguments.at(removeTsIndex + 1),
                                               arguments.at(removeTsIndex + 2))) {
            catalogFailed = true;
        }
    }
    const int addTsAttributeIndex = arguments.indexOf(QStringLiteral("--add-ts-attribute"));
    if (addTsAttributeIndex >= 0 && addTsAttributeIndex + 4 < arguments.size()) {
        if (!window.addTabularSectionAttributeByName(
                arguments.at(addTsAttributeIndex + 1), arguments.at(addTsAttributeIndex + 2),
                arguments.at(addTsAttributeIndex + 3),
                arguments.at(addTsAttributeIndex + 4))) {
            catalogFailed = true;
        }
    }

    const int addModuleIndex = arguments.indexOf(QStringLiteral("--add-module"));
    if (addModuleIndex >= 0 && addModuleIndex + 1 < arguments.size()) {
        if (!window.addCommonModuleByName(arguments.at(addModuleIndex + 1))) {
            catalogFailed = true;
        }
    }

    if (applyDb) {
        QString updateError;
        if (!window.applyStagedConfiguration(&updateError)) {
            qWarning("v8designer: обновление не выполнено: %s", qUtf8Printable(updateError));
            catalogFailed = true;
        }
    }

    const int openModuleIndex = arguments.indexOf(QStringLiteral("--open-module"));
    if (openModuleIndex >= 0 && openModuleIndex + 2 < arguments.size()) {
        if (!window.openModuleByName(arguments.at(openModuleIndex + 1),
                                     arguments.at(openModuleIndex + 2))) {
            catalogFailed = true;
        }
    }

    const int addCatalogIndex = arguments.indexOf(QStringLiteral("--add-catalog"));
    if (addCatalogIndex >= 0 && addCatalogIndex + 1 < arguments.size()) {
        catalogFailed = !window.createCatalog(arguments.at(addCatalogIndex + 1));
    }

    // `--rename-catalog <было>=<стало>` идёт тем же путём, что пункт меню
    // «Свойства справочника…», но без диалога (ADR-0038).
    const int renameIndex = arguments.indexOf(QStringLiteral("--rename-catalog"));
    if (renameIndex >= 0 && renameIndex + 1 < arguments.size()) {
        const QString pair = arguments.at(renameIndex + 1);
        const int separator = pair.indexOf(QLatin1Char('='));
        if (separator < 0) {
            qWarning("v8designer: --rename-catalog ждёт «старое=новое», получено: %s",
                     qUtf8Printable(pair));
        } else if (!window.renameCatalog(pair.left(separator), pair.mid(separator + 1))) {
            catalogFailed = true;
        }
    }

    // Пустая форма для smoke-прогонов и снимков конструктора.
    if (arguments.contains(QStringLiteral("--new-form"))) {
        window.newForm();
    }

    const int designerSelectIndex = arguments.indexOf(QStringLiteral("--designer-select"));
    if (designerSelectIndex >= 0 && designerSelectIndex + 1 < arguments.size()) {
        window.selectDesignerElement(arguments.at(designerSelectIndex + 1));
    }

    // `--designer-filter <текст>` ставит фильтр в дерево структуры формы — тем
    // же полем, что Ctrl+F; нужно для снимков отфильтрованной структуры.
    const int designerFilterIndex = arguments.indexOf(QStringLiteral("--designer-filter"));
    if (designerFilterIndex >= 0 && designerFilterIndex + 1 < arguments.size()) {
        if (auto* designer = window.findChild<FormDesigner*>()) {
            designer->setStructureFilter(arguments.at(designerFilterIndex + 1));
        }
    }

    // Программный сценарий конструктора: добавление, undo/redo, сохранение и
    // повторное открытие.  Нужен, чтобы smoke проверял связку UI и модели, а
    // не только запуск окна.
    if (arguments.contains(QStringLiteral("--designer-smoke"))) {
        QTimer::singleShot(250, &application, [&application, &window] {
            auto* designer = window.findChild<FormDesigner*>();
            if (designer == nullptr) {
                application.exit(1);
                return;
            }
            designer->addElement(static_cast<int>(v8::form::ItemType::Group),
                                 static_cast<int>(v8::form::FieldKind::Input),
                                 static_cast<int>(v8::formdesign::ButtonKind::Normal));
            designer->addElement(static_cast<int>(v8::form::ItemType::Field),
                                 static_cast<int>(v8::form::FieldKind::Input),
                                 static_cast<int>(v8::formdesign::ButtonKind::Normal));
            designer->undo();
            designer->redo();
            designer->duplicateSelected();
            designer->deleteSelected();
            if (designer->document().items.size() != 1 ||
                designer->document().items[0].children.size() != 1) {
                application.exit(1);
                return;
            }

            if (!designer->selectElementByName(QStringLiteral("Группа"))) {
                application.exit(1);
                return;
            }
            designer->addElement(static_cast<int>(v8::form::ItemType::Table),
                                 static_cast<int>(v8::form::FieldKind::Input),
                                 static_cast<int>(v8::formdesign::ButtonKind::Normal));
            if (designer->document().items[0].children.size() != 2 ||
                designer->document().items[0].children[1].children.size() != 2) {
                application.exit(1);
                return;
            }
            designer->undo();
            designer->redo();
            designer->undo();

            if (!designer->selectElementByName(QStringLiteral("Поле"))) {
                application.exit(1);
                return;
            }
            const v8::formdesign::Element& field = designer->document().items[0].children[0];
            const QString fieldId = QString::fromStdString(field.id.toAsciiString());
            // Инспектор конструктора живёт в док-панели оболочки (ADR-0167),
            // поэтому его берут у конструктора, а не поиском по дочерним окнам.
            auto* inspector = designer->formInspector();
            if (inspector == nullptr) {
                application.exit(1);
                return;
            }
            inspector->elementPropertyChanged(fieldId,
                                              static_cast<int>(FormInspector::Property::Title),
                                              QStringLiteral("Новое имя"));
            if (designer->document().items[0].children[0].title != u"Новое имя") {
                application.exit(1);
                return;
            }
            designer->undo();
            if (designer->document().items[0].children[0].title != u"Поле") {
                application.exit(1);
                return;
            }
            designer->redo();

            // Правка из дерева структуры (ADR-0168): переименование, буфер
            // обмена и перенос в другую группу проходят тот же путь, что и
            // жесты пользователя, и складываются в undo-стек.
            if (!designer->renameElement(fieldId, QStringLiteral("НовоеПоле"))) {
                application.exit(1);
                return;
            }
            if (designer->document().items[0].children[0].name != u"НовоеПоле") {
                application.exit(1);
                return;
            }
            designer->undo();
            if (designer->document().items[0].children[0].name != u"Поле") {
                application.exit(1);
                return;
            }
            if (!designer->selectElementByName(QStringLiteral("Поле")) ||
                !designer->copySelected()) {
                application.exit(1);
                return;
            }
            designer->selectElement(QString());
            designer->addElement(static_cast<int>(v8::form::ItemType::Group),
                                 static_cast<int>(v8::form::FieldKind::Input),
                                 static_cast<int>(v8::formdesign::ButtonKind::Normal));
            if (designer->document().items.size() != 2) {
                application.exit(1);
                return;
            }
            const QString secondGroupId =
                QString::fromStdString(designer->document().items[1].id.toAsciiString());
            if (!designer->pasteSelected() ||
                designer->document().items[1].children.size() != 1) {
                application.exit(1);
                return;
            }
            if (!designer->moveElement(fieldId, secondGroupId, -1) ||
                designer->document().items[0].children.size() != 0 ||
                designer->document().items[1].children.size() != 2) {
                application.exit(1);
                return;
            }
            designer->undo();
            designer->undo();
            designer->undo();
            if (designer->document().items.size() != 1 ||
                designer->document().items[0].children.size() != 1) {
                application.exit(1);
                return;
            }

            const QString path = QStringLiteral("build-ui/designer-smoke.v8form");
            QString error;
            if (!designer->saveAs(path, &error)) {
                application.exit(1);
                return;
            }
            if (!designer->load(path, &error)) {
                application.exit(1);
                return;
            }
            QFile::remove(path);
            if (designer->isDirty()) {
                application.exit(1);
                return;
            }
            application.exit(0);
        });
    }

    // `--select <текст>` highlights a metadata object and shows its palette, so
    // `--screenshot` can capture a known object instead of the empty tree.
    const int selectIndex = arguments.indexOf(QStringLiteral("--select"));
    if (selectIndex >= 0 && selectIndex + 1 < arguments.size()) {
        window.selectTreeNode(arguments.at(selectIndex + 1));
    }

    // `--activate-selected` повторяет двойной клик по выбранному узлу дерева:
    // тот же обработчик, что у пользователя, поэтому smoke-прогон проверяет
    // настоящее открытие модуля или тела объекта, а не отдельную ветку.
    if (arguments.contains(QStringLiteral("--activate-selected"))) {
        QTimer::singleShot(0, &window, [&window] { window.activateSelectedTreeNode(); });
    }

    // `--open-form <объект> <форма>` открывает вкладку формы через тот же путь,
    // что и двойной клик: снимок показывает настоящий экран, а не отдельную
    // ветку кода (ADR-0019).
    const int formIndex = arguments.indexOf(QStringLiteral("--open-form"));
    if (formIndex >= 0 && formIndex + 2 < arguments.size()) {
        window.openFormByName(arguments.at(formIndex + 1), arguments.at(formIndex + 2));
        const int dbPageIndex = arguments.indexOf(QStringLiteral("--form-page"));
        if (dbPageIndex >= 0 && dbPageIndex + 1 < arguments.size()) {
            window.selectOpenFormPage(arguments.at(dbPageIndex + 1).toInt());
        }
        const int formItemIndex = arguments.indexOf(QStringLiteral("--form-item"));
        if (formItemIndex >= 0 && formItemIndex + 1 < arguments.size()) {
            window.selectOpenFormItem(arguments.at(formItemIndex + 1));
        }
        // `--form-item <элемент> --form-title <элемент>=<заголовок> --form-save`
        // пишет свойства элемента формы из базы тем же обработчиком, что
        // кнопка «Сохранить» инспектора, — проверяется путь, а не только
        // писатель payload (ADR-0177).
        const int dbTitleIndex = arguments.indexOf(QStringLiteral("--form-title"));
        if (dbTitleIndex >= 0 && dbTitleIndex + 1 < arguments.size() &&
            arguments.contains(QStringLiteral("--form-save"))) {
            const QString pair = arguments.at(dbTitleIndex + 1);
            const int separator = pair.indexOf(QLatin1Char('='));
            if (separator > 0 &&
                !window.saveOpenFormItemTitle(pair.left(separator), pair.mid(separator + 1))) {
                catalogFailed = true;
            }
        }
    }

    // `--open-form-xml <Form.xml>` показывает платформенную XML-выгрузку
    // управляемой формы: заголовки, DataPath, страницы и колонки таблиц есть
    // только там, двоичная форма их именами не хранит.
    const int formXmlIndex = arguments.indexOf(QStringLiteral("--open-form-xml"));
    if (formXmlIndex >= 0 && formXmlIndex + 1 < arguments.size()) {
        const int pageIdx = arguments.indexOf(QStringLiteral("--form-page"));
        const int page = pageIdx >= 0 && pageIdx + 1 < arguments.size()
                             ? arguments.at(pageIdx + 1).toInt()
                             : -1;
        const int itemIdx = arguments.indexOf(QStringLiteral("--form-item"));
        const QString itemName = itemIdx >= 0 && itemIdx + 1 < arguments.size()
                                     ? arguments.at(itemIdx + 1)
                                     : QString();
        const int titleIdx = arguments.indexOf(QStringLiteral("--form-title"));
        const QString titleEdit = titleIdx >= 0 && titleIdx + 1 < arguments.size()
                                      ? arguments.at(titleIdx + 1)
                                      : QString();
        window.openFormXmlFile(arguments.at(formXmlIndex + 1), page, itemName,
                               titleEdit,
                               arguments.contains(QStringLiteral("--form-save")));
    }

    // `--form-tab <Форма|Реквизиты|Команды|Модуль|XML>` переключает вкладку
    // открытой формы — для снимков и smoke-проверки правленых вкладок.
    const int formTabIndex = arguments.indexOf(QStringLiteral("--form-tab"));
    if (formTabIndex >= 0 && formTabIndex + 1 < arguments.size()) {
        window.showOpenFormTab(arguments.at(formTabIndex + 1));
    }

    // `--form-preview-width <px>` фиксирует ширину поверхности формы.  Без него
    // поверхность растягивается на видимую область (у 1С форма тоже занимает
    // окно), но тогда таблица раскладки зависит от ширины панелей конструктора:
    // одна и та же форма из базы и из выгрузки давала 927 и 990 px поверхности
    // и 40+ расхождений в числах, которых в форме нет (ADR-0210).
    const int previewWidthIndex = arguments.indexOf(QStringLiteral("--form-preview-width"));
    if (previewWidthIndex >= 0 && previewWidthIndex + 1 < arguments.size()) {
        window.setOpenFormPreviewWidth(arguments.at(previewWidthIndex + 1).toInt());
    }

    // `--form-event <элемент>=<Событие>:<Процедура>` ставит обработчик события
    // тем же путём, что ввод в панели свойств; с `--form-save` набор пишется в
    // форму — smoke-проверка записи событий из конструктора (ADR-0195).
    // `<элемент>` = `Форма` — события самой формы, а не элемента (ADR-0196).
    const int formEventIndex = arguments.indexOf(QStringLiteral("--form-event"));
    if (formEventIndex >= 0 && formEventIndex + 1 < arguments.size()) {
        const QString spec = arguments.at(formEventIndex + 1);
        const int equals = spec.indexOf(QLatin1Char('='));
        const int colon = spec.indexOf(QLatin1Char(':'), equals + 1);
        if (equals > 0 && colon > equals + 1) {
            const QString item = spec.left(equals);
            const QString event = spec.mid(equals + 1, colon - equals - 1);
            const QString handler = spec.mid(colon + 1);
            if (!window.setOpenFormEvent(item, event, handler,
                                         arguments.contains(QStringLiteral("--form-save")))) {
                catalogFailed = true;
            }
        } else {
            catalogFailed = true;
        }
    }

    // `--form-header <поле>=<значение>` правит свойство заголовка формы тем же
    // путём, что ввод в панели свойств; с `--form-save` значения пишутся в
    // форму — smoke-проверка правки заголовка (ADR-0197).  Ключ можно повторять:
    // за один прогон правится несколько свойств, а сохранение одно.
    const QString formHeaderKey = QStringLiteral("--form-header");
    bool formHeaderFailed = false;
    bool formHeaderAny = false;
    for (int formHeaderIndex = arguments.indexOf(formHeaderKey); formHeaderIndex >= 0;
         formHeaderIndex = arguments.indexOf(formHeaderKey, formHeaderIndex + 2)) {
        if (formHeaderIndex + 1 >= arguments.size()) {
            formHeaderFailed = true;
            break;
        }
        const QString spec = arguments.at(formHeaderIndex + 1);
        const int separator = spec.indexOf(QLatin1Char('='));
        if (separator <= 0 ||
            !window.setOpenFormHeader(spec.left(separator), spec.mid(separator + 1), false)) {
            formHeaderFailed = true;
            continue;
        }
        formHeaderAny = true;
    }
    if (formHeaderFailed) {
        catalogFailed = true;
    }
    if (formHeaderAny && arguments.contains(QStringLiteral("--form-save")) &&
        !window.saveOpenForm()) {
        catalogFailed = true;
    }

    // `--inspector-tab <Свойства|События>` выбирает вкладку инспектора после
    // выбора элемента: снимок вкладки «События» показывает обработчик и
    // свободные события вида (ADR-0195), а не только свойства.  Переносим на
    // следующий шаг цикла: сохранение формы перечитывает её и пересобирает
    // вкладки инспектора, и выбор до этого сбросился бы на «Основные».
    const int inspectorTabIndex = arguments.indexOf(QStringLiteral("--inspector-tab"));
    if (inspectorTabIndex >= 0 && inspectorTabIndex + 1 < arguments.size()) {
        const QString wanted = arguments.at(inspectorTabIndex + 1);
        QTimer::singleShot(0, &window, [&window, wanted] {
            auto* inspector = window.findChild<ObjectInspector*>();
            if (inspector == nullptr) {
                return;
            }
            auto* tabs = inspector->findChild<QTabWidget*>(QStringLiteral("objectInspectorTabs"));
            if (tabs == nullptr) {
                return;
            }
            for (int i = 0; i < tabs->count(); ++i) {
                if (tabs->tabText(i).compare(wanted, Qt::CaseInsensitive) == 0) {
                    tabs->setCurrentIndex(i);
                    break;
                }
            }
        });
    }

    // `--open-template-xml <Template.xml>` показывает XML-выгрузку табличного
    // документа: разбор в модель MXL и просмотр (P6, §7.3 плана).
    const int templateXmlIndex = arguments.indexOf(QStringLiteral("--open-template-xml"));
    if (templateXmlIndex >= 0 && templateXmlIndex + 1 < arguments.size()) {
        window.openTemplateXmlFile(arguments.at(templateXmlIndex + 1));
    }

    // `--form-filter <текст>` — фильтр дерева элементов открытой формы, то же
    // поле, что Ctrl+F: на снимке видно, какие строки структуры остались.
    const int formFilterIndex = arguments.indexOf(QStringLiteral("--form-filter"));
    if (formFilterIndex >= 0 && formFilterIndex + 1 < arguments.size()) {
        window.setOpenFormStructureFilter(arguments.at(formFilterIndex + 1));
    }

    // `--open-template <объект> <макет>` — то же для табличного документа MXL.
    const int templateIndex = arguments.indexOf(QStringLiteral("--open-template"));
    if (templateIndex >= 0 && templateIndex + 2 < arguments.size()) {
        window.openTemplateByName(arguments.at(templateIndex + 1), arguments.at(templateIndex + 2));
    }

    // `--open-mxl <файл.mxl>` открывает макет в редакторе: сетка, панель
    // формата, undo — тот же путь, что у пункта меню «Открыть макет…».
    const int mxlIndex = arguments.indexOf(QStringLiteral("--open-mxl"));
    if (mxlIndex >= 0 && mxlIndex + 1 < arguments.size()) {
        window.openMxlFile(arguments.at(mxlIndex + 1));
    }
    if (arguments.contains(QStringLiteral("--new-mxl"))) {
        window.newMxlDocument();
    }
    // `--mxl-cell A1` ставит выделение: снимок описывает конкретную ячейку.
    const int mxlCellIndex = arguments.indexOf(QStringLiteral("--mxl-cell"));
    if (mxlCellIndex >= 0 && mxlCellIndex + 1 < arguments.size()) {
        if (v8::mxledit::MxlEditor* editor = window.currentMxlEditor()) {
            editor->goTo(arguments.at(mxlCellIndex + 1));
        }
    }
    // `--mxl-set A1 <текст>` и `--mxl-save <файл>` — сценарий приёмки без
    // человека: правка ячейки тем же путём, что у мыши и клавиатуры, и запись.
    // Так проверяется сохранение: нетронутый макет обязан дать те же байты.
    const int mxlSetIndex = arguments.indexOf(QStringLiteral("--mxl-set"));
    if (mxlSetIndex >= 0 && mxlSetIndex + 2 < arguments.size()) {
        if (v8::mxledit::MxlEditor* editor = window.currentMxlEditor()) {
            int row = 0;
            int column = 0;
            if (v8::mxledit::parseCellName(arguments.at(mxlSetIndex + 1), &row, &column, nullptr,
                                           nullptr)) {
                editor->canvas()->selectCell(row, column);
                editor->canvas()->setFill(v8::mxl::CellFill::Text,
                                          arguments.at(mxlSetIndex + 2), QString());
            }
        }
    }
    const int mxlSaveIndex = arguments.indexOf(QStringLiteral("--mxl-save"));
    if (mxlSaveIndex >= 0 && mxlSaveIndex + 1 < arguments.size()) {
        if (v8::mxledit::MxlEditor* editor = window.currentMxlEditor()) {
            QString error;
            if (!editor->saveAs(arguments.at(mxlSaveIndex + 1), &error)) {
                qWarning("v8designer: макет не сохранён в %s: %s",
                         qUtf8Printable(arguments.at(mxlSaveIndex + 1)),
                         qUtf8Printable(error));
            }
        }
    }
    // `--save-template` — скриптовый прогон правки макета из базы: тот же путь
    // записи в тело базы, что у «Сохранить», но без вопроса о записи.
    const bool saveTemplate = arguments.contains(QStringLiteral("--save-template"));
    if (saveTemplate) {
        window.saveCurrentTemplateToBase();
    }

    // `--gallery` открывает галерею собственных контролов формы — тот же
    // экран, что пункт меню «Вид», но из командной строки: так снимаются
    // снимки для документации.  `--gallery-screenshot <файл>` снимает всю
    // страницу галереи, без дерева и закладок окна: снимки всех гамм
    // сравнимы между собой.
    const int galleryShotIndex = arguments.indexOf(QStringLiteral("--gallery-screenshot"));
    const QString galleryShotPath = galleryShotIndex >= 0 && galleryShotIndex + 1 < arguments.size()
                                        ? arguments.at(galleryShotIndex + 1)
                                        : QString();
    if (arguments.contains(QStringLiteral("--gallery")) || !galleryShotPath.isEmpty()) {
        window.resize(galleryShotPath.isEmpty() ? QSize(1500, 980) : QSize(1600, 1000));
        window.openControlGallery();
    }

    const int screenshotIndex = arguments.indexOf(QStringLiteral("--screenshot"));
    // `--form-preview-screenshot <файл>` снимает только поверхность открытой
    // формы (без дерева и инспектора) — так превью сравнимо с экраном формы
    // в 1С, а не с окном конфигуратора.
    const int formPreviewShotIndex =
        arguments.indexOf(QStringLiteral("--form-preview-screenshot"));
    // `--form-preview-dump <файл>` пишет таблицу рамок контролов поверхности
    // формы: геометрия раскладки сверяется с окном 1С числами, а не на глаз.
    const int formPreviewDumpIndex =
        arguments.indexOf(QStringLiteral("--form-preview-dump"));
    // `--form-model-dump <файл>` пишет модель открытой формы: путь элемента,
    // вид, вид группы/поля, флаги видимости и заголовка, представление,
    // заголовок, синоним и путь данных.  Таблица раскладки показывает следствие
    // разбора, эта — причину, и расхождение двух разборов одной формы видно
    // до раскладки (ADR-0216).
    const int formModelDumpIndex =
        arguments.indexOf(QStringLiteral("--form-model-dump"));
    // `--form-preview-menu <подпись>` открывает меню командной панели так же,
    // как щелчок по кнопке («Еще», группа формы), `--form-preview-menu-shot`
    // и `--form-preview-menu-dump` пишут снимок меню и таблицу его строк.
    // Сверка меню с окном 1С идёт по числам: строки по 30 px, подпись с 46,
    // сочетание клавиш справа (ADR-0212).
    const int formPreviewMenuIndex =
        arguments.indexOf(QStringLiteral("--form-preview-menu"));
    const int formPreviewMenuShotIndex =
        arguments.indexOf(QStringLiteral("--form-preview-menu-shot"));
    const int formPreviewMenuDumpIndex =
        arguments.indexOf(QStringLiteral("--form-preview-menu-dump"));
    // `--mxl-preview-screenshot <файл>` и `--mxl-dump <файл>` — то же для
    // редактора макета: снимок сетки и таблица раскладки ячеек.  `--mxl-save`
    // без них — скриптовый прогон: работу сделали и закрываемся, иначе прогон
    // ждал бы человека у окна.
    const int mxlShotIndex = arguments.indexOf(QStringLiteral("--mxl-preview-screenshot"));
    const int mxlDumpIndex = arguments.indexOf(QStringLiteral("--mxl-dump"));
    // `--mxl-print-preview-screenshot <файл>` — снимок диалога предпросмотра
    // печати: страницы, поля и разрывы видны только там.
    const int mxlPreviewShotIndex =
        arguments.indexOf(QStringLiteral("--mxl-print-preview-screenshot"));
    if ((mxlSaveIndex >= 0 || saveTemplate) && mxlShotIndex < 0 && mxlDumpIndex < 0 &&
        !arguments.contains(QStringLiteral("--screenshot"))) {
        QTimer::singleShot(150, &application, &QCoreApplication::quit);
    }
    // `--dialog-screenshot <вид> <файл>` — снимок диалога в текущей половине
    // оформления: у диалогов нет своих QSS, их рисует тема Qlementine, и
    // проверить это на снимке нужно так же, как меню и галерею.
    const int dialogShotIndex = arguments.indexOf(QStringLiteral("--dialog-screenshot"));
    // `--menu-screenshot <пункт> <файл>` открывает выпадающее меню так же, как
    // клик по верхнему пункту, и снимает окно вместе с ним.  QWidget::grab()
    // отдельное окно-popup не захватывает, поэтому меню рисуется в снимок
    // окна по своей геометрии: так проверяются и положение, и оформление.
    const int menuShotIndex = arguments.indexOf(QStringLiteral("--menu-screenshot"));
    if (menuShotIndex >= 0 && menuShotIndex + 2 < arguments.size()) {
        const QString menuTitle = arguments.at(menuShotIndex + 1);
        const QString path = arguments.at(menuShotIndex + 2);
        QTimer::singleShot(600, &application, [&window, menuTitle, path] {
            QString failure;
            QMenuBar* bar = window.menuBar();
            QAction* target = nullptr;
            const QString needle = QString(menuTitle).remove(QLatin1Char('&'));
            for (QAction* candidate : bar->actions()) {
                if (QString(candidate->text()).remove(QLatin1Char('&')) == needle) {
                    target = candidate;
                    break;
                }
            }
            if (target == nullptr || target->menu() == nullptr) {
                failure = QStringLiteral("верхнее меню не найдено: %1").arg(menuTitle);
            } else {
                QMenu* menu = target->menu();
                // Нажимаем на пункт тем же событием, что и пользователь: путь
                // QMenuBar сам открывает меню, помечает пункт выбранным и
                // ставит popup вплотную к бару.  Прямой menu->popup() этого
                // состояния не даёт, и снимок был бы неверным.
                const QRect itemRect = bar->actionGeometry(target);
                const QPoint local = itemRect.center();
                QMouseEvent press(QEvent::MouseButtonPress, local,
                                  bar->mapToGlobal(local), Qt::LeftButton, Qt::LeftButton,
                                  Qt::NoModifier);
                QCoreApplication::sendEvent(bar, &press);
                QCoreApplication::processEvents();
                const QPixmap menuPixmap = menu->grab();
                QPixmap shot = window.grab();
                const QPoint topLeft =
                    menu->mapToGlobal(QPoint(0, 0)) - window.mapToGlobal(QPoint(0, 0));
                QPainter painter(&shot);
                painter.drawPixmap(topLeft, menuPixmap);
                painter.end();
                menu->hide();
                if (shot.isNull()) {
                    failure = QStringLiteral("окно не отрисовано");
                } else {
                    QImageWriter writer(path);
                    if (!writer.write(shot.toImage())) {
                        failure = writer.errorString();
                    }
                }
            }
            if (!failure.isEmpty()) {
                qWarning("v8designer: снимок меню не записан в %s: %s", qUtf8Printable(path),
                         qUtf8Printable(failure));
            }
            QCoreApplication::quit();
        });
    } else if (dialogShotIndex >= 0 && dialogShotIndex + 2 < arguments.size()) {
        const QString dialogName = arguments.at(dialogShotIndex + 1);
        const QString path = arguments.at(dialogShotIndex + 2);
        QTimer::singleShot(500, &application, [&window, dialogName, path] {
            QDialog* dialog = nullptr;
            if (dialogName == QStringLiteral("object")) {
                // Тот же диалог, что открывает пункт «Создать справочник»:
                // поля строятся из реестра видов, а не из отдельного кода снимка.
                auto* object = new ObjectDialog(QStringLiteral("Catalog"), &window);
                ObjectForm form;
                form.name = QStringLiteral("Номенклатура");
                form.synonym = QStringLiteral("Номенклатура");
                form.comment = QStringLiteral("Товары и услуги");
                object->setValues(form);
                dialog = object;
            } else if (dialogName == QStringLiteral("attribute")) {
                auto* attribute = new CatalogAttributeDialog(&window);
                attribute->setReferenceTargets({QStringLiteral("Справочник.Номенклатура"),
                                                QStringLiteral("Справочник.Склады")});
                attribute->setExisting(QStringLiteral("Артикул"),
                                       v8::metadata::AttributeKind::String, 20, 10, 2,
                                       QStringLiteral("Артикул"),
                                       QStringLiteral("Уникальный код товара"));
                dialog = attribute;
            } else if (dialogName == QStringLiteral("decoration")) {
                // Диалог надписи формы из базы: имя и текст (ADR-0179).
                dialog = new FormDecorationDialog(&window);
            } else if (dialogName == QStringLiteral("pages")) {
                // Диалог группы страниц формы из базы: имя и заголовок
                // (ADR-0180).
                dialog = new FormPagesDialog(FormPagesDialog::Mode::Pages, &window);
            } else if (dialogName == QStringLiteral("page")) {
                dialog = new FormPagesDialog(FormPagesDialog::Mode::Page, &window);
            } else if (dialogName == QStringLiteral("field")) {
                dialog = new FormFieldDialog(&window);
            } else if (dialogName == QStringLiteral("template")) {
                // Диалог нового макета: у справочника и документа первый макет
                // создаётся из пустого раздела «Макеты» (ADR-0172).
                auto* maket = new TemplateDialog(&window);
                TemplateForm form;
                form.name = QStringLiteral("ПечатнаяФорма");
                form.synonym = QStringLiteral("Печатная форма");
                form.comment = QStringLiteral("Счёт на оплату");
                maket->setValues(form);
                dialog = maket;
            }
            QString failure;
            if (dialog == nullptr) {
                failure = QStringLiteral("неизвестный диалог: %1").arg(dialogName);
            } else {
                dialog->adjustSize();
                dialog->show();
                QCoreApplication::processEvents();
                const QPixmap pixmap = dialog->grab();
                if (pixmap.isNull()) {
                    failure = QStringLiteral("диалог не отрисован");
                } else {
                    QImageWriter writer(path);
                    if (!writer.write(pixmap.toImage())) {
                        failure = writer.errorString();
                    }
                }
                dialog->hide();
                delete dialog;
            }
            if (!failure.isEmpty()) {
                qWarning("v8designer: снимок диалога не записан в %s: %s", qUtf8Printable(path),
                         qUtf8Printable(failure));
            }
            QCoreApplication::quit();
        });
    } else if (!galleryShotPath.isEmpty()) {
        QTimer::singleShot(700, &application, [&window, galleryShotPath] {
            QString failure;
            if (auto* gallery = window.findChild<v8::formui::ControlGallery*>()) {
                // Снимаем всю страницу, а не только видимую часть прокрутки:
                // иначе нижняя подсказка и часть разделов выпадают из снимка
                // документации, хотя на экране доступны прокруткой.
                QWidget* page = gallery;
                if (auto* scroll = gallery->findChild<QScrollArea*>()) {
                    if (scroll->widget() != nullptr) {
                        page = scroll->widget();
                    }
                }
                const QPixmap pixmap = page->grab();
                if (pixmap.isNull()) {
                    failure = QStringLiteral("страница галереи не отрисована");
                } else {
                    QImageWriter writer(galleryShotPath);
                    if (!writer.write(pixmap.toImage())) {
                        failure = writer.errorString();
                    }
                }
            } else {
                failure = QStringLiteral("вкладка галереи не открыта");
            }
            if (!failure.isEmpty()) {
                qWarning("v8designer: снимок галереи не записан в %s: %s",
                         qUtf8Printable(galleryShotPath), qUtf8Printable(failure));
            }
            QCoreApplication::quit();
        });
    } else if ((formPreviewShotIndex >= 0 && formPreviewShotIndex + 1 < arguments.size()) ||
               (formPreviewDumpIndex >= 0 && formPreviewDumpIndex + 1 < arguments.size()) ||
               (formModelDumpIndex >= 0 && formModelDumpIndex + 1 < arguments.size()) ||
               (formPreviewMenuIndex >= 0 && formPreviewMenuIndex + 1 < arguments.size()) ||
               (formPreviewMenuShotIndex >= 0 && formPreviewMenuShotIndex + 1 < arguments.size()) ||
               (formPreviewMenuDumpIndex >= 0 && formPreviewMenuDumpIndex + 1 < arguments.size())) {
        // Снимок и таблица геометрии снимаются в одном проходе: так снимок и
        // числа описывают одно и то же состояние раскладки.  Меню командной
        // панели открывается до снимка: щелчок по «Еще» строит пункты по
        // текущей ширине панели (ADR-0212).
        const QString path = formPreviewShotIndex >= 0 ? arguments.at(formPreviewShotIndex + 1)
                                                       : QString();
        const QString dumpPath = formPreviewDumpIndex >= 0
                                     ? arguments.at(formPreviewDumpIndex + 1)
                                     : QString();
        const QString modelPath = formModelDumpIndex >= 0
                                      ? arguments.at(formModelDumpIndex + 1)
                                      : QString();
        const QString menuLabel = formPreviewMenuIndex >= 0
                                      ? arguments.at(formPreviewMenuIndex + 1)
                                      : QString();
        const QString menuShotPath = formPreviewMenuShotIndex >= 0
                                         ? arguments.at(formPreviewMenuShotIndex + 1)
                                         : QString();
        const QString menuDumpPath = formPreviewMenuDumpIndex >= 0
                                         ? arguments.at(formPreviewMenuDumpIndex + 1)
                                         : QString();
        QTimer::singleShot(800, &application, [&window, path, dumpPath, modelPath, menuLabel,
                                               menuShotPath, menuDumpPath] {
            QString failure;
            if (!menuLabel.isEmpty()) {
                // Меню — окно Qt::Popup: перед снимком ему нужен цикл событий,
                // иначе первый проход отрисовки ещё не выполнен.
                if (!window.openFormPreviewMenu(menuLabel)) {
                    failure = QStringLiteral("меню «%1» не открылось").arg(menuLabel);
                }
                QCoreApplication::processEvents();
            }
            if (!menuShotPath.isEmpty()) {
                const QPixmap menuPixmap = window.grabOpenFormPreviewMenu();
                if (menuPixmap.isNull()) {
                    failure = QStringLiteral("меню не открыто: нечего писать в снимок");
                } else {
                    QImageWriter writer(menuShotPath);
                    if (!writer.write(menuPixmap.toImage())) {
                        failure = writer.errorString();
                    }
                }
            }
            if (!menuDumpPath.isEmpty()) {
                const QString menuDump = window.dumpOpenFormPreviewMenu();
                if (menuDump.isEmpty()) {
                    failure = QStringLiteral("меню не открыто: нечего писать в таблицу строк");
                } else {
                    QFile file(menuDumpPath);
                    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        failure = file.errorString();
                    } else {
                        file.write(menuDump.toUtf8());
                    }
                }
            }
            const QPixmap pixmap = path.isEmpty() ? QPixmap() : window.grabOpenFormPreview();
            if (!dumpPath.isEmpty()) {
                const QString dump = window.dumpOpenFormPreviewGeometry();
                if (dump.isEmpty()) {
                    failure = QStringLiteral("форма не открыта: нечего писать в таблицу геометрии");
                } else {
                    QFile file(dumpPath);
                    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        failure = file.errorString();
                    } else {
                        file.write(dump.toUtf8());
                    }
                }
            }
            if (!modelPath.isEmpty()) {
                const QString model = window.dumpOpenFormModel();
                if (model.isEmpty()) {
                    failure = QStringLiteral("форма не открыта: нечего писать в модель");
                } else {
                    QFile file(modelPath);
                    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        failure = file.errorString();
                    } else {
                        file.write(model.toUtf8());
                    }
                }
            }
            if (!path.isEmpty()) {
                if (pixmap.isNull()) {
                    failure = QStringLiteral("форма не открыта или не отрисована");
                } else {
                    QImageWriter writer(path);
                    if (!writer.write(pixmap.toImage())) {
                        failure = writer.errorString();
                    }
                }
            }
            if (!failure.isEmpty()) {
                qWarning("v8designer: снимок формы не записан в %s %s: %s",
                         qUtf8Printable(path), qUtf8Printable(dumpPath),
                         qUtf8Printable(failure));
            }
            QCoreApplication::quit();
        });
    } else if ((mxlShotIndex >= 0 && mxlShotIndex + 1 < arguments.size()) ||
               (mxlDumpIndex >= 0 && mxlDumpIndex + 1 < arguments.size()) ||
               (mxlPreviewShotIndex >= 0 && mxlPreviewShotIndex + 1 < arguments.size())) {
        // Снимок и таблица раскладки макета снимаются в одном проходе: числа и
        // картинка описывают одно и то же состояние сетки.
        const QString path = mxlShotIndex >= 0 ? arguments.at(mxlShotIndex + 1) : QString();
        const QString dumpPath = mxlDumpIndex >= 0 ? arguments.at(mxlDumpIndex + 1) : QString();
        const QString previewPath = mxlPreviewShotIndex >= 0
                                        ? arguments.at(mxlPreviewShotIndex + 1)
                                        : QString();
        QTimer::singleShot(800, &application, [&window, path, dumpPath, previewPath] {
            QString failure;
            v8::mxledit::MxlEditor* editor = window.currentMxlEditor();
            if (editor == nullptr) {
                failure = QStringLiteral("редактор макета не открыт");
            } else {
                if (!dumpPath.isEmpty()) {
                    QFile file(dumpPath);
                    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                        failure = file.errorString();
                    } else {
                        file.write(editor->dump().toUtf8());
                    }
                }
                if (!path.isEmpty()) {
                    const QPixmap pixmap = editor->grab();
                    if (pixmap.isNull()) {
                        failure = QStringLiteral("редактор макета не отрисован");
                    } else {
                        QImageWriter writer(path);
                        if (!writer.write(pixmap.toImage())) {
                            failure = writer.errorString();
                        }
                    }
                }
                if (!previewPath.isEmpty()) {
                    QString previewError;
                    const QPixmap preview = editor->grabPrintPreview(&previewError);
                    if (preview.isNull()) {
                        failure = previewError;
                    } else {
                        QImageWriter writer(previewPath);
                        if (!writer.write(preview.toImage())) {
                            failure = writer.errorString();
                        }
                    }
                }
            }
            if (!failure.isEmpty()) {
                qWarning("v8designer: снимок макета не записан в %s %s: %s", qUtf8Printable(path),
                         qUtf8Printable(dumpPath), qUtf8Printable(failure));
            }
            QCoreApplication::quit();
        });
    } else if (screenshotIndex >= 0 && screenshotIndex + 1 < arguments.size()) {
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
                qWarning("v8designer: снимок окна не записан в %s: %s", qUtf8Printable(path),
                         qUtf8Printable(failure));
            }
            QCoreApplication::quit();
        });
    } else if (arguments.contains(QStringLiteral("--smoke-test"))) {
        QTimer::singleShot(150, &application, [&application, &window, catalogFailed] {
            // Смоук проверяет и оформление: глобальной QSS быть не должно, а
            // стиль — Qlementine (если он собран).  Иначе регресс «вернули
            // таблицу стилей» заметят только глазами по снимку.
            const bool styleSheetFree = qApp->styleSheet().isEmpty();
#ifdef V8_WITH_QLEMENTINE
            const bool qlementine = v8::shell::currentInterfaceStyle() == QStringLiteral("qlementine");
#else
            const bool qlementine = true;
#endif
            if (!styleSheetFree) {
                qWarning("v8designer: у приложения непустая таблица стилей");
            }
            if (!qlementine) {
                qWarning("v8designer: стиль %s вместо Qlementine", qUtf8Printable(v8::shell::currentInterfaceStyle()));
            }
            // Оболочка без шапки и командной панели (ADR-0169): команды окна
            // живут в пункте меню «Конфигуратор», там же пункт темы, который
            // нажимает `--toggle-appearance`.
            bool commandMenu = false;
            for (QAction* action : window.menuBar()->actions()) {
                if (action->menu() != nullptr &&
                    QString(action->text()).remove(QChar('&')) ==
                        QStringLiteral("Конфигуратор")) {
                    commandMenu = true;
                    break;
                }
            }
            if (!commandMenu) {
                qWarning("v8designer: в главном меню нет пункта «Конфигуратор»");
            }
            const bool externalCreateMenu =
                window.findChild<QAction*>(QStringLiteral("newExternalProcessingAction")) !=
                    nullptr &&
                window.findChild<QAction*>(QStringLiteral("newExternalReportAction")) != nullptr;
            if (!externalCreateMenu) {
                qWarning("v8designer: в меню «Файл» нет создания внешней обработки/отчёта");
            }
            const bool externalOpenMenu =
                window.findChild<QAction*>(QStringLiteral("openExternalProcessingAction")) !=
                    nullptr &&
                window.findChild<QAction*>(QStringLiteral("openExternalReportAction")) !=
                    nullptr;
            if (!externalOpenMenu) {
                qWarning("v8designer: в меню «Файл» нет открытия внешней обработки/отчёта");
            }
            // Единый пункт открытия обслуживает 1CD, .cf/.cfe и .epf/.erf;
            // смоук не даёт вернуть подпись «только 1CD» ни в меню, ни в
            // подсказках стартового экрана (шаг A1 плана внешних объектов).
            QAction* openFileAction =
                window.findChild<QAction*>(QStringLiteral("openFileAction"));
            const bool openFileMenu =
                openFileAction != nullptr &&
                openFileAction->text() == v8::designer::texts::openFileAction() &&
                openFileAction->statusTip() == v8::designer::texts::openFileStatusTip();
            if (!openFileMenu) {
                qWarning("v8designer: пункт «Открыть файл…» отсутствует "
                         "или подписан по-старому");
            }
            QStringList openFileUiTexts;
            QLabel* navHint = window.findChild<QLabel*>(QStringLiteral("navHint"));
            if (navHint != nullptr) {
                openFileUiTexts << navHint->text();
            }
            if (window.statusBar() != nullptr) {
                openFileUiTexts << window.statusBar()->currentMessage();
            }
            if (QTreeWidget* tree =
                    window.findChild<QTreeWidget*>(QStringLiteral("metadataTree"))) {
                for (int index = 0; index < tree->topLevelItemCount(); ++index) {
                    openFileUiTexts << tree->topLevelItem(index)->toolTip(0);
                }
            }
            if (QTableWidget* properties =
                    window.findChild<QTableWidget*>(QStringLiteral("propertiesTable"))) {
                for (int row = 0; row < properties->rowCount(); ++row) {
                    for (int column = 0; column < properties->columnCount(); ++column) {
                        if (QTableWidgetItem* item = properties->item(row, column)) {
                            openFileUiTexts << item->text();
                        }
                    }
                }
            }
            bool oldOpenFileTextFound = false;
            for (const QString& text : openFileUiTexts) {
                if (text.contains(QStringLiteral("Открыть файл базы 1CD"))) {
                    oldOpenFileTextFound = true;
                    break;
                }
            }
            if (oldOpenFileTextFound) {
                qWarning("v8designer: в интерфейсе осталась старая подпись «Открыть файл базы 1CD»");
            }
            const bool startupHintOk =
                navHint == nullptr ||
                !navHint->text().startsWith(QStringLiteral("Конфигурация не открыта")) ||
                navHint->text() ==
                    QStringLiteral("Конфигурация не открыта\n") +
                        v8::designer::texts::openFileHint();
            if (!startupHintOk) {
                qWarning("v8designer: подсказка стартового экрана не перечисляет форматы");
            }
            // Qt 6.11 ставит редактор ячейки по рамке
            // subElementRect(SE_ItemViewItemText), а Qlementine для ячейки без
            // текста возвращала пустую рамку — ровно так выглядит ячейка под
            // setItemWidget()/setCellWidget().  Без правки стиля (ADR-0124)
            // значения инспектора свойств схлопывались в ноль, поэтому смоук
            // проверяет ширину редактора на дереве, которого не видно.
            bool cellEditorSized = false;
            {
                QTreeWidget probe;
                probe.setAttribute(Qt::WA_DontShowOnScreen, true);
                probe.setColumnCount(2);
                probe.setUniformRowHeights(true);
                auto* row = new QTreeWidgetItem(&probe);
                row->setText(0, QStringLiteral("Свойство"));
                probe.setItemWidget(row, 1, new QLineEdit(&probe));
                probe.resize(320, 160);
                probe.show();
                QCoreApplication::processEvents();
                QWidget* editor = probe.itemWidget(row, 1);
                cellEditorSized = editor != nullptr && editor->width() > 0;
                probe.hide();
            }
            if (!cellEditorSized) {
                qWarning("v8designer: редактор в ячейке дерева схлопнулся в ноль");
            }
            application.exit(catalogFailed || !styleSheetFree || !qlementine || !commandMenu ||
                                     !externalCreateMenu || !openFileMenu ||
                                     oldOpenFileTextFound || !startupHintOk || !cellEditorSized
                                 ? 1
                                 : 0);
        });
    }

    return application.exec();
}
