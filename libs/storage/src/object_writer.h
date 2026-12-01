#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "page_store.h"

namespace v8::storage {

class FreePageSpace;

/// Version counters of an object header page; three 32-bit words for 8.3.8
/// objects.  Used by the repacker to keep the original counters.
struct ObjectVersions {
    std::uint32_t first = 0;
    std::uint32_t second = 0;
    std::uint32_t third = 0;
};

/// Writes 8.3.8 object streams into the pages of a working copy.
///
/// Without a free-page space the writer appends data pages at the end of the
/// file and leaves the pages of a rewritten object as garbage until `repack`
/// (ADR-0024).  With one it takes page numbers from the database's free-page
/// list and returns the pages of a rewritten object to it, so a rewrite of the
/// same size keeps the file from growing (ADR-0029).  In-place writes of a
/// constant length patch only the data pages that actually changed.
class ObjectWriter {
public:
    explicit ObjectWriter(std::shared_ptr<PageStore> store);
    /// `freePages` must outlive the writer; the repacker writes a blank file
    /// and keeps the append-only constructor.
    ObjectWriter(std::shared_ptr<PageStore> store, FreePageSpace* freePages);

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

    /// Hands out `count` page numbers; the pages are filled by the caller.
    bool allocatePages(std::uint32_t count, std::vector<std::uint32_t>& pages,
                       std::u16string* error);
    /// Returns every page the current version of the object occupies.
    bool releaseObjectPages(std::uint32_t block, std::u16string* error);

    std::shared_ptr<PageStore> store_;
    FreePageSpace* free_pages_ = nullptr;
};

} // namespace v8::storage
