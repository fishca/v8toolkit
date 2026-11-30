#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace v8::metadata::cf {

/// Read-only element storage behind the metadata reader.
///
/// A configuration is a set of files with GUID names: a `1C:V8` container
/// (`.cf`, `.cfe`, `.epf`, `.erf`) holds them in its catalog, a file infobase
/// (`1CD`) holds the same files as rows of the `CONFIG` table.  Both are
/// exposed identically, so `Reader` does not care where the configuration
/// came from.  Payloads are returned decompressed; callers never see the
/// difference between the two layouts.
///
/// The interface is read-only on purpose: v8toolkit does not write
/// configurations yet (ADR-0011), so a source cannot change the file.
class Source {
public:
    Source() = default;
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
    Source(Source&&) = delete;
    Source& operator=(Source&&) = delete;
    virtual ~Source() = default;

    /// Case-insensitive lookup, as in 1C (`root` and `ROOT` are the same
    /// element).
    virtual bool exists(std::u16string_view name) const = 0;

    /// Reads one element and inflates its payload.  Returns false only when
    /// the element is missing or the storage is damaged; the reason is
    /// written to `error` when it is not null.
    virtual bool read(std::u16string_view name, std::vector<std::uint8_t>* payload,
                      std::u16string* error = nullptr) const = 0;

    /// Number of elements the storage holds.
    virtual std::size_t elementCount() const = 0;

    /// Human-readable storage format, e.g. "1.5 (1C 8.0 - 8.3.15)" or
    /// "1CD 8.3.8.0".
    virtual std::u16string formatLabel() const = 0;

    /// Container format version: 15 or 16 for a `1C:V8` container, 0 for a
    /// file infobase, whose format is a database format rather than a
    /// container format.
    virtual int formatVersion() const = 0;

    /// Size of the file the source reads, in bytes.
    virtual std::uint64_t fileSize() const = 0;
};

/// Name 1C gives the data file of a file infobase; the folder is the base.
inline constexpr std::u16string_view kFileInfobaseDataName = u"1Cv8.1CD";

/// Resolves a file infobase folder to the `1Cv8.1CD` it holds.  1C names a
/// file base by its folder, so both the folder and the data file itself are
/// accepted: a directory is resolved to the data file inside it (the name is
/// matched without regard to case, as in 1C), anything else is returned
/// unchanged.  When the folder holds no data file the result is empty and
/// `error` explains what the folder lacks.
std::filesystem::path resolveFileInfobasePath(const std::filesystem::path& path,
                                              std::u16string* error = nullptr);

/// Opens a `1C:V8` container.  `.cfu` files (a container compressed as a
/// whole) are recognised by `storage::Container` and unpacked transparently.
std::unique_ptr<Source> openContainerSource(const std::filesystem::path& path,
                                            std::u16string* error = nullptr);

/// Opens the `CONFIG` table of a `.1CD` file infobase.  Fails when the file
/// is not a database or holds no configuration.
std::unique_ptr<Source> openDatabaseSource(const std::filesystem::path& path,
                                           std::u16string* error = nullptr);

/// Picks the source by the file signature: `1CDBMSV8` means a file infobase,
/// anything else is tried as a container.  The extension is not trusted, so
/// a renamed base still opens.  A file infobase folder is resolved first, so
/// the folder and the `1Cv8.1CD` inside it are interchangeable.
std::unique_ptr<Source> openSource(const std::filesystem::path& path,
                                   std::u16string* error = nullptr);

} // namespace v8::metadata::cf
