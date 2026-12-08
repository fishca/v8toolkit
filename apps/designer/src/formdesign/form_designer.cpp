#include "form_designer.h"

#include "element_palette.h"
#include "element_tree.h"
#include "form_canvas.h"
#include "form_design_common.h"
#include "form_document_json.h"
#include "form_inspector.h"
#include "shell/chrome.h"

#include <QApplication>
#include <QClipboard>
#include <QFrame>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QRegularExpression>
#include <QSplitter>
#include <QStringList>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>
#include <utility>

namespace {

QString idString(const v8::base::Guid& id) {
    return QString::fromStdString(id.toAsciiString());
}

v8::base::Guid parseId(const QString& text) {
    return v8::base::Guid::parse(text.toStdString()).value_or(v8::base::Guid{});
}

/// Совпадает ли порядок и вложенность элементов до и после правки: команда
/// перетаскивания может не изменить документ (элемент уже стоит на месте), и
/// такая «правка» не должна попадать в undo-стек и делать форму изменённой.
bool sameElements(const std::vector<v8::formdesign::Element>& left,
                  const std::vector<v8::formdesign::Element>& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (left[i].id != right[i].id ||
            !sameElements(left[i].children, right[i].children)) {
            return false;
        }
    }
    return true;
}

std::vector<v8::formdesign::Element> clipboardElements(QString* error) {
    const QMimeData* mime = QApplication::clipboard()->mimeData();
    if (mime == nullptr ||
        !mime->hasFormat(QLatin1String(v8::formdesign::ui::kElementsMimeType))) {
        return {};
    }
    const QJsonDocument json = QJsonDocument::fromJson(
        mime->data(QLatin1String(v8::formdesign::ui::kElementsMimeType)));
    if (!json.isArray()) {
        if (error != nullptr) {
            *error = QStringLiteral("В буфере обмена не список элементов формы.");
        }
        return {};
    }
    std::vector<v8::formdesign::Element> elements;
    QString parseError;
    if (!v8::formdesign::elementsFromJson(json.array(), &elements, &parseError)) {
        if (error != nullptr) {
            *error = parseError;
        }
        return {};
    }
    return elements;
}

/// При вставке из другой формы поле может ссылаться на реквизит, которого в
/// этой форме нет.  Такой DataPath отвязывается: иначе документ становится
/// невалидным и не сохраняется (validate отвергает неизвестный реквизит).
void detachUnknownAttributes(const v8::formdesign::FormDocument& document,
                             v8::formdesign::Element* element, int* detached) {
    if (element == nullptr) {
        return;
    }
    if (!element->dataPath.empty()) {
        bool found = false;
        for (const v8::formdesign::Attribute& attribute : document.attributes) {
            if (attribute.name == element->dataPath) {
                found = true;
                break;
            }
        }
        if (!found) {
            element->dataPath.clear();
            ++*detached;
        }
    }
    for (v8::formdesign::Element& child : element->children) {
        detachUnknownAttributes(document, &child, detached);
    }
}

} // namespace

class DocumentCommand : public QUndoCommand {
public:
    DocumentCommand(FormDesigner* owner, v8::formdesign::FormDocument before,
                    v8::formdesign::FormDocument after, const QString& text)
        : QUndoCommand(text), owner_(owner), before_(std::move(before)), after_(std::move(after)) {}

    void undo() override {
        owner_->applyDocument(before_);
    }
    void redo() override {
        owner_->applyDocument(after_);
    }

private:
    FormDesigner* owner_;
    v8::formdesign::FormDocument before_;
    v8::formdesign::FormDocument after_;
};

FormDesigner::FormDesigner(QWidget* parent, bool externalPanels)
    : QWidget(parent), externalPanels_(externalPanels) {
    setObjectName(QStringLiteral("formDesignerRoot"));
    undo_ = new QUndoStack(this);
    undo_->setUndoLimit(100);
    buildUi();

    connect(undo_, &QUndoStack::canUndoChanged, this, &FormDesigner::canUndoChanged);
    connect(undo_, &QUndoStack::canRedoChanged, this, &FormDesigner::canRedoChanged);
    connect(undo_, &QUndoStack::cleanChanged, this, [this](bool clean) {
        emit dirtyChanged(!clean);
        updateTitle();
    });
    connect(undo_, &QUndoStack::indexChanged, this, [this](int) { updateTitle(); });

    newDocument();
}

FormDesigner::~FormDesigner() {
    // QUndoStack — QObject-ребёнок и разрушается уже после тела деструктора
    // конструктора; перед разрушением он может сообщить `canUndoChanged` или
    // `cleanChanged`, а подписчики ходят в `this`.  Отключаем сигналы, пока
    // объект ещё жив (Debug иначе падает на проверке типа объекта).
    if (undo_ != nullptr) {
        undo_->blockSignals(true);
    }
}

