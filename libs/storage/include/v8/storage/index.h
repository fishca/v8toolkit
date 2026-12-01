#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace v8::storage {

class Database;
class Table;

/// One entry of a table index: the physical row number the key points at and
/// the raw B-tree key.  Keys are compared bytewise (memcmp), the order the
/// platform itself uses to keep the tree sorted.
struct IndexEntry {
    std::uint32_t record = 0;
    std::vector<std::uint8_t> key;
};

/// One edge of an index B-tree: the child page and the key that bounds it.
struct IndexBranchEntry {
    /// Byte offset of the child page inside the index object stream.
    std::uint64_t childOffset = 0;
    /// Record number stored next to the bounding key (`u32`, big-endian).
    std::uint32_t record = 0;
    std::vector<std::uint8_t> key;
};

/// Shape of one index B-tree, as read from its descriptor in the index object.
struct IndexStats {
    /// Byte length of one key, taken from the index descriptor (`i16`).
    std::uint32_t keyLength = 0;
    /// Number of entries found in the leaves.
    std::uint32_t entries = 0;
    std::uint32_t leafPages = 0;
    std::uint32_t branchPages = 0;
    /// Levels from the root to a leaf; 1 for a single leaf page.
    std::uint32_t depth = 0;
    /// Byte offset of the index descriptor inside the index object stream.
    std::uint64_t descriptorOffset = 0;
    /// Byte offset of the root page inside the index object stream.
    std::uint64_t rootOffset = 0;
    /// Flags word of the root page (`1` root, `2` leaf).
    std::uint16_t rootFlags = 0;
    /// Branch edges in traversal order; empty for a one-page tree.
    std::vector<IndexBranchEntry> branches;
    /// First free page recorded at the start of the index object (0 = none).
    std::uint32_t firstFreePage = 0;
    /// Raw bytes of the root page header (first 30 bytes), for diagnostics.
    std::vector<std::uint8_t> rootHeader;
};

/// Reads all entries of the `indexNumber`-th index of `table` in key order.
///
/// The storage layer never needed indexes to read rows; this reader exists for
/// diagnostics, verification and rebuilding the tree (ADR-0025).  Fails with a
/// user-facing Russian message on a malformed tree: dangling page numbers,
/// impossible record sizes, a cycle or a key longer than the declared length.
bool readIndexEntries(const Database& database, const Table& table,
                      std::size_t indexNumber, std::vector<IndexEntry>& entries,
                      IndexStats* stats, std::u16string* error);

/// Reads every index of the table; results follow the descriptor order.
bool readTableIndexes(const Database& database, const Table& table,
                      std::vector<std::vector<IndexEntry>>& entries,
                      std::vector<IndexStats>* stats, std::u16string* error);

/// Renders a key as lower-case hexadecimal, as the command line tools print it.
std::u16string indexKeyToHex(const IndexEntry& entry);

/// Encodes the sort key of one string value exactly as the platform stores it
/// inside index keys.  Characters whose weights have not been verified against
/// real databases are refused: a guessed weight would silently break the tree.
bool encodeStringSortKey(std::u16string_view text, std::vector<std::uint8_t>& out,
                         std::u16string* error);

/// Builds the complete key of one raw record for an index over `fieldNames`.
/// The key is padded with zeros to `keyLength`.
bool computeIndexKey(const Table& table, const std::vector<std::u16string>& fieldNames,
                     std::span<const std::uint8_t> record, std::uint32_t keyLength,
                     std::vector<std::uint8_t>& key, std::u16string* error);

/// One index to be written into a fresh index object.
struct IndexBuildData {
    std::uint32_t keyLength = 0;
    bool unique = false;
    /// Entries sorted by key (bytewise); the record numbers need not be sorted.
    std::vector<IndexEntry> entries;
};

/// Builds the complete page-aligned stream of an index object for `indexes`.
/// Every index gets a descriptor page holding its root page number and key
/// length, followed by a freshly packed B-tree.
bool buildIndexObjectStream(const std::vector<IndexBuildData>& indexes, std::uint32_t pageSize,
                            std::vector<std::uint8_t>& stream, std::u16string* error);

} // namespace v8::storage
