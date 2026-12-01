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

#include "v8/base/decimal.h"

namespace v8::storage {

class ObjectReader;
class PageFile;

/// On-disk layout families understood by the reader.  The layout changed
/// significantly in 8.3.8: page size became variable and table descriptors
/// moved from page-based objects into 256-byte blob chains.
enum class DatabaseFormat {
    Unknown,
    /// 8.0 - 8.2.14: 4 KiB pages, descriptors stored as UTF-16 page objects.
    Legacy,
    /// 8.3.8 and later: configurable page size, descriptors are blob chains.
    Version8_3_8,
};

/// "8.3.8" for the 8.3.8 layout; empty for Unknown.
std::u16string databaseFormatName(DatabaseFormat format);

struct DatabaseInfo {
    DatabaseFormat format = DatabaseFormat::Unknown;
    /// Version exactly as stored in the file header, e.g. "8.3.8.0".
    std::u16string versionText;
    std::uint32_t pageSize = 0;
    /// Number of pages declared in the header (the file size divided by the
    /// page size must equal it).
    std::uint32_t pageCount = 0;
    std::uint64_t fileSize = 0;
    /// Locale recorded in the root object, e.g. "ru_RU".
    std::u16string locale;
    std::size_t tableCount = 0;
    /// Tables that could not be parsed; the database is still usable without
    /// them, exactly as the reference readers behave on exotic schemas.
    std::vector<std::u16string> warnings;
};

/// Table field kinds.  Names follow the internal 1C type codes: B, L, N, NC,
/// NVC, RV, NT, T, I, DT, VB.
enum class FieldType {
    Binary,       ///< B   fixed binary data of `length` bytes
    Boolean,      ///< L   one byte
    Number,       ///< N   packed decimal, `length` digits
    FixedString,  ///< NC  UTF-16 of `length` characters
    VariableString, ///< NVC UTF-16 with a two-byte length prefix
    Version,      ///< RV  sixteen bytes: four 32-bit version counters
    Version8,     ///< 8   eight bytes: two 32-bit version counters (hidden)
    Memo,         ///< NT  unicode memo, stored in the blob file
    Text,         ///< T   textual blob, stored in the blob file
    Image,        ///< I   binary blob, stored in the blob file
    DateTime,     ///< DT  seven bytes of packed decimal date/time
    VarBinary,    ///< VB  binary data with a two-byte length prefix
    Unknown,
};

std::u16string fieldTypeName(FieldType type);
std::u16string fieldTypeCode(FieldType type);

struct Field {
    std::u16string name;
    FieldType type = FieldType::Unknown;
    /// The value may be NULL; a one-byte flag precedes the data then.
    bool nullable = false;
    std::uint32_t length = 0;
    std::uint32_t precision = 0;
    bool caseSensitive = false;
    /// Offset of the field (including its NULL flag) inside a record.
    std::uint32_t offset = 0;
    /// Full field width in bytes, including the NULL flag.
    std::uint32_t size = 0;
    /// A 16-byte binary field named ...REF/...ID is rendered as a GUID.
    bool guid = false;
};

/// Reference to a blob stored in the table's blob file.  `chunk` is an index
/// of a 256-byte block, `length` is the byte length of the value.
struct BlobRef {
    std::uint32_t chunk = 0;
    std::uint32_t length = 0;

    bool empty() const {
        return chunk == 0 && length == 0;
    }
};

enum class ValueKind {
    Null,
    Boolean,
    Number,
    String,
    DateTime,
    Binary,
    Memo,
    Text,
    Image,
    Version,
    Guid,
};

struct Value {
    ValueKind kind = ValueKind::Null;
    bool boolean = false;
    /// Set for numbers that fit the core decimal type (up to 18 digits).
    bool hasNumber = false;
    base::Decimal number;
    /// Canonical presentation for String, Number, DateTime, Version and Guid.
    std::u16string text;
    /// Payload for Binary values.
    std::vector<std::uint8_t> bytes;
    /// Blob location for Memo, Text and Image values.
    BlobRef blob;

