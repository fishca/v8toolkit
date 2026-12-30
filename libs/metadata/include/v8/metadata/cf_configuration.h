#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "v8/metadata/cf_catalog.h"
#include "v8/metadata/cf_text.h"

namespace v8::metadata::cf {

class Source;

/// What the opened container holds; taken from the file extension, as 1C
/// itself does, and refined by the content when the extension is unknown.
enum class ConfigurationKind {
    Unknown,
    Configuration,
    Extension,
    ExternalProcessing,
    ExternalReport,
};

std::u16string configurationKindTitle(ConfigurationKind kind);

struct Entry {
    std::u16string guid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::u16string typeTitle;
    /// Value type: "Строка(50)", "СправочникСсылка.Валюты", "Булево", ...
    std::u16string typeText;
    /// Fill check from the property record: 0 - do not check, 1 - error,
    /// 2 - warning, -1 - not set (not an attribute or unknown record).
    int fillChecking = -1;
    /// «Многострочный» of a string attribute: the eighth field of the property
    /// record (0 - no, 1 - yes).  The platform renders such a field as a text
    /// area even when it is not unlimited, so the form preview needs the flag:
    /// `Documents.АвансовыйОтчет.НазначениеАванса` is `Строка(100)` and still
    /// two lines tall in the client.
    bool multiLine = false;
    std::vector<Entry> children;

    std::u16string displayName() const;
};

struct Section {
    SectionKind kind = SectionKind::Attributes;
    std::u16string guid;
    std::u16string title;
    std::vector<Entry> entries;

    bool isEmpty() const {
        return entries.empty();
    }
};

struct Object {
    std::u16string guid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::u16string categoryGuid;
    std::u16string categoryTitle;
    std::u16string typeTitle;
    std::u16string typeText;
    /// Name of the container element the object text is read from.
    std::u16string elementName;
    bool elementFound = false;
    bool descriptorFound = false;
    bool rootObject = false;
    bool sectionsLoaded = false;
    /// Internal type identifiers of the object (СправочникСсылка, Объект, ...);
    /// used to resolve attribute types.
    std::vector<std::u16string> typeIds;
    std::vector<Section> sections;

    std::u16string displayName() const;
    bool hasSections() const;
    const Section* section(SectionKind kind) const;
};

struct Category {
    std::u16string guid;
    std::u16string title;
    std::u16string typeTitle;
    std::vector<Object> objects;

    bool isEmpty() const {
        return objects.empty();
    }
};

struct Configuration {
    std::u16string name = u"Конфигурация";
    std::u16string synonym;
    std::u16string comment;
    std::u16string version;
    std::u16string configGuid;
    std::filesystem::path sourcePath;
    std::u16string formatLabel;
    std::u16string kindTitle;
    ConfigurationKind kind = ConfigurationKind::Unknown;
    int formatVersion = 0;
    std::uint64_t fileSize = 0;
    std::vector<Category> categories;
    std::vector<std::u16string> warnings;

    std::u16string displayName() const;
    std::size_t objectCount() const;
    const Category* category(std::u16string_view guid) const;
    Category* category(std::u16string_view guid);
    const Object* object(std::u16string_view guid) const;
    Object* object(std::u16string_view guid);
    std::vector<std::u16string> categoryTitles() const;
};

/// Root module of a configuration, i.e. one of the four module texts that
/// belong to the configuration object itself rather than to a metadata
/// object.  1C keeps them in the elements `<descriptor guid>.<number>` of the
/// source, each holding a nested container with a `text` file (ADR-0015).
enum class RootModuleKind {
    ManagedApplication,
    Session,
    ExternalConnection,
    OrdinaryApplication,
};

/// Title 1C shows for the module in the context menu of the root node:
/// «Модуль управляемого приложения», «Модуль сеанса», ...
std::u16string rootModuleTitle(RootModuleKind kind);

/// Number in the source element name: 6, 7, 5 and 0 for the managed
/// application, session, external connection and ordinary application module.
/// -1 for an unknown kind.
int rootModuleSuffix(RootModuleKind kind);

struct RootModule {
    RootModuleKind kind = RootModuleKind::ManagedApplication;
    std::u16string title;
    /// Element name in the source (`<guid>.6`); empty when the configuration
    /// has no such module.
    std::u16string elementName;
    /// Module text; empty when the module exists but is not filled in.
    std::u16string text;
    /// Whether the source holds the module element at all.
    bool present = false;
};

/// Module of a metadata object as 1C lists it in the object's context menu
/// («Модуль объекта», «Модуль менеджера», …).
struct ObjectModule {
    std::u16string title;
    /// Element name in the source (`<object guid>.<number>`); empty when the
    /// object's category has no such module.
    std::u16string elementName;
    /// Module text; empty when the module exists but is not filled in.
    std::u16string text;
    /// Whether the source holds the module element at all.  A missing element
    /// is normal: 1C itself shows an empty module in that case.
    bool present = false;
};

/// Element name that stores the body of a form, template or command
/// referenced by `guid`: 1C keeps the descriptor in `<guid>` and the body in
/// `<guid>.0` (a spreadsheet document or the binary form description).
std::u16string referencePayloadName(std::u16string_view guid);

/// Reads a configuration from an element source and builds the metadata model
/// from its descriptor texts (ported from qtv8reader, MIT).
///
/// Only reading is implemented: the reader never writes and never trusts a
/// declared size, all storage access goes through bounds-checked
/// `storage::Container` or `storage::Database` code (ADR-0010, ADR-0012).
class Reader {
public:
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;
    Reader(Reader&&) = delete;
    Reader& operator=(Reader&&) = delete;
    ~Reader();

