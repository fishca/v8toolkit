#include "main_window.h"

#include <filesystem>
#include <memory>

#include <QAction>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSize>
#include <QSplitter>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include "bsl_highlighter.h"
#include "metadata_icons.h"
#include "v8/base/diagnostic.h"
#include "v8/bsl/interpreter.h"
#include "v8/bsl/parser.h"

namespace {

/// Роли узлов дерева. Значение Qt::UserRole больше не используется напрямую:
/// индексы объекта и реквизита хранятся раздельно, чтобы клик по реквизиту
/// открывал свойства объекта вместе с выбранным реквизитом.
enum TreeRole {
    NodeKindRole = Qt::UserRole,
    ObjectIndexRole,
    AttributeIndexRole,
    CategoryIndexRole,
    SectionIndexRole,
    EntryIndexRole,
    ChildEntryIndexRole,
    SectionsLoadedRole,
};

enum class TreeNodeKind {
    Root,
    Group,
    Category,
    Object,
    Section,
    Attribute,
};

QString toQString(const std::u16string& text) {
    return QString::fromStdU16String(text);
}

QString kindPlural(v8::metadata::ObjectKind kind) {
    switch (kind) {
    case v8::metadata::ObjectKind::Catalog:
        return QStringLiteral("Справочники");
    case v8::metadata::ObjectKind::Document:
        return QStringLiteral("Документы");
    case v8::metadata::ObjectKind::CommonModule:
        return QStringLiteral("Общие модули");
    case v8::metadata::ObjectKind::Enum:
        return QStringLiteral("Перечисления");
    }
    return QStringLiteral("Объекты");
}

QString objectKindLabel(v8::metadata::ObjectKind kind) {
    return toQString(v8::metadata::objectKindName(kind));
}

/// Иконка коллекции метаданных 1С по виду объекта: тип берётся из самой
/// конфигурации, поэтому дерево работает для любого набора коллекций.
QString cfCategoryIconName(const v8::metadata::cf::Category& category) {
    static const QHash<QString, QString> icons = {
        {QStringLiteral("Константа"), QStringLiteral("constant")},
        {QStringLiteral("Справочник"), QStringLiteral("catalog")},
        {QStringLiteral("Документ"), QStringLiteral("document")},
        {QStringLiteral("Нумератор"), QStringLiteral("documentNumerator")},
        {QStringLiteral("Журнал документов"), QStringLiteral("documentJournal")},
        {QStringLiteral("Перечисление"), QStringLiteral("enum")},
        {QStringLiteral("Отчет"), QStringLiteral("report")},
        {QStringLiteral("Обработка"), QStringLiteral("dataProcessor")},
        {QStringLiteral("План обмена"), QStringLiteral("exchangePlan")},
        {QStringLiteral("План счетов"), QStringLiteral("chartsOfAccount")},
        {QStringLiteral("План видов характеристик"), QStringLiteral("chartsOfCharacteristicType")},
        {QStringLiteral("План видов расчета"), QStringLiteral("chartsOfCalculationType")},
        {QStringLiteral("Регистр сведений"), QStringLiteral("informationRegister")},
        {QStringLiteral("Регистр накопления"), QStringLiteral("accumulationRegister")},
        {QStringLiteral("Регистр бухгалтерии"), QStringLiteral("accountingRegister")},
        {QStringLiteral("Регистр расчета"), QStringLiteral("calculationRegister")},
        {QStringLiteral("Последовательность"), QStringLiteral("sequence")},
        {QStringLiteral("Бизнес-процесс"), QStringLiteral("businessProcess")},
        {QStringLiteral("Задача"), QStringLiteral("task")},
        {QStringLiteral("Внешний источник данных"), QStringLiteral("externalDataSource")},
        {QStringLiteral("Общий модуль"), QStringLiteral("commonModule")},
        {QStringLiteral("Общая форма"), QStringLiteral("form")},
        {QStringLiteral("Общий макет"), QStringLiteral("template")},
        {QStringLiteral("Общая картинка"), QStringLiteral("picture")},
        {QStringLiteral("Общая команда"), QStringLiteral("command")},
        {QStringLiteral("Группа команд"), QStringLiteral("folder")},
        {QStringLiteral("Общий реквизит"), QStringLiteral("attribute")},
        {QStringLiteral("Роль"), QStringLiteral("role")},
        {QStringLiteral("Подсистема"), QStringLiteral("subsystem")},
        {QStringLiteral("Параметр сеанса"), QStringLiteral("sessionParameter")},
        {QStringLiteral("Функциональная опция"), QStringLiteral("filterCriteria")},
        {QStringLiteral("Параметр функциональной опции"), QStringLiteral("parameter")},
        {QStringLiteral("Определяемый тип"), QStringLiteral("common")},
        {QStringLiteral("Критерий отбора"), QStringLiteral("filterCriteria")},
        {QStringLiteral("Подписка на событие"), QStringLiteral("eventSubscription")},
        {QStringLiteral("Регламентное задание"), QStringLiteral("scheduledJob")},
        {QStringLiteral("Хранилище настроек"), QStringLiteral("settingsStorage")},
        {QStringLiteral("Стиль"), QStringLiteral("style")},
        {QStringLiteral("Элемент стиля"), QStringLiteral("style")},
        {QStringLiteral("Язык"), QStringLiteral("language")},
        {QStringLiteral("Интерфейс"), QStringLiteral("interfaces")},
        {QStringLiteral("HTTP-сервис"), QStringLiteral("http")},
        {QStringLiteral("Web-сервис"), QStringLiteral("ws")},
        {QStringLiteral("WS-ссылка"), QStringLiteral("wsLink")},
        {QStringLiteral("XDTO-пакет"), QStringLiteral("common")},
        {QStringLiteral("Бот"), QStringLiteral("bots")},
        {QStringLiteral("WebSocket-клиент"), QStringLiteral("ws")},
        {QStringLiteral("Сервис интеграции"), QStringLiteral("http")},
    };
    const auto found = icons.constFind(toQString(category.typeTitle));
    return found == icons.constEnd() ? QStringLiteral("common") : found.value();
}

QString cfSectionIconName(v8::metadata::cf::SectionKind kind) {
    switch (kind) {
    case v8::metadata::cf::SectionKind::Templates:
        return QStringLiteral("template");
    case v8::metadata::cf::SectionKind::Commands:
        return QStringLiteral("command");
    case v8::metadata::cf::SectionKind::TabularSections:
        return QStringLiteral("tabularSection");
    case v8::metadata::cf::SectionKind::Attributes:
        return QStringLiteral("attribute");
    case v8::metadata::cf::SectionKind::Forms:
        return QStringLiteral("form");
    case v8::metadata::cf::SectionKind::TabularAttributes:
        return QStringLiteral("column");
    case v8::metadata::cf::SectionKind::Dimensions:
        return QStringLiteral("dimension");
    case v8::metadata::cf::SectionKind::Resources:
        return QStringLiteral("resource");
    case v8::metadata::cf::SectionKind::AccountingFlags:
        return QStringLiteral("accountingFlag");
    case v8::metadata::cf::SectionKind::SubcontoFlags:
        return QStringLiteral("extDimensionAccountingFlag");
    case v8::metadata::cf::SectionKind::Values:
        return QStringLiteral("enum");
    case v8::metadata::cf::SectionKind::Columns:
    case v8::metadata::cf::SectionKind::JournalColumns:
        return QStringLiteral("column");
    }
    return QStringLiteral("common");
}

QString fillCheckingText(int value) {
    switch (value) {
    case 0:
        return QStringLiteral("не проверять");
    case 1:
        return QStringLiteral("ошибка");
    case 2:
        return QStringLiteral("предупреждение");
    default:
        return QStringLiteral("—");
    }
}

QString cfEntryLabel(const v8::metadata::cf::Entry& entry) {
    QString text = toQString(entry.displayName());
    if (!entry.typeText.empty()) {
        text += QStringLiteral(" — ") + toQString(entry.typeText);
    } else if (!entry.typeTitle.empty()) {
        text += QStringLiteral(" (") + toQString(entry.typeTitle) + QStringLiteral(")");
    }
    return text;
}

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    configuration_ = v8::metadata::demoConfiguration();

