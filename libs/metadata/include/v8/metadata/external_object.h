#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "v8/metadata/config_writer.h"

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

/// Value types supported by object, tabular and form attributes.  A reference
/// attribute points to one or more configuration types by their GUIDs
/// (`referenceTypes`); the editor cannot derive those GUIDs without a
/// configuration, so they are supplied explicitly.  `Unknown` is returned by
/// `readExternalFormAttributes` for an attribute whose type pattern the editor
/// does not understand; it cannot be created or assigned explicitly.
enum class ExternalValueKind {
    String,
    Number,
    Date,
    Boolean,
    Reference,
    Unknown,
};

/// Human-readable type: «Строка(20)», «Число(10,2)», «Дата», «Булево»,
/// «Ссылка».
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
    /// Type GUIDs of a reference attribute (one or more, in pattern order).
    std::vector<std::u16string> referenceTypes;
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
    std::vector<std::u16string> referenceTypes;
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
    std::optional<std::vector<std::u16string>> referenceTypes;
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
    std::vector<std::u16string> referenceTypes;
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
    std::vector<std::u16string> referenceTypes;
    std::u16string typeText;
    /// The original `{"Pattern",…}` node serialized as 1C text, including
    /// branches not represented by `kind` and `referenceTypes`.
    std::u16string typePattern;
    /// True when the type pattern contains branches this editor does not
    /// model, or when the whole pattern is unknown.  Such branches are kept
    /// when a known attribute changes its type.
    bool hasUnknownBranches = false;
    /// True for the automatic main attribute of the form («Объект»/«Отчет»).
    /// It stores the bound object and cannot be removed.
    bool isMain = false;
};

