#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace v8::metadata::cf {

/// Well-known description of a top-level metadata collection ("Справочники",
/// "Документы", ...) as 1C identifies it inside the configuration root: the
/// collection is a list `{<guid>, <count>, <object guid>...}`.
struct CategoryInfo {
    std::u16string guid;
    std::u16string title;
    std::u16string typeTitle;
};

/// Table kinds of an object's composition ("Реквизиты", "Формы", ...).
enum class SectionKind {
    Templates,
    Commands,
    TabularSections,
    Attributes,
    Forms,
    TabularAttributes,
    Dimensions,
    Resources,
    AccountingFlags,
    SubcontoFlags,
    Values,
    Columns,
    JournalColumns,
};

const std::vector<CategoryInfo>& categories();
const CategoryInfo* category(std::u16string_view guid);

/// Stable section GUID used to link a section with the 1C table it comes from.
std::u16string sectionGuid(SectionKind kind);
/// Plural title: "Реквизиты".
std::u16string sectionTitle(SectionKind kind);
/// Singular title of one entry: "Реквизит".
std::u16string sectionEntryTitle(SectionKind kind);

/// Recognises a composition table by its GUID.
bool sectionKindForTableGuid(std::u16string_view tableGuid, SectionKind* kind);

/// Position of a composition table in an object's root list.  `tableIndex`
/// counts from the object root (0 is the service flag, 1 the properties,
/// 2 the table count, then the tables themselves); -1 means the table is not
/// at a fixed position and must be found by GUID.
struct SectionLayout {
    SectionKind kind;
    int tableIndex;
};

/// Composition layout for an object category; nullptr when the category has
/// no composition (constants, common modules, ...).
const std::vector<SectionLayout>* layoutForCategory(std::u16string_view categoryGuid);

bool hasComposition(std::u16string_view categoryGuid);

std::u16string zeroGuidText();

} // namespace v8::metadata::cf
