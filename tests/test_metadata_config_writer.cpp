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
