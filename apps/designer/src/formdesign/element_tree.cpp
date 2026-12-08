#include "element_tree.h"

#include "form_design_common.h"
#include "metadata_icons.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QTreeWidgetItemIterator>

#include <algorithm>

namespace {

constexpr int kIdRole = Qt::UserRole;
constexpr int kTypeRole = Qt::UserRole + 1;
constexpr int kFieldRole = Qt::UserRole + 2;
constexpr int kButtonRole = Qt::UserRole + 3;
constexpr int kNameRole = Qt::UserRole + 4;

QString idText(const v8::base::Guid& id) {
    return QString::fromStdString(id.toAsciiString());
}

v8::base::Guid parseId(const QString& text) {
    return v8::base::Guid::parse(text.toStdString()).value_or(v8::base::Guid{});
}

QString elementText(const v8::formdesign::Element& element) {
    const QString name = v8::formdesign::ui::toQString(element.name);
    const QString title = v8::formdesign::ui::toQString(element.title);
    if (!title.isEmpty() && title != name) {
        return name + QStringLiteral(" — ") + title;
    }
    return name;
}

QAction* appendAction(QMenu* menu, const QString& title, const QString& action,
                      bool enabled = true) {
    QAction* item = menu->addAction(title);
    item->setData(action);
    item->setEnabled(enabled);
    return item;
}

bool clipboardHasElements() {
    const QMimeData* mime = QApplication::clipboard()->mimeData();
    return mime != nullptr &&
           mime->hasFormat(QLatin1String(v8::formdesign::ui::kElementsMimeType));
}

QString draggedElementId(const QMimeData* mime) {
    if (mime == nullptr ||
        !mime->hasFormat(QLatin1String(v8::formdesign::ui::kElementIdMimeType))) {
        return {};
    }
    return QString::fromUtf8(
        mime->data(QLatin1String(v8::formdesign::ui::kElementIdMimeType)));
}

} // namespace

/// Редактор имени в строке дерева: показывает и принимает только имя элемента
/// (без « — заголовок»), а после Enter отдаёт его дереву.  Документ меняет
/// FormDesigner, поэтому текст строки здесь не подменяется до пересборки.
class ElementNameDelegate : public QStyledItemDelegate {
public:
    explicit ElementNameDelegate(ElementTree* tree, QObject* parent = nullptr)
        : QStyledItemDelegate(parent), tree_(tree) {}

    QWidget* createEditor(QWidget* parent, const QStyleOptionViewItem&,
                          const QModelIndex&) const override {
        auto* editor = new QLineEdit(parent);
        editor->setObjectName(QStringLiteral("formElementRenameEditor"));
        editor->setFrame(false);
        editor->setMaxLength(128);
        return editor;
    }

    void setEditorData(QWidget* editor, const QModelIndex& index) const override {
        auto* line = static_cast<QLineEdit*>(editor);
        line->setText(index.data(kNameRole).toString());
        line->selectAll();
    }

    void setModelData(QWidget* editor, QAbstractItemModel*,
                      const QModelIndex& index) const override {
        tree_->finishRename(index, static_cast<QLineEdit*>(editor)->text());
    }

    void updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option,
                              const QModelIndex&) const override {
        editor->setGeometry(option.rect);
    }

