#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/form/form.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/cf_text.h"
#include "v8/metadata/external_object.h"
#include "v8/storage/container.h"
#include "v8/storage/container_writer.h"

namespace {

std::filesystem::path externalTestPath(const char* name) {
    auto path = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove(path);
    return path;
}

void removeExternalTestFile(const std::filesystem::path& path) {
    std::filesystem::remove(path);
    std::filesystem::remove(path.string() + ".v8toolkit-tmp");
}

std::vector<std::uint8_t> externalTextPayload(std::u16string_view text) {
    const std::string utf8 = v8::base::toUtf8(text);
    std::vector<std::uint8_t> bytes{0xEF, 0xBB, 0xBF};
    bytes.insert(bytes.end(), utf8.begin(), utf8.end());
    return bytes;
}

/// Rebuilds the small external test container with one element replaced.  This
/// lets tests insert type patterns the public writer deliberately refuses to
/// create (unknown and mixed templates), while all subsequent edits still go
/// through the public external-object API.
bool replaceExternalElementPayload(const std::filesystem::path& path,
                                   std::u16string_view elementName,
                                   std::vector<std::uint8_t> payload,
                                   std::u16string* error) {
    std::u16string localError;
    const std::unique_ptr<v8::storage::Container> container =
        v8::storage::Container::open(path, &localError);
    if (container == nullptr) {
        if (error != nullptr) {
            *error = localError;
        }
        return false;
    }
    std::vector<v8::storage::ContainerWriteElement> elements;
    bool replaced = false;
    for (const v8::storage::ContainerElement& element : container->elements()) {
        std::vector<std::uint8_t> data;
        bool compressed = false;
        if (!container->readPayload(element, data, &compressed, &localError)) {
            if (error != nullptr) {
                *error = localError;
            }
            return false;
        }
        if (element.name == elementName) {
            data = std::move(payload);
            replaced = true;
        }
        elements.push_back(
            v8::storage::ContainerWriteElement{element.name, std::move(data), compressed});
    }
    if (!replaced) {
        if (error != nullptr) {
            *error = u"Элемент не найден: " + std::u16string(elementName);
        }
        return false;
    }
    const std::vector<std::uint8_t> bytes =
        v8::storage::buildContainer(container->info().format, elements, &localError);
    if (bytes.empty()) {
        if (error != nullptr) {
            *error = localError;
        }
        return false;
    }
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        if (error != nullptr) {
            *error = u"Не удалось открыть файл для записи";
        }
        return false;
    }
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(stream);
}

v8::metadata::cf::Object* onlyObject(v8::metadata::cf::Configuration& configuration) {
    if (configuration.categories.empty() || configuration.categories[0].objects.empty()) {
        return nullptr;
    }
    return &configuration.categories[0].objects[0];
}

std::vector<std::uint8_t> externalElementPayload(const std::filesystem::path& path,
                                                 std::u16string_view name) {
    std::u16string error;
    const auto reader = v8::metadata::cf::Reader::open(path, &error);
    std::vector<std::uint8_t> payload;
    if (reader != nullptr) {
        reader->readElementPayload(name, &payload, &error);
    }
    return payload;
}

std::optional<v8::metadata::cf::TextNode> externalElementNode(const std::filesystem::path& path,
                                                              std::u16string_view name) {
    const std::vector<std::uint8_t> payload = externalElementPayload(path, name);
    const std::optional<std::u16string> text = v8::metadata::cf::decodeText(payload);
    if (!text.has_value()) {
        return std::nullopt;
    }
    v8::metadata::cf::TextNode node;
    if (!v8::metadata::cf::parseText(*text, node, nullptr)) {
        return std::nullopt;
    }
    return node;
}

/// Finds a property record `{27,…}` by attribute name anywhere in the wrapper
/// (object attributes and tabular columns share the same record layout).
const v8::metadata::cf::TextNode* findAttributeRecord(const v8::metadata::cf::TextNode& node,
                                                      std::u16string_view name) {
    if (node.isList()) {
        if (node.children.size() >= 2 && node.children[0].isList() &&
            node.children[0].children.size() >= 2 && node.children[0].children[0].isInteger() &&
            node.children[0].children[0].toInteger() == 0 &&
            node.children[0].children[1].isList()) {
            const v8::metadata::cf::TextNode& record = node.children[0].children[1];
            if (record.children.size() >= 2 && record.children[0].isInteger() &&
                record.children[0].toInteger() == 27 && record.children[1].isList() &&
                record.children[1].children.size() >= 3 &&
                record.children[1].children[1].isList() &&
                record.children[1].children[1].children.size() >= 5 &&
                record.children[1].children[1].children[2].scalar() == name) {
                return &record;
            }
        }
        for (const v8::metadata::cf::TextNode& child : node.children) {
            if (const v8::metadata::cf::TextNode* found = findAttributeRecord(child, name)) {
                return found;
            }
        }
    }
    return nullptr;
}

const v8::metadata::cf::TextNode* findFormAttributeRecord(const v8::metadata::cf::TextNode& root,
                                                          std::u16string_view name) {
    const v8::metadata::cf::TextNode* attributes = root.child(3);
    if (attributes == nullptr || !attributes->isList() || attributes->children.size() < 2 ||
        !attributes->children[1].isInteger()) {
        return nullptr;
    }
    const std::int64_t count = attributes->children[1].toInteger();
    for (std::int64_t i = 0; i < count; ++i) {
        const std::size_t index = static_cast<std::size_t>(i) + 2;
        if (index >= attributes->children.size()) {
            break;
        }
        const v8::metadata::cf::TextNode& record = attributes->children[index];
        if (record.isList() && record.children.size() > 3 &&
            record.children[3].scalar() == name) {
            return &record;
        }
    }
    return nullptr;
}

v8::metadata::cf::TextNode* mutableFormAttributeRecord(v8::metadata::cf::TextNode& root,
                                                       std::u16string_view name) {
    v8::metadata::cf::TextNode* attributes = root.child(3);
    if (attributes == nullptr || !attributes->isList() || attributes->children.size() < 2 ||
        !attributes->children[1].isInteger()) {
        return nullptr;
    }
    const std::int64_t count = attributes->children[1].toInteger();
    for (std::int64_t i = 0; i < count; ++i) {
        const std::size_t index = static_cast<std::size_t>(i) + 2;
        if (index >= attributes->children.size()) {
            break;
        }
        v8::metadata::cf::TextNode& record = attributes->children[index];
        if (record.isList() && record.children.size() > 3 &&
            record.children[3].scalar() == name) {
            return &record;
        }
    }
    return nullptr;
}

bool isUndefinedFillValue(const v8::metadata::cf::TextNode& record) {
    if (record.children.size() <= 19 || !record.children[19].isList()) {
        return false;
    }
    const v8::metadata::cf::TextNode& fill = record.children[19];
    return fill.children.size() == 1 && fill.children[0].isString() &&
           fill.children[0].value == u"U";
}

bool isEmptyStringFillValue(const v8::metadata::cf::TextNode& record) {
    if (record.children.size() <= 19 || !record.children[19].isList()) {
        return false;
    }
    const v8::metadata::cf::TextNode& fill = record.children[19];
    return fill.children.size() == 2 && fill.children[0].isString() &&
           fill.children[0].value == u"S" && fill.children[1].isString() &&
           fill.children[1].value.empty();
}

const v8::metadata::cf::TextNode* attributePatternNode(
    const v8::metadata::cf::TextNode& record) {
    if (record.children.size() < 2 || !record.children[1].isList() ||
        record.children[1].children.size() < 3 ||
        !record.children[1].children[2].isList()) {
        return nullptr;
    }
    return &record.children[1].children[2];
}

const v8::metadata::cf::TextNode* formAttributePatternNode(
    const v8::metadata::cf::TextNode& record) {
    return record.child(5);
}

std::u16string patternFirstTag(const v8::metadata::cf::TextNode& pattern) {
    if (!pattern.isList() || pattern.children.size() < 2 || !pattern.children[1].isList() ||
        pattern.children[1].children.empty()) {
        return {};
    }
    return pattern.children[1].children[0].scalar();
}

std::vector<std::u16string> patternReferenceGuids(const v8::metadata::cf::TextNode& pattern) {
    std::vector<std::u16string> guids;
    if (!pattern.isList()) {
        return guids;
    }
    for (std::size_t i = 1; i < pattern.children.size(); ++i) {
        const v8::metadata::cf::TextNode& type = pattern.children[i];
        if (type.isList() && type.children.size() >= 2 && type.children[0].isScalar() &&
            type.children[0].scalar() == u"#" && type.children[1].isGuid()) {
            guids.push_back(type.children[1].normalizedGuid());
        }
    }
    return guids;
}

bool patternHasBranchTag(const v8::metadata::cf::TextNode& pattern, std::u16string_view tag) {
    if (!pattern.isList()) {
        return false;
    }
    for (std::size_t i = 1; i < pattern.children.size(); ++i) {
        const v8::metadata::cf::TextNode& branch = pattern.children[i];
        if (branch.isList() && !branch.children.empty() && branch.children[0].isString() &&
            branch.children[0].value == tag) {
            return true;
        }
    }
    return false;
}

std::u16string serializedFieldsFrom(const v8::metadata::cf::TextNode& record,
                                    std::size_t first) {
    std::u16string out;
    for (std::size_t i = first; i < record.children.size(); ++i) {
        out += v8::metadata::cf::serializeText1C(record.children[i]);
        out += u"\n";
    }
    return out;
}

const v8::metadata::cf::ExternalAttributeInfo* findAttributeInfo(
    const std::vector<v8::metadata::cf::ExternalAttributeInfo>& attributes,
    std::u16string_view name) {
    for (const v8::metadata::cf::ExternalAttributeInfo& attribute : attributes) {
        if (attribute.name == name) {
            return &attribute;
        }
    }
    return nullptr;
}

const v8::metadata::cf::ExternalFormAttributeInfo* findFormAttributeInfo(
    const std::vector<v8::metadata::cf::ExternalFormAttributeInfo>& attributes,
    std::u16string_view name) {
    for (const v8::metadata::cf::ExternalFormAttributeInfo& attribute : attributes) {
        if (attribute.name == name) {
            return &attribute;
        }
    }
    return nullptr;
}

constexpr char16_t kTestBase64Alphabet[] =
    u"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::vector<std::uint8_t> testDecodeBase64(std::u16string_view text) {
    std::vector<std::uint8_t> bytes;
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char16_t ch : text) {
        if (ch == u'=') {
            break;
        }
        if (ch == u'\r' || ch == u'\n') {
            continue;
        }
        const char16_t* found =
            std::find(std::begin(kTestBase64Alphabet), std::end(kTestBase64Alphabet) - 1, ch);
        if (found == std::end(kTestBase64Alphabet) - 1) {
            return {};
        }
        buffer = (buffer << 6) | static_cast<std::uint32_t>(found - kTestBase64Alphabet);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xFFu));
        }
    }
    return bytes;
}

} // namespace

V8_TEST(external_processing_create_and_edit_roundtrip) {
    const std::filesystem::path path = externalTestPath("v8_external_processing_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalObjectInfo info;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"МояОбработка", u"Моя обработка",
        u"Комментарий", &info, &error));
    CHECK(error.empty());
    CHECK_EQ(info.kind, v8::metadata::cf::ExternalKind::DataProcessor);
    CHECK_EQ(info.name, u"МояОбработка");
    CHECK_EQ(info.synonym, u"Моя обработка");
    CHECK_EQ(info.comment, u"Комментарий");
    CHECK(!info.rootUuid.empty());
    CHECK(!info.objectUuid.empty());
    CHECK(info.rootUuid != info.objectUuid);

    {
        const auto reader = v8::metadata::cf::Reader::open(path, &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            v8::metadata::cf::Configuration& configuration = reader->configuration();
            CHECK(configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalProcessing);
            CHECK_EQ(configuration.name, u"МояОбработка");
            const v8::metadata::cf::Object* object = onlyObject(configuration);
            CHECK(object != nullptr);
            if (object != nullptr) {
                CHECK(object->rootObject);
                CHECK_EQ(object->guid, info.objectUuid);
                CHECK_EQ(object->elementName, info.rootUuid);
            }
        }
    }

    v8::metadata::cf::ExternalAttributeDraft stringDraft;
    stringDraft.name = u"Товар";
    stringDraft.synonym = u"Товар";
    stringDraft.kind = v8::metadata::cf::ExternalValueKind::String;
    stringDraft.length = 20;
    v8::metadata::cf::ExternalAttributeInfo stringInfo;
    CHECK(v8::metadata::cf::addExternalAttribute(path, stringDraft, &stringInfo, &error));
    CHECK_EQ(stringInfo.name, u"Товар");
    CHECK_EQ(stringInfo.typeText, u"Строка(20)");

    v8::metadata::cf::ExternalAttributeDraft numberDraft;
    numberDraft.name = u"Количество";
    numberDraft.kind = v8::metadata::cf::ExternalValueKind::Number;
    numberDraft.digits = 10;
    numberDraft.fraction = 2;
    v8::metadata::cf::ExternalAttributeInfo numberInfo;
    CHECK(v8::metadata::cf::addExternalAttribute(path, numberDraft, &numberInfo, &error));
    CHECK_EQ(numberInfo.typeText, u"Число(10,2)");

    v8::metadata::cf::ExternalAttributeDraft boolDraft;
    boolDraft.name = u"Признак";
    boolDraft.kind = v8::metadata::cf::ExternalValueKind::Boolean;
    CHECK(v8::metadata::cf::addExternalAttribute(path, boolDraft, nullptr, &error));

    v8::metadata::cf::ExternalAttributeDraft dateDraft;
    dateDraft.name = u"ДатаСобытия";
    dateDraft.kind = v8::metadata::cf::ExternalValueKind::Date;
    CHECK(v8::metadata::cf::addExternalAttribute(path, dateDraft, nullptr, &error));

    v8::metadata::cf::ExternalAttributeUpdate update;
    update.name = u"Количество";
    update.newName = u"Кол";
    update.synonym = u"Кол-во";
    update.kind = v8::metadata::cf::ExternalValueKind::Number;
    update.digits = 12;
    update.fraction = 3;
    v8::metadata::cf::ExternalAttributeInfo updated;
    CHECK(v8::metadata::cf::updateExternalAttribute(path, update, &updated, &error));
    CHECK_EQ(updated.name, u"Кол");
    CHECK_EQ(updated.synonym, u"Кол-во");
    CHECK_EQ(updated.typeText, u"Число(12,3)");

    v8::metadata::cf::ExternalTabularSectionDraft tableDraft;
    tableDraft.name = u"Строки";
    tableDraft.synonym = u"Строки";
    v8::metadata::cf::ExternalTabularSectionInfo tableInfo;
    CHECK(v8::metadata::cf::addExternalTabularSection(path, tableDraft, &tableInfo, &error));
    CHECK_EQ(tableInfo.name, u"Строки");
    CHECK_EQ(tableInfo.attributes.size(), std::size_t{0});

    v8::metadata::cf::ExternalTabularAttributeDraft columnDraft;
    columnDraft.tabular = u"Строки";
    columnDraft.name = u"Цена";
    columnDraft.kind = v8::metadata::cf::ExternalValueKind::Number;
    columnDraft.digits = 15;
    columnDraft.fraction = 2;
    v8::metadata::cf::ExternalAttributeInfo columnInfo;
    CHECK(v8::metadata::cf::addExternalTabularAttribute(path, columnDraft, &columnInfo, &error));
    CHECK_EQ(columnInfo.name, u"Цена");

    CHECK(v8::metadata::cf::addExternalTabularAttribute(
        path,
        [] {
            v8::metadata::cf::ExternalTabularAttributeDraft d;
            d.tabular = u"Строки";
            d.name = u"Номенклатура";
            d.kind = v8::metadata::cf::ExternalValueKind::String;
            d.length = 50;
            return d;
        }(),
        nullptr, &error));

    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    formDraft.synonym = u"Форма";
    v8::metadata::cf::ExternalFormInfo formInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));
    CHECK_EQ(formInfo.name, u"Форма");
    v8::metadata::cf::ExternalFormUpdate formUpdate;
    formUpdate.name = u"Форма";
    formUpdate.synonym = u"Основная форма";
    CHECK(v8::metadata::cf::updateExternalForm(path, formUpdate, nullptr, &error));

    v8::metadata::cf::ExternalTemplateDraft templateDraft;
    templateDraft.name = u"Текст";
    templateDraft.kind = v8::metadata::cf::ExternalTemplateKind::TextDocument;
    templateDraft.body = {'h', 'e', 'l', 'l', 'o'};
    v8::metadata::cf::ExternalTemplateInfo templateInfo;
    CHECK(v8::metadata::cf::addExternalTemplate(path, templateDraft, &templateInfo, &error));
    CHECK_EQ(templateInfo.kind, v8::metadata::cf::ExternalTemplateKind::TextDocument);
    v8::metadata::cf::ExternalTemplateUpdate templateUpdate;
    templateUpdate.name = u"Текст";
    templateUpdate.synonym = u"Текстовый макет";
    templateUpdate.body = std::vector<std::uint8_t>{'n', 'e', 'w'};
    CHECK(v8::metadata::cf::updateExternalTemplate(path, templateUpdate, nullptr, &error));

    v8::metadata::cf::ExternalTabularAttributeUpdate columnUpdate;
    columnUpdate.tabular = u"Строки";
    columnUpdate.name = u"Цена";
    columnUpdate.newName = u"ЦенаСуммы";
    columnUpdate.synonym = u"Сумма";
    CHECK(v8::metadata::cf::updateExternalTabularAttribute(path, columnUpdate, nullptr, &error));

    CHECK(v8::metadata::cf::writeExternalModule(
        path, u"Процедура Тест() Экспорт\r\nКонецПроцедуры\r\n", &error));
    std::u16string module;
    bool present = false;
    CHECK(v8::metadata::cf::readExternalModule(path, &module, &present, &error));
    CHECK(present);
    CHECK_EQ(module, u"Процедура Тест() Экспорт\r\nКонецПроцедуры\r\n");

    CHECK(v8::metadata::cf::removeExternalAttribute(path, u"Признак", &error));
    CHECK(
        v8::metadata::cf::removeExternalTabularAttribute(path, u"Строки", u"Номенклатура", &error));

    v8::metadata::cf::ExternalObjectInfo finalInfo;
    CHECK(v8::metadata::cf::readExternalObject(path, &finalInfo, &error));
    CHECK_EQ(finalInfo.attributes.size(), std::size_t{3});
    CHECK_EQ(finalInfo.tabularSections.size(), std::size_t{1});
    if (!finalInfo.tabularSections.empty()) {
        CHECK_EQ(finalInfo.tabularSections[0].attributes.size(), std::size_t{1});
        if (!finalInfo.tabularSections[0].attributes.empty()) {
            CHECK_EQ(finalInfo.tabularSections[0].attributes[0].name, u"ЦенаСуммы");
            CHECK_EQ(finalInfo.tabularSections[0].attributes[0].synonym, u"Сумма");
        }
    }

    v8::metadata::cf::ExternalObjectUpdate objectUpdate;
    objectUpdate.name = u"НоваяОбработка";
    objectUpdate.synonym = u"Новая обработка";
    objectUpdate.comment = u"";
    CHECK(v8::metadata::cf::updateExternalObject(path, objectUpdate, &finalInfo, &error));
    CHECK_EQ(finalInfo.name, u"НоваяОбработка");
    CHECK_EQ(finalInfo.synonym, u"Новая обработка");
    CHECK(finalInfo.comment.empty());

    auto reader = v8::metadata::cf::Reader::open(path, &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        v8::metadata::cf::Configuration& configuration = reader->configuration();
        CHECK(configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalProcessing);
        CHECK_EQ(configuration.name, u"НоваяОбработка");
        v8::metadata::cf::Object* object = onlyObject(configuration);
        CHECK(object != nullptr);
        if (object != nullptr) {
            CHECK(reader->loadSections(*object));
            const v8::metadata::cf::Section* attributes =
                object->section(v8::metadata::cf::SectionKind::Attributes);
            CHECK(attributes != nullptr);
            if (attributes != nullptr) {
                CHECK_EQ(attributes->entries.size(), std::size_t{3});
            }
            const v8::metadata::cf::Section* tabular =
                object->section(v8::metadata::cf::SectionKind::TabularSections);
            CHECK(tabular != nullptr);
            if (tabular != nullptr) {
                CHECK_EQ(tabular->entries.size(), std::size_t{1});
                if (!tabular->entries.empty()) {
                    CHECK_EQ(tabular->entries[0].name, u"Строки");
                    CHECK_EQ(tabular->entries[0].children.size(), std::size_t{1});
                }
            }
            const v8::metadata::cf::Section* forms =
                object->section(v8::metadata::cf::SectionKind::Forms);
            CHECK(forms != nullptr);
            if (forms != nullptr) {
                CHECK_EQ(forms->entries.size(), std::size_t{1});
                if (!forms->entries.empty()) {
                    CHECK_EQ(forms->entries[0].name, u"Форма");
                }
            }
            const v8::metadata::cf::Section* templates =
                object->section(v8::metadata::cf::SectionKind::Templates);
            CHECK(templates != nullptr);
            if (templates != nullptr) {
                CHECK_EQ(templates->entries.size(), std::size_t{1});
                if (!templates->entries.empty()) {
                    CHECK_EQ(templates->entries[0].name, u"Текст");
                }
            }
            const std::vector<v8::metadata::cf::ObjectModule> modules =
                reader->objectModules(*object);
            CHECK_EQ(modules.size(), std::size_t{1});
            if (!modules.empty()) {
                CHECK(modules[0].present);
                CHECK_EQ(modules[0].elementName, info.objectUuid + u".0");
                CHECK_EQ(modules[0].text, module);
            }
        }
    }
    CHECK(v8::metadata::cf::removeExternalForm(path, u"Форма", &error));
    CHECK(v8::metadata::cf::removeExternalTemplate(path, u"Текст", &error));
    removeExternalTestFile(path);
}

