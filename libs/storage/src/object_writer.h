#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "page_store.h"

namespace v8::storage {

/// Version counters of an object header page; three 32-bit words for 8.3.8
/// objects.  Used by the repacker to keep the original counters.
struct ObjectVersions {
    std::uint32_t first = 0;
    std::uint32_t second = 0;
    std::uint32_t third = 0;
};

/// Writes 8.3.8 object streams into the pages of a working copy.
///
/// The writer never reuses pages: a rewritten object gets a fresh set of data
/// pages appended at the end of the file, and pages that are no longer
/// referenced become garbage until `repack` (ADR-0024).  In-place writes of a
/// constant length patch only the data pages that actually changed.
class ObjectWriter {
public:
    explicit ObjectWriter(std::shared_ptr<PageStore> store);

    /// Reads the whole object stream from the working copy.
    bool readAll(std::uint32_t block, std::vector<std::uint8_t>& out, std::u16string* error);

    /// Replaces the whole object stream.  Keeps the header page number,
    /// rewrites the allocation table and bumps the object version counter.
    bool writeAll(std::uint32_t block, std::span<const std::uint8_t> stream,
                  std::u16string* error);
    /// Same, but writes the given version counters verbatim (repacker).
    bool writeAll(std::uint32_t block, std::span<const std::uint8_t> stream,
                  const ObjectVersions& versions, std::u16string* error);

    /// Rewrites bytes at `offset` inside an existing object of unchanged
    /// length and bumps the object version counter.
    bool writeRange(std::uint32_t block, std::uint64_t offset,
                    std::span<const std::uint8_t> bytes, std::u16string* error);

    /// Bumps the object version counter only (used after a manual page patch).
    bool bumpVersion(std::uint32_t block, std::u16string* error);

    /// Copies the current page count into the database header (offset 12) so
    /// that reopening the working copy passes the size consistency check.
    bool syncHeaderPageCount(std::u16string* error);

private:
    bool writeAllImpl(std::uint32_t block, std::span<const std::uint8_t> stream,
                      const ObjectVersions* versions, std::u16string* error);

    std::shared_ptr<PageStore> store_;
};

} // namespace v8::storage