void FormDesigner::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setObjectName(QStringLiteral("formDesignerSplitter"));

    // Левая колонка: палитра «Элементы» над деревом «Структура формы».
    // Владелец панели — конструктор, но в док-режиме в раскладку окна формы
    // она не входит: её забирает MainWindow и ставит отдельной панелью.
    structurePanel_ = new QWidget(this);
    structurePanel_->setObjectName(QStringLiteral("formDesignerLeft"));
    auto* left = structurePanel_;
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(10, 10, 10, 10);
    leftLayout->setSpacing(6);
    auto* paletteTitle =
        v8::shell::label(QStringLiteral("Элементы"), v8::shell::LabelRole::Section, left);
    paletteTitle->setObjectName(QStringLiteral("designerSection"));
    palette_ = new ElementPalette(left);
    palette_->setMinimumHeight(230);
    auto* treeTitle =
        v8::shell::label(QStringLiteral("Структура формы"), v8::shell::LabelRole::Section, left);
    treeTitle->setObjectName(QStringLiteral("designerSection"));
    structureSearch_ =
        new v8::shell::TreeFilterEdit(QStringLiteral("Поиск по структуре формы…"), left);
    structureSearch_->setObjectName(QStringLiteral("formStructureSearch"));
    tree_ = new ElementTree(left);
    tree_->setMinimumHeight(220);
    leftLayout->addWidget(paletteTitle);
    leftLayout->addWidget(palette_, 2);
    leftLayout->addWidget(treeTitle);
    leftLayout->addWidget(structureSearch_);
    leftLayout->addWidget(tree_, 3);

    auto* center = new QWidget(splitter);
    center->setObjectName(QStringLiteral("formDesignerCenter"));
    auto* centerLayout = new QVBoxLayout(center);
    centerLayout->setContentsMargins(0, 0, 0, 0);
    centerLayout->setSpacing(0);
    canvas_ = new FormCanvas(center);
    canvas_->setMinimumWidth(420);
    centerLayout->addWidget(canvas_, 1);

    inspector_ = new FormInspector(this);

    if (externalPanels_) {
        // Панели уходят в доки MainWindow; в окне формы остаётся один холст.
        // Пока их не забрали, панели спрятаны — иначе они всплыли бы поверх
        // раскладки нулевого размера.
        left->hide();
        inspector_->hide();
        splitter->addWidget(center);
        splitter->setStretchFactor(0, 1);
    } else {
        splitter->addWidget(left);
        splitter->addWidget(center);
        splitter->addWidget(inspector_);
        splitter->setStretchFactor(0, 0);
        splitter->setStretchFactor(1, 1);
        splitter->setStretchFactor(2, 0);
        splitter->setSizes({300, 680, 300});
    }
    root->addWidget(splitter, 1);

    connect(palette_, &ElementPalette::addRequested, this,
            [this](int type, int fieldKind, int buttonKind) {
                addElement(type, fieldKind, buttonKind);
            });
    connect(tree_, &ElementTree::selected, this, [this](const QString& id) {
        selectElement(id);
    });
    connect(tree_, &ElementTree::actionRequested, this,
            [this](const QString& id, const QString& action) {
                handleAction(id, action);
            });
    connect(tree_, &ElementTree::renameRequested, this,
            [this](const QString& id, const QString& name) {
                renameElement(id, name);
            });
    connect(tree_, &ElementTree::moveRequested, this,
            [this](const QString& id, const QString& parentId, int index) {
                moveElement(id, parentId, index);
            });
    connect(structureSearch_, &QLineEdit::textChanged, tree_, &ElementTree::setFilter);
    // Дерево сняло фильтр, чтобы показать выбранный не из него элемент:
    // очищаем и текст поиска, иначе он расходится с видимыми строками.
    connect(tree_, &ElementTree::filterReset, structureSearch_, &QLineEdit::clear);
    connect(structureSearch_, &QLineEdit::returnPressed, this, [this] {
        if (!tree_->selectFirstMatch()) {
            emit statusMessage(QStringLiteral("В структуре формы ничего не найдено."));
        }
    });
    connect(canvas_, &FormCanvas::selected, this, [this](const QString& id) {
        selectElement(id);
    });
    connect(canvas_, &FormCanvas::elementDropped, this,
            [this](const QString& target, int type, int fieldKind, int buttonKind) {
                addElementTo(target, type, fieldKind, buttonKind);
            });
    connect(inspector_, &FormInspector::formTitleChanged, this,
            &FormDesigner::changeFormTitle);
    connect(inspector_, &FormInspector::attributeAdded, this, &FormDesigner::addAttribute);
    connect(inspector_, &FormInspector::attributeRemoved, this, &FormDesigner::removeAttribute);
    connect(inspector_, &FormInspector::attributeChanged, this,
            &FormDesigner::changeAttribute);
    connect(inspector_, &FormInspector::elementPropertyChanged, this,
            &FormDesigner::applyProperty);
    connect(inspector_, &FormInspector::addColumnRequested, this, [this](const QString& tableId) {
        addElementTo(tableId, static_cast<int>(v8::form::ItemType::Column),
                     static_cast<int>(v8::form::FieldKind::Input),
                     static_cast<int>(v8::formdesign::ButtonKind::Normal));
    });
}

