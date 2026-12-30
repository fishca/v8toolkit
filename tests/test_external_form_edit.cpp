#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "test_framework.h"
#include "v8/form/form.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/cf_text.h"
#include "v8/metadata/external_object.h"

namespace {

std::filesystem::path externalFormTestPath(const char* name) {
    auto path = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove(path);
    return path;
}

void removeExternalFormTestFile(const std::filesystem::path& path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + ".v8toolkit-tmp");
}

v8::metadata::cf::Object* onlyObject(v8::metadata::cf::Configuration& configuration) {
    if (configuration.categories.empty() || configuration.categories[0].objects.empty()) {
        return nullptr;
    }
    return &configuration.categories[0].objects[0];
}

const v8::metadata::cf::Entry* formEntry(
    const std::filesystem::path& path, std::u16string_view formName,
    std::vector<std::uint8_t>* payload, std::u16string* error) {
    // The Reader owns the configuration; callers only need the payload, so the
    // form entry is copied out before the reader is destroyed.
    static v8::metadata::cf::Entry entryCopy;
    static std::u16string guidCopy;
    const auto reader = v8::metadata::cf::Reader::open(path, error);
    if (reader == nullptr) {
        return nullptr;
    }
    v8::metadata::cf::Object* object = onlyObject(reader->configuration());
    if (object == nullptr) {
        *error = u"Нет корневого объекта";
        return nullptr;
    }
    if (!reader->loadSections(*object)) {
        *error = u"Не загружены разделы";
        return nullptr;
    }
    const v8::metadata::cf::Section* forms =
        object->section(v8::metadata::cf::SectionKind::Forms);
    if (forms == nullptr) {
        *error = u"Нет раздела форм";
        return nullptr;
    }
    for (const v8::metadata::cf::Entry& entry : forms->entries) {
        if (entry.name != formName) {
            continue;
        }
        if (!reader->readElementPayload(entry.guid + u".0", payload, error)) {
            return nullptr;
        }
        entryCopy = entry;
        guidCopy = entry.guid;
        return &entryCopy;
    }
    *error = u"Форма не найдена в Reader";
    return nullptr;
}

/// Reads the raw payload text of a form directly through the Reader.
bool readFormRoot(const std::filesystem::path& path, std::u16string_view formName,
                  v8::metadata::cf::TextNode* root, std::u16string* error) {
    std::vector<std::uint8_t> payload;
    if (formEntry(path, formName, &payload, error) == nullptr) {
        return false;
    }
    const std::optional<std::u16string> text = v8::metadata::cf::decodeText(payload);
    if (!text.has_value()) {
        *error = u"Не удалось декодировать payload формы";
        return false;
    }
    v8::metadata::cf::TextError parseError;
    if (!v8::metadata::cf::parseText(*text, *root, &parseError)) {
        *error = u"Не разобран payload формы: " + parseError.toString();
        return false;
    }
    return true;
}

bool readCopyInfoText(const std::filesystem::path& path, std::u16string* text,
                      std::u16string* error) {
    const auto reader = v8::metadata::cf::Reader::open(path, error);
    if (reader == nullptr) {
        return false;
    }
    std::vector<std::uint8_t> payload;
    if (!reader->readElementPayload(u"copyinfo", &payload, error)) {
        return false;
    }
    const std::optional<std::u16string> decoded = v8::metadata::cf::decodeText(payload);
    if (!decoded.has_value()) {
        *error = u"Не удалось декодировать copyinfo";
        return false;
    }
    *text = *decoded;
    return true;
}

bool hasReference(const std::vector<v8::metadata::cf::ExternalReferenceInfo>& references,
                  std::u16string_view form, std::u16string_view item) {
    for (const v8::metadata::cf::ExternalReferenceInfo& reference : references) {
        if (reference.form == form && reference.item == item) {
            return true;
        }
    }
    return false;
}

/// Parses a form with the public form library, the same way the viewer does.
bool readParsedForm(const std::filesystem::path& path, std::u16string_view formName,
                    v8::form::Form* form, std::u16string* error) {
    std::vector<std::uint8_t> payload;
    if (formEntry(path, formName, &payload, error) == nullptr) {
        return false;
    }
    return v8::form::parseForm(payload, form, error);
}

const v8::form::Item* findItem(const std::vector<v8::form::Item>& items,
                               std::u16string_view name) {
    for (const v8::form::Item& item : items) {
        if (item.name == name) {
            return &item;
        }
        if (const v8::form::Item* nested = findItem(item.children, name)) {
            return nested;
        }
    }
    return nullptr;
}

std::vector<std::u16string> topLevelNames(const v8::form::Form& form) {
    std::vector<std::u16string> names;
    for (const v8::form::Item& item : form.items) {
        names.push_back(item.name);
    }
    return names;
}

/// Names of the real child elements of a group/page/table.  The binary form
/// keeps extended tooltips inside the parent record too, and `parseForm`
/// exposes them as Decoration children, so service items are skipped.
std::vector<std::u16string> childNames(const v8::form::Item& item) {
    std::vector<std::u16string> names;
    for (const v8::form::Item& child : item.children) {
        if (v8::form::isServiceItem(child)) {
            continue;
        }
        names.push_back(child.name);
    }
    return names;
}

const v8::metadata::cf::TextNode* findRawItem(const v8::metadata::cf::TextNode& node,
                                              std::u16string_view name) {
    if (node.isList() && node.children.size() > 6 && node.children[0].isInteger() &&
        node.children[1].isList() && node.children[1].children.size() >= 2 &&
        node.children[1].children[0].isInteger() &&
        node.children[1].children[1].isGuid()) {
        const std::u16string itemName = node.children[5].isString()
                                            ? node.children[5].scalar()
                                            : node.children[6].scalar();
        if (itemName == name) {
            return &node;
        }
    }
    for (const v8::metadata::cf::TextNode& child : node.children) {
        if (const v8::metadata::cf::TextNode* found = findRawItem(child, name)) {
            return found;
        }
    }
    return nullptr;
}

const v8::metadata::cf::TextNode* rawChildList(const v8::metadata::cf::TextNode& item,
                                               std::u16string_view code) {
    for (const v8::metadata::cf::TextNode& child : item.children) {
        if (child.isList() && !child.children.empty() && child.children[0].scalar() == code) {
            return &child;
        }
    }
    return nullptr;
}

bool textContains(const std::u16string& text, std::u16string_view needle,
                  std::size_t* count = nullptr) {
    std::size_t found = 0;
    std::size_t start = 0;
    while (true) {
        const std::size_t position = text.find(needle, start);
        if (position == std::u16string::npos) {
            break;
        }
        ++found;
        start = position + needle.size();
    }
    if (count != nullptr) {
        *count = found;
    }
    return found > 0;
}

std::u16string readModule(const std::filesystem::path& path, std::u16string_view form,
                          std::u16string* error = nullptr) {
    v8::metadata::FormModuleInfo info;
    std::u16string localError;
    if (!v8::metadata::cf::readExternalFormModule(path, form, &info,
                                                  error == nullptr ? &localError : error)) {
        return {};
    }
    return info.text;
}

void checkCreateForm(const std::filesystem::path& path, v8::metadata::cf::ExternalKind kind,
                     const std::u16string& objectName, v8::metadata::cf::ExternalFormInfo* form,
                     std::u16string* error) {
    CHECK(v8::metadata::cf::createExternalObject(path, kind, objectName, u"", u"", nullptr,
                                                 error));
    v8::metadata::cf::ExternalFormDraft draft;
    draft.name = u"Форма";
    draft.synonym = u"Основная форма";
    CHECK(v8::metadata::cf::addExternalForm(path, draft, form, error));
}

} // namespace

