#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "1cd_fixture.h"
#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/database.h"
#include "v8/storage/database_writer.h"
#include "v8/storage/free_pages.h"
#include "v8/storage/page_file.h"

namespace {

class TempFile {
public:
    explicit TempFile(const char* name) {
        static int counter = 0;
        path_ = std::filesystem::current_path() /
                (std::string("v8toolkit-free-") + name + "-" + std::to_string(++counter) + ".1CD");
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

void putU32(std::vector<std::uint8_t>& bytes, std::size_t offset, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        bytes[offset + static_cast<std::size_t>(shift / 8)] =
            static_cast<std::uint8_t>(value >> shift);
    }
}

std::uint32_t getU32(const std::vector<std::uint8_t>& bytes, std::size_t offset) {
    std::uint32_t value = 0;
    for (int shift = 0; shift < 32; shift += 8) {
        value |= static_cast<std::uint32_t>(bytes[offset + static_cast<std::size_t>(shift / 8)])
                 << shift;
    }
    return value;
}

std::shared_ptr<v8::storage::PageFile> openFile(const std::filesystem::path& path,
                                                std::uint32_t pageSize) {
    std::u16string error;
    auto file = v8::storage::PageFile::open(path, &error);
    if (file != nullptr) {
        file->setPageSize(pageSize);
    }
    return file;
}

std::vector<std::uint8_t> readAllBytes(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(stream)),
                                     std::istreambuf_iterator<char>());
}

v8::storage::WriteOptions optionsNoBackup() {
    v8::storage::WriteOptions options;
    options.backup = false;
    return options;
}

std::u16string digits(int value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

/// Appends `count` rows to the TEST table of the fixture, one by one; the data
/// object is rewritten on every call, so the free-page list is exercised.
bool appendTestRows(v8::storage::DatabaseEditor& editor, int count, std::u16string& error) {
    for (int i = 0; i < count; ++i) {
        const v8::storage::FieldValues values{{u"NAME", u"r" + digits(i)}, {u"QTY", u"1"}};
        if (!editor.appendRecord(u"TEST", values, nullptr, &error)) {
            std::cerr << "appendTestRows: row " << i << " of " << count
                      << " failed: " << v8::base::toUtf8(error) << '\n';
            return false;
        }
    }
    return true;
}

/// Re-opened read view of a file plus its free-page list, for assertions.
struct Probe {
    std::shared_ptr<v8::storage::PageFile> file;
    v8::storage::FreePageList list;
    std::unique_ptr<v8::storage::Database> database;
};

bool probeFile(const std::filesystem::path& path, std::uint32_t pageSize, Probe& probe,
               std::u16string& error) {
    probe.file = openFile(path, pageSize);
    if (probe.file == nullptr) {
        return false;
    }
    if (!v8::storage::readFreePageList(probe.file, probe.list, &error)) {
        return false;
    }
    probe.database = v8::storage::Database::open(path, &error);
    return probe.database != nullptr;
}

const v8::storage::Table* probeTable(const Probe& probe, std::u16string_view name) {
    return probe.database == nullptr ? nullptr : probe.database->findTable(name);
}

/// Saves and prints the error, so a failing write leaves a readable reason.
bool saveEditor(v8::storage::DatabaseEditor& editor, std::u16string& error) {
    if (!editor.save(&error)) {
        std::cerr << "  save: " << v8::base::toUtf8(error) << '\n';
        return false;
    }
    return true;
}

bool probeClean(const std::filesystem::path& path, std::u16string& error) {
    std::vector<std::u16string> problems;
    if (!v8::storage::verifyDatabase(path, true, problems, &error)) {
        return false;
    }
    for (const std::u16string& problem : problems) {
        std::cerr << v8::base::toUtf8(problem) << '\n';
    }
    return problems.empty();
}

/// Data pages of a `fatlevel 0` object, read from its header page without the
/// library's internal reader.
bool dataPagesOf(const std::shared_ptr<v8::storage::PageFile>& file, std::uint32_t block,
                 std::vector<std::uint32_t>& pages) {
    pages.clear();
    if (file == nullptr) {
        return false;
    }
    std::vector<std::uint8_t> header(file->pageSize());
    if (!file->readPage(block, header)) {
        return false;
    }
    if (header[0] != 0x1C || header[1] != 0xFD) {
        return false;
    }
    const std::uint32_t level =
        static_cast<std::uint32_t>(header[2]) | (static_cast<std::uint32_t>(header[3]) << 8);
    if (level != 0) { // the test reads fatlevel 0 objects only
        return false;
    }
    const std::uint64_t length = getU32(header, 16);
    std::uint32_t count = 0;
    if (length != 0) {
        count = static_cast<std::uint32_t>((length + file->pageSize() - 1) / file->pageSize());
    }
    for (std::uint32_t i = 0; i < count; ++i) {
        pages.push_back(getU32(header, 24 + static_cast<std::size_t>(i) * 4));
    }
    return true;
}

bool readList(const std::vector<std::uint8_t>& bytes, std::uint32_t pageSize,
              v8::storage::FreePageList& list, std::u16string& error) {
    TempFile file("probe");
    if (!file.write(bytes)) {
        return false;
    }
    const auto pageFile = openFile(file.path(), pageSize);
    return pageFile != nullptr && v8::storage::readFreePageList(pageFile, list, &error);
}

/// File whose free-page list needs two allocation pages: `freeCount` unused
/// pages followed by the allocation pages themselves.
std::vector<std::uint8_t> buildTwoFatPageDatabase(std::uint32_t pageSize,
                                                  std::uint32_t freeCount) {
    v8test::Pages pages(pageSize);
    pages.alloc(); // 0: file header
    pages.alloc(); // 1: free-page object
    pages.alloc(); // 2: root object (not parsed here)
    std::vector<std::uint32_t> freePages;
    for (std::uint32_t i = 0; i < freeCount; ++i) {
        freePages.push_back(pages.alloc());
    }
    v8test::writeFreePageObject(pages, freePages, 9);

    auto& header = pages.pages[0];
    std::memcpy(header.data(), "1CDBMSV8", 8);
    header[8] = 8;
    header[9] = 3;
    header[10] = 8;
    header[11] = 0;
    v8test::Pages::putU32(header, 12, static_cast<std::uint32_t>(pages.pages.size()));
    v8test::Pages::putU32(header, 16, 1);
    v8test::Pages::putU32(header, 20, pageSize);
    return pages.bytes();
}

} // namespace