void FormDesigner::newDocument() {
    document_ = v8::formdesign::FormDocument{};
    filePath_.clear();
    selectedId_.clear();
    clearStructureFilter();
    undo_->clear();
    undo_->setClean();
    applyDocument(document_);
    emit statusMessage(QStringLiteral("Новая форма"));
}

QString FormDesigner::filePath() const {
    return filePath_;
}

QString FormDesigner::displayTitle() const {
    const QString title =
        document_.title.empty() ? QStringLiteral("Новая форма")
                                : v8::formdesign::ui::toQString(document_.title);
    return isDirty() ? title + QStringLiteral(" *") : title;
}

bool FormDesigner::isDirty() const {
    return undo_ != nullptr && !undo_->isClean();
}

bool FormDesigner::canUndo() const {
    return undo_ != nullptr && undo_->canUndo();
}

bool FormDesigner::canRedo() const {
    return undo_ != nullptr && undo_->canRedo();
}

void FormDesigner::undo() {
    if (undo_ != nullptr) {
        undo_->undo();
    }
}

void FormDesigner::redo() {
    if (undo_ != nullptr) {
        undo_->redo();
    }
}

bool FormDesigner::load(const QString& path, QString* error) {
    v8::formdesign::FormDocument loaded;
    if (!v8::formdesign::loadDocument(path, &loaded, error)) {
        return false;
    }
    document_ = std::move(loaded);
    filePath_ = path;
    selectedId_.clear();
    clearStructureFilter();
    undo_->clear();
    undo_->setClean();
    applyDocument(document_);
    emit statusMessage(QStringLiteral("Открыта форма: ") + path);
    return true;
}

bool FormDesigner::save(QString* error) {
    if (filePath_.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("У формы ещё нет имени файла — выберите «Сохранить как…».");
        }
        return false;
    }
    return saveAs(filePath_, error);
}

bool FormDesigner::saveAs(const QString& path, QString* error) {
    if (!v8::formdesign::saveDocument(document_, path, error)) {
        return false;
    }
    filePath_ = path;
    undo_->setClean();
    updateTitle();
    emit statusMessage(QStringLiteral("Сохранено: ") + path);
    return true;
}

void FormDesigner::applyDocument(const v8::formdesign::FormDocument& document) {
    document_ = document;
    if (!selectedId_.isEmpty() && element(selectedId_) == nullptr) {
        selectedId_.clear();
    }
    tree_->setDocument(document_);
    tree_->selectElement(selectedId_);
    canvas_->setDocument(document_);
    canvas_->setSelection(selectedId_);
    inspector_->setDocument(document_, selectedId_);
    updateTitle();
    emit selectionChanged(!selectedId_.isEmpty());
}

void FormDesigner::commit(const v8::formdesign::FormDocument& before, const QString& text) {
    if (undo_ == nullptr) {
        return;
    }
    undo_->push(new DocumentCommand(this, before, document_, text));
}

void FormDesigner::updateTitle() {
    emit titleChanged();
}

void FormDesigner::setSelection(const QString& id) {
    selectedId_ = id;
    if (!selectedId_.isEmpty() && element(selectedId_) == nullptr) {
        selectedId_.clear();
    }
    tree_->selectElement(selectedId_);
    canvas_->setSelection(selectedId_);
    inspector_->setDocument(document_, selectedId_);
    emit selectionChanged(!selectedId_.isEmpty());
}

void FormDesigner::selectElement(const QString& id) {
    if (id != selectedId_) {
        setSelection(id);
    }
}

bool FormDesigner::selectElementByName(const QString& name) {
    const auto find = [&name](const auto& self,
                              const std::vector<v8::formdesign::Element>& items)
        -> const v8::formdesign::Element* {
        for (const v8::formdesign::Element& item : items) {
            if (v8::formdesign::ui::toQString(item.name) == name) {
                return &item;
            }
            if (const v8::formdesign::Element* found = self(self, item.children)) {
                return found;
            }
        }
        return nullptr;
    };
    const v8::formdesign::Element* found = find(find, document_.items);
    if (found == nullptr) {
        return false;
    }
    setSelection(idString(found->id));
    return true;
}

