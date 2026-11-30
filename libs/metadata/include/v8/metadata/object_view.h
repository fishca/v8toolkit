#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "v8/metadata/cf_configuration.h"

namespace v8::metadata::cf {

/// One row of the object palette: the property title and its value, exactly as
/// the configurator shows them.  `children` holds the rows 1C nests under a
/// tabular section (the attributes of that section).
struct PropertyRow {
    std::u16string title;
    std::u16string value;
    std::vector<PropertyRow> children;
};

/// A page of the palette («Основные», «Реквизиты», …).
struct PropertySection {
    std::u16string title;
    std::vector<PropertyRow> rows;

    bool isEmpty() const {
        return rows.empty();
    }
};

/// Read-only description of a metadata object for the property palette.
///
/// Only what the reader can parse today is filled in: the descriptor fields
/// (name, synonym, comment), the composition tables and the presence of the
/// object's modules.  The property record of the object (hierarchy, owners,
/// numbering, …) is not decoded yet, so its sections are absent instead of
/// being shown with invented values (ADR-0018).
struct ObjectView {
    /// «Справочник Типы» — the caption 1C gives the palette of the object.
    std::u16string title;
    /// Collection the object belongs to («Справочники»); may be empty.
    std::u16string collectionTitle;
    std::vector<PropertySection> sections;

    bool isEmpty() const;
    const PropertySection* section(std::u16string_view title) const;
};

/// Builds the palette for `object`.  Composition tables are loaded on first use
/// (Reader::loadSections); module texts are not read — only their presence and
/// size, so selecting an object stays cheap on a big configuration.
ObjectView buildObjectView(Reader& reader, Object& object);

} // namespace v8::metadata::cf
