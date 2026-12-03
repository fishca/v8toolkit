#include "object_inspector.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QFont>
#include <QFrame>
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

namespace {

constexpr int kKeyRole = Qt::UserRole + 1;
constexpr int kCategoryRole = Qt::UserRole + 2;

QTreeWidgetItem* findCategory(QTreeWidget* tree, const QString& name) {
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* item = tree->topLevelItem(i);
        if (item != nullptr && item->text(0) == name) {
            return item;
        }
    }
    return nullptr;
}

} // namespace

ObjectInspector::ObjectInspector(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("objectInspector"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(5);

    auto* header = new QWidget(this);
    auto* headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(2, 0, 2, 0);
    headerLayout->setSpacing(8);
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
    filter_->setPlaceholderText(QStringLiteral("Фильтр свойств…"));
    filter_->setClearButtonEnabled(true);
    layout->addWidget(filter_);

    tabs_ = new QTabWidget(this);
    tabs_->setObjectName(QStringLiteral("objectInspectorTabs"));
    properties_ = new QTreeWidget(tabs_);
    properties_->setObjectName(QStringLiteral("objectInspectorProperties"));
    properties_->setColumnCount(2);
    properties_->setHeaderLabels({QStringLiteral("Свойство"), QStringLiteral("Значение")});
    properties_->setRootIsDecorated(true);
    properties_->setUniformRowHeights(false);
    properties_->setAlternatingRowColors(true);
    properties_->setSelectionMode(QAbstractItemView::SingleSelection);
    properties_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    properties_->setExpandsOnDoubleClick(false);
    properties_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    properties_->header()->setStretchLastSection(true);
    properties_->setMinimumWidth(300);
    properties_->setMinimumHeight(150);
    if (QScrollBar* bar = properties_->verticalScrollBar()) {
        bar->setSingleStep(18);
    }
    tabs_->addTab(properties_, QStringLiteral("Свойства"));

    events_ = new QTreeWidget(tabs_);
    events_->setObjectName(QStringLiteral("objectInspectorEvents"));
    events_->setColumnCount(2);
    events_->setHeaderLabels({QStringLiteral("Событие"), QStringLiteral("Обработчик")});
    events_->setRootIsDecorated(false);
    events_->setAlternatingRowColors(true);
    events_->setSelectionMode(QAbstractItemView::SingleSelection);
    events_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    events_->header()->setStretchLastSection(true);
    tabs_->addTab(events_, QStringLiteral("События"));
    layout->addWidget(tabs_, 1);

    status_ = new QLabel(QStringLiteral("Выберите элемент формы"), this);
    status_->setObjectName(QStringLiteral("objectInspectorStatus"));
    status_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    status_->setWordWrap(true);
    layout->addWidget(status_);

    auto* buttons = new QWidget(this);
    auto* buttonLayout = new QHBoxLayout(buttons);
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(6);
    revertButton_ = new QPushButton(QStringLiteral("Отменить изменения"), buttons);
    revertButton_->setObjectName(QStringLiteral("objectInspectorRevert"));
    saveButton_ = new QPushButton(QStringLiteral("Сохранить"), buttons);
    saveButton_->setObjectName(QStringLiteral("objectInspectorSave"));
    buttonLayout->addWidget(revertButton_);
    buttonLayout->addWidget(saveButton_);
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
    dirty_ = false;
    status_->clear();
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
    properties_->clear();
    events_->clear();
    status_->setText(QStringLiteral("Выберите элемент формы"));
    saveButton_->setEnabled(false);
    revertButton_->setEnabled(false);
    tabs_->setEnabled(false);
    filter_->setEnabled(false);
}

void ObjectInspector::setDirty(bool dirty) {
    dirty_ = dirty;
    if (dirty) {
        status_->setText(QStringLiteral("Есть неприменённые изменения"));
    } else if (saveButton_->isEnabled() && status_->text() == QStringLiteral("Есть неприменённые изменения")) {
        status_->clear();
    }
}

void ObjectInspector::setSaveText(const QString& text) {
    saveButton_->setText(text);
}

void ObjectInspector::setStatus(const QString& text) {
    status_->setText(text);
}

void ObjectInspector::setSaveEnabled(bool enabled) {
    saveButton_->setEnabled(enabled);
}

void ObjectInspector::rebuild() {
    updating_ = true;
    properties_->clear();
    if (!propertiesData_.isEmpty()) {
        for (const ObjectInspectorProperty& property : propertiesData_) {
            QTreeWidgetItem* category = findCategory(properties_, property.category);
            if (category == nullptr) {
                category = new QTreeWidgetItem(properties_);
                category->setText(0, property.category.isEmpty()
                                         ? QStringLiteral("Прочее")
                                         : property.category);
                category->setFlags(Qt::ItemIsEnabled);
                category->setFirstColumnSpanned(true);
                QFont font = category->font(0);
                font.setBold(true);
                category->setFont(0, font);
                category->setExpanded(true);
            }
            auto* row = new QTreeWidgetItem(category);
            row->setText(0, property.label);
            row->setData(0, kKeyRole, property.key);
            row->setData(0, kCategoryRole, property.category);
            row->setToolTip(0, property.description);
            row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            QWidget* editor = makeEditor(property);
            properties_->setItemWidget(row, 1, editor);
        }
        properties_->expandAll();
    }

    events_->clear();
    if (eventNames_.isEmpty()) {
        auto* empty = new QTreeWidgetItem(events_);
        empty->setText(0, QStringLiteral("События не найдены"));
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
    updating_ = false;
}

QWidget* ObjectInspector::makeEditor(const ObjectInspectorProperty& property) {
    const QString key = property.key;
    switch (property.kind) {
    case ObjectInspectorProperty::Kind::ReadOnly: {
        auto* label = new QLabel(property.textValue, properties_);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        label->setWordWrap(true);
        label->setEnabled(property.enabled);
        if (!property.description.isEmpty()) {
            label->setToolTip(property.description);
        }
        return label;
    }
    case ObjectInspectorProperty::Kind::Boolean: {
        auto* box = new QCheckBox(properties_);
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
        auto* spin = new QSpinBox(properties_);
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
        auto* combo = new QComboBox(properties_);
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
        auto* edit = new QLineEdit(properties_);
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
    for (int i = 0; i < properties_->topLevelItemCount(); ++i) {
        QTreeWidgetItem* category = properties_->topLevelItem(i);
        if (category == nullptr) {
            continue;
        }
        int visible = 0;
        for (int j = 0; j < category->childCount(); ++j) {
            QTreeWidgetItem* row = category->child(j);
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
        category->setHidden(visible == 0);
        if (!needle.isEmpty()) {
            category->setExpanded(true);
        }
    }
}
