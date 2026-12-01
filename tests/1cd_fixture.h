#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "v8/storage/index.h"
#include "container_builder.h"

namespace v8test {

/// Collector of fixed-size pages used to build synthetic 1CD files in tests.
class Pages {
public:
    explicit Pages(std::uint32_t pageSize) : pageSize(pageSize) {}

    std::uint32_t pageSize = 4096;
    std::vector<std::vector<std::uint8_t>> pages;

    std::uint32_t alloc() {
        pages.emplace_back(pageSize, std::uint8_t{0});
        return static_cast<std::uint32_t>(pages.size() - 1);
    }

    void put(std::uint32_t page, std::span<const std::uint8_t> data, std::size_t offset = 0) {
        std::memcpy(pages[page].data() + offset, data.data(), data.size());
    }

    static void putU16At(std::span<std::uint8_t> data, std::size_t offset, std::uint16_t value) {
        data[offset] = static_cast<std::uint8_t>(value & 0xFF);
        data[offset + 1] = static_cast<std::uint8_t>(value >> 8);
    }

    static void putU32At(std::span<std::uint8_t> data, std::size_t offset, std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) {
            data[offset + static_cast<std::size_t>(shift / 8)] =
                static_cast<std::uint8_t>(value >> shift);
        }
    }

    static void putU16(std::vector<std::uint8_t>& page, std::size_t offset, std::uint16_t value) {
        putU16At(std::span<std::uint8_t>(page), offset, value);
    }

    static void putU32(std::vector<std::uint8_t>& page, std::size_t offset, std::uint32_t value) {
        putU32At(std::span<std::uint8_t>(page), offset, value);
    }

    static void putU64(std::vector<std::uint8_t>& page, std::size_t offset, std::uint64_t value) {
        for (int shift = 0; shift < 64; shift += 8) {
            page[offset + static_cast<std::size_t>(shift / 8)] =
                static_cast<std::uint8_t>(value >> shift);
        }
    }

    std::vector<std::uint8_t> bytes() const {
        std::vector<std::uint8_t> out;
        out.reserve(pages.size() * pageSize);
        for (const auto& page : pages) {
            out.insert(out.end(), page.begin(), page.end());
        }
        return out;
    }
};

inline void writeObject838At(Pages& pages, std::uint32_t headerPage,
                             std::span<const std::uint8_t> data, bool nested) {
    const std::uint32_t pageSize = pages.pageSize;
    const std::uint64_t length = data.size();
    const std::uint32_t dataPages =
        length == 0 ? 0 : static_cast<std::uint32_t>((length + pageSize - 1) / pageSize);
    const std::uint32_t capacity = pageSize / 4 - 6;
    const std::uint32_t fatLevel = (nested || dataPages > capacity) ? 1 : 0;

    std::vector<std::uint32_t> fatPages;
    if (fatLevel != 0) {
        const std::uint32_t count = (dataPages + pageSize / 4 - 1) / (pageSize / 4);
        for (std::uint32_t i = 0; i < count; ++i) {
            fatPages.push_back(pages.alloc());
        }
    }
    std::vector<std::uint32_t> dataPageNumbers;
    for (std::uint32_t i = 0; i < dataPages; ++i) {
        dataPageNumbers.push_back(pages.alloc());
    }
    for (std::uint32_t i = 0; i < dataPages; ++i) {
        const std::size_t offset = static_cast<std::size_t>(i) * pageSize;
        const std::size_t count = std::min<std::size_t>(pageSize, data.size() - offset);
        pages.put(dataPageNumbers[i], data.subspan(offset, count));
    }
    for (std::size_t i = 0; i < fatPages.size(); ++i) {
        auto& fat = pages.pages[fatPages[i]];
        const std::uint32_t first = static_cast<std::uint32_t>(i) * (pageSize / 4);
        for (std::uint32_t j = 0; j < pageSize / 4 && first + j < dataPages; ++j) {
            Pages::putU32(fat, static_cast<std::size_t>(j) * 4, dataPageNumbers[first + j]);
        }
    }

    auto& header = pages.pages[headerPage];
    header.assign(pageSize, std::uint8_t{0});
    header[0] = 0x1C;
    header[1] = 0xFD;
    Pages::putU16(header, 2, static_cast<std::uint16_t>(fatLevel));
    Pages::putU64(header, 16, length);
    if (fatLevel == 0) {
        for (std::size_t i = 0; i < dataPageNumbers.size(); ++i) {
            Pages::putU32(header, 24 + i * 4, dataPageNumbers[i]);
        }
    } else {
        for (std::size_t i = 0; i < fatPages.size(); ++i) {
            Pages::putU32(header, 24 + i * 4, fatPages[i]);
        }
    }
}