// A form may already contain a table, a button, a decoration or pages when a
// new input field is inserted.  The v0.49 inserter looked for the first field
// or group before «Основная» and took the integer two slots before it as the
// container counter; after a table/button that slot belongs to that element
// and the insertion failed.  A platform-written form may also have no
// «Основная» group at all — the field then goes to the end of the top-level
// container.
V8_TEST(external_form_field_insert_after_other_items_and_without_main_group) {
    const std::filesystem::path path =
        externalTestPath("v8_external_field_insert_order_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ПоляПослеТаблицы", u"", u"",
        nullptr, &error));

    v8::metadata::cf::ExternalTabularSectionDraft tableDraft;
    tableDraft.name = u"Строки";
    CHECK(v8::metadata::cf::addExternalTabularSection(path, tableDraft, nullptr, &error));

    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, nullptr, &error));
    v8::metadata::cf::ExternalFormAttributeDraft attributeDraft;
    attributeDraft.form = u"Форма";
    attributeDraft.name = u"Заголовок";
    attributeDraft.kind = v8::metadata::cf::ExternalValueKind::String;
    attributeDraft.length = 40;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, attributeDraft, nullptr, &error));

    v8::metadata::cf::ExternalFormTableDraft tableOnForm;
    tableOnForm.form = u"Форма";
    tableOnForm.tabularSection = u"Строки";
    CHECK(v8::metadata::cf::addExternalFormTable(path, tableOnForm, nullptr, &error));

    v8::metadata::FormGroupDraft group;
    group.form = u"Форма";
    group.name = u"Группа";
    group.title = u"Группа";
    CHECK(v8::metadata::cf::addExternalFormGroup(path, group, nullptr, &error));
    v8::metadata::FormButtonDraft button;
    button.form = u"Форма";
    button.name = u"Кнопка";
    button.title = u"Кнопка";
    CHECK(v8::metadata::cf::addExternalFormButton(path, button, nullptr, &error));

    v8::metadata::cf::ExternalFormFieldDraft fieldDraft;
    fieldDraft.form = u"Форма";
    fieldDraft.attribute = u"Заголовок";
    fieldDraft.name = u"ПолеЗаголовок";
    fieldDraft.title = u"Заголовок";
    v8::metadata::cf::ExternalFormFieldInfo fieldInfo;
    CHECK(v8::metadata::cf::addExternalFormField(path, fieldDraft, &fieldInfo, &error));
    CHECK(fieldInfo.id > 0);

    // Remove the «Основная» group: the next field is inserted at the end of the
    // top-level container, as on platform-written forms without that group.
    v8::metadata::FormItemDelete removeMain;
    removeMain.form = u"Форма";
    removeMain.name = u"Основная";
    CHECK(v8::metadata::cf::removeExternalFormItem(path, removeMain, nullptr, &error));
    v8::metadata::cf::ExternalFormFieldDraft secondField;
    secondField.form = u"Форма";
    secondField.attribute = u"Заголовок";
    secondField.name = u"ПолеВторое";
    secondField.title = u"Второе поле";
    v8::metadata::cf::ExternalFormFieldInfo secondInfo;
    CHECK(v8::metadata::cf::addExternalFormField(path, secondField, &secondInfo, &error));
    CHECK(secondInfo.id > fieldInfo.id);

    const auto reader = v8::metadata::cf::Reader::open(path, &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        v8::metadata::cf::Object* object = onlyObject(reader->configuration());
        CHECK(object != nullptr);
        if (object != nullptr) {
            CHECK(reader->loadSections(*object));
            const v8::metadata::cf::Section* forms =
                object->section(v8::metadata::cf::SectionKind::Forms);
            CHECK(forms != nullptr && forms->entries.size() == 1);
            if (forms != nullptr && forms->entries.size() == 1) {
                std::vector<std::uint8_t> payload;
                CHECK(reader->readElementPayload(forms->entries[0].guid + u".0", &payload,
                                                 &error));
                v8::form::Form form;
                CHECK(v8::form::parseForm(payload, &form, &error));
                std::vector<std::u16string> topLevel;
                for (const v8::form::Item& item : form.items) {
                    topLevel.push_back(item.name);
                }
                CHECK(std::find(topLevel.begin(), topLevel.end(), u"ПолеЗаголовок") !=
                      topLevel.end());
                CHECK(std::find(topLevel.begin(), topLevel.end(), u"ПолеВторое") !=
                      topLevel.end());
            }
        }
    }
    removeExternalTestFile(path);
}

