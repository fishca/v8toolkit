#include "v8/formdesign/form_document.h"

#include <algorithm>
#include <set>
#include <sstream>
#include <utility>

namespace v8::formdesign {

namespace {

std::u16string utf8ToUtf16(std::string_view text) {
    std::u16string result;
    result.reserve(text.size());
    for (const char ch : text) {
        result.push_back(static_cast<char16_t>(static_cast<unsigned char>(ch)));
    }
    return result;
}

std::u16string numberText(std::size_t value) {
    return utf8ToUtf16(std::to_string(value));
}

bool isKnownDesignerType(v8::form::ItemType type) {
    switch (type) {
    case v8::form::ItemType::Group:
    case v8::form::ItemType::Field:
    case v8::form::ItemType::Button:
    case v8::form::ItemType::Table:
    case v8::form::ItemType::Decoration:
    case v8::form::ItemType::Column:
        return true;
    case v8::form::ItemType::Other:
    case v8::form::ItemType::Search:
    case v8::form::ItemType::AutoCommandBar:
        break;
    }
    return false;
}

const Element* findIn(const std::vector<Element>& items, const v8::base::Guid& id) {
    for (const Element& item : items) {
        if (item.id == id) {
            return &item;
        }
        if (const Element* found = findIn(item.children, id)) {
            return found;
        }
    }
    return nullptr;
}

Element* findIn(std::vector<Element>& items, const v8::base::Guid& id) {
    for (Element& item : items) {
        if (item.id == id) {
            return &item;
        }
        if (Element* found = findIn(item.children, id)) {
            return found;
        }
    }
    return nullptr;
}

const Element* findParentIn(const std::vector<Element>& items, const v8::base::Guid& id) {
    for (const Element& item : items) {
        for (const Element& child : item.children) {
            if (child.id == id) {
                return &item;
            }
        }
        if (const Element* found = findParentIn(item.children, id)) {
            return found;
        }
    }
    return nullptr;
}

bool findParentIn(std::vector<Element>& items, const v8::base::Guid& id, Element** parent,
                  std::size_t* index) {
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].id == id) {
            *parent = nullptr;
            *index = i;
            return true;
        }
        for (std::size_t childIndex = 0; childIndex < items[i].children.size(); ++childIndex) {
            if (items[i].children[childIndex].id == id) {
                *parent = &items[i];
                *index = childIndex;
                return true;
            }
        }
        if (findParentIn(items[i].children, id, parent, index)) {
            return true;
        }
    }
    return false;
}

bool containsId(const Element& element, const v8::base::Guid& id) {
    if (element.id == id) {
        return true;
    }
    for (const Element& child : element.children) {
        if (containsId(child, id)) {
            return true;
        }
    }
    return false;
}

void collectNames(const std::vector<Element>& items, std::set<std::u16string>* names) {
    for (const Element& item : items) {
        names->insert(item.name);
        collectNames(item.children, names);
    }
}

void collectIds(const std::vector<Element>& items, std::set<v8::base::Guid>* ids) {
    for (const Element& item : items) {
        ids->insert(item.id);
        collectIds(item.children, ids);
    }
}

Element cloneWithNewIds(const Element& source) {
    Element copy = source;
    copy.id = v8::base::Guid::generate();
    copy.children.clear();
    copy.children.reserve(source.children.size());
    for (const Element& child : source.children) {
        copy.children.push_back(cloneWithNewIds(child));
    }
    return copy;
}

void assignUniqueNames(FormDocument& document, Element& element) {
    element.name = document.uniqueName(element.name);
    for (Element& child : element.children) {
        assignUniqueNames(document, child);
    }
}

void normalizeIn(FormDocument& document, std::vector<Element>& items,
                 std::set<std::u16string>* seen) {
    for (Element& item : items) {
        std::u16string base = item.name;
        if (base.empty()) {
            base = defaultElementName(item.type, item.fieldKind);
        }
        if (seen->count(base) != 0) {
            base = document.uniqueName(base);
        }
        item.name = base;
        seen->insert(item.name);
        normalizeIn(document, item.children, seen);
    }
}

