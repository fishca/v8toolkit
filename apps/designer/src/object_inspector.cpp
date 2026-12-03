#include "object_inspector.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <algorithm>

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

QString tabsStyleSheet() {
    return QStringLiteral(
        "QTabWidget::pane {"
        "  border: 1px solid palette(mid);"
        "  top: -1px;"
        "}"
        "QTabBar::tab {"
        "  background: palette(button);"
        "  color: palette(button-text);"
        "  border: 1px solid palette(mid);"
        "  border-bottom: none;"
        "  border-top-left-radius: 3px;"
        "  border-top-right-radius: 3px;"
        "  padding: 0px 4px;"
        "  margin-right: 1px;"
        "  min-width: 30px;"
        "  min-height: 17px;"
        "  font-size: 7.5pt;"
        "}"
        "QTabBar::tab:selected {"
        "  background: palette(highlight);"
        "  color: palette(highlighted-text);"
        "  font-weight: 600;"
        "  border-color: palette(highlight);"
        "}"
        "QTabBar::tab:hover:!selected {"
        "  background: palette(alternate-base);"
        "}"
        "QTabBar::tab:disabled {"
        "  color: palette(mid);"
        "}");
}

} // namespace

ObjectInspector::ObjectInspector(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("objectInspector"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(3, 3, 3, 3);
    layout->setSpacing(2);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(1, 0, 1, 0);
    headerLayout->setSpacing(6);
    objectName_ = new QLabel(QStringLiteral("—"), header);
    objectName_->setObjectName(QStringLiteral("objectInspectorName"));
    QFont nameFont = objectName_->font();
    nameFont.setBold(true);
    objectName_->setFont(nameFont);
    objectName_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    objectKind_ = new QLabel(QString(), header);
    objectKind_->setObjectName(QStringLiteral("objectInspectorKind"));
    objectKind_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    headerLayout->addWidget(objectName_, 1);
    headerLayout->addWidget(objectKind_, 0);
    layout->addWidget(header);

    filter_ = new QLineEdit(this);
    filter_->setObjectName(QStringLiteral("objectInspectorFilter"));
    filter_->setPlaceholderText(QStringLiteral("Фильтр…"));
    filter_->setClearButtonEnabled(true);
    filter_->setFixedHeight(22);
    layout->addWidget(filter_);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName(QStringLiteral("objectInspectorTabs"));
    tabs_->setTabPosition(QTabWidget::North);
    tabs_->setDocumentMode(false);
    tabs_->setUsesScrollButtons(true);
    tabs_->setElideMode(Qt::ElideRight);
    tabs_->tabBar()->setExpanding(true);
    tabs_->tabBar()->setDrawBase(true);
    tabs_->setStyleSheet(tabsStyleSheet());
    layout->addWidget(tabs_, 1);

    status_ = new QLabel(this);
    status_->setObjectName(QStringLiteral("objectInspectorStatus"));
    status_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    status_->setWordWrap(true);
    status_->setVisible(false);
    layout->addWidget(status_);

    auto* buttons = new QWidget(this);
    auto* buttonLayout = new QHBoxLayout(buttons);
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(4);
    revertButton_ = new QPushButton(QStringLiteral("Отменить"), buttons);
    revertButton_->setObjectName(QStringLiteral("objectInspectorRevert"));
    revertButton_->setFixedHeight(24);
    saveButton_ = new QPushButton(QStringLiteral("Сохранить"), buttons);
    saveButton_->setObjectName(QStringLiteral("objectInspectorSave"));
    saveButton_->setFixedHeight(24);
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
                                const QStringList& events) {
    propertiesData_ = properties;
    eventNames_ = events;
    objectName_->setText(name.isEmpty() ? QStringLiteral("(без имени)") : name);
    objectKind_->setText(kind);
    emit objectChanged(name);
    dirty_ = false;
    status_->clear();
    status_->setVisible(false);
    rebuild();
    saveButton_->setEnabled(!propertiesData_.isEmpty());
    revertButton_->setEnabled(!propertiesData_.isEmpty());
    tabs_->setEnabled(!propertiesData_.isEmpty());
    filter_->setEnabled(!propertiesData_.isEmpty());
}

void ObjectInspector::clearObject() {
    propertiesData_.clear();
    eventNames_.clear();
    objectName_->setText(QStringLiteral("—"));
    objectKind_->clear();
    emit objectChanged(QString());
    status_->setText(QStringLiteral("Выберите элемент формы"));
    status_->setVisible(true);
    saveButton_->setEnabled(false);
    revertButton_->setEnabled(false);
    tabs_->setEnabled(false);
    filter_->setEnabled(false);
    tabs_->clear();
    propertyTrees_.clear();
    events_ = nullptr;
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
    tree->header()->setFixedHeight(20);
    tree->setMinimumHeight(74);
    tree->setStyleSheet(QStringLiteral(
        "QTreeWidget { outline: 0; }"
        "QTreeView::item { padding: 0px; }"
        "QTreeView::item:selected { background: palette(highlight); color: palette(highlighted-text); }"));
    if (QScrollBar* bar = tree->verticalScrollBar()) {
        bar->setSingleStep(16);
    }
    return tree;
}

void ObjectInspector::rebuild() {
    updating_ = true;
    tabs_->clear();
    propertyTrees_.clear();
    events_ = nullptr;

    if (!propertiesData_.isEmpty()) {
        for (const QString& page : pageOrder()) {
            QVector<ObjectInspectorProperty> pageProperties;
            for (const ObjectInspectorProperty& property : propertiesData_) {
                if (pageFor(property.category) == page) {
                    pageProperties.push_back(property);
                }
            }
            if (pageProperties.isEmpty()) {
                continue;
            }
            QTreeWidget* tree = createPropertyTree(tabs_);
            propertyTrees_.push_back(tree);
            for (const ObjectInspectorProperty& property : pageProperties) {
                auto* row = new QTreeWidgetItem(tree);
                row->setText(0, property.label);
                row->setData(0, kKeyRole, property.key);
                row->setToolTip(0, property.description);
                row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
                tree->setItemWidget(row, 1, makeEditor(property, tree));
            }
            tree->expandAll();
            tabs_->addTab(tree, tabLabelFor(page));
            tabs_->setTabToolTip(tabs_->count() - 1, page);
        }
    }

    events_ = new QTreeWidget(tabs_);
    events_->setObjectName(QStringLiteral("objectInspectorEvents"));
    events_->setColumnCount(2);
    events_->setHeaderLabels({QStringLiteral("Событие"), QStringLiteral("Обработчик")});
    events_->setRootIsDecorated(false);
    events_->setIndentation(0);
    events_->setAlternatingRowColors(false);
    events_->setSelectionMode(QAbstractItemView::SingleSelection);
    events_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    events_->header()->setStretchLastSection(true);
    events_->header()->setFixedHeight(20);
    events_->setStyleSheet(QStringLiteral(
        "QTreeWidget { outline: 0; }"
        "QTreeView::item { padding: 0px; }"));
    if (eventNames_.isEmpty()) {
        auto* empty = new QTreeWidgetItem(events_);
        empty->setText(0, QStringLiteral("Событий нет"));
        empty->setText(1, QStringLiteral("—"));
        empty->setFlags(Qt::ItemIsEnabled);
    } else {
        for (const QString& event : eventNames_) {
            auto* row = new QTreeWidgetItem(events_);
            row->setText(0, event);
            row->setText(1, QStringLiteral("(не назначен)"));
            row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        }
    }
    tabs_->addTab(events_, QStringLiteral("События"));
    updating_ = false;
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
        box->setStyleSheet(QStringLiteral("QCheckBox { margin: 1px 2px; }"));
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
        spin->setFrame(false);
        spin->setRange(property.automatic ? -1 : 0, 9999);
        if (property.automatic) {
            spin->setSpecialValueText(QStringLiteral("Авто"));
        }
        spin->setValue(property.intValue);
        spin->setEnabled(property.enabled);
        spin->setFixedHeight(20);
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
        combo->setFrame(false);
        for (int i = 0; i < property.choiceLabels.size(); ++i) {
            const int value = i < property.choiceValues.size() ? property.choiceValues[i] : i;
            combo->addItem(property.choiceLabels[i], value);
        }
        const int index = combo->findData(property.intValue);
        if (index >= 0) {
            combo->setCurrentIndex(index);
        }
        combo->setEnabled(property.enabled);
        combo->setFixedHeight(20);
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
        edit->setFrame(false);
        edit->setEnabled(property.enabled);
        edit->setPlaceholderText(property.description);
        edit->setFixedHeight(20);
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
    for (QTreeWidget* tree : propertyTrees_) {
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
        const int index = tabs_->indexOf(tree);
        if (index >= 0) {
            tabs_->setTabVisible(index, visible > 0 || needle.isEmpty());
        }
    }
}