v8::formdesign::Element* FormDesigner::element(const QString& id) {
    return const_cast<v8::formdesign::Element*>(
        static_cast<const FormDesigner*>(this)->element(id));
}

const v8::formdesign::Element* FormDesigner::element(const QString& id) const {
    if (id.isEmpty()) {
        return nullptr;
    }
    const v8::base::Guid guid = parseId(id);
    if (guid.isNull()) {
        return nullptr;
    }
    return document_.find(guid);
}

bool FormDesigner::nameUsedByOther(const QString& name, const QString& exceptId) const {
    const std::function<bool(const std::vector<v8::formdesign::Element>&)> search =
        [&](const std::vector<v8::formdesign::Element>& items) {
            for (const v8::formdesign::Element& item : items) {
                if (idString(item.id) != exceptId &&
                    v8::formdesign::ui::toQString(item.name) == name) {
                    return true;
                }
                if (search(item.children)) {
                    return true;
                }
            }
            return false;
        };
    return search(document_.items);
}

void FormDesigner::addElement(int type, int fieldKind, int buttonKind) {
    const auto itemType = static_cast<v8::form::ItemType>(type);
    QString parentId;
    const v8::formdesign::Element* selected = element(selectedId_);
    if (itemType == v8::form::ItemType::Column) {
        if (selected != nullptr && selected->type == v8::form::ItemType::Table) {
            parentId = selectedId_;
        } else if (selected != nullptr) {
            const v8::formdesign::Element* parent = document_.parentOf(parseId(selectedId_));
            if (parent != nullptr && parent->type == v8::form::ItemType::Table) {
                parentId = idString(parent->id);
            }
        }
        if (parentId.isEmpty()) {
            emit statusMessage(QStringLiteral("Колонку можно добавить только в таблицу."));
            return;
        }
    } else if (selected != nullptr && selected->type == v8::form::ItemType::Group) {
        parentId = selectedId_;
    } else if (selected != nullptr) {
        const v8::formdesign::Element* parent = document_.parentOf(parseId(selectedId_));
        parentId = parent != nullptr ? idString(parent->id) : QString();
    }
    addElementTo(parentId, type, fieldKind, buttonKind);
}

void FormDesigner::addElementTo(const QString& parentId, int type, int fieldKind, int buttonKind) {
    const auto itemType = static_cast<v8::form::ItemType>(type);
    v8::formdesign::Element* parent = element(parentId);
    if (!parentId.isEmpty() && parent == nullptr) {
        emit statusMessage(QStringLiteral("Не найден контейнер для нового элемента."));
        return;
    }
    if (itemType == v8::form::ItemType::Column) {
        if (parent == nullptr || parent->type != v8::form::ItemType::Table) {
            emit statusMessage(QStringLiteral("Колонку можно добавить только в таблицу."));
            return;
        }
    } else if (parent != nullptr && parent->type == v8::form::ItemType::Table) {
        emit statusMessage(QStringLiteral("В таблицу можно добавить только колонку."));
        return;
    }

    const v8::formdesign::FormDocument before = document_;
    v8::formdesign::Element element = v8::formdesign::makeElement(
        itemType, static_cast<v8::form::FieldKind>(fieldKind),
        static_cast<v8::formdesign::ButtonKind>(buttonKind));
    element.name = document_.uniqueName(v8::formdesign::defaultElementName(
        itemType, static_cast<v8::form::FieldKind>(fieldKind)));
    element.title = element.name;

    if (itemType == v8::form::ItemType::Table) {
        for (int i = 0; i < 2; ++i) {
            v8::formdesign::Element column = v8::formdesign::makeElement(
                v8::form::ItemType::Column, v8::form::FieldKind::Input);
            column.name = document_.uniqueName(u"Колонка");
            column.title = column.name;
            element.children.push_back(std::move(column));
        }
    }

    const v8::base::Guid newId = element.id;
    const std::size_t index = parent == nullptr ? document_.items.size() : parent->children.size();
    if (!document_.insert(parseId(parentId), index, std::move(element))) {
        emit statusMessage(QStringLiteral("Не удалось добавить элемент в выбранный контейнер."));
        return;
    }
    if (itemType == v8::form::ItemType::Table) {
        document_.normalizeNames();
        if (v8::formdesign::Element* table = document_.find(newId)) {
            for (v8::formdesign::Element& column : table->children) {
                if (column.title == u"Колонка" || column.title.empty()) {
                    column.title = column.name;
                }
            }
        }
    }
    selectedId_ = idString(newId);
    commit(before, QStringLiteral("Добавить элемент"));
}

void FormDesigner::deleteSelected() {
    removeElement(selectedId_, QStringLiteral("Удалить элемент"));
}