bool validateItems(const std::vector<Element>& items, const FormDocument& document,
                   std::set<v8::base::Guid>* ids, std::set<std::u16string>* names,
                   bool atRoot, std::u16string* error) {
    for (const Element& item : items) {
        if (item.id.isNull()) {
            *error = u"У элемента пустой идентификатор.";
            return false;
        }
        if (!ids->insert(item.id).second) {
            *error = u"Повторяется идентификатор элемента.";
            return false;
        }
        if (!isKnownDesignerType(item.type)) {
            *error = u"Недопустимый вид элемента: " + v8::form::itemTypeTitle(item.type);
            return false;
        }
        if (atRoot && !FormDocument::canBeRootChild(item.type)) {
            *error = u"Элемент «" + item.name + u"» не может находиться в корне формы.";
            return false;
        }
        if (item.name.empty()) {
            *error = u"У элемента пустое имя.";
            return false;
        }
        if (!names->insert(item.name).second) {
            *error = u"Повторяется имя элемента: " + item.name;
            return false;
        }
        if (!item.dataPath.empty()) {
            bool found = false;
            for (const Attribute& attribute : document.attributes) {
                if (attribute.name == item.dataPath) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                *error = u"Поле «" + item.name + u"» ссылается на неизвестный реквизит «" +
                         item.dataPath + u"».";
                return false;
            }
        }
        for (const Element& child : item.children) {
            if (!FormDocument::canContain(item.type, child.type)) {
                *error = u"Элемент «" + child.name + u"» нельзя вложить в «" + item.name + u"».";
                return false;
            }
        }
        if (!validateItems(item.children, document, ids, names, false, error)) {
            return false;
        }
    }
    return true;
}

} // namespace

const Element* FormDocument::find(const v8::base::Guid& id) const {
    if (id.isNull()) {
        return nullptr;
    }
    return findIn(items, id);
}

Element* FormDocument::find(const v8::base::Guid& id) {
    if (id.isNull()) {
        return nullptr;
    }
    return findIn(items, id);
}

const Element* FormDocument::parentOf(const v8::base::Guid& id) const {
    return findParentIn(items, id);
}

Element* FormDocument::parentOf(const v8::base::Guid& id) {
    Element* parent = nullptr;
    std::size_t index = 0;
    if (!findParentIn(items, id, &parent, &index)) {
        return nullptr;
    }
    return parent;
}

int FormDocument::indexOf(const v8::base::Guid& id) const {
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].id == id) {
            return static_cast<int>(i);
        }
        const auto search = [&id](const auto& self, const Element& node) -> int {
            for (std::size_t childIndex = 0; childIndex < node.children.size(); ++childIndex) {
                if (node.children[childIndex].id == id) {
                    return static_cast<int>(childIndex);
                }
                if (const int found = self(self, node.children[childIndex]); found >= 0) {
                    return found;
                }
            }
            return -1;
        };
        if (const int found = search(search, items[i]); found >= 0) {
            return found;
        }
    }
    return -1;
}

bool FormDocument::insert(const v8::base::Guid& parentId, std::size_t index, Element element) {
    if (element.id.isNull()) {
        return false;
    }
    if (find(element.id) != nullptr) {
        return false;
    }
    if (parentId.isNull()) {
        if (!canBeRootChild(element.type)) {
            return false;
        }
        index = std::min(index, items.size());
        items.insert(items.begin() + static_cast<std::ptrdiff_t>(index), std::move(element));
        return true;
    }
    Element* parent = find(parentId);
    if (parent == nullptr || !canContain(parent->type, element.type)) {
        return false;
    }
    index = std::min(index, parent->children.size());
    parent->children.insert(parent->children.begin() + static_cast<std::ptrdiff_t>(index),
                            std::move(element));
    return true;
}

bool FormDocument::remove(const v8::base::Guid& id) {
    if (id.isNull()) {
        return false;
    }
    for (std::size_t i = 0; i < items.size(); ++i) {
        if (items[i].id == id) {
            items.erase(items.begin() + static_cast<std::ptrdiff_t>(i));
            return true;
        }
        const auto search = [&id](const auto& self, Element& node) -> bool {
            for (std::size_t childIndex = 0; childIndex < node.children.size(); ++childIndex) {
                if (node.children[childIndex].id == id) {
                    node.children.erase(node.children.begin() +
                                        static_cast<std::ptrdiff_t>(childIndex));
                    return true;
                }
                if (self(self, node.children[childIndex])) {
                    return true;
                }
            }
            return false;
        };
        if (search(search, items[i])) {
            return true;
        }
    }
    return false;
}