    /// Opens a `.cf`/`.cfe`/`.epf`/`.erf` container or a `.1CD` file infobase;
    /// the layout is chosen by the file signature, not by the extension.
    static std::unique_ptr<Reader> open(const std::filesystem::path& path,
                                        std::u16string* error = nullptr);

    /// Opens metadata from an already created source.  `path` is kept for
    /// display and for the file-kind rules of `.epf`/`.erf`; it may be empty
    /// for an in-memory source.
    static std::unique_ptr<Reader> open(std::unique_ptr<Source> source,
                                        const std::filesystem::path& path = {},
                                        std::u16string* error = nullptr);

    bool isOpen() const;
    const Configuration& configuration() const;
    Configuration& configuration();

    bool readElementText(std::u16string_view elementName, std::u16string* text,
                         std::u16string* error = nullptr) const;
    /// Reads the inflated bytes of an arbitrary element.  Forms and templates
    /// are stored as references: the descriptor is `<guid>`, the body is
    /// `<guid>.0`, so the metadata model keeps only the reference.
    bool readElementPayload(std::u16string_view elementName,
                            std::vector<std::uint8_t>* payload,
                            std::u16string* error = nullptr) const;
    /// Whether the source has the element.  A template without a body has no
    /// `<uuid>.0` element; callers that treat an empty template body as a
    /// normal state can check this without mistaking it for a corrupt payload.
    bool hasElement(std::u16string_view elementName) const;
    bool readPayloadText(std::span<const std::uint8_t> payload, std::u16string* text,
                         std::u16string* error = nullptr) const;
    bool readObjectText(const Object& object, std::u16string* text,
                        std::u16string* error = nullptr) const;

    /// Parses verbs, forms, templates and other composition tables of the
    /// object on first use and caches the result in the object.
    bool loadSections(Object& object);

    /// Name, synonym and comment of the object a container element references;
    /// forms and templates are stored as references, not as inline descriptors.
    bool readReferenceName(std::u16string_view guid, std::u16string* name,
                           std::u16string* synonym = nullptr, std::u16string* comment = nullptr);

    /// Readable name of a reference type by its internal GUID
    /// ("СправочникСсылка.Валюты"); empty when the type is unknown.
    std::u16string typeNameForGuid(std::u16string_view typeGuid) const;

    /// The four root modules in the order 1C lists them in the context menu:
    /// managed application, session, external connection, ordinary
    /// application.  Always four entries; `present` tells whether the source
    /// holds the module.
    std::vector<RootModule> rootModules() const;

    /// Modules of a metadata object in the order 1C lists them in the object's
    /// context menu.  Empty when the object's category has no modules (enums,
    /// roles, subsystems, …).  Every module is read from the source on demand,
    /// so this is cheap enough for a context menu; the caller caches the result
    /// when it needs the text twice.
    std::vector<ObjectModule> objectModules(const Object& object) const;

private:
    struct TypeObject {
        std::u16string typeTitle;
        std::u16string name;
    };

    struct ReferenceName {
        std::u16string name;
        std::u16string synonym;
        std::u16string comment;
    };

    Reader();
    bool load(const std::filesystem::path& path, std::u16string* error);
    bool readRootGuid(std::u16string* rootGuid);
    bool parseElementTree(std::u16string_view elementName, TextNode* root) const;
    void buildConfigurationMetadata(const TextNode& configRoot);
    void buildExternalObject(const TextNode& objectRoot, const std::u16string& rootGuid);
    Object buildObject(const std::u16string& guid, const CategoryInfo& info);
    Object objectFromRoot(const std::u16string& guid, const CategoryInfo& info,
                          const TextNode& objectRoot) const;
    void registerObject(const Object& object);

    std::vector<Section> buildSections(const TextNode& objectRoot,
                                       std::u16string_view categoryGuid);
    std::vector<Section> sectionsByTableGuids(const TextNode& objectRoot, int maxDepth);
    bool sectionFromTable(const TextNode& table, SectionKind kind, Section* section);
    Entry entryFromItem(const TextNode& item, SectionKind kind);
    Entry referenceEntry(const std::u16string& guid, SectionKind kind);
    void attachTabularAttributes(const TextNode& item, Entry* entry);

    std::u16string typeTextForItem(const TextNode& item) const;
    std::u16string typeTextForDescriptor(const TextNode& root, const TextNode* descriptor) const;
    std::u16string typeTextFromNode(const TextNode& typeNode) const;
    std::u16string referenceTypeName(std::u16string_view typeGuid) const;
    std::vector<std::u16string> collectTypeIds(const TextNode& objectRoot,
                                               const TextNode* descriptor) const;

    ReferenceName referenceName(std::u16string_view guid);
    /// Text of a module element: a nested container with a `text` file, or
    /// the payload itself in the layouts that store the text directly.
    std::u16string moduleTextFromPayload(std::span<const std::uint8_t> payload) const;
    void addWarning(std::u16string message);

    std::unique_ptr<Source> source_;
    Configuration configuration_;
    std::map<std::u16string, TypeObject> typeIndex_;
    std::map<std::u16string, ReferenceName> referenceNames_;
    std::u16string rootDescriptorGuid_;
};

} // namespace v8::metadata::cf
