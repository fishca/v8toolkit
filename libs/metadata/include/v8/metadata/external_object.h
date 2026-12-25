#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace v8::metadata::cf {

/// A standalone 1C external data processor (`.epf`) or external report
/// (`.erf`).  Unlike a configuration object it has no infobase rows: both its
/// metadata and all payloads live in one `1C:V8` container.
///
/// The reader (`Reader`) reads these files since ADR-0011.  This interface is
/// its writable counterpart: it creates new files, edits them in place and
/// saves them without the 1C platform.  Edits keep every unmodified element
/// and every unmodified branch of a metadata descriptor.
enum class ExternalKind {
    DataProcessor,
    Report,
};

/// «Внешняя обработка» / «Внешний отчет» — the caption 1C shows in the tree.
std::u16string_view externalKindTitle(ExternalKind kind);

/// Value types supported by object and tabular attributes.
enum class ExternalValueKind {
    String,
    Number,
    Date,
    Boolean,
};

/// Human-readable type: «Строка(20)», «Число(10,2)», «Дата», «Булево».
std::u16string externalValueTypeText(ExternalValueKind kind, std::uint32_t length,
                                     std::uint32_t digits, std::uint32_t fraction);

/// An attribute of the external object or of one of its tabular sections.
struct ExternalAttributeInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    ExternalValueKind kind = ExternalValueKind::String;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    std::u16string typeText;
};

struct ExternalAttributeDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    ExternalValueKind kind = ExternalValueKind::String;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
};

struct ExternalAttributeUpdate {
    /// Current attribute name.
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    std::optional<ExternalValueKind> kind;
    std::optional<std::uint32_t> length;
    std::optional<std::uint32_t> digits;
    std::optional<std::uint32_t> fraction;
};

/// A tabular section of the external object.  Its columns are attributes too.
struct ExternalTabularSectionInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::vector<ExternalAttributeInfo> attributes;
};

struct ExternalTabularSectionDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

struct ExternalTabularSectionUpdate {
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
};

/// Core properties of an external object («Основные»).
struct ExternalObjectUpdate {
    std::optional<std::u16string> name;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
};

/// A managed form of an external object.
struct ExternalFormInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

struct ExternalFormDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

struct ExternalFormUpdate {
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
};

/// A form attribute of an external object.  The binary form stores the
/// attribute number, name, title and type; this is the editable subset.
struct ExternalFormAttributeDraft {
    std::u16string form;
    std::u16string name;
    std::u16string synonym;
    ExternalValueKind kind = ExternalValueKind::String;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
};

struct ExternalFormAttributeInfo {
    std::u16string formUuid;
    std::uint32_t id = 0;
    std::u16string name;
    std::u16string synonym;
    ExternalValueKind kind = ExternalValueKind::String;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    std::u16string typeText;
};

/// Where an input field takes its value from: an attribute of the form itself
/// (the original behaviour), an attribute of the external object, or a column
/// of one of its tabular sections.
enum class ExternalFormFieldSource {
    FormAttribute,
    ObjectAttribute,
    TabularColumn,
};

/// An input field of a managed external form bound to a form attribute, an
/// object attribute or a tabular-section column.  The empty `name` asks for
/// the unique default «Поле<реквизит>»; the empty `title` takes the attribute
/// synonym (or the attribute name).  For `TabularColumn`, `tabular` names the
/// section and `attribute` its column.
struct ExternalFormFieldDraft {
    std::u16string form;
    std::u16string attribute;
    std::u16string name;
    std::u16string title;
    ExternalFormFieldSource source = ExternalFormFieldSource::FormAttribute;
    std::u16string tabular;
};

struct ExternalFormFieldInfo {
    std::u16string formUuid;
    std::uint32_t id = 0;
    std::u16string name;
    std::u16string attribute;
    std::u16string title;
    ExternalFormFieldSource source = ExternalFormFieldSource::FormAttribute;
    std::u16string tabular;
};