bool FormDocument::move(const v8::base::Guid& id, const v8::base::Guid& newParentId,
                        std::size_t index) {
    if (id.isNull() || id == newParentId) {
        return false;
    }
    const Element* moving = find(id);
    if (moving == nullptr) {
        return false;
    }
    if (!newParentId.isNull()) {
        const Element* newParent = find(newParentId);
        if (newParent == nullptr || !canContain(newParent->type, moving->type)) {
            return false;
        }
        if (containsId(*moving, newParentId)) {
            return false;
        }
    } else if (!canBeRootChild(moving->type)) {
        return false;
    }

    Element copy = *moving;
    Element* oldParent = nullptr;
    std::size_t oldIndex = 0;
    if (!findParentIn(items, id, &oldParent, &oldIndex)) {
        return false;
    }
    const bool sameParent = (newParentId.isNull() && oldParent == nullptr) ||
                            (!newParentId.isNull() && oldParent != nullptr &&
                             oldParent->id == newParentId);
    if (sameParent && oldIndex < index) {
        --index;
    }

    if (oldParent == nullptr) {
        items.erase(items.begin() + static_cast<std::ptrdiff_t>(oldIndex));
    } else {
        oldParent->children.erase(oldParent->children.begin() +
                                  static_cast<std::ptrdiff_t>(oldIndex));
    }
    copy.id = id;
    return insert(newParentId, index, std::move(copy));
}

v8::base::Guid FormDocument::duplicate(const v8::base::Guid& id) {
    const Element* source = find(id);
    if (source == nullptr) {
        return {};
    }
    Element* parent = parentOf(id);
    const int index = indexOf(id);
    if (index < 0) {
        return {};
    }
    Element copy = cloneWithNewIds(*source);
    const v8::base::Guid copyId = copy.id;
    const v8::base::Guid parentId = parent != nullptr ? parent->id : v8::base::Guid{};
    if (!insert(parentId, static_cast<std::size_t>(index + 1), std::move(copy))) {
        return {};
    }
    Element* inserted = find(copyId);
    if (inserted == nullptr) {
        return {};
    }
    assignUniqueNames(*this, *inserted);
    return copyId;
}

v8::base::Guid FormDocument::insertCopy(const v8::base::Guid& parentId, std::size_t index,
                                        const Element& source) {
    Element copy = cloneWithNewIds(source);
    const v8::base::Guid copyId = copy.id;
    if (!insert(parentId, index, std::move(copy))) {
        return {};
    }
    Element* inserted = find(copyId);
    if (inserted == nullptr) {
        return {};
    }
    assignUniqueNames(*this, *inserted);
    return copyId;
}

std::u16string FormDocument::uniqueName(std::u16string_view base) const {
    std::set<std::u16string> names;
    collectNames(items, &names);
    std::u16string candidate = base.empty() ? std::u16string(u"Элемент")
                                             : std::u16string(base);
    if (names.count(candidate) == 0) {
        return candidate;
    }
    for (std::size_t suffix = 2;; ++suffix) {
        std::u16string next = candidate + numberText(suffix);
        if (names.count(next) == 0) {
            return next;
        }
    }
}

std::u16string FormDocument::uniqueAttributeName(std::u16string_view base) const {
    std::set<std::u16string> names;
    for (const Attribute& attribute : attributes) {
        names.insert(attribute.name);
    }
    std::u16string candidate = base.empty() ? std::u16string(u"Реквизит")
                                             : std::u16string(base);
    if (names.count(candidate) == 0) {
        return candidate;
    }
    for (std::size_t suffix = 2;; ++suffix) {
        std::u16string next = candidate + numberText(suffix);
        if (names.count(next) == 0) {
            return next;
        }
    }
}

bool FormDocument::validate(std::u16string* error) const {
    std::u16string localError;
    std::u16string* target = error != nullptr ? error : &localError;
    target->clear();

    if (title.empty()) {
        *target = u"У формы пустое название.";
        return false;
    }
    std::set<std::u16string> attributeNames;
    for (const Attribute& attribute : attributes) {
        if (attribute.name.empty()) {
            *target = u"У реквизита формы пустое имя.";
            return false;
        }
        if (!attributeNames.insert(attribute.name).second) {
            *target = u"Повторяется имя реквизита: " + attribute.name;
            return false;
        }
    }

    std::set<v8::base::Guid> ids;
    std::set<std::u16string> names;
    return validateItems(items, *this, &ids, &names, true, target);
}