V8_TEST(external_reference_attributes_roundtrip) {
    const std::filesystem::path path = externalTestPath("v8_external_reference_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalObjectInfo info;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"СсылочнаяОбработка", u"", u"",
        &info, &error));

    const std::u16string guid1 = u"11111111-2222-3333-4444-555555555555";
    const std::u16string guid2Upper = u"ABCDEF01-2345-6789-ABCD-EF01234567AB";
    const std::u16string guid2 = u"abcdef01-2345-6789-abcd-ef01234567ab";
    const std::u16string guid3 = u"99999999-8888-4777-8666-555555555555";

    v8::metadata::cf::ExternalAttributeDraft stringDraft;
    stringDraft.name = u"Наименование";
    stringDraft.kind = v8::metadata::cf::ExternalValueKind::String;
    stringDraft.length = 30;
    CHECK(v8::metadata::cf::addExternalAttribute(path, stringDraft, nullptr, &error));

    v8::metadata::cf::ExternalAttributeDraft refDraft;
    refDraft.name = u"Организация";
    refDraft.synonym = u"Организация";
    refDraft.kind = v8::metadata::cf::ExternalValueKind::Reference;
    refDraft.referenceTypes = {guid1};
    v8::metadata::cf::ExternalAttributeInfo refInfo;
    CHECK(v8::metadata::cf::addExternalAttribute(path, refDraft, &refInfo, &error));
    CHECK(refInfo.kind == v8::metadata::cf::ExternalValueKind::Reference);
    CHECK_EQ(refInfo.typeText, u"Ссылка");
    CHECK_EQ(refInfo.referenceTypes.size(), std::size_t{1});
    if (refInfo.referenceTypes.size() == 1) {
        CHECK_EQ(refInfo.referenceTypes[0], guid1);
    }

    v8::metadata::cf::ExternalAttributeDraft noTypesDraft;
    noTypesDraft.name = u"БезТипов";
    noTypesDraft.kind = v8::metadata::cf::ExternalValueKind::Reference;
    error.clear();
    CHECK(!v8::metadata::cf::addExternalAttribute(path, noTypesDraft, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalAttributeDraft badGuidDraft;
    badGuidDraft.name = u"ПлохаяСсылка";
    badGuidDraft.kind = v8::metadata::cf::ExternalValueKind::Reference;
    badGuidDraft.referenceTypes = {u"not-a-guid"};
    error.clear();
    CHECK(!v8::metadata::cf::addExternalAttribute(path, badGuidDraft, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalAttributeDraft duplicateDraft;
    duplicateDraft.name = u"ДубльСсылки";
    duplicateDraft.kind = v8::metadata::cf::ExternalValueKind::Reference;
    duplicateDraft.referenceTypes = {guid1, guid1};
    error.clear();
    CHECK(!v8::metadata::cf::addExternalAttribute(path, duplicateDraft, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalAttributeDraft compositeDraft;
    compositeDraft.name = u"СоставнаяСсылка";
    compositeDraft.kind = v8::metadata::cf::ExternalValueKind::Reference;
    compositeDraft.referenceTypes = {guid1, guid2Upper};
    v8::metadata::cf::ExternalAttributeInfo compositeInfo;
    CHECK(v8::metadata::cf::addExternalAttribute(path, compositeDraft, &compositeInfo, &error));
    CHECK(compositeInfo.kind == v8::metadata::cf::ExternalValueKind::Reference);
    CHECK_EQ(compositeInfo.typeText, u"Ссылка");
    CHECK_EQ(compositeInfo.referenceTypes.size(), std::size_t{2});
    if (compositeInfo.referenceTypes.size() == 2) {
        CHECK_EQ(compositeInfo.referenceTypes[0], guid1);
        CHECK_EQ(compositeInfo.referenceTypes[1], guid2);
    }

    v8::metadata::cf::ExternalTabularSectionDraft tableDraft;
    tableDraft.name = u"Строки";
    CHECK(v8::metadata::cf::addExternalTabularSection(path, tableDraft, nullptr, &error));

    v8::metadata::cf::ExternalTabularAttributeDraft textColumnDraft;
    textColumnDraft.tabular = u"Строки";
    textColumnDraft.name = u"Комментарий";
    textColumnDraft.kind = v8::metadata::cf::ExternalValueKind::String;
    textColumnDraft.length = 20;
    CHECK(v8::metadata::cf::addExternalTabularAttribute(path, textColumnDraft, nullptr, &error));

    v8::metadata::cf::ExternalTabularAttributeDraft refColumnDraft;
    refColumnDraft.tabular = u"Строки";
    refColumnDraft.name = u"Физлицо";
    refColumnDraft.kind = v8::metadata::cf::ExternalValueKind::Reference;
    refColumnDraft.referenceTypes = {guid1};
    v8::metadata::cf::ExternalAttributeInfo refColumnInfo;
    CHECK(v8::metadata::cf::addExternalTabularAttribute(path, refColumnDraft, &refColumnInfo,
                                                        &error));
    CHECK(refColumnInfo.kind == v8::metadata::cf::ExternalValueKind::Reference);
    CHECK_EQ(refColumnInfo.typeText, u"Ссылка");
    CHECK_EQ(refColumnInfo.referenceTypes.size(), std::size_t{1});
    if (refColumnInfo.referenceTypes.size() == 1) {
        CHECK_EQ(refColumnInfo.referenceTypes[0], guid1);
    }

    v8::metadata::cf::ExternalTabularAttributeDraft refColumnNoTypes = refColumnDraft;
    refColumnNoTypes.name = u"БезТипа";
    refColumnNoTypes.referenceTypes.clear();
    error.clear();
    CHECK(!v8::metadata::cf::addExternalTabularAttribute(path, refColumnNoTypes, nullptr,
                                                         &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalObjectInfo objectInfo;
    CHECK(v8::metadata::cf::readExternalObject(path, &objectInfo, &error));
    CHECK_EQ(objectInfo.attributes.size(), std::size_t{3});
    const v8::metadata::cf::ExternalAttributeInfo* readString =
        findAttributeInfo(objectInfo.attributes, u"Наименование");
    const v8::metadata::cf::ExternalAttributeInfo* readRef =
        findAttributeInfo(objectInfo.attributes, u"Организация");
    const v8::metadata::cf::ExternalAttributeInfo* readComposite =
        findAttributeInfo(objectInfo.attributes, u"СоставнаяСсылка");
    CHECK(readString != nullptr &&
          readString->kind == v8::metadata::cf::ExternalValueKind::String);
    CHECK(readRef != nullptr);
    CHECK(readComposite != nullptr);
    if (readRef != nullptr) {
        CHECK(readRef->kind == v8::metadata::cf::ExternalValueKind::Reference);
        CHECK_EQ(readRef->typeText, u"Ссылка");
        CHECK_EQ(readRef->referenceTypes.size(), std::size_t{1});
        if (readRef->referenceTypes.size() == 1) {
            CHECK_EQ(readRef->referenceTypes[0], guid1);
        }
    }
    if (readComposite != nullptr) {
        CHECK(readComposite->kind == v8::metadata::cf::ExternalValueKind::Reference);
        CHECK_EQ(readComposite->typeText, u"Ссылка");
        CHECK_EQ(readComposite->referenceTypes.size(), std::size_t{2});
    }
    CHECK_EQ(objectInfo.tabularSections.size(), std::size_t{1});
    if (objectInfo.tabularSections.size() == 1) {
        CHECK_EQ(objectInfo.tabularSections[0].attributes.size(), std::size_t{2});
        const v8::metadata::cf::ExternalAttributeInfo* readColumn =
            findAttributeInfo(objectInfo.tabularSections[0].attributes, u"Физлицо");
        CHECK(readColumn != nullptr);
        if (readColumn != nullptr) {
            CHECK(readColumn->kind == v8::metadata::cf::ExternalValueKind::Reference);
            CHECK_EQ(readColumn->typeText, u"Ссылка");
            CHECK_EQ(readColumn->referenceTypes.size(), std::size_t{1});
            if (readColumn->referenceTypes.size() == 1) {
                CHECK_EQ(readColumn->referenceTypes[0], guid1);
            }
        }
    }

    v8::metadata::cf::ExternalAttributeUpdate refUpdate;
    refUpdate.name = u"Организация";
    refUpdate.synonym = u"Контрагент";
    v8::metadata::cf::ExternalAttributeInfo updated;
    CHECK(v8::metadata::cf::updateExternalAttribute(path, refUpdate, &updated, &error));
    CHECK_EQ(updated.name, u"Организация");
    CHECK_EQ(updated.synonym, u"Контрагент");
    CHECK_EQ(updated.typeText, u"Ссылка");
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{1});
    if (updated.referenceTypes.size() == 1) {
        CHECK_EQ(updated.referenceTypes[0], guid1);
    }

    v8::metadata::cf::ExternalAttributeUpdate broaden;
    broaden.name = u"Организация";
    broaden.newName = u"Партнер";
    broaden.referenceTypes = {guid2, guid3};
    CHECK(v8::metadata::cf::updateExternalAttribute(path, broaden, &updated, &error));
    CHECK_EQ(updated.name, u"Партнер");
    CHECK_EQ(updated.synonym, u"Контрагент");
    CHECK_EQ(updated.typeText, u"Ссылка");
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{2});
    if (updated.referenceTypes.size() == 2) {
        CHECK_EQ(updated.referenceTypes[0], guid2);
        CHECK_EQ(updated.referenceTypes[1], guid3);
    }

    v8::metadata::cf::ExternalAttributeUpdate emptyRefs;
    emptyRefs.name = u"Партнер";
    emptyRefs.referenceTypes = std::vector<std::u16string>{};
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalAttribute(path, emptyRefs, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalAttributeUpdate invalidRef;
    invalidRef.name = u"Партнер";
    invalidRef.referenceTypes = {u"nope"};
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalAttribute(path, invalidRef, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalAttributeUpdate missingAttributeUpdate;
    missingAttributeUpdate.name = u"НетРеквизита";
    missingAttributeUpdate.synonym = u"x";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalAttribute(path, missingAttributeUpdate, nullptr,
                                                     &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalTabularAttributeUpdate columnUpdate;
    columnUpdate.tabular = u"Строки";
    columnUpdate.name = u"Физлицо";
    columnUpdate.synonym = u"Физическое лицо";
    columnUpdate.referenceTypes = {guid2};
    v8::metadata::cf::ExternalAttributeInfo updatedColumn;
    CHECK(v8::metadata::cf::updateExternalTabularAttribute(path, columnUpdate, &updatedColumn,
                                                           &error));
    CHECK(updatedColumn.kind == v8::metadata::cf::ExternalValueKind::Reference);
    CHECK_EQ(updatedColumn.typeText, u"Ссылка");
    CHECK_EQ(updatedColumn.referenceTypes.size(), std::size_t{1});
    if (updatedColumn.referenceTypes.size() == 1) {
        CHECK_EQ(updatedColumn.referenceTypes[0], guid2);
    }

    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    v8::metadata::cf::ExternalFormInfo formInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));

    v8::metadata::cf::ExternalFormAttributeDraft formRefDraft;
    formRefDraft.form = u"Форма";
    formRefDraft.name = u"Контрагент";
    formRefDraft.kind = v8::metadata::cf::ExternalValueKind::Reference;
    formRefDraft.referenceTypes = {guid1, guid2};
    v8::metadata::cf::ExternalFormAttributeInfo formRefInfo;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, formRefDraft, &formRefInfo, &error));
    CHECK_EQ(formRefInfo.formUuid, formInfo.uuid);
    CHECK_EQ(formRefInfo.id, std::uint32_t{2});
    CHECK(formRefInfo.kind == v8::metadata::cf::ExternalValueKind::Reference);
    CHECK_EQ(formRefInfo.typeText, u"Ссылка");
    CHECK_EQ(formRefInfo.referenceTypes.size(), std::size_t{2});
    if (formRefInfo.referenceTypes.size() == 2) {
        CHECK_EQ(formRefInfo.referenceTypes[0], guid1);
        CHECK_EQ(formRefInfo.referenceTypes[1], guid2);
    }

    v8::metadata::cf::ExternalFormAttributeDraft formNoTypes = formRefDraft;
    formNoTypes.name = u"БезТипов";
    formNoTypes.referenceTypes.clear();
    error.clear();
    CHECK(!v8::metadata::cf::addExternalFormAttribute(path, formNoTypes, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalFormAttributeDraft formBadGuid = formRefDraft;
    formBadGuid.name = u"ПлохаяСсылка";
    formBadGuid.referenceTypes = {u"zzz"};
    error.clear();
    CHECK(!v8::metadata::cf::addExternalFormAttribute(path, formBadGuid, nullptr, &error));
    CHECK(!error.empty());

    std::vector<v8::metadata::cf::ExternalFormAttributeInfo> formAttributes;
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &formAttributes, &error));
    CHECK_EQ(formAttributes.size(), std::size_t{2});
    if (formAttributes.size() == 2) {
        CHECK_EQ(formAttributes[0].name, u"Объект");
        CHECK_EQ(formAttributes[0].id, std::uint32_t{1});
        CHECK(formAttributes[0].kind == v8::metadata::cf::ExternalValueKind::Reference);
        CHECK_EQ(formAttributes[0].typeText, u"Ссылка");
        CHECK_EQ(formAttributes[0].referenceTypes.size(), std::size_t{1});
        if (!formAttributes[0].referenceTypes.empty()) {
            CHECK(!formAttributes[0].referenceTypes[0].empty());
        }
        CHECK_EQ(formAttributes[1].name, u"Контрагент");
        CHECK_EQ(formAttributes[1].id, std::uint32_t{2});
        CHECK_EQ(formAttributes[1].typeText, u"Ссылка");
        CHECK_EQ(formAttributes[1].referenceTypes.size(), std::size_t{2});
        if (formAttributes[1].referenceTypes.size() == 2) {
            CHECK_EQ(formAttributes[1].referenceTypes[0], guid1);
            CHECK_EQ(formAttributes[1].referenceTypes[1], guid2);
        }
    }

    v8::metadata::cf::ExternalFormAttributeUpdate formUpdate;
    formUpdate.form = u"Форма";
    formUpdate.name = u"Контрагент";
    formUpdate.newName = u"Партнер";
    formUpdate.synonym = u"Партнёр";
    formUpdate.referenceTypes = {guid3, guid2};
    v8::metadata::cf::ExternalFormAttributeInfo formUpdated;
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, formUpdate, &formUpdated, &error));
    CHECK_EQ(formUpdated.formUuid, formInfo.uuid);
    CHECK_EQ(formUpdated.id, std::uint32_t{2});
    CHECK_EQ(formUpdated.name, u"Партнер");
    CHECK_EQ(formUpdated.synonym, u"Партнёр");
    CHECK_EQ(formUpdated.typeText, u"Ссылка");
    CHECK_EQ(formUpdated.referenceTypes.size(), std::size_t{2});
    if (formUpdated.referenceTypes.size() == 2) {
        CHECK_EQ(formUpdated.referenceTypes[0], guid3);
        CHECK_EQ(formUpdated.referenceTypes[1], guid2);
    }

    formAttributes.clear();
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &formAttributes, &error));
    CHECK_EQ(formAttributes.size(), std::size_t{2});
    const v8::metadata::cf::ExternalFormAttributeInfo* readFormRef =
        findFormAttributeInfo(formAttributes, u"Партнер");
    CHECK(readFormRef != nullptr);
    if (readFormRef != nullptr) {
        CHECK_EQ(readFormRef->id, std::uint32_t{2});
        CHECK_EQ(readFormRef->synonym, u"Партнёр");
        CHECK_EQ(readFormRef->typeText, u"Ссылка");
        CHECK_EQ(readFormRef->referenceTypes.size(), std::size_t{2});
        if (readFormRef->referenceTypes.size() == 2) {
            CHECK_EQ(readFormRef->referenceTypes[0], guid3);
            CHECK_EQ(readFormRef->referenceTypes[1], guid2);
        }
    }

    v8::metadata::cf::ExternalFormAttributeUpdate formSynonymOnly;
    formSynonymOnly.form = u"Форма";
    formSynonymOnly.name = u"Партнер";
    formSynonymOnly.synonym = u"Партнёр 2";
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, formSynonymOnly, &formUpdated,
                                                       &error));
    CHECK_EQ(formUpdated.synonym, u"Партнёр 2");
    CHECK_EQ(formUpdated.referenceTypes.size(), std::size_t{2});
    if (formUpdated.referenceTypes.size() == 2) {
        CHECK_EQ(formUpdated.referenceTypes[0], guid3);
        CHECK_EQ(formUpdated.referenceTypes[1], guid2);
    }

    v8::metadata::cf::ExternalFormAttributeUpdate missingFormUpdate;
    missingFormUpdate.form = u"НетТакойФормы";
    missingFormUpdate.name = u"Партнер";
    missingFormUpdate.synonym = u"x";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, missingFormUpdate, nullptr,
                                                         &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalFormAttributeUpdate missingFormAttribute;
    missingFormAttribute.form = u"Форма";
    missingFormAttribute.name = u"НетРеквизита";
    missingFormAttribute.synonym = u"x";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, missingFormAttribute, nullptr,
                                                         &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalFormAttributeUpdate emptyNewName;
    emptyNewName.form = u"Форма";
    emptyNewName.name = u"Партнер";
    emptyNewName.newName = u"";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, emptyNewName, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalFormAttributeUpdate duplicateName;
    duplicateName.form = u"Форма";
    duplicateName.name = u"Партнер";
    duplicateName.newName = u"Объект";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, duplicateName, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalFormAttributeUpdate formEmptyRefs;
    formEmptyRefs.form = u"Форма";
    formEmptyRefs.name = u"Партнер";
    formEmptyRefs.referenceTypes = std::vector<std::u16string>{};
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, formEmptyRefs, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalFormAttributeUpdate formInvalidRef;
    formInvalidRef.form = u"Форма";
    formInvalidRef.name = u"Партнер";
    formInvalidRef.referenceTypes = {u"bad-guid"};
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, formInvalidRef, nullptr, &error));
    CHECK(!error.empty());

    CHECK(v8::metadata::cf::removeExternalFormAttribute(path, u"Форма", u"Партнер", &error));
    formAttributes.clear();
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &formAttributes, &error));
    CHECK_EQ(formAttributes.size(), std::size_t{1});
    if (formAttributes.size() == 1) {
        CHECK_EQ(formAttributes[0].name, u"Объект");
    }
    error.clear();
    CHECK(!v8::metadata::cf::removeExternalFormAttribute(path, u"Форма", u"НетРеквизита",
                                                         &error));
    CHECK(!error.empty());
    std::vector<v8::metadata::cf::ExternalFormAttributeInfo> missingFormAttributes;
    error.clear();
    CHECK(!v8::metadata::cf::readExternalFormAttributes(path, u"НетТакойФормы",
                                                        &missingFormAttributes, &error));
    CHECK(!error.empty());
    removeExternalTestFile(path);
}

V8_TEST(external_report_create_and_edit_roundtrip) {
    const std::filesystem::path path = externalTestPath("v8_external_report_test.erf");
    std::u16string error;
    v8::metadata::cf::ExternalObjectInfo info;
    CHECK(v8::metadata::cf::createExternalObject(path, v8::metadata::cf::ExternalKind::Report,
                                                 u"МойОтчет", u"Мой отчёт", u"", &info, &error));

    v8::metadata::cf::ExternalAttributeDraft draft;
    draft.name = u"Организация";
    draft.kind = v8::metadata::cf::ExternalValueKind::String;
    draft.length = 100;
    CHECK(v8::metadata::cf::addExternalAttribute(path, draft, nullptr, &error));

    v8::metadata::cf::ExternalTabularSectionDraft table;
    table.name = u"Поля";
    CHECK(v8::metadata::cf::addExternalTabularSection(path, table, nullptr, &error));

    v8::metadata::cf::ExternalTabularAttributeDraft column;
    column.tabular = u"Поля";
    column.name = u"Поле";
    column.kind = v8::metadata::cf::ExternalValueKind::String;
    column.length = 30;
    CHECK(v8::metadata::cf::addExternalTabularAttribute(path, column, nullptr, &error));

    const auto reader = v8::metadata::cf::Reader::open(path, &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        const v8::metadata::cf::Configuration& configuration = reader->configuration();
        CHECK(configuration.kind == v8::metadata::cf::ConfigurationKind::ExternalReport);
        CHECK_EQ(configuration.name, u"МойОтчет");
        v8::metadata::cf::Object* object =
            reader->configuration().categories[0].objects[0].rootObject
                ? &reader->configuration().categories[0].objects[0]
                : nullptr;
        CHECK(object != nullptr);
        if (object != nullptr) {
            CHECK(reader->loadSections(*object));
            const v8::metadata::cf::Section* attributes =
                object->section(v8::metadata::cf::SectionKind::Attributes);
            CHECK(attributes != nullptr);
            if (attributes != nullptr) {
                CHECK_EQ(attributes->entries.size(), std::size_t{1});
                if (!attributes->entries.empty()) {
                    CHECK_EQ(attributes->entries[0].name, u"Организация");
                }
            }
            const v8::metadata::cf::Section* tabular =
                object->section(v8::metadata::cf::SectionKind::TabularSections);
            CHECK(tabular != nullptr);
            if (tabular != nullptr) {
                CHECK_EQ(tabular->entries.size(), std::size_t{1});
                if (!tabular->entries.empty()) {
                    CHECK_EQ(tabular->entries[0].name, u"Поля");
                    CHECK_EQ(tabular->entries[0].children.size(), std::size_t{1});
                }
            }
        }
    }
    removeExternalTestFile(path);
}

V8_TEST(external_create_rejects_existing_file_and_bad_names) {
    const std::filesystem::path path = externalTestPath("v8_external_reject_test.epf");
    std::u16string error;
    CHECK(!v8::metadata::cf::createExternalObject(path,
                                                  v8::metadata::cf::ExternalKind::DataProcessor,
                                                  u"1ПлохоеИмя", u"", u"", nullptr, &error));
    CHECK(!error.empty());
    CHECK(v8::metadata::cf::createExternalObject(path,
                                                 v8::metadata::cf::ExternalKind::DataProcessor,
                                                 u"ХорошееИмя", u"", u"", nullptr, &error));
    CHECK(error.empty());
    CHECK(!v8::metadata::cf::createExternalObject(path,
                                                  v8::metadata::cf::ExternalKind::DataProcessor,
                                                  u"ДругоеИмя", u"", u"", nullptr, &error));
    CHECK(!error.empty());
    removeExternalTestFile(path);
}

V8_TEST(external_form_attributes_add_roundtrip) {
    const std::filesystem::path path = externalTestPath("v8_external_form_attrs_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ФорменнаяОбработка", u"", u"",
        nullptr, &error));
    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    formDraft.synonym = u"Основная форма";
    v8::metadata::cf::ExternalFormInfo formInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));

    v8::metadata::cf::ExternalFormAttributeDraft stringDraft;
    stringDraft.form = u"Форма";
    stringDraft.name = u"Заголовок";
    stringDraft.synonym = u"Заголовок отчёта";
    stringDraft.kind = v8::metadata::cf::ExternalValueKind::String;
    stringDraft.length = 40;
    v8::metadata::cf::ExternalFormAttributeInfo stringInfo;
    CHECK(v8::metadata::cf::addExternalFormAttribute(
        path, stringDraft, &stringInfo, &error));
    CHECK_EQ(stringInfo.formUuid, formInfo.uuid);
    CHECK_EQ(stringInfo.id, std::uint32_t{2});
    CHECK_EQ(stringInfo.typeText, u"Строка(40)");

    v8::metadata::cf::ExternalFormAttributeDraft numberDraft;
    numberDraft.form = u"Форма";
    numberDraft.name = u"Количество";
    numberDraft.kind = v8::metadata::cf::ExternalValueKind::Number;
    numberDraft.digits = 12;
    numberDraft.fraction = 3;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, numberDraft, nullptr, &error));

    v8::metadata::cf::ExternalFormAttributeDraft dateDraft;
    dateDraft.form = u"Форма";
    dateDraft.name = u"ДатаНачала";
    dateDraft.kind = v8::metadata::cf::ExternalValueKind::Date;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, dateDraft, nullptr, &error));

    v8::metadata::cf::ExternalFormAttributeDraft boolDraft;
    boolDraft.form = u"Форма";
    boolDraft.name = u"Печатать";
    boolDraft.synonym = u"Печатать сразу";
    boolDraft.kind = v8::metadata::cf::ExternalValueKind::Boolean;
    v8::metadata::cf::ExternalFormAttributeInfo boolInfo;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, boolDraft, &boolInfo, &error));
    CHECK_EQ(boolInfo.id, std::uint32_t{5});

    v8::metadata::cf::ExternalFormFieldDraft titleField;
    titleField.form = u"Форма";
    titleField.attribute = u"Заголовок";
    v8::metadata::cf::ExternalFormFieldInfo titleFieldInfo;
    CHECK(v8::metadata::cf::addExternalFormField(path, titleField, &titleFieldInfo, &error));
    CHECK_EQ(titleFieldInfo.name, u"ПолеЗаголовок");
    CHECK_EQ(titleFieldInfo.attribute, u"Заголовок");
    CHECK_EQ(titleFieldInfo.title, u"Заголовок отчёта");

    v8::metadata::cf::ExternalFormFieldDraft numberField;
    numberField.form = u"Форма";
    numberField.attribute = u"Количество";
    numberField.name = u"КоличествоПоле";
    numberField.title = u"Сколько";
    CHECK(v8::metadata::cf::addExternalFormField(path, numberField, nullptr, &error));

    v8::metadata::cf::ExternalFormFieldDraft duplicateField;
    duplicateField.form = u"Форма";
    duplicateField.attribute = u"Заголовок";
    duplicateField.name = u"ПолеЗаголовок";
    CHECK(!v8::metadata::cf::addExternalFormField(path, duplicateField, nullptr, &error));
    CHECK(!error.empty());
    v8::metadata::cf::ExternalFormFieldDraft missingField;
    missingField.form = u"Форма";
    missingField.attribute = u"НетРеквизита";
    CHECK(!v8::metadata::cf::addExternalFormField(path, missingField, nullptr, &error));
    CHECK(!error.empty());

    CHECK(!v8::metadata::cf::addExternalFormAttribute(path, stringDraft, nullptr, &error));
    CHECK(!error.empty());
    v8::metadata::cf::ExternalFormAttributeDraft badNumber;
    badNumber.form = u"Форма";
    badNumber.name = u"ПлохоеЧисло";
    badNumber.kind = v8::metadata::cf::ExternalValueKind::Number;
    badNumber.digits = 2;
    badNumber.fraction = 3;
    CHECK(!v8::metadata::cf::addExternalFormAttribute(path, badNumber, nullptr, &error));
    v8::metadata::cf::ExternalFormAttributeDraft missingForm;
    missingForm.form = u"НетТакойФормы";
    missingForm.name = u"Реквизит";
    CHECK(!v8::metadata::cf::addExternalFormAttribute(path, missingForm, nullptr, &error));

    const auto reader = v8::metadata::cf::Reader::open(path, &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        v8::metadata::cf::Object* object = onlyObject(reader->configuration());
        CHECK(object != nullptr);
        if (object != nullptr) {
            CHECK(reader->loadSections(*object));
            const v8::metadata::cf::Section* forms =
                object->section(v8::metadata::cf::SectionKind::Forms);
            CHECK(forms != nullptr && forms->entries.size() == 1);
            if (forms != nullptr && !forms->entries.empty()) {
                std::vector<std::uint8_t> payload;
                CHECK(reader->readElementPayload(
                    forms->entries[0].guid + u".0", &payload, &error));
                v8::form::Form form;
                CHECK(v8::form::parseForm(payload, &form, &error));
                CHECK_EQ(form.attributes.size(), std::size_t{5});
                CHECK_EQ(form.items.size(), std::size_t{4});
                if (form.items.size() == 4) {
                    CHECK(form.items[0].type == v8::form::ItemType::AutoCommandBar);
                    CHECK(form.items[0].name == u"ФормаКоманднаяПанель");
                    CHECK(form.items[1].type == v8::form::ItemType::Field);
                    CHECK_EQ(form.items[1].name, u"ПолеЗаголовок");
                    CHECK_EQ(form.items[1].attributeId, 2);
                    CHECK_EQ(form.items[1].dataPath, u"Заголовок");
                    CHECK_EQ(form.items[1].title, u"Заголовок отчёта");
                    CHECK(form.items[1].valueKind == v8::form::ValueKind::String);
                    CHECK(form.items[2].type == v8::form::ItemType::Field);
                    CHECK_EQ(form.items[2].name, u"КоличествоПоле");
                    CHECK_EQ(form.items[2].attributeId, 3);
                    CHECK_EQ(form.items[2].dataPath, u"Количество");
                    CHECK_EQ(form.items[2].title, u"Сколько");
                    CHECK(form.items[2].valueKind == v8::form::ValueKind::Number);
                    CHECK(form.items[3].type == v8::form::ItemType::Group);
                    CHECK(form.items[3].name == u"Основная");
                }
                if (form.attributes.size() == 5) {
                    CHECK_EQ(form.attributes[1].id, 2);
                    CHECK_EQ(form.attributes[1].name, u"Заголовок");
                    CHECK_EQ(form.attributes[1].synonym, u"Заголовок отчёта");
                    CHECK(form.attributes[1].kind == v8::form::ValueKind::String);
                    CHECK_EQ(form.attributes[2].id, 3);
                    CHECK_EQ(form.attributes[2].name, u"Количество");
                    CHECK(form.attributes[2].kind == v8::form::ValueKind::Number);
                    CHECK_EQ(form.attributes[3].id, 4);
                    CHECK_EQ(form.attributes[3].name, u"ДатаНачала");
                    CHECK(form.attributes[3].kind == v8::form::ValueKind::Date);
                    CHECK_EQ(form.attributes[4].id, 5);
                    CHECK_EQ(form.attributes[4].name, u"Печатать");
                    CHECK_EQ(form.attributes[4].synonym, u"Печатать сразу");
                    CHECK(form.attributes[4].kind == v8::form::ValueKind::Boolean);
                }
            }
        }
    }
    removeExternalTestFile(path);
}

