#include "object_writer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string_view>

#include "free_page_space.h"
#include "object_reader.h"
#include "v8/storage/bytes.h"

namespace v8::storage {
namespace {

constexpr std::uint8_t kSignatureByte0 = 0x1C;
constexpr std::uint8_t kSignatureData = 0xFD;
/// Header page of an 8.3.8 object: signature, fat level, three versions,
/// 64-bit length and the allocation table.
constexpr std::size_t kHeaderFixedPart = 24;
/// Page count of the database is a 32-bit field of the file header.
constexpr std::size_t kDatabasePageCountOffset = 12;

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

std::u16string describeBlock(std::uint32_t block) {
    return u" (страница " + ascii(std::to_string(block)) + u")";
}

} // namespace

ObjectWriter::ObjectWriter(std::shared_ptr<PageStore> store) : store_(std::move(store)) {}

ObjectWriter::ObjectWriter(std::shared_ptr<PageStore> store, FreePageSpace* freePages)
    : store_(std::move(store)), free_pages_(freePages) {}

bool ObjectWriter::allocatePages(std::uint32_t count, std::vector<std::uint32_t>& pages,
                                 std::u16string* error) {
    pages.clear();
    if (count == 0) {
        return true;
    }
    if (free_pages_ != nullptr) {
        return free_pages_->allocate(count, pages, error);
    }
    std::uint32_t first = 0;
    if (!store_->appendPages(count, &first, error)) {
        return false;
    }
    pages.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        pages.push_back(first + i);
    }
    return true;
}

bool ObjectWriter::releaseObjectPages(std::uint32_t block, std::u16string* error) {
    auto reader = ObjectReader::open(store_, DatabaseFormat::Version8_3_8, block, error);
    if (!reader) {
        return false;
    }
    std::vector<std::uint32_t> pages = reader->dataPages();
    const std::vector<std::uint32_t>& allocation = reader->allocationPages();
    pages.insert(pages.end(), allocation.begin(), allocation.end());
    free_pages_->release(pages);
    return true;
}

bool ObjectWriter::readAll(std::uint32_t block, std::vector<std::uint8_t>& out,
                           std::u16string* error) {
    auto reader = ObjectReader::open(store_, DatabaseFormat::Version8_3_8, block, error);
    if (!reader) {
        return false;
    }
    return reader->readAll(out, error);
}

bool ObjectWriter::bumpVersion(std::uint32_t block, std::u16string* error) {
    const std::uint32_t pageSize = store_->pageSize();
    std::vector<std::uint8_t> header(pageSize);
    if (!store_->readPage(block, header, error)) {
        return false;
    }
    const std::uint32_t version = ByteReader::u32At(header, 4);
    ByteWriter::u32At(header, 4, version + 1);
    return store_->writePage(block, header, error);
}

bool ObjectWriter::syncHeaderPageCount(std::u16string* error) {
    const std::uint32_t pageSize = store_->pageSize();
    if (pageSize == 0) {
        setError(error, u"Размер страницы ещё не известен");
        return false;
    }
    std::vector<std::uint8_t> header(pageSize);
    if (!store_->readPage(0, header, error)) {
        return false;
    }
    ByteWriter::u32At(header, kDatabasePageCountOffset,
                      static_cast<std::uint32_t>(store_->pageCount()));
    if (!store_->writePage(0, header, error)) {
        return false;
    }
    std::fprintf(stderr, "DIAG sync page0 count=%u\n",
                 static_cast<unsigned>(store_->pageCount()));
    return true;
}

bool ObjectWriter::writeAll(std::uint32_t block, std::span<const std::uint8_t> stream,
                            std::u16string* error) {
    return writeAllImpl(block, stream, nullptr, error);
}

bool ObjectWriter::writeAll(std::uint32_t block, std::span<const std::uint8_t> stream,
                            const ObjectVersions& versions, std::u16string* error) {
    return writeAllImpl(block, stream, &versions, error);
}

