#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "v8/storage/bytes.h"
#include "v8/storage/page_file.h"

#include "test_framework.h"

namespace {

/// Creates a file next to the test executable (the build directory).  The
/// system temporary directory is not used because sandboxed environments may
/// deny writes there even when the rest of the workspace is writable.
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

private:
    std::filesystem::path path_;
};

void writePattern(const std::filesystem::path& path, std::uint32_t pageSize,
                  std::uint32_t pageCount) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    for (std::uint32_t page = 0; page < pageCount; ++page) {
        std::vector<char> data(pageSize, static_cast<char>(page + 1));
        stream.write(data.data(), static_cast<std::streamsize>(data.size()));
    }
}

} // namespace

V8_TEST(byte_reader_reads_little_endian_values) {
    const std::uint8_t raw[] = {0x01, 0x02, 0x03, 0x04, 0xFF, 0xFF, 0xFF, 0xFF};
    v8::storage::ByteReader reader(raw);
    std::uint8_t first = 0;
    std::uint16_t pair = 0;
    std::uint32_t word = 0;
    CHECK(reader.readU8(first));
    CHECK_EQ(first, 1);
    CHECK(reader.readU16(pair));
    CHECK_EQ(pair, static_cast<std::uint16_t>(0x0302));
    CHECK(reader.readU32(word));
    CHECK_EQ(word, 0xFFFFFF04u);
    CHECK_EQ(reader.remaining(), 1u);

    std::uint32_t missing = 0;
    CHECK(!reader.readU32(missing));
}

V8_TEST(byte_reader_bounds_reject_out_of_range_seek) {
    const std::uint8_t raw[] = {0x00, 0x00};
    v8::storage::ByteReader reader(raw);
    CHECK(reader.seek(2));
    CHECK(reader.atEnd());
    CHECK(!reader.seek(3));
    CHECK(!reader.skip(1));
}

V8_TEST(byte_reader_static_accessors) {
    const std::uint8_t raw[] = {0x44, 0x33, 0x22, 0x11, 0x00};
    CHECK_EQ(v8::storage::ByteReader::u32At(raw, 0), 0x11223344u);
    CHECK_EQ(v8::storage::ByteReader::u16At(raw, 0), static_cast<std::uint16_t>(0x3344));
    // Out of range returns the fallback instead of reading garbage.
    CHECK_EQ(v8::storage::ByteReader::u32At(raw, 2, 0xDEADu), 0xDEADu);
}

V8_TEST(utf16le_decode_and_encode_round_trip) {
    const std::u16string text = u"ТаблицаСтрок";
    const std::vector<std::uint8_t> bytes = v8::storage::encodeUtf16Le(text);
    CHECK_EQ(bytes.size(), text.size() * 2);
    CHECK_EQ(v8::storage::decodeUtf16Le(bytes), text);
}

V8_TEST(utf16le_padded_strips_trailing_zero_pairs) {
    // Even-length fixed-width field: "AB" plus one zero character.
    std::vector<std::uint8_t> bytes = v8::storage::encodeUtf16Le(u"AB");
    bytes.push_back(0x00);
    bytes.push_back(0x00);
    CHECK_EQ(v8::storage::decodeUtf16LePadded(bytes), std::u16string(u"AB"));

    // Odd byte count is tolerated: the dangling byte is ignored.
    bytes.push_back(0x00);
    CHECK_EQ(v8::storage::decodeUtf16LePadded(bytes), std::u16string(u"AB"));
}

V8_TEST(page_file_reads_pages_by_number) {
    TempFile file("v8toolkit-page-test.bin");
    writePattern(file.path(), 16, 4);

    std::u16string error;
    const auto pageFile = v8::storage::PageFile::open(file.path(), &error);
    CHECK(pageFile != nullptr);
    if (pageFile == nullptr) {
        return;
    }
    CHECK_EQ(pageFile->byteSize(), 64u);
    pageFile->setPageSize(16);
    CHECK_EQ(pageFile->pageCount(), 4u);

    std::vector<std::uint8_t> page;
    CHECK(pageFile->readPage(2, page, &error));
    CHECK_EQ(page.size(), 16u);
    if (!page.empty()) {
        CHECK_EQ(page.front(), 3);
        CHECK_EQ(page.back(), 3);
    }

    CHECK(!pageFile->readPage(4, page, &error));
    CHECK(!error.empty());
}

V8_TEST(page_file_rejects_missing_file) {
    std::u16string error;
    const auto pageFile =
        v8::storage::PageFile::open("v8toolkit-definitely-missing.1cd", &error);
    CHECK(pageFile == nullptr);
    CHECK(!error.empty());
}
