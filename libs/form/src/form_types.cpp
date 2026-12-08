#include "v8/form/form_types.h"

#include "v8/form/form.h"

namespace v8::form {
namespace {

void applyTypeName(
    const std::function<std::u16string(const std::u16string&)>& typeNameForGuid,
    Attribute* attribute) {
    if (attribute == nullptr || attribute->typeGuid.empty() ||
        attribute->kind != ValueKind::Unknown) {
        return;
    }
    const std::u16string typeName = typeNameForGuid(attribute->typeGuid);
    if (typeName.empty()) {
        return;
    }
    attribute->kind = valueKindFromTypeName(typeName);
    // Имя типа годится и как подсказка в инспекторе: «ОпределяемыйТип.…»
    // объясняет, почему поле показано числом.
    if (attribute->typeHint.empty()) {
        attribute->typeHint = typeName;
    }
}

const Attribute* findAttributeById(const Form& form, int id) {
    if (id < 0) {
        return nullptr;
    }
    for (const Attribute& attribute : form.attributes) {
        if (attribute.id == id) {
            return &attribute;
        }
    }
    return nullptr;
}

void applyKindsToItems(const Form& form, std::vector<Item>* items) {
    for (Item& item : *items) {
        if (item.valueKind == ValueKind::Unknown) {
            if (const Attribute* attribute = findAttributeById(form, item.attributeId)) {
                item.valueKind = attribute->kind;
            }
        }
        // Колонки таблицы значений адресуются номером колонки реквизита-
        // таблицы, поэтому вид значения берётся из её описания.
        if (item.type == ItemType::Table && !item.children.empty()) {
            const Attribute* table = findAttributeById(form, item.attributeId);
            if (table != nullptr) {
                for (Item& child : item.children) {
                    if (child.valueKind != ValueKind::Unknown || child.columnId < 0) {
                        continue;
                    }
                    for (const Attribute& column : table->columns) {
                        if (column.id == child.columnId) {
                            child.valueKind = column.kind;
                            break;
                        }
                    }
                }
            }
        }
        applyKindsToItems(form, &item.children);
    }
}

} // namespace

void applyAttributeTypeNames(
    const std::function<std::u16string(const std::u16string&)>& typeNameForGuid,
    Form* form) {
    if (form == nullptr || !typeNameForGuid) {
        return;
    }
    for (Attribute& attribute : form->attributes) {
        applyTypeName(typeNameForGuid, &attribute);
        for (Attribute& column : attribute.columns) {
            applyTypeName(typeNameForGuid, &column);
        }
    }
    applyKindsToItems(*form, &form->items);
}

} // namespace v8::form