V8_TEST(external_form_attribute_use_always_roundtrip) {
    const std::filesystem::path path =
        externalTestPath("v8_external_form_use_always_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ТабличнаяОбработка", u"", u"",
        nullptr, &error));
    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    v8::metadata::cf::ExternalFormInfo formInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));
    v8::metadata::cf::ExternalFormAttributeDraft attributeDraft;
    attributeDraft.form = u"Форма";
    attributeDraft.name = u"Таблица";
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, attributeDraft, nullptr, &error));

    // The public API can create only scalar attributes.  Turn its record into
    // the measured value-table shape: two columns, empty UseAlways list.
    const std::optional<v8::metadata::cf::TextNode> root =
        externalElementNode(path, formInfo.uuid + u".0");
    CHECK(root.has_value());
    if (!root.has_value()) {
        removeExternalTestFile(path);
        return;
    }
    v8::metadata::cf::TextNode edited = *root;
    v8::metadata::cf::TextNode* record = mutableFormAttributeRecord(edited, u"Таблица");
    CHECK(record != nullptr);
    if (record == nullptr) {
        removeExternalTestFile(path);
        return;
    }
    CHECK(record->children.size() >= 16);
    if (record->children.size() < 16) {
        removeExternalTestFile(path);
        return;
    }
    v8::metadata::cf::TextNode countNode;
    countNode.kind = v8::metadata::cf::TextNode::Kind::Value;
    countNode.value = u"2";
    record->children[13] = std::move(countNode);
    v8::metadata::cf::TextNode codeColumn;
    v8::metadata::cf::TextNode sumColumn;
    CHECK(v8::metadata::cf::parseText(
        uR"({5,1,0,"Код",{1,0},{"Pattern",{"S",20}},{0,0},{0,0},{0,0},0})", codeColumn));
    CHECK(v8::metadata::cf::parseText(
        uR"({5,2,0,"Сумма",{1,0},{"Pattern",{"N",10,2,0}},{0,0},{0,0},{0,0},0})", sumColumn));
    record->children[14] = std::move(codeColumn);
    record->children[15] = std::move(sumColumn);
    CHECK(replaceExternalElementPayload(
        path, formInfo.uuid + u".0",
        externalTextPayload(v8::metadata::cf::serializeText1C(edited)), &error));

    auto parseBack = [&](v8::form::Form* form) {
        const std::vector<std::uint8_t> payload =
            externalElementPayload(path, formInfo.uuid + u".0");
        std::u16string parseError;
        return v8::form::parseForm(payload, form, &parseError);
    };
    auto containsUseAlways = [](const v8::form::Form& form, std::u16string_view pathText) {
        if (form.attributes.size() < 2) {
            return false;
        }
        return std::find(form.attributes[1].useAlwaysFields.begin(),
                         form.attributes[1].useAlwaysFields.end(),
                         pathText) != form.attributes[1].useAlwaysFields.end();
    };
    v8::form::Form parsed;
    CHECK(parseBack(&parsed));
    CHECK_EQ(parsed.attributes.size(), std::size_t{2});
    if (parsed.attributes.size() != 2) {
        removeExternalTestFile(path);
        return;
    }
    CHECK_EQ(parsed.attributes[1].columns.size(), std::size_t{2});
    CHECK(parsed.attributes[1].useAlwaysFields.empty());

    CHECK(!v8::metadata::cf::setExternalFormAttributeUseAlways(
        path, u"Форма", u"Таблица", u"НетКолонки", true, &error));
    CHECK(error.find(u"не найдена") != std::u16string::npos);
    CHECK(!v8::metadata::cf::setExternalFormAttributeUseAlways(
        path, u"Форма", u"Объект", u"Код", true, &error));
    CHECK(!v8::metadata::cf::setExternalFormAttributeUseAlways(
        path, u"НетФормы", u"Таблица", u"Код", true, &error));

    CHECK(v8::metadata::cf::setExternalFormAttributeUseAlways(
        path, u"Форма", u"Таблица", u"Код", true, &error));
    CHECK(parseBack(&parsed));
    CHECK(containsUseAlways(parsed, u"Таблица.Код"));
    CHECK_EQ(parsed.attributes[1].useAlwaysFields.size(), std::size_t{1});
    CHECK(v8::metadata::cf::setExternalFormAttributeUseAlways(
        path, u"Форма", u"Таблица", u"Код", true, &error));
    CHECK(parseBack(&parsed));
    CHECK_EQ(parsed.attributes[1].useAlwaysFields.size(), std::size_t{1});

    CHECK(v8::metadata::cf::setExternalFormAttributeUseAlways(
        path, u"Форма", u"Таблица", u"Сумма", true, &error));
    CHECK(parseBack(&parsed));
    CHECK_EQ(parsed.attributes[1].useAlwaysFields.size(), std::size_t{2});
    CHECK(containsUseAlways(parsed, u"Таблица.Сумма"));
    CHECK(v8::metadata::cf::setExternalFormAttributeUseAlways(
        path, u"Форма", u"Таблица", u"Код", false, &error));
    CHECK(parseBack(&parsed));
    CHECK_EQ(parsed.attributes[1].useAlwaysFields.size(), std::size_t{1});
    CHECK(!containsUseAlways(parsed, u"Таблица.Код"));
    CHECK(containsUseAlways(parsed, u"Таблица.Сумма"));
    CHECK_EQ(parsed.attributes[1].columns.size(), std::size_t{2});
    removeExternalTestFile(path);
}

V8_TEST(external_form_table_add_roundtrip) {
    const std::filesystem::path path = externalTestPath("v8_external_form_table_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ТабличнаяОбработка", u"", u"",
        nullptr, &error));

    v8::metadata::cf::ExternalTabularSectionDraft tableDraft;
    tableDraft.name = u"Строки";
    tableDraft.synonym = u"Строки таблицы";
    v8::metadata::cf::ExternalTabularSectionInfo tableInfo;
    CHECK(v8::metadata::cf::addExternalTabularSection(path, tableDraft, &tableInfo, &error));

    v8::metadata::cf::ExternalTabularAttributeDraft quantityDraft;
    quantityDraft.tabular = u"Строки";
    quantityDraft.name = u"Количество";
    quantityDraft.synonym = u"Кол-во";
    quantityDraft.kind = v8::metadata::cf::ExternalValueKind::Number;
    quantityDraft.digits = 10;
    quantityDraft.fraction = 2;
    v8::metadata::cf::ExternalAttributeInfo quantityInfo;
    CHECK(v8::metadata::cf::addExternalTabularAttribute(path, quantityDraft, &quantityInfo,
                                                        &error));
    v8::metadata::cf::ExternalTabularAttributeDraft productDraft;
    productDraft.tabular = u"Строки";
    productDraft.name = u"Товар";
    productDraft.kind = v8::metadata::cf::ExternalValueKind::String;
    productDraft.length = 40;
    v8::metadata::cf::ExternalAttributeInfo productInfo;
    CHECK(v8::metadata::cf::addExternalTabularAttribute(path, productDraft, &productInfo,
                                                        &error));

    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    formDraft.synonym = u"Строки заказа";
    v8::metadata::cf::ExternalFormInfo formInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));

    v8::metadata::cf::ExternalFormTableDraft tableOnForm;
    tableOnForm.form = u"Форма";
    tableOnForm.tabularSection = u"Строки";
    v8::metadata::cf::ExternalFormTableInfo result;
    CHECK(v8::metadata::cf::addExternalFormTable(path, tableOnForm, &result, &error));
    CHECK_EQ(result.formUuid, formInfo.uuid);
    CHECK_EQ(result.name, u"Строки");
    CHECK_EQ(result.tabularSection, u"Строки");
    CHECK_EQ(result.title, u"Строки таблицы");
    CHECK(result.id > 0);
    CHECK_EQ(result.columns.size(), std::size_t{3});
    if (result.columns.size() == 3) {
        CHECK_EQ(result.columns[0], u"СтрокиНомерСтроки");
        CHECK_EQ(result.columns[1], u"СтрокиКоличество");
        CHECK_EQ(result.columns[2], u"СтрокиТовар");
    }

    v8::metadata::cf::ExternalFormDraft secondFormDraft;
    secondFormDraft.name = u"ФормаБезНомера";
    v8::metadata::cf::ExternalFormInfo secondFormInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, secondFormDraft, &secondFormInfo, &error));
    v8::metadata::cf::ExternalFormTableDraft noLineDraft;
    noLineDraft.form = u"ФормаБезНомера";
    noLineDraft.tabularSection = u"Строки";
    noLineDraft.name = u"МояТаблица";
    noLineDraft.title = u"Строки заказа";
    noLineDraft.withLineNumber = false;
    v8::metadata::cf::ExternalFormTableInfo noLineResult;
    CHECK(v8::metadata::cf::addExternalFormTable(path, noLineDraft, &noLineResult, &error));
    CHECK_EQ(noLineResult.name, u"МояТаблица");
    CHECK_EQ(noLineResult.columns.size(), std::size_t{2});

    CHECK(!v8::metadata::cf::addExternalFormTable(path, tableOnForm, nullptr, &error));
    CHECK(!error.empty());
    v8::metadata::cf::ExternalFormTableDraft missingSection;
    missingSection.form = u"Форма";
    missingSection.tabularSection = u"НетТакойТЧ";
    CHECK(!v8::metadata::cf::addExternalFormTable(path, missingSection, nullptr, &error));
    v8::metadata::cf::ExternalFormTableDraft missingForm;
    missingForm.form = u"НетТакойФормы";
    missingForm.tabularSection = u"Строки";
    CHECK(!v8::metadata::cf::addExternalFormTable(path, missingForm, nullptr, &error));

    const auto reader = v8::metadata::cf::Reader::open(path, &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        v8::metadata::cf::Object* object = onlyObject(reader->configuration());
        CHECK(object != nullptr);
        if (object != nullptr) {
            CHECK(reader->loadSections(*object));
            const v8::metadata::cf::Section* forms =
                object->section(v8::metadata::cf::SectionKind::Forms);
            CHECK(forms != nullptr && forms->entries.size() == 2);
            if (forms != nullptr && forms->entries.size() == 2) {
                std::vector<std::uint8_t> payload;
                CHECK(reader->readElementPayload(formInfo.uuid + u".0", &payload, &error));
                v8::form::Form form;
                CHECK(v8::form::parseForm(payload, &form, &error));
                CHECK_EQ(form.items.size(), std::size_t{3});
                if (form.items.size() == 3) {
                    CHECK(form.items[0].type == v8::form::ItemType::AutoCommandBar);
                    CHECK(form.items[1].type == v8::form::ItemType::Table);
                    CHECK_EQ(form.items[1].name, u"Строки");
                    CHECK_EQ(form.items[1].title, u"Строки таблицы");
                    const std::u16string tablePath = u"Объект." + tableInfo.uuid;
                    CHECK_EQ(form.items[1].dataPath, tablePath);
                    std::size_t fields = 0;
                    for (const v8::form::Item& child : form.items[1].children) {
                        if (child.type != v8::form::ItemType::Field) {
                            continue;
                        }
                        ++fields;
                        if (child.name == u"СтрокиНомерСтроки") {
                            CHECK(child.dataPath.ends_with(u".-2"));
                        } else if (child.name == u"СтрокиКоличество") {
                            CHECK_EQ(child.dataPath, tablePath + u"." + quantityInfo.uuid);
                        } else if (child.name == u"СтрокиТовар") {
                            CHECK_EQ(child.dataPath, tablePath + u"." + productInfo.uuid);
                        }
                    }
                    CHECK_EQ(fields, std::size_t{3});
                    CHECK(form.items[2].type == v8::form::ItemType::Group);
                    CHECK_EQ(form.items[2].name, u"Основная");
                }

                CHECK(reader->readElementPayload(secondFormInfo.uuid + u".0", &payload,
                                                 &error));
                v8::form::Form secondForm;
                CHECK(v8::form::parseForm(payload, &secondForm, &error));
                const v8::form::Item* secondTable =
                    secondForm.items.size() > 1 ? &secondForm.items[1] : nullptr;
                CHECK(secondTable != nullptr &&
                      secondTable->type == v8::form::ItemType::Table);
                if (secondTable != nullptr) {
                    CHECK_EQ(secondTable->name, u"МояТаблица");
                    CHECK_EQ(secondTable->title, u"Строки заказа");
                    std::size_t fields = 0;
                    for (const v8::form::Item& child : secondTable->children) {
                        fields += child.type == v8::form::ItemType::Field ? 1 : 0;
                    }
                    CHECK_EQ(fields, std::size_t{2});
                }
            }
        }
        std::vector<std::uint8_t> copyPayload;
        CHECK(reader->readElementPayload(u"copyinfo", &copyPayload, &error));
        const std::optional<std::u16string> copyText =
            v8::metadata::cf::decodeText(copyPayload);
        CHECK(copyText.has_value());
        if (copyText.has_value()) {
            CHECK(copyText->find(tableInfo.uuid) != std::u16string::npos);
            CHECK(copyText->find(quantityInfo.uuid) != std::u16string::npos);
            CHECK(copyText->find(productInfo.uuid) != std::u16string::npos);
            CHECK(copyText->find(u"5c475467-b184-4389-bf26-974ed60fb64f") !=
                  std::u16string::npos);
        }
    }
    removeExternalTestFile(path);
}