    setWindowTitle(QStringLiteral("v8toolkit — Конфигуратор (M0)"));
    resize(1200, 800);

    buildMenu();
    buildCentralWidget();
    populateTree();
    loadDemoModule();
    showProperties(-1);

    statusBar()->showMessage(QStringLiteral("Готово. M0: подмножество BSL и демо-метаданные."));
}

void MainWindow::buildMenu() {
    QMenu* fileMenu = menuBar()->addMenu(QStringLiteral("&Файл"));
    QAction* openAction = fileMenu->addAction(QStringLiteral("Открыть базу 1CD…"));
    openAction->setShortcut(QKeySequence::Open);
    connect(openAction, &QAction::triggered, this, [this] { openDatabase(); });
    fileMenu->addSeparator();
    QAction* exitAction = fileMenu->addAction(QStringLiteral("Выход"));
    connect(exitAction, &QAction::triggered, this, &QWidget::close);

    QMenu* configurationMenu = menuBar()->addMenu(QStringLiteral("&Конфигурация"));
    QAction* runAction = configurationMenu->addAction(QStringLiteral("Выполнить модуль"));
    runAction->setShortcut(QKeySequence(Qt::Key_F5));
    connect(runAction, &QAction::triggered, this, [this] { runModule(); });

    QAction* checkAction = configurationMenu->addAction(QStringLiteral("Проверить синтаксис"));
    checkAction->setShortcut(QKeySequence(Qt::Key_F7));
    connect(checkAction, &QAction::triggered, this, [this] { checkModule(); });

    QMenu* helpMenu = menuBar()->addMenu(QStringLiteral("&Справка"));
    QAction* aboutAction = helpMenu->addAction(QStringLiteral("О программе"));
    connect(aboutAction, &QAction::triggered, this, [this] {
        QMessageBox::about(
            this, QStringLiteral("О программе"),
            QStringLiteral(
                "<b>v8toolkit</b> — открытое ядро платформы в духе 1С.<br><br>"
                "M0: дерево метаданных, редактор модуля, интерпретатор подмножества BSL.<br>"
                "Язык: C++20, Qt 6. Лицензия: MIT."));
    });
}

