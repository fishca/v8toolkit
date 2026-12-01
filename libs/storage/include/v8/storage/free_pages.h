#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "v8/storage/page_file.h"

namespace v8::storage {

/// Free-page list of an 8.3.8 database (page 1).
///
/// Layout, measured on a file the platform itself wrote (see 1cd-format.md
/// §4.7):
///
/// ```
/// 0x00 u32   type = 0x0000FF1C   // bytes 1C FF 00 00: signature and fat level
/// 0x04 u32   count               // how many list entries are in use
/// 0x08 u32   version             // change counter, 0 in a freshly created file
/// 0x0C u32[] fat                 // pages of the list's allocation table
/// ```
///
/// The entries themselves are plain `u32` page numbers stored back to back in
/// the allocation pages: entry `k` lives in `fat[k / (pageSize / 4)]` at offset
/// `(k % (pageSize / 4)) * 4`.  Only the first `count` entries are meaningful;
/// the platform does not clear the slots behind them.  It appends a freed page
/// to the end of the list and takes pages from the end, so the list behaves as
/// a stack.
///
/// The fields were checked against a file written by the platform: its 85
/// entries named exactly the pages that no object's allocation table refers to.
struct FreePageList {
    std::uint32_t count = 0;
    std::uint32_t version = 0;
    std::vector<std::uint32_t> fatPages;
    std::vector<std::uint32_t> pages;
};

/// Entries that fit into one allocation page: `pageSize / 4`.
std::uint64_t freePageEntriesPerFatPage(std::uint32_t pageSize);

/// Allocation pages the object header can name: `pageSize / 4 - 3`.
std::uint64_t freePageFatPagesLimit(std::uint32_t pageSize);

/// Entries the whole object can hold: `(pageSize / 4 - 3) * (pageSize / 4)`.
std::uint64_t freePageCapacity(std::uint32_t pageSize);

/// Reads and validates the free-page list.  Returns false with a Russian
/// description when the page is not an 8.3.8 free-page object, when `count`
/// exceeds the capacity, or when an entry points outside the file, at a
/// service page (0, 1 or 2), at the list's own allocation table or repeats an
/// earlier entry.  An empty list is valid and yields `count == 0`.
bool readFreePageList(std::shared_ptr<PageSource> file, FreePageList& list,
                      std::u16string* error = nullptr);

} // namespace v8::storage