V8_TEST(external_form_field_sources_roundtrip) {
    const std::filesystem::path path = externalTestPath("v8_external_field_sources_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ПоляОбработки", u"", u"", nullptr,
        &error));

    v8::metadata::cf::ExternalAttributeDraft priceDraft;
    priceDraft.name = u"Цена";
    priceDraft.synonym = u"Цена за единицу";
    priceDraft.kind = v8::metadata::cf::ExternalValueKind::Number;
    priceDraft.digits = 12;
    priceDraft.fraction = 2;
    v8::metadata::cf::ExternalAttributeInfo priceInfo;
    CHECK(v8::metadata::cf::addExternalAttribute(path, priceDraft, &priceInfo, &error));

    v8::metadata::cf::ExternalTabularSectionDraft tableDraft;
    tableDraft.name = u"Строки";
    v8::metadata::cf::ExternalTabularSectionInfo tableInfo;
    CHECK(v8::metadata::cf::addExternalTabularSection(path, tableDraft, &tableInfo, &error));
    v8::metadata::cf::ExternalTabularAttributeDraft quantityDraft;
    quantityDraft.tabular = u"Строки";
    quantityDraft.name = u"Количество";
    quantityDraft.synonym = u"Кол-во";
    quantityDraft.kind = v8::metadata::cf::ExternalValueKind::Number;
    quantityDraft.digits = 10;
    quantityDraft.fraction = 2;
    v8::metadata::cf::ExternalAttributeInfo quantityInfo;
    CHECK(v8::metadata::cf::addExternalTabularAttribute(path, quantityDraft, &quantityInfo,
                                                        &error));

    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    v8::metadata::cf::ExternalFormInfo formInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));

    v8::metadata::cf::ExternalFormFieldDraft priceField;
    priceField.form = u"Форма";
    priceField.attribute = u"Цена";
    priceField.source = v8::metadata::cf::ExternalFormFieldSource::ObjectAttribute;
    v8::metadata::cf::ExternalFormFieldInfo priceFieldInfo;
    CHECK(v8::metadata::cf::addExternalFormField(path, priceField, &priceFieldInfo, &error));
    CHECK_EQ(priceFieldInfo.name, u"ПолеЦена");
    CHECK_EQ(priceFieldInfo.title, u"Цена за единицу");
    CHECK(priceFieldInfo.source ==
          v8::metadata::cf::ExternalFormFieldSource::ObjectAttribute);

    v8::metadata::cf::ExternalFormFieldDraft columnField;
    columnField.form = u"Форма";
    columnField.tabular = u"Строки";
    columnField.attribute = u"Количество";
    columnField.source = v8::metadata::cf::ExternalFormFieldSource::TabularColumn;
    columnField.name = u"КоличествоПоле";
    columnField.title = u"Сколько";
    v8::metadata::cf::ExternalFormFieldInfo columnFieldInfo;
    CHECK(v8::metadata::cf::addExternalFormField(path, columnField, &columnFieldInfo, &error));
    CHECK_EQ(columnFieldInfo.name, u"КоличествоПоле");
    CHECK_EQ(columnFieldInfo.title, u"Сколько");
    CHECK_EQ(columnFieldInfo.tabular, u"Строки");

    v8::metadata::cf::ExternalFormFieldDraft missingObjectAttribute;
    missingObjectAttribute.form = u"Форма";
    missingObjectAttribute.attribute = u"НетРеквизита";
    missingObjectAttribute.source =
        v8::metadata::cf::ExternalFormFieldSource::ObjectAttribute;
    CHECK(!v8::metadata::cf::addExternalFormField(path, missingObjectAttribute, nullptr,
                                                  &error));
    CHECK(!error.empty());
    v8::metadata::cf::ExternalFormFieldDraft missingColumn;
    missingColumn.form = u"Форма";
    missingColumn.tabular = u"Строки";
    missingColumn.attribute = u"НетКолонки";
    missingColumn.source = v8::metadata::cf::ExternalFormFieldSource::TabularColumn;
    CHECK(!v8::metadata::cf::addExternalFormField(path, missingColumn, nullptr, &error));
    CHECK(!error.empty());
    v8::metadata::cf::ExternalFormFieldDraft missingSection;
    missingSection.form = u"Форма";
    missingSection.tabular = u"НетТЧ";
    missingSection.attribute = u"Количество";
    missingSection.source = v8::metadata::cf::ExternalFormFieldSource::TabularColumn;
    CHECK(!v8::metadata::cf::addExternalFormField(path, missingSection, nullptr, &error));
    CHECK(!error.empty());

    const auto reader = v8::metadata::cf::Reader::open(path, &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        std::vector<std::uint8_t> payload;
        CHECK(reader->readElementPayload(formInfo.uuid + u".0", &payload, &error));
        v8::form::Form form;
        CHECK(v8::form::parseForm(payload, &form, &error));
        const v8::form::Item* price = nullptr;
        const v8::form::Item* column = nullptr;
        for (const v8::form::Item& item : form.items) {
            if (item.name == u"ПолеЦена") {
                price = &item;
            } else if (item.name == u"КоличествоПоле") {
                column = &item;
            }
        }
        CHECK(price != nullptr && price->type == v8::form::ItemType::Field);
        CHECK(column != nullptr && column->type == v8::form::ItemType::Field);
        if (price != nullptr) {
            CHECK_EQ(price->dataPath, u"Объект." + priceInfo.uuid);
            CHECK_EQ(price->title, u"Цена за единицу");
        }
        if (column != nullptr) {
            CHECK_EQ(column->dataPath,
                     u"Объект." + tableInfo.uuid + u"." + quantityInfo.uuid);
            CHECK_EQ(column->title, u"Сколько");
        }
        std::vector<std::uint8_t> copyPayload;
        CHECK(reader->readElementPayload(u"copyinfo", &copyPayload, &error));
        const std::optional<std::u16string> copyText =
            v8::metadata::cf::decodeText(copyPayload);
        CHECK(copyText.has_value());
        if (copyText.has_value()) {
            CHECK(copyText->find(priceInfo.uuid) != std::u16string::npos);
            CHECK(copyText->find(tableInfo.uuid) != std::u16string::npos);
            CHECK(copyText->find(quantityInfo.uuid) != std::u16string::npos);
        }
    }
    removeExternalTestFile(path);
}

V8_TEST(external_form_attribute_edit_preserves_record) {
    const std::filesystem::path path = externalTestPath("v8_external_form_attr_edit_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ФорменнаяОбработка2", u"", u"",
        nullptr, &error));
    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    v8::metadata::cf::ExternalFormInfo formInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));

    const std::u16string guid1 = u"11111111-2222-3333-4444-555555555555";
    const std::u16string guid2 = u"22222222-3333-4444-8555-666666666666";

    std::vector<v8::metadata::cf::ExternalFormAttributeInfo> attributes;
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &attributes, &error));
    CHECK_EQ(attributes.size(), std::size_t{1});
    if (attributes.size() == 1) {
        CHECK_EQ(attributes[0].name, u"Объект");
        CHECK_EQ(attributes[0].id, std::uint32_t{1});
        CHECK(attributes[0].kind == v8::metadata::cf::ExternalValueKind::Reference);
        CHECK_EQ(attributes[0].typeText, u"Ссылка");
    }

    std::u16string initialObjectFields;
    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* record = findFormAttributeRecord(*root, u"Объект");
            CHECK(record != nullptr);
            if (record != nullptr) {
                initialObjectFields = serializedFieldsFrom(*record, 6);
            }
        }
    }

    v8::metadata::cf::ExternalFormAttributeDraft stringDraft;
    stringDraft.form = u"Форма";
    stringDraft.name = u"Заголовок";
    stringDraft.synonym = u"Заголовок отчёта";
    stringDraft.kind = v8::metadata::cf::ExternalValueKind::String;
    stringDraft.length = 40;
    v8::metadata::cf::ExternalFormAttributeInfo stringInfo;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, stringDraft, &stringInfo, &error));
    CHECK_EQ(stringInfo.id, std::uint32_t{2});
    CHECK_EQ(stringInfo.typeText, u"Строка(40)");

    v8::metadata::cf::ExternalFormAttributeDraft numberDraft;
    numberDraft.form = u"Форма";
    numberDraft.name = u"Количество";
    numberDraft.kind = v8::metadata::cf::ExternalValueKind::Number;
    numberDraft.digits = 12;
    numberDraft.fraction = 3;
    v8::metadata::cf::ExternalFormAttributeInfo numberInfo;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, numberDraft, &numberInfo, &error));
    CHECK_EQ(numberInfo.id, std::uint32_t{3});
    CHECK_EQ(numberInfo.typeText, u"Число(12,3)");

    v8::metadata::cf::ExternalFormAttributeDraft boolDraft;
    boolDraft.form = u"Форма";
    boolDraft.name = u"Печатать";
    boolDraft.synonym = u"Печатать сразу";
    boolDraft.kind = v8::metadata::cf::ExternalValueKind::Boolean;
    v8::metadata::cf::ExternalFormAttributeInfo boolInfo;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, boolDraft, &boolInfo, &error));
    CHECK_EQ(boolInfo.id, std::uint32_t{4});

    v8::metadata::cf::ExternalFormAttributeDraft dateDraft;
    dateDraft.form = u"Форма";
    dateDraft.name = u"ДатаНачала";
    dateDraft.kind = v8::metadata::cf::ExternalValueKind::Date;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, dateDraft, nullptr, &error));

    attributes.clear();
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &attributes, &error));
    CHECK_EQ(attributes.size(), std::size_t{5});
    if (attributes.size() == 5) {
        CHECK_EQ(attributes[0].name, u"Объект");
        CHECK_EQ(attributes[0].id, std::uint32_t{1});
        CHECK_EQ(attributes[1].name, u"Заголовок");
        CHECK_EQ(attributes[1].id, std::uint32_t{2});
        CHECK(attributes[1].kind == v8::metadata::cf::ExternalValueKind::String);
        CHECK_EQ(attributes[1].length, std::uint32_t{40});
        CHECK_EQ(attributes[1].synonym, u"Заголовок отчёта");
        CHECK_EQ(attributes[2].name, u"Количество");
        CHECK_EQ(attributes[2].id, std::uint32_t{3});
        CHECK(attributes[2].kind == v8::metadata::cf::ExternalValueKind::Number);
        CHECK_EQ(attributes[2].digits, std::uint32_t{12});
        CHECK_EQ(attributes[2].fraction, std::uint32_t{3});
        CHECK_EQ(attributes[3].name, u"Печатать");
        CHECK_EQ(attributes[3].id, std::uint32_t{4});
        CHECK(attributes[3].kind == v8::metadata::cf::ExternalValueKind::Boolean);
        CHECK_EQ(attributes[3].synonym, u"Печатать сразу");
        CHECK_EQ(attributes[4].name, u"ДатаНачала");
        CHECK_EQ(attributes[4].id, std::uint32_t{5});
        CHECK(attributes[4].kind == v8::metadata::cf::ExternalValueKind::Date);
        CHECK_EQ(attributes[4].typeText, u"Дата");
    }

    std::u16string numberFieldsBefore;
    std::size_t numberChildrenBefore = 0;
    std::u16string boolFieldsBefore;
    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* numberRecord =
                findFormAttributeRecord(*root, u"Количество");
            CHECK(numberRecord != nullptr);
            if (numberRecord != nullptr) {
                numberFieldsBefore = serializedFieldsFrom(*numberRecord, 6);
                numberChildrenBefore = numberRecord->children.size();
            }
            const v8::metadata::cf::TextNode* boolRecord =
                findFormAttributeRecord(*root, u"Печатать");
            CHECK(boolRecord != nullptr);
            if (boolRecord != nullptr) {
                boolFieldsBefore = serializedFieldsFrom(*boolRecord, 6);
            }
        }
    }

    v8::metadata::cf::ExternalFormAttributeUpdate numberUpdate;
    numberUpdate.form = u"Форма";
    numberUpdate.name = u"Количество";
    numberUpdate.newName = u"Кол";
    numberUpdate.synonym = u"Кол-во";
    numberUpdate.kind = v8::metadata::cf::ExternalValueKind::Number;
    numberUpdate.digits = 10;
    numberUpdate.fraction = 2;
    v8::metadata::cf::ExternalFormAttributeInfo updated;
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, numberUpdate, &updated, &error));
    CHECK_EQ(updated.id, std::uint32_t{3});
    CHECK_EQ(updated.name, u"Кол");
    CHECK_EQ(updated.synonym, u"Кол-во");
    CHECK(updated.kind == v8::metadata::cf::ExternalValueKind::Number);
    CHECK_EQ(updated.digits, std::uint32_t{10});
    CHECK_EQ(updated.fraction, std::uint32_t{2});
    CHECK_EQ(updated.typeText, u"Число(10,2)");

    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* record = findFormAttributeRecord(*root, u"Кол");
            CHECK(record != nullptr);
            if (record != nullptr) {
                CHECK_EQ(record->children.size(), numberChildrenBefore);
                CHECK_EQ(serializedFieldsFrom(*record, 6), numberFieldsBefore);
                CHECK(record->children[1].isList() &&
                      record->children[1].children[0].toInteger() == 3);
                const v8::metadata::cf::TextNode* pattern = formAttributePatternNode(*record);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    CHECK_EQ(patternFirstTag(*pattern), u"N");
                    CHECK_EQ(pattern->children.size(), std::size_t{2});
                    if (pattern->children.size() == 2 && pattern->children[1].isList() &&
                        pattern->children[1].children.size() >= 3) {
                        CHECK_EQ(pattern->children[1].children[1].toInteger(), 10);
                        CHECK_EQ(pattern->children[1].children[2].toInteger(), 2);
                    }
                }
            }
        }
    }

    v8::metadata::cf::ExternalFormAttributeUpdate clearTitle;
    clearTitle.form = u"Форма";
    clearTitle.name = u"Печатать";
    clearTitle.synonym = u"";
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, clearTitle, &updated, &error));
    CHECK(updated.synonym.empty());
    CHECK_EQ(updated.id, std::uint32_t{4});
    CHECK(updated.kind == v8::metadata::cf::ExternalValueKind::Boolean);
    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* record = findFormAttributeRecord(*root, u"Печатать");
            CHECK(record != nullptr);
            if (record != nullptr) {
                CHECK_EQ(serializedFieldsFrom(*record, 6), boolFieldsBefore);
                CHECK(record->children[4].isList() && record->children[4].children.size() == 2);
                if (record->children[4].isList() && record->children[4].children.size() == 2) {
                    CHECK_EQ(record->children[4].children[0].scalar(), u"1");
                    CHECK_EQ(record->children[4].children[1].scalar(), u"0");
                }
            }
        }
    }

    v8::metadata::cf::ExternalFormAttributeUpdate makeReference;
    makeReference.form = u"Форма";
    makeReference.name = u"Заголовок";
    makeReference.kind = v8::metadata::cf::ExternalValueKind::Reference;
    makeReference.referenceTypes = {guid1, guid2};
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, makeReference, &updated, &error));
    CHECK(updated.kind == v8::metadata::cf::ExternalValueKind::Reference);
    CHECK_EQ(updated.typeText, u"Ссылка");
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{2});
    if (updated.referenceTypes.size() == 2) {
        CHECK_EQ(updated.referenceTypes[0], guid1);
        CHECK_EQ(updated.referenceTypes[1], guid2);
    }
    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* record = findFormAttributeRecord(*root, u"Заголовок");
            CHECK(record != nullptr);
            if (record != nullptr) {
                const v8::metadata::cf::TextNode* pattern = formAttributePatternNode(*record);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    CHECK_EQ(patternFirstTag(*pattern), u"#");
                    CHECK_EQ(patternReferenceGuids(*pattern).size(), std::size_t{2});
                }
            }
        }
    }

    v8::metadata::cf::ExternalFormAttributeUpdate backToString;
    backToString.form = u"Форма";
    backToString.name = u"Заголовок";
    backToString.kind = v8::metadata::cf::ExternalValueKind::String;
    backToString.length = 15;
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, backToString, &updated, &error));
    CHECK(updated.kind == v8::metadata::cf::ExternalValueKind::String);
    CHECK_EQ(updated.typeText, u"Строка(15)");
    CHECK(updated.referenceTypes.empty());

    v8::metadata::cf::ExternalFormAttributeUpdate badNumberDigits;
    badNumberDigits.form = u"Форма";
    badNumberDigits.name = u"Кол";
    badNumberDigits.digits = 0;
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, badNumberDigits, nullptr, &error));
    CHECK(!error.empty());
    v8::metadata::cf::ExternalFormAttributeUpdate badNumberFraction;
    badNumberFraction.form = u"Форма";
    badNumberFraction.name = u"Кол";
    badNumberFraction.digits = 2;
    badNumberFraction.fraction = 3;
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, badNumberFraction, nullptr,
                                                         &error));
    CHECK(!error.empty());
    v8::metadata::cf::ExternalFormAttributeUpdate duplicateRename;
    duplicateRename.form = u"Форма";
    duplicateRename.name = u"ДатаНачала";
    duplicateRename.newName = u"Кол";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, duplicateRename, nullptr, &error));
    CHECK(!error.empty());
    v8::metadata::cf::ExternalFormAttributeUpdate badRename;
    badRename.form = u"Форма";
    badRename.name = u"Кол";
    badRename.newName = u"1ПлохоеИмя";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, badRename, nullptr, &error));
    CHECK(!error.empty());

    v8::metadata::cf::ExternalFormAttributeUpdate objectUpdate;
    objectUpdate.form = u"Форма";
    objectUpdate.name = u"Объект";
    objectUpdate.synonym = u"Данные";
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, objectUpdate, &updated, &error));
    CHECK_EQ(updated.id, std::uint32_t{1});
    CHECK(updated.kind == v8::metadata::cf::ExternalValueKind::Reference);
    CHECK_EQ(updated.typeText, u"Ссылка");
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{1});
    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* record = findFormAttributeRecord(*root, u"Объект");
            CHECK(record != nullptr);
            if (record != nullptr) {
                CHECK_EQ(serializedFieldsFrom(*record, 6), initialObjectFields);
                const v8::metadata::cf::TextNode* pattern = formAttributePatternNode(*record);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    CHECK_EQ(patternReferenceGuids(*pattern).size(), std::size_t{1});
                }
            }
        }
    }

    CHECK(v8::metadata::cf::removeExternalFormAttribute(path, u"Форма", u"Кол", &error));
    attributes.clear();
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &attributes, &error));
    CHECK_EQ(attributes.size(), std::size_t{4});
    if (attributes.size() == 4) {
        CHECK_EQ(attributes[0].name, u"Объект");
        CHECK_EQ(attributes[0].id, std::uint32_t{1});
        CHECK_EQ(attributes[1].name, u"Заголовок");
        CHECK_EQ(attributes[1].id, std::uint32_t{2});
        CHECK_EQ(attributes[2].name, u"Печатать");
        CHECK_EQ(attributes[2].id, std::uint32_t{4});
        CHECK_EQ(attributes[3].name, u"ДатаНачала");
        CHECK_EQ(attributes[3].id, std::uint32_t{5});
    }
    error.clear();
    CHECK(!v8::metadata::cf::removeExternalFormAttribute(path, u"Форма", u"Кол", &error));
    CHECK(!error.empty());
    removeExternalTestFile(path);
}

