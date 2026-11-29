#include "main_window.h"

#include <QAction>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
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
};

enum class TreeNodeKind {
    Root,
    Group,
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
            section->setText(0, QStringLiteral("Реквизиты (%1)")
                                    .arg(static_cast<int>(object.attributes.size())));
            section->setIcon(0, MetadataIcons::icon(QStringLiteral("column")));
            section->setData(0, NodeKindRole, static_cast<int>(TreeNodeKind::Section));
            section->setData(0, ObjectIndexRole, index);
            section->setToolTip(0, QStringLiteral("Реквизиты объекта «%1»").arg(name));

            for (int attributeIndex = 0;
                 attributeIndex < static_cast<int>(object.attributes.size()); ++attributeIndex) {
                const auto& attribute = object.attributes[static_cast<std::size_t>(attributeIndex)];
                auto* attributeItem = new QTreeWidgetItem(section);
                attributeItem->setText(0, QStringLiteral("%1 (%2)")
                                              .arg(toQString(attribute.name),
                                                   toQString(attribute.typeName)));
                attributeItem->setIcon(0, MetadataIcons::icon(QStringLiteral("column")));
                attributeItem->setData(0, NodeKindRole,
                                       static_cast<int>(TreeNodeKind::Attribute));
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

void MainWindow::appendOutput(const QString& text) {
    output_->appendPlainText(text);
}
