#include "free_page_space.h"

#include <algorithm>
#include <string_view>

#include "v8/storage/bytes.h"

namespace v8::storage {
namespace {

/// Type and signature of the 8.3.8 free-page object (free_pages.h).
constexpr std::uint8_t kSignatureByte0 = 0x1C;
constexpr std::uint8_t kSignatureByte1 = 0xFF;
/// Type, count and version; the allocation table starts right after them.
constexpr std::size_t kHeaderFixedPart = 12;
/// The list itself, the file header and the root object are never handed out.
constexpr std::uint32_t kFirstReusablePage = 3;

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

std::u16string number(std::uint64_t value) {
    return ascii(std::to_string(value));
}

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

} // namespace

FreePageSpace::FreePageSpace(std::shared_ptr<PageStore> store, FreePageList list)
    : store_(std::move(store)), entries_(std::move(list.pages)), original_(entries_),
      fat_pages_(std::move(list.fatPages)), listed_(entries_.begin(), entries_.end()),
      version_(list.version) {}

std::unique_ptr<FreePageSpace> FreePageSpace::load(std::shared_ptr<PageStore> store,
                                                   std::u16string* error) {
    if (store == nullptr || store->pageSize() == 0) {
        setError(error, u"Файл базы не открыт или размер страницы не определён");
        return nullptr;
    }
    FreePageList list;
    if (!readFreePageList(store, list, error)) {
        return nullptr; // readFreePageList describes the failure
    }
    return std::unique_ptr<FreePageSpace>(new FreePageSpace(std::move(store), std::move(list)));
}

bool FreePageSpace::allocate(std::uint32_t count, std::vector<std::uint32_t>& pages,
                             std::u16string* error) {
    pages.clear();
    if (count == 0) {
        return true;
    }
    const std::uint64_t filePages = store_->pageCount();
    pages.reserve(count);
    while (pages.size() < count && !entries_.empty()) {
        const std::uint32_t page = entries_.back();
        if (page < kFirstReusablePage || page >= filePages) {
            setError(error,
                     u"Список свободных страниц указывает на непригодную страницу " + number(page));
            return false;
        }
        entries_.pop_back();
        listed_.erase(page);
        pages.push_back(page);
    }

    const std::uint32_t missing = count - static_cast<std::uint32_t>(pages.size());
    if (missing == 0) {
        return true;
    }
    std::uint32_t first = 0;
    if (!store_->appendPages(missing, &first, error)) {
        return false;
    }
    for (std::uint32_t i = 0; i < missing; ++i) {
        pages.push_back(first + i);
    }
    return true;
}

void FreePageSpace::release(std::span<const std::uint32_t> pages) {
    const std::uint64_t capacity = freePageCapacity(store_->pageSize());
    const std::uint64_t filePages = store_->pageCount();
    for (const std::uint32_t page : pages) {
        // A copy of the same object's table can repeat a page; the platform
        // treats such a table as damage, but a list built from it would be
        // unreadable, so the page is only listed once.
        if (page < kFirstReusablePage || page >= filePages) {
            continue;
        }
        if (std::find(fat_pages_.begin(), fat_pages_.end(), page) != fat_pages_.end()) {
            continue;
        }
        if (listed_.count(page) != 0) {
            continue;
        }
        // The list is full: the page stays garbage until repack, which is what
        // the writer did with every freed page before the list was written.
        if (entries_.size() >= capacity) {
            continue;
        }
        entries_.push_back(page);
        listed_.insert(page);
    }
}

bool FreePageSpace::flush(std::u16string* error) {
    const std::uint32_t pageSize = store_->pageSize();
    const std::uint64_t perPage = freePageEntriesPerFatPage(pageSize);
    const std::uint64_t limit = freePageFatPagesLimit(pageSize);
    const std::uint64_t needed = entries_.empty() ? 0 : (entries_.size() + perPage - 1) / perPage;
    if (needed > limit) {
        setError(error, u"Список свободных страниц не помещается в таблицу размещения: " +
                            number(entries_.size()) + u" записей");
        return false;
    }

    // The list's own allocation pages are never taken from the list itself:
    // an entry naming them would make page 1 unreadable.
    while (fat_pages_.size() < static_cast<std::size_t>(needed)) {
        std::uint32_t first = 0;
        if (!store_->appendPages(1, &first, error)) {
            return false;
        }
        fat_pages_.push_back(first);
    }

    if (!dirty()) {
        return true;
    }

    std::vector<std::uint8_t> page(pageSize);
    for (std::uint64_t i = 0; i < needed; ++i) {
        std::fill(page.begin(), page.end(), std::uint8_t{0});
        const std::uint64_t base = i * perPage;
        const std::uint64_t stop = std::min<std::uint64_t>(entries_.size(), base + perPage);
        for (std::uint64_t k = base; k < stop; ++k) {
            ByteWriter::u32At(page, static_cast<std::size_t>((k - base) * 4), entries_[k]);
        }
        if (!store_->writePage(fat_pages_[static_cast<std::size_t>(i)], page, error)) {
            return false;
        }
    }

    // Slots behind `count` stay zero, unlike in a file the platform rewrote:
    // a reader that walks the array until a zero page sees a clean end.
    std::vector<std::uint8_t> header(pageSize);
    header[0] = kSignatureByte0;
    header[1] = kSignatureByte1;
    ByteWriter::u32At(header, 4, static_cast<std::uint32_t>(entries_.size()));
    ByteWriter::u32At(header, 8, ++version_);
    for (std::uint64_t i = 0; i < needed; ++i) {
        ByteWriter::u32At(header, kHeaderFixedPart + static_cast<std::size_t>(i * 4),
                          fat_pages_[static_cast<std::size_t>(i)]);
    }
    if (!store_->writePage(1, header, error)) {
        return false;
    }
    original_ = entries_;
    return true;
}

} // namespace v8::storage