/// Changes to an attribute of a managed external form.  `form` and `name`
/// address the attribute; the remaining fields are optional.  An empty
/// `newName` is rejected, while an empty `synonym` clears the title.
struct ExternalFormAttributeUpdate {
    std::u16string form;
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<ExternalValueKind> kind;
    std::optional<std::uint32_t> length;
    std::optional<std::uint32_t> digits;
    std::optional<std::uint32_t> fraction;
    std::optional<std::vector<std::u16string>> referenceTypes;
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

/// A form command to add to an external object without creating a button.
/// An empty `synonym` defaults to the command name and an empty `action` to
/// the command name, so a new command gets the usual handler stub by default.
/// `createHandlers = false` keeps the module untouched.
struct ExternalFormCommandDraft {
    std::u16string form;
    std::u16string name;
    std::u16string synonym;
    std::u16string action;
    bool createHandlers = true;
};

/// A form command of an external object.  `action` is the name of the module
/// procedure the command calls.  `newName` renames the command; references
/// from buttons use the numeric command id, so they stay valid.
struct ExternalFormCommandUpdate {
    std::u16string form;
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> action;
    /// Append an `&НаКлиенте` handler stub for a new action when it is not
    /// declared in the form module yet.
    bool createHandlers = true;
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
    std::u16string defaultFormUuid; ///< empty when the object has no default form
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::vector<ExternalAttributeInfo> attributes;
    std::vector<ExternalTabularSectionInfo> tabularSections;
};

/// A managed-form link to an attribute, tabular section or column that is
/// being removed.  `form` is empty for the external object's `copyinfo`
/// bookkeeping; `item` then names that service element.
struct ExternalReferenceInfo {
    std::u16string form;
    std::u16string item;
};

/// What to do when a removed attribute is still referenced by a managed form.
/// The default (`clearReferences = false`) refuses the deletion and reports
/// the references in `error` (and in `references` when supplied).  With
/// `clearReferences = true` the direct DataPath links and matching `copyinfo`
/// records are cleared in the same save as the attribute removal.
struct ExternalRemoveOptions {
    bool clearReferences = false;
    /// Optional output: the references found.  It is filled both when the
    /// removal is refused and when `clearReferences` is true.
    std::vector<ExternalReferenceInfo>* references = nullptr;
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
bool removeExternalAttribute(const std::filesystem::path& path, std::u16string_view name,
                             const ExternalRemoveOptions& options,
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
bool removeExternalTabularSection(const std::filesystem::path& path, std::u16string_view name,
                                  const ExternalRemoveOptions& options,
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
bool removeExternalTabularAttribute(const std::filesystem::path& path, std::u16string_view tabular,
                                    std::u16string_view name,
                                    const ExternalRemoveOptions& options,
                                    std::u16string* error = nullptr);

/// Creates a new empty managed form.  The first form becomes the default form
/// of the external object; an existing default form is left as is.
bool addExternalForm(const std::filesystem::path& path, const ExternalFormDraft& draft,
                     ExternalFormInfo* result = nullptr, std::u16string* error = nullptr);
/// Reads the managed forms in collection order.
bool readExternalForms(const std::filesystem::path& path,
                       std::vector<ExternalFormInfo>* result,
                       std::u16string* error = nullptr);
/// Makes an existing managed form the default form of the external object.
bool setExternalFormDefault(const std::filesystem::path& path, std::u16string_view form,
                            std::u16string* error = nullptr);
bool updateExternalForm(const std::filesystem::path& path, const ExternalFormUpdate& update,
                        ExternalFormInfo* result = nullptr, std::u16string* error = nullptr);
bool removeExternalForm(const std::filesystem::path& path, std::u16string_view name,
                        std::u16string* error = nullptr);
/// Adds an attribute to a managed form.  The form is addressed by name; the
/// attribute gets the next free numeric identifier and is inserted into the
/// binary form before its trailing service collections.  Reference attributes
/// need at least one type GUID in `referenceTypes`.
bool addExternalFormAttribute(const std::filesystem::path& path,
                              const ExternalFormAttributeDraft& draft,
                              ExternalFormAttributeInfo* result = nullptr,
                              std::u16string* error = nullptr);
/// Changes a form attribute; the attribute is addressed by its current name.
bool updateExternalFormAttribute(const std::filesystem::path& path,
                                 const ExternalFormAttributeUpdate& update,
                                 ExternalFormAttributeInfo* result = nullptr,
                                 std::u16string* error = nullptr);
/// Marks or clears one column of a value-table form attribute in
/// «Использовать всегда».  The binary attribute record stores these fields as
/// column numbers (`{1,{<номер>}}` inside the eighth record field); the writer
/// keeps every other entry untouched and rewrites the count.  `column` is the
/// column name shown by `parseForm`, not its number.  Returns false for a
/// missing attribute/column or an attribute that is not a value table.
bool setExternalFormAttributeUseAlways(const std::filesystem::path& path,
                                       std::u16string_view form,
                                       std::u16string_view attribute,
                                       std::u16string_view column, bool useAlways,
                                       std::u16string* error = nullptr);
/// Removes a form attribute record.  The main attribute of the form cannot be
/// removed.  Other attributes referenced by form items are refused by default;
/// `ExternalRemoveOptions::clearReferences` clears those DataPath links first.
bool removeExternalFormAttribute(const std::filesystem::path& path, std::u16string_view form,
                                 std::u16string_view name,
                                 std::u16string* error = nullptr);
bool removeExternalFormAttribute(const std::filesystem::path& path, std::u16string_view form,
                                 std::u16string_view name,
                                 const ExternalRemoveOptions& options,
                                 std::u16string* error = nullptr);
/// Reads the attributes of a managed form in record order.
bool readExternalFormAttributes(const std::filesystem::path& path, std::u16string_view form,
                                std::vector<ExternalFormAttributeInfo>* result,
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

/// Full editing of the managed form payload.  These operations take the same
/// DTOs as the database form writer (`config_writer.h`); `catalog` is ignored
/// and `form` names the form inside the external object.  The result carries
/// the form UUID and the handler stubs appended to the form module.
///
/// Properties and events of an item are changed by `updateExternalFormItem`.
/// Its `events` and `createHandlers` behave exactly as for database forms:
/// event names are validated against the measured binary layout.  Buttons
/// call a form command and are edited through the command operations below
/// and through `addExternalFormButton`.
bool updateExternalFormItem(const std::filesystem::path& path,
                            const v8::metadata::FormItemUpdate& draft,
                            v8::metadata::FormWriteResult* result = nullptr,
                            std::u16string* error = nullptr);
/// Renames a group or changes its title.
bool updateExternalFormGroup(const std::filesystem::path& path,
                             const v8::metadata::FormGroupUpdate& draft,
                             v8::metadata::FormWriteResult* result = nullptr,
                             std::u16string* error = nullptr);
/// Sets or clears handlers of the form itself.
bool updateExternalFormEvents(const std::filesystem::path& path,
                              const v8::metadata::FormEventsUpdate& draft,
                              v8::metadata::FormWriteResult* result = nullptr,
                              std::u16string* error = nullptr);
/// Changes the form title, auto-title, command-bar location or vertical scroll.
bool updateExternalFormHeader(const std::filesystem::path& path,
                              const v8::metadata::FormHeaderUpdate& draft,
                              v8::metadata::FormWriteResult* result = nullptr,
                              std::u16string* error = nullptr);

/// Form module text is stored directly in the form payload (third root node),
/// not as a separate container element.  `present` reports whether the text
/// is non-empty.
bool readExternalFormModule(const std::filesystem::path& path, std::u16string_view form,
                            v8::metadata::FormModuleInfo* result,
                            std::u16string* error = nullptr);
bool writeExternalFormModule(const std::filesystem::path& path, std::u16string_view form,
                             std::u16string_view text, std::u16string* error = nullptr);

/// Adds a group, button, decoration, pages group or page to a managed external
/// form.  The DTOs are shared with database forms; `catalog` is ignored.
bool addExternalFormGroup(const std::filesystem::path& path,
                          const v8::metadata::FormGroupDraft& draft,
                          v8::metadata::FormWriteResult* result = nullptr,
                          std::u16string* error = nullptr);
bool addExternalFormButton(const std::filesystem::path& path,
                           const v8::metadata::FormButtonDraft& draft,
                           v8::metadata::FormWriteResult* result = nullptr,
                           std::u16string* error = nullptr);
bool addExternalFormDecoration(const std::filesystem::path& path,
                               const v8::metadata::FormDecorationDraft& draft,
                               v8::metadata::FormWriteResult* result = nullptr,
                               std::u16string* error = nullptr);
bool addExternalFormPages(const std::filesystem::path& path,
                          const v8::metadata::FormPagesDraft& draft,
                          v8::metadata::FormWriteResult* result = nullptr,
                          std::u16string* error = nullptr);
bool addExternalFormPage(const std::filesystem::path& path,
                         const v8::metadata::FormPageDraft& draft,
                         v8::metadata::FormWriteResult* result = nullptr,
                         std::u16string* error = nullptr);
/// Removes an item from the form, including nested groups and pages.
bool removeExternalFormItem(const std::filesystem::path& path,
                            const v8::metadata::FormItemDelete& draft,
                            v8::metadata::FormWriteResult* result = nullptr,
                            std::u16string* error = nullptr);
/// Moves an item one position up or down inside its container.
bool moveExternalFormItem(const std::filesystem::path& path,
                          const v8::metadata::FormItemMove& draft,
                          v8::metadata::FormWriteResult* result = nullptr,
                          std::u16string* error = nullptr);
/// Moves a field into a group (or page), out of the group to the top level, or
/// up/down inside its group.  These are the operations behind drag and drop in
/// the form structure tree.
bool moveExternalFormFieldToGroup(const std::filesystem::path& path,
                                  const v8::metadata::FormFieldGroupMove& draft,
                                  v8::metadata::FormWriteResult* result = nullptr,
                                  std::u16string* error = nullptr);
bool moveExternalFormFieldOutOfGroup(const std::filesystem::path& path,
                                     const v8::metadata::FormFieldGroupOut& draft,
                                     v8::metadata::FormWriteResult* result = nullptr,
                                     std::u16string* error = nullptr);
bool moveExternalFormFieldInGroup(const std::filesystem::path& path,
                                  const v8::metadata::FormFieldGroupReorder& draft,
                                  v8::metadata::FormWriteResult* result = nullptr,
                                  std::u16string* error = nullptr);

/// Adds a command to the form command collection without a button.  The
/// command receives the next numeric id and, when requested, an `&НаКлиенте`
/// handler stub is appended to the form module.
bool addExternalFormCommand(const std::filesystem::path& path,
                            const ExternalFormCommandDraft& draft,
                            std::u16string* error = nullptr);
/// Changes a form command (rename, synonym and/or action handler).  Changing
/// the action optionally appends a handler stub to the form module.  Buttons
/// reference commands by numeric id, so renaming a command does not break
/// them.  A command still referenced by a button cannot be removed.
bool updateExternalFormCommand(const std::filesystem::path& path,
                               const ExternalFormCommandUpdate& update,
                               std::u16string* error = nullptr);
bool removeExternalFormCommand(const std::filesystem::path& path, std::u16string_view form,
                               std::u16string_view name, std::u16string* error = nullptr);

/// Template types of an external object.  The numeric codes are the platform
/// values of the descriptor (`0` — spreadsheet document, `1` — binary data,
/// `6` — data composition schema).  BinaryData bodies are wrapped into the
/// platform base64 payload `{1,{#base64:…}}`; the API accepts and returns the
/// raw file bytes.
enum class ExternalTemplateKind {
    SpreadsheetDocument,
    BinaryData,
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
    /// Replace the body when set: a non-empty vector replaces the `<uuid>.0`
    /// element, an empty vector clears the body (removes the element).
    /// `std::nullopt` leaves the body unchanged.
    std::optional<std::vector<std::uint8_t>> body;
};

bool addExternalTemplate(const std::filesystem::path& path, const ExternalTemplateDraft& draft,
                         ExternalTemplateInfo* result = nullptr, std::u16string* error = nullptr);
bool updateExternalTemplate(const std::filesystem::path& path, const ExternalTemplateUpdate& update,
                            ExternalTemplateInfo* result = nullptr,
                            std::u16string* error = nullptr);
/// Reads a template's kind and raw body.  For `BinaryData` the platform base64
/// wrapper is decoded; other kinds return the `<uuid>.0` bytes as they are.
/// A template without a body is a normal state: `raw` is cleared and the call
/// succeeds.  `kind` and `raw` may be null when only one of them is needed.
bool readExternalTemplateBody(const std::filesystem::path& path, std::u16string_view name,
                              ExternalTemplateKind* kind, std::vector<std::uint8_t>* raw = nullptr,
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
