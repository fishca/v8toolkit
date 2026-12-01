#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "1cd_fixture.h"
#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/storage/database.h"
#include "v8/storage/bytes.h"
#include "v8/storage/database_writer.h"
#include "v8/storage/index.h"

namespace {

class TempFile {
public:
    explicit TempFile(const char* name) {
        static int counter = 0;
        path_ = std::filesystem::current_path() /
                (std::string("v8toolkit-write-") + name + "-" + std::to_string(++counter) + ".1CD");
    }
    ~TempFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
        const std::string prefix = path_.filename().string() + ".bak-";
        for (const auto& entry :
             std::filesystem::directory_iterator(path_.parent_path(), ignored)) {
            if (entry.path().filename().string().rfind(prefix, 0) == 0) {
                std::filesystem::remove(entry.path(), ignored);
            }
        }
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

v8::storage::WriteOptions optionsNoBackup() {
    v8::storage::WriteOptions options;
    options.backup = false;
    return options;
}

std::uint32_t fileSize(const std::filesystem::path& path) {
    std::error_code code;
    return static_cast<std::uint32_t>(std::filesystem::file_size(path, code));
}

std::string readAll(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

bool makeFixture(const TempFile& file, std::uint32_t pageSize = 4096,
                 bool serviceRecord = false) {
    return file.write(v8test::buildSmallDatabase(pageSize, serviceRecord));
}

bool makeIndexedFixture(const TempFile& file, std::uint32_t pageSize = 4096) {
    return file.write(v8test::buildIndexedDatabase(pageSize));
}

/// Reads every cell of every table; used to prove that a rewrite preserved the
/// logical content.
std::vector<std::string> dumpTables(const v8::storage::Database& database) {
    std::vector<std::string> lines;
    for (const auto& table : database.tables()) {
        lines.push_back(v8::base::toUtf8(table->name()) + " " +
                        std::to_string(table->recordCount()) + " " +
                        std::to_string(table->recordLength()));
        for (std::uint32_t index = 0; index < table->recordCount(); ++index) {
            v8::storage::Record record;
            if (!table->readRecord(index, record, nullptr)) {
                lines.push_back("record-error");
                continue;
            }
            std::string line = record.deleted ? "del" : "row";
            for (const v8::storage::Value& value : record.values) {
                line += "|" + v8::base::toUtf8(value.presentation());
            }
            lines.push_back(line);
        }
    }
    return lines;
}

} // namespace

V8_TEST(onecd_write_updates_field_in_place) {
    TempFile file("set-field");
    CHECK(makeFixture(file));
    const auto original = fileSize(file.path());

    std::u16string error;
    v8::storage::WriteOptions options;
    auto editor = v8::storage::DatabaseEditor::open(file.path(), options, &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(editor->setField(u"TEST", 0, u"QTY", u"42", &error));
    CHECK(editor->save(&error));
    CHECK(editor->database().findTable(u"TEST") != nullptr);
    CHECK(fileSize(file.path()) >= original);

    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    const v8::storage::Table* table = database->findTable(u"TEST");
    CHECK(table != nullptr);
    if (table == nullptr) {
        return;
    }
    v8::storage::Record record;
    CHECK(table->readRecord(0, record, &error));
    CHECK_EQ(record.values.at(0).text, std::u16string(u"one"));
    CHECK_EQ(record.values.at(1).text, std::u16string(u"42"));
    v8::storage::Record second;
    CHECK(table->readRecord(1, second, &error));
    CHECK_EQ(second.values.at(0).text, std::u16string(u"two"));
    CHECK_EQ(second.values.at(1).text, std::u16string(u"10"));
}

V8_TEST(onecd_write_updates_string_field) {
    TempFile file("set-string");
    CHECK(makeFixture(file));

    std::u16string error;
    auto editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    CHECK(editor->setField(u"TEST", 1, u"NAME", u"changed", &error));
    CHECK(editor->save(&error));

    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    const v8::storage::Table* table = database ? database->findTable(u"TEST") : nullptr;
    CHECK(table != nullptr);
    if (table == nullptr) {
        return;
    }
    v8::storage::Record record;
    CHECK(table->readRecord(1, record, &error));
    CHECK_EQ(record.values.at(0).text, std::u16string(u"changed"));
}

V8_TEST(onecd_index_string_sort_keys) {
    struct SortKeyCase {
        const char16_t* text;
        const char* expected;
    };
    const SortKeyCase cases[] = {
        {u"Bosch1234", "29434b2b351416181a010d00"},
        {u"Администратор", "5c0a248e5a945abac0b40ac0a4b4011100"},
        {u"Молочные", "5c8ea47ca4ff5d0b035c94ff5d2f035c34010c00"},
        {u"Sony К3456P", "4b434157045c6c03181a1c1e45010f00"},
        {u"Тест", "5cc034bac0010800"},
        {u"Тест   ", "5cc034bac0010800"}, // trailing spaces do not count
        {u"", "0100"},
    };
    for (const SortKeyCase& testCase : cases) {
        std::vector<std::uint8_t> key;
        std::u16string error;
        CHECK(v8::storage::encodeStringSortKey(testCase.text, key, &error));
        std::string hex;
        for (const std::uint8_t byte : key) {
            static const char digits[] = "0123456789abcdef";
            hex.push_back(digits[byte >> 4]);
            hex.push_back(digits[byte & 0x0F]);
        }
        CHECK_EQ(hex, std::string(testCase.expected));
    }
    // Strings longer than 64 characters move the length into a second byte.
    std::u16string longText(66, u'a');
    std::vector<std::uint8_t> key;
    std::u16string error;
    CHECK(v8::storage::encodeStringSortKey(longText, key, &error));
    CHECK_EQ(key.size(), static_cast<std::size_t>(66 + 1 + 3));
    CHECK_EQ(key[key.size() - 4], static_cast<std::uint8_t>(0x01));
    CHECK_EQ(key[key.size() - 3], static_cast<std::uint8_t>(0x45));
    CHECK_EQ(key[key.size() - 2], static_cast<std::uint8_t>(66 + 4 - 0x40));

    // Characters without a verified weight are refused, never guessed.  The
    // verified set and its measured keys are in test_storage_index_keys.cpp.
    CHECK(!v8::storage::encodeStringSortKey(u"\u4E2D", key, &error));
    CHECK(error.find(u"U+4E2D") != std::u16string::npos);
}

V8_TEST(onecd_write_updates_indexed_field) {
    TempFile file("indexed-field");
    CHECK(makeIndexedFixture(file));

    std::u16string error;
    auto editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    CHECK(editor->setField(u"IDXT", 1, u"NAME", u"alpha", &error));
    CHECK(editor->save(&error));

    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    const v8::storage::Table* table = database ? database->findTable(u"IDXT") : nullptr;
    CHECK(table != nullptr);
    if (database == nullptr || table == nullptr) {
        return;
    }
    std::vector<v8::storage::IndexEntry> entries;
    v8::storage::IndexStats stats;
    CHECK(v8::storage::readIndexEntries(*database, *table, 0, entries, &stats, &error));
    CHECK_EQ(entries.size(), 1u);
    if (entries.size() != 1) {
        return;
    }
    CHECK_EQ(entries[0].record, 1u);
    std::vector<std::uint8_t> raw;
    CHECK(table->readRecordRaw(1, raw, &error));
    std::vector<std::uint8_t> computed;
    CHECK(v8::storage::computeIndexKey(*table, table->indexes()[0].fields, raw,
                                       stats.keyLength, computed, &error));
    CHECK(computed == entries[0].key);

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(onecd_index_key_capped_at_field_width) {
    TempFile file("key-cap");
    CHECK(makeIndexedFixture(file));

    // IDXT has NAME NVC(8): the sort key budget is 3 * 8 + 2 = 26 bytes, while
    // eight accented letters would need 27 (a measured 1C limit — the platform
    // drops the closing byte of such a key).
    std::u16string error;
    auto editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    CHECK(editor->setField(u"IDXT", 1, u"NAME", u"ёёёёёёёё", &error));
    CHECK(editor->save(&error));

    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    const v8::storage::Table* table = database ? database->findTable(u"IDXT") : nullptr;
    CHECK(table != nullptr);
    if (table == nullptr) {
        return;
    }
    const v8::storage::Field* field = table->findField(u"NAME");
    CHECK(field != nullptr);
    if (field == nullptr) {
        return;
    }
    std::vector<std::uint8_t> raw;
    CHECK(table->readRecordRaw(1, raw, &error));
    std::vector<std::uint8_t> computed;
    CHECK(v8::storage::computeIndexKey(*table, {u"NAME"}, raw, 3 * 8 + 2, computed, &error));
    CHECK_EQ(computed.size(), static_cast<std::size_t>(3 * 8 + 2));
    if (computed.size() == 26) {
        CHECK_EQ(computed[0], static_cast<std::uint8_t>(0x5C));
        CHECK_EQ(computed[25], static_cast<std::uint8_t>(0x9D));
    }

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(onecd_write_replaces_blob) {
    TempFile file("blob");
    CHECK(makeFixture(file));

    std::vector<std::uint8_t> payload(600);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::uint8_t>(i * 7 + 3);
    }

    std::u16string error;
    auto editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    CHECK(editor->setBlob(u"BLOBT", 0, u"DATA", payload, &error));
    CHECK(editor->save(&error));

    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    const v8::storage::Table* table = database ? database->findTable(u"BLOBT") : nullptr;
    CHECK(table != nullptr);
    if (table == nullptr) {
        return;
    }
    v8::storage::Record record;
    CHECK(table->readRecord(0, record, &error));
    CHECK_EQ(record.values.at(0).kind, v8::storage::ValueKind::Image);
    CHECK_EQ(record.values.at(0).blob.length, static_cast<std::uint32_t>(payload.size()));
    std::vector<std::uint8_t> restored;
    CHECK(table->readBlob(record.values.at(0).blob, restored, &error));
    CHECK_EQ(restored.size(), payload.size());
    CHECK(restored == payload);
}

V8_TEST(onecd_write_blob_grows_object_to_fat_level_one) {
    // A 512-byte page gives 122 data pages per allocation level; a 70 KiB blob
    // forces the nested allocation table (fat level 1).
    TempFile file("blob-large");
    CHECK(makeFixture(file, 512));

    std::vector<std::uint8_t> payload(70 * 1024);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::uint8_t>(i * 13 + 11);
    }

    std::u16string error;
    auto editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(editor->setBlob(u"BLOBT", 0, u"DATA", payload, &error));
    CHECK(editor->save(&error));

    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    const v8::storage::Table* table = database ? database->findTable(u"BLOBT") : nullptr;
    CHECK(table != nullptr);
    if (table == nullptr) {
        return;
    }
    v8::storage::Record record;
    CHECK(table->readRecord(0, record, &error));
    std::vector<std::uint8_t> restored;
    CHECK(table->readBlob(record.values.at(0).blob, restored, &error));
    CHECK(restored == payload);
}

V8_TEST(onecd_write_appends_row_without_indexes) {
    TempFile file("append");
    CHECK(makeFixture(file));

    std::u16string error;
    auto editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    std::uint32_t newRecord = 0;
    CHECK(editor->appendRecord(u"TEST", {{u"NAME", u"three"}, {u"QTY", u"7"}}, &newRecord,
                               &error));
    CHECK_EQ(newRecord, 2u);
    CHECK(editor->save(&error));

    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    const v8::storage::Table* table = database ? database->findTable(u"TEST") : nullptr;
    CHECK(table != nullptr);
    if (table == nullptr) {
        return;
    }
    CHECK_EQ(table->recordCount(), 3u);
    v8::storage::Record record;
    CHECK(table->readRecord(2, record, &error));
    CHECK_EQ(record.deleted, false);
    CHECK_EQ(record.values.at(0).text, std::u16string(u"three"));
    CHECK_EQ(record.values.at(1).text, std::u16string(u"7"));
}

V8_TEST(onecd_write_appends_and_deletes_indexed_row) {
    TempFile file("append-indexed");
    CHECK(makeIndexedFixture(file));

    std::u16string error;
    {
        auto editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        std::uint32_t newRecord = 0;
        CHECK(editor->appendRecord(u"IDXT", {{u"NAME", u"two"}, {u"QTY", u"2"}}, &newRecord,
                                   &error));
        CHECK_EQ(newRecord, 2u);
        CHECK(editor->save(&error));
    }
    {
        const auto database = v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* table = database ? database->findTable(u"IDXT") : nullptr;
        CHECK(table != nullptr);
        if (database == nullptr || table == nullptr) {
            return;
        }
        CHECK_EQ(table->recordCount(), 3u);
        std::vector<v8::storage::IndexEntry> entries;
        v8::storage::IndexStats stats;
        CHECK(v8::storage::readIndexEntries(*database, *table, 0, entries, &stats, &error));
        CHECK_EQ(entries.size(), 2u);
        if (entries.size() != 2) {
            return;
        }
        CHECK(entries[0].key < entries[1].key);
        CHECK_EQ(entries[0].record, 1u);
        CHECK_EQ(entries[1].record, 2u);
        for (const v8::storage::IndexEntry& entry : entries) {
            std::vector<std::uint8_t> raw;
            CHECK(table->readRecordRaw(entry.record, raw, &error));
            std::vector<std::uint8_t> computed;
            CHECK(v8::storage::computeIndexKey(*table, table->indexes()[0].fields, raw,
                                               stats.keyLength, computed, &error));
            CHECK(computed == entry.key);
        }
    }
    {
        // The key of the new row duplicates an existing one: refused.
        auto editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        std::uint32_t newRecord = 0;
        CHECK(!editor->appendRecord(u"IDXT", {{u"NAME", u"only"}, {u"QTY", u"1"}},
                                    &newRecord, &error));
        editor->discard();
    }
    {
        auto editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(editor->deleteRecord(u"IDXT", 2, &error));
        CHECK(editor->save(&error));
    }
    {
        const auto database = v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* table = database ? database->findTable(u"IDXT") : nullptr;
        CHECK(table != nullptr);
        if (database == nullptr || table == nullptr) {
            return;
        }
        CHECK_EQ(table->recordCount(), 3u);
        v8::storage::Record record;
        CHECK(table->readRecord(2, record, &error));
        CHECK(record.deleted);
        std::vector<v8::storage::IndexEntry> entries;
        v8::storage::IndexStats stats;
        CHECK(v8::storage::readIndexEntries(*database, *table, 0, entries, &stats, &error));
        CHECK_EQ(entries.size(), 1u);
        // The deleted row is pushed onto the free-record chain.
        std::vector<std::uint8_t> service;
        CHECK(table->readRecordRaw(0, service, &error));
        CHECK_EQ(v8::storage::ByteReader::u32At(service, 1), 2u);

        std::vector<std::u16string> problems;
        CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
        CHECK(problems.empty());
    }
}

V8_TEST(onecd_write_reuses_deleted_record) {
    TempFile file("reuse");
    CHECK(makeFixture(file, 4096, true));

    std::u16string error;
    {
        auto editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        std::uint32_t newRecord = 0;
        CHECK(editor->appendRecord(u"TEST", {{u"NAME", u"three"}, {u"QTY", u"7"}},
                                   &newRecord, &error));
        CHECK_EQ(newRecord, 3u);
        CHECK(editor->save(&error));
    }
    std::uint32_t sizeAfterDelete = 0;
    {
        auto editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        CHECK(editor->deleteRecord(u"TEST", 3, &error));
        CHECK(editor->save(&error));
        sizeAfterDelete = fileSize(file.path());
    }
    {
        auto editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        // The freed slot is occupied instead of appending record 4.
        std::uint32_t newRecord = 0;
        CHECK(editor->appendRecord(u"TEST", {{u"NAME", u"four"}, {u"QTY", u"8"}},
                                   &newRecord, &error));
        CHECK_EQ(newRecord, 3u);
        CHECK(editor->save(&error));
    }
    // Occupying the slot rewrites two ranges in place: no page was appended.
    CHECK_EQ(fileSize(file.path()), sizeAfterDelete);

    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    const v8::storage::Table* table = database ? database->findTable(u"TEST") : nullptr;
    CHECK(table != nullptr);
    if (database == nullptr || table == nullptr) {
        return;
    }
    CHECK_EQ(table->recordCount(), 4u);
    v8::storage::Record record;
    CHECK(table->readRecord(3, record, &error));
    CHECK(!record.deleted);
    CHECK(!record.values.empty());
    if (!record.values.empty()) {
        CHECK_EQ(record.values.at(0).text, std::u16string(u"four"));
    }
    std::vector<std::uint8_t> service;
    CHECK(table->readRecordRaw(0, service, &error));
    CHECK_EQ(v8::storage::ByteReader::u32At(service, 1), 0u);

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(onecd_write_reuses_free_records_as_lifo) {
    TempFile file("reuse-lifo");
    CHECK(makeFixture(file, 4096, true));

    std::u16string error;
    {
        auto editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        std::uint32_t newRecord = 0;
        CHECK(editor->appendRecord(u"TEST", {{u"NAME", u"three"}, {u"QTY", u"7"}},
                                   &newRecord, &error));
        CHECK_EQ(newRecord, 3u);
        CHECK(editor->save(&error));
    }
    {
        auto editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        // Chain after the two deletions: record 0 -> 2 -> 3 -> 0.
        CHECK(editor->deleteRecord(u"TEST", 3, &error));
        CHECK(editor->deleteRecord(u"TEST", 2, &error));
        CHECK(editor->save(&error));
    }
    std::vector<std::uint8_t> service;
    {
        const auto database = v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* table = database ? database->findTable(u"TEST") : nullptr;
        CHECK(table != nullptr);
        if (table == nullptr) {
            return;
        }
        CHECK(table->readRecordRaw(0, service, &error));
        CHECK_EQ(v8::storage::ByteReader::u32At(service, 1), 2u);
    }
    {
        auto editor =
            v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            return;
        }
        std::uint32_t first = 0;
        std::uint32_t second = 0;
        CHECK(editor->appendRecord(u"TEST", {{u"NAME", u"a"}, {u"QTY", u"1"}}, &first,
                                   &error));
        CHECK_EQ(first, 2u);
        CHECK(editor->appendRecord(u"TEST", {{u"NAME", u"b"}, {u"QTY", u"2"}}, &second,
                                   &error));
        CHECK_EQ(second, 3u);
        CHECK(editor->save(&error));
    }
    {
        const auto database = v8::storage::Database::open(file.path(), &error);
        CHECK(database != nullptr);
        const v8::storage::Table* table = database ? database->findTable(u"TEST") : nullptr;
        CHECK(table != nullptr);
        if (database == nullptr || table == nullptr) {
            return;
        }
        CHECK_EQ(table->recordCount(), 4u);
        CHECK(table->readRecordRaw(0, service, &error));
        CHECK_EQ(v8::storage::ByteReader::u32At(service, 1), 0u);
        v8::storage::Record record;
        CHECK(table->readRecord(2, record, &error));
        CHECK(!record.deleted);
        CHECK_EQ(record.values.at(0).text, std::u16string(u"a"));
        CHECK(table->readRecord(3, record, &error));
        CHECK(!record.deleted);
        CHECK_EQ(record.values.at(0).text, std::u16string(u"b"));
    }
}

V8_TEST(onecd_write_delete_requires_service_record) {
    TempFile file("no-service");
    CHECK(makeFixture(file));
    const std::string before = readAll(file.path());

    std::u16string error;
    auto editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    // Record 0 of this table is a live row, so the free-record chain has no
    // head; deleting would corrupt the row and must be refused.
    CHECK(!editor->deleteRecord(u"TEST", 1, &error));
    CHECK(error.find(u"служебн") != std::u16string::npos);
    editor->discard();
    CHECK(readAll(file.path()) == before);
}

V8_TEST(onecd_write_dry_run_keeps_file) {
    TempFile file("dry-run");
    CHECK(makeFixture(file));
    const std::string before = readAll(file.path());

    std::u16string error;
    v8::storage::WriteOptions options;
    options.dryRun = true;
    auto editor = v8::storage::DatabaseEditor::open(file.path(), options, &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    CHECK(editor->setField(u"TEST", 0, u"QTY", u"77", &error));
    CHECK(editor->save(&error));
    CHECK(readAll(file.path()) == before);
}

V8_TEST(onecd_repack_preserves_tables) {
    TempFile source("repack-source");
    TempFile target("repack-target");
    CHECK(makeFixture(source));

    std::u16string error;
    const auto before = v8::storage::Database::open(source.path(), &error);
    CHECK(before != nullptr);
    if (before == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    const std::vector<std::string> expected = dumpTables(*before);

    CHECK(v8::storage::repackDatabase(source.path(), target.path(), false, &error));
    const auto after = v8::storage::Database::open(target.path(), &error);
    CHECK(after != nullptr);
    if (after == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(dumpTables(*after) == expected);

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(target.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(onecd_verify_reports_clean_database) {
    TempFile file("verify");
    CHECK(makeFixture(file));

    std::vector<std::u16string> problems;
    std::u16string error;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());

    std::vector<std::u16string> brokenProblems;
    CHECK(!v8::storage::verifyDatabase("v8toolkit-missing-database.1CD", true, brokenProblems,
                                       &error));
    CHECK(!error.empty());
}

V8_TEST(onecd_write_keeps_backup) {
    TempFile file("backup");
    CHECK(makeFixture(file));

    std::u16string error;
    v8::storage::WriteOptions options; // backup is on by default
    auto editor = v8::storage::DatabaseEditor::open(file.path(), options, &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }
    CHECK(editor->setField(u"TEST", 0, u"QTY", u"99", &error));
    CHECK(editor->save(&error));

    bool found = false;
    for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::current_path())) {
        const std::string name = entry.path().filename().string();
        if (name.rfind(file.path().filename().string() + ".bak-", 0) == 0) {
            found = true;
            std::error_code ignored;
            std::filesystem::remove(entry.path(), ignored);
        }
    }
    CHECK(found);
}

V8_TEST(onecd_create_table_adds_objects_and_descriptor) {
    TempFile file("createtable");
    CHECK(makeFixture(file));

    std::u16string error;
    const std::unique_ptr<v8::storage::DatabaseEditor> editor =
        v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        return;
    }

    v8::storage::NewTableSpec spec;
    spec.descriptor =
        u"{\"NEWT\",0,\n"
        u"{\"Fields\",\n"
        u"{\"ID\",\"B\",0,16,0,\"CS\"},\n"
        u"{\"CODE\",\"NVC\",0,9,0,\"CI\"}\n"
        u"},\n"
        u"{\"Indexes\",\n"
        u"{\"BYID\",1,\n"
        u"{\"ID\",16}\n"
        u"},\n"
        u"{\"BYCODE\",0,\n"
        u"{\"CODE\",9},\n"
        u"{\"ID\",16}\n"
        u"}\n"
        u"},\n"
        u"{\"Recordlock\",\"0\"},\n"
        u"{\"Files\",0,0,0}\n"
        u"}";
    spec.indexes.push_back({16, true});
    spec.indexes.push_back({29, false});

    v8::storage::TableLocations locations;
    if (!editor->createTable(spec, &locations, &error)) {
        CHECK(false);
        std::cerr << "  " << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(locations.data != 0);
    CHECK(locations.index != 0);
    CHECK(locations.blob == 0);

    const v8::storage::Table* created = editor->findTable(u"NEWT");
    CHECK(created != nullptr);
    if (created != nullptr) {
        CHECK_EQ(created->fields().size(), 2u);
        CHECK_EQ(created->recordCount(), 0u);
        CHECK_EQ(created->indexes().size(), 2u);
        CHECK(created->files().data == locations.data);
        CHECK(created->files().index == locations.index);
    }
    CHECK(editor->save(&error));

    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        return;
    }
    const v8::storage::Table* reopened = database->findTable(u"NEWT");
    CHECK(reopened != nullptr);
    if (reopened != nullptr) {
        CHECK_EQ(reopened->fields().size(), 2u);
        CHECK_EQ(reopened->recordCount(), 0u);
        CHECK(reopened->indexes().size() == 2);
        CHECK(database->findTable(u"TEST") != nullptr);
    }

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    for (const std::u16string& problem : problems) {
        std::cerr << "  " << v8::base::toUtf8(problem) << '\n';
    }
    CHECK(problems.empty());
}