// ---------------------------------------------------------------------------
// Properties of fields, groups, pages and of the pages group; group rename.
// ---------------------------------------------------------------------------
V8_TEST(external_form_item_and_group_update_roundtrip) {
    const std::filesystem::path path =
        externalFormTestPath("v8_external_form_items_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalFormInfo formInfo;
    checkCreateForm(path, v8::metadata::cf::ExternalKind::DataProcessor, u"ФорменнаяОбработка",
                    &formInfo, &error);

    const auto addAttribute = [&](const std::u16string& name, const std::u16string& synonym,
                                  v8::metadata::cf::ExternalValueKind kind,
                                  std::uint32_t length, std::uint32_t digits,
                                  std::uint32_t fraction) {
        v8::metadata::cf::ExternalFormAttributeDraft draft;
        draft.form = u"Форма";
        draft.name = name;
        draft.synonym = synonym;
        draft.kind = kind;
        draft.length = length;
        draft.digits = digits;
        draft.fraction = fraction;
        v8::metadata::cf::ExternalFormAttributeInfo info;
        CHECK(v8::metadata::cf::addExternalFormAttribute(path, draft, &info, &error));
        return info;
    };
    const v8::metadata::cf::ExternalFormAttributeInfo stringAttr =
        addAttribute(u"Заголовок", u"Заголовок отчёта",
                     v8::metadata::cf::ExternalValueKind::String, 40, 10, 2);
    addAttribute(u"Количество", u"", v8::metadata::cf::ExternalValueKind::Number, 20, 12, 3);
    addAttribute(u"Печатать", u"Печатать сразу",
                 v8::metadata::cf::ExternalValueKind::Boolean, 20, 10, 2);
    addAttribute(u"ДатаНачала", u"", v8::metadata::cf::ExternalValueKind::Date, 20, 10, 2);

    v8::metadata::cf::ExternalFormFieldDraft fieldDraft;
    fieldDraft.form = u"Форма";
    fieldDraft.attribute = u"Заголовок";
    v8::metadata::cf::ExternalFormFieldInfo fieldInfo;
    CHECK(v8::metadata::cf::addExternalFormField(path, fieldDraft, &fieldInfo, &error));
    CHECK_EQ(fieldInfo.name, u"ПолеЗаголовок");
    CHECK_EQ(fieldInfo.title, u"Заголовок отчёта");
    CHECK_EQ(fieldInfo.id, stringAttr.id);

    fieldDraft.attribute = u"Количество";
    fieldDraft.name = u"КоличествоПоле";
    fieldDraft.title = u"Сколько";
    CHECK(v8::metadata::cf::addExternalFormField(path, fieldDraft, nullptr, &error));

    // A usual group with a measured orientation; the "Основная" group stays as
    // the template wrote it.
    v8::metadata::FormGroupDraft groupDraft;
    groupDraft.form = u"Форма";
    groupDraft.name = u"Группа1";
    groupDraft.title = u"Группа 1";
    groupDraft.orientation = 1;
    v8::metadata::FormWriteResult writeResult;
    CHECK(v8::metadata::cf::addExternalFormGroup(path, groupDraft, &writeResult, &error));
    CHECK_EQ(writeResult.uuid, formInfo.uuid);

    // ----- field: title, tooltip, visibility, availability, read-only, title
    // location, size, multi-line and own font -----
    v8::metadata::FormItemUpdate fieldUpdate;
    fieldUpdate.catalog = u"Игнорируется";
    fieldUpdate.form = u"Форма";
    fieldUpdate.name = u"ПолеЗаголовок";
    fieldUpdate.updateTitle = true;
    fieldUpdate.title = u"Новый заголовок";
    fieldUpdate.updateTooltip = true;
    fieldUpdate.tooltip = u"Подсказка поля";
    fieldUpdate.updateVisible = true;
    fieldUpdate.visible = true;
    fieldUpdate.updateEnabled = true;
    fieldUpdate.enabled = false;
    fieldUpdate.updateReadOnly = true;
    fieldUpdate.readOnly = true;
    fieldUpdate.updateTitleLocation = true;
    fieldUpdate.titleLocation = 2;
    fieldUpdate.updateWidth = true;
    fieldUpdate.width = 25;
    fieldUpdate.updateHeight = true;
    fieldUpdate.height = 10;
    fieldUpdate.updateMultiLine = true;
    fieldUpdate.multiLine = true;
    fieldUpdate.font.write = true;
    fieldUpdate.font.faceName = u"Courier New";
    fieldUpdate.font.heightTenths = 120;
    fieldUpdate.font.bold = true;
    fieldUpdate.font.hasFlags = true;
    CHECK(v8::metadata::cf::updateExternalFormItem(path, fieldUpdate, &writeResult, &error));

    {
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const v8::metadata::cf::TextNode* item = findRawItem(root, u"ПолеЗаголовок");
        CHECK(item != nullptr);
        if (item != nullptr && item->children.size() > 43) {
            CHECK_EQ(item->children[7].toInteger(), std::int64_t{2});   // TitleLocation=Left
            CHECK_EQ(item->children[13].toInteger(), std::int64_t{0});  // Enabled=false
            CHECK_EQ(item->children[14].toInteger(), std::int64_t{1});  // ReadOnly
            CHECK_EQ(item->children[43].toInteger(), std::int64_t{1});  // Visible
            CHECK_EQ(item->children[9].children[2].children[1].scalar(),
                     u"Новый заголовок");
            CHECK_EQ(item->children[10].children[2].children[1].scalar(),
                     u"Подсказка поля");
            const v8::metadata::cf::TextNode* layout = rawChildList(*item, u"36");
            CHECK(layout != nullptr);
            if (layout != nullptr && layout->children.size() > 40) {
                CHECK_EQ(layout->children[2].toInteger(), std::int64_t{25});
                CHECK_EQ(layout->children[3].toInteger(), std::int64_t{10});
                CHECK_EQ(layout->children[8].toInteger(), std::int64_t{1});  // MultiLine
                const v8::metadata::cf::TextNode& font = layout->children[40];
                CHECK(font.isList());
                if (font.isList() && font.children.size() > 16) {
                    CHECK_EQ(font.children[0].toInteger(), std::int64_t{7});
                    CHECK_EQ(font.children[1].toInteger(), std::int64_t{0});  // own font
                    CHECK_EQ(font.children[2].toInteger(), std::int64_t{63}); // flags
                    CHECK_EQ(font.children[3].toInteger(), std::int64_t{120});
                    CHECK_EQ(font.children[7].toInteger(), std::int64_t{700}); // bold
                    CHECK_EQ(font.children[16].scalar(), u"Courier New");
                }
            }
        }
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* parsed = findItem(form.items, u"ПолеЗаголовок");
        CHECK(parsed != nullptr);
        if (parsed != nullptr) {
            CHECK_EQ(parsed->title, u"Новый заголовок");
            CHECK_EQ(parsed->tooltip, u"Подсказка поля");
            CHECK(parsed->visible);
            CHECK(!parsed->enabled);
            CHECK(parsed->readOnly);
            CHECK(parsed->multiLine);
            CHECK(parsed->titleLocation == v8::form::TitleLocation::Left);
            CHECK_EQ(parsed->attributeId, static_cast<int>(stringAttr.id));
            CHECK_EQ(parsed->dataPath, u"Заголовок");
        }
        CHECK_EQ(form.attributes.size(), std::size_t{5});
    }

    // ----- element events: OnChange goes to the field's own event record and
    // the module receives the measured InputField stub -----
    {
        v8::metadata::FormItemUpdate fieldEvents;
        fieldEvents.form = u"Форма";
        fieldEvents.name = u"ПолеЗаголовок";
        fieldEvents.events.set.push_back({u"OnChange", u"ЗаголовокПриИзменении"});
        v8::metadata::FormWriteResult eventResult;
        CHECK(v8::metadata::cf::updateExternalFormItem(path, fieldEvents, &eventResult, &error));
        CHECK_EQ(eventResult.uuid, formInfo.uuid);
        CHECK_EQ(eventResult.handlersCreated.size(), std::size_t{1});
        if (eventResult.handlersCreated.size() == 1) {
            CHECK_EQ(eventResult.handlersCreated[0], u"ЗаголовокПриИзменении");
        }
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(textContains(module,
                           u"&НаКлиенте\r\nПроцедура ЗаголовокПриИзменении(Элемент)"));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* parsed = findItem(form.items, u"ПолеЗаголовок");
        CHECK(parsed != nullptr);
        if (parsed != nullptr) {
            CHECK_EQ(parsed->events.size(), std::size_t{1});
            if (parsed->events.size() == 1) {
                CHECK_EQ(parsed->events[0].name, u"OnChange");
                CHECK_EQ(parsed->events[0].handler, u"ЗаголовокПриИзменении");
            }
        }
        // Clearing the set removes the handler from the record but keeps the
        // generated procedure in the module.
        fieldEvents.events = v8::metadata::FormEventEdit{};
        fieldEvents.events.clear = true;
        CHECK(v8::metadata::cf::updateExternalFormItem(path, fieldEvents, nullptr, &error));
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        parsed = findItem(form.items, u"ПолеЗаголовок");
        CHECK(parsed != nullptr);
        if (parsed != nullptr) {
            CHECK(parsed->events.empty());
        }
    }

    // ----- group properties (record and layout) -----
    v8::metadata::FormItemUpdate groupUpdate;
    groupUpdate.form = u"Форма";
    groupUpdate.name = u"Группа1";
    groupUpdate.updateHorizontalSpacing = true;
    groupUpdate.horizontalSpacing = 3;
    groupUpdate.updateVerticalSpacing = true;
    groupUpdate.verticalSpacing = 1;
    groupUpdate.updateHorizontalAlign = true;
    groupUpdate.horizontalAlign = 2;
    groupUpdate.updateVerticalAlign = true;
    groupUpdate.verticalAlign = 0;
    groupUpdate.updateThroughAlign = true;
    groupUpdate.throughAlign = 0;
    groupUpdate.updateShowLeftMargin = true;
    groupUpdate.showLeftMargin = false;
    groupUpdate.updateChildItemsWidth = true;
    groupUpdate.childItemsWidth = 3;
    groupUpdate.updateChildrenAlign = true;
    groupUpdate.childrenAlign = 5;
    groupUpdate.updateControlRepresentation = true;
    groupUpdate.controlRepresentation = 1;
    groupUpdate.updateStretch = true;
    groupUpdate.horizontalStretch = 1;
    groupUpdate.verticalStretch = 0;
    groupUpdate.updateToolTipRepresentation = true;
    groupUpdate.toolTipRepresentation = 3;
    groupUpdate.updateBackColor = true;
    groupUpdate.backColor = u"#00FF00";
    groupUpdate.updateTitleTextColor = true;
    groupUpdate.titleTextColor = u"#000080";
    groupUpdate.updateCollapsedTitle = true;
    groupUpdate.collapsedTitle = u"Развернуть";
    groupUpdate.updateWidth = true;
    groupUpdate.width = 12;
    groupUpdate.updateEnabled = true;
    groupUpdate.enabled = false;
    groupUpdate.updateShortcut = true;
    groupUpdate.shortcut = u"Ctrl+S";
    CHECK(v8::metadata::cf::updateExternalFormItem(path, groupUpdate, &writeResult, &error));

    {
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const v8::metadata::cf::TextNode* group = findRawItem(root, u"Группа1");
        CHECK(group != nullptr);
        if (group != nullptr && group->children.size() >= 29) {
            CHECK_EQ(group->children[10].toInteger(), std::int64_t{0});  // Enabled=false
            CHECK_EQ(group->children[12].toInteger(), std::int64_t{12}); // Width
            CHECK_EQ(group->children[14].toInteger(), std::int64_t{1});  // HStretch
            CHECK_EQ(group->children[15].toInteger(), std::int64_t{0});  // VStretch
            const v8::metadata::cf::TextNode& layout = group->children[20];
            CHECK(layout.isList());
            if (layout.isList() && layout.children.size() >= 21) {
                CHECK_EQ(layout.children[2].toInteger(), std::int64_t{3});
                CHECK_EQ(layout.children[9].children[2].children[0].toInteger(),
                         std::int64_t{65280});
                CHECK_EQ(layout.children[11].toInteger(), std::int64_t{1});
                CHECK_EQ(layout.children[13].toInteger(), std::int64_t{0});
                CHECK_EQ(layout.children[15].toInteger(), std::int64_t{3});
                CHECK_EQ(layout.children[16].toInteger(), std::int64_t{1});
                CHECK_EQ(layout.children[17].toInteger(), std::int64_t{2});
                CHECK_EQ(layout.children[18].toInteger(), std::int64_t{0});
                CHECK_EQ(layout.children[19].toInteger(), std::int64_t{0});
                CHECK_EQ(layout.children[20].toInteger(), std::int64_t{5});
                CHECK_EQ(layout.children[14].children[2].children[1].scalar(), u"Развернуть");
                CHECK_EQ(group->children[16].children[2].children[0].toInteger(),
                         std::int64_t{8388608});
                CHECK_EQ(group->children[18].children[1].toInteger(), std::int64_t{83});
                CHECK_EQ(group->children[18].children[2].toInteger(), std::int64_t{8});
            }
        }
    }

    // ----- rename the group and change its title; the element id and the
    // tooltip name follow the rename -----
    // A decoration as the first child has element code 12, the same code as
    // the extended tooltip: the rename must touch the tooltip only.
    v8::metadata::FormDecorationDraft inGroup;
    inGroup.form = u"Форма";
    inGroup.name = u"НадписьВГруппе";
    inGroup.title = u"В группе";
    inGroup.group = u"Группа1";
    CHECK(v8::metadata::cf::addExternalFormDecoration(path, inGroup, &writeResult, &error));
    int groupBinaryId = 0;
    {
        v8::form::Form before;
        CHECK(readParsedForm(path, u"Форма", &before, &error));
        const v8::form::Item* group = findItem(before.items, u"Группа1");
        CHECK(group != nullptr);
        if (group != nullptr) {
            groupBinaryId = group->binaryId;
        }
    }
    v8::metadata::FormGroupUpdate groupRename;
    groupRename.form = u"Форма";
    groupRename.name = u"Группа1";
    groupRename.newName = u"ГруппаНовая";
    groupRename.title = u"Группа новая";
    CHECK(v8::metadata::cf::updateExternalFormGroup(path, groupRename, &writeResult, &error));

    // ----- pages group + page properties -----
    v8::metadata::FormPagesDraft pages;
    pages.form = u"Форма";
    pages.name = u"Страницы1";
    pages.title = u"Наши страницы";
    CHECK(v8::metadata::cf::addExternalFormPages(path, pages, &writeResult, &error));
    v8::metadata::FormPageDraft page;
    page.form = u"Форма";
    page.pages = u"Страницы1";
    page.name = u"Страница1";
    page.title = u"Первая";
    CHECK(v8::metadata::cf::addExternalFormPage(path, page, &writeResult, &error));

    v8::metadata::FormItemUpdate pageUpdate;
    pageUpdate.form = u"Форма";
    pageUpdate.name = u"Страница1";
    pageUpdate.updateTitle = true;
    pageUpdate.title = u"Страница А";
    pageUpdate.updateShowTitle = true;
    pageUpdate.showTitle = false;
    pageUpdate.updateOrientation = true;
    pageUpdate.orientation = 1;
    pageUpdate.updateBackColor = true;
    pageUpdate.backColor = u"#00FF00";
    pageUpdate.updateWidth = true;
    pageUpdate.width = 17;
    pageUpdate.updateHeight = true;
    pageUpdate.height = 23;
    pageUpdate.updateStretch = true;
    pageUpdate.horizontalStretch = 1;
    pageUpdate.verticalStretch = 0;
    pageUpdate.updateEnabled = true;
    pageUpdate.enabled = false;
    pageUpdate.updateReadOnly = true;
    pageUpdate.readOnly = true;
    pageUpdate.titleFont.write = true;
    pageUpdate.titleFont.faceName = u"Courier New";
    pageUpdate.titleFont.heightTenths = 120;
    pageUpdate.titleFont.bold = true;
    pageUpdate.titleFont.hasFlags = true;
    pageUpdate.updateShortcut = true;
    pageUpdate.shortcut = u"Ctrl+S";
    CHECK(v8::metadata::cf::updateExternalFormItem(path, pageUpdate, &writeResult, &error));

    v8::metadata::FormItemUpdate pagesUpdate;
    pagesUpdate.form = u"Форма";
    pagesUpdate.name = u"Страницы1";
    pagesUpdate.updatePagesRepresentation = true;
    pagesUpdate.pagesRepresentation = 2;
    pagesUpdate.updateVisible = true;
    pagesUpdate.visible = false;
    CHECK(v8::metadata::cf::updateExternalFormItem(path, pagesUpdate, &writeResult, &error));

    {
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        CHECK(findRawItem(root, u"Группа1") == nullptr);
        const v8::metadata::cf::TextNode* renamed = findRawItem(root, u"ГруппаНовая");
        CHECK(renamed != nullptr);
        if (renamed != nullptr && renamed->children.size() > 8) {
            CHECK_EQ(renamed->children[6].scalar(), u"ГруппаНовая");
            CHECK_EQ(renamed->children[7].children[2].children[1].scalar(),
                     u"Группа новая");
            bool tooltipRenamed = false;
            for (const v8::metadata::cf::TextNode& child : renamed->children) {
                if (child.isList() && child.children.size() > 6 &&
                    child.children[6].isString() &&
                    child.children[6].scalar() == u"ГруппаНоваяРасширеннаяПодсказка") {
                    tooltipRenamed = true;
                }
            }
            CHECK(tooltipRenamed);
        }
        const v8::metadata::cf::TextNode* nestedDecoration =
            findRawItem(root, u"НадписьВГруппе");
        CHECK(nestedDecoration != nullptr);
        if (nestedDecoration != nullptr && nestedDecoration->children.size() > 6) {
            CHECK_EQ(nestedDecoration->children[0].toInteger(), std::int64_t{12});
            CHECK_EQ(nestedDecoration->children[6].scalar(), u"НадписьВГруппе");
            CHECK_EQ(nestedDecoration->children[7].children[2].children[1].scalar(),
                     u"В группе");
        }
        const v8::metadata::cf::TextNode* pageRecord = findRawItem(root, u"Страница1");
        CHECK(pageRecord != nullptr);
        if (pageRecord != nullptr && pageRecord->children.size() >= 30) {
            CHECK_EQ(pageRecord->children[5].toInteger(), std::int64_t{4});
            CHECK_EQ(pageRecord->children[7].children.size(), std::size_t{3});
            CHECK_EQ(pageRecord->children[10].toInteger(), std::int64_t{0});
            CHECK_EQ(pageRecord->children[11].toInteger(), std::int64_t{1});
            CHECK_EQ(pageRecord->children[12].toInteger(), std::int64_t{17});
            CHECK_EQ(pageRecord->children[13].toInteger(), std::int64_t{23});
            CHECK_EQ(pageRecord->children[14].toInteger(), std::int64_t{1});
            CHECK_EQ(pageRecord->children[15].toInteger(), std::int64_t{0});
            CHECK_EQ(pageRecord->children[16].children[1].toInteger(), std::int64_t{4});
            CHECK(pageRecord->children[17].isList());
            if (pageRecord->children[17].isList() &&
                pageRecord->children[17].children.size() > 3) {
                CHECK_EQ(pageRecord->children[17].children[0].toInteger(),
                         std::int64_t{7});
                CHECK_EQ(pageRecord->children[17].children[1].toInteger(),
                         std::int64_t{0});
                CHECK_EQ(pageRecord->children[17].children[3].toInteger(),
                         std::int64_t{120});
            }
            CHECK_EQ(pageRecord->children[18].children[1].toInteger(), std::int64_t{83});
            CHECK_EQ(pageRecord->children[18].children[2].toInteger(), std::int64_t{8});
            const v8::metadata::cf::TextNode& block = pageRecord->children[20];
            CHECK(block.isList());
            if (block.isList() && block.children.size() == 20) {
                CHECK_EQ(block.children[0].toInteger(), std::int64_t{18});
                CHECK_EQ(block.children[2].toInteger(), std::int64_t{1});
                CHECK_EQ(block.children[6].toInteger(), std::int64_t{0});
                CHECK_EQ(block.children[16].toInteger(), std::int64_t{1});
                CHECK_EQ(block.children[17].toInteger(), std::int64_t{1});
                CHECK_EQ(block.children[9].children[2].children[0].toInteger(),
                         std::int64_t{65280});
            }
        }
        const v8::metadata::cf::TextNode* pagesRecord = findRawItem(root, u"Страницы1");
        CHECK(pagesRecord != nullptr);
        if (pagesRecord != nullptr && pagesRecord->children.size() > 24) {
            CHECK_EQ(pagesRecord->children[5].toInteger(), std::int64_t{3});
            CHECK_EQ(pagesRecord->children[20].children[0].toInteger(), std::int64_t{4});
            CHECK_EQ(pagesRecord->children[20].children[1].toInteger(), std::int64_t{2});
            CHECK_EQ(pagesRecord->children[20].children[5].toInteger(), std::int64_t{2});
            CHECK_EQ(pagesRecord->children[21].toInteger(), std::int64_t{1});
            CHECK(pagesRecord->children[22].isGuid());
            CHECK(pagesRecord->children[23].isList());
            CHECK_EQ(pagesRecord->children[24].toInteger(), std::int64_t{0});
        }
    }
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(findItem(form.items, u"Группа1") == nullptr);
        const v8::form::Item* group = findItem(form.items, u"ГруппаНовая");
        CHECK(group != nullptr);
        if (group != nullptr) {
            CHECK(group->type == v8::form::ItemType::Group);
            CHECK_EQ(group->groupKind, 5);
            CHECK_EQ(group->title, u"Группа новая");
            CHECK_EQ(group->binaryId, groupBinaryId);
            CHECK(!group->enabled);
            CHECK(childNames(*group) ==
                  (std::vector<std::u16string>{u"НадписьВГруппе"}));
            CHECK_EQ(group->widthUnits, 12);
            CHECK_EQ(group->horizontalSpacing, 3);
            CHECK_EQ(group->verticalSpacing, 1);
            CHECK_EQ(group->horizontalAlign, 2);
            CHECK_EQ(group->contentVerticalAlign, 0);
            CHECK_EQ(group->throughAlign, 0);
            CHECK_EQ(group->showLeftMargin, 0);
            CHECK_EQ(group->childItemsWidth, 3);
            CHECK_EQ(group->childrenAlign, 5);
            CHECK_EQ(group->controlRepresentation, 1);
            CHECK_EQ(group->toolTipRepresentation, 3);
            CHECK_EQ(group->collapsedTitle, u"Развернуть");
            CHECK_EQ(group->shortcut, u"Ctrl+S");
            CHECK_EQ(group->backColor, u"#00FF00");
        }
        const v8::form::Item* pageItem = findItem(form.items, u"Страница1");
        CHECK(pageItem != nullptr);
        if (pageItem != nullptr) {
            CHECK(pageItem->type == v8::form::ItemType::Group);
            CHECK_EQ(pageItem->groupKind, 4);
            CHECK_EQ(pageItem->title, u"Страница А");
            CHECK(!pageItem->showTitle);
            CHECK(!pageItem->enabled);
            CHECK(pageItem->readOnly);
            CHECK_EQ(pageItem->pageMode, 1);
            CHECK_EQ(pageItem->widthUnits, 17);
            CHECK_EQ(pageItem->heightUnits, 23);
            CHECK(pageItem->horizontalStretch);
            CHECK(!pageItem->verticalStretch);
            CHECK_EQ(pageItem->shortcut, u"Ctrl+S");
            CHECK(pageItem->hasTitleFont);
            CHECK_EQ(pageItem->titleFont.faceName, u"Courier New");
            CHECK_EQ(pageItem->titleFont.heightTenths, 120);
            CHECK(pageItem->titleFont.bold);
        }
        const v8::form::Item* pagesItem = findItem(form.items, u"Страницы1");
        CHECK(pagesItem != nullptr);
        if (pagesItem != nullptr) {
            CHECK_EQ(pagesItem->groupKind, 3);
            CHECK_EQ(pagesItem->pagesRepresentation, 2);
            CHECK(!pagesItem->visible);
            CHECK(childNames(*pagesItem) == (std::vector<std::u16string>{u"Страница1"}));
            CHECK_EQ(pagesItem->title, u"Наши страницы");
        }
    }

    // ----- rejections: unmeasured properties of pages/pages groups, wrong
    // kind, unknown item, nothing to change -----
    {
        v8::metadata::FormWriteResult rejected;
        v8::metadata::FormItemUpdate wrong;
        wrong.form = u"Форма";
        wrong.name = u"Страница1";
        wrong.updateBehavior = true;
        wrong.behavior = 1;
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormItem(path, wrong, &rejected, &error));
        CHECK(error.find(u"не измерено") != std::u16string::npos);
        wrong.updateBehavior = false;
        wrong.name = u"Страницы1";
        wrong.updateHorizontalSpacing = true;
        wrong.horizontalSpacing = 2;
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormItem(path, wrong, &rejected, &error));
        CHECK(error.find(u"не измерено") != std::u16string::npos);
        wrong.updateHorizontalSpacing = false;
        wrong.updateButtonGroupRepresentation = true;
        wrong.buttonGroupRepresentation = 2;
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormItem(path, wrong, &rejected, &error));
        CHECK(error.find(u"группа кнопок") != std::u16string::npos);
        wrong.updateButtonGroupRepresentation = false;
        wrong.name = u"ГруппаНовая";
        wrong.updatePagesRepresentation = true;
        wrong.pagesRepresentation = 1;
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormItem(path, wrong, &rejected, &error));
        CHECK(error.find(u"обычная группа") != std::u16string::npos);
        v8::metadata::FormItemUpdate missing;
        missing.form = u"Форма";
        missing.name = u"НетТакого";
        missing.updateVisible = true;
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormItem(path, missing, &rejected, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
        v8::metadata::FormItemUpdate emptyUpdate;
        emptyUpdate.form = u"Форма";
        emptyUpdate.name = u"ПолеЗаголовок";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormItem(path, emptyUpdate, &rejected, &error));
        CHECK(error.find(u"Не указаны изменения") != std::u16string::npos);
        v8::metadata::FormGroupUpdate badGroup;
        badGroup.form = u"Форма";
        badGroup.name = u"ГруппаНовая";
        badGroup.newName = u"1Плохое";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormGroup(path, badGroup, &rejected, &error));
        CHECK(error.find(u"Недопустимое новое имя группы") != std::u16string::npos);
        badGroup.newName = u"Основная";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormGroup(path, badGroup, &rejected, &error));
        CHECK(error.find(u"уже существует") != std::u16string::npos);
        // «Основная» itself cannot be renamed.
        v8::metadata::FormGroupUpdate mainGroup;
        mainGroup.form = u"Форма";
        mainGroup.name = u"Основная";
        mainGroup.newName = u"ДругаяОсновная";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormGroup(path, mainGroup, &rejected, &error));
        CHECK(error.find(u"Основная") != std::u16string::npos);
    }

    removeExternalFormTestFile(path);
}

