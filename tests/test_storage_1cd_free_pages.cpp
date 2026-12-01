#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "1cd_fixture.h"
#include "test_framework.h"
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
