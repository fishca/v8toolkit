#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/database.h"

#include "test_framework.h"

namespace {

constexpr std::uint32_t kPageSize = 4096;
constexpr std::size_t kRecordLength = 97;

std::vector<std::uint8_t> utf16le(std::u16string_view text) {
    std::vector<std::uint8_t> bytes;
    for (const char16_t ch : text) {
        bytes.push_back(static_cast<std::uint8_t>(ch));
        bytes.push_back(static_cast<std::uint8_t>(ch >> 8));
    }
    return bytes;
}

/// Minimal 1CD writer used to build fixtures on the fly.
class Fixture {
public:
    std::vector<std::vector<std::uint8_t>> pages;

    std::uint32_t alloc() {
        pages.emplace_back(kPageSize, std::uint8_t{0});
        return static_cast<std::uint32_t>(pages.size() - 1);
    }

    void put(std::uint32_t page, std::span<const std::uint8_t> data, std::size_t offset = 0) {
        std::memcpy(pages[page].data() + offset, data.data(), data.size());
    }

    std::vector<std::uint8_t> bytes() const {
        std::vector<std::uint8_t> out;
        out.reserve(pages.size() * kPageSize);
        for (const auto& page : pages) {
            out.insert(out.end(), page.begin(), page.end());
        }
        return out;
    }

    void writeHeader(std::initializer_list<std::uint8_t> version, std::uint32_t pageSizeField) {
        auto& header = pages[0];
        std::memcpy(header.data(), "1CDBMSV8", 8);
        std::size_t i = 8;
        for (const std::uint8_t byte : version) {
            header[i++] = byte;
        }
        putU32(header, 12, static_cast<std::uint32_t>(pages.size()));
        putU32(header, 16, 0);
        putU32(header, 20, pageSizeField);
    }

    static void putU32(std::vector<std::uint8_t>& page, std::size_t offset, std::uint32_t value) {
        page[offset] = static_cast<std::uint8_t>(value);
        page[offset + 1] = static_cast<std::uint8_t>(value >> 8);
        page[offset + 2] = static_cast<std::uint8_t>(value >> 16);
        page[offset + 3] = static_cast<std::uint8_t>(value >> 24);
    }

