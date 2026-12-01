#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "v8/storage/database.h"
#include "v8/storage/page_file.h"

namespace v8::storage {

/// Reader for a 1CD "object": a logical byte stream stored in database pages.
///
/// Two layouts exist.  Legacy objects (before 8.3.8) start with a page whose
/// signature is "1CDBOBV8" and keep a two-level page table.  Objects of 8.3.8
/// and later start with 0x1C 0xFD, use the database page size, and either list
/// data pages directly (fat level 0) or point to second-level tables
/// (fat level 1).
class ObjectReader {
public:
    /// `block` is the database page number of the object header page.
    static std::shared_ptr<ObjectReader> open(std::shared_ptr<PageSource> file,
                                              DatabaseFormat format,
                                              std::uint32_t block,
                                              std::u16string* error = nullptr);

    std::uint64_t length() const {
        return length_;
    }
    std::uint32_t pageSize() const {
        return page_size_;
    }
    /// Data pages of the object in stream order; the write layer needs them to
    /// patch an object in place without rewriting it.
    const std::vector<std::uint32_t>& dataPages() const {
        return data_pages_;
    }
    /// Second-level allocation pages of the object (8.3.8, `fatlevel 1`); those
    /// pages belong to the object as well, so a rewrite must free them too.
    const std::vector<std::uint32_t>& allocationPages() const {
        return allocation_pages_;
    }

    bool readAt(std::uint64_t offset, std::span<std::uint8_t> out,
                std::u16string* error = nullptr) const;

    bool readAll(std::vector<std::uint8_t>& out, std::u16string* error = nullptr) const;

    /// Reads a blob value addressed by a 256-byte chunk index.  Blob chunks are
    /// 256-byte records: u32 next chunk, u16 used length, 250 bytes of data.
    /// Stops at the end of the chain or after `maxLength` bytes.
    bool readBlob(std::uint32_t startChunk, std::uint64_t maxLength,
                  std::vector<std::uint8_t>& out, std::u16string* error = nullptr) const;

private:
    ObjectReader(std::shared_ptr<PageSource> file, std::uint32_t pageSize,
                 std::vector<std::uint32_t> pages, std::vector<std::uint32_t> allocationPages,
                 std::uint64_t length);

    std::shared_ptr<PageSource> file_;
    std::uint32_t page_size_ = 0;
    std::vector<std::uint32_t> data_pages_;
    std::vector<std::uint32_t> allocation_pages_;
    std::uint64_t length_ = 0;
    /// One-page cache: sequential record reads touch the same page repeatedly.
    mutable std::vector<std::uint8_t> page_buffer_;
};

} // namespace v8::storage
