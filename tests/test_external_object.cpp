#include <filesystem>
#include <string>

#include "test_framework.h"
#include "v8/form/form.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/cf_text.h"
#include "v8/metadata/external_object.h"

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

v8::metadata::cf::Object* onlyObject(v8::metadata::cf::Configuration& configuration) {
    if (configuration.categories.empty() || configuration.categories[0].objects.empty()) {
        return nullptr;
    }
    return &configuration.categories[0].objects[0];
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
    templateUpdate.body = {'n', 'e', 'w'};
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