/// Adds a table control for a tabular section to a managed external form.
/// Unless overridden, the control is called like the section, its title is
/// the section synonym, and the table gets a «НомерСтроки» column followed by
/// one input column per tabular attribute.  A form can contain one such table
/// per section; a second one is rejected instead of creating two editors for
/// the same rows.  The table is placed on the top level just before the
/// «Основная» group, like an input field.
struct ExternalFormTableDraft {
    std::u16string form;
    std::u16string tabularSection;
    std::u16string name;
    std::u16string title;
    bool withLineNumber = true;
};

struct ExternalFormTableInfo {
    std::u16string formUuid;
    std::uint32_t id = 0;
    std::u16string name;
    std::u16string tabularSection;
    std::u16string title;
    std::vector<std::u16string> columns;
};

struct ExternalObjectInfo {
    ExternalKind kind = ExternalKind::DataProcessor;
    std::u16string rootUuid;   ///< wrapper descriptor named by `root`
    std::u16string objectUuid; ///< contained object; names its module
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::vector<ExternalAttributeInfo> attributes;
    std::vector<ExternalTabularSectionInfo> tabularSections;
};

/// Reads the editable properties of an external processing/report.
bool readExternalObject(const std::filesystem::path& path, ExternalObjectInfo* result,
                        std::u16string* error = nullptr);

/// Builds a new empty external processing/report of container format 1.5.
/// `name` is validated by the same rules as metadata object names.  An
/// existing file is never overwritten: creation fails when `path` exists.
/// The generated file has no module, forms or templates — they are added by
/// the operations below.
bool createExternalObject(const std::filesystem::path& path, ExternalKind kind,
                          std::u16string_view name, std::u16string_view synonym,
                          std::u16string_view comment, ExternalObjectInfo* result = nullptr,
                          std::u16string* error = nullptr);

/// Changes name, synonym and/or comment of an existing external object.
bool updateExternalObject(const std::filesystem::path& path, const ExternalObjectUpdate& update,
                          ExternalObjectInfo* result = nullptr, std::u16string* error = nullptr);

bool addExternalAttribute(const std::filesystem::path& path, const ExternalAttributeDraft& draft,
                          ExternalAttributeInfo* result = nullptr, std::u16string* error = nullptr);
bool updateExternalAttribute(const std::filesystem::path& path,
                             const ExternalAttributeUpdate& update,
                             ExternalAttributeInfo* result = nullptr,
                             std::u16string* error = nullptr);
bool removeExternalAttribute(const std::filesystem::path& path, std::u16string_view name,
                             std::u16string* error = nullptr);

bool addExternalTabularSection(const std::filesystem::path& path,
                               const ExternalTabularSectionDraft& draft,
                               ExternalTabularSectionInfo* result = nullptr,
                               std::u16string* error = nullptr);
bool updateExternalTabularSection(const std::filesystem::path& path,
                                  const ExternalTabularSectionUpdate& update,
                                  ExternalTabularSectionInfo* result = nullptr,
                                  std::u16string* error = nullptr);
bool removeExternalTabularSection(const std::filesystem::path& path, std::u16string_view name,
                                  std::u16string* error = nullptr);

/// Adds a column to a tabular section.  The section itself is addressed by
/// `tabular`; the remaining fields are the same as for object attributes.
struct ExternalTabularAttributeDraft : ExternalAttributeDraft {
    std::u16string tabular;
};

struct ExternalTabularAttributeUpdate : ExternalAttributeUpdate {
    std::u16string tabular;
};

bool addExternalTabularAttribute(const std::filesystem::path& path,
                                 const ExternalTabularAttributeDraft& draft,
                                 ExternalAttributeInfo* result = nullptr,
                                 std::u16string* error = nullptr);
bool updateExternalTabularAttribute(const std::filesystem::path& path,
                                    const ExternalTabularAttributeUpdate& update,
                                    ExternalAttributeInfo* result = nullptr,
                                    std::u16string* error = nullptr);
