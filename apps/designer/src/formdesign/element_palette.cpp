#include "element_palette.h"

#include "metadata_icons.h"

#include <QHeaderView>
#include <QKeyEvent>
#include <QTreeWidgetItem>

namespace {

constexpr int kTypeRole = Qt::UserRole;
constexpr int kFieldRole = Qt::UserRole + 1;
constexpr int kButtonRole = Qt::UserRole + 2;

} // namespace

ElementPalette::ElementPalette(QWidget* parent) : QTreeWidget(parent) {
    setObjectName(QStringLiteral("formPalette"));
    setHeaderHidden(true);
    setRootIsDecorated(true);
    setIndentation(14);
    setUniformRowHeights(true);
    setIconSize(QSize(16, 16));
    setSelectionMode(QAbstractItemView::SingleSelection);
    setDragEnabled(true);
    setDragDropMode(QAbstractItemView::DragOnly);
    setDefaultDropAction(Qt::CopyAction);
    setExpandsOnDoubleClick(true);

    auto* fields = new QTreeWidgetItem(this, {QStringLiteral("Поля")});
    addElement(fields, QStringLiteral("Поле ввода"),
               {v8::form::ItemType::Field, v8::form::FieldKind::Input, {}});
    addElement(fields, QStringLiteral("Флажок"),
               {v8::form::ItemType::Field, v8::form::FieldKind::CheckBox, {}});
    addElement(fields, QStringLiteral("Переключатель"),
               {v8::form::ItemType::Field, v8::form::FieldKind::RadioButton, {}});
    addElement(fields, QStringLiteral("Поле даты"),
               {v8::form::ItemType::Field, v8::form::FieldKind::Calendar, {}});
    addElement(fields, QStringLiteral("Надпись"),
               {v8::form::ItemType::Field, v8::form::FieldKind::Label, {}});

    auto* buttons = new QTreeWidgetItem(this, {QStringLiteral("Кнопки")});
    addElement(buttons, QStringLiteral("Обычная кнопка"),
               {v8::form::ItemType::Button, v8::form::FieldKind::Input,
                v8::formdesign::ButtonKind::Normal});
    addElement(buttons, QStringLiteral("Кнопка по умолчанию"),
               {v8::form::ItemType::Button, v8::form::FieldKind::Input,
                v8::formdesign::ButtonKind::Primary});
    addElement(buttons, QStringLiteral("Команда командной панели"),
               {v8::form::ItemType::Button, v8::form::FieldKind::Input,
                v8::formdesign::ButtonKind::Flat});

    auto* containers = new QTreeWidgetItem(this, {QStringLiteral("Контейнеры")});
    addElement(containers, QStringLiteral("Группа"),
               {v8::form::ItemType::Group, v8::form::FieldKind::Input, {}});

    auto* tables = new QTreeWidgetItem(this, {QStringLiteral("Таблицы")});
    addElement(tables, QStringLiteral("Таблица"),
               {v8::form::ItemType::Table, v8::form::FieldKind::Input, {}});
    addElement(tables, QStringLiteral("Колонка"),
               {v8::form::ItemType::Column, v8::form::FieldKind::Input, {}});

    auto* decorations = new QTreeWidgetItem(this, {QStringLiteral("Декорации")});
    addElement(decorations, QStringLiteral("Разделитель"),
               {v8::form::ItemType::Decoration, v8::form::FieldKind::Label, {}});

    for (int i = 0; i < topLevelItemCount(); ++i) {
        topLevelItem(i)->setExpanded(true);
    }

    connect(this, &QTreeWidget::itemDoubleClicked, this,
            [this](QTreeWidgetItem* item, int) { handleActivated(item); });
}

void ElementPalette::addElement(QTreeWidgetItem* category, const QString& title,
                                v8::formdesign::ui::PaletteEntry entry) {
    auto* item = new QTreeWidgetItem(category, {title});
    item->setData(0, kTypeRole, static_cast<int>(entry.type));
    item->setData(0, kFieldRole, static_cast<int>(entry.fieldKind));
    item->setData(0, kButtonRole, static_cast<int>(entry.buttonKind));
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled);
    item->setIcon(0, MetadataIcons::icon(QString::fromLatin1(
                         v8::formdesign::ui::kindIconName(entry))));
    item->setToolTip(0, title);
}

void ElementPalette::handleActivated(QTreeWidgetItem* item) {
    if (item == nullptr || !item->data(0, kTypeRole).isValid()) {
        return;
    }
    emit addRequested(item->data(0, kTypeRole).toInt(),
                      item->data(0, kFieldRole).toInt(),
                      item->data(0, kButtonRole).toInt());
}

void ElementPalette::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        handleActivated(currentItem());
        event->accept();
        return;
    }
    QTreeWidget::keyPressEvent(event);
}

QStringList ElementPalette::mimeTypes() const {
    return {QString::fromLatin1(v8::formdesign::ui::kElementMimeType)};
}

QMimeData* ElementPalette::mimeData(const QList<QTreeWidgetItem*>& items) const {
    if (items.isEmpty()) {
        return nullptr;
    }
    const QTreeWidgetItem* item = items.front();
    if (!item->data(0, kTypeRole).isValid()) {
        return nullptr;
    }
    v8::formdesign::ui::PaletteEntry entry;
    entry.type = static_cast<v8::form::ItemType>(item->data(0, kTypeRole).toInt());
    entry.fieldKind = static_cast<v8::form::FieldKind>(item->data(0, kFieldRole).toInt());
    entry.buttonKind =
        static_cast<v8::formdesign::ButtonKind>(item->data(0, kButtonRole).toInt());

    auto* mime = new QMimeData;
    mime->setData(QString::fromLatin1(v8::formdesign::ui::kElementMimeType),
                  v8::formdesign::ui::encodeEntry(entry));
    mime->setText(item->text(0));
    return mime;
}