    bool isNull() const {
        return kind == ValueKind::Null;
    }
    /// Human-readable form used by the command line tools.
    std::u16string presentation() const;
};

/// One physical row of a table.  Deleted rows are still returned by
/// readRecord() and flagged, so callers can skip or audit them.
struct Record {
    bool deleted = false;
    std::vector<Value> values;
};

/// Page numbers of the three files a table may have: rows, blob chunks and
/// indexes.  Zero means the file is absent, which is normal for empty tables.
struct TableFiles {
    std::uint32_t data = 0;
    std::uint32_t blob = 0;
    std::uint32_t index = 0;
};

/// One index declared in the table descriptor.  `fields` lists the key fields
/// in declaration order; the Key itself is produced by the platform and is not
/// needed to read rows.
struct IndexInfo {
    std::u16string name;
    bool unique = false;
    std::vector<std::u16string> fields;
};

class Table {
public:
    Table();
    Table(const Table&) = delete;
    Table& operator=(const Table&) = delete;
    ~Table();

    const std::u16string& name() const {
        return name_;
    }
    const std::vector<Field>& fields() const {
        return fields_;
    }
    /// Size of one physical record in bytes.
    std::uint32_t recordLength() const {
        return record_length_;
    }
    /// Number of physical records, including deleted ones.
    std::uint32_t recordCount() const {
        return record_count_;
    }
    /// Table names not starting with an underscore are system tables.
    bool isSystem() const {
        return system_;
    }

    /// Descriptor text exactly as stored in the table catalog: the writer
    /// derives new tables from existing ones (fields, indexes, record lock).
    const std::u16string& descriptor() const {
        return descriptor_;
    }

    /// Page numbers of the table's files (rows, blobs, indexes).
    const TableFiles& files() const {
        return files_;
    }

    /// Indexes declared in the table descriptor.
    const std::vector<IndexInfo>& indexes() const {
        return indexes_;
    }

    /// Case-insensitive field lookup; nullptr when the field does not exist.
    const Field* findField(std::u16string_view name) const;

    /// True when the field belongs to at least one index: such a field cannot
    /// be changed in place without rewriting the index (ADR-0024, M1).
    bool isFieldIndexed(std::u16string_view name) const;

    /// Encodes a command-line value into the field slot of a record.
    /// `record` must be recordLength() bytes long; the NULL flag is written too.
    bool encodeFieldText(const Field& field, std::u16string_view text,
                         std::span<std::uint8_t> record, std::u16string* error) const;

    /// Builds a whole record from `field=value` pairs.  Unspecified nullable
    /// fields become NULL, other unspecified fields stay zeroed (empty value).
    bool encodeRecordText(
        const std::vector<std::pair<std::u16string, std::u16string>>& values,
        std::vector<std::uint8_t>& out, std::u16string* error) const;

    /// Reads one physical record.  Returns false only on I/O or format errors;
    /// a deleted record is returned with `deleted == true`.
    bool readRecord(std::uint32_t index, Record& record, std::u16string* error = nullptr) const;

    /// Reads the raw bytes of one physical record (the leading deleted flag
    /// included).  The index layer needs the exact bytes, not decoded values.
    bool readRecordRaw(std::uint32_t index, std::vector<std::uint8_t>& raw,
                       std::u16string* error = nullptr) const;

    /// Reads a blob value (memo, text or image).  `ref.length` limits the
    /// number of bytes returned.
    bool readBlob(const BlobRef& ref, std::vector<std::uint8_t>& out,
                  std::u16string* error = nullptr) const;

private:
    friend class Database;

    /// Parses the text descriptor, computes the record layout and opens the
    /// data and blob objects.  Called by Database while opening the file.
    bool initFromDescription(std::string_view descriptor, DatabaseFormat format,
                             const std::shared_ptr<PageFile>& file, std::u16string* error);

    std::u16string name_;
    std::u16string descriptor_;
    std::vector<Field> fields_;
    std::vector<IndexInfo> indexes_;
    TableFiles files_;
    bool system_ = false;
    std::uint32_t record_length_ = 0;
    std::uint32_t record_count_ = 0;
    std::shared_ptr<ObjectReader> data_file_;
    std::shared_ptr<ObjectReader> blob_file_;

    Value decodeField(const Field& field, std::span<const std::uint8_t> record,
                      std::u16string* error) const;
};

class Database {
public:
    /// Opens and parses a .1CD file.  On failure returns nullptr and fills
    /// `error` with a user-facing Russian description.
    static std::unique_ptr<Database> open(const std::filesystem::path& path,
                                          std::u16string* error = nullptr);
    ~Database();

    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    const DatabaseInfo& info() const;
    const std::filesystem::path& path() const;
    const std::vector<std::unique_ptr<Table>>& tables() const;
    /// Case-insensitive lookup, matching 1C table name comparison.
    const Table* findTable(std::u16string_view name) const;

    struct Impl;

private:
    explicit Database(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> impl_;
};

} // namespace v8::storage