V8_TEST(onecd_free_list_reads_platform_layout) {
    const std::uint32_t pageSize = 4096;
    TempFile file("layout");
    CHECK(file.write(v8test::buildSmallDatabase(pageSize, false, true)));

    std::u16string error;
    const auto pageFile = openFile(file.path(), pageSize);
    CHECK(pageFile != nullptr);
    if (pageFile == nullptr) {
        return;
    }
    v8::storage::FreePageList list;
    CHECK(v8::storage::readFreePageList(pageFile, list, &error));
    CHECK_EQ(list.count, 2u);
    CHECK_EQ(list.version, 5u);
    CHECK_EQ(list.fatPages.size(), 1u);
    CHECK_EQ(list.pages.size(), 2u);
    // Layout of the fixture: objects, then the two free pages, then the
    // allocation page of the list itself.
    if (list.fatPages.size() == 1 && list.pages.size() == 2) {
        CHECK_EQ(static_cast<std::uint64_t>(list.fatPages[0]), pageFile->pageCount() - 1);
        CHECK_EQ(static_cast<std::uint64_t>(list.pages[0]), pageFile->pageCount() - 3);
        CHECK_EQ(static_cast<std::uint64_t>(list.pages[1]), pageFile->pageCount() - 2);
    }

    CHECK_EQ(v8::storage::freePageEntriesPerFatPage(pageSize), 1024u);
    CHECK_EQ(v8::storage::freePageFatPagesLimit(pageSize), 1021u);
    CHECK_EQ(v8::storage::freePageCapacity(pageSize), 1021u * 1024u);

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(problems.empty());
}

V8_TEST(onecd_free_list_spans_two_fat_pages) {
    const std::uint32_t pageSize = 4096;
    const std::uint32_t freeCount = 1025; // one entry over a 4K allocation page
    const std::vector<std::uint8_t> bytes = buildTwoFatPageDatabase(pageSize, freeCount);

    std::u16string error;
    v8::storage::FreePageList list;
    CHECK(readList(bytes, pageSize, list, error));
    CHECK_EQ(list.count, freeCount);
    CHECK_EQ(list.version, 9u);
    CHECK_EQ(list.fatPages.size(), 2u);
    CHECK_EQ(list.pages.size(), static_cast<std::size_t>(freeCount));
    if (list.pages.size() == freeCount && list.fatPages.size() == 2) {
        CHECK_EQ(list.pages.front(), 3u);
        CHECK_EQ(list.pages[1023], 1026u);
        CHECK_EQ(list.pages[1024], 1027u); // stored in the second page
        CHECK_EQ(list.pages.back(), 1027u);
        CHECK_EQ(static_cast<std::uint64_t>(list.fatPages[0]),
                 static_cast<std::uint64_t>(list.pages.back()) + 1);
        CHECK_EQ(static_cast<std::uint64_t>(list.fatPages[1]),
                 static_cast<std::uint64_t>(list.pages.back()) + 2);
    }
}

