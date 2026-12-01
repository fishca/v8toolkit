#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace v8::storage {

/// Abstract random access to fixed-size pages of a database file.  The reader
/// works through this interface, so the same code parses the original file and
/// the writable working copy (PageStore) without duplicating the object layout.
class PageSource {
public:
    virtual ~PageSource() = default;

    virtual std::uint32_t pageSize() const = 0;
    virtual std::uint64_t pageCount() const = 0;
    /// Reads a whole page; `buffer` must be pageSize() long.
    virtual bool readPage(std::uint32_t page, std::span<std::uint8_t> buffer,
                          std::u16string* error = nullptr) = 0;
    /// Convenience overload that allocates a page-sized buffer.
    virtual bool readPage(std::uint32_t page, std::vector<std::uint8_t>& out,
                          std::u16string* error = nullptr);
};

/// Read-only random access to a 1CD file split into fixed-size pages.
///
/// The page size is a property of the database header, so the caller sets it
/// after parsing; before that the file is addressable by byte offset only.
/// The class is not thread-safe: one instance belongs to one session.
class PageFile : public PageSource {
public:
    /// Opens the file and records its size.  On failure fills `error` and
    /// returns nullptr.
    static std::shared_ptr<PageFile> open(const std::filesystem::path& path,
                                          std::u16string* error = nullptr);

    PageFile(const PageFile&) = delete;
    PageFile& operator=(const PageFile&) = delete;

    std::uint64_t byteSize() const {
        return byte_size_;
    }
    std::uint32_t pageSize() const override {
        return page_size_;
    }
    void setPageSize(std::uint32_t size) {
        page_size_ = size;
    }
    /// Total number of pages; valid once the page size is known.
    std::uint64_t pageCount() const override {
        return page_size_ == 0 ? 0 : byte_size_ / page_size_;
    }
    const std::filesystem::path& path() const {
        return path_;
    }

    /// Reads exactly `buffer.size()` bytes at the absolute offset.
    bool readAt(std::uint64_t offset, std::span<std::uint8_t> buffer,
                std::u16string* error = nullptr);

    /// Reads a whole page; `buffer` must be pageSize() long.
    bool readPage(std::uint32_t page, std::span<std::uint8_t> buffer,
                  std::u16string* error = nullptr) override;

    /// Convenience overload that allocates a page-sized buffer.
    bool readPage(std::uint32_t page, std::vector<std::uint8_t>& out,
                  std::u16string* error = nullptr) override;

private:
    PageFile(std::filesystem::path path, std::uint64_t byte_size);

    std::filesystem::path path_;
    std::ifstream stream_;
    std::uint64_t byte_size_ = 0;
    std::uint32_t page_size_ = 0;
};

} // namespace v8::storage
