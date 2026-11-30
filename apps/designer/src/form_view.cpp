#include "form_view.h"

#include <algorithm>
#include <functional>

#include <QAbstractItemView>
#include <QBoxLayout>
#include <QCheckBox>
#include <QDateEdit>
#include <QFont>
#include <QFontDatabase>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSplitter>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include "bsl_highlighter.h"
#include "formui/form_style.h"

namespace {

QString toQString(const std::u16string& text) {
    return QString::fromStdU16String(text);
}

/// Подпись элемента: собственный заголовок из формы, иначе имя.  В форме
/// заголовок часто не заполнен, но имя у элемента есть всегда.
QString itemLabel(const v8::form::Item& item) {
    if (!item.title.empty()) {
        return toQString(item.title);
    }
    if (!item.name.empty()) {
        return toQString(item.name);
    }
    return QStringLiteral("(без имени)");
}

QString itemKindLabel(const v8::form::Item& item) {
    if (item.type == v8::form::ItemType::Group) {
        return toQString(v8::form::groupKindTitle(item.groupKind));
    }
    if (item.type == v8::form::ItemType::Field) {
        return toQString(v8::form::fieldKindTitle(item.fieldKind));
    }
    return toQString(v8::form::itemTypeTitle(item.type));
}

bool isCommandBar(const v8::form::Item& item) {
    return item.type == v8::form::ItemType::AutoCommandBar ||
           (item.type == v8::form::ItemType::Group &&
            (item.groupKind == 9 || item.groupKind == 6));
}

bool isPages(const v8::form::Item& item) {
    // 3 — группа-страницы, 4 — одна страница внутри неё; вкладки строятся
    // только по группе, иначе страница превращалась бы в отдельный QTabWidget.
    return item.type == v8::form::ItemType::Group && item.groupKind == 3;
}

/// Служебные узлы формы: контекстное меню, расширенная подсказка,
/// автоматическая командная панель и декорация без заголовка.  Конфигуратор
/// 1С их в макете не показывает; в дереве они тоже только мешают (подход и
/// список имён — как в FormView из qtv8reader).
bool isServiceItem(const v8::form::Item& item) {
    if (item.type == v8::form::ItemType::AutoCommandBar) {
        return true;
    }
    if (item.type == v8::form::ItemType::Group && item.groupKind == 8) {
        return true;
    }
    if (item.name.find(u"КонтекстноеМеню") != std::u16string::npos) {
        return true;
    }
    const auto endsWith = [](const std::u16string& text, std::u16string_view suffix) {
        return text.size() >= suffix.size() &&
               text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    if (endsWith(item.name, u"РасширеннаяПодсказка") || endsWith(item.name, u"ExtendedTooltip")) {
        return true;
    }
    return item.type == v8::form::ItemType::Decoration && item.title.empty();
}

/// Подпись колонки таблицы: собственный заголовок поля, а при его отсутствии —
/// имя без префикса таблицы («ТабличнаяЧасть1Реквизит1» → «Реквизит1»).
QString tableColumnLabel(const v8::form::Item& table, const v8::form::Item& column) {
    if (!column.title.empty()) {
        return toQString(column.title);
    }
    QString name = toQString(column.name);
    const QString prefix = toQString(table.name);
    if (!prefix.isEmpty() && name.startsWith(prefix) && name.size() > prefix.size()) {
        name = name.mid(prefix.size());
        if (name.startsWith(QLatin1Char('_'))) {
            name = name.mid(1);
        }
    }
    return name.isEmpty() ? QStringLiteral("Колонка") : name;
}

} // namespace

FormView::FormView(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(12, 10, 12, 10);

    header_ = new QLabel(this);
    header_->setFont(v8::formui::style::font(20, true));
    header_->setStyleSheet(QStringLiteral("color: ") + v8::formui::style::kHeading.name());
    header_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    hint_ = new QLabel(this);
    hint_->setStyleSheet(QStringLiteral("color: ") + v8::formui::style::kMuted.name());
    hint_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    tabs_ = new QTabWidget(this);

    auto* formPage = new QWidget(tabs_);
    auto* formLayout = new QVBoxLayout(formPage);
    formLayout->setContentsMargins(0, 0, 0, 0);

    auto* splitter = new QSplitter(Qt::Horizontal, formPage);
    tree_ = new QTreeWidget(splitter);
    tree_->setHeaderLabels({QStringLiteral("Элемент"), QStringLiteral("Вид")});
    tree_->setColumnWidth(0, 200);
    tree_->header()->setStretchLastSection(true);
    tree_->setMinimumWidth(300);
    tree_->setRootIsDecorated(true);
    tree_->setUniformRowHeights(true);
    tree_->setAlternatingRowColors(true);

    previewArea_ = new QScrollArea(splitter);
    previewArea_->setWidgetResizable(true);
    previewArea_->setFrameShape(QFrame::NoFrame);

    splitter->addWidget(tree_);
    splitter->addWidget(previewArea_);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({320, 720});
    formLayout->addWidget(splitter);
    tabs_->addTab(formPage, QStringLiteral("Форма"));

    auto* attributesPage = new QWidget(tabs_);
    auto* attributesLayout = new QVBoxLayout(attributesPage);
    attributesLayout->setContentsMargins(0, 0, 0, 0);
    attributes_ = new QTableWidget(0, 3, attributesPage);
    attributes_->setHorizontalHeaderLabels(
        {QStringLiteral("Реквизит"), QStringLiteral("Синоним"), QStringLiteral("Тип")});
    attributes_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    attributes_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    attributes_->horizontalHeader()->setStretchLastSection(true);
    attributes_->verticalHeader()->setVisible(false);
    attributes_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    attributesLayout->addWidget(attributes_);
    tabs_->addTab(attributesPage, QStringLiteral("Реквизиты"));

    auto* commandsPage = new QWidget(tabs_);
    auto* commandsLayout = new QVBoxLayout(commandsPage);
    commandsLayout->setContentsMargins(0, 0, 0, 0);
    commands_ = new QTableWidget(0, 2, commandsPage);
    commands_->setHorizontalHeaderLabels({QStringLiteral("Команда"), QStringLiteral("Синоним")});
    commands_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    commands_->horizontalHeader()->setStretchLastSection(true);
    commands_->verticalHeader()->setVisible(false);
    commands_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    commandsLayout->addWidget(commands_);
    tabs_->addTab(commandsPage, QStringLiteral("Команды"));

    auto* modulePage = new QWidget(tabs_);
    auto* moduleLayout = new QVBoxLayout(modulePage);
    moduleLayout->setContentsMargins(0, 0, 0, 0);
    module_ = new QPlainTextEdit(modulePage);
    QFont moduleFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    moduleFont.setPointSize(11);
    module_->setFont(moduleFont);
    module_->setLineWrapMode(QPlainTextEdit::NoWrap);
    module_->setReadOnly(true);
    (void)new BslHighlighter(module_->document());
    moduleLayout->addWidget(module_);
    tabs_->addTab(modulePage, QStringLiteral("Модуль"));

    layout->addWidget(header_);
    layout->addWidget(hint_);
    layout->addWidget(tabs_, 1);
}

void FormView::setForm(const v8::form::Form& form, const QString& title,
                       const QString& elementName) {
    form_ = form;
    title_ = title;
    elementName_ = elementName;

    header_->setText(title_);
    if (!form_.title.empty() && toQString(form_.title) != title_) {
        // Форма с собственным заголовком: имя вкладки — имя формы, а в
        // заголовке окна 1С показывает её Title.
        header_->setText(title_ + QStringLiteral(" — ") + toQString(form_.title));
    }
    QString hint = QStringLiteral("Только чтение · управляемая форма из базы");
    if (!elementName_.isEmpty()) {
        hint += QStringLiteral(" · элемент ") + elementName_;
    }
    if (form_.formatVersion > 0) {
        hint += QStringLiteral(" · версия формы %1").arg(form_.formatVersion);
    }
    hint_->setText(hint);

    fillTree();
    fillPreview();
    fillAttributes();
    fillCommands();
    fillModule();

    tabs_->setTabText(1, QStringLiteral("Реквизиты (%1)").arg(attributes_->rowCount()));
    tabs_->setTabText(2, QStringLiteral("Команды (%1)").arg(commands_->rowCount()));
}

void FormView::refreshAppearance() {
    if (header_ != nullptr) {
        header_->setStyleSheet(QStringLiteral("color: ") + v8::formui::style::kHeading.name());
    }
    if (hint_ != nullptr) {
        hint_->setStyleSheet(QStringLiteral("color: ") + v8::formui::style::kMuted.name());
    }
    fillPreview();
    update();
}

void FormView::fillTree() {
    tree_->clear();
    for (const v8::form::Item& item : form_.items) {
        if (!isServiceItem(item)) {
            addTreeItem(nullptr, item);
        }
    }
    tree_->expandAll();
}

void FormView::addTreeItem(QTreeWidgetItem* parent, const v8::form::Item& item) {
    auto* node = parent == nullptr ? new QTreeWidgetItem(tree_) : new QTreeWidgetItem(parent);
    node->setText(0, itemLabel(item));
    node->setText(1, itemKindLabel(item));

    if (!item.visible) {
        const QBrush grey = palette().mid();
        node->setForeground(0, grey);
        node->setForeground(1, grey);
        node->setText(1, node->text(1) + QStringLiteral(" · скрыт"));
    }
    QString tip;
    if (!item.name.empty()) {
        tip = QStringLiteral("Имя: ") + toQString(item.name);
    }
    if (!item.tooltip.empty()) {
        if (!tip.isEmpty()) {
            tip += QLatin1Char('\n');
        }
        tip += toQString(item.tooltip);
    }
    if (!tip.isEmpty()) {
        node->setToolTip(0, tip);
    }
    for (const v8::form::Item& child : item.children) {
        if (!isServiceItem(child)) {
            addTreeItem(node, child);
        }
    }
}

void FormView::fillPreview() {
    if (previewLayout_ != nullptr) {
        QLayoutItem* item = nullptr;
        while ((item = previewLayout_->takeAt(0)) != nullptr) {
            if (QWidget* widget = item->widget()) {
                widget->deleteLater();
            }
            delete item;
        }
    }
    if (previewContent_ == nullptr) {
        previewContent_ = new QWidget(previewArea_);
        previewLayout_ = new QVBoxLayout(previewContent_);
        previewLayout_->setContentsMargins(16, 12, 16, 16);
        previewLayout_->setSpacing(8);
        previewArea_->setWidget(previewContent_);
    }

    addItemsToLayout(previewLayout_, form_.items);
    if (previewLayout_->count() == 0) {
        auto* empty = new QLabel(QStringLiteral("В форме нет видимых элементов."), previewContent_);
        empty->setStyleSheet(QStringLiteral("color: ") + v8::formui::style::kMuted.name());
        previewLayout_->addWidget(empty);
    }
    previewLayout_->addStretch(1);
}

void FormView::addItemsToLayout(QVBoxLayout* layout,
                                const std::vector<v8::form::Item>& items) {
    for (const v8::form::Item& item : items) {
        if (!item.visible) {
            continue;
        }
        QWidget* widget = buildItemWidget(item);
        if (widget != nullptr) {
            layout->addWidget(widget);
        }
    }
}

QWidget* FormView::buildItemWidget(const v8::form::Item& item) {
    if (isServiceItem(item)) {
        return nullptr;
    }
    // Кнопки стандартных команд платформы («История изменений», «Создать»)
    // хранятся без собственного заголовка: без расшифровки команд 1С их
    // подпись — только техническое имя, и в макете она была бы мусором.
    if (item.type == v8::form::ItemType::Button && item.title.empty()) {
        return nullptr;
    }
    switch (item.type) {
    case v8::form::ItemType::Group:
        return buildGroupWidget(item);
    case v8::form::ItemType::Field:
    case v8::form::ItemType::Column:
        return buildFieldWidget(item);
    case v8::form::ItemType::Button:
        return buildButtonWidget(item);
    case v8::form::ItemType::Table:
        return buildTableWidget(item);
    case v8::form::ItemType::Decoration:
        return buildDecorationWidget(item);
    case v8::form::ItemType::AutoCommandBar:
    case v8::form::ItemType::Search:
    case v8::form::ItemType::Other:
        return nullptr;
    }
    return nullptr;
}

QWidget* FormView::buildGroupWidget(const v8::form::Item& item) {
    if (isPages(item)) {
        auto* tabs = new QTabWidget(previewContent_);
        for (const v8::form::Item& page : item.children) {
            if (!page.visible) {
                continue;
            }
            auto* pageWidget = new QWidget(tabs);
            auto* pageLayout = new QVBoxLayout(pageWidget);
            pageLayout->setContentsMargins(10, 10, 10, 10);
            addItemsToLayout(pageLayout, page.children);
            pageLayout->addStretch(1);
            const QString pageTitle =
                !page.title.empty() ? toQString(page.title)
                                    : (!page.name.empty() ? toQString(page.name)
                                                          : QStringLiteral("Страница"));
            tabs->addTab(pageWidget, pageTitle);
        }
        if (tabs->count() == 0) {
            delete tabs;
            return nullptr;
        }
        return tabs;
    }

    if (isCommandBar(item)) {
        auto* bar = new QFrame(previewContent_);
        bar->setFrameShape(QFrame::StyledPanel);
        auto* barLayout = new QHBoxLayout(bar);
        barLayout->setContentsMargins(4, 2, 4, 2);
        barLayout->setSpacing(4);
        for (const v8::form::Item& child : item.children) {
            if (!child.visible) {
                continue;
            }
            if (child.type == v8::form::ItemType::Button) {
                if (child.title.empty()) {
                    continue;
                }
                auto* button = new QPushButton(itemLabel(child), bar);
                button->setFlat(true);
                button->setAutoDefault(false);
                barLayout->addWidget(button);
            } else {
                QWidget* widget = buildItemWidget(child);
                if (widget != nullptr) {
                    barLayout->addWidget(widget);
                }
            }
        }
        barLayout->addStretch(1);
        if (item.children.empty()) {
            delete bar;
            return nullptr;
        }
        return bar;
    }

    // Обычная группа: заголовок, рамка и элементы внутри.  Ориентация
    // 1 — горизонтальная, во всех остальных случаях — вертикальная, как
    // показывает форма сама (FormView в qtv8reader делает так же).
    QWidget* container = nullptr;
    QVBoxLayout* outer = nullptr;
    if (item.showTitle && !item.title.empty() &&
        item.representation != v8::form::GroupRepresentation::None) {
        auto* box = new QGroupBox(toQString(item.title), previewContent_);
        container = box;
        outer = new QVBoxLayout(box);
    } else {
        auto* frame = new QFrame(previewContent_);
        if (item.representation == v8::form::GroupRepresentation::Strong ||
            item.representation == v8::form::GroupRepresentation::Normal) {
            frame->setFrameShape(QFrame::StyledPanel);
        } else {
            frame->setFrameShape(QFrame::NoFrame);
        }
        container = frame;
        outer = new QVBoxLayout(frame);
    }
    outer->setContentsMargins(8, 6, 8, 6);
    outer->setSpacing(6);

    if (item.showTitle && !item.title.empty() &&
        item.representation == v8::form::GroupRepresentation::None) {
        auto* title = new QLabel(toQString(item.title), container);
        QFont titleFont = title->font();
        titleFont.setBold(true);
        title->setFont(titleFont);
        outer->addWidget(title);
    }

    bool hasChildren = false;
    if (item.orientation == 1) {
        auto* row = new QHBoxLayout();
        row->setSpacing(8);
        for (const v8::form::Item& child : item.children) {
            if (!child.visible) {
                continue;
            }
            QWidget* widget = buildItemWidget(child);
            if (widget != nullptr) {
                row->addWidget(widget);
                hasChildren = true;
            }
        }
        row->addStretch(1);
        outer->addLayout(row);
    } else {
        for (const v8::form::Item& child : item.children) {
            if (!child.visible) {
                continue;
            }
            QWidget* widget = buildItemWidget(child);
            if (widget != nullptr) {
                outer->addWidget(widget);
                hasChildren = true;
            }
        }
    }
    if (!hasChildren && item.title.empty()) {
        delete container;
        return nullptr;
    }
    return container;
}

QWidget* FormView::buildFieldWidget(const v8::form::Item& item) {
    const QString caption = itemLabel(item);
    QWidget* editor = nullptr;
    switch (item.fieldKind) {
    case v8::form::FieldKind::Label: {
        auto* label = new QLabel(caption, previewContent_);
        label->setWordWrap(true);
        return label;
    }
    case v8::form::FieldKind::CheckBox: {
        auto* check = new QCheckBox(caption, previewContent_);
        return check;
    }
    case v8::form::FieldKind::RadioButton: {
        auto* group = new QWidget(previewContent_);
        auto* layout = new QVBoxLayout(group);
        layout->setContentsMargins(0, 0, 0, 0);
        if (item.choiceItems.empty()) {
            layout->addWidget(new QRadioButton(caption, group));
        } else {
            for (std::size_t i = 0; i < item.choiceItems.size(); ++i) {
                auto* radio = new QRadioButton(toQString(item.choiceItems[i]), group);
                if (i == 0) {
                    radio->setChecked(true);
                }
                layout->addWidget(radio);
            }
        }
        return group;
    }
    case v8::form::FieldKind::Calendar: {
        auto* date = new QDateEdit(previewContent_);
        date->setDisplayFormat(QStringLiteral("dd.MM.yyyy"));
        date->setEnabled(false);
        return date;
    }
    case v8::form::FieldKind::Picture: {
        auto* picture = new QLabel(QStringLiteral("картинка"), previewContent_);
        picture->setAlignment(Qt::AlignCenter);
        picture->setFrameShape(QFrame::StyledPanel);
        picture->setMinimumSize(64, 48);
        return picture;
    }
    case v8::form::FieldKind::Input:
    case v8::form::FieldKind::Unknown:
    case v8::form::FieldKind::SpreadSheetDocument:
    case v8::form::FieldKind::TextDocument:
    case v8::form::FieldKind::ProgressBar:
    case v8::form::FieldKind::TrackBar:
    case v8::form::FieldKind::Chart:
    case v8::form::FieldKind::GraphicalSchema:
    case v8::form::FieldKind::HTMLDocument:
    case v8::form::FieldKind::FormattedDocument:
    case v8::form::FieldKind::Planner:
    case v8::form::FieldKind::PDFDocument:
    default: {
        auto* input = new QLineEdit(previewContent_);
        input->setReadOnly(true);
        if (item.fieldKind != v8::form::FieldKind::Input &&
            item.fieldKind != v8::form::FieldKind::Unknown) {
            input->setPlaceholderText(toQString(v8::form::fieldKindTitle(item.fieldKind)));
        }
        int width = 220;
        if (item.widthUnits > 0) {
            width = std::clamp(item.widthUnits * 10, 80, 600);
        }
        input->setFixedWidth(width);
        editor = input;
        break;
    }
    }

    if (editor == nullptr) {
        return nullptr;
    }

    // Подпись поля: слева, сверху, справа или снизу от редактора.  Скрытая
    // подпись (TitleLocation=None) оставляет только редактор.
    if (item.titleLocation == v8::form::TitleLocation::None || caption.isEmpty()) {
        return editor;
    }

    auto* container = new QWidget(previewContent_);
    QBoxLayout* layout = nullptr;
    if (item.titleLocation == v8::form::TitleLocation::Top ||
        item.titleLocation == v8::form::TitleLocation::Bottom) {
        layout = new QVBoxLayout(container);
    } else {
        layout = new QHBoxLayout(container);
    }
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    auto* label = new QLabel(caption, container);
    label->setMinimumWidth(std::min(160, label->sizeHint().width()));

    const bool labelFirst = item.titleLocation != v8::form::TitleLocation::Right &&
                            item.titleLocation != v8::form::TitleLocation::Bottom;
    if (labelFirst) {
        layout->addWidget(label);
        layout->addWidget(editor);
    } else {
        layout->addWidget(editor);
        layout->addWidget(label);
    }
    if (item.titleLocation == v8::form::TitleLocation::Top ||
        item.titleLocation == v8::form::TitleLocation::Bottom) {
        layout->setAlignment(Qt::AlignLeft);
    } else {
        layout->addStretch(1);
    }
    return container;
}

QWidget* FormView::buildButtonWidget(const v8::form::Item& item) {
    auto* button = new QPushButton(itemLabel(item), previewContent_);
    button->setMinimumWidth(96);
    // Кнопка 1С занимает свою ширину, а не всю строку группы.
    button->setMaximumWidth(260);
    button->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    button->setAutoDefault(false);
    return button;
}

QWidget* FormView::buildTableWidget(const v8::form::Item& item) {
    QStringList headers;
    // Колонки таблицы — поля, в том числе вложенные в группу колонок
    // (ColumnGroup): 1С показывает их плоским заголовком таблицы, а сам
    // заголовок группы выше подписей колонок в макете не рисуется.
    const std::function<void(const v8::form::Item&)> collect =
        [&headers, &collect, &item](const v8::form::Item& node) {
            for (const v8::form::Item& child : node.children) {
                if (!child.visible || isServiceItem(child)) {
                    continue;
                }
                if (child.type == v8::form::ItemType::Field) {
                    headers << tableColumnLabel(item, child);
                } else if (child.type == v8::form::ItemType::Group) {
                    collect(child);
                }
            }
        };
    collect(item);
    if (headers.isEmpty()) {
        headers << QStringLiteral("Колонка 1") << QStringLiteral("Колонка 2");
    }

    auto* table = new QTableWidget(3, headers.size(), previewContent_);
    table->setHorizontalHeaderLabels(headers);
    table->verticalHeader()->setVisible(true);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setMinimumHeight(120);
    table->setMaximumHeight(180);
    for (int row = 0; row < table->rowCount(); ++row) {
        for (int column = 0; column < table->columnCount(); ++column) {
            table->setItem(row, column, new QTableWidgetItem(QString()));
        }
    }
    return table;
}

QWidget* FormView::buildDecorationWidget(const v8::form::Item& item) {
    const QString text = itemLabel(item);
    auto* label = new QLabel(text, previewContent_);
    label->setWordWrap(true);
    if (!item.title.empty()) {
        QFont font = label->font();
        font.setBold(true);
        label->setFont(font);
    }
    return label;
}

void FormView::fillAttributes() {
    attributes_->setRowCount(0);
    for (const v8::form::Attribute& attribute : form_.attributes) {
        const int row = attributes_->rowCount();
        attributes_->insertRow(row);
        attributes_->setItem(row, 0, new QTableWidgetItem(toQString(attribute.name)));
        attributes_->setItem(row, 1, new QTableWidgetItem(toQString(attribute.synonym)));
        attributes_->setItem(row, 2, new QTableWidgetItem(toQString(attribute.typeHint)));
    }
    if (attributes_->rowCount() == 0) {
        attributes_->insertRow(0);
        attributes_->setItem(0, 0, new QTableWidgetItem(QStringLiteral("Нет реквизитов формы")));
    }
}

void FormView::fillCommands() {
    commands_->setRowCount(0);
    for (const v8::form::Command& command : form_.commands) {
        const int row = commands_->rowCount();
        commands_->insertRow(row);
        commands_->setItem(row, 0, new QTableWidgetItem(toQString(command.name)));
        commands_->setItem(row, 1, new QTableWidgetItem(toQString(command.synonym)));
    }
    if (commands_->rowCount() == 0) {
        commands_->insertRow(0);
        commands_->setItem(0, 0, new QTableWidgetItem(QStringLiteral("Нет команд формы")));
    }
}

void FormView::fillModule() {
    module_->setPlainText(toQString(form_.moduleText));
    module_->setPlaceholderText(QStringLiteral("Модуль формы пуст."));
    tabs_->setTabText(3, QStringLiteral("Модуль"));
}
