#pragma once

#include <string>

#include "v8/storage/database_writer.h"

namespace v8::metadata {

/// Metadata-only description of a new catalog.
struct CatalogDraft {
    /// Name of the object, e.g. `Справочник1`.
    std::u16string name;
    /// Object UUID in canonical text form; a fresh one is generated when
    /// empty.
    std::u16string uuid;
};

struct CatalogWriteResult {
    /// UUID the object was written with (also the name of its `CONFIG` file).
    std::u16string uuid;
};

/// Writes a new catalog (no attributes, no tabular sections, no commands, no
/// forms) into the configuration of a file infobase.
///
/// The object is added to the staged configuration (`CONFIGSAVE`) together
/// with a refreshed `versions` file and object list, exactly as Designer
/// stores a configuration saved without applying it to the database.  The
/// applied `CONFIG` is not touched: the platform moves the staged copy there
/// and creates the database tables when the configuration is applied
/// (`1cv8 DESIGNER /UpdateDBCfg`), ADR-0030.  Repeated calls accumulate in the
/// staged copy until it is applied.
bool addEmptyCatalog(v8::storage::DatabaseEditor& editor, const CatalogDraft& draft,
                     CatalogWriteResult* result, std::u16string* error);

} // namespace v8::metadata
