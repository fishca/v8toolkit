#include "index_builder.h"

#include <algorithm>
#include <cstring>
#include <string_view>

#include "v8/storage/bytes.h"

namespace v8::storage {
namespace {

constexpr std::uint32_t kLastPage = 0xFFFFFFFFu;
constexpr std::size_t kLeafHeader = 30;
constexpr std::size_t kBranchHeader = 12;
constexpr std::size_t kNoPage = static_cast<std::size_t>(-1);

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

std::size_t bitsFor(std::uint64_t value) {
    std::size_t bits = 0;
    while (value != 0) {
        ++bits;
        value >>= 1;
    }
    return bits;
}

std::uint32_t maskOf(std::size_t bits) {
    if (bits >= 32) {
        return 0xFFFFFFFFu;
    }
    return (1u << bits) - 1u;
}

void putU16(std::vector<std::uint8_t>& page, std::size_t offset, std::uint16_t value) {
    ByteWriter::u16At(page, offset, value);
}

void putU32(std::vector<std::uint8_t>& page, std::size_t offset, std::uint32_t value) {
    ByteWriter::u32At(page, offset, value);
}

void putBe32(std::vector<std::uint8_t>& page, std::size_t offset, std::uint32_t value) {
    page[offset] = static_cast<std::uint8_t>(value >> 24);
    page[offset + 1] = static_cast<std::uint8_t>(value >> 16);
    page[offset + 2] = static_cast<std::uint8_t>(value >> 8);
    page[offset + 3] = static_cast<std::uint8_t>(value);
}

struct LeafLayout {
    std::size_t payloadBytes = 0;
    std::size_t recBytes = 0;
    std::uint32_t numrecBits = 0;
    std::uint32_t leftBits = 0;
    std::uint32_t rightBits = 0;
    std::uint32_t numrecMask = 0;
    std::uint32_t leftMask = 0;
    std::uint32_t rightMask = 0;
    std::uint32_t freeBytes = 0;
    bool fits = false;
};

/// Left prefix length and trailing-zero count of one entry on a leaf page.
void prefixesOf(const IndexEntry& previous, const IndexEntry& current, std::uint32_t keyLength,
                std::size_t& left, std::size_t& right, bool unique, std::u16string* error,
                bool& ok) {
    ok = true;
    left = 0;
    while (left < keyLength && current.key[left] == previous.key[left]) {
        ++left;
    }
    right = 0;
    while (right < keyLength && current.key[keyLength - 1 - right] == 0) {
        ++right;
    }
    if (left + right > keyLength) {
        if (left == keyLength && !unique) {
            right = 0;
            return;
        }
        ok = false;
        setError(error, u"Ключи индекса не образуют корректную последовательность");
    }
}

bool computeLeafLayout(const std::vector<IndexEntry>& entries, std::size_t first, std::size_t count,
                       std::uint32_t keyLength, std::uint32_t pageSize, bool unique,
                       LeafLayout& layout, std::u16string* error) {
    layout = LeafLayout{};
    const std::size_t datasize = pageSize - kLeafHeader;
    layout.leftBits = static_cast<std::uint32_t>(bitsFor(keyLength));
    layout.rightBits = layout.leftBits;
    std::size_t payload = 0;
    std::uint32_t maxRecord = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const IndexEntry& current = entries[first + i];
        if (current.key.size() != keyLength) {
            setError(error, u"Длина ключа индекса не совпадает с описанием");
            return false;
        }
        std::size_t left = 0;
        std::size_t right = 0;
        if (i != 0) {
            bool ok = true;
            prefixesOf(entries[first + i - 1], current, keyLength, left, right, unique, error, ok);
            if (!ok) {
                return false;
            }
        } else {
            right = 0;
            while (right < keyLength && current.key[keyLength - 1 - right] == 0) {
                ++right;
            }
        }
        payload += keyLength - left - right;
        if (current.record > maxRecord) {
            maxRecord = current.record;
        }
    }
    layout.payloadBytes = payload;
    const std::size_t minRecordBits = std::max<std::size_t>(11, bitsFor(maxRecord));
    const std::size_t totalBits = minRecordBits + layout.leftBits + layout.rightBits;
    layout.recBytes = (totalBits + 7) / 8;
    if (layout.recBytes > 8) {
        setError(error, u"Слишком длинный ключ для страницы индекса");
        return false;
    }
    layout.numrecBits = static_cast<std::uint32_t>(layout.recBytes * 8 - layout.leftBits -
                                                   layout.rightBits);
    layout.numrecMask = maskOf(layout.numrecBits);
    layout.leftMask = maskOf(layout.leftBits);
    layout.rightMask = maskOf(layout.rightBits);
    const std::size_t used = layout.recBytes * count + payload;
    layout.fits = used <= datasize;
    layout.freeBytes = static_cast<std::uint32_t>(datasize - std::min(datasize, used));
    return true;
}

enum class PageKind { Leaf, Branch };

struct PlanPage {
    PageKind kind = PageKind::Leaf;
    /// Leaf: range of entries; Branch: child pages.
    std::size_t firstItem = 0;
    std::size_t itemCount = 0;
    std::vector<std::size_t> children;
    std::vector<std::vector<std::uint8_t>> childKeys;
    std::vector<std::uint32_t> childRecords;
    LeafLayout layout;
    std::size_t prev = kNoPage;
    std::size_t next = kNoPage;
    bool root = false;
};

std::vector<std::uint8_t> buildLeafPage(const std::vector<IndexEntry>& entries, const PlanPage& plan,
                                        std::uint32_t keyLength, std::uint32_t pageSize,
                                        bool unique, std::uint32_t prevPage,
                                        std::uint32_t nextPage, std::u16string* error) {
    std::vector<std::uint8_t> page(pageSize, std::uint8_t{0});
    const std::size_t datasize = pageSize - kLeafHeader;
    if (plan.itemCount == 0) {
        // The platform initialises empty leaf pages with maximal field sizes.
        putU16(page, 0, static_cast<std::uint16_t>(2 | (plan.root ? 1 : 0)));
        putU16(page, 2, 0);
        putU32(page, 4, prevPage);
        putU32(page, 8, nextPage);
        putU16(page, 12, static_cast<std::uint16_t>(datasize));
        putU32(page, 14, 0xFFFFFFFFu);
        putU16(page, 18, 0xFFFF);
        putU16(page, 20, 0xFFFF);
        putU16(page, 22, 32);
        putU16(page, 24, 16);
        putU16(page, 26, 16);
        putU16(page, 28, 8);
        return page;
    }
    const LeafLayout& layout = plan.layout;
    putU16(page, 0, static_cast<std::uint16_t>(2 | (plan.root ? 1 : 0)));
    putU16(page, 2, static_cast<std::uint16_t>(plan.itemCount));
    putU32(page, 4, prevPage);
    putU32(page, 8, nextPage);
    putU16(page, 12, static_cast<std::uint16_t>(layout.freeBytes));
    putU32(page, 14, layout.numrecMask);
    putU16(page, 18, static_cast<std::uint16_t>(layout.leftMask));
    putU16(page, 20, static_cast<std::uint16_t>(layout.rightMask));
    putU16(page, 22, static_cast<std::uint16_t>(layout.numrecBits));
    putU16(page, 24, static_cast<std::uint16_t>(layout.leftBits));
    putU16(page, 26, static_cast<std::uint16_t>(layout.rightBits));
    putU16(page, 28, static_cast<std::uint16_t>(layout.recBytes));

    std::size_t payload = pageSize;
    for (std::size_t i = 0; i < plan.itemCount; ++i) {
        const std::size_t index = plan.firstItem + i;
        const IndexEntry& current = entries[index];
        std::size_t left = 0;
        std::size_t right = 0;
        if (i != 0) {
            bool ok = true;
            prefixesOf(entries[index - 1], current, keyLength, left, right, unique, error, ok);
            if (!ok) {
                return {};
            }
        } else {
            while (right < keyLength && current.key[keyLength - 1 - right] == 0) {
                ++right;
            }
        }
        const std::size_t middle = keyLength - left - right;
        payload -= middle;
        if (middle != 0) {
            std::memcpy(page.data() + payload, current.key.data() + left, middle);
        }
        std::uint64_t packed = current.record;
        packed |= static_cast<std::uint64_t>(left) << layout.numrecBits;
        packed |= static_cast<std::uint64_t>(right) << (layout.numrecBits + layout.leftBits);
        for (std::size_t b = 0; b < layout.recBytes; ++b) {
            page[kLeafHeader + i * layout.recBytes + b] =
                static_cast<std::uint8_t>(packed >> (8 * b));
        }
    }
    return page;
}

std::vector<std::uint8_t> buildBranchPage(const PlanPage& plan, std::uint32_t keyLength,
                                          std::uint32_t pageSize,
                                          const std::vector<std::uint32_t>& pageNumbers) {
    std::vector<std::uint8_t> page(pageSize, std::uint8_t{0});
    putU16(page, 0, static_cast<std::uint16_t>(plan.root ? 1 : 0));
    putU16(page, 2, static_cast<std::uint16_t>(plan.children.size()));
    putU32(page, 4, plan.prev == kNoPage ? kLastPage : pageNumbers[plan.prev]);
    putU32(page, 8, plan.next == kNoPage ? kLastPage : pageNumbers[plan.next]);
    std::size_t offset = kBranchHeader;
    for (std::size_t i = 0; i < plan.children.size(); ++i) {
        std::memcpy(page.data() + offset, plan.childKeys[i].data(), keyLength);
        putBe32(page, offset + keyLength, plan.childRecords[i]);
        putBe32(page, offset + keyLength + 4, pageNumbers[plan.children[i]]);
        offset += keyLength + 8;
    }
    return page;
}

} // namespace