    static void putU64(std::vector<std::uint8_t>& page, std::size_t offset, std::uint64_t value) {
        putU32(page, offset, static_cast<std::uint32_t>(value));
        putU32(page, offset + 4, static_cast<std::uint32_t>(value >> 32));
    }
};

/// Fills the legacy object header at `headerPage` with the given data.
void writeLegacyObjectAt(Fixture& fixture, std::uint32_t headerPage,
                         std::span<const std::uint8_t> data) {
    const std::uint32_t dataPages =
        static_cast<std::uint32_t>((data.size() + kPageSize - 1) / kPageSize);
    const std::uint32_t fatPages = (dataPages + 1022) / 1023;

    std::vector<std::uint32_t> fatPageNumbers;
    for (std::uint32_t i = 0; i < fatPages; ++i) {
        fatPageNumbers.push_back(fixture.alloc());
    }
    std::vector<std::uint32_t> dataPageNumbers;
    for (std::uint32_t i = 0; i < dataPages; ++i) {
        dataPageNumbers.push_back(fixture.alloc());
    }

    for (std::uint32_t i = 0; i < dataPages; ++i) {
        const std::size_t offset = static_cast<std::size_t>(i) * kPageSize;
        const std::size_t count = std::min<std::size_t>(kPageSize, data.size() - offset);
        fixture.put(dataPageNumbers[i], data.subspan(offset, count));
    }
    for (std::uint32_t i = 0; i < fatPages; ++i) {
        auto& page = fixture.pages[fatPageNumbers[i]];
        const std::uint32_t first = i * 1023;
        const std::uint32_t count = std::min<std::uint32_t>(1023, dataPages - first);
        Fixture::putU32(page, 0, count);
        for (std::uint32_t j = 0; j < count; ++j) {
            Fixture::putU32(page, 4 + j * 4, dataPageNumbers[first + j]);
        }
    }

    auto& header = fixture.pages[headerPage];
    header.assign(kPageSize, std::uint8_t{0});
    std::memcpy(header.data(), "1CDBOBV8", 8);
    Fixture::putU32(header, 8, static_cast<std::uint32_t>(data.size()));
    for (std::uint32_t i = 0; i < fatPages; ++i) {
        Fixture::putU32(header, 24 + i * 4, fatPageNumbers[i]);
    }
}

std::uint32_t writeLegacyObject(Fixture& fixture, std::span<const std::uint8_t> data) {
    const std::uint32_t page = fixture.alloc();
    writeLegacyObjectAt(fixture, page, data);
    return page;
}

/// Fills the 8.3.8 object header at `headerPage`.  `nested` selects fat level 1.
void writeObject838At(Fixture& fixture, std::uint32_t headerPage,
                      std::span<const std::uint8_t> data, bool nested) {
    const std::uint32_t dataPages =
        static_cast<std::uint32_t>((data.size() + kPageSize - 1) / kPageSize);
    std::uint32_t fatPage = 0;
    if (nested) {
        fatPage = fixture.alloc();
    }
    std::vector<std::uint32_t> dataPageNumbers;
    for (std::uint32_t i = 0; i < dataPages; ++i) {
        dataPageNumbers.push_back(fixture.alloc());
    }
    for (std::uint32_t i = 0; i < dataPages; ++i) {
        const std::size_t offset = static_cast<std::size_t>(i) * kPageSize;
        const std::size_t count = std::min<std::size_t>(kPageSize, data.size() - offset);
        fixture.put(dataPageNumbers[i], data.subspan(offset, count));
    }

    auto& header = fixture.pages[headerPage];
    header.assign(kPageSize, std::uint8_t{0});
    header[0] = 0x1C;
    header[1] = 0xFD;
    header[2] = nested ? 1 : 0;
    header[3] = 0;
    Fixture::putU64(header, 16, data.size());
    if (nested) {
        Fixture::putU32(header, 24, fatPage);
        auto& fat = fixture.pages[fatPage];
        for (std::uint32_t i = 0; i < dataPages; ++i) {
            Fixture::putU32(fat, i * 4, dataPageNumbers[i]);
        }
    } else {
        for (std::uint32_t i = 0; i < dataPages; ++i) {
            Fixture::putU32(header, 24 + i * 4, dataPageNumbers[i]);
        }
    }
}

std::uint32_t writeObject838(Fixture& fixture, std::span<const std::uint8_t> data, bool nested) {
    const std::uint32_t page = fixture.alloc();
    writeObject838At(fixture, page, data, nested);
    return page;
}

/// Byte chain of 256-byte blob records: chunk 0 stays empty, records start at
/// chunk 1 and are linked by `next`.
std::vector<std::uint8_t> blobStream(const std::vector<std::vector<std::uint8_t>>& chunks) {
    // One blob record carries at most 250 bytes; longer values are split.
    std::vector<std::vector<std::uint8_t>> records;
    for (const auto& chunk : chunks) {
        std::size_t offset = 0;
        do {
            const std::size_t count = std::min<std::size_t>(250, chunk.size() - offset);
            records.emplace_back(chunk.begin() + static_cast<std::ptrdiff_t>(offset),
                                 chunk.begin() + static_cast<std::ptrdiff_t>(offset + count));
            offset += count;
        } while (offset < chunk.size());
    }

    std::vector<std::uint8_t> out((records.size() + 1) * 256, std::uint8_t{0});
    for (std::size_t i = 0; i < records.size(); ++i) {
        const std::size_t offset = (i + 1) * 256;
        const std::uint32_t next =
            (i + 1 < records.size()) ? static_cast<std::uint32_t>(i + 2) : 0;
        Fixture::putU32(out, offset, next);
        out[offset + 4] = static_cast<std::uint8_t>(records[i].size());
        out[offset + 5] = static_cast<std::uint8_t>(records[i].size() >> 8);
        std::memcpy(out.data() + offset + 6, records[i].data(), records[i].size());
    }
    return out;
}

void putPackedDate(std::vector<std::uint8_t>& record, std::size_t offset,
                   std::string_view digits) {
    for (std::size_t i = 0; i < 7; ++i) {
        record[offset + i] =
            static_cast<std::uint8_t>(((digits[i * 2] - '0') << 4) | (digits[i * 2 + 1] - '0'));
    }
}

void putPackedDigits(std::vector<std::uint8_t>& record, std::size_t offset,
                     std::string_view digits, bool positive, std::size_t valueSize) {
    record[offset] = static_cast<std::uint8_t>((positive ? 0x10 : 0x00) | (digits[0] - '0'));
    std::size_t digit = 1;
    for (std::size_t byte = 1; byte < valueSize; ++byte) {
        std::uint8_t value = 0;
        if (digit < digits.size()) {
            value = static_cast<std::uint8_t>((digits[digit] - '0') << 4);
            ++digit;
        }
        if (digit < digits.size()) {
            value |= static_cast<std::uint8_t>(digits[digit] - '0');
            ++digit;
        }
        record[offset + byte] = value;
    }
}

std::vector<std::uint8_t> buildRow(std::uint32_t memoChunk, std::uint32_t memoLength, bool deleted) {
    std::vector<std::uint8_t> row(kRecordLength, std::uint8_t{0});
    row[0] = deleted ? 1 : 0;
    if (deleted) {
        return row;
    }
    putPackedDigits(row, 1, "00042", true, 3);            // ID
    for (int i = 0; i < 16; ++i) {                        // OWNERREF
        row[4 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(i);
    }
    const std::u16string name = u"Привет";                // NAME
    row[20] = 1;                                          // NULL flag
    Fixture::putU32(row, 21, static_cast<std::uint32_t>(name.size()));
    const std::vector<std::uint8_t> nameBytes = utf16le(name);
    std::memcpy(row.data() + 23, nameBytes.data(), nameBytes.size());
    row[43] = 1;                                          // PRICE
    putPackedDigits(row, 44, "0000123456", true, 6);      // 1234.56
    row[50] = 0;                                          // DISCOUNT = NULL
    row[54] = 1;                                          // CREATED
    putPackedDate(row, 55, "20240201030405");
    row[62] = 1;                                          // ACTIVE
    row[63] = 1;
    row[64] = 1;                                          // MEMO reference
    Fixture::putU32(row, 65, memoChunk);
    Fixture::putU32(row, 69, memoLength);
    const std::vector<std::uint8_t> codeBytes = utf16le(u"ABCD"); // CODE (NC)
    std::memcpy(row.data() + 73, codeBytes.data(), codeBytes.size());
    row[81] = 1;                                          // NOTE (text blob)
    Fixture::putU32(row, 82, 2);
    Fixture::putU32(row, 86, 4);
    row[90] = 1;                                          // EXTRA (varbinary)
    row[91] = 4;
    row[92] = 0;
    row[93] = 1;
    row[94] = 2;
    row[95] = 3;
    row[96] = 4;
    return row;
}

std::vector<std::uint8_t> buildSecondRow() {
    std::vector<std::uint8_t> row(kRecordLength, std::uint8_t{0});
    row[0] = 0;
    putPackedDigits(row, 1, "00007", true, 3);            // ID = 7
    const std::u16string name = u"Short";
    row[20] = 1;
    Fixture::putU32(row, 21, static_cast<std::uint32_t>(name.size()));
    const std::vector<std::uint8_t> nameBytes = utf16le(name);
    std::memcpy(row.data() + 23, nameBytes.data(), nameBytes.size());
    row[43] = 1;                                          // PRICE
    putPackedDigits(row, 44, "0000012345", false, 6);     // -123.45
    row[50] = 1;                                          // DISCOUNT
    putPackedDigits(row, 51, "00099", true, 3);           // 0.99
    row[54] = 1;                                          // CREATED
    putPackedDate(row, 55, "20100101000000");           // 2010-01-01 00:00:00
    row[62] = 1;                                          // ACTIVE = false
    row[63] = 0;
    return row;
}

std::string descriptorText(std::uint32_t dataBlock, std::uint32_t blobBlock) {
    return std::string(R"desc({"TESTTABLE",0,
{"Fields",
{"ID","N",0,5,0,"CI"},
{"OWNERREF","B",0,16,0,"CI"},
{"NAME","NVC",1,10,0,"CI"},
{"PRICE","N",1,10,2,"CI"},
{"DISCOUNT","N",1,5,2,"CI"},
{"CREATED","DT",1,0,0,"CI"},
{"ACTIVE","L",1,0,0,"CI"},
{"MEMO","NT",1,0,0,"CI"},
{"CODE","NC",0,4,0,"CI"},
{"NOTE","T",1,0,0,"CI"},
{"EXTRA","VB",1,4,0,"CI"}},
{"Indexes"},
{"Recordlock","0"},
{"Files",)desc") +
           std::to_string(dataBlock) + "," + std::to_string(blobBlock) + ",0}}";
}

class TempFile {
public:
    explicit TempFile(const char* name) {
        path_ = std::filesystem::current_path() / name;
    }
    ~TempFile() {
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }
    const std::filesystem::path& path() const {
        return path_;
    }
    void write(std::span<const std::uint8_t> bytes) const {
        std::ofstream stream(path_, std::ios::binary | std::ios::trunc);
        stream.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
    }

private:
    std::filesystem::path path_;
};

/// Builds a complete database.  Pages 0-2 are reserved for the file header,
/// the free-pages object and the root object, so the root always lands on page
/// 2 as the format requires.
std::vector<std::uint8_t> buildDatabase(bool modern) {
    Fixture fixture;
    fixture.alloc();                                   // 0: file header
    fixture.alloc();                                   // 1: free pages object
    const std::uint32_t rootPage = fixture.alloc();    // 2: root object

    std::vector<std::uint8_t> rows(kRecordLength * 3, std::uint8_t{0});
    const std::vector<std::uint8_t> first = buildRow(1, 14, false);
    const std::vector<std::uint8_t> second = buildRow(0, 0, true);
    const std::vector<std::uint8_t> third = buildSecondRow();
    std::copy(first.begin(), first.end(), rows.begin());
    std::copy(second.begin(), second.end(), rows.begin() + kRecordLength);
    std::copy(third.begin(), third.end(), rows.begin() + 2 * kRecordLength);

    const std::vector<std::uint8_t> textBytes = {std::uint8_t{'N'}, std::uint8_t{'o'},
                                                      std::uint8_t{'t'}, std::uint8_t{'e'}};
    const std::vector<std::uint8_t> blobData =
        blobStream({utf16le(u"Заметка"), textBytes});
    const std::uint32_t blobBlock = modern ? writeObject838(fixture, blobData, false)
                                           : writeLegacyObject(fixture, blobData);
    // The table data object uses a nested allocation page in the modern layout.
    const std::uint32_t dataBlock = modern ? writeObject838(fixture, rows, true)
                                           : writeLegacyObject(fixture, rows);

    if (modern) {
        std::vector<std::uint8_t> rootHeader(32 + 4 + 4, std::uint8_t{0});
        std::memcpy(rootHeader.data(), "ru_RU", 5);
        Fixture::putU32(rootHeader, 32, 1);
        Fixture::putU32(rootHeader, 36, 2);
        const std::string descriptor = descriptorText(dataBlock, blobBlock);
        const std::vector<std::uint8_t> descriptorBytes(descriptor.begin(), descriptor.end());
        const std::vector<std::uint8_t> rootStream =
            blobStream({rootHeader, descriptorBytes});
        writeObject838At(fixture, rootPage, rootStream, false);
        fixture.writeHeader({8, 3, 8, 0}, kPageSize);
    } else {
        const std::string descriptor = descriptorText(dataBlock, blobBlock);
        const std::uint32_t descriptorBlock = writeLegacyObject(
            fixture, utf16le(v8::base::fromUtf8(descriptor)));
        std::vector<std::uint8_t> rootData(32 + 4 + 4, std::uint8_t{0});
        std::memcpy(rootData.data(), "ru_RU", 5);
        Fixture::putU32(rootData, 32, 1);
        Fixture::putU32(rootData, 36, descriptorBlock);
        writeLegacyObjectAt(fixture, rootPage, rootData);
        fixture.writeHeader({8, 2, 14, 0}, 0);
    }
    return fixture.bytes();
}

void checkFixtureDatabase(const v8::storage::Database& database, std::u16string expectedVersion) {
    CHECK_EQ(database.info().versionText, expectedVersion);
    CHECK_EQ(database.info().pageSize, 4096u);
    CHECK_EQ(database.info().locale, std::u16string(u"ru_RU"));
    CHECK_EQ(database.tables().size(), 1u);

    const v8::storage::Table* table = database.findTable(u"testtable");
    CHECK(table != nullptr);
    if (table == nullptr) {
        return;
    }
    CHECK_EQ(table->name(), std::u16string(u"TESTTABLE"));
    CHECK_EQ(table->recordLength(), kRecordLength);
    CHECK_EQ(table->recordCount(), 3u);
    CHECK_EQ(table->fields().size(), 11u);

    std::u16string error;
    v8::storage::Record record;
    CHECK(table->readRecord(0, record, &error));
    CHECK(!record.deleted);
    if (record.values.size() == 11) {
        CHECK_EQ(record.values[0].kind, v8::storage::ValueKind::Number);
        CHECK_EQ(record.values[0].text, std::u16string(u"42"));
        CHECK_EQ(record.values[1].kind, v8::storage::ValueKind::Guid);
        CHECK_EQ(record.values[1].text,
                 std::u16string(u"0f0e0d0c-0b0a-0908-0706-050403020100"));
        CHECK_EQ(record.values[2].text, std::u16string(u"Привет"));
        CHECK_EQ(record.values[3].text, std::u16string(u"1234.56"));
        CHECK(record.values[3].hasNumber);
        CHECK_EQ(record.values[4].kind, v8::storage::ValueKind::Null);
        CHECK_EQ(record.values[5].text, std::u16string(u"01.02.2024 03:04:05"));
        CHECK_EQ(record.values[6].kind, v8::storage::ValueKind::Boolean);
        CHECK(record.values[6].boolean);
        CHECK_EQ(record.values[7].kind, v8::storage::ValueKind::Memo);
        CHECK_EQ(record.values[7].blob.chunk, 1u);
        CHECK_EQ(record.values[7].blob.length, 14u);

        std::vector<std::uint8_t> memo;
        CHECK(table->readBlob(record.values[7].blob, memo, &error));
        CHECK_EQ(v8::storage::decodeUtf16Le(memo), std::u16string(u"Заметка"));

        CHECK_EQ(record.values[8].kind, v8::storage::ValueKind::String);
        CHECK_EQ(record.values[8].text, std::u16string(u"ABCD"));
        CHECK_EQ(record.values[9].kind, v8::storage::ValueKind::Text);
        CHECK_EQ(record.values[9].blob.chunk, 2u);
        std::vector<std::uint8_t> note;
        CHECK(table->readBlob(record.values[9].blob, note, &error));
        CHECK_EQ(v8::base::fromUtf8(std::string(note.begin(), note.end())),
                 std::u16string(u"Note"));
        CHECK_EQ(record.values[10].kind, v8::storage::ValueKind::Binary);
        CHECK_EQ(record.values[10].bytes, (std::vector<std::uint8_t>{1, 2, 3, 4}));
    }

    CHECK(table->readRecord(1, record, &error));
    CHECK(record.deleted);

    CHECK(table->readRecord(2, record, &error));
    CHECK(!record.deleted);
    if (record.values.size() == 11) {
        CHECK_EQ(record.values[3].text, std::u16string(u"-123.45"));
        CHECK_EQ(record.values[4].text, std::u16string(u"0.99"));
        CHECK_EQ(record.values[5].text, std::u16string(u"01.01.2010 00:00:00"));
        CHECK_EQ(record.values[6].kind, v8::storage::ValueKind::Boolean);
        CHECK_EQ(record.values[6].boolean, false);
    }

    CHECK(!table->readRecord(3, record, &error));
    CHECK(!error.empty());
}

} // namespace

V8_TEST(onecd_rejects_non_database_file) {
    TempFile file("v8toolkit-not-a-db.1CD");
    const std::uint8_t junk[] = {'n', 'o', 't', ' ', 'a', ' ', 'd', 'b', 0, 0, 0, 0};
    file.write(junk);
    std::u16string error;
    CHECK(v8::storage::Database::open(file.path(), &error) == nullptr);
    CHECK(!error.empty());
}

V8_TEST(onecd_rejects_unknown_version) {
    TempFile file("v8toolkit-unknown-version.1CD");
    Fixture fixture;
    fixture.alloc();
    fixture.alloc();
    fixture.alloc();
    fixture.writeHeader({9, 9, 9, 9}, 0);
    const std::vector<std::uint8_t> bytes = fixture.bytes();
    file.write(bytes);
    std::u16string error;
    CHECK(v8::storage::Database::open(file.path(), &error) == nullptr);
    CHECK(!error.empty());
}

V8_TEST(onecd_reads_legacy_database) {
    const std::vector<std::uint8_t> bytes = buildDatabase(false);
    TempFile file("v8toolkit-legacy.1CD");
    file.write(bytes);
    std::u16string error;
    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK_EQ(database->info().format, v8::storage::DatabaseFormat::Legacy);
    checkFixtureDatabase(*database, u"8.2.14.0");
}

V8_TEST(onecd_reads_838_database) {
    const std::vector<std::uint8_t> bytes = buildDatabase(true);
    TempFile file("v8toolkit-838.1CD");
    file.write(bytes);
    std::u16string error;
    const auto database = v8::storage::Database::open(file.path(), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK_EQ(database->info().format, v8::storage::DatabaseFormat::Version8_3_8);
    checkFixtureDatabase(*database, u"8.3.8.0");
}

V8_TEST(onecd_reads_real_fixture_when_available) {
    const std::string fixturePath = [] {
#ifdef _MSC_VER
        char* buffer = nullptr;
        std::size_t size = 0;
        if (_dupenv_s(&buffer, &size, "V8TOOLKIT_1CD_FIXTURE") == 0 && buffer != nullptr) {
            const std::string value(buffer);
            std::free(buffer);
            return value;
        }
        return std::string();
#else
        const char* value = std::getenv("V8TOOLKIT_1CD_FIXTURE");
        return value == nullptr ? std::string() : std::string(value);
#endif
    }();
    if (fixturePath.empty()) {
        return; // no external fixture configured; synthetic tests cover the reader
    }
    std::u16string error;
    const auto database = v8::storage::Database::open(std::filesystem::path(fixturePath), &error);
    CHECK(database != nullptr);
    if (database == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    CHECK(database->tables().size() > 100);
    const v8::storage::Table* version = database->findTable(u"IBVERSION");
    CHECK(version != nullptr);
    if (version != nullptr) {
        bool found = false;
        for (std::uint32_t index = 0; index < version->recordCount(); ++index) {
            v8::storage::Record record;
            CHECK(version->readRecord(index, record, &error));
            if (record.deleted) {
                continue;
            }
            CHECK_EQ(record.values.at(0).text, std::u16string(u"1"));
            found = true;
            break;
        }
        CHECK(found);
    }
}