// ---------------------------------------------------------------------------
// Form module text, form events and header properties.
// ---------------------------------------------------------------------------
V8_TEST(external_form_header_events_module_roundtrip) {
    const std::filesystem::path path =
        externalFormTestPath("v8_external_form_events_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalFormInfo formInfo;
    checkCreateForm(path, v8::metadata::cf::ExternalKind::DataProcessor, u"СобытийнаяОбработка",
                    &formInfo, &error);

    // The empty form has an empty module: text is empty and present is false.
    {
        v8::metadata::FormModuleInfo info;
        CHECK(v8::metadata::cf::readExternalFormModule(path, u"Форма", &info, &error));
        CHECK_EQ(info.uuid, formInfo.uuid);
        CHECK(info.text.empty());
        CHECK(!info.present);
    }
    // LF from the caller becomes CRLF, as in the platform payload; BOM is not
    // part of the module text.
    const std::u16string moduleText =
        u"&НаКлиенте\r\nПроцедура Тест()\r\n\tСообщить(1);\r\nКонецПроцедуры\r\n";
    CHECK(v8::metadata::cf::writeExternalFormModule(
        path, u"Форма",
        u"\xFEFF&НаКлиенте\nПроцедура Тест()\n\tСообщить(1);\nКонецПроцедуры\n", &error));
    {
        v8::metadata::FormModuleInfo info;
        CHECK(v8::metadata::cf::readExternalFormModule(path, u"Форма", &info, &error));
        CHECK(info.present);
        CHECK_EQ(info.text, moduleText);
    }

    // Events of the form itself: the record sits among the header fields and
    // handler stubs are appended to the module (ADR-0191, ADR-0193).
    {
        v8::metadata::FormEventsUpdate update;
        update.form = u"Форма";
        update.events.set.push_back({u"OnCreateAtServer", u"ПриСозданииНаСервере"});
        update.events.set.push_back({u"BeforeWrite", u"ПередЗаписью"});
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::cf::updateExternalFormEvents(path, update, &result, &error));
        CHECK_EQ(result.uuid, formInfo.uuid);
        CHECK_EQ(result.handlersCreated.size(), std::size_t{2});
        if (result.handlersCreated.size() == 2) {
            CHECK_EQ(result.handlersCreated[0], u"ПриСозданииНаСервере");
            CHECK_EQ(result.handlersCreated[1], u"ПередЗаписью");
        }
    }
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.events.size(), std::size_t{2});
        if (form.events.size() == 2) {
            CHECK_EQ(form.events[0].name, u"OnCreateAtServer");
            CHECK_EQ(form.events[0].handler, u"ПриСозданииНаСервере");
            CHECK_EQ(form.events[1].name, u"BeforeWrite");
            CHECK_EQ(form.events[1].handler, u"ПередЗаписью");
        }
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(module.find(moduleText) == 0);
        CHECK(textContains(module, u"&НаСервере\r\nПроцедура ПриСозданииНаСервере("
                                   u"Отказ, СтандартнаяОбработка)"));
        CHECK(textContains(module, u"Процедура ПередЗаписью("));
    }
    // createHandlers=false: the event is written, the module stays as it is.
    {
        v8::metadata::FormEventsUpdate update;
        update.form = u"Форма";
        update.createHandlers = false;
        update.events.set.push_back({u"BeforeClose", u"ПередЗакрытием"});
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::cf::updateExternalFormEvents(path, update, &result, &error));
        CHECK(result.handlersCreated.empty());
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(module.find(u"ПередЗакрытием") == std::u16string::npos);
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.events.size(), std::size_t{3});
    }
    // Removing one handler keeps the rest; clearing removes all of them but
    // leaves the generated procedures in the module.
    {
        v8::metadata::FormEventsUpdate update;
        update.form = u"Форма";
        update.events.remove.push_back(u"BeforeClose");
        CHECK(v8::metadata::cf::updateExternalFormEvents(path, update, nullptr, &error));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.events.size(), std::size_t{2});
        update.events = v8::metadata::FormEventEdit{};
        update.events.clear = true;
        CHECK(v8::metadata::cf::updateExternalFormEvents(path, update, nullptr, &error));
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(form.events.empty());
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(textContains(module, u"Процедура ПриСозданииНаСервере("));
    }

    // Header: title (field 10), auto title (9), command bar location (17) and
    // vertical scroll (two fields of the trailing 24-field block, ADR-0198).
    {
        v8::metadata::FormHeaderUpdate update;
        update.form = u"Форма";
        update.updateTitle = true;
        update.title = u"Заголовок формы";
        update.updateAutoTitle = true;
        update.autoTitle = false;
        update.updateCommandBarLocation = true;
        update.commandBarLocation = 3;
        update.updateVerticalScroll = true;
        update.verticalScroll = 0;
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::cf::updateExternalFormHeader(path, update, &result, &error));
        CHECK_EQ(result.uuid, formInfo.uuid);
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.title, u"Заголовок формы");
        CHECK(!form.autoTitle);
        CHECK_EQ(form.commandBarLocation, 3);
        CHECK(form.verticalScroll == v8::form::ScrollPolicy::Auto);
    }
    {
        v8::metadata::FormHeaderUpdate update;
        update.form = u"Форма";
        update.updateVerticalScroll = true;
        update.verticalScroll = 3;
        CHECK(v8::metadata::cf::updateExternalFormHeader(path, update, nullptr, &error));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(form.verticalScroll == v8::form::ScrollPolicy::UseWithoutStretch);
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const v8::metadata::cf::TextNode* header = root.child(1);
        CHECK(header != nullptr);
        if (header != nullptr) {
            CHECK_EQ(header->children.size(), std::size_t{52});
            CHECK_EQ(header->children[52 - 19].toInteger(), std::int64_t{3});
            CHECK_EQ(header->children[52 - 9].toInteger(), std::int64_t{3});
        }
    }
    {
        v8::metadata::FormHeaderUpdate update;
        update.form = u"Форма";
        update.updateVerticalScroll = true;
        update.verticalScroll = 0;
        CHECK(v8::metadata::cf::updateExternalFormHeader(path, update, nullptr, &error));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(form.verticalScroll == v8::form::ScrollPolicy::Auto);
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        if (const v8::metadata::cf::TextNode* header = root.child(1)) {
            CHECK_EQ(header->children[52 - 19].toInteger(), std::int64_t{0});
            CHECK_EQ(header->children[52 - 9].toInteger(), std::int64_t{0});
        }
    }
    {
        v8::metadata::FormHeaderUpdate update;
        update.form = u"Форма";
        update.updateTitle = true;
        update.title.clear();
        update.updateAutoTitle = true;
        update.autoTitle = true;
        update.updateCommandBarLocation = true;
        update.commandBarLocation = 1;
        CHECK(v8::metadata::cf::updateExternalFormHeader(path, update, nullptr, &error));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(form.title.empty());
        CHECK(form.autoTitle);
        CHECK_EQ(form.commandBarLocation, 1);
    }
    // Writing an empty module clears the text; present becomes false.
    CHECK(v8::metadata::cf::writeExternalFormModule(path, u"Форма", u"", &error));
    {
        v8::metadata::FormModuleInfo info;
        CHECK(v8::metadata::cf::readExternalFormModule(path, u"Форма", &info, &error));
        CHECK(info.text.empty());
        CHECK(!info.present);
    }

    // ----- invalid cases -----
    {
        v8::metadata::FormEventsUpdate update;
        update.form = u"Форма";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormEvents(path, update, nullptr, &error));
        CHECK(error.find(u"Не указаны изменения событий") != std::u16string::npos);
        update.events.set.push_back({u"OnCreateAtServer", u"Обработчик"});
        update.form = u"НетТакой";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormEvents(path, update, nullptr, &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);
        update.form = u"Форма";
        update.events = v8::metadata::FormEventEdit{};
        update.events.set.push_back({u"ОпечаткаСобытия", u"Обработчик"});
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormEvents(path, update, nullptr, &error));
        CHECK(error.find(u"не измерено") != std::u16string::npos);
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(form.events.empty());

        v8::metadata::FormHeaderUpdate header;
        header.form = u"Форма";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormHeader(path, header, nullptr, &error));
        CHECK(error.find(u"Не указаны свойства заголовка") != std::u16string::npos);
        header.updateCommandBarLocation = true;
        header.commandBarLocation = 4;
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormHeader(path, header, nullptr, &error));
        CHECK(error.find(u"Положение командной панели") != std::u16string::npos);
        header.updateCommandBarLocation = false;
        header.updateVerticalScroll = true;
        header.verticalScroll = 4;
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormHeader(path, header, nullptr, &error));
        CHECK(error.find(u"Вертикальная прокрутка") != std::u16string::npos);
        header.updateVerticalScroll = false;
        header.updateTitle = true;
        header.form = u"НетТакой";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormHeader(path, header, nullptr, &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);

        v8::metadata::FormModuleInfo info;
        error.clear();
        CHECK(!v8::metadata::cf::readExternalFormModule(path, u"НетТакой", &info, &error));
        CHECK(!error.empty());
        error.clear();
        CHECK(!v8::metadata::cf::writeExternalFormModule(path, u"НетТакой", u"код", &error));
        CHECK(!error.empty());
        error.clear();
        CHECK(!v8::metadata::cf::writeExternalFormModule(path, u"", u"код", &error));
        CHECK(error.find(u"Не задано имя формы") != std::u16string::npos);
    }

    removeExternalFormTestFile(path);
}