V8_TEST(external_reference_fill_value_roundtrip) {
    const std::filesystem::path path = externalTestPath("v8_external_reference_fill_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ЗаполнениеРеквизитов", u"", u"",
        nullptr, &error));

    const std::u16string guid1 = u"11111111-2222-3333-4444-555555555555";
    const std::u16string guid2 = u"22222222-3333-4444-8555-666666666666";
    const std::u16string guid3 = u"33333333-4444-4555-8666-777777777777";

    auto addObject = [&](const std::u16string& name, v8::metadata::cf::ExternalValueKind kind,
                         std::uint32_t length, std::uint32_t digits, std::uint32_t fraction,
                         std::vector<std::u16string> referenceTypes) {
        v8::metadata::cf::ExternalAttributeDraft draft;
        draft.name = name;
        draft.kind = kind;
        draft.length = length;
        draft.digits = digits;
        draft.fraction = fraction;
        draft.referenceTypes = std::move(referenceTypes);
        CHECK(v8::metadata::cf::addExternalAttribute(path, draft, nullptr, &error));
    };
    addObject(u"ОбъектСтрока", v8::metadata::cf::ExternalValueKind::String, 10, 10, 2, {});
    addObject(u"ОбъектЧисло", v8::metadata::cf::ExternalValueKind::Number, 20, 10, 2, {});
    addObject(u"ОбъектБулево", v8::metadata::cf::ExternalValueKind::Boolean, 20, 10, 2, {});
    addObject(u"ОбъектДата", v8::metadata::cf::ExternalValueKind::Date, 20, 10, 2, {});
    addObject(u"ОбъектСсылка", v8::metadata::cf::ExternalValueKind::Reference, 20, 10, 2,
              {guid1});
    addObject(u"ОбъектСоставная", v8::metadata::cf::ExternalValueKind::Reference, 20, 10, 2,
              {guid1, guid2});

    v8::metadata::cf::ExternalTabularSectionDraft tableDraft;
    tableDraft.name = u"ТЧ";
    CHECK(v8::metadata::cf::addExternalTabularSection(path, tableDraft, nullptr, &error));

    auto addColumn = [&](const std::u16string& name, v8::metadata::cf::ExternalValueKind kind,
                         std::uint32_t length, std::uint32_t digits, std::uint32_t fraction,
                         std::vector<std::u16string> referenceTypes) {
        v8::metadata::cf::ExternalTabularAttributeDraft draft;
        draft.tabular = u"ТЧ";
        draft.name = name;
        draft.kind = kind;
        draft.length = length;
        draft.digits = digits;
        draft.fraction = fraction;
        draft.referenceTypes = std::move(referenceTypes);
        CHECK(v8::metadata::cf::addExternalTabularAttribute(path, draft, nullptr, &error));
    };
    addColumn(u"КолСтрока", v8::metadata::cf::ExternalValueKind::String, 10, 10, 2, {});
    addColumn(u"КолЧисло", v8::metadata::cf::ExternalValueKind::Number, 20, 10, 2, {});
    addColumn(u"КолБулево", v8::metadata::cf::ExternalValueKind::Boolean, 20, 10, 2, {});
    addColumn(u"КолДата", v8::metadata::cf::ExternalValueKind::Date, 20, 10, 2, {});
    addColumn(u"КолСсылка", v8::metadata::cf::ExternalValueKind::Reference, 20, 10, 2, {guid1});
    addColumn(u"КолСоставная", v8::metadata::cf::ExternalValueKind::Reference, 20, 10, 2,
              {guid1, guid2});

    auto checkFill = [&](const v8::metadata::cf::ExternalObjectInfo& objectInfo,
                         const std::u16string& name, bool undefined) {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, objectInfo.rootUuid);
        CHECK(root.has_value());
        if (!root.has_value()) {
            return;
        }
        const v8::metadata::cf::TextNode* record = findAttributeRecord(*root, name);
        CHECK(record != nullptr);
        if (record == nullptr) {
            return;
        }
        if (undefined) {
            CHECK(isUndefinedFillValue(*record));
        } else {
            CHECK(isEmptyStringFillValue(*record));
        }
    };

    v8::metadata::cf::ExternalObjectInfo objectInfo;
    CHECK(v8::metadata::cf::readExternalObject(path, &objectInfo, &error));
    CHECK_EQ(objectInfo.attributes.size(), std::size_t{6});
    CHECK_EQ(objectInfo.tabularSections.size(), std::size_t{1});
    if (objectInfo.tabularSections.size() == 1) {
        CHECK_EQ(objectInfo.tabularSections[0].attributes.size(), std::size_t{6});
    }

    // Object attributes: the empty-string fill value for primitives and a
    // single reference; undefined for a composite reference (ADR-0047).
    checkFill(objectInfo, u"ОбъектСтрока", false);
    checkFill(objectInfo, u"ОбъектЧисло", false);
    checkFill(objectInfo, u"ОбъектБулево", false);
    checkFill(objectInfo, u"ОбъектДата", false);
    checkFill(objectInfo, u"ОбъектСсылка", false);
    checkFill(objectInfo, u"ОбъектСоставная", true);
    // Tabular columns: the empty-string fill value for strings, undefined for
    // numbers/dates/booleans and references.
    checkFill(objectInfo, u"КолСтрока", false);
    checkFill(objectInfo, u"КолЧисло", true);
    checkFill(objectInfo, u"КолБулево", true);
    checkFill(objectInfo, u"КолДата", true);
    checkFill(objectInfo, u"КолСсылка", true);
    checkFill(objectInfo, u"КолСоставная", true);

    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, objectInfo.rootUuid);
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* single = findAttributeRecord(*root, u"ОбъектСсылка");
            CHECK(single != nullptr);
            if (single != nullptr) {
                const v8::metadata::cf::TextNode* pattern = attributePatternNode(*single);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    CHECK_EQ(patternFirstTag(*pattern), u"#");
                    CHECK_EQ(pattern->children.size(), std::size_t{2});
                    CHECK(patternReferenceGuids(*pattern).size() == 1);
                    if (patternReferenceGuids(*pattern).size() == 1) {
                        CHECK_EQ(patternReferenceGuids(*pattern)[0], guid1);
                    }
                }
            }
            const v8::metadata::cf::TextNode* composite =
                findAttributeRecord(*root, u"ОбъектСоставная");
            CHECK(composite != nullptr);
            if (composite != nullptr) {
                const v8::metadata::cf::TextNode* pattern = attributePatternNode(*composite);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    CHECK_EQ(patternFirstTag(*pattern), u"#");
                    CHECK_EQ(pattern->children.size(), std::size_t{3});
                    const std::vector<std::u16string> guids = patternReferenceGuids(*pattern);
                    CHECK_EQ(guids.size(), std::size_t{2});
                    if (guids.size() == 2) {
                        CHECK_EQ(guids[0], guid1);
                        CHECK_EQ(guids[1], guid2);
                    }
                }
            }
        }
    }

    // Editing the type keeps the stored fill value: a single reference that
    // becomes composite keeps {"S",""}, a composite reference keeps {"U"}.
    v8::metadata::cf::ExternalAttributeUpdate singleUpdate;
    singleUpdate.name = u"ОбъектСсылка";
    singleUpdate.referenceTypes = {guid2, guid3};
    v8::metadata::cf::ExternalAttributeInfo updated;
    CHECK(v8::metadata::cf::updateExternalAttribute(path, singleUpdate, &updated, &error));
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{2});
    if (updated.referenceTypes.size() == 2) {
        CHECK_EQ(updated.referenceTypes[0], guid2);
        CHECK_EQ(updated.referenceTypes[1], guid3);
    }
    checkFill(objectInfo, u"ОбъектСсылка", false);

    v8::metadata::cf::ExternalAttributeUpdate compositeUpdate;
    compositeUpdate.name = u"ОбъектСоставная";
    compositeUpdate.referenceTypes = {guid3};
    CHECK(v8::metadata::cf::updateExternalAttribute(path, compositeUpdate, &updated, &error));
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{1});
    checkFill(objectInfo, u"ОбъектСоставная", true);

    v8::metadata::cf::ExternalTabularAttributeUpdate columnUpdate;
    columnUpdate.tabular = u"ТЧ";
    columnUpdate.name = u"КолСсылка";
    columnUpdate.referenceTypes = {guid2, guid3};
    CHECK(v8::metadata::cf::updateExternalTabularAttribute(path, columnUpdate, &updated, &error));
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{2});
    checkFill(objectInfo, u"КолСсылка", true);

    v8::metadata::cf::ExternalTabularAttributeUpdate stringColumnUpdate;
    stringColumnUpdate.tabular = u"ТЧ";
    stringColumnUpdate.name = u"КолСтрока";
    stringColumnUpdate.length = 25;
    CHECK(v8::metadata::cf::updateExternalTabularAttribute(path, stringColumnUpdate, &updated,
                                                           &error));
    CHECK_EQ(updated.typeText, u"Строка(25)");
    checkFill(objectInfo, u"КолСтрока", false);

    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, objectInfo.rootUuid);
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* single = findAttributeRecord(*root, u"ОбъектСсылка");
            CHECK(single != nullptr);
            if (single != nullptr) {
                const v8::metadata::cf::TextNode* pattern = attributePatternNode(*single);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    const std::vector<std::u16string> guids = patternReferenceGuids(*pattern);
                    CHECK_EQ(guids.size(), std::size_t{2});
                    if (guids.size() == 2) {
                        CHECK_EQ(guids[0], guid2);
                        CHECK_EQ(guids[1], guid3);
                    }
                }
            }
            const v8::metadata::cf::TextNode* column = findAttributeRecord(*root, u"КолСсылка");
            CHECK(column != nullptr);
            if (column != nullptr) {
                const v8::metadata::cf::TextNode* pattern = attributePatternNode(*column);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    CHECK_EQ(patternFirstTag(*pattern), u"#");
                    CHECK_EQ(patternReferenceGuids(*pattern).size(), std::size_t{2});
                }
            }
        }
    }
    removeExternalTestFile(path);
}

V8_TEST(external_binary_template_roundtrip) {
    const std::filesystem::path path = externalTestPath("v8_external_binary_template_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ДвоичныеМакеты", u"", u"",
        nullptr, &error));
    CHECK_EQ(v8::metadata::cf::externalTemplateKindName(
                 v8::metadata::cf::ExternalTemplateKind::BinaryData),
             u"BinaryData");

    const std::vector<std::uint8_t> binaryBytes = {0x00, 0x01, 0x02, 0xFF,
                                                   0xFE, 0x80, 0x41, 0x42};
    v8::metadata::cf::ExternalTemplateDraft binaryDraft;
    binaryDraft.name = u"Двоичные";
    binaryDraft.kind = v8::metadata::cf::ExternalTemplateKind::BinaryData;
    binaryDraft.body = binaryBytes;
    v8::metadata::cf::ExternalTemplateInfo binaryInfo;
    CHECK(v8::metadata::cf::addExternalTemplate(path, binaryDraft, &binaryInfo, &error));
    CHECK(binaryInfo.kind == v8::metadata::cf::ExternalTemplateKind::BinaryData);

    {
        const std::optional<v8::metadata::cf::TextNode> descriptor =
            externalElementNode(path, binaryInfo.uuid);
        CHECK(descriptor.has_value());
        if (descriptor.has_value() && descriptor->isList() && descriptor->children.size() >= 2 &&
            descriptor->children[1].isList() && descriptor->children[1].children.size() >= 2) {
            CHECK_EQ(descriptor->children[1].children[1].toInteger(), std::int64_t{1});
        } else {
            CHECK(false);
        }
    }
    {
        const std::vector<std::uint8_t> payload =
            externalElementPayload(path, binaryInfo.uuid + u".0");
        CHECK(payload.size() >= 3);
        if (payload.size() >= 3) {
            CHECK_EQ(payload[0], std::uint8_t{0xEF});
            CHECK_EQ(payload[1], std::uint8_t{0xBB});
            CHECK_EQ(payload[2], std::uint8_t{0xBF});
        }
        const std::optional<std::u16string> text = v8::metadata::cf::decodeText(payload);
        CHECK(text.has_value());
        if (text.has_value()) {
            CHECK_EQ(*text, u"{1,\r\n{#base64:AAEC//6AQUI=}\r\n}");
        }
    }

    std::vector<std::uint8_t> largeBytes;
    for (int i = 0; i < 100; ++i) {
        largeBytes.push_back(static_cast<std::uint8_t>(i));
    }
    v8::metadata::cf::ExternalTemplateDraft largeDraft;
    largeDraft.name = u"Большой";
    largeDraft.kind = v8::metadata::cf::ExternalTemplateKind::BinaryData;
    largeDraft.body = largeBytes;
    v8::metadata::cf::ExternalTemplateInfo largeInfo;
    CHECK(v8::metadata::cf::addExternalTemplate(path, largeDraft, &largeInfo, &error));
    const std::vector<std::uint8_t> largePayload =
        externalElementPayload(path, largeInfo.uuid + u".0");
    const std::optional<std::u16string> largeText =
        v8::metadata::cf::decodeText(largePayload);
    CHECK(largeText.has_value());
    if (largeText.has_value()) {
        const std::u16string prefix = u"{1,\r\n{#base64:";
        const std::u16string suffix = u"}\r\n}";
        CHECK(largeText->starts_with(prefix));
        CHECK(largeText->ends_with(suffix));
        if (largeText->starts_with(prefix) && largeText->ends_with(suffix)) {
            const std::u16string body =
                largeText->substr(prefix.size(), largeText->size() - prefix.size() - suffix.size());
            std::vector<std::u16string> lines;
            std::size_t start = 0;
            while (true) {
                const std::size_t separator = body.find(u"\r\r\n", start);
                if (separator == std::u16string::npos) {
                    lines.push_back(body.substr(start));
                    break;
                }
                lines.push_back(body.substr(start, separator - start));
                start = separator + 3;
            }
            CHECK_EQ(lines.size(), std::size_t{3});
            if (lines.size() == 3) {
                CHECK_EQ(lines[0].size(), std::size_t{64});
                CHECK_EQ(lines[1].size(), std::size_t{64});
                CHECK_EQ(lines[2].size(), std::size_t{8});
            }
            std::u16string joined;
            for (const std::u16string& line : lines) {
                for (const char16_t ch : line) {
                    CHECK(ch != u'\r' && ch != u'\n');
                }
                joined += line;
            }
            CHECK(testDecodeBase64(joined) == largeBytes);
        }
    }

    v8::metadata::cf::ExternalTemplateUpdate binaryUpdate;
    binaryUpdate.name = u"Двоичные";
    binaryUpdate.synonym = u"Двоичный макет";
    binaryUpdate.body = std::vector<std::uint8_t>{0xDE, 0xAD, 0xBE, 0xEF, 0x78};
    v8::metadata::cf::ExternalTemplateInfo updatedTemplate;
    CHECK(v8::metadata::cf::updateExternalTemplate(path, binaryUpdate, &updatedTemplate, &error));
    CHECK(updatedTemplate.kind == v8::metadata::cf::ExternalTemplateKind::BinaryData);
    CHECK_EQ(updatedTemplate.synonym, u"Двоичный макет");
    {
        const std::vector<std::uint8_t> payload =
            externalElementPayload(path, binaryInfo.uuid + u".0");
        const std::optional<std::u16string> text = v8::metadata::cf::decodeText(payload);
        CHECK(text.has_value());
        if (text.has_value()) {
            CHECK_EQ(*text, u"{1,\r\n{#base64:3q2+73g=}\r\n}");
        }
    }

    v8::metadata::cf::ExternalTemplateUpdate largeRename;
    largeRename.name = u"Большой";
    largeRename.synonym = u"Большой макет";
    CHECK(v8::metadata::cf::updateExternalTemplate(path, largeRename, nullptr, &error));
    CHECK(externalElementPayload(path, largeInfo.uuid + u".0") == largePayload);

    const std::vector<std::uint8_t> textBody = {'h', 'e', 'l', 'l', 'o'};
    v8::metadata::cf::ExternalTemplateDraft textDraft;
    textDraft.name = u"Текст";
    textDraft.kind = v8::metadata::cf::ExternalTemplateKind::TextDocument;
    textDraft.body = textBody;
    v8::metadata::cf::ExternalTemplateInfo textInfo;
    CHECK(v8::metadata::cf::addExternalTemplate(path, textDraft, &textInfo, &error));
    CHECK(textInfo.kind == v8::metadata::cf::ExternalTemplateKind::TextDocument);
    CHECK(externalElementPayload(path, textInfo.uuid + u".0") == textBody);

    const std::vector<std::uint8_t> newTextBody = {'n', 'e', 'w'};
    v8::metadata::cf::ExternalTemplateUpdate textUpdate;
    textUpdate.name = u"Текст";
    textUpdate.body = newTextBody;
    CHECK(v8::metadata::cf::updateExternalTemplate(path, textUpdate, nullptr, &error));
    CHECK(externalElementPayload(path, textInfo.uuid + u".0") == newTextBody);

    CHECK(v8::metadata::cf::removeExternalTemplate(path, u"Двоичные", &error));
    CHECK(externalElementPayload(path, binaryInfo.uuid + u".0").empty());
    removeExternalTestFile(path);
}

