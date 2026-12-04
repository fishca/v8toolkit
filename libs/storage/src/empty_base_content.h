#pragma once

#include <cstddef>
#include <cstdint>

namespace v8::storage::detail {

/// One index of a table of the empty database: only the key layout matters,
/// the platform writes empty index trees.
struct TableIndexSpec {
    std::uint32_t keyLength = 0;
    bool unique = false;
};

/// One table of the empty file infobase.
struct TableSpec {
    /// Table name as it appears in the root catalog.
    const char* name = nullptr;
    /// Full descriptor text (1cd-format.md §6) with a `{"Files",0,0,0}` node.
    const char* descriptor = nullptr;
    /// Tables with `I`/`NT`/`T` fields get an empty blob file.
    bool hasBlobFile = false;
    /// Range of the table's indexes in `kEmptyBaseIndexes`.
    std::size_t firstIndex = 0;
    std::size_t indexCount = 0;
};

/// One `PARAMS` file of constant content.
struct ParamsFileSpec {
    const char* name = nullptr;
    /// Text without BOM; the writer decides whether to deflate it.
    const char* text = nullptr;
    /// True when the platform keeps the payload deflated in the database.
    bool compressed = false;
};

/// Content captured from a database the platform created with
/// `1cv8 CREATEINFOBASE` (8.3.27.2130), see ADR-0084.
extern const TableIndexSpec kEmptyBaseIndexes[];
extern const TableSpec kEmptyBaseTables[];
extern const std::size_t kEmptyBaseTableCount;
extern const char kEmptyBaseSchemaText[];
extern const std::size_t kEmptyBaseSchemaSize;
extern const char kEmptyBaseSchemaGenerationText[];
extern const std::size_t kEmptyBaseSchemaGenerationSize;
extern const ParamsFileSpec kEmptyBaseParamsFiles[];
extern const std::size_t kEmptyBaseParamsFileCount;
extern const char kEmptyBaseLogInfoTemplate[];
extern const char kEmptyBaseIbParamsTemplate[];
extern const char kEmptyBaseDbNamesVersionTemplate[];

} // namespace v8::storage::detail