inline std::uint32_t writeObject838(Pages& pages, std::span<const std::uint8_t> data,
                                    bool nested) {
    const std::uint32_t page = pages.alloc();
    writeObject838At(pages, page, data, nested);
    return page;
}

/// Writes the 8.3.8 free-page object (page 1) naming `freePages` and allocates
/// the allocation pages it needs.  The named pages must already exist in the
/// file and must not be used by objects.
inline void writeFreePageObject(Pages& pages, const std::vector<std::uint32_t>& freePages,
                                std::uint32_t version = 1) {
    const std::uint32_t pageSize = pages.pageSize;
    const std::uint32_t perPage = pageSize / 4;
    const std::uint32_t fatCount =
        freePages.empty()
            ? 0
            : static_cast<std::uint32_t>((freePages.size() + perPage - 1) / perPage);
    // Allocate first: alloc() may grow the vector and invalidate a reference.
    std::vector<std::uint32_t> fatPages;
    for (std::uint32_t i = 0; i < fatCount; ++i) {
        fatPages.push_back(pages.alloc());
    }
    auto& header = pages.pages[1];
    header.assign(pageSize, std::uint8_t{0});
    header[0] = 0x1C;
    header[1] = 0xFF;
    Pages::putU32(header, 4, static_cast<std::uint32_t>(freePages.size()));
    Pages::putU32(header, 8, version);
    for (std::uint32_t i = 0; i < fatCount; ++i) {
        Pages::putU32(header, 12 + i * 4, fatPages[i]);
    }
    for (std::size_t k = 0; k < freePages.size(); ++k) {
        const std::uint32_t fatPage = fatPages[k / perPage];
        Pages::putU32(pages.pages[fatPage], static_cast<std::size_t>(k % perPage) * 4,
                      freePages[k]);
    }
}

/// Writes a blob chain (256-byte chunks) into an object stream.
inline void writeChunks(std::span<std::uint8_t> stream, std::uint32_t firstChunk,
                        std::span<const std::uint8_t> payload) {
    std::size_t offset = 0;
    std::uint32_t chunk = firstChunk;
    while (true) {
        const std::size_t used = std::min<std::size_t>(250, payload.size() - offset);
        const bool last = offset + used >= payload.size();
        auto record = stream.subspan(static_cast<std::size_t>(chunk) * 256, 256);
        Pages::putU32At(record, 0, last ? 0 : chunk + 1);
        Pages::putU16At(record, 4, static_cast<std::uint16_t>(used));
        std::memcpy(record.data() + 6, payload.data() + offset, used);
        if (last) {
            return;
        }
        offset += used;
        ++chunk;
    }
}

/// Root object stream of 8.3.8: reserved chunk 0, catalog, descriptors.
inline std::vector<std::uint8_t> makeRootStream(const std::vector<std::string>& descriptors) {
    const std::size_t catalogLength = 32 + 4 + descriptors.size() * 4;
    const std::size_t catalogChunks = (catalogLength + 249) / 250;
    std::vector<std::uint32_t> start(descriptors.size());
    std::uint32_t nextChunk = static_cast<std::uint32_t>(1 + catalogChunks);
    for (std::size_t i = 0; i < descriptors.size(); ++i) {
        start[i] = nextChunk;
        nextChunk += static_cast<std::uint32_t>((descriptors[i].size() + 249) / 250);
    }
    std::vector<std::uint8_t> stream(static_cast<std::size_t>(nextChunk) * 256,
                                     std::uint8_t{0});
    std::vector<std::uint8_t> catalog(catalogLength, std::uint8_t{0});
    std::memcpy(catalog.data(), "ru_RU", 5);
    Pages::putU32(catalog, 32, static_cast<std::uint32_t>(descriptors.size()));
    for (std::size_t i = 0; i < descriptors.size(); ++i) {
        Pages::putU32(catalog, 36 + i * 4, start[i]);
    }
    writeChunks(stream, 1, catalog);
    for (std::size_t i = 0; i < descriptors.size(); ++i) {
        writeChunks(stream, start[i],
                    std::span<const std::uint8_t>(
                        reinterpret_cast<const std::uint8_t*>(descriptors[i].data()),
                        descriptors[i].size()));
    }
    return stream;
}

// ---------------------------------------------------------------------------
// A small 8.3.8 database with three tables:
//   TEST  (no indexes)          NAME NVC(8), QTY N(5)   — two rows
//   BLOBT (no indexes)          DATA I                  — one row, empty blob
//   IDXT  (index on NAME)       NAME NVC(8), QTY N(5)   — one row
// Record layouts: TEST/IDXT are 22 bytes, BLOBT is 9 bytes.
// With `serviceRecord` TEST starts with the free-record head at record 0, as
// in a database the platform created.
// ---------------------------------------------------------------------------