bool FormDesigner::removeElement(const QString& id, const QString& text) {
    if (id.isEmpty() || element(id) == nullptr) {
        return false;
    }
    const v8::formdesign::FormDocument before = document_;
    const v8::formdesign::Element* selected = element(id);
    const v8::formdesign::Element* parent =
        selected != nullptr ? document_.parentOf(selected->id) : nullptr;
    const QString parentId = parent != nullptr ? idString(parent->id) : QString();
    if (!document_.remove(parseId(id))) {
        return false;
    }
    selectedId_ = parentId;
    commit(before, text);
    return true;
}

void FormDesigner::duplicateSelected() {
    if (selectedId_.isEmpty()) {
        return;
    }
    const v8::formdesign::FormDocument before = document_;
    const v8::base::Guid copy = document_.duplicate(parseId(selectedId_));
    if (copy.isNull()) {
        return;
    }
    selectedId_ = idString(copy);
    commit(before, QStringLiteral("Дублировать элемент"));
}

void FormDesigner::moveSelected(int delta) {
    if (selectedId_.isEmpty() || delta == 0) {
        return;
    }
    const v8::base::Guid id = parseId(selectedId_);
    const v8::formdesign::Element* selected = document_.find(id);
    if (selected == nullptr) {
        return;
    }
    const v8::formdesign::Element* parent = document_.parentOf(id);
    const int index = document_.indexOf(id);
    const int count = parent != nullptr ? static_cast<int>(parent->children.size())
                                        : static_cast<int>(document_.items.size());
    const int target = std::clamp(index + delta, 0, count - 1);
    if (target == index) {
        return;
    }
    const v8::formdesign::FormDocument before = document_;
    if (!document_.move(id, parent != nullptr ? parent->id : v8::base::Guid{},
                        static_cast<std::size_t>(target))) {
        return;
    }
    commit(before, QStringLiteral("Переместить элемент"));
}

bool FormDesigner::validateElementName(const QString& name, const QString& exceptId,
                                       QString* error) const {
    static const QRegularExpression valid(
        QStringLiteral("^[A-Za-zА-Яа-яЁё_][A-Za-zА-Яа-яЁё0-9_]*$"));
    if (name.isEmpty() || !valid.match(name).hasMatch()) {
        if (error != nullptr) {
            *error = QStringLiteral("Имя должно начинаться с буквы или «_» и "
                                    "содержать только буквы, цифры и «_».");
        }
        return false;
    }
    if (nameUsedByOther(name, exceptId)) {
        if (error != nullptr) {
            *error = QStringLiteral("Элемент с именем «%1» уже есть.").arg(name);
        }
        return false;
    }
    return true;
}

bool FormDesigner::renameElement(const QString& id, const QString& name) {
    v8::formdesign::Element* target = element(id);
    if (target == nullptr) {
        return false;
    }
    const QString trimmed = name.trimmed();
    QString error;
    if (!validateElementName(trimmed, id, &error)) {
        emit statusMessage(error);
        return false;
    }
    if (v8::formdesign::ui::toQString(target->name) == trimmed) {
        return true;
    }
    const v8::formdesign::FormDocument before = document_;
    target->name = v8::formdesign::ui::toStdU16(trimmed);
    commit(before, QStringLiteral("Переименовать элемент"));
    emit statusMessage(QStringLiteral("Элемент переименован: ") + trimmed);
    return true;
}

bool FormDesigner::moveElement(const QString& id, const QString& newParentId, int index) {
    const v8::base::Guid movedId = parseId(id);
    const v8::formdesign::Element* moving = element(id);
    if (moving == nullptr) {
        return false;
    }
    v8::base::Guid parentGuid;
    if (!newParentId.isEmpty()) {
        const v8::formdesign::Element* parent = element(newParentId);
        if (parent == nullptr) {
            emit statusMessage(QStringLiteral("Не найден контейнер для переноса."));
            return false;
        }
        if (!v8::formdesign::FormDocument::canContain(parent->type, moving->type)) {
            emit statusMessage(
                QStringLiteral("Элемент «%1» нельзя вложить в «%2».")
                    .arg(v8::formdesign::ui::toQString(moving->name),
                         v8::formdesign::ui::toQString(parent->name)));
            return false;
        }
        for (const v8::formdesign::Element* cursor = parent; cursor != nullptr;
             cursor = document_.parentOf(cursor->id)) {
            if (cursor->id == movedId) {
                emit statusMessage(
                    QStringLiteral("Контейнер нельзя переместить внутрь себя."));
                return false;
            }
        }
        parentGuid = parent->id;
    } else if (!v8::formdesign::FormDocument::canBeRootChild(moving->type)) {
        emit statusMessage(QStringLiteral("Этот элемент не может лежать в корне формы."));
        return false;
    }

    int target = index;
    if (target < 0) {
        const v8::formdesign::Element* parent =
            newParentId.isEmpty() ? nullptr : element(newParentId);
        target = parent != nullptr
                     ? static_cast<int>(parent->children.size())
                     : static_cast<int>(document_.items.size());
    }
    const v8::formdesign::FormDocument before = document_;
    if (!document_.move(movedId, parentGuid, static_cast<std::size_t>(target))) {
        emit statusMessage(QStringLiteral("Не удалось переместить элемент."));
        return false;
    }
    if (sameElements(before.items, document_.items)) {
        // Элемент уже стоял на этом месте: не делаем форму изменённой ради
        // команды, которая ничего не изменила.
        document_ = before;
        return true;
    }
    selectedId_ = id;
    commit(before, QStringLiteral("Переместить элемент"));
    return true;
}

