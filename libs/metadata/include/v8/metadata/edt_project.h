#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "v8/base/diagnostic.h"

namespace v8::metadata::edt {

/// One attribute (реквизит) of an EDT metadata object.
struct Attribute {
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    /// Human-readable type as the configurator shows it: «Строка(25)»,
    /// «СправочникСсылка.Контрагенты», «Число(15,2)».  Decoding covers the
    /// primitive types and single reference types; composite types are joined
    /// with «, », unknown ones keep the raw EDT type name.
    std::u16string typeName;
};

/// One form declared in the object's `.mdo`.
struct Form {
    std::u16string name;
    std::u16string type; ///< ListForm, ItemForm, ChoiceForm, …
};

/// A metadata object found in `Configuration/<collection>/<name>/`.
struct Object {
    /// Collection folder in the project («Catalogs», «CommonModules», …).
    std::u16string collection;
    /// Russian caption of the collection («Справочники»), empty if unknown.
    std::u16string collectionTitle;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::u16string uuid;
    std::filesystem::path sourcePath;
    std::vector<Attribute> attributes;
    std::vector<Form> forms;
    /// A `Module.bsl` sits next to the `.mdo` (общий модуль, модуль объекта).
    bool hasModule = false;
};

/// `Configuration.mdo` of the project.
struct Configuration {
    std::u16string name;
    std::u16string synonym;
    std::u16string uuid;
    std::u16string version;
    std::u16string compatibilityMode;
    std::u16string defaultRunMode;
    std::u16string defaultLanguage;
    std::filesystem::path sourcePath;
    std::vector<Object> objects;

    const Object* findObject(std::u16string_view name) const;
};

/// An opened 1C:EDT project (ADR-0004).
///
/// Two layouts are recognised: `src/Configuration/Configuration.mdo`
/// (EDT 2020+, «src» layout) and the older `Configuration/Configuration.mdo`.
/// Only the model described above is filled in; everything else stays in the
/// XML tree, which the reader keeps lossless (ADR-0036).
struct Project {
    std::filesystem::path path;
    std::filesystem::path configurationPath;
    Configuration configuration;
};

/// Opens the project at `path` (project folder, configuration folder or a
/// `.mdo` file).  Problems are reported to `sink`; the project is returned even
/// when some objects fail to parse, so the designer can show what is readable.
std::optional<Project> openProject(const std::filesystem::path& path,
                                   base::DiagnosticSink* sink = nullptr);

/// Russian caption for a collection folder: «Catalogs» → «Справочники».
std::u16string collectionTitle(std::u16string_view collection);

/// Describes the layout a project uses, for the CLI summary.
std::u16string layoutName(const std::filesystem::path& configurationPath);

} // namespace v8::metadata::edt
