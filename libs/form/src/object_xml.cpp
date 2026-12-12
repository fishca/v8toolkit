#include "v8/form/form.h"

#include "v8/base/string_utils.h"
#include "v8/xml/document.h"
#include "v8/xml/node.h"

#include <memory>
#include <optional>

namespace v8::form {

namespace {

using v8::xml::Node;

const Node* elementChild(const Node* parent, std::u16string_view localName) {
    if (parent == nullptr) {
        return nullptr;
    }
    for (const std::unique_ptr<Node>& child : parent->children()) {
        if (child->kind() == xml::NodeKind::Element && child->localName() == localName) {
            return child.get();
        }
    }
    return nullptr;
}

std::u16string elementText(const Node* parent, std::u16string_view localName) {
    const Node* child = elementChild(parent, localName);
    return child != nullptr ? child->textContent() : std::u16string();
}

/// Текст первого `<v8:content>` внутри локализованного значения.
std::u16string localized(const Node* node) {
    if (node == nullptr) {
        return {};
    }
    for (const std::unique_ptr<Node>& child : node->children()) {
        if (child->kind() != xml::NodeKind::Element) {
            continue;
        }
        if (child->localName() == u"content") {
            return child->textContent();
        }
        std::u16string nested = localized(child.get());
        if (!nested.empty()) {
            return nested;
        }
    }
    return {};
}

/// Признак многострочного реквизита: `<MultiLine>true</MultiLine>` стоит в
/// описании реквизита документа, а не в форме.
bool boolOf(const Node* node, std::u16string_view name, bool fallback) {
    const Node* child = elementChild(node, name);
    if (child == nullptr) {
        return fallback;
    }
    const std::u16string text = child->textContent();
    return text == u"true" || text == u"1";
}

/// Длина строки из `<v8:StringQualifiers>`; -1 — квалификатора нет.  Ноль
/// означает строку неограниченной длины — её 1С рисует многострочным полем.
int stringLength(const Node* type) {
    const Node* qualifiers = elementChild(type, u"StringQualifiers");
    if (qualifiers == nullptr) {
        return -1;
    }
    const Node* length = elementChild(qualifiers, u"Length");
    if (length == nullptr) {
        return -1;
    }
    int value = 0;
    for (const char16_t ch : length->textContent()) {
        if (ch < u'0' || ch > u'9') {
            break;
        }
        value = value * 10 + static_cast<int>(ch - u'0');
    }
    return value;
}

/// Тип значения по первой записи `<v8:Type>`.  У составного типа платформа
/// пишет несколько записей; для вида поля важна первая — так «Комментарий»
/// (строка + пользователь) остаётся строкой, а «Подразделение» (ссылка +
/// строка) — ссылкой.
ValueKind kindOfType(std::u16string_view typeName, int stringLengthValue) {
    return valueKindFromTypeName(typeName, stringLengthValue);
}

ObjectAttribute parseAttribute(const Node* node) {
    ObjectAttribute attribute;
    // Выгрузка метаданных держит свойства реквизита во вложенном
    // `<Properties>`, а вложенные реквизиты табличной части — в
    // `<ChildObjects><Attribute>`; в форме те же данные лежат по-другому.
    const Node* properties = elementChild(node, u"Properties");
    const Node* source = properties != nullptr ? properties : node;
    attribute.guid = node->attributeValue(u"uuid");
    attribute.name = elementText(source, u"Name");
    attribute.synonym = localized(elementChild(source, u"Synonym"));
    attribute.multiLine = boolOf(source, u"MultiLine", false);
    if (const Node* type = elementChild(source, u"Type")) {
        for (const std::unique_ptr<Node>& child : type->children()) {
            // Тип может быть записан как `<v8:Type>` или, у определяемого
            // типа, как `<v8:TypeSet>`: оба варианта задают вид значения.
            if (child->kind() != xml::NodeKind::Element ||
                (child->localName() != u"Type" &&
                 child->localName() != u"TypeSet")) {
                continue;
            }
            attribute.typeName = child->textContent();
            break;
        }
        const Node* stringType = elementChild(source, u"Type");
        attribute.kind = kindOfType(attribute.typeName, stringLength(stringType));
    }
    if (const Node* columns = elementChild(node, u"ChildObjects")) {
        for (const std::unique_ptr<Node>& child : columns->children()) {
            if (child->kind() == xml::NodeKind::Element &&
                child->localName() == u"Attribute") {
                attribute.columns.push_back(parseAttribute(child.get()));
            }
        }
    }
    return attribute;
}

std::u16string lastSegment(std::u16string_view path) {
    const std::size_t dot = path.find_last_of(u'.');
    return std::u16string(dot == std::u16string_view::npos ? path : path.substr(dot + 1));
}

const ObjectAttribute* findAttribute(const std::vector<ObjectAttribute>& list,
                                     std::u16string_view name) {
    // Двоичная форма адресует реквизиты UUID, XML-выгрузка — именем.  Оба
    // ключа равноправны: в DataPath двоичной формы стоит `Объект.<guid>`.
    for (const ObjectAttribute& attribute : list) {
        if (v8::base::equalsIgnoreCase(attribute.name, name) ||
            (!attribute.guid.empty() && v8::base::equalsIgnoreCase(attribute.guid, name))) {
            return &attribute;
        }
    }
    return nullptr;
}

void applyToItem(const ObjectAttribute& attribute, Item* item) {
    if (item->synonym.empty() && !attribute.synonym.empty()) {
        item->synonym = attribute.synonym;
    }
    if (item->valueKind == ValueKind::Unknown) {
        item->valueKind = attribute.kind;
    }
    if (attribute.multiLine || attribute.kind == ValueKind::UnlimitedString) {
        item->multiLine = true;
    }
}

/// Колонка динамического списка: путь `Список.СуммаОтклонено` ссылается не на
/// реквизит объекта, а на поле списка.  Платформа подписывает такую колонку
/// синонимом реквизита с тем же именем, если у элемента нет своего `<Title>`
/// (замер ADR-0203: шапка списка авансовых отчетов).
void applyListColumn(const ObjectInfo& info, Item* item, std::u16string_view listRoot) {
    if (listRoot.empty() || item->dataPath.empty()) {
        return;
    }
    const std::u16string prefix = std::u16string(listRoot) + u".";
    if (item->dataPath.size() <= prefix.size() ||
        !item->dataPath.starts_with(prefix)) {
        return;
    }
    const std::u16string field = lastSegment(item->dataPath);
    if (const ObjectAttribute* attribute = findAttribute(info.attributes, field)) {
        applyToItem(*attribute, item);
    }
}

void applyItem(const ObjectInfo& info, Item* item, std::u16string_view listRoot) {
    applyListColumn(info, item, listRoot);
    const std::u16string path = item->dataPath;
    if (!path.empty()) {
        const std::size_t firstDot = path.find(u'.');
        const std::u16string root = firstDot == std::u16string::npos
                                        ? path
                                        : path.substr(0, firstDot);
        if (v8::base::equalsIgnoreCase(root, u"Объект")) {
            const std::u16string rest = firstDot == std::u16string::npos
                                            ? std::u16string()
                                            : path.substr(firstDot + 1);
            const std::size_t secondDot = rest.find(u'.');
            const std::u16string section =
                secondDot == std::u16string::npos ? rest : rest.substr(0, secondDot);
            const std::u16string column =
                secondDot == std::u16string::npos ? std::u16string()
                                                  : rest.substr(secondDot + 1);
            const ObjectAttribute* attribute = nullptr;
            if (!section.empty() && column.empty()) {
                attribute = findAttribute(info.attributes, section);
                if (attribute == nullptr) {
                    // Поле колонки табличной части в двоичной форме может
                    // прийти одним UUID, без UUID самой таблицы.  Подпись всё
                    // равно берётся из описания колонки.
                    for (const ObjectAttribute& table : info.tabularSections) {
                        attribute = findAttribute(table.columns, section);
                        if (attribute != nullptr) {
                            break;
                        }
                    }
                }
            } else if (!column.empty()) {
                if (const ObjectAttribute* sectionAttribute =
                        findAttribute(info.tabularSections, section)) {
                    attribute = findAttribute(sectionAttribute->columns, column);
                }
            }
            if (attribute != nullptr) {
                applyToItem(*attribute, item);
            } else if (!column.empty() && column.starts_with(u'-')) {
                // Стандартный реквизит табличной части: в описании объекта
                // его нет, но 1С подписывает колонку его синонимом.  Метрика
                // по форме «АвансовыйОтчет» УТ 11.5: путь `{3,{1},{0,guid ТЧ},
                // {-2}}` — колонка номера строки, заголовок «Номер строки».
                if (column == u"-2") {
                    item->standardColumn = -2;
                    if (item->synonym.empty()) {
                        item->synonym = u"Номер строки";
                    }
                }
            } else if (column.empty()) {
                // «Объект.Дата» и «Объект.Номер» — стандартные реквизиты
                // документа; в списке реквизитов их нет, но платформа рисует
                // дату календарём, а номер строкой.
                const std::u16string name = lastSegment(section);
                const bool document = v8::base::equalsIgnoreCase(info.kind, u"Document") ||
                                      v8::base::equalsIgnoreCase(info.kind, u"Документ");
                if (v8::base::equalsIgnoreCase(name, u"Date") ||
                    v8::base::equalsIgnoreCase(name, u"Дата")) {
                    item->valueKind = ValueKind::Date;
                } else if (document &&
                           v8::base::equalsIgnoreCase(name, u"Description")) {
                    // Двоичный путь -3 у документа — это дата, а не
                    // «Наименование»: имя стандартного реквизита зависит от
                    // вида объекта, а разбор пути вида объекта не знает.
                    item->valueKind = ValueKind::Date;
                } else if (v8::base::equalsIgnoreCase(name, u"Number") ||
                           v8::base::equalsIgnoreCase(name, u"Номер")) {
                    item->valueKind = ValueKind::String;
                } else if (document &&
                           (v8::base::equalsIgnoreCase(name, u"Code") ||
                            v8::base::equalsIgnoreCase(name, u"Код"))) {
                    // Внутренний код «-2» у документа — это номер, а не код:
                    // 1С подписывает его «Номер», хотя двоичный DataPath
                    // записан как у справочника («Code»).
                    if (item->synonym.empty()) {
                        item->synonym = u"Номер";
                    }
                    item->valueKind = ValueKind::String;
                }
            }
        }
    }
}

/// Обход формы с контекстом таблицы: колонки динамического списка получают
/// синонимы, только пока обход идёт по такой таблице (`listRoot` — её DataPath).
/// Контекст наследуется вложенными группами: колонки лежат и в группах колонок.
void applyInForm(const ObjectInfo& info, const Form& form, Item* item,
                 std::u16string_view listRoot) {
    applyItem(info, item, listRoot);
    std::u16string_view childRoot = listRoot;
    if (item->type == ItemType::Table) {
        childRoot = isDynamicListTable(form, *item) ? std::u16string_view(item->dataPath)
                                                    : std::u16string_view();
    }
    for (Item& child : item->children) {
        applyInForm(info, form, &child, childRoot);
    }
}

} // namespace

ValueKind valueKindFromTypeName(std::u16string_view typeName, int stringLength) {
    if (typeName.empty()) {
        return ValueKind::Unknown;
    }
    if (typeName == u"xs:string") {
        return stringLength == 0 ? ValueKind::UnlimitedString : ValueKind::String;
    }
    if (typeName == u"xs:dateTime" || typeName == u"xs:date") {
        return ValueKind::Date;
    }
    if (typeName == u"xs:boolean") {
        return ValueKind::Boolean;
    }
    if (typeName == u"xs:decimal" || typeName == u"xs:double" || typeName == u"xs:int" ||
        typeName == u"xs:long") {
        return ValueKind::Number;
    }
    if (typeName.find(u"EnumRef.") != std::u16string_view::npos ||
        typeName.find(u"ПеречислениеСсылка.") != std::u16string_view::npos) {
        return ValueKind::Enum;
    }
    // Русские имена видов приходят из `Reader::typeNameForGuid`: там типы
    // названы так, как их пишет Конфигуратор, а не схемой выгрузки.
    if (typeName.find(u"Ref.") != std::u16string_view::npos ||
        typeName.find(u"Ссылка.") != std::u16string_view::npos) {
        return ValueKind::Reference;
    }
    // `cfg:DefinedType.ДенежнаяСумма` — составной тип, но денежные суммы 1С
    // всегда показывает числом: пустая сумма — «0», отклонённая — красным.
    const bool definedType = typeName.find(u"DefinedType.") != std::u16string_view::npos ||
                             typeName.find(u"ОпределяемыйТип.") != std::u16string_view::npos;
    if (definedType &&
        (typeName.find(u"Сумма") != std::u16string_view::npos ||
         typeName.find(u"Денеж") != std::u16string_view::npos ||
         typeName.find(u"Деньг") != std::u16string_view::npos)) {
        return ValueKind::Number;
    }
    // Остальные определяемые типы платформа раскрывает по фактическому
    // значению; вид поля остаётся неизвестным.
    return ValueKind::Unknown;
}

bool parseObjectInfoXml(std::u16string_view xmlText, ObjectInfo* info,
                        std::u16string* error) {
    if (info == nullptr) {
        if (error != nullptr) {
            *error = u"Не передан результат разбора метаданных";
        }
        return false;
    }
    *info = ObjectInfo{};
    const std::optional<xml::XmlDocument> document = xml::XmlDocument::parse(xmlText);
    if (!document.has_value()) {
        if (error != nullptr) {
            *error = u"XML метаданных не разобран";
        }
        return false;
    }
    const Node* root = document->documentElement();
    if (root == nullptr || root->localName() != u"MetaDataObject") {
        if (error != nullptr) {
            *error = u"Корневой элемент не MetaDataObject";
        }
        return false;
    }
    const Node* object = nullptr;
    for (const std::unique_ptr<Node>& child : root->children()) {
        if (child->kind() == xml::NodeKind::Element) {
            // Document, Catalog, DataProcessor, CommonForm…
            object = child.get();
            break;
        }
    }
    if (object == nullptr) {
        if (error != nullptr) {
            *error = u"В MetaDataObject нет описания объекта";
        }
        return false;
    }
    info->kind = object->localName();
    const Node* properties = elementChild(object, u"Properties");
    info->name = elementText(properties, u"Name");
    info->synonym = localized(elementChild(properties, u"Synonym"));

    if (const Node* children = elementChild(object, u"ChildObjects")) {
        for (const std::unique_ptr<Node>& child : children->children()) {
            if (child->kind() != xml::NodeKind::Element) {
                continue;
            }
            if (child->localName() == u"Attribute") {
                info->attributes.push_back(parseAttribute(child.get()));
            } else if (child->localName() == u"TabularSection") {
                info->tabularSections.push_back(parseAttribute(child.get()));
            }
        }
    }
    return true;
}

void applyObjectInfo(const ObjectInfo& info, Form* form) {
    if (form == nullptr) {
        return;
    }
    if (form->object.name == info.name && !info.name.empty()) {
        return;
    }
    form->object = info;
    for (Item& item : form->items) {
        applyInForm(info, *form, &item, std::u16string_view());
    }
}

} // namespace v8::form
