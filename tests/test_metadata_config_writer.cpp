#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "1cd_fixture.h"
#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/config_writer.h"
#include "v8/storage/database.h"
#include "v8/storage/database_writer.h"
#include "v8/storage/inflate.h"

namespace {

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

struct FileRecord {
    std::u16string name;
    std::vector<std::uint8_t> payload;
};

bool readFiles(const v8::storage::Table& table, std::vector<FileRecord>& rows,
               std::u16string* error) {
    std::size_t nameIndex = table.fields().size();
    std::size_t dataIndex = table.fields().size();
    for (std::size_t i = 0; i < table.fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(table.fields()[i].name, u"FILENAME")) {
            nameIndex = i;
        }
        if (v8::base::equalsIgnoreCase(table.fields()[i].name, u"BINARYDATA")) {
            dataIndex = i;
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
        std::vector<std::uint8_t> stored;
        if (!table.readBlob(row.values[dataIndex].blob, stored, error)) {
            return false;
        }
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
