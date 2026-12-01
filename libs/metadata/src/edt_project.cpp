#include "v8/metadata/edt_project.h"

#include <algorithm>
#include <fstream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/xml/document.h"

namespace v8::metadata::edt {
namespace {

namespace fs = std::filesystem;
using xml::Node;

struct CollectionInfo {
    const char16_t* name;
    const char16_t* title;
};

/// Collections of the «src» layout.  Unknown folders are still listed by their
/// folder name, so a newer EDT keeps working without a code change.
constexpr CollectionInfo kCollections[] = {
    {u"Catalogs", u"Справочники"},
    {u"Documents", u"Документы"},
    {u"DocumentJournals", u"Журналы документов"},
    {u"Enums", u"Перечисления"},
    {u"Constants", u"Константы"},
    {u"CommonModules", u"Общие модули"},
    {u"CommonForms", u"Общие формы"},
    {u"CommonCommands", u"Общие команды"},
    {u"CommonTemplates", u"Общие макеты"},
    {u"CommonPictures", u"Общие картинки"},
    {u"InformationRegisters", u"Регистры сведений"},
    {u"AccumulationRegisters", u"Регистры накопления"},
    {u"AccountingRegisters", u"Регистры бухгалтерии"},
    {u"CalculationRegisters", u"Регистры расчёта"},
    {u"Reports", u"Отчёты"},
    {u"DataProcessors", u"Обработки"},
    {u"ChartsOfAccounts", u"Планы счетов"},
    {u"ChartsOfCharacteristicTypes", u"Планы видов характеристик"},
    {u"ChartsOfCalculationTypes", u"Планы видов расчёта"},
    {u"BusinessProcesses", u"Бизнес-процессы"},
    {u"Tasks", u"Задачи"},
    {u"ExchangePlans", u"Планы обмена"},
    {u"Roles", u"Роли"},
    {u"Subsystems", u"Подсистемы"},
    {u"SessionParameters", u"Параметры сеанса"},
    {u"FilterCriteria", u"Критерии отбора"},
    {u"Sequences", u"Последовательности"},
    {u"HTTPServices", u"HTTP-сервисы"},
    {u"WebServices", u"Web-сервисы"},
    {u"IntegrationServices", u"Сервисы интеграции"},
    {u"XDTOPackages", u"XDTO-пакеты"},
    {u"Styles", u"Стили"},
    {u"StyleItems", u"Элементы стиля"},
    {u"Interfaces", u"Интерфейсы"},
};

/// `std::filesystem::path` in libstdc++ accepts only char/wchar_t sources, so
/// UTF-16 text has to be converted explicitly.
fs::path fromU16(std::u16string_view text) {
#if defined(_WIN32)
    return fs::path(std::wstring(text.begin(), text.end()));
#else
    return fs::path(base::toUtf8(text));
#endif
}

std::u16string readFileUtf8(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return {};
    }
    std::string bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    return base::fromUtf8(bytes);
}

void report(base::DiagnosticSink* sink, const fs::path& path, std::u16string message) {
    if (sink == nullptr) {
        return;
    }
    sink->error(base::SourceSpan{}, path.u16string() + u": " + std::move(message));
}

/// Picks the Russian value of a `<synonym>` block, or the first one.
/// Reads and parses one XML file; parser diagnostics are re-reported with the
/// file name so the user knows which `.mdo` failed.
std::optional<xml::XmlDocument> parseXmlFile(const fs::path& path, base::DiagnosticSink* sink) {
    const std::u16string text = readFileUtf8(path);
    if (text.empty()) {
        report(sink, path, u"не удалось прочитать файл");
        return std::nullopt;
    }

    base::DiagnosticSink local;
    auto document = xml::XmlDocument::parse(text, &local);
    if (sink != nullptr) {
        for (const base::Diagnostic& diagnostic : local.diagnostics()) {
            const std::u16string message = path.u16string() + u": " + diagnostic.message;
            if (diagnostic.severity == base::Severity::Error) {
                sink->error(diagnostic.span, message);
            } else if (diagnostic.severity == base::Severity::Warning) {
                sink->warning(diagnostic.span, message);
            } else {
                sink->info(diagnostic.span, message);
            }
        }
    }
    return document;
}

std::u16string synonymOf(const Node& node) {
    const Node* synonym = node.child(u"synonym");
    if (synonym == nullptr) {
        return {};
    }

    std::u16string first;
    std::u16string key;
    for (const auto& child : synonym->children()) {
        if (!child->isElement()) {
            continue;
        }
        if (child->localName() == u"key") {
            key = child->textContent();
        } else if (child->localName() == u"value") {
            const std::u16string value = child->textContent();
            if (key == u"ru") {
                return value;
            }
            if (first.empty()) {
                first = value;
            }
        }
    }
    return first;
}

std::u16string referencePrefix(std::u16string_view edtName) {
    if (edtName == u"CatalogRef") {
        return u"СправочникСсылка";
    }
    if (edtName == u"DocumentRef") {
        return u"ДокументСсылка";
    }
    if (edtName == u"EnumRef") {
        return u"ПеречислениеСсылка";
    }
    if (edtName == u"ChartOfAccountsRef") {
        return u"ПланСчетовСсылка";
    }
    if (edtName == u"ChartOfCharacteristicTypesRef") {
        return u"ПланВидовХарактеристикСсылка";
    }
    if (edtName == u"ChartOfCalculationTypesRef") {
        return u"ПланВидовРасчетаСсылка";
    }
    if (edtName == u"ExchangePlanRef") {
        return u"ПланОбменаСсылка";
    }
    if (edtName == u"BusinessProcessRef") {
        return u"БизнесПроцессСсылка";
    }
    if (edtName == u"TaskRef") {
        return u"ЗадачаСсылка";
    }
    return {};
}

std::u16string simpleType(std::u16string_view edtName) {
    if (edtName == u"String") {
        return u"Строка";
    }
    if (edtName == u"Number") {
        return u"Число";
    }
    if (edtName == u"Boolean") {
        return u"Булево";
    }
    if (edtName == u"Date") {
        return u"Дата";
    }
    if (edtName == u"DateTime") {
        return u"ДатаВремя";
    }
    if (edtName == u"UUID") {
        return u"УникальныйИдентификатор";
    }
    if (edtName == u"ValueStorage") {
        return u"ХранилищеЗначения";
    }
    return std::u16string(edtName);
}

/// «Строка(25)», «Число(15,2)», «СправочникСсылка.Товары».
std::u16string formatType(const Node& type) {
    std::vector<std::u16string> types;
    for (const auto& child : type.children()) {
        if (child->isElement() && child->localName() == u"types") {
            types.push_back(child->textContent());
        }
    }
    if (types.empty()) {
        return {};
    }

    std::vector<std::u16string> parts;
    for (const std::u16string& name : types) {
        if (name == u"Ref") {
            const Node* typeSet = type.child(u"typeSet");
            if (typeSet == nullptr) {
                parts.push_back(u"Ссылка");
                continue;
            }
            for (const auto& child : typeSet->children()) {
                if (!child->isElement() || child->localName() != u"types") {
                    continue;
                }
                const std::u16string target = child->textContent();
                const auto dot = target.find(u'.');
                if (dot == std::u16string::npos) {
                    parts.push_back(target);
                    continue;
                }
                const std::u16string prefix = referencePrefix(target.substr(0, dot));
                parts.push_back(prefix.empty() ? target
                                               : prefix + u"." + target.substr(dot + 1));
            }
            continue;
        }

        std::u16string text = simpleType(name);
        if (name == u"String") {
            const Node* qualifiers = type.child(u"stringQualifiers");
            const Node* length = qualifiers != nullptr ? qualifiers->child(u"length") : nullptr;
            if (length != nullptr && !length->textContent().empty()) {
                text += u"(" + length->textContent() + u")";
            }
        } else if (name == u"Number") {
            const Node* qualifiers = type.child(u"numberQualifiers");
            if (qualifiers != nullptr) {
                const std::u16string digits = qualifiers->childValue(u"digits");
                const std::u16string fraction = qualifiers->childValue(u"fractionDigits");
                if (!digits.empty()) {
                    text += u"(" + digits;
                    if (!fraction.empty()) {
                        text += u"," + fraction;
                    }
                    text += u")";
                }
            }
        }
        parts.push_back(text);
    }

    std::u16string result;
    for (const std::u16string& part : parts) {
        if (!result.empty()) {
            result += u", ";
        }
        result += part;
    }
    return result;
}

void readAttributes(const Node& object, Object& target) {
    for (const auto& child : object.children()) {
        if (!child->isElement() || child->localName() != u"attributes") {
            continue;
        }
        Attribute attribute;
        attribute.name = child->childValue(u"name");
        attribute.synonym = synonymOf(*child);
        attribute.comment = child->childValue(u"comment");
        const Node* type = child->child(u"type");
        if (type != nullptr) {
            attribute.typeName = formatType(*type);
        }
        if (!attribute.name.empty()) {
            target.attributes.push_back(std::move(attribute));
        }
    }
}

void readForms(const Node& object, Object& target) {
    for (const auto& child : object.children()) {
        if (!child->isElement() || child->localName() != u"forms") {
            continue;
        }
        Form form;
        form.name = child->childValue(u"name");
        form.type = child->childValue(u"formType");
        if (!form.name.empty()) {
            target.forms.push_back(std::move(form));
        }
    }
}

std::optional<Object> readObject(const fs::path& mdoPath, std::u16string_view collection,
                                  base::DiagnosticSink* sink) {
    const auto document = parseXmlFile(mdoPath, sink);
    if (!document.has_value()) {
        return std::nullopt;
    }
    const Node* root = document->documentElement();
    if (root == nullptr) {
        report(sink, mdoPath, u"в файле объекта нет корневого элемента");
        return std::nullopt;
    }

    Object object;
    object.collection = std::u16string(collection);
    object.collectionTitle = collectionTitle(collection);
    object.name = root->childValue(u"name");
    object.synonym = synonymOf(*root);
    object.comment = root->childValue(u"comment");
    object.uuid = root->attributeValue(u"uuid");
    object.sourcePath = mdoPath;
    object.hasModule = fs::exists(mdoPath.parent_path() / "Module.bsl");
    readAttributes(*root, object);
    readForms(*root, object);

    if (object.name.empty()) {
        report(sink, mdoPath, u"у объекта нет имени");
    }
    return object;
}

/// `Configuration/Configuration.mdo`, `src/Configuration/Configuration.mdo` or
/// the file itself.
std::optional<fs::path> findConfiguration(const fs::path& path) {
    std::error_code ec;
    if (fs::is_regular_file(path, ec) && path.extension() == ".mdo") {
        return path;
    }

    const std::vector<fs::path> candidates = {
        path / "src" / "Configuration" / "Configuration.mdo",
        path / "Configuration" / "Configuration.mdo",
        path / "src" / "Configuration.mdo",
        path / "Configuration.mdo",
    };
    for (const fs::path& candidate : candidates) {
        if (fs::is_regular_file(candidate, ec)) {
            return candidate;
        }
    }
    return std::nullopt;
}

} // namespace