void MainWindow::buildCentralWidget() {
    auto* splitter = new QSplitter(Qt::Horizontal, this);

    auto* left = new QWidget(splitter);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);

    auto* treeTitle = new QLabel(QStringLiteral("<b>Дерево метаданных</b>"), left);
    treeTitle->setContentsMargins(8, 8, 8, 4);
    tree_ = new QTreeWidget(left);
    tree_->setHeaderHidden(true);
    tree_->setMinimumWidth(280);
    tree_->setIconSize(QSize(16, 16));
    tree_->setUniformRowHeights(true);
    leftLayout->addWidget(treeTitle);
    leftLayout->addWidget(tree_);

    tabs_ = new QTabWidget(splitter);

    moduleTab_ = new QWidget(tabs_);
    auto* moduleLayout = new QVBoxLayout(moduleTab_);
    auto* toolbar = new QHBoxLayout();

    auto* runButton = new QPushButton(QStringLiteral("Выполнить (F5)"), moduleTab_);
    runButton->setShortcut(QKeySequence(Qt::Key_F5));
    connect(runButton, &QPushButton::clicked, this, [this] { runModule(); });

    auto* checkButton = new QPushButton(QStringLiteral("Проверить"), moduleTab_);
    connect(checkButton, &QPushButton::clicked, this, [this] { checkModule(); });

    auto* pathLabel = new QLabel(QStringLiteral("examples/demo-module.bsl"), moduleTab_);
    pathLabel->setStyleSheet(QStringLiteral("color: #666;"));

    toolbar->addWidget(runButton);
    toolbar->addWidget(checkButton);
    toolbar->addStretch();
    toolbar->addWidget(pathLabel);

    editor_ = new QPlainTextEdit(moduleTab_);
    QFont editorFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    editorFont.setPointSize(11);
    editor_->setFont(editorFont);
    editor_->setTabStopDistance(QFontMetricsF(editorFont).horizontalAdvance(QLatin1Char(' ')) * 4);
    editor_->setLineWrapMode(QPlainTextEdit::NoWrap);
    (void)new BslHighlighter(editor_->document());

    moduleLayout->addLayout(toolbar);
    moduleLayout->addWidget(editor_);

    properties_ = new QTableWidget(0, 2, tabs_);
    properties_->setHorizontalHeaderLabels(
        {QStringLiteral("Свойство"), QStringLiteral("Значение")});
    properties_->horizontalHeader()->setStretchLastSection(true);
    properties_->verticalHeader()->setVisible(false);
    properties_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    properties_->setSelectionBehavior(QAbstractItemView::SelectRows);

    outputTab_ = new QWidget(tabs_);
    auto* outputLayout = new QVBoxLayout(outputTab_);
    output_ = new QPlainTextEdit(outputTab_);
    output_->setReadOnly(true);
    output_->setFont(editorFont);
    outputLayout->addWidget(output_);

    tabs_->addTab(moduleTab_, QStringLiteral("Модуль"));
    tabs_->addTab(properties_, QStringLiteral("Свойства"));
    tabs_->addTab(outputTab_, QStringLiteral("Сообщения"));

    splitter->addWidget(left);
    splitter->addWidget(tabs_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);

    setCentralWidget(splitter);

    connect(tree_, &QTreeWidget::itemSelectionChanged, this, [this] {
        QTreeWidgetItem* item = tree_->currentItem();
        if (cfReader_ != nullptr) {
            showCfProperties(item);
            return;
        }
        if (item == nullptr) {
            showProperties(-1);
            return;
        }
        const QVariant objectData = item->data(0, ObjectIndexRole);
        if (!objectData.isValid()) {
            showProperties(-1);
            return;
        }
        const QVariant attributeData = item->data(0, AttributeIndexRole);
        showProperties(objectData.toInt(), attributeData.isValid() ? attributeData.toInt() : -1);
    });

    connect(tree_, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem* item) {
        if (cfReader_ == nullptr || item == nullptr) {
            return;
        }
        if (item->data(0, NodeKindRole).toInt() != static_cast<int>(TreeNodeKind::Object) ||
            !item->data(0, CategoryIndexRole).isValid()) {
            return;
        }
        loadCfSections(item);
    });
}