inline void putVariableString(std::vector<std::uint8_t>& record, std::size_t offset,
                              std::uint32_t capacity, std::string_view text) {
    Pages::putU16(record, offset, static_cast<std::uint16_t>(text.size()));
    std::size_t i = 0;
    for (; i < text.size() && i < capacity; ++i) {
        record[offset + 2 + i * 2] = static_cast<std::uint8_t>(text[i]);
        record[offset + 3 + i * 2] = 0;
    }
    for (; i < capacity; ++i) {
        record[offset + 2 + i * 2] = 0x20;
        record[offset + 3 + i * 2] = 0;
    }
}

inline void putPackedNumber(std::vector<std::uint8_t>& record, std::size_t offset,
                            std::uint32_t digits, std::uint32_t value) {
    std::vector<std::uint8_t> d(digits, 0);
    for (std::size_t i = digits; i > 0 && value > 0; --i) {
        d[i - 1] = static_cast<std::uint8_t>(value % 10);
        value /= 10;
    }
    record[offset] = static_cast<std::uint8_t>(0x10 | d[0]);
    std::size_t digit = 1;
    for (std::size_t byte = 1; byte < (digits + 2) / 2; ++byte) {
        const std::uint8_t high = digit < d.size() ? d[digit++] : 0;
        const std::uint8_t low = digit < d.size() ? d[digit++] : 0;
        record[offset + byte] = static_cast<std::uint8_t>((high << 4) | low);
    }
}

inline std::vector<std::uint8_t> makeTestRecord(std::string_view name, std::uint32_t quantity) {
    std::vector<std::uint8_t> record(22, std::uint8_t{0});
    putVariableString(record, 1, 8, name);
    putPackedNumber(record, 19, 5, quantity);
    return record;
}

inline std::vector<std::uint8_t> buildSmallDatabase(std::uint32_t pageSize = 4096,
                                                    bool serviceRecord = false,
                                                    bool withFreePages = false) {
    Pages pages(pageSize);
    pages.alloc(); // 0: file header
    pages.alloc(); // 1: free-page object
    pages.alloc(); // 2: root object

    std::vector<std::uint8_t> testData;
    if (serviceRecord) {
        // Record 0 is the head of the free-record chain in a database created
        // by the platform; its first byte marks it as free.
        std::vector<std::uint8_t> service(22, std::uint8_t{0});
        service[0] = 1;
        testData.insert(testData.end(), service.begin(), service.end());
    }
    for (const auto& record : {makeTestRecord("one", 5), makeTestRecord("two", 10)}) {
        testData.insert(testData.end(), record.begin(), record.end());
    }
    const std::uint32_t testDataPage = writeObject838(pages, testData, false);

    const std::vector<std::uint8_t> blobtData(9, std::uint8_t{0});
    const std::uint32_t blobtDataPage = writeObject838(pages, blobtData, false);
    const std::vector<std::uint8_t> emptyBlob;
    const std::uint32_t blobtBlobPage = writeObject838(pages, emptyBlob, false);

    const std::vector<std::uint8_t> idxtData = makeTestRecord("only", 1);
    const std::uint32_t idxtDataPage = writeObject838(pages, idxtData, false);

    const std::string testDescriptor =
        "{\"TEST\",0,\r\n{\"Fields\",\r\n{\"NAME\",\"NVC\",0,8,0,\"CI\"},\r\n"
        "{\"QTY\",\"N\",0,5,0,\"CS\"}\r\n},\r\n{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," +
        std::to_string(testDataPage) + ",0,0}\r\n}";
    const std::string blobtDescriptor =
        "{\"BLOBT\",0,\r\n{\"Fields\",\r\n{\"DATA\",\"I\",0,0,0,\"CS\"}\r\n},\r\n"
        "{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n{\"Files\"," +
        std::to_string(blobtDataPage) + "," + std::to_string(blobtBlobPage) + ",0}\r\n}";
    const std::string idxtDescriptor =
        "{\"IDXT\",0,\r\n{\"Fields\",\r\n{\"NAME\",\"NVC\",0,8,0,\"CI\"},\r\n"
        "{\"QTY\",\"N\",0,5,0,\"CS\"}\r\n},\r\n{\"Indexes\",\r\n"
        "{\"BYNAME\",1,\r\n{\"NAME\",8}\r\n}\r\n},\r\n{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," +
        std::to_string(idxtDataPage) + ",0,0}\r\n}";

    writeObject838At(pages, 2, makeRootStream({testDescriptor, blobtDescriptor, idxtDescriptor}),
                     false);

    auto& freeObject = pages.pages[1];
    freeObject.assign(pageSize, std::uint8_t{0});
    freeObject[0] = 0x1C;
    freeObject[1] = 0xFF;

    if (withFreePages) {
        // Two pages past every object become free, as after a table rewrite.
        const std::uint32_t first = pages.alloc();
        const std::uint32_t second = pages.alloc();
        writeFreePageObject(pages, {first, second}, 5);
    }

    auto& header = pages.pages[0];
    std::memcpy(header.data(), "1CDBMSV8", 8);
    header[8] = 8;
    header[9] = 3;
    header[10] = 8;
    header[11] = 0;
    Pages::putU32(header, 12, static_cast<std::uint32_t>(pages.pages.size()));
    Pages::putU32(header, 16, 1);
    Pages::putU32(header, 20, pageSize);
    return pages.bytes();
}

