#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "v8/storage/index.h"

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

} // namespace v8test