void MainWindow::populateTree() {
    tree_->clear();
    tree_->setUpdatesEnabled(false);

    auto* root = new QTreeWidgetItem(tree_);
    root->setText(0, QStringLiteral("Конфигурация: ") + toQString(configuration_.name));
    root->setIcon(0, MetadataIcons::rootIcon());
    root->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Root));
    root->setToolTip(0, QStringLiteral("Демонстрационная конфигурация M0\nОбъектов: %1")
                            .arg(configuration_.objects.size()));
    QFont rootFont = root->font(0);
    rootFont.setBold(true);
    root->setFont(0, rootFont);
    root->setExpanded(true);

    const v8::metadata::ObjectKind kinds[] = {
        v8::metadata::ObjectKind::Catalog,
        v8::metadata::ObjectKind::Document,
        v8::metadata::ObjectKind::CommonModule,
        v8::metadata::ObjectKind::Enum,
    };

    for (const v8::metadata::ObjectKind kind : kinds) {
        int count = 0;
        for (const auto& object : configuration_.objects) {
            if (object.kind == kind) {
                ++count;
            }
        }
        if (count == 0) {
            continue;
        }

        auto* group = new QTreeWidgetItem(root);
        group->setText(0, QStringLiteral("%1 (%2)").arg(kindPlural(kind)).arg(count));
        group->setIcon(0, MetadataIcons::groupIcon());
        group->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Group));
        group->setToolTip(0, QStringLiteral("Вид объектов: %1").arg(objectKindLabel(kind)));
        QFont groupFont = group->font(0);
        groupFont.setBold(true);
        group->setFont(0, groupFont);
        group->setExpanded(true);

        for (int index = 0; index < static_cast<int>(configuration_.objects.size()); ++index) {
            const auto& object = configuration_.objects[static_cast<std::size_t>(index)];
            if (object.kind != kind) {
                continue;
            }

            const QString name = toQString(object.name);
            const QString synonym = toQString(object.synonym);
            auto* item = new QTreeWidgetItem(group);
            item->setText(0, synonym.isEmpty() ? name : synonym);
            item->setIcon(0, MetadataIcons::kindIcon(object.kind));
            item->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Object));
            item->setData(0, ObjectIndexRole, index);
            item->setToolTip(0, QStringLiteral("%1\nСиноним: %2\nВид: %3")
                                    .arg(name, synonym.isEmpty() ? QStringLiteral("—") : synonym,
                                         objectKindLabel(object.kind)));

            if (object.attributes.empty()) {
                continue;
            }

            auto* section = new QTreeWidgetItem(item);
            section->setText(
                0,
                QStringLiteral("Реквизиты (%1)").arg(static_cast<int>(object.attributes.size())));
            section->setIcon(0, MetadataIcons::icon(QStringLiteral("column")));
            section->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Section));
            section->setData(0, ObjectIndexRole, index);
            section->setToolTip(0, QStringLiteral("Реквизиты объекта «%1»").arg(name));

            for (int attributeIndex = 0;
                 attributeIndex < static_cast<int>(object.attributes.size()); ++attributeIndex) {
                const auto& attribute = object.attributes[static_cast<std::size_t>(attributeIndex)];
                auto* attributeItem = new QTreeWidgetItem(section);
                attributeItem->setText(
                    0, QStringLiteral("%1 (%2)").arg(toQString(attribute.name),
                                                     toQString(attribute.typeName)));
                attributeItem->setIcon(0, MetadataIcons::icon(QStringLiteral("column")));
                attributeItem->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Attribute));
                attributeItem->setData(0, ObjectIndexRole, index);
                attributeItem->setData(0, AttributeIndexRole, attributeIndex);
                attributeItem->setToolTip(
                    0, QStringLiteral("Реквизит «%1»\nТип: %2")
                           .arg(toQString(attribute.name), toQString(attribute.typeName)));
            }
        }
    }

    tree_->setUpdatesEnabled(true);
}

void MainWindow::openDatabase() {
    const QString path = QFileDialog::getOpenFileName(
        this, QStringLiteral("Открыть базу 1CD"), QString(),
        QStringLiteral("Файловые базы 1С (*.1CD *.1cd);;"
                       "Конфигурации (*.cf *.cfe *.epf *.erf);;Все файлы (*)"));
    if (path.isEmpty()) {
        return;
    }
    openPath(path);
}

bool MainWindow::openFile(const QString& path) {
    return openPath(path);
}