/// Database like buildSmallDatabase() but the IDXT table has a real index
/// object holding its single row, so index maintenance can be exercised.
/// IDXT rows: record 0 is the service record, record 1 is ("only", 1).
inline std::vector<std::uint8_t> buildIndexedDatabase(std::uint32_t pageSize = 4096) {
    using namespace v8::storage;
    Pages pages(pageSize);
    pages.alloc(); // 0: file header
    pages.alloc(); // 1: free-page object
    pages.alloc(); // 2: root object

    std::vector<std::uint8_t> testData;
    for (const auto& record : {makeTestRecord("one", 5), makeTestRecord("two", 10)}) {
        testData.insert(testData.end(), record.begin(), record.end());
    }
    const std::uint32_t testDataPage = writeObject838(pages, testData, false);

    const std::vector<std::uint8_t> blobtData(9, std::uint8_t{0});
    const std::uint32_t blobtDataPage = writeObject838(pages, blobtData, false);
    const std::vector<std::uint8_t> emptyBlob;
    const std::uint32_t blobtBlobPage = writeObject838(pages, emptyBlob, false);

    std::vector<std::uint8_t> idxtData(22, std::uint8_t{0});
    idxtData[0] = 1; // service record 0
    const std::vector<std::uint8_t> idxtRow = makeTestRecord("only", 1);
    idxtData.insert(idxtData.end(), idxtRow.begin(), idxtRow.end());
    const std::uint32_t idxtDataPage = writeObject838(pages, idxtData, false);

    // BYNAME over NAME NVC(8) + QTY N(5): 26 + 3 = 29 bytes per key.
    std::u16string error;
    IndexEntry entry;
    entry.record = 1;
    if (!encodeStringSortKey(u"only", entry.key, &error)) {
        return {};
    }
    entry.key.push_back(0x10); // positive zero sign nibble and first digit
    entry.key.push_back(0x00);
    entry.key.push_back(0x01);
    entry.key.resize(29, std::uint8_t{0});
    IndexBuildData index;
    index.keyLength = 29;
    index.unique = true;
    index.entries.push_back(std::move(entry));
    std::vector<std::uint8_t> indexStream;
    if (!buildIndexObjectStream(std::vector<IndexBuildData>{index}, pageSize, indexStream,
                                &error)) {
        return {};
    }
    const std::uint32_t indexPath = writeObject838(pages, indexStream, false);

    const std::string testDescriptor =
        "{\"TEST\",0,\r\n{\"Fields\",\r\n{\"NAME\",\"NVC\",0,8,0,\"CI\"},\r\n"
        "{\"QTY\",\"N\",0,5,0,\"CS\"}\r\n},\r\n{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," +
        std::to_string(testDataPage) + ",0,0}\r\n}";
    const std::string blobtDescriptor =
        "{\"BLOBT\",0,\r\n{\"Fields\",\r\n{\"DATA\",\"I\",0,0,0,\"CS\"}\r\n},\r\n"
        "{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n{\"Files\"," +
        std::to_string(blobtDataPage) + "," + std::to_string(blobtBlobPage) + ",0}\r\n}";
    const std::string idxtDescriptor =
        "{\"IDXT\",0,\r\n{\"Fields\",\r\n{\"NAME\",\"NVC\",0,8,0,\"CI\"},\r\n"
        "{\"QTY\",\"N\",0,5,0,\"CS\"}\r\n},\r\n{\"Indexes\",\r\n"
        "{\"BYNAME\",1,\r\n{\"NAME\",8},\r\n{\"QTY\",5}\r\n}\r\n},\r\n"
        "{\"Recordlock\",\"0\"},\r\n{\"Files\"," +
        std::to_string(idxtDataPage) + ",0," + std::to_string(indexPath) + "}\r\n}";

    writeObject838At(pages, 2, makeRootStream({testDescriptor, blobtDescriptor, idxtDescriptor}),
                     false);

    auto& freeObject = pages.pages[1];
    freeObject.assign(pageSize, std::uint8_t{0});
    freeObject[0] = 0x1C;
    freeObject[1] = 0xFF;

    auto& header = pages.pages[0];
    std::memcpy(header.data(), "1CDBMSV8", 8);
    header[8] = 8;
    header[9] = 3;
    header[10] = 8;
    header[11] = 0;
    Pages::putU32(header, 12, static_cast<std::uint32_t>(pages.pages.size()));
    Pages::putU32(header, 16, 1);
    Pages::putU32(header, 20, pageSize);
    return pages.bytes();
}