std::u16string collectionTitle(std::u16string_view collection) {
    for (const CollectionInfo& info : kCollections) {
        if (collection == info.name) {
            return info.title;
        }
    }
    return {};
}

std::u16string layoutName(const fs::path& configurationPath) {
    for (const fs::path& part : configurationPath) {
        if (part == fs::path("src")) {
            return u"EDT (src/Configuration)";
        }
    }
    return u"EDT (Configuration)";
}

const Object* Configuration::findObject(std::u16string_view objectName) const {
    for (const Object& object : objects) {
        if (object.name == objectName) {
            return &object;
        }
    }
    return nullptr;
}

std::optional<Project> openProject(const fs::path& path, base::DiagnosticSink* sink) {
    const std::optional<fs::path> configurationPath = findConfiguration(path);
    if (!configurationPath.has_value()) {
        report(sink, path, u"не найден Configuration.mdo: это не проект 1C:EDT");
        return std::nullopt;
    }

    const auto document = parseXmlFile(*configurationPath, sink);
    if (!document.has_value()) {
        return std::nullopt;
    }
    const Node* root = document->documentElement();
    if (root == nullptr) {
        report(sink, *configurationPath, u"в Configuration.mdo нет корневого элемента");
        return std::nullopt;
    }

    Project project;
    project.configurationPath = *configurationPath;
    project.path = configurationPath->parent_path().parent_path();
    if (project.path.filename().u16string() == u"src") {
        project.path = project.path.parent_path();
    }

    Configuration& configuration = project.configuration;
    configuration.sourcePath = *configurationPath;
    configuration.name = root->childValue(u"name");
    configuration.synonym = synonymOf(*root);
    configuration.uuid = root->attributeValue(u"uuid");
    configuration.version = root->childValue(u"version");
    configuration.compatibilityMode = root->childValue(u"compatibilityMode");
    if (configuration.compatibilityMode.empty()) {
        configuration.compatibilityMode = root->childValue(u"configurationExtensionCompatibilityMode");
    }
    configuration.defaultRunMode = root->childValue(u"defaultRunMode");
    configuration.defaultLanguage = root->childValue(u"defaultLanguage");
    if (configuration.defaultLanguage.rfind(u"Language.", 0) == 0) {
        configuration.defaultLanguage.erase(0, 9);
    }

    // Каждый вид — папка `Configuration/Catalogs`, внутри неё папка объекта
    // `Контрагенты/Контрагенты.mdo`.  Незнакомые папки читаются так же, поэтому
    // новая версия EDT не требует правок в коде.
    std::error_code ec;
    const fs::path collectionRoot = configurationPath->parent_path();
    for (const fs::directory_entry& collectionEntry : fs::directory_iterator(collectionRoot, ec)) {
        if (!collectionEntry.is_directory(ec)) {
            continue;
        }
        const fs::path collectionDir = collectionEntry.path();
        const std::u16string collection = collectionDir.filename().u16string();

        for (const fs::directory_entry& objectEntry : fs::directory_iterator(collectionDir, ec)) {
            if (!objectEntry.is_directory(ec)) {
                continue;
            }
            const fs::path objectDir = objectEntry.path();
            const std::u16string objectName = objectDir.filename().u16string();
            const fs::path mdo = objectDir / fromU16(objectName + u".mdo");
            if (!fs::is_regular_file(mdo, ec)) {
                continue;
            }
            std::optional<Object> object = readObject(mdo, collection, sink);
            if (object.has_value()) {
                configuration.objects.push_back(std::move(*object));
            }
        }
    }

    std::sort(configuration.objects.begin(), configuration.objects.end(),
              [](const Object& lhs, const Object& rhs) {
                  if (lhs.collection != rhs.collection) {
                      return lhs.collection < rhs.collection;
                  }
                  return lhs.name < rhs.name;
              });

    return project;
}

} // namespace v8::metadata::edt