bool removeExternalTabularAttribute(const std::filesystem::path& path, std::u16string_view tabular,
                                    std::u16string_view name, std::u16string* error = nullptr);

/// Creates a new empty managed form.  The first form becomes the default form
/// of the external object; an existing default form is left as is.
bool addExternalForm(const std::filesystem::path& path, const ExternalFormDraft& draft,
                     ExternalFormInfo* result = nullptr, std::u16string* error = nullptr);
bool updateExternalForm(const std::filesystem::path& path, const ExternalFormUpdate& update,
                        ExternalFormInfo* result = nullptr, std::u16string* error = nullptr);
bool removeExternalForm(const std::filesystem::path& path, std::u16string_view name,
                        std::u16string* error = nullptr);
/// Adds a form attribute of a primitive type to a managed form.  The form is
/// addressed by name; the attribute gets the next free numeric identifier and
/// is inserted into the binary form before its trailing service collections.
bool addExternalFormAttribute(const std::filesystem::path& path,
                              const ExternalFormAttributeDraft& draft,
                              ExternalFormAttributeInfo* result = nullptr,
                              std::u16string* error = nullptr);
/// Adds an input field bound to an existing form attribute.  The field is put
/// on the top level just before the «Основная» group, like a field added to a
/// database form; the attribute is referenced by its numeric form id.
bool addExternalFormField(const std::filesystem::path& path,
                          const ExternalFormFieldDraft& draft,
                          ExternalFormFieldInfo* result = nullptr,
                          std::u16string* error = nullptr);

/// Adds a tabular section to a managed form: a table (`{55}` control) with
/// its columns bound to `Объект.<ТЧ>.<колонка>` by tabular-section and column
/// UUIDs, plus the standard row-number column (`-2`) by default.
bool addExternalFormTable(const std::filesystem::path& path,
                          const ExternalFormTableDraft& draft,
                          ExternalFormTableInfo* result = nullptr,
                          std::u16string* error = nullptr);

/// Template types of an external object.  The numeric codes are the platform
/// values of the descriptor (`0` — spreadsheet document, `6` — data
/// composition schema); `BinaryData` is not accepted because its payload is
/// not the file bytes themselves.
enum class ExternalTemplateKind {
    SpreadsheetDocument,
    ActiveDocument,
    HTMLDocument,
    TextDocument,
    GraphicalSchema,
    DataCompositionSchema,
};

std::u16string_view externalTemplateKindName(ExternalTemplateKind kind);

struct ExternalTemplateInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    ExternalTemplateKind kind = ExternalTemplateKind::SpreadsheetDocument;
};

struct ExternalTemplateDraft {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    ExternalTemplateKind kind = ExternalTemplateKind::SpreadsheetDocument;
    /// Body of `<uuid>.0` (an `.mxl` document, text or schema); empty leaves
    /// the template without a body.
    std::vector<std::uint8_t> body;
};

struct ExternalTemplateUpdate {
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    /// Replace the body when non-empty; an empty vector leaves it unchanged.
    std::vector<std::uint8_t> body;
};

bool addExternalTemplate(const std::filesystem::path& path, const ExternalTemplateDraft& draft,
                         ExternalTemplateInfo* result = nullptr, std::u16string* error = nullptr);
bool updateExternalTemplate(const std::filesystem::path& path, const ExternalTemplateUpdate& update,
                            ExternalTemplateInfo* result = nullptr,
                            std::u16string* error = nullptr);
bool removeExternalTemplate(const std::filesystem::path& path, std::u16string_view name,
                            std::u16string* error = nullptr);

/// Object module (`Ext/ObjectModule.bsl` on disk, element `<object uuid>.0` in
/// the container).  An absent module is a normal state: reading returns empty
/// text and `present == false`; writing creates the module.
bool readExternalModule(const std::filesystem::path& path, std::u16string* text, bool* present,
                        std::u16string* error = nullptr);
bool writeExternalModule(const std::filesystem::path& path, std::u16string_view text,
                         std::u16string* error = nullptr);

} // namespace v8::metadata::cf