// ---------------------------------------------------------------------------
// Minimal file infobase for configuration editing:
//   CONFIG     — three files: `root`, the configuration object and `versions`
//   CONFIGSAVE — empty (one service record), the staged configuration
// Records are 125 bytes: a one-byte deleted flag, then FILENAME NVC(40),
// CREATION DT, MODIFIED DT, ATTRIBUTES N(5), DATASIZE N(20), BINARYDATA I and
// PARTNO N(10).

inline constexpr std::size_t kConfigRecordLength = 125;

inline void putFileRecord(std::span<std::uint8_t> record, std::string_view name,
                          std::uint32_t chunk, std::uint32_t length, std::uint32_t dataSize) {
    // The record starts with the deleted flag; fields follow at offset 1.
    // FILENAME NVC(40): a two-byte length, then space-padded UTF-16 text.
    Pages::putU16At(record, 1, static_cast<std::uint16_t>(name.size()));
    for (std::size_t i = 0; i < 40; ++i) {
        const auto ch = i < name.size() ? static_cast<char16_t>(
                                              static_cast<unsigned char>(name[i]))
                                        : u' ';
        Pages::putU16At(record, 3 + i * 2, static_cast<std::uint16_t>(ch));
    }
    std::vector<std::uint8_t> buffer(record.begin(), record.end());
    putPackedNumber(buffer, 97, 5, 0);           // ATTRIBUTES
    putPackedNumber(buffer, 100, 20, dataSize);  // DATASIZE
    Pages::putU32(buffer, 111, chunk);           // BINARYDATA
    Pages::putU32(buffer, 115, length);
    putPackedNumber(buffer, 119, 10, 0);         // PARTNO
    std::copy(buffer.begin(), buffer.end(), record.begin());
}