bool FormDesigner::copySelected() {
    const v8::formdesign::Element* selected = element(selectedId_);
    if (selected == nullptr) {
        emit statusMessage(QStringLiteral("Выберите элемент формы."));
        return false;
    }
    const std::vector<v8::formdesign::Element> one{*selected};
    const QJsonDocument json(v8::formdesign::elementsToJson(one));
    auto* mime = new QMimeData();
    mime->setData(QLatin1String(v8::formdesign::ui::kElementsMimeType),
                  json.toJson(QJsonDocument::Compact));
    // Текстовая копия — чтобы элемент можно было вставить в заметки или
    // разобрать вручную; для вставки в форму она не используется.
    mime->setText(QString::fromUtf8(json.toJson(QJsonDocument::Indented)));
    QApplication::clipboard()->setMimeData(mime);
    emit statusMessage(QStringLiteral("Элемент «%1» скопирован.")
                           .arg(v8::formdesign::ui::toQString(selected->name)));
    return true;
}

bool FormDesigner::cutSelected() {
    const v8::formdesign::Element* selected = element(selectedId_);
    if (selected == nullptr) {
        emit statusMessage(QStringLiteral("Выберите элемент формы."));
        return false;
    }
    const QString name = v8::formdesign::ui::toQString(selected->name);
    if (!copySelected()) {
        return false;
    }
    if (!removeElement(selectedId_, QStringLiteral("Вырезать элемент"))) {
        return false;
    }
    emit statusMessage(QStringLiteral("Элемент «%1» вырезан.").arg(name));
    return true;
}

bool FormDesigner::pasteSelected() {
    QString error;
    const std::vector<v8::formdesign::Element> elements = clipboardElements(&error);
    if (elements.empty()) {
        emit statusMessage(error.isEmpty() ? QStringLiteral("Буфер обмена пуст.")
                                           : error);
        return false;
    }
    return pasteElements(elements);
}

bool FormDesigner::pasteElements(const std::vector<v8::formdesign::Element>& elements) {
    std::vector<v8::formdesign::Element> prepared = elements;
    int detached = 0;
    for (v8::formdesign::Element& source : prepared) {
        detachUnknownAttributes(document_, &source, &detached);
    }

    const v8::formdesign::Element* selected = element(selectedId_);
    QString parentId;
    int index = -1;
    if (selected != nullptr) {
        if (selected->type == v8::form::ItemType::Group ||
            selected->type == v8::form::ItemType::Table) {
            parentId = selectedId_;
        } else {
            const v8::formdesign::Element* parent = document_.parentOf(selected->id);
            parentId = parent != nullptr ? idString(parent->id) : QString();
            index = document_.indexOf(selected->id) + 1;
        }
    } else {
        index = static_cast<int>(document_.items.size());
    }

    const v8::formdesign::Element* container =
        parentId.isEmpty() ? nullptr : element(parentId);
    for (const v8::formdesign::Element& source : prepared) {
        bool allowed = false;
        if (container == nullptr) {
            allowed = v8::formdesign::FormDocument::canBeRootChild(source.type);
        } else {
            allowed = v8::formdesign::FormDocument::canContain(container->type,
                                                               source.type);
        }
        if (!allowed) {
            emit statusMessage(
                QStringLiteral("Элемент «%1» нельзя вставить в выбранное место.")
                    .arg(v8::formdesign::ui::toQString(source.name)));
            return false;
        }
    }

    const v8::formdesign::FormDocument before = document_;
    const v8::base::Guid parentGuid = parseId(parentId);
    v8::base::Guid firstId;
    for (const v8::formdesign::Element& source : prepared) {
        int position = index;
        if (position < 0) {
            const v8::formdesign::Element* parent =
                parentId.isEmpty() ? nullptr : element(parentId);
            position = parent != nullptr
                           ? static_cast<int>(parent->children.size())
                           : static_cast<int>(document_.items.size());
        }
        const v8::base::Guid copyId = document_.insertCopy(
            parentGuid, static_cast<std::size_t>(std::max(0, position)), source);
        if (copyId.isNull()) {
            document_ = before;
            emit statusMessage(QStringLiteral("Не удалось вставить элемент."));
            return false;
        }
        if (index >= 0) {
            ++index;
        }
        if (firstId.isNull()) {
            firstId = copyId;
        }
    }
    selectedId_ = idString(firstId);
    commit(before, prepared.size() > 1 ? QStringLiteral("Вставить элементы")
                                       : QStringLiteral("Вставить элемент"));
    QString status = QStringLiteral("Вставлено элементов: %1")
                         .arg(static_cast<int>(prepared.size()));
    if (detached > 0) {
        status += QStringLiteral("; отвязано полей без реквизита: %1").arg(detached);
    }
    emit statusMessage(status);
    return true;
}

