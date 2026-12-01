#include "v8/storage/index.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <utility>

#include "object_reader.h"
#include "v8/base/string_utils.h"
#include "v8/storage/bytes.h"
#include "v8/storage/database.h"
#include "v8/storage/page_file.h"

namespace v8::storage {
namespace {

constexpr std::size_t kLeafHeaderSize = 30;
constexpr std::size_t kBranchHeaderSize = 12;
constexpr std::uint16_t kPageIsLeaf = 2;

std::u16string ascii(std::string_view text) {
    return std::u16string(text.begin(), text.end());
}

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

std::u16string tablePrefix(std::u16string_view table) {
    return u"Таблица " + std::u16string(table) + u": ";
}

std::uint32_t readU32(std::span<const std::uint8_t> data, std::size_t offset) {
    return ByteReader::u32At(data, offset);
}

std::uint16_t readU16(std::span<const std::uint8_t> data, std::size_t offset) {
    return ByteReader::u16At(data, offset);
}

std::uint32_t readBe32(std::span<const std::uint8_t> data, std::size_t offset) {
    if (offset > data.size() || data.size() - offset < 4) {
        return 0;
    }
    return (static_cast<std::uint32_t>(data[offset]) << 24) |
           (static_cast<std::uint32_t>(data[offset + 1]) << 16) |
           (static_cast<std::uint32_t>(data[offset + 2]) << 8) |
           static_cast<std::uint32_t>(data[offset + 3]);
}

/// Reads a little-endian packed leaf record of `bytes` bytes (1..8).
bool readPacked(std::span<const std::uint8_t> data, std::size_t offset, std::size_t bytes,
                std::uint64_t& value) {
    if (bytes == 0 || bytes > 8 || offset > data.size() || data.size() - offset < bytes) {
        return false;
    }
    value = 0;
    for (std::size_t i = 0; i < bytes; ++i) {
        value |= static_cast<std::uint64_t>(data[offset + i]) << (8 * i);
    }
    return true;
}

/// One page of an index object.  `offset` is the byte position of the page
/// inside the index object stream, so the page table of the object is invisible
/// here.
struct IndexPage {
    std::span<const std::uint8_t> bytes;
    std::size_t offset = 0;
};

class TreeReader {
public:
    TreeReader(std::span<const std::uint8_t> stream, std::uint32_t pageSize,
               DatabaseFormat format, std::u16string tableName, std::u16string indexName)
        : stream_(stream),
          page_size_(pageSize),
          format_(format),
          table_name_(std::move(tableName)),
          index_name_(std::move(indexName)) {}

    bool read(std::uint64_t rootOffset, std::uint32_t keyLength, std::uint64_t descriptorOffset,
              std::vector<IndexEntry>& entries, IndexStats* stats, std::u16string* error) {
        if (keyLength == 0) {
            setError(error, prefix() + u"нулевая длина ключа");
            return false;
        }
        if (rootOffset > stream_.size() || stream_.size() - rootOffset < kLeafHeaderSize) {
            setError(error, prefix() + u"корневая страница за пределами объекта индекса");
            return false;
        }
        key_length_ = keyLength;
        branch_entries_ = (stats != nullptr) ? &stats->branches : nullptr;
        root_offset_ = rootOffset;
        descriptor_offset_ = descriptorOffset;
        if (rootOffset + 2 <= stream_.size()) {
            root_flags_ = readU16(stream_, static_cast<std::size_t>(rootOffset));
        }
        if (stats != nullptr && rootOffset + 30 <= stream_.size()) {
            stats->rootHeader.assign(stream_.begin() + rootOffset,
                                     stream_.begin() + rootOffset + 30);
        }
        std::vector<Pending> stack;
        stack.push_back({static_cast<std::size_t>(rootOffset), 1});
        std::set<std::size_t> visited;
        std::uint32_t maxLevel = 0;
        std::uint32_t leafPages = 0;
        std::uint32_t branchPages = 0;
        while (!stack.empty()) {
            const Pending current = stack.back();
            stack.pop_back();
            if (current.offset > stream_.size() ||
                stream_.size() - current.offset < kBranchHeaderSize) {
                setError(error, prefix() + u"страница за пределами объекта индекса");
                return false;
            }
            if (!visited.insert(current.offset).second) {
                setError(error, prefix() + u"цикл в дереве страниц");
                return false;
            }
            maxLevel = std::max(maxLevel, current.level);
            const std::uint16_t flags = readU16(stream_, current.offset);
            const std::uint16_t count = readU16(stream_, current.offset + 2);
            if ((flags & kPageIsLeaf) != 0) {
                if (!readLeaf(current.offset, count, entries, error)) {
                    return false;
                }
                ++leafPages;
            } else {
                if (!readBranch(current.offset, count, current.level, stack, error)) {
                    return false;
                }
                ++branchPages;
            }
        }
        if (stats != nullptr) {
            stats->keyLength = key_length_;
            stats->entries = static_cast<std::uint32_t>(entries.size());
            stats->leafPages = leafPages;
            stats->branchPages = branchPages;
            stats->depth = maxLevel;
            stats->descriptorOffset = descriptor_offset_;
            stats->rootOffset = root_offset_;
            stats->rootFlags = root_flags_;
        }
        return true;
    }

private:
    /// Page waiting to be visited, with its level below the root.
    struct Pending {
        std::size_t offset = 0;
        std::uint32_t level = 1;
    };

