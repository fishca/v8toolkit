#include "object_inspector.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>

#include "shell/chrome.h"
#include "shell/theme.h"

namespace {

constexpr int kKeyRole = Qt::UserRole + 1;

QString pageFor(const QString& category) {
    if (category == QStringLiteral("Данные")) {
        return QStringLiteral("Основные");
    }
    if (category == QStringLiteral("Поведение")) {
        return QStringLiteral("Использование");
    }
    if (category == QStringLiteral("Раскладка")) {
        return QStringLiteral("Расположение");
    }
    return category.isEmpty() ? QStringLiteral("Прочее") : category;
}

QString tabLabelFor(const QString& page) {
    return page;
}

const QStringList& pageOrder() {
    static const QStringList order = {
        QStringLiteral("Основные"),
        QStringLiteral("Использование"),
        QStringLiteral("Оформление"),
        QStringLiteral("Расположение"),
        QStringLiteral("Прочее"),
    };
    return order;
}

} // namespace

ObjectInspector::ObjectInspector(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("objectInspector"));
    // Кнопки и редакторы ниже — обычные контролы Qlementine: высоту, отступы
    // и скругления задаёт тема, поэтому фиксированных размеров здесь нет.
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(v8::shell::spacing() / 2 + 1);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(v8::shell::spacing());
    objectName_ = v8::shell::label(QStringLiteral("—"), v8::shell::LabelRole::Section, header);
    objectName_->setObjectName(QStringLiteral("objectInspectorName"));
    objectName_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    objectKind_ = v8::shell::label(QString(), v8::shell::LabelRole::Hint, header);
    objectKind_->setObjectName(QStringLiteral("objectInspectorKind"));
    headerLayout->addWidget(objectName_, 1);
    headerLayout->addWidget(objectKind_, 0);
    layout->addWidget(header);

    filter_ = new QLineEdit(this);
    filter_->setObjectName(QStringLiteral("objectInspectorFilter"));
    filter_->setPlaceholderText(QStringLiteral("Фильтр…"));
    filter_->setClearButtonEnabled(true);
    layout->addWidget(filter_);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName(QStringLiteral("objectInspectorTabs"));
    tabs_->setTabPosition(QTabWidget::North);
    // Документный режим — плоские вкладки Qlementine без рамки вокруг
    // страницы: в доке они читаются как заголовки, а не как отдельное окно.
    tabs_->setDocumentMode(true);
    tabs_->setUsesScrollButtons(true);
    tabs_->setElideMode(Qt::ElideRight);
    layout->addWidget(tabs_, 1);

    // Страницы вкладок создаются один раз и живут столько же, сколько
    // инспектор: при смене объекта меняются только строки.  Удалять страницы
    // и строить их заново нельзя — QTabWidget хранит страницы в собственном
    // стеке, и уничтоженная страница, оставшаяся текущей, роняет приложение
    // при первом же переключении вкладки (ADR-0195).
    for (const QString& page : pageOrder()) {
        QTreeWidget* tree = createPropertyTree(tabs_);
        propertyTrees_.push_back(tree);
        tabs_->addTab(tree, tabLabelFor(page));
        tabs_->setTabToolTip(tabs_->count() - 1, page);
    }
    events_ = createEventsTree(tabs_);
    tabs_->addTab(events_, QStringLiteral("События"));
    pageHasProperties_ = QVector<bool>(propertyTrees_.size(), false);

    status_ = v8::shell::label(QString(), v8::shell::LabelRole::Hint, this);
    status_->setObjectName(QStringLiteral("objectInspectorStatus"));
    status_->setWordWrap(true);
    status_->setVisible(false);
    layout->addWidget(status_);

    auto* buttons = new QWidget(this);
    auto* buttonLayout = new QHBoxLayout(buttons);
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(v8::shell::spacing());
    revertButton_ = new QPushButton(QStringLiteral("Отменить"), buttons);
    revertButton_->setObjectName(QStringLiteral("objectInspectorRevert"));
    saveButton_ = new v8::shell::AccentButton(QStringLiteral("Сохранить"), buttons);
    saveButton_->setObjectName(QStringLiteral("objectInspectorSave"));
    saveButton_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    buttonLayout->addWidget(revertButton_);
    buttonLayout->addWidget(saveButton_, 1);
    layout->addWidget(buttons);

    connect(filter_, &QLineEdit::textChanged, this, [this](const QString& text) {
        applyFilter(text);
    });
    connect(saveButton_, &QPushButton::clicked, this, [this] { emit saveRequested(); });
    connect(revertButton_, &QPushButton::clicked, this, [this] { emit revertRequested(); });
    clearObject();
}