bool MainWindow::openPath(const QString& path) {
    std::u16string error;
    std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(std::filesystem::path(path.toStdU16String()), &error);
    if (reader == nullptr) {
        QMessageBox::warning(this, QStringLiteral("Не удалось открыть файл"), toQString(error));
        statusBar()->showMessage(
            QStringLiteral("Не удалось открыть %1").arg(QFileInfo(path).fileName()));
        return false;
    }

    cfReader_ = std::move(reader);
    cfPath_ = path;

    const v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    populateCfTree();
    showCfProperties(nullptr);

    output_->clear();
    for (const std::u16string& warning : configuration.warnings) {
        appendOutput(toQString(warning));
    }

    setWindowTitle(QStringLiteral("v8toolkit — Конфигуратор — %1").arg(QFileInfo(path).fileName()));
    tabs_->setCurrentWidget(properties_);
    statusBar()->showMessage(
        QStringLiteral("Открыто: %1 — %2, объектов: %3")
            .arg(QFileInfo(path).fileName(), toQString(configuration.formatLabel))
            .arg(static_cast<qulonglong>(configuration.objectCount())));
    return true;
}

void MainWindow::populateCfTree() {
    tree_->clear();
    if (cfReader_ == nullptr) {
        return;
    }
    tree_->setUpdatesEnabled(false);

    const v8::metadata::cf::Configuration& configuration = cfReader_->configuration();

    auto* root = new QTreeWidgetItem(tree_);
    root->setText(0, QStringLiteral("Конфигурация: ") + toQString(configuration.displayName()));
    root->setIcon(0, MetadataIcons::rootIcon());
    root->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Root));
    QString rootTip =
        QStringLiteral("Файл: %1\nФормат: %2").arg(cfPath_, toQString(configuration.formatLabel));
    if (!configuration.version.empty()) {
        rootTip += QStringLiteral("\nВерсия: ") + toQString(configuration.version);
    }
    rootTip += QStringLiteral("\nGUID: ") + toQString(configuration.configGuid);
    rootTip +=
        QStringLiteral("\nОбъектов: %1").arg(static_cast<qulonglong>(configuration.objectCount()));
    root->setToolTip(0, rootTip);
    QFont rootFont = root->font(0);
    rootFont.setBold(true);
    root->setFont(0, rootFont);
    root->setExpanded(true);

    for (int categoryIndex = 0; categoryIndex < static_cast<int>(configuration.categories.size());
         ++categoryIndex) {
        const v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
        if (category.isEmpty()) {
            continue;
        }

        auto* group = new QTreeWidgetItem(root);
        group->setText(0, QStringLiteral("%1 (%2)")
                              .arg(toQString(category.title))
                              .arg(static_cast<int>(category.objects.size())));
        group->setIcon(0, MetadataIcons::icon(cfCategoryIconName(category)));
        group->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Category));
        group->setData(0, CategoryIndexRole, categoryIndex);
        group->setToolTip(0, QStringLiteral("Вид объектов: %1").arg(toQString(category.typeTitle)));
        QFont groupFont = group->font(0);
        groupFont.setBold(true);
        group->setFont(0, groupFont);

        const QIcon objectIcon = MetadataIcons::icon(cfCategoryIconName(category));
        for (int objectIndex = 0; objectIndex < static_cast<int>(category.objects.size());
             ++objectIndex) {
            const v8::metadata::cf::Object& object = category.objects[objectIndex];
            QString text = toQString(object.displayName());
            if (!object.synonym.empty() && object.synonym != object.name) {
                text += QStringLiteral(" — ") + toQString(object.synonym);
            }
            if (!object.elementFound) {
                text += QStringLiteral("  [нет в базе]");
            }

            auto* item = new QTreeWidgetItem(group);
            item->setText(0, text);
            item->setIcon(0, objectIcon);
            item->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Object));
            item->setData(0, CategoryIndexRole, categoryIndex);
            item->setData(0, ObjectIndexRole, objectIndex);
            if (v8::metadata::cf::hasComposition(category.guid)) {
                // A placeholder gives the item an expander before its
                // composition has been read; loadCfSections() replaces it.
                new QTreeWidgetItem(item);
            }
            QString tip = QStringLiteral("%1\nВид: %2\nGUID: %3")
                              .arg(toQString(object.name), toQString(object.typeTitle),
                                   toQString(object.guid));
            if (!object.comment.empty()) {
                tip += QStringLiteral("\nКомментарий: ") + toQString(object.comment);
            }
            item->setToolTip(0, tip);
        }
    }

    tree_->setUpdatesEnabled(true);
    tree_->setCurrentItem(root);
}