// ---------------------------------------------------------------------------
// Groups, decorations, pages, buttons and commands created from the measured
// templates, plus button removal and the first/last-button header patch.
// ---------------------------------------------------------------------------
V8_TEST(external_form_containers_and_buttons_roundtrip) {
    const std::filesystem::path path =
        externalFormTestPath("v8_external_form_buttons_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalFormInfo formInfo;
    checkCreateForm(path, v8::metadata::cf::ExternalKind::DataProcessor, u"КнопочнаяОбработка",
                    &formInfo, &error);
    v8::metadata::FormWriteResult writeResult;

    v8::metadata::FormGroupDraft group;
    group.form = u"Форма";
    group.name = u"Группа1";
    group.title = u"Группа 1";
    CHECK(v8::metadata::cf::addExternalFormGroup(path, group, &writeResult, &error));
    CHECK_EQ(writeResult.uuid, formInfo.uuid);

    v8::metadata::FormDecorationDraft decoration;
    decoration.form = u"Форма";
    decoration.name = u"Надпись1";
    decoration.title = u"Наша надпись";
    CHECK(v8::metadata::cf::addExternalFormDecoration(path, decoration, &writeResult, &error));
    decoration.name = u"Надпись2";
    decoration.group = u"Группа1";
    CHECK(v8::metadata::cf::addExternalFormDecoration(path, decoration, &writeResult, &error));

    v8::metadata::FormPagesDraft pages;
    pages.form = u"Форма";
    pages.name = u"Страницы1";
    pages.title = u"Наши страницы";
    CHECK(v8::metadata::cf::addExternalFormPages(path, pages, &writeResult, &error));
    v8::metadata::FormPageDraft page;
    page.form = u"Форма";
    page.pages = u"Страницы1";
    page.name = u"Страница1";
    page.title = u"Первая";
    CHECK(v8::metadata::cf::addExternalFormPage(path, page, &writeResult, &error));
    page.name = u"Страница2";
    page.title.clear();
    CHECK(v8::metadata::cf::addExternalFormPage(path, page, &writeResult, &error));

    // First button: the command and the handler stub are created, the header
    // gains the six interface records (ADR-0177) and its button flag becomes 4.
    v8::metadata::FormButtonDraft button;
    button.form = u"Форма";
    button.name = u"Кнопка1";
    button.title = u"Записать";
    button.action = u"ОбработчикЗаписи";
    CHECK(v8::metadata::cf::addExternalFormButton(path, button, &writeResult, &error));
    CHECK_EQ(writeResult.uuid, formInfo.uuid);
    CHECK_EQ(writeResult.handlersCreated.size(), std::size_t{1});
    if (writeResult.handlersCreated.size() == 1) {
        CHECK_EQ(writeResult.handlersCreated[0], u"ОбработчикЗаписи");
    }
    int firstButtonId = 0;
    {
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const v8::metadata::cf::TextNode* header = root.child(1);
        CHECK(header != nullptr);
        if (header != nullptr) {
            // 52 template fields + three extra top-level items (6 fields) +
            // the six interface records of the first button.
            CHECK_EQ(header->children.size(), std::size_t{64});
            CHECK_EQ(header->children[18].toInteger(), std::int64_t{4});
            // The command bar and the element counter moved down by six.
            CHECK(header->children[30].isList());
            if (header->children[30].isList()) {
                CHECK_EQ(header->children[30].children[0].toInteger(), std::int64_t{22});
                CHECK_EQ(header->children[30].children[5].toInteger(), std::int64_t{9});
                CHECK_EQ(header->children[30].children[21].toInteger(), std::int64_t{1});
                const v8::metadata::cf::TextNode& barButton =
                    header->children[30].children[23];
                CHECK_EQ(barButton.children[0].toInteger(), std::int64_t{31});
                firstButtonId = static_cast<int>(barButton.children[1].children[0].toInteger());
                CHECK_EQ(barButton.children[8].children[0].toInteger(), std::int64_t{1});
                CHECK_EQ(barButton.children[32].children[1].children[0].toInteger(),
                         std::int64_t{firstButtonId + 1});
            }
            // Four top-level items: «Основная», «Группа1», «Надпись1», «Страницы1».
            CHECK_EQ(header->children[31].toInteger(), std::int64_t{4});
            CHECK(header->children[32].isGuid());
            CHECK_EQ(header->children[33].children[6].scalar(), u"Основная");
        }
        const v8::metadata::cf::TextNode* commands = root.child(5);
        CHECK(commands != nullptr);
        if (commands != nullptr && commands->children.size() == 3) {
            CHECK_EQ(commands->children[0].toInteger(), std::int64_t{0});
            CHECK_EQ(commands->children[1].toInteger(), std::int64_t{1});
            const v8::metadata::cf::TextNode& command = commands->children[2];
            CHECK_EQ(command.children[0].toInteger(), std::int64_t{9});
            CHECK_EQ(command.children[1].children[0].toInteger(), std::int64_t{1});
            CHECK_EQ(command.children[1].children[1].normalizedGuid(),
                     u"409b9a53-7f7e-4178-86c1-33176c7c7a7a");
            CHECK_EQ(command.children[2].scalar(), u"Кнопка1Команда");
            CHECK_EQ(command.children[3].children[2].children[1].scalar(), u"Записать");
            CHECK_EQ(command.children[7].children[0].toInteger(), std::int64_t{4});
            CHECK_EQ(command.children[7].children[1].toInteger(), std::int64_t{0});
            CHECK_EQ(command.children[8].scalar(), u"ОбработчикЗаписи");
        }
    }
    {
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(textContains(module,
                           u"&НаКлиенте\r\nПроцедура ОбработчикЗаписи(Команда)"));
    }
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* parsedButton = findItem(form.items, u"Кнопка1");
        CHECK(parsedButton != nullptr);
        if (parsedButton != nullptr) {
            CHECK(parsedButton->type == v8::form::ItemType::Button);
            CHECK_EQ(parsedButton->commandId, 1);
            CHECK_EQ(parsedButton->commandName, u"Form.Command.Кнопка1Команда");
            CHECK_EQ(parsedButton->title, u"Записать");
            CHECK_EQ(parsedButton->binaryId, firstButtonId);
            CHECK_EQ(parsedButton->tooltip, u"Записать");
        }
        CHECK_EQ(form.commands.size(), std::size_t{1});
        if (form.commands.size() == 1) {
            CHECK_EQ(form.commands[0].id, 1);
            CHECK_EQ(form.commands[0].name, u"Кнопка1Команда");
            CHECK_EQ(form.commands[0].synonym, u"Записать");
            CHECK_EQ(form.commands[0].collectionGuid,
                     u"409b9a53-7f7e-4178-86c1-33176c7c7a7a");
        }
    }

    // Second button inside a page: the header is not patched again, the
    // command gets id 2 and the button gets fresh item numbers.
    button.name = u"Кнопка2";
    button.title.clear();
    button.action.clear();
    button.group = u"Страница1";
    CHECK(v8::metadata::cf::addExternalFormButton(path, button, &writeResult, &error));
    int secondButtonId = 0;
    {
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const v8::metadata::cf::TextNode* header = root.child(1);
        CHECK(header != nullptr);
        if (header != nullptr) {
            CHECK_EQ(header->children.size(), std::size_t{64});
        }
        const v8::metadata::cf::TextNode* pageRecord = findRawItem(root, u"Страница1");
        CHECK(pageRecord != nullptr);
        if (pageRecord != nullptr && pageRecord->children.size() > 23) {
            CHECK_EQ(pageRecord->children[21].toInteger(), std::int64_t{1});
            CHECK(pageRecord->children[22].isGuid());
            const v8::metadata::cf::TextNode& buttonNode = pageRecord->children[23];
            CHECK_EQ(buttonNode.children[0].toInteger(), std::int64_t{31});
            secondButtonId = static_cast<int>(buttonNode.children[1].children[0].toInteger());
            CHECK(secondButtonId > firstButtonId + 1);
            CHECK_EQ(buttonNode.children[8].children[0].toInteger(), std::int64_t{2});
            CHECK_EQ(buttonNode.children[32].children[1].children[0].toInteger(),
                     std::int64_t{secondButtonId + 1});
        }
        const v8::metadata::cf::TextNode* commands = root.child(5);
        CHECK(commands != nullptr);
        if (commands != nullptr && commands->children.size() == 4) {
            CHECK_EQ(commands->children[1].toInteger(), std::int64_t{2});
            CHECK_EQ(commands->children[3].children[2].scalar(), u"Кнопка2Команда");
            CHECK_EQ(commands->children[3].children[1].children[0].toInteger(),
                     std::int64_t{2});
            CHECK_EQ(commands->children[3].children[8].scalar(), u"Кнопка2Команда");
        }
    }
    {
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(textContains(module,
                           u"&НаКлиенте\r\nПроцедура Кнопка2Команда(Команда)"));
    }
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(topLevelNames(form).size(), std::size_t{5});
        const std::vector<std::u16string> expectedTop = {u"ФормаКоманднаяПанель",
                                                         u"Основная", u"Группа1",
                                                         u"Надпись1", u"Страницы1"};
        CHECK(topLevelNames(form) == expectedTop);
        const v8::form::Item* parsedButton = findItem(form.items, u"Кнопка2");
        CHECK(parsedButton != nullptr);
        if (parsedButton != nullptr) {
            CHECK_EQ(parsedButton->commandId, 2);
            CHECK_EQ(parsedButton->commandName, u"Form.Command.Кнопка2Команда");
            CHECK_EQ(parsedButton->binaryId, secondButtonId);
            CHECK_EQ(parsedButton->title, u"Кнопка2");
        }
        const v8::form::Item* groupItem = findItem(form.items, u"Группа1");
        CHECK(groupItem != nullptr);
        if (groupItem != nullptr) {
            CHECK(childNames(*groupItem) == (std::vector<std::u16string>{u"Надпись2"}));
            const v8::form::Item* nestedDecoration = findItem(groupItem->children, u"Надпись2");
            CHECK(nestedDecoration != nullptr);
            if (nestedDecoration != nullptr) {
                CHECK_EQ(nestedDecoration->title, u"Наша надпись");
            }
        }
        const v8::form::Item* pagesItem = findItem(form.items, u"Страницы1");
        CHECK(pagesItem != nullptr);
        if (pagesItem != nullptr) {
            CHECK(childNames(*pagesItem) ==
                  (std::vector<std::u16string>{u"Страница1", u"Страница2"}));
            const v8::form::Item* firstPage = findItem(pagesItem->children, u"Страница1");
            CHECK(firstPage != nullptr);
            if (firstPage != nullptr) {
                CHECK(childNames(*firstPage) == (std::vector<std::u16string>{u"Кнопка2"}));
            }
        }
        const v8::form::Item* decorationItem = findItem(form.items, u"Надпись1");
        CHECK(decorationItem != nullptr);
        if (decorationItem != nullptr) {
            CHECK(decorationItem->type == v8::form::ItemType::Decoration);
            CHECK_EQ(decorationItem->title, u"Наша надпись");
        }
        CHECK_EQ(form.commands.size(), std::size_t{2});
    }

    // ----- duplicate and wrong-container rejections -----
    {
        v8::metadata::FormWriteResult rejected;
        v8::metadata::FormButtonDraft duplicate = button;
        duplicate.group.clear();
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormButton(path, duplicate, &rejected, &error));
        CHECK(error.find(u"уже есть в форме") != std::u16string::npos);

        v8::metadata::FormButtonDraft sameCommand;
        sameCommand.form = u"Форма";
        sameCommand.name = u"Кнопка3";
        sameCommand.command = u"Кнопка1Команда";
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormButton(path, sameCommand, &rejected, &error));
        CHECK(error.find(u"Команда «Кнопка1Команда» уже есть") != std::u16string::npos);

        v8::metadata::FormButtonDraft wrongParent;
        wrongParent.form = u"Форма";
        wrongParent.name = u"КнопкаМимо";
        wrongParent.group = u"Надпись1";
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormButton(path, wrongParent, &rejected, &error));
        CHECK(error.find(u"не группа, страница или группа кнопок") != std::u16string::npos);

        v8::metadata::FormButtonDraft badName;
        badName.form = u"Форма";
        badName.name = u"1Кнопка";
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormButton(path, badName, &rejected, &error));
        CHECK(!error.empty());

        v8::metadata::FormDecorationDraft wrongDecoration;
        wrongDecoration.form = u"Форма";
        wrongDecoration.name = u"Надпись3";
        wrongDecoration.group = u"Надпись1";
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormDecoration(path, wrongDecoration, &rejected,
                                                          &error));
        CHECK(error.find(u"не группа и не страница") != std::u16string::npos);

        v8::metadata::FormDecorationDraft duplicateDecoration = decoration;
        duplicateDecoration.name = u"Надпись1";
        duplicateDecoration.group.clear();
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormDecoration(path, duplicateDecoration,
                                                          &rejected, &error));
        CHECK(error.find(u"уже есть в форме") != std::u16string::npos);

        v8::metadata::FormPagesDraft duplicatePages = pages;
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormPages(path, duplicatePages, &rejected,
                                                     &error));
        CHECK(error.find(u"уже есть в форме") != std::u16string::npos);

        v8::metadata::FormPageDraft pageIntoGroup;
        pageIntoGroup.form = u"Форма";
        pageIntoGroup.pages = u"Группа1";
        pageIntoGroup.name = u"СтраницаМимо";
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormPage(path, pageIntoGroup, &rejected, &error));
        CHECK(error.find(u"не группа страниц") != std::u16string::npos);

        v8::metadata::FormPageDraft pageNoPages;
        pageNoPages.form = u"Форма";
        pageNoPages.name = u"СтраницаБезГруппы";
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormPage(path, pageNoPages, &rejected, &error));
        CHECK(error.find(u"Не указана группа страниц") != std::u16string::npos);

        v8::metadata::FormGroupDraft duplicateGroup = group;
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormGroup(path, duplicateGroup, &rejected, &error));
        CHECK(error.find(u"уже есть в форме") != std::u16string::npos);

        v8::metadata::FormGroupDraft folding;
        folding.form = u"Форма";
        folding.name = u"ГруппаСкладываемая";
        folding.collapsed = 1;
        folding.behavior = -1;
        error.clear();
        CHECK(!v8::metadata::cf::addExternalFormGroup(path, folding, &rejected, &error));
        CHECK(error.find(u"сворачиваемую") != std::u16string::npos);

        // Buttons have no measured events: setting one is rejected whole.
        v8::metadata::FormItemUpdate buttonEvent;
        buttonEvent.form = u"Форма";
        buttonEvent.name = u"Кнопка1";
        buttonEvent.events.set.push_back({u"Click", u"НажатиеКнопкиСобытия"});
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormItem(path, buttonEvent, &rejected, &error));
        CHECK(error.find(u"события не измерены") != std::u16string::npos);
        v8::form::Form unchanged;
        CHECK(readParsedForm(path, u"Форма", &unchanged, &error));
        const v8::form::Item* buttonItem = findItem(unchanged.items, u"Кнопка1");
        CHECK(buttonItem != nullptr);
        if (buttonItem != nullptr) {
            CHECK(buttonItem->events.empty());
        }
        const std::u16string moduleBefore = readModule(path, u"Форма", &error);
        CHECK(moduleBefore.find(u"НажатиеКнопкиСобытия") == std::u16string::npos);
    }

    // ----- removing both buttons returns the header to its no-button shape;
    // the commands stay, as the platform keeps unused commands (ADR-0177) -----
    {
        v8::metadata::FormItemDelete removed;
        removed.form = u"Форма";
        removed.name = u"Кнопка1";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        removed.name = u"Кнопка2";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const v8::metadata::cf::TextNode* header = root.child(1);
        CHECK(header != nullptr);
        if (header != nullptr) {
            // The six interface records are gone; the four top-level items
            // (all pairs are fields of the header) remain.
            CHECK_EQ(header->children.size(), std::size_t{58});
            CHECK_EQ(header->children[18].toInteger(), std::int64_t{1});
            CHECK(header->children[24].isList());
            if (header->children[24].isList()) {
                CHECK_EQ(header->children[24].children[0].toInteger(), std::int64_t{22});
                CHECK_EQ(header->children[24].children[5].toInteger(), std::int64_t{9});
                CHECK_EQ(header->children[24].children[21].toInteger(), std::int64_t{0});
            }
        }
        const v8::metadata::cf::TextNode* commands = root.child(5);
        CHECK(commands != nullptr);
        if (commands != nullptr) {
            CHECK_EQ(commands->children[1].toInteger(), std::int64_t{2});
        }
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(findItem(form.items, u"Кнопка1") == nullptr);
        CHECK(findItem(form.items, u"Кнопка2") == nullptr);
        CHECK_EQ(form.commands.size(), std::size_t{2});
    }
    // A new button after the last one was removed patches the header again and
    // continues the command numbering.
    button.name = u"Кнопка3";
    button.title = u"Третья";
    button.action.clear();
    button.group.clear();
    CHECK(v8::metadata::cf::addExternalFormButton(path, button, &writeResult, &error));
    {
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        if (const v8::metadata::cf::TextNode* header = root.child(1)) {
            CHECK_EQ(header->children.size(), std::size_t{64});
            CHECK_EQ(header->children[18].toInteger(), std::int64_t{4});
        }
        if (const v8::metadata::cf::TextNode* commands = root.child(5)) {
            CHECK_EQ(commands->children[1].toInteger(), std::int64_t{3});
            if (commands->children.size() >= 5) {
                const v8::metadata::cf::TextNode& added = commands->children[4];
                CHECK_EQ(added.children[1].children[0].toInteger(), std::int64_t{3});
                CHECK_EQ(added.children[2].scalar(), u"Кнопка3Команда");
                CHECK_EQ(added.children[8].scalar(), u"Кнопка3Команда");
            }
        }
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* parsed = findItem(form.items, u"Кнопка3");
        CHECK(parsed != nullptr);
        if (parsed != nullptr) {
            CHECK_EQ(parsed->commandId, 3);
            CHECK_EQ(parsed->commandName, u"Form.Command.Кнопка3Команда");
        }
    }

    // Removing a decoration, a page and the pages group with nested items.
    {
        v8::metadata::FormItemDelete removed;
        removed.form = u"Форма";
        removed.name = u"Надпись2";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        removed.name = u"Страница2";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        removed.name = u"Страницы1";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        removed.name = u"Надпись1";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(findItem(form.items, u"Надпись1") == nullptr);
        CHECK(findItem(form.items, u"Надпись2") == nullptr);
        CHECK(findItem(form.items, u"Страницы1") == nullptr);
        CHECK(findItem(form.items, u"Страница1") == nullptr);
        CHECK(findItem(form.items, u"Группа1") != nullptr);
        CHECK(findItem(form.items, u"Кнопка3") != nullptr);

        error.clear();
        CHECK(!v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
        removed.name = u"ФормаКоманднаяПанель";
        error.clear();
        CHECK(!v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        CHECK(error.find(u"Командную панель") != std::u16string::npos);
    }

    removeExternalFormTestFile(path);
}

// ---------------------------------------------------------------------------
// Moving elements inside their container, moving fields into/out of groups
// and pages, reordering fields inside a group, and removing containers.
// ---------------------------------------------------------------------------
V8_TEST(external_form_move_and_field_group_roundtrip) {
    const std::filesystem::path path =
        externalFormTestPath("v8_external_form_move_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalFormInfo formInfo;
    checkCreateForm(path, v8::metadata::cf::ExternalKind::DataProcessor, u"ПереноснаяОбработка",
                    &formInfo, &error);
    v8::metadata::FormWriteResult writeResult;

    const auto addAttributeAndField = [&](const std::u16string& name) {
        v8::metadata::cf::ExternalFormAttributeDraft attribute;
        attribute.form = u"Форма";
        attribute.name = name;
        attribute.kind = v8::metadata::cf::ExternalValueKind::String;
        attribute.length = 20;
        CHECK(v8::metadata::cf::addExternalFormAttribute(path, attribute, nullptr, &error));
        v8::metadata::cf::ExternalFormFieldDraft field;
        field.form = u"Форма";
        field.attribute = name;
        field.name = name;
        CHECK(v8::metadata::cf::addExternalFormField(path, field, nullptr, &error));
    };
    addAttributeAndField(u"Код");
    addAttributeAndField(u"Наименование");
    addAttributeAndField(u"Доп");

    v8::metadata::FormGroupDraft group;
    group.form = u"Форма";
    group.name = u"Группа1";
    group.title = u"Группа 1";
    CHECK(v8::metadata::cf::addExternalFormGroup(path, group, &writeResult, &error));
    group.name = u"Группа2";
    group.title = u"Группа 2";
    CHECK(v8::metadata::cf::addExternalFormGroup(path, group, &writeResult, &error));
    v8::metadata::FormPagesDraft pages;
    pages.form = u"Форма";
    pages.name = u"Страницы1";
    pages.title = u"Наши страницы";
    CHECK(v8::metadata::cf::addExternalFormPages(path, pages, &writeResult, &error));
    v8::metadata::FormPageDraft page;
    page.form = u"Форма";
    page.pages = u"Страницы1";
    page.name = u"Страница1";
    page.title = u"Первая";
    CHECK(v8::metadata::cf::addExternalFormPage(path, page, &writeResult, &error));

    // В группе: поле, надпись между полями, второе поле.  The reorder swaps
    // whole pairs, so the decoration must survive between the fields.
    v8::metadata::FormFieldGroupMove move;
    move.form = u"Форма";
    move.field = u"Наименование";
    move.group = u"Группа1";
    CHECK(v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &writeResult, &error));
    v8::metadata::FormDecorationDraft decoration;
    decoration.form = u"Форма";
    decoration.name = u"Надпись1";
    decoration.title = u"Между полями";
    decoration.group = u"Группа1";
    CHECK(v8::metadata::cf::addExternalFormDecoration(path, decoration, &writeResult, &error));
    move.field = u"Код";
    CHECK(v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &writeResult, &error));
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* groupItem = findItem(form.items, u"Группа1");
        CHECK(groupItem != nullptr);
        if (groupItem != nullptr) {
            CHECK(childNames(*groupItem) ==
                  (std::vector<std::u16string>{u"Наименование", u"Надпись1", u"Код"}));
        }
    }
    v8::metadata::FormFieldGroupReorder reorder;
    reorder.form = u"Форма";
    reorder.group = u"Группа1";
    reorder.field = u"Код";
    reorder.offset = -1;
    CHECK(v8::metadata::cf::moveExternalFormFieldInGroup(path, reorder, &writeResult, &error));

    // Move the third field onto the page inside the pages group.
    move.field = u"Доп";
    move.group = u"Страница1";
    CHECK(v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &writeResult, &error));

    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* groupItem = findItem(form.items, u"Группа1");
        CHECK(groupItem != nullptr);
        if (groupItem != nullptr) {
            // «Код, Надпись1, Наименование»: the field overtook the other field
            // and the decoration stayed between them.
            CHECK(childNames(*groupItem) ==
                  (std::vector<std::u16string>{u"Код", u"Надпись1", u"Наименование"}));
        }
        const v8::form::Item* pageItem = findItem(form.items, u"Страница1");
        CHECK(pageItem != nullptr);
        if (pageItem != nullptr) {
            CHECK(childNames(*pageItem) == (std::vector<std::u16string>{u"Доп"}));
        }
        const v8::form::Item* emptyGroup = findItem(form.items, u"Группа2");
        CHECK(emptyGroup != nullptr);
        if (emptyGroup != nullptr) {
            CHECK(childNames(*emptyGroup).empty());
        }
    }

    // ----- invalid moves -----
    {
        v8::metadata::FormWriteResult rejected;
        move.field = u"Наименование";
        move.group = u"Страницы1";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &rejected, &error));
        CHECK(error.find(u"группа страниц") != std::u16string::npos);
        move.group = u"Код";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &rejected, &error));
        CHECK(error.find(u"не группа и не страница") != std::u16string::npos);
        move.field = u"Группа1";
        move.group = u"Страница1";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &rejected, &error));
        CHECK(error.find(u"не поле ввода") != std::u16string::npos);
        move.field = u"Код";
        move.group = u"Группа1";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &rejected, &error));
        CHECK(error.find(u"уже в") != std::u16string::npos);
        move.group = u"НетТакой";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &rejected, &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);
        move.field = u"НетТакого";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &rejected, &error));
        CHECK(error.find(u"не найдено") != std::u16string::npos);

        // Out of a group: the optional group name is checked, edges and
        // non-field elements are explained.
        v8::metadata::FormFieldGroupOut out;
        out.form = u"Форма";
        out.field = u"Код";
        out.group = u"Страница1";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldOutOfGroup(path, out, &rejected, &error));
        CHECK(error.find(u"не в «Страница1»") != std::u16string::npos);
        out.group.clear();
        out.field = u"НетТакого";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldOutOfGroup(path, out, &rejected, &error));
        CHECK(error.find(u"не найдено") != std::u16string::npos);
        out.field = u"Группа1";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldOutOfGroup(path, out, &rejected, &error));
        CHECK(error.find(u"не поле ввода") != std::u16string::npos);

        // Reorder edges: a missing field, unknown/pages/empty groups and a
        // group holding a single field.
        v8::metadata::FormFieldGroupReorder badReorder;
        badReorder.form = u"Форма";
        badReorder.group = u"Группа1";
        badReorder.field = u"Страница1";
        badReorder.offset = 1;
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldInGroup(path, badReorder, &rejected,
                                                             &error));
        CHECK(error.find(u"не найдено в") != std::u16string::npos);
        badReorder.group = u"НетТакой";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldInGroup(path, badReorder, &rejected,
                                                             &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);
        badReorder.group = u"Страницы1";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldInGroup(path, badReorder, &rejected,
                                                             &error));
        CHECK(error.find(u"группа страниц") != std::u16string::npos);
        badReorder.group = u"Группа2";
        badReorder.field = u"Код";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldInGroup(path, badReorder, &rejected,
                                                             &error));
        CHECK(error.find(u"нет полей") != std::u16string::npos);
        badReorder.offset = 0;
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldInGroup(path, badReorder, &rejected,
                                                             &error));
        CHECK(error.find(u"Смещение равно нулю") != std::u16string::npos);
        badReorder.offset = -1;
        badReorder.group = u"Группа1";
        badReorder.field = u"Код";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldInGroup(path, badReorder, &rejected,
                                                             &error));
        CHECK(error.find(u"уже первое в «Группа1»") != std::u16string::npos);
        badReorder.offset = 1;
        badReorder.field = u"Наименование";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldInGroup(path, badReorder, &rejected,
                                                             &error));
        CHECK(error.find(u"уже последнее в «Группа1»") != std::u16string::npos);
    }

    // Move a field back out of the page: it is appended to the top level.
    {
        v8::metadata::FormFieldGroupOut out;
        out.form = u"Форма";
        out.field = u"Доп";
        out.group = u"Страница1";
        CHECK(v8::metadata::cf::moveExternalFormFieldOutOfGroup(path, out, &writeResult, &error));
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldOutOfGroup(path, out, &writeResult,
                                                                &error));
        CHECK(error.find(u"уже на верхнем уровне") != std::u16string::npos);
        // The field leaves the page but stays in the form.
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* pageItem = findItem(form.items, u"Страница1");
        CHECK(pageItem != nullptr);
        if (pageItem != nullptr) {
            CHECK(childNames(*pageItem).empty());
        }
        const v8::form::Item* onTop = nullptr;
        for (const v8::form::Item& item : form.items) {
            if (item.name == u"Доп") {
                onTop = &item;
            }
        }
        CHECK(onTop != nullptr);
    }

    // Moving a field to and out of a page inside the pages group.
    {
        v8::metadata::FormFieldGroupMove toPage;
        toPage.form = u"Форма";
        toPage.field = u"Наименование";
        toPage.group = u"Страница1";
        CHECK(v8::metadata::cf::moveExternalFormFieldToGroup(path, toPage, &writeResult,
                                                             &error));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* pageItem = findItem(form.items, u"Страница1");
        CHECK(pageItem != nullptr);
        if (pageItem != nullptr) {
            CHECK(childNames(*pageItem) == (std::vector<std::u16string>{u"Наименование"}));
        }
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormFieldToGroup(path, toPage, &writeResult,
                                                              &error));
        CHECK(error.find(u"уже в") != std::u16string::npos);
        v8::metadata::FormFieldGroupOut out;
        out.form = u"Форма";
        out.field = u"Наименование";
        out.group = u"Страница1";
        CHECK(v8::metadata::cf::moveExternalFormFieldOutOfGroup(path, out, &writeResult,
                                                                &error));
    }

    // ----- moveFormItem inside containers -----
    {
        v8::form::Form before;
        CHECK(readParsedForm(path, u"Форма", &before, &error));
        // Top level: bar, Основная, Группа1, Группа2, Страницы1, Доп, Наименование.
        const std::vector<std::u16string> names = topLevelNames(before);
        CHECK_EQ(names.size(), std::size_t{7});
        if (names.size() == 7) {
            CHECK_EQ(names[5], u"Доп");
            CHECK_EQ(names[6], u"Наименование");
        }
    }
    {
        v8::metadata::FormItemMove itemMove;
        itemMove.form = u"Форма";
        itemMove.name = u"Наименование";
        itemMove.offset = -1;
        CHECK(v8::metadata::cf::moveExternalFormItem(path, itemMove, &writeResult, &error));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const std::vector<std::u16string> names = topLevelNames(form);
        CHECK_EQ(names.size(), std::size_t{7});
        if (names.size() == 7) {
            CHECK_EQ(names[5], u"Наименование");
            CHECK_EQ(names[6], u"Доп");
        }
        // Inside a group: Надпись1 overtakes Код.
        itemMove.name = u"Надпись1";
        itemMove.offset = -1;
        CHECK(v8::metadata::cf::moveExternalFormItem(path, itemMove, &writeResult, &error));
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* groupItem = findItem(form.items, u"Группа1");
        CHECK(groupItem != nullptr);
        if (groupItem != nullptr) {
            CHECK(childNames(*groupItem) ==
                  (std::vector<std::u16string>{u"Надпись1", u"Код"}));
        }
    }
    {
        v8::metadata::FormWriteResult rejected;
        v8::metadata::FormItemMove itemMove;
        itemMove.form = u"Форма";
        itemMove.name = u"Основная";
        itemMove.offset = -1;
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormItem(path, itemMove, &rejected, &error));
        CHECK(error.find(u"краю порядка") != std::u16string::npos);
        itemMove.offset = 0;
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormItem(path, itemMove, &rejected, &error));
        CHECK(error.find(u"Смещение равно нулю") != std::u16string::npos);
        itemMove.offset = 1;
        itemMove.name = u"НетТакого";
        error.clear();
        CHECK(!v8::metadata::cf::moveExternalFormItem(path, itemMove, &rejected, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
    }

    // ----- removing containers with nested elements -----
    {
        v8::metadata::FormItemDelete removed;
        removed.form = u"Форма";
        removed.name = u"Группа1";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(findItem(form.items, u"Группа1") == nullptr);
        CHECK(findItem(form.items, u"Код") == nullptr);
        CHECK(findItem(form.items, u"Надпись1") == nullptr);
        removed.name = u"Страницы1";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(findItem(form.items, u"Страницы1") == nullptr);
        CHECK(findItem(form.items, u"Страница1") == nullptr);
        CHECK(findItem(form.items, u"Наименование") != nullptr);
        CHECK(findItem(form.items, u"Доп") != nullptr);
        removed.name = u"Группа2";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(findItem(form.items, u"Группа2") == nullptr);
    }

    removeExternalFormTestFile(path);
}