bool ObjectWriter::writeAllImpl(std::uint32_t block, std::span<const std::uint8_t> stream,
                                const ObjectVersions* versions, std::u16string* error) {
    const std::uint32_t pageSize = store_->pageSize();
    if (pageSize == 0) {
        setError(error, u"Размер страницы ещё не известен");
        return false;
    }
    if (stream.size() > 0xFFFFFFFFull) {
        setError(error, u"Объект больше 4 ГиБ: так 1CD не умеет" + describeBlock(block));
        return false;
    }

    ObjectVersions counters;
    if (versions != nullptr) {
        counters = *versions;
    } else {
        std::vector<std::uint8_t> oldHeader(pageSize);
        if (!store_->readPage(block, oldHeader, error)) {
            return false;
        }
        counters.first = ByteReader::u32At(oldHeader, 4);
        counters.second = ByteReader::u32At(oldHeader, 8);
        counters.third = ByteReader::u32At(oldHeader, 12);
        ++counters.first;
    }

    const std::uint64_t length = stream.size();
    const std::uint64_t dataPages = length == 0 ? 0 : (length + pageSize - 1) / pageSize;
    const std::uint64_t fatCapacity = pageSize / 4 - kHeaderFixedPart / 4;
    const std::uint64_t entriesPerFatPage = pageSize / 4;

    std::uint16_t fatLevel = 0;
    std::uint64_t fatPages = 0;
    if (dataPages > fatCapacity) {
        fatLevel = 1;
        fatPages = (dataPages + entriesPerFatPage - 1) / entriesPerFatPage;
        if (fatPages > fatCapacity) {
            setError(error, u"Объект слишком велик для одной страницы размещения" +
                                describeBlock(block));
            return false;
        }
    }

    // The pages of the old version are freed before the new ones are taken, so
    // a rewrite of the same size gets them back and the file does not grow.
    // Everything up to the new header page still names the old pages; the
    // caller works on a private copy, so only the committed file has to be
    // consistent.
    if (free_pages_ != nullptr && !releaseObjectPages(block, error)) {
        return false;
    }

    std::vector<std::uint32_t> pageNumbers;
    if (!allocatePages(static_cast<std::uint32_t>(dataPages), pageNumbers, error)) {
        return false;
    }

    std::vector<std::uint32_t> fatPageNumbers;
    if (!allocatePages(static_cast<std::uint32_t>(fatPages), fatPageNumbers, error)) {
        return false;
    }

    // Data pages: the last one carries the tail of the stream.
    std::vector<std::uint8_t> page(pageSize);
    for (std::uint32_t i = 0; i < dataPages; ++i) {
        std::fill(page.begin(), page.end(), std::uint8_t{0});
        const std::size_t offset = static_cast<std::size_t>(i) * pageSize;
        const std::size_t count = std::min<std::size_t>(pageSize, stream.size() - offset);
        std::memcpy(page.data(), stream.data() + offset, count);
        if (!store_->writePage(pageNumbers[i], page, error)) {
            return false;
        }
    }

    // Allocation pages of the second level: plain arrays of data page numbers.
    for (std::uint32_t i = 0; i < fatPages; ++i) {
        std::fill(page.begin(), page.end(), std::uint8_t{0});
        const std::uint64_t firstEntry = static_cast<std::uint64_t>(i) * entriesPerFatPage;
        const std::uint64_t count =
            std::min<std::uint64_t>(entriesPerFatPage, dataPages - firstEntry);
        for (std::uint64_t j = 0; j < count; ++j) {
            ByteWriter::u32At(page, static_cast<std::size_t>(j) * 4,
                              pageNumbers[static_cast<std::size_t>(firstEntry + j)]);
        }
        if (!store_->writePage(fatPageNumbers[i], page, error)) {
            return false;
        }
    }

    std::vector<std::uint8_t> header(pageSize);
    std::fill(header.begin(), header.end(), std::uint8_t{0});
    header[0] = kSignatureByte0;
    header[1] = kSignatureData;
    ByteWriter::u16At(header, 2, fatLevel);
    ByteWriter::u32At(header, 4, counters.first);
    ByteWriter::u32At(header, 8, counters.second);
    ByteWriter::u32At(header, 12, counters.third);
    ByteWriter::u64At(header, 16, length);
    if (fatLevel == 0) {
        for (std::size_t i = 0; i < pageNumbers.size(); ++i) {
            ByteWriter::u32At(header, kHeaderFixedPart + i * 4, pageNumbers[i]);
        }
    } else {
        for (std::size_t i = 0; i < fatPageNumbers.size(); ++i) {
            ByteWriter::u32At(header, kHeaderFixedPart + i * 4, fatPageNumbers[i]);
        }
    }
    if (!store_->writePage(block, header, error)) {
        return false;
    }
    return syncHeaderPageCount(error);
}

bool ObjectWriter::writeRange(std::uint32_t block, std::uint64_t offset,
                              std::span<const std::uint8_t> bytes, std::u16string* error) {
    auto reader = ObjectReader::open(store_, DatabaseFormat::Version8_3_8, block, error);
    if (!reader) {
        return false;
    }
    if (offset > reader->length() || bytes.size() > reader->length() - offset) {
        setError(error, u"Правка за пределами объекта данных" + describeBlock(block));
        return false;
    }
    if (bytes.empty()) {
        return true;
    }

    const std::uint32_t pageSize = store_->pageSize();
    const std::vector<std::uint32_t>& pages = reader->dataPages();
    std::vector<std::uint8_t> page(pageSize);
    std::size_t done = 0;
    while (done < bytes.size()) {
        const std::uint64_t absolute = offset + done;
        const std::size_t index = static_cast<std::size_t>(absolute / pageSize);
        const std::size_t within = static_cast<std::size_t>(absolute % pageSize);
        if (index >= pages.size()) {
            setError(error, u"Таблица размещения объекта не содержит нужной страницы" +
                                describeBlock(block));
            return false;
        }
        const std::size_t count = std::min<std::size_t>(pageSize - within, bytes.size() - done);
        if (!store_->readPage(pages[index], page, error)) {
            return false;
        }
        std::memcpy(page.data() + within, bytes.data() + done, count);
        if (!store_->writePage(pages[index], page, error)) {
            return false;
        }
        done += count;
    }
    return bumpVersion(block, error);
}

} // namespace v8::storage
