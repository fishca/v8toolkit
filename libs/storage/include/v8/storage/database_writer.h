#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "v8/storage/database.h"

namespace v8::storage {

/// `field=value` pairs in their command-line text form.
using FieldValues = std::vector<std::pair<std::u16string, std::u16string>>;

struct WriteOptions {
    /// Validate and apply all changes to the working copy, then throw it away
    /// instead of replacing the file.  The target file never changes.
    bool dryRun = false;
    /// Keep `<файл>.bak-YYYYmmdd-HHMMSS` before replacing the target.
    bool backup = true;
    /// Working copy path; by default `<файл>.v8tool-new` next to the target.
    std::filesystem::path workingPath;
};

/// Editing session over a 1CD file, see ADR-0024 and ADR-0025.
///
/// All changes are applied to a working copy and reach the file only in
/// save().  Rows can be added, deleted and edited, including fields that take
/// part in indexes: the index object of the table is rebuilt from its existing
/// entries plus the changed one, so bytes of unchanged keys are preserved.
class DatabaseEditor {
public:
    static std::unique_ptr<DatabaseEditor> open(const std::filesystem::path& path,
                                                const WriteOptions& options,
                                                std::u16string* error);
    ~DatabaseEditor();
    DatabaseEditor(const DatabaseEditor&) = delete;
    DatabaseEditor& operator=(const DatabaseEditor&) = delete;

    /// Read view of the working copy, refreshed after every successful change.
    const Database& database() const;
    const Table* findTable(std::u16string_view name) const;
    const std::filesystem::path& path() const;

    /// Changes one field of an existing row; indexes over the field are
    /// rewritten together with the row.
    bool setField(std::u16string_view table, std::uint32_t record, std::u16string_view field,
                  std::u16string_view text, std::u16string* error);

    /// Replaces a blob value (types I, NT, T).  Allowed for any table: blob
    /// fields never take part in indexes.  Empty `bytes` clears the value.
    bool setBlob(std::u16string_view table, std::uint32_t record, std::u16string_view field,
                 std::span<const std::uint8_t> bytes, std::u16string* error);

    /// Appends a row and rebuilds the table's indexes; returns its physical
    /// number.
    bool appendRecord(std::u16string_view table, const FieldValues& values,
                      std::uint32_t* newRecord, std::u16string* error);

    /// Marks a row as deleted (pushes it onto the free-record chain of the
    /// table) and removes it from every index of the table.
    bool deleteRecord(std::u16string_view table, std::uint32_t record, std::u16string* error);

    /// Diagnostic: replaces the bytes of a live row exactly as given and does
    /// **not** touch the table's indexes.  Needed to stage states that the
    /// platform itself repairs (`1C:Designer /IBCheckAndRepair -ReIndex`), for
    /// example when deriving key encodings on a sacrificial copy.  The saved
    /// file can be inconsistent until the indexes are rebuilt.
    bool writeRecordRaw(std::u16string_view table, std::uint32_t record,
                        std::span<const std::uint8_t> bytes, std::u16string* error);

    /// Flushes the working copy and atomically replaces the target (or throws
    /// the working copy away in dry-run mode).
    bool save(std::u16string* error);
    /// Drops all changes; the working copy is removed.
    void discard();

    struct Impl;

private:
    explicit DatabaseEditor(std::unique_ptr<Impl> impl);

    std::unique_ptr<Impl> impl_;
};

/// Builds a clean copy of `source` at `target`: every object stream is copied
/// byte for byte, pages are allocated afresh, the free-page list is reset.
/// Existing `target` is replaced; `force` only affects the CLI confirmation.
bool repackDatabase(const std::filesystem::path& source, const std::filesystem::path& target,
                    bool force, std::u16string* error);

/// Structural check of a database.  With `checkIndexes` it also reads the
/// index trees, recomputes every key from the row and reports mismatches.
bool verifyDatabase(const std::filesystem::path& path, bool checkIndexes,
                    std::vector<std::u16string>& problems, std::u16string* error);

} // namespace v8::storage