// ---------------------------------------------------------------------------
// Commands: action handler, synonym, rename without breaking buttons, removal
// guard against buttons, and handler stubs.
// ---------------------------------------------------------------------------
V8_TEST(external_form_commands_roundtrip) {
    const std::filesystem::path path =
        externalFormTestPath("v8_external_form_commands_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalFormInfo formInfo;
    checkCreateForm(path, v8::metadata::cf::ExternalKind::DataProcessor, u"КоманднаяОбработка",
                    &formInfo, &error);

    v8::metadata::FormButtonDraft button;
    button.form = u"Форма";
    button.name = u"Кнопка1";
    button.command = u"Команда1";
    button.title = u"Первая";
    button.action = u"Действие1";
    v8::metadata::FormWriteResult writeResult;
    CHECK(v8::metadata::cf::addExternalFormButton(path, button, &writeResult, &error));
    CHECK_EQ(writeResult.handlersCreated.size(), std::size_t{1});
    if (writeResult.handlersCreated.size() == 1) {
        CHECK_EQ(writeResult.handlersCreated[0], u"Действие1");
    }
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{1});
        if (form.commands.size() == 1) {
            CHECK_EQ(form.commands[0].id, 1);
            CHECK_EQ(form.commands[0].name, u"Команда1");
            CHECK_EQ(form.commands[0].synonym, u"Первая");
        }
        const v8::form::Item* parsed = findItem(form.items, u"Кнопка1");
        CHECK(parsed != nullptr);
        if (parsed != nullptr) {
            CHECK_EQ(parsed->commandId, 1);
            CHECK_EQ(parsed->commandName, u"Form.Command.Команда1");
            CHECK_EQ(parsed->title, u"Первая");
        }
    }

    // 1. Action change: field 8 of the command gets the new handler and the
    // module receives a fresh &НаКлиенте stub; everything else stays intact.
    {
        v8::metadata::cf::ExternalFormCommandUpdate update;
        update.form = u"Форма";
        update.name = u"Команда1";
        update.action = u"Действие2";
        CHECK(v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const v8::metadata::cf::TextNode* commands = root.child(5);
        CHECK(commands != nullptr);
        if (commands != nullptr && commands->children.size() == 3) {
            const v8::metadata::cf::TextNode& command = commands->children[2];
            CHECK_EQ(command.children[2].scalar(), u"Команда1");
            CHECK_EQ(command.children[3].children[2].children[1].scalar(), u"Первая");
            CHECK_EQ(command.children[7].children[0].toInteger(), std::int64_t{4});
            CHECK_EQ(command.children[7].children[1].toInteger(), std::int64_t{0});
            CHECK_EQ(command.children[8].scalar(), u"Действие2");
            CHECK_EQ(command.children[1].children[1].normalizedGuid(),
                     u"409b9a53-7f7e-4178-86c1-33176c7c7a7a");
        }
        std::u16string moduleError;
        const std::u16string module = readModule(path, u"Форма", &moduleError);
        CHECK(textContains(module, u"Процедура Действие1(Команда)"));
        CHECK(textContains(module, u"&НаКлиенте\r\nПроцедура Действие2(Команда)"));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        const v8::form::Item* parsed = findItem(form.items, u"Кнопка1");
        CHECK(parsed != nullptr);
        if (parsed != nullptr) {
            CHECK_EQ(parsed->commandId, 1);
            CHECK_EQ(parsed->commandName, u"Form.Command.Команда1");
        }
    }
    // Repeating the same action does not duplicate the stub; a new action that
    // already has a procedure only sets field 8.
    {
        v8::metadata::cf::ExternalFormCommandUpdate update;
        update.form = u"Форма";
        update.name = u"Команда1";
        update.action = u"Действие2";
        CHECK(v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        std::size_t count = 0;
        const std::u16string module = readModule(path, u"Форма", &error);
        textContains(module, u"Процедура Действие2(Команда)", &count);
        CHECK_EQ(count, std::size_t{1});
    }
    // 2. Synonym change only: field 3 localized record; button caption follows
    // the command synonym in the form model.
    {
        v8::metadata::cf::ExternalFormCommandUpdate update;
        update.form = u"Форма";
        update.name = u"Команда1";
        update.synonym = u"Вторая";
        CHECK(v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        if (const v8::metadata::cf::TextNode* commands = root.child(5)) {
            if (commands->children.size() >= 3) {
                const v8::metadata::cf::TextNode& command = commands->children[2];
                CHECK_EQ(command.children[3].children.size(), std::size_t{3});
                CHECK_EQ(command.children[3].children[0].toInteger(), std::int64_t{1});
                CHECK_EQ(command.children[3].children[1].toInteger(), std::int64_t{1});
                CHECK_EQ(command.children[3].children[2].children[0].scalar(), u"ru");
                CHECK_EQ(command.children[3].children[2].children[1].scalar(), u"Вторая");
                CHECK_EQ(command.children[8].scalar(), u"Действие2");
                CHECK_EQ(command.children[2].scalar(), u"Команда1");
            }
        }
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{1});
        if (form.commands.size() == 1) {
            CHECK_EQ(form.commands[0].synonym, u"Вторая");
        }
        const v8::form::Item* parsed = findItem(form.items, u"Кнопка1");
        CHECK(parsed != nullptr);
        if (parsed != nullptr) {
            CHECK_EQ(parsed->title, u"Вторая");
        }
    }
    // 3. Rename: field 2 changes, the numeric id and collection GUID stay, so
    // the button still resolves to the renamed command.
    {
        v8::metadata::cf::ExternalFormCommandUpdate update;
        update.form = u"Форма";
        update.name = u"Команда1";
        update.newName = u"КомандаНовая";
        CHECK(v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        if (const v8::metadata::cf::TextNode* commands = root.child(5)) {
            if (commands->children.size() >= 3) {
                const v8::metadata::cf::TextNode& command = commands->children[2];
                CHECK_EQ(command.children[2].scalar(), u"КомандаНовая");
                CHECK_EQ(command.children[1].children[0].toInteger(), std::int64_t{1});
                CHECK_EQ(command.children[1].children[1].normalizedGuid(),
                         u"409b9a53-7f7e-4178-86c1-33176c7c7a7a");
                CHECK_EQ(command.children[8].scalar(), u"Действие2");
                CHECK_EQ(command.children[3].children[2].children[1].scalar(), u"Вторая");
            }
        }
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{1});
        if (form.commands.size() == 1) {
            CHECK_EQ(form.commands[0].id, 1);
            CHECK_EQ(form.commands[0].name, u"КомандаНовая");
        }
        const v8::form::Item* parsed = findItem(form.items, u"Кнопка1");
        CHECK(parsed != nullptr);
        if (parsed != nullptr) {
            CHECK_EQ(parsed->commandId, 1);
            CHECK_EQ(parsed->commandName, u"Form.Command.КомандаНовая");
            CHECK_EQ(parsed->title, u"Вторая");
        }
    }
    // 4. createHandlers=false: the action string changes, the module does not.
    {
        v8::metadata::cf::ExternalFormCommandUpdate update;
        update.form = u"Форма";
        update.name = u"КомандаНовая";
        update.action = u"Действие3";
        update.createHandlers = false;
        CHECK(v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(module.find(u"Действие3") == std::u16string::npos);
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        if (const v8::metadata::cf::TextNode* commands = root.child(5)) {
            if (commands->children.size() >= 3) {
                CHECK_EQ(commands->children[2].children[8].scalar(), u"Действие3");
            }
        }
    }

    // Add a second button: its command continues the numbering (id 2) and the
    // default action is the command name.
    button.name = u"Кнопка2";
    button.command = u"Команда2";
    button.title = u"Вторая кнопка";
    button.action.clear();
    CHECK(v8::metadata::cf::addExternalFormButton(path, button, &writeResult, &error));
    CHECK_EQ(writeResult.handlersCreated.size(), std::size_t{1});
    if (writeResult.handlersCreated.size() == 1) {
        CHECK_EQ(writeResult.handlersCreated[0], u"Команда2");
    }
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{2});
        if (form.commands.size() == 2) {
            CHECK_EQ(form.commands[1].id, 2);
            CHECK_EQ(form.commands[1].name, u"Команда2");
            CHECK_EQ(form.commands[1].synonym, u"Вторая кнопка");
        }
        const v8::form::Item* second = findItem(form.items, u"Кнопка2");
        CHECK(second != nullptr);
        if (second != nullptr) {
            CHECK_EQ(second->commandId, 2);
            CHECK_EQ(second->commandName, u"Form.Command.Команда2");
            CHECK_EQ(second->title, u"Вторая кнопка");
        }
    }

    // An empty action clears the handler name (the CLI prints "(снят)"): field
    // 8 becomes an empty string, no stub is generated, and the button still
    // resolves its command by id.
    {
        v8::metadata::cf::ExternalFormCommandUpdate clear;
        clear.form = u"Форма";
        clear.name = u"КомандаНовая";
        clear.action = u"";
        CHECK(v8::metadata::cf::updateExternalFormCommand(path, clear, &error));
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        if (const v8::metadata::cf::TextNode* commands = root.child(5)) {
            if (commands->children.size() >= 3) {
                CHECK(commands->children[2].children[8].isString());
                CHECK(commands->children[2].children[8].scalar().empty());
            }
        }
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(module.find(u"Процедура (Команда)") == std::u16string::npos);
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{2});
        if (form.commands.size() == 2) {
            CHECK_EQ(form.commands[0].name, u"КомандаНовая");
        }
        const v8::form::Item* parsed = findItem(form.items, u"Кнопка1");
        CHECK(parsed != nullptr);
        if (parsed != nullptr) {
            CHECK_EQ(parsed->commandName, u"Form.Command.КомандаНовая");
            CHECK_EQ(parsed->title, u"Вторая");
        }
    }

    // ----- invalid command updates -----
    {
        v8::metadata::cf::ExternalFormCommandUpdate update;
        update.form = u"Форма";
        update.name = u"КомандаНовая";
        update.newName = u"Команда2";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        CHECK(error.find(u"уже есть в форме") != std::u16string::npos);
        update.newName = u"1Плохое";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        CHECK(error.find(u"Недопустимое имя команды") != std::u16string::npos);
        update.newName.reset();
        update.action = u"Плохое Имя";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        CHECK(error.find(u"Недопустимое имя обработчика") != std::u16string::npos);
        update.action.reset();
        update.synonym.reset();
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        CHECK(error.find(u"Не указано, что менять") != std::u16string::npos);
        update.name = u"НетТакой";
        update.synonym = u"Синоним";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);
        update.name = u"КомандаНовая";
        update.form = u"НетТакой";
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);
        update.form = u"Форма";
        update.name.clear();
        error.clear();
        CHECK(!v8::metadata::cf::updateExternalFormCommand(path, update, &error));
        CHECK(error.find(u"Не задано имя команды") != std::u16string::npos);
    }

    // ----- removal: a command referenced by a button is protected -----
    {
        error.clear();
        CHECK(!v8::metadata::cf::removeExternalFormCommand(path, u"Форма", u"КомандаНовая",
                                                          &error));
        CHECK(error.find(u"используется кнопкой") != std::u16string::npos);
        CHECK(error.find(u"Кнопка1") != std::u16string::npos);
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{2});

        // The button itself can be removed; then the command goes too.
        v8::metadata::FormItemDelete removedButton;
        removedButton.form = u"Форма";
        removedButton.name = u"Кнопка1";
        v8::metadata::FormWriteResult removedResult;
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removedButton, &removedResult,
                                                      &error));
        CHECK(v8::metadata::cf::removeExternalFormCommand(path, u"Форма", u"КомандаНовая",
                                                          &error));
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        if (const v8::metadata::cf::TextNode* commands = root.child(5)) {
            CHECK_EQ(commands->children.size(), std::size_t{3});
            CHECK_EQ(commands->children[1].toInteger(), std::int64_t{1});
            CHECK_EQ(commands->children[2].children[2].scalar(), u"Команда2");
        }
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{1});
        CHECK(findItem(form.items, u"Кнопка1") == nullptr);
        CHECK(findItem(form.items, u"Кнопка2") != nullptr);

        // The second command is referenced by «Кнопка2».
        error.clear();
        CHECK(!v8::metadata::cf::removeExternalFormCommand(path, u"Форма", u"Команда2",
                                                          &error));
        CHECK(error.find(u"используется кнопкой") != std::u16string::npos);
        CHECK(error.find(u"Кнопка2") != std::u16string::npos);
        removedButton.name = u"Кнопка2";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removedButton, &removedResult,
                                                      &error));
        CHECK(v8::metadata::cf::removeExternalFormCommand(path, u"Форма", u"Команда2",
                                                          &error));
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        if (const v8::metadata::cf::TextNode* commands = root.child(5)) {
            CHECK_EQ(commands->children.size(), std::size_t{2});
            CHECK_EQ(commands->children[0].toInteger(), std::int64_t{0});
            CHECK_EQ(commands->children[1].toInteger(), std::int64_t{0});
        }
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(form.commands.empty());
        // Buttons were the last ones: the header returned to 52 fields.
        v8::metadata::cf::TextNode headerRoot;
        CHECK(readFormRoot(path, u"Форма", &headerRoot, &error));
        if (const v8::metadata::cf::TextNode* header = headerRoot.child(1)) {
            CHECK_EQ(header->children.size(), std::size_t{52});
            CHECK_EQ(header->children[18].toInteger(), std::int64_t{1});
        }

        error.clear();
        CHECK(!v8::metadata::cf::removeExternalFormCommand(path, u"Форма", u"Команда2",
                                                          &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);
        error.clear();
        CHECK(!v8::metadata::cf::removeExternalFormCommand(path, u"НетТакой", u"Команда2",
                                                          &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);
        error.clear();
        CHECK(!v8::metadata::cf::removeExternalFormCommand(path, u"", u"Команда2", &error));
        CHECK(error.find(u"Не задано имя формы") != std::u16string::npos);
    }

    removeExternalFormTestFile(path);
}