void FormDesigner::focusStructureSearch() {
    if (structureSearch_ != nullptr) {
        structureSearch_->setFocus();
        structureSearch_->selectAll();
    }
}

void FormDesigner::clearStructureFilter() {
    if (structureSearch_ != nullptr) {
        structureSearch_->clear();
    }
    if (tree_ != nullptr) {
        tree_->setFilter(QString());
    }
}

void FormDesigner::setStructureFilter(const QString& text) {
    if (structureSearch_ != nullptr) {
        structureSearch_->setText(text);
    }
}

void FormDesigner::handleAction(const QString& id, const QString& action) {
    if (action == QStringLiteral("rename")) {
        selectElement(id);
        tree_->beginRename();
        return;
    }
    if (action == QStringLiteral("copy")) {
        selectElement(id);
        copySelected();
        return;
    }
    if (action == QStringLiteral("cut")) {
        selectElement(id);
        cutSelected();
        return;
    }
    if (action == QStringLiteral("paste")) {
        // Пункт меню относится к строке под курсором: она может быть корнем
        // формы (пустой id), контейнером или полем — цель вставки выберется
        // по выделению.
        selectElement(id);
        pasteSelected();
        return;
    }
    if (action == QStringLiteral("duplicate")) {
        selectElement(id);
        duplicateSelected();
        return;
    }
    if (action == QStringLiteral("remove")) {
        selectElement(id);
        deleteSelected();
        return;
    }
    if (action == QStringLiteral("up")) {
        selectElement(id);
        moveSelected(-1);
        return;
    }
    if (action == QStringLiteral("down")) {
        selectElement(id);
        moveSelected(1);
        return;
    }
    if (action == QStringLiteral("root")) {
        moveElement(id, QString(), -1);
        return;
    }
    if (action.startsWith(QStringLiteral("add:"))) {
        const QStringList parts = action.split(QLatin1Char(':'));
        if (parts.size() < 2) {
            return;
        }
        const QString what = parts[1];
        if (what == QStringLiteral("group")) {
            addElementTo(id, static_cast<int>(v8::form::ItemType::Group),
                         static_cast<int>(v8::form::FieldKind::Input),
                         static_cast<int>(v8::formdesign::ButtonKind::Normal));
        } else if (what == QStringLiteral("table")) {
            addElementTo(id, static_cast<int>(v8::form::ItemType::Table),
                         static_cast<int>(v8::form::FieldKind::Input),
                         static_cast<int>(v8::formdesign::ButtonKind::Normal));
        } else if (what == QStringLiteral("decoration")) {
            addElementTo(id, static_cast<int>(v8::form::ItemType::Decoration),
                         static_cast<int>(v8::form::FieldKind::Label),
                         static_cast<int>(v8::formdesign::ButtonKind::Normal));
        } else if (what == QStringLiteral("column")) {
            addElementTo(id, static_cast<int>(v8::form::ItemType::Column),
                         static_cast<int>(v8::form::FieldKind::Input),
                         static_cast<int>(v8::formdesign::ButtonKind::Normal));
        } else if (what == QStringLiteral("field") && parts.size() >= 3) {
            addElementTo(id, static_cast<int>(v8::form::ItemType::Field), parts[2].toInt(),
                         static_cast<int>(v8::formdesign::ButtonKind::Normal));
        } else if (what == QStringLiteral("button") && parts.size() >= 3) {
            addElementTo(id, static_cast<int>(v8::form::ItemType::Button),
                         static_cast<int>(v8::form::FieldKind::Input), parts[2].toInt());
        }
    }
}