V8_TEST(external_template_all_kinds_and_empty_body) {
    using Kind = v8::metadata::cf::ExternalTemplateKind;
    const std::filesystem::path path =
        externalTestPath("v8_external_template_kinds_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ВсеМакеты", u"", u"", nullptr,
        &error));

    struct Case {
        const char16_t* name;
        Kind kind;
        std::uint64_t code;
        std::vector<std::uint8_t> body;
    };
    const Case cases[] = {
        {u"Табличный", Kind::SpreadsheetDocument, 0, {'m', 'x', 'l'}},
        {u"Двоичные", Kind::BinaryData, 1, {0x00, 0xFF, 0x41}},
        {u"Активный", Kind::ActiveDocument, 2, {'a', 'c', 't'}},
        {u"HTML", Kind::HTMLDocument, 3, {'<', 'h', 't', 'm', 'l', '>'}},
        {u"Текст", Kind::TextDocument, 4, {'t', 'e', 'x', 't'}},
        {u"График", Kind::GraphicalSchema, 5, {'g', 'r', 'a', 'p', 'h'}},
        {u"Схема", Kind::DataCompositionSchema, 6, {}},
    };
    for (const Case& testCase : cases) {
        v8::metadata::cf::ExternalTemplateDraft draft;
        draft.name = testCase.name;
        draft.kind = testCase.kind;
        draft.body = testCase.body;
        v8::metadata::cf::ExternalTemplateInfo info;
        CHECK(v8::metadata::cf::addExternalTemplate(path, draft, &info, &error));
        CHECK(info.kind == testCase.kind);
        CHECK_EQ(info.name, std::u16string(testCase.name));
        const std::optional<v8::metadata::cf::TextNode> descriptor =
            externalElementNode(path, info.uuid);
        CHECK(descriptor.has_value());
        if (descriptor.has_value() && descriptor->isList() &&
            descriptor->children.size() >= 2 && descriptor->children[1].isList() &&
            descriptor->children[1].children.size() >= 2) {
            CHECK_EQ(descriptor->children[1].children[1].toInteger(),
                     static_cast<std::int64_t>(testCase.code));
        } else {
            CHECK(false);
        }
        const std::vector<std::uint8_t> payload =
            externalElementPayload(path, info.uuid + u".0");
        if (testCase.body.empty()) {
            // Пустое тело — допустимый макет без элемента `<uuid>.0`.
            CHECK(payload.empty());
        } else if (testCase.kind == Kind::BinaryData) {
            const std::optional<std::u16string> text =
                v8::metadata::cf::decodeText(payload);
            CHECK(text.has_value());
            if (text.has_value()) {
                CHECK(text->starts_with(u"{1,\r\n{#base64:"));
            }
        } else {
            CHECK(payload == testCase.body);
        }
    }
    removeExternalTestFile(path);
}

V8_TEST(external_template_properties_update_roundtrip) {
    using Kind = v8::metadata::cf::ExternalTemplateKind;
    const std::filesystem::path path = externalTestPath("v8_external_template_properties_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(path,
                                                 v8::metadata::cf::ExternalKind::DataProcessor,
                                                 u"СвойстваМакета", u"", u"", nullptr, &error));

    v8::metadata::cf::ExternalTemplateDraft draft;
    draft.name = u"Печать";
    draft.synonym = u"Старый синоним";
    draft.comment = u"Старый комментарий";
    draft.kind = Kind::TextDocument;
    draft.body = {'t', 'e', 'x', 't'};
    v8::metadata::cf::ExternalTemplateInfo first;
    CHECK(v8::metadata::cf::addExternalTemplate(path, draft, &first, &error));
    const std::vector<std::uint8_t> bodyBefore = externalElementPayload(path, first.uuid + u".0");
    CHECK(bodyBefore == draft.body);

    // Ссылочные разделы читают комментарий из описателя макета: без него
    // диалог свойств не мог бы показать текущий комментарий.
    {
        const auto reader = v8::metadata::cf::Reader::open(path, &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            std::u16string referenceName;
            std::u16string referenceSynonym;
            std::u16string referenceComment;
            CHECK(reader->readReferenceName(first.uuid, &referenceName, &referenceSynonym,
                                            &referenceComment));
            CHECK_EQ(referenceName, u"Печать");
            CHECK_EQ(referenceSynonym, u"Старый синоним");
            CHECK_EQ(referenceComment, u"Старый комментарий");

            v8::metadata::cf::Object* object = onlyObject(reader->configuration());
            CHECK(object != nullptr);
            if (object != nullptr) {
                CHECK(reader->loadSections(*object));
                const v8::metadata::cf::Section* templates =
                    object->section(v8::metadata::cf::SectionKind::Templates);
                CHECK(templates != nullptr);
                if (templates != nullptr && !templates->entries.empty()) {
                    CHECK_EQ(templates->entries[0].name, u"Печать");
                    CHECK_EQ(templates->entries[0].synonym, u"Старый синоним");
                    CHECK_EQ(templates->entries[0].comment, u"Старый комментарий");
                }
            }
        }
    }

    v8::metadata::cf::ExternalTemplateDraft secondDraft;
    secondDraft.name = u"Печать2";
    secondDraft.kind = Kind::TextDocument;
    CHECK(v8::metadata::cf::addExternalTemplate(path, secondDraft, nullptr, &error));

    v8::metadata::cf::ExternalTemplateUpdate duplicate;
    duplicate.name = u"Печать";
    duplicate.newName = u"Печать2";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalTemplate(path, duplicate, nullptr, &error));
    CHECK(error.find(u"уже есть") != std::u16string::npos);

    v8::metadata::cf::ExternalTemplateUpdate update;
    update.name = u"Печать";
    update.newName = u"ПечатьОсновная";
    update.synonym = u"Новый синоним";
    update.comment = u"Новый комментарий";
    v8::metadata::cf::ExternalTemplateInfo changed;
    error.clear();
    CHECK(v8::metadata::cf::updateExternalTemplate(path, update, &changed, &error));
    CHECK_EQ(changed.name, u"ПечатьОсновная");
    CHECK_EQ(changed.synonym, u"Новый синоним");
    CHECK_EQ(changed.comment, u"Новый комментарий");
    CHECK(externalElementPayload(path, first.uuid + u".0") == bodyBefore);

    {
        const auto reader = v8::metadata::cf::Reader::open(path, &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            v8::metadata::cf::Object* object = onlyObject(reader->configuration());
            CHECK(object != nullptr);
            if (object != nullptr) {
                CHECK(reader->loadSections(*object));
                const v8::metadata::cf::Section* templates =
                    object->section(v8::metadata::cf::SectionKind::Templates);
                CHECK(templates != nullptr);
                if (templates != nullptr) {
                    CHECK_EQ(templates->entries.size(), std::size_t{2});
                    for (const v8::metadata::cf::Entry& entry : templates->entries) {
                        if (entry.name == u"ПечатьОсновная") {
                            CHECK_EQ(entry.synonym, u"Новый синоним");
                            CHECK_EQ(entry.comment, u"Новый комментарий");
                        }
                    }
                }
            }
        }
    }

    v8::metadata::cf::ExternalTemplateUpdate clear;
    clear.name = u"ПечатьОсновная";
    clear.synonym = u"";
    clear.comment = u"";
    error.clear();
    CHECK(v8::metadata::cf::updateExternalTemplate(path, clear, &changed, &error));
    CHECK(changed.synonym.empty());
    CHECK(changed.comment.empty());
    CHECK(externalElementPayload(path, first.uuid + u".0") == bodyBefore);

    v8::metadata::cf::ExternalTemplateUpdate noChange;
    noChange.name = u"ПечатьОсновная";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalTemplate(path, noChange, nullptr, &error));
    CHECK(error.find(u"Не указано") != std::u16string::npos);

    v8::metadata::cf::ExternalTemplateUpdate badName;
    badName.name = u"ПечатьОсновная";
    badName.newName = u"1 недопустимое";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalTemplate(path, badName, nullptr, &error));
    CHECK(error.find(u"Недопустимое имя") != std::u16string::npos);

    v8::metadata::cf::ExternalTemplateUpdate absent;
    absent.name = u"НетТакогоМакета";
    absent.comment = u"x";
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalTemplate(path, absent, nullptr, &error));
    CHECK(error.find(u"не найден") != std::u16string::npos);

    removeExternalTestFile(path);
}

V8_TEST(external_template_body_optional_clear_and_replace) {
    using Kind = v8::metadata::cf::ExternalTemplateKind;
    const std::filesystem::path path =
        externalTestPath("v8_external_template_body_optional_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(path,
                                                 v8::metadata::cf::ExternalKind::DataProcessor,
                                                 u"Тело_Макета", u"", u"", nullptr, &error));

    v8::metadata::cf::ExternalTemplateDraft draft;
    draft.name = u"Текст";
    draft.kind = Kind::TextDocument;
    draft.body = {'a', 'b', 'c'};
    v8::metadata::cf::ExternalTemplateInfo info;
    CHECK(v8::metadata::cf::addExternalTemplate(path, draft, &info, &error));
    const std::vector<std::uint8_t> original = {'a', 'b', 'c'};
    CHECK(externalElementPayload(path, info.uuid + u".0") == original);

    // std::nullopt (поле body не задано) — тело не трогается.
    v8::metadata::cf::ExternalTemplateUpdate properties;
    properties.name = u"Текст";
    properties.synonym = u"Текстовый макет";
    CHECK(v8::metadata::cf::updateExternalTemplate(path, properties, nullptr, &error));
    CHECK(externalElementPayload(path, info.uuid + u".0") == original);

    // Пустой вектор — осознанная очистка: элемент `<uuid>.0` удаляется.
    v8::metadata::cf::ExternalTemplateUpdate clear;
    clear.name = u"Текст";
    clear.body = std::vector<std::uint8_t>{};
    v8::metadata::cf::ExternalTemplateInfo cleared;
    CHECK(v8::metadata::cf::updateExternalTemplate(path, clear, &cleared, &error));
    CHECK(cleared.kind == Kind::TextDocument);
    CHECK(externalElementPayload(path, info.uuid + u".0").empty());
    {
        const auto reader = v8::metadata::cf::Reader::open(path, &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            CHECK(reader->hasElement(info.uuid));
            CHECK(!reader->hasElement(info.uuid + u".0"));
        }
    }

    // Описание макета и его тип при этом остаются на месте.
    {
        const std::optional<v8::metadata::cf::TextNode> descriptor =
            externalElementNode(path, info.uuid);
        CHECK(descriptor.has_value());
        if (descriptor.has_value() && descriptor->isList() && descriptor->children.size() >= 2 &&
            descriptor->children[1].isList() && descriptor->children[1].children.size() >= 2) {
            CHECK_EQ(descriptor->children[1].children[1].toInteger(), std::int64_t{4});
        } else {
            CHECK(false);
        }
    }

    // После очистки можно назначить новое тело; элемент создаётся заново.
    const std::vector<std::uint8_t> replacement = {'n', 'e', 'w', '\0'};
    v8::metadata::cf::ExternalTemplateUpdate replace;
    replace.name = u"Текст";
    replace.body = replacement;
    CHECK(v8::metadata::cf::updateExternalTemplate(path, replace, nullptr, &error));
    CHECK(externalElementPayload(path, info.uuid + u".0") == replacement);

    v8::metadata::cf::ExternalTemplateDraft binaryDraft;
    binaryDraft.name = u"Двоичные";
    binaryDraft.kind = Kind::BinaryData;
    binaryDraft.body = {0x00, 0xFF};
    v8::metadata::cf::ExternalTemplateInfo binaryInfo;
    CHECK(v8::metadata::cf::addExternalTemplate(path, binaryDraft, &binaryInfo, &error));
    CHECK(!externalElementPayload(path, binaryInfo.uuid + u".0").empty());

    v8::metadata::cf::ExternalTemplateUpdate clearBinary;
    clearBinary.name = u"Двоичные";
    clearBinary.body = std::vector<std::uint8_t>{};
    CHECK(v8::metadata::cf::updateExternalTemplate(path, clearBinary, nullptr, &error));
    CHECK(externalElementPayload(path, binaryInfo.uuid + u".0").empty());

    removeExternalTestFile(path);
}

V8_TEST(external_template_read_body_raw) {
    using Kind = v8::metadata::cf::ExternalTemplateKind;
    const std::filesystem::path path = externalTestPath("v8_external_template_read_body_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(path,
                                                 v8::metadata::cf::ExternalKind::DataProcessor,
                                                 u"Чтение_Тел", u"", u"", nullptr, &error));

    auto addTemplate = [&](std::u16string_view name, Kind kind,
                           const std::vector<std::uint8_t>& body) {
        v8::metadata::cf::ExternalTemplateDraft draft;
        draft.name = name;
        draft.kind = kind;
        draft.body = body;
        CHECK(v8::metadata::cf::addExternalTemplate(path, draft, nullptr, &error));
    };

    const std::vector<std::uint8_t> textBytes = {'p', 'r', 'i', 'v', 'e', 't'};
    addTemplate(u"Текст", Kind::TextDocument, textBytes);
    {
        Kind kind = Kind::SpreadsheetDocument;
        std::vector<std::uint8_t> raw;
        CHECK(v8::metadata::cf::readExternalTemplateBody(path, u"Текст", &kind, &raw, &error));
        CHECK(kind == Kind::TextDocument);
        CHECK(raw == textBytes);
    }

    const std::vector<std::uint8_t> binaryBytes = {0x00, 0xFF, 0x80, 0x0A, 0x41};
    addTemplate(u"Двоичные", Kind::BinaryData, binaryBytes);
    {
        Kind kind = Kind::SpreadsheetDocument;
        std::vector<std::uint8_t> raw;
        CHECK(v8::metadata::cf::readExternalTemplateBody(path, u"Двоичные", &kind, &raw, &error));
        CHECK(kind == Kind::BinaryData);
        CHECK(raw == binaryBytes);
        CHECK(v8::metadata::cf::readExternalTemplateBody(path, u"Двоичные", nullptr, &raw, &error));
        CHECK(raw == binaryBytes);
    }

    // После очистки тела (A4) чтение возвращает пустой вектор, а не ошибку.
    v8::metadata::cf::ExternalTemplateUpdate clearBinary;
    clearBinary.name = u"Двоичные";
    clearBinary.body = std::vector<std::uint8_t>{};
    CHECK(v8::metadata::cf::updateExternalTemplate(path, clearBinary, nullptr, &error));
    {
        Kind kind = Kind::TextDocument;
        std::vector<std::uint8_t> raw = {1, 2, 3};
        CHECK(v8::metadata::cf::readExternalTemplateBody(path, u"Двоичные", &kind, &raw, &error));
        CHECK(kind == Kind::BinaryData);
        CHECK(raw.empty());
    }

    const std::vector<std::uint8_t> schemaBytes = {'<', 'x', '/', '>'};
    addTemplate(u"Схема", Kind::DataCompositionSchema, schemaBytes);
    {
        Kind kind = Kind::SpreadsheetDocument;
        std::vector<std::uint8_t> raw;
        CHECK(v8::metadata::cf::readExternalTemplateBody(path, u"Схема", &kind, &raw, &error));
        CHECK(kind == Kind::DataCompositionSchema);
        CHECK(raw == schemaBytes);
    }

    addTemplate(u"БезТела", Kind::TextDocument, {});
    {
        Kind kind = Kind::BinaryData;
        std::vector<std::uint8_t> raw = {1};
        CHECK(v8::metadata::cf::readExternalTemplateBody(path, u"БезТела", &kind, &raw, &error));
        CHECK(kind == Kind::TextDocument);
        CHECK(raw.empty());
    }

    error.clear();
    CHECK(
        !v8::metadata::cf::readExternalTemplateBody(path, u"НетМакета", nullptr, nullptr, &error));
    CHECK(error.find(u"не найден") != std::u16string::npos);

    removeExternalTestFile(path);
}

