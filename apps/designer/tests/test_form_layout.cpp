#include <string>

#include "formui/form_layout.h"
#include "v8/form/form.h"

#include "test_framework.h"

namespace {

v8::form::Item item(v8::form::ItemType type) {
    v8::form::Item result;
    result.type = type;
    return result;
}

} // namespace

V8_TEST(form_layout_table_stretches_vertically_by_default) {
    const v8::form::Item table = item(v8::form::ItemType::Table);
    CHECK(v8::formui::layout::stretchesVertically(table));
    CHECK(v8::formui::layout::growsVertically(table));
    CHECK_EQ(v8::formui::layout::verticalWeight(table), 1);

    // Явный `<VerticalStretch>false</VerticalStretch>` отключает платформенное
    // умолчание таблицы.
    v8::form::Item fixed = table;
    fixed.hasVerticalStretch = true;
    fixed.verticalStretch = false;
    CHECK(!v8::formui::layout::stretchesVertically(fixed));
    CHECK(!v8::formui::layout::growsVertically(fixed));

    v8::form::Item explicitTrue = table;
    explicitTrue.hasVerticalStretch = true;
    explicitTrue.verticalStretch = true;
    explicitTrue.heightUnits = 20;
    CHECK(v8::formui::layout::stretchesVertically(explicitTrue));
    CHECK_EQ(v8::formui::layout::verticalWeight(explicitTrue), 20);
}

V8_TEST(form_layout_fields_stretch_only_when_asked) {
    v8::form::Item field = item(v8::form::ItemType::Field);
    CHECK(!v8::formui::layout::stretchesHorizontally(field));
    CHECK(!v8::formui::layout::stretchesVertically(field));
    CHECK_EQ(v8::formui::layout::horizontalWeight(field), 0);

    // Width без растяжения — явный размер в единицах формы.
    field.widthUnits = 12;
    CHECK_EQ(v8::formui::layout::fixedWidth(field), 120);
    CHECK_EQ(v8::formui::layout::fixedHeight(field), -1);

    // При растяжении Width становится весом, а не размером.
    field.hasHorizontalStretch = true;
    field.horizontalStretch = true;
    CHECK_EQ(v8::formui::layout::horizontalWeight(field), 12);
    CHECK_EQ(v8::formui::layout::fixedWidth(field), -1);

    v8::form::Item autoStretch = item(v8::form::ItemType::Field);
    autoStretch.hasVerticalStretch = true;
    autoStretch.verticalStretch = true;
    CHECK_EQ(v8::formui::layout::verticalWeight(autoStretch), 1);
    CHECK(v8::formui::layout::growsVertically(autoStretch));
}

V8_TEST(form_layout_group_grows_with_table_descendant) {
    v8::form::Item group = item(v8::form::ItemType::Group);
    group.children.push_back(item(v8::form::ItemType::Field));
    CHECK(!v8::formui::layout::growsVertically(group));

    group.children.push_back(item(v8::form::ItemType::Table));
    CHECK(v8::formui::layout::growsVertically(group));

    // Страница без таблицы остаётся по высоте содержимого.
    v8::form::Item page = item(v8::form::ItemType::Group);
    page.groupKind = 4;
    page.children.push_back(item(v8::form::ItemType::Field));
    CHECK(!v8::formui::layout::growsVertically(page));
}