void MainWindow::loadCfSections(QTreeWidgetItem* item) {
    if (cfReader_ == nullptr || item == nullptr) {
        return;
    }
    if (item->data(0, SectionsLoadedRole).toBool()) {
        return;
    }

    const QVariant categoryData = item->data(0, CategoryIndexRole);
    const QVariant objectData = item->data(0, ObjectIndexRole);
    if (!categoryData.isValid() || !objectData.isValid()) {
        return;
    }

    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    const int categoryIndex = categoryData.toInt();
    const int objectIndex = objectData.toInt();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        return;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        return;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];
    item->setData(0, SectionsLoadedRole, true);

    // Remove the placeholder that made the item expandable.
    while (item->childCount() > 0) {
        delete item->takeChild(0);
    }

    if (!cfReader_->loadSections(object)) {
        auto* failed = new QTreeWidgetItem(item);
        failed->setText(0, QStringLiteral("Не удалось прочитать состав"));
        return;
    }

    for (int sectionIndex = 0; sectionIndex < static_cast<int>(object.sections.size());
         ++sectionIndex) {
        v8::metadata::cf::Section& section = object.sections[sectionIndex];
        if (section.isEmpty()) {
            continue;
        }

        auto* sectionItem = new QTreeWidgetItem(item);
        sectionItem->setText(0, QStringLiteral("%1 (%2)")
                                    .arg(toQString(section.title))
                                    .arg(static_cast<int>(section.entries.size())));
        sectionItem->setIcon(0, MetadataIcons::icon(cfSectionIconName(section.kind)));
        sectionItem->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Section));
        sectionItem->setData(0, CategoryIndexRole, categoryIndex);
        sectionItem->setData(0, ObjectIndexRole, objectIndex);
        sectionItem->setData(0, SectionIndexRole, sectionIndex);
        sectionItem->setToolTip(
            0, QStringLiteral("%1 объекта «%2»")
                   .arg(toQString(section.title), toQString(object.displayName())));

        for (int entryIndex = 0; entryIndex < static_cast<int>(section.entries.size());
             ++entryIndex) {
            const v8::metadata::cf::Entry& entry = section.entries[entryIndex];
            auto* entryItem = new QTreeWidgetItem(sectionItem);
            entryItem->setText(0, cfEntryLabel(entry));
            entryItem->setIcon(0, MetadataIcons::icon(cfSectionIconName(section.kind)));
            entryItem->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Attribute));
            entryItem->setData(0, CategoryIndexRole, categoryIndex);
            entryItem->setData(0, ObjectIndexRole, objectIndex);
            entryItem->setData(0, SectionIndexRole, sectionIndex);
            entryItem->setData(0, EntryIndexRole, entryIndex);

            for (int childIndex = 0; childIndex < static_cast<int>(entry.children.size());
                 ++childIndex) {
                const v8::metadata::cf::Entry& child = entry.children[childIndex];
                auto* childItem = new QTreeWidgetItem(entryItem);
                childItem->setText(0, cfEntryLabel(child));
                childItem->setIcon(0, MetadataIcons::icon(QStringLiteral("column")));
                childItem->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Attribute));
                childItem->setData(0, CategoryIndexRole, categoryIndex);
                childItem->setData(0, ObjectIndexRole, objectIndex);
                childItem->setData(0, SectionIndexRole, sectionIndex);
                childItem->setData(0, EntryIndexRole, entryIndex);
                childItem->setData(0, ChildEntryIndexRole, childIndex);
            }
        }
    }

    if (item->childCount() == 0) {
        auto* empty = new QTreeWidgetItem(item);
        empty->setText(0, QStringLiteral("Состав не описан в конфигурации"));
    }
}

void MainWindow::loadDemoModule() {
    const QString path = QString::fromUtf8(V8_EXAMPLE_DIR) + QStringLiteral("/demo-module.bsl");
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
        editor_->setPlainText(QString::fromUtf8(file.readAll()));
        return;
    }
    editor_->setPlainText(QStringLiteral("// Не удалось прочитать examples/demo-module.bsl\n"
                                         "Сообщить(\"Привет из встроенного примера!\");\n"));
}

void MainWindow::runModule() {
    output_->clear();
    tabs_->setCurrentWidget(outputTab_);

    const std::u16string source = editor_->toPlainText().toStdU16String();
    v8::base::DiagnosticSink diagnostics;
    const std::unique_ptr<v8::bsl::Module> module = v8::bsl::parseModule(source, diagnostics);
    if (module == nullptr) {
        for (const v8::base::Diagnostic& diagnostic : diagnostics.diagnostics()) {
            appendOutput(toQString(v8::base::formatDiagnostic(diagnostic)));
        }
        statusBar()->showMessage(QStringLiteral("Ошибка синтаксиса"));
        return;
    }

    v8::bsl::Interpreter interpreter;
    interpreter.setOutput(
        [this](const std::u16string& message) { appendOutput(toQString(message)); });

    const v8::bsl::RunResult result = interpreter.run(*module);
    if (!result.success) {
        appendOutput(QStringLiteral("Ошибка: ") + toQString(result.error));
        statusBar()->showMessage(QStringLiteral("Ошибка выполнения"));
        return;
    }
    appendOutput(QStringLiteral("— Модуль выполнен без ошибок —"));
    statusBar()->showMessage(QStringLiteral("Готово"));
}

