#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

#include "page_store.h"
#include "v8/storage/free_pages.h"

namespace v8::storage {

/// Writable free-page list of an 8.3.8 database.
///
/// The list behaves as a stack (free_pages.h, 1cd-format.md §4.7): allocate()
/// takes page numbers off the top, release() pushes them back.  The file is
/// touched only in flush(), which writes page 1 and the list's allocation
/// pages; between the edits the list lives in memory, so a failed edit session
/// never leaves a half-written list behind.
///
/// Allocation policy: pages are taken from the list first, and only when it is
/// exhausted are zero pages appended at the end of the file.  Freed pages that
/// do not fit into the object's capacity are dropped: they stay in the file as
/// garbage, exactly as they did before the list was written.
class FreePageSpace {
public:
    /// Reads page 1 of `store`.  Fails when the page is not a free-page object,
    /// so a file whose bookkeeping we do not understand is never rewritten.
    static std::unique_ptr<FreePageSpace> load(std::shared_ptr<PageStore> store,
                                               std::u16string* error);

    /// Hands out `count` page numbers: the top of the list first, then fresh
    /// pages appended at the end of the file.  The pages are not written here.
    bool allocate(std::uint32_t count, std::vector<std::uint32_t>& pages, std::u16string* error);

    /// Returns pages to the list.  Service pages (< 3), pages outside the file
    /// and pages that are already listed are ignored, so a damaged object
    /// cannot break the list.
    void release(std::span<const std::uint32_t> pages);

    /// Pages currently in the list; `0` means the file has no free pages.
    std::size_t count() const {
        return entries_.size();
    }
    /// True when the list differs from the one read from the file.
    bool dirty() const {
        return entries_ != original_;
    }

    /// Writes the allocation pages and page 1 and bumps the list version.
    /// Allocation pages that the list has grown to need are appended at the
    /// end of the file, so the caller must refresh the page count in the
    /// database header afterwards (ObjectWriter::syncHeaderPageCount).
    bool flush(std::u16string* error);

private:
    FreePageSpace(std::shared_ptr<PageStore> store, FreePageList list);

    std::shared_ptr<PageStore> store_;
    /// Entries of the list; the back is the next page to hand out.
    std::vector<std::uint32_t> entries_;
    /// Entries as read from the file, to tell a real change from a no-op.
    std::vector<std::uint32_t> original_;
    /// Pages of the list's own allocation table.  Never listed and never freed.
    std::vector<std::uint32_t> fat_pages_;
    /// The same pages as entries_, for O(1) deduplication in release().
    std::unordered_set<std::uint32_t> listed_;
    std::uint32_t version_ = 0;
};

} // namespace v8::storage