V8_TEST(onecd_free_list_rejects_malformed_objects) {
    const std::uint32_t pageSize = 4096;
    const std::vector<std::uint8_t> base = v8test::buildSmallDatabase(pageSize, false, true);
    const std::size_t page1 = pageSize;
    const std::uint32_t capacity =
        static_cast<std::uint32_t>(v8::storage::freePageCapacity(pageSize));

    std::u16string error;
    v8::storage::FreePageList list;

    { // Not a free-page object.
        std::vector<std::uint8_t> bytes = base;
        bytes[page1 + 1] = 0xFD;
        CHECK(!readList(bytes, pageSize, list, error));
        CHECK(!error.empty());
    }
    { // More entries than the object can hold.
        std::vector<std::uint8_t> bytes = base;
        putU32(bytes, page1 + 4, capacity + 1);
        CHECK(!readList(bytes, pageSize, list, error));
        CHECK(!error.empty());
    }
    { // Allocation table is not named.
        std::vector<std::uint8_t> bytes = base;
        putU32(bytes, page1 + 12, 0);
        CHECK(!readList(bytes, pageSize, list, error));
        CHECK(!error.empty());
    }
    { // Entry points outside the file.
        std::vector<std::uint8_t> bytes = base;
        const std::uint32_t fatPage = getU32(bytes, page1 + 12);
        putU32(bytes, static_cast<std::size_t>(fatPage) * pageSize, 0x00FFFFFFu);
        CHECK(!readList(bytes, pageSize, list, error));
        CHECK(!error.empty());
    }
    { // Entry points at a service page.
        std::vector<std::uint8_t> bytes = base;
        const std::uint32_t fatPage = getU32(bytes, page1 + 12);
        putU32(bytes, static_cast<std::size_t>(fatPage) * pageSize, 1);
        CHECK(!readList(bytes, pageSize, list, error));
        CHECK(!error.empty());
    }
    { // Two entries name the same page.
        std::vector<std::uint8_t> bytes = base;
        const std::uint32_t fatPage = getU32(bytes, page1 + 12);
        const std::uint32_t first = getU32(bytes, static_cast<std::size_t>(fatPage) * pageSize);
        putU32(bytes, static_cast<std::size_t>(fatPage) * pageSize + 4, first);
        CHECK(!readList(bytes, pageSize, list, error));
        CHECK(!error.empty());
    }
    { // Entry points at the list's own allocation page.
        std::vector<std::uint8_t> bytes = base;
        const std::uint32_t fatPage = getU32(bytes, page1 + 12);
        putU32(bytes, static_cast<std::size_t>(fatPage) * pageSize, fatPage);
        CHECK(!readList(bytes, pageSize, list, error));
        CHECK(!error.empty());
    }
}

V8_TEST(onecd_verify_reports_page_that_is_both_free_and_used) {
    const std::uint32_t pageSize = 4096;
    std::vector<std::uint8_t> bytes = v8test::buildSmallDatabase(pageSize, false, true);
    // Page 3 is the header page of the TEST data object of the fixture.
    const std::uint32_t fatPage = getU32(bytes, pageSize + 12);
    putU32(bytes, static_cast<std::size_t>(fatPage) * pageSize, 3);

    TempFile file("used-page");
    CHECK(file.write(bytes));

    std::u16string error;
    const auto pageFile = openFile(file.path(), pageSize);
    CHECK(pageFile != nullptr);
    if (pageFile == nullptr) {
        return;
    }
    v8::storage::FreePageList list;
    CHECK(v8::storage::readFreePageList(pageFile, list, &error));
    CHECK_EQ(list.pages.size(), 2u);
    if (!list.pages.empty()) {
        CHECK_EQ(list.pages.front(), 3u);
    }

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(file.path(), true, problems, &error));
    CHECK(!problems.empty());
    bool found = false;
    for (const std::u16string& problem : problems) {
        if (problem.find(u"одновременно в списке свободных") != std::u16string::npos) {
            found = true;
        }
    }
    CHECK(found);
}