    std::u16string prefix() const {
        return tablePrefix(table_name_) + u"индекс " + index_name_ + u": ";
    }

    bool readLeaf(std::size_t offset, std::uint16_t count, std::vector<IndexEntry>& entries,
                  std::u16string* error) {
        if (stream_.size() - offset < kLeafHeaderSize) {
            setError(error, prefix() + u"страница-лист короче заголовка");
            return false;
        }
        const std::uint32_t numrecMask = readU32(stream_, offset + 14);
        const std::uint32_t leftMask = readU16(stream_, offset + 18);
        const std::uint32_t rightMask = readU16(stream_, offset + 20);
        const std::uint32_t numrecBits = readU16(stream_, offset + 22);
        const std::uint32_t leftBits = readU16(stream_, offset + 24);
        const std::uint32_t rightBits = readU16(stream_, offset + 26);
        const std::uint32_t recBytes = readU16(stream_, offset + 28);
        const std::uint32_t keyLength = key_length_;
        if (recBytes == 0 || recBytes > 8 || numrecBits + leftBits + rightBits != recBytes * 8) {
            setError(error, prefix() + u"некорректные маски битовой упаковки листа");
            return false;
        }
        if (leftBits > 31 || rightBits > 31) {
            setError(error, prefix() + u"некорректные битовые поля листа");
            return false;
        }
        if (static_cast<std::uint64_t>(kLeafHeaderSize) +
                static_cast<std::uint64_t>(count) * recBytes >
            page_size_) {
            setError(error, prefix() + u"таблица упаковки листа не помещается в страницу");
            return false;
        }

        std::vector<std::uint8_t> previous(keyLength, std::uint8_t{0});
        std::vector<std::uint8_t> key(keyLength, std::uint8_t{0});
        std::size_t packed = offset + kLeafHeaderSize;
        std::size_t payload = offset + page_size_;
        if (payload > stream_.size()) {
            payload = stream_.size();
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint64_t record = 0;
            if (!readPacked(stream_, packed, recBytes, record)) {
                setError(error, prefix() + u"упакованная запись листа за пределами объекта");
                return false;
            }
            packed += recBytes;
            const std::uint32_t numrec = static_cast<std::uint32_t>(record & numrecMask);
            record >>= numrecBits;
            const std::uint32_t left = static_cast<std::uint32_t>(record & leftMask);
            const std::uint32_t right = static_cast<std::uint32_t>((record >> leftBits) & rightMask);
            if (left > keyLength || right > keyLength || left + right > keyLength) {
                setError(error, prefix() + u"битые префиксы ключа на листе");
                return false;
            }
            if (i == 0 && left != 0) {
                setError(error, prefix() + u"первая запись листа имеет непустой префикс");
                return false;
            }
            const std::size_t middle = keyLength - left - right;
            if (payload < offset + kLeafHeaderSize + middle) {
                setError(error, prefix() + u"данные ключей листа выходят за начало страницы");
                return false;
            }
            payload -= middle;

            key.assign(previous.begin(), previous.end());
            if (middle != 0) {
                std::memcpy(key.data() + left, stream_.data() + payload, middle);
            }
            if (right != 0) {
                std::memset(key.data() + keyLength - right, 0, right);
            }
            IndexEntry entry;
            entry.record = numrec;
            entry.key = key;
            entries.push_back(std::move(entry));
            previous.assign(key.begin(), key.end());
        }
        return true;
    }