void ObjectInspector::setObject(const QString& name, const QString& kind,
                                const QVector<ObjectInspectorProperty>& properties,
                                const QVector<ObjectInspectorEvent>& events) {
    // Вкладка переживает смену объекта: выбор другого элемента или сохранение
    // формы не должны выбрасывать пользователя со вкладки «События» на
    // «Основные», как и в панели свойств 1С.
    const QString previousTab = (tabs_ != nullptr && tabs_->count() > 0 &&
                                 tabs_->currentIndex() >= 0)
                                    ? tabs_->tabText(tabs_->currentIndex())
                                    : QString();
    propertiesData_ = properties;
    eventsData_ = events;
    objectName_->setText(name.isEmpty() ? QStringLiteral("(без имени)") : name);
    objectKind_->setText(kind);
    emit objectChanged(name);
    dirty_ = false;
    status_->clear();
    status_->setVisible(false);
    rebuild();
    if (!previousTab.isEmpty()) {
        for (int i = 0; i < tabs_->count(); ++i) {
            // Вкладки без свойств у нового объекта скрыты: останавливаться на
            // них нельзя, иначе панель показывает пустую страницу.
            if (tabs_->tabText(i) == previousTab && tabs_->isTabVisible(i)) {
                tabs_->setCurrentIndex(i);
                break;
            }
        }
    }
    saveButton_->setEnabled(!propertiesData_.isEmpty());
    revertButton_->setEnabled(!propertiesData_.isEmpty());
    tabs_->setEnabled(!propertiesData_.isEmpty());
    filter_->setEnabled(!propertiesData_.isEmpty());
}

void ObjectInspector::clearObject() {
    propertiesData_.clear();
    eventsData_.clear();
    objectName_->setText(QStringLiteral("—"));
    objectKind_->clear();
    emit objectChanged(QString());
    status_->setText(QStringLiteral("Выберите элемент формы"));
    status_->setVisible(true);
    saveButton_->setEnabled(false);
    revertButton_->setEnabled(false);
    tabs_->setEnabled(false);
    filter_->setEnabled(false);
    clearRows();
    // Объекта нет — нет и вкладок: страницы остаются живыми, но невидимыми.
    for (int i = 0; i < tabs_->count(); ++i) {
        tabs_->setTabVisible(i, false);
    }
}

void ObjectInspector::setDirty(bool dirty) {
    dirty_ = dirty;
    if (dirty) {
        status_->setText(QStringLiteral("Есть неприменённые изменения"));
        status_->setVisible(true);
    } else {
        status_->setVisible(false);
    }
}

void ObjectInspector::setSaveText(const QString& text) {
    saveButton_->setText(text);
}

void ObjectInspector::setStatus(const QString& text) {
    status_->setText(text);
    status_->setVisible(!text.isEmpty());
}

void ObjectInspector::setSaveEnabled(bool enabled) {
    saveButton_->setEnabled(enabled);
}

QTreeWidget* ObjectInspector::createPropertyTree(QWidget* parent) {
    auto* tree = new QTreeWidget(parent);
    tree->setObjectName(QStringLiteral("objectInspectorProperties"));
    tree->setColumnCount(2);
    tree->setHeaderLabels({QStringLiteral("Свойство"), QStringLiteral("Значение")});
    tree->setRootIsDecorated(false);
    tree->setIndentation(0);
    tree->setUniformRowHeights(true);
    tree->setAlternatingRowColors(false);
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->setExpandsOnDoubleClick(false);
    tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tree->header()->setStretchLastSection(true);
    tree->setMinimumHeight(74);
    if (QScrollBar* bar = tree->verticalScrollBar()) {
        bar->setSingleStep(v8::shell::treeRowHeight());
    }
    return tree;
}

QTreeWidget* ObjectInspector::createEventsTree(QWidget* parent) {
    auto* tree = new QTreeWidget(parent);
    tree->setObjectName(QStringLiteral("objectInspectorEvents"));
    tree->setColumnCount(2);
    tree->setHeaderLabels({QStringLiteral("Событие"), QStringLiteral("Обработчик")});
    tree->setRootIsDecorated(false);
    tree->setIndentation(0);
    tree->setAlternatingRowColors(false);
    tree->setSelectionMode(QAbstractItemView::SingleSelection);
    tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    tree->header()->setStretchLastSection(true);
    return tree;
}