V8_TEST(onecd_repack_drops_free_page_list) {
    const std::uint32_t pageSize = 4096;
    TempFile source("repack-source");
    TempFile target("repack-target");
    CHECK(source.write(v8test::buildSmallDatabase(pageSize, false, true)));

    std::u16string error;
    CHECK(v8::storage::repackDatabase(source.path(), target.path(), false, &error));

    const auto pageFile = openFile(target.path(), pageSize);
    CHECK(pageFile != nullptr);
    if (pageFile == nullptr) {
        return;
    }
    v8::storage::FreePageList list;
    CHECK(v8::storage::readFreePageList(pageFile, list, &error));
    CHECK_EQ(list.count, 0u);
    CHECK_EQ(list.version, 0u);
    CHECK(list.fatPages.empty());
    CHECK(list.pages.empty());

    std::error_code code;
    CHECK(std::filesystem::file_size(target.path(), code) <
          std::filesystem::file_size(source.path(), code));

    std::vector<std::u16string> problems;
    CHECK(v8::storage::verifyDatabase(target.path(), true, problems, &error));
    CHECK(problems.empty());
}

// ---------------------------------------------------------------------------
// Writing the list: allocation from it, release into it, persistence.
// The fixture buildSmallDatabase(4096, false, true) already has a list of two
// pages and one allocation page, so every expectation below is derived from the
// file itself rather than from the fixture layout.
// ---------------------------------------------------------------------------

V8_TEST(onecd_write_takes_pages_from_free_list) {
    const std::uint32_t pageSize = 4096;
    TempFile file("take-pages");
    CHECK(file.write(v8test::buildSmallDatabase(pageSize, false, true)));

    std::u16string error;
    Probe before;
    CHECK(probeFile(file.path(), pageSize, before, error));
    if (before.file == nullptr || before.database == nullptr) {
        return;
    }
    CHECK_EQ(before.list.count, 2u);
    CHECK_EQ(before.list.fatPages.size(), 1u);
    const v8::storage::Table* original = probeTable(before, u"TEST");
    CHECK(original != nullptr);
    if (before.list.count != 2 || before.list.fatPages.size() != 1 || original == nullptr) {
        return;
    }
    const std::uint32_t pagesBefore = static_cast<std::uint32_t>(before.file->pageCount());
    const std::uint32_t bottom = before.list.pages[0];
    const std::uint32_t top = before.list.pages[1];
    const std::uint32_t fatPage = before.list.fatPages[0];
    const std::uint32_t dataBlock = original->files().data;
    std::vector<std::uint32_t> oldDataPages;
    CHECK(dataPagesOf(before.file, dataBlock, oldDataPages));
    CHECK_EQ(oldDataPages.size(), 1u);
    if (oldDataPages.size() != 1) {
        return;
    }
    const std::uint32_t oldDataPage = oldDataPages[0];
    before.database.reset();
    before.file.reset(); // the editor replaces the file, so nothing may hold it

    auto editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    // 185 rows of 22 bytes push the TEST data object from one page to two.
    CHECK(appendTestRows(*editor, 185, error));
    CHECK(saveEditor(*editor, error));
    editor.reset();

    Probe probe;
    CHECK(probeFile(file.path(), pageSize, probe, error));
    if (probe.file == nullptr || probe.database == nullptr) {
        return;
    }
    // Nothing was appended: the second data page came from the top of the list
    // and the first one is the page the object occupied before the rewrite.
    CHECK_EQ(probe.file->pageCount(), pagesBefore);
    CHECK_EQ(probe.list.count, 1u);
    CHECK_EQ(probe.list.version, 6u); // one change since the fixture wrote 5
    CHECK_EQ(probe.list.fatPages.size(), 1u);
    if (probe.list.fatPages.size() == 1) {
        CHECK_EQ(probe.list.fatPages[0], fatPage); // the page the fixture used
    }
    CHECK_EQ(probe.list.pages.size(), 1u);
    if (probe.list.pages.size() == 1) {
        CHECK_EQ(probe.list.pages[0], bottom);
    }

    const v8::storage::Table* table = probeTable(probe, u"TEST");
    CHECK(table != nullptr);
    if (table != nullptr) {
        CHECK_EQ(table->recordCount(), 187u);
        v8::storage::Record record;
        CHECK(table->readRecord(186, record, &error));
        CHECK_EQ(record.values.at(0).text, std::u16string(u"r184"));
        std::vector<std::uint32_t> pages;
        CHECK(dataPagesOf(probe.file, table->files().data, pages));
        CHECK_EQ(pages.size(), 2u);
        if (pages.size() == 2) {
            CHECK_EQ(pages[0], oldDataPage);
            CHECK_EQ(pages[1], top);
        }
    }

    CHECK(probeClean(file.path(), error));
}

