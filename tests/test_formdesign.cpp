#include "test_framework.h"

#include "v8/formdesign/form_document.h"

#include <set>
#include <utility>

namespace {

using v8::base::Guid;
using v8::form::FieldKind;
using v8::form::GroupRepresentation;
using v8::form::ItemType;
using v8::formdesign::Attribute;
using v8::formdesign::ButtonKind;
using v8::formdesign::Element;
using v8::formdesign::FormDocument;
using v8::formdesign::GroupLayout;
using v8::formdesign::makeElement;

Guid insertElement(FormDocument& document, const Guid& parent, Element element) {
    const Guid id = element.id;
    CHECK(document.insert(parent, 100, std::move(element)));
    return id;
}

} // namespace

V8_TEST(formdesign_add_find_move_remove) {
    FormDocument document;
    const Element group = makeElement(ItemType::Group);
    const Guid groupId = insertElement(document, Guid{}, group);
    const Element field = makeElement(ItemType::Field, FieldKind::Input);
    const Guid fieldId = insertElement(document, groupId, field);

    CHECK(document.find(groupId) != nullptr);
    CHECK(document.find(fieldId) != nullptr);
    CHECK_EQ(document.find(groupId)->children.size(), std::size_t{1});
    CHECK(document.parentOf(fieldId) != nullptr);
    CHECK_EQ(document.parentOf(fieldId)->id, groupId);
    CHECK_EQ(document.indexOf(fieldId), 0);

    CHECK(document.move(fieldId, Guid{}, 0));
    CHECK(document.parentOf(fieldId) == nullptr);
    CHECK_EQ(document.indexOf(fieldId), 0);
    CHECK_EQ(document.find(groupId)->children.size(), std::size_t{0});

    CHECK(document.move(fieldId, groupId, 0));
    CHECK_EQ(document.find(groupId)->children.size(), std::size_t{1});

    CHECK(document.remove(groupId));
    CHECK(document.find(groupId) == nullptr);
    CHECK(document.find(fieldId) == nullptr);
}

V8_TEST(formdesign_unique_names_and_normalize) {
    FormDocument document;
    const Guid first = insertElement(document, Guid{}, makeElement(ItemType::Field, FieldKind::Input));
    const Guid second = insertElement(document, Guid{}, makeElement(ItemType::Field, FieldKind::Input));

    CHECK_EQ(document.find(first)->name, std::u16string(u"Поле"));
    CHECK_EQ(document.find(second)->name, std::u16string(u"Поле"));
    CHECK_EQ(document.uniqueName(u"Поле"), std::u16string(u"Поле2"));

    std::u16string error;
    CHECK(!document.validate(&error));
    CHECK(!error.empty());

    document.normalizeNames();
    CHECK_EQ(document.find(first)->name, std::u16string(u"Поле"));
    CHECK_EQ(document.find(second)->name, std::u16string(u"Поле2"));
    CHECK(document.validate(&error));
}

V8_TEST(formdesign_rejects_invalid_nesting) {
    FormDocument document;
    const Guid group = insertElement(document, Guid{}, makeElement(ItemType::Group));
    CHECK(document.insert(group, 0, makeElement(ItemType::Group)));
    CHECK(!document.insert(group, 0, makeElement(ItemType::Column)));
    CHECK(!document.insert(Guid{}, 0, makeElement(ItemType::Column)));

    const Guid table = insertElement(document, Guid{}, makeElement(ItemType::Table));
    CHECK(document.insert(table, 0, makeElement(ItemType::Column)));
    CHECK(!document.insert(table, 0, makeElement(ItemType::Field)));

    const Guid field = insertElement(document, Guid{}, makeElement(ItemType::Field));
    CHECK(!document.insert(field, 0, makeElement(ItemType::Button)));
}

V8_TEST(formdesign_duplicate_renames_and_new_ids) {
    FormDocument document;
    const Element group = makeElement(ItemType::Group);
    const Guid groupId = insertElement(document, Guid{}, group);
    insertElement(document, groupId, makeElement(ItemType::Field));

    const Guid copyId = document.duplicate(groupId);
    CHECK(!copyId.isNull());
    CHECK(copyId != groupId);
    CHECK(document.find(copyId) != nullptr);
    CHECK_EQ(document.items.size(), std::size_t{2});
    CHECK(document.find(copyId)->name != document.find(groupId)->name);
    CHECK(document.find(copyId)->children.size() == 1);
    CHECK(document.find(copyId)->children[0].id != document.find(groupId)->children[0].id);
    CHECK(document.find(copyId)->children[0].name != document.find(groupId)->children[0].name);
    CHECK(document.validate());
}