    bool readBranch(std::size_t offset, std::uint16_t count, std::uint32_t level,
                    std::vector<Pending>& stack, std::u16string* error) {
        const std::uint64_t entrySize = static_cast<std::uint64_t>(key_length_) + 8;
        if (static_cast<std::uint64_t>(kBranchHeaderSize) +
                static_cast<std::uint64_t>(count) * entrySize >
            page_size_) {
            setError(error, prefix() + u"записи ветви не помещаются в страницу");
            return false;
        }
        // Children are pushed in reverse so that the stack pops them in key order.
        for (std::uint32_t i = count; i > 0; --i) {
            const std::size_t entryOffset =
                offset + kBranchHeaderSize + static_cast<std::size_t>(i - 1) * entrySize;
            std::uint64_t child = readBe32(stream_, entryOffset + key_length_ + 4);
            if (branch_entries_ != nullptr) {
                IndexBranchEntry entry;
                entry.childOffset = child * (format_ == DatabaseFormat::Version8_3_8 ? page_size_ : 1);
                entry.record = readBe32(stream_, entryOffset + key_length_);
                entry.key.assign(stream_.begin() + entryOffset,
                                 stream_.begin() + entryOffset + key_length_);
                branch_entries_->push_back(std::move(entry));
            }
            if (format_ == DatabaseFormat::Version8_3_8) {
                child *= page_size_;
            }
            if (child > stream_.size() || stream_.size() - child < kBranchHeaderSize) {
                setError(error, prefix() + u"ветвь ссылается на страницу за пределами объекта");
                return false;
            }
            stack.push_back({static_cast<std::size_t>(child), level + 1});
        }
        if (count == 0) {
            setError(error, prefix() + u"ветвь без записей");
            return false;
        }
        return true;
    }

    std::span<const std::uint8_t> stream_;
    std::uint32_t page_size_ = 0;
    DatabaseFormat format_ = DatabaseFormat::Unknown;
    std::u16string table_name_;
    std::u16string index_name_;
    std::uint32_t key_length_ = 0;
    std::vector<IndexBranchEntry>* branch_entries_ = nullptr;
    std::uint64_t descriptor_offset_ = 0;
    std::uint64_t root_offset_ = 0;
    std::uint16_t root_flags_ = 0;
};

} // namespace

bool readIndexEntries(const Database& database, const Table& table, std::size_t indexNumber,
                      std::vector<IndexEntry>& entries, IndexStats* stats,
                      std::u16string* error) {
    entries.clear();
    if (indexNumber >= table.indexes().size()) {
        setError(error, tablePrefix(table.name()) + u"индекс с номером " +
                            ascii(std::to_string(indexNumber)) + u" не объявлен");
        return false;
    }
    if (table.files().index == 0) {
        setError(error, tablePrefix(table.name()) + u"нет файла индексов");
        return false;
    }
    const DatabaseInfo& info = database.info();
    std::u16string localError;
    const std::shared_ptr<PageFile> file = PageFile::open(database.path(), &localError);
    if (!file) {
        setError(error, localError);
        return false;
    }
    file->setPageSize(info.pageSize);
    const std::uint32_t firstFreeHeader = 0;
    (void)firstFreeHeader;
    const std::shared_ptr<ObjectReader> object =
        ObjectReader::open(file, info.format, table.files().index, &localError);
    if (!object) {
        setError(error, localError);
        return false;
    }
    std::vector<std::uint8_t> stream;
    if (!object->readAll(stream, &localError)) {
        setError(error, localError);
        return false;
    }
    const std::size_t tableEntries = table.indexes().size();
    if (stream.size() < 4 + tableEntries * 4) {
        setError(error, tablePrefix(table.name()) + u"оглавление файла индексов обрезано");
        return false;
    }
    const std::uint32_t rawStart = readU32(stream, 4 + indexNumber * 4);
    std::uint64_t start = rawStart;
    if (info.format == DatabaseFormat::Version8_3_8) {
        start *= info.pageSize;
    }
    if (start > stream.size() || stream.size() - start < 8) {
        setError(error, tablePrefix(table.name()) + u"описание индекса " +
                            table.indexes()[indexNumber].name + u" за пределами объекта");
        return false;
    }
    const std::uint32_t rawRoot = readU32(stream, static_cast<std::size_t>(start));
    const std::uint32_t keyLength =
        readU16(stream, static_cast<std::size_t>(start) + 4);
    std::uint64_t root = rawRoot;
    if (info.format == DatabaseFormat::Version8_3_8) {
        root *= info.pageSize;
    }
    TreeReader reader(stream, info.pageSize, info.format, table.name(),
                      table.indexes()[indexNumber].name);
    entries.reserve(static_cast<std::size_t>(table.recordCount()));
    return reader.read(root, keyLength, start, entries, stats, error);
}

bool readTableIndexes(const Database& database, const Table& table,
                      std::vector<std::vector<IndexEntry>>& entries,
                      std::vector<IndexStats>* stats, std::u16string* error) {
    entries.assign(table.indexes().size(), {});
    if (stats != nullptr) {
        stats->assign(table.indexes().size(), IndexStats{});
    }
    for (std::size_t i = 0; i < table.indexes().size(); ++i) {
        IndexStats local;
        if (!readIndexEntries(database, table, i, entries[i], &local, error)) {
            return false;
        }
        if (stats != nullptr) {
            (*stats)[i] = local;
        }
    }
    return true;
}

std::u16string indexKeyToHex(const IndexEntry& entry) {
    return toHexLower(entry.key);
}

} // namespace v8::storage