V8_TEST(external_form_command_add_roundtrip) {
    const std::filesystem::path path =
        externalFormTestPath("v8_external_form_command_add_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalFormInfo formInfo;
    checkCreateForm(path, v8::metadata::cf::ExternalKind::DataProcessor,
                    u"КомандыБезКнопок", &formInfo, &error);

    // An empty synonym and action take the command name, as for a button: the
    // next id is 1 and the module receives the usual &НаКлиенте stub.
    v8::metadata::cf::ExternalFormCommandDraft draft;
    draft.form = u"Форма";
    draft.name = u" Выполнить ";
    CHECK(v8::metadata::cf::addExternalFormCommand(path, draft, &error));
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{1});
        if (form.commands.size() == 1) {
            CHECK_EQ(form.commands[0].id, std::int64_t{1});
            CHECK_EQ(form.commands[0].name, u"Выполнить");
            CHECK_EQ(form.commands[0].synonym, u"Выполнить");
            CHECK_EQ(form.commands[0].action, u"Выполнить");
        }
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const v8::metadata::cf::TextNode* commands = root.child(5);
        CHECK(commands != nullptr);
        if (commands != nullptr) {
            CHECK_EQ(commands->children.size(), std::size_t{3});
            CHECK_EQ(commands->children[1].toInteger(), std::int64_t{1});
            if (commands->children.size() >= 3) {
                const v8::metadata::cf::TextNode& command = commands->children[2];
                CHECK_EQ(command.children[2].scalar(), u"Выполнить");
                CHECK_EQ(command.children[3].children[2].children[1].scalar(), u"Выполнить");
                CHECK_EQ(command.children[7].children[0].toInteger(), std::int64_t{4});
                CHECK_EQ(command.children[7].children[1].toInteger(), std::int64_t{0});
                CHECK_EQ(command.children[8].scalar(), u"Выполнить");
            }
        }
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(textContains(module, u"&НаКлиенте\r\nПроцедура Выполнить(Команда)"));
    }

    // Custom synonym and action: the next id is 2 and createHandlers=false
    // leaves the form module untouched.
    draft = v8::metadata::cf::ExternalFormCommandDraft{};
    draft.form = u"Форма";
    draft.name = u"Другая";
    draft.synonym = u"Другая команда";
    draft.action = u"СвойОбработчик";
    draft.createHandlers = false;
    CHECK(v8::metadata::cf::addExternalFormCommand(path, draft, &error));
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{2});
        if (form.commands.size() == 2) {
            CHECK_EQ(form.commands[1].id, std::int64_t{2});
            CHECK_EQ(form.commands[1].name, u"Другая");
            CHECK_EQ(form.commands[1].synonym, u"Другая команда");
            CHECK_EQ(form.commands[1].action, u"СвойОбработчик");
        }
        const std::u16string module = readModule(path, u"Форма", &error);
        CHECK(!textContains(module, u"СвойОбработчик"));
    }

    // Duplicate names are compared case-insensitively; an invalid name or
    // action is rejected before anything is saved.
    draft.name = u"выполнить";
    draft.action.clear();
    draft.createHandlers = true;
    error.clear();
    CHECK(!v8::metadata::cf::addExternalFormCommand(path, draft, &error));
    CHECK(error.find(u"уже есть в форме") != std::u16string::npos);
    draft.name = u"1Плохая";
    error.clear();
    CHECK(!v8::metadata::cf::addExternalFormCommand(path, draft, &error));
    CHECK(error.find(u"Недопустимое имя команды") != std::u16string::npos);
    draft.name = u"Третья";
    draft.action = u"Плохое Имя";
    error.clear();
    CHECK(!v8::metadata::cf::addExternalFormCommand(path, draft, &error));
    CHECK(error.find(u"Недопустимое имя обработчика") != std::u16string::npos);
    draft = v8::metadata::cf::ExternalFormCommandDraft{};
    draft.name = u"БезФормы";
    error.clear();
    CHECK(!v8::metadata::cf::addExternalFormCommand(path, draft, &error));
    CHECK(error.find(u"Не задано имя формы") != std::u16string::npos);
    draft.form = u"Форма";
    draft.name.clear();
    error.clear();
    CHECK(!v8::metadata::cf::addExternalFormCommand(path, draft, &error));
    CHECK(error.find(u"Не задано имя команды") != std::u16string::npos);
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{2});
    }

    // A command created without a button can be removed directly.  The next
    // command continues after the highest remaining id (id 3, not 2).
    CHECK(v8::metadata::cf::removeExternalFormCommand(path, u"Форма", u"Выполнить", &error));
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{1});
        if (form.commands.size() == 1) {
            CHECK_EQ(form.commands[0].id, std::int64_t{2});
            CHECK_EQ(form.commands[0].name, u"Другая");
        }
    }
    draft = v8::metadata::cf::ExternalFormCommandDraft{};
    draft.form = u"Форма";
    draft.name = u"Третья";
    draft.createHandlers = false;
    CHECK(v8::metadata::cf::addExternalFormCommand(path, draft, &error));
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.commands.size(), std::size_t{2});
        if (form.commands.size() == 2) {
            CHECK_EQ(form.commands[1].id, std::int64_t{3});
            CHECK_EQ(form.commands[1].name, u"Третья");
            CHECK_EQ(form.commands[1].action, u"Третья");
        }
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const v8::metadata::cf::TextNode* commands = root.child(5);
        CHECK(commands != nullptr);
        if (commands != nullptr) {
            CHECK_EQ(commands->children.size(), std::size_t{4});
            CHECK_EQ(commands->children[1].toInteger(), std::int64_t{2});
        }
    }
    removeExternalFormTestFile(path);
}

