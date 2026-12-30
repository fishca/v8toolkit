#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "1cd_fixture.h"
#include "test_framework.h"
#include "v8/base/guid.h"
#include "v8/base/string_utils.h"
#include "v8/form/form.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/cf_text.h"
#include "v8/metadata/config_writer.h"
#include "v8/metadata/object_kinds.h"
#include "v8/metadata/object_templates.h"
#include "v8/metadata/db_schema.h"
#include "v8/storage/database.h"
#include "v8/storage/container.h"
#include "v8/storage/container_writer.h"
#include "v8/storage/database_writer.h"
#include "v8/storage/deflate.h"
#include "v8/storage/inflate.h"

namespace {

std::u16string readFixtureText(const std::string& relativePath) {
    const std::filesystem::path path = std::filesystem::path(V8_TEST_FIXTURES) / relativePath;
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return std::u16string();
    }
    const std::string bytes((std::istreambuf_iterator<char>(stream)),
                            std::istreambuf_iterator<char>());
    return v8::base::fromUtf8(bytes);
}


class TempFile {
public:
    explicit TempFile(const char* name) {
        static int counter = 0;
        path_ = std::filesystem::current_path() /
                (std::string("v8toolkit-config-") + name + "-" + std::to_string(++counter) +
                 ".1CD");
    }
    ~TempFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    const std::filesystem::path& path() const {
        return path_;
    }
    bool write(const std::vector<std::uint8_t>& bytes) const {
        std::ofstream stream(path_, std::ios::binary | std::ios::trunc);
        if (!stream) {
            return false;
        }
        stream.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        return static_cast<bool>(stream);
    }

private:
    std::filesystem::path path_;
};

/// Папка файловой базы: внутри лежит `1Cv8.1CD`, как у настоящей базы 1С.
class TempDir {
public:
    explicit TempDir(const char* name) {
        static int counter = 0;
        path_ = std::filesystem::current_path() /
                (std::string("v8toolkit-dir-") + name + "-" + std::to_string(++counter));
        std::error_code ignored;
        std::filesystem::create_directories(path_, ignored);
        valid_ = !ignored;
    }
    ~TempDir() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    bool valid() const {
        return valid_;
    }
    const std::filesystem::path& path() const {
        return path_;
    }
    std::filesystem::path dataFile() const {
        return path_ / "1Cv8.1CD";
    }
    bool writeDataFile(const std::vector<std::uint8_t>& bytes) const {
        std::ofstream stream(dataFile(), std::ios::binary | std::ios::trunc);
        if (!stream) {
            return false;
        }
        stream.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        return static_cast<bool>(stream);
    }

private:
    std::filesystem::path path_;
    bool valid_ = false;
};

struct FileRecord {    std::u16string name;
    std::vector<std::uint8_t> payload;
    std::size_t storedSize = 0;
    std::u16string dataSize;
};

bool readFiles(const v8::storage::Table& table, std::vector<FileRecord>& rows,
               std::u16string* error) {
    std::size_t nameIndex = table.fields().size();
    std::size_t dataIndex = table.fields().size();
    std::size_t dataSizeIndex = table.fields().size();
    for (std::size_t i = 0; i < table.fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(table.fields()[i].name, u"FILENAME")) {
            nameIndex = i;
        }
        if (v8::base::equalsIgnoreCase(table.fields()[i].name, u"BINARYDATA")) {
            dataIndex = i;
        }
        if (v8::base::equalsIgnoreCase(table.fields()[i].name, u"DATASIZE")) {
            dataSizeIndex = i;
        }
    }
    if (nameIndex == table.fields().size() || dataIndex == table.fields().size()) {
        return false;
    }
    rows.clear();
    for (std::uint32_t record = 0; record < table.recordCount(); ++record) {
        v8::storage::Record row;
        if (!table.readRecord(record, row, error)) {
            return false;
        }
        if (row.deleted) {
            continue;
        }
        FileRecord file;
        file.name = row.values[nameIndex].text;
        if (dataSizeIndex < table.fields().size()) {
            file.dataSize = row.values[dataSizeIndex].text;
        }
        std::vector<std::uint8_t> stored;
        if (!table.readBlob(row.values[dataIndex].blob, stored, error)) {
            return false;
        }
        file.storedSize = stored.size();
        const std::optional<std::vector<std::uint8_t>> inflated =
            v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, error);
        if (!inflated.has_value()) {
            return false;
        }
        file.payload = *inflated;
        rows.push_back(std::move(file));
    }
    return true;
}

std::string textOf(const FileRecord& file) {
    std::string text(file.payload.begin(), file.payload.end());
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) {
        text.erase(0, 3);
    }
    return text;
}

/// Разбирает форму из строки CONFIGSAVE тем же разборщиком, что у `cf form`:
/// тесту о переносе элементов нужны имена и вложенность, а не текст payload.
bool parseStagedForm(const std::vector<FileRecord>& rows, const std::u16string& uuid,
                     v8::form::Form* form, std::u16string* error) {
    for (const FileRecord& row : rows) {
        if (row.name != uuid + u".0") {
            continue;
        }
        std::vector<std::uint8_t> payload = {0xEF, 0xBB, 0xBF};
        const std::string text = textOf(row);
        payload.insert(payload.end(), text.begin(), text.end());
        return v8::form::parseForm(payload, form, error);
    }
    return false;
}

/// Элемент формы по имени в любом контейнере: вложенность у групп, страниц и
/// командной панели.
const v8::form::Item* findFormItem(const std::vector<v8::form::Item>& items,
                                   std::u16string_view name) {
    for (const v8::form::Item& item : items) {
        if (item.name == name) {
            return &item;
        }
        if (const v8::form::Item* nested = findFormItem(item.children, name);
            nested != nullptr) {
            return nested;
        }
    }
    return nullptr;
}

v8::storage::WriteOptions optionsNoBackup() {
    v8::storage::WriteOptions options;
    options.backup = false;
    return options;
}

const std::u16string kCatalogUuid = u"0f2d3b6d-a940-4f27-a79f-39040a5f2139";

} // namespace

V8_TEST(metadata_add_catalog_writes_staged_configuration) {
    TempFile file("add");
    CHECK(file.write(v8test::buildConfigDatabase()));

    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }

    v8::metadata::CatalogDraft draft;
    draft.name = u"Справочник1";
    draft.uuid = kCatalogUuid;
    v8::metadata::CatalogWriteResult result;
    if (!v8::metadata::addEmptyCatalog(*editor, draft, &result, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK_EQ(result.uuid, kCatalogUuid);
    CHECK(editor->save(&error));

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* applied = database->findTable(u"CONFIG");
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(applied != nullptr);
    CHECK(staged != nullptr);
    if (applied == nullptr || staged == nullptr) {
        return;
    }

    std::vector<FileRecord> appliedRows;
    std::vector<FileRecord> stagedRows;
    CHECK(readFiles(*applied, appliedRows, &error));
    CHECK(readFiles(*staged, stagedRows, &error));
    CHECK_EQ(appliedRows.size(), 3u);
    CHECK_EQ(stagedRows.size(), 4u);

    bool catalogFound = false;
    bool versionsFound = false;
    for (const FileRecord& row : stagedRows) {
        if (row.name == kCatalogUuid) {
            catalogFound = true;
            const std::string text = textOf(row);
            CHECK(text.find("\"Справочник1\"") != std::string::npos);
            CHECK(text.find("{57,") != std::string::npos);
        }
        if (row.name == u"versions") {
            versionsFound = true;
            const std::string text = textOf(row);
            CHECK(text.find("{1,5,") != std::string::npos);
            CHECK(text.find("0f2d3b6d-a940-4f27-a79f-39040a5f2139") != std::string::npos);
        }
    }
    CHECK(catalogFound);
    CHECK(versionsFound);
}

V8_TEST(metadata_add_form_to_catalog_without_platform) {
    TempFile file("add-form");
    CHECK(file.write(v8test::buildConfigDatabase()));

    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Форма1";
        draft.synonym = u"Форма один";
        if (!v8::metadata::addEmptyForm(*editor, draft, &form, &error)) {
            CHECK(false);
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        CHECK(editor->save(&error));
    }
    CHECK(!form.uuid.empty());

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(staged != nullptr);
    if (staged == nullptr) {
        return;
    }
    std::vector<FileRecord> rows;
    CHECK(readFiles(*staged, rows, &error));
    bool descriptor = false;
    bool payload = false;
    bool formList = false;
    bool versions = false;
    for (const FileRecord& row : rows) {
        if (row.name == form.uuid) {
            descriptor = true;
            const std::string text = textOf(row);
            CHECK(text.find("\"Форма1\"") != std::string::npos);
            CHECK(text.find("{13,") != std::string::npos);
        } else if (row.name == form.uuid + u".0") {
            payload = true;
            CHECK_EQ(row.payload.size(), 2101u);
        } else if (row.name == u"versions") {
            versions = true;
            const std::string text = textOf(row);
            CHECK(text.find(v8::base::toUtf8(form.uuid)) != std::string::npos);
        } else if (row.name == kCatalogUuid) {
            const std::string text = textOf(row);
            formList = text.find("fdf816d2-1ead-11d5-b975-0050bae0a95d,1," +
                                 v8::base::toUtf8(form.uuid)) != std::string::npos;
            CHECK(formList);
        }
    }
    CHECK(descriptor);
    CHECK(payload);
    CHECK(versions);
    CHECK(formList);
}

V8_TEST(metadata_rename_and_delete_form_without_platform) {
    TempFile file("mutate-form");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Форма1";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormUpdate update;
        update.catalog = u"Справочник1";
        update.name = u"Форма1";
        update.newName = u"Форма2";
        update.synonym = u"Форма два";
        CHECK(v8::metadata::updateForm(*editor, update, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        bool renamed = false;
        for (const FileRecord& row : rows) {
            if (row.name == form.uuid) {
                const std::string text = textOf(row);
                renamed = text.find("\"Форма2\"") != std::string::npos &&
                          text.find("\"Форма1\"") == std::string::npos;
            }
        }
        CHECK(renamed);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormDeleteResult removed;
        CHECK(v8::metadata::removeForm(*editor, u"Справочник1", u"Форма2", &removed, &error));
        CHECK_EQ(removed.uuid, form.uuid);
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        bool descriptor = false;
        bool payload = false;
        bool formList = false;
        for (const FileRecord& row : rows) {
            if (row.name == form.uuid) {
                descriptor = true;
            }
            if (row.name == form.uuid + u".0") {
                payload = true;
            }
            if (row.name == kCatalogUuid) {
                const std::string text = textOf(row);
                formList = text.find("fdf816d2-1ead-11d5-b975-0050bae0a95d,0") !=
                           std::string::npos;
            }
        }
        CHECK(!descriptor);
        CHECK(!payload);
        CHECK(formList);
    }
}

V8_TEST(metadata_form_name_is_scoped_to_catalog) {
    TempFile file("form-name-scope");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft first;
        first.name = u"Справочник1";
        first.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, first, nullptr, &error));
        v8::metadata::CatalogDraft second;
        second.name = u"Справочник2";
        second.uuid = u"0f2d3b6d-a940-4f27-a79f-39040a5f213a";
        CHECK(v8::metadata::addEmptyCatalog(*editor, second, nullptr, &error));

        v8::metadata::FormWriteResult form;
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Форма1";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));

        // Одинаковое имя формы у соседнего справочника не конфликтует.
        v8::metadata::FormDraft neighbour = draft;
        neighbour.catalog = u"Справочник2";
        v8::metadata::FormWriteResult neighbourForm;
        if (!v8::metadata::addEmptyForm(*editor, neighbour, &neighbourForm, &error)) {
            CHECK(false);
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }

        // В том же справочнике повторное имя по-прежнему запрещено.
        v8::metadata::FormDraft duplicate = draft;
        v8::metadata::FormWriteResult duplicateForm;
        CHECK(!v8::metadata::addEmptyForm(*editor, duplicate, &duplicateForm, &error));
        CHECK(error.find(u"уже есть у справочника") != std::u16string::npos);
        CHECK(editor->save(&error));
    }
}

V8_TEST(metadata_add_field_to_form_without_platform) {
    TempFile file("add-field");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult target;
    v8::metadata::FormWriteResult source;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft targetDraft;
        targetDraft.catalog = u"Справочник1";
        targetDraft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, targetDraft, &target, &error));
        v8::metadata::FormDraft sourceDraft;
        sourceDraft.catalog = u"Справочник1";
        sourceDraft.name = u"Источник";
        CHECK(v8::metadata::addEmptyForm(*editor, sourceDraft, &source, &error));
        CHECK(editor->save(&error));
    }
    // Подменяем payload формы-образца платформенной формой с полем «Код».
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        const v8::storage::Table* staged = editor->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        if (staged == nullptr) {
            return;
        }
        std::size_t nameIndex = staged->fields().size();
        for (std::size_t i = 0; i < staged->fields().size(); ++i) {
            if (v8::base::equalsIgnoreCase(staged->fields()[i].name, u"FILENAME")) {
                nameIndex = i;
            }
        }
        CHECK(nameIndex != staged->fields().size());
        std::uint32_t record = 0;
        bool found = false;
        for (std::uint32_t i = 0; i < staged->recordCount(); ++i) {
            v8::storage::Record row;
            CHECK(staged->readRecord(i, row, &error));
            if (row.deleted) {
                continue;
            }
            if (row.values[nameIndex].text == source.uuid + u".0") {
                record = i;
                found = true;
                break;
            }
        }
        CHECK(found);
        if (!found) {
            editor->discard();
            return;
        }
        std::ifstream fixture(std::filesystem::path(V8_TEST_FIXTURES) / "form_template_field.bin",
                              std::ios::binary);
        const std::string fixtureBytes((std::istreambuf_iterator<char>(fixture)),
                                       std::istreambuf_iterator<char>());
        CHECK(!fixtureBytes.empty());
        const std::vector<std::uint8_t> raw(fixtureBytes.begin(), fixtureBytes.end());
        CHECK(editor->setBlob(u"CONFIGSAVE", record, u"BINARYDATA",
                              v8::storage::deflateStored(raw), &error));
        CHECK(editor->setField(u"CONFIGSAVE", record, u"DATASIZE",
                               std::u16string(v8::base::fromUtf8(
                                   std::to_string(raw.size()))), &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormFieldDraft draft;
        draft.catalog = u"Справочник1";
        draft.form = u"Цель";
        draft.name = u"Код";
        CHECK(v8::metadata::addFormField(*editor, draft, &target, &error));
        v8::metadata::FormFieldDraft second;
        second.catalog = u"Справочник1";
        second.form = u"Цель";
        second.name = u"Наименование";
        CHECK(v8::metadata::addFormField(*editor, second, &target, &error));
        v8::metadata::FormFieldUpdate properties;
        properties.catalog = u"Справочник1";
        properties.form = u"Цель";
        properties.name = u"Код";
        properties.title = u"Код поля";
        properties.updateTitle = true;
        properties.visible = false;
        properties.updateVisible = true;
        CHECK(v8::metadata::updateFormField(*editor, properties, &target, &error));
        v8::metadata::FormFieldMove move;
        move.catalog = u"Справочник1";
        move.form = u"Цель";
        move.name = u"Наименование";
        move.offset = -1;
        CHECK(v8::metadata::moveFormField(*editor, move, &target, &error));
        v8::metadata::FormFieldDelete removed;
        removed.catalog = u"Справочник1";
        removed.form = u"Цель";
        removed.name = u"Наименование";
        CHECK(v8::metadata::removeFormField(*editor, removed, &target, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        bool field = false;
        for (const FileRecord& row : rows) {
            if (row.name != target.uuid + u".0") {
                continue;
            }
            const std::string text = textOf(row);
            field = text.find("\"Код\"") != std::string::npos &&
                    text.find("{-2}") != std::string::npos &&
                    text.find("\"Код поля\"") != std::string::npos &&
                    text.find("\"Наименование\"") == std::string::npos;
        }
        CHECK(field);
    }
}

V8_TEST(metadata_add_group_to_form_without_platform) {
    TempFile file("add-group");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        group.title = u"Группа 1";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        bool group = false;
        for (const FileRecord& row : rows) {
            if (row.name == form.uuid + u".0") {
                const std::string text = textOf(row);
                group = text.find("\"Группа1\"") != std::string::npos &&
                        text.find("\"Группа 1\"") != std::string::npos;
            }
        }
        CHECK(group);
    }
}

namespace {

/// Payload формы из строки CONFIGSAVE как дерево текстового формата: проверке
/// записи группы нужны поля узла, а не разобранное дерево элементов.
bool parseStagedFormText(const std::vector<FileRecord>& rows, const std::u16string& uuid,
                         v8::metadata::cf::TextNode* root, std::u16string* error) {
    for (const FileRecord& row : rows) {
        if (row.name != uuid + u".0") {
            continue;
        }
        v8::metadata::cf::TextError parseError;
        if (!v8::metadata::cf::parseText(v8::base::fromUtf8(textOf(row)), *root, &parseError)) {
            *error = parseError.toString();
            return false;
        }
        return true;
    }
    *error = u"У формы «" + uuid + u"» нет payload";
    return false;
}

/// Запись элемента формы по имени: узел кода 22, имя — седьмое поле.
const v8::metadata::cf::TextNode* findFormItemRecord(const v8::metadata::cf::TextNode& node,
                                                     std::u16string_view name) {
    if (node.isList() && node.children.size() > 6 && node.children[0].scalar() == u"22" &&
        node.children[6].isString() && node.children[6].scalar() == name) {
        return &node;
    }
    for (const v8::metadata::cf::TextNode& child : node.children) {
        if (const v8::metadata::cf::TextNode* found = findFormItemRecord(child, name);
            found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

} // namespace

/// Новая группа пишется шаблоном записи, снятым с платформы 8.3.27 (замер
/// ADR-0183), а не клоном «Основной»: у платформы поле 20 обычной группы —
/// узел расположения `{29,…}` с 1/2/2 в позициях 1/22/27, а у контейнера
/// «Основная» там же нули.  Проверка идёт разбором payload по полям, а не
/// поиском подстрок.
V8_TEST(metadata_add_group_writes_platform_record) {
    TempFile file("add-group-record");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        group.title = u"Группа 1";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));
        // Имя элемента в форме уникально: повтор отклоняется, как у кнопки.
        v8::metadata::FormWriteResult rejected;
        const v8::metadata::FormGroupDraft duplicate = group;
        CHECK(!v8::metadata::addFormGroup(*editor, duplicate, &rejected, &error));
        CHECK(error.find(u"уже есть в форме") != std::u16string::npos);

        // Свойства группы (ADR-0184): ориентация «всегда горизонтальная»,
        // обычное поведение, обычное представление, скрытый заголовок.
        v8::metadata::FormGroupDraft styled;
        styled.catalog = u"Справочник1";
        styled.form = u"Цель";
        styled.name = u"Группа2";
        styled.orientation = 2;
        styled.behavior = 0;
        styled.representation = 3;
        styled.showTitle = 0;
        CHECK(v8::metadata::addFormGroup(*editor, styled, &form, &error));

        // Свёрнутой может быть только сворачиваемая группа.
        v8::metadata::FormGroupDraft collapsedOnly = styled;
        collapsedOnly.name = u"Группа3";
        collapsedOnly.collapsed = 1;
        CHECK(!v8::metadata::addFormGroup(*editor, collapsedOnly, &rejected, &error));
        CHECK(error.find(u"только сворачиваемую") != std::u16string::npos);

        v8::metadata::FormGroupDraft folding = styled;
        folding.name = u"Группа4";
        folding.behavior = 1;
        folding.collapsed = 1;
        CHECK(v8::metadata::addFormGroup(*editor, folding, &form, &error));

        // Группа со всеми свойствами замера ADR-0185 сразу.
        v8::metadata::FormGroupDraft full = folding;
        full.name = u"Группа5";
        full.orientation = 1;
        full.representation = 3;
        full.showTitle = 0;
        full.width = 30;
        full.height = 4;
        full.enabled = 0;
        full.readOnly = 1;
        full.horizontalStretch = 1;
        full.verticalStretch = 0;
        full.horizontalSpacing = 2;
        full.verticalSpacing = 5;
        full.horizontalAlign = 1;
        full.verticalAlign = 2;
        full.groupHorizontalAlign = 2;
        full.groupVerticalAlign = 1;
        full.throughAlign = 1;
        full.showLeftMargin = 0;
        full.childItemsWidth = 1;
        full.childrenAlign = 3;
        full.controlRepresentation = 1;
        full.toolTipRepresentation = 7;
        full.writeBackColor = true;
        full.backColor = u"#123456";
        full.writeTitleTextColor = true;
        full.titleTextColor = u"#00FF00";
        full.writeCollapsedTitle = true;
        full.collapsedTitle = u"Свёрнуто";
        CHECK(v8::metadata::addFormGroup(*editor, full, &form, &error));
        CHECK(editor->save(&error));
    }
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(staged != nullptr);
    if (staged == nullptr) {
        return;
    }
    std::vector<FileRecord> rows;
    CHECK(readFiles(*staged, rows, &error));
    v8::metadata::cf::TextNode root;
    if (!parseStagedFormText(rows, form.uuid, &root, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    const v8::metadata::cf::TextNode* group = findFormItemRecord(root, u"Группа1");
    CHECK(group != nullptr);
    if (group == nullptr) {
        return;
    }
    CHECK_EQ(group->children.size(), 30u);
    if (group->children.size() != 30) {
        return;
    }
    // Поле 1 — номер и UUID класса элемента; у группы это пара, а не голый
    // номер, как у группы без номера в выгрузке.
    CHECK(group->children[1].isList());
    CHECK_EQ(group->children[1].children.size(), 2u);
    CHECK(group->children[1].children[1].scalar() == u"02023637-7868-4a5f-8576-835a76e0c9ba");
    // Поле 5 — вид 5 (обычная группа), поле 7 — заголовок `{1,1,{"ru","…"}}`.
    CHECK_EQ(group->children[5].toInteger(), 5);
    CHECK_EQ(group->children[7].children.size(), 3u);
    CHECK(group->children[7].children[2].children[1].scalar() == u"Группа 1");
    // Поле 20 — узел расположения из двадцати девяти полей.
    const v8::metadata::cf::TextNode& layout = group->children[20];
    CHECK(layout.isList());
    CHECK_EQ(layout.children.size(), 29u);
    CHECK_EQ(layout.children[0].toInteger(), 29);
    // Ориентация пишется всегда (поля 1, 22, 27): у группы по умолчанию она
    // вертикальная, как у созданной в Конфигураторе.
    CHECK_EQ(layout.children[1].toInteger(), 0);
    CHECK_EQ(layout.children[22].toInteger(), 0);
    CHECK_EQ(layout.children[27].toInteger(), 0);
    // Поле 3 — представление, поле 4 — показ заголовка, поля 10, 24, 28 —
    // поведение; у группы по умолчанию в записи остаются платформенные
    // пометки «не задано»: 2 (слабое разделение) и 1,0,3.
    CHECK_EQ(layout.children[3].toInteger(), 2);
    CHECK_EQ(layout.children[4].toInteger(), 1);
    CHECK_EQ(layout.children[10].toInteger(), 1);
    CHECK_EQ(layout.children[24].toInteger(), 0);
    CHECK_EQ(layout.children[28].toInteger(), 3);
    // Поле 21 — счётчик детей пустой группы, дальше хвост `1,0,1`.
    CHECK_EQ(group->children[21].toInteger(), 0);
    CHECK_EQ(group->children[22].toInteger(), 1);
    CHECK_EQ(group->children[23].toInteger(), 0);
    CHECK_EQ(group->children[24].toInteger(), 1);
    // Поле 25 — подсказка, вложенная декорация из тридцати четырёх полей.
    const v8::metadata::cf::TextNode& tooltip = group->children[25];
    CHECK(tooltip.isList());
    CHECK_EQ(tooltip.children.size(), 34u);
    CHECK_EQ(tooltip.children[0].toInteger(), 12);
    CHECK(tooltip.children[6].scalar() == u"Группа1РасширеннаяПодсказка");
    CHECK_EQ(tooltip.children[1].children[0].toInteger(),
             group->children[1].children[0].toInteger() + 1);
    CHECK_EQ(group->children[26].toInteger(), 0);
    CHECK_EQ(group->children[27].toInteger(), 3);
    CHECK_EQ(group->children[28].toInteger(), 3);
    CHECK_EQ(group->children[29].toInteger(), 0);

    // Свойства группы: «всегда горизонтальная» (поля 1, 22, 27 — 1, 1, 3),
    // обычное поведение (0, 0, 0), обычное представление (3), скрытый
    // заголовок (0).
    const v8::metadata::cf::TextNode* styled = findFormItemRecord(root, u"Группа2");
    CHECK(styled != nullptr);
    if (styled != nullptr && styled->children.size() > 20) {
        const v8::metadata::cf::TextNode& node = styled->children[20];
        CHECK_EQ(node.children[1].toInteger(), 1);
        CHECK_EQ(node.children[22].toInteger(), 1);
        CHECK_EQ(node.children[27].toInteger(), 3);
        CHECK_EQ(node.children[3].toInteger(), 3);
        CHECK_EQ(node.children[4].toInteger(), 0);
        CHECK_EQ(node.children[10].toInteger(), 0);
        CHECK_EQ(node.children[24].toInteger(), 0);
        CHECK_EQ(node.children[28].toInteger(), 0);
    }
    // Сворачиваемая группа: поведение `1,1,1` и признак «свёрнута» в поле 12.
    const v8::metadata::cf::TextNode* folding = findFormItemRecord(root, u"Группа4");
    CHECK(folding != nullptr);
    if (folding != nullptr && folding->children.size() > 20) {
        const v8::metadata::cf::TextNode& node = folding->children[20];
        CHECK_EQ(node.children[10].toInteger(), 1);
        CHECK_EQ(node.children[24].toInteger(), 1);
        CHECK_EQ(node.children[28].toInteger(), 1);
        CHECK_EQ(node.children[12].toInteger(), 1);
    }
    // Полный набор свойств группы из замера ADR-0185: часть лежит в самой
    // записи элемента (доступность, «только чтение», размеры, растяжение,
    // цвет текста заголовка), часть — в узле расположения (отступы,
    // выравнивания, «через интервал», ширина колонок, выравнивание детей,
    // представление управления, фон и заголовок свёрнутой группы).
    const v8::metadata::cf::TextNode* full = findFormItemRecord(root, u"Группа5");
    CHECK(full != nullptr);
    if (full != nullptr && full->children.size() > 28) {
        CHECK_EQ(full->children[10].toInteger(), 0);
        CHECK_EQ(full->children[11].toInteger(), 1);
        CHECK_EQ(full->children[12].toInteger(), 30);
        CHECK_EQ(full->children[13].toInteger(), 4);
        CHECK_EQ(full->children[14].toInteger(), 1);
        CHECK_EQ(full->children[15].toInteger(), 0);
        // Цвет текста заголовка: `{3,0,{R+G*256+B*65536}}`, #00FF00 — 65280.
        const v8::metadata::cf::TextNode& titleColor = full->children[16];
        CHECK(titleColor.isList());
        CHECK_EQ(titleColor.children.size(), 3u);
        CHECK_EQ(titleColor.children[0].toInteger(), 3);
        CHECK_EQ(titleColor.children[1].toInteger(), 0);
        CHECK_EQ(titleColor.children[2].children[0].toInteger(), 65280);
        CHECK_EQ(full->children[22].toInteger(), 1);
        CHECK_EQ(full->children[23].toInteger(), 7);
        CHECK_EQ(full->children[27].toInteger(), 2);
        CHECK_EQ(full->children[28].toInteger(), 1);
        const v8::metadata::cf::TextNode& node = full->children[20];
        CHECK(node.isList());
        CHECK_EQ(node.children.size(), 29u);
        CHECK_EQ(node.children[1].toInteger(), 1);
        CHECK_EQ(node.children[2].toInteger(), 1);
        CHECK_EQ(node.children[3].toInteger(), 3);
        CHECK_EQ(node.children[4].toInteger(), 0);
        // Фон: #123456 — 5649426 (B<<16 | G<<8 | R).
        const v8::metadata::cf::TextNode& back = node.children[9];
        CHECK(back.isList());
        CHECK_EQ(back.children[0].toInteger(), 3);
        CHECK_EQ(back.children[1].toInteger(), 0);
        CHECK_EQ(back.children[2].children[0].toInteger(), 5649426);
        CHECK_EQ(node.children[10].toInteger(), 1);
        CHECK_EQ(node.children[11].toInteger(), 1);
        CHECK_EQ(node.children[12].toInteger(), 1);
        CHECK_EQ(node.children[13].toInteger(), 0);
        CHECK_EQ(node.children[14].children[2].children[1].scalar(), u"Свёрнуто");
        CHECK_EQ(node.children[15].toInteger(), 2);
        CHECK_EQ(node.children[16].toInteger(), 5);
        CHECK_EQ(node.children[17].toInteger(), 1);
        CHECK_EQ(node.children[18].toInteger(), 2);
        CHECK_EQ(node.children[19].toInteger(), 1);
        CHECK_EQ(node.children[20].toInteger(), 3);
    }
}

/// Шрифт заголовка, сочетание клавиш, формат, текущая строка и путь заголовка
/// — замер 8.3.27 (ADR-0186): шрифт и сочетание клавиш лежат в самой записи
/// элемента (поля 17 и 18), остальные три — в узле расположения (поля 5, 6 и
/// 25).  Проверяются и отказы: неизвестный элемент стиля, недопустимая клавиша
/// и путь не к реквизиту объекта.
V8_TEST(metadata_group_title_font_shortcut_and_layout_extras) {
    TempFile file("group-font");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));

        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"ГруппаШрифт";
        group.title = u"Шрифт";
        group.titleFont.write = true;
        group.titleFont.styleRef = u"style:NormalTextFont";
        group.titleFont.hasFlags = true;
        group.titleFont.bold = true;
        group.titleFont.scale = 150;
        group.writeShortcut = true;
        group.shortcut = u"Ctrl+S";
        group.writeFormat = true;
        group.format = u"ЧДЦ=2";
        group.currentRowUse = 1;
        group.writeTitleDataPath = true;
        group.titleDataPath = u"Объект.Наименование";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));

        v8::metadata::FormWriteResult rejected;
        v8::metadata::FormGroupDraft badStyle = group;
        badStyle.name = u"ГруппаСтиль";
        badStyle.titleFont.styleRef = u"style:КрупныйШрифт";
        CHECK(!v8::metadata::addFormGroup(*editor, badStyle, &rejected, &error));
        CHECK(error.find(u"не записывается") != std::u16string::npos);

        v8::metadata::FormGroupDraft badKey = group;
        badKey.name = u"ГруппаКлавиша";
        badKey.shortcut = u"Delete";
        CHECK(!v8::metadata::addFormGroup(*editor, badKey, &rejected, &error));
        CHECK(error.find(u"неизвестна") != std::u16string::npos);

        v8::metadata::FormGroupDraft badPath = group;
        badPath.name = u"ГруппаПуть";
        badPath.titleDataPath = u"Объект.Артикул.Вид";
        CHECK(!v8::metadata::addFormGroup(*editor, badPath, &rejected, &error));
        CHECK(error.find(u"только реквизит объекта") != std::u16string::npos);
        CHECK(editor->save(&error));
    }
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(staged != nullptr);
    if (staged == nullptr) {
        return;
    }
    std::vector<FileRecord> rows;
    CHECK(readFiles(*staged, rows, &error));
    v8::metadata::cf::TextNode root;
    if (!parseStagedFormText(rows, form.uuid, &root, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    const v8::metadata::cf::TextNode* record = findFormItemRecord(root, u"ГруппаШрифт");
    CHECK(record != nullptr);
    if (record == nullptr || record->children.size() < 29) {
        return;
    }
    // Поле 17 — шрифт: режим 2 (ссылка на элемент стиля), биты начертаний
    // 4|8|16|32 = 60 плюс 512 — масштаб не умолчательный, номер
    // NormalTextFont (-31), значения по битам (жирность 700, остальные 0) и
    // пара «1, масштаб».
    const v8::metadata::cf::TextNode& font = record->children[17];
    CHECK(font.isList());
    CHECK_EQ(font.children.size(), 10u);
    if (font.children.size() == 10u) {
        CHECK_EQ(font.children[0].toInteger(), 7);
        CHECK_EQ(font.children[1].toInteger(), 2);
        CHECK_EQ(font.children[2].toInteger(), 572);
        CHECK_EQ(font.children[3].children[0].toInteger(), -31);
        CHECK_EQ(font.children[4].toInteger(), 700);
        CHECK_EQ(font.children[5].toInteger(), 0);
        CHECK_EQ(font.children[6].toInteger(), 0);
        CHECK_EQ(font.children[7].toInteger(), 0);
        CHECK_EQ(font.children[8].toInteger(), 1);
        CHECK_EQ(font.children[9].toInteger(), 150);
    }
    // Поле 18 — сочетание клавиш: Ctrl+S → {0, 83, 8}.
    const v8::metadata::cf::TextNode& shortcut = record->children[18];
    CHECK(shortcut.isList());
    CHECK_EQ(shortcut.children.size(), 3u);
    if (shortcut.children.size() == 3u) {
        CHECK_EQ(shortcut.children[0].toInteger(), 0);
        CHECK_EQ(shortcut.children[1].toInteger(), 83);
        CHECK_EQ(shortcut.children[2].toInteger(), 8);
    }
    // Поле 5 — путь заголовка `{2,{1},{-3}}`, поле 6 — формат
    // `{1,1,{"ru","ЧДЦ=2"}}`, поле 25 — текущая строка (DontUse = 1).
    const v8::metadata::cf::TextNode& layout = record->children[20];
    CHECK(layout.isList());
    CHECK_EQ(layout.children.size(), 29u);
    if (layout.children.size() == 29u) {
        CHECK_EQ(layout.children[5].children.size(), 3u);
        CHECK_EQ(layout.children[5].children[0].toInteger(), 2);
        CHECK_EQ(layout.children[5].children[1].children[0].toInteger(), 1);
        CHECK_EQ(layout.children[5].children[2].children[0].toInteger(), -3);
        CHECK_EQ(layout.children[6].children[2].children[1].scalar(), u"ЧДЦ=2");
        CHECK_EQ(layout.children[25].toInteger(), 1);
    }
}

/// Запись в базу принимает и папку файловой базы, и сам файл: команды чтения
/// так умели всегда, а запись папку отдавала в проверку занятости, Windows
/// отказывал в эксклюзивном открытии каталога, и пользователь видел «файл базы
/// открыт другой программой» вместо работы.
V8_TEST(metadata_editor_opens_file_infobase_directory) {
    TempDir directory("editor");
    CHECK(directory.valid());
    if (!directory.valid()) {
        return;
    }
    CHECK(directory.writeDataFile(v8test::buildConfigDatabase()));
    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(directory.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        CHECK(editor->save(&error));
    }

    // Папка без файла данных — понятный отказ, а не «открыт другой программой».
    TempDir empty("empty");
    CHECK(empty.valid());
    if (empty.valid()) {
        const std::unique_ptr<v8::storage::DatabaseEditor> missing =
            v8::storage::DatabaseEditor::open(empty.path(), optionsNoBackup(), &error);
        CHECK(missing == nullptr);
        CHECK(error.find(u"1Cv8.1CD") != std::u16string::npos);
    }
}

/// Правка свойств группы на месте (`form set-item-db`) — ADR-0185: свойства
/// пишутся в те же положения, что и при создании, а у страницы те же
/// положения заняты другим, поэтому правка отклоняется.
V8_TEST(metadata_update_group_properties_in_place) {
    TempFile file("update-group-properties");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));

        v8::metadata::FormItemUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.name = u"Группа1";
        update.updateHorizontalSpacing = true;
        update.horizontalSpacing = 3;
        update.updateVerticalSpacing = true;
        update.verticalSpacing = 1;
        update.updateHorizontalAlign = true;
        update.horizontalAlign = 2;
        update.updateVerticalAlign = true;
        update.verticalAlign = 0;
        update.updateThroughAlign = true;
        update.throughAlign = 0;
        update.updateShowLeftMargin = true;
        update.showLeftMargin = false;
        update.updateChildItemsWidth = true;
        update.childItemsWidth = 3;
        update.updateChildrenAlign = true;
        update.childrenAlign = 5;
        update.updateControlRepresentation = true;
        update.controlRepresentation = 1;
        update.updateStretch = true;
        update.horizontalStretch = 1;
        update.verticalStretch = 0;
        update.updateToolTipRepresentation = true;
        update.toolTipRepresentation = 3;
        update.updateBackColor = true;
        update.backColor = u"#00FF00";
        update.updateTitleTextColor = true;
        update.titleTextColor = u"#000080";
        update.updateCollapsedTitle = true;
        update.collapsedTitle = u"Развернуть";
        update.updateWidth = true;
        update.width = 12;
        update.updateEnabled = true;
        update.enabled = false;
        CHECK(v8::metadata::updateFormItem(*editor, update, &form, &error));

        // Страница: те же положения записи заняты блоком {18,…}, поэтому
        // свойства обычной группы к ней не пишутся.
        v8::metadata::FormPagesDraft pages;
        pages.catalog = u"Справочник1";
        pages.form = u"Цель";
        pages.name = u"Страницы1";
        CHECK(v8::metadata::addFormPages(*editor, pages, &form, &error));
        v8::metadata::FormPageDraft page;
        page.catalog = u"Справочник1";
        page.form = u"Цель";
        page.pages = u"Страницы1";
        page.name = u"Страница1";
        CHECK(v8::metadata::addFormPage(*editor, page, &form, &error));
        v8::metadata::FormItemUpdate pageUpdate;
        pageUpdate.catalog = u"Справочник1";
        pageUpdate.form = u"Цель";
        pageUpdate.name = u"Страница1";
        pageUpdate.updateHorizontalSpacing = true;
        pageUpdate.horizontalSpacing = 2;
        v8::metadata::FormWriteResult pageResult;
        CHECK(!v8::metadata::updateFormItem(*editor, pageUpdate, &pageResult, &error));
        CHECK(editor->save(&error));
    }
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(staged != nullptr);
    if (staged == nullptr) {
        return;
    }
    std::vector<FileRecord> rows;
    CHECK(readFiles(*staged, rows, &error));
    v8::metadata::cf::TextNode root;
    if (!parseStagedFormText(rows, form.uuid, &root, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    const v8::metadata::cf::TextNode* group = findFormItemRecord(root, u"Группа1");
    CHECK(group != nullptr);
    if (group == nullptr || group->children.size() < 29) {
        return;
    }
    CHECK_EQ(group->children[10].toInteger(), 0);
    CHECK_EQ(group->children[12].toInteger(), 12);
    CHECK_EQ(group->children[14].toInteger(), 1);
    CHECK_EQ(group->children[15].toInteger(), 0);
    CHECK_EQ(group->children[23].toInteger(), 3);
    const v8::metadata::cf::TextNode& layout = group->children[20];
    CHECK(layout.isList());
    if (layout.isList() && layout.children.size() >= 21) {
        CHECK_EQ(layout.children[2].toInteger(), 3);
        CHECK_EQ(layout.children[11].toInteger(), 1);
        CHECK_EQ(layout.children[13].toInteger(), 0);
        CHECK_EQ(layout.children[15].toInteger(), 3);
        CHECK_EQ(layout.children[16].toInteger(), 1);
        CHECK_EQ(layout.children[17].toInteger(), 2);
        CHECK_EQ(layout.children[18].toInteger(), 0);
        CHECK_EQ(layout.children[19].toInteger(), 0);
        CHECK_EQ(layout.children[20].toInteger(), 5);
        CHECK_EQ(layout.children[14].children[2].children[1].scalar(), u"Развернуть");
        // Фон #00FF00 — 65280, цвет текста заголовка #000080 — 0x800000 = 8388608.
        CHECK_EQ(layout.children[9].children[2].children[0].toInteger(), 65280);
        CHECK_EQ(group->children[16].children[2].children[0].toInteger(), 8388608);
    }
}


/// Отказы свойств группы (ADR-0185): недопустимые значения отклоняются до
/// записи, а база остаётся прежней.
V8_TEST(metadata_group_properties_reject_unmeasured_values) {
    TempFile file("group-properties-reject");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        group.horizontalSpacing = 2;
        group.verticalSpacing = 5;
        group.horizontalAlign = 1;
        group.verticalAlign = 2;
        group.throughAlign = 1;
        group.showLeftMargin = 0;
        group.childItemsWidth = 1;
        group.childrenAlign = 3;
        group.controlRepresentation = 1;
        group.behavior = 1;
        group.collapsed = 1;
        group.collapsedTitle = u"Свёрнуто";
        group.writeBackColor = true;
        group.backColor = u"#123456";
        group.writeTitleTextColor = true;
        group.titleTextColor = u"#00FF00";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));

        v8::metadata::FormWriteResult rejected;
        v8::metadata::FormGroupDraft badSpacing = group;
        badSpacing.name = u"Группа2";
        badSpacing.horizontalSpacing = 7;
        CHECK(!v8::metadata::addFormGroup(*editor, badSpacing, &rejected, &error));
        CHECK(error.find(u"Отступ по горизонтали") != std::u16string::npos);

        v8::metadata::FormGroupDraft badChildren = group;
        badChildren.name = u"Группа3";
        badChildren.childrenAlign = 4;
        CHECK(!v8::metadata::addFormGroup(*editor, badChildren, &rejected, &error));
        CHECK(error.find(u"не измерено") != std::u16string::npos);

        v8::metadata::FormGroupDraft badColor = group;
        badColor.name = u"Группа4";
        badColor.backColor = u"red";
        CHECK(!v8::metadata::addFormGroup(*editor, badColor, &rejected, &error));
        CHECK(error.find(u"#RRGGBB") != std::u16string::npos);

        v8::metadata::FormGroupDraft badToolTip = group;
        badToolTip.name = u"Группа5";
        badToolTip.toolTipRepresentation = 4;
        CHECK(!v8::metadata::addFormGroup(*editor, badToolTip, &rejected, &error));
        CHECK(error.find(u"не измерено") != std::u16string::npos);
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::metadata::cf::TextNode root;
        CHECK(parseStagedFormText(rows, form.uuid, &root, &error));
        CHECK(findFormItemRecord(root, u"Группа1") != nullptr);
        CHECK(findFormItemRecord(root, u"Группа2") == nullptr);
        CHECK(findFormItemRecord(root, u"Группа3") == nullptr);
        CHECK(findFormItemRecord(root, u"Группа4") == nullptr);
        CHECK(findFormItemRecord(root, u"Группа5") == nullptr);
    }
}

/// Запись элемента формы в payload по имени: у узла поля (код 37) имя — шестое
/// поле, в отличие от групп (`findFormItemRecord` смотрит код 22).
const v8::metadata::cf::TextNode* findFieldFormRecord(
    const v8::metadata::cf::TextNode& node, std::u16string_view name) {
    if (node.isList() && node.children.size() > 6 && node.children[0].scalar() == u"37" &&
        node.children[6].isString() && node.children[6].scalar() == name) {
        return &node;
    }
    for (const v8::metadata::cf::TextNode& child : node.children) {
        if (const v8::metadata::cf::TextNode* found = findFieldFormRecord(child, name);
            found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

/// Запись обработчиков в двоичной форме (`form set-item-db --event`, замер
/// ADR-0192): `OnChange` — в поле 40 узла элемента, выбор — в запись узла
/// расположения `.39.36`; снятие возвращает запись `{0,1,0}`, а обработчики
/// соседних событий на месте.
V8_TEST(metadata_form_item_events_in_place) {
    TempFile file("form-item-events");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        v8::metadata::FormFieldDraft field;
        field.catalog = u"Справочник1";
        field.form = u"Цель";
        field.name = u"Код";
        CHECK(v8::metadata::addFormField(*editor, field, &form, &error));

        v8::metadata::FormItemUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.name = u"Код";
        update.events.set.push_back({u"OnChange", u"КодПриИзменении"});
        update.events.set.push_back({u"StartChoice", u"КодНачалоВыбора"});
        CHECK(v8::metadata::updateFormItem(*editor, update, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::metadata::cf::TextNode root;
        CHECK(parseStagedFormText(rows, form.uuid, &root, &error));
        const v8::metadata::cf::TextNode* field = findFieldFormRecord(root, u"Код");
        CHECK(field != nullptr);
        if (field == nullptr || field->children.size() <= 40) {
            return;
        }
        // `OnChange` — прямой потомок узла, поле 40.
        const v8::metadata::cf::TextNode& direct = field->children[40];
        CHECK(v8::metadata::isFormEventRecord(direct));
        CHECK_EQ(direct.children.size(), 8u);
        if (direct.children.size() == 8u) {
            CHECK_EQ(direct.children[2].value, u"КодПриИзменении");
        }
        // Выбор — в записи узла расположения `.39.36`.
        CHECK(field->children[39].isList());
        CHECK(field->children[39].children.size() > 36);
        const v8::metadata::cf::TextNode& nested = field->children[39].children[36];
        CHECK(v8::metadata::isFormEventRecord(nested));
        CHECK_EQ(nested.children.size(), 8u);
        if (nested.children.size() == 8u) {
            CHECK_EQ(nested.children[2].value, u"КодНачалоВыбора");
        }
        std::vector<v8::metadata::FormEventBinding> events;
        v8::metadata::readFormEvents(*field, &events);
        CHECK_EQ(events.size(), 2u);
    }
    // Снятие одного события оставляет другое: `OnChange` возвращается к
    // `{0,1,0}`, а выбор остаётся.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormItemUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.name = u"Код";
        update.events.remove.push_back(u"OnChange");
        CHECK(v8::metadata::updateFormItem(*editor, update, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::metadata::cf::TextNode root;
        CHECK(parseStagedFormText(rows, form.uuid, &root, &error));
        const v8::metadata::cf::TextNode* field = findFieldFormRecord(root, u"Код");
        CHECK(field != nullptr);
        if (field == nullptr || field->children.size() <= 40) {
            return;
        }
        CHECK_EQ(field->children[40].children.size(), 3u);
        CHECK_EQ(field->children[40].children[0].toInteger(), 0);
        CHECK(field->children[39].children.size() > 36);
        CHECK_EQ(field->children[39].children[36].children.size(), 8u);
        std::vector<v8::metadata::FormEventBinding> events;
        v8::metadata::readFormEvents(*field, &events);
        CHECK_EQ(events.size(), 1u);
        if (events.size() == 1u) {
            CHECK_EQ(events[0].name, u"StartChoice");
            CHECK_EQ(events[0].handler, u"КодНачалоВыбора");
        }
    }
    // Замена набора целиком — то, как сохраняет панель свойств конструктора
    // (`clear` и полный список, ADR-0195): прежний выбор исчезает, запись
    // остаётся разложенной по двум местам, как у платформы.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormItemUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.name = u"Код";
        update.events.clear = true;
        update.events.set.push_back({u"OnChange", u"КодЗаменён"});
        update.events.set.push_back({u"Clearing", u"КодОчищен"});
        CHECK(v8::metadata::updateFormItem(*editor, update, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::metadata::cf::TextNode root;
        CHECK(parseStagedFormText(rows, form.uuid, &root, &error));
        const v8::metadata::cf::TextNode* field = findFieldFormRecord(root, u"Код");
        CHECK(field != nullptr);
        if (field == nullptr) {
            return;
        }
        std::vector<v8::metadata::FormEventBinding> events;
        v8::metadata::readFormEvents(*field, &events);
        CHECK_EQ(events.size(), 2u);
        if (events.size() == 2u) {
            CHECK_EQ(events[0].name, u"OnChange");
            CHECK_EQ(events[0].handler, u"КодЗаменён");
            CHECK_EQ(events[1].name, u"Clearing");
            CHECK_EQ(events[1].handler, u"КодОчищен");
        }
    }
    // Неизмеренное событие отклоняется целиком: база остаётся прежней, а
    // обработчик не теряется молча.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormItemUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.name = u"Код";
        update.events.set.push_back({u"НетТакогоСобытия", u"Обработчик"});
        CHECK(!v8::metadata::updateFormItem(*editor, update, &form, &error));
        CHECK(error.find(u"не измерено") != std::u16string::npos);
        editor->discard();
    }
}

/// Применение конфигурации с двоичными файлами (ADR-0202).  У обычной формы
/// платформа хранит `Form.bin` — двоичный контейнер, который начинается с
/// `FF FF FF 7F`; после `/LoadConfigFromFiles` такие записи лежат в CONFIGSAVE,
/// и применение не имеет права читать их как текст (раньше падало целиком).
V8_TEST(metadata_apply_skips_binary_files) {
    TempFile file("apply-binary");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    v8::metadata::ApplyResult applied;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(editor->save(&error));
    }
    // Один и тот же двоичный файл в применённой и в неприменённой конфигурации,
    // содержимое разное: применение обязано перенести файл, а не разбирать его.
    const std::u16string binaryName = u"01d80ddd-dce5-4db3-beb5-f63c97cb05b9";
    const std::vector<std::uint8_t> appliedBytes = {0xFF, 0xFF, 0xFF, 0x7F, 0x00, 0x01};
    const std::vector<std::uint8_t> stagedBytes = {0xFF, 0xFF, 0xFF, 0x7F, 0x00, 0x02, 0x03};
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        const auto addBinaryRow = [&error](v8::storage::DatabaseEditor& target,
                                           const char16_t* table,
                                           const std::vector<std::uint8_t>& payload) {
            v8::storage::FieldValues values;
            values.emplace_back(u"FILENAME", u"01d80ddd-dce5-4db3-beb5-f63c97cb05b9");
            values.emplace_back(u"CREATION", u"2026-12-12 00:00:00");
            values.emplace_back(u"MODIFIED", u"2026-12-12 00:00:00");
            values.emplace_back(u"ATTRIBUTES", u"0");
            values.emplace_back(u"DATASIZE", u"0");
            values.emplace_back(u"PARTNO", u"0");
            std::uint32_t record = 0;
            if (!target.appendRecord(table, values, &record, &error)) {
                return false;
            }
            return target.setBlob(table, record, u"BINARYDATA",
                                  v8::storage::deflateStored(payload), &error);
        };
        CHECK(addBinaryRow(*editor, u"CONFIG", appliedBytes));
        CHECK(addBinaryRow(*editor, u"CONFIGSAVE", stagedBytes));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK_EQ(applied.filesApplied, 1u);
        CHECK(editor->save(&error));
    }
    // Файл переехал целиком: в CONFIG лежит содержимое из CONFIGSAVE.
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* appliedTable = database->findTable(u"CONFIG");
    CHECK(appliedTable != nullptr);
    const v8::storage::Table* stagedTable = database->findTable(u"CONFIGSAVE");
    CHECK(stagedTable != nullptr);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        return;
    }
    std::vector<FileRecord> appliedRows;
    std::vector<FileRecord> stagedRows;
    CHECK(readFiles(*appliedTable, appliedRows, &error));
    CHECK(readFiles(*stagedTable, stagedRows, &error));
    const FileRecord* transferred = nullptr;
    for (const FileRecord& row : appliedRows) {
        if (row.name == binaryName) {
            transferred = &row;
        }
    }
    CHECK(transferred != nullptr);
    if (transferred != nullptr) {
        CHECK(transferred->payload == stagedBytes);
        // DATASIZE — длина записанного deflate-потока, как у платформы.
        CHECK_EQ(transferred->dataSize,
                 v8::base::fromUtf8(std::to_string(transferred->storedSize)));
    }
    // Неприменённая конфигурация опустела.
    CHECK(stagedRows.empty());
}

/// Заготовка обработчика: директива и параметры из замера корпуса УТ 11.5.22
/// (ADR-0193), тело — строка из одного табулятора, строки CRLF.
V8_TEST(metadata_form_handler_signatures) {
    using v8::metadata::FormEventBinding;
    const auto server = v8::metadata::formHandlerSignature(u"Form", u"OnCreateAtServer");
    CHECK(server.known);
    CHECK_EQ(server.directive, u"НаСервере");
    CHECK_EQ(server.parameters, u"Отказ, СтандартнаяОбработка");
    const auto client = v8::metadata::formHandlerSignature(u"InputField", u"OnChange");
    CHECK(client.known);
    CHECK_EQ(client.directive, u"НаКлиенте");
    CHECK_EQ(client.parameters, u"Элемент");
    // У таблицы директивa без контекста — иначе платформа не скомпилирует.
    const auto noContext =
        v8::metadata::formHandlerSignature(u"Table", u"OnGetDataAtServer");
    CHECK(noContext.known);
    CHECK_EQ(noContext.directive, u"НаСервереБезКонтекста");
    CHECK_EQ(noContext.parameters, u"ИмяЭлемента, Настройки, Строки");
    // Сочетание, которого в корпусе нет: у обычной группы событий не бывает.
    CHECK(!v8::metadata::formHandlerSignature(u"UsualGroup", u"Click").known);

    CHECK_EQ(v8::metadata::formHandlerStub(u"Form", u"OnOpen", u"ПриОткрытии"),
             u"&НаКлиенте\r\nПроцедура ПриОткрытии(Отказ)\r\n\t\r\nКонецПроцедуры");

    // Объявление ищется без учёта регистра (BSL его не различает), но не в
    // комментарии и не по префиксу имени.
    CHECK(v8::metadata::formModuleHasHandler(
        u"&НаКлиенте\r\nПроцедура ПриОткрытии(Отказ)\r\nКонецПроцедуры\r\n",
        u"приоткрытии"));
    CHECK(!v8::metadata::formModuleHasHandler(
        u"// Процедура ПриОткрытии(Отказ)\r\n", u"ПриОткрытии"));
    CHECK(!v8::metadata::formModuleHasHandler(
        u"&НаКлиенте\r\nПроцедура ПриОткрытии2(Отказ)\r\nКонецПроцедуры\r\n",
        u"ПриОткрытии"));
    CHECK(v8::metadata::formModuleHasHandler(
        u"&НаСервере\r\nФункция Значение() Экспорт\r\nКонецФункции\r\n", u"Значение"));

    // Модуль без кода: заготовка целиком; повтор ничего не добавляет.
    std::u16string module;
    std::vector<std::u16string> created;
    std::u16string error;
    CHECK(v8::metadata::ensureFormHandlers(module, u"Form",
                                           {{u"OnOpen", u"ПриОткрытии"}}, &created,
                                           &error));
    CHECK_EQ(created.size(), 1u);
    CHECK_EQ(module,
             u"&НаКлиенте\r\nПроцедура ПриОткрытии(Отказ)\r\n\t\r\nКонецПроцедуры\r\n");
    created.clear();
    CHECK(v8::metadata::ensureFormHandlers(module, u"Form",
                                           {{u"OnOpen", u"ПриОткрытии"}}, &created,
                                           &error));
    CHECK(created.empty());

    // Модуль с кодом: новая процедура идёт через пустую строку.
    std::u16string existing =
        u"&НаСервере\r\nПроцедура ПриСозданииНаСервере(Отказ, СтандартнаяОбработка)\r\n"
        u"КонецПроцедуры\r\n";
    created.clear();
    CHECK(v8::metadata::ensureFormHandlers(existing, u"Form",
                                           {{u"OnClose", u"ПриЗакрытии"}}, &created,
                                           &error));
    CHECK_EQ(created.size(), 1u);
    CHECK_EQ(existing,
             u"&НаСервере\r\nПроцедура ПриСозданииНаСервере(Отказ, СтандартнаяОбработка)\r\n"
             u"КонецПроцедуры\r\n\r\n&НаКлиенте\r\nПроцедура ПриЗакрытии(ЗавершениеРаботы)\r\n"
             u"\t\r\nКонецПроцедуры\r\n");

    // Неизмеренное сочетание — ошибка, модуль не меняется.
    std::u16string untouched = u"&НаКлиенте\r\nПроцедура Тест()\r\nКонецПроцедуры\r\n";
    const std::u16string before = untouched;
    created.clear();
    error.clear();
    CHECK(!v8::metadata::ensureFormHandlers(untouched, u"UsualGroup",
                                            {{u"Click", u"Нажатие"}}, &created, &error));
    CHECK_EQ(untouched, before);
    CHECK(error.find(u"не измерено") != std::u16string::npos);

    // Текст модуля в виде базы: BOM убирается, одиночный LF становится CRLF.
    CHECK_EQ(v8::metadata::normalizeFormModule(u"\xFEFFА=1;\nБ=2;\r\n"),
             u"А=1;\r\nБ=2;\r\n");
    CHECK_EQ(v8::metadata::normalizeFormModule(u""), std::u16string());
}

/// Модуль формы в двоичной записи (`form module-db`/`set-module-db`, замер
/// ADR-0193): текст лежит третьим элементом корня, после заголовка.
V8_TEST(metadata_form_module_round_trip) {
    TempFile file("form-module");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    const std::u16string moduleText =
        u"&НаКлиенте\r\nПроцедура ПриОткрытии(Отказ)\r\n\tСообщить(1);\r\nКонецПроцедуры\r\n";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        CHECK(v8::metadata::updateFormModule(*editor, u"Справочник1", u"Цель", moduleText,
                                             nullptr, &error));
        CHECK(editor->save(&error));
    }
    {
        // Чтение видит текст модуля в CONFIGSAVE.
        v8::metadata::FormModuleInfo info;
        CHECK(v8::metadata::readFormModule(file.path(), u"Справочник1", u"Цель", &info,
                                           &error));
        CHECK(info.present);
        CHECK_EQ(info.uuid, form.uuid);
        CHECK_EQ(info.text, moduleText);
    }
    // Одиночный LF от вызывающей стороны приводится к CRLF: в базе модуль
    // лежит с CRLF, и выгрузка платформы возвращает его же.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(v8::metadata::updateFormModule(*editor, u"Справочник1", u"Цель",
                                             u"&НаКлиенте\nПроцедура Тест()\nКонецПроцедуры\n",
                                             nullptr, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::FormModuleInfo info;
        CHECK(v8::metadata::readFormModule(file.path(), u"Справочник1", u"Цель", &info,
                                           &error));
        CHECK_EQ(info.text, u"&НаКлиенте\r\nПроцедура Тест()\r\nКонецПроцедуры\r\n");
    }
    // Возвращаем исходный текст: следующие шаги теста ждут его.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(v8::metadata::updateFormModule(*editor, u"Справочник1", u"Цель", moduleText,
                                             nullptr, &error));
        CHECK(editor->save(&error));
    }
    {
        // Событие дописывает заготовку в тот же модуль, не теряя прежний код.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormEventsUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.events.set.push_back({u"OnClose", u"ПриЗакрытии"});
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::updateFormEvents(*editor, update, &result, &error));
        CHECK_EQ(result.handlersCreated.size(), 1u);
        if (result.handlersCreated.size() == 1u) {
            CHECK_EQ(result.handlersCreated[0], u"ПриЗакрытии");
        }
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::FormModuleInfo info;
        CHECK(v8::metadata::readFormModule(file.path(), u"Справочник1", u"Цель", &info,
                                           &error));
        CHECK(info.text.find(moduleText) == 0);
        CHECK(info.text.find(u"Процедура ПриЗакрытии(ЗавершениеРаботы)") !=
              std::u16string::npos);
        // Модуль пишется третьим элементом корня, заголовок остаётся первым.
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::metadata::cf::TextNode root;
        CHECK(parseStagedFormText(rows, form.uuid, &root, &error));
        CHECK(root.children.size() > 2);
        if (root.children.size() > 2) {
            CHECK(root.children[0].toInteger() >= 3);
            CHECK(root.children[1].isList());
            CHECK(root.children[2].isString());
            CHECK_EQ(root.children[2].scalar(), info.text);
        }
    }
    // `createHandlers = false`: событие пишется, модуль не меняется.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormEventsUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.createHandlers = false;
        update.events.set.push_back({u"BeforeClose", u"ПередЗакрытием"});
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::updateFormEvents(*editor, update, &result, &error));
        CHECK(result.handlersCreated.empty());
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::FormModuleInfo info;
        CHECK(v8::metadata::readFormModule(file.path(), u"Справочник1", u"Цель", &info,
                                           &error));
        CHECK(info.text.find(u"ПередЗакрытием") == std::u16string::npos);
    }
}
/// События самой формы в двоичной записи (`form set-events-db`, замер
/// ADR-0192): запись набора лежит среди полей заголовка и заменяется целиком.
V8_TEST(metadata_form_events_in_place) {
    TempFile file("form-events");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));

        v8::metadata::FormEventsUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.events.set.push_back({u"OnCreateAtServer", u"ПриСозданииНаСервере"});
        update.events.set.push_back({u"BeforeWrite", u"ПередЗаписью"});
        CHECK(v8::metadata::updateFormEvents(*editor, update, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::metadata::cf::TextNode root;
        CHECK(parseStagedFormText(rows, form.uuid, &root, &error));
        CHECK(root.children.size() > 1);
        if (root.children.size() <= 1) {
            return;
        }
        const v8::metadata::cf::TextNode& header = root.children[1];
        std::vector<v8::metadata::FormEventBinding> events;
        v8::metadata::readFormEvents(header, &events);
        CHECK_EQ(events.size(), 2u);
        if (events.size() == 2u) {
            CHECK_EQ(events[0].name, u"OnCreateAtServer");
            CHECK_EQ(events[0].handler, u"ПриСозданииНаСервере");
            // У формы справочника `BeforeWrite` — GUID-ом не-документного
            // варианта (9cc34712…, замер ADR-0191).
            CHECK_EQ(events[1].name, u"BeforeWrite");
            CHECK_EQ(events[1].handler, u"ПередЗаписью");
        }
    }
    // Снятие: запись снова `{0,1,0}` и обработчиков нет.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormEventsUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.events.clear = true;
        CHECK(v8::metadata::updateFormEvents(*editor, update, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::metadata::cf::TextNode root;
        CHECK(parseStagedFormText(rows, form.uuid, &root, &error));
        CHECK(root.children.size() > 1);
        if (root.children.size() <= 1) {
            return;
        }
        std::vector<v8::metadata::FormEventBinding> events;
        v8::metadata::readFormEvents(root.children[1], &events);
        CHECK(events.empty());
        // Модуль формы: заготовки процедур остаются — снятие обработчика
        // процедуру не удаляет, так же поступает и Конфигуратор (ADR-0193).
        CHECK(root.children.size() > 2);
        if (root.children.size() > 2) {
            CHECK(root.children[2].isString());
            const std::u16string& module = root.children[2].scalar();
            CHECK(module.find(u"&НаСервере\r\n"
                              u"Процедура ПриСозданииНаСервере(Отказ, СтандартнаяОбработка)\r\n"
                              u"\t\r\nКонецПроцедуры\r\n") != std::u16string::npos);
            CHECK(module.find(u"&НаКлиенте\r\n"
                              u"Процедура ПередЗаписью(Отказ, ПараметрыЗаписи)\r\n"
                              u"\t\r\nКонецПроцедуры\r\n") != std::u16string::npos);
        }
    }
}

V8_TEST(metadata_add_button_to_form_without_platform) {
    TempFile file("add-button");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));

        v8::metadata::FormButtonDraft button;
        button.catalog = u"Справочник1";
        button.form = u"Цель";
        button.name = u"КнопкаЗаписать";
        button.title = u"Записать";
        button.action = u"ОбработчикЗаписи";
        CHECK(v8::metadata::addFormButton(*editor, button, &form, &error));
        // Действие команды — процедура модуля формы: заготовка дописывается
        // так же, как для обработчика события (замер ADR-0193).
        CHECK_EQ(form.handlersCreated.size(), 1u);
        if (form.handlersCreated.size() == 1u) {
            CHECK_EQ(form.handlersCreated[0], u"ОбработчикЗаписи");
        }

        // Имя элемента в форме уникально: повторная кнопка отклоняется и
        // результат отклонённой записи не затирает uuid удачной.
        v8::metadata::FormWriteResult rejected;
        v8::metadata::FormButtonDraft duplicate = button;
        CHECK(!v8::metadata::addFormButton(*editor, duplicate, &rejected, &error));
        CHECK(error.find(u"уже есть в форме") != std::u16string::npos);

        // На краю порядка переставлять нечего.
        v8::metadata::FormItemMove move;
        move.catalog = u"Справочник1";
        move.form = u"Цель";
        move.name = u"КнопкаЗаписать";
        move.offset = -1;
        CHECK(!v8::metadata::moveFormItem(*editor, move, &rejected, &error));
        CHECK(error.find(u"краю порядка") != std::u16string::npos);
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        bool button = false;
        bool handler = false;
        for (const FileRecord& row : rows) {
            if (row.name != form.uuid + u".0") {
                continue;
            }
            const std::string text = textOf(row);
            button = text.find("\"КнопкаЗаписать\"") != std::string::npos &&
                     text.find("\"КнопкаЗаписатьКоманда\"") != std::string::npos &&
                     text.find("\"ОбработчикЗаписи\"") != std::string::npos &&
                     text.find("\"Записать\"") != std::string::npos;
            // Модуль формы — третий элемент корня: заготовка действия команды.
            handler = text.find("\"&НаКлиенте\r\nПроцедура ОбработчикЗаписи(Команда)") !=
                      std::string::npos;
        }
        CHECK(button);
        CHECK(handler);
    }
}

V8_TEST(metadata_add_decoration_to_form_without_platform) {
    TempFile file("add-decoration");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));

        // Надпись на верхнем уровне: имя, заголовок, подсказка и служебное
        // контекстное меню получают номера после последнего элемента формы.
        v8::metadata::FormDecorationDraft decoration;
        decoration.catalog = u"Справочник1";
        decoration.form = u"Цель";
        decoration.name = u"Надпись1";
        decoration.title = u"Наша надпись";
        CHECK(v8::metadata::addFormDecoration(*editor, decoration, &form, &error));

        // Имя элемента в форме уникально.
        v8::metadata::FormWriteResult rejected;
        CHECK(!v8::metadata::addFormDecoration(*editor, decoration, &rejected, &error));
        CHECK(error.find(u"уже есть в форме") != std::u16string::npos);

        // Группа, и в неё — вторая надпись: контейнер с полями принимает
        // декорацию, ссылка на элемент коллекции у неё своя.
        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        group.title = u"Группа 1";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));
        v8::metadata::FormDecorationDraft nested = decoration;
        nested.name = u"Надпись2";
        nested.group = u"Группа1";
        CHECK(v8::metadata::addFormDecoration(*editor, nested, &form, &error));

        // Надпись в надпись не кладётся: контейнером может быть только
        // группа или страница.
        v8::metadata::FormDecorationDraft wrongParent = decoration;
        wrongParent.name = u"Надпись3";
        wrongParent.group = u"Надпись1";
        CHECK(!v8::metadata::addFormDecoration(*editor, wrongParent, &rejected, &error));
        CHECK(error.find(u"не группа и не страница") != std::u16string::npos);
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        bool decorations = false;
        for (const FileRecord& row : rows) {
            if (row.name != form.uuid + u".0") {
                continue;
            }
            const std::string text = textOf(row);
            decorations =
                text.find("\"Надпись1\"") != std::string::npos &&
                text.find("\"Наша надпись\"") != std::string::npos &&
                text.find("\"Надпись1РасширеннаяПодсказка\"") != std::string::npos &&
                text.find("\"Надпись2\"") != std::string::npos &&
                // UUID ссылки на элемент коллекции различает класс элемента:
                // у декораций он свой, у групп другой.
                text.find("3d3cb80c-508b-41fa-8a18-680cdf5f1712") != std::string::npos;
        }
        CHECK(decorations);
    }
}

V8_TEST(metadata_add_pages_to_form_without_platform) {
    TempFile file("add-pages");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));

        // Группа страниц: вид 3 и блок закладок, заголовок над закладками.
        v8::metadata::FormPagesDraft pages;
        pages.catalog = u"Справочник1";
        pages.form = u"Цель";
        pages.name = u"Страницы1";
        pages.title = u"Наши страницы";
        CHECK(v8::metadata::addFormPages(*editor, pages, &form, &error));

        // Имя элемента в форме уникально.
        v8::metadata::FormWriteResult rejected;
        CHECK(!v8::metadata::addFormPages(*editor, pages, &rejected, &error));
        CHECK(error.find(u"уже есть в форме") != std::u16string::npos);

        // Страница ложится только в группу страниц: группа — не контейнер.
        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        group.title = u"Группа 1";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));
        v8::metadata::FormPageDraft page;
        page.catalog = u"Справочник1";
        page.form = u"Цель";
        page.pages = u"Группа1";
        page.name = u"СтраницаМимо";
        CHECK(!v8::metadata::addFormPage(*editor, page, &rejected, &error));
        CHECK(error.find(u"не группа страниц") != std::u16string::npos);

        page.pages = u"Страницы1";
        page.name = u"Страница1";
        page.title = u"Первая";
        CHECK(v8::metadata::addFormPage(*editor, page, &form, &error));
        page.name = u"Страница2";
        page.title.clear();
        CHECK(v8::metadata::addFormPage(*editor, page, &form, &error));

        // Кнопка внутри страницы: запись та же, что в панели, а первая кнопка
        // формы дописывает в заголовок четыре поля интерфейса (ADR-0177).
        v8::metadata::FormButtonDraft button;
        button.catalog = u"Справочник1";
        button.form = u"Цель";
        button.name = u"КнопкаСтраницы";
        button.group = u"Страница1";
        CHECK(v8::metadata::addFormButton(*editor, button, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        bool pages = false;
        for (const FileRecord& row : rows) {
            if (row.name != form.uuid + u".0") {
                continue;
            }
            const std::string text = textOf(row);
            pages = text.find("\"Страницы1\"") != std::string::npos &&
                    text.find("\"Наши страницы\"") != std::string::npos &&
                    text.find("\"Страницы1РасширеннаяПодсказка\"") != std::string::npos &&
                    text.find("\"Страница1\"") != std::string::npos &&
                    text.find("\"Страница2\"") != std::string::npos &&
                    text.find("\"КнопкаСтраницы\"") != std::string::npos &&
                    // Вид группы отличает страницы (3) и страницу (4).
                    text.find("0,3,\"Страницы1\"") != std::string::npos &&
                    text.find("0,4,\"Страница1\"") != std::string::npos &&
                    // Ссылка на элемент коллекции у групп и страниц одна.
                    text.find("cd5394d0-7dda-4b56-8927-93ccbe967a01") != std::string::npos;
        }
        CHECK(pages);
    }
}

V8_TEST(metadata_move_field_to_group_and_page_without_platform) {
    TempFile file("move-field-page");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));

        // Приёмники: две группы подряд и страница в группе страниц.  Вторая
        // группа остаётся пустой — клон «Основной» не приносит её элементов,
        // а вторая подряд addFormGroup не затирает первую (ADR-0181).
        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        group.title = u"Группа 1";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));
        group.name = u"ГруппаПустая";
        group.title = u"Пустая";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));
        v8::metadata::FormPagesDraft pages;
        pages.catalog = u"Справочник1";
        pages.form = u"Цель";
        pages.name = u"Страницы1";
        pages.title = u"Наши страницы";
        CHECK(v8::metadata::addFormPages(*editor, pages, &form, &error));
        v8::metadata::FormPageDraft page;
        page.catalog = u"Справочник1";
        page.form = u"Цель";
        page.pages = u"Страницы1";
        page.name = u"Страница1";
        page.title = u"Первая";
        CHECK(v8::metadata::addFormPage(*editor, page, &form, &error));

        // Два поля: addFormField кладёт их на верхний уровень формы.
        v8::metadata::FormFieldDraft field;
        field.catalog = u"Справочник1";
        field.form = u"Цель";
        field.name = u"Код";
        CHECK(v8::metadata::addFormField(*editor, field, &form, &error));
        field.name = u"Наименование";
        CHECK(v8::metadata::addFormField(*editor, field, &form, &error));

        // Поле в группу, затем оно же на страницу, затем второе поле в группу:
        // и поле, и приёмник ищутся по всему дереву, страница лежит в группе
        // страниц.
        v8::metadata::FormFieldGroupMove move;
        move.catalog = u"Справочник1";
        move.form = u"Цель";
        move.field = u"Код";
        move.group = u"Группа1";
        CHECK(v8::metadata::moveFormFieldToGroup(*editor, move, &form, &error));
        move.group = u"Страница1";
        CHECK(v8::metadata::moveFormFieldToGroup(*editor, move, &form, &error));
        move.field = u"Наименование";
        move.group = u"Группа1";
        CHECK(v8::metadata::moveFormFieldToGroup(*editor, move, &form, &error));

        // Отказы: группа страниц, недопустимый приёмник, повтор, не то поле.
        v8::metadata::FormWriteResult rejected;
        move.field = u"Наименование";
        move.group = u"Страницы1";
        CHECK(!v8::metadata::moveFormFieldToGroup(*editor, move, &rejected, &error));
        CHECK(error.find(u"группа страниц") != std::u16string::npos);
        move.group = u"Код";
        CHECK(!v8::metadata::moveFormFieldToGroup(*editor, move, &rejected, &error));
        CHECK(error.find(u"не группа и не страница") != std::u16string::npos);
        move.field = u"Группа1";
        move.group = u"Страница1";
        CHECK(!v8::metadata::moveFormFieldToGroup(*editor, move, &rejected, &error));
        CHECK(error.find(u"не поле ввода") != std::u16string::npos);
        move.field = u"Код";
        move.group = u"Страница1";
        CHECK(!v8::metadata::moveFormFieldToGroup(*editor, move, &rejected, &error));
        CHECK(error.find(u"уже в") != std::u16string::npos);
        move.group = u"НетТакой";
        CHECK(!v8::metadata::moveFormFieldToGroup(*editor, move, &rejected, &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::form::Form stagedForm;
        CHECK(parseStagedForm(rows, form.uuid, &stagedForm, &error));
        CHECK(findFormItem(stagedForm.items, u"Код") != nullptr);
        CHECK(findFormItem(stagedForm.items, u"Наименование") != nullptr);

        // Поле на странице: вид группы 4 — страница, 5 — обычная группа.
        const v8::form::Item* page = findFormItem(stagedForm.items, u"Страница1");
        CHECK(page != nullptr);
        if (page != nullptr) {
            CHECK_EQ(page->groupKind, 4);
            CHECK(findFormItem(page->children, u"Код") != nullptr);
            CHECK(findFormItem(page->children, u"Наименование") == nullptr);
        }
        const v8::form::Item* group = findFormItem(stagedForm.items, u"Группа1");
        CHECK(group != nullptr);
        if (group != nullptr) {
            CHECK_EQ(group->groupKind, 5);
            CHECK(findFormItem(group->children, u"Наименование") != nullptr);
            CHECK(findFormItem(group->children, u"Код") == nullptr);
        }
        // Пустая группа: клон «Основной» не приносит её элементов (ADR-0181).
        const v8::form::Item* empty = findFormItem(stagedForm.items, u"ГруппаПустая");
        CHECK(empty != nullptr);
        if (empty != nullptr) {
            CHECK(findFormItem(empty->children, u"Код") == nullptr);
            CHECK(findFormItem(empty->children, u"Наименование") == nullptr);
        }
        // Оба поля ушли из «Основной»: источник остался пустым.
        for (const v8::form::Item& item : stagedForm.items) {
            if (item.name != u"Основная") {
                continue;
            }
            CHECK(findFormItem(item.children, u"Код") == nullptr);
            CHECK(findFormItem(item.children, u"Наименование") == nullptr);
        }
    }
}

V8_TEST(metadata_move_field_out_of_group_and_order_without_platform) {
    TempFile file("field-out-order");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));

        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        group.title = u"Группа 1";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));
        group.name = u"Группа2";
        group.title = u"Группа 2";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));
        v8::metadata::FormPagesDraft pages;
        pages.catalog = u"Справочник1";
        pages.form = u"Цель";
        pages.name = u"Страницы1";
        pages.title = u"Наши страницы";
        CHECK(v8::metadata::addFormPages(*editor, pages, &form, &error));
        v8::metadata::FormPageDraft page;
        page.catalog = u"Справочник1";
        page.form = u"Цель";
        page.pages = u"Страницы1";
        page.name = u"Страница1";
        page.title = u"Первая";
        CHECK(v8::metadata::addFormPage(*editor, page, &form, &error));

        v8::metadata::FormFieldDraft field;
        field.catalog = u"Справочник1";
        field.form = u"Цель";
        field.name = u"Код";
        CHECK(v8::metadata::addFormField(*editor, field, &form, &error));
        field.name = u"Наименование";
        CHECK(v8::metadata::addFormField(*editor, field, &form, &error));

        // В группе: поле, надпись между полями, второе поле.  Перестановка
        // меняет местами пары «UUID класса, элемент», поэтому надпись обязана
        // уцелеть — прежний перенос региона перестановки её выбрасывал.
        v8::metadata::FormFieldGroupMove move;
        move.catalog = u"Справочник1";
        move.form = u"Цель";
        move.field = u"Наименование";
        move.group = u"Группа1";
        CHECK(v8::metadata::moveFormFieldToGroup(*editor, move, &form, &error));
        v8::metadata::FormDecorationDraft decoration;
        decoration.catalog = u"Справочник1";
        decoration.form = u"Цель";
        decoration.name = u"Надпись1";
        decoration.title = u"Между полями";
        decoration.group = u"Группа1";
        CHECK(v8::metadata::addFormDecoration(*editor, decoration, &form, &error));
        move.field = u"Код";
        CHECK(v8::metadata::moveFormFieldToGroup(*editor, move, &form, &error));

        v8::metadata::FormFieldGroupReorder reorder;
        reorder.catalog = u"Справочник1";
        reorder.form = u"Цель";
        reorder.group = u"Группа1";
        reorder.field = u"Код";
        reorder.offset = -1;
        CHECK(v8::metadata::moveFormFieldInGroup(*editor, reorder, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        // Порядок в «Группе1» стал «Код, Надпись1, Наименование»: поле
        // обогнало соседнее поле, а надпись осталась между ними.
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::form::Form stagedForm;
        CHECK(parseStagedForm(rows, form.uuid, &stagedForm, &error));
        const v8::form::Item* group = findFormItem(stagedForm.items, u"Группа1");
        CHECK(group != nullptr);
        std::vector<std::u16string> order;
        if (group != nullptr) {
            for (const v8::form::Item& child : group->children) {
                if (child.name == u"Код" || child.name == u"Надпись1" ||
                    child.name == u"Наименование") {
                    order.push_back(child.name);
                }
            }
        }
        CHECK(order.size() == 3u);
        if (order.size() == 3) {
            CHECK(order[0] == u"Код");
            CHECK(order[1] == u"Надпись1");
            CHECK(order[2] == u"Наименование");
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormWriteResult rejected;
        // Имя группы при возврате проверяется, когда задано: «Код» лежит в
        // «Группе1», а не в странице.
        v8::metadata::FormFieldGroupOut out;
        out.catalog = u"Справочник1";
        out.form = u"Цель";
        out.field = u"Код";
        out.group = u"Страница1";
        CHECK(!v8::metadata::moveFormFieldOutOfGroup(*editor, out, &rejected, &error));
        CHECK(error.find(u"не в «Страница1»") != std::u16string::npos);
        out.group.clear();
        out.field = u"НетТакого";
        CHECK(!v8::metadata::moveFormFieldOutOfGroup(*editor, out, &rejected, &error));
        CHECK(error.find(u"не найдено") != std::u16string::npos);
        out.field = u"Группа1";
        CHECK(!v8::metadata::moveFormFieldOutOfGroup(*editor, out, &rejected, &error));
        CHECK(error.find(u"не поле ввода") != std::u16string::npos);

        // Перестановка: поле ищется среди полей указанной группы, неизвестная
        // группа и группа страниц объясняются.
        v8::metadata::FormFieldGroupReorder reorder;
        reorder.catalog = u"Справочник1";
        reorder.form = u"Цель";
        reorder.group = u"Группа1";
        reorder.field = u"Страница1";
        reorder.offset = 1;
        CHECK(!v8::metadata::moveFormFieldInGroup(*editor, reorder, &rejected, &error));
        CHECK(error.find(u"не найдено в") != std::u16string::npos);
        reorder.group = u"НетТакой";
        CHECK(!v8::metadata::moveFormFieldInGroup(*editor, reorder, &rejected, &error));
        CHECK(error.find(u"не найдена") != std::u16string::npos);
        reorder.group = u"Страницы1";
        CHECK(!v8::metadata::moveFormFieldInGroup(*editor, reorder, &rejected, &error));
        CHECK(error.find(u"группа страниц") != std::u16string::npos);

        // Единственное поле группы двигать некуда.
        v8::metadata::FormFieldGroupMove move;
        move.catalog = u"Справочник1";
        move.form = u"Цель";
        move.field = u"Код";
        move.group = u"Группа2";
        CHECK(v8::metadata::moveFormFieldToGroup(*editor, move, &form, &error));
        reorder.group = u"Группа2";
        reorder.field = u"Код";
        CHECK(!v8::metadata::moveFormFieldInGroup(*editor, reorder, &rejected, &error));
        CHECK(error.find(u"уже последнее в «Группа2»") != std::u16string::npos);

        // Без имени группы поле ищется по всему дереву; повтор — «уже на
        // верхнем уровне».
        out.field = u"Код";
        CHECK(v8::metadata::moveFormFieldOutOfGroup(*editor, out, &form, &error));
        CHECK(!v8::metadata::moveFormFieldOutOfGroup(*editor, out, &rejected, &error));
        CHECK(error.find(u"уже на верхнем уровне") != std::u16string::npos);

        // Обратный перенос со страницы внутри группы страниц.
        move.field = u"Наименование";
        move.group = u"Страница1";
        CHECK(v8::metadata::moveFormFieldToGroup(*editor, move, &form, &error));
        out.field = u"Наименование";
        out.group = u"Страница1";
        CHECK(v8::metadata::moveFormFieldOutOfGroup(*editor, out, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        // Итог: оба поля на верхнем уровне, страница и группы полей лишились,
        // надпись в «Группе1» осталась.
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::form::Form stagedForm;
        CHECK(parseStagedForm(rows, form.uuid, &stagedForm, &error));
        bool codeOnTop = false;
        bool nameOnTop = false;
        for (const v8::form::Item& item : stagedForm.items) {
            if (item.name == u"Код") {
                codeOnTop = true;
            }
            if (item.name == u"Наименование") {
                nameOnTop = true;
            }
        }
        CHECK(codeOnTop);
        CHECK(nameOnTop);
        const v8::form::Item* page = findFormItem(stagedForm.items, u"Страница1");
        CHECK(page != nullptr);
        if (page != nullptr) {
            CHECK(findFormItem(page->children, u"Код") == nullptr);
            CHECK(findFormItem(page->children, u"Наименование") == nullptr);
        }
        const v8::form::Item* group = findFormItem(stagedForm.items, u"Группа1");
        CHECK(group != nullptr);
        if (group != nullptr) {
            CHECK(findFormItem(group->children, u"Код") == nullptr);
            CHECK(findFormItem(group->children, u"Наименование") == nullptr);
            CHECK(findFormItem(group->children, u"Надпись1") != nullptr);
        }
    }
}

V8_TEST(metadata_remove_and_move_form_item_without_platform) {
    TempFile file("item-order");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));

        v8::metadata::FormButtonDraft first;
        first.catalog = u"Справочник1";
        first.form = u"Цель";
        first.name = u"Кнопка1";
        CHECK(v8::metadata::addFormButton(*editor, first, &form, &error));
        v8::metadata::FormButtonDraft second = first;
        second.name = u"Кнопка2";
        CHECK(v8::metadata::addFormButton(*editor, second, &form, &error));

        v8::metadata::FormItemMove move;
        move.catalog = u"Справочник1";
        move.form = u"Цель";
        move.name = u"Кнопка2";
        move.offset = -1;
        CHECK(v8::metadata::moveFormItem(*editor, move, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        // После перестановки «Кнопка2» идёт раньше «Кнопка1».
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        bool ordered = false;
        for (const FileRecord& row : rows) {
            if (row.name != form.uuid + u".0") {
                continue;
            }
            const std::string text = textOf(row);
            const std::size_t second = text.find("\"Кнопка2\"");
            const std::size_t first = text.find("\"Кнопка1\"");
            ordered = second != std::string::npos && first != std::string::npos && second < first;
        }
        CHECK(ordered);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormItemDelete removed;
        removed.catalog = u"Справочник1";
        removed.form = u"Цель";
        removed.name = u"Кнопка2";
        CHECK(v8::metadata::removeFormItem(*editor, removed, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        // Кнопки «Кнопка2» больше нет, а «Кнопка1» осталась.
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        bool removed = false;
        for (const FileRecord& row : rows) {
            if (row.name != form.uuid + u".0") {
                continue;
            }
            const std::string text = textOf(row);
            removed = text.find("\"Кнопка2РасширеннаяПодсказка\"") == std::string::npos &&
                      text.find("\"Кнопка1\"") != std::string::npos;
        }
        CHECK(removed);
    }
}

V8_TEST(metadata_add_catalog_accumulates_in_staged_configuration) {
    TempFile file("staged");
    CHECK(file.write(v8test::buildConfigDatabase()));

    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft draft;
        draft.name = u"Справочник1";
        draft.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, draft, nullptr, &error));
        CHECK(editor->save(&error));
    }

    const std::u16string secondUuid = u"7a6a2bae-b75d-486d-a943-457c95997813";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft draft;
        draft.name = u"Справочник2";
        draft.uuid = secondUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, draft, nullptr, &error));
        CHECK(editor->save(&error));
    }

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(staged != nullptr);
    if (staged == nullptr) {
        return;
    }
    std::vector<FileRecord> stagedRows;
    CHECK(readFiles(*staged, stagedRows, &error));
    CHECK_EQ(stagedRows.size(), 5u);

    bool secondFound = false;
    for (const FileRecord& row : stagedRows) {
        if (row.name == secondUuid) {
            secondFound = true;
        }
        if (row.name == u"versions") {
            const std::string text = textOf(row);
            CHECK(text.find("{1,6,") != std::string::npos);
            CHECK(text.find("0f2d3b6d-a940-4f27-a79f-39040a5f2139") != std::string::npos);
            CHECK(text.find("7a6a2bae-b75d-486d-a943-457c95997813") != std::string::npos);
        }
    }
    CHECK(secondFound);
}

V8_TEST(metadata_add_catalog_rejects_bad_name) {
    TempFile file("name");
    CHECK(file.write(v8test::buildConfigDatabase()));

    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    v8::metadata::CatalogDraft draft;
    draft.name = u"1Справочник";
    CHECK(!v8::metadata::addEmptyCatalog(*editor, draft, nullptr, &error));
    CHECK(error.find(u"Недопустимое имя") != std::u16string::npos);
}

namespace {

std::uint32_t fieldOffset(const v8::storage::Table& table, std::u16string_view name) {
    for (std::size_t i = 0; i < table.fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(table.fields()[i].name, name)) {
            return static_cast<std::uint32_t>(i);
        }
    }
    return 0xFFFFFFFFu;
}

bool readBlobPayload(const v8::storage::Table& table, std::uint32_t record,
                     std::u16string_view field, std::vector<std::uint8_t>& out,
                     std::u16string* error) {
    const std::uint32_t index = fieldOffset(table, field);
    if (index == 0xFFFFFFFFu) {
        return false;
    }
    v8::storage::Record row;
    if (!table.readRecord(record, row, error)) {
        return false;
    }
    if (row.deleted || row.values[index].kind != v8::storage::ValueKind::Image) {
        return false;
    }
    return table.readBlob(row.values[index].blob, out, error);
}

std::u16string textOfPayload(const std::vector<std::uint8_t>& payload) {
    std::string text(payload.begin(), payload.end());
    if (text.rfind("\xEF\xBB\xBF", 0) == 0) {
        text.erase(0, 3);
    }
    return v8::base::fromUtf8(text);
}

} // namespace

V8_TEST(metadata_apply_catalog_creates_table_and_texts) {
    TempFile file("apply");
    CHECK(file.write(v8test::buildInfileDatabase()));

    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        v8::metadata::CatalogDraft draft;
        draft.name = u"Справочник1";
        draft.uuid = kCatalogUuid;
        v8::metadata::CatalogWriteResult result;
        if (!v8::metadata::applyEmptyCatalog(*editor, draft, &result, &error)) {
            CHECK(false);
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        CHECK_EQ(result.uuid, kCatalogUuid);
        CHECK_EQ(result.tableName, u"_Reference5");
        CHECK_EQ(result.tableNumber, 5u);
        CHECK_EQ(result.cachesReset, 1u);
        CHECK(editor->save(&error));
    }

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* table = database->findTable(u"_Reference5");
    CHECK(table != nullptr);
    if (table != nullptr) {
        CHECK_EQ(table->fields().size(), 6u);
        CHECK_EQ(table->recordCount(), 0u);
        CHECK_EQ(table->indexes().size(), 4u);
    } else {
        return;
    }
    const v8::storage::Table* config = database->findTable(u"CONFIG");
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    const v8::storage::Table* params = database->findTable(u"PARAMS");
    const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
    const v8::storage::Table* storage = database->findTable(u"SCHEMASTORAGE");
    CHECK(config != nullptr && staged != nullptr && params != nullptr && schema != nullptr &&
          storage != nullptr);
    if (config == nullptr || staged == nullptr || params == nullptr || schema == nullptr ||
        storage == nullptr) {
        return;
    }

    std::vector<FileRecord> configRows;
    std::vector<FileRecord> stagedRows;
    std::vector<FileRecord> paramsRows;
    CHECK(readFiles(*config, configRows, &error));
    CHECK(readFiles(*staged, stagedRows, &error));
    CHECK(readFiles(*params, paramsRows, &error));
    CHECK_EQ(configRows.size(), 4u);
    CHECK_EQ(stagedRows.size(), 0u);
    // The one derived cache row is dropped; DBNames stays.
    CHECK_EQ(paramsRows.size(), 1u);

    bool catalogFound = false;
    for (const FileRecord& row : configRows) {
        if (row.name == kCatalogUuid) {
            catalogFound = true;
        }
    }
    CHECK(catalogFound);

    std::vector<std::uint8_t> payload;
    CHECK_EQ(paramsRows.size(), 1u);
    if (!paramsRows.empty()) {
        CHECK_EQ(paramsRows[0].name, u"DBNames");
        payload = paramsRows[0].payload;
    }
    const std::u16string dbNames = textOfPayload(payload);
    CHECK(dbNames.find(u"{6,\r\n{4,") != std::u16string::npos);
    CHECK(dbNames.find(u"\"Reference\",5") != std::u16string::npos);
    CHECK(dbNames.find(kCatalogUuid) != std::u16string::npos);

    std::vector<std::uint8_t> schemaPayload;
    CHECK(readBlobPayload(*schema, 0, u"SERIALIZEDDATA", schemaPayload, &error));
    const std::u16string schemaText = textOfPayload(schemaPayload);
    CHECK(schemaText.find(u"{0,\r\n{3,") != std::u16string::npos);
    CHECK(schemaText.find(u"\"Reference5\"") != std::u16string::npos);

    std::vector<std::uint8_t> cachedPayload;
    CHECK(readBlobPayload(*storage, 0, u"CURRENTSCHEMA", cachedPayload, &error));
    CHECK(cachedPayload == schemaPayload);

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    for (const std::u16string& problem : problems) {
        std::cerr << "  " << v8::base::toUtf8(problem) << '\n';
    }
    CHECK(problems.empty());
}

V8_TEST(metadata_apply_catalog_refuses_staged_configuration) {
    TempFile file("apply-staged");
    CHECK(file.write(v8test::buildInfileDatabase()));

    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft draft;
        draft.name = u"Справочник1";
        draft.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, draft, nullptr, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft draft;
        draft.name = u"Справочник2";
        CHECK(!v8::metadata::applyEmptyCatalog(*editor, draft, nullptr, &error));
        CHECK(error.find(u"CONFIGSAVE") != std::u16string::npos);
        editor->discard();
    }
}

V8_TEST(metadata_create_initial_configuration_writes_configuration) {
    TempFile file("initial-config");
    CHECK(file.write(v8test::buildUninitializedDatabase()));

    const std::u16string configUuid = u"11111111-2222-3333-4444-555555555555";
    const std::u16string languageUuid = u"66666666-7777-8888-9999-aaaaaaaaaaaa";
    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        v8::metadata::ConfigurationDraft draft;
        draft.uuid = configUuid;
        draft.languageUuid = languageUuid;
        v8::metadata::ConfigurationWriteResult result;
        if (!v8::metadata::createInitialConfiguration(*editor, draft, &result, &error)) {
            CHECK(false);
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        CHECK_EQ(result.name, u"Конфигурация");
        CHECK_EQ(result.uuid, configUuid);
        CHECK_EQ(result.languageUuid, languageUuid);
        CHECK_EQ(result.cachesReset, 0u);
        CHECK(editor->save(&error));
    }

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* config = database->findTable(u"CONFIG");
    CHECK(config != nullptr);
    if (config == nullptr) {
        return;
    }
    std::vector<FileRecord> rows;
    CHECK(readFiles(*config, rows, &error));
    // root, version, versions, the configuration object and the language.
    CHECK_EQ(rows.size(), 5u);
    // `DATASIZE` — размер сохранённого BLOB, а не распакованного текста:
    // платформа сверяет эти числа и иначе отвечает «Ошибка формата потока».
    for (const FileRecord& row : rows) {
        CHECK(row.dataSize == v8::base::fromUtf8(std::to_string(row.storedSize)));
    }

    std::string rootText;
    std::string configurationText;
    std::string versionsText;
    std::size_t languageReferences = 0;
    bool languageFound = false;
    bool versionFound = false;
    for (const FileRecord& row : rows) {
        const std::string text = textOf(row);
        if (row.name == u"root") {
            rootText = text;
        } else if (row.name == u"version") {
            versionFound = text == "{\r\n{216,0,\r\n{80327,0}\r\n}\r\n}";
        } else if (row.name == u"versions") {
            versionsText = text;
        } else if (row.name == configUuid) {
            configurationText = text;
        } else if (row.name == languageUuid) {
            languageFound = text.find("\"Русский\"") != std::string::npos &&
                            text.find("\"ru\"") != std::string::npos;
        }
    }
    CHECK(rootText == "{" + v8::base::toUtf8(configUuid) + ",}" ||
          rootText == "{2," + v8::base::toUtf8(configUuid) + ",}");
    CHECK(versionFound);
    CHECK(languageFound);
    CHECK(!configurationText.empty());
    CHECK(configurationText.find("{2,\r\n{" + v8::base::toUtf8(configUuid) + "},7,") !=
          std::string::npos);
    CHECK(configurationText.find("\"Конфигурация\"") != std::string::npos);
    CHECK(configurationText.find("{cf4abea6-37b2-11d4-940f-008048da11f9,0}") != std::string::npos);
    for (std::size_t pos = configurationText.find(v8::base::toUtf8(languageUuid));
         pos != std::string::npos;
         pos = configurationText.find(v8::base::toUtf8(languageUuid), pos + 1)) {
        ++languageReferences;
    }
    CHECK_EQ(languageReferences, 2u);
    // `versions` пары «версия, имя файла» и последняя версия конфигурации.
    CHECK(versionsText.rfind("{1,6,\"\",", 0) == 0);
    for (const char* name : {"\"root\"", "\"version\"", "\"versions\""}) {
        CHECK(versionsText.find(name) != std::string::npos);
    }
    CHECK(versionsText.find("\"" + v8::base::toUtf8(configUuid) + "\"") != std::string::npos);
    CHECK(versionsText.find("\"" + v8::base::toUtf8(languageUuid) + "\"") != std::string::npos);
    CHECK(!versionsText.empty() && versionsText.back() == '}');

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    for (const std::u16string& problem : problems) {
        std::cerr << "  " << v8::base::toUtf8(problem) << '\n';
    }
    CHECK(problems.empty());
}

V8_TEST(metadata_create_initial_configuration_refuses_existing_configuration) {
    TempFile file("initial-twice");
    CHECK(file.write(v8test::buildUninitializedDatabase()));

    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(!v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(error.find(u"уже создана") != std::u16string::npos);
        editor->discard();
    }
    // A staged configuration also blocks the write: it belongs to somebody who
    // is editing the configuration right now.  A base with a staged copy but no
    // applied one is built by dropping the applied rows of a bootstrapped base.
    TempFile staged("initial-staged");
    CHECK(staged.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(staged.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft draft;
        draft.name = u"Справочник1";
        CHECK(v8::metadata::addEmptyCatalog(*editor, draft, nullptr, &error));
        const v8::storage::Table* config = editor->findTable(u"CONFIG");
        CHECK(config != nullptr);
        if (config == nullptr) {
            editor->discard();
            return;
        }
        std::vector<std::uint32_t> doomed;
        for (std::uint32_t record = 0; record < config->recordCount(); ++record) {
            v8::storage::Record row;
            CHECK(config->readRecord(record, row, &error));
            if (!row.deleted) {
                doomed.push_back(record);
            }
        }
        for (const std::uint32_t record : doomed) {
            CHECK(editor->deleteRecord(u"CONFIG", record, &error));
        }
        CHECK(editor->save(&error));
        editor->discard();
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> reopened =
            v8::storage::DatabaseEditor::open(staged.path(), optionsNoBackup(), &error);
        CHECK(reopened != nullptr);
        if (reopened == nullptr) {
            return;
        }
        CHECK(!v8::metadata::createInitialConfiguration(*reopened, {}, nullptr, &error));
        CHECK(error.find(u"CONFIGSAVE") != std::u16string::npos);
        reopened->discard();
    }
}

V8_TEST(metadata_apply_catalog_initializes_uninitialized_database) {
    TempFile file("apply-initial");
    CHECK(file.write(v8test::buildUninitializedDatabase()));

    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        v8::metadata::CatalogDraft draft;
        draft.name = u"Справочник1";
        draft.uuid = kCatalogUuid;
        v8::metadata::CatalogWriteResult result;
        if (!v8::metadata::applyEmptyCatalog(*editor, draft, &result, &error)) {
            CHECK(false);
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        CHECK(result.configurationCreated);
        CHECK_EQ(result.uuid, kCatalogUuid);
        CHECK_EQ(result.tableName, u"_Reference5");
        CHECK_EQ(result.tableNumber, 5u);
        CHECK(editor->save(&error));
    }

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* table = database->findTable(u"_Reference5");
    CHECK(table != nullptr);
    if (table != nullptr) {
        CHECK_EQ(table->fields().size(), 6u);
        CHECK_EQ(table->recordCount(), 0u);
    }
    const v8::storage::Table* config = database->findTable(u"CONFIG");
    const v8::storage::Table* params = database->findTable(u"PARAMS");
    CHECK(config != nullptr && params != nullptr);
    if (config == nullptr || params == nullptr) {
        return;
    }
    std::vector<FileRecord> configRows;
    std::vector<FileRecord> paramsRows;
    CHECK(readFiles(*config, configRows, &error));
    CHECK(readFiles(*params, paramsRows, &error));
    // Five files of the new configuration plus the catalog.
    CHECK_EQ(configRows.size(), 6u);
    bool catalogFound = false;
    for (const FileRecord& row : configRows) {
        if (row.name == kCatalogUuid) {
            catalogFound = true;
        }
    }
    CHECK(catalogFound);
    CHECK_EQ(paramsRows.size(), 1u);
    if (!paramsRows.empty()) {
        const std::u16string dbNames = textOfPayload(paramsRows[0].payload);
        CHECK(dbNames.find(u"{6,\r\n{4,") != std::u16string::npos);
        CHECK(dbNames.find(u"\"Reference\",5") != std::u16string::npos);
    }

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    for (const std::u16string& problem : problems) {
        std::cerr << "  " << v8::base::toUtf8(problem) << '\n';
    }
    CHECK(problems.empty());
}

V8_TEST(metadata_stage_catalog_initializes_uninitialized_database) {
    TempFile file("stage-initial");
    CHECK(file.write(v8test::buildUninitializedDatabase()));

    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft draft;
        draft.name = u"Справочник1";
        draft.uuid = kCatalogUuid;
        v8::metadata::CatalogWriteResult result;
        if (!v8::metadata::addEmptyCatalog(*editor, draft, &result, &error)) {
            CHECK(false);
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        CHECK(result.configurationCreated);
        CHECK_EQ(result.uuid, kCatalogUuid);
        CHECK(editor->save(&error));
    }

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* config = database->findTable(u"CONFIG");
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(config != nullptr && staged != nullptr);
    if (config == nullptr || staged == nullptr) {
        return;
    }
    std::vector<FileRecord> configRows;
    std::vector<FileRecord> stagedRows;
    CHECK(readFiles(*config, configRows, &error));
    CHECK(readFiles(*staged, stagedRows, &error));
    // The applied copy holds the new configuration only; the staged one is that
    // configuration plus the catalog, waiting for `UpdateDBCfg`.
    CHECK_EQ(configRows.size(), 5u);
    CHECK_EQ(stagedRows.size(), 6u);
    bool catalogFound = false;
    for (const FileRecord& row : stagedRows) {
        if (row.name == kCatalogUuid) {
            catalogFound = true;
        }
    }
    CHECK(catalogFound);
    CHECK(database->findTable(u"_Reference5") == nullptr);

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    for (const std::u16string& problem : problems) {
        std::cerr << "  " << v8::base::toUtf8(problem) << '\n';
    }
    CHECK(problems.empty());
}

namespace {

const std::u16string kSecondCatalogUuid = u"8a1f5c2e-3d4b-4c9a-8e7f-1b2c3d4e5f60";

/// База с одним применённым справочником — исходное состояние для правок.
bool prepareCatalogBase(const TempFile& file, std::u16string* error) {
    if (!file.write(v8test::buildInfileDatabase())) {
        return false;
    }
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), error);
    if (editor == nullptr) {
        return false;
    }
    v8::metadata::CatalogDraft draft;
    draft.name = u"Справочник1";
    draft.uuid = kCatalogUuid;
    v8::metadata::CatalogWriteResult result;
    if (!v8::metadata::applyEmptyCatalog(*editor, draft, &result, error)) {
        return false;
    }
    return editor->save(error);
}

bool runUpdate(const std::filesystem::path& path, const v8::metadata::CatalogUpdate& update,
               v8::metadata::CatalogUpdateResult* result, std::u16string* error) {
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, optionsNoBackup(), error);
    if (editor == nullptr) {
        return false;
    }
    if (!v8::metadata::updateCatalog(*editor, update, result, error)) {
        editor->discard();
        return false;
    }
    return editor->save(error);
}

/// Содержимое файла CONFIG по имени, распакованное в текст.
bool readConfigText(const std::filesystem::path& path, std::u16string_view name,
                    std::u16string* text, std::u16string* error) {
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, error);
    if (database == nullptr) {
        return false;
    }
    const v8::storage::Table* config = database->findTable(u"CONFIG");
    if (config == nullptr) {
        return false;
    }
    std::vector<FileRecord> rows;
    if (!readFiles(*config, rows, error)) {
        return false;
    }
    for (const FileRecord& row : rows) {
        if (row.name == name) {
            const std::string bytes = textOf(row);
            *text = v8::base::fromUtf8(bytes);
            return true;
        }
    }
    return false;
}


/// Критерий отбора: тип-справочник и состав из ссылочного реквизита.  Объект
/// не меняет таблицы, поэтому пишется прямо в CONFIG и сразу читается.
V8_TEST(metadata_filter_criteria_round_trip) {
    TempFile file("filter-criteria");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        v8::metadata::CatalogWriteResult created;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, &created, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogAttributeDraft attribute;
        attribute.catalog = u"Справочник1";
        attribute.name = u"СсылкаНаСебя";
        attribute.kind = v8::metadata::AttributeKind::Reference;
        attribute.referenceName = u"Справочник1";
        v8::metadata::AttributeResult added;
        CHECK(v8::metadata::addCatalogAttribute(*editor, attribute, &added, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::FilterCriterionDraft draft;
        draft.name = u"Критерий1";
        draft.synonym = u"Критерий один";
        draft.comment = u"Для проверки";
        draft.types.push_back(u"Catalog.Справочник1");
        draft.content.push_back(u"Catalog.Справочник1.Attribute.СсылкаНаСебя");
        v8::metadata::FilterCriterionResult created;
        CHECK(v8::metadata::addFilterCriterion(*editor, draft, &created, &error));
        CHECK(!created.uuid.empty());
        CHECK(editor->save(&error));
    }

    std::vector<v8::metadata::FilterCriterionInfo> criteria;
    CHECK(v8::metadata::listFilterCriteria(file.path(), &criteria, &error));
    CHECK_EQ(criteria.size(), 1u);
    if (!criteria.empty()) {
        CHECK_EQ(criteria.front().name, u"Критерий1");
        CHECK_EQ(criteria.front().synonym, u"Критерий один");
        CHECK_EQ(criteria.front().comment, u"Для проверки");
        CHECK_EQ(criteria.front().types.size(), 1u);
        CHECK_EQ(criteria.front().content.size(), 1u);
        if (!criteria.front().types.empty()) {
            CHECK_EQ(criteria.front().types.front(), u"Catalog.Справочник1");
        }
        if (!criteria.front().content.empty()) {
            CHECK_EQ(criteria.front().content.front(),
                     u"Catalog.Справочник1.Attribute.СсылкаНаСебя");
        }
    }
    {
        v8::metadata::FilterCriterionInfo info;
        CHECK(v8::metadata::readFilterCriterion(file.path(), u"Критерий1", &info, &error));
        CHECK_EQ(info.name, u"Критерий1");
        CHECK_EQ(info.content.size(), 1u);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::FilterCriterionUpdate update;
        update.name = u"Критерий1";
        update.newName = u"Критерий2";
        update.synonym = u"Критерий два";
        update.comment = u"После правки";
        update.types.push_back(u"Catalog.Справочник1");
        update.content.push_back(u"Catalog.Справочник1.Attribute.СсылкаНаСебя");
        update.updateTypes = true;
        update.updateContent = true;
        v8::metadata::FilterCriterionResult saved;
        CHECK(v8::metadata::updateFilterCriterion(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::FilterCriterionInfo readInfo;
        CHECK(v8::metadata::readFilterCriterion(file.path(), u"Критерий2", &readInfo, &error));
        CHECK_EQ(readInfo.synonym, u"Критерий два");
        CHECK_EQ(readInfo.comment, u"После правки");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeFilterCriterion(*editor, u"Критерий2", &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listFilterCriteria(file.path(), &criteria, &error));
    CHECK(criteria.empty());
}

/// Регламентное задание: метод общего модуля, флаги, счётчики повторов и
/// расписание в отдельном файле `<uuid>.0`.
V8_TEST(metadata_scheduled_job_round_trip) {
    TempFile file("scheduled-job");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CommonModuleDraft module;
        module.name = u"ОбщийМодуль1";
        v8::metadata::CommonModuleResult moduleResult;
        CHECK(v8::metadata::addCommonModule(*editor, module, &moduleResult, &error));
        CHECK(editor->save(&error));
    }
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ScheduledJobDraft draft;
        draft.name = u"Задание1";
        draft.synonym = u"Задание один";
        draft.comment = u"Для проверки";
        draft.key = u"Ключ";
        draft.description = u"Описание";
        draft.method = u"CommonModule.ОбщийМодуль1.Выполнить";
        draft.use = false;
        draft.predefined = true;
        draft.restartCountOnFailure = 3;
        draft.restartIntervalOnFailure = 60;
        draft.schedule.beginDate = u"2026-01-01";
        draft.schedule.endDate = u"2027-12-31";
        draft.schedule.beginTime = u"09:00";
        draft.schedule.endTime = u"10:00";
        draft.schedule.repeatPeriodInDay = 0;
        draft.schedule.weekDays = {1, 3, 5};
        draft.schedule.months = {1, 6, 12};
        v8::metadata::ScheduledJobResult created;
        CHECK(v8::metadata::addScheduledJob(*editor, draft, &created, &error));
        CHECK(!created.uuid.empty());
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    {
        std::u16string descriptor;
        CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
        CHECK(descriptor.find(u"\"Ключ\",\"Описание\"") != std::u16string::npos);
        CHECK(descriptor.find(u"CommonModule.ОбщийМодуль1.Выполнить") == std::u16string::npos);
        CHECK(descriptor.find(u"\"Выполнить\"") != std::u16string::npos);
    }
    std::vector<v8::metadata::ScheduledJobInfo> jobs;
    CHECK(v8::metadata::listScheduledJobs(file.path(), &jobs, &error));
    CHECK_EQ(jobs.size(), 1u);
    if (!jobs.empty()) {
        CHECK_EQ(jobs.front().name, u"Задание1");
        CHECK(!jobs.front().use);
        CHECK(jobs.front().predefined);
        CHECK_EQ(jobs.front().restartCountOnFailure, 3);
        CHECK_EQ(jobs.front().schedule.beginDate, u"2026-01-01");
        CHECK_EQ(jobs.front().schedule.beginTime, u"09:00:00");
        CHECK_EQ(jobs.front().schedule.weekDays.size(), 3u);
        CHECK_EQ(jobs.front().schedule.months.size(), 3u);
    }
    {
        v8::metadata::ScheduledJobInfo info;
        CHECK(v8::metadata::readScheduledJob(file.path(), u"Задание1", &info, &error));
        CHECK_EQ(info.synonym, u"Задание один");
        CHECK_EQ(info.comment, u"Для проверки");
        CHECK_EQ(info.key, u"Ключ");
        CHECK_EQ(info.description, u"Описание");
        CHECK_EQ(info.method, u"CommonModule.ОбщийМодуль1.Выполнить");
        CHECK_EQ(info.schedule.endDate, u"2027-12-31");
        if (info.schedule.weekDays.size() == 3) {
            CHECK_EQ(info.schedule.weekDays[1], 3);
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ScheduledJobUpdate update;
        update.name = u"Задание1";
        update.newName = u"Задание2";
        update.updateSynonym = true;
        update.synonym = u"Задание два";
        update.updateComment = true;
        update.comment = u"После правки";
        update.updateMethod = true;
        update.method = u"CommonModule.ОбщийМодуль1.Метод2";
        update.updateUse = true;
        update.use = true;
        update.updatePredefined = true;
        update.predefined = false;
        update.updateRestart = true;
        update.restartCountOnFailure = 4;
        update.restartIntervalOnFailure = 90;
        update.updateSchedule = true;
        update.schedule = v8::metadata::defaultScheduledJobSchedule();
        update.schedule.beginTime = u"12:30";
        update.schedule.endTime = u"12:30";
        update.schedule.repeatPeriodInDay = 0;
        v8::metadata::ScheduledJobResult saved;
        CHECK(v8::metadata::updateScheduledJob(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::ScheduledJobInfo info;
        CHECK(v8::metadata::readScheduledJob(file.path(), u"Задание2", &info, &error));
        CHECK_EQ(info.synonym, u"Задание два");
        CHECK_EQ(info.comment, u"После правки");
        CHECK_EQ(info.method, u"CommonModule.ОбщийМодуль1.Метод2");
        CHECK(info.use);
        CHECK(!info.predefined);
        CHECK_EQ(info.restartCountOnFailure, 4);
        CHECK_EQ(info.restartIntervalOnFailure, 90);
        CHECK_EQ(info.schedule.beginTime, u"12:30:00");
        CHECK_EQ(info.schedule.weekDays.size(), 7u);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeScheduledJob(*editor, u"Задание2", &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listScheduledJobs(file.path(), &jobs, &error));
    CHECK(jobs.empty());
}

/// Подписка на событие: источник-объект, набор типов, событие и обработчик.
V8_TEST(metadata_event_subscription_round_trip) {
    TempFile file("event-subscription");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        v8::metadata::CatalogWriteResult catalogResult;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, &catalogResult, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CommonModuleDraft module;
        module.name = u"ОбщийМодуль1";
        v8::metadata::CommonModuleResult moduleResult;
        CHECK(v8::metadata::addCommonModule(*editor, module, &moduleResult, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::EventSubscriptionDraft draft;
        draft.name = u"Подписка1";
        draft.synonym = u"Подписка один";
        draft.comment = u"Для проверки";
        draft.sources.push_back(u"Catalog.Справочник1");
        draft.event = u"BeforeWrite";
        draft.handler = u"CommonModule.ОбщийМодуль1.Тест";
        v8::metadata::EventSubscriptionResult created;
        CHECK(v8::metadata::addEventSubscription(*editor, draft, &created, &error));
        CHECK(!created.uuid.empty());
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::EventSubscriptionInfo> subscriptions;
    CHECK(v8::metadata::listEventSubscriptions(file.path(), &subscriptions, &error));
    CHECK_EQ(subscriptions.size(), 1u);
    if (!subscriptions.empty()) {
        CHECK_EQ(subscriptions.front().name, u"Подписка1");
        CHECK_EQ(subscriptions.front().synonym, u"Подписка один");
        CHECK_EQ(subscriptions.front().event, u"BeforeWrite");
        CHECK_EQ(subscriptions.front().handler, u"CommonModule.ОбщийМодуль1.Тест");
        CHECK_EQ(subscriptions.front().sources.size(), 1u);
        if (!subscriptions.front().sources.empty()) {
            CHECK_EQ(subscriptions.front().sources.front(), u"Catalog.Справочник1");
        }
    }
    {
        v8::metadata::EventSubscriptionInfo info;
        CHECK(v8::metadata::readEventSubscription(file.path(), u"Подписка1", &info, &error));
        CHECK_EQ(info.event, u"BeforeWrite");
        CHECK_EQ(info.comment, u"Для проверки");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::EventSubscriptionUpdate update;
        update.name = u"Подписка1";
        update.newName = u"Подписка2";
        update.synonym = u"Подписка два";
        update.comment = u"После правки";
        update.sources.push_back(u"CatalogObject");
        update.sources.push_back(u"Catalog.Справочник1");
        update.event = u"OnWrite";
        update.handler = u"CommonModule.ОбщийМодуль1.Метод2";
        update.updateSources = true;
        update.updateEvent = true;
        update.updateHandler = true;
        v8::metadata::EventSubscriptionResult saved;
        CHECK(v8::metadata::updateEventSubscription(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::EventSubscriptionInfo info;
        CHECK(v8::metadata::readEventSubscription(file.path(), u"Подписка2", &info, &error));
        CHECK_EQ(info.synonym, u"Подписка два");
        CHECK_EQ(info.event, u"OnWrite");
        CHECK_EQ(info.handler, u"CommonModule.ОбщийМодуль1.Метод2");
        CHECK_EQ(info.sources.size(), 2u);
        if (!info.sources.empty()) {
            CHECK_EQ(info.sources.front(), u"CatalogObject");
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeEventSubscription(*editor, u"Подписка2", &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listEventSubscriptions(file.path(), &subscriptions, &error));
    CHECK(subscriptions.empty());
}

} // namespace

V8_TEST(metadata_update_catalog_renames_and_edits_text) {
    TempFile file("update-rename");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    v8::metadata::CatalogUpdate update;
    update.object = u"Справочник1";
    update.name = u"Номенклатура";
    update.synonym = u"Номенклатура";
    update.comment = u"Справочник номенклатуры";
    v8::metadata::CatalogUpdateResult result;
    if (!runUpdate(file.path(), update, &result, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK_EQ(result.uuid, kCatalogUuid);
    CHECK_EQ(result.oldName, u"Справочник1");
    CHECK_EQ(result.name, u"Номенклатура");
    CHECK_EQ(result.synonym, u"Номенклатура");
    CHECK_EQ(result.comment, u"Справочник номенклатуры");

    std::u16string objectText;
    CHECK(readConfigText(file.path(), kCatalogUuid, &objectText, &error));
    CHECK(objectText.find(u"{1,0," + kCatalogUuid + u"},\"Номенклатура\",") !=
          std::u16string::npos);
    CHECK(objectText.find(u"{1,\"ru\",\"Номенклатура\"}") != std::u16string::npos);
    CHECK(objectText.find(u"\"Справочник номенклатуры\"") != std::u16string::npos);
    CHECK(objectText.find(u"Справочник1") == std::u16string::npos);
}

V8_TEST(metadata_update_catalog_clears_synonym_and_comment) {
    TempFile file("update-clear");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    v8::metadata::CatalogUpdate update;
    update.object = u"Справочник1";
    update.synonym = u"Что-то";
    update.comment = u"Комментарий";
    v8::metadata::CatalogUpdateResult result;
    CHECK(runUpdate(file.path(), update, &result, &error));

    v8::metadata::CatalogUpdate clear;
    clear.object = u"Справочник1";
    clear.synonym = std::u16string();
    clear.comment = std::u16string();
    CHECK(runUpdate(file.path(), clear, &result, &error));
    CHECK(result.synonym.empty());
    CHECK(result.comment.empty());

    std::u16string objectText;
    CHECK(readConfigText(file.path(), kCatalogUuid, &objectText, &error));
    CHECK(objectText.find(u"{0},\"\"") != std::u16string::npos);
    CHECK(objectText.find(u"Что-то") == std::u16string::npos);
}

V8_TEST(metadata_update_catalog_keeps_schema_and_dbnames) {
    TempFile file("update-structure");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    // Схема и карта таблиц лежат не в CONFIG: DBSCHEMA — отдельная таблица,
    // DBNames — строка таблицы PARAMS.
    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };

    std::u16string schemaBefore;
    std::u16string dbNamesBefore;
    CHECK(readSchema(&schemaBefore));
    CHECK(readDbNames(&dbNamesBefore));

    v8::metadata::CatalogUpdate update;
    update.object = u"Справочник1";
    update.name = u"Товары";
    v8::metadata::CatalogUpdateResult result;
    CHECK(runUpdate(file.path(), update, &result, &error));

    std::u16string schemaAfter;
    std::u16string dbNamesAfter;
    CHECK(readSchema(&schemaAfter));
    CHECK(readDbNames(&dbNamesAfter));
    CHECK(schemaAfter == schemaBefore);
    CHECK(dbNamesAfter == dbNamesBefore);
    CHECK(!schemaAfter.empty());

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(metadata_update_catalog_rejects_bad_and_taken_names) {
    TempFile file("update-bad");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    // Второй справочник, чтобы проверить занятое имя.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft draft;
        draft.name = u"Контрагенты";
        draft.uuid = kSecondCatalogUuid;
        v8::metadata::CatalogWriteResult result;
        CHECK(v8::metadata::applyEmptyCatalog(*editor, draft, &result, &error));
        CHECK(editor->save(&error));
    }

    v8::metadata::CatalogUpdate taken;
    taken.object = u"Справочник1";
    taken.name = u"Контрагенты";
    v8::metadata::CatalogUpdateResult result;
    v8::storage::WriteOptions options = optionsNoBackup();
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), options, &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(!v8::metadata::updateCatalog(*editor, taken, &result, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
        editor->discard();
    }

    v8::metadata::CatalogUpdate invalid;
    invalid.object = u"Справочник1";
    invalid.name = u"1НачинаетсяСЦифры";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), options, &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(!v8::metadata::updateCatalog(*editor, invalid, &result, &error));
        CHECK(error.find(u"Недопустимое имя") != std::u16string::npos);
        editor->discard();
    }

    v8::metadata::CatalogUpdate missing;
    missing.object = u"НетТакого";
    missing.comment = u"x";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), options, &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(!v8::metadata::updateCatalog(*editor, missing, &result, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
        editor->discard();
    }

    v8::metadata::CatalogUpdate empty;
    empty.object = u"Справочник1";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), options, &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(!v8::metadata::updateCatalog(*editor, empty, &result, &error));
        CHECK(!error.empty());
        editor->discard();
    }
}


bool configFieldIndex(const v8::storage::Table& table, std::u16string_view name,
                      std::size_t* index) {
    for (std::size_t i = 0; i < table.fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(table.fields()[i].name, name)) {
            *index = i;
            return true;
        }
    }
    return false;
}

bool setConfigPayload(const std::filesystem::path& path, std::u16string_view name,
                      const std::vector<std::uint8_t>& container, std::u16string* error) {
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(path, optionsNoBackup(), error);
    if (editor == nullptr) {
        return false;
    }
    const v8::storage::Table* table = editor->findTable(u"CONFIG");
    std::size_t nameIndex = 0;
    if (table == nullptr || !configFieldIndex(*table, u"FILENAME", &nameIndex)) {
        *error = u"нет CONFIG";
        return false;
    }
    for (std::uint32_t record = 0; record < table->recordCount(); ++record) {
        v8::storage::Record row;
        if (!table->readRecord(record, row, error)) {
            return false;
        }
        if (row.deleted || row.values[nameIndex].text != name) {
            continue;
        }
        const std::vector<std::uint8_t> stored = v8::storage::deflateStored(container);
        if (!editor->setBlob(u"CONFIG", record, u"BINARYDATA", stored, error)) {
            editor->discard();
            return false;
        }
        return editor->save(error);
    }
    *error = u"нет такого файла: " + std::u16string(name);
    return false;
}

bool readConfigElement(const std::filesystem::path& path, std::u16string_view name,
                       std::vector<std::uint8_t>* container, std::u16string* error) {
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, error);
    if (database == nullptr) {
        return false;
    }
    const v8::storage::Table* table = database->findTable(u"CONFIG");
    if (table == nullptr) {
        *error = u"нет CONFIG";
        return false;
    }
    std::vector<FileRecord> rows;
    if (!readFiles(*table, rows, error)) {
        *error = u"не удалось прочитать строки CONFIG";
        return false;
    }
    for (const FileRecord& file : rows) {
        if (file.name == name) {
            *container = file.payload;
            return true;
        }
    }
    *error = u"нет такого файла: " + std::u16string(name);
    return false;
}

V8_TEST(metadata_update_catalog_edits_presentations_and_explanation) {
    TempFile file("update-presentations");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    v8::metadata::CatalogUpdate update;
    update.object = u"Справочник1";
    update.objectPresentation = u"Товар";
    update.extendedObjectPresentation = u"Товар (полное)";
    update.listPresentation = u"Товары";
    update.extendedListPresentation = u"Список товаров расширенно";
    update.explanation = u"Пояснение";
    v8::metadata::CatalogUpdateResult result;
    if (!runUpdate(file.path(), update, &result, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK_EQ(result.objectPresentation, u"Товар");
    CHECK_EQ(result.extendedObjectPresentation, u"Товар (полное)");
    CHECK_EQ(result.listPresentation, u"Товары");
    CHECK_EQ(result.extendedListPresentation, u"Список товаров расширенно");
    CHECK_EQ(result.explanation, u"Пояснение");

    // Чтение из базы показывает записанное — на этом строится диалог.
    v8::metadata::CatalogUpdateResult current;
    CHECK(v8::metadata::readCatalogProperties(file.path(), u"Справочник1", &current, &error));
    CHECK_EQ(current.name, u"Справочник1");
    CHECK_EQ(current.objectPresentation, u"Товар");
    CHECK_EQ(current.listPresentation, u"Товары");
    CHECK_EQ(current.explanation, u"Пояснение");

    std::u16string objectText;
    CHECK(readConfigText(file.path(), kCatalogUuid, &objectText, &error));
    CHECK(objectText.find(u"{1,\"ru\",\"Товар\"}") != std::u16string::npos);
    CHECK(objectText.find(u"{1,\"ru\",\"Список товаров расширенно\"}") != std::u16string::npos);

    // Очистка: слот снова пишется как {0}, остальные значения не теряются.
    v8::metadata::CatalogUpdate clear;
    clear.object = u"Справочник1";
    clear.explanation = std::u16string();
    CHECK(runUpdate(file.path(), clear, &result, &error));
    CHECK(result.explanation.empty());
    CHECK_EQ(result.objectPresentation, u"Товар");
    CHECK(v8::metadata::readCatalogProperties(file.path(), u"Справочник1", &current, &error));
    CHECK(current.explanation.empty());
    CHECK_EQ(current.listPresentation, u"Товары");

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(storage_builds_container_readable_back) {
    std::vector<v8::storage::ContainerWriteElement> elements;
    elements.push_back({u"info", std::vector<std::uint8_t>{1, 2, 3}, false});
    elements.push_back({u"text", std::vector<std::uint8_t>{'a', 'b', 'c', 'd', 'e'}, true});
    std::u16string error;
    const std::vector<std::uint8_t> bytes =
        v8::storage::buildContainer(v8::storage::ContainerFormat::Format15, elements, &error);
    CHECK(!bytes.empty());
    CHECK(v8::storage::Container::looksLikeContainer(bytes));
    const std::unique_ptr<v8::storage::Container> container =
        v8::storage::Container::fromBytes(bytes, &error);
    CHECK(container != nullptr);
    if (container == nullptr) {
        return;
    }
    const v8::storage::ContainerElement* info = container->find(u"info");
    const v8::storage::ContainerElement* text = container->find(u"text");
    CHECK(info != nullptr);
    CHECK(text != nullptr);
    if (info == nullptr || text == nullptr) {
        return;
    }
    std::vector<std::uint8_t> payload;
    CHECK(container->readPayload(*info, payload, nullptr, &error));
    CHECK(payload == (std::vector<std::uint8_t>{1, 2, 3}));
    CHECK(container->readPayload(*text, payload, nullptr, &error));
    CHECK(payload == (std::vector<std::uint8_t>{'a', 'b', 'c', 'd', 'e'}));

    // Пустые имена и повторы отвергаются: такой контейнер не соберётся молча.
    std::vector<v8::storage::ContainerWriteElement> bad;
    bad.push_back({u"", std::vector<std::uint8_t>{1}, false});
    CHECK(v8::storage::buildContainer(v8::storage::ContainerFormat::Format15, bad, &error).empty());
    CHECK(!error.empty());
}

V8_TEST(metadata_update_catalog_module_creates_and_edits) {
    TempFile file("module-create");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    // У только что созданного справочника модулей нет — 1С показывает их пустыми.
    std::u16string text;
    bool present = true;
    CHECK(v8::metadata::readCatalogModule(file.path(), u"Справочник1",
                                          v8::metadata::CatalogModuleKind::Object, &text, &present,
                                          &error));
    CHECK(!present);
    CHECK(text.empty());

    const std::u16string objectText = u"// Модуль объекта\nПроцедура ПередЗаписью(Отказ)\nКонецПроцедуры\n";
    std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    v8::metadata::ModuleUpdateResult result;
    CHECK(v8::metadata::updateCatalogModule(*editor, u"Справочник1",
                                            v8::metadata::CatalogModuleKind::Object, objectText,
                                            &result, &error));
    CHECK(result.created);
    CHECK_EQ(result.elementName, std::u16string(kCatalogUuid) + u".0");
    CHECK(editor->save(&error));
    editor.reset();

    CHECK(v8::metadata::readCatalogModule(file.path(), u"Справочник1",
                                          v8::metadata::CatalogModuleKind::Object, &text, &present,
                                          &error));
    CHECK(present);
    CHECK_EQ(text, objectText);

    // Повторная правка существующего модуля: created == false, текст новый.
    std::unique_ptr<v8::storage::DatabaseEditor> second =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(second != nullptr);
    if (second == nullptr) {
        return;
    }
    const std::u16string managerText = u"// Модуль менеджера\nФункция Тест()\n\tВозврат 1;\nКонецФункции\n";
    CHECK(v8::metadata::updateCatalogModule(*second, u"Справочник1",
                                            v8::metadata::CatalogModuleKind::Manager, managerText,
                                            &result, &error));
    CHECK(result.created);
    CHECK_EQ(result.elementName, std::u16string(kCatalogUuid) + u".3");
    CHECK(second->save(&error));
    second.reset();

    CHECK(v8::metadata::readCatalogModule(file.path(), u"Справочник1",
                                          v8::metadata::CatalogModuleKind::Manager, &text, &present,
                                          &error));
    CHECK(present);
    CHECK_EQ(text, managerText);

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(metadata_module_keeps_info_bytes) {
    TempFile file("module-info");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    v8::metadata::ModuleUpdateResult result;
    CHECK(v8::metadata::updateCatalogModule(*editor, u"Справочник1",
                                            v8::metadata::CatalogModuleKind::Object, u"// v1\n",
                                            &result, &error));
    CHECK(editor->save(&error));
    editor.reset();

    // info с непустыми флагами: проект их не понимает и обязан сохранить байт в байт.
    std::vector<std::uint8_t> customInfo{0xEF, 0xBB, 0xBF};
    const std::string infoText = v8::base::toUtf8(u"{3,1,1,\"\",7}");
    customInfo.insert(customInfo.end(), infoText.begin(), infoText.end());
    std::vector<v8::storage::ContainerWriteElement> elements;
    elements.push_back({u"info", customInfo, false});
    elements.push_back({u"text", std::vector<std::uint8_t>{0xEF, 0xBB, 0xBF, '/', '/', ' ', 'x'},
                        false});
    const std::vector<std::uint8_t> container =
        v8::storage::buildContainer(v8::storage::ContainerFormat::Format15, elements, &error);
    CHECK(!container.empty());
    CHECK(setConfigPayload(file.path(), result.elementName, container, &error));

    std::unique_ptr<v8::storage::DatabaseEditor> third =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(third != nullptr);
    if (third == nullptr) {
        return;
    }
    CHECK(v8::metadata::updateCatalogModule(*third, u"Справочник1",
                                            v8::metadata::CatalogModuleKind::Object, u"// v2\n",
                                            &result, &error));
    CHECK(third->save(&error));
    third.reset();

    std::vector<std::uint8_t> stored;
    CHECK(readConfigElement(file.path(), result.elementName, &stored, &error));
    const std::unique_ptr<v8::storage::Container> parsed =
        v8::storage::Container::fromBytes(stored, &error);
    CHECK(parsed != nullptr);
    if (parsed == nullptr) {
        return;
    }
    const v8::storage::ContainerElement* info = parsed->find(u"info");
    CHECK(info != nullptr);
    if (info == nullptr) {
        return;
    }
    std::vector<std::uint8_t> payload;
    CHECK(parsed->readPayload(*info, payload, nullptr, &error));
    CHECK(payload == customInfo);
}

V8_TEST(metadata_add_catalog_attribute_stages_configuration) {
    TempFile file("attribute-add");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    std::vector<v8::metadata::AttributeResult> before;
    CHECK(v8::metadata::readCatalogAttributes(file.path(), u"Справочник1", &before, &error));
    CHECK(before.empty());

    std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    v8::metadata::CatalogAttributeDraft draft;
    draft.catalog = u"Справочник1";
    draft.name = u"Артикул";
    draft.synonym = u"Артикул";
    draft.comment = u"Код поставщика";
    draft.kind = v8::metadata::AttributeKind::String;
    draft.length = 20;
    v8::metadata::AttributeResult added;
    if (!v8::metadata::addCatalogAttribute(*editor, draft, &added, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK_EQ(added.name, u"Артикул");
    CHECK_EQ(added.typeText, u"Строка(20)");
    CHECK(editor->save(&error));
    editor.reset();

    std::vector<v8::metadata::AttributeResult> after;
    CHECK(v8::metadata::readCatalogAttributes(file.path(), u"Справочник1", &after, &error));
    CHECK_EQ(after.size(), std::size_t{1});
    if (!after.empty()) {
        CHECK_EQ(after[0].name, u"Артикул");
        CHECK_EQ(after[0].synonym, u"Артикул");
        CHECK_EQ(after[0].comment, u"Код поставщика");
        CHECK_EQ(after[0].typeText, u"Строка(20)");
    }

    // Применённая конфигурация не тронута: реквизит меняет таблицу, поэтому
    // правка идёт в неприменённую (ADR-0041).
    std::u16string applied;
    CHECK(readConfigText(file.path(), kCatalogUuid, &applied, &error));
    CHECK(applied.find(u"cf4abea7-37b2-11d4-940f-008048da11f9,0") != std::u16string::npos);

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(staged != nullptr);
    if (staged != nullptr) {
        CHECK(staged->recordCount() > 1);
    }
    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(metadata_update_catalog_attribute_edits_fields) {
    TempFile file("attribute-edit");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    v8::metadata::CatalogAttributeDraft draft;
    draft.catalog = u"Справочник1";
    draft.name = u"Артикул";
    draft.kind = v8::metadata::AttributeKind::String;
    draft.length = 20;
    v8::metadata::AttributeResult result;
    CHECK(v8::metadata::addCatalogAttribute(*editor, draft, &result, &error));
    CHECK(editor->save(&error));
    editor.reset();

    editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    v8::metadata::CatalogAttributeUpdate update;
    update.catalog = u"Справочник1";
    update.name = u"Артикул";
    update.newName = u"АртикулПоставщика";
    update.synonym = u"Артикул поставщика";
    update.comment = u"Новый комментарий";
    update.kind = v8::metadata::AttributeKind::Number;
    update.digits = 12;
    update.fraction = 3;
    CHECK(v8::metadata::updateCatalogAttribute(*editor, update, &result, &error));
    CHECK_EQ(result.name, u"АртикулПоставщика");
    CHECK_EQ(result.typeText, u"Число(12,3)");
    CHECK(editor->save(&error));
    editor.reset();

    std::vector<v8::metadata::AttributeResult> attributes;
    CHECK(v8::metadata::readCatalogAttributes(file.path(), u"Справочник1", &attributes, &error));
    CHECK_EQ(attributes.size(), std::size_t{1});
    if (!attributes.empty()) {
        CHECK_EQ(attributes[0].name, u"АртикулПоставщика");
        CHECK_EQ(attributes[0].synonym, u"Артикул поставщика");
        CHECK_EQ(attributes[0].comment, u"Новый комментарий");
        CHECK_EQ(attributes[0].kind, v8::metadata::AttributeKind::Number);
        CHECK_EQ(attributes[0].digits, std::uint32_t{12});
        CHECK_EQ(attributes[0].fraction, std::uint32_t{3});
    }

    // Занятое имя и негодное имя отклоняются до записи.
    editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    v8::metadata::CatalogAttributeDraft duplicate = draft;
    duplicate.name = u"АртикулПоставщика";
    v8::metadata::AttributeResult ignored;
    CHECK(!v8::metadata::addCatalogAttribute(*editor, duplicate, &ignored, &error));
    CHECK(!error.empty());
    editor->discard();

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(metadata_schema_adds_field_exactly_like_platform) {
    // Тексты взяты из реальной базы: до и после применения платформой
    // реквизита «строка 20» у таблицы Reference53 (замер ADR-0043).
    const std::u16string before =
        u"{\"Reference53\",\"N\",53,\"\",\r\n{6,\r\n{\"ID\",0,\r\n{1,\r\n{\"R\",0,0,\"Reference53\",2}\r\n},\"\",0},\r\n{\"Version\",0,\r\n{1,\r\n{\"V\",0,0,\"\",0}\r\n},\"\",0},\r\n{\"Marked\",0,\r\n{1,\r\n{\"L\",0,0,\"\",0}\r\n},\"\",0},\r\n{\"PredefinedID\",0,\r\n{1,\r\n{\"B\",16,0,\"\",0}\r\n},\"\",0},\r\n{\"Code\",0,\r\n{1,\r\n{\"S\",2147483657,0,\"\",0}\r\n},\"\",0},\r\n{\"Description\",0,\r\n{1,\r\n{\"S\",2147483673,0,\"\",0}\r\n},\"\",0}\r\n},\r\n{0},\r\n{3,\r\n{\"ByPredefinedIDNotUniq\",0,\r\n{1,\"PredefinedID\"},0,0,0,\r\n{0},0,0},\r\n{\"Code\",1,\r\n{2,\"Code\",\"ID\"},0,0,0,\r\n{0},0,0},\r\n{\"Descr\",1,\r\n{2,\"Description\",\"ID\"},0,0,0,\r\n{0},0,0}\r\n},1,\"R\",\r\n{0},\r\n{0},\"\",0,0}";
    const std::u16string after =
        u"{\"Reference53\",\"N\",53,\"\",\r\n{7,\r\n{\"ID\",0,\r\n{1,\r\n{\"R\",0,0,\"Reference53\",2}\r\n},\"\",0},\r\n{\"Version\",0,\r\n{1,\r\n{\"V\",0,0,\"\",0}\r\n},\"\",0},\r\n{\"Marked\",0,\r\n{1,\r\n{\"L\",0,0,\"\",0}\r\n},\"\",0},\r\n{\"PredefinedID\",0,\r\n{1,\r\n{\"B\",16,0,\"\",0}\r\n},\"\",0},\r\n{\"Code\",0,\r\n{1,\r\n{\"S\",2147483657,0,\"\",0}\r\n},\"\",0},\r\n{\"Description\",0,\r\n{1,\r\n{\"S\",2147483673,0,\"\",0}\r\n},\"\",0},\r\n{\"Fld63\",0,\r\n{1,\r\n{\"S\",2147483668,0,\"\",0}\r\n},\"\",0}\r\n},\r\n{0},\r\n{3,\r\n{\"ByPredefinedIDNotUniq\",0,\r\n{1,\"PredefinedID\"},0,0,0,\r\n{0},0,0},\r\n{\"Code\",1,\r\n{2,\"Code\",\"ID\"},0,0,0,\r\n{0},0,0},\r\n{\"Descr\",1,\r\n{2,\"Description\",\"ID\"},0,0,0,\r\n{0},0,0}\r\n},1,\"R\",\r\n{0},\r\n{0},\"\",0,0}";

    CHECK_EQ(v8::metadata::schemaFieldCount(before, 53).value_or(0), std::uint32_t{6});
    CHECK_EQ(v8::metadata::schemaFieldCount(after, 53).value_or(0), std::uint32_t{7});
    v8::metadata::TableFieldDraft field;
    field.name = u"Fld63";
    field.type = u'S';
    field.length = 20;
    std::u16string error;
    const std::optional<std::u16string> updated =
        v8::metadata::addSchemaField(before, 53, field, &error);
    CHECK(updated.has_value());
    if (!updated.has_value()) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    // Байт в байт как у платформы: и счётчик полей, и само описание.
    CHECK_EQ(*updated, after);
}

V8_TEST(metadata_dbnames_adds_field_entry) {
    const std::u16string names =
        u"{2,\r\n{2,\r\n{00000000-0000-0000-0000-000000000000,\"Consts\",1},\r\n"
        u"{c2df2841-7553-48d2-908a-24c456c023bd,\"Fld\",2}\r\n}\r\n}";
    CHECK_EQ(v8::metadata::maxDbNamesField(names).value_or(0), std::uint32_t{2});
    std::u16string error;
    const std::optional<std::u16string> updated = v8::metadata::addDbNamesField(
        names, u"5111a3f4-0000-4000-8000-000000000001", 3, &error);
    CHECK(updated.has_value());
    if (!updated.has_value()) {
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(updated->rfind(u"\"Fld\",3}", 0) == 0 ||
          updated->find(u"{\"Fld\",3}") != std::u16string::npos ||
          updated->find(u"\"Fld\",3}") != std::u16string::npos);
    CHECK(updated->find(u"{3,\r\n{3,") == 0);
}

V8_TEST(metadata_native_apply_restructures_table) {
    TempFile file("native-apply");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    v8::metadata::AttributeResult attribute;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogAttributeDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цвет";
        draft.kind = v8::metadata::AttributeKind::String;
        draft.length = 30;
        CHECK(v8::metadata::addCatalogAttribute(*editor, draft, &attribute, &error));
        CHECK(editor->save(&error));
    }

    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }
        CHECK(applied.attributesAdded == 1);
        CHECK(applied.filesApplied > 0);
        CHECK(editor->save(&error));
    }

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }

    // Физическая таблица справочника получила поле NVC 30.
    bool tableFound = false;
    for (const std::unique_ptr<v8::storage::Table>& tablePtr : database->tables()) {
        const v8::storage::Table& table = *tablePtr;
        if (table.name().rfind(u"_Reference", 0) != 0) {
            continue;
        }
        tableFound = true;
        const v8::storage::Field* added = nullptr;
        for (const v8::storage::Field& field : table.fields()) {
            if (field.name.rfind(u"_FLD", 0) == 0) {
                added = &field;
            }
        }
        CHECK(added != nullptr);
        if (added != nullptr) {
            CHECK(added->type == v8::storage::FieldType::VariableString);
            CHECK_EQ(added->length, std::uint32_t{30});
        }
    }
    CHECK(tableFound);

    // DBNames связал GUID реквизита с номером поля.
    const v8::storage::Table* params = database->findTable(u"PARAMS");
    CHECK(params != nullptr);
    bool linkFound = false;
    if (params != nullptr) {
        std::size_t nameIndex = params->fields().size();
        std::size_t dataIndex = params->fields().size();
        for (std::size_t i = 0; i < params->fields().size(); ++i) {
            if (v8::base::equalsIgnoreCase(params->fields()[i].name, u"FILENAME")) {
                nameIndex = i;
            }
            if (v8::base::equalsIgnoreCase(params->fields()[i].name, u"BINARYDATA")) {
                dataIndex = i;
            }
        }
        CHECK(nameIndex < params->fields().size());
        for (std::uint32_t record = 0; record < params->recordCount() && !linkFound; ++record) {
            v8::storage::Record row;
            CHECK(params->readRecord(record, row, &error));
            if (row.deleted || row.values[nameIndex].text != u"DBNames") {
                continue;
            }
            std::vector<std::uint8_t> stored;
            CHECK(params->readBlob(row.values[dataIndex].blob, stored, &error));
            const std::optional<std::vector<std::uint8_t>> inflated = v8::storage::inflateRaw(
                stored, v8::storage::kDefaultInflateLimit, &error);
            const std::vector<std::uint8_t>& payload = inflated ? *inflated : stored;
            const std::string text(payload.begin(), payload.end());
            linkFound = text.find(v8::base::toUtf8(attribute.uuid) + ",\"Fld\",") !=
                        std::string::npos;
        }
    }
    CHECK(linkFound);

    // CONFIGSAVE очищена, в применённой конфигурации реквизит есть.
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(staged != nullptr);
    std::uint32_t liveStaged = 0;
    if (staged != nullptr) {
        for (std::uint32_t record = 0; record < staged->recordCount(); ++record) {
            v8::storage::Record row;
            CHECK(staged->readRecord(record, row, &error));
            if (!row.deleted) {
                ++liveStaged;
            }
        }
    }
    CHECK_EQ(liveStaged, std::uint32_t{0});
}

V8_TEST(metadata_native_apply_removes_attribute_field) {
    TempFile file("native-remove");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    // Добавляем реквизит и применяем сами.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogAttributeDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цвет";
        v8::metadata::AttributeResult attribute;
        CHECK(v8::metadata::addCatalogAttribute(*editor, draft, &attribute, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(applied.attributesAdded == 1);
        CHECK(editor->save(&error));
    }
    const auto fieldCount = [&](std::uint32_t* count) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        for (const std::unique_ptr<v8::storage::Table>& table : database->tables()) {
            if (table->name().rfind(u"_Reference", 0) != 0) {
                continue;
            }
            *count = 0;
            for (const v8::storage::Field& field : table->fields()) {
                if (field.name.rfind(u"_FLD", 0) == 0) {
                    ++*count;
                }
            }
        }
        return true;
    };
    std::uint32_t count = 0;
    CHECK(fieldCount(&count));
    CHECK_EQ(count, std::uint32_t{1});

    // Убираем реквизит: поле уходит из таблицы, запись DBNames остаётся.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeCatalogAttribute(*editor, u"Справочник1", u"Цвет", &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(applied.attributesRemoved == 1);
        CHECK(editor->save(&error));
    }
    count = 99;
    CHECK(fieldCount(&count));
    CHECK_EQ(count, std::uint32_t{0});

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    const v8::storage::Table* params = database != nullptr ? database->findTable(u"PARAMS") : nullptr;
    CHECK(params != nullptr);
}

V8_TEST(metadata_native_apply_converts_values_on_retype) {
    TempFile file("native-convert");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    // Реквизит-строка + применение.
    v8::metadata::AttributeResult attribute;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogAttributeDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цвет";
        draft.length = 20;
        CHECK(v8::metadata::addCatalogAttribute(*editor, draft, &attribute, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(editor->save(&error));
    }

    // Имя физического поля задаёт DBNames базовой базы — узнаём его.
    std::u16string fieldName;
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            for (const std::unique_ptr<v8::storage::Table>& candidate : database->tables()) {
                if (candidate->name().rfind(u"_Reference", 0) != 0) {
                    continue;
                }
                for (const v8::storage::Field& field : candidate->fields()) {
                    if (field.name.rfind(u"_FLD", 0) == 0) {
                        fieldName = field.name;
                    }
                }
            }
        }
    }
    CHECK(!fieldName.empty());

    // Строка со значением «123» в новом реквизите.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        const v8::storage::Table* table = nullptr;
        for (const std::unique_ptr<v8::storage::Table>& candidate :
             editor->database().tables()) {
            if (candidate->name().rfind(u"_Reference", 0) != 0) {
                continue;
            }
            for (const v8::storage::Field& field : candidate->fields()) {
                if (field.name.rfind(u"_FLD", 0) == 0) {
                    table = candidate.get();
                }
            }
        }
        CHECK(table != nullptr);
        if (table != nullptr) {
            v8::storage::FieldValues values;
            values.emplace_back(u"_IDRREF", u"0x11111111222233334444555555555555");
            values.emplace_back(u"_CODE", u"001");
            values.emplace_back(u"_DESCRIPTION", u"Тест");
            values.emplace_back(fieldName, u"123");
            std::uint32_t record = 0;
            CHECK(editor->appendRecord(table->name(), values, &record, &error));
        }
        CHECK(editor->save(&error));
    }

    // Смена типа на число и применение: значение должно переехать.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogAttributeUpdate update;
        update.catalog = u"Справочник1";
        update.name = u"Цвет";
        update.kind = v8::metadata::AttributeKind::Number;
        update.digits = 10;
        update.fraction = 2;
        v8::metadata::AttributeResult changed;
        CHECK(v8::metadata::updateCatalogAttribute(*editor, update, &changed, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(applied.attributesRemoved == 1);
        CHECK(applied.attributesAdded == 1);
        CHECK(editor->save(&error));
    }

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    bool checked = false;
    for (const std::unique_ptr<v8::storage::Table>& table : database->tables()) {
        if (table->name().rfind(u"_Reference", 0) != 0) {
            continue;
        }
        for (const v8::storage::Field& field : table->fields()) {
            if (field.name != fieldName) {
                continue;
            }
            CHECK(field.type == v8::storage::FieldType::Number);
            bool foundLive = false;
            v8::storage::Record row;
            for (std::uint32_t r = 0; r < table->recordCount() && !foundLive; ++r) {
                CHECK(table->readRecord(r, row, &error));
                foundLive = !row.deleted;
            }
            CHECK(foundLive);
            if (!foundLive) {
                continue;
            }
            const std::u16string valueText = row.values[&field - table->fields().data()].text;
            CHECK_EQ(valueText, std::u16string(u"123"));
            checked = true;
        }
    }
    CHECK(checked);
}

V8_TEST(metadata_native_apply_creates_catalog_with_attributes) {
    TempFile file("native-new-catalog");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    std::vector<std::u16string> before;
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            for (const std::unique_ptr<v8::storage::Table>& table : database->tables()) {
                if (table->name().rfind(u"_Reference", 0) == 0) {
                    before.push_back(table->name());
                }
            }
        }
    }

    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogDraft draft;
        draft.name = u"НовыйСправочник";
        draft.uuid = kSecondCatalogUuid;
        v8::metadata::CatalogWriteResult created;
        CHECK(v8::metadata::addEmptyCatalog(*editor, draft, &created, &error));
        v8::metadata::CatalogAttributeDraft attribute;
        attribute.catalog = u"НовыйСправочник";
        attribute.name = u"Цвет";
        attribute.length = 25;
        v8::metadata::AttributeResult added;
        CHECK(v8::metadata::addCatalogAttribute(*editor, attribute, &added, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }
        CHECK(applied.catalogsAdded == 1);
        CHECK(editor->save(&error));
    }

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    bool newTableWithField = false;
    for (const std::unique_ptr<v8::storage::Table>& table : database->tables()) {
        if (table->name().rfind(u"_Reference", 0) != 0 ||
            std::find(before.begin(), before.end(), table->name()) != before.end()) {
            continue;
        }
        for (const v8::storage::Field& field : table->fields()) {
            if (field.name.rfind(u"_FLD", 0) == 0) {
                newTableWithField = field.type == v8::storage::FieldType::VariableString &&
                                    field.length == 25;
            }
        }
    }
    CHECK(newTableWithField);

    std::vector<v8::metadata::AttributeResult> attributes;
    CHECK(v8::metadata::readCatalogAttributes(file.path(), u"НовыйСправочник", &attributes,
                                              &error));
    CHECK(attributes.size() == 1);
}

V8_TEST(metadata_tabular_sections_real_catalog) {
    const std::u16string catalog = readFixtureText("tabulars/catalog-tipy.txt");
    const std::u16string dbNames = readFixtureText("tabulars/dbn-tipy.txt");
    CHECK(!catalog.empty());
    CHECK(!dbNames.empty());
    std::vector<v8::metadata::TabularSectionResult> sections;
    std::u16string error;
    CHECK(v8::metadata::parseTabularSectionsText(
        catalog, u"739f0e19-0dd3-4975-8492-6d8cc40b592e", dbNames, &sections, &error));
    CHECK_EQ(sections.size(), std::size_t{4});
    if (sections.size() != 4) {
        return;
    }
    CHECK_EQ(sections[0].name, std::u16string(u"ЭлементыКоллекции"));
    CHECK_EQ(sections[0].tableNumber, 103u);
    CHECK_EQ(sections[0].tableName, std::u16string(u"_Reference53_VT103"));
    CHECK_EQ(sections[0].attributes.size(), std::size_t{1});
    if (!sections[0].attributes.empty()) {
        CHECK_EQ(sections[0].attributes[0].name, std::u16string(u"Тип"));
        CHECK_EQ(sections[0].attributes[0].typeText, std::u16string(u"СправочникСсылка"));
        CHECK(sections[0].attributes[0].kind == v8::metadata::AttributeKind::Reference);
    }
    CHECK_EQ(sections[1].name, std::u16string(u"Доступность"));
    CHECK_EQ(sections[1].tableNumber, 106u);
    CHECK_EQ(sections[2].name, std::u16string(u"ГенерируемыеТипы"));
    CHECK_EQ(sections[2].tableNumber, 109u);
    CHECK_EQ(sections[2].attributes.size(), std::size_t{3});
    if (sections[2].attributes.size() == 3) {
        CHECK_EQ(sections[2].attributes[0].typeText, std::u16string(u"Строка(150)"));
        CHECK_EQ(sections[2].attributes[1].synonym, std::u16string(u"Английское имя"));
        CHECK_EQ(sections[2].attributes[2].typeText, std::u16string(u"Булево"));
    }
    CHECK_EQ(sections[3].name, std::u16string(u"СтандартныеРеквизиты"));
    CHECK_EQ(sections[3].tableNumber, 114u);
    CHECK_EQ(sections[3].attributes.size(), std::size_t{6});
    if (sections[3].attributes.size() == 6) {
        CHECK_EQ(sections[3].attributes[2].typeText, std::u16string(u"Число(5.0)"));
    }
}

V8_TEST(metadata_tabular_sections_absent_is_not_error) {
    std::vector<v8::metadata::TabularSectionResult> sections;
    std::u16string error;
    CHECK(v8::metadata::parseTabularSectionsText(u"{0}", u"739f0e19-0dd3-4975-8492-6d8cc40b592e",
                                                 readFixtureText("tabulars/dbn-tipy.txt"),
                                                 &sections, &error));
    CHECK(sections.empty());
}

V8_TEST(metadata_add_tabular_section_native_apply) {
    TempFile file("tabular-add");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    v8::metadata::TabularSectionResult added;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::TabularSectionDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Товары";
        draft.synonym = u"Товары";
        v8::metadata::CatalogAttributeDraft quantity;
        quantity.name = u"Количество";
        quantity.kind = v8::metadata::AttributeKind::Number;
        quantity.digits = 10;
        quantity.fraction = 3;
        draft.attributes.push_back(quantity);
        v8::metadata::CatalogAttributeDraft comment;
        comment.name = u"Комментарий";
        comment.kind = v8::metadata::AttributeKind::String;
        comment.length = 50;
        draft.attributes.push_back(comment);
        if (!v8::metadata::addTabularSection(*editor, draft, &added, &error)) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }
        CHECK(!added.uuid.empty());
        CHECK(editor->save(&error));
    }

    std::vector<v8::metadata::TabularSectionResult> staged;
    CHECK(v8::metadata::readCatalogTabularSections(file.path(), u"Справочник1", &staged, &error));
    CHECK_EQ(staged.size(), std::size_t{1});
    if (staged.size() == 1) {
        CHECK_EQ(staged[0].name, u"Товары");
        CHECK_EQ(staged[0].attributes.size(), std::size_t{2});
        if (staged[0].attributes.size() == 2) {
            CHECK_EQ(staged[0].attributes[0].typeText, u"Число(10.3)");
            CHECK_EQ(staged[0].attributes[1].typeText, u"Строка(50)");
        }
    }

    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }
        CHECK_EQ(applied.tabularSectionsAdded, std::size_t{1});
        CHECK(editor->save(&error));
    }

    std::vector<v8::metadata::TabularSectionResult> applied;
    CHECK(v8::metadata::readCatalogTabularSections(file.path(), u"Справочник1", &applied, &error));
    CHECK_EQ(applied.size(), std::size_t{1});
    if (applied.size() != 1) {
        return;
    }
    CHECK_EQ(applied[0].name, u"Товары");
    CHECK(applied[0].tableNumber != 0);
    CHECK(applied[0].tableName.find(u"_VT") != std::u16string::npos);

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* table = database->findTable(applied[0].tableName);
    CHECK(table != nullptr);
    if (table != nullptr) {
        CHECK_EQ(table->fields().size(), std::size_t{5});
        CHECK_EQ(table->fields()[0].name,
                 u"_REFERENCE" + [&] {
                     std::u16string text;
                     for (char16_t ch : applied[0].tableName) {
                         if (ch >= u'0' && ch <= u'9') {
                             text += ch;
                         } else if (!text.empty()) {
                             break;
                         }
                     }
                     return text;
                 }() +
                     u"_IDRREF");
    }
}

V8_TEST(metadata_tabular_section_attribute_add_remove_native_apply) {
    TempFile file("tabular-attr");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    // Табличная часть с одним реквизитом, чтобы было куда добавлять.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::TabularSectionDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Товары";
        v8::metadata::CatalogAttributeDraft quantity;
        quantity.name = u"Количество";
        quantity.kind = v8::metadata::AttributeKind::Number;
        quantity.digits = 10;
        quantity.fraction = 3;
        draft.attributes.push_back(quantity);
        v8::metadata::TabularSectionResult created;
        CHECK(v8::metadata::addTabularSection(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK_EQ(applied.tabularSectionsAdded, std::size_t{1});
        CHECK(editor->save(&error));
    }

    std::vector<v8::metadata::TabularSectionResult> sections;
    CHECK(v8::metadata::readCatalogTabularSections(file.path(), u"Справочник1", &sections, &error));
    CHECK_EQ(sections.size(), std::size_t{1});
    if (sections.size() != 1) {
        return;
    }
    const std::u16string tableName = sections[0].tableName;

    // Добавление реквизита ТЧ.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogAttributeDraft draft;
        draft.name = u"Скидка";
        draft.kind = v8::metadata::AttributeKind::Number;
        draft.digits = 5;
        draft.fraction = 2;
        v8::metadata::AttributeResult added;
        if (!v8::metadata::addTabularSectionAttribute(*editor, u"Справочник1", u"Товары", draft,
                                                      &added, &error)) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }
        CHECK_EQ(added.name, u"Скидка");
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK_EQ(applied.tabularAttributesAdded, std::size_t{1});
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table = database->findTable(tableName);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK_EQ(table->fields().size(), std::size_t{5});
            }
        }
    }

    // Удаление реквизита ТЧ.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (!v8::metadata::removeTabularSectionAttribute(*editor, u"Справочник1", u"Товары",
                                                         u"Скидка", &error)) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }
        CHECK_EQ(applied.tabularAttributesRemoved, std::size_t{1});
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table = database->findTable(tableName);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK_EQ(table->fields().size(), std::size_t{4});
            }
        }
    }
}

V8_TEST(metadata_add_reference_attribute_native_apply) {
    TempFile file("ref-attr");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogAttributeDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"СсылкаНаСебя";
        draft.kind = v8::metadata::AttributeKind::Reference;
        draft.referenceName = u"Справочник1";
        v8::metadata::AttributeResult added;
        if (!v8::metadata::addCatalogAttribute(*editor, draft, &added, &error)) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }
        CHECK_EQ(added.typeText, u"СправочникСсылка.Справочник1");
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        if (!v8::metadata::applyStagedConfiguration(*editor, &applied, &error)) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        }
        CHECK_EQ(applied.attributesAdded, std::size_t{1});
        CHECK(editor->save(&error));
    }

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    for (const std::unique_ptr<v8::storage::Table>& table : database->tables()) {
        if (table->name().rfind(u"_Reference", 0) != 0 ||
            table->name().find(u"_VT") != std::u16string::npos) {
            continue;
        }
        bool found = false;
        for (const v8::storage::Field& field : table->fields()) {
            if (field.name.find(u"RREF") != std::u16string::npos) {
                found = true;
                CHECK(field.type == v8::storage::FieldType::Binary);
            }
        }
        if (found) {
            CHECK(true);
            return;
        }
    }
    CHECK(false);
}

V8_TEST(metadata_remove_tabular_section_keeps_table) {
    TempFile file("tabular-remove");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));

    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::TabularSectionDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Товары";
        v8::metadata::TabularSectionResult created;
        CHECK(v8::metadata::addTabularSection(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK_EQ(applied.tabularSectionsAdded, std::size_t{1});
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::TabularSectionResult> sections;
    CHECK(v8::metadata::readCatalogTabularSections(file.path(), u"Справочник1", &sections, &error));
    CHECK_EQ(sections.size(), std::size_t{1});
    if (sections.size() != 1) {
        return;
    }
    const std::u16string tableName = sections[0].tableName;

    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeTabularSection(*editor, u"Справочник1", u"Товары", &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::TabularSectionResult> after;
    CHECK(v8::metadata::readCatalogTabularSections(file.path(), u"Справочник1", &after, &error));
    CHECK(after.empty());

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database != nullptr) {
        CHECK(database->findTable(tableName) != nullptr);  // платформа таблицу не удаляет
    }
}

V8_TEST(metadata_reserved_attribute_names_rejected) {
    CHECK(v8::metadata::isReservedCatalogAttributeName(u"Владелец"));
    CHECK(v8::metadata::isReservedCatalogAttributeName(u"Код"));
    CHECK(v8::metadata::isReservedCatalogAttributeName(u"наименование"));
    CHECK(!v8::metadata::isReservedCatalogAttributeName(u"Артикул"));
    CHECK(v8::metadata::isReservedTabularAttributeName(u"НомерСтроки"));
    CHECK(v8::metadata::isReservedTabularAttributeName(u"Ссылка"));
    CHECK(!v8::metadata::isReservedTabularAttributeName(u"Цена"));

    TempFile file("reserved");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    v8::metadata::CatalogAttributeDraft draft;
    draft.catalog = u"Справочник1";
    draft.name = u"Владелец";
    v8::metadata::AttributeResult ignored;
    CHECK(!v8::metadata::addCatalogAttribute(*editor, draft, &ignored, &error));
    CHECK(error.find(u"зарезервировано") != std::u16string::npos);
}

V8_TEST(metadata_add_composite_reference_attribute) {
    TempFile file("composite-ref");
    std::u16string error;
    CHECK(prepareCatalogBase(file, &error));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogDraft second;
        second.name = u"Справочник2";
        second.uuid = u"7b0f3c2e-2d51-4f6a-9a3e-2f5c1d8e4a10";
        v8::metadata::CatalogWriteResult created;
        CHECK(v8::metadata::applyEmptyCatalog(*editor, second, &created, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogAttributeDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        draft.kind = v8::metadata::AttributeKind::Reference;
        draft.referenceNames = {u"Справочник1", u"Справочник2"};
        v8::metadata::AttributeResult added;
        CHECK(v8::metadata::addCatalogAttribute(*editor, draft, &added, &error));
        CHECK_EQ(added.referenceTypeUuids.size(), std::size_t{2});
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::AttributeResult> attributes;
    CHECK(v8::metadata::readCatalogAttributes(file.path(), u"Справочник1", &attributes, &error));
    bool found = false;
    for (const v8::metadata::AttributeResult& attribute : attributes) {
        if (attribute.name != u"Цель") {
            continue;
        }
        found = true;
        CHECK(attribute.kind == v8::metadata::AttributeKind::Reference);
        CHECK_EQ(attribute.referenceTypeUuids.size(), std::size_t{2});
        CHECK(attribute.typeText.find(u"СправочникСсылка.Справочник1") != std::u16string::npos);
        CHECK(attribute.typeText.find(u"СправочникСсылка.Справочник2") != std::u16string::npos);
    }
    CHECK(found);
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database != nullptr) {
        bool hasTypeField = false;
        for (const std::unique_ptr<v8::storage::Table>& table : database->tables()) {
            for (const v8::storage::Field& field : table->fields()) {
                if (field.name.size() >= 5 &&
                    field.name.compare(field.name.size() - 5, 5, u"_TYPE") == 0) {
                    hasTypeField = true;
                }
            }
        }
        CHECK(hasTypeField);
    }
}

V8_TEST(metadata_add_and_edit_common_module) {
    TempFile file("common-module");
    std::u16string error;
    // Пустая база без конфигурации: createInitialConfiguration пишет шаблон,
    // в котором есть список класса «Общие модули».
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CommonModuleDraft draft;
        draft.name = u"Модуль1";
        draft.synonym = u"Модуль1";
        draft.moduleText = u"// начальный\n";
        v8::metadata::CommonModuleResult created;
        CHECK(v8::metadata::addCommonModule(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK_EQ(created.moduleElement, uuid + u".0");
        CHECK(editor->save(&error));
    }
    {
        std::u16string text;
        CHECK(v8::metadata::readCommonModule(file.path(), u"Модуль1", &text, &error));
        CHECK(text.find(u"// начальный") != std::u16string::npos);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ModuleUpdateResult result;
        CHECK(v8::metadata::updateCommonModule(*editor, u"Модуль1",
                                               u"Процедура Тест() Экспорт\nКонецПроцедуры\n",
                                               &result, &error));
        CHECK(editor->save(&error));
    }
    {
        std::u16string text;
        CHECK(v8::metadata::readCommonModule(file.path(), u"Модуль1", &text, &error));
        CHECK(text.find(u"Процедура Тест()") != std::u16string::npos);
    }
}

V8_TEST(metadata_common_module_flags_and_rename) {
    TempFile file("common-module-flags");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CommonModuleDraft draft;
        draft.name = u"Серверный";
        draft.flags.clientOrdinary = false;
        draft.flags.server = true;
        draft.flags.privileged = true;
        draft.flags.global = true;
        draft.flags.returnValuesReuse = 2;
        v8::metadata::CommonModuleResult created;
        CHECK(v8::metadata::addCommonModule(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::CommonModuleDraft properties;
        const bool readOk =
            v8::metadata::readCommonModuleProperties(file.path(), u"Серверный", &properties,
                                                     &error);
        if (!readOk) {
            std::cerr << "  readCommonModuleProperties: " << v8::base::toUtf8(error) << '\n';
        }
        CHECK(readOk);
        CHECK(properties.name == u"Серверный");
        CHECK(properties.flags.server);
        CHECK(properties.flags.privileged);
        CHECK(properties.flags.global);
        CHECK(!properties.flags.clientOrdinary);
        CHECK_EQ(properties.flags.returnValuesReuse, 2u);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CommonModuleUpdate update;
        update.name = u"Серверный";
        update.newName = u"Серверный2";
        update.synonym = u"Серверный модуль";
        update.comment = u"правка";
        v8::metadata::CommonModuleFlags flags;
        flags.server = true;
        flags.serverCall = true;
        update.flags = flags;
        v8::metadata::CommonModuleDraft updated;
        CHECK(v8::metadata::updateCommonModuleProperties(*editor, update, &updated, &error));
        CHECK(editor->save(&error));
    }
    {
        std::vector<v8::metadata::AttributeResult> ignored;  // просто проверка чтения свойств
        v8::metadata::CommonModuleDraft properties;
        CHECK(v8::metadata::readCommonModuleProperties(file.path(), u"Серверный2", &properties,
                                                       &error));
        CHECK(properties.name == u"Серверный2");
        CHECK(properties.flags.server);
        CHECK(properties.flags.serverCall);
        CHECK(!properties.flags.global);
        CHECK(!properties.flags.privileged);
        CHECK(properties.synonym == u"Серверный модуль");
        CHECK(properties.comment == u"правка");
    }
}

V8_TEST(metadata_remove_common_module) {
    TempFile file("common-module-remove");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        v8::metadata::CommonModuleDraft draft;
        draft.name = u"Удаляемый";
        v8::metadata::CommonModuleResult created;
        CHECK(v8::metadata::addCommonModule(*editor, draft, &created, &error));
        CHECK(!created.uuid.empty());
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeCommonModule(*editor, u"Удаляемый", &error));
        CHECK(editor->save(&error));
    }
    std::u16string text;
    CHECK(!v8::metadata::readCommonModule(file.path(), u"Удаляемый", &text, &error));
    v8::metadata::CommonModuleDraft properties;
    CHECK(!v8::metadata::readCommonModuleProperties(file.path(), u"Удаляемый", &properties,
                                                    &error));
}

/// Первая правка пустой базы — не только справочник: общий модуль создаёт
/// первую конфигурацию сам (ADR-0033, ADR-0085).
V8_TEST(metadata_common_module_creates_first_configuration) {
    TempFile file("common-module-empty-base");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        // Пустая база открывается читателем без предупреждений: отсутствие
        // конфигурации — её обычное состояние, а не ошибка (ADR-0084).
        const std::unique_ptr<v8::metadata::cf::Reader> reader =
            v8::metadata::cf::Reader::open(file.path(), &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            CHECK(reader->configuration().configGuid.empty());
            CHECK(reader->configuration().warnings.empty());
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CommonModuleDraft draft;
        draft.name = u"ПервыйМодуль";
        draft.moduleText = u"Процедура Тест() Экспорт\nКонецПроцедуры\n";
        v8::metadata::CommonModuleResult created;
        CHECK(v8::metadata::addCommonModule(*editor, draft, &created, &error));
        CHECK(created.configurationCreated);
        CHECK(!created.uuid.empty());
        CHECK_EQ(created.moduleElement, created.uuid + u".0");
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::metadata::cf::Reader> reader =
            v8::metadata::cf::Reader::open(file.path(), &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            CHECK(!reader->configuration().configGuid.empty());
            CHECK(reader->configuration().warnings.empty());
            bool found = false;
            for (const v8::metadata::cf::Category& category : reader->configuration().categories) {
                for (const v8::metadata::cf::Object& object : category.objects) {
                    if (object.name == u"ПервыйМодуль") {
                        found = true;
                    }
                }
            }
            CHECK(found);
        }
        std::u16string text;
        CHECK(v8::metadata::readCommonModule(file.path(), u"ПервыйМодуль", &text, &error));
        CHECK(text.find(u"Процедура Тест()") != std::u16string::npos);
    }
}

/// Параметр сеанса — такая же первая правка пустой базы (ADR-0033, ADR-0085).
V8_TEST(metadata_session_parameter_creates_first_configuration) {
    TempFile file("session-parameter-empty-base");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::SessionParameterDraft draft;
        draft.name = u"ТекущийПользователь";
        v8::metadata::SessionParameterResult created;
        CHECK(v8::metadata::addSessionParameter(*editor, draft, &created, &error));
        CHECK(created.configurationCreated);
        CHECK(!created.uuid.empty());
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::SessionParameterInfo> parameters;
    CHECK(v8::metadata::listSessionParameters(file.path(), &parameters, &error));
    CHECK_EQ(parameters.size(), std::size_t{1});
    if (!parameters.empty()) {
        CHECK_EQ(parameters.front().name, u"ТекущийПользователь");
    }
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(file.path(), &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        CHECK(!reader->configuration().configGuid.empty());
        CHECK(reader->configuration().warnings.empty());
    }
}

/// Общий реквизит — ещё один объект без физической таблицы: проверяем
/// создание, чтение и правку свойств на первой конфигурации (ADR-0089).
V8_TEST(metadata_common_attributes_round_trip) {
    TempFile file("common-attributes");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CommonAttributeDraft draft;
        draft.name = u"ОбщийРеквизит1";
        draft.synonym = u"Общий реквизит 1";
        draft.length = 80;
        draft.autoUse = false;
        v8::metadata::CommonAttributeResult created;
        CHECK(v8::metadata::addCommonAttribute(*editor, draft, &created, &error));
        CHECK(created.configurationCreated);
        CHECK(!created.uuid.empty());
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::CommonAttributeInfo> attributes;
    CHECK(v8::metadata::listCommonAttributes(file.path(), &attributes, &error));
    CHECK_EQ(attributes.size(), 1u);
    if (!attributes.empty()) {
        CHECK_EQ(attributes.front().name, u"ОбщийРеквизит1");
        CHECK_EQ(attributes.front().synonym, u"Общий реквизит 1");
        CHECK(attributes.front().kind == v8::metadata::AttributeKind::String);
        CHECK_EQ(attributes.front().length, 80u);
        CHECK(!attributes.front().autoUse);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CommonAttributeUpdate update;
        update.uuid = attributes.front().uuid;
        update.newName = u"ОбщийРеквизит2";
        update.synonym = u"Новый синоним";
        update.comment = u"Комментарий";
        update.kind = v8::metadata::AttributeKind::Number;
        update.digits = 12;
        update.fraction = 3;
        update.autoUse = true;
        v8::metadata::CommonAttributeResult saved;
        CHECK(v8::metadata::updateCommonAttribute(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listCommonAttributes(file.path(), &attributes, &error));
    CHECK_EQ(attributes.size(), 1u);
    if (!attributes.empty()) {
        CHECK_EQ(attributes.front().name, u"ОбщийРеквизит2");
        CHECK_EQ(attributes.front().synonym, u"Новый синоним");
        CHECK_EQ(attributes.front().comment, u"Комментарий");
        CHECK(attributes.front().kind == v8::metadata::AttributeKind::Number);
        CHECK_EQ(attributes.front().digits, 12u);
        CHECK_EQ(attributes.front().fraction, 3u);
        CHECK(attributes.front().autoUse);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeCommonAttribute(*editor, attributes.front().uuid, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listCommonAttributes(file.path(), &attributes, &error));
    CHECK(attributes.empty());
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(file.path(), &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        CHECK(reader->configuration().warnings.empty());
    }
}

/// План обмена — самостоятельный объект без физической таблицы: проверяем
/// создание, чтение, правку свойств и удаление на первой конфигурации.
V8_TEST(metadata_exchange_plans_round_trip) {
    TempFile file("exchange-plans");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanDraft draft;
        draft.name = u"ПланОбмена1";
        draft.synonym = u"План обмена 1";
        draft.comment = u"Основной план";
        draft.codeLength = 9;
        draft.descriptionLength = 100;
        draft.distributedInfoBase = true;
        v8::metadata::ExchangePlanContentItem contentItem;
        contentItem.metadata = u"Catalog.Номенклатура";
        contentItem.uuid = u"11111111-1111-1111-1111-111111111111";
        contentItem.autoRecord = true;
        draft.content.push_back(contentItem);
        v8::metadata::ExchangePlanResult created;
        CHECK(v8::metadata::addExchangePlan(*editor, draft, &created, &error));
        CHECK(created.configurationCreated);
        CHECK(!created.uuid.empty());
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::ExchangePlanInfo> plans;
    CHECK(v8::metadata::listExchangePlans(file.path(), &plans, &error));
    CHECK_EQ(plans.size(), 1u);
    if (!plans.empty()) {
        CHECK_EQ(plans.front().name, u"ПланОбмена1");
        CHECK_EQ(plans.front().synonym, u"План обмена 1");
        CHECK_EQ(plans.front().comment, u"Основной план");
        CHECK_EQ(plans.front().codeLength, 9u);
        CHECK_EQ(plans.front().descriptionLength, 100u);
        CHECK(plans.front().distributedInfoBase);
        CHECK(!plans.front().includeConfigurationExtensions);
        CHECK_EQ(plans.front().content.size(), 1u);
        if (!plans.front().content.empty()) {
            CHECK_EQ(plans.front().content.front().uuid,
                     u"11111111-1111-1111-1111-111111111111");
            CHECK(plans.front().content.front().autoRecord);
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        // Длины кода и наименования после создания таблицы узлов меняет только
        // платформа: движок поля и индексы не перестраивает (ADR-0122).
        v8::metadata::ExchangePlanUpdate lengths;
        lengths.uuid = plans.front().uuid;
        lengths.codeLength = 7;
        CHECK(!v8::metadata::updateExchangePlan(*editor, lengths, nullptr, &error));
        CHECK(error.find(u"платформа") != std::u16string::npos);
        v8::metadata::ExchangePlanUpdate update;
        update.uuid = plans.front().uuid;
        update.name = u"ПланОбмена2";
        update.synonym = u"Новый план";
        update.comment = u"После правки";
        update.includeConfigurationExtensions = true;
        update.content.emplace();
        v8::metadata::ExchangePlanResult saved;
        CHECK(v8::metadata::updateExchangePlan(*editor, update, &saved, &error));
        CHECK_EQ(saved.name, u"ПланОбмена2");
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlans(file.path(), &plans, &error));
    CHECK_EQ(plans.size(), 1u);
    if (!plans.empty()) {
        CHECK_EQ(plans.front().name, u"ПланОбмена2");
        CHECK_EQ(plans.front().synonym, u"Новый план");
        CHECK_EQ(plans.front().comment, u"После правки");
        CHECK_EQ(plans.front().codeLength, 9u);
        CHECK_EQ(plans.front().descriptionLength, 100u);
        CHECK(plans.front().distributedInfoBase);
        CHECK(plans.front().includeConfigurationExtensions);
        CHECK(plans.front().content.empty());
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeExchangePlan(*editor, plans.front().uuid, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlans(file.path(), &plans, &error));
    CHECK(plans.empty());
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(file.path(), &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        CHECK(reader->configuration().warnings.empty());
    }
}

/// Реквизиты плана обмена: описанная платформой коллекция `1a1b4fea…`
/// должна добавляться, меняться и удаляться в неприменённой конфигурации.
V8_TEST(metadata_exchange_plan_attributes_round_trip) {
    TempFile file("exchange-plan-attributes");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        v8::metadata::ExchangePlanResult created;
        CHECK(v8::metadata::addExchangePlan(*editor, plan, &created, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanAttributeDraft attribute;
        attribute.plan = u"ПланОбмена1";
        attribute.name = u"Свойство1";
        attribute.synonym = u"Свойство один";
        attribute.length = 30;
        v8::metadata::AttributeResult result;
        CHECK(v8::metadata::addExchangePlanAttribute(*editor, attribute, &result, &error));
        CHECK_EQ(result.name, u"Свойство1");
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::size_t liveRows = 0;
        if (staged != nullptr) {
            for (std::uint32_t record = 0; record < staged->recordCount(); ++record) {
                v8::storage::Record row;
                if (staged->readRecord(record, row, &error) && !row.deleted) {
                    ++liveRows;
                }
            }
        }
        CHECK_EQ(liveRows, 0u);
    }
    std::vector<v8::metadata::AttributeResult> attributes;
    CHECK(v8::metadata::listExchangePlanAttributes(file.path(), u"ПланОбмена1", &attributes,
                                                   &error));
    CHECK_EQ(attributes.size(), 1u);
    if (!attributes.empty()) {
        CHECK_EQ(attributes.front().name, u"Свойство1");
        CHECK_EQ(attributes.front().typeText, u"Строка(30)");
        CHECK_EQ(attributes.front().synonym, u"Свойство один");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanAttributeUpdate update;
        update.plan = u"ПланОбмена1";
        update.name = u"Свойство1";
        update.newName = u"Свойство2";
        update.synonym = u"Новое свойство";
        update.kind = v8::metadata::AttributeKind::Number;
        update.digits = 12;
        update.fraction = 3;
        v8::metadata::AttributeResult result;
        CHECK(v8::metadata::updateExchangePlanAttribute(*editor, update, &result, &error));
        CHECK_EQ(result.name, u"Свойство2");
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlanAttributes(file.path(), u"ПланОбмена1", &attributes,
                                                   &error));
    CHECK_EQ(attributes.size(), 1u);
    if (!attributes.empty()) {
        CHECK_EQ(attributes.front().name, u"Свойство2");
        CHECK_EQ(attributes.front().typeText, u"Число(12,3)");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeExchangePlanAttribute(*editor, u"ПланОбмена1", u"Свойство2",
                                                        &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlanAttributes(file.path(), u"ПланОбмена1", &attributes,
                                                   &error));
    CHECK(attributes.empty());
}

V8_TEST(metadata_exchange_plan_forms_round_trip) {
    TempFile file("exchange-plan-forms");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        v8::metadata::ExchangePlanResult created;
        CHECK(v8::metadata::addExchangePlan(*editor, plan, &created, &error));
        CHECK(editor->save(&error));
    }
    std::u16string formUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanFormDraft form;
        form.plan = u"ПланОбмена1";
        form.name = u"ФормаОбмена";
        form.synonym = u"Форма обмена";
        CHECK(v8::metadata::addExchangePlanForm(*editor, form, &formUuid, &error));
        CHECK(!formUuid.empty());
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::size_t liveRows = 0;
        if (staged != nullptr) {
            for (std::uint32_t record = 0; record < staged->recordCount(); ++record) {
                v8::storage::Record row;
                if (staged->readRecord(record, row, &error) && !row.deleted) {
                    ++liveRows;
                }
            }
        }
        CHECK_EQ(liveRows, 0u);
    }
    std::vector<v8::metadata::ExchangePlanFormInfo> forms;
    CHECK(v8::metadata::listExchangePlanForms(file.path(), u"ПланОбмена1", &forms, &error));
    CHECK_EQ(forms.size(), 1u);
    if (!forms.empty()) {
        CHECK_EQ(forms.front().uuid, formUuid);
        CHECK_EQ(forms.front().name, u"ФормаОбмена");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanFormUpdate update;
        update.plan = u"ПланОбмена1";
        update.name = u"ФормаОбмена";
        update.newName = u"ФормаОбмена2";
        update.synonym = u"Форма обмена 2";
        CHECK(v8::metadata::updateExchangePlanForm(*editor, update, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlanForms(file.path(), u"ПланОбмена1", &forms, &error));
    CHECK_EQ(forms.size(), 1u);
    if (!forms.empty()) {
        CHECK_EQ(forms.front().name, u"ФормаОбмена2");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeExchangePlanForm(*editor, u"ПланОбмена1", u"ФормаОбмена2",
                                                   &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlanForms(file.path(), u"ПланОбмена1", &forms, &error));
    CHECK(forms.empty());
}

V8_TEST(metadata_exchange_plan_form_section_visible) {
    TempFile file("exchange-plan-form-section");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        v8::metadata::ExchangePlanResult created;
        CHECK(v8::metadata::addExchangePlan(*editor, plan, &created, &error));
        v8::metadata::ExchangePlanFormDraft form;
        form.plan = u"ПланОбмена1";
        form.name = u"ФормаОбмена";
        std::u16string uuid;
        CHECK(v8::metadata::addExchangePlanForm(*editor, form, &uuid, &error));
        CHECK(editor->save(&error));
    }
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(file.path(), &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        const v8::metadata::cf::Section* forms = nullptr;
        for (const v8::metadata::cf::Category& category : reader->configuration().categories) {
            for (const v8::metadata::cf::Object& object : category.objects) {
                if (object.typeTitle == u"План обмена" && object.name == u"ПланОбмена1") {
                    CHECK(reader->loadSections(const_cast<v8::metadata::cf::Object&>(object)));
                    forms = object.section(v8::metadata::cf::SectionKind::Forms);
                }
            }
        }
        CHECK(forms != nullptr);
        if (forms != nullptr) {
            CHECK_EQ(forms->entries.size(), 1u);
            if (!forms->entries.empty()) {
                CHECK_EQ(forms->entries.front().name, u"ФормаОбмена");
            }
        }
    }
}

V8_TEST(metadata_exchange_plan_tabular_sections_round_trip) {
    TempFile file("exchange-plan-tabulars");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        v8::metadata::ExchangePlanResult created;
        CHECK(v8::metadata::addExchangePlan(*editor, plan, &created, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanTabularSectionDraft section;
        section.plan = u"ПланОбмена1";
        section.name = u"Таблица1";
        v8::metadata::ExchangePlanTabularSectionInfo result;
        CHECK(v8::metadata::addExchangePlanTabularSection(*editor, section, &result, &error));
        CHECK(!result.tableName.empty());
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::ExchangePlanTabularSectionInfo> sections;
    CHECK(v8::metadata::listExchangePlanTabularSections(file.path(),
                                                        u"ПланОбмена1", &sections, &error));
    CHECK_EQ(sections.size(), 1u);
    {
        const std::unique_ptr<v8::metadata::cf::Reader> reader =
            v8::metadata::cf::Reader::open(file.path(), &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            const v8::metadata::cf::Section* tabular = nullptr;
            for (const v8::metadata::cf::Category& category : reader->configuration().categories) {
                for (const v8::metadata::cf::Object& object : category.objects) {
                    if (object.typeTitle == u"План обмена" && object.name == u"ПланОбмена1") {
                        CHECK(reader->loadSections(
                            const_cast<v8::metadata::cf::Object&>(object)));
                        tabular = object.section(
                            v8::metadata::cf::SectionKind::TabularSections);
                    }
                }
            }
            CHECK(tabular != nullptr);
            if (tabular != nullptr) {
                CHECK_EQ(tabular->entries.size(), 1u);
            }
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogAttributeDraft attribute;
        attribute.name = u"Колонка1";
        attribute.kind = v8::metadata::AttributeKind::String;
        attribute.length = 20;
        v8::metadata::AttributeResult result;
        CHECK(v8::metadata::addExchangePlanTabularAttribute(
            *editor, u"ПланОбмена1", u"Таблица1", attribute, &result, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlanTabularSections(file.path(),
                                                        u"ПланОбмена1", &sections, &error));
    CHECK_EQ(sections.size(), 1u);
    if (!sections.empty()) {
        CHECK_EQ(sections.front().attributes.size(), 1u);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeExchangePlanTabularAttribute(
            *editor, u"ПланОбмена1", u"Таблица1", u"Колонка1", &error));
        CHECK(v8::metadata::removeExchangePlanTabularSection(
            *editor, u"ПланОбмена1", u"Таблица1", &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlanTabularSections(file.path(),
                                                        u"ПланОбмена1", &sections, &error));
    CHECK(sections.empty());
}

namespace {

/// Тексты `DBSCHEMA` и `DBNames` базы: схема лежит в `DBSCHEMA`, карта таблиц —
/// строкой `DBNames` таблицы `PARAMS`.
bool readSchemaAndDbNames(const std::filesystem::path& path, std::u16string* schemaText,
                          std::u16string* dbNamesText, std::u16string* error) {
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, error);
    if (database == nullptr) {
        return false;
    }
    const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
    const v8::storage::Table* params = database->findTable(u"PARAMS");
    if (schema == nullptr || params == nullptr) {
        return false;
    }
    std::vector<std::uint8_t> payload;
    if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, error)) {
        return false;
    }
    *schemaText = textOfPayload(payload);
    std::vector<FileRecord> rows;
    if (!readFiles(*params, rows, error)) {
        return false;
    }
    for (const FileRecord& row : rows) {
        if (row.name == u"DBNames") {
            *dbNamesText = v8::base::fromUtf8(textOf(row));
            return true;
        }
    }
    return false;
}

/// Номер поля реквизита по `DBNames`: `{<guid>,"Fld",<номер>}`.
std::u16string fieldNumberOf(const std::u16string& dbNamesText, const std::u16string& guid) {
    const std::u16string needle = u"{" + guid + u",\"Fld\",";
    const std::size_t pos = dbNamesText.find(needle);
    if (pos == std::u16string::npos) {
        return std::u16string();
    }
    std::size_t i = pos + needle.size();
    std::u16string digits;
    while (i < dbNamesText.size() && dbNamesText[i] >= u'0' && dbNamesText[i] <= u'9') {
        digits += dbNamesText[i];
        ++i;
    }
    return digits;
}

}  // namespace

V8_TEST(metadata_exchange_plan_creates_node_table) {
    TempFile file("exchange-plan-node-table");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    std::u16string planUuid;
    std::u16string nodeTableName;
    std::u16string catalogUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        v8::metadata::CatalogWriteResult catalogResult;
        CHECK(v8::metadata::applyEmptyCatalog(*editor, catalog, &catalogResult, &error));
        catalogUuid = catalogResult.uuid;
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        v8::metadata::ExchangePlanResult created;
        if (!v8::metadata::addExchangePlan(*editor, plan, &created, &error)) {
            CHECK(false);
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        CHECK(!created.tableName.empty());
        CHECK(created.tableNumber != 0);
        CHECK_EQ(created.tableName,
                 u"_Node" + v8::base::fromUtf8(std::to_string(created.tableNumber)));
        planUuid = created.uuid;
        nodeTableName = created.tableName;
        CHECK(editor->save(&error));
    }
    // Таблица узлов создана сразу: у неё стандартные поля, её описание в
    // `DBSCHEMA` и строка `Node` в `DBNames` (ревью v0.36.1, ADR-0122).
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database == nullptr) {
            return;
        }
        const v8::storage::Table* node = database->findTable(nodeTableName);
        CHECK(node != nullptr);
        if (node != nullptr) {
            CHECK(fieldOffset(*node, u"_IDRREF") != 0xFFFFFFFFu);
            CHECK(fieldOffset(*node, u"_VERSION") != 0xFFFFFFFFu);
            CHECK(fieldOffset(*node, u"_CODE") != 0xFFFFFFFFu);
            CHECK(fieldOffset(*node, u"_DESCRIPTION") != 0xFFFFFFFFu);
            CHECK(fieldOffset(*node, u"_PREDEFINEDID") != 0xFFFFFFFFu);
            CHECK(fieldOffset(*node, u"_LASTUPDATE") != 0xFFFFFFFFu);
        }
    }
    std::u16string schemaText;
    std::u16string dbNamesText;
    CHECK(readSchemaAndDbNames(file.path(), &schemaText, &dbNamesText, &error));
    const std::u16string nodeNumber = v8::base::fromUtf8(v8::base::toUtf8(nodeTableName).substr(5));
    CHECK(schemaText.find(u"{\"Node" + nodeNumber + u"\"") != std::u16string::npos);
    CHECK(dbNamesText.find(u"{" + planUuid + u",\"Node\"," + nodeNumber + u"}") !=
          std::u16string::npos);
    // Строка реквизита: поле добавляется тем же применением, что и у справочника.
    std::u16string attributeUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ExchangePlanAttributeDraft attribute;
        attribute.plan = u"ПланОбмена1";
        attribute.name = u"Свойство1";
        attribute.length = 30;
        v8::metadata::AttributeResult result;
        if (!v8::metadata::addExchangePlanAttribute(*editor, attribute, &result, &error)) {
            CHECK(false);
            std::cerr << "  " << v8::base::toUtf8(error) << '\n';
            return;
        }
        attributeUuid = result.uuid;
        CHECK(editor->save(&error));
    }
    CHECK(readSchemaAndDbNames(file.path(), &schemaText, &dbNamesText, &error));
    const std::u16string fieldNumber = fieldNumberOf(dbNamesText, attributeUuid);
    CHECK(!fieldNumber.empty());
    if (!fieldNumber.empty()) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* node = database->findTable(nodeTableName);
            CHECK(node != nullptr);
            if (node != nullptr) {
                CHECK(fieldOffset(*node, u"_FLD" + fieldNumber) != 0xFFFFFFFFu);
            }
        }
        CHECK(schemaText.find(u"\"Fld" + fieldNumber + u"\"") != std::u16string::npos);
    }
    // Ссылочный реквизит: поле `_FLD<n>RREF` и тип `Reference<NN>` в схеме.
    std::u16string referenceUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ExchangePlanAttributeDraft attribute;
        attribute.plan = u"ПланОбмена1";
        attribute.name = u"Ссылка1";
        attribute.kind = v8::metadata::AttributeKind::Reference;
        attribute.referenceName = u"Справочник1";
        v8::metadata::AttributeResult result;
        CHECK(v8::metadata::addExchangePlanAttribute(*editor, attribute, &result, &error));
        CHECK_EQ(result.typeText, u"СправочникСсылка.Справочник1");
        referenceUuid = result.uuid;
        CHECK(editor->save(&error));
    }
    CHECK(readSchemaAndDbNames(file.path(), &schemaText, &dbNamesText, &error));
    const std::u16string referenceField = fieldNumberOf(dbNamesText, referenceUuid);
    CHECK(!referenceField.empty());
    if (!referenceField.empty()) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* node = database->findTable(nodeTableName);
            CHECK(node != nullptr);
            if (node != nullptr) {
                CHECK(fieldOffset(*node, u"_FLD" + referenceField + u"RREF") != 0xFFFFFFFFu);
            }
        }
        CHECK(schemaText.find(u"{\"R\",0,0,\"Reference") != std::u16string::npos);
    }
    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(metadata_exchange_plan_form_rename_keeps_synonym) {
    TempFile file("exchange-plan-form-rename");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        CHECK(v8::metadata::addExchangePlan(*editor, plan, nullptr, &error));
        v8::metadata::ExchangePlanFormDraft first;
        first.plan = u"ПланОбмена1";
        first.name = u"ФормаОбмена";
        first.synonym = u"Форма обмена";
        CHECK(v8::metadata::addExchangePlanForm(*editor, first, nullptr, &error));
        v8::metadata::ExchangePlanFormDraft second;
        second.plan = u"ПланОбмена1";
        second.name = u"ФормаВторая";
        CHECK(v8::metadata::addExchangePlanForm(*editor, second, nullptr, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ExchangePlanFormUpdate update;
        update.plan = u"ПланОбмена1";
        update.name = u"ФормаОбмена";
        update.newName = u"ФормаВторая";
        update.updateSynonym = false;
        CHECK(!v8::metadata::updateExchangePlanForm(*editor, update, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
        editor->discard();
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ExchangePlanFormUpdate update;
        update.plan = u"ПланОбмена1";
        update.name = u"ФормаОбмена";
        update.newName = u"ФормаОбмена2";
        update.updateSynonym = false;
        CHECK(v8::metadata::updateExchangePlanForm(*editor, update, &error));
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::ExchangePlanFormInfo> forms;
    CHECK(v8::metadata::listExchangePlanForms(file.path(), u"ПланОбмена1", &forms, &error));
    CHECK_EQ(forms.size(), 2u);
    for (const v8::metadata::ExchangePlanFormInfo& form : forms) {
        if (form.name == u"ФормаОбмена2") {
            CHECK_EQ(form.synonym, u"Форма обмена");
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ExchangePlanFormUpdate update;
        update.plan = u"ПланОбмена1";
        update.name = u"ФормаОбмена2";
        update.newName = u"ФормаОбмена2";
        update.synonym = u"Новое имя";
        CHECK(v8::metadata::updateExchangePlanForm(*editor, update, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlanForms(file.path(), u"ПланОбмена1", &forms, &error));
    for (const v8::metadata::ExchangePlanFormInfo& form : forms) {
        if (form.name == u"ФормаОбмена2") {
            CHECK_EQ(form.synonym, u"Новое имя");
        }
    }
}

V8_TEST(metadata_exchange_plan_lengths_require_platform) {
    TempFile file("exchange-plan-lengths");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        v8::metadata::ExchangePlanResult created;
        CHECK(v8::metadata::addExchangePlan(*editor, plan, &created, &error));
        v8::metadata::ExchangePlanUpdate update;
        update.uuid = created.uuid;
        update.codeLength = 5;
        CHECK(!v8::metadata::updateExchangePlan(*editor, update, nullptr, &error));
        CHECK(error.find(u"платформа") != std::u16string::npos);
        // Синоним правится и без платформы: длины не меняются.
        v8::metadata::ExchangePlanUpdate rename;
        rename.uuid = created.uuid;
        rename.synonym = u"Новый синоним";
        CHECK(v8::metadata::updateExchangePlan(*editor, rename, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::ExchangePlanInfo> plans;
    CHECK(v8::metadata::listExchangePlans(file.path(), &plans, &error));
    CHECK_EQ(plans.size(), 1u);
    if (!plans.empty()) {
        CHECK_EQ(plans.front().synonym, u"Новый синоним");
        CHECK_EQ(plans.front().codeLength, 9u);
    }
}

V8_TEST(metadata_exchange_plan_reference_target_change_requires_platform) {
    TempFile file("exchange-plan-reference-change");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft first;
        first.name = u"Справочник1";
        CHECK(v8::metadata::applyEmptyCatalog(*editor, first, nullptr, &error));
        v8::metadata::CatalogDraft second;
        second.name = u"Второй";
        CHECK(v8::metadata::applyEmptyCatalog(*editor, second, nullptr, &error));
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        CHECK(v8::metadata::addExchangePlan(*editor, plan, nullptr, &error));
        v8::metadata::ExchangePlanAttributeDraft attribute;
        attribute.plan = u"ПланОбмена1";
        attribute.name = u"Ссылка1";
        attribute.kind = v8::metadata::AttributeKind::Reference;
        attribute.referenceName = u"Справочник1";
        v8::metadata::AttributeResult result;
        CHECK(v8::metadata::addExchangePlanAttribute(*editor, attribute, &result, &error));
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::AttributeResult> attributes;
    CHECK(v8::metadata::listExchangePlanAttributes(file.path(), u"ПланОбмена1", &attributes,
                                                   &error));
    CHECK_EQ(attributes.size(), 1u);
    if (!attributes.empty()) {
        CHECK_EQ(attributes.front().typeText, u"СправочникСсылка.Справочник1");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        // Переименование не меняет цель ссылки и проходит.
        v8::metadata::ExchangePlanAttributeUpdate rename;
        rename.plan = u"ПланОбмена1";
        rename.name = u"Ссылка1";
        rename.synonym = u"Ссылка один";
        v8::metadata::AttributeResult renamed;
        CHECK(v8::metadata::updateExchangePlanAttribute(*editor, rename, &renamed, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ExchangePlanAttributeUpdate change;
        change.plan = u"ПланОбмена1";
        change.name = u"Ссылка1";
        change.kind = v8::metadata::AttributeKind::Reference;
        change.referenceName = u"Второй";
        CHECK(!v8::metadata::updateExchangePlanAttribute(*editor, change, nullptr, &error));
        CHECK(error.find(u"платформа") != std::u16string::npos);
        editor->discard();
    }
}

V8_TEST(metadata_remove_exchange_plan_removes_forms) {
    TempFile file("exchange-plan-remove-forms");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    std::u16string planUuid;
    std::u16string formUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        v8::metadata::ExchangePlanResult created;
        CHECK(v8::metadata::addExchangePlan(*editor, plan, &created, &error));
        planUuid = created.uuid;
        v8::metadata::ExchangePlanFormDraft form;
        form.plan = u"ПланОбмена1";
        form.name = u"ФормаОбмена";
        CHECK(v8::metadata::addExchangePlanForm(*editor, form, &formUuid, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(v8::metadata::removeExchangePlan(*editor, planUuid, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database == nullptr) {
            return;
        }
        const v8::storage::Table* config = database->findTable(u"CONFIG");
        CHECK(config != nullptr);
        if (config != nullptr) {
            std::vector<FileRecord> rows;
            CHECK(readFiles(*config, rows, &error));
            for (const FileRecord& row : rows) {
                CHECK(row.name != formUuid);
                CHECK(row.name != formUuid + u".0");
                CHECK(row.name != planUuid);
                if (row.name == u"versions") {
                    const std::string versions = textOf(row);
                    CHECK(versions.find(v8::base::toUtf8(formUuid)) == std::string::npos);
                }
            }
        }
    }
}

V8_TEST(metadata_exchange_plan_commands_round_trip) {
    TempFile file("exchange-plan-commands");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanDraft plan;
        plan.name = u"ПланОбмена1";
        v8::metadata::ExchangePlanResult created;
        CHECK(v8::metadata::addExchangePlan(*editor, plan, &created, &error));
        v8::metadata::ExchangePlanCommandDraft command;
        command.plan = u"ПланОбмена1";
        command.name = u"Команда1";
        command.synonym = u"Команда один";
        std::u16string uuid;
        CHECK(v8::metadata::addExchangePlanCommand(*editor, command, &uuid, &error));
        CHECK(!uuid.empty());
        v8::metadata::ModuleUpdateResult moduleResult;
        CHECK(v8::metadata::updateExchangePlanCommandModule(
            *editor, u"ПланОбмена1", u"Команда1", u"Процедура Выполнить() Экспорт\r\nКонецПроцедуры\r\n",
            &moduleResult, &error));
        CHECK(moduleResult.created);
        CHECK_EQ(moduleResult.elementName, uuid + u".2");
        CHECK(editor->save(&error));
    }
    {
        std::u16string moduleText;
        bool modulePresent = false;
        CHECK(v8::metadata::readExchangePlanCommandModule(
            file.path(), u"ПланОбмена1", u"Команда1", &moduleText, &modulePresent, &error));
        CHECK(modulePresent);
        CHECK(moduleText.find(u"Процедура Выполнить()") != std::u16string::npos);
    }
    std::vector<v8::metadata::ExchangePlanCommandInfo> commands;
    CHECK(v8::metadata::listExchangePlanCommands(file.path(), u"ПланОбмена1", &commands, &error));
    CHECK_EQ(commands.size(), 1u);
    if (!commands.empty()) {
        CHECK_EQ(commands.front().name, u"Команда1");
        CHECK_EQ(commands.front().synonym, u"Команда один");
    }
    {
        const std::unique_ptr<v8::metadata::cf::Reader> reader =
            v8::metadata::cf::Reader::open(file.path(), &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            const v8::metadata::cf::Section* commandSection = nullptr;
            for (const v8::metadata::cf::Category& category : reader->configuration().categories) {
                for (const v8::metadata::cf::Object& object : category.objects) {
                    if (object.typeTitle == u"План обмена" && object.name == u"ПланОбмена1") {
                        CHECK(reader->loadSections(
                            const_cast<v8::metadata::cf::Object&>(object)));
                        commandSection = object.section(
                            v8::metadata::cf::SectionKind::Commands);
                    }
                }
            }
            CHECK(commandSection != nullptr);
            if (commandSection != nullptr) {
                CHECK_EQ(commandSection->entries.size(), 1u);
                if (!commandSection->entries.empty()) {
                    CHECK_EQ(commandSection->entries.front().name, u"Команда1");
                }
            }
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ExchangePlanCommandUpdate update;
        update.plan = u"ПланОбмена1";
        update.name = u"Команда1";
        update.newName = u"Команда2";
        update.synonym = u"Команда два";
        update.comment = u"Изменено";
        CHECK(v8::metadata::updateExchangePlanCommand(*editor, update, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlanCommands(file.path(), u"ПланОбмена1", &commands, &error));
    CHECK_EQ(commands.size(), 1u);
    if (!commands.empty()) {
        CHECK_EQ(commands.front().name, u"Команда2");
        CHECK_EQ(commands.front().comment, u"Изменено");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeExchangePlanCommand(*editor, u"ПланОбмена1", u"Команда2",
                                                      &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listExchangePlanCommands(file.path(), u"ПланОбмена1", &commands, &error));
    CHECK(commands.empty());
}

/// Корневой модуль тоже может быть первой правкой: в пустой базе чтение
/// отвечает «модуля нет» без ошибки, запись создаёт конфигурацию (ADR-0085).
V8_TEST(metadata_root_module_creates_first_configuration) {
    TempFile file("root-module-empty-base");
    std::u16string error;
    CHECK(file.write(v8test::buildUninitializedDatabase()));
    {
        v8::metadata::RootModuleReadResult emptyRead;
        CHECK(v8::metadata::readRootModule(file.path(),
                                           v8::metadata::cf::RootModuleKind::ManagedApplication,
                                           &emptyRead, &error));
        CHECK(!emptyRead.present);
        CHECK(emptyRead.elementName.empty());
        CHECK(emptyRead.text.empty());
    }
    const std::u16string body = u"Процедура ПриСтарте() Экспорт\nКонецПроцедуры\n";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::RootModuleWriteResult written;
        CHECK(v8::metadata::updateRootModule(*editor,
                                             v8::metadata::cf::RootModuleKind::ManagedApplication,
                                             body, &written, &error));
        CHECK(written.configurationCreated);
        CHECK(written.created);
        CHECK(!written.elementName.empty());
        CHECK(editor->save(&error));
    }
    v8::metadata::RootModuleReadResult read;
    CHECK(v8::metadata::readRootModule(file.path(),
                                       v8::metadata::cf::RootModuleKind::ManagedApplication,
                                       &read, &error));
    CHECK(read.present);
    CHECK_EQ(read.text, body);
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(file.path(), &error);
    CHECK(reader != nullptr);
    if (reader != nullptr) {
        CHECK(!reader->configuration().configGuid.empty());
        CHECK(reader->configuration().warnings.empty());
    }
}

V8_TEST(metadata_root_modules_round_trip) {
    TempFile file("root-modules");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    const std::pair<v8::metadata::cf::RootModuleKind, const char16_t*> cases[] = {
        {v8::metadata::cf::RootModuleKind::ManagedApplication, u"Процедура А()\nКонецПроцедуры"},
        {v8::metadata::cf::RootModuleKind::Session, u"Процедура Б()\nКонецПроцедуры"},
        {v8::metadata::cf::RootModuleKind::ExternalConnection, u"Процедура В()\nКонецПроцедуры"},
        {v8::metadata::cf::RootModuleKind::OrdinaryApplication, u"Процедура Г()\nКонецПроцедуры"},
    };
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        for (const auto& item : cases) {
            v8::metadata::RootModuleWriteResult result;
            CHECK(v8::metadata::updateRootModule(*editor, item.first, item.second, &result,
                                                 &error));
            CHECK(result.created);
            CHECK(!result.elementName.empty());
        }
        CHECK(editor->save(&error));
    }
    for (const auto& item : cases) {
        v8::metadata::RootModuleReadResult result;
        CHECK(v8::metadata::readRootModule(file.path(), item.first, &result, &error));
        CHECK(result.present);
        CHECK_EQ(result.text, std::u16string(item.second));
        const std::u16string suffix =
            result.elementName.substr(result.elementName.find_last_of(u'.') + 1);
        const int expected = v8::metadata::cf::rootModuleSuffix(item.first);
        CHECK_EQ(suffix, std::u16string(1, static_cast<char16_t>(u'0' + expected)));
    }
}

V8_TEST(metadata_session_parameters_round_trip) {
    TempFile file("session-parameters");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::SessionParameterDraft stringParam;
        stringParam.name = u"Строковый";
        stringParam.synonym = u"Строковый параметр";
        v8::metadata::SessionParameterResult created;
        CHECK(v8::metadata::addSessionParameter(*editor, stringParam, &created, &error));
        v8::metadata::SessionParameterDraft numberParam;
        numberParam.name = u"Числовой";
        numberParam.kind = v8::metadata::AttributeKind::Number;
        numberParam.digits = 12;
        numberParam.fraction = 3;
        CHECK(v8::metadata::addSessionParameter(*editor, numberParam, &created, &error));
        v8::metadata::SessionParameterDraft dateParam;
        dateParam.name = u"Датовый";
        dateParam.kind = v8::metadata::AttributeKind::Date;
        CHECK(v8::metadata::addSessionParameter(*editor, dateParam, &created, &error));
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::SessionParameterInfo> parameters;
    CHECK(v8::metadata::listSessionParameters(file.path(), &parameters, &error));
    CHECK_EQ(parameters.size(), 3u);
    const auto byName = [&](std::u16string_view name) {
        return std::find_if(parameters.begin(), parameters.end(), [&](const auto& item) {
            return item.name == name;
        });
    };
    const auto number = byName(u"Числовой");
    CHECK(number != parameters.end());
    CHECK(number->kind == v8::metadata::AttributeKind::Number);
    CHECK_EQ(number->digits, 12u);
    CHECK_EQ(number->fraction, 3u);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::SessionParameterUpdate update;
        update.uuid = number->uuid;
        update.newName = u"ЧисловойНовый";
        update.synonym = u"Новый синоним";
        update.comment = u"Правка";
        update.kind = v8::metadata::AttributeKind::Date;
        v8::metadata::SessionParameterResult result;
        CHECK(v8::metadata::updateSessionParameter(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    parameters.clear();
    CHECK(v8::metadata::listSessionParameters(file.path(), &parameters, &error));
    CHECK_EQ(parameters.size(), 3u);
    const auto renamed = byName(u"ЧисловойНовый");
    CHECK(renamed != parameters.end());
    CHECK(renamed->kind == v8::metadata::AttributeKind::Date);
    CHECK(renamed->synonym == u"Новый синоним");
    CHECK(renamed->comment == u"Правка");
}

/// Общий движок видов объектов: группа команд создаётся, читается,
/// переименовывается и удаляется без платформы; занятые и недопустимые имена
/// отклоняются (ADR-0103).
V8_TEST(metadata_command_group_round_trip) {
    TempFile file("command-group");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"CommandGroup") != nullptr);
    CHECK(v8::metadata::findObjectKind(u"группы команд") != nullptr);
    CHECK(v8::metadata::findObjectKind(u"НетТакогоВида") == nullptr);
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommandGroup";
        draft.name = u"Группа1";
        draft.synonym = u"Первая группа";
        draft.comment = u"Для проверки";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(!created.uuid.empty());
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::ObjectInfo> groups;
    CHECK(v8::metadata::listObjects(file.path(), u"CommandGroup", &groups, &error));
    CHECK_EQ(groups.size(), 1u);
    if (!groups.empty()) {
        CHECK_EQ(groups.front().name, u"Группа1");
        CHECK_EQ(groups.front().synonym, u"Первая группа");
        CHECK_EQ(groups.front().comment, u"Для проверки");
        CHECK_EQ(groups.front().kind, u"CommandGroup");
        CHECK_EQ(groups.front().uuid, uuid);
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{0,0," + uuid + u"}") != std::u16string::npos);
    CHECK(descriptor.find(u"\"Группа1\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,\"ru\",\"Первая группа\"}") != std::u16string::npos);
    {
        v8::metadata::ObjectInfo info;
        std::u16string raw;
        CHECK(v8::metadata::readObject(file.path(), u"Группа команд", u"Группа1", &info, &error,
                                       &raw));
        CHECK_EQ(info.uuid, uuid);
        CHECK(raw == descriptor);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft duplicate;
        duplicate.kind = u"CommandGroup";
        duplicate.name = u"группа1";
        v8::metadata::ObjectResult ignored;
        CHECK(!v8::metadata::addObject(*editor, duplicate, &ignored, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft bad;
        bad.kind = u"CommandGroup";
        bad.name = u"1Группа";
        v8::metadata::ObjectResult ignored;
        CHECK(!v8::metadata::addObject(*editor, bad, &ignored, &error));
        CHECK(!error.empty());
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommandGroup";
        update.name = u"Группа1";
        update.newName = u"Группа2";
        update.synonym = u"Вторая группа";
        update.comment = u"";
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    groups.clear();
    CHECK(v8::metadata::listObjects(file.path(), u"CommandGroup", &groups, &error));
    CHECK_EQ(groups.size(), 1u);
    if (!groups.empty()) {
        CHECK_EQ(groups.front().name, u"Группа2");
        CHECK_EQ(groups.front().synonym, u"Вторая группа");
        CHECK(groups.front().comment.empty());
        CHECK_EQ(groups.front().uuid, uuid);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"CommandGroup", u"Группа2", &error));
        CHECK(editor->save(&error));
    }
    groups.clear();
    CHECK(v8::metadata::listObjects(file.path(), u"CommandGroup", &groups, &error));
    CHECK(groups.empty());
    CHECK(!readConfigText(file.path(), uuid, &descriptor, &error));
    std::u16string versionsText;
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(uuid) == std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommandGroup";
        draft.name = u"КомандыФормы";
        draft.properties.emplace_back(u"category", u"FormCommandBar");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
        std::u16string named;
        CHECK(readConfigText(file.path(), created.uuid, &named, &error));
        CHECK(named.find(u"},8,3,") != std::u16string::npos);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommandGroup";
        draft.name = u"ПлохаяКатегория";
        draft.properties.emplace_back(u"category", u"НетТакой");
        v8::metadata::ObjectResult ignored;
        CHECK(!v8::metadata::addObject(*editor, draft, &ignored, &error));
        CHECK(error.find(u"Недопустимое значение") != std::u16string::npos);
    }
    // Свойства вида доступны диалогу конфигуратора: ключ, подпись, умолчание и
    // именованные значения с числами платформы (ADR-0103).
    const std::vector<v8::metadata::ObjectPropertyInfo> properties =
        v8::metadata::objectKindProperties(u"CommandGroup");
    CHECK_EQ(properties.size(), 2u);
    if (properties.size() == 2u) {
        CHECK_EQ(properties.front().key, u"CATEGORY");
        CHECK_EQ(properties.front().title, u"Категория");
        CHECK_EQ(properties.front().defaultValue, u"4");
        CHECK_EQ(properties.front().values.size(), 4u);
        if (!properties.front().values.empty()) {
            CHECK_EQ(properties.front().values.front().name, u"NavigationPanel");
            CHECK_EQ(properties.front().values.front().number, u"1");
        }
        CHECK_EQ(properties.back().key, u"REPRESENTATION");
        CHECK_EQ(properties.back().defaultValue, u"3");
    }
    CHECK(v8::metadata::objectKindProperties(u"НетТакогоВида").empty());
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"CommandGroup", u"КомандыФормы", &info,
                                       &error));
        CHECK_EQ(info.properties.size(), 2u);
        if (info.properties.size() == 2u) {
            CHECK_EQ(info.properties.front().first, u"CATEGORY");
            CHECK_EQ(info.properties.front().second, u"8");
            CHECK_EQ(info.properties.back().first, u"REPRESENTATION");
            CHECK_EQ(info.properties.back().second, u"3");
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommandGroup";
        update.name = u"КомандыФормы";
        update.properties.emplace_back(u"CATEGORY", u"NavigationPanel");
        update.properties.emplace_back(u"REPRESENTATION", u"Text");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::ObjectInfo info;
        std::u16string raw;
        CHECK(v8::metadata::readObject(file.path(), u"CommandGroup", u"КомандыФормы", &info,
                                       &error, &raw));
        CHECK(raw.find(u"},1,0,") != std::u16string::npos);
        CHECK_EQ(info.properties.size(), 2u);
        if (info.properties.size() == 2u) {
            CHECK_EQ(info.properties.front().second, u"1");
            CHECK_EQ(info.properties.back().second, u"0");
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommandGroup";
        update.name = u"КомандыФормы";
        update.properties.emplace_back(u"CATEGORY", u"НетТакой");
        v8::metadata::ObjectResult ignored;
        CHECK(!v8::metadata::updateObject(*editor, update, &ignored, &error));
        CHECK(error.find(u"Недопустимое значение") != std::u16string::npos);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommandGroup";
        update.name = u"КомандыФормы";
        update.properties.emplace_back(u"НЕТ_ТАКОГО", u"1");
        v8::metadata::ObjectResult ignored;
        CHECK(!v8::metadata::updateObject(*editor, update, &ignored, &error));
        CHECK(error.find(u"нет свойства") != std::u16string::npos);
    }
}

namespace {

/// UUID, которые встречаются в тексте описателя (без UUID объекта), в порядке
/// появления и без повторов.
std::vector<std::u16string> guidsInText(std::u16string_view text, std::u16string_view skip) {
    std::vector<std::u16string> found;
    for (std::size_t i = 0; i + 36 <= text.size();) {
        const std::optional<v8::base::Guid> parsed =
            v8::base::Guid::parse(text.substr(i, 36));
        if (!parsed.has_value()) {
            ++i;
            continue;
        }
        const std::u16string guid = parsed->toString();
        if (!v8::base::equalsIgnoreCase(guid, skip) &&
            std::find(found.begin(), found.end(), guid) == found.end()) {
            found.push_back(guid);
        }
        i += 36;
    }
    return found;
}

/// Идентификаторы, которые движок генерирует при создании хранилища настроек:
/// TypeId и ValueId.  UUID объекта, нулевые заполнители и GUID коллекций
/// шаблона из результата исключаются.
std::vector<std::u16string> settingsStorageGeneratedIds(std::u16string_view text,
                                                        std::u16string_view uuid) {
    std::vector<std::u16string> ids;
    for (const std::u16string& guid : guidsInText(text, uuid)) {
        if (guid == u"00000000-0000-0000-0000-000000000000" ||
            guid == u"3daea016-69b7-4ed4-9453-127911372fe6" ||
            guid == u"b8533c0c-2342-4db3-91a2-c2b08cbf6b23") {
            continue;
        }
        ids.push_back(guid);
    }
    return ids;
}

/// UUID из заголовка описателя `{<служебное число>,<UUID>,…}` по его номеру:
/// у справочника третье значение — TypeId `CatalogRef` (ADR-0106).
std::u16string descriptorHeaderUuid(std::u16string_view text, std::size_t index) {
    const std::size_t first = text.find(u'{');
    if (first == std::u16string_view::npos) {
        return {};
    }
    const std::size_t second = text.find(u'{', first + 1);
    if (second == std::u16string_view::npos) {
        return {};
    }
    std::size_t pos = second + 1;
    while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
        ++pos;
    }
    while (pos < text.size() && text[pos] != u',') {
        ++pos;
    }
    ++pos;
    std::size_t current = 0;
    while (pos < text.size()) {
        const char16_t ch = text[pos];
        if (ch == u' ' || ch == u'\t' || ch == u'\n' || ch == u'\r' || ch == u',') {
            ++pos;
            continue;
        }
        if (pos + 36 <= text.size()) {
            const std::u16string candidate(text.substr(pos, 36));
            if (v8::base::Guid::parse(candidate).has_value()) {
                if (current == index) {
                    return candidate;
                }
                ++current;
                pos += 36;
                continue;
            }
        }
        break;
    }
    return {};
}

} // namespace

/// Макеты объектов (ADR-0172, замер 8.3.27): описатель `<uuid>` формы
/// `{1,{2,<тип>,…}}`, UUID в коллекции `Templates` описателя документа и тело
/// `<uuid>.0` — табличный документ байтами MXL, двоичные данные — base64.
V8_TEST(metadata_object_template_round_trip) {
    TempFile file("object-template");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    std::u16string documentUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Document";
        draft.name = u"Заказ";
        v8::metadata::ObjectResult document;
        CHECK(v8::metadata::addObject(*editor, draft, &document, &error));
        documentUuid = document.uuid;
        CHECK(editor->save(&error));
    }
    CHECK(!documentUuid.empty());
    CHECK(v8::metadata::isTemplateOwnerKind(u"Document"));
    CHECK(v8::metadata::isTemplateOwnerKind(u"Документ"));
    CHECK(v8::metadata::isTemplateOwnerKind(u"DataProcessor"));
    CHECK(v8::metadata::isTemplateOwnerKind(u"Обработка"));
    // Макеты у справочника платформа тоже держит: замер на УТ 11.5.22
    // (`Справочник.Номенклатура`, три макета), раскладка та же, что у документа.
    CHECK(v8::metadata::isTemplateOwnerKind(u"Catalog"));
    CHECK(v8::metadata::isTemplateOwnerKind(u"Справочник"));
    // Планы обмена, счетов и видов характеристик держат коллекцию `Templates`
    // в своих описателях на том же месте (шаблоны планов в config_writer.cpp).
    CHECK(v8::metadata::isTemplateOwnerKind(u"ExchangePlan"));
    CHECK(v8::metadata::isTemplateOwnerKind(u"План обмена"));
    CHECK(v8::metadata::isTemplateOwnerKind(u"ChartOfAccounts"));
    CHECK(v8::metadata::isTemplateOwnerKind(u"План счетов"));
    CHECK(v8::metadata::isTemplateOwnerKind(u"ChartOfCharacteristicTypes"));
    CHECK(!v8::metadata::isTemplateOwnerKind(u"Enum"));

    v8::metadata::ObjectTemplateDraft draft;
    draft.owner.kind = u"Document";
    draft.owner.name = u"Заказ";
    draft.name = u"ПечатнаяФорма";
    draft.synonym = u"Печать";
    draft.comment = u"Для проверки";
    v8::metadata::ObjectResult created;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::addObjectTemplate(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
    }
    CHECK(!created.uuid.empty());

    // Описатель макета: тип `SpreadsheetDocument` — число 0 вторым элементом.
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), created.uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{1,\n{2,0,\n{3,\n{1,0," + created.uuid + u"}") !=
          std::u16string::npos);
    CHECK(descriptor.find(u"\"ПечатнаяФорма\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,\"ru\",\"Печать\"}") != std::u16string::npos);
    CHECK(descriptor.find(u"\"Для проверки\"") != std::u16string::npos);

    // UUID макета — в коллекции `Templates` описателя документа, и версия файла
    // записана в `versions`.
    std::u16string documentText;
    CHECK(readConfigText(file.path(), documentUuid, &documentText, &error));
    CHECK(documentText.find(u"{3daea016-69b7-4ed4-9453-127911372fe6,1," + created.uuid) !=
          std::u16string::npos);
    std::u16string versions;
    CHECK(readConfigText(file.path(), u"versions", &versions, &error));
    CHECK(versions.find(created.uuid) != std::u16string::npos);

    // Список макетов: имя, синоним, комментарий и тип платформы.
    std::vector<v8::metadata::ObjectTemplateInfo> templates;
    CHECK(v8::metadata::listObjectTemplates(file.path(), u"Документ", u"Заказ", &templates,
                                            &error));
    CHECK_EQ(templates.size(), 1u);
    if (templates.size() == 1u) {
        CHECK_EQ(templates.front().uuid, created.uuid);
        CHECK_EQ(templates.front().name, u"ПечатнаяФорма");
        CHECK_EQ(templates.front().synonym, u"Печать");
        CHECK_EQ(templates.front().comment, u"Для проверки");
        CHECK_EQ(templates.front().type, u"SpreadsheetDocument");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult duplicate;
        CHECK(!v8::metadata::addObjectTemplate(*editor, draft, &duplicate, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
    }
    // Вид без коллекции макетов отклоняется с объяснением.
    CHECK(!v8::metadata::listObjectTemplates(file.path(), u"Enum", u"Товары", &templates,
                                             &error));
    CHECK(error.find(u"Макеты пишутся") != std::u16string::npos);

    // Тело макета: пустой табличный документ платформы пишется и читается
    // байт в байт.
    std::vector<std::uint8_t> platformEmpty;
    {
        std::ifstream stream(std::filesystem::path(V8_TEST_FIXTURES) / "mxl" /
                                 "empty-platform.mxl",
                             std::ios::binary);
        CHECK(stream.good());
        platformEmpty.assign(std::istreambuf_iterator<char>(stream),
                             std::istreambuf_iterator<char>());
    }
    CHECK(!platformEmpty.empty());
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult written;
        CHECK(v8::metadata::writeObjectTemplatePayload(*editor, u"Document", u"Заказ",
                                                       u"ПечатнаяФорма", platformEmpty, &written,
                                                       &error));
        CHECK_EQ(written.uuid, created.uuid);
        CHECK(editor->save(&error));
    }
    std::vector<std::uint8_t> payload;
    CHECK(v8::metadata::readObjectTemplatePayload(file.path(), u"Document", u"Заказ",
                                                 u"ПечатнаяФорма", &payload, &error));
    CHECK(payload == platformEmpty);
    std::u16string versionName = created.uuid + u".0";
    CHECK(readConfigText(file.path(), u"versions", &versions, &error));
    CHECK(versions.find(versionName) != std::u16string::npos);

    // Второй макет — текстовый документ: тело пишется байтами как есть.
    v8::metadata::ObjectTemplateDraft text;
    text.owner.kind = u"Document";
    text.owner.name = u"Заказ";
    text.name = u"Текст";
    text.type = u"TextDocument";
    const std::vector<std::uint8_t> textBytes{0xD0, 0x9F, 0xD1, 0x80, 0xD0, 0xB8, 0xD0, 0xB2,
                                              0xD0, 0xB5, 0xD1, 0x82};
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult added;
        CHECK(v8::metadata::addObjectTemplate(*editor, text, &added, &error));
        CHECK(v8::metadata::writeObjectTemplatePayload(*editor, u"Document", u"Заказ", u"Текст",
                                                       textBytes, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::vector<std::uint8_t> textBack;
    CHECK(v8::metadata::readObjectTemplatePayload(file.path(), u"Document", u"Заказ", u"Текст",
                                                 &textBack, &error));
    CHECK(textBack == textBytes);
    CHECK(v8::metadata::listObjectTemplates(file.path(), u"Document", u"Заказ", &templates,
                                            &error));
    CHECK_EQ(templates.size(), 2u);
    if (templates.size() == 2u) {
        CHECK_EQ(templates[1].name, u"Текст");
        CHECK_EQ(templates[1].type, u"TextDocument");
    }

    // Третий — двоичные данные: тело хранится в обёртке `{1,{#base64:…}}`, а
    // чтение возвращает исходные байты.
    v8::metadata::ObjectTemplateDraft binary;
    binary.owner.kind = u"Document";
    binary.owner.name = u"Заказ";
    binary.name = u"Двоичные";
    binary.type = u"BinaryData";
    const std::vector<std::uint8_t> binaryBytes{0x00, 0x01, 0x02, 0xFF, 0x10};
    std::u16string binaryUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult added;
        CHECK(v8::metadata::addObjectTemplate(*editor, binary, &added, &error));
        binaryUuid = added.uuid;
        CHECK(v8::metadata::writeObjectTemplatePayload(*editor, u"Document", u"Заказ",
                                                       u"Двоичные", binaryBytes, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string binaryPayload;
    CHECK(readConfigText(file.path(), binaryUuid + u".0", &binaryPayload, &error));
    CHECK(binaryPayload.find(u"{1,") == 0);
    CHECK(binaryPayload.find(u"{#base64:") != std::u16string::npos);
    std::vector<std::uint8_t> binaryBack;
    CHECK(v8::metadata::readObjectTemplatePayload(file.path(), u"Document", u"Заказ",
                                                 u"Двоичные", &binaryBack, &error));
    CHECK(binaryBack == binaryBytes);

    // Макет справочника: та же запись, что у документа, — описатель в `CONFIG`,
    // UUID в коллекции `Templates` справочника и тело `<uuid>.0`.
    std::u16string catalogUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Товары";
        v8::metadata::CatalogWriteResult catalogResult;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, &catalogResult, &error));
        catalogUuid = catalogResult.uuid;
        CHECK(editor->save(&error));
    }
    CHECK(!catalogUuid.empty());
    v8::metadata::ObjectTemplateDraft cart;
    cart.owner.kind = u"Catalog";
    cart.owner.name = u"Товары";
    cart.name = u"Карточка";
    cart.synonym = u"Карточка товара";
    v8::metadata::ObjectResult cartCreated;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::addObjectTemplate(*editor, cart, &cartCreated, &error));
        CHECK(v8::metadata::writeObjectTemplatePayload(*editor, u"Catalog", u"Товары",
                                                       u"Карточка", platformEmpty, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string cartDescriptor;
    CHECK(readConfigText(file.path(), cartCreated.uuid, &cartDescriptor, &error));
    CHECK(cartDescriptor.find(u"{1,\n{2,0,\n{3,\n{1,0," + cartCreated.uuid + u"}") !=
          std::u16string::npos);
    std::u16string catalogText;
    CHECK(readConfigText(file.path(), catalogUuid, &catalogText, &error));
    CHECK(catalogText.find(u"{3daea016-69b7-4ed4-9453-127911372fe6,1," + cartCreated.uuid) !=
          std::u16string::npos);
    std::vector<v8::metadata::ObjectTemplateInfo> cartTemplates;
    CHECK(v8::metadata::listObjectTemplates(file.path(), u"Справочник", u"Товары", &cartTemplates,
                                            &error));
    CHECK_EQ(cartTemplates.size(), 1u);
    if (cartTemplates.size() == 1u) {
        CHECK_EQ(cartTemplates.front().name, u"Карточка");
        CHECK_EQ(cartTemplates.front().type, u"SpreadsheetDocument");
    }
    std::vector<std::uint8_t> cartBody;
    CHECK(v8::metadata::readObjectTemplatePayload(file.path(), u"Catalog", u"Товары", u"Карточка",
                                                 &cartBody, &error));
    CHECK(cartBody == platformEmpty);
}

/// Удаление макета объекта: UUID уходит из коллекции `Templates` описателя
/// владельца, файлы `<uuid>` и `<uuid>.0` и записи `versions` — тоже, а соседний
/// макет остаётся нетронутым и читается (продолжение ADR-0172).
V8_TEST(metadata_object_template_removal) {
    TempFile file("object-template-removal");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    std::u16string documentUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Document";
        draft.name = u"Заказ";
        v8::metadata::ObjectResult document;
        CHECK(v8::metadata::addObject(*editor, draft, &document, &error));
        documentUuid = document.uuid;
        CHECK(editor->save(&error));
    }
    const std::vector<std::uint8_t> payload{0x01, 0x02, 0x03};
    std::u16string firstUuid;
    std::u16string secondUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        for (const char16_t* name : {u"Первый", u"Второй"}) {
            v8::metadata::ObjectTemplateDraft draft;
            draft.owner.kind = u"Document";
            draft.owner.name = u"Заказ";
            draft.name = name;
            v8::metadata::ObjectResult created;
            CHECK(v8::metadata::addObjectTemplate(*editor, draft, &created, &error));
            if (std::u16string(name) == u"Первый") {
                firstUuid = created.uuid;
            } else {
                secondUuid = created.uuid;
            }
        }
        CHECK(v8::metadata::writeObjectTemplatePayload(*editor, u"Document", u"Заказ", u"Первый",
                                                       payload, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(!firstUuid.empty());
    CHECK(!secondUuid.empty());
    CHECK(firstUuid != secondUuid);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult removed;
        CHECK(v8::metadata::removeObjectTemplate(*editor, u"Документ", u"Заказ", u"Первый",
                                                 &removed, &error));
        CHECK_EQ(removed.uuid, firstUuid);
        CHECK(editor->save(&error));
    }
    // В коллекции остался только второй макет, и счётчик это отражает.
    std::u16string documentText;
    CHECK(readConfigText(file.path(), documentUuid, &documentText, &error));
    CHECK(documentText.find(u"{3daea016-69b7-4ed4-9453-127911372fe6,1," + secondUuid) !=
          std::u16string::npos);
    CHECK(documentText.find(firstUuid) == std::u16string::npos);
    // Файлы удалённого макета и его записи в `versions` удалены.
    std::u16string unused;
    CHECK(!readConfigText(file.path(), firstUuid, &unused, &error));
    CHECK(!readConfigText(file.path(), firstUuid + u".0", &unused, &error));
    std::u16string versions;
    CHECK(readConfigText(file.path(), u"versions", &versions, &error));
    CHECK(versions.find(firstUuid) == std::u16string::npos);
    CHECK(versions.find(secondUuid) != std::u16string::npos);
    // Соседний макет жив: список и тело.
    std::vector<v8::metadata::ObjectTemplateInfo> templates;
    CHECK(v8::metadata::listObjectTemplates(file.path(), u"Document", u"Заказ", &templates,
                                            &error));
    CHECK_EQ(templates.size(), 1u);
    if (templates.size() == 1u) {
        CHECK_EQ(templates.front().uuid, secondUuid);
        CHECK_EQ(templates.front().name, u"Второй");
    }
    std::vector<std::uint8_t> body;
    CHECK(!v8::metadata::readObjectTemplatePayload(file.path(), u"Document", u"Заказ", u"Первый",
                                                   &body, &error));
    // Повторное удаление — ошибка с человеческой причиной.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(!v8::metadata::removeObjectTemplate(*editor, u"Document", u"Заказ", u"Первый",
                                                  nullptr, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
    }
}

/// Хранилище настроек: вид без настраиваемых свойств, но с внутренними
/// идентификаторами порождённого типа (TypeId/ValueId), которые движок
/// генерирует сам (ADR-0104, второй раунд замера).
V8_TEST(metadata_settings_storage_round_trip) {
    TempFile file("settings-storage");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    const v8::metadata::ObjectKindInfo* kind = v8::metadata::findObjectKind(u"SettingsStorage");
    CHECK(kind != nullptr);
    CHECK(v8::metadata::findObjectKind(u"хранилища настроек") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"46b4cd97-fd13-4eaa-aba2-3bddd7699218") !=
          nullptr);
    if (kind != nullptr) {
        CHECK_EQ(kind->collectionUuid, u"46b4cd97-fd13-4eaa-aba2-3bddd7699218");
        CHECK(kind->storage == v8::metadata::ObjectKindStorage::Applied);
        CHECK(!kind->createsTables);
    }
    // У вида нет настраиваемых свойств: диалог показывает только общие поля.
    CHECK(v8::metadata::objectKindProperties(u"SettingsStorage").empty());
    std::u16string firstUuid;
    // Диалог передаёт все поля, в том числе пустые: пустой файл публикации
    // заполняется автоматически по имени объекта.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"WebService";
        draft.name = u"Сервис3";
        draft.properties.emplace_back(u"NAMESPACE", u"http://example.org/ws/three");
        draft.properties.emplace_back(u"FILE", u"");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
    }
    std::u16string secondUuid;
    std::u16string firstText;
    std::u16string secondText;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"SettingsStorage";
        draft.name = u"Хранилище1";
        draft.synonym = u"Первое хранилище";
        draft.comment = u"Для проверки";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(!created.uuid.empty());
        firstUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    CHECK(readConfigText(file.path(), firstUuid, &firstText, &error));
    // Заполнители подставлены: в описателе не осталось ни одного `@…@`.
    CHECK(firstText.find(u'@') == std::u16string::npos);
    CHECK(firstText.find(u"{1,0," + firstUuid + u"},\"Хранилище1\"") != std::u16string::npos);
    CHECK(firstText.find(u"{b8533c0c-2342-4db3-91a2-c2b08cbf6b23,0}") != std::u16string::npos);
    // Два внутренних идентификатора сгенерированы; UUID объекта среди них нет.
    const std::vector<std::u16string> firstGuids =
        settingsStorageGeneratedIds(firstText, firstUuid);
    CHECK_EQ(firstGuids.size(), 2u);
    for (const std::u16string& guid : firstGuids) {
        CHECK(v8::base::Guid::parse(guid).has_value());
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Хранилища настроек";
        draft.name = u"Хранилище2";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        secondUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    CHECK(readConfigText(file.path(), secondUuid, &secondText, &error));
    // Идентификаторы порождённого типа у каждого объекта свои.
    const std::vector<std::u16string> secondGuids =
        settingsStorageGeneratedIds(secondText, secondUuid);
    CHECK_EQ(secondGuids.size(), 2u);
    for (const std::u16string& guid : secondGuids) {
        CHECK(std::find(firstGuids.begin(), firstGuids.end(), guid) == firstGuids.end());
    }
    std::vector<v8::metadata::ObjectInfo> storages;
    CHECK(v8::metadata::listObjects(file.path(), u"SettingsStorage", &storages, &error));
    CHECK_EQ(storages.size(), 2u);
    if (storages.size() == 2u) {
        CHECK_EQ(storages.front().name, u"Хранилище1");
        CHECK_EQ(storages.front().synonym, u"Первое хранилище");
        CHECK_EQ(storages.front().comment, u"Для проверки");
        CHECK_EQ(storages.front().uuid, firstUuid);
        CHECK(storages.front().properties.empty());
        CHECK_EQ(storages.back().name, u"Хранилище2");
    }
    {
        v8::metadata::ObjectInfo info;
        std::u16string raw;
        CHECK(v8::metadata::readObject(file.path(), u"Хранилище настроек", u"Хранилище2", &info,
                                       &error, &raw));
        CHECK_EQ(info.uuid, secondUuid);
        CHECK(raw == secondText);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"SettingsStorage";
        update.name = u"Хранилище2";
        update.newName = u"ХранилищеОтчетов";
        update.synonym = u"Новое имя";
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::ObjectInfo info;
        std::u16string raw;
        CHECK(v8::metadata::readObject(file.path(), u"SettingsStorage", u"ХранилищеОтчетов", &info,
                                       &error, &raw));
        CHECK_EQ(info.synonym, u"Новое имя");
        // Внутренние идентификаторы при переименовании не меняются.
        const std::vector<std::u16string> added = settingsStorageGeneratedIds(raw, secondUuid);
        CHECK_EQ(added.size(), 2u);
        if (added.size() == 2u) {
            CHECK_EQ(added.front(), secondGuids.front());
            CHECK_EQ(added.back(), secondGuids.back());
        }
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"SettingsStorage", u"ХранилищеОтчетов", &error));
        CHECK(editor->save(&error));
    }
    storages.clear();
    CHECK(v8::metadata::listObjects(file.path(), u"SettingsStorage", &storages, &error));
    CHECK_EQ(storages.size(), 1u);
    std::u16string versionsText;
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(secondUuid) == std::u16string::npos);
}

/// Параметр функциональной опции: единственное свойство — обязательный список
/// использования, записанный ссылками на объекты метаданных (ADR-0105).
/// Платформа не грузит параметр без состава, поэтому движок отказывает, а путь
/// ссылки превращается в UUID объекта и при чтении возвращается путём.
V8_TEST(metadata_functional_options_parameter_references) {
    TempFile file("functional-options-parameter");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Параметры функциональных опций") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"30d554db-541e-4f62-8970-a1c6dcfeb2bc") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPropertyInfo> properties =
        v8::metadata::objectKindProperties(u"FunctionalOptionsParameter");
    CHECK_EQ(properties.size(), 1u);
    if (properties.size() == 1u) {
        CHECK_EQ(properties.front().key, u"USE");
        CHECK_EQ(properties.front().title, u"Использование");
        CHECK(properties.front().kind == v8::metadata::ObjectPropertyKind::ReferenceList);
        CHECK(properties.front().required);
        CHECK(properties.front().referenceKinds.empty());
        CHECK(properties.front().values.empty());
    }
    // Две группы команд: на них ссылается параметр.
    std::u16string firstGroupUuid;
    std::u16string secondGroupUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommandGroup";
        draft.name = u"ГруппаКоманд";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        firstGroupUuid = created.uuid;
        draft.name = u"ГруппаДругая";
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        secondGroupUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    // Без состава параметр не пишется: платформа такой объект не примет.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"FunctionalOptionsParameter";
        draft.name = u"ПустойСостав";
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"не заполнено") != std::u16string::npos);
        CHECK(error.find(u"Использование") != std::u16string::npos);
    }
    // Ошибки в пути ссылки: неизвестный вид, ненайденный объект, вложенный путь.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult created;
        v8::metadata::ObjectDraft draft;
        draft.kind = u"FunctionalOptionsParameter";
        draft.name = u"НеизвестныйВид";
        draft.properties.emplace_back(u"USE", u"Нетакой.ГруппаКоманд");
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"Неизвестный вид") != std::u16string::npos);
        draft.name = u"Ненайденный";
        draft.properties.clear();
        draft.properties.emplace_back(u"USE", u"CommandGroup.НетТакой");
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
        draft.name = u"Вложенный";
        draft.properties.clear();
        draft.properties.emplace_back(u"USE", u"Catalog.Организации.Attribute.ВалютныйУчет");
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"вложенные объекты") != std::u16string::npos);
    }
    std::u16string parameterUuid;
    std::u16string raw;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"FunctionalOptionsParameter";
        draft.name = u"ОрганизацияПараметр";
        draft.synonym = u"Организация параметра";
        draft.properties.emplace_back(u"use", u"CommandGroup.ГруппаКоманд");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
        parameterUuid = created.uuid;
    }
    CHECK(readConfigText(file.path(), parameterUuid, &raw, &error));
    // Вид списка и его элемент — та же раскладка, что у платформы (замер).
    CHECK(raw.find(u"{1,\n{0,\n{3,\n{1,0," + parameterUuid + u"},\"ОрганизацияПараметр\"") == 0u);
    CHECK(raw.find(u"{\"#\",157fa490-4ce9-11d4-9415-008048da11f9,\n{1," + firstGroupUuid + u"}") !=
          std::u16string::npos);
    CHECK(raw.find(u"{0,1,") != std::u16string::npos);
    CHECK(raw.find(u'@') == std::u16string::npos);
    // Чтение возвращает путь объекта, а не UUID.
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"FunctionalOptionsParameter",
                                       u"ОрганизацияПараметр", &info, &error));
        CHECK_EQ(info.properties.size(), 1u);
        if (info.properties.size() == 1u) {
            CHECK_EQ(info.properties.front().first, u"USE");
            CHECK_EQ(info.properties.front().second, u"CommandGroup.ГруппаКоманд");
        }
    }
    // Состав расширяется до двух ссылок и читается в том же порядке.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"FunctionalOptionsParameter";
        update.name = u"ОрганизацияПараметр";
        update.properties.emplace_back(u"USE", u"CommandGroup.ГруппаДругая; CommandGroup.ГруппаКоманд");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    CHECK(readConfigText(file.path(), parameterUuid, &raw, &error));
    CHECK(raw.find(u"{0,2,") != std::u16string::npos);
    CHECK(raw.find(u"{1," + firstGroupUuid + u"}") != std::u16string::npos);
    CHECK(raw.find(u"{1," + secondGroupUuid + u"}") != std::u16string::npos);
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"FunctionalOptionsParameter",
                                       u"ОрганизацияПараметр", &info, &error));
        if (info.properties.size() == 1u) {
            CHECK_EQ(info.properties.front().second,
                     u"CommandGroup.ГруппаДругая; CommandGroup.ГруппаКоманд");
        }
    }
    // Обязательное свойство нельзя очистить и правкой.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"FunctionalOptionsParameter";
        update.name = u"ОрганизацияПараметр";
        update.properties.emplace_back(u"USE", u"");
        v8::metadata::ObjectResult saved;
        CHECK(!v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(error.find(u"обязательно") != std::u16string::npos);
    }
    std::vector<v8::metadata::ObjectInfo> parameters;
    CHECK(v8::metadata::listObjects(file.path(), u"FunctionalOptionsParameter", &parameters,
                                    &error));
    CHECK_EQ(parameters.size(), 1u);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"FunctionalOptionsParameter",
                                         u"ОрганизацияПараметр", &error));
        CHECK(editor->save(&error));
    }
    parameters.clear();
    CHECK(v8::metadata::listObjects(file.path(), u"FunctionalOptionsParameter", &parameters,
                                    &error));
    CHECK(parameters.empty());
    std::u16string versionsText;
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(parameterUuid) == std::u16string::npos);
}

/// Функциональная опция: хранение — обязательная ссылка на константу, состав —
/// необязательный список ссылок, привилегированный режим — именованное значение
/// (ADR-0105).  Создать опцию можно только там, где уже есть константа: в пустой
/// конфигурации движок отказывает, пока константы нет.
V8_TEST(metadata_functional_option_reference_properties) {
    TempFile file("functional-option-properties");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    const std::vector<v8::metadata::ObjectPropertyInfo> properties =
        v8::metadata::objectKindProperties(u"FunctionalOption");
    CHECK_EQ(properties.size(), 3u);
    if (properties.size() == 3u) {
        CHECK_EQ(properties[0].key, u"LOCATION");
        CHECK_EQ(properties[0].title, u"Хранение");
        CHECK(properties[0].kind == v8::metadata::ObjectPropertyKind::Reference);
        CHECK(properties[0].required);
        CHECK_EQ(properties[0].referenceKinds.size(), 1u);
        if (properties[0].referenceKinds.size() == 1u) {
            CHECK_EQ(properties[0].referenceKinds.front(), u"Constant");
        }
        CHECK_EQ(properties[1].key, u"CONTENT");
        CHECK(properties[1].kind == v8::metadata::ObjectPropertyKind::ReferenceList);
        CHECK(!properties[1].required);
        CHECK_EQ(properties[2].key, u"PRIVILEGED");
        CHECK(properties[2].kind == v8::metadata::ObjectPropertyKind::Named);
        CHECK_EQ(properties[2].values.size(), 2u);
        if (properties[2].values.size() == 2u) {
            CHECK_EQ(properties[2].values[0].number, u"0");
            CHECK_EQ(properties[2].values[1].number, u"1");
        }
    }
    // Хранение обязательно: без него платформа опцию не грузит.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"FunctionalOption";
        draft.name = u"БезХранения";
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"не заполнено") != std::u16string::npos);
        CHECK(error.find(u"Хранение") != std::u16string::npos);
    }
    // В пустой конфигурации констант нет: движок говорит об этом честно.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"FunctionalOption";
        draft.name = u"ОпцияБезКонстанты";
        draft.properties.emplace_back(u"LOCATION", u"Constant.УчетПоСкладам");
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
    }
    // Хранением может быть только константа: справочник платформа не примет.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft group;
        group.kind = u"CommandGroup";
        group.name = u"ГруппаОпций";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, group, &created, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"FunctionalOption";
        draft.name = u"ОпцияСоСправочником";
        draft.properties.emplace_back(u"LOCATION", u"CommandGroup.ГруппаОпций");
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"принимает только виды") != std::u16string::npos);
        CHECK(error.find(u"Constant") != std::u16string::npos);
    }
}

V8_TEST(metadata_reference_kind_vocabulary) {
    const std::vector<v8::metadata::ObjectReferenceKindInfo> kinds =
        v8::metadata::objectReferenceKinds();
    CHECK(!kinds.empty());
    CHECK_EQ(v8::metadata::objectReferenceKindTitle(u"Catalog"), u"Справочник");
    CHECK_EQ(v8::metadata::objectReferenceKindTitle(u"Справочник"), u"Справочник");
    CHECK_EQ(v8::metadata::objectReferenceKindTitle(u"РегистрСведений"), u"Регистр сведений");
    CHECK_EQ(v8::metadata::objectReferenceKindTitle(u"Constant"), u"Константа");
    CHECK_EQ(v8::metadata::objectReferenceKindTitle(u"Нетакой"), std::u16string());
    bool hasCatalog = false;
    for (const v8::metadata::ObjectReferenceKindInfo& kind : kinds) {
        if (kind.id == u"Catalog") {
            hasCatalog = true;
            CHECK_EQ(kind.collectionUuid, u"cf4abea6-37b2-11d4-940f-008048da11f9");
            CHECK_EQ(kind.title, u"Справочник");
        }
    }
    CHECK(hasCatalog);
}

/// Определяемый тип: набор ссылочных типов записывается TypeId целей
/// (`{"Pattern",{"#",…}}`); путь объекта переводится в TypeId по заголовку
/// описателя цели и возвращается путём при чтении (ADR-0106).
V8_TEST(metadata_defined_type_round_trip) {
    TempFile file("defined-type");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"СправочникТипов";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::applyEmptyCatalog(*editor, catalog, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Определяемые типы") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"c045099e-13b9-4fb6-9d50-fca00202971e") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPropertyInfo> properties =
        v8::metadata::objectKindProperties(u"DefinedType");
    CHECK_EQ(properties.size(), 1u);
    if (properties.size() == 1u) {
        CHECK_EQ(properties.front().key, u"TYPE");
        CHECK_EQ(properties.front().title, u"Тип");
        CHECK(properties.front().kind == v8::metadata::ObjectPropertyKind::TypeList);
        CHECK(properties.front().required);
        CHECK_EQ(properties.front().referenceKinds.size(), 6u);
    }
    std::u16string catalogText;
    CHECK(readConfigText(file.path(), kCatalogUuid, &catalogText, &error));
    // У справочника TypeId `CatalogRef` — третье значение заголовка.
    const std::u16string catalogRefTypeId = descriptorHeaderUuid(catalogText, 2);
    CHECK(!catalogRefTypeId.empty());
    std::u16string firstUuid;
    std::u16string firstRaw;
    std::u16string firstTypeId;
    std::u16string firstValueId;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"DefinedType";
        draft.name = u"ТипСсылки";
        draft.synonym = u"Тип ссылки";
        draft.properties.emplace_back(u"TYPE", u"Catalog.СправочникТипов");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        firstUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    CHECK(readConfigText(file.path(), firstUuid, &firstRaw, &error));
    CHECK(firstRaw.find(u"{1,\n{0,") == 0u);
    CHECK(firstRaw.find(u'@') == std::u16string::npos);
    CHECK(firstRaw.find(u"{\"Pattern\",\n{\"#\"," + catalogRefTypeId + u"}\n}") !=
          std::u16string::npos);
    // Два внутренних идентификатора порождённого типа сгенерированы.
    firstTypeId = descriptorHeaderUuid(firstRaw, 0);
    firstValueId = descriptorHeaderUuid(firstRaw, 1);
    CHECK(!firstTypeId.empty());
    CHECK(!firstValueId.empty());
    CHECK(firstTypeId != firstValueId);
    CHECK(firstTypeId != firstUuid);
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"Определяемый тип", u"ТипСсылки", &info,
                                       &error));
        CHECK_EQ(info.kind, u"DefinedType");
        CHECK_EQ(info.properties.size(), 1u);
        if (info.properties.size() == 1u) {
            CHECK_EQ(info.properties.front().first, u"TYPE");
            CHECK_EQ(info.properties.front().second, u"Catalog.СправочникТипов");
        }
    }
    // Второй определяемый тип: справочник и первый определяемый тип.
    std::u16string secondRaw;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"DefinedType";
        draft.name = u"ТипНабор";
        draft.properties.emplace_back(u"TYPE",
                                      u"Catalog.СправочникТипов; DefinedType.ТипСсылки");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"DefinedType", u"ТипНабор", &info, &error,
                                       &secondRaw));
        CHECK_EQ(info.properties.size(), 1u);
        if (info.properties.size() == 1u) {
            CHECK_EQ(info.properties.front().second,
                     u"Catalog.СправочникТипов; DefinedType.ТипСсылки");
        }
    }
    CHECK(secondRaw.find(u"{\"#\"," + catalogRefTypeId) != std::u16string::npos);
    CHECK(secondRaw.find(u"{\"#\"," + firstTypeId) != std::u16string::npos);
    // Набор типов сокращается и переименовывается правкой.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"DefinedType";
        update.name = u"ТипНабор";
        update.newName = u"НовыйНабор";
        update.properties.emplace_back(u"TYPE", u"DefinedType.ТипСсылки");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::ObjectInfo info;
        std::u16string raw;
        CHECK(v8::metadata::readObject(file.path(), u"DefinedType", u"НовыйНабор", &info, &error,
                                       &raw));
        CHECK_EQ(info.properties.size(), 1u);
        if (info.properties.size() == 1u) {
            CHECK_EQ(info.properties.front().second, u"DefinedType.ТипСсылки");
        }
        std::size_t references = 0;
        for (std::size_t pos = 0; (pos = raw.find(u"{\"#\",", pos)) != std::u16string::npos;
             pos += 5) {
            ++references;
        }
        CHECK_EQ(references, 1u);
    }
    // Без типа объект не пишется: платформа такой определяемый тип не примет.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"DefinedType";
        draft.name = u"БезТипа";
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"не заполнено") != std::u16string::npos);
        CHECK(error.find(u"Тип") != std::u16string::npos);
        CHECK(error.find(u"тип объекта") != std::u16string::npos);
    }
    // Нессылочный вид в наборе типов отклоняется, как и неизвестный объект.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"DefinedType";
        draft.name = u"ПлохойТип";
        draft.properties.emplace_back(u"TYPE", u"CommandGroup.Группа");
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"принимает только виды") != std::u16string::npos);
        draft.name = u"НетЦели";
        draft.properties.clear();
        draft.properties.emplace_back(u"TYPE", u"Catalog.НетТакого");
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
    }
    // Обязательный набор типов нельзя очистить и правкой.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"DefinedType";
        update.name = u"НовыйНабор";
        update.properties.emplace_back(u"TYPE", u"");
        v8::metadata::ObjectResult saved;
        CHECK(!v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(error.find(u"обязательно") != std::u16string::npos);
    }
    std::vector<v8::metadata::ObjectInfo> types;
    CHECK(v8::metadata::listObjects(file.path(), u"DefinedType", &types, &error));
    CHECK_EQ(types.size(), 2u);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"DefinedType", u"НовыйНабор", &error));
        CHECK(editor->save(&error));
    }
    types.clear();
    CHECK(v8::metadata::listObjects(file.path(), u"DefinedType", &types, &error));
    CHECK_EQ(types.size(), 1u);
}

/// Значение свойства объекта по ключу: список свойств идёт в порядке описателя,
/// а не в порядке реестра вида.
std::u16string propertyOf(const v8::metadata::ObjectInfo& info, std::u16string_view key) {
    for (const auto& [name, value] : info.properties) {
        if (name == key) {
            return value;
        }
    }
    return {};
}

/// Общая команда: обязательная ссылка на группу команд, отображение и флаги/// числами платформы, чтение путём, переименование и удаление (ADR-0107).
V8_TEST(metadata_common_command_round_trip) {
    TempFile file("common-command");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Общие команды") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"2f1a5187-fb0e-4b05-9489-dc5dd6412348") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPropertyInfo> properties =
        v8::metadata::objectKindProperties(u"CommonCommand");
    CHECK_EQ(properties.size(), 5u);
    if (properties.size() == 5u) {
        CHECK_EQ(properties.front().key, u"GROUP");
        CHECK_EQ(properties.front().title, u"Группа команд");
        CHECK(properties.front().kind == v8::metadata::ObjectPropertyKind::Reference);
        CHECK(properties.front().required);
        CHECK_EQ(properties.front().referenceKinds.size(), 1u);
        if (properties.front().referenceKinds.size() == 1u) {
            CHECK_EQ(properties.front().referenceKinds.front(), u"CommandGroup");
        }
        CHECK_EQ(properties.at(1).key, u"REPRESENTATION");
        CHECK_EQ(properties.at(1).defaultValue, u"3");
        CHECK_EQ(properties.at(2).key, u"PARAMETER_USE");
        CHECK_EQ(properties.at(2).defaultValue, u"0");
        CHECK_EQ(properties.at(3).key, u"MODIFIES_DATA");
        CHECK_EQ(properties.at(4).key, u"INCLUDE_HELP");
    }
    // Две группы команд: одна для создания, вторая — для правки ссылки.
    std::u16string groupUuid;
    std::u16string otherGroupUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommandGroup";
        draft.name = u"ГруппыКоманд";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        groupUuid = created.uuid;
        draft.name = u"ДругаяГруппа";
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        otherGroupUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    // Без группы команда не пишется: платформа такой описатель не примет.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommonCommand";
        draft.name = u"БезГруппы";
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"Группа команд") != std::u16string::npos);
        CHECK(error.find(u"CommandGroup") != std::u16string::npos);
    }
    // Ссылка не на группу команд отклоняется до записи.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommonCommand";
        draft.name = u"ЧужаяГруппа";
        draft.properties.emplace_back(u"GROUP", u"Catalog.Товары");
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"принимает только виды") != std::u16string::npos);
    }
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommonCommand";
        draft.name = u"Команда1";
        draft.synonym = u"Команда синоним";
        draft.comment = u"Для проверки";
        draft.properties.emplace_back(u"group", u"CommandGroup.ГруппыКоманд");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(!created.uuid.empty());
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    // Идентификатор класса команд — тот же, что пишет платформа.
    CHECK(descriptor.find(u"{2," + uuid + u",078a6af8-d22c-4248-9c33-7e90075a3d2c}") !=
          std::u16string::npos);
    CHECK(descriptor.find(u"{1," + groupUuid + u"}") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"Команда1\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,\"ru\",\"Команда синоним\"}") != std::u16string::npos);
    CHECK(descriptor.find(u"\"Для проверки\"") != std::u16string::npos);
    // Подсказка, быстрая клавиша и тип параметра — значения по умолчанию.
    CHECK(descriptor.find(u"{0},1,\n{0,0,0},0,") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\"}") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    {
        v8::metadata::ObjectInfo info;
        std::u16string raw;
        CHECK(v8::metadata::readObject(file.path(), u"Общая команда", u"Команда1", &info, &error,
                                       &raw));
        CHECK_EQ(info.uuid, uuid);
        CHECK_EQ(info.kind, u"CommonCommand");
        CHECK_EQ(info.synonym, u"Команда синоним");
        CHECK_EQ(info.comment, u"Для проверки");
        CHECK(raw == descriptor);
        CHECK_EQ(info.properties.size(), 5u);
        if (info.properties.size() == 5u) {
            CHECK_EQ(propertyOf(info, u"GROUP"), u"CommandGroup.ГруппыКоманд");
            CHECK_EQ(propertyOf(info, u"REPRESENTATION"), u"3");
            CHECK_EQ(propertyOf(info, u"PARAMETER_USE"), u"0");
            CHECK_EQ(propertyOf(info, u"MODIFIES_DATA"), u"0");
            CHECK_EQ(propertyOf(info, u"INCLUDE_HELP"), u"0");
        }
    }
    // Правка: имя, отображение, флаги и ссылка на другую группу.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommonCommand";
        update.name = u"Команда1";
        update.newName = u"Команда2";
        update.synonym = u"Вторая команда";
        update.comment = u"";
        update.properties.emplace_back(u"REPRESENTATION", u"PictureAndText");
        update.properties.emplace_back(u"PARAMETER_USE", u"Multiple");
        update.properties.emplace_back(u"MODIFIES_DATA", u"true");
        update.properties.emplace_back(u"INCLUDE_HELP", u"true");
        update.properties.emplace_back(u"GROUP", u"CommandGroup.ДругаяГруппа");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::ObjectInfo info;
        std::u16string raw;
        CHECK(v8::metadata::readObject(file.path(), u"CommonCommand", u"Команда2", &info, &error,
                                       &raw));
        CHECK_EQ(info.synonym, u"Вторая команда");
        CHECK(info.comment.empty());
        CHECK_EQ(info.properties.size(), 5u);
        if (info.properties.size() == 5u) {
            CHECK_EQ(propertyOf(info, u"GROUP"), u"CommandGroup.ДругаяГруппа");
            CHECK_EQ(propertyOf(info, u"REPRESENTATION"), u"2");
            CHECK_EQ(propertyOf(info, u"PARAMETER_USE"), u"1");
            CHECK_EQ(propertyOf(info, u"MODIFIES_DATA"), u"1");
            CHECK_EQ(propertyOf(info, u"INCLUDE_HELP"), u"1");
        }
        CHECK(raw.find(u"{1," + otherGroupUuid + u"}") != std::u16string::npos);
        CHECK(raw.find(u",2,\n") != std::u16string::npos);
        CHECK(raw.find(u"00000000-0000-0000-0000-000000000000,0},1,1,0}") != std::u16string::npos);
    }
    std::vector<v8::metadata::ObjectInfo> commands;
    CHECK(v8::metadata::listObjects(file.path(), u"commoncommand", &commands, &error));
    CHECK_EQ(commands.size(), 1u);
    if (!commands.empty()) {
        CHECK_EQ(commands.front().name, u"Команда2");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"CommonCommand", u"Команда2", &error));
        CHECK(editor->save(&error));
    }
    commands.clear();
    CHECK(v8::metadata::listObjects(file.path(), u"CommonCommand", &commands, &error));
    CHECK(commands.empty());
    CHECK(!readConfigText(file.path(), uuid, &descriptor, &error));
    std::u16string versionsText;
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(uuid) == std::u16string::npos);
}

/// Общая форма: шестой вид пишет не только описатель, но и payload `<uuid>.0` —
/// тело пустой управляемой формы (ADR-0108).
V8_TEST(metadata_common_form_round_trip) {
    TempFile file("common-form");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Общие формы") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"07ee8426-87f1-11d5-b99c-0050bae0a95d") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPayloadInfo> payloads =
        v8::metadata::objectKindPayloads(u"CommonForm");
    CHECK_EQ(payloads.size(), 1u);
    if (payloads.size() == 1u) {
        CHECK_EQ(payloads.front().suffix, u"0");
        CHECK_EQ(payloads.front().title, u"Форма");
        CHECK(payloads.front().kind == v8::metadata::ObjectPayloadKind::Form);
    }
    // У вида без payload-файлов список пуст.
    CHECK(v8::metadata::objectKindPayloads(u"CommandGroup").empty());
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommonForm";
        draft.name = u"Форма1";
        draft.synonym = u"Форма синоним";
        draft.comment = u"Для проверки";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(!created.uuid.empty());
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"Форма1\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,\"ru\",\"Форма синоним\"}") != std::u16string::npos);
    CHECK(descriptor.find(u"\"Для проверки\"") != std::u16string::npos);
    CHECK(descriptor.find(u"1708fdaa-cbce-4289-b373-07a5a74bee91,1") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    // Тело формы создаётся вместе с описателем и читается обратно текстом.
    std::u16string payloadText;
    CHECK(readConfigText(file.path(), uuid + u".0", &payloadText, &error));
    CHECK(payloadText.find(u"ФормаКоманднаяПанель") != std::u16string::npos);
    CHECK(payloadText.find(u"{50,0,0,0,0,1,0,0,") != std::u16string::npos);
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"CommonForm", u"Форма1", &info, &error));
        CHECK_EQ(info.uuid, uuid);
        CHECK_EQ(info.kind, u"CommonForm");
        CHECK_EQ(info.synonym, u"Форма синоним");
        CHECK(info.properties.empty());
    }
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"CommonForm", u"Форма1", u"0", &text,
                                              &error));
        CHECK(text == payloadText);
        // Точка в суффиксе принимается.
        std::u16string dotted;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"CommonForm", u"Форма1", u".0", &dotted,
                                              &error));
        CHECK(dotted == payloadText);
    }
    // Payload-файл получает свою строку в versions.
    std::u16string versionsText;
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(uuid + u".0") != std::u16string::npos);
    // Правка тела формы: текст заменяется целиком.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::writeObjectPayload(*editor, u"CommonForm", u"Форма1", u"0",
                                               u"{4,{50,0,0,0,0,1,0,0," +
                                                   std::u16string(u"00000000-0000-0000-0000-000000000000") +
                                                   u",1}}{0}}",
                                               &saved, &error));
        CHECK_EQ(saved.uuid, uuid);
        CHECK(editor->save(&error));
    }
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"CommonForm", u"Форма1", u"0", &text,
                                              &error));
        CHECK(text.find(u"{4,{50,0,0,0,0,1,0,0,") == 0u);
        CHECK(text.find(u"ФормаКоманднаяПанель") == std::u16string::npos);
    }
    // Неизвестный суффикс — ошибка с подсказкой.
    {
        std::u16string text;
        CHECK(!v8::metadata::readObjectPayload(file.path(), u"CommonForm", u"Форма1", u"9", &text,
                                               &error));
        CHECK(error.find(u"нет payload-файла") != std::u16string::npos);
        CHECK(error.find(u"0 (Форма)") != std::u16string::npos);
    }
    // Переименование и удаление: уходят описатель, payload и строки versions.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommonForm";
        update.name = u"Форма1";
        update.newName = u"Форма2";
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"CommonForm", u"Форма2", &info, &error));
        CHECK_EQ(info.name, u"Форма2");
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"CommonForm", u"Форма2", &error));
        CHECK(editor->save(&error));
    }
    CHECK(!readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(!readConfigText(file.path(), uuid + u".0", &payloadText, &error));
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(uuid) == std::u16string::npos);
}

/// Модуль общей команды: payload `<uuid>.2` — контейнер 1.5 с `info` и текстом
/// BSL; запись, чтение и сохранение флагов при повторной записи (ADR-0108).
V8_TEST(metadata_common_command_module_payload) {
    TempFile file("common-command-module");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    const std::vector<v8::metadata::ObjectPayloadInfo> payloads =
        v8::metadata::objectKindPayloads(u"CommonCommand");
    CHECK_EQ(payloads.size(), 1u);
    if (payloads.size() == 1u) {
        CHECK_EQ(payloads.front().suffix, u"2");
        CHECK_EQ(payloads.front().title, u"Модуль команды");
        CHECK(payloads.front().kind == v8::metadata::ObjectPayloadKind::Module);
    }
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft group;
        group.kind = u"CommandGroup";
        group.name = u"Группа";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, group, &created, &error));
        group.kind = u"CommonCommand";
        group.name = u"Команда";
        group.properties.emplace_back(u"GROUP", u"CommandGroup.Группа");
        CHECK(v8::metadata::addObject(*editor, group, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    // До записи модуля payload читается пустым.
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"CommonCommand", u"Команда", u"2", &text,
                                              &error));
        CHECK(text.empty());
    }
    const std::u16string source =
        u"&НаКлиенте\nПроцедура ОбработкаКоманды(ПараметрКоманды)\n"
        u"\tСообщить(\"Проверка \" + ПараметрКоманды);\nКонецПроцедуры";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::writeObjectPayload(*editor, u"CommonCommand", u"Команда", u"2", source,
                                               &saved, &error));
        CHECK_EQ(saved.uuid, uuid);
        CHECK(editor->save(&error));
    }
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"CommonCommand", u"Команда", u"2", &text,
                                              &error));
        CHECK_EQ(text, source);
    }
    // Строка payload-файла в versions появилась.
    std::u16string versionsText;
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(uuid + u".2") != std::u16string::npos);
    // Повторная запись сохраняет текст и не плодит строки versions.
    const std::u16string updated = source + u"\n\nПроцедура Вторая()\nКонецПроцедуры";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::writeObjectPayload(*editor, u"CommonCommand", u"Команда", u"2", updated,
                                               &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"CommonCommand", u"Команда", u"2", &text,
                                              &error));
        CHECK_EQ(text, updated);
    }
    std::u16string versionsAfter;
    CHECK(readConfigText(file.path(), u"versions", &versionsAfter, &error));
    CHECK(versionsAfter.find(uuid + u".2") != std::u16string::npos);
    // Чужой суффикс у вида без такого payload отклоняется.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(!v8::metadata::writeObjectPayload(*editor, u"CommandGroup", u"Группа", u"2", u"x",
                                                &saved, &error));
        CHECK(error.find(u"нет payload-файла") != std::u16string::npos);
    }
    // Удаление команды убирает и модуль.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"CommonCommand", u"Команда", &error));
        CHECK(editor->save(&error));
    }
    std::u16string ignored;
    CHECK(!readConfigText(file.path(), uuid + u".2", &ignored, &error));
    std::u16string finalVersions;
    CHECK(readConfigText(file.path(), u"versions", &finalVersions, &error));
    CHECK(finalVersions.find(uuid) == std::u16string::npos);
}
/// Тело payload текстом: UTF-8 с BOM, как его пишет платформа.
std::vector<std::uint8_t> payloadBytes(std::string_view ascii) {
    std::vector<std::uint8_t> bytes{0xEF, 0xBB, 0xBF};
    bytes.insert(bytes.end(), ascii.begin(), ascii.end());
    return bytes;
}

/// Общая картинка: описатель с флагами доступности и тело `<uuid>.0` в
/// base64-обёртке платформы; замена файла сохраняет прозрачность прежнего
/// payload (ADR-0109).
V8_TEST(metadata_common_picture_round_trip) {
    TempFile file("common-picture");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Общие картинки") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"7dcd43d9-aca5-4926-b549-1842e6a4e8cf") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPayloadInfo> payloads =
        v8::metadata::objectKindPayloads(u"CommonPicture");
    CHECK_EQ(payloads.size(), 1u);
    if (payloads.size() == 1u) {
        CHECK_EQ(payloads.front().suffix, u"0");
        CHECK_EQ(payloads.front().title, u"Картинка");
        CHECK(payloads.front().kind == v8::metadata::ObjectPayloadKind::Picture);
    }
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommonPicture";
        draft.name = u"Картинка1";
        draft.synonym = u"Картинка синоним";
        draft.comment = u"Для проверки";
        draft.properties.emplace_back(u"CHOICE", u"true");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"Картинка1\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,\"ru\",\"Картинка синоним\"}") != std::u16string::npos);
    CHECK(descriptor.find(u"\"Для проверки\"") != std::u16string::npos);
    CHECK(descriptor.find(u"},1,0},0}") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    // До записи файла картинка пуста; текстовое чтение отклоняется с подсказкой.
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"CommonPicture", u"Картинка1",
                                                   u"0", &bytes, &error));
        CHECK(bytes.empty());
        std::u16string text;
        CHECK(!v8::metadata::readObjectPayload(file.path(), u"CommonPicture", u"Картинка1", u"0",
                                               &text, &error));
        CHECK(error.find(u"байтами") != std::u16string::npos);
    }
    std::vector<std::uint8_t> image;
    for (int index = 0; index < 300; ++index) {
        image.push_back(static_cast<std::uint8_t>((index * 37 + 11) & 0xFF));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::writeObjectPayloadBytes(*editor, u"CommonPicture", u"Картинка1", u"0",
                                                    image, &saved, &error));
        CHECK_EQ(saved.uuid, uuid);
        CHECK(editor->save(&error));
    }
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"CommonPicture", u"Картинка1",
                                                   u"0", &bytes, &error));
        CHECK(bytes == image);
    }
    // Тело — base64-обёртка платформы: заголовок без прозрачности и строки base64
    // по 64 символа через `\r\r\n` (замер ADR-0109).
    std::u16string payloadText;
    CHECK(readConfigText(file.path(), uuid + u".0", &payloadText, &error));
    CHECK(payloadText.rfind(u"{1,\r\n{0,0,-1,-1},\r\n{\r\n{#base64:", 0) == 0);
    {
        const std::size_t bodyStart = payloadText.find(u"{#base64:");
        CHECK(bodyStart != std::u16string::npos);
        const std::size_t chunkEnd = payloadText.find(u"\r\r\n", bodyStart);
        CHECK(chunkEnd != std::u16string::npos);
        CHECK_EQ(chunkEnd - (bodyStart + 9), 64u);
        CHECK(payloadText.size() >= 7u);
        CHECK(payloadText.compare(payloadText.size() - 7u, 7u, u"}\r\n}\r\n}") == 0);
    }
    // Строка payload-файла появилась в versions.
    std::u16string versionsText;
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(uuid + u".0") != std::u16string::npos);
    // Прозрачность — свойство картинки: платформенный payload с флагом 1 при
    // замене файла её сохраняет, а не сбрасывает.
    CHECK(setConfigPayload(file.path(), uuid + u".0",
                           payloadBytes("{1,\r\n{1,0,16,8},\r\n{\r\n{#base64:AQID}\r\n}\r\n}"),
                           &error));
    std::vector<std::uint8_t> replaced = image;
    replaced.push_back(0x7F);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::writeObjectPayloadBytes(*editor, u"CommonPicture", u"Картинка1", u"0",
                                                    replaced, &saved, &error));
        CHECK(editor->save(&error));
    }
    CHECK(readConfigText(file.path(), uuid + u".0", &payloadText, &error));
    CHECK(payloadText.rfind(u"{1,\r\n{1,0,-1,-1},", 0) == 0);
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"CommonPicture", u"Картинка1",
                                                   u"0", &bytes, &error));
        CHECK(bytes == replaced);
    }
    // Переименование и удаление убирают описатель, тело и строки versions.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommonPicture";
        update.name = u"Картинка1";
        update.newName = u"Картинка2";
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"CommonPicture", u"Картинка2",
                                                   u"0", &bytes, &error));
        CHECK(bytes == replaced);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"CommonPicture", u"Картинка2", &error));
        CHECK(editor->save(&error));
    }
    std::u16string ignored;
    CHECK(!readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(!readConfigText(file.path(), uuid + u".0", &payloadText, &error));
    std::u16string finalVersions;
    CHECK(readConfigText(file.path(), u"versions", &finalVersions, &error));
    CHECK(finalVersions.find(uuid) == std::u16string::npos);
}

/// Общий макет: тип макета в описателе выбирает раскладку тела — двоичные
/// данные лежат в base64-обёртке, остальные типы байтами (ADR-0109).
V8_TEST(metadata_common_template_round_trip) {
    TempFile file("common-template");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Общие макеты") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"0c89c792-16c3-11d5-b96b-0050bae0a95d") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPayloadInfo> payloads =
        v8::metadata::objectKindPayloads(u"CommonTemplate");
    CHECK_EQ(payloads.size(), 1u);
    if (payloads.size() == 1u) {
        CHECK_EQ(payloads.front().suffix, u"0");
        CHECK_EQ(payloads.front().title, u"Макет");
        CHECK(payloads.front().kind == v8::metadata::ObjectPayloadKind::Binary);
    }
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"CommonTemplate";
        draft.name = u"Макет1";
        draft.synonym = u"Макет синоним";
        draft.comment = u"Для проверки";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        // По умолчанию — табличный документ: число платформы 0.
        v8::metadata::ObjectUpdate rename;
        rename.kind = u"CommonTemplate";
        rename.name = u"Макет1";
        rename.newName = u"Макет2";
        CHECK(v8::metadata::updateObject(*editor, rename, &created, &error));
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"Макет2\"") != std::u16string::npos);
    CHECK(descriptor.find(u"},0},0}") != std::u16string::npos);
    // Текстовое чтение байтов макета отклоняется с подсказкой.
    {
        std::u16string text;
        CHECK(!v8::metadata::readObjectPayload(file.path(), u"CommonTemplate", u"Макет2", u"0",
                                               &text, &error));
        CHECK(error.find(u"байтами") != std::u16string::npos);
    }
    // Текстовый документ: тело — байты файла как есть.
    const std::vector<std::uint8_t> textBytes = {'T', 'e', 'x', 't', ' ', 'f', 'i', 'l', 'e'};
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommonTemplate";
        update.name = u"Макет2";
        update.properties.emplace_back(u"TYPE", u"TextDocument");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(v8::metadata::writeObjectPayloadBytes(*editor, u"CommonTemplate", u"Макет2", u"0",
                                                    textBytes, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"CommonTemplate", u"Макет2",
                                                   u"0", &bytes, &error));
        CHECK(bytes == textBytes);
    }
    std::u16string payloadText;
    CHECK(readConfigText(file.path(), uuid + u".0", &payloadText, &error));
    CHECK(payloadText.rfind(u"{1,", 0) != 0);  // сырые байты, не base64-обёртка
    // Двоичные данные: та же запись байтов, но payload в base64-обёртке.
    const std::vector<std::uint8_t> binaryBytes = {0x50, 0x4B, 0x03, 0x04, 0x14, 0x00, 0xFF};
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommonTemplate";
        update.name = u"Макет2";
        update.properties.emplace_back(u"TYPE", u"BinaryData");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(v8::metadata::writeObjectPayloadBytes(*editor, u"CommonTemplate", u"Макет2", u"0",
                                                    binaryBytes, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"CommonTemplate", u"Макет2",
                                                   u"0", &bytes, &error));
        CHECK(bytes == binaryBytes);
    }
    CHECK(readConfigText(file.path(), uuid + u".0", &payloadText, &error));
    CHECK(payloadText.rfind(u"{1,\r\n{#base64:", 0) == 0);
    // Табличный документ: MXL лежит байтами и читается обратно без потерь.
    const std::vector<std::uint8_t> mxlBytes = {'M', 'O', 'X', 'C', 'E', 'L', 0x00, 0x08};
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"CommonTemplate";
        update.name = u"Макет2";
        update.properties.emplace_back(u"TYPE", u"SpreadsheetDocument");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(v8::metadata::writeObjectPayloadBytes(*editor, u"CommonTemplate", u"Макет2", u"0",
                                                    mxlBytes, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"CommonTemplate", u"Макет2",
                                                   u"0", &bytes, &error));
        CHECK(bytes == mxlBytes);
    }
    std::u16string versionsText;
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(uuid + u".0") != std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"CommonTemplate", u"Макет2", &error));
        CHECK(editor->save(&error));
    }
    CHECK(!readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(!readConfigText(file.path(), uuid + u".0", &payloadText, &error));
    std::u16string finalVersions;
    CHECK(readConfigText(file.path(), u"versions", &finalVersions, &error));
    CHECK(finalVersions.find(uuid) == std::u16string::npos);
}

/// XDTO-пакет: описатель без свойств-ссылок и модель пакета отдельным payload
/// `<uuid>.0` байтами как есть (ADR-0110).
V8_TEST(metadata_xdto_package_round_trip) {
    TempFile file("xdto-package");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"XDTO-пакеты") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"cc9df798-7c94-4616-97d2-7aa0b7bc515e") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPayloadInfo> payloads =
        v8::metadata::objectKindPayloads(u"XDTOPackage");
    CHECK_EQ(payloads.size(), 1u);
    if (payloads.size() == 1u) {
        CHECK_EQ(payloads.front().suffix, u"0");
        CHECK_EQ(payloads.front().title, u"Модель пакета");
        CHECK(payloads.front().kind == v8::metadata::ObjectPayloadKind::Raw);
    }
    // Пространство имён необязательно: пакет без него платформа принимает.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"XDTOPackage";
        draft.name = u"Пакет1";
        draft.synonym = u"Пакет синоним";
        draft.comment = u"Для проверки";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"XDTOPackage") != nullptr);
    std::u16string uuid;
    {
        std::vector<v8::metadata::ObjectInfo> objects;
        CHECK(v8::metadata::listObjects(file.path(), u"XDTOPackage", &objects, &error));
        CHECK_EQ(objects.size(), 1u);
        if (objects.size() == 1u) {
            uuid = objects.front().uuid;
            CHECK_EQ(objects.front().name, u"Пакет1");
            CHECK_EQ(objects.front().synonym, u"Пакет синоним");
        }
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"Пакет1\"") != std::u16string::npos);
    CHECK(descriptor.find(u"},\"\"},0}") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    // Диалог передаёт пустое пространство имён: пакет без него допустим.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"XDTOPackage";
        draft.name = u"Пакет3";
        draft.properties.emplace_back(u"NAMESPACE", u"");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
    }
    // Свойство пространства имён читается и переписывается без платформы.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"XDTOPackage";
        update.name = u"Пакет1";
        update.properties.emplace_back(u"NAMESPACE", u"http://example.org/xdto/one");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u",\"http://example.org/xdto/one\"},0}") != std::u16string::npos);
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"XDTOPackage", u"Пакет1", &info, &error));
        CHECK_EQ(info.properties.size(), 1u);
        if (info.properties.size() == 1u) {
            CHECK_EQ(info.properties.front().first, u"NAMESPACE");
            CHECK_EQ(info.properties.front().second, u"http://example.org/xdto/one");
        }
    }
    // Модель пакета: текстовое чтение отклоняется, байты возвращаются как есть.
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"XDTOPackage", u"Пакет1", u"0",
                                                   &bytes, &error));
        CHECK(bytes.empty());
        std::u16string text;
        CHECK(!v8::metadata::readObjectPayload(file.path(), u"XDTOPackage", u"Пакет1", u"0",
                                               &text, &error));
        CHECK(error.find(u"байтами") != std::u16string::npos);
    }
    const std::vector<std::uint8_t> model = {'<', 'p', 'a', 'c', 'k', 'a', 'g', 'e', '/', '>'};
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::writeObjectPayloadBytes(*editor, u"XDTOPackage", u"Пакет1", u"0",
                                                    model, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"XDTOPackage", u"Пакет1", u"0",
                                                   &bytes, &error));
        CHECK(bytes == model);
    }
    // Переименование переносит описатель, модель остаётся рядом с новым UUID.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"XDTOPackage";
        update.name = u"Пакет1";
        update.newName = u"Пакет2";
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::vector<std::uint8_t> bytes;
        CHECK(v8::metadata::readObjectPayloadBytes(file.path(), u"XDTOPackage", u"Пакет2", u"0",
                                                   &bytes, &error));
        CHECK(bytes == model);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"XDTOPackage", u"Пакет2", &error));
        CHECK(editor->save(&error));
    }
    CHECK(!readConfigText(file.path(), uuid, &descriptor, &error));
    std::u16string payloadText;
    CHECK(!readConfigText(file.path(), uuid + u".0", &payloadText, &error));
    std::u16string finalVersions;
    CHECK(readConfigText(file.path(), u"versions", &finalVersions, &error));
    CHECK(finalVersions.find(uuid) == std::u16string::npos);
}

/// Web-сервис: пространство имён обязательно, файл публикации по умолчанию
/// `<имя>.1cws`, состав операций пока пуст, модуль — payload `<uuid>.0`
/// контейнером 1.5 (ADR-0110).
V8_TEST(metadata_web_service_round_trip) {
    TempFile file("web-service");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Web-сервисы") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"8657032e-7740-4e1d-a3ba-5dd6e8afb78f") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPayloadInfo> payloads =
        v8::metadata::objectKindPayloads(u"WebService");
    CHECK_EQ(payloads.size(), 1u);
    if (payloads.size() == 1u) {
        CHECK_EQ(payloads.front().suffix, u"0");
        CHECK_EQ(payloads.front().title, u"Модуль");
        CHECK(payloads.front().kind == v8::metadata::ObjectPayloadKind::Module);
    }
    // Без пространства имён платформа сервис не грузит — движок не пишет.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"WebService";
        draft.name = u"Сервис0";
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"Пространство имён") != std::u16string::npos);
    }
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"WebService";
        draft.name = u"Сервис1";
        draft.synonym = u"Сервис синоним";
        draft.comment = u"Для проверки";
        draft.properties.emplace_back(u"NAMESPACE", u"http://example.org/ws/one");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{4,\"http://example.org/ws/one\",") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"Сервис1\"") != std::u16string::npos);
    CHECK(descriptor.find(u"\"Сервис1.1cws\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{0},0,20},1,") != std::u16string::npos);
    CHECK(descriptor.find(u"36186084-c23a-43bd-876c-a3a8ba1a9622,0}") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"WebService", u"Сервис1", &info, &error));
        CHECK_EQ(info.properties.size(), 3u);
        if (info.properties.size() == 3u) {
            CHECK_EQ(info.properties[0].first, u"NAMESPACE");
            CHECK_EQ(info.properties[0].second, u"http://example.org/ws/one");
            CHECK_EQ(info.properties[1].first, u"FILE");
            CHECK_EQ(info.properties[1].second, u"Сервис1.1cws");
            CHECK_EQ(info.properties[2].first, u"REUSE");
            CHECK_EQ(info.properties[2].second, u"0");
        }
    }
    // Второй сервис получает своё имя файла публикации — имена уникальны.
    // Диалог передаёт все поля, в том числе пустые: пустой файл публикации
    // заполняется автоматически по имени объекта.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"WebService";
        draft.name = u"Сервис3";
        draft.properties.emplace_back(u"NAMESPACE", u"http://example.org/ws/three");
        draft.properties.emplace_back(u"FILE", u"");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
    }
    std::u16string secondUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"WebService";
        draft.name = u"Сервис2";
        draft.properties.emplace_back(u"NAMESPACE", u"http://example.org/ws/two");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        secondUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string secondDescriptor;
    CHECK(readConfigText(file.path(), secondUuid, &secondDescriptor, &error));
    CHECK(secondDescriptor.find(u"\"Сервис2.1cws\"") != std::u16string::npos);
    // Использование сеансов: имя значения пишется числом платформы.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"WebService";
        update.name = u"Сервис1";
        update.properties.emplace_back(u"REUSE", u"AutoUse");
        update.properties.emplace_back(u"FILE", u"svc-one.1cws");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"\"svc-one.1cws\"") != std::u16string::npos);
    // Очистка файла публикации возвращает имя по имени объекта.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"WebService";
        update.name = u"Сервис1";
        update.properties.emplace_back(u"FILE", u"");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"\"Сервис1.1cws\"") != std::u16string::npos);
    CHECK(descriptor.find(u",2,20},1,") != std::u16string::npos);
    // Модуль сервиса: текст модуля читается обратно, payload в versions.
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"WebService", u"Сервис1", u"0", &text,
                                              &error));
        CHECK(text.empty());
    }
    const std::u16string source =
        u"Функция Проверка() Экспорт\n\tВозврат Истина;\nКонецФункции";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::writeObjectPayload(*editor, u"WebService", u"Сервис1", u"0", source,
                                               &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"WebService", u"Сервис1", u"0", &text,
                                              &error));
        CHECK_EQ(text, source);
    }
    std::u16string versionsText;
    CHECK(readConfigText(file.path(), u"versions", &versionsText, &error));
    CHECK(versionsText.find(uuid + u".0") != std::u16string::npos);
    // Удаление убирает описатель, модуль и строку versions.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"WebService", u"Сервис1", &error));
        CHECK(editor->save(&error));
    }
    std::u16string ignored;
    CHECK(!readConfigText(file.path(), uuid, &ignored, &error));
    CHECK(!readConfigText(file.path(), uuid + u".0", &ignored, &error));
    std::u16string finalVersions;
    CHECK(readConfigText(file.path(), u"versions", &finalVersions, &error));
    CHECK(finalVersions.find(uuid) == std::u16string::npos);
}

/// HTTP-сервис: корневой URL обязателен, состав шаблонов URL пока пуст,
/// использование сеансов — число платформы, модуль — payload `<uuid>.0`.
V8_TEST(metadata_http_service_round_trip) {
    TempFile file("http-service");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"HTTP-сервисы") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"0fffc09c-8f4c-47cc-b41c-8d5c5a221d79") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPayloadInfo> payloads =
        v8::metadata::objectKindPayloads(u"HTTPService");
    CHECK_EQ(payloads.size(), 1u);
    if (payloads.size() == 1u) {
        CHECK_EQ(payloads.front().suffix, u"0");
        CHECK_EQ(payloads.front().title, u"Модуль");
        CHECK(payloads.front().kind == v8::metadata::ObjectPayloadKind::Module);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"HTTPService";
        draft.name = u"Http0";
        v8::metadata::ObjectResult created;
        CHECK(!v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(error.find(u"Корневой URL") != std::u16string::npos);
    }
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"HTTPService";
        draft.name = u"Http1";
        draft.properties.emplace_back(u"ROOTURL", u"api");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{2,\"api\",") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"Http1\"") != std::u16string::npos);
    CHECK(descriptor.find(u"},0,20},1,") != std::u16string::npos);
    CHECK(descriptor.find(u"ec6896c2-9b28-42d8-9140-48491146b8ea,0}") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"HTTPService";
        update.name = u"Http1";
        update.properties.emplace_back(u"REUSE", u"Use");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"},1,20},1,") != std::u16string::npos);
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"HTTPService", u"Http1", &info, &error));
        CHECK_EQ(info.properties.size(), 2u);
        if (info.properties.size() == 2u) {
            CHECK_EQ(info.properties[0].second, u"api");
            CHECK_EQ(info.properties[1].second, u"1");
        }
    }
    const std::u16string source = u"Функция Обработчик(Запрос) Экспорт\n\tВозврат Запрос;\nКонецФункции";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::writeObjectPayload(*editor, u"HTTPService", u"Http1", u"0", source,
                                               &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"HTTPService", u"Http1", u"0", &text,
                                              &error));
        CHECK_EQ(text, source);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"HTTPService", u"Http1", &error));
        CHECK(editor->save(&error));
    }
    std::u16string ignored;
    CHECK(!readConfigText(file.path(), uuid, &ignored, &error));
    CHECK(!readConfigText(file.path(), uuid + u".0", &ignored, &error));
}

/// WS-ссылка: адрес описания необязателен, порождаемый тип один (менеджер),
/// поэтому движок подставляет пару TypeId/ValueId и своего payload не пишет
/// (ADR-0111).
V8_TEST(metadata_ws_reference_round_trip) {
    TempFile file("ws-reference");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"WS-ссылки") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"d26096fb-7a5d-4df9-af63-47d04771fa9b") !=
          nullptr);
    CHECK(v8::metadata::objectKindPayloads(u"WSReference").empty());
    CHECK_EQ(v8::metadata::objectKindProperties(u"WSReference").size(), 1u);
    // Без адреса платформа ссылку принимает: описатель с пустой строкой.
    std::u16string emptyUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"WSReference";
        draft.name = u"Ссылка0";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        emptyUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string emptyDescriptor;
    CHECK(readConfigText(file.path(), emptyUuid, &emptyDescriptor, &error));
    CHECK(emptyDescriptor.find(u"{2,\n{\"\",0},") != std::u16string::npos);
    CHECK(emptyDescriptor.find(u'@') == std::u16string::npos);
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"WSReference";
        draft.name = u"Ссылка1";
        draft.synonym = u"Ссылка синоним";
        draft.comment = u"Для проверки";
        draft.properties.emplace_back(u"LOCATIONURL", u"http://example.org/ws?wsdl");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{2,\n{\"http://example.org/ws?wsdl\",0},") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"Ссылка1\"") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    // Пара TypeId/ValueId менеджера — новые UUID, отличные от UUID объекта;
    // третий GUID в описателе — нулевой заполнитель шаблона.
    {
        const std::vector<std::u16string> ids = guidsInText(descriptor, uuid);
        CHECK_EQ(ids.size(), 3u);
        if (ids.size() == 3u) {
            CHECK_EQ(ids[0], u"00000000-0000-0000-0000-000000000000");
            CHECK(ids[1] != ids[2]);
        }
    }
    {
        v8::metadata::ObjectInfo info;
        CHECK(
            v8::metadata::readObject(file.path(), u"WSReference", u"Ссылка1", &info, &error));
        CHECK_EQ(info.kind, u"WSReference");
        CHECK_EQ(info.properties.size(), 1u);
        if (info.properties.size() == 1u) {
            CHECK_EQ(info.properties[0].first, u"LOCATIONURL");
            CHECK_EQ(info.properties[0].second, u"http://example.org/ws?wsdl");
        }
    }
    // Правка адреса: описатель получает новый адрес, прочие поля сохраняются.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"WSReference";
        update.name = u"Ссылка1";
        update.newName = std::u16string(u"Ссылка2");
        update.properties.emplace_back(u"LOCATIONURL", u"http://example.org/ws2?wsdl");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    std::u16string updated;
    CHECK(readConfigText(file.path(), uuid, &updated, &error));
    CHECK(updated.find(u"\"http://example.org/ws2?wsdl\",0") != std::u16string::npos);
    CHECK(updated.find(u"},\"Ссылка2\"") != std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"WSReference", u"Ссылка2", &error));
        CHECK(editor->save(&error));
    }
    std::u16string ignored;
    CHECK(!readConfigText(file.path(), uuid, &ignored, &error));
}

/// WebSocket-клиент: адрес сервера, учётные данные и аутентификация ОС; таймаут
/// пишется умолчанием платформы 30, порождаемых типов нет (ADR-0111).
V8_TEST(metadata_websocket_client_round_trip) {
    TempFile file("websocket-client");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"WebSocketClient") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"a7641777-7813-45c6-96ef-9d51587a6ac6") !=
          nullptr);
    CHECK(v8::metadata::objectKindPayloads(u"WebSocketClient").empty());
    CHECK_EQ(v8::metadata::objectKindProperties(u"WebSocketClient").size(), 4u);
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"WebSocketClient";
        draft.name = u"Клиент0";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"},0,\"\",\"\",\"\",\n{0},0,0,30,0},0}") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    // Поля клиента: адрес, пользователь, пароль, аутентификация ОС.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"WebSocketClient";
        update.name = u"Клиент0";
        update.newName = std::u16string(u"Клиент1");
        update.synonym = u"Клиент синоним";
        update.properties.emplace_back(u"URL", u"ws://example.org/socket");
        update.properties.emplace_back(u"USER", u"Пользователь");
        update.properties.emplace_back(u"PASSWORD", u"Пароль");
        update.properties.emplace_back(u"OSAUTH", u"true");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    std::u16string updated;
    CHECK(readConfigText(file.path(), uuid, &updated, &error));
    CHECK(updated.find(u"\"ws://example.org/socket\",\"Пользователь\",\"Пароль\",") !=
          std::u16string::npos);
    CHECK(updated.find(u"{0},0,1,30,0},0}") != std::u16string::npos);
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"WebSocketClient", u"Клиент1", &info,
                                       &error));
        CHECK_EQ(info.properties.size(), 4u);
        if (info.properties.size() == 4u) {
            CHECK_EQ(info.properties[0].first, u"URL");
            CHECK_EQ(info.properties[0].second, u"ws://example.org/socket");
            CHECK_EQ(info.properties[3].second, u"1");
        }
    }
    // Незнакомое имя значения отклоняется: в описатель попало бы непонятное.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"WebSocketClient";
        update.name = u"Клиент1";
        update.properties.emplace_back(u"OSAUTH", u"Иногда");
        v8::metadata::ObjectResult saved;
        CHECK(!v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(error.find(u"Аутентификация ОС") != std::u16string::npos);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"WebSocketClient", u"Клиент1", &error));
        CHECK(editor->save(&error));
    }
    std::u16string ignored;
    CHECK(!readConfigText(file.path(), uuid, &ignored, &error));
}

/// Сервис интеграции: адрес внешнего сервиса необязателен, пара TypeId/ValueId
/// менеджера, пустой состав каналов и модуль payload `<uuid>.0` контейнером 1.5
/// (ADR-0111).
V8_TEST(metadata_integration_service_round_trip) {
    TempFile file("integration-service");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Сервисы интеграции") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"bf3420b0-f6f9-41a0-b83a-fe9d4ab0b65d") !=
          nullptr);
    const std::vector<v8::metadata::ObjectPayloadInfo> payloads =
        v8::metadata::objectKindPayloads(u"IntegrationService");
    CHECK_EQ(payloads.size(), 1u);
    if (payloads.size() == 1u) {
        CHECK_EQ(payloads.front().suffix, u"0");
        CHECK_EQ(payloads.front().title, u"Модуль");
        CHECK(payloads.front().kind == v8::metadata::ObjectPayloadKind::Module);
    }
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"IntegrationService";
        draft.name = u"Сервис1";
        draft.properties.emplace_back(u"ADDRESS", u"http://bus.example/one");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u",\"http://bus.example/one\"},1,") != std::u16string::npos);
    CHECK(descriptor.find(u"{acb7e81f-0637-4ebd-88ff-954ba075ae51,0}") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    {
        // Нулевой UUID, пара TypeId/ValueId менеджера и класс каналов сервиса.
        const std::vector<std::u16string> ids = guidsInText(descriptor, uuid);
        CHECK_EQ(ids.size(), 4u);
    }
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"IntegrationService", u"Сервис1", &info,
                                       &error));
        CHECK_EQ(info.properties.size(), 1u);
        if (info.properties.size() == 1u) {
            CHECK_EQ(info.properties[0].first, u"ADDRESS");
            CHECK_EQ(info.properties[0].second, u"http://bus.example/one");
        }
    }
    const std::u16string source = u"Процедура Обработчик(Сообщение) Экспорт\nКонецПроцедуры";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::writeObjectPayload(*editor, u"IntegrationService", u"Сервис1", u"0",
                                               source, &saved, &error));
        CHECK(editor->save(&error));
    }
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"IntegrationService", u"Сервис1",
                                              u"0", &text, &error));
        CHECK_EQ(text, source);
    }
    // Правка адреса и переименование не трогают модуль.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"IntegrationService";
        update.name = u"Сервис1";
        update.newName = std::u16string(u"Сервис2");
        update.properties.emplace_back(u"ADDRESS", u"http://bus.example/two");
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    std::u16string updated;
    CHECK(readConfigText(file.path(), uuid, &updated, &error));
    CHECK(updated.find(u"\"http://bus.example/two\"") != std::u16string::npos);
    {
        std::u16string text;
        CHECK(v8::metadata::readObjectPayload(file.path(), u"IntegrationService", u"Сервис2",
                                              u"0", &text, &error));
        CHECK_EQ(text, source);
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"IntegrationService", u"Сервис2", &error));
        CHECK(editor->save(&error));
    }
    std::u16string ignored;
    CHECK(!readConfigText(file.path(), uuid, &ignored, &error));
    CHECK(!readConfigText(file.path(), uuid + u".0", &ignored, &error));
}

/// Стиль: настраиваемых свойств и порождаемых типов нет, описатель состоит из
/// общих полей и констант вида (ADR-0111).
V8_TEST(metadata_style_round_trip) {
    TempFile file("style");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Стили") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"3e5404af-6ef8-4c73-ad11-91bd2dfac4c8") !=
          nullptr);
    CHECK(v8::metadata::objectKindProperties(u"Style").empty());
    CHECK(v8::metadata::objectKindPayloads(u"Style").empty());
    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Style";
        draft.name = u"Стиль1";
        draft.synonym = u"Стиль синоним";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{1,\n{3,\n{3,\n{1,0," + uuid + u"},\"Стиль1\"") !=
          std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    {
        const std::vector<std::u16string> ids = guidsInText(descriptor, uuid);
        CHECK_EQ(ids.size(), 1u);
        if (ids.size() == 1u) {
            CHECK_EQ(ids[0], u"00000000-0000-0000-0000-000000000000");
        }
    }
    {
        v8::metadata::ObjectInfo info;
        CHECK(v8::metadata::readObject(file.path(), u"Style", u"Стиль1", &info, &error));
        CHECK(info.properties.empty());
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"Style";
        update.name = u"Стиль1";
        update.newName = std::u16string(u"Стиль2");
        update.comment = u"Новый комментарий";
        v8::metadata::ObjectResult saved;
        CHECK(v8::metadata::updateObject(*editor, update, &saved, &error));
        CHECK(editor->save(&error));
    }
    std::u16string updated;
    CHECK(readConfigText(file.path(), uuid, &updated, &error));
    CHECK(updated.find(u"\"Новый комментарий\"") != std::u16string::npos);
    CHECK(updated.find(u"},\"Стиль2\"") != std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"Style", u"Стиль2", &error));
        CHECK(editor->save(&error));
    }
    std::u16string ignored;
    CHECK(!readConfigText(file.path(), uuid, &ignored, &error));
}

/// Перечисление: описатель с тремя парами TypeId/ValueId и коллекцией значений.
/// Значения пишутся тем же слоем, что читаются, сохраняют UUID при правке, а
/// порядок списка — порядок описателя (ADR-0112).
V8_TEST(metadata_enum_round_trip) {
    TempFile file("enum");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Перечисления") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"f6a80749-5ad7-400b-8519-39dc5dff2542") !=
          nullptr);
    CHECK(v8::metadata::objectKindProperties(u"Enum").empty());
    CHECK(v8::metadata::objectKindPayloads(u"Enum").empty());
    CHECK(v8::metadata::objectKindHasValues(u"Enum"));
    CHECK(!v8::metadata::objectKindHasValues(u"Style"));

    std::u16string uuid;
    const std::u16string valuesCollection = u"bee0a08c-07eb-40c0-8544-5c364c171465";
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Enum";
        draft.name = u"Стадии";
        draft.synonym = u"Стадии заказа";
        v8::metadata::ObjectValueInfo first;
        first.name = u"Новая";
        first.synonym = u"Новая стадия";
        first.comment = u"комментарий";
        v8::metadata::ObjectValueInfo second;
        second.name = u"Закрыта";
        draft.values = {first, second};
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{1,\n{20,") != std::u16string::npos);
    CHECK(descriptor.find(u"{" + valuesCollection + u",2,\n{\n{0,\n{3,\n{1,0,") !=
          std::u16string::npos);
    CHECK(descriptor.find(u"\"Новая\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,\"ru\",\"Новая стадия\"}") != std::u16string::npos);
    CHECK(descriptor.find(u"\"комментарий\"") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    {
        // Шесть порождаемых TypeId/ValueId и два значения; нулевые UUID и
        // коллекции шаблона в счёт не идут.
        std::vector<std::u16string> ids;
        for (const std::u16string& guid : guidsInText(descriptor, uuid)) {
            if (guid == u"00000000-0000-0000-0000-000000000000" ||
                guid == u"33f2e54b-37ce-4a7a-a569-b648d7aa4634" ||
                guid == u"3daea016-69b7-4ed4-9453-127911372fe6" ||
                guid == u"6d8d73a7-ba29-401d-9032-3872ec2d6433" ||
                guid == valuesCollection) {
                continue;
            }
            ids.push_back(guid);
        }
        CHECK_EQ(ids.size(), 8u);
        if (ids.size() == 8u) {
            for (const std::u16string& guid : ids) {
                CHECK(v8::base::Guid::parse(guid).has_value());
            }
        }
    }
    std::vector<v8::metadata::ObjectValueInfo> values;
    CHECK(v8::metadata::listObjectValues(file.path(), u"Enum", u"Стадии", &values, &error));
    CHECK_EQ(values.size(), 2u);
    std::u16string firstUuid;
    std::u16string secondUuid;
    if (values.size() == 2u) {
        CHECK_EQ(values[0].name, u"Новая");
        CHECK_EQ(values[0].synonym, u"Новая стадия");
        CHECK_EQ(values[0].comment, u"комментарий");
        CHECK_EQ(values[1].name, u"Закрыта");
        CHECK(values[1].synonym.empty());
        CHECK(values[1].comment.empty());
        firstUuid = values[0].uuid;
        secondUuid = values[1].uuid;
        CHECK(v8::base::Guid::parse(firstUuid).has_value());
        CHECK(v8::base::Guid::parse(secondUuid).has_value());
    }
    // Правка: порядок меняется, UUID сохраняются, новый элемент получает свой.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        std::vector<v8::metadata::ObjectValueInfo> updated;
        updated.push_back(values[1]);
        updated.push_back(values[0]);
        updated.back().name = u"НоваяСтадия";
        updated.back().synonym = u"";
        v8::metadata::ObjectValueInfo third;
        third.name = u"Отменена";
        updated.push_back(third);
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::writeObjectValues(*editor, u"Enum", u"Стадии", updated, &result,
                                               &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listObjectValues(file.path(), u"Enum", u"Стадии", &values, &error));
    CHECK_EQ(values.size(), 3u);
    if (values.size() == 3u) {
        CHECK_EQ(values[0].name, u"Закрыта");
        CHECK_EQ(values[0].uuid, secondUuid);
        CHECK_EQ(values[1].name, u"НоваяСтадия");
        CHECK_EQ(values[1].uuid, firstUuid);
        CHECK(values[1].synonym.empty());
        CHECK_EQ(values[2].name, u"Отменена");
        CHECK(values[2].uuid != firstUuid && values[2].uuid != secondUuid);
        CHECK(v8::base::Guid::parse(values[2].uuid).has_value());
    }
    // Переименование объекта значения не трогает.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"Enum";
        update.name = u"Стадии";
        update.newName = u"СтадииЗаказа";
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::updateObject(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listObjectValues(file.path(), u"Enum", u"СтадииЗаказа", &values, &error));
    CHECK_EQ(values.size(), 3u);
    {
        // Конфигуратор правит имя и значения в одной сессии: обе записи идут до
        // save(), и вторая находит объект уже под новым именем (ADR-0112).
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"Enum";
        update.name = u"СтадииЗаказа";
        update.newName = u"СтадииЗаказа2";
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::updateObject(*editor, update, &result, &error));
        std::vector<v8::metadata::ObjectValueInfo> combined = values;
        combined.front().synonym = u"закрытая стадия";
        CHECK(v8::metadata::writeObjectValues(*editor, u"Enum", result.name, combined, &result,
                                              &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listObjectValues(file.path(), u"Enum", u"СтадииЗаказа2", &values, &error));
    CHECK_EQ(values.size(), 3u);
    if (values.size() == 3u) {
        CHECK_EQ(values.front().synonym, u"закрытая стадия");
    }
    {
        // Повторяющееся имя и недопустимое имя отклоняются до записи.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        std::vector<v8::metadata::ObjectValueInfo> duplicated;
        v8::metadata::ObjectValueInfo one;
        one.name = u"Одна";
        v8::metadata::ObjectValueInfo two;
        two.name = u"ОДНА";
        duplicated = {one, two};
        v8::metadata::ObjectResult result;
        CHECK(!v8::metadata::writeObjectValues(*editor, u"Enum", u"СтадииЗаказа2", duplicated,
                                                &result, &error));
        CHECK(error.find(u"дважды") != std::u16string::npos);
        std::vector<v8::metadata::ObjectValueInfo> invalid;
        v8::metadata::ObjectValueInfo bad;
        bad.name = u"1Нет";
        invalid = {bad};
        CHECK(!v8::metadata::writeObjectValues(*editor, u"Enum", u"СтадииЗаказа2", invalid, &result,
                                                &error));
        CHECK(error.find(u"Недопустимое имя значения") != std::u16string::npos);
        editor->discard();
    }
    {
        // Перечисление без значений: коллекция остаётся пустой.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Enum";
        draft.name = u"Пустое";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
        std::u16string emptyText;
        CHECK(readConfigText(file.path(), created.uuid, &emptyText, &error));
        CHECK(emptyText.find(u"{" + valuesCollection + u",0}\n}") != std::u16string::npos);
    }
    CHECK(v8::metadata::listObjectValues(file.path(), u"Enum", u"Пустое", &values, &error));
    CHECK(values.empty());
    {
        // Значения есть только у вида с их коллекцией: стилю их не записать.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Style";
        draft.name = u"СтильСоЗначением";
        v8::metadata::ObjectValueInfo value;
        value.name = u"Значение";
        draft.values = {value};
        v8::metadata::ObjectResult result;
        CHECK(!v8::metadata::addObject(*editor, draft, &result, &error));
        CHECK(error.find(u"нет значений") != std::u16string::npos);
        editor->discard();
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"Enum", u"СтадииЗаказа2", &error));
        CHECK(v8::metadata::removeObject(*editor, u"Enum", u"Пустое", &error));
        CHECK(editor->save(&error));
    }
    std::u16string ignored;
    CHECK(!readConfigText(file.path(), uuid, &ignored, &error));
}

/// Документ: первый вид, который занимает физическую таблицу.  Создание пишет
/// описатель в применённую конфигурацию и тем же применением заводит
/// `_Document<номер>`, запись `DBSCHEMA` и запись `DBNames` (ADR-0113).
V8_TEST(metadata_document_round_trip) {
    TempFile file("document");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Документы") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"061d872a-5787-460e-95ac-ed74ea3a3e84") !=
          nullptr);
    CHECK(v8::metadata::objectKindProperties(u"Document").empty());
    CHECK(v8::metadata::objectKindPayloads(u"Document").empty());
    CHECK(!v8::metadata::objectKindHasValues(u"Document"));

    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    // Два счётчика заголовка DBNames: внешний — номер последней таблицы,
    // внутренний — число записей.
    const auto counters = [](std::u16string_view text, std::uint64_t* outer,
                             std::uint64_t* inner) {
        *outer = 0;
        *inner = 0;
        const std::size_t first = text.find(u'{');
        if (first == std::u16string_view::npos) {
            return;
        }
        std::size_t pos = first + 1;
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            *outer = *outer * 10 + static_cast<std::uint64_t>(text[pos] - u'0');
            ++pos;
        }
        const std::size_t second = text.find(u'{', pos);
        if (second == std::u16string_view::npos) {
            return;
        }
        pos = second + 1;
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            *inner = *inner * 10 + static_cast<std::uint64_t>(text[pos] - u'0');
            ++pos;
        }
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };

    std::u16string schemaBefore;
    std::u16string dbNamesBefore;
    CHECK(readSchema(&schemaBefore));
    CHECK(readDbNames(&dbNamesBefore));
    std::uint64_t outerBefore = 0;
    std::uint64_t innerBefore = 0;
    counters(dbNamesBefore, &outerBefore, &innerBefore);

    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Document";
        draft.name = u"Заказ";
        draft.synonym = u"Заказ покупателя";
        draft.comment = u"комментарий";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{1,\n{40,") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"Заказ\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,\"ru\",\"Заказ покупателя\"}") != std::u16string::npos);
    CHECK(descriptor.find(u"\"комментарий\"") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    {
        // Десять порождаемых UUID — пять пар TypeId/ValueId (объект, ссылка,
        // выборка, список, менеджер).  Нулевой UUID, UUID самого объекта и
        // UUID коллекций шаблона в счёт не идут.
        std::vector<std::u16string> ids;
        for (const std::u16string& guid : guidsInText(descriptor, uuid)) {
            if (guid == u"00000000-0000-0000-0000-000000000000" ||
                guid == u"21c53e09-8950-4b5e-a6a0-1054f1bbc274" ||
                guid == u"3daea016-69b7-4ed4-9453-127911372fe6" ||
                guid == u"45e46cbc-3e24-4165-8b7b-cc98a6f80211" ||
                guid == u"b544fc6a-2ba3-4885-8fb2-cb289fb6d65e" ||
                guid == u"fb880e93-47d7-4127-9357-a20e69c17545" ||
                guid == u"60ea359f-3a6e-48bb-8e71-d2a457572918") {
                continue;
            }
            ids.push_back(guid);
        }
        CHECK_EQ(ids.size(), 10u);
        for (const std::u16string& guid : ids) {
            CHECK(v8::base::Guid::parse(guid).has_value());
        }
        for (std::size_t i = 0; i < ids.size(); ++i) {
            for (std::size_t j = i + 1; j < ids.size(); ++j) {
                CHECK(ids[i] != ids[j]);
            }
        }
    }
    std::u16string schemaAfter;
    std::u16string dbNamesAfter;
    CHECK(readSchema(&schemaAfter));
    CHECK(readDbNames(&dbNamesAfter));
    std::uint64_t outerAfter = 0;
    std::uint64_t innerAfter = 0;
    counters(dbNamesAfter, &outerAfter, &innerAfter);
    // Платформа занимает при добавлении документа ровно один номер и одну
    // запись DBNames (замер 8.3.27, ADR-0113), в отличие от справочника.
    CHECK_EQ(outerAfter, outerBefore + 1);
    CHECK_EQ(innerAfter, innerBefore + 1);
    const std::u16string tableNumber = numberAfter(dbNamesAfter, u"{" + uuid + u",\"Document\",");
    CHECK(!tableNumber.empty());
    CHECK(dbNamesAfter.find(u"{" + uuid + u",\"Document\"," + tableNumber + u"}") !=
          std::u16string::npos);
    CHECK(schemaAfter.find(u"{\"Document" + tableNumber + u"\",\"N\"," + tableNumber +
                           u",\"\",\r\n{6,") != std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table = database->findTable(u"_Document" + tableNumber);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK_EQ(table->recordCount(), 0u);
                CHECK_EQ(table->indexes().size(), 3u);
                std::vector<std::u16string> fields;
                for (const v8::storage::Field& field : table->fields()) {
                    fields.push_back(field.name);
                }
                CHECK_EQ(fields.size(), 6u);
                const auto hasField = [&](std::u16string_view name) {
                    return std::find(fields.begin(), fields.end(), name) != fields.end();
                };
                CHECK(hasField(u"_IDRREF"));
                CHECK(hasField(u"_VERSION"));
                CHECK(hasField(u"_MARKED"));
                CHECK(hasField(u"_DATE_TIME"));
                CHECK(hasField(u"_NUMBER"));
                CHECK(hasField(u"_POSTED"));
                const v8::storage::Field* number = table->findField(u"_NUMBER");
                CHECK(number != nullptr);
                if (number != nullptr) {
                    CHECK_EQ(number->length, 9u);
                }
            }
        }
    }
    {
        // Переименование не трогает ни схему, ни карту таблиц: таблица уже есть.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"Document";
        update.name = u"Заказ";
        update.newName = u"ЗаказПокупателя";
        update.synonym = u"Заказ";
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::updateObject(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    {
        std::u16string renamed;
        CHECK(readConfigText(file.path(), uuid, &renamed, &error));
        CHECK(renamed.find(u"},\"ЗаказПокупателя\"") != std::u16string::npos);
        CHECK(renamed.find(u"},\"Заказ\"") == std::u16string::npos);
        CHECK(renamed.find(u"{1,\"ru\",\"Заказ\"}") != std::u16string::npos);
        std::u16string schemaAfterRename;
        std::u16string dbNamesAfterRename;
        CHECK(readSchema(&schemaAfterRename));
        CHECK(readDbNames(&dbNamesAfterRename));
        CHECK(schemaAfterRename == schemaAfter);
        CHECK(dbNamesAfterRename == dbNamesAfter);
    }
    std::vector<v8::metadata::ObjectInfo> objects;
    CHECK(v8::metadata::listObjects(file.path(), u"Document", &objects, &error));
    CHECK_EQ(objects.size(), 1u);
    if (objects.size() == 1u) {
        CHECK_EQ(objects[0].name, u"ЗаказПокупателя");
        CHECK_EQ(objects[0].synonym, u"Заказ");
        CHECK_EQ(objects[0].comment, u"комментарий");
    }
    {
        // Проверка структуры базы: новая таблица с индексами читается.
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"Document", u"ЗаказПокупателя", &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listObjects(file.path(), u"Document", &objects, &error));
    CHECK(objects.empty());
    {
        // Таблица остаётся в базе, как и у платформы (ADR-0044).
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            CHECK(database->findTable(u"_Document" + tableNumber) != nullptr);
        }
    }
    std::u16string uuidSecond;
    {
        // Имя свободно, а номер таблицы — следующий: удалённый не переиспользуется.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Document";
        draft.name = u"Заказ";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuidSecond = created.uuid;
        CHECK(editor->save(&error));
    }
    CHECK(uuidSecond != uuid);
    std::u16string dbNamesSecond;
    CHECK(readDbNames(&dbNamesSecond));
    // Запись удалённого документа остаётся в `DBNames` — платформа её тоже не
    // убирает (замер 8.3.27), поэтому номер нового документа берём по его UUID.
    const std::u16string secondNumber =
        numberAfter(dbNamesSecond, u"{" + uuidSecond + u",\"Document\",");
    CHECK(!secondNumber.empty());
    CHECK(secondNumber != tableNumber);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            CHECK(database->findTable(u"_Document" + secondNumber) != nullptr);
        }
    }
    {
        // Повторное имя и недопустимое имя отклоняются до записи.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft duplicate;
        duplicate.kind = u"Document";
        duplicate.name = u"Заказ";
        v8::metadata::ObjectResult result;
        CHECK(!v8::metadata::addObject(*editor, duplicate, &result, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
        v8::metadata::ObjectDraft invalid;
        invalid.kind = u"Document";
        invalid.name = u"1Нет";
        CHECK(!v8::metadata::addObject(*editor, invalid, &result, &error));
        CHECK(!error.empty());
        editor->discard();
    }
}

/// Журнал документов: второй вид с физической таблицей.  Создание пишет
/// описатель в применённую конфигурацию и тем же применением заводит
/// `_DocumentJournal<номер>`, запись `DBSCHEMA` и запись `DBNames` (ADR-0114).
/// Регистрируемые документы обязательны: платформа не грузит журнал без них.
V8_TEST(metadata_document_journal_round_trip) {
    TempFile file("document_journal");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::findObjectKind(u"Журналы документов") != nullptr);
    CHECK(v8::metadata::findObjectKindByCollection(u"4612bd75-71b7-4a5c-8cc5-2b0b65f9fa0d") !=
          nullptr);
    CHECK_EQ(v8::metadata::objectKindProperties(u"DocumentJournal").size(), 2u);
    CHECK(v8::metadata::objectKindPayloads(u"DocumentJournal").empty());
    CHECK(!v8::metadata::objectKindHasValues(u"DocumentJournal"));

    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    const auto counters = [](std::u16string_view text, std::uint64_t* outer,
                             std::uint64_t* inner) {
        *outer = 0;
        *inner = 0;
        const std::size_t first = text.find(u'{');
        if (first == std::u16string_view::npos) {
            return;
        }
        std::size_t pos = first + 1;
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            *outer = *outer * 10 + static_cast<std::uint64_t>(text[pos] - u'0');
            ++pos;
        }
        const std::size_t second = text.find(u'{', pos);
        if (second == std::u16string_view::npos) {
            return;
        }
        pos = second + 1;
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            *inner = *inner * 10 + static_cast<std::uint64_t>(text[pos] - u'0');
            ++pos;
        }
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };
    const auto asNumber = [](const std::u16string& digits) {
        unsigned long value = 0;
        for (const char16_t ch : digits) {
            value = value * 10 + static_cast<unsigned long>(ch - u'0');
        }
        return value;
    };

    // Журналу нужны регистрируемые документы: заводим два документа.
    std::u16string orderUuid;
    std::u16string paymentUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        for (const auto& [name, target] :
             {std::pair<std::u16string, std::u16string*>(u"Заказ", &orderUuid),
              std::pair<std::u16string, std::u16string*>(u"Оплата", &paymentUuid)}) {
            v8::metadata::ObjectDraft draft;
            draft.kind = u"Document";
            draft.name = name;
            v8::metadata::ObjectResult created;
            CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
            *target = created.uuid;
        }
        CHECK(editor->save(&error));
    }

    std::u16string schemaBefore;
    std::u16string dbNamesBefore;
    CHECK(readSchema(&schemaBefore));
    CHECK(readDbNames(&dbNamesBefore));
    std::uint64_t outerBefore = 0;
    std::uint64_t innerBefore = 0;
    counters(dbNamesBefore, &outerBefore, &innerBefore);

    {
        // Без документов журнал не пишется: платформа его не загрузит.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"DocumentJournal";
        draft.name = u"ЖурналБезДокументов";
        v8::metadata::ObjectResult result;
        CHECK(!v8::metadata::addObject(*editor, draft, &result, &error));
        CHECK(error.find(u"Документы") != std::u16string::npos);
        editor->discard();
    }

    std::u16string uuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"DocumentJournal";
        draft.name = u"ЖурналПродаж";
        draft.synonym = u"Журнал продаж";
        draft.comment = u"комментарий";
        draft.properties.emplace_back(u"DOCUMENTS", u"Document.Заказ;Document.Оплата");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        uuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), uuid, &descriptor, &error));
    CHECK(descriptor.find(u"{1,\n{26,") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + uuid + u"},\"ЖурналПродаж\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,\"ru\",\"Журнал продаж\"}") != std::u16string::npos);
    CHECK(descriptor.find(u"\"комментарий\"") != std::u16string::npos);
    CHECK(descriptor.find(u'@') == std::u16string::npos);
    {
        // Регистрируемые документы: два элемента списка MDObjectRef с UUID
        // документов, порядок — порядок свойства.
        const std::u16string item = u"{\"#\",157fa490-4ce9-11d4-9415-008048da11f9,\n{1,";
        CHECK(descriptor.find(u"{0,2,\n" + item + orderUuid + u"}\n},\n" + item + paymentUuid +
                              u"}\n}\n}") != std::u16string::npos);    }
    {
        // Шесть порождаемых UUID — три пары TypeId/ValueId (выборка, список,
        // менеджер): объекта и ссылки у журнала нет.
        std::vector<std::u16string> ids;
        for (const std::u16string& guid : guidsInText(descriptor, uuid)) {
            if (guid == u"00000000-0000-0000-0000-000000000000" ||
                guid == u"3daea016-69b7-4ed4-9453-127911372fe6" ||
                guid == u"5aee69df-0513-4c6c-9815-103102471712" ||
                guid == u"a49a35ce-120a-4c80-8eea-b0618479cd70" ||
                guid == u"ec81ad10-ca07-11d5-b9a5-0050bae0a95d" ||
                guid == u"157fa490-4ce9-11d4-9415-008048da11f9" || guid == orderUuid ||
                guid == paymentUuid) {
                continue;
            }
            ids.push_back(guid);
        }
        CHECK_EQ(ids.size(), 6u);
        for (const std::u16string& guid : ids) {
            CHECK(v8::base::Guid::parse(guid).has_value());
        }
        for (std::size_t i = 0; i < ids.size(); ++i) {
            for (std::size_t j = i + 1; j < ids.size(); ++j) {
                CHECK(ids[i] != ids[j]);
            }
        }
    }
    std::u16string schemaAfter;
    std::u16string dbNamesAfter;
    CHECK(readSchema(&schemaAfter));
    CHECK(readDbNames(&dbNamesAfter));
    std::uint64_t outerAfter = 0;
    std::uint64_t innerAfter = 0;
    counters(dbNamesAfter, &outerAfter, &innerAfter);
    // Журнал занимает один номер, как и документ (замер 8.3.27, ADR-0114).
    CHECK_EQ(outerAfter, outerBefore + 1);
    CHECK_EQ(innerAfter, innerBefore + 1);
    const std::u16string tableNumber =
        numberAfter(dbNamesAfter, u"{" + uuid + u",\"DocumentJournal\",");
    CHECK(!tableNumber.empty());
    CHECK(dbNamesAfter.find(u"{" + uuid + u",\"DocumentJournal\"," + tableNumber + u"}") !=
          std::u16string::npos);
    CHECK(schemaAfter.find(u"{\"DocumentJournal" + tableNumber + u"\",\"N\"," + tableNumber +
                           u",\"\",\r\n{5,") != std::u16string::npos);
    CHECK(schemaAfter.find(u"{\"ByDoc\",1,\r\n{1,\"Document\"},1,0,0,") != std::u16string::npos);
    CHECK(schemaAfter.find(u"{\"ByDocDate\",1,\r\n{3,\"Date_Time\",\"Document\",\"Marked\"},"
                           u"0,0,0,") != std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table =
                database->findTable(u"_DocumentJournal" + tableNumber);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK_EQ(table->recordCount(), 0u);
                CHECK_EQ(table->indexes().size(), 2u);
                std::vector<std::u16string> fields;
                for (const v8::storage::Field& field : table->fields()) {
                    fields.push_back(field.name);
                }
                CHECK_EQ(fields.size(), 6u);
                const auto hasField = [&](std::u16string_view name) {
                    return std::find(fields.begin(), fields.end(), name) != fields.end();
                };
                CHECK(hasField(u"_DOCUMENTTREF"));
                CHECK(hasField(u"_DOCUMENTRREF"));
                CHECK(hasField(u"_DATE_TIME"));
                CHECK(hasField(u"_MARKED"));
                CHECK(hasField(u"_POSTED"));
                CHECK(hasField(u"_NUMBER"));
                const v8::storage::Field* number = table->findField(u"_NUMBER");
                CHECK(number != nullptr);
                if (number != nullptr) {
                    CHECK_EQ(number->length, 9u);
                }
            }
        }
    }
    {
        // Переименование и новый состав документов не трогают схему.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"DocumentJournal";
        update.name = u"ЖурналПродаж";
        update.newName = u"ЖурналЗаказов";
        update.synonym = u"Журнал заказов";
        update.properties.emplace_back(u"DOCUMENTS", u"Document.Оплата");
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::updateObject(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    {
        std::u16string renamed;
        CHECK(readConfigText(file.path(), uuid, &renamed, &error));
        CHECK(renamed.find(u"},\"ЖурналЗаказов\"") != std::u16string::npos);
        CHECK(renamed.find(u"},\"ЖурналПродаж\"") == std::u16string::npos);
        CHECK(renamed.find(u"{1,\"ru\",\"Журнал заказов\"}") != std::u16string::npos);
        CHECK(renamed.find(u"{0,1,\n") != std::u16string::npos);
        CHECK(renamed.find(orderUuid) == std::u16string::npos);
        CHECK(renamed.find(paymentUuid) != std::u16string::npos);
        std::u16string schemaAfterRename;
        std::u16string dbNamesAfterRename;
        CHECK(readSchema(&schemaAfterRename));
        CHECK(readDbNames(&dbNamesAfterRename));
        CHECK(schemaAfterRename == schemaAfter);
        CHECK(dbNamesAfterRename == dbNamesAfter);
    }
    std::vector<v8::metadata::ObjectInfo> objects;
    CHECK(v8::metadata::listObjects(file.path(), u"DocumentJournal", &objects, &error));
    CHECK_EQ(objects.size(), 1u);
    if (objects.size() == 1u) {
        CHECK_EQ(objects[0].name, u"ЖурналЗаказов");
        CHECK_EQ(objects[0].synonym, u"Журнал заказов");
        CHECK_EQ(objects[0].comment, u"комментарий");
        CHECK_EQ(objects[0].properties.size(), 2u);
    }
    {
        // Проверка структуры базы: новая таблица с индексами читается.
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"DocumentJournal", u"ЖурналЗаказов", &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listObjects(file.path(), u"DocumentJournal", &objects, &error));
    CHECK(objects.empty());
    {
        // Таблица остаётся в базе, как и у платформы (ADR-0044).
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            CHECK(database->findTable(u"_DocumentJournal" + tableNumber) != nullptr);
        }
    }
    {
        // Номер удалённого журнала не переиспользуется: следующий — на единицу больше.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"DocumentJournal";
        draft.name = u"ЖурналПродаж";
        draft.properties.emplace_back(u"DOCUMENTS", u"Document.Заказ");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        CHECK(editor->save(&error));
        std::u16string dbNamesSecond;
        CHECK(readDbNames(&dbNamesSecond));
        const std::u16string secondNumber =
            numberAfter(dbNamesSecond, u"{" + created.uuid + u",\"DocumentJournal\",");
        CHECK(!secondNumber.empty());
        CHECK(secondNumber != tableNumber);
        CHECK_EQ(asNumber(secondNumber), asNumber(tableNumber) + 1);
    }
    {
        // Недопустимый путь документа и повторное имя отклоняются до записи.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft missing;
        missing.kind = u"DocumentJournal";
        missing.name = u"ЖурналСсылки";
        missing.properties.emplace_back(u"DOCUMENTS", u"Document.НетТакого");
        v8::metadata::ObjectResult result;
        CHECK(!v8::metadata::addObject(*editor, missing, &result, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
        v8::metadata::ObjectDraft duplicate;
        duplicate.kind = u"DocumentJournal";
        duplicate.name = u"ЖурналПродаж";
        duplicate.properties.emplace_back(u"DOCUMENTS", u"Document.Заказ");
        CHECK(!v8::metadata::addObject(*editor, duplicate, &result, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
        editor->discard();
    }
}


/// Реквизиты документа: коллекция `45e46cbc-…`, элемент `{6,…}`, поле
/// `_Document<NN>`.  Документ создаётся без платформы и сразу получает
/// реквизиты: применение перестраивает таблицу, `DBSCHEMA` и `DBNames`
/// (ADR-0115).
V8_TEST(metadata_document_attributes_round_trip) {
    TempFile file("document_attributes");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string orderUuid;
    std::u16string paymentUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        for (const auto& [name, target] :
             {std::pair<std::u16string, std::u16string*>(u"Заказ", &orderUuid),
              std::pair<std::u16string, std::u16string*>(u"Оплата", &paymentUuid)}) {
            v8::metadata::ObjectDraft draft;
            draft.kind = u"Document";
            draft.name = name;
            v8::metadata::ObjectResult created;
            CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
            *target = created.uuid;
        }
        CHECK(editor->save(&error));
    }
    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };
    const auto counters = [](std::u16string_view text, std::uint64_t* outer,
                             std::uint64_t* inner) {
        *outer = 0;
        *inner = 0;
        const std::size_t first = text.find(u'{');
        if (first == std::u16string_view::npos) {
            return;
        }
        std::size_t pos = first + 1;
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            *outer = *outer * 10 + static_cast<std::uint64_t>(text[pos] - u'0');
            ++pos;
        }
        const std::size_t second = text.find(u'{', pos);
        if (second == std::u16string_view::npos) {
            return;
        }
        pos = second + 1;
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            *inner = *inner * 10 + static_cast<std::uint64_t>(text[pos] - u'0');
            ++pos;
        }
    };

    std::u16string dbNamesBefore;
    CHECK(readDbNames(&dbNamesBefore));
    std::uint64_t outerBefore = 0;
    std::uint64_t innerBefore = 0;
    counters(dbNamesBefore, &outerBefore, &innerBefore);
    const std::u16string orderTable =
        numberAfter(dbNamesBefore, u"{" + orderUuid + u",\"Document\",");
    const std::u16string paymentTable =
        numberAfter(dbNamesBefore, u"{" + paymentUuid + u",\"Document\",");
    CHECK(!orderTable.empty());
    CHECK(!paymentTable.empty());

    {
        // Документа нет — понятная ошибка, ничего не пишется.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentAttributeDraft draft;
        draft.document = u"НетТакого";
        draft.name = u"Поле";
        v8::metadata::AttributeResult result;
        CHECK(!v8::metadata::addDocumentAttribute(*editor, draft, &result, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
        editor->discard();
    }

    std::u16string stringUuid;
    std::u16string numberUuid;
    std::u16string referenceUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::AttributeResult result;
        v8::metadata::DocumentAttributeDraft draft;
        draft.document = u"Заказ";
        draft.name = u"Комментарий";
        draft.synonym = u"Комментарий документа";
        draft.kind = v8::metadata::AttributeKind::String;
        draft.length = 25;
        CHECK(v8::metadata::addDocumentAttribute(*editor, draft, &result, &error));
        stringUuid = result.uuid;
        CHECK_EQ(result.name, u"Комментарий");
        draft = {};
        draft.document = u"Заказ";
        draft.name = u"Сумма";
        draft.kind = v8::metadata::AttributeKind::Number;
        draft.digits = 10;
        draft.fraction = 2;
        CHECK(v8::metadata::addDocumentAttribute(*editor, draft, &result, &error));
        numberUuid = result.uuid;
        draft = {};
        draft.document = u"Заказ";
        draft.name = u"СсылкаНаОплату";
        draft.kind = v8::metadata::AttributeKind::Reference;
        draft.referenceName = u"Document.Оплата";
        CHECK(v8::metadata::addDocumentAttribute(*editor, draft, &result, &error));
        referenceUuid = result.uuid;
        CHECK_EQ(result.typeText, u"ДокументСсылка.Оплата");

        // Стандартные имена, повторы и несуществующая цель отклоняются.
        draft = {};
        draft.document = u"Заказ";
        draft.name = u"Дата";
        CHECK(!v8::metadata::addDocumentAttribute(*editor, draft, &result, &error));
        CHECK(error.find(u"зарезервировано") != std::u16string::npos);
        draft = {};
        draft.document = u"Заказ";
        draft.name = u"Сумма";
        CHECK(!v8::metadata::addDocumentAttribute(*editor, draft, &result, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
        draft = {};
        draft.document = u"Заказ";
        draft.name = u"ПлохаяСсылка";
        draft.kind = v8::metadata::AttributeKind::Reference;
        draft.referenceName = u"Document.НетТакого";
        CHECK(!v8::metadata::addDocumentAttribute(*editor, draft, &result, &error));
        CHECK(!error.empty());
        CHECK(editor->save(&error));
    }

    std::vector<v8::metadata::AttributeResult> attributes;
    CHECK(v8::metadata::listDocumentAttributes(file.path(), u"Заказ", &attributes, &error));
    CHECK_EQ(attributes.size(), 3u);
    if (attributes.size() == 3u) {
        CHECK_EQ(attributes[0].name, u"Комментарий");
        CHECK_EQ(attributes[0].kind, v8::metadata::AttributeKind::String);
        CHECK_EQ(attributes[0].length, 25u);
        CHECK_EQ(attributes[0].synonym, u"Комментарий документа");
        CHECK_EQ(attributes[1].name, u"Сумма");
        CHECK_EQ(attributes[1].kind, v8::metadata::AttributeKind::Number);
        CHECK_EQ(attributes[1].digits, 10u);
        CHECK_EQ(attributes[1].fraction, 2u);
        CHECK_EQ(attributes[2].name, u"СсылкаНаОплату");
        CHECK_EQ(attributes[2].kind, v8::metadata::AttributeKind::Reference);
        CHECK_EQ(attributes[2].typeText, u"ДокументСсылка.Оплата");
    }

    std::u16string schema;
    std::u16string dbNames;
    CHECK(readSchema(&schema));
    CHECK(readDbNames(&dbNames));
    const std::u16string stringField =
        numberAfter(dbNames, u"{" + stringUuid + u",\"Fld\",");
    const std::u16string numberField =
        numberAfter(dbNames, u"{" + numberUuid + u",\"Fld\",");
    const std::u16string referenceField =
        numberAfter(dbNames, u"{" + referenceUuid + u",\"Fld\",");
    CHECK(!stringField.empty());
    CHECK(!numberField.empty());
    CHECK(!referenceField.empty());
    {
        std::uint64_t outerAfter = 0;
        std::uint64_t innerAfter = 0;
        counters(dbNames, &outerAfter, &innerAfter);
        // Каждый реквизит добавляет запись поля: оба счётчика растут на единицу.
        CHECK_EQ(outerAfter, outerBefore + 3);
        CHECK_EQ(innerAfter, innerBefore + 3);
    }
    // Описатель: коллекция `45e46cbc`, элементы `{6,…}`, шаблоны типов.
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), orderUuid, &descriptor, &error));
    CHECK(descriptor.find(u"{45e46cbc-3e24-4165-8b7b-cc98a6f80211,3,") !=
          std::u16string::npos);
    CHECK(descriptor.find(u"{6,\r\n{27,") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\",\r\n{\"S\",25,1}\r\n}") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\",\r\n{\"N\",10,2,0}\r\n}") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\",\r\n{\"#\",") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + stringUuid + u"},\"Комментарий\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + referenceUuid + u"},\"СсылкаНаОплату\"") !=
          std::u16string::npos);
    CHECK_EQ(descriptor.find(u"@"), std::u16string::npos);
    // Схема: поля реквизитов в записи таблицы документа.
    CHECK(schema.find(u"{\"Document" + orderTable + u"\",\"N\"," + orderTable + u",\"\",\r\n{9,") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"Fld" + stringField + u"\",0,\r\n{1,\r\n{\"S\",2147483673,0,\"\",0}") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"Fld" + numberField + u"\",0,\r\n{1,\r\n{\"N\",10,2,\"\",0}") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"Fld" + referenceField + u"\",0,\r\n{1,\r\n{\"R\",0,0,\"Document" +
                      paymentTable + u"\",3}") != std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table = database->findTable(u"_Document" + orderTable);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK_EQ(table->fields().size(), 9u);
                CHECK_EQ(table->indexes().size(), 3u);
                const v8::storage::Field* text = table->findField(u"_FLD" + stringField);
                CHECK(text != nullptr);
                if (text != nullptr) {
                    CHECK_EQ(text->length, 25u);
                }
                const v8::storage::Field* number = table->findField(u"_FLD" + numberField);
                CHECK(number != nullptr);
                if (number != nullptr) {
                    CHECK_EQ(number->length, 10u);
                    CHECK_EQ(number->precision, 2u);
                }
                CHECK(table->findField(u"_FLD" + referenceField + u"RREF") != nullptr);
            }
        }
    }
    {
        // Правка: имя, синоним и смена типа перестраивают поле и шаблон.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentAttributeUpdate rename;
        rename.document = u"Заказ";
        rename.name = u"Комментарий";
        rename.newName = u"Примечание";
        rename.synonym = u"Примечание документа";
        v8::metadata::AttributeResult result;
        CHECK(v8::metadata::updateDocumentAttribute(*editor, rename, &result, &error));
        CHECK_EQ(result.name, u"Примечание");
        v8::metadata::DocumentAttributeUpdate retype;
        retype.document = u"Заказ";
        retype.name = u"Сумма";
        retype.kind = v8::metadata::AttributeKind::String;
        retype.length = 15;
        CHECK(v8::metadata::updateDocumentAttribute(*editor, retype, &result, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listDocumentAttributes(file.path(), u"Заказ", &attributes, &error));
    CHECK_EQ(attributes.size(), 3u);
    if (attributes.size() == 3u) {
        CHECK_EQ(attributes[0].name, u"Примечание");
        CHECK_EQ(attributes[0].synonym, u"Примечание документа");
        CHECK_EQ(attributes[1].kind, v8::metadata::AttributeKind::String);
        CHECK_EQ(attributes[1].length, 15u);
    }
    CHECK(readConfigText(file.path(), orderUuid, &descriptor, &error));
    CHECK(descriptor.find(u"},\"Примечание\"") != std::u16string::npos);
    CHECK(descriptor.find(u"},\"Комментарий\"") == std::u16string::npos);
    CHECK(readSchema(&schema));
    CHECK(schema.find(u"{\"Fld" + numberField + u"\",0,\r\n{1,\r\n{\"S\",2147483663,0,\"\",0}") !=
          std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table = database->findTable(u"_Document" + orderTable);
            CHECK(table != nullptr);
            if (table != nullptr) {
                const v8::storage::Field* number = table->findField(u"_FLD" + numberField);
                CHECK(number != nullptr);
                if (number != nullptr) {
                    CHECK_EQ(number->length, 15u);
                }
            }
        }
    }
    {
        // Удаление убирает поле и запись схемы; строка DBNames остаётся.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeDocumentAttribute(*editor, u"Заказ", u"СсылкаНаОплату",
                                                    &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listDocumentAttributes(file.path(), u"Заказ", &attributes, &error));
    CHECK_EQ(attributes.size(), 2u);
    CHECK(readSchema(&schema));
    CHECK(schema.find(u"{\"Fld" + referenceField + u"\",0,") == std::u16string::npos);
    CHECK(readDbNames(&dbNames));
    CHECK(dbNames.find(u"{" + referenceUuid + u",\"Fld\"," + referenceField + u"}") !=
          std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table = database->findTable(u"_Document" + orderTable);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK(table->findField(u"_FLD" + referenceField + u"RREF") == nullptr);
                CHECK_EQ(table->fields().size(), 8u);
            }
        }
    }
    {
        // Повторное удаление и несуществующий реквизит — понятные ошибки.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(!v8::metadata::removeDocumentAttribute(*editor, u"Заказ", u"СсылкаНаОплату",
                                                     &error));
        CHECK(error.find(u"нет реквизита") != std::u16string::npos);
        editor->discard();
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
}

V8_TEST(metadata_document_tabulars_round_trip) {
    TempFile file("document_tabulars");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string orderUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        for (const std::u16string name : {u"Заказ", u"Оплата"}) {
            v8::metadata::ObjectDraft draft;
            draft.kind = u"Document";
            draft.name = name;
            v8::metadata::ObjectResult created;
            CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
            if (name == u"Заказ") {
                orderUuid = created.uuid;
            }
        }
        CHECK(editor->save(&error));
    }
    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };
    const auto counters = [](std::u16string_view text, std::uint64_t* outer,
                             std::uint64_t* inner) {
        *outer = 0;
        *inner = 0;
        const std::size_t first = text.find(u'{');
        if (first == std::u16string_view::npos) {
            return;
        }
        std::size_t pos = first + 1;
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            *outer = *outer * 10 + static_cast<std::uint64_t>(text[pos] - u'0');
            ++pos;
        }
        const std::size_t second = text.find(u'{', pos);
        if (second == std::u16string_view::npos) {
            return;
        }
        pos = second + 1;
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            *inner = *inner * 10 + static_cast<std::uint64_t>(text[pos] - u'0');
            ++pos;
        }
    };

    std::u16string dbNames;
    CHECK(readDbNames(&dbNames));
    const std::u16string orderTable = numberAfter(dbNames, u"{" + orderUuid + u",\"Document\",");
    CHECK(!orderTable.empty());
    std::uint64_t outerBefore = 0;
    std::uint64_t innerBefore = 0;
    counters(dbNames, &outerBefore, &innerBefore);

    {
        // Документа нет — понятная ошибка, ничего не пишется.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentTabularSectionDraft draft;
        draft.document = u"НетТакого";
        draft.name = u"Товары";
        v8::metadata::DocumentTabularSectionInfo result;
        CHECK(!v8::metadata::addDocumentTabularSection(*editor, draft, &result, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);
        editor->discard();
    }

    std::u16string sectionUuid;
    std::u16string referenceUuid;
    std::u16string numberUuid;
    std::u16string textUuid;
    std::u16string sectionTableNumber;
    std::u16string lineNumber;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentTabularSectionDraft draft;
        draft.document = u"Заказ";
        draft.name = u"Товары";
        draft.synonym = u"Товары заказа";
        v8::metadata::DocumentAttributeDraft reference;
        reference.name = u"СсылкаНаОплату";
        reference.kind = v8::metadata::AttributeKind::Reference;
        reference.referenceName = u"Document.Оплата";
        draft.attributes.push_back(reference);
        v8::metadata::DocumentAttributeDraft price;
        price.name = u"Цена";
        price.kind = v8::metadata::AttributeKind::Number;
        price.digits = 12;
        price.fraction = 2;
        draft.attributes.push_back(price);
        v8::metadata::DocumentAttributeDraft text;
        text.name = u"Наименование";
        text.kind = v8::metadata::AttributeKind::String;
        text.length = 30;
        draft.attributes.push_back(text);
        v8::metadata::DocumentTabularSectionInfo result;
        CHECK(v8::metadata::addDocumentTabularSection(*editor, draft, &result, &error));
        sectionUuid = result.uuid;
        CHECK_EQ(result.name, u"Товары");
        CHECK(result.tableNumber != 0);
        CHECK(result.lineNumber != 0);
        CHECK_EQ(result.tableName,
                 u"_Document" + orderTable + u"_VT" +
                     v8::base::fromUtf8(std::to_string(result.tableNumber)));
        CHECK_EQ(result.attributes.size(), 3u);
        if (result.attributes.size() == 3u) {
            referenceUuid = result.attributes[0].uuid;
            numberUuid = result.attributes[1].uuid;
            textUuid = result.attributes[2].uuid;
            CHECK_EQ(result.attributes[0].typeText, u"ДокументСсылка.Оплата");
            CHECK_EQ(result.attributes[1].digits, 12u);
            CHECK_EQ(result.attributes[2].length, 30u);
        }
        sectionTableNumber = v8::base::fromUtf8(std::to_string(result.tableNumber));
        lineNumber = v8::base::fromUtf8(std::to_string(result.lineNumber));

        // Имя ТЧ и имена реквизитов уникальны, стандартные имена строки ТЧ
        // («Ссылка», «НомерСтроки») зарезервированы, остальные обычные:
        // «Наименование» в ТЧ документа допустимо (замер 8.3.27).
        v8::metadata::DocumentTabularSectionDraft duplicate = draft;
        duplicate.attributes.clear();
        CHECK(!v8::metadata::addDocumentTabularSection(*editor, duplicate, &result, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
        v8::metadata::DocumentAttributeDraft reserved;
        reserved.name = u"Ссылка";
        v8::metadata::AttributeResult attributeResult;
        CHECK(!v8::metadata::addDocumentTabularAttribute(*editor, u"Заказ", u"Товары", reserved,
                                                         &attributeResult, &error));
        CHECK(error.find(u"зарезервировано") != std::u16string::npos);
        v8::metadata::DocumentAttributeDraft again;
        again.name = u"Цена";
        again.kind = v8::metadata::AttributeKind::Number;
        CHECK(!v8::metadata::addDocumentTabularAttribute(*editor, u"Заказ", u"Товары", again,
                                                         &attributeResult, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
        v8::metadata::DocumentAttributeDraft badReference;
        badReference.name = u"Плохая";
        badReference.kind = v8::metadata::AttributeKind::Reference;
        badReference.referenceName = u"Document.НетТакого";
        CHECK(!v8::metadata::addDocumentTabularAttribute(*editor, u"Заказ", u"Товары",
                                                         badReference, &attributeResult, &error));
        CHECK(!error.empty());
        CHECK(editor->save(&error));
    }

    std::vector<v8::metadata::DocumentTabularSectionInfo> sections;
    CHECK(v8::metadata::listDocumentTabularSections(file.path(), u"Заказ", &sections, &error));
    CHECK_EQ(sections.size(), 1u);
    if (sections.size() == 1u) {
        CHECK_EQ(sections[0].name, u"Товары");
        CHECK_EQ(sections[0].tableNumber, static_cast<std::uint32_t>(std::stoul(
                                              v8::base::toUtf8(sectionTableNumber))));
        CHECK_EQ(sections[0].attributes.size(), 3u);
        if (sections[0].attributes.size() == 3u) {
            CHECK_EQ(sections[0].attributes[1].kind, v8::metadata::AttributeKind::Number);
            CHECK_EQ(sections[0].attributes[1].digits, 12u);
            CHECK_EQ(sections[0].attributes[1].fraction, 2u);
            CHECK_EQ(sections[0].attributes[2].kind, v8::metadata::AttributeKind::String);
            CHECK_EQ(sections[0].attributes[2].length, 30u);
        }
    }

    // Описатель: своя коллекция `21c53e09`, элемент `{2,{11,…},5}`, реквизиты
    // строки `888744e1` с шаблонами типов.
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), orderUuid, &descriptor, &error));
    CHECK(descriptor.find(u"{21c53e09-8950-4b5e-a6a0-1054f1bbc274,1,") != std::u16string::npos);
    CHECK(descriptor.find(u"{\r\n{2,\r\n{11,") != std::u16string::npos);
    CHECK(descriptor.find(u"{888744e1-b616-11d4-9436-004095e12fc7,3,") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + sectionUuid + u"},\"Товары\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\",\r\n{\"N\",12,2,0}\r\n}") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\",\r\n{\"S\",30,1}\r\n}") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\",\r\n{\"#\",") != std::u16string::npos);
    CHECK_EQ(descriptor.find(u"@"), std::u16string::npos);

    std::u16string schema;
    CHECK(readSchema(&schema));
    std::u16string referenceField;
    std::u16string numberField;
    std::u16string textField;
    CHECK(readDbNames(&dbNames));
    CHECK_EQ(numberAfter(dbNames, u"{" + sectionUuid + u",\"VT\","), sectionTableNumber);
    CHECK_EQ(numberAfter(dbNames, u"{" + sectionUuid + u",\"LineNo\","), lineNumber);
    referenceField = numberAfter(dbNames, u"{" + referenceUuid + u",\"Fld\",");
    numberField = numberAfter(dbNames, u"{" + numberUuid + u",\"Fld\",");
    textField = numberAfter(dbNames, u"{" + textUuid + u",\"Fld\",");
    CHECK(!referenceField.empty());
    CHECK(!numberField.empty());
    CHECK(!textField.empty());
    {
        std::uint64_t outerAfter = 0;
        std::uint64_t innerAfter = 0;
        counters(dbNames, &outerAfter, &innerAfter);
        // `VT`, `LineNo` и три поля реквизитов: счётчики растут на пять.
        CHECK_EQ(outerAfter, outerBefore + 5);
        CHECK_EQ(innerAfter, innerBefore + 5);
    }
    // Схема: таблица ТЧ с владельцем-документом и полями реквизитов.
    CHECK(schema.find(u"{\"VT" + sectionTableNumber + u"\",\"I\",0,\"Document" + orderTable +
                      u"\",") != std::u16string::npos);
    CHECK(schema.find(u"{\"LineNo" + lineNumber + u"\",0,") != std::u16string::npos);
    CHECK(schema.find(u"{\"Fld" + referenceField + u"\",0,\r\n{1,\r\n{\"R\",0,0,\"Document") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"Fld" + numberField + u"\",0,\r\n{1,\r\n{\"N\",12,2,\"\",0}") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"Fld" + textField + u"\",0,\r\n{1,\r\n{\"S\",2147483678,0,\"\",0}") !=
          std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table =
                database->findTable(u"_Document" + orderTable + u"_VT" + sectionTableNumber);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK_EQ(table->fields().size(), 6u);
                CHECK_EQ(table->indexes().size(), 1u);
                CHECK(table->findField(u"_DOCUMENT" + orderTable + u"_IDRREF") != nullptr);
                CHECK(table->findField(u"_KEYFIELD") != nullptr);
                CHECK(table->findField(u"_LINENO" + lineNumber) != nullptr);
                CHECK(table->findField(u"_FLD" + referenceField + u"RREF") != nullptr);
                const v8::storage::Field* number = table->findField(u"_FLD" + numberField);
                CHECK(number != nullptr);
                if (number != nullptr) {
                    CHECK_EQ(number->length, 12u);
                    CHECK_EQ(number->precision, 2u);
                }
                const v8::storage::Field* text = table->findField(u"_FLD" + textField);
                CHECK(text != nullptr);
                if (text != nullptr) {
                    CHECK_EQ(text->length, 30u);
                }
            }
        }
    }

    std::u16string commentUuid;
    {
        // Реквизиты строки: добавление, переименование, смена типа и удаление.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentAttributeDraft draft;
        draft.name = u"Комментарий";
        draft.kind = v8::metadata::AttributeKind::String;
        draft.length = 20;
        v8::metadata::AttributeResult result;
        CHECK(v8::metadata::addDocumentTabularAttribute(*editor, u"Заказ", u"Товары", draft,
                                                        &result, &error));
        commentUuid = result.uuid;
        v8::metadata::DocumentAttributeUpdate rename;
        rename.name = u"Цена";
        rename.newName = u"Стоимость";
        CHECK(v8::metadata::updateDocumentTabularAttribute(*editor, u"Заказ", u"Товары", rename,
                                                           &result, &error));
        CHECK_EQ(result.name, u"Стоимость");
        v8::metadata::DocumentAttributeUpdate retype;
        retype.name = u"Наименование";
        retype.length = 40;
        CHECK(v8::metadata::updateDocumentTabularAttribute(*editor, u"Заказ", u"Товары", retype,
                                                           &result, &error));
        CHECK_EQ(result.length, 40u);
        CHECK(v8::metadata::removeDocumentTabularAttribute(*editor, u"Заказ", u"Товары",
                                                           u"СсылкаНаОплату", &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listDocumentTabularSections(file.path(), u"Заказ", &sections, &error));
    CHECK_EQ(sections.size(), 1u);
    if (sections.size() == 1u) {
        CHECK_EQ(sections[0].attributes.size(), 3u);
        if (sections[0].attributes.size() == 3u) {
            CHECK_EQ(sections[0].attributes[0].name, u"Стоимость");
            CHECK_EQ(sections[0].attributes[1].kind, v8::metadata::AttributeKind::String);
            CHECK_EQ(sections[0].attributes[1].length, 40u);
            CHECK_EQ(sections[0].attributes[2].name, u"Комментарий");
        }
    }
    CHECK(readSchema(&schema));
    CHECK(schema.find(u"{\"Fld" + referenceField + u"\",0,") == std::u16string::npos);
    CHECK(schema.find(u"{\"Fld" + textField + u"\",0,\r\n{1,\r\n{\"S\",2147483688,0,\"\",0}") !=
          std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table =
                database->findTable(u"_Document" + orderTable + u"_VT" + sectionTableNumber);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK(table->findField(u"_FLD" + referenceField + u"RREF") == nullptr);
                const v8::storage::Field* text = table->findField(u"_FLD" + textField);
                CHECK(text != nullptr);
                if (text != nullptr) {
                    CHECK_EQ(text->length, 40u);
                }
                CHECK(table->findField(u"_FLD" + numberField) != nullptr);
            }
        }
    }
    CHECK(readDbNames(&dbNames));
    const std::u16string commentField = numberAfter(dbNames, u"{" + commentUuid + u",\"Fld\",");
    CHECK(!commentField.empty());
    // Строка `DBNames` удалённого реквизита остаётся — как у справочника.
    CHECK(dbNames.find(u"{" + referenceUuid + u",\"Fld\"," + referenceField + u"}") !=
          std::u16string::npos);

    {
        // Удаление ТЧ: элемент уходит из описателя, таблица остаётся в базе.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeDocumentTabularSection(*editor, u"Заказ", u"Товары", &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listDocumentTabularSections(file.path(), u"Заказ", &sections, &error));
    CHECK(sections.empty());
    CHECK(readConfigText(file.path(), orderUuid, &descriptor, &error));
    CHECK(descriptor.find(u"{21c53e09-8950-4b5e-a6a0-1054f1bbc274,0") != std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            CHECK(database->findTable(u"_Document" + orderTable + u"_VT" + sectionTableNumber) !=
                  nullptr);
        }
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
}

V8_TEST(metadata_document_forms_round_trip) {
    TempFile file("document_forms");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string documentUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"Document";
        draft.name = u"Заказ";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        documentUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    std::u16string formUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentFormDraft form;
        form.document = u"Заказ";
        form.name = u"ФормаДокумента";
        form.synonym = u"Форма документа";
        CHECK(v8::metadata::addDocumentForm(*editor, form, &formUuid, &error));
        CHECK(!formUuid.empty());
        CHECK(editor->save(&error));
    }
    // Форма документа применяется нативно: CONFIGSAVE не остаётся.
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::size_t liveRows = 0;
        if (staged != nullptr) {
            for (std::uint32_t record = 0; record < staged->recordCount(); ++record) {
                v8::storage::Record row;
                if (staged->readRecord(record, row, &error) && !row.deleted) {
                    ++liveRows;
                }
            }
        }
        CHECK_EQ(liveRows, 0u);
    }
    std::vector<v8::metadata::DocumentFormInfo> forms;
    CHECK(v8::metadata::listDocumentForms(file.path(), u"Заказ", &forms, &error));
    CHECK_EQ(forms.size(), 1u);
    if (!forms.empty()) {
        CHECK_EQ(forms.front().uuid, formUuid);
        CHECK_EQ(forms.front().name, u"ФормаДокумента");
        CHECK_EQ(forms.front().synonym, u"Форма документа");
    }
    // Читатель видит форму в разделе «Формы» документа, как конфигуратор.
    {
        const std::unique_ptr<v8::metadata::cf::Reader> reader =
            v8::metadata::cf::Reader::open(file.path(), &error);
        CHECK(reader != nullptr);
        if (reader != nullptr) {
            const v8::metadata::cf::Section* formsSection = nullptr;
            for (const v8::metadata::cf::Category& category : reader->configuration().categories) {
                for (const v8::metadata::cf::Object& object : category.objects) {
                    if (object.typeTitle == u"Документ" && object.name == u"Заказ") {
                        CHECK(reader->loadSections(
                            const_cast<v8::metadata::cf::Object&>(object)));
                        formsSection = object.section(v8::metadata::cf::SectionKind::Forms);
                    }
                }
            }
            CHECK(formsSection != nullptr);
            if (formsSection != nullptr) {
                CHECK_EQ(formsSection->entries.size(), 1u);
                if (!formsSection->entries.empty()) {
                    CHECK_EQ(formsSection->entries.front().name, u"ФормаДокумента");
                    CHECK_EQ(formsSection->entries.front().guid, formUuid);
                }
            }
        }
    }
    // Payload пустой формы ссылается на тип объекта документа, а не справочника.
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* applied = database->findTable(u"CONFIG");
        CHECK(applied != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*applied, rows, &error));
        std::string documentTypeUuid;
        std::string payload;
        for (const FileRecord& row : rows) {
            if (row.name == documentUuid) {
                const std::string text = textOf(row);
                const std::size_t header = text.find("{40,");
                if (header != std::string::npos) {
                    const std::size_t start = header + 4;
                    const std::size_t end = text.find(',', start);
                    if (end != std::string::npos) {
                        documentTypeUuid = text.substr(start, end - start);
                    }
                }
            }
            if (row.name == formUuid + u".0") {
                payload = textOf(row);
            }
        }
        CHECK(!documentTypeUuid.empty());
        CHECK(!payload.empty());
        CHECK(payload.find(documentTypeUuid) != std::string::npos);
        CHECK(payload.find("9ac570f7-a1fd-4cc0-a0b3-2fd32b08bb90") == std::string::npos);
    }
    // Переименование правит описатель формы и не трогает payload.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentFormUpdate update;
        update.document = u"Заказ";
        update.name = u"ФормаДокумента";
        update.newName = u"ФормаЗаказа";
        update.synonym = u"Форма заказа";
        CHECK(v8::metadata::updateDocumentForm(*editor, update, &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listDocumentForms(file.path(), u"Заказ", &forms, &error));
    CHECK_EQ(forms.size(), 1u);
    if (!forms.empty()) {
        CHECK_EQ(forms.front().name, u"ФормаЗаказа");
        CHECK_EQ(forms.front().synonym, u"Форма заказа");
    }
    // Форма-образец берётся у того же документа: payload копируется целиком.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentFormDraft copy;
        copy.document = u"Заказ";
        copy.name = u"ФормаКопия";
        copy.sourceForm = u"ФормаЗаказа";
        std::u16string copyUuid;
        CHECK(v8::metadata::addDocumentForm(*editor, copy, &copyUuid, &error));
        CHECK(!copyUuid.empty());
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listDocumentForms(file.path(), u"Заказ", &forms, &error));
    CHECK_EQ(forms.size(), 2u);
    // Удаление убирает форму из списка и файлы из конфигурации.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeDocumentForm(*editor, u"Заказ", u"ФормаЗаказа", &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listDocumentForms(file.path(), u"Заказ", &forms, &error));
    CHECK_EQ(forms.size(), 1u);
    if (!forms.empty()) {
        CHECK_EQ(forms.front().name, u"ФормаКопия");
    }
}

V8_TEST(metadata_document_form_add_field) {
    // Поля формы документа: владелец формы ищется по имени среди документов,
    // реквизит — в коллекции реквизитов документа, стандартные реквизиты
    // получают коды платформы (-2 номер, -3 дата), как у формы справочника.
    TempFile file("document_form_add_field");
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    std::u16string error;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string formUuid;
    std::u16string attributeUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft document;
        document.kind = u"Document";
        document.name = u"Заказ";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, document, &created, &error));
        v8::metadata::DocumentAttributeDraft attribute;
        attribute.document = u"Заказ";
        attribute.name = u"Реквизит1";
        attribute.kind = v8::metadata::AttributeKind::String;
        attribute.length = 20;
        v8::metadata::AttributeResult attributeResult;
        CHECK(v8::metadata::addDocumentAttribute(*editor, attribute, &attributeResult, &error));
        attributeUuid = attributeResult.uuid;
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentFormDraft form;
        form.document = u"Заказ";
        form.name = u"ФормаДокумента";
        CHECK(v8::metadata::addDocumentForm(*editor, form, &formUuid, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::FormFieldDraft field;
        field.catalog = u"Заказ";
        field.form = u"ФормаДокумента";
        field.name = u"ПолеРеквизит1";
        field.attribute = u"Реквизит1";
        field.title = u"Поле реквизит 1";
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::addFormField(*editor, field, &result, &error));
        CHECK_EQ(result.uuid, formUuid);
        v8::metadata::FormFieldDraft number = field;
        number.name = u"ПолеНомер";
        number.attribute = u"Номер";
        CHECK(v8::metadata::addFormField(*editor, number, &result, &error));
        v8::metadata::FormFieldDraft date = field;
        date.name = u"ПолеДата";
        date.attribute = u"Дата";
        CHECK(v8::metadata::addFormField(*editor, date, &result, &error));
        v8::metadata::FormFieldDraft posted = field;
        posted.name = u"ПолеПроведен";
        posted.attribute = u"Проведен";
        CHECK(v8::metadata::addFormField(*editor, posted, &result, &error));
        v8::metadata::FormFieldDraft marked = field;
        marked.name = u"ПолеПометка";
        marked.attribute = u"ПометкаУдаления";
        CHECK(v8::metadata::addFormField(*editor, marked, &result, &error));
        // Реквизита документа нет — понятная ошибка, ничего не пишется.
        v8::metadata::FormFieldDraft unknown = field;
        unknown.name = u"ПолеБезРеквизита";
        unknown.attribute = u"НетТакого";
        CHECK(!v8::metadata::addFormField(*editor, unknown, &result, &error));
        CHECK(error.find(u"не найден у документа") != std::u16string::npos);
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        if (staged == nullptr) {
            return;
        }
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        std::string text;
        for (const FileRecord& row : rows) {
            if (row.name == formUuid + u".0") {
                text = textOf(row);
            }
        }
        CHECK(!text.empty());
        CHECK(text.find("\"ПолеРеквизит1\"") != std::string::npos);
        CHECK(text.find("\"Поле реквизит 1\"") != std::string::npos);
        CHECK(text.find("{0," + v8::base::toUtf8(attributeUuid) + "}") != std::string::npos);
        CHECK(text.find("{-2}") != std::string::npos);
        CHECK(text.find("{-3}") != std::string::npos);
        // ПометкаУдаления — -4, Проведен — -7 (замер 8.3.27 по форме УТ).
        CHECK(text.find("{-4}") != std::string::npos);
        CHECK(text.find("{-7}") != std::string::npos);
        CHECK(text.find("\"ПолеБезРеквизита\"") == std::string::npos);
    }
    // Применение без платформы переносит форму с полями в CONFIG и очищает
    // неприменённую конфигурацию — как у формы документа (ADR-0165).
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ApplyResult applied;
        CHECK(v8::metadata::applyStagedConfiguration(*editor, &applied, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* appliedTable = database->findTable(u"CONFIG");
        CHECK(appliedTable != nullptr);
        if (appliedTable == nullptr) {
            return;
        }
        std::vector<FileRecord> rows;
        CHECK(readFiles(*appliedTable, rows, &error));
        std::string text;
        for (const FileRecord& row : rows) {
            if (row.name == formUuid + u".0") {
                text = textOf(row);
            }
        }
        CHECK(text.find("\"ПолеРеквизит1\"") != std::string::npos);
        CHECK(text.find("{-3}") != std::string::npos);
    }
}

V8_TEST(metadata_document_journal_columns_round_trip) {
    TempFile file("document_journal_columns");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string orderUuid;
    std::u16string paymentUuid;
    std::u16string journalUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult created;
        v8::metadata::ObjectDraft contractor;
        contractor.kind = u"Document";
        contractor.name = u"Контрагент";
        CHECK(v8::metadata::addObject(*editor, contractor, &created, &error));
        for (const auto& [name, target] :
             {std::pair<std::u16string, std::u16string*>(u"Заказ", &orderUuid),
              std::pair<std::u16string, std::u16string*>(u"Оплата", &paymentUuid)}) {
            v8::metadata::ObjectDraft draft;
            draft.kind = u"Document";
            draft.name = name;
            CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
            *target = created.uuid;
        }
        for (const std::u16string name : {u"Заказ", u"Оплата"}) {
            v8::metadata::AttributeResult attribute;
            v8::metadata::DocumentAttributeDraft draft;
            draft.document = name;
            draft.name = u"Покупатель";
            draft.kind = v8::metadata::AttributeKind::Reference;
            draft.referenceName = u"Document.Контрагент";
            CHECK(v8::metadata::addDocumentAttribute(*editor, draft, &attribute, &error));
        }
        v8::metadata::AttributeResult attribute;
        v8::metadata::DocumentAttributeDraft sum;
        sum.document = u"Заказ";
        sum.name = u"Сумма";
        sum.kind = v8::metadata::AttributeKind::Number;
        sum.digits = 10;
        sum.fraction = 2;
        CHECK(v8::metadata::addDocumentAttribute(*editor, sum, &attribute, &error));
        v8::metadata::ObjectDraft journal;
        journal.kind = u"DocumentJournal";
        journal.name = u"ЖурналПродаж";
        journal.properties.emplace_back(u"DOCUMENTS", u"Document.Заказ;Document.Оплата");
        CHECK(v8::metadata::addObject(*editor, journal, &created, &error));
        journalUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };

    std::u16string dbNames;
    CHECK(readDbNames(&dbNames));
    const std::u16string journalTable =
        numberAfter(dbNames, u"{" + journalUuid + u",\"DocumentJournal\",");
    CHECK(!journalTable.empty());

    std::u16string columnUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        // Журнала нет — понятная ошибка.
        v8::metadata::DocumentJournalColumnDraft missing;
        missing.journal = u"НетТакого";
        missing.name = u"Покупатель";
        missing.references = {u"Document.Заказ.Attribute.Покупатель"};
        v8::metadata::DocumentJournalColumnInfo result;
        CHECK(!v8::metadata::addDocumentJournalColumn(*editor, missing, &result, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);

        // Документ не зарегистрирован в журнале — графа отклоняется.
        v8::metadata::DocumentJournalColumnDraft foreign;
        foreign.journal = u"ЖурналПродаж";
        foreign.name = u"Склад";
        foreign.references = {u"Document.НетТакого.Attribute.Склад"};
        CHECK(!v8::metadata::addDocumentJournalColumn(*editor, foreign, &result, &error));
        CHECK(error.find(u"не найден") != std::u16string::npos);

        v8::metadata::DocumentJournalColumnDraft draft;
        draft.journal = u"ЖурналПродаж";
        draft.name = u"Покупатель";
        draft.synonym = u"Покупатель документа";
        draft.references = {u"Document.Заказ.Attribute.Покупатель",
                            u"Document.Оплата.Attribute.Покупатель"};
        CHECK(v8::metadata::addDocumentJournalColumn(*editor, draft, &result, &error));
        columnUuid = result.uuid;
        CHECK_EQ(result.name, u"Покупатель");
        CHECK_EQ(result.references.size(), 2u);
        if (result.references.size() == 2u) {
            CHECK_EQ(result.references[0], u"Document.Заказ.Attribute.Покупатель");
            CHECK_EQ(result.references[1], u"Document.Оплата.Attribute.Покупатель");
        }
        // Повтор имени и незарегистрированный документ отклоняются.
        CHECK(!v8::metadata::addDocumentJournalColumn(*editor, draft, &result, &error));
        CHECK(error.find(u"уже есть") != std::u16string::npos);
        v8::metadata::DocumentJournalColumnDraft badPath;
        badPath.journal = u"ЖурналПродаж";
        badPath.name = u"ПлохаяСсылка";
        badPath.references = {u"Заказ.Покупатель"};
        CHECK(!v8::metadata::addDocumentJournalColumn(*editor, badPath, &result, &error));
        CHECK(error.find(u"Document.<имя>.Attribute.<имя>") != std::u16string::npos);
        CHECK(editor->save(&error));
    }

    std::vector<v8::metadata::DocumentJournalColumnInfo> columns;
    CHECK(v8::metadata::listDocumentJournalColumns(file.path(), u"ЖурналПродаж", &columns, &error));
    CHECK_EQ(columns.size(), 1u);
    if (columns.size() == 1u) {
        CHECK_EQ(columns[0].name, u"Покупатель");
        CHECK_EQ(columns[0].synonym, u"Покупатель документа");
        CHECK(!columns[0].indexed);
        CHECK_EQ(columns[0].references.size(), 2u);
    }
    std::u16string descriptor;
    CHECK(readConfigText(file.path(), journalUuid, &descriptor, &error));
    CHECK(descriptor.find(u"{5aee69df-0513-4c6c-9815-103102471712,1,") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,0," + columnUuid + u"},\"Покупатель\"") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"#\",157fa490-4ce9-11d4-9415-008048da11f9,") != std::u16string::npos);

    std::u16string schema;
    CHECK(readSchema(&schema));
    CHECK(readDbNames(&dbNames));
    const std::u16string columnField = numberAfter(dbNames, u"{" + columnUuid + u",\"Fld\",");
    CHECK(!columnField.empty());
    CHECK(schema.find(u"{\"Fld" + columnField + u"\",0,\r\n{1,\r\n{\"R\",0,0,\"Document") !=
          std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table =
                database->findTable(u"_DocumentJournal" + journalTable);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK(table->findField(u"_FLD" + columnField + u"RREF") != nullptr);
            }
        }
    }

    {
        // Переименование и смена синонима — без перестройки поля.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::DocumentJournalColumnUpdate update;
        update.journal = u"ЖурналПродаж";
        update.name = u"Покупатель";
        update.newName = u"Контрагент";
        update.synonym = u"Контрагент";
        v8::metadata::DocumentJournalColumnInfo result;
        CHECK(v8::metadata::updateDocumentJournalColumn(*editor, update, &result, &error));
        CHECK_EQ(result.name, u"Контрагент");
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listDocumentJournalColumns(file.path(), u"ЖурналПродаж", &columns, &error));
    CHECK_EQ(columns.size(), 1u);
    if (columns.size() == 1u) {
        CHECK_EQ(columns[0].name, u"Контрагент");
    }

    {
        // Удаление графы: поле уходит из таблицы и схемы, строка DBNames остаётся.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeDocumentJournalColumn(*editor, u"ЖурналПродаж", u"Контрагент",
                                                        &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::listDocumentJournalColumns(file.path(), u"ЖурналПродаж", &columns, &error));
    CHECK(columns.empty());
    CHECK(readSchema(&schema));
    CHECK(schema.find(u"{\"Fld" + columnField + u"\",") == std::u16string::npos);
    CHECK(readDbNames(&dbNames));
    CHECK(dbNames.find(u"{" + columnUuid + u",\"Fld\"," + columnField + u"}") !=
          std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* table =
                database->findTable(u"_DocumentJournal" + journalTable);
            CHECK(table != nullptr);
            if (table != nullptr) {
                CHECK(table->findField(u"_FLD" + columnField + u"RREF") == nullptr);
            }
        }
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
}

V8_TEST(metadata_accumulation_register_round_trip) {
    TempFile file("accumulation_register");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string registerUuid;
    std::u16string documentUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult created;
        v8::metadata::ObjectDraft document;
        document.kind = u"Document";
        document.name = u"Регистратор";
        CHECK(v8::metadata::addObject(*editor, document, &created, &error));
        documentUuid = created.uuid;

        v8::metadata::ObjectDraft draft;
        draft.kind = u"AccumulationRegister";
        draft.name = u"НашНакопитель";
        draft.synonym = u"Наш накопитель";
        draft.recorder = u"Регистратор";
        v8::metadata::AccumulationRegisterFieldDraft dimension;
        dimension.kind = v8::metadata::InformationRegisterFieldKind::Dimension;
        dimension.name = u"Регистратор";
        dimension.attributeKind = v8::metadata::AttributeKind::Reference;
        dimension.referenceName = u"Document.Регистратор";
        v8::metadata::AccumulationRegisterFieldDraft resource;
        resource.kind = v8::metadata::InformationRegisterFieldKind::Resource;
        resource.name = u"Сумма";
        resource.attributeKind = v8::metadata::AttributeKind::Number;
        resource.digits = 10;
        resource.fraction = 2;
        draft.fields = {dimension, resource};
        draft.properties.emplace_back(u"REGISTERTYPE", u"0");
        draft.properties.emplace_back(u"STANDARDCOMMANDS", u"1");
        draft.properties.emplace_back(u"HELP", u"1");
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        registerUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    // Без ресурса и без документа-регистратора платформа регистр не принимает.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft empty;
        empty.kind = u"AccumulationRegister";
        empty.name = u"Пустой";
        empty.recorder = u"Регистратор";
        v8::metadata::ObjectResult result;
        CHECK(!v8::metadata::addObject(*editor, empty, &result, &error));
        CHECK(error.find(u"без ресурсов") != std::u16string::npos);

        v8::metadata::ObjectDraft noRecorder;
        noRecorder.kind = u"AccumulationRegister";
        noRecorder.name = u"БезРегистратора";
        v8::metadata::AccumulationRegisterFieldDraft resource;
        resource.kind = v8::metadata::InformationRegisterFieldKind::Resource;
        resource.name = u"Сумма";
        resource.attributeKind = v8::metadata::AttributeKind::Number;
        noRecorder.fields = {resource};
        CHECK(!v8::metadata::addObject(*editor, noRecorder, &result, &error));
        CHECK(error.find(u"регистратор") != std::u16string::npos);

        v8::metadata::ObjectDraft onlyDimensions;
        onlyDimensions.kind = u"AccumulationRegister";
        onlyDimensions.name = u"ТолькоИзмерения";
        onlyDimensions.recorder = u"Регистратор";
        v8::metadata::AccumulationRegisterFieldDraft dimension;
        dimension.kind = v8::metadata::InformationRegisterFieldKind::Dimension;
        dimension.name = u"Регистратор";
        dimension.attributeKind = v8::metadata::AttributeKind::Reference;
        dimension.referenceName = u"Document.Регистратор";
        onlyDimensions.fields = {dimension};
        CHECK(!v8::metadata::addObject(*editor, onlyDimensions, &result, &error));
        CHECK(error.find(u"без ресурсов") != std::u16string::npos);
    }

    v8::metadata::ObjectInfo info;
    std::u16string descriptor;
    CHECK(v8::metadata::readObject(file.path(), u"AccumulationRegister", u"НашНакопитель",
                                   &info, &error, &descriptor));
    CHECK_EQ(info.fields.size(), 2u);
    if (info.fields.size() == 2u) {
        CHECK(info.fields[0].kind ==
              v8::metadata::InformationRegisterFieldKind::Dimension);
        CHECK_EQ(info.fields[0].name, u"Регистратор");
        CHECK(info.fields[1].kind ==
              v8::metadata::InformationRegisterFieldKind::Resource);
        CHECK_EQ(info.fields[1].name, u"Сумма");
        CHECK_EQ(info.fields[1].typeText, u"Число(10,2)");
    }
    CHECK(descriptor.find(u"{b64d9a41-1642-11d6-a3c7-0050bae0a776,1,{{5,") !=
          std::u16string::npos);
    CHECK(descriptor.find(u"{b64d9a43-1642-11d6-a3c7-0050bae0a776,1,{{8,") !=
          std::u16string::npos);
    // Остатки: пять стандартных реквизитов, включая вид движения.
    CHECK(descriptor.find(u"{1,{1,5,{-9},") != std::u16string::npos);
    CHECK_EQ(info.properties.size(), 3u);
    // Документ получил ссылку на регистр в RegisterRecords.
    v8::metadata::ObjectInfo documentInfo;
    std::u16string documentText;
    CHECK(v8::metadata::readObject(file.path(), u"Document", u"Регистратор", &documentInfo,
                                   &error, &documentText));
    CHECK(documentText.find(u"{1," + registerUuid + u"}") != std::u16string::npos);

    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };

    std::u16string dbNames;
    CHECK(readDbNames(&dbNames));
    const std::u16string table = numberAfter(dbNames, u"{" + registerUuid + u",\"AccumRg\",");
    const std::u16string totals =
        numberAfter(dbNames, u"{" + registerUuid + u",\"AccumRgT\",");
    CHECK(!table.empty());
    CHECK(!totals.empty());
    std::u16string dimensionField;
    std::u16string resourceField;
    if (info.fields.size() == 2u) {
        dimensionField = numberAfter(dbNames, u"{" + info.fields[0].uuid + u",\"Fld\",");
        resourceField = numberAfter(dbNames, u"{" + info.fields[1].uuid + u",\"Fld\",");
        CHECK(!dimensionField.empty());
        CHECK(!resourceField.empty());
    }
    std::u16string schema;
    CHECK(readSchema(&schema));
    CHECK(schema.find(u"{\"AccumRg" + table + u"\",\"N\"," + table + u",\"\",") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"ByPeriod\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByRecorder\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"RecordKind\",0,") != std::u16string::npos);
    CHECK(schema.find(u"{\"AccumRgT" + totals + u"\",\"N\"," + totals + u",\"\",") !=
          std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* records = database->findTable(u"_AccumRg" + table);
            CHECK(records != nullptr);
            if (records != nullptr) {
                CHECK(records->findField(u"_PERIOD") != nullptr);
                CHECK(records->findField(u"_RECORDERRREF") != nullptr);
                CHECK(records->findField(u"_RECORDERTREF") == nullptr);
                CHECK(records->findField(u"_LINENO") != nullptr);
                CHECK(records->findField(u"_ACTIVE") != nullptr);
                CHECK(records->findField(u"_RECORDKIND") != nullptr);
                CHECK(records->findField(u"_FLD" + dimensionField + u"RREF") != nullptr);
                CHECK(records->findField(u"_FLD" + resourceField) != nullptr);
            }
            const v8::storage::Table* totalsTable =
                database->findTable(u"_AccumRgT" + totals);
            CHECK(totalsTable != nullptr);
            if (totalsTable != nullptr) {
                CHECK(totalsTable->findField(u"_SPLITTER") != nullptr);
            }
        }
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
    // Оборотный регистр: четыре стандартных реквизита и таблица `_AccumRgTn`.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft turnover;
        turnover.kind = u"AccumulationRegister";
        turnover.name = u"Обороты";
        turnover.recorder = u"Регистратор";
        v8::metadata::AccumulationRegisterFieldDraft resource;
        resource.kind = v8::metadata::InformationRegisterFieldKind::Resource;
        resource.name = u"Сумма";
        resource.attributeKind = v8::metadata::AttributeKind::Number;
        resource.digits = 15;
        resource.fraction = 2;
        turnover.fields = {resource};
        turnover.properties.emplace_back(u"REGISTERTYPE", u"1");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, turnover, &created, &error));
        CHECK(editor->save(&error));
    }
    v8::metadata::ObjectInfo turnoverInfo;
    std::u16string turnoverText;
    CHECK(v8::metadata::readObject(file.path(), u"AccumulationRegister", u"Обороты",
                                   &turnoverInfo, &error, &turnoverText));
    CHECK(turnoverText.find(u"{1,{1,4,{-5},") != std::u16string::npos);
    {
        std::u16string dbNamesAfter;
        CHECK(readDbNames(&dbNamesAfter));
        CHECK(dbNamesAfter.find(u",\"AccumRgTn\",") != std::u16string::npos);
    }
    // Правка свойств и переименование идут общим движком.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"AccumulationRegister";
        update.name = u"НашНакопитель";
        update.newName = u"Накопитель2";
        update.synonym = u"Новый накопитель";
        update.properties.emplace_back(u"STANDARDCOMMANDS", u"0");
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::updateObject(*editor, update, &result, &error));
        CHECK(editor->save(&error));
        // Смена вида регистра перестраивает таблицы — отклоняется.
        v8::metadata::ObjectUpdate kindUpdate;
        kindUpdate.kind = u"AccumulationRegister";
        kindUpdate.name = u"Накопитель2";
        kindUpdate.properties.emplace_back(u"REGISTERTYPE", u"1");
        CHECK(!v8::metadata::updateObject(*editor, kindUpdate, &result, &error));
        CHECK(error.find(u"вида регистра") != std::u16string::npos);
    }
    v8::metadata::ObjectInfo renamed;
    CHECK(v8::metadata::readObject(file.path(), u"AccumulationRegister", u"Накопитель2",
                                   &renamed, &error, &descriptor));
    CHECK(renamed.properties.size() == 3u);
    // Удаление убирает и ссылку из документа-регистратора.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"AccumulationRegister", u"Накопитель2",
                                         &error));
        CHECK(editor->save(&error));
    }
    CHECK(v8::metadata::readObject(file.path(), u"Document", u"Регистратор", &documentInfo,
                                   &error, &documentText));
    CHECK(documentText.find(u"{1," + registerUuid + u"}") == std::u16string::npos);
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
    std::vector<v8::metadata::ObjectInfo> registers;
    CHECK(v8::metadata::listObjects(file.path(), u"AccumulationRegister", &registers, &error));
    CHECK_EQ(registers.size(), 1u);  // остался только оборотный регистр
}

V8_TEST(metadata_information_register_round_trip) {
    TempFile file("information_register");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string registerUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult created;
        v8::metadata::ObjectDraft document;
        document.kind = u"Document";
        document.name = u"Контрагент";
        CHECK(v8::metadata::addObject(*editor, document, &created, &error));

        v8::metadata::ObjectDraft registerDraft;
        registerDraft.kind = u"InformationRegister";
        registerDraft.name = u"НашРегистр";
        registerDraft.synonym = u"Наш регистр";
        v8::metadata::InformationRegisterFieldDraft dimension;
        dimension.kind = v8::metadata::InformationRegisterFieldKind::Dimension;
        dimension.name = u"Контрагент";
        dimension.synonym = u"Контрагент";
        dimension.attributeKind = v8::metadata::AttributeKind::Reference;
        dimension.referenceName = u"Document.Контрагент";
        v8::metadata::InformationRegisterFieldDraft resource;
        resource.kind = v8::metadata::InformationRegisterFieldKind::Resource;
        resource.name = u"Сумма";
        resource.attributeKind = v8::metadata::AttributeKind::Number;
        resource.digits = 10;
        resource.fraction = 2;
        registerDraft.fields = {dimension, resource};
        registerDraft.properties.emplace_back(u"PERIODICITY", u"4");
        registerDraft.properties.emplace_back(u"STANDARDCOMMANDS", u"1");
        registerDraft.properties.emplace_back(u"MAINFILTER", u"1");
        CHECK(v8::metadata::addObject(*editor, registerDraft, &created, &error));
        registerUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    // Регистр без полей платформа не принимает — движок отклоняет.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft empty;
        empty.kind = u"InformationRegister";
        empty.name = u"Пустой";
        v8::metadata::ObjectResult result;
        CHECK(!v8::metadata::addObject(*editor, empty, &result, &error));
        CHECK(error.find(u"без измерений") != std::u16string::npos);
        v8::metadata::ObjectDraft onlyResource;
        onlyResource.kind = u"InformationRegister";
        onlyResource.name = u"ТолькоРесурс";
        v8::metadata::InformationRegisterFieldDraft resourceOnly;
        resourceOnly.kind = v8::metadata::InformationRegisterFieldKind::Resource;
        resourceOnly.name = u"Сумма";
        resourceOnly.attributeKind = v8::metadata::AttributeKind::Number;
        onlyResource.fields = {resourceOnly};
        CHECK(!v8::metadata::addObject(*editor, onlyResource, &result, &error));
        CHECK(error.find(u"без измерений") != std::u16string::npos);
    }

    v8::metadata::ObjectInfo info;
    std::u16string descriptor;
    CHECK(v8::metadata::readObject(file.path(), u"InformationRegister", u"НашРегистр", &info,
                                   &error, &descriptor));
    CHECK_EQ(info.fields.size(), 2u);
    if (info.fields.size() == 2u) {
        CHECK(info.fields[0].kind == v8::metadata::InformationRegisterFieldKind::Dimension);
        CHECK_EQ(info.fields[0].name, u"Контрагент");
        CHECK(info.fields[0].attributeKind == v8::metadata::AttributeKind::Reference);
        CHECK(info.fields[1].kind == v8::metadata::InformationRegisterFieldKind::Resource);
        CHECK_EQ(info.fields[1].name, u"Сумма");
        CHECK_EQ(info.fields[1].typeText, u"Число(10,2)");
    }
    CHECK(descriptor.find(u"{13134202-f60b-11d5-a3c7-0050bae0a776,1,{{8,") !=
          std::u16string::npos);
    CHECK(descriptor.find(u"{13134203-f60b-11d5-a3c7-0050bae0a776,1,{{10,") !=
          std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\",\r\n{\"#\",") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\",\r\n{\"N\",10,2,0}") != std::u16string::npos);
    CHECK_EQ(info.properties.size(), 4u);

    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };

    std::u16string dbNames;
    CHECK(readDbNames(&dbNames));
    const std::u16string table = numberAfter(dbNames, u"{" + registerUuid + u",\"InfoRg\",");
    CHECK(!table.empty());
    std::u16string dimensionField;
    std::u16string resourceField;
    if (info.fields.size() == 2u) {
        dimensionField = numberAfter(dbNames, u"{" + info.fields[0].uuid + u",\"Fld\",");
        resourceField = numberAfter(dbNames, u"{" + info.fields[1].uuid + u",\"Fld\",");
        CHECK(!dimensionField.empty());
        CHECK(!resourceField.empty());
    }
    std::u16string schema;
    CHECK(readSchema(&schema));
    CHECK(schema.find(u"{\"InfoRg" + table + u"\",\"N\"," + table + u",\"\",") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"ByPeriod\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByDims\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"Fld" + dimensionField + u"\",0,\r\n{1,\r\n{\"R\",0,0,") !=
          std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* registerTable =
                database->findTable(u"_InfoRg" + table);
            CHECK(registerTable != nullptr);
            if (registerTable != nullptr) {
                CHECK(registerTable->findField(u"_PERIOD") != nullptr);
                CHECK(registerTable->findField(u"_FLD" + dimensionField + u"RREF") != nullptr);
                CHECK(registerTable->findField(u"_FLD" + resourceField) != nullptr);
            }
        }
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
    // Удаление — общий движок: описатель и запись списка уходят, таблица
    // остаётся, как у платформы.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::removeObject(*editor, u"InformationRegister", u"НашРегистр", &error));
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::ObjectInfo> registers;
    CHECK(v8::metadata::listObjects(file.path(), u"InformationRegister", &registers, &error));
    CHECK(registers.empty());
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            CHECK(database->findTable(u"_InfoRg" + table) != nullptr);
        }
    }
}

V8_TEST(metadata_chart_of_accounts_round_trip) {
    TempFile file("chart_of_accounts");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string planUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"ChartOfAccounts";
        draft.name = u"НашПлан";
        draft.synonym = u"Наш план счетов";
        draft.comment = u"План для теста";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        planUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    v8::metadata::ObjectInfo info;
    std::u16string descriptor;
    CHECK(v8::metadata::readObject(file.path(), u"ChartOfAccounts", u"НашПлан", &info, &error,
                                   &descriptor));
    CHECK_EQ(info.name, u"НашПлан");
    CHECK_EQ(info.synonym, u"Наш план счетов");
    CHECK_EQ(info.comment, u"План для теста");
    CHECK(info.properties.empty());
    // Заголовок плана — семь пар TypeId/ValueId, заполнители подставлены.
    // Переводы строк в шаблоне зависят от компилятора (MSVC сводит CRLF к LF),
    // поэтому проверяется структура, а не конкретный перевод строки.
    CHECK(descriptor.rfind(u"{1,", 0) == 0);
    CHECK(descriptor.find(u"{32,") != std::u16string::npos);
    CHECK(descriptor.find(u"@UUID@") == std::u16string::npos);
    CHECK(descriptor.find(u"@NAME@") == std::u16string::npos);
    CHECK(descriptor.find(u"@ATTRMAP") == std::u16string::npos);
    CHECK(descriptor.find(u"\"НашПлан\"") != std::u16string::npos);
    // Блок стандартных реквизитов: десять реквизитов, начинается с «Порядка».
    CHECK(descriptor.find(u"{1,10,") != std::u16string::npos);
    CHECK(descriptor.find(u"{-28},") != std::u16string::npos);
    CHECK_EQ(planUuid.size(), 36u);

    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };

    std::u16string dbNames;
    CHECK(readDbNames(&dbNames));
    const std::u16string table = numberAfter(dbNames, u"{" + planUuid + u",\"Acc\",");
    CHECK(!table.empty());
    std::u16string schema;
    CHECK(readSchema(&schema));
    CHECK(schema.find(u"{\"Acc" + table + u"\",\"N\"," + table + u",\"\",") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"ByPredefinedIDNotUniq\",0,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByCode\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByParentOrder\",1,") != std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* accounts = database->findTable(u"_Acc" + table);
            CHECK(accounts != nullptr);
            if (accounts != nullptr) {
                CHECK(accounts->findField(u"_IDRREF") != nullptr);
                CHECK(accounts->findField(u"_VERSION") != nullptr);
                CHECK(accounts->findField(u"_MARKED") != nullptr);
                CHECK(accounts->findField(u"_PREDEFINEDID") != nullptr);
                CHECK(accounts->findField(u"_PARENTIDRREF") != nullptr);
                CHECK(accounts->findField(u"_CODE") != nullptr);
                CHECK(accounts->findField(u"_DESCRIPTION") != nullptr);
                CHECK(accounts->findField(u"_ORDERFIELD") != nullptr);
                CHECK(accounts->findField(u"_KIND") != nullptr);
                CHECK(accounts->findField(u"_OFFBALANCE") != nullptr);
            }
        }
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
    // Переименование и правка синонима идут общим движком.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"ChartOfAccounts";
        update.name = u"НашПлан";
        update.newName = u"План2";
        update.synonym = u"План счетов 2";
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::updateObject(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    v8::metadata::ObjectInfo renamed;
    CHECK(v8::metadata::readObject(file.path(), u"ChartOfAccounts", u"План2", &renamed, &error,
                                   &descriptor));
    CHECK_EQ(renamed.synonym, u"План счетов 2");
    // Удаление убирает описатель, таблица остаётся, как у платформы.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"ChartOfAccounts", u"План2", &error));
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::ObjectInfo> plans;
    CHECK(v8::metadata::listObjects(file.path(), u"ChartOfAccounts", &plans, &error));
    CHECK(plans.empty());
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            CHECK(database->findTable(u"_Acc" + table) != nullptr);
        }
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
}

/// План видов характеристик: создание, чтение свойств, описатель, таблица
/// `_Chrc<NN>` и удаление без платформы (ADR-0123).
V8_TEST(metadata_chart_of_characteristic_types_round_trip) {
    TempFile file("chart_of_characteristic_types");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string planUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectDraft draft;
        draft.kind = u"ChartOfCharacteristicTypes";
        draft.name = u"ВидыСубконто";
        draft.synonym = u"Виды субконто";
        draft.comment = u"План для теста";
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, draft, &created, &error));
        planUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    v8::metadata::ObjectInfo info;
    std::u16string descriptor;
    CHECK(v8::metadata::readObject(file.path(), u"ChartOfCharacteristicTypes", u"ВидыСубконто",
                                   &info, &error, &descriptor));
    CHECK_EQ(info.name, u"ВидыСубконто");
    CHECK_EQ(info.synonym, u"Виды субконто");
    CHECK_EQ(info.comment, u"План для теста");
    const auto propertyOf = [](const v8::metadata::ObjectInfo& object,
                               const std::u16string& key) -> std::u16string {
        for (const auto& [propertyKey, propertyValue] : object.properties) {
            if (propertyKey == key) {
                return propertyValue;
            }
        }
        return {};
    };
    CHECK_EQ(propertyOf(info, u"TYPE"), u"{\"Pattern\"}");
    CHECK_EQ(propertyOf(info, u"HIERARCHICAL"), u"0");
    CHECK_EQ(propertyOf(info, u"CODELENGTH"), u"9");
    CHECK_EQ(propertyOf(info, u"DESCRIPTIONLENGTH"), u"25");
    // Заголовок — шесть пар TypeId/ValueId; блок стандартных реквизитов собран.
    CHECK(descriptor.rfind(u"{1,", 0) == 0);
    CHECK(descriptor.find(u"{34,") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,9,") != std::u16string::npos);
    CHECK(descriptor.find(u"{\"Pattern\"}") != std::u16string::npos);
    CHECK(descriptor.find(u"\"ВидыСубконто\"") != std::u16string::npos);
    const std::u16string placeholders[] = {u"@UUID@", u"@NAME@", u"@SYNONYM@", u"@COMMENT@",
                                           u"@TYPE@", u"@HIERARCHICAL@", u"@CODELENGTH@",
                                           u"@DESCRIPTIONLENGTH@", u"@CHARACTERISTICEXTVALUES@",
                                           u"@STANDARDATTRIBUTES@", u"@OBJECT_TYPEID@"};
    for (const std::u16string& placeholder : placeholders) {
        CHECK(descriptor.find(placeholder) == std::u16string::npos);
    }
    CHECK_EQ(planUuid.size(), 36u);

    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };
    std::u16string dbNames;
    CHECK(readDbNames(&dbNames));
    const std::u16string table = numberAfter(dbNames, u"{" + planUuid + u",\"Chrc\",");
    CHECK(!table.empty());
    std::u16string schema;
    CHECK(readSchema(&schema));
    CHECK(schema.find(u"{\"Chrc" + table + u"\",\"N\"," + table + u",\"\",") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"Type\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByPredefinedIDNotUniq\",0,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByCode\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByDescr\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByParentCode\"") == std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* chart = database->findTable(u"_Chrc" + table);
            CHECK(chart != nullptr);
            if (chart != nullptr) {
                CHECK(chart->findField(u"_IDRREF") != nullptr);
                CHECK(chart->findField(u"_VERSION") != nullptr);
                CHECK(chart->findField(u"_MARKED") != nullptr);
                CHECK(chart->findField(u"_PREDEFINEDID") != nullptr);
                CHECK(chart->findField(u"_CODE") != nullptr);
                CHECK(chart->findField(u"_DESCRIPTION") != nullptr);
                CHECK(chart->findField(u"_TYPE") != nullptr);
                // У неиерархического плана нет полей родителя и папки.
                CHECK(chart->findField(u"_PARENTIDRREF") == nullptr);
                CHECK(chart->findField(u"_FOLDER") == nullptr);
            }
        }
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
    // Переименование и правка синонима идут общим движком.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"ChartOfCharacteristicTypes";
        update.name = u"ВидыСубконто";
        update.newName = u"Субконто2";
        update.synonym = u"Виды субконто 2";
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::updateObject(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    v8::metadata::ObjectInfo renamed;
    CHECK(v8::metadata::readObject(file.path(), u"ChartOfCharacteristicTypes", u"Субконто2",
                                   &renamed, &error, &descriptor));
    CHECK_EQ(renamed.synonym, u"Виды субконто 2");
    // Удаление убирает описатель, таблица остаётся, как у платформы.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"ChartOfCharacteristicTypes", u"Субконто2",
                                         &error));
        CHECK(editor->save(&error));
    }
    std::vector<v8::metadata::ObjectInfo> charts;
    CHECK(v8::metadata::listObjects(file.path(), u"ChartOfCharacteristicTypes", &charts, &error));
    CHECK(charts.empty());
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            CHECK(database->findTable(u"_Chrc" + table) != nullptr);
        }
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
}

/// План видов характеристик: иерархия и длины кода/наименования меняют
/// раскладку таблицы, тип значения пишется путями объектов; смена раскладки
/// после создания отклоняется (ADR-0123).
V8_TEST(metadata_chart_of_characteristic_types_structure) {
    TempFile file("chart_of_characteristic_types_structure");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string hierarchicalUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"НашСправочник";
        catalog.uuid = v8::base::Guid::generate().toString();
        v8::metadata::CatalogWriteResult catalogResult;
        CHECK(v8::metadata::applyEmptyCatalog(*editor, catalog, &catalogResult, &error));

        v8::metadata::ObjectDraft hierarchical;
        hierarchical.kind = u"ChartOfCharacteristicTypes";
        hierarchical.name = u"ИерархическийПлан";
        hierarchical.properties.emplace_back(u"CODELENGTH", u"5");
        hierarchical.properties.emplace_back(u"DESCRIPTIONLENGTH", u"50");
        hierarchical.properties.emplace_back(u"HIERARCHICAL", u"true");
        v8::metadata::ObjectResult created;
        CHECK(v8::metadata::addObject(*editor, hierarchical, &created, &error));
        hierarchicalUuid = created.uuid;

        v8::metadata::ObjectDraft typed;
        typed.kind = u"ChartOfCharacteristicTypes";
        typed.name = u"ТипизированныйПлан";
        typed.properties.emplace_back(u"TYPE", u"Catalog.НашСправочник");
        CHECK(v8::metadata::addObject(*editor, typed, &created, &error));

        // Длины и иерархия проверяются при создании: числа 1…255.
        v8::metadata::ObjectDraft badLength;
        badLength.kind = u"ChartOfCharacteristicTypes";
        badLength.name = u"ПлохаяДлина";
        badLength.properties.emplace_back(u"CODELENGTH", u"300");
        v8::metadata::ObjectResult ignored;
        CHECK(!v8::metadata::addObject(*editor, badLength, &ignored, &error));
        CHECK(error.find(u"от 1 до 255") != std::u16string::npos);
        v8::metadata::ObjectDraft badNumber;
        badNumber.kind = u"ChartOfCharacteristicTypes";
        badNumber.name = u"ПлохоеЧисло";
        badNumber.properties.emplace_back(u"DESCRIPTIONLENGTH", u"много");
        CHECK(!v8::metadata::addObject(*editor, badNumber, &ignored, &error));
        CHECK(editor->save(&error));
    }
    const auto tableOf = [&](const std::u16string& uuid) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return std::u16string();
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return std::u16string();
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return std::u16string();
        }
        for (const FileRecord& row : rows) {
            if (row.name != u"DBNames") {
                continue;
            }
            const std::u16string text = v8::base::fromUtf8(textOf(row));
            const std::u16string marker = u"{" + uuid + u",\"Chrc\",";
            const std::size_t at = text.find(marker);
            if (at == std::u16string::npos) {
                return std::u16string();
            }
            std::u16string number;
            for (std::size_t pos = at + marker.size();
                 pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9'; ++pos) {
                number.push_back(text[pos]);
            }
            return number;
        }
        return std::u16string();
    };
    const std::u16string hierarchicalTable = tableOf(hierarchicalUuid);
    CHECK(!hierarchicalTable.empty());
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* chart = database->findTable(u"_Chrc" + hierarchicalTable);
            CHECK(chart != nullptr);
            if (chart != nullptr) {
                CHECK(chart->findField(u"_PARENTIDRREF") != nullptr);
                CHECK(chart->findField(u"_FOLDER") != nullptr);
                CHECK(chart->findField(u"_CODE") != nullptr);
                CHECK(chart->findField(u"_TYPE") != nullptr);
            }
            const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
            CHECK(schema != nullptr);
            if (schema != nullptr) {
                std::vector<std::uint8_t> payload;
                CHECK(readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error));
                const std::u16string text = textOfPayload(payload);
                CHECK(text.find(u"{\"ByParentCode\",1,") != std::u16string::npos);
                CHECK(text.find(u"{\"ByParentDescr\",1,") != std::u16string::npos);
            }
        }
    }
    v8::metadata::ObjectInfo typedInfo;
    std::u16string typedDescriptor;
    CHECK(v8::metadata::readObject(file.path(), u"ChartOfCharacteristicTypes",
                                   u"ТипизированныйПлан", &typedInfo, &error,
                                   &typedDescriptor));
    const auto propertyOf = [](const v8::metadata::ObjectInfo& object,
                               const std::u16string& key) -> std::u16string {
        for (const auto& [propertyKey, propertyValue] : object.properties) {
            if (propertyKey == key) {
                return propertyValue;
            }
        }
        return {};
    };
    CHECK_EQ(propertyOf(typedInfo, u"TYPE"), u"Catalog.НашСправочник");
    CHECK(typedDescriptor.find(u"{\"Pattern\",") != std::u16string::npos);
    CHECK(typedDescriptor.find(u"{\"#\",") != std::u16string::npos);
    // Смена типа и раскладки таблицы после создания — работа платформы.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"ChartOfCharacteristicTypes";
        update.name = u"ИерархическийПлан";
        update.newName = u"ИерархическийПлан";
        update.synonym = u"Новый синоним";
        update.properties.emplace_back(u"CODELENGTH", u"6");
        v8::metadata::ObjectResult result;
        CHECK(!v8::metadata::updateObject(*editor, update, &result, &error));
        CHECK(error.find(u"перестраивает таблицу") != std::u16string::npos);
    }
    // Неизменённые настройки (их диалог присылает всегда) правку не ломают.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectInfo current;
        CHECK(v8::metadata::readObject(file.path(), u"ChartOfCharacteristicTypes",
                                       u"ИерархическийПлан", &current, &error, nullptr));
        v8::metadata::ObjectUpdate update;
        update.kind = u"ChartOfCharacteristicTypes";
        update.name = u"ИерархическийПлан";
        update.newName = u"ИерархическийПлан";
        update.synonym = u"Переименованный";
        for (const auto& [key, value] : current.properties) {
            update.properties.emplace_back(key, value);
        }
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::updateObject(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    v8::metadata::ObjectInfo renamed;
    CHECK(v8::metadata::readObject(file.path(), u"ChartOfCharacteristicTypes",
                                   u"ИерархическийПлан", &renamed, &error, nullptr));
    CHECK_EQ(renamed.synonym, u"Переименованный");
    CHECK_EQ(propertyOf(renamed, u"HIERARCHICAL"), u"1");
    CHECK_EQ(propertyOf(renamed, u"CODELENGTH"), u"5");
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
}

V8_TEST(metadata_accounting_register_round_trip) {
    TempFile file("accounting_register");
    std::u16string error;
    CHECK(file.write(v8test::buildInfileDatabase(4096, false)));
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::createInitialConfiguration(*editor, {}, nullptr, &error));
        CHECK(editor->save(&error));
    }
    std::u16string registerUuid;
    std::u16string correspondenceUuid;
    std::u16string zeroAdjustmentUuid;
    std::u16string documentUuid;
    std::u16string planUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult created;
        v8::metadata::ObjectDraft document;
        document.kind = u"Document";
        document.name = u"Регистратор";
        CHECK(v8::metadata::addObject(*editor, document, &created, &error));
        documentUuid = created.uuid;

        v8::metadata::ObjectDraft plan;
        plan.kind = u"ChartOfAccounts";
        plan.name = u"НашПлан";
        CHECK(v8::metadata::addObject(*editor, plan, &created, &error));
        planUuid = created.uuid;

        const auto buildRegister = [&](const std::u16string& name, bool correspondence,
                                       std::uint32_t periodAdjustment) {
            v8::metadata::ObjectDraft draft;
            draft.kind = u"AccountingRegister";
            draft.name = name;
            draft.synonym = u"Наш регистр бухгалтерии";
            draft.recorder = u"Регистратор";
            v8::metadata::AccountingRegisterFieldDraft dimension;
            dimension.kind = v8::metadata::InformationRegisterFieldKind::Dimension;
            dimension.name = u"Регистратор";
            dimension.attributeKind = v8::metadata::AttributeKind::Reference;
            dimension.referenceName = u"Document.Регистратор";
            v8::metadata::AccountingRegisterFieldDraft resource;
            resource.kind = v8::metadata::InformationRegisterFieldKind::Resource;
            resource.name = u"Сумма";
            resource.attributeKind = v8::metadata::AttributeKind::Number;
            resource.digits = 15;
            resource.fraction = 2;
            draft.fields = {dimension, resource};
            draft.properties.emplace_back(u"CHARTOFACCOUNTS", u"ChartOfAccounts.НашПлан");
            draft.properties.emplace_back(u"CORRESPONDENCE", correspondence ? u"1" : u"0");
            draft.properties.emplace_back(u"TOTALSSPLITTING", u"0");
            draft.properties.emplace_back(u"DATALOCK", u"0");
            draft.properties.emplace_back(u"FULLTEXTSEARCH", u"1");
            draft.properties.emplace_back(u"PERIODADJUSTMENT",
                                          v8::base::fromUtf8(std::to_string(periodAdjustment)));
            return draft;
        };
        CHECK(v8::metadata::addObject(*editor, buildRegister(u"НашБух", false, 1), &created,
                                      &error));
        registerUuid = created.uuid;
        CHECK(v8::metadata::addObject(*editor, buildRegister(u"НашБухКорр", true, 1), &created,
                                      &error));
        correspondenceUuid = created.uuid;
        CHECK(v8::metadata::addObject(*editor, buildRegister(u"НашБухПА0", false, 0), &created,
                                      &error));
        zeroAdjustmentUuid = created.uuid;
        CHECK(editor->save(&error));
    }
    // Платформа не принимает регистр без ресурсов, без регистратора и с
    // нечисловым ресурсом; план счетов обязателен.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectResult result;
        v8::metadata::ObjectDraft empty;
        empty.kind = u"AccountingRegister";
        empty.name = u"Пустой";
        empty.recorder = u"Регистратор";
        CHECK(!v8::metadata::addObject(*editor, empty, &result, &error));
        CHECK(error.find(u"без ресурсов") != std::u16string::npos);

        v8::metadata::ObjectDraft noRecorder;
        noRecorder.kind = u"AccountingRegister";
        noRecorder.name = u"БезРегистратора";
        v8::metadata::AccountingRegisterFieldDraft resource;
        resource.kind = v8::metadata::InformationRegisterFieldKind::Resource;
        resource.name = u"Сумма";
        resource.attributeKind = v8::metadata::AttributeKind::Number;
        resource.digits = 15;
        resource.fraction = 2;
        noRecorder.fields = {resource};
        noRecorder.properties.emplace_back(u"CHARTOFACCOUNTS", u"ChartOfAccounts.НашПлан");
        CHECK(!v8::metadata::addObject(*editor, noRecorder, &result, &error));
        CHECK(error.find(u"регистратор") != std::u16string::npos);

        v8::metadata::ObjectDraft noPlan;
        noPlan.kind = u"AccountingRegister";
        noPlan.name = u"БезПлана";
        noPlan.recorder = u"Регистратор";
        noPlan.fields = {resource};
        CHECK(!v8::metadata::addObject(*editor, noPlan, &result, &error));
        CHECK(error.find(u"План счетов") != std::u16string::npos);

        v8::metadata::ObjectDraft textResource;
        textResource.kind = u"AccountingRegister";
        textResource.name = u"ТекстовыйРесурс";
        textResource.recorder = u"Регистратор";
        v8::metadata::AccountingRegisterFieldDraft text;
        text.kind = v8::metadata::InformationRegisterFieldKind::Resource;
        text.name = u"Строка";
        text.attributeKind = v8::metadata::AttributeKind::String;
        text.length = 10;
        textResource.fields = {text};
        textResource.properties.emplace_back(u"CHARTOFACCOUNTS", u"ChartOfAccounts.НашПлан");
        CHECK(!v8::metadata::addObject(*editor, textResource, &result, &error));
        CHECK(error.find(u"числовые") != std::u16string::npos);

        v8::metadata::ObjectUpdate changeCorrespondence;
        changeCorrespondence.kind = u"AccountingRegister";
        changeCorrespondence.name = u"НашБух";
        changeCorrespondence.properties.emplace_back(u"CORRESPONDENCE", u"1");
        CHECK(!v8::metadata::updateObject(*editor, changeCorrespondence, &result, &error));
        CHECK(error.find(u"перестраивает") != std::u16string::npos);
    }

    v8::metadata::ObjectInfo info;
    std::u16string descriptor;
    CHECK(v8::metadata::readObject(file.path(), u"AccountingRegister", u"НашБух", &info, &error,
                                   &descriptor));
    CHECK_EQ(info.fields.size(), 2u);
    if (info.fields.size() == 2u) {
        CHECK(info.fields[0].kind == v8::metadata::InformationRegisterFieldKind::Dimension);
        CHECK_EQ(info.fields[0].name, u"Регистратор");
        CHECK(info.fields[1].kind == v8::metadata::InformationRegisterFieldKind::Resource);
        CHECK_EQ(info.fields[1].name, u"Сумма");
        CHECK_EQ(info.fields[1].typeText, u"Число(15,2)");
    }
    // Настройки: план счетов, корреспонденция, блокировка, поиск, разделитель
    // и длина корректировки периода.
    CHECK_EQ(info.properties.size(), 6u);
    CHECK_EQ(planUuid.size(), 36u);
    CHECK_EQ(documentUuid.size(), 36u);
    CHECK(descriptor.find(planUuid) != std::u16string::npos);
    CHECK(descriptor.find(u"{1,\n{22,22,") != std::u16string::npos);
    CHECK(descriptor.find(u"{1,7,") != std::u16string::npos);
    CHECK(descriptor.find(u"@STANDARDATTRIBUTES@") == std::u16string::npos);
    CHECK(descriptor.find(u"@VERSIONPREFIX@") == std::u16string::npos);
    CHECK(descriptor.find(u"{35b63b9d-0adf-4625-a047-10ae874c19a3,1,{{6,") !=
          std::u16string::npos);
    CHECK(descriptor.find(u"{63405499-7491-4ce3-ac72-43433cbe4112,1,{{2,") !=
          std::u16string::npos);
    // Документ получил ссылку на регистр в RegisterRecords.
    v8::metadata::ObjectInfo documentInfo;
    std::u16string documentText;
    CHECK(v8::metadata::readObject(file.path(), u"Document", u"Регистратор", &documentInfo,
                                   &error, &documentText));
    CHECK(documentText.find(u"{1," + registerUuid + u"}") != std::u16string::npos);
    CHECK(documentText.find(u"{1," + correspondenceUuid + u"}") != std::u16string::npos);

    const auto readSchema = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* schema = database->findTable(u"DBSCHEMA");
        if (schema == nullptr) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (!readBlobPayload(*schema, 0, u"SERIALIZEDDATA", payload, &error)) {
            return false;
        }
        *out = textOfPayload(payload);
        return true;
    };
    const auto readDbNames = [&](std::u16string* out) {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        if (database == nullptr) {
            return false;
        }
        const v8::storage::Table* params = database->findTable(u"PARAMS");
        if (params == nullptr) {
            return false;
        }
        std::vector<FileRecord> rows;
        if (!readFiles(*params, rows, &error)) {
            return false;
        }
        for (const FileRecord& row : rows) {
            if (row.name == u"DBNames") {
                *out = v8::base::fromUtf8(textOf(row));
                return true;
            }
        }
        return false;
    };
    const auto numberAfter = [](std::u16string_view text, std::u16string_view marker) {
        std::u16string number;
        const std::size_t at = text.find(marker);
        if (at == std::u16string_view::npos) {
            return number;
        }
        std::size_t pos = at + marker.size();
        while (pos < text.size() && text[pos] >= u'0' && text[pos] <= u'9') {
            number.push_back(text[pos]);
            ++pos;
        }
        return number;
    };
    std::u16string dbNames;
    CHECK(readDbNames(&dbNames));
    const std::u16string table = numberAfter(dbNames, u"{" + registerUuid + u",\"AccRg\",");
    const std::u16string totals =
        numberAfter(dbNames, u"{" + registerUuid + u",\"AccRgAT0\",");
    const std::u16string options =
        numberAfter(dbNames, u"{" + registerUuid + u",\"AccRgOpt\",");
    const std::u16string corrTable =
        numberAfter(dbNames, u"{" + correspondenceUuid + u",\"AccRgCT\",");
    CHECK(!table.empty());
    CHECK(!totals.empty());
    CHECK(!options.empty());
    CHECK(!corrTable.empty());
    CHECK(dbNames.find(u"{" + registerUuid + u",\"AccRgCT\",") == std::u16string::npos);
    CHECK(!info.fields.empty());
    if (!info.fields.empty()) {
        CHECK(!numberAfter(dbNames, u"{" + info.fields[0].uuid + u",\"ByDim\",").empty());
        CHECK(!numberAfter(dbNames, u"{" + info.fields[0].uuid + u",\"Fld\",").empty());
    }
    CHECK(dbNames.find(u"\"TurnoverDt\"") != std::u16string::npos);
    std::u16string schema;
    CHECK(readSchema(&schema));
    CHECK(schema.find(u"{\"AccRg" + table + u"\",\"N\"," + table + u",\"\",") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"AccRgAT0" + totals + u"\",\"N\"," + totals + u",\"\",") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"AccRgOpt" + options + u"\",\"N\"," + options + u",\"\",") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"AccRgCT" + corrTable + u"\",\"N\"," + corrTable + u",\"\",") !=
          std::u16string::npos);
    CHECK(schema.find(u"{\"ByAccount\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByAccountDt\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByAccountCt\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"ByRegID\",1,") != std::u16string::npos);
    CHECK(schema.find(u"{\"TurnoverDt") != std::u16string::npos);
    CHECK(schema.find(u"{\"Splitter\",0,") == std::u16string::npos);
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* records = database->findTable(u"_AccRg" + table);
            CHECK(records != nullptr);
            if (records != nullptr) {
                CHECK(records->findField(u"_PERIOD") != nullptr);
                CHECK(records->findField(u"_PERIODADJUSTMENT") != nullptr);
                CHECK(records->findField(u"_RECORDERRREF") != nullptr);
                CHECK(records->findField(u"_LINENO") != nullptr);
                CHECK(records->findField(u"_ACTIVE") != nullptr);
                CHECK(records->findField(u"_CORRESPOND") != nullptr);
                CHECK(records->findField(u"_ACCOUNTRREF") != nullptr);
                CHECK(records->findField(u"_ACCOUNTDTRREF") == nullptr);
            }
            const v8::storage::Table* totalsTable =
                database->findTable(u"_AccRgAT0" + totals);
            CHECK(totalsTable != nullptr);
            if (totalsTable != nullptr) {
                CHECK(totalsTable->findField(u"_ACCOUNTRREF") != nullptr);
                CHECK(totalsTable->findField(u"_SPLITTER") == nullptr);
            }
            const v8::storage::Table* corrTableData =
                database->findTable(u"_AccRgCT" + corrTable);
            CHECK(corrTableData != nullptr);
            if (corrTableData != nullptr) {
                CHECK(corrTableData->findField(u"_ACCOUNTDTRREF") != nullptr);
                CHECK(corrTableData->findField(u"_ACCOUNTCTRREF") != nullptr);
            }
            const v8::storage::Table* optionsTable =
                database->findTable(u"_AccRgOpt" + options);
            CHECK(optionsTable != nullptr);
        }
    }
    // Корреспондирующий регистр: шесть стандартных реквизитов, таблица
    // итогов по корреспонденциям, счёт дебета и кредита в движениях.
    v8::metadata::ObjectInfo corrInfo;
    std::u16string corrDescriptor;
    CHECK(v8::metadata::readObject(file.path(), u"AccountingRegister", u"НашБухКорр",
                                   &corrInfo, &error, &corrDescriptor));
    CHECK(corrDescriptor.find(u"{1,6,") != std::u16string::npos);
    CHECK(corrInfo.properties.size() == 6u);
    CHECK(corrInfo.properties.size() > 1u);
    if (corrInfo.properties.size() > 1u) {
        CHECK_EQ(corrInfo.properties[1].first, u"CORRESPONDENCE");
        CHECK_EQ(corrInfo.properties[1].second, u"1");
    }
    // Нулевая корректировка периода: заголовок короче, поля нет.
    v8::metadata::ObjectInfo zeroInfo;
    std::u16string zeroDescriptor;
    CHECK(v8::metadata::readObject(file.path(), u"AccountingRegister", u"НашБухПА0", &zeroInfo,
                                   &error, &zeroDescriptor));
    CHECK(zeroDescriptor.find(u"{1,\n{21,") != std::u16string::npos);
    {
        const std::u16string zeroTable =
            numberAfter(dbNames, u"{" + zeroAdjustmentUuid + u",\"AccRg\",");
        CHECK(!zeroTable.empty());
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database != nullptr) {
            const v8::storage::Table* records = database->findTable(u"_AccRg" + zeroTable);
            CHECK(records != nullptr);
            if (records != nullptr) {
                CHECK(records->findField(u"_PERIOD") != nullptr);
                CHECK(records->findField(u"_PERIODADJUSTMENT") == nullptr);
            }
        }
    }
    // Правка блокировки идёт общим движком, смена корреспонденции — нет.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        v8::metadata::ObjectUpdate update;
        update.kind = u"AccountingRegister";
        update.name = u"НашБух";
        update.properties.emplace_back(u"DATALOCK", u"Managed");
        v8::metadata::ObjectResult result;
        CHECK(v8::metadata::updateObject(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::ObjectInfo updated;
        CHECK(v8::metadata::readObject(file.path(), u"AccountingRegister", u"НашБух", &updated,
                                       &error));
        bool found = false;
        for (const auto& [key, value] : updated.properties) {
            if (key == u"DATALOCK") {
                found = value == u"1";
            }
        }
        CHECK(found);
    }
    // Удаление убирает ссылку из документа-регистратора, таблицы остаются.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        CHECK(v8::metadata::removeObject(*editor, u"AccountingRegister", u"НашБух", &error));
        CHECK(editor->save(&error));
    }
    {
        v8::metadata::ObjectInfo afterInfo;
        std::u16string afterText;
        CHECK(v8::metadata::readObject(file.path(), u"Document", u"Регистратор", &afterInfo,
                                       &error, &afterText));
        CHECK(afterText.find(u"{1," + registerUuid + u"}") == std::u16string::npos);
        CHECK(afterText.find(u"{1," + correspondenceUuid + u"}") != std::u16string::npos);
    }
    {
        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
}



/// Свойства страницы и группы страниц пишутся в запись формы (ADR-0189):
/// общие положения записи те же, что у обычной группы, видимость стоит после
/// детей (`22 + 2·N`), а блок поля 20 у страницы — `{18,…}`, у группы страниц —
/// `{4,…}`.  Раньше видимость писалась по постоянному номеру 22 и заменяла
/// UUID класса первой пары детей — платформа такую форму не читала.
V8_TEST(metadata_update_page_and_pages_properties_in_place) {
    TempFile file("update-page-properties");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    // Неудачная правка очищает результат, поэтому UUID формы помним отдельно.
    std::u16string formUuid;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        formUuid = form.uuid;
        v8::metadata::FormPagesDraft pages;
        pages.catalog = u"Справочник1";
        pages.form = u"Цель";
        pages.name = u"Страницы1";
        CHECK(v8::metadata::addFormPages(*editor, pages, &form, &error));
        v8::metadata::FormPageDraft page;
        page.catalog = u"Справочник1";
        page.form = u"Цель";
        page.pages = u"Страницы1";
        page.name = u"Страница1";
        CHECK(v8::metadata::addFormPage(*editor, page, &form, &error));
        page.name = u"Страница2";
        CHECK(v8::metadata::addFormPage(*editor, page, &form, &error));

        // Страница: показ заголовка, ориентация, фон, размеры, растяжение,
        // доступность, «только чтение», шрифт заголовка и сочетание клавиш.
        v8::metadata::FormItemUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.name = u"Страница1";
        update.updateTitle = true;
        update.title = u"Страница А";
        update.updateShowTitle = true;
        update.showTitle = false;
        update.updateOrientation = true;
        update.orientation = 1;
        update.updateBackColor = true;
        update.backColor = u"#00FF00";
        update.updateWidth = true;
        update.width = 17;
        update.updateHeight = true;
        update.height = 23;
        update.updateStretch = true;
        update.horizontalStretch = 1;
        update.verticalStretch = 0;
        update.updateEnabled = true;
        update.enabled = false;
        update.updateReadOnly = true;
        update.readOnly = true;
        update.titleFont.write = true;
        update.titleFont.faceName = u"Courier New";
        update.titleFont.heightTenths = 120;
        update.titleFont.bold = true;
        update.titleFont.hasFlags = true;
        update.updateShortcut = true;
        update.shortcut = u"Ctrl+S";
        CHECK(v8::metadata::updateFormItem(*editor, update, &form, &error));

        // Группа страниц: представление закладок и видимость — при двух детях
        // видимость стоит в двадцать шестом поле, а пары детей не трогаются.
        v8::metadata::FormItemUpdate pagesUpdate;
        pagesUpdate.catalog = u"Справочник1";
        pagesUpdate.form = u"Цель";
        pagesUpdate.name = u"Страницы1";
        pagesUpdate.updatePagesRepresentation = true;
        pagesUpdate.pagesRepresentation = 2;
        pagesUpdate.updateVisible = true;
        pagesUpdate.visible = false;
        CHECK(v8::metadata::updateFormItem(*editor, pagesUpdate, &form, &error));

        // Отказы: свойства обычной группы у страницы и у группы страниц не
        // измерены, представление закладок — только у группы страниц.
        v8::metadata::FormItemUpdate wrong;
        wrong.catalog = u"Справочник1";
        wrong.form = u"Цель";
        wrong.name = u"Страница1";
        wrong.updateBehavior = true;
        wrong.behavior = 1;
        CHECK(!v8::metadata::updateFormItem(*editor, wrong, &form, &error));
        CHECK(error.find(u"не измерено") != std::u16string::npos);
        wrong.updateBehavior = false;
        wrong.name = u"Страницы1";
        wrong.updateHorizontalSpacing = true;
        wrong.horizontalSpacing = 2;
        CHECK(!v8::metadata::updateFormItem(*editor, wrong, &form, &error));
        CHECK(error.find(u"не измерено") != std::u16string::npos);
        wrong.updateHorizontalSpacing = false;
        wrong.updateButtonGroupRepresentation = true;
        wrong.buttonGroupRepresentation = 2;
        CHECK(!v8::metadata::updateFormItem(*editor, wrong, &form, &error));
        CHECK(error.find(u"группа кнопок") != std::u16string::npos);
        // Обычная группа: представление закладок у неё не пишется.
        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));
        v8::metadata::FormItemUpdate groupUpdate;
        groupUpdate.catalog = u"Справочник1";
        groupUpdate.form = u"Цель";
        groupUpdate.name = u"Группа1";
        groupUpdate.updatePagesRepresentation = true;
        groupUpdate.pagesRepresentation = 1;
        CHECK(!v8::metadata::updateFormItem(*editor, groupUpdate, &form, &error));
        CHECK(error.find(u"обычная группа") != std::u16string::npos);
        CHECK(editor->save(&error));
    }
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
    CHECK(staged != nullptr);
    if (staged == nullptr) {
        return;
    }
    std::vector<FileRecord> rows;
    CHECK(readFiles(*staged, rows, &error));
    v8::metadata::cf::TextNode root;
    if (!parseStagedFormText(rows, formUuid, &root, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    // Страница: запись вида 4, блок {18,…} в поле 20.
    const v8::metadata::cf::TextNode* pageRecord = findFormItemRecord(root, u"Страница1");
    CHECK(pageRecord != nullptr);
    if (pageRecord == nullptr || pageRecord->children.size() < 30) {
        return;
    }
    CHECK_EQ(pageRecord->children[5].toInteger(), 4);
    CHECK_EQ(pageRecord->children[7].children.size(), 3u);  // заголовок «Страница А»
    CHECK_EQ(pageRecord->children[10].toInteger(), 0);      // Enabled=false
    CHECK_EQ(pageRecord->children[11].toInteger(), 1);      // ReadOnly
    CHECK_EQ(pageRecord->children[12].toInteger(), 17);     // Width
    CHECK_EQ(pageRecord->children[13].toInteger(), 23);     // Height
    CHECK_EQ(pageRecord->children[14].toInteger(), 1);      // HorizontalStretch
    CHECK_EQ(pageRecord->children[15].toInteger(), 0);      // VerticalStretch
    // Поле 16 — цвет текста заголовка: не задавали, осталась пометка «нет».
    CHECK_EQ(pageRecord->children[16].children[1].toInteger(), 4);
    // Поле 17 — шрифт `{7,0,…}`: семейство шестнадцатым, кегль третьим.
    CHECK(pageRecord->children[17].isList());
    CHECK_EQ(pageRecord->children[17].children[0].toInteger(), 7);
    CHECK_EQ(pageRecord->children[17].children[1].toInteger(), 0);
    // Кегль — третье поле записи, в десятых пункта (120 — 12 pt).  Писатель
    // умножал значение на десять и записывал 1200 — такой шрифт при
    // перечитывании вырастал в 120 pt (ADR-0232).
    CHECK_EQ(pageRecord->children[17].children[3].toInteger(), 120);
    // Поле 18 — сочетание клавиш Ctrl+S = {0,83,8}.
    CHECK_EQ(pageRecord->children[18].children[1].toInteger(), 83);
    CHECK_EQ(pageRecord->children[18].children[2].toInteger(), 8);
    const v8::metadata::cf::TextNode& pageBlock = pageRecord->children[20];
    CHECK(pageBlock.isList());
    CHECK_EQ(pageBlock.children.size(), 20u);
    if (pageBlock.children.size() == 20u) {
        CHECK_EQ(pageBlock.children[0].toInteger(), 18);
        CHECK_EQ(pageBlock.children[2].toInteger(), 1);   // ориентация — горизонтальная
        CHECK_EQ(pageBlock.children[6].toInteger(), 0);   // ShowTitle=false
        CHECK_EQ(pageBlock.children[16].toInteger(), 1);
        CHECK_EQ(pageBlock.children[17].toInteger(), 1);
        // Фон #00FF00 упакован как R + G·256 + B·65536 = 65280.
        CHECK_EQ(pageBlock.children[9].children[1].toInteger(), 0);
        CHECK_EQ(pageBlock.children[9].children[2].children[0].toInteger(), 65280);
    }
    // Группа страниц: запись вида 3, блок {4,…} — закладки снизу (2,2),
    // видимость — двадцать шестое поле при двух детях.
    const v8::metadata::cf::TextNode* pagesRecord = findFormItemRecord(root, u"Страницы1");
    CHECK(pagesRecord != nullptr);
    if (pagesRecord == nullptr || pagesRecord->children.size() < 27) {
        return;
    }
    CHECK_EQ(pagesRecord->children[5].toInteger(), 3);
    CHECK_EQ(pagesRecord->children[20].children[0].toInteger(), 4);
    CHECK_EQ(pagesRecord->children[20].children[1].toInteger(), 2);
    CHECK_EQ(pagesRecord->children[20].children[5].toInteger(), 2);
    CHECK_EQ(pagesRecord->children[21].toInteger(), 2);  // двое детей
    CHECK(pagesRecord->children[22].isGuid());           // UUID класса первой пары цел
    CHECK(pagesRecord->children[23].isList());           // ребёнок на месте
    CHECK_EQ(pagesRecord->children[26].toInteger(), 0);  // Visible=false
}


/// Источник команд группы кнопок пишется только у группы кнопок (ADR-0190):
/// у обычной группы и страницы вызов отказывает, как и у остальных видов,
/// для которых блок `{2,…}` не измерен.
V8_TEST(metadata_form_command_source_requires_button_group) {
    TempFile file("form-command-source");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        v8::metadata::FormGroupDraft group;
        group.catalog = u"Справочник1";
        group.form = u"Цель";
        group.name = u"Группа1";
        CHECK(v8::metadata::addFormGroup(*editor, group, &form, &error));

        v8::metadata::FormItemUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.name = u"Группа1";
        update.updateCommandSource = true;
        update.commandSource = u"Form";
        CHECK(!v8::metadata::updateFormItem(*editor, update, &form, &error));
        CHECK(error.find(u"источник команд") != std::u16string::npos);
        CHECK(editor->save(&error));
    }
}

/// Свойства заголовка формы в двоичной записи (`form set-header-db`, замер
/// ADR-0197): заголовок — поле 10, автозаголовок — 9, командная панель — 17,
/// вертикальная прокрутка — 55.  Пишутся в CONFIGSAVE и читаются обратно тем
/// же разборщиком формы, что у `cf form`.
V8_TEST(metadata_form_header_in_place) {
    TempFile file("form-header");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        CHECK(editor->save(&error));
    }
    {
        // Собственный заголовок, выключенный автозаголовок и командная
        // панель снизу — поля 10, 9 и 17.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormHeaderUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.updateTitle = true;
        update.title = u"Заголовок формы";
        update.updateAutoTitle = true;
        update.autoTitle = false;
        update.updateCommandBarLocation = true;
        update.commandBarLocation = 3;
        // Панель всегда шлёт и прокрутку; здесь она «авто» — у этой формы
        // поля блока уже нулевые, и правка проходит (ADR-0197, ADR-0198).
        update.updateVerticalScroll = true;
        update.verticalScroll = 0;
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::updateFormHeader(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database == nullptr) {
            return;
        }
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::form::Form stagedForm;
        CHECK(parseStagedForm(rows, form.uuid, &stagedForm, &error));
        CHECK_EQ(stagedForm.title, u"Заголовок формы");
        CHECK(!stagedForm.autoTitle);
        CHECK_EQ(stagedForm.commandBarLocation, 3);
        CHECK(stagedForm.verticalScroll == v8::form::ScrollPolicy::Auto);
    }
    {
        // Вертикальная прокрутка лежит в блоке из 24 полей в конце заголовка,
        // за 19 и за 9 полей до конца (замер ADR-0198).  У формы, созданной
        // нашим шаблоном, 52 поля: прокрутка — поля 33 и 43, оба пишутся, как
        // у платформы; длина записи не меняется.  Прежний писатель искал поле
        // 55 и отклонял правку такой формы (ADR-0197).
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormHeaderUpdate scroll;
        scroll.catalog = u"Справочник1";
        scroll.form = u"Цель";
        scroll.updateVerticalScroll = true;
        scroll.verticalScroll = 3;
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::updateFormHeader(*editor, scroll, &result, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database == nullptr) {
            return;
        }
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::form::Form stagedForm;
        CHECK(parseStagedForm(rows, form.uuid, &stagedForm, &error));
        CHECK(stagedForm.verticalScroll == v8::form::ScrollPolicy::UseWithoutStretch);
        v8::metadata::cf::TextNode root;
        CHECK(parseStagedFormText(rows, form.uuid, &root, &error));
        const v8::metadata::cf::TextNode* header = root.child(1);
        CHECK(header != nullptr);
        if (header != nullptr) {
            CHECK_EQ(header->children.size(), std::size_t{52});
            CHECK(header->children[52 - 19].isInteger());
            CHECK_EQ(header->children[52 - 19].toInteger(), std::int64_t{3});
            CHECK(header->children[52 - 9].isInteger());
            CHECK_EQ(header->children[52 - 9].toInteger(), std::int64_t{3});
        }
    }
    {
        // Прокрутка «авто» возвращает оба поля блока к нулю.  База из
        // предыдущего блока уже закрыта: писатель открывает файл эксклюзивно.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormHeaderUpdate autoScroll;
        autoScroll.catalog = u"Справочник1";
        autoScroll.form = u"Цель";
        autoScroll.updateVerticalScroll = true;
        autoScroll.verticalScroll = 0;
        v8::metadata::FormWriteResult autoResult;
        CHECK(v8::metadata::updateFormHeader(*editor, autoScroll, &autoResult, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database == nullptr) {
            return;
        }
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        CHECK(staged != nullptr);
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::form::Form stagedForm;
        CHECK(parseStagedForm(rows, form.uuid, &stagedForm, &error));
        CHECK(stagedForm.verticalScroll == v8::form::ScrollPolicy::Auto);
    }
    {
        // Значения по умолчанию: заголовок снимается, автозаголовок и
        // командная панель возвращаются к платформенным.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormHeaderUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.updateTitle = true;
        update.updateAutoTitle = true;
        update.autoTitle = true;
        update.updateCommandBarLocation = true;
        update.commandBarLocation = 1;
        update.updateVerticalScroll = true;
        update.verticalScroll = 0;
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::updateFormHeader(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    {
        const std::unique_ptr<v8::storage::Database> database =
            v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        if (database == nullptr) {
            return;
        }
        const v8::storage::Table* staged = database->findTable(u"CONFIGSAVE");
        std::vector<FileRecord> rows;
        CHECK(readFiles(*staged, rows, &error));
        v8::form::Form stagedForm;
        CHECK(parseStagedForm(rows, form.uuid, &stagedForm, &error));
        CHECK(stagedForm.title.empty());
        CHECK(stagedForm.autoTitle);
        CHECK_EQ(stagedForm.commandBarLocation, 1);
    }
    {
        // Без свойств правка отклоняется, а не пишет пустую запись.
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormHeaderUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        v8::metadata::FormWriteResult result;
        error.clear();
        CHECK(!v8::metadata::updateFormHeader(*editor, update, &result, &error));
        CHECK(error.find(u"Не указаны свойства заголовка") != std::u16string::npos);
        editor->discard();
    }
}

V8_TEST(metadata_form_payload_snapshot_restores_whole_form) {
    TempFile file("form-payload-history");
    CHECK(file.write(v8test::buildConfigDatabase()));
    std::u16string error;
    v8::metadata::FormWriteResult form;
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::CatalogDraft catalog;
        catalog.name = u"Справочник1";
        catalog.uuid = kCatalogUuid;
        CHECK(v8::metadata::addEmptyCatalog(*editor, catalog, nullptr, &error));
        v8::metadata::FormDraft draft;
        draft.catalog = u"Справочник1";
        draft.name = u"Цель";
        CHECK(v8::metadata::addEmptyForm(*editor, draft, &form, &error));
        CHECK(editor->save(&error));
    }
    std::u16string snapshot;
    std::u16string snapshotUuid;
    CHECK(v8::metadata::readFormPayloadText(file.path(), u"Справочник1", u"Цель",
                                            &snapshot, &snapshotUuid, &error));
    CHECK_EQ(snapshotUuid, form.uuid);
    auto parsePayload = [&error](const std::u16string& text) {
        const std::string utf8 = v8::base::toUtf8(text);
        const std::vector<std::uint8_t> bytes(utf8.begin(), utf8.end());
        v8::form::Form parsed;
        CHECK(v8::form::parseForm(bytes, &parsed, &error));
        return parsed;
    };
    const v8::form::Form original = parsePayload(snapshot);
    CHECK(original.title.empty());
    CHECK(original.autoTitle);

    // Меняем заголовок и применяем: снимок до правки должен вернуть не только
    // заголовок, но и весь payload формы.
    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormHeaderUpdate update;
        update.catalog = u"Справочник1";
        update.form = u"Цель";
        update.updateTitle = true;
        update.title = u"Изменённый заголовок";
        update.updateCommandBarLocation = true;
        update.commandBarLocation = 3;
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::updateFormHeader(*editor, update, &result, &error));
        CHECK(editor->save(&error));
    }
    std::u16string changed;
    CHECK(v8::metadata::readFormPayloadText(file.path(), u"Справочник1", u"Цель",
                                            &changed, &snapshotUuid, &error));
    CHECK(changed != snapshot);
    const v8::form::Form changedForm = parsePayload(changed);
    CHECK_EQ(changedForm.title, u"Изменённый заголовок");
    CHECK_EQ(changedForm.commandBarLocation, 3);

    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormWriteResult result;
        CHECK(v8::metadata::replaceFormPayloadText(*editor, u"Справочник1", u"Цель",
                                                   snapshot, &result, &error));
        CHECK_EQ(result.uuid, form.uuid);
        CHECK(editor->save(&error));
    }
    std::u16string restored;
    CHECK(v8::metadata::readFormPayloadText(file.path(), u"Справочник1", u"Цель",
                                            &restored, &snapshotUuid, &error));
    const v8::form::Form restoredForm = parsePayload(restored);
    CHECK(restoredForm.title.empty());
    CHECK(restoredForm.autoTitle);
    CHECK_EQ(restoredForm.commandBarLocation, original.commandBarLocation);

    {
        const std::unique_ptr<v8::storage::DatabaseEditor> editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        v8::metadata::FormWriteResult result;
        error.clear();
        CHECK(!v8::metadata::replaceFormPayloadText(*editor, u"Справочник1", u"Цель",
                                                    u"не форма", &result, &error));
        CHECK(error.find(u"не является записью формы") != std::u16string::npos);
        editor->discard();
    }
}
