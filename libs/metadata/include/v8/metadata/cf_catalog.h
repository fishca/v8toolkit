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

/// Module a metadata object keeps in the source and 1C offers in the object's
/// context menu («Открыть модуль объекта», «Открыть модуль менеджера», …).
struct ObjectModuleSlot {
    /// 1C's own wording: «Модуль объекта», «Модуль менеджера», «Модуль» …
    std::u16string title;
    /// Number in the element name `<object guid>.<number>`.
    int number = -1;
};

/// Modules of a category in the order 1C lists them; empty when the category
/// has no modules at all (enums, roles, subsystems, …).  The numbers differ per
/// category: a catalog keeps the object module in `.0` and the manager module
/// in `.3`, a document in `.0` and `.2` (ADR-0016).
const std::vector<ObjectModuleSlot>& objectModuleSlots(std::u16string_view categoryGuid);

/// Index of the module 1C opens by double click on an object in the metadata
/// tree.  A common module has no composition and no properties of its own: the
/// module text is the whole object, so 1C shows it right away.  Every other
/// kind opens properties and keeps its modules in the context menu.  Returns 0
/// for «Общие модули» and -1 otherwise (ADR-0017).
int defaultObjectModuleIndex(std::u16string_view categoryGuid);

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