inline std::vector<std::uint8_t> buildConfigDatabase(std::uint32_t pageSize = 4096) {
    Pages pages(pageSize);
    pages.alloc(); // 0: file header
    pages.alloc(); // 1: free-page object
    pages.alloc(); // 2: root object

    const std::string configUuid = "d8fe5572-554a-4485-88ea-09c0d601e7d9";
    const std::string rootText = "{2," + configUuid + ",}";
    const std::string configText = "{2,\r\n{" + configUuid +
                                   "},\r\n{cf4abea6-37b2-11d4-940f-008048da11f9,0}\r\n}";
    const std::string versionsText =
        "{1,4,\"\",00000000-0000-0000-0000-000000000001,\"root\","
        "00000000-0000-0000-0000-000000000002,\"" +
        configUuid + "\",00000000-0000-0000-0000-000000000003,\"versions\","
                     "00000000-0000-0000-0000-000000000004}";

    std::vector<std::uint8_t> blobStream(256, std::uint8_t{0}); // chunk 0: end marker
    auto addBlob = [&blobStream](std::string_view text) {
        const std::vector<std::uint8_t> payload = v8test::storedDeflate(
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
        const std::uint32_t first = static_cast<std::uint32_t>(blobStream.size() / 256);
        std::size_t offset = 0;
        std::uint32_t chunk = first;
        while (true) {
            const std::size_t used = std::min<std::size_t>(250, payload.size() - offset);
            const bool last = offset + used >= payload.size();
            std::array<std::uint8_t, 256> block{};
            Pages::putU32At(block, 0, last ? 0 : chunk + 1);
            Pages::putU16At(block, 4, static_cast<std::uint16_t>(used));
            std::memcpy(block.data() + 6, payload.data() + offset, used);
            blobStream.insert(blobStream.end(), block.begin(), block.end());
            if (last) {
                break;
            }
            offset += used;
            ++chunk;
        }
        return std::pair<std::uint32_t, std::uint32_t>(
            first, static_cast<std::uint32_t>(payload.size()));
    };

    std::vector<std::uint8_t> configData;
    auto addFile = [&](std::string_view name, std::string_view text) {
        const auto [chunk, length] = addBlob(text);
        std::vector<std::uint8_t> record(kConfigRecordLength, std::uint8_t{0});
        putFileRecord(record, name, chunk, length, static_cast<std::uint32_t>(text.size()));
        configData.insert(configData.end(), record.begin(), record.end());
    };
    addFile("root", rootText);
    addFile(configUuid, configText);
    addFile("versions", versionsText);

    const std::uint32_t configDataPage = writeObject838(pages, configData, false);
    const std::uint32_t configBlobPage = writeObject838(pages, blobStream, false);

    std::vector<std::uint8_t> stagedData(kConfigRecordLength, std::uint8_t{0});
    stagedData[0] = 1; // service record: the head of the free-record chain
    const std::uint32_t stagedDataPage = writeObject838(pages, stagedData, false);
    const std::vector<std::uint8_t> emptyBlob(256, std::uint8_t{0});
    const std::uint32_t stagedBlobPage = writeObject838(pages, emptyBlob, false);

    const std::string fileFields =
        "{\"Fields\",\r\n"
        "{\"FILENAME\",\"NVC\",0,40,0,\"CI\"},\r\n"
        "{\"CREATION\",\"DT\",0,0,0,\"CS\"},\r\n"
        "{\"MODIFIED\",\"DT\",0,0,0,\"CS\"},\r\n"
        "{\"ATTRIBUTES\",\"N\",0,5,0,\"CS\"},\r\n"
        "{\"DATASIZE\",\"N\",0,20,0,\"CS\"},\r\n"
        "{\"BINARYDATA\",\"I\",0,0,0,\"CS\"},\r\n"
        "{\"PARTNO\",\"N\",0,10,0,\"CS\"}\r\n},\r\n";
    const std::string configDescriptor =
        "{\"CONFIG\",0,\r\n" + fileFields + "{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," + std::to_string(configDataPage) + "," + std::to_string(configBlobPage) +
        ",0}\r\n}";
    const std::string stagedDescriptor =
        "{\"CONFIGSAVE\",0,\r\n" + fileFields +
        "{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," + std::to_string(stagedDataPage) + "," + std::to_string(stagedBlobPage) +
        ",0}\r\n}";

    writeObject838At(pages, 2, makeRootStream({configDescriptor, stagedDescriptor}), false);

    auto& freeObject = pages.pages[1];
    freeObject.assign(pageSize, std::uint8_t{0});
    freeObject[0] = 0x1C;
    freeObject[1] = 0xFF;

    auto& header = pages.pages[0];
    std::memcpy(header.data(), "1CDBMSV8", 8);
    header[8] = 8;
    header[9] = 3;
    header[10] = 8;
    header[11] = 0;
    Pages::putU32(header, 12, static_cast<std::uint32_t>(pages.pages.size()));
    Pages::putU32(header, 16, 1);
    Pages::putU32(header, 20, pageSize);
    return pages.bytes();
}

/// Database with the file tables a real infobase keeps its metadata in, so the
/// "create a catalog in the database" path (ADR-0031) can be exercised:
///   CONFIG       — root, the configuration and `versions`
///   CONFIGSAVE   — empty (one service record)
///   PARAMS       — `DBNames` plus one derived cache that the writer drops
///   DBSCHEMA     — schema text in SERIALIZEDDATA
///   SCHEMASTORAGE— the same text in CURRENTSCHEMA
/// `DBNames` is `{4,{3,...}}`, so the new table gets number 5.
///
/// `configuration == false` builds a base the platform created for a new
/// infobase but never filled with a configuration: `CONFIG` and `CONFIGSAVE`
/// hold only the service record, and the derived caches are absent (ADR-0033).
inline std::vector<std::uint8_t> buildInfileDatabase(std::uint32_t pageSize = 4096,
                                                     bool configuration = true) {
    Pages pages(pageSize);
    pages.alloc(); // 0: file header
    pages.alloc(); // 1: free-page object
    pages.alloc(); // 2: root object

    /// Appends a payload to the blob object of one table.
    struct Blobs {
        std::vector<std::uint8_t> stream = std::vector<std::uint8_t>(256, std::uint8_t{0});
        std::pair<std::uint32_t, std::uint32_t> add(std::span<const std::uint8_t> payload) {
            const std::uint32_t first = static_cast<std::uint32_t>(stream.size() / 256);
            std::size_t offset = 0;
            std::uint32_t chunk = first;
            while (true) {
                const std::size_t used = std::min<std::size_t>(250, payload.size() - offset);
                const bool last = offset + used >= payload.size();
                std::array<std::uint8_t, 256> block{};
                Pages::putU32At(block, 0, last ? 0 : chunk + 1);
                Pages::putU16At(block, 4, static_cast<std::uint16_t>(used));
                if (used != 0) {
                    std::memcpy(block.data() + 6, payload.data() + offset, used);
                }
                stream.insert(stream.end(), block.begin(), block.end());
                if (last) {
                    break;
                }
                offset += used;
                ++chunk;
            }
            return {first, static_cast<std::uint32_t>(payload.size())};
        }
    };

    const std::string configUuid = "d8fe5572-554a-4485-88ea-09c0d601e7d9";
    const std::string rootText = "{2," + configUuid + ",}";
    const std::string configText = "{2,\r\n{" + configUuid +
                                   "},\r\n{cf4abea6-37b2-11d4-940f-008048da11f9,0}\r\n}";
    const std::string versionsText =
        "{1,4,\"\",00000000-0000-0000-0000-000000000001,\"root\","
        "00000000-0000-0000-0000-000000000002,\"" +
        configUuid + "\",00000000-0000-0000-0000-000000000003,\"versions\","
                     "00000000-0000-0000-0000-000000000004}";
    const std::string dbNamesText =
        "{4,\r\n{3,\r\n{00000000-0000-0000-0000-000000000011,\"STTSettings\",1},\r\n"
        "{00000000-0000-0000-0000-000000000012,\"Fld\",2},\r\n"
        "{00000000-0000-0000-0000-000000000013,\"Fld\",3}\r\n}\r\n}";
    const std::string cacheText =
        "{0,\r\n{26,e61ef7b8-f3e1-4f4b-8ac7-676e90524997,\r\n{\"Pattern\",\r\n"
        "{\"#\",b6c3f16f-04ad-47b9-b812-d02f5730bc58}\r\n}\r\n}\r\n}";
    const std::string schemaText =
        "{0,\r\n{2,\r\n{\"TEST\",\"N\",2,\"\",\r\n{0},\r\n{0},\"\",0,0},\r\n"
        "{\"TEST2\",\"N\",3,\"\",\r\n{0},\r\n{0},\"\",0,0}\r\n}\r\n}";

    const std::string fileFields =
        "{\"Fields\",\r\n"
        "{\"FILENAME\",\"NVC\",0,40,0,\"CI\"},\r\n"
        "{\"CREATION\",\"DT\",0,0,0,\"CS\"},\r\n"
        "{\"MODIFIED\",\"DT\",0,0,0,\"CS\"},\r\n"
        "{\"ATTRIBUTES\",\"N\",0,5,0,\"CS\"},\r\n"
        "{\"DATASIZE\",\"N\",0,20,0,\"CS\"},\r\n"
        "{\"BINARYDATA\",\"I\",0,0,0,\"CS\"},\r\n"
        "{\"PARTNO\",\"N\",0,10,0,\"CS\"}\r\n},\r\n";

    // CONFIG: three files of the applied configuration, or only the service
    // record when the platform created the base but no configuration was
    // written into it yet.
    Blobs configBlobs;
    std::vector<std::uint8_t> configData;
    auto addConfigFile = [&](std::string_view name, std::string_view text) {
        const std::vector<std::uint8_t> payload = v8test::storedDeflate(
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
        const auto [chunk, length] = configBlobs.add(payload);
        std::vector<std::uint8_t> record(kConfigRecordLength, std::uint8_t{0});
        putFileRecord(record, name, chunk, length, static_cast<std::uint32_t>(text.size()));
        configData.insert(configData.end(), record.begin(), record.end());
    };
    if (configuration) {
        addConfigFile("root", rootText);
        addConfigFile(configUuid, configText);
        addConfigFile("versions", versionsText);
    } else {
        configData.assign(kConfigRecordLength, std::uint8_t{0});
        configData[0] = 1;
    }
    const std::uint32_t configDataPage = writeObject838(pages, configData, false);
    const std::uint32_t configBlobPage = writeObject838(pages, configBlobs.stream, false);

    // CONFIGSAVE: only the service record.
    std::vector<std::uint8_t> stagedData(kConfigRecordLength, std::uint8_t{0});
    stagedData[0] = 1;
    const std::uint32_t stagedDataPage = writeObject838(pages, stagedData, false);
    const std::vector<std::uint8_t> emptyBlob(256, std::uint8_t{0});
    const std::uint32_t stagedBlobPage = writeObject838(pages, emptyBlob, false);

    // PARAMS: the service record, DBNames and one derived cache.
    Blobs paramsBlobs;
    std::vector<std::uint8_t> paramsData(kConfigRecordLength, std::uint8_t{0});
    paramsData[0] = 1; // service record: the head of the free-record chain
    auto addParamsFile = [&](std::string_view name, std::string_view text) {
        const std::vector<std::uint8_t> payload = v8test::storedDeflate(
            std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(text.data()), text.size()));
        const auto [chunk, length] = paramsBlobs.add(payload);
        std::vector<std::uint8_t> record(kConfigRecordLength, std::uint8_t{0});
        putFileRecord(record, name, chunk, length, static_cast<std::uint32_t>(text.size()));
        paramsData.insert(paramsData.end(), record.begin(), record.end());
    };
    addParamsFile("DBNames", dbNamesText);
    if (configuration) {
        addParamsFile("cache", cacheText);
    }
    const std::uint32_t paramsDataPage = writeObject838(pages, paramsData, false);
    const std::uint32_t paramsBlobPage = writeObject838(pages, paramsBlobs.stream, false);

    // DBSCHEMA: one row with the schema text, stored uncompressed like the
    // platform does.
    Blobs schemaBlobs;
    const auto [schemaChunk, schemaLength] = schemaBlobs.add(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(schemaText.data()), schemaText.size()));
    std::vector<std::uint8_t> schemaData(9, std::uint8_t{0});
    Pages::putU32(schemaData, 1, schemaChunk);
    Pages::putU32(schemaData, 5, schemaLength);
    const std::uint32_t schemaDataPage = writeObject838(pages, schemaData, false);
    const std::uint32_t schemaBlobPage = writeObject838(pages, schemaBlobs.stream, false);

    // SCHEMASTORAGE: the same text in CURRENTSCHEMA.
    Blobs storageBlobs;
    const auto [storageChunk, storageLength] = storageBlobs.add(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(schemaText.data()), schemaText.size()));
    std::vector<std::uint8_t> storageData(37, std::uint8_t{0});
    putPackedNumber(storageData, 1, 10, 1);   // SCHEMAID
    putPackedNumber(storageData, 7, 10, 1);   // STATUS
    Pages::putU32(storageData, 13, storageChunk);
    Pages::putU32(storageData, 17, storageLength);
    const std::uint32_t storageDataPage = writeObject838(pages, storageData, false);
    const std::uint32_t storageBlobPage = writeObject838(pages, storageBlobs.stream, false);

    const std::string configDescriptor =
        "{\"CONFIG\",0,\r\n" + fileFields + "{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," + std::to_string(configDataPage) + "," + std::to_string(configBlobPage) +
        ",0}\r\n}";
    const std::string stagedDescriptor =
        "{\"CONFIGSAVE\",0,\r\n" + fileFields +
        "{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," + std::to_string(stagedDataPage) + "," + std::to_string(stagedBlobPage) +
        ",0}\r\n}";
    const std::string paramsDescriptor =
        "{\"PARAMS\",0,\r\n" + fileFields + "{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," + std::to_string(paramsDataPage) + "," + std::to_string(paramsBlobPage) +
        ",0}\r\n}";
    const std::string schemaDescriptor =
        "{\"DBSCHEMA\",0,\r\n{\"Fields\",\r\n{\"SERIALIZEDDATA\",\"I\",0,0,0,\"CS\"}\r\n},\r\n"
        "{\"Indexes\"},\r\n{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," + std::to_string(schemaDataPage) + "," + std::to_string(schemaBlobPage) +
        ",0}\r\n}";
    const std::string storageDescriptor =
        "{\"SCHEMASTORAGE\",0,\r\n{\"Fields\",\r\n"
        "{\"SCHEMAID\",\"N\",0,10,0,\"CS\"},\r\n{\"STATUS\",\"N\",0,10,0,\"CS\"},\r\n"
        "{\"CURRENTSCHEMA\",\"I\",0,0,0,\"CS\"},\r\n{\"NEWGENCREATED\",\"I\",0,0,0,\"CS\"},\r\n"
        "{\"NEWGENDROPPED\",\"I\",0,0,0,\"CS\"}\r\n},\r\n{\"Indexes\"},\r\n"
        "{\"Recordlock\",\"0\"},\r\n"
        "{\"Files\"," + std::to_string(storageDataPage) + "," + std::to_string(storageBlobPage) +
        ",0}\r\n}";

    writeObject838At(pages, 2,
                     makeRootStream({configDescriptor, stagedDescriptor, paramsDescriptor,
                                     schemaDescriptor, storageDescriptor}),
                     false);

    auto& freeObject = pages.pages[1];
    freeObject.assign(pageSize, std::uint8_t{0});
    freeObject[0] = 0x1C;
    freeObject[1] = 0xFF;

    auto& header = pages.pages[0];
    std::memcpy(header.data(), "1CDBMSV8", 8);
    header[8] = 8;
    header[9] = 3;
    header[10] = 8;
    header[11] = 0;
    Pages::putU32(header, 12, static_cast<std::uint32_t>(pages.pages.size()));
    Pages::putU32(header, 16, 1);
    Pages::putU32(header, 20, pageSize);
    return pages.bytes();
}

/// File infobase created by the platform for a new base but never filled with a
/// configuration: the base that `createInitialConfiguration` starts from
/// (ADR-0033).
inline std::vector<std::uint8_t> buildUninitializedDatabase(std::uint32_t pageSize = 4096) {
    return buildInfileDatabase(pageSize, false);
}

} // namespace v8test