private:
    ElementTree* tree_;
};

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
    setItemDelegateForColumn(0, new ElementNameDelegate(this, this));

    // Перетаскивание строк — перенос элемента между группами.  DnD не меняет
    // документ сам: dropEvent только сообщает moveRequested, а команду с undo
    // выполняет FormDesigner.
    setDragEnabled(true);
    setAcceptDrops(true);
    setDropIndicatorShown(false);
    setDragDropMode(QAbstractItemView::DragDrop);
    setDefaultDropAction(Qt::MoveAction);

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
    clearDropHint();

    auto* root = new QTreeWidgetItem(this);
    root->setText(0, QStringLiteral("Форма «%1»")
                         .arg(v8::formdesign::ui::toQString(document_->title)));
    root->setText(1, QStringLiteral("Форма"));
    root->setIcon(0, MetadataIcons::icon(QStringLiteral("form")));
    root->setData(0, kIdRole, QString());
    root->setData(0, kTypeRole, static_cast<int>(v8::form::ItemType::Other));
    root->setData(0, kNameRole,
                  v8::formdesign::ui::toQString(document_->title));
    root->setExpanded(true);

    for (const v8::formdesign::Element& element : document_->items) {
        addItem(root, element);
    }
    expandAll();

    if (!filter_.isEmpty()) {
        for (int index = 0; index < topLevelItemCount(); ++index) {
            applyFilter(topLevelItem(index));
        }
    }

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
    item->setFlags(item->flags() | Qt::ItemIsEditable);
    item->setText(0, elementText(element));
    item->setText(1, v8::formdesign::ui::toQString(
                         v8::formdesign::designerKindTitle(element)));
    item->setData(0, kIdRole, idText(element.id));
    item->setData(0, kTypeRole, static_cast<int>(element.type));
    item->setData(0, kFieldRole, static_cast<int>(element.fieldKind));
    item->setData(0, kButtonRole, static_cast<int>(element.buttonKind));
    item->setData(0, kNameRole, v8::formdesign::ui::toQString(element.name));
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
    if (!filter_.isEmpty() && item != nullptr && item->isHidden()) {
        // Выбор пришёл не из дерева (холст, инспектор, поиск имени): фильтр
        // не должен прятать выбранный элемент.
        setFilter(QString());
        emit filterReset();
        item = itemById(id);
        if (item == nullptr) {
            item = topLevelItem(0);
        }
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

void ElementTree::beginRename() {
    QTreeWidgetItem* item = currentItem();
    if (item == nullptr || item->data(0, kIdRole).toString().isEmpty()) {
        return;
    }
    editItem(item, 0);
}

void ElementTree::finishRename(const QModelIndex& index, const QString& name) {
    if (!index.isValid() || index.column() != 0) {
        return;
    }
    QTreeWidgetItem* item = itemFromIndex(index);
    if (item == nullptr) {
        return;
    }
    const QString id = item->data(0, kIdRole).toString();
    const QString trimmed = name.trimmed();
    if (id.isEmpty() || trimmed.isEmpty() ||
        trimmed == item->data(0, kNameRole).toString()) {
        return;
    }
    // Редактор ещё открыт: пересборка дерева из applyDocument прямо здесь
    // уничтожила бы его внутри обработчика commitData.  Отдаём имя следующей
    // итерацией цикла событий.
    QTimer::singleShot(0, this, [this, id, trimmed] {
        emit renameRequested(id, trimmed);
    });
}

void ElementTree::setFilter(const QString& needle) {
    filter_ = needle.trimmed();
    if (topLevelItemCount() == 0) {
        return;
    }
    updating_ = true;
    QSignalBlocker blocker(this);
    for (int index = 0; index < topLevelItemCount(); ++index) {
        applyFilter(topLevelItem(index));
    }
    updating_ = false;
    viewport()->update();
}

bool ElementTree::matchesFilter(const QTreeWidgetItem* item) const {
    if (filter_.isEmpty()) {
        return true;
    }
    return item->text(0).contains(filter_, Qt::CaseInsensitive) ||
           item->text(1).contains(filter_, Qt::CaseInsensitive) ||
           item->toolTip(0).contains(filter_, Qt::CaseInsensitive);
}

bool ElementTree::applyFilter(QTreeWidgetItem* item) {
    bool selfMatch = matchesFilter(item);
    bool childMatch = false;
    for (int index = 0; index < item->childCount(); ++index) {
        if (applyFilter(item->child(index))) {
            childMatch = true;
        }
    }
    const bool visible = selfMatch || childMatch;
    item->setHidden(!visible);
    if (!filter_.isEmpty() && visible) {
        item->setExpanded(true);
    }
    return visible;
}

bool ElementTree::selectFirstMatch() {
    if (filter_.isEmpty() || topLevelItemCount() == 0) {
        return false;
    }
    QTreeWidgetItemIterator it(const_cast<ElementTree*>(this));
    while (*it != nullptr) {
        QTreeWidgetItem* item = *it;
        if (!item->isHidden() && !item->data(0, kIdRole).toString().isEmpty() &&
            matchesFilter(item)) {
            setCurrentItem(item);
            scrollToItem(item);
            return true;
        }
        ++it;
    }
    return false;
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
    if (item != currentItem()) {
        // В 1С правая кнопка сначала выделяет строку: свойства и команды
        // относятся именно к элементу под курсором.
        setCurrentItem(item);
    }
    const QString id = item->data(0, kIdRole).toString();
    const int typeValue = item->data(0, kTypeRole).toInt();
    const bool root = id.isEmpty();
    const auto type = static_cast<v8::form::ItemType>(typeValue);
    const bool group = type == v8::form::ItemType::Group;
    const bool table = type == v8::form::ItemType::Table;
    const bool hasElements = clipboardHasElements();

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
        appendAction(&menu, QStringLiteral("Переименовать"), QStringLiteral("rename"))
            ->setShortcut(QKeySequence(Qt::Key_F2));
        menu.addSeparator();
        appendAction(&menu, QStringLiteral("Копировать"), QStringLiteral("copy"))
            ->setShortcut(QKeySequence::Copy);
        appendAction(&menu, QStringLiteral("Вырезать"), QStringLiteral("cut"))
            ->setShortcut(QKeySequence::Cut);
        appendAction(&menu, QStringLiteral("Вставить"), QStringLiteral("paste"), hasElements)
            ->setShortcut(QKeySequence::Paste);
        appendAction(&menu, QStringLiteral("Дублировать"), QStringLiteral("duplicate"))
            ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
        appendAction(&menu, QStringLiteral("Удалить"), QStringLiteral("remove"))
            ->setShortcut(QKeySequence::Delete);
        menu.addSeparator();
        appendAction(&menu, QStringLiteral("Выше"), QStringLiteral("up"));
        appendAction(&menu, QStringLiteral("Ниже"), QStringLiteral("down"));
        appendAction(&menu, QStringLiteral("В корень формы"), QStringLiteral("root"));
    } else {
        menu.addSeparator();
        appendAction(&menu, QStringLiteral("Вставить"), QStringLiteral("paste"), hasElements)
            ->setShortcut(QKeySequence::Paste);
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

void ElementTree::keyPressEvent(QKeyEvent* event) {
    QTreeWidgetItem* item = currentItem();
    const QString id = item != nullptr ? item->data(0, kIdRole).toString() : QString();
    const bool root = id.isEmpty();
    const bool control = event->modifiers() == Qt::ControlModifier;

    switch (event->key()) {
    case Qt::Key_F2:
        beginRename();
        event->accept();
        return;
    case Qt::Key_Delete:
        if (!root) {
            emit actionRequested(id, QStringLiteral("remove"));
        }
        event->accept();
        return;
    case Qt::Key_Escape:
        if (!filter_.isEmpty()) {
            setFilter(QString());
            event->accept();
            return;
        }
        break;
    default:
        break;
    }

    if (control && !root) {
        switch (event->key()) {
        case Qt::Key_C:
            emit actionRequested(id, QStringLiteral("copy"));
            event->accept();
            return;
        case Qt::Key_X:
            emit actionRequested(id, QStringLiteral("cut"));
            event->accept();
            return;
        case Qt::Key_D:
            emit actionRequested(id, QStringLiteral("duplicate"));
            event->accept();
            return;
        default:
            break;
        }
    }
    if (control && event->key() == Qt::Key_V) {
        emit actionRequested(id, QStringLiteral("paste"));
        event->accept();
        return;
    }
    QTreeWidget::keyPressEvent(event);
}

bool ElementTree::canDrop(const QString& id, const QString& parentId) const {
    if (document_ == nullptr || id.isEmpty()) {
        return false;
    }
    const v8::base::Guid draggedId = parseId(id);
    const v8::formdesign::Element* moving = document_->find(draggedId);
    if (moving == nullptr) {
        return false;
    }
    if (parentId.isEmpty()) {
        return v8::formdesign::FormDocument::canBeRootChild(moving->type);
    }
    const v8::formdesign::Element* parent = document_->find(parseId(parentId));
    if (parent == nullptr) {
        return false;
    }
    // Контейнер не может быть самим элементом или его потомком.
    for (const v8::formdesign::Element* cursor = parent; cursor != nullptr;
         cursor = document_->parentOf(cursor->id)) {
        if (cursor->id == draggedId) {
            return false;
        }
    }
    return v8::formdesign::FormDocument::canContain(parent->type, moving->type);
}

ElementTree::DropTarget ElementTree::targetAt(const QPoint& position) const {
    DropTarget target;
    QTreeWidgetItem* item = itemAt(position);
    if (item == nullptr) {
        // Ниже последней строки — в конец формы.
        target.parentId = QString();
        target.index = -1;
        target.position = QAbstractItemView::OnViewport;
        return target;
    }
    target.item = item;
    target.position = QAbstractItemView::OnItem;
    if (item->data(0, kIdRole).toString().isEmpty()) {
        // Строка «Форма»: и выше, и ниже неё — корень формы.
        target.parentId = QString();
        target.index = -1;
        return target;
    }

    const QRect rect = visualItemRect(item);
    const int edge = std::max(4, rect.height() / 4);
    QAbstractItemView::DropIndicatorPosition where = QAbstractItemView::OnItem;
    if (position.y() < rect.top() + edge) {
        where = QAbstractItemView::AboveItem;
    } else if (position.y() > rect.bottom() - edge) {
        where = QAbstractItemView::BelowItem;
    }

    const auto type =
        static_cast<v8::form::ItemType>(item->data(0, kTypeRole).toInt());
    if (where == QAbstractItemView::OnItem) {
        if (type == v8::form::ItemType::Group ||
            type == v8::form::ItemType::Table) {
            // На контейнер — в конец его содержимого.
            target.parentId = item->data(0, kIdRole).toString();
            target.index = -1;
            return target;
        }
        // На поле/кнопку — вставить после неё, как строка списка.
        where = QAbstractItemView::BelowItem;
    }

    QTreeWidgetItem* parentItem = item->parent();
    if (parentItem == nullptr) {
        target.parentId = QString();
        target.index = -1;
    } else {
        target.parentId = parentItem->data(0, kIdRole).toString();
        target.index = parentItem->indexOfChild(item) +
                       (where == QAbstractItemView::BelowItem ? 1 : 0);
    }
    target.position = where;
    return target;
}

void ElementTree::updateDropHint(const DropTarget& target) {
    dropItem_ = target.item;
    dropPosition_ = target.position;
    dropValid_ = target.valid;
    viewport()->update();
}

void ElementTree::clearDropHint() {
    if (dropItem_ == nullptr && !dropValid_ &&
        dropPosition_ == QAbstractItemView::OnViewport) {
        return;
    }
    dropItem_ = nullptr;
    dropPosition_ = QAbstractItemView::OnViewport;
    dropValid_ = false;
    viewport()->update();
}

void ElementTree::startDrag(Qt::DropActions supportedActions) {
    Q_UNUSED(supportedActions);
    QTreeWidgetItem* item = currentItem();
    if (item == nullptr) {
        return;
    }
    const QString id = item->data(0, kIdRole).toString();
    if (id.isEmpty()) {
        return;
    }
    auto* mime = new QMimeData();
    mime->setData(QLatin1String(v8::formdesign::ui::kElementIdMimeType), id.toUtf8());
    auto* drag = new QDrag(this);
    drag->setMimeData(mime);
    const QPixmap pixmap = item->icon(0).pixmap(QSize(16, 16));
    if (!pixmap.isNull()) {
        drag->setPixmap(pixmap);
    }
    drag->exec(Qt::MoveAction);
}

void ElementTree::dragEnterEvent(QDragEnterEvent* event) {
    if (draggedElementId(event->mimeData()).isEmpty()) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::MoveAction);
    event->accept();
}

void ElementTree::dragMoveEvent(QDragMoveEvent* event) {
    const QString id = draggedElementId(event->mimeData());
    if (id.isEmpty()) {
        clearDropHint();
        event->ignore();
        return;
    }
    DropTarget target = targetAt(event->position().toPoint());
    target.valid = canDrop(id, target.parentId);
    updateDropHint(target);
    if (target.valid) {
        event->setDropAction(Qt::MoveAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void ElementTree::dragLeaveEvent(QDragLeaveEvent* event) {
    Q_UNUSED(event);
    clearDropHint();
}

void ElementTree::dropEvent(QDropEvent* event) {
    const QString id = draggedElementId(event->mimeData());
    if (id.isEmpty()) {
        event->ignore();
        return;
    }
    const DropTarget target = targetAt(event->position().toPoint());
    clearDropHint();
    if (!canDrop(id, target.parentId)) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::MoveAction);
    event->accept();
    const QString parentId = target.parentId;
    const int index = target.index;
    // Дерево пересоберётся после команды: отдаём перенос следующей итерацией,
    // чтобы не уничтожать состояние обработчика drop внутри него самого.
    QTimer::singleShot(0, this, [this, id, parentId, index] {
        emit moveRequested(id, parentId, index);
    });
}

void ElementTree::paintEvent(QPaintEvent* event) {
    QTreeWidget::paintEvent(event);
    if (!dropValid_) {
        return;
    }
    QPainter painter(viewport());
    QPen pen(palette().highlight().color(), 2);
    painter.setPen(pen);
    if (dropPosition_ == QAbstractItemView::OnViewport) {
        const int y = viewport()->height() - 3;
        painter.drawLine(0, y, viewport()->width(), y);
        return;
    }
    if (dropItem_ == nullptr) {
        return;
    }
    const QRect rect = visualItemRect(dropItem_);
    switch (dropPosition_) {
    case QAbstractItemView::AboveItem:
        painter.drawLine(rect.left(), rect.top(), rect.right(), rect.top());
        break;
    case QAbstractItemView::BelowItem:
        painter.drawLine(rect.left(), rect.bottom(), rect.right(), rect.bottom());
        break;
    case QAbstractItemView::OnItem:
        painter.drawRect(rect.adjusted(0, 0, -1, -1));
        break;
    case QAbstractItemView::OnViewport:
        break;
    }
}