V8_TEST(onecd_write_appends_pages_only_when_list_is_exhausted) {
    const std::uint32_t pageSize = 4096;
    TempFile file("exhaust-list");
    CHECK(file.write(v8test::buildSmallDatabase(pageSize, false, true)));
    std::error_code sizeCode;
    const std::uint32_t pagesBefore =
        static_cast<std::uint32_t>(std::filesystem::file_size(file.path(), sizeCode)) / pageSize;

    std::u16string error;
    auto editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    // 600 rows of 22 bytes need four pages instead of one: three free pages are
    // available (two listed and one of the object's own), so only one is
    // appended at the end of the file.
    CHECK(appendTestRows(*editor, 598, error));
    CHECK(saveEditor(*editor, error));
    editor.reset();

    Probe probe;
    CHECK(probeFile(file.path(), pageSize, probe, error));
    if (probe.file == nullptr || probe.database == nullptr) {
        return;
    }
    CHECK_EQ(probe.file->pageCount(), pagesBefore + 1);
    CHECK_EQ(probe.list.count, 0u);
    CHECK(probe.list.fatPages.empty());
    CHECK(probe.list.pages.empty());
    CHECK_EQ(probe.list.version, 6u);

    const v8::storage::Table* table = probeTable(probe, u"TEST");
    CHECK(table != nullptr);
    if (table != nullptr) {
        CHECK_EQ(table->recordCount(), 600u);
        std::vector<std::uint32_t> pages;
        CHECK(dataPagesOf(probe.file, table->files().data, pages));
        CHECK_EQ(pages.size(), 4u);
    }
    CHECK(probeClean(file.path(), error));
}

V8_TEST(onecd_write_releases_pages_when_blob_shrinks) {
    const std::uint32_t pageSize = 4096;
    TempFile file("release-pages");
    CHECK(file.write(v8test::buildSmallDatabase(pageSize)));

    std::u16string error;
    const std::vector<std::uint8_t> big(5000, std::uint8_t{'x'});
    {
        auto editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << v8::base::toUtf8(error) << '\n';
            return;
        }
        CHECK(editor->setBlob(u"BLOBT", 0, u"DATA", big, &error));
        CHECK(saveEditor(*editor, error));
    }
    Probe afterGrow;
    CHECK(probeFile(file.path(), pageSize, afterGrow, error));
    if (afterGrow.file == nullptr) {
        return;
    }
    const std::uint64_t grownPages = afterGrow.file->pageCount();
    CHECK_EQ(afterGrow.list.count, 0u); // the rewrite took its own pages back
    afterGrow.database.reset();
    afterGrow.file.reset(); // the next session replaces the file

    {
        auto editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << v8::base::toUtf8(error) << '\n';
            return;
        }
        const std::vector<std::uint8_t> small(10, std::uint8_t{'y'});
        CHECK(editor->setBlob(u"BLOBT", 0, u"DATA", small, &error));
        CHECK(saveEditor(*editor, error));
    }

    Probe probe;
    CHECK(probeFile(file.path(), pageSize, probe, error));
    if (probe.file == nullptr || probe.database == nullptr) {
        return;
    }
    // The compacted blob needs one page instead of two: the spare one is listed,
    // and the file grows only by the allocation page the list never had.
    CHECK_EQ(probe.file->pageCount(), grownPages + 1);
    CHECK_EQ(probe.list.count, 1u);
    CHECK_EQ(probe.list.version, 1u);
    CHECK_EQ(probe.list.fatPages.size(), 1u);
    if (probe.list.fatPages.size() == 1) {
        CHECK_EQ(static_cast<std::uint64_t>(probe.list.fatPages[0]),
                 static_cast<std::uint64_t>(probe.file->pageCount()) - 1);
    }
    const v8::storage::Table* table = probeTable(probe, u"BLOBT");
    CHECK(table != nullptr);
    if (table != nullptr) {
        std::vector<std::uint32_t> pages;
        CHECK(dataPagesOf(probe.file, table->files().blob, pages));
        CHECK_EQ(pages.size(), 1u);
    }
    CHECK(probeClean(file.path(), error));
}