V8_TEST(external_save_preserves_container_format_16) {
    const std::filesystem::path sourcePath =
        externalTestPath("v8_external_format16_source.epf");
    const std::filesystem::path path16 = externalTestPath("v8_external_format16_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalObjectInfo info;
    CHECK(v8::metadata::cf::createExternalObject(
        sourcePath, v8::metadata::cf::ExternalKind::DataProcessor, u"Формат16", u"", u"", &info,
        &error));

    // Wrap the very same elements into a 1.6 container, as a platform file of
    // 8.3.16+ would be laid out, then let the metadata API edit it.
    std::vector<v8::storage::ContainerWriteElement> elements;
    {
        const auto container = v8::storage::Container::open(sourcePath, &error);
        CHECK(container != nullptr);
        if (container != nullptr) {
            for (const v8::storage::ContainerElement& element : container->elements()) {
                std::vector<std::uint8_t> payload;
                CHECK(container->readPayload(element, payload, nullptr, &error));
                elements.push_back(
                    v8::storage::ContainerWriteElement{element.name, std::move(payload), true});
            }
        }
    }
    CHECK(!elements.empty());
    const std::vector<std::uint8_t> bytes16 =
        v8::storage::buildContainer(v8::storage::ContainerFormat::Format16, elements, &error);
    CHECK(!bytes16.empty());
    if (!bytes16.empty()) {
        std::ofstream stream(path16, std::ios::binary | std::ios::trunc);
        CHECK(static_cast<bool>(stream));
        stream.write(reinterpret_cast<const char*>(bytes16.data()),
                     static_cast<std::streamsize>(bytes16.size()));
        CHECK(static_cast<bool>(stream));
    }
    auto checkFormat = [&]() {
        const auto container = v8::storage::Container::open(path16, &error);
        CHECK(container != nullptr);
        if (container != nullptr) {
            CHECK(container->info().format == v8::storage::ContainerFormat::Format16);
        }
    };
    checkFormat();

    v8::metadata::cf::ExternalObjectUpdate objectUpdate;
    objectUpdate.name = u"Формат16Новый";
    objectUpdate.synonym = u"Формат 1.6";
    v8::metadata::cf::ExternalObjectInfo updatedInfo;
    CHECK(v8::metadata::cf::updateExternalObject(path16, objectUpdate, &updatedInfo, &error));
    CHECK_EQ(updatedInfo.name, u"Формат16Новый");
    CHECK_EQ(updatedInfo.synonym, u"Формат 1.6");
    checkFormat();

    v8::metadata::cf::ExternalAttributeDraft attributeDraft;
    attributeDraft.name = u"Ссылка";
    attributeDraft.kind = v8::metadata::cf::ExternalValueKind::Reference;
    attributeDraft.referenceTypes = {u"11111111-2222-3333-4444-555555555555"};
    v8::metadata::cf::ExternalAttributeInfo attributeInfo;
    CHECK(v8::metadata::cf::addExternalAttribute(path16, attributeDraft, &attributeInfo, &error));
    CHECK_EQ(attributeInfo.typeText, u"Ссылка");
    CHECK_EQ(attributeInfo.referenceTypes.size(), std::size_t{1});
    checkFormat();

    v8::metadata::cf::ExternalTemplateDraft templateDraft;
    templateDraft.name = u"Двоичные";
    templateDraft.kind = v8::metadata::cf::ExternalTemplateKind::BinaryData;
    templateDraft.body = {0x00, 0xFF};
    v8::metadata::cf::ExternalTemplateInfo templateInfo;
    CHECK(
        v8::metadata::cf::addExternalTemplate(path16, templateDraft, &templateInfo, &error));
    const std::optional<std::u16string> templateText = v8::metadata::cf::decodeText(
        externalElementPayload(path16, templateInfo.uuid + u".0"));
    CHECK(templateText.has_value());
    if (templateText.has_value()) {
        CHECK_EQ(*templateText, u"{1,\r\n{#base64:AP8=}\r\n}");
    }
    checkFormat();

    CHECK(v8::metadata::cf::writeExternalModule(
        path16, u"Процедура Тест() Экспорт\r\nКонецПроцедуры\r\n", &error));
    std::u16string module;
    bool present = false;
    CHECK(v8::metadata::cf::readExternalModule(path16, &module, &present, &error));
    CHECK(present);
    CHECK_EQ(module, u"Процедура Тест() Экспорт\r\nКонецПроцедуры\r\n");
    checkFormat();

    v8::metadata::cf::ExternalObjectInfo finalInfo;
    CHECK(v8::metadata::cf::readExternalObject(path16, &finalInfo, &error));
    CHECK_EQ(finalInfo.name, u"Формат16Новый");
    CHECK_EQ(finalInfo.attributes.size(), std::size_t{1});
    if (finalInfo.attributes.size() == 1) {
        CHECK_EQ(finalInfo.attributes[0].name, u"Ссылка");
        CHECK_EQ(finalInfo.attributes[0].typeText, u"Ссылка");
        CHECK_EQ(finalInfo.attributes[0].referenceTypes.size(), std::size_t{1});
    }
    removeExternalTestFile(sourcePath);
    removeExternalTestFile(path16);
}

V8_TEST(external_form_attribute_keeps_mixed_composite_references) {
    const std::filesystem::path path = externalTestPath("v8_external_form_mixed_ref_test.epf");
    std::u16string error;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"СмешанныеСсылки", u"", u"",
        nullptr, &error));
    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    v8::metadata::cf::ExternalFormInfo formInfo;
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));

    const std::u16string guid1 = u"11111111-2222-3333-4444-555555555555";
    v8::metadata::cf::ExternalFormAttributeDraft draft;
    draft.form = u"Форма";
    draft.name = u"Смешанная";
    draft.kind = v8::metadata::cf::ExternalValueKind::String;
    draft.length = 10;
    draft.referenceTypes = {guid1};
    v8::metadata::cf::ExternalFormAttributeInfo info;
    CHECK(v8::metadata::cf::addExternalFormAttribute(path, draft, &info, &error));
    CHECK(info.kind == v8::metadata::cf::ExternalValueKind::String);
    CHECK_EQ(info.typeText, u"Строка(10)");
    CHECK_EQ(info.referenceTypes.size(), std::size_t{1});
    if (info.referenceTypes.size() == 1) {
        CHECK_EQ(info.referenceTypes[0], guid1);
    }
    CHECK_EQ(info.id, std::uint32_t{2});

    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* record =
                findFormAttributeRecord(*root, u"Смешанная");
            CHECK(record != nullptr);
            if (record != nullptr) {
                const v8::metadata::cf::TextNode* pattern = formAttributePatternNode(*record);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    CHECK_EQ(patternFirstTag(*pattern), u"S");
                    CHECK_EQ(pattern->children.size(), std::size_t{3});
                    const std::vector<std::u16string> guids = patternReferenceGuids(*pattern);
                    CHECK_EQ(guids.size(), std::size_t{1});
                    if (guids.size() == 1) {
                        CHECK_EQ(guids[0], guid1);
                    }
                }
            }
        }
    }

    std::vector<v8::metadata::cf::ExternalFormAttributeInfo> attributes;
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &attributes, &error));
    const v8::metadata::cf::ExternalFormAttributeInfo* readBack =
        findFormAttributeInfo(attributes, u"Смешанная");
    CHECK(readBack != nullptr);
    if (readBack != nullptr) {
        CHECK(readBack->kind == v8::metadata::cf::ExternalValueKind::String);
        CHECK_EQ(readBack->length, std::uint32_t{10});
        CHECK_EQ(readBack->typeText, u"Строка(10)");
        CHECK_EQ(readBack->referenceTypes.size(), std::size_t{1});
        if (readBack->referenceTypes.size() == 1) {
            CHECK_EQ(readBack->referenceTypes[0], guid1);
        }
    }

    v8::metadata::cf::ExternalFormAttributeUpdate lengthUpdate;
    lengthUpdate.form = u"Форма";
    lengthUpdate.name = u"Смешанная";
    lengthUpdate.length = 20;
    v8::metadata::cf::ExternalFormAttributeInfo updated;
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, lengthUpdate, &updated, &error));
    CHECK(updated.kind == v8::metadata::cf::ExternalValueKind::String);
    CHECK_EQ(updated.length, std::uint32_t{20});
    CHECK_EQ(updated.typeText, u"Строка(20)");
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{1});
    if (updated.referenceTypes.size() == 1) {
        CHECK_EQ(updated.referenceTypes[0], guid1);
    }
    {
        const std::optional<v8::metadata::cf::TextNode> root =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(root.has_value());
        if (root.has_value()) {
            const v8::metadata::cf::TextNode* record =
                findFormAttributeRecord(*root, u"Смешанная");
            CHECK(record != nullptr);
            if (record != nullptr) {
                const v8::metadata::cf::TextNode* pattern = formAttributePatternNode(*record);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    CHECK_EQ(patternFirstTag(*pattern), u"S");
                    CHECK_EQ(pattern->children.size(), std::size_t{3});
                    const std::vector<std::u16string> guids = patternReferenceGuids(*pattern);
                    CHECK_EQ(guids.size(), std::size_t{1});
                    if (guids.size() == 1) {
                        CHECK_EQ(guids[0], guid1);
                    }
                    if (pattern->children.size() == 3 && pattern->children[1].isList() &&
                        pattern->children[1].children.size() >= 2) {
                        CHECK_EQ(pattern->children[1].children[1].toInteger(), 20);
                    }
                }
            }
        }
    }

    v8::metadata::cf::ExternalFormAttributeUpdate renameUpdate;
    renameUpdate.form = u"Форма";
    renameUpdate.name = u"Смешанная";
    renameUpdate.newName = u"Смешанная2";
    renameUpdate.synonym = u"Смешанный тип";
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, renameUpdate, &updated, &error));
    CHECK_EQ(updated.name, u"Смешанная2");
    CHECK_EQ(updated.synonym, u"Смешанный тип");
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{1});
    if (updated.referenceTypes.size() == 1) {
        CHECK_EQ(updated.referenceTypes[0], guid1);
    }
    removeExternalTestFile(path);
}

V8_TEST(external_form_attribute_unknown_and_mixed_patterns) {
    const std::filesystem::path path =
        externalTestPath("v8_external_form_unknown_mixed_test.epf");
    std::u16string error;
    v8::metadata::cf::ExternalObjectInfo objectInfo;
    CHECK(v8::metadata::cf::createExternalObject(
        path, v8::metadata::cf::ExternalKind::DataProcessor, u"ШаблоныТипов", u"", u"",
        &objectInfo, &error));
    v8::metadata::cf::ExternalFormInfo formInfo;
    v8::metadata::cf::ExternalFormDraft formDraft;
    formDraft.name = u"Форма";
    CHECK(v8::metadata::cf::addExternalForm(path, formDraft, &formInfo, &error));

    const std::u16string guid1 = u"11111111-2222-3333-4444-555555555555";
    v8::metadata::cf::TextNode emptyPattern;
    CHECK(v8::metadata::cf::parseText(u"{\"Pattern\"}", emptyPattern));
    const std::u16string emptyPatternText =
        v8::metadata::cf::serializeText1C(emptyPattern);
    auto addAttribute = [&](const std::u16string& name, v8::metadata::cf::ExternalValueKind kind,
                            std::uint32_t length, std::vector<std::u16string> references) {
        v8::metadata::cf::ExternalFormAttributeDraft draft;
        draft.form = u"Форма";
        draft.name = name;
        draft.kind = kind;
        draft.length = length;
        draft.referenceTypes = std::move(references);
        v8::metadata::cf::ExternalFormAttributeInfo info;
        CHECK(v8::metadata::cf::addExternalFormAttribute(path, draft, &info, &error));
        return info;
    };
    addAttribute(u"ПустойТип", v8::metadata::cf::ExternalValueKind::String, 20, {});
    addAttribute(u"НеизвестныйТег", v8::metadata::cf::ExternalValueKind::String, 20, {});
    addAttribute(u"Смешанный", v8::metadata::cf::ExternalValueKind::String, 20, {guid1});
    addAttribute(u"СсылкаСоСтрокой", v8::metadata::cf::ExternalValueKind::Reference, 20,
                 {guid1});

    // Replace only the type nodes: the API cannot create an unknown template,
    // while later reads and edits must treat these records as ordinary data.
    std::optional<v8::metadata::cf::TextNode> root =
        externalElementNode(path, formInfo.uuid + u".0");
    CHECK(root.has_value());
    if (root.has_value()) {
        auto setPattern = [&](const std::u16string& name, const std::u16string& patternText) {
            v8::metadata::cf::TextNode* record =
                mutableFormAttributeRecord(*root, name);
            v8::metadata::cf::TextNode pattern;
            const bool parsed = v8::metadata::cf::parseText(patternText, pattern);
            CHECK(parsed);
            if (record != nullptr && parsed) {
                record->children[5] = std::move(pattern);
                return true;
            }
            return false;
        };
        CHECK(setPattern(u"ПустойТип", u"{\"Pattern\"}"));
        CHECK(setPattern(u"НеизвестныйТег", u"{\"Pattern\",{\"U\",\"x\"}}"));
        CHECK(setPattern(u"Смешанный",
                         u"{\"Pattern\",{\"S\",20},{\"#\"," + guid1 + u"},{\"U\",\"x\"}}"));
        CHECK(setPattern(u"СсылкаСоСтрокой",
                         u"{\"Pattern\",{\"#\"," + guid1 + u"},{\"S\",10}}"));
        CHECK(replaceExternalElementPayload(
            path, formInfo.uuid + u".0",
            externalTextPayload(v8::metadata::cf::serializeText1C(*root)), &error));
    }

    std::vector<v8::metadata::cf::ExternalFormAttributeInfo> attributes;
    CHECK(v8::metadata::cf::readExternalFormAttributes(path, u"Форма", &attributes, &error));
    CHECK_EQ(attributes.size(), std::size_t{5});
    const v8::metadata::cf::ExternalFormAttributeInfo* emptyType =
        findFormAttributeInfo(attributes, u"ПустойТип");
    const v8::metadata::cf::ExternalFormAttributeInfo* unknownTag =
        findFormAttributeInfo(attributes, u"НеизвестныйТег");
    const v8::metadata::cf::ExternalFormAttributeInfo* mixed =
        findFormAttributeInfo(attributes, u"Смешанный");
    const v8::metadata::cf::ExternalFormAttributeInfo* refThenString =
        findFormAttributeInfo(attributes, u"СсылкаСоСтрокой");
    CHECK(emptyType != nullptr);
    CHECK(unknownTag != nullptr);
    CHECK(mixed != nullptr);
    CHECK(refThenString != nullptr);
    if (emptyType == nullptr || unknownTag == nullptr || mixed == nullptr ||
        refThenString == nullptr) {
        removeExternalTestFile(path);
        return;
    }
    CHECK(emptyType->kind == v8::metadata::cf::ExternalValueKind::Unknown);
    CHECK_EQ(emptyType->typeText, u"Неизвестный тип");
    CHECK(emptyType->typePattern.find(u"Pattern") != std::u16string::npos);
    CHECK(emptyType->hasUnknownBranches);
    CHECK(unknownTag->kind == v8::metadata::cf::ExternalValueKind::Unknown);
    CHECK(unknownTag->typePattern.find(u"\"U\"") != std::u16string::npos);
    CHECK(unknownTag->hasUnknownBranches);
    CHECK(mixed->kind == v8::metadata::cf::ExternalValueKind::String);
    CHECK_EQ(mixed->referenceTypes.size(), std::size_t{1});
    CHECK(mixed->hasUnknownBranches);
    CHECK(refThenString->kind == v8::metadata::cf::ExternalValueKind::Reference);
    CHECK_EQ(refThenString->referenceTypes.size(), std::size_t{1});
    CHECK(refThenString->hasUnknownBranches);

    const std::u16string mixedPatternBefore = mixed->typePattern;
    v8::metadata::cf::ExternalFormAttributeUpdate synonymOnly;
    synonymOnly.form = u"Форма";
    synonymOnly.name = u"Смешанный";
    synonymOnly.synonym = u"Смешанный новый";
    v8::metadata::cf::ExternalFormAttributeInfo updated;
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, synonymOnly, &updated, &error));
    CHECK_EQ(updated.synonym, u"Смешанный новый");
    CHECK_EQ(updated.typePattern, mixedPatternBefore);
    CHECK(updated.hasUnknownBranches);

    v8::metadata::cf::ExternalFormAttributeUpdate emptySynonym;
    emptySynonym.form = u"Форма";
    emptySynonym.name = u"ПустойТип";
    emptySynonym.synonym = u"Пустой новый";
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, emptySynonym, &updated, &error));
    CHECK(updated.kind == v8::metadata::cf::ExternalValueKind::Unknown);
    CHECK_EQ(updated.synonym, u"Пустой новый");
    CHECK_EQ(updated.typePattern, emptyPatternText);

    v8::metadata::cf::ExternalFormAttributeUpdate unknownTypeChange;
    unknownTypeChange.form = u"Форма";
    unknownTypeChange.name = u"ПустойТип";
    unknownTypeChange.kind = v8::metadata::cf::ExternalValueKind::Number;
    error.clear();
    CHECK(!v8::metadata::cf::updateExternalFormAttribute(path, unknownTypeChange, &updated,
                                                         &error));
    CHECK(error.find(u"не распознан") != std::u16string::npos);

    v8::metadata::cf::ExternalFormAttributeUpdate mixedTypeChange;
    mixedTypeChange.form = u"Форма";
    mixedTypeChange.name = u"Смешанный";
    mixedTypeChange.kind = v8::metadata::cf::ExternalValueKind::Number;
    mixedTypeChange.length = 12;
    mixedTypeChange.digits = 8;
    mixedTypeChange.fraction = 3;
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, mixedTypeChange, &updated,
                                                       &error));
    CHECK(updated.kind == v8::metadata::cf::ExternalValueKind::Number);
    CHECK_EQ(updated.length, std::uint32_t{12});
    CHECK_EQ(updated.digits, std::uint32_t{8});
    CHECK_EQ(updated.fraction, std::uint32_t{3});
    CHECK_EQ(updated.referenceTypes.size(), std::size_t{1});
    CHECK(updated.hasUnknownBranches);
    {
        const std::optional<v8::metadata::cf::TextNode> after =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(after.has_value());
        if (after.has_value()) {
            const v8::metadata::cf::TextNode* record =
                findFormAttributeRecord(*after, u"Смешанный");
            CHECK(record != nullptr);
            if (record != nullptr) {
                const v8::metadata::cf::TextNode* pattern = formAttributePatternNode(*record);
                CHECK(pattern != nullptr);
                if (pattern != nullptr) {
                    CHECK_EQ(patternFirstTag(*pattern), u"N");
                    CHECK(patternHasBranchTag(*pattern, u"U"));
                    CHECK(patternHasBranchTag(*pattern, u"#"));
                    const std::vector<std::u16string> guids =
                        patternReferenceGuids(*pattern);
                    CHECK_EQ(guids.size(), std::size_t{1});
                }
            }
        }
    }

    // A string branch that follows the reference is a real measured mixed
    // shape.  Selecting String promotes it instead of adding a duplicate S.
    v8::metadata::cf::ExternalFormAttributeUpdate promoteString;
    promoteString.form = u"Форма";
    promoteString.name = u"СсылкаСоСтрокой";
    promoteString.kind = v8::metadata::cf::ExternalValueKind::String;
    CHECK(v8::metadata::cf::updateExternalFormAttribute(path, promoteString, &updated, &error));
    CHECK(updated.kind == v8::metadata::cf::ExternalValueKind::String);
    CHECK_EQ(updated.length, std::uint32_t{10});
    CHECK(updated.referenceTypes.empty());
    CHECK(!updated.hasUnknownBranches);
    {
        const std::optional<v8::metadata::cf::TextNode> after =
            externalElementNode(path, formInfo.uuid + u".0");
        CHECK(after.has_value());
        if (after.has_value()) {
            const v8::metadata::cf::TextNode* record =
                findFormAttributeRecord(*after, u"СсылкаСоСтрокой");
            CHECK(record != nullptr);
            if (record != nullptr) {
                const v8::metadata::cf::TextNode* pattern = formAttributePatternNode(*record);
                CHECK(pattern != nullptr);
    if (pattern != nullptr) {
                    CHECK_EQ(patternFirstTag(*pattern), u"S");
                    CHECK_EQ(pattern->children.size(), std::size_t{2});
                }
            }
        }
    }

    v8::metadata::cf::ExternalFormAttributeDraft impossible;
    impossible.form = u"Форма";
    impossible.name = u"НельзяСоздать";
    impossible.kind = v8::metadata::cf::ExternalValueKind::Unknown;
    error.clear();
    CHECK(!v8::metadata::cf::addExternalFormAttribute(path, impossible, nullptr, &error));
    CHECK(error.find(u"Неизвестный тип") != std::u16string::npos);

    removeExternalTestFile(path);
}
