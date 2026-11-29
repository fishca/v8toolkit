#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace v8::storage {

/// Layout family of a `1C:V8` container.  Version 1.5 files are written by
/// 8.0 - 8.3.15, version 1.6 by 8.3.16 and later: the catalog and block
/// headers grew to 64-bit addressing, the element header itself did not
/// change.
enum class ContainerFormat {
    Unknown,
    Format15,
    Format16,
};

/// "1.5 (1C 8.0 - 8.3.15)" for display, empty for Unknown.
std::u16string containerFormatName(ContainerFormat format);

/// One file inside a container.
struct ContainerElement {
    std::u16string name;
    std::uint64_t header_address = 0;
    std::uint64_t data_address = 0;
    /// false for elements whose payload is empty; `dataAddress` is undefined
    /// in the catalog then.
    bool has_data = false;
    /// Declared payload length in bytes (before decompression).
    std::uint64_t data_size = 0;
    /// Length of the element header block, including the UTF-16 name.
    std::uint64_t header_size = 0;
    /// 1C timestamp: 100 microsecond units since 0001-01-01.  Zero when the
    /// producer did not record a time.
    std::uint64_t creation_ticks = 0;
    std::uint64_t modification_ticks = 0;
    std::uint32_t reserved = 0;
};

struct ContainerInfo {
    ContainerFormat format = ContainerFormat::Unknown;
    /// Page size from the container header, e.g. 512.
    std::uint32_t page_size = 0;
    /// Revision counter, not a format version (the same field is
    /// `storage_ver` in the reference readers).
    std::uint32_t revision = 0;
    std::uint32_t reserved = 0;
    /// v1.6 files start with a 0x1359-byte stub; all addresses are relative
    /// to it.  v1.5 files start at zero.
    std::uint64_t base_offset = 0;
    std::uint64_t file_size = 0;
    std::size_t element_count = 0;
};

/// Read-only reader for `1C:V8` containers: `.cf`, `.cfe`, `.epf`, `.erf`
/// and the nested containers they hold.  The whole file is kept in memory,
/// as in the reference readers, which keeps the block-chain code simple.
///
/// The reader never writes, never follows a dangling address and never
/// trusts a declared size: every access is bounds-checked, and corrupted
/// files produce a diagnostic instead of undefined behaviour.
class Container {
public:
    Container();
    Container(const Container&) = delete;
    Container& operator=(const Container&) = delete;
    Container(Container&&) = delete;
    Container& operator=(Container&&) = delete;
    ~Container();

    /// Opens a container file.  `.cfu` files (a container compressed as a
    /// whole) are recognised and decompressed transparently.
    static std::unique_ptr<Container> open(const std::filesystem::path& path,
                                           std::u16string* error = nullptr);

    /// Parses an in-memory container; used for nested containers and by the
    /// tests.
    static std::unique_ptr<Container> fromBytes(std::vector<std::uint8_t> bytes,
                                                std::u16string* error = nullptr);

    bool isOpen() const {
        return info_.format != ContainerFormat::Unknown;
    }

    const ContainerInfo& info() const {
        return info_;
    }
    const std::vector<ContainerElement>& elements() const {
        return elements_;
    }
    const ContainerElement* at(std::size_t index) const;
    /// Case-insensitive lookup, as in 1C (`root` and `ROOT` are the same
    /// element).
    const ContainerElement* find(std::u16string_view name) const;

    /// Reads the raw payload from the block chain, without decompression.
    bool readData(const ContainerElement& element, std::vector<std::uint8_t>& out,
                  std::u16string* error = nullptr) const;

    /// Reads the element payload and inflates it when it is a raw DEFLATE
    /// stream (all elements of `.cf/.cfe/.epf/.erf` are compressed that way).
    /// `compressed` reports whether decompression happened.
    bool readPayload(const ContainerElement& element, std::vector<std::uint8_t>& out,
                     bool* compressed = nullptr, std::u16string* error = nullptr) const;

    /// Parses an element whose payload is itself a container.
    std::unique_ptr<Container> openNested(const ContainerElement& element,
                                          std::u16string* error = nullptr) const;

    /// Cheap signature check used to classify blobs and detect nested
    /// containers without parsing the catalog.
    static bool looksLikeContainer(std::span<const std::uint8_t> data,
                                   ContainerFormat* format = nullptr);

    /// Converts a 1C timestamp (100 microsecond units since 0001-01-01) to
    /// milliseconds since the Unix epoch; 0 when the value is zero.
    static std::int64_t ticksToUnixMilliseconds(std::uint64_t ticks);

private:
    struct Candidate {
        ContainerFormat format = ContainerFormat::Unknown;
        std::uint64_t base = 0;
    };

    bool parse(const Candidate& candidate, std::u16string* error);
    bool readBlock(std::uint64_t address, std::vector<std::uint8_t>& out,
                   std::u16string* error) const;
    bool readBlockHeader(std::uint64_t address, std::uint64_t* data_size, std::uint64_t* page_size,
                         std::uint64_t* next_address, std::u16string* error) const;
    bool parseElement(std::span<const std::uint8_t> header, ContainerElement& element) const;
    void reset();

    std::vector<std::uint8_t> data_;
    ContainerInfo info_;
    std::vector<ContainerElement> elements_;
};

} // namespace v8::storage