V8_TEST(formdesign_insert_copy_names_and_new_ids) {
    FormDocument document;
    const Guid sourceGroup = insertElement(document, Guid{}, makeElement(ItemType::Group));
    insertElement(document, sourceGroup, makeElement(ItemType::Field, FieldKind::Input));

    const Guid targetGroup = insertElement(document, Guid{}, makeElement(ItemType::Group));
    insertElement(document, targetGroup, makeElement(ItemType::Field, FieldKind::Input));
    // Исходный документ должен быть согласован: имена у двух групп и полей
    // совпадают, пока их не разведёт normalizeNames.
    document.normalizeNames();
    CHECK(document.validate());

    const Element* source = document.find(sourceGroup);
    CHECK(source != nullptr);
    const Guid copyId = document.insertCopy(targetGroup, 1, *source);
    CHECK(!copyId.isNull());
    CHECK(copyId != sourceGroup);

    const Element* copy = document.find(copyId);
    CHECK(copy != nullptr);
    CHECK(document.parentOf(copyId) != nullptr);
    CHECK_EQ(document.parentOf(copyId)->id, targetGroup);
    CHECK_EQ(document.find(targetGroup)->children.size(), std::size_t{2});
    CHECK_EQ(copy->children.size(), std::size_t{1});
    CHECK(copy->children[0].id != source->children[0].id);
    CHECK(copy->name != source->name);
    CHECK(copy->children[0].name != source->children[0].name);
    CHECK(document.validate());

    // Контейнер проверяется так же, как при обычной вставке: колонку в
    // группу не положить.
    const Element column = makeElement(ItemType::Column);
    CHECK(document.insertCopy(targetGroup, 0, column).isNull());
}

V8_TEST(formdesign_move_into_self_is_rejected) {
    FormDocument document;
    const Guid outer = insertElement(document, Guid{}, makeElement(ItemType::Group));
    const Guid inner = insertElement(document, outer, makeElement(ItemType::Group));
    CHECK(!document.move(outer, inner, 0));
    CHECK_EQ(document.find(outer)->id, outer);
    CHECK_EQ(document.find(inner)->id, inner);
}

V8_TEST(formdesign_attributes_and_binding) {
    FormDocument document;
    document.attributes.push_back(Attribute{u"Наименование", u"Наименование", u"Строка(100)"});
    document.attributes.push_back(Attribute{u"Цена", u"Цена", u"Число(15,2)"});

    Element field = makeElement(ItemType::Field, FieldKind::Input);
    field.dataPath = u"Наименование";
    insertElement(document, Guid{}, field);

    std::u16string error;
    CHECK(document.validate(&error));
    CHECK_EQ(document.uniqueAttributeName(u"Цена"), std::u16string(u"Цена2"));

    CHECK(document.removeAttribute(0));
    CHECK_EQ(document.attributes.size(), std::size_t{1});
    CHECK(document.find(document.items.front().id)->dataPath.empty());
}

V8_TEST(formdesign_factory_defaults) {
    const Element group = makeElement(ItemType::Group);
    CHECK_EQ(group.type, ItemType::Group);
    CHECK_EQ(group.layout, GroupLayout::Vertical);
    CHECK_EQ(group.representation, GroupRepresentation::Weak);
    CHECK(!group.id.isNull());
    CHECK_EQ(group.name, std::u16string(u"Группа"));

    const Element button = makeElement(ItemType::Button, FieldKind::Input, ButtonKind::Primary);
    CHECK_EQ(button.buttonKind, ButtonKind::Primary);
    CHECK_EQ(button.name, std::u16string(u"Кнопка"));

    const Element date = makeElement(ItemType::Field, FieldKind::Calendar);
    CHECK_EQ(date.name, std::u16string(u"Дата"));
    CHECK_EQ(v8::formdesign::designerKindTitle(date), std::u16string(u"Календарь"));
}