void MainWindow::checkModule() {
    tabs_->setCurrentWidget(outputTab_);
    output_->clear();

    const std::u16string source = editor_->toPlainText().toStdU16String();
    v8::base::DiagnosticSink diagnostics;
    const std::unique_ptr<v8::bsl::Module> module = v8::bsl::parseModule(source, diagnostics);
    if (module == nullptr) {
        for (const v8::base::Diagnostic& diagnostic : diagnostics.diagnostics()) {
            appendOutput(toQString(v8::base::formatDiagnostic(diagnostic)));
        }
        statusBar()->showMessage(QStringLiteral("Найдены ошибки"));
        return;
    }
    appendOutput(QStringLiteral("Синтаксис корректен."));
    statusBar()->showMessage(QStringLiteral("Проверка завершена"));
}

void MainWindow::showProperties(int objectIndex, int attributeIndex) {
    properties_->setRowCount(0);

    const auto addRow = [this](const QString& name, const QString& value) {
        const int row = properties_->rowCount();
        properties_->insertRow(row);
        properties_->setItem(row, 0, new QTableWidgetItem(name));
        properties_->setItem(row, 1, new QTableWidgetItem(value));
    };

    if (objectIndex < 0 || objectIndex >= static_cast<int>(configuration_.objects.size())) {
        addRow(QStringLiteral("Объект"), QStringLiteral("не выбран"));
        return;
    }

    const auto& object = configuration_.objects[static_cast<std::size_t>(objectIndex)];
    addRow(QStringLiteral("Имя"), toQString(object.name));
    addRow(QStringLiteral("Синоним"), toQString(object.synonym));
    addRow(QStringLiteral("Вид"), objectKindLabel(object.kind));
    addRow(QStringLiteral("UUID"), toQString(object.id.toString()));

    QStringList attributes;
    for (const auto& attribute : object.attributes) {
        attributes << QStringLiteral("%1 (%2)").arg(toQString(attribute.name),
                                                    toQString(attribute.typeName));
    }
    addRow(QStringLiteral("Реквизиты"),
           attributes.isEmpty() ? QStringLiteral("—") : attributes.join(QStringLiteral(", ")));

    if (attributeIndex >= 0 && attributeIndex < static_cast<int>(object.attributes.size())) {
        const auto& attribute = object.attributes[static_cast<std::size_t>(attributeIndex)];
        addRow(QStringLiteral("Выбранный реквизит"), toQString(attribute.name));
        addRow(QStringLiteral("Тип реквизита"), toQString(attribute.typeName));
    }
}