V8_TEST(external_form_default_roundtrip) {
    const std::filesystem::path path =
        externalFormTestPath("v8_external_form_default_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ОсновнаяФорма", u"", u"",
        nullptr, &error));

    v8::metadata::cf::ExternalObjectInfo info;
    CHECK(v8::metadata::cf::readExternalObject(path, &info, &error));
    CHECK(info.defaultFormUuid.empty());

    v8::metadata::cf::ExternalFormDraft firstDraft;
    firstDraft.name = u"Первая";
    firstDraft.synonym = u"Первая форма";
    v8::metadata::cf::ExternalFormInfo first;
    CHECK(v8::metadata::cf::addExternalForm(path, firstDraft, &first, &error));
    CHECK(!first.uuid.empty());
    CHECK(v8::metadata::cf::readExternalObject(path, &info, &error));
    CHECK_EQ(info.defaultFormUuid, first.uuid);

    v8::metadata::cf::ExternalFormDraft secondDraft;
    secondDraft.name = u"Вторая";
    secondDraft.synonym = u"Вторая форма";
    secondDraft.comment = u"Не основная по умолчанию";
    v8::metadata::cf::ExternalFormInfo second;
    CHECK(v8::metadata::cf::addExternalForm(path, secondDraft, &second, &error));
    CHECK(v8::metadata::cf::readExternalObject(path, &info, &error));
    CHECK_EQ(info.defaultFormUuid, first.uuid);

    std::vector<v8::metadata::cf::ExternalFormInfo> forms;
    CHECK(v8::metadata::cf::readExternalForms(path, &forms, &error));
    CHECK_EQ(forms.size(), std::size_t{2});
    if (forms.size() == 2) {
        CHECK_EQ(forms[0].uuid, first.uuid);
        CHECK_EQ(forms[0].name, u"Первая");
        CHECK_EQ(forms[0].synonym, u"Первая форма");
        CHECK_EQ(forms[1].uuid, second.uuid);
        CHECK_EQ(forms[1].name, u"Вторая");
        CHECK_EQ(forms[1].comment, u"Не основная по умолчанию");
    }

    CHECK(v8::metadata::cf::setExternalFormDefault(path, u"Вторая", &error));
    CHECK(v8::metadata::cf::readExternalObject(path, &info, &error));
    CHECK_EQ(info.defaultFormUuid, second.uuid);

    // A rename keeps the UUID the object points to, and an unknown form must
    // not disturb the current default.
    v8::metadata::cf::ExternalFormUpdate rename;
    rename.name = u"Вторая";
    rename.newName = u"ВтораяПереименованная";
    CHECK(v8::metadata::cf::updateExternalForm(path, rename, nullptr, &error));
    CHECK(v8::metadata::cf::readExternalObject(path, &info, &error));
    CHECK_EQ(info.defaultFormUuid, second.uuid);
    error.clear();
    CHECK(!v8::metadata::cf::setExternalFormDefault(path, u"НетТакой", &error));
    CHECK(error.find(u"не найдена") != std::u16string::npos);
    CHECK(v8::metadata::cf::readExternalObject(path, &info, &error));
    CHECK_EQ(info.defaultFormUuid, second.uuid);
    error.clear();
    CHECK(!v8::metadata::cf::setExternalFormDefault(path, u"", &error));
    CHECK(error.find(u"не найдена") != std::u16string::npos);

    // Removing the default form clears the pointer but leaves the other form
    // in place; the writer does not choose a replacement automatically.
    CHECK(v8::metadata::cf::removeExternalForm(path, u"ВтораяПереименованная", &error));
    CHECK(v8::metadata::cf::readExternalObject(path, &info, &error));
    CHECK(info.defaultFormUuid.empty());
    CHECK(v8::metadata::cf::readExternalForms(path, &forms, &error));
    CHECK_EQ(forms.size(), std::size_t{1});
    if (forms.size() == 1) {
        CHECK_EQ(forms[0].uuid, first.uuid);
        CHECK_EQ(forms[0].name, u"Первая");
    }

    CHECK(v8::metadata::cf::setExternalFormDefault(path, u"Первая", &error));
    CHECK(v8::metadata::cf::removeExternalForm(path, u"Первая", &error));
    CHECK(v8::metadata::cf::readExternalObject(path, &info, &error));
    CHECK(info.defaultFormUuid.empty());
    CHECK(v8::metadata::cf::readExternalForms(path, &forms, &error));
    CHECK(forms.empty());

    removeExternalFormTestFile(path);
}

// ---------------------------------------------------------------------------
// The same editing API on an external report (.erf) and its form; the report
// collections and form ownership must not change the payload rules.
// ---------------------------------------------------------------------------
V8_TEST(external_report_form_edit_roundtrip) {
    const std::filesystem::path path = externalFormTestPath("v8_external_report_form_test.erf");
    std::u16string error;
    v8::metadata::cf::ExternalFormInfo formInfo;
    checkCreateForm(path, v8::metadata::cf::ExternalKind::Report, u"ВнешнийОтчет", &formInfo,
                    &error);
    {
        const auto reader = v8::metadata::cf::Reader::open(path, &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            CHECK(reader->configuration().kind ==
                  v8::metadata::cf::ConfigurationKind::ExternalReport);
        }
    }
    v8::metadata::FormWriteResult writeResult;

    // Attribute + field; an input field bound to a form attribute works on a
    // report form exactly as on a data processor form.
    v8::metadata::cf::ExternalFormAttributeDraft attribute;
    attribute.form = u"Форма";
    attribute.name = u"РеквизитОтчета";
    attribute.synonym = u"Реквизит отчёта";
    attribute.kind = v8::metadata::cf::ExternalValueKind::String;
    attribute.length = 30;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, attribute, nullptr, &error));
    v8::metadata::cf::ExternalFormFieldDraft field;
    field.form = u"Форма";
    field.attribute = u"РеквизитОтчета";
    field.name = u"ПолеОтчета";
    field.title = u"Поле отчёта";
    CHECK(v8::metadata::cf::addExternalFormField(path, field, nullptr, &error));

    v8::metadata::FormGroupDraft group;
    group.form = u"Форма";
    group.name = u"ГруппаОтчета";
    group.title = u"Группа отчёта";
    CHECK(v8::metadata::cf::addExternalFormGroup(path, group, &writeResult, &error));
    v8::metadata::FormPagesDraft pages;
    pages.form = u"Форма";
    pages.name = u"СтраницыОтчета";
    pages.title = u"Страницы отчёта";
    CHECK(v8::metadata::cf::addExternalFormPages(path, pages, &writeResult, &error));
    v8::metadata::FormPageDraft page;
    page.form = u"Форма";
    page.pages = u"СтраницыОтчета";
    page.name = u"СтраницаОтчета";
    page.title = u"Страница отчёта";
    CHECK(v8::metadata::cf::addExternalFormPage(path, page, &writeResult, &error));
    v8::metadata::FormDecorationDraft decoration;
    decoration.form = u"Форма";
    decoration.name = u"НадписьОтчета";
    decoration.title = u"Надпись отчёта";
    decoration.group = u"СтраницаОтчета";
    CHECK(v8::metadata::cf::addExternalFormDecoration(path, decoration, &writeResult, &error));
    v8::metadata::FormButtonDraft button;
    button.form = u"Форма";
    button.name = u"КнопкаОтчета";
    button.title = u"Запустить";
    button.action = u"ЗапуститьОтчет";
    button.group = u"СтраницаОтчета";
    CHECK(v8::metadata::cf::addExternalFormButton(path, button, &writeResult, &error));
    CHECK_EQ(writeResult.handlersCreated.size(), std::size_t{1});
    if (writeResult.handlersCreated.size() == 1) {
        CHECK_EQ(writeResult.handlersCreated[0], u"ЗапуститьОтчет");
    }

    // Move a field into the report group; rename the group; edit the page.
    v8::metadata::FormFieldGroupMove move;
    move.form = u"Форма";
    move.field = u"ПолеОтчета";
    move.group = u"ГруппаОтчета";
    CHECK(v8::metadata::cf::moveExternalFormFieldToGroup(path, move, &writeResult, &error));
    v8::metadata::FormGroupUpdate groupUpdate;
    groupUpdate.form = u"Форма";
    groupUpdate.name = u"ГруппаОтчета";
    groupUpdate.newName = u"ГруппаНовая";
    groupUpdate.title = u"Новая группа отчёта";
    CHECK(v8::metadata::cf::updateExternalFormGroup(path, groupUpdate, &writeResult, &error));
    v8::metadata::FormItemUpdate pageUpdate;
    pageUpdate.form = u"Форма";
    pageUpdate.name = u"СтраницаОтчета";
    pageUpdate.updateTitle = true;
    pageUpdate.title = u"Новая страница";
    pageUpdate.updateShowTitle = true;
    pageUpdate.showTitle = false;
    CHECK(v8::metadata::cf::updateExternalFormItem(path, pageUpdate, &writeResult, &error));

    // Command synonym/action on a report and the form header/module.
    v8::metadata::cf::ExternalFormCommandUpdate commandUpdate;
    commandUpdate.form = u"Форма";
    commandUpdate.name = u"КнопкаОтчетаКоманда";
    commandUpdate.synonym = u"Выполнить";
    commandUpdate.action = u"ВыполнитьОтчет";
    CHECK(v8::metadata::cf::updateExternalFormCommand(path, commandUpdate, &error));
    const std::u16string module = readModule(path, u"Форма", &error);
    CHECK(textContains(module, u"Процедура ЗапуститьОтчет(Команда)"));
    CHECK(textContains(module, u"Процедура ВыполнитьОтчет(Команда)"));
    v8::metadata::FormHeaderUpdate header;
    header.form = u"Форма";
    header.updateTitle = true;
    header.title = u"Заголовок отчёта";
    header.updateAutoTitle = true;
    header.autoTitle = false;
    CHECK(v8::metadata::cf::updateExternalFormHeader(path, header, &writeResult, &error));
    CHECK(v8::metadata::cf::writeExternalFormModule(path, u"Форма",
                                                   u"&НаКлиенте\nПроцедура Своя()\n"
                                                   u"\tСообщить(1);\nКонецПроцедуры\n",
                                                   &error));
    {
        v8::metadata::FormModuleInfo info;
        CHECK(v8::metadata::cf::readExternalFormModule(path, u"Форма", &info, &error));
        CHECK(info.present);
        CHECK(info.text.find(u"Процедура Своя()") != std::u16string::npos);
        CHECK(info.text.find(u"\r\n") != std::u16string::npos);
    }
    {
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK_EQ(form.title, u"Заголовок отчёта");
        CHECK(!form.autoTitle);
        const v8::form::Item* groupItem = findItem(form.items, u"ГруппаНовая");
        CHECK(groupItem != nullptr);
        if (groupItem != nullptr) {
            CHECK_EQ(groupItem->title, u"Новая группа отчёта");
            CHECK(childNames(*groupItem) == (std::vector<std::u16string>{u"ПолеОтчета"}));
        }
        const v8::form::Item* pageItem = findItem(form.items, u"СтраницаОтчета");
        CHECK(pageItem != nullptr);
        if (pageItem != nullptr) {
            CHECK(!pageItem->showTitle);
            CHECK_EQ(pageItem->title, u"Новая страница");
            CHECK(childNames(*pageItem) ==
                  (std::vector<std::u16string>{u"НадписьОтчета", u"КнопкаОтчета"}));
        }
        CHECK_EQ(form.commands.size(), std::size_t{1});
        if (form.commands.size() == 1) {
            CHECK_EQ(form.commands[0].name, u"КнопкаОтчетаКоманда");
            CHECK_EQ(form.commands[0].synonym, u"Выполнить");
        }
        const v8::form::Item* parsedButton = findItem(form.items, u"КнопкаОтчета");
        CHECK(parsedButton != nullptr);
        if (parsedButton != nullptr) {
            CHECK_EQ(parsedButton->commandId, 1);
            CHECK_EQ(parsedButton->commandName, u"Form.Command.КнопкаОтчетаКоманда");
            CHECK_EQ(parsedButton->title, u"Выполнить");
        }
    }
    {
        const auto reader = v8::metadata::cf::Reader::open(path, &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            CHECK(reader->configuration().kind ==
                  v8::metadata::cf::ConfigurationKind::ExternalReport);
            v8::metadata::cf::Object* object = onlyObject(reader->configuration());
            CHECK(object != nullptr);
            if (object != nullptr) {
                CHECK(reader->loadSections(*object));
                const v8::metadata::cf::Section* forms =
                    object->section(v8::metadata::cf::SectionKind::Forms);
                CHECK(forms != nullptr);
                if (forms != nullptr) {
                    CHECK_EQ(forms->entries.size(), std::size_t{1});
                    if (!forms->entries.empty()) {
                        CHECK_EQ(forms->entries[0].guid, formInfo.uuid);
                    }
                }
            }
        }
    }
    // Removal on a report: protected command, then button and command.
    {
        error.clear();
        CHECK(!v8::metadata::cf::removeExternalFormCommand(path, u"Форма",
                                                          u"КнопкаОтчетаКоманда", &error));
        CHECK(error.find(u"используется кнопкой") != std::u16string::npos);
        v8::metadata::FormItemDelete removed;
        removed.form = u"Форма";
        removed.name = u"КнопкаОтчета";
        CHECK(v8::metadata::cf::removeExternalFormItem(path, removed, &writeResult, &error));
        CHECK(v8::metadata::cf::removeExternalFormCommand(path, u"Форма",
                                                          u"КнопкаОтчетаКоманда", &error));
        v8::form::Form form;
        CHECK(readParsedForm(path, u"Форма", &form, &error));
        CHECK(form.commands.empty());
        CHECK(findItem(form.items, u"КнопкаОтчета") == nullptr);
        CHECK(findItem(form.items, u"НадписьОтчета") != nullptr);
    }

    removeExternalFormTestFile(path);
}