void FormDesigner::applyProperty(const QString& id, int property, const QVariant& value) {
    v8::formdesign::Element* selected = element(id);
    if (selected == nullptr) {
        return;
    }
    const v8::formdesign::FormDocument before = document_;
    using Property = FormInspector::Property;
    switch (static_cast<Property>(property)) {
    case Property::Name: {
        const QString name = value.toString().trimmed();
        QString error;
        if (!validateElementName(name, id, &error)) {
            emit statusMessage(error);
            inspector_->setDocument(document_, selectedId_);
            return;
        }
        selected->name = v8::formdesign::ui::toStdU16(name);
        break;
    }
    case Property::Title:
        selected->title = v8::formdesign::ui::toStdU16(value.toString());
        break;
    case Property::Visible:
        selected->visible = value.toBool();
        break;
    case Property::ShowTitle:
        selected->showTitle = value.toBool();
        break;
    case Property::TitleLocation:
        selected->titleLocation = static_cast<v8::form::TitleLocation>(value.toInt());
        break;
    case Property::Layout:
        selected->layout = static_cast<v8::formdesign::GroupLayout>(value.toInt());
        break;
    case Property::Representation:
        selected->representation =
            static_cast<v8::form::GroupRepresentation>(value.toInt());
        break;
    case Property::Collapsible:
        selected->collapsible = value.toBool();
        break;
    case Property::FieldKind:
        selected->fieldKind = static_cast<v8::form::FieldKind>(value.toInt());
        break;
    case Property::DataPath: {
        const QString path = value.toString();
        if (!path.isEmpty()) {
            bool found = false;
            for (const v8::formdesign::Attribute& attribute : document_.attributes) {
                if (v8::formdesign::ui::toQString(attribute.name) == path) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                emit statusMessage(QStringLiteral("Реквизит «%1» не найден.").arg(path));
                inspector_->setDocument(document_, selectedId_);
                return;
            }
        }
        selected->dataPath = v8::formdesign::ui::toStdU16(path);
        break;
    }
    case Property::ButtonKind:
        selected->buttonKind = static_cast<v8::formdesign::ButtonKind>(value.toInt());
        break;
    case Property::ChoiceItems: {
        selected->choiceItems.clear();
        const QStringList list = value.toStringList();
        selected->choiceItems.reserve(static_cast<std::size_t>(list.size()));
        for (const QString& item : list) {
            selected->choiceItems.push_back(v8::formdesign::ui::toStdU16(item));
        }
        break;
    }
    }
    commit(before, QStringLiteral("Изменить свойство"));
}

void FormDesigner::changeFormTitle(const QString& title) {
    if (v8::formdesign::ui::toQString(document_.title) == title) {
        return;
    }
    if (title.trimmed().isEmpty()) {
        emit statusMessage(QStringLiteral("Название формы не может быть пустым."));
        inspector_->setDocument(document_, selectedId_);
        return;
    }
    const v8::formdesign::FormDocument before = document_;
    document_.title = v8::formdesign::ui::toStdU16(title.trimmed());
    commit(before, QStringLiteral("Изменить название формы"));
}

void FormDesigner::addAttribute() {
    const v8::formdesign::FormDocument before = document_;
    v8::formdesign::Attribute attribute;
    attribute.name = document_.uniqueAttributeName(u"Реквизит");
    attribute.synonym = attribute.name;
    attribute.typeHint = u"Строка";
    document_.attributes.push_back(std::move(attribute));
    commit(before, QStringLiteral("Добавить реквизит"));
}

void FormDesigner::removeAttribute(int index) {
    const v8::formdesign::FormDocument before = document_;
    if (!document_.removeAttribute(static_cast<std::size_t>(index))) {
        return;
    }
    commit(before, QStringLiteral("Удалить реквизит"));
}

void FormDesigner::changeAttribute(int row, int column, const QString& value) {
    if (row < 0 || row >= static_cast<int>(document_.attributes.size()) || column < 0 ||
        column > 2) {
        return;
    }
    const v8::formdesign::FormDocument before = document_;
    v8::formdesign::Attribute& attribute = document_.attributes[static_cast<std::size_t>(row)];
    if (column == 0) {
        const QString name = value.trimmed();
        if (name.isEmpty()) {
            emit statusMessage(QStringLiteral("Имя реквизита не может быть пустым."));
            applyDocument(before);
            return;
        }
        for (std::size_t i = 0; i < document_.attributes.size(); ++i) {
            if (i != static_cast<std::size_t>(row) &&
                v8::formdesign::ui::toQString(document_.attributes[i].name) == name) {
                emit statusMessage(QStringLiteral("Реквизит с именем «%1» уже есть.").arg(name));
                applyDocument(before);
                return;
            }
        }
        attribute.name = v8::formdesign::ui::toStdU16(name);
    } else if (column == 1) {
        attribute.synonym = v8::formdesign::ui::toStdU16(value);
    } else {
        attribute.typeHint = v8::formdesign::ui::toStdU16(value);
    }
    commit(before, QStringLiteral("Изменить реквизит"));
}

void FormDesigner::refreshAppearance() {
    canvas_->refreshAppearance();
    inspector_->setDocument(document_, selectedId_);
    tree_->setDocument(document_);
    tree_->selectElement(selectedId_);
}