bool FormDocument::canContain(v8::form::ItemType parent, v8::form::ItemType child) {
    if (!isKnownDesignerType(child)) {
        return false;
    }
    switch (parent) {
    case v8::form::ItemType::Group:
        return child == v8::form::ItemType::Group || child == v8::form::ItemType::Field ||
               child == v8::form::ItemType::Button || child == v8::form::ItemType::Table ||
               child == v8::form::ItemType::Decoration;
    case v8::form::ItemType::Table:
        return child == v8::form::ItemType::Column;
    case v8::form::ItemType::Field:
    case v8::form::ItemType::Button:
    case v8::form::ItemType::Decoration:
    case v8::form::ItemType::Column:
    case v8::form::ItemType::Other:
    case v8::form::ItemType::Search:
    case v8::form::ItemType::AutoCommandBar:
        return false;
    }
    return false;
}

bool FormDocument::canBeRootChild(v8::form::ItemType type) {
    return type == v8::form::ItemType::Group || type == v8::form::ItemType::Field ||
           type == v8::form::ItemType::Button || type == v8::form::ItemType::Table ||
           type == v8::form::ItemType::Decoration;
}

void FormDocument::normalizeNames() {
    std::set<std::u16string> seen;
    normalizeIn(*this, items, &seen);
}

bool FormDocument::removeAttribute(std::size_t index) {
    if (index >= attributes.size()) {
        return false;
    }
    const std::u16string name = attributes[index].name;
    attributes.erase(attributes.begin() + static_cast<std::ptrdiff_t>(index));
    const auto clear = [&name](const auto& self, std::vector<Element>& items) -> void {
        for (Element& item : items) {
            if (item.dataPath == name) {
                item.dataPath.clear();
            }
            self(self, item.children);
        }
    };
    clear(clear, items);
    return true;
}

Element makeElement(v8::form::ItemType type, v8::form::FieldKind fieldKind,
                    ButtonKind buttonKind) {
    Element element;
    element.id = v8::base::Guid::generate();
    element.type = type;
    element.fieldKind = fieldKind;
    element.buttonKind = buttonKind;
    element.name = defaultElementName(type, fieldKind);
    element.title = element.name;
    if (type == v8::form::ItemType::Group) {
        element.layout = GroupLayout::Vertical;
        element.representation = v8::form::GroupRepresentation::Weak;
    }
    if (type == v8::form::ItemType::Table) {
        element.showTitle = true;
    }
    if (type == v8::form::ItemType::Decoration) {
        element.showTitle = true;
    }
    return element;
}

bool isContainer(v8::form::ItemType type) {
    return type == v8::form::ItemType::Group || type == v8::form::ItemType::Table;
}

std::u16string defaultElementName(v8::form::ItemType type, v8::form::FieldKind fieldKind) {
    switch (type) {
    case v8::form::ItemType::Group:
        return u"Группа";
    case v8::form::ItemType::Field:
        switch (fieldKind) {
        case v8::form::FieldKind::Label:
            return u"Надпись";
        case v8::form::FieldKind::CheckBox:
            return u"Флажок";
        case v8::form::FieldKind::RadioButton:
            return u"Переключатель";
        case v8::form::FieldKind::Calendar:
            return u"Дата";
        case v8::form::FieldKind::Input:
        case v8::form::FieldKind::Unknown:
        case v8::form::FieldKind::Picture:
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
            return u"Поле";
        }
        return u"Поле";
    case v8::form::ItemType::Button:
        return u"Кнопка";
    case v8::form::ItemType::Table:
        return u"Таблица";
    case v8::form::ItemType::Decoration:
        return u"Разделитель";
    case v8::form::ItemType::Column:
        return u"Колонка";
    case v8::form::ItemType::Other:
    case v8::form::ItemType::Search:
    case v8::form::ItemType::AutoCommandBar:
        break;
    }
    return u"Элемент";
}

std::u16string designerKindTitle(const Element& element) {
    if (element.type == v8::form::ItemType::Field) {
        return v8::form::fieldKindTitle(element.fieldKind);
    }
    if (element.type == v8::form::ItemType::Button) {
        switch (element.buttonKind) {
        case ButtonKind::Normal:
            return u"Кнопка";
        case ButtonKind::Primary:
            return u"Кнопка по умолчанию";
        case ButtonKind::Flat:
            return u"Команда";
        }
    }
    return v8::form::itemTypeTitle(element.type);
}

} // namespace v8::formdesign