void ObjectInspector::clearRows() {
    const bool wasUpdating = updating_;
    updating_ = true;
    for (QTreeWidget* tree : propertyTrees_) {
        if (tree != nullptr) {
            tree->clear();
        }
    }
    if (events_ != nullptr) {
        events_->clear();
    }
    pageHasProperties_ = QVector<bool>(propertyTrees_.size(), false);
    updating_ = wasUpdating;
}

void ObjectInspector::rebuild() {
    updating_ = true;
    clearRows();

    for (int pageIndex = 0; pageIndex < propertyTrees_.size(); ++pageIndex) {
        const QString& page = pageOrder().at(pageIndex);
        QTreeWidget* tree = propertyTrees_.at(pageIndex);
        bool hasProperties = false;
        for (const ObjectInspectorProperty& property : propertiesData_) {
            if (pageFor(property.category) != page) {
                continue;
            }
            hasProperties = true;
            auto* row = new QTreeWidgetItem(tree);
            row->setText(0, property.label);
            row->setData(0, kKeyRole, property.key);
            row->setToolTip(0, property.description);
            row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            tree->setItemWidget(row, 1, makeEditor(property, tree));
        }
        pageHasProperties_[pageIndex] = hasProperties;
        if (hasProperties) {
            tree->expandAll();
        }
    }

    if (eventsData_.isEmpty()) {
        auto* empty = new QTreeWidgetItem(events_);
        empty->setText(0, QStringLiteral("Событий нет"));
        empty->setText(1, QStringLiteral("—"));
        empty->setFlags(Qt::ItemIsEnabled);
    } else {
        for (const ObjectInspectorEvent& event : eventsData_) {
            auto* row = new QTreeWidgetItem(events_);
            row->setText(0, event.name);
            row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            events_->setItemWidget(row, 1, makeEventHandlerEditor(event, events_));
        }
        events_->expandAll();
    }
    updating_ = false;

    // Видимость вкладок: страница без свойств у этого объекта скрыта, как и
    // страница, которую прячет фильтр.  «События» видна всегда.
    applyFilter(filter_->text());
    if (tabs_->count() > 0) {
        tabs_->setTabVisible(tabs_->count() - 1, true);
    }
}

QWidget* ObjectInspector::makeEventHandlerEditor(const ObjectInspectorEvent& event,
                                                 QTreeWidget* parent) {
    auto* edit = new QLineEdit(event.handler, parent);
    edit->setPlaceholderText(QStringLiteral("(не назначен)"));
    edit->setEnabled(event.editable);
    if (event.handler.isEmpty()) {
        edit->setToolTip(QStringLiteral("Введите имя процедуры модуля формы — "
                                        "пустое поле снимает обработчик."));
    }
    const QString name = event.name;
    // Последнее применённое значение: `editingFinished` приходит и при уходе
    // фокуса без правки, а повторный сигнал означал бы «правка есть» без неё.
    auto applied = std::make_shared<QString>(event.handler);
    // Правка применяется по завершении ввода: набор новой процедуры создаёт
    // заготовку в модуле, и делать это на каждый символ нельзя (ADR-0195).
    connect(edit, &QLineEdit::editingFinished, this, [this, edit, name, applied] {
        if (updating_) {
            return;
        }
        const QString text = edit->text().trimmed();
        if (text == *applied) {
            return;
        }
        edit->setText(text);
        *applied = text;
        emit eventHandlerChanged(name, text);
    });
    return edit;
}