V8_TEST(onecd_write_keeps_untouched_list_version) {
    const std::uint32_t pageSize = 4096;
    TempFile file("no-churn");
    CHECK(file.write(v8test::buildSmallDatabase(pageSize, false, true)));

    std::u16string error;
    Probe before;
    CHECK(probeFile(file.path(), pageSize, before, error));
    if (before.file == nullptr) {
        return;
    }
    const std::vector<std::uint32_t> listed = before.list.pages;
    const std::uint32_t version = before.list.version;
    CHECK_EQ(listed.size(), 2u);
    before.database.reset();
    before.file.reset();

    auto editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor != nullptr);
    if (editor == nullptr) {
        std::cerr << v8::base::toUtf8(error) << '\n';
        return;
    }
    // A field of constant width is patched in place: no page is allocated or
    // freed, so page 1 must not be rewritten at all.
    CHECK(editor->setField(u"TEST", 0, u"QTY", u"42", &error));
    CHECK(saveEditor(*editor, error));
    editor.reset();

    Probe probe;
    CHECK(probeFile(file.path(), pageSize, probe, error));
    if (probe.file == nullptr) {
        return;
    }
    CHECK_EQ(probe.list.count, 2u);
    CHECK_EQ(probe.list.version, version);
    CHECK(probe.list.pages == listed);
    CHECK(probeClean(file.path(), error));
}

V8_TEST(onecd_write_grows_list_allocation_pages) {
    const std::uint32_t pageSize = 512; // 128 entries per allocation page
    CHECK_EQ(v8::storage::freePageEntriesPerFatPage(pageSize), 128u);
    TempFile file("two-fat");
    CHECK(file.write(v8test::buildSmallDatabase(pageSize)));

    std::u16string error;
    {
        auto editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << v8::base::toUtf8(error) << '\n';
            return;
        }
        const std::vector<std::uint8_t> big(71680, std::uint8_t{'z'});
        CHECK(editor->setBlob(u"BLOBT", 0, u"DATA", big, &error));
        CHECK(saveEditor(*editor, error));
    }
    {
        auto editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
        CHECK(editor != nullptr);
        if (editor == nullptr) {
            std::cerr << v8::base::toUtf8(error) << '\n';
            return;
        }
        // The compacted blob keeps one page; the rest of the 144 pages form a
        // list that no longer fits into a single allocation page.
        const std::vector<std::uint8_t> small(10, std::uint8_t{'y'});
        CHECK(editor->setBlob(u"BLOBT", 0, u"DATA", small, &error));
        CHECK(saveEditor(*editor, error));
    }

    Probe probe;
    CHECK(probeFile(file.path(), pageSize, probe, error));
    if (probe.file == nullptr) {
        return;
    }
    // The compacted blob keeps one page, so most of it goes into the list; the
    // list no longer fits into one allocation page, and the second one can only
    // be appended at the end of the file.
    CHECK(probe.list.count > v8::storage::freePageEntriesPerFatPage(pageSize));
    CHECK_EQ(probe.list.count, 146u); // 145 pages of the object plus its own page
    CHECK_EQ(probe.list.fatPages.size(), 2u);
    if (probe.list.fatPages.size() == 2) {
        CHECK_EQ(static_cast<std::uint64_t>(probe.list.fatPages[0]),
                 static_cast<std::uint64_t>(probe.file->pageCount()) - 2);
        CHECK_EQ(static_cast<std::uint64_t>(probe.list.fatPages[1]),
                 static_cast<std::uint64_t>(probe.file->pageCount()) - 1);
    }
    CHECK(probeClean(file.path(), error));
}

V8_TEST(onecd_editor_rejects_file_without_free_page_object) {
    const std::uint32_t pageSize = 4096;
    TempFile file("no-free-object");
    std::vector<std::uint8_t> bytes = v8test::buildSmallDatabase(pageSize, false, true);
    bytes[pageSize + 1] = 0xFD; // page 1 stops being a free-page object
    CHECK(file.write(bytes));
    const std::vector<std::uint8_t> before = readAllBytes(file.path());

    std::u16string error;
    auto editor = v8::storage::DatabaseEditor::open(file.path(), optionsNoBackup(), &error);
    CHECK(editor == nullptr);
    CHECK(!error.empty());
    CHECK(error.find(u"свободных страниц") != std::u16string::npos);
    CHECK(readAllBytes(file.path()) == before);
}
