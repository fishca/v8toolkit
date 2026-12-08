#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "v8/metadata/config_writer.h"

namespace v8::storage {
class DatabaseEditor;
} // namespace v8::storage

namespace v8::metadata {

/// Where a new object of the kind is written (ADR-0103).
///
/// `Applied` — the applied configuration (`CONFIG`): the object has no
/// physical tables and becomes visible at once.  `Staged` — the staged
/// configuration (`CONFIGSAVE`): the object changes table structure, and the
/// change is applied either by our own apply or by the platform.
enum class ObjectKindStorage {
    Applied,
    Staged,
};

/// What the platform keeps next to the descriptor as a separate payload file
/// `<uuid>.<suffix>` (ADR-0108, ADR-0109).
enum class ObjectPayloadKind {
    /// The body of a managed form: the internal form text the configurator
    /// edits and the tree opens.
    Form,
    /// The BSL source of a module: a 1.5 container with `info` flags and
    /// `text` in UTF-8 with BOM.
    Module,
    /// The bytes of a binary template inside the platform's text wrapper
    /// `{1,{#base64:…}}` (ADR-0109).
    Binary,
    /// The bytes of a common picture inside the platform's wrapper
    /// `{1,{<transparent>,0,-1,-1},{{#base64:…}}}`: the first number is the
    /// `LoadTransparent` flag of the picture, `-1,-1` means the size of the
    /// file itself (ADR-0109).
    Picture,
    /// The payload bytes the platform keeps as is: a spreadsheet document
    /// (MXL), a text document or a data composition schema (ADR-0109).
    Raw,
};

/// A payload file of the kind's object: suffix, caption and what the payload
/// holds.
struct ObjectPayloadInfo {
    std::u16string suffix; ///< `0`, `2`
    std::u16string title;  ///< «Форма», «Модуль команды»
    ObjectPayloadKind kind = ObjectPayloadKind::Form;
};

/// One metadata object kind known to the generic writer: the collection GUID
/// from the configuration root, the captions the tree and the menus show, and
/// where the objects are written.
struct ObjectKindInfo {
    /// Stable identifier, EDT spelling (`CommandGroup`); matched
    /// case-insensitively.
    std::u16string id;
    /// «Группа команд».
    std::u16string title;
    /// «Группы команд».
    std::u16string pluralTitle;
    /// Context menu caption of the collection branch:
    /// «Добавить группу команд…».
    std::u16string addActionTitle;
    /// Context menu caption of an object: «Свойства группы команд…».
    std::u16string editActionTitle;
    /// Context menu caption of an object: «Удалить группу команд…».
    std::u16string removeActionTitle;
    /// GUID of the class list in the configuration text.
    std::u16string collectionUuid;
    /// Collection of named child values inside the descriptor — the values of
    /// an enumeration (ADR-0112); empty when the kind keeps no such list.
    std::u16string valuesCollectionUuid;
    ObjectKindStorage storage = ObjectKindStorage::Applied;
    /// True when the kind occupies a physical table, which the engine creates
    /// together with the descriptor (ADR-0113).
    bool createsTables = false;
    /// Payload files the kind keeps next to the descriptor; empty when the
    /// object is a descriptor only.
    std::vector<ObjectPayloadInfo> payloads;
};

/// A named value of an object property: the number the platform writes into
/// the descriptor and the caption the dialog shows (ADR-0103).
struct ObjectPropertyValue {
    std::u16string name;   ///< `ActionsPanel`
    std::u16string number; ///< `4`
    std::u16string title;  ///< «Панель действий»
};

/// What a property value is (ADR-0105).  A named value is one of the platform
/// numbers with a caption, free text is written as is, and a reference is not
/// stored as the text at all: the descriptor keeps the UUID of the object the
/// path names, so the writer resolves the path and the reader renders the UUID
/// back into a path.
enum class ObjectPropertyKind {
    Named,         ///< `CATEGORY=ActionsPanel`
    Text,          ///< free-form platform value, e.g. a number
    Reference,     ///< a path to a metadata object: `Catalog.Организации`
    ReferenceList, ///< paths separated by `;`
    /// A defined type's type set: paths of metadata objects whose generated
    /// reference type is listed in the descriptor as
    /// `{"Pattern",{"#",<TypeId>},…}` (ADR-0106).
    TypeList,
};

/// A property of the descriptor template the generic writer can set.  The
/// template starts with `defaultValue`; `values` lists the accepted named
/// values, numbers are accepted too.  Empty `values` means a free-form value.
struct ObjectPropertyInfo {
    std::u16string key;          ///< `CATEGORY`
    std::u16string title;        ///< «Категория»
    std::u16string defaultValue; ///< `4`
    ObjectPropertyKind kind = ObjectPropertyKind::Named;
    /// The platform refuses the object without this property; the writer
    /// reports the missing value instead of writing a descriptor 1C rejects.
    bool required = false;
    /// English ids of the kinds a reference may name; empty — any kind the
    /// writer knows (`Catalog`, `Constant`, …).
    std::vector<std::u16string> referenceKinds;
    std::vector<ObjectPropertyValue> values;
};

/// One kind a reference path may name: the English id the path is written with
/// (`Catalog`), the GUID of its collection in the configuration root and the
/// Russian caption (`Справочник`), which is accepted in a path too (ADR-0105).
struct ObjectReferenceKindInfo {
    std::u16string id;
    std::u16string title;
    std::u16string collectionUuid;
};

/// Every kind the generic writer can create, read, update and delete.
/// The order is the order of the configuration root collections.
const std::vector<ObjectKindInfo>& objectKinds();

/// Finds a kind by identifier or by any of its Russian captions; nullptr when
/// the kind is unknown.
const ObjectKindInfo* findObjectKind(std::u16string_view idOrTitle);

/// Finds a kind by the GUID of its collection in the configuration root;
/// nullptr when no generic kind writes that collection.
const ObjectKindInfo* findObjectKindByCollection(std::u16string_view collectionUuid);

/// Properties of the kind's descriptor template; empty for an unknown kind.
std::vector<ObjectPropertyInfo> objectKindProperties(std::u16string_view idOrTitle);

/// Payload files of the kind (`<uuid>.<suffix>`); empty when the kind keeps
/// only the descriptor.  Unknown kind — empty.
std::vector<ObjectPayloadInfo> objectKindPayloads(std::u16string_view idOrTitle);

/// True when the kind keeps named child values inside the descriptor — the
/// values of an enumeration (ADR-0112).  False for an unknown kind.
bool objectKindHasValues(std::u16string_view idOrTitle);

/// Every kind a reference path may name, in the order of the collections in the
/// configuration root.
const std::vector<ObjectReferenceKindInfo>& objectReferenceKinds();

/// Russian caption of a reference kind by its English id (`Catalog` →
/// «Справочник»); accepts the Russian caption and the compact spelling
/// (`Справочник`, `РегистрСведений`) too.  Empty for an unknown kind.
std::u16string objectReferenceKindTitle(std::u16string_view idOrTitle);

/// A named child value of a kind whose descriptor holds a list of values: an
/// enumeration value (ADR-0112).  The list order is the descriptor order, and
/// the UUID is the identity the configuration keeps references by, so editing
/// a value preserves it.
struct ObjectValueInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

/// An object of a generic kind as the reader sees it.
struct ObjectInfo {
    std::u16string uuid;
    std::u16string kind;  ///< `ObjectKindInfo::id`
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    /// Values of the template properties as the descriptor stores them, in the
    /// order of `objectKindProperties`.  Empty when the descriptor text does
    /// not match the kind template.
    std::vector<std::pair<std::u16string, std::u16string>> properties;
    /// Measurements and resources of an information register, in descriptor
    /// order (ADR-0118).  Empty for every other kind.
    std::vector<InformationRegisterFieldInfo> fields;
};

/// Draft of a new object: name is validated and must be free; an empty uuid
/// means "generate one".  `properties` overrides the kind defaults of the
/// descriptor template, e.g. `{"category", "8"}` for command groups.
struct ObjectDraft {
    std::u16string kind;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::u16string uuid;
    std::vector<std::pair<std::u16string, std::u16string>> properties;
    /// Child values written together with the descriptor (ADR-0112): empty for
    /// kinds without a values collection, an empty UUID is generated.
    std::vector<ObjectValueInfo> values;
    /// Measurements and resources of an information register (ADR-0118).
    /// Required for `InformationRegister`: the platform refuses a register
    /// with no fields at all.
    std::vector<InformationRegisterFieldDraft> fields;
    /// Document that records the movements of a new accumulation register
    /// (`Document.<имя>` or the bare name).  Required for
    /// `AccumulationRegister`: the platform refuses a register no document
    /// records (ADR-0119).
    std::u16string recorder;
};

/// Changes of an existing object; empty optionals mean "leave as is".
struct ObjectUpdate {
    std::u16string kind;
    std::u16string name;
    std::optional<std::u16string> newName;
    std::optional<std::u16string> synonym;
    std::optional<std::u16string> comment;
    /// Property values to rewrite; keys must belong to the kind, values are
    /// names or platform numbers.  Empty — every property stays as is.
    std::vector<std::pair<std::u16string, std::u16string>> properties;
};

struct ObjectResult {
    std::u16string uuid;
    std::u16string name;
    /// The infobase had no configuration, and this very write created it
    /// (ADR-0033).
    bool configurationCreated = false;
    /// Rows of derived caches (`PARAMS`) dropped by the write.
    std::size_t cachesReset = 0;
};

/// Objects of `kind` from the current configuration (staged when it exists).
/// Sorted by name.  Objects whose descriptor cannot be parsed are skipped, as
/// the configurator shows them without properties rather than hiding them.
bool listObjects(const std::filesystem::path& databasePath, std::u16string_view kind,
                 std::vector<ObjectInfo>* objects, std::u16string* error);

/// One object by name (or by UUID).  `rawText`, when given, receives the
/// descriptor text as stored in the configuration.
bool readObject(const std::filesystem::path& databasePath, std::u16string_view kind,
                std::u16string_view name, ObjectInfo* info, std::u16string* error,
                std::u16string* rawText = nullptr);

/// Creates the object in the applied configuration (ADR-0103): a descriptor
/// file `<uuid>`, the UUID in the class list of the configuration root and an
/// entry in `versions`; derived caches are reset.  An empty infobase gets its
/// first configuration here, as with the other kinds (ADR-0033).
bool addObject(v8::storage::DatabaseEditor& editor, const ObjectDraft& draft,
               ObjectResult* result, std::u16string* error);

/// Renames the object and changes its synonym and comment.  Only the three
/// fields of the descriptor change; the rest of the text stays byte for byte.
bool updateObject(v8::storage::DatabaseEditor& editor, const ObjectUpdate& update,
                  ObjectResult* result, std::u16string* error);

/// Deletes the object: the UUID leaves the class list, the descriptor file
/// `<uuid>` and its payloads `<uuid>.<n>` are deleted, their `versions`
/// entries are dropped and derived caches are reset.  Physical tables are not
/// dropped, as the platform keeps them too (ADR-0044).
bool removeObject(v8::storage::DatabaseEditor& editor, std::u16string_view kind,
                  std::u16string_view name, std::u16string* error);

/// Child values of the object in descriptor order (ADR-0112).  A kind without
/// a values collection yields an empty list; a descriptor whose list cannot be
/// parsed is an error, not an empty list.
bool listObjectValues(const std::filesystem::path& databasePath, std::u16string_view kind,
                      std::u16string_view name, std::vector<ObjectValueInfo>* values,
                      std::u16string* error);

/// Rewrites the values of the object: the list is written in the given order,
/// a value keeps its UUID, an empty UUID means "generate one", and a value that
/// is absent from the list is removed.  Names are validated and must be unique
/// case-insensitively; only kinds with a values collection are accepted.  The
/// caller saves the editor.
bool writeObjectValues(v8::storage::DatabaseEditor& editor, std::u16string_view kind,
                       std::u16string_view name, const std::vector<ObjectValueInfo>& values,
                       ObjectResult* result, std::u16string* error);

/// Reads the payload `<uuid>.<suffix>` of the object as text: the form body of
/// a managed form or the BSL source of a module (ADR-0108).  A payload the
/// platform keeps as bytes is rejected with a hint to
/// `readObjectPayloadBytes`.  A missing payload is read as an empty text.
bool readObjectPayload(const std::filesystem::path& databasePath,
                       std::u16string_view kind, std::u16string_view name,
                       std::u16string_view suffix, std::u16string* text,
                       std::u16string* error);

/// Writes the payload `<uuid>.<suffix>`: a form body as is, a module source as
/// the text inside a 1.5 container; the existing `info` flags of a module are
/// preserved.  The suffix must belong to the kind.  The caller saves the
/// editor.
bool writeObjectPayload(v8::storage::DatabaseEditor& editor, std::u16string_view kind,
                        std::u16string_view name, std::u16string_view suffix,
                        std::u16string_view text, ObjectResult* result,
                        std::u16string* error);

/// Reads the payload `<uuid>.<suffix>` as bytes (ADR-0109): the image of a
/// common picture and the body of a binary template lose the platform's
/// base64 wrapper, a spreadsheet document, a text document and a data
/// composition schema are returned as stored, a form body and a module as
/// their payload bytes.  A missing payload is read as empty bytes.
bool readObjectPayloadBytes(const std::filesystem::path& databasePath,
                            std::u16string_view kind, std::u16string_view name,
                            std::u16string_view suffix, std::vector<std::uint8_t>* bytes,
                            std::u16string* error);

/// Writes the payload `<uuid>.<suffix>` from bytes (ADR-0109): an image and a
/// binary template are wrapped the way the platform stores them, the other
/// payloads are written as is.  The template payload codec follows the
/// template type of the descriptor: `BinaryData` is the base64 wrapper, the
/// other types are raw bytes.  A replaced image keeps the `LoadTransparent`
/// flag of its existing payload.  The caller saves the editor.
bool writeObjectPayloadBytes(v8::storage::DatabaseEditor& editor, std::u16string_view kind,
                             std::u16string_view name, std::u16string_view suffix,
                             const std::vector<std::uint8_t>& bytes, ObjectResult* result,
                             std::u16string* error);

/// Байты изображения из текста payload общей картинки
/// `{1,{<прозрачность>,0,-1,-1},{{#base64:…}}}` (ADR-0109): обёртка
/// разворачивается в файл изображения (PNG/JPEG).  `false` — base64-обёртки в
/// тексте нет (payload не картинка); `transparent` — флаг `LoadTransparent`
/// из заголовка.
bool picturePayloadBytes(std::u16string_view payloadText, std::vector<std::uint8_t>* bytes,
                         bool* transparent, std::u16string* error = nullptr);

} // namespace v8::metadata
