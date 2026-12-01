#include "element_tree.h"

#include "form_design_common.h"
#include "metadata_icons.h"

#include <QAction>
#include <QHeaderView>
#include <QMenu>
#include <QSignalBlocker>
#include <QTreeWidgetItemIterator>

namespace {

constexpr int kIdRole = Qt::UserRole;
constexpr int kTypeRole = Qt::UserRole + 1;
constexpr int kFieldRole = Qt::UserRole + 2;
constexpr int kButtonRole = Qt::UserRole + 3;

QString idText(const v8::base::Guid& id) {
    return QString::fromStdString(id.toAsciiString());
}

QString elementText(const v8::formdesign::Element& element) {
    const QString name = v8::formdesign::ui::toQString(element.name);
    const QString title = v8::formdesign::ui::toQString(element.title);
    if (!title.isEmpty() && title != name) {
        return name + QStringLiteral(" — ") + title;
    }
    return name;
}

void appendAction(QMenu* menu, const QString& title, const QString& action) {
    QAction* item = menu->addAction(title);
    item->setData(action);
}

} // namespace

ElementTree::ElementTree(QWidget* parent) : QTreeWidget(parent) {
    setObjectName(QStringLiteral("formElementTree"));
    setColumnCount(2);
    setHeaderLabels({QStringLiteral("Элемент"), QStringLiteral("Вид")});
    setHeaderHidden(false);
    setRootIsDecorated(true);
    setUniformRowHeights(true);
    setAlternatingRowColors(true);
    setIconSize(QSize(16, 16));
    setSelectionMode(QAbstractItemView::SingleSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setContextMenuPolicy(Qt::CustomContextMenu);
    header()->setSectionResizeMode(0, QHeaderView::Interactive);
    header()->resizeSection(0, 190);
    header()->setSectionResizeMode(1, QHeaderView::Stretch);
    header()->setStretchLastSection(true);

    connect(this, &QTreeWidget::itemSelectionChanged, this,
            [this] { handleSelection(); });
    connect(this, &QTreeWidget::customContextMenuRequested, this,
            [this](const QPoint& position) { showMenu(position); });
}

void ElementTree::setDocument(const v8::formdesign::FormDocument& document) {
    document_ = &document;
    rebuild();
}

void ElementTree::rebuild() {
    if (document_ == nullptr) {
        clear();
        return;
    }
    updating_ = true;
    QSignalBlocker blocker(this);
    clear();

    auto* root = new QTreeWidgetItem(this);
    root->setText(0, QStringLiteral("Форма «%1»")
                         .arg(v8::formdesign::ui::toQString(document_->title)));
    root->setText(1, QStringLiteral("Форма"));
    root->setIcon(0, MetadataIcons::icon(QStringLiteral("form")));
    root->setData(0, kIdRole, QString());
    root->setData(0, kTypeRole, static_cast<int>(v8::form::ItemType::Other));
    root->setExpanded(true);

    for (const v8::formdesign::Element& element : document_->items) {
        addItem(root, element);
    }
    expandAll();

    QTreeWidgetItem* selected = itemById(selectedId_);
    if (selected == nullptr) {
        selected = root;
        selectedId_.clear();
    }
    setCurrentItem(selected);
    updating_ = false;
}

void ElementTree::addItem(QTreeWidgetItem* parent, const v8::formdesign::Element& element) {
    auto* item = new QTreeWidgetItem(parent);
    item->setText(0, elementText(element));
    item->setText(1, v8::formdesign::ui::toQString(
                         v8::formdesign::designerKindTitle(element)));
    item->setData(0, kIdRole, idText(element.id));
    item->setData(0, kTypeRole, static_cast<int>(element.type));
    item->setData(0, kFieldRole, static_cast<int>(element.fieldKind));
    item->setData(0, kButtonRole, static_cast<int>(element.buttonKind));
    const char* iconName = "attribute";
    switch (element.type) {
    case v8::form::ItemType::Group:
        iconName = "group";
        break;
    case v8::form::ItemType::Button:
        iconName = "command";
        break;
    case v8::form::ItemType::Table:
        iconName = "form";
        break;
    case v8::form::ItemType::Column:
        iconName = "column";
        break;
    case v8::form::ItemType::Decoration:
        iconName = "picture";
        break;
    case v8::form::ItemType::Field:
        iconName = "attribute";
        break;
    case v8::form::ItemType::Other:
    case v8::form::ItemType::Search:
    case v8::form::ItemType::AutoCommandBar:
        break;
    }
    item->setIcon(0, MetadataIcons::icon(QString::fromLatin1(iconName)));
    if (!element.visible) {
        item->setForeground(0, palette().mid());
        item->setForeground(1, palette().mid());
    }
    item->setToolTip(0, v8::formdesign::ui::toQString(element.name));
    for (const v8::formdesign::Element& child : element.children) {
        addItem(item, child);
    }
}

void ElementTree::selectElement(const QString& id) {
    selectedId_ = id;
    QTreeWidgetItem* item = itemById(id);
    if (item == nullptr) {
        item = topLevelItem(0);
        selectedId_.clear();
    }
    if (item == nullptr) {
        return;
    }
    updating_ = true;
    QSignalBlocker blocker(this);
    setCurrentItem(item);
    scrollToItem(item);
    updating_ = false;
}

QString ElementTree::selectedId() const {
    return selectedId_;
}

QTreeWidgetItem* ElementTree::itemById(const QString& id) const {
    if (topLevelItemCount() == 0) {
        return nullptr;
    }
    if (id.isEmpty()) {
        return topLevelItem(0);
    }
    QTreeWidgetItemIterator it(const_cast<ElementTree*>(this));
    while (*it != nullptr) {
        if ((*it)->data(0, kIdRole).toString() == id) {
            return *it;
        }
        ++it;
    }
    return nullptr;
}

void ElementTree::handleSelection() {
    if (updating_) {
        return;
    }
    QTreeWidgetItem* item = currentItem();
    selectedId_ = item != nullptr ? item->data(0, kIdRole).toString() : QString();
    emit selected(selectedId_);
}

void ElementTree::showMenu(const QPoint& position) {
    QTreeWidgetItem* item = itemAt(position);
    if (item == nullptr) {
        item = currentItem();
    }
    if (item == nullptr) {
        return;
    }
    const QString id = item->data(0, kIdRole).toString();
    const int typeValue = item->data(0, kTypeRole).toInt();
    const bool root = id.isEmpty();
    const auto type = static_cast<v8::form::ItemType>(typeValue);
    const bool group = type == v8::form::ItemType::Group;
    const bool table = type == v8::form::ItemType::Table;

    QMenu menu(this);
    if (root || group) {
        QMenu* add = menu.addMenu(QStringLiteral("Добавить"));
        appendAction(add, QStringLiteral("Группа"), QStringLiteral("add:group"));
        appendAction(add, QStringLiteral("Поле ввода"), QStringLiteral("add:field:0"));
        appendAction(add, QStringLiteral("Флажок"), QStringLiteral("add:field:1"));
        appendAction(add, QStringLiteral("Переключатель"), QStringLiteral("add:field:2"));
        appendAction(add, QStringLiteral("Поле даты"), QStringLiteral("add:field:3"));
        appendAction(add, QStringLiteral("Надпись"), QStringLiteral("add:field:4"));
        add->addSeparator();
        appendAction(add, QStringLiteral("Кнопка"), QStringLiteral("add:button:0"));
        appendAction(add, QStringLiteral("Кнопка по умолчанию"), QStringLiteral("add:button:1"));
        appendAction(add, QStringLiteral("Команда"), QStringLiteral("add:button:2"));
        add->addSeparator();
        appendAction(add, QStringLiteral("Таблица"), QStringLiteral("add:table"));
        appendAction(add, QStringLiteral("Разделитель"), QStringLiteral("add:decoration"));
    } else if (table) {
        QMenu* add = menu.addMenu(QStringLiteral("Добавить"));
        appendAction(add, QStringLiteral("Колонка"), QStringLiteral("add:column"));
    }
    if (!root) {
        if (menu.actions().isEmpty()) {
            menu.addSeparator();
        }
        appendAction(&menu, QStringLiteral("Дублировать"), QStringLiteral("duplicate"));
        appendAction(&menu, QStringLiteral("Удалить"), QStringLiteral("remove"));
        menu.addSeparator();
        appendAction(&menu, QStringLiteral("Выше"), QStringLiteral("up"));
        appendAction(&menu, QStringLiteral("Ниже"), QStringLiteral("down"));
        appendAction(&menu, QStringLiteral("В корень формы"), QStringLiteral("root"));
    }
    QAction* chosen = menu.exec(viewport()->mapToGlobal(position));
    if (chosen == nullptr) {
        return;
    }
    const QString action = chosen->data().toString();
    if (!action.isEmpty()) {
        emit actionRequested(id, action);
    }
}