V8_TEST(external_remove_referenced_attributes_requires_clear) {
    const std::filesystem::path path =
        externalFormTestPath("v8_external_remove_referenced_attributes.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"УдалениеСсылок", u"", u"", nullptr,
        &error));

    const auto addObjectAttribute = [&](const std::u16string& name) {
        v8::metadata::cf::ExternalAttributeDraft draft;
        draft.name = name;
        draft.kind = v8::metadata::cf::ExternalValueKind::String;
        draft.length = 40;
        v8::metadata::cf::ExternalAttributeInfo info;
        CHECK(v8::metadata::cf::addExternalAttribute(path, draft, &info, &error));
        return info;
    };
    const v8::metadata::cf::ExternalAttributeInfo nameInfo = addObjectAttribute(u"Наименование");
    const v8::metadata::cf::ExternalAttributeInfo noteInfo = addObjectAttribute(u"Примечание");

    v8::metadata::cf::ExternalTabularSectionDraft tabularDraft;
    tabularDraft.name = u"Строки";
    v8::metadata::cf::ExternalTabularSectionInfo tabularInfo;
    CHECK(v8::metadata::cf::addExternalTabularSection(path, tabularDraft, &tabularInfo, &error));
    const auto addColumn = [&](const std::u16string& name) {
        v8::metadata::cf::ExternalTabularAttributeDraft draft;
        draft.tabular = u"Строки";
        draft.name = name;
        draft.kind = v8::metadata::cf::ExternalValueKind::Number;
        draft.digits = 10;
        draft.fraction = 2;
        v8::metadata::cf::ExternalAttributeInfo info;
        CHECK(v8::metadata::cf::addExternalTabularAttribute(path, draft, &info, &error));
        return info;
    };
    const v8::metadata::cf::ExternalAttributeInfo quantityInfo = addColumn(u"Количество");
    const v8::metadata::cf::ExternalAttributeInfo commentInfo = addColumn(u"Комментарий");

    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    v8::metadata::cf::ExternalFormInfo formInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));
    v8::metadata::cf::ExternalFormAttributeDraft formAttribute;
    formAttribute.form = u"Форма";
    formAttribute.name = u"Заголовок";
    formAttribute.kind = v8::metadata::cf::ExternalValueKind::String;
    formAttribute.length = 30;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, formAttribute, nullptr, &error));

    const auto addField = [&](const std::u16string& attribute,
                              v8::metadata::cf::ExternalFormFieldSource source,
                              const std::u16string& tabular, const std::u16string& fieldName) {
        v8::metadata::cf::ExternalFormFieldDraft draft;
        draft.form = u"Форма";
        draft.attribute = attribute;
        draft.source = source;
        draft.tabular = tabular;
        draft.name = fieldName;
        CHECK(v8::metadata::cf::addExternalFormField(path, draft, nullptr, &error));
    };
    addField(u"Наименование", v8::metadata::cf::ExternalFormFieldSource::ObjectAttribute, u"",
             u"ПолеНаименование");
    addField(u"Примечание", v8::metadata::cf::ExternalFormFieldSource::ObjectAttribute, u"",
             u"ПолеПримечание");
    addField(u"Количество", v8::metadata::cf::ExternalFormFieldSource::TabularColumn, u"Строки",
             u"ПолеКоличество");
    addField(u"Заголовок", v8::metadata::cf::ExternalFormFieldSource::FormAttribute, u"",
             u"ПолеЗаголовок");
    addField(u"Заголовок", v8::metadata::cf::ExternalFormFieldSource::FormAttribute, u"",
             u"ПолеЗаголовок2");
    v8::metadata::cf::ExternalFormTableDraft tableDraft;
    tableDraft.form = u"Форма";
    tableDraft.tabularSection = u"Строки";
    tableDraft.name = u"ТаблицаСтроки";
    CHECK(v8::metadata::cf::addExternalFormTable(path, tableDraft, nullptr, &error));

    std::vector<v8::metadata::cf::ExternalFormAttributeInfo> formAttributes;
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &formAttributes, &error));
    CHECK_EQ(formAttributes.size(), std::size_t{2});
    if (formAttributes.size() == 2) {
        CHECK_EQ(formAttributes[0].name, u"Объект");
        CHECK(formAttributes[0].isMain);
        CHECK_EQ(formAttributes[1].name, u"Заголовок");
        CHECK(!formAttributes[1].isMain);
    }
    {
        v8::form::Form parsedForMain;
        CHECK(readParsedForm(path, u"Форма", &parsedForMain, &error));
        CHECK_EQ(parsedForMain.attributes.size(), std::size_t{2});
        CHECK_EQ(parsedForMain.attributes[0].name, u"Объект");
        CHECK(parsedForMain.attributes[0].isMain);
        CHECK_EQ(parsedForMain.attributes[1].name, u"Заголовок");
        CHECK(!parsedForMain.attributes[1].isMain);
    }

    std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
    v8::metadata::cf::ExternalRemoveOptions options;
    options.references = &references;

    // An object attribute used by a field and by copyinfo is not removed by
    // default: the caller gets the field names and the service bookkeeping.
    error.clear();
    CHECK(!v8::metadata::cf::removeExternalAttribute(path, u"Наименование", options, &error));
    CHECK(hasReference(references, u"Форма", u"ПолеНаименование"));
    CHECK(hasReference(references, u"", u"copyinfo"));
    CHECK(error.find(u"ПолеНаименование") != std::u16string::npos);
    CHECK(error.find(u"copyinfo") != std::u16string::npos);
    v8::metadata::cf::ExternalObjectInfo objectAfterRefusal;
    CHECK(v8::metadata::cf::readExternalObject(path, &objectAfterRefusal, &error));
    CHECK_EQ(objectAfterRefusal.attributes.size(), std::size_t{2});

    references.clear();
    options.clearReferences = true;
    error.clear();
    CHECK(v8::metadata::cf::removeExternalAttribute(path, u"Наименование", options, &error));
    CHECK(hasReference(references, u"Форма", u"ПолеНаименование"));
    CHECK(hasReference(references, u"", u"copyinfo"));

    v8::form::Form form;
    CHECK(readParsedForm(path, u"Форма", &form, &error));
    const v8::form::Item* nameField = findItem(form.items, u"ПолеНаименование");
    CHECK(nameField != nullptr);
    if (nameField != nullptr) {
        CHECK(nameField->dataPath.empty());
    }
    const v8::form::Item* noteField = findItem(form.items, u"ПолеПримечание");
    CHECK(noteField != nullptr);
    if (noteField != nullptr) {
        CHECK_EQ(noteField->dataPath, u"Объект." + noteInfo.uuid);
    }
    const v8::form::Item* columnField = findItem(form.items, u"ПолеКоличество");
    CHECK(columnField != nullptr);
    if (columnField != nullptr) {
        CHECK_EQ(columnField->dataPath,
                 u"Объект." + tabularInfo.uuid + u"." + quantityInfo.uuid);
    }
    const v8::form::Item* tableItem = findItem(form.items, u"ТаблицаСтроки");
    CHECK(tableItem != nullptr);
    if (tableItem != nullptr) {
        CHECK_EQ(tableItem->dataPath, u"Объект." + tabularInfo.uuid);
    }
    {
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        CHECK(!textContains(v8::metadata::cf::serializeText1C(root), nameInfo.uuid));
    }
    {
        std::u16string copyInfo;
        CHECK(readCopyInfoText(path, &copyInfo, &error));
        CHECK(copyInfo.find(nameInfo.uuid) == std::u16string::npos);
        CHECK(copyInfo.find(noteInfo.uuid) != std::u16string::npos);
    }
    v8::metadata::cf::ExternalObjectInfo objectAfterClear;
    CHECK(v8::metadata::cf::readExternalObject(path, &objectAfterClear, &error));
    CHECK_EQ(objectAfterClear.attributes.size(), std::size_t{1});
    if (objectAfterClear.attributes.size() == 1) {
        CHECK_EQ(objectAfterClear.attributes[0].name, u"Примечание");
    }
    CHECK_EQ(objectAfterClear.tabularSections.size(), std::size_t{1});

    // A form attribute with two field references behaves the same.
    references.clear();
    options.clearReferences = false;
    error.clear();
    CHECK(!v8::metadata::cf::removeExternalFormAttribute(path, u"Форма", u"Заголовок", options,
                                                         &error));
    CHECK(hasReference(references, u"Форма", u"ПолеЗаголовок"));
    CHECK(hasReference(references, u"Форма", u"ПолеЗаголовок2"));
    CHECK(error.find(u"ПолеЗаголовок") != std::u16string::npos);
    CHECK(!error.empty());

    references.clear();
    options.clearReferences = true;
    error.clear();
    CHECK(v8::metadata::cf::removeExternalFormAttribute(path, u"Форма", u"Заголовок", options,
                                                       &error));
    CHECK(hasReference(references, u"Форма", u"ПолеЗаголовок"));
    CHECK(readParsedForm(path, u"Форма", &form, &error));
    const v8::form::Item* firstTitleField = findItem(form.items, u"ПолеЗаголовок");
    const v8::form::Item* secondTitleField = findItem(form.items, u"ПолеЗаголовок2");
    CHECK(firstTitleField != nullptr && firstTitleField->dataPath.empty());
    CHECK(secondTitleField != nullptr && secondTitleField->dataPath.empty());
    formAttributes.clear();
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &formAttributes, &error));
    CHECK_EQ(formAttributes.size(), std::size_t{1});
    if (formAttributes.size() == 1) {
        CHECK_EQ(formAttributes[0].name, u"Объект");
        CHECK(formAttributes[0].isMain);
    }

    // The automatic main attribute is never removable, even with force.
    references.clear();
    options.clearReferences = false;
    error.clear();
    CHECK(!v8::metadata::cf::removeExternalFormAttribute(path, u"Форма", u"Объект", options,
                                                         &error));
    CHECK(error.find(u"Главный реквизит") != std::u16string::npos);
    CHECK(references.empty());
    options.clearReferences = true;
    error.clear();
    CHECK(!v8::metadata::cf::removeExternalFormAttribute(path, u"Форма", u"Объект", options,
                                                         &error));
    CHECK(error.find(u"Главный реквизит") != std::u16string::npos);
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &formAttributes, &error));
    CHECK_EQ(formAttributes.size(), std::size_t{1});
    (void)commentInfo;
    (void)formInfo;

    removeExternalFormTestFile(path);
}

V8_TEST(external_remove_tabular_references_requires_clear) {
    const std::filesystem::path path =
        externalFormTestPath("v8_external_remove_tabular_references.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"УдалениеТЧ", u"", u"", nullptr,
        &error));

    v8::metadata::cf::ExternalTabularSectionDraft tabularDraft;
    tabularDraft.name = u"Строки";
    v8::metadata::cf::ExternalTabularSectionInfo tabularInfo;
    CHECK(v8::metadata::cf::addExternalTabularSection(path, tabularDraft, &tabularInfo, &error));
    const auto addColumn = [&](const std::u16string& name,
                               v8::metadata::cf::ExternalValueKind kind) {
        v8::metadata::cf::ExternalTabularAttributeDraft draft;
        draft.tabular = u"Строки";
        draft.name = name;
        draft.kind = kind;
        draft.length = 30;
        draft.digits = 10;
        draft.fraction = 2;
        v8::metadata::cf::ExternalAttributeInfo info;
        CHECK(v8::metadata::cf::addExternalTabularAttribute(path, draft, &info, &error));
        return info;
    };
    const v8::metadata::cf::ExternalAttributeInfo quantityInfo =
        addColumn(u"Количество", v8::metadata::cf::ExternalValueKind::Number);
    const v8::metadata::cf::ExternalAttributeInfo commentInfo =
        addColumn(u"Комментарий", v8::metadata::cf::ExternalValueKind::String);

    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, nullptr, &error));
    v8::metadata::cf::ExternalFormTableDraft tableDraft;
    tableDraft.form = u"Форма";
    tableDraft.tabularSection = u"Строки";
    tableDraft.name = u"ТаблицаСтроки";
    CHECK(v8::metadata::cf::addExternalFormTable(path, tableDraft, nullptr, &error));

    std::vector<v8::metadata::cf::ExternalReferenceInfo> references;
    v8::metadata::cf::ExternalRemoveOptions options;
    options.references = &references;

    error.clear();
    CHECK(!v8::metadata::cf::removeExternalTabularAttribute(path, u"Строки", u"Количество",
                                                            options, &error));
    CHECK(hasReference(references, u"Форма", u"ТаблицаСтроки/ТаблицаСтрокиКоличество"));
    CHECK(hasReference(references, u"", u"copyinfo"));
    CHECK(error.find(u"ТаблицаСтрокиКоличество") != std::u16string::npos);

    references.clear();
    options.clearReferences = true;
    error.clear();
    CHECK(v8::metadata::cf::removeExternalTabularAttribute(path, u"Строки", u"Количество",
                                                            options, &error));
    CHECK(hasReference(references, u"Форма", u"ТаблицаСтроки/ТаблицаСтрокиКоличество"));
    v8::form::Form form;
    CHECK(readParsedForm(path, u"Форма", &form, &error));
    const v8::form::Item* quantityField = findItem(form.items, u"ТаблицаСтрокиКоличество");
    CHECK(quantityField != nullptr);
    if (quantityField != nullptr) {
        CHECK(quantityField->dataPath.empty());
    }
    const v8::form::Item* commentField = findItem(form.items, u"ТаблицаСтрокиКомментарий");
    CHECK(commentField != nullptr);
    if (commentField != nullptr) {
        CHECK_EQ(commentField->dataPath,
                 u"Объект." + tabularInfo.uuid + u"." + commentInfo.uuid);
    }
    const v8::form::Item* tableItem = findItem(form.items, u"ТаблицаСтроки");
    CHECK(tableItem != nullptr);
    if (tableItem != nullptr) {
        CHECK_EQ(tableItem->dataPath, u"Объект." + tabularInfo.uuid);
    }
    {
        std::u16string copyInfo;
        CHECK(readCopyInfoText(path, &copyInfo, &error));
        CHECK(copyInfo.find(quantityInfo.uuid) == std::u16string::npos);
        CHECK(copyInfo.find(tabularInfo.uuid) != std::u16string::npos);
        CHECK(copyInfo.find(commentInfo.uuid) != std::u16string::npos);
    }
    v8::metadata::cf::ExternalObjectInfo objectAfterColumn;
    CHECK(v8::metadata::cf::readExternalObject(path, &objectAfterColumn, &error));
    CHECK_EQ(objectAfterColumn.tabularSections.size(), std::size_t{1});
    if (objectAfterColumn.tabularSections.size() == 1) {
        CHECK_EQ(objectAfterColumn.tabularSections[0].attributes.size(), std::size_t{1});
    }

    references.clear();
    options.clearReferences = false;
    error.clear();
    CHECK(!v8::metadata::cf::removeExternalTabularSection(path, u"Строки", options, &error));
    CHECK(hasReference(references, u"Форма", u"ТаблицаСтроки"));
    CHECK(hasReference(references, u"Форма", u"ТаблицаСтроки/ТаблицаСтрокиНомерСтроки"));
    CHECK(hasReference(references, u"", u"copyinfo"));
    CHECK(error.find(u"ТаблицаСтроки") != std::u16string::npos);

    references.clear();
    options.clearReferences = true;
    error.clear();
    CHECK(v8::metadata::cf::removeExternalTabularSection(path, u"Строки", options, &error));
    CHECK(hasReference(references, u"Форма", u"ТаблицаСтроки"));
    v8::metadata::cf::ExternalObjectInfo objectAfterSection;
    CHECK(v8::metadata::cf::readExternalObject(path, &objectAfterSection, &error));
    CHECK(objectAfterSection.tabularSections.empty());
    CHECK(readParsedForm(path, u"Форма", &form, &error));
    const v8::form::Item* clearedTable = findItem(form.items, u"ТаблицаСтроки");
    CHECK(clearedTable != nullptr);
    if (clearedTable != nullptr) {
        CHECK(clearedTable->dataPath.empty());
        for (const v8::form::Item& child : clearedTable->children) {
            if (child.type == v8::form::ItemType::Field) {
                CHECK(child.dataPath.empty());
            }
        }
    }
    {
        v8::metadata::cf::TextNode root;
        CHECK(readFormRoot(path, u"Форма", &root, &error));
        const std::u16string raw = v8::metadata::cf::serializeText1C(root);
        CHECK(raw.find(tabularInfo.uuid) == std::u16string::npos);
        CHECK(raw.find(commentInfo.uuid) == std::u16string::npos);
    }
    {
        std::u16string copyInfo;
        CHECK(readCopyInfoText(path, &copyInfo, &error));
        CHECK(copyInfo.find(tabularInfo.uuid) == std::u16string::npos);
        CHECK(copyInfo.find(commentInfo.uuid) == std::u16string::npos);
    }

    removeExternalFormTestFile(path);
}