QWidget* ObjectInspector::makeEditor(const ObjectInspectorProperty& property,
                                     QTreeWidget* parent) {
    const QString key = property.key;
    switch (property.kind) {
    case ObjectInspectorProperty::Kind::ReadOnly: {
        auto* label = new QLabel(property.textValue, parent);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setWordWrap(false);
        label->setMargin(2);
        label->setEnabled(property.enabled);
        if (!property.description.isEmpty()) {
            label->setToolTip(property.description);
        }
        return label;
    }
    case ObjectInspectorProperty::Kind::Boolean: {
        auto* box = new QCheckBox(parent);
        box->setChecked(property.boolValue);
        box->setEnabled(property.enabled);
        connect(box, &QCheckBox::toggled, this, [this, key](bool checked) {
            if (!updating_) {
                setDirty(true);
                emit propertyChanged(key, checked);
            }
        });
        return box;
    }
    case ObjectInspectorProperty::Kind::Integer: {
        auto* spin = new QSpinBox(parent);
        spin->setKeyboardTracking(false);
        spin->setRange(property.automatic ? -1 : 0, 9999);
        if (property.automatic) {
            spin->setSpecialValueText(QStringLiteral("Авто"));
        }
        spin->setValue(property.intValue);
        spin->setEnabled(property.enabled);
        connect(spin, &QSpinBox::valueChanged, this, [this, key](int value) {
            if (!updating_) {
                setDirty(true);
                emit propertyChanged(key, value);
            }
        });
        return spin;
    }
    case ObjectInspectorProperty::Kind::Choice: {
        auto* combo = new QComboBox(parent);
        for (int i = 0; i < property.choiceLabels.size(); ++i) {
            const int value = i < property.choiceValues.size() ? property.choiceValues[i] : i;
            combo->addItem(property.choiceLabels[i], value);
        }
        const int index = combo->findData(property.intValue);
        if (index >= 0) {
            combo->setCurrentIndex(index);
        }
        combo->setEnabled(property.enabled);
        connect(combo, &QComboBox::currentIndexChanged, this, [this, combo, key](int) {
            if (!updating_) {
                setDirty(true);
                emit propertyChanged(key, combo->currentData());
            }
        });
        return combo;
    }
    case ObjectInspectorProperty::Kind::Multiline:
    case ObjectInspectorProperty::Kind::Text:
    default: {
        auto* edit = new QLineEdit(parent);
        edit->setText(property.textValue);
        edit->setEnabled(property.enabled);
        edit->setPlaceholderText(property.description);
        connect(edit, &QLineEdit::editingFinished, this, [this, edit, key, value = property.textValue] {
            if (!updating_ && edit->text() != value) {
                setDirty(true);
                emit propertyChanged(key, edit->text());
            }
        });
        return edit;
    }
    }
}

void ObjectInspector::applyFilter(const QString& text) {
    const QString needle = text.trimmed();
    for (int pageIndex = 0; pageIndex < propertyTrees_.size(); ++pageIndex) {
        QTreeWidget* tree = propertyTrees_.at(pageIndex);
        if (tree == nullptr) {
            continue;
        }
        int visible = 0;
        for (int i = 0; i < tree->topLevelItemCount(); ++i) {
            QTreeWidgetItem* row = tree->topLevelItem(i);
            if (row == nullptr) {
                continue;
            }
            const bool match = needle.isEmpty() ||
                               row->text(0).contains(needle, Qt::CaseInsensitive) ||
                               row->data(0, kKeyRole).toString().contains(needle, Qt::CaseInsensitive);
            row->setHidden(!match);
            if (match) {
                ++visible;
            }
        }
        // Вкладка видна, когда у страницы есть свойства текущего объекта и
        // фильтр оставил хотя бы одну строку: страница без свойств не должна
        // появляться даже с пустым фильтром.
        const bool hasProperties = pageHasProperties_.value(pageIndex, false);
        const int index = tabs_->indexOf(tree);
        if (index >= 0) {
            tabs_->setTabVisible(index, hasProperties && (needle.isEmpty() || visible > 0));
        }
    }
    // Вкладка «События» фильтруется по имени события и имени обработчика: в
    // панели 1С поиск по вкладке тоже ищет по обеим колонкам (ADR-0195).
    if (events_ != nullptr && !eventsData_.isEmpty()) {
        for (int i = 0; i < events_->topLevelItemCount(); ++i) {
            QTreeWidgetItem* row = events_->topLevelItem(i);
            if (row == nullptr) {
                continue;
            }
            bool match = needle.isEmpty() ||
                         row->text(0).contains(needle, Qt::CaseInsensitive);
            if (!match) {
                if (QWidget* editor = events_->itemWidget(row, 1)) {
                    if (auto* edit = qobject_cast<QLineEdit*>(editor)) {
                        match = edit->text().contains(needle, Qt::CaseInsensitive);
                    }
                }
            }
            row->setHidden(!match);
        }
    }
}