bool buildIndexObjectStream(const std::vector<IndexBuildData>& indexes, std::uint32_t pageSize,
                            std::vector<std::uint8_t>& stream, std::u16string* error) {
    stream.clear();
    if (pageSize < 512 || pageSize > 65536) {
        setError(error, u"Некорректный размер страницы для пересборки индексов");
        return false;
    }
    const std::size_t headerBytes = 4 + indexes.size() * 4;
    const std::uint32_t headerPages =
        static_cast<std::uint32_t>(std::max<std::size_t>(1, (headerBytes + pageSize - 1) / pageSize));
    std::vector<std::vector<std::uint8_t>> pages(headerPages);
    std::vector<std::uint32_t> descriptors(indexes.size(), 0);

    for (std::size_t indexNumber = 0; indexNumber < indexes.size(); ++indexNumber) {
        const IndexBuildData& index = indexes[indexNumber];
        const std::uint32_t keyLength = index.keyLength;
        if (keyLength == 0) {
            setError(error, u"Нулевая длина ключа индекса");
            return false;
        }
        const std::size_t base = pages.size();
        std::vector<PlanPage> plan;
        std::size_t remaining = index.entries.size();
        std::size_t first = 0;
        while (remaining > 0) {
            // The largest prefix of the remaining entries that fits one page.
            std::size_t low = 1;
            std::size_t high = remaining;
            std::size_t best = 0;
            LeafLayout bestLayout;
            while (low <= high) {
                const std::size_t middleCount = low + (high - low) / 2;
                LeafLayout layout;
                if (!computeLeafLayout(index.entries, first, middleCount, keyLength, pageSize,
                                       index.unique, layout, error)) {
                    return false;
                }
                if (layout.fits) {
                    best = middleCount;
                    bestLayout = layout;
                    low = middleCount + 1;
                } else {
                    if (middleCount == 0) {
                        break;
                    }
                    high = middleCount - 1;
                }
            }
            if (best == 0) {
                setError(error, u"Запись индекса не помещается на страницу");
                return false;
            }
            PlanPage leaf;
            leaf.kind = PageKind::Leaf;
            leaf.firstItem = first;
            leaf.itemCount = best;
            leaf.layout = bestLayout;
            plan.push_back(std::move(leaf));
            first += best;
            remaining -= best;
        }
        if (plan.empty()) {
            PlanPage empty;
            empty.kind = PageKind::Leaf;
            empty.itemCount = 0;
            plan.push_back(std::move(empty));
        }
        // Leaves are linked in key order.
        for (std::size_t i = 0; i < plan.size(); ++i) {
            plan[i].prev = i == 0 ? kNoPage : i - 1;
            plan[i].next = i + 1 >= plan.size() ? kNoPage : i + 1;
        }

        std::size_t rootIndex = 0;
        if (plan.size() == 1) {
            plan[0].root = true;
            rootIndex = 0;
        } else {
            // Build branch levels while more than one page remains.
            const std::size_t capacity = std::max<std::size_t>(
                2, (pageSize - kBranchHeader) / (static_cast<std::size_t>(keyLength) + 8));
            std::vector<std::size_t> level;
            for (std::size_t i = 0; i < plan.size(); ++i) {
                level.push_back(i);
            }
            while (level.size() > 1) {
                const std::size_t pageCount = (level.size() + capacity - 1) / capacity;
                std::vector<std::size_t> groups(pageCount, capacity);
                if (pageCount > 1) {
                    const std::size_t lastFill = level.size() - (pageCount - 1) * capacity;
                    groups.back() = lastFill;
                    if (groups.back() == 1) {
                        groups[groups.size() - 2] -= 1;
                        groups.back() = 2;
                    }
                } else {
                    groups[0] = level.size();
                }
                std::vector<std::size_t> nextLevel;
                std::size_t cursor = 0;
                for (std::size_t g = 0; g < pageCount; ++g) {
                    PlanPage branch;
                    branch.kind = PageKind::Branch;
                    for (std::size_t c = 0; c < groups[g]; ++c) {
                        const std::size_t child = level[cursor++];
                        branch.children.push_back(child);
                        if (plan[child].kind == PageKind::Leaf) {
                            const IndexEntry& last =
                                index.entries[plan[child].firstItem + plan[child].itemCount - 1];
                            branch.childKeys.push_back(last.key);
                            branch.childRecords.push_back(last.record);
                        } else {
                            if (plan[child].childKeys.empty()) {
                                setError(error, u"Внутренняя ошибка: пустая страница-ветвь");
                                return false;
                            }
                            branch.childKeys.push_back(plan[child].childKeys.back());
                            branch.childRecords.push_back(plan[child].childRecords.back());
                        }
                    }
                    plan.push_back(std::move(branch));
                    nextLevel.push_back(plan.size() - 1);
                }
                for (std::size_t i = 0; i < nextLevel.size(); ++i) {
                    plan[nextLevel[i]].prev = i == 0 ? kNoPage : nextLevel[i - 1];
                    plan[nextLevel[i]].next =
                        i + 1 >= nextLevel.size() ? kNoPage : nextLevel[i + 1];
                }
                level = std::move(nextLevel);
            }
            rootIndex = level[0];
            plan[rootIndex].root = true;
        }

        // Assign page numbers: descriptor page first, then the tree pages.
        descriptors[indexNumber] = static_cast<std::uint32_t>(pages.size());
        pages.emplace_back(pageSize, std::uint8_t{0});
        std::vector<std::uint32_t> numbers(plan.size(), 0);
        for (std::size_t i = 0; i < plan.size(); ++i) {
            numbers[i] = static_cast<std::uint32_t>(pages.size());
            pages.emplace_back(pageSize, std::uint8_t{0});
        }
        for (std::size_t i = 0; i < plan.size(); ++i) {
            if (plan[i].kind == PageKind::Leaf) {
                pages[numbers[i]] = buildLeafPage(
                    index.entries, plan[i], keyLength, pageSize, index.unique,
                    plan[i].prev == kNoPage ? kLastPage : numbers[plan[i].prev],
                    plan[i].next == kNoPage ? kLastPage : numbers[plan[i].next], error);
                if (pages[numbers[i]].empty()) {
                    return false;
                }
            } else {
                pages[numbers[i]] = buildBranchPage(plan[i], keyLength, pageSize, numbers);
            }
        }
        std::vector<std::uint8_t>& descriptor = pages[descriptors[indexNumber]];
        putU32(descriptor, 0, numbers[rootIndex]);
        putU16(descriptor, 4, static_cast<std::uint16_t>(keyLength));
    }

    // Header page: first free page (none) followed by the start pages.
    std::vector<std::uint8_t>& header = pages[0];
    header.assign(pageSize, std::uint8_t{0});
    putU32(header, 0, 0);
    for (std::size_t i = 0; i < descriptors.size(); ++i) {
        putU32(header, 4 + i * 4, descriptors[i]);
    }

    stream.resize(pages.size() * pageSize, std::uint8_t{0});
    for (std::size_t i = 0; i < pages.size(); ++i) {
        if (!pages[i].empty()) {
            std::memcpy(stream.data() + i * pageSize, pages[i].data(), pageSize);
        }
    }
    return true;
}

} // namespace v8::storage
