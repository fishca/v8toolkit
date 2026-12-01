#include "object_reader.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "v8/storage/bytes.h"

namespace v8::storage {
namespace {

constexpr std::uint32_t kLegacyPageSize = 4096;
/// The legacy allocation table page holds a 32-bit page count followed by page
/// numbers; one page therefore addresses 1023 data pages of 4 KiB.
constexpr std::uint32_t kLegacyFatCapacity = kLegacyPageSize / 4 - 1;

void setError(std::u16string* error, const char* text) {
    if (error != nullptr) {
        *error = std::u16string(text, text + std::strlen(text));
    }
}

void setErrorForBlock(std::u16string* error, const char* text, std::uint32_t block) {
    if (error == nullptr) {
        return;
    }
    const std::string digits = std::to_string(block);
    *error = std::u16string(text, text + std::strlen(text)) + u" (страница " +
             std::u16string(digits.begin(), digits.end()) + u")";
}

} // namespace

ObjectReader::ObjectReader(std::shared_ptr<PageSource> file, std::uint32_t pageSize,
                           std::vector<std::uint32_t> pages,
                           std::vector<std::uint32_t> allocationPages, std::uint64_t length)
    : file_(std::move(file)), page_size_(pageSize), data_pages_(std::move(pages)),
      allocation_pages_(std::move(allocationPages)), length_(length) {}

std::shared_ptr<ObjectReader> ObjectReader::open(std::shared_ptr<PageSource> file,
                                                 DatabaseFormat format, std::uint32_t block,
                                                 std::u16string* error) {
    if (file == nullptr || file->pageSize() == 0) {
        setError(error, "Файл базы не открыт или размер страницы не определён");
        return nullptr;
    }
    const std::uint32_t pageSize =
        format == DatabaseFormat::Version8_3_8 ? file->pageSize() : kLegacyPageSize;

    std::vector<std::uint8_t> header;
    if (!file->readPage(block, header, error)) {
        setErrorForBlock(error, "Не удалось прочитать страницу заголовка объекта", block);
        return nullptr;
    }

    if (format == DatabaseFormat::Version8_3_8) {
        if (header.size() < 24) {
            setErrorForBlock(error, "Страница заголовка объекта слишком коротка", block);
            return nullptr;
        }
        if (header[0] != 0x1C || header[1] != 0xFF) {
            if (header[0] != 0x1C || header[1] != 0xFD) {
                setErrorForBlock(error, "Страница не является заголовком объекта данных", block);
                return nullptr;
            }
        } else {
            setErrorForBlock(error, "Страница принадлежит таблице свободных блоков", block);
            return nullptr;
        }

        const std::uint16_t fatLevel = ByteReader::u16At(header, 2);
        const std::uint64_t length = ByteReader::u32At(header, 16) |
                                     (static_cast<std::uint64_t>(ByteReader::u32At(header, 20)) << 32);
        const std::uint32_t capacity = pageSize / 4 - 6;
        std::vector<std::uint32_t> pages;
        std::vector<std::uint32_t> allocationPages;

        if (fatLevel == 0) {
            const std::uint64_t needed =
                length == 0 ? 0 : (length + pageSize - 1) / pageSize;
            if (needed > capacity) {
                setErrorForBlock(error, "Таблица размещения объекта не помещается в заголовок",
                                 block);
                return nullptr;
            }
            for (std::uint64_t i = 0; i < needed; ++i) {
                const std::uint32_t page =
                    ByteReader::u32At(header, 24 + static_cast<std::size_t>(i) * 4);
                if (page == 0 || page >= file->pageCount()) {
                    setErrorForBlock(error, "Некорректная страница данных в таблице размещения",
                                     block);
                    return nullptr;
                }
                pages.push_back(page);
            }
        } else if (fatLevel == 1) {
            std::vector<std::uint8_t> fatPage;
            for (std::uint32_t i = 0; i < capacity; ++i) {
                const std::uint32_t page = ByteReader::u32At(header, 24 + i * 4);
                if (page == 0) {
                    break;
                }
                if (page >= file->pageCount()) {
                    setErrorForBlock(error, "Некорректная страница таблицы размещения", block);
                    return nullptr;
                }
                allocationPages.push_back(page);
                if (!file->readPage(page, fatPage, error)) {
                    return nullptr;
                }
                for (std::uint32_t j = 0; j < pageSize / 4; ++j) {
                    const std::uint32_t dataPage = ByteReader::u32At(fatPage, j * 4);
                    if (dataPage == 0) {
                        break;
                    }
                    if (dataPage >= file->pageCount()) {
                        setErrorForBlock(error, "Некорректная страница данных в таблице размещения",
                                         block);
                        return nullptr;
                    }
                    pages.push_back(dataPage);
                }
            }
        } else {
            setErrorForBlock(error, "Многоуровневые таблицы размещения пока не поддерживаются",
                             block);
            return nullptr;
        }

        return std::shared_ptr<ObjectReader>(new ObjectReader(
            std::move(file), pageSize, std::move(pages), std::move(allocationPages), length));
    }

    // Legacy layout: fixed 4 KiB pages, signature "1CDBOBV8".
    if (header.size() < 24 || std::memcmp(header.data(), "1CDBOBV8", 8) != 0) {
        setErrorForBlock(error, "Страница не является заголовком объекта данных", block);
        return nullptr;
    }
    const std::uint64_t length = ByteReader::u32At(header, 8);
    std::vector<std::uint32_t> pages;
    if (length != 0) {
        const std::uint64_t perFat = static_cast<std::uint64_t>(kLegacyFatCapacity) * pageSize;
        const std::uint64_t fatCount = (length + perFat - 1) / perFat;
        const std::uint32_t headerCapacity = (pageSize - 24) / 4;
        if (fatCount > headerCapacity) {
            setErrorForBlock(error, "Таблица размещения объекта не помещается в заголовок", block);
            return nullptr;
        }
        std::vector<std::uint8_t> fatPage;
        for (std::uint64_t i = 0; i < fatCount; ++i) {
            const std::uint32_t fatBlock =
                ByteReader::u32At(header, 24 + static_cast<std::size_t>(i) * 4);
            if (fatBlock == 0 || fatBlock >= file->pageCount()) {
                setErrorForBlock(error, "Некорректная страница таблицы размещения", block);
                return nullptr;
            }
            if (!file->readPage(fatBlock, fatPage, error)) {
                return nullptr;
            }
            std::uint32_t count = ByteReader::u32At(fatPage, 0);
            if (count > kLegacyFatCapacity) {
                setErrorForBlock(error, "Слишком много страниц данных в таблице размещения", block);
                return nullptr;
            }
            for (std::uint32_t j = 0; j < count; ++j) {
                const std::uint32_t dataPage = ByteReader::u32At(fatPage, 4 + j * 4);
                if (dataPage == 0 || dataPage >= file->pageCount()) {
                    setErrorForBlock(error, "Некорректная страница данных в таблице размещения",
                                     block);
                    return nullptr;
                }
                pages.push_back(dataPage);
            }
        }
    }

    return std::shared_ptr<ObjectReader>(
        new ObjectReader(std::move(file), pageSize, std::move(pages), {}, length));
}

bool ObjectReader::readAt(std::uint64_t offset, std::span<std::uint8_t> out,
                          std::u16string* error) const {
    if (offset > length_ || out.size() > length_ - offset) {
        setError(error, "Попытка чтения за пределами объекта данных");
        return false;
    }
    std::size_t done = 0;
    while (done < out.size()) {
        const std::uint64_t absolute = offset + done;
        const std::uint64_t pageIndex = absolute / page_size_;
        const std::uint32_t within = static_cast<std::uint32_t>(absolute % page_size_);
        if (pageIndex >= data_pages_.size()) {
            setError(error, "Таблица размещения объекта не содержит нужной страницы");
            return false;
        }
        const std::uint32_t page = data_pages_[static_cast<std::size_t>(pageIndex)];
        if (!file_->readPage(page, page_buffer_, error)) {
            return false;
        }
        const std::size_t available = page_size_ - within;
        const std::size_t count = std::min<std::size_t>(available, out.size() - done);
        std::memcpy(out.data() + done, page_buffer_.data() + within, count);
        done += count;
    }
    return true;
}

bool ObjectReader::readAll(std::vector<std::uint8_t>& out, std::u16string* error) const {
    if (length_ > static_cast<std::uint64_t>(SIZE_MAX)) {
        setError(error, "Объект данных слишком велик для этой платформы");
        return false;
    }
    out.resize(static_cast<std::size_t>(length_));
    return readAt(0, std::span<std::uint8_t>(out), error);
}

bool ObjectReader::readBlob(std::uint32_t startChunk, std::uint64_t maxLength,
                            std::vector<std::uint8_t>& out, std::u16string* error) const {
    out.clear();
    std::uint32_t chunk = startChunk;
    const std::uint64_t chunkCount = length_ / 256 + 2;
    for (std::uint64_t guard = 0; chunk != 0 && guard < chunkCount; ++guard) {
        const std::uint64_t offset = static_cast<std::uint64_t>(chunk) * 256;
        std::array<std::uint8_t, 256> record{};
        if (!readAt(offset, record, error)) {
            return false;
        }
        const std::uint32_t next = ByteReader::u32At(record, 0);
        std::uint32_t used = ByteReader::u16At(record, 4);
        if (used > 250) {
            setError(error, "Блок BLOB-значения содержит более 250 байт данных");
            return false;
        }
        if (out.size() + used > maxLength) {
            used = static_cast<std::uint32_t>(maxLength - out.size());
        }
        out.insert(out.end(), record.begin() + 6, record.begin() + 6 + used);
        chunk = next;
        if (out.size() >= maxLength) {
            break;
        }
    }
    return true;
}

} // namespace v8::storage