void MainWindow::showCfProperties(QTreeWidgetItem* item) {
    properties_->setRowCount(0);
    if (cfReader_ == nullptr) {
        return;
    }

    const auto addRow = [this](const QString& name, const QString& value) {
        const int row = properties_->rowCount();
        properties_->insertRow(row);
        properties_->setItem(row, 0, new QTableWidgetItem(name));
        properties_->setItem(row, 1, new QTableWidgetItem(value));
    };

    v8::metadata::cf::Configuration& configuration = cfReader_->configuration();
    int categoryCount = 0;
    for (const v8::metadata::cf::Category& category : configuration.categories) {
        if (!category.isEmpty()) {
            ++categoryCount;
        }
    }

    const auto addConfigurationRows = [&] {
        addRow(QStringLiteral("Файл"), cfPath_);
        addRow(QStringLiteral("Вид"), toQString(configuration.kindTitle));
        addRow(QStringLiteral("Формат"), toQString(configuration.formatLabel));
        addRow(QStringLiteral("Имя"), toQString(configuration.displayName()));
        if (!configuration.synonym.empty()) {
            addRow(QStringLiteral("Синоним"), toQString(configuration.synonym));
        }
        if (!configuration.version.empty()) {
            addRow(QStringLiteral("Версия"), toQString(configuration.version));
        }
        addRow(QStringLiteral("GUID"), toQString(configuration.configGuid));
        addRow(QStringLiteral("Объектов"),
               QString::number(static_cast<qulonglong>(configuration.objectCount())));
        addRow(QStringLiteral("Категорий"), QString::number(categoryCount));
        addRow(QStringLiteral("Размер"),
               QLocale().formattedDataSize(static_cast<qint64>(configuration.fileSize)));
    };

    const int kind = item == nullptr ? static_cast<int>(TreeNodeKind::Root)
                                     : item->data(0, NodeKindRole).toInt();
    const QVariant categoryData = item == nullptr ? QVariant() : item->data(0, CategoryIndexRole);
    if (kind == static_cast<int>(TreeNodeKind::Root) || !categoryData.isValid()) {
        addConfigurationRows();
        return;
    }

    const int categoryIndex = categoryData.toInt();
    if (categoryIndex < 0 || categoryIndex >= static_cast<int>(configuration.categories.size())) {
        addConfigurationRows();
        return;
    }
    v8::metadata::cf::Category& category = configuration.categories[categoryIndex];

    if (kind == static_cast<int>(TreeNodeKind::Category)) {
        addRow(QStringLiteral("Коллекция"), toQString(category.title));
        addRow(QStringLiteral("Вид объектов"), toQString(category.typeTitle));
        addRow(QStringLiteral("Объектов"),
               QString::number(static_cast<qulonglong>(category.objects.size())));
        addRow(QStringLiteral("GUID коллекции"), toQString(category.guid));
        return;
    }

    const QVariant objectData = item->data(0, ObjectIndexRole);
    if (!objectData.isValid()) {
        addConfigurationRows();
        return;
    }
    const int objectIndex = objectData.toInt();
    if (objectIndex < 0 || objectIndex >= static_cast<int>(category.objects.size())) {
        addConfigurationRows();
        return;
    }
    v8::metadata::cf::Object& object = category.objects[objectIndex];

    if (kind == static_cast<int>(TreeNodeKind::Object)) {
        cfReader_->loadSections(object);
        addRow(QStringLiteral("Имя"), toQString(object.name));
        if (!object.synonym.empty()) {
            addRow(QStringLiteral("Синоним"), toQString(object.synonym));
        }
        if (!object.comment.empty()) {
            addRow(QStringLiteral("Комментарий"), toQString(object.comment));
        }
        addRow(QStringLiteral("Вид"), toQString(object.typeTitle));
        addRow(QStringLiteral("Коллекция"), toQString(object.categoryTitle));
        addRow(QStringLiteral("GUID"), toQString(object.guid));
        addRow(QStringLiteral("Элемент в файле"),
               toQString(object.elementFound ? object.elementName : u"не найден"));

        QStringList composition;
        for (const v8::metadata::cf::Section& section : object.sections) {
            if (section.isEmpty()) {
                continue;
            }
            composition << QStringLiteral("%1 (%2)")
                               .arg(toQString(section.title))
                               .arg(static_cast<int>(section.entries.size()));
        }
        addRow(QStringLiteral("Состав"), composition.isEmpty()
                                             ? QStringLiteral("—")
                                             : composition.join(QStringLiteral(", ")));
        addRow(QStringLiteral("Модули"), QStringLiteral("не извлекаются (M1)"));
        return;
    }

    const QVariant sectionData = item->data(0, SectionIndexRole);
    if (!sectionData.isValid()) {
        addConfigurationRows();
        return;
    }
    const int sectionIndex = sectionData.toInt();
    if (sectionIndex < 0 || sectionIndex >= static_cast<int>(object.sections.size())) {
        addConfigurationRows();
        return;
    }
    const v8::metadata::cf::Section& section = object.sections[sectionIndex];

    if (kind == static_cast<int>(TreeNodeKind::Section)) {
        addRow(QStringLiteral("Раздел"), toQString(section.title));
        addRow(QStringLiteral("Объект"), toQString(object.displayName()));
        addRow(QStringLiteral("Элементов"),
               QString::number(static_cast<qulonglong>(section.entries.size())));
        return;
    }

    const QVariant entryData = item->data(0, EntryIndexRole);
    if (!entryData.isValid()) {
        return;
    }
    const int entryIndex = entryData.toInt();
    if (entryIndex < 0 || entryIndex >= static_cast<int>(section.entries.size())) {
        return;
    }
    const v8::metadata::cf::Entry* entry = &section.entries[entryIndex];
    const QVariant childData = item->data(0, ChildEntryIndexRole);
    if (childData.isValid()) {
        const int childIndex = childData.toInt();
        if (childIndex >= 0 && childIndex < static_cast<int>(entry->children.size())) {
            entry = &entry->children[childIndex];
        }
    }

    addRow(QStringLiteral("Название"), toQString(entry->displayName()));
    if (!entry->synonym.empty()) {
        addRow(QStringLiteral("Синоним"), toQString(entry->synonym));
    }
    if (!entry->comment.empty()) {
        addRow(QStringLiteral("Комментарий"), toQString(entry->comment));
    }
    if (!entry->typeTitle.empty()) {
        addRow(QStringLiteral("Вид элемента"), toQString(entry->typeTitle));
    }
    if (!entry->typeText.empty()) {
        addRow(QStringLiteral("Тип значения"), toQString(entry->typeText));
    }
    if (entry->fillChecking >= 0) {
        addRow(QStringLiteral("Проверка заполнения"), fillCheckingText(entry->fillChecking));
    }
    addRow(QStringLiteral("Раздел"), toQString(section.title));
    addRow(QStringLiteral("Объект"), toQString(object.displayName()));
    addRow(QStringLiteral("GUID"), toQString(entry->guid));
}

void MainWindow::appendOutput(const QString& text) {
    output_->appendPlainText(text);
}
