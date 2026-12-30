#include "v8/metadata/cf_configuration.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/metadata/cf_catalog.h"
#include "v8/metadata/cf_source.h"
#include "v8/storage/container.h"

namespace v8::metadata::cf {
namespace {

constexpr int kMaxSearchDepth = 64;
constexpr int kMaxTableScanDepth = 10;

std::u16string u16Number(std::int64_t value) {
    if (value == 0) {
        return u"0";
    }
    const bool negative = value < 0;
    std::uint64_t magnitude =
        negative ? static_cast<std::uint64_t>(-(value + 1)) + 1 : static_cast<std::uint64_t>(value);
    std::u16string text;
    while (magnitude != 0) {
        text.insert(text.begin(), static_cast<char16_t>(u'0' + magnitude % 10));
        magnitude /= 10;
    }
    if (negative) {
        text.insert(text.begin(), u'-');
    }
    return text;
}

ConfigurationKind kindForPath(const std::filesystem::path& path) {
    std::string suffix = path.extension().string();
    for (char& ch : suffix) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    if (suffix == ".epf") {
        return ConfigurationKind::ExternalProcessing;
    }
    if (suffix == ".erf") {
        return ConfigurationKind::ExternalReport;
    }
    if (suffix == ".cfe") {
        return ConfigurationKind::Extension;
    }
    if (suffix == ".cf" || suffix == ".cfu") {
        return ConfigurationKind::Configuration;
    }
    return ConfigurationKind::Unknown;
}

const CategoryInfo* categoryGuidForKind(ConfigurationKind kind) {
    switch (kind) {
    case ConfigurationKind::ExternalProcessing:
        // "Обработки".
        return category(u"bf845118-327b-4682-b5c6-285d2a0eb296");
    case ConfigurationKind::ExternalReport:
        // "Отчеты".
        return category(u"631b75a0-29e2-11d6-a3c7-0050bae0a776");
    default:
        return nullptr;
    }
}

std::u16string scalarAt(const TextNode& node, std::size_t index) {
    const TextNode* child = node.child(index);
    return child != nullptr && child->isScalar() ? base::trim(child->value) : std::u16string();
}

bool integerAt(const TextNode& node, std::size_t index, std::int64_t* value) {
    const TextNode* child = node.child(index);
    if (child == nullptr || child->isList()) {
        return false;
    }
    bool ok = false;
    const std::int64_t parsed = child->toInteger(&ok);
    if (!ok) {
        return false;
    }
    if (value != nullptr) {
        *value = parsed;
    }
    return true;
}

bool isGuidNode(const TextNode& node) {
    return node.isScalar() && isGuidText(node.value);
}

std::u16string guidOfNode(const TextNode& node) {
    return isGuidNode(node) ? node.normalizedGuid() : std::u16string();
}

std::u16string findFirstGuidDeep(const TextNode& node, int depth = 0) {
    if (depth > kMaxSearchDepth) {
        return std::u16string();
    }
    if (node.isScalar()) {
        const std::u16string guid = normalizeGuidText(node.value);
        if (!guid.empty() && guid != zeroGuidText()) {
            return guid;
        }
        return std::u16string();
    }
    for (const TextNode& child : node.children) {
        const std::u16string guid = findFirstGuidDeep(child, depth + 1);
        if (!guid.empty()) {
            return guid;
        }
    }
    return std::u16string();
}

std::u16string pickLocalized(const TextNode& node) {
    if (node.isScalar()) {
        return node.value;
    }
    if (node.children.size() >= 3) {
        for (std::size_t i = 1; i + 1 < node.children.size(); i += 2) {
            const TextNode& language = node.children[i];
            const TextNode& text = node.children[i + 1];
            if (language.isScalar() && base::equalsIgnoreCase(language.value, u"ru") &&
                text.isScalar()) {
                return text.value;
            }
        }
    }
    if (node.children.size() >= 3 && node.children[2].isScalar()) {
        return node.children[2].value;
    }
    if (node.children.size() >= 2 && node.children[1].isScalar()) {
        return node.children[1].value;
    }
    return std::u16string();
}

std::u16string synonymOf(const TextNode& descriptor) {
    if (!descriptor.isList() || descriptor.children.size() <= 3) {
        return std::u16string();
    }
    return pickLocalized(descriptor.children[3]);
}

bool descriptorGuid(const TextNode& node, std::u16string* guid) {
    if (!node.isList() || node.children.size() < 3) {
        return false;
    }

    const TextNode& kind = node.children[0];
    if (kind.isList()) {
        return false;
    }
    bool kindOk = false;
    const std::int64_t kindValue = kind.toInteger(&kindOk);
    if (!kindOk || kindValue < 0 || kindValue > 20) {
        return false;
    }

    const TextNode& identity = node.children[1];
    if (!identity.isList() || identity.children.size() != 3) {
        return false;
    }
    if (!identity.children[0].isScalar() || !identity.children[1].isScalar()) {
        return false;
    }
    bool firstOk = false;
    bool secondOk = false;
    const std::int64_t identityFlag = identity.children[0].toInteger(&firstOk);
    const std::int64_t identitySubFlag = identity.children[1].toInteger(&secondOk);
    if (!firstOk || !secondOk) {
        return false;
    }
    if (identityFlag < 0 || identityFlag > 2 || identitySubFlag < 0 || identitySubFlag > 2) {
        return false;
    }

    const TextNode& guidNode = identity.children[2];
    if (!isGuidNode(guidNode)) {
        return false;
    }
    if (node.children[2].isList()) {
        return false;
    }

    const std::u16string normalized = guidNode.normalizedGuid();
    if (normalized.empty() || normalized == zeroGuidText()) {
        return false;
    }
    if (guid != nullptr) {
        *guid = normalized;
    }
    return true;
}

const TextNode* findDescriptorByGuid(const TextNode& node, std::u16string_view guid,
                                     int depth = 0) {
    if (depth > kMaxSearchDepth) {
        return nullptr;
    }
    std::u16string nodeGuid;
    if (descriptorGuid(node, &nodeGuid) && nodeGuid == guid) {
        return &node;
    }
    for (const TextNode& child : node.children) {
        if (const TextNode* found = findDescriptorByGuid(child, guid, depth + 1)) {
            return found;
        }
    }
    return nullptr;
}

const TextNode* findFirstDescriptor(const TextNode& node, int depth = 0) {
    if (depth > kMaxSearchDepth) {
        return nullptr;
    }
    std::u16string nodeGuid;
    if (descriptorGuid(node, &nodeGuid) && !scalarAt(node, 2).empty()) {
        return &node;
    }
    for (const TextNode& child : node.children) {
        if (const TextNode* found = findFirstDescriptor(child, depth + 1)) {
            return found;
        }
    }
    return nullptr;
}

bool findParentNode(const TextNode& node, const TextNode* target, const TextNode** parent,
                    std::size_t* index) {
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        const TextNode& child = node.children[i];
        if (&child == target) {
            if (parent != nullptr) {
                *parent = &node;
            }
            if (index != nullptr) {
                *index = i;
            }
            return true;
        }
        if (findParentNode(child, target, parent, index)) {
            return true;
        }
    }
    return false;
}

struct DescriptorInfo {
    bool found = false;
    std::u16string guid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

DescriptorInfo descriptorFor(const TextNode& root) {
    DescriptorInfo info;
    const TextNode* descriptor = findFirstDescriptor(root);
    if (descriptor == nullptr) {
        return info;
    }
    info.found = true;
    std::u16string guid;
    descriptorGuid(*descriptor, &guid);
    info.guid = guid;
    info.name = scalarAt(*descriptor, 2);
    info.synonym = synonymOf(*descriptor);
    info.comment = scalarAt(*descriptor, 4);
    return info;
}

// Property record of an attribute (record kind 27): `{27,{2,дескриптор,
// {Pattern,{…}}},…}`.  Descriptor kinds 2 and 3 are an attribute and a
// tabular-section attribute of an object, a dimension or a resource; the
// remaining fields are the attribute's properties in the order the XML dump
// reports them.
bool isAttributePropertyRecord(const TextNode& node) {
    if (!node.isList() || node.children.size() < 2) {
        return false;
    }
    const TextNode& recordKind = node.children[0];
    const TextNode& head = node.children[1];
    if (!recordKind.isScalar() || recordKind.scalar() != u"27" || !head.isList() ||
        head.children.size() < 2) {
        return false;
    }
    const TextNode& headKind = head.children[0];
    const TextNode& descriptor = head.children[1];
    const bool descriptorKind = descriptor.isList() && descriptor.children.size() >= 3 &&
                                descriptor.children[0].isScalar() &&
                                (descriptor.children[0].scalar() == u"2" ||
                                 descriptor.children[0].scalar() == u"3") &&
                                descriptor.children[2].isString();
    return headKind.isScalar() && headKind.scalar() == u"2" && descriptorKind;
}

/// Integer field of an attribute property record; false — the record has no
/// such field or it is not a number.
bool attributePropertyRecordField(const TextNode& node, std::size_t index, int* value) {
    if (!isAttributePropertyRecord(node) || node.children.size() <= index) {
        return false;
    }
    const TextNode& field = node.children[index];
    if (!field.isInteger()) {
        return false;
    }
    *value = static_cast<int>(field.toInteger());
    return true;
}

// The fill check lives in the property record of an attribute: its thirteenth
// field is 0 (do not check), 1 (error) or 2 (warning).
int fillCheckingFromEntry(const TextNode& node) {
    int code = 0;
    if (attributePropertyRecordField(node, 13, &code) && code >= 0 && code <= 2) {
        return code;
    }
    for (const TextNode& child : node.children) {
        const int found = fillCheckingFromEntry(child);
        if (found >= 0) {
            return found;
        }
    }
    return -1;
}

// «Многострочный» is the eighth field of the same record.  The place is
// verified against the 8.3.27 configuration dump of УТ 11.5:
// `НазначениеАванса` (multi-line and extended edit), `ПереченьСопроводительных
// Документов` (multi-line only) and `КоличествоДокументов` (neither) give
// 1/1, 1/0 and 0/0 in the fields 8 and 18 (indexes 7 and 17).
bool multiLineFromEntry(const TextNode& node) {
    int code = 0;
    if (attributePropertyRecordField(node, 7, &code)) {
        return code == 1;
    }
    for (const TextNode& child : node.children) {
        if (multiLineFromEntry(child)) {
            return true;
        }
    }
    return false;
}

bool hasFillChecking(SectionKind kind) {
    return kind == SectionKind::Attributes || kind == SectionKind::TabularAttributes ||
           kind == SectionKind::Dimensions || kind == SectionKind::Resources;
}

int sectionRank(SectionKind kind) {
    switch (kind) {
    case SectionKind::Dimensions:
        return 0;
    case SectionKind::Resources:
        return 1;
    case SectionKind::Attributes:
        return 2;
    case SectionKind::AccountingFlags:
        return 3;
    case SectionKind::SubcontoFlags:
        return 4;
    case SectionKind::Values:
        return 5;
    case SectionKind::JournalColumns:
        return 6;
    case SectionKind::TabularSections:
        return 7;
    case SectionKind::Forms:
        return 8;
    case SectionKind::Commands:
        return 9;
    case SectionKind::Templates:
        return 10;
    case SectionKind::TabularAttributes:
        return 11;
    case SectionKind::Columns:
        return 12;
    }
    return 13;
}

bool hasSection(const std::vector<Section>& sections, SectionKind kind) {
    for (const Section& section : sections) {
        if (section.kind == kind) {
            return true;
        }
    }
    return false;
}

void sortSections(std::vector<Section>& sections) {
    std::stable_sort(sections.begin(), sections.end(),
                     [](const Section& left, const Section& right) {
                         return sectionRank(left.kind) < sectionRank(right.kind);
                     });
}

std::u16string extractVersionNumber(const TextNode& root) {
    if (root.isList()) {
        const TextNode* format = root.child(2);
        if (format != nullptr && format->isList()) {
            const TextNode* number = format->child(0);
            if (number != nullptr && number->isInteger()) {
                return std::u16string(number->value);
            }
        }
    }

    std::int64_t maximum = -1;
    std::function<void(const TextNode&, int)> walk = [&](const TextNode& node, int depth) {
        if (depth > 16) {
            return;
        }
        if (node.isScalar()) {
            bool ok = false;
            const std::int64_t value = node.toInteger(&ok);
            if (ok && value > maximum) {
                maximum = value;
            }
            return;
        }
        for (const TextNode& child : node.children) {
            walk(child, depth + 1);
        }
    };
    walk(root, 0);
    return maximum > 0 ? u16Number(maximum) : std::u16string();
}

} // namespace

std::u16string configurationKindTitle(ConfigurationKind kind) {
    switch (kind) {
    case ConfigurationKind::Configuration:
        return u"Конфигурация";
    case ConfigurationKind::Extension:
        return u"Расширение конфигурации";
    case ConfigurationKind::ExternalProcessing:
        return u"Внешняя обработка";
    case ConfigurationKind::ExternalReport:
        return u"Внешний отчет";
    case ConfigurationKind::Unknown:
        break;
    }
    return u"Файл 1С";
}

std::u16string Entry::displayName() const {
    if (!name.empty()) {
        return name;
    }
    if (!synonym.empty()) {
        return synonym;
    }
    if (!guid.empty()) {
        return guid;
    }
    return u"(без имени)";
}

std::u16string Object::displayName() const {
    if (!name.empty()) {
        return name;
    }
    if (!synonym.empty()) {
        return synonym;
    }
    if (!guid.empty()) {
        return guid;
    }
    return u"(без имени)";
}

bool Object::hasSections() const {
    for (const Section& section : sections) {
        if (!section.isEmpty()) {
            return true;
        }
    }
    return false;
}

const Section* Object::section(SectionKind kind) const {
    for (const Section& section : sections) {
        if (section.kind == kind) {
            return &section;
        }
    }
    return nullptr;
}

std::u16string Configuration::displayName() const {
    if (!name.empty()) {
        return name;
    }
    if (!synonym.empty()) {
        return synonym;
    }
    if (!configGuid.empty()) {
        return configGuid;
    }
    return kindTitle.empty() ? u"Конфигурация" : kindTitle;
}

std::size_t Configuration::objectCount() const {
    std::size_t total = 0;
    for (const Category& item : categories) {
        total += item.objects.size();
    }
    return total;
}

const Category* Configuration::category(std::u16string_view guid) const {
    for (const Category& item : categories) {
        if (base::equalsIgnoreCase(item.guid, guid)) {
            return &item;
        }
    }
    return nullptr;
}

Category* Configuration::category(std::u16string_view guid) {
    for (Category& item : categories) {
        if (base::equalsIgnoreCase(item.guid, guid)) {
            return &item;
        }
    }
    return nullptr;
}

const Object* Configuration::object(std::u16string_view guid) const {
    for (const Category& item : categories) {
        for (const Object& object : item.objects) {
            if (base::equalsIgnoreCase(object.guid, guid)) {
                return &object;
            }
        }
    }
    return nullptr;
}

Object* Configuration::object(std::u16string_view guid) {
    for (Category& item : categories) {
        for (Object& object : item.objects) {
            if (base::equalsIgnoreCase(object.guid, guid)) {
                return &object;
            }
        }
    }
    return nullptr;
}

std::vector<std::u16string> Configuration::categoryTitles() const {
    std::vector<std::u16string> result;
    for (const Category& item : categories) {
        if (!item.isEmpty()) {
            result.push_back(item.title);
        }
    }
    return result;
}

Reader::Reader() = default;

Reader::~Reader() = default;

std::unique_ptr<Reader> Reader::open(const std::filesystem::path& path, std::u16string* error) {
    if (error != nullptr) {
        error->clear();
    }

    // A file infobase is named by its folder, so both the folder and the
    // `1Cv8.1CD` inside it open the same configuration.
    std::u16string resolveError;
    const std::filesystem::path databasePath = resolveFileInfobasePath(path, &resolveError);
    if (databasePath.empty()) {
        if (error != nullptr) {
            *error = resolveError.empty() ? u"Не удалось определить файл базы" : resolveError;
        }
        return nullptr;
    }

    std::unique_ptr<Source> source = openSource(databasePath, error);
    if (source == nullptr) {
        return nullptr;
    }
    return open(std::move(source), databasePath, error);
}

std::unique_ptr<Reader> Reader::open(std::unique_ptr<Source> source,
                                     const std::filesystem::path& path, std::u16string* error) {
    auto reader = std::unique_ptr<Reader>(new Reader());
    if (source == nullptr) {
        if (error != nullptr) {
            *error = u"Не указан источник метаданных";
        }
        return nullptr;
    }
    reader->source_ = std::move(source);
    if (!reader->load(path, error)) {
        return nullptr;
    }
    return reader;
}

bool Reader::isOpen() const {
    return source_ != nullptr;
}

const Configuration& Reader::configuration() const {
    return configuration_;
}

Configuration& Reader::configuration() {
    return configuration_;
}

bool Reader::load(const std::filesystem::path& path, std::u16string* error) {
    if (error != nullptr) {
        error->clear();
    }

    configuration_ = Configuration();
    typeIndex_.clear();
    referenceNames_.clear();
    rootDescriptorGuid_.clear();

    configuration_.sourcePath = path;
    configuration_.formatVersion = source_->formatVersion();
    configuration_.formatLabel = source_->formatLabel();
    configuration_.fileSize = source_->fileSize();
    configuration_.kind = kindForPath(path);
    configuration_.kindTitle = configurationKindTitle(configuration_.kind);

    std::u16string rootGuid;
    if (!readRootGuid(&rootGuid)) {
        if (configuration_.kind == ConfigurationKind::Unknown) {
            configuration_.kind = ConfigurationKind::Configuration;
            configuration_.kindTitle = configurationKindTitle(configuration_.kind);
        }
        // Пустая файловая база (1CD) конфигурации не содержит — это её обычное
        // состояние: конфигурацию создаст первая правка (ADR-0033, ADR-0084).
        // Для контейнеров (.cf, .cfe, .epf) отсутствие `root` — ошибка.
        if (source_->formatVersion() != 0) {
            addWarning(u"В контейнере нет элемента «root» — метаданные не найдены");
        }
        return true;
    }

    configuration_.configGuid = rootGuid;
    if (configuration_.kind == ConfigurationKind::Unknown) {
        configuration_.kind = ConfigurationKind::Configuration;
        configuration_.kindTitle = configurationKindTitle(configuration_.kind);
    }

    TextNode objectRoot;
    if (!parseElementTree(rootGuid, &objectRoot)) {
        addWarning(u"Не удалось прочитать объект метаданных " + rootGuid);
        return true;
    }

    if (configuration_.kind == ConfigurationKind::ExternalProcessing ||
        configuration_.kind == ConfigurationKind::ExternalReport) {
        buildExternalObject(objectRoot, rootGuid);
        return true;
    }

    buildConfigurationMetadata(objectRoot);
    if (configuration_.categories.empty()) {
        // Possibly an external processing saved with a wrong extension.
        const DescriptorInfo descriptor = descriptorFor(objectRoot);
        if (descriptor.found && !descriptor.name.empty()) {
            configuration_.kind = ConfigurationKind::ExternalProcessing;
            configuration_.kindTitle = configurationKindTitle(configuration_.kind);
            buildExternalObject(objectRoot, rootGuid);
            return true;
        }
    }

    const TextNode* descriptor = findDescriptorByGuid(objectRoot, rootGuid);
    if (descriptor == nullptr) {
        descriptor = findFirstDescriptor(objectRoot);
    }
    if (descriptor != nullptr) {
        configuration_.name = scalarAt(*descriptor, 2);
        configuration_.synonym = synonymOf(*descriptor);
        configuration_.comment = scalarAt(*descriptor, 4);
        std::u16string descriptorGuidText;
        if (descriptorGuid(*descriptor, &descriptorGuidText)) {
            rootDescriptorGuid_ = descriptorGuidText;
        }
    }

    if (source_->exists(u"version")) {
        std::vector<std::uint8_t> payload;
        if (source_->read(u"version", &payload, nullptr)) {
            std::u16string versionText;
            if (readPayloadText(payload, &versionText, nullptr)) {
                TextNode versionRoot;
                if (parseText(versionText, versionRoot, nullptr)) {
                    configuration_.version = extractVersionNumber(versionRoot);
                }
            }
        }
    }

    if (configuration_.categories.empty()) {
        addWarning(u"В объекте конфигурации не найдены таблицы метаданных");
    }
    return true;
}

bool Reader::readRootGuid(std::u16string* rootGuid) {
    if (rootGuid != nullptr) {
        rootGuid->clear();
    }

    TextNode rootText;
    if (source_->exists(u"root")) {
        if (!parseElementTree(u"root", &rootText)) {
            addWarning(u"Не удалось разобрать элемент «root»");
            return false;
        }

        const TextNode* second = rootText.child(1);
        if (second != nullptr && isGuidNode(*second)) {
            const std::u16string guid = second->normalizedGuid();
            if (!guid.empty()) {
                if (rootGuid != nullptr) {
                    *rootGuid = guid;
                }
                return true;
            }
        }

        const std::u16string guid = findFirstGuidDeep(rootText);
        if (guid.empty()) {
            addWarning(u"В элементе «root» не найден идентификатор объекта");
            return false;
        }
        if (rootGuid != nullptr) {
            *rootGuid = guid;
        }
        return true;
    }

    // Extensions (.cfe) keep the reference to the configuration object in the
    // `configinfo` element.
    if (source_->exists(u"configinfo")) {
        if (!parseElementTree(u"configinfo", &rootText)) {
            addWarning(u"Не удалось разобрать элемент «configinfo»");
            return false;
        }
        const std::u16string guid = findFirstGuidDeep(rootText);
        if (guid.empty()) {
            addWarning(u"В элементе «configinfo» не найден идентификатор объекта конфигурации");
            return false;
        }
        if (rootGuid != nullptr) {
            *rootGuid = guid;
        }
        if (configuration_.kind == ConfigurationKind::Unknown) {
            configuration_.kind = ConfigurationKind::Extension;
            configuration_.kindTitle = configurationKindTitle(configuration_.kind);
        }
        return true;
    }

    return false;
}

bool Reader::parseElementTree(std::u16string_view elementName, TextNode* root) const {
    if (root != nullptr) {
        *root = TextNode();
    }
    if (source_ == nullptr) {
        return false;
    }

    std::vector<std::uint8_t> payload;
    if (!source_->read(elementName, &payload, nullptr) || payload.empty()) {
        return false;
    }

    std::u16string text;
    if (!readPayloadText(payload, &text, nullptr) || base::trim(text).empty()) {
        return false;
    }

    TextNode parsed;
    if (!parseSequence(text, parsed, nullptr)) {
        return false;
    }
    if (root != nullptr) {
        *root = std::move(parsed);
    }
    return true;
}

bool Reader::readElementText(std::u16string_view elementName, std::u16string* text,
                             std::u16string* error) const {
    if (text != nullptr) {
        text->clear();
    }
    if (error != nullptr) {
        error->clear();
    }
    if (source_ == nullptr) {
        if (error != nullptr) {
            *error = u"Источник метаданных не открыт";
        }
        return false;
    }

    std::vector<std::uint8_t> payload;
    if (!source_->read(elementName, &payload, error)) {
        return false;
    }
    return readPayloadText(payload, text, error);
}

bool Reader::readElementPayload(std::u16string_view elementName,
                                std::vector<std::uint8_t>* payload,
                                std::u16string* error) const {
    if (payload != nullptr) {
        payload->clear();
    }
    if (error != nullptr) {
        error->clear();
    }
    if (source_ == nullptr) {
        if (error != nullptr) {
            *error = u"Источник метаданных не открыт";
        }
        return false;
    }
    return source_->read(elementName, payload, error);
}

bool Reader::hasElement(std::u16string_view elementName) const {
    return source_ != nullptr && source_->exists(elementName);
}

bool Reader::readPayloadText(std::span<const std::uint8_t> payload, std::u16string* text,
                             std::u16string* error) const {
    if (text != nullptr) {
        text->clear();
    }
    if (error != nullptr) {
        error->clear();
    }
    if (payload.empty()) {
        return true;
    }

    std::u16string decoded;
    if (const std::optional<std::u16string> result = decodeText(payload, nullptr)) {
        decoded = *result;
    }
    if (decoded.empty()) {
        if (error != nullptr) {
            *error = u"Не удалось определить кодировку текста описания";
        }
        return false;
    }
    if (text != nullptr) {
        *text = std::move(decoded);
    }
    return true;
}

bool Reader::readObjectText(const Object& object, std::u16string* text,
                            std::u16string* error) const {
    const std::u16string& name = object.elementName.empty() ? object.guid : object.elementName;
    return readElementText(name, text, error);
}

std::u16string referencePayloadName(std::u16string_view guid) {
    std::u16string name(guid);
    name += u".0";
    return name;
}

std::u16string rootModuleTitle(RootModuleKind kind) {
    switch (kind) {
    case RootModuleKind::ManagedApplication:
        return u"Модуль управляемого приложения";
    case RootModuleKind::Session:
        return u"Модуль сеанса";
    case RootModuleKind::ExternalConnection:
        return u"Модуль внешнего соединения";
    case RootModuleKind::OrdinaryApplication:
        return u"Модуль обычного приложения";
    }
    return std::u16string();
}

int rootModuleSuffix(RootModuleKind kind) {
    switch (kind) {
    case RootModuleKind::ManagedApplication:
        return 6;
    case RootModuleKind::Session:
        return 7;
    case RootModuleKind::ExternalConnection:
        return 5;
    case RootModuleKind::OrdinaryApplication:
        return 0;
    }
    return -1;
}

std::vector<RootModule> Reader::rootModules() const {
    // Suffixes are numbered as in the configuration container: the root
    // object's own files start at .0, so .5/.6/.7 are the module slots 1C
    // hands out next to them.
    std::vector<RootModule> modules;
    modules.reserve(4);
    for (const RootModuleKind kind :
         {RootModuleKind::ManagedApplication, RootModuleKind::Session,
          RootModuleKind::ExternalConnection, RootModuleKind::OrdinaryApplication}) {
        RootModule module;
        module.kind = kind;
        module.title = rootModuleTitle(kind);
        modules.push_back(std::move(module));
    }
    if (source_ == nullptr || rootDescriptorGuid_.empty()) {
        return modules;
    }

    for (RootModule& module : modules) {
        const std::u16string elementName =
            rootDescriptorGuid_ + u"." + u16Number(rootModuleSuffix(module.kind));
        std::vector<std::uint8_t> payload;
        if (!source_->read(elementName, &payload, nullptr) || payload.empty()) {
            continue;
        }
        module.present = true;
        module.elementName = elementName;
        module.text = moduleTextFromPayload(payload);
    }
    return modules;
}

std::vector<ObjectModule> Reader::objectModules(const Object& object) const {
    std::vector<ObjectModule> modules;
    if (source_ == nullptr) {
        return modules;
    }

    // The layout depends on the metadata kind: a catalog keeps the object and
    // manager modules in .0 and .3, a document in .0 and .2, a register in .1
    // and .2 (ADR-0016).  Element names are built from the element the object
    // text itself is read from, which is its GUID for every category.
    const std::vector<ObjectModuleSlot>& slots = objectModuleSlots(object.categoryGuid);
    if (slots.empty()) {
        return modules;
    }
    // An external object is wrapped into a container file named after the
    // wrapper's GUID: `root` points at that wrapper, while the module and every
    // reference inside the wrapper use the contained object's GUID.  For a
    // configuration object both identifiers coincide; for `.epf`/`.erf` they
    // do not, and looking under `elementName` finds no module (ADR-0235).
    const bool external = configuration_.kind == ConfigurationKind::ExternalProcessing ||
                          configuration_.kind == ConfigurationKind::ExternalReport;
    const std::u16string& prefix = external
                                       ? object.guid
                                       : (object.elementName.empty() ? object.guid
                                                                      : object.elementName);
    if (prefix.empty()) {
        return modules;
    }

    modules.reserve(slots.size());
    for (const ObjectModuleSlot& slot : slots) {
        if (slot.number < 0) {
            continue;
        }
        // An external report/processor has no manager: the XML dump keeps only
        // Ext/ObjectModule.bsl.  The category table is shared with the
        // configuration object, so filter the manager slot here.
        if (external && slot.number != 0) {
            continue;
        }
        ObjectModule module;
        module.title = slot.title;
        module.elementName = prefix + u"." + u16Number(slot.number);
        std::vector<std::uint8_t> payload;
        if (!source_->read(module.elementName, &payload, nullptr) || payload.empty()) {
            modules.push_back(std::move(module));
            continue;
        }
        module.present = true;
        module.text = moduleTextFromPayload(payload);
        modules.push_back(std::move(module));
    }
    return modules;
}

std::u16string Reader::moduleTextFromPayload(std::span<const std::uint8_t> payload) const {
    if (payload.empty()) {
        return std::u16string();
    }

    // 8.3 stores every module in a nested container holding `info` and
    // `text`; a payload that is not a container is taken as the text itself.
    if (storage::Container::looksLikeContainer(payload)) {
        std::vector<std::uint8_t> bytes(payload.begin(), payload.end());
        const std::unique_ptr<storage::Container> nested =
            storage::Container::fromBytes(std::move(bytes), nullptr);
        if (nested != nullptr) {
            for (const std::u16string_view childName :
                 {std::u16string_view(u"text"), std::u16string_view(u"module")}) {
                const storage::ContainerElement* child = nested->find(childName);
                if (child == nullptr) {
                    continue;
                }
                std::vector<std::uint8_t> childPayload;
                if (!nested->readPayload(*child, childPayload, nullptr, nullptr)) {
                    continue;
                }
                std::u16string text;
                if (readPayloadText(childPayload, &text, nullptr)) {
                    return text;
                }
            }
            return std::u16string();
        }
    }

    std::u16string text;
    if (readPayloadText(payload, &text, nullptr)) {
        return text;
    }
    return std::u16string();
}

void Reader::buildConfigurationMetadata(const TextNode& configRoot) {
    std::map<std::u16string, std::vector<std::u16string>> references;
    std::function<void(const TextNode&, int)> scan = [&](const TextNode& node, int depth) {
        if (depth > kMaxSearchDepth) {
            return;
        }
        if (node.isList() && node.children.size() >= 2) {
            const TextNode& first = node.children[0];
            std::int64_t count = 0;
            const CategoryInfo* info =
                first.isScalar() ? category(base::trim(first.value)) : nullptr;
            if (info != nullptr && integerAt(node, 1, &count)) {
                const std::u16string categoryGuid = normalizeGuidText(first.value);
                const std::int64_t available = static_cast<std::int64_t>(node.children.size()) - 2;
                if (count > available) {
                    count = available;
                }
                std::vector<std::u16string>& list = references[categoryGuid];
                for (std::int64_t i = 0; i < count; ++i) {
                    const TextNode& item = node.children[static_cast<std::size_t>(i) + 2];
                    const std::u16string guid = guidOfNode(item);
                    if (!guid.empty() && std::find(list.begin(), list.end(), guid) == list.end()) {
                        list.push_back(guid);
                    }
                }
            }
        }
        for (const TextNode& child : node.children) {
            scan(child, depth + 1);
        }
    };
    scan(configRoot, 0);

    struct Task {
        std::size_t categoryIndex = 0;
        std::u16string guid;
        const CategoryInfo* info = nullptr;
    };

    std::vector<Task> tasks;
    std::vector<Category> builtCategories;

    for (const CategoryInfo& info : categories()) {
        const auto it = references.find(info.guid);
        if (it == references.end() || it->second.empty()) {
            continue;
        }

        Category catalogCategory;
        catalogCategory.guid = info.guid;
        catalogCategory.title = info.title;
        catalogCategory.typeTitle = info.typeTitle;

        std::vector<std::u16string> seen;
        for (const std::u16string& guid : it->second) {
            if (std::find(seen.begin(), seen.end(), guid) != seen.end()) {
                continue;
            }
            seen.push_back(guid);
            Task task;
            task.categoryIndex = builtCategories.size();
            task.guid = guid;
            task.info = &info;
            tasks.push_back(std::move(task));
        }
        if (seen.empty()) {
            continue;
        }
        builtCategories.push_back(std::move(catalogCategory));
    }

    if (tasks.empty()) {
        return;
    }

    for (const Task& task : tasks) {
        builtCategories[task.categoryIndex].objects.push_back(buildObject(task.guid, *task.info));
    }

    for (Category& item : builtCategories) {
        if (!item.objects.empty()) {
            configuration_.categories.push_back(std::move(item));
        }
    }

    for (const Category& item : configuration_.categories) {
        for (const Object& object : item.objects) {
            registerObject(object);
        }
    }
}

void Reader::buildExternalObject(const TextNode& objectRoot, const std::u16string& rootGuid) {
    const CategoryInfo* info = categoryGuidForKind(configuration_.kind);
    if (info == nullptr) {
        return;
    }

    Category category;
    category.guid = info->guid;
    category.title = configuration_.kindTitle;
    category.typeTitle = info->typeTitle;

    Object object;
    object.categoryGuid = info->guid;
    object.categoryTitle = category.title;
    object.typeTitle = info->typeTitle;
    object.elementName = rootGuid;
    object.elementFound = true;
    object.rootObject = true;

    const DescriptorInfo descriptor = descriptorFor(objectRoot);
    if (descriptor.found) {
        object.descriptorFound = true;
        object.guid = descriptor.guid.empty() ? rootGuid : descriptor.guid;
        object.name = descriptor.name;
        object.synonym = descriptor.synonym;
        object.comment = descriptor.comment;
    } else {
        object.guid = rootGuid;
    }

    const TextNode* ownDescriptor = findDescriptorByGuid(objectRoot, object.guid);
    if (ownDescriptor == nullptr) {
        ownDescriptor = findFirstDescriptor(objectRoot);
    }
    if (ownDescriptor != nullptr) {
        object.typeIds = collectTypeIds(objectRoot, ownDescriptor);
        object.typeText = typeTextForDescriptor(objectRoot, ownDescriptor);
    }

    object.sections = buildSections(objectRoot, info->guid);
    object.sectionsLoaded = true;

    configuration_.name = object.name;
    configuration_.synonym = object.synonym;
    configuration_.comment = object.comment;
    if (configuration_.configGuid.empty()) {
        configuration_.configGuid = object.guid;
    }

    category.objects.push_back(std::move(object));
    for (const Object& item : category.objects) {
        registerObject(item);
    }
    configuration_.categories.push_back(std::move(category));
}

Object Reader::buildObject(const std::u16string& guid, const CategoryInfo& info) {
    Object object;
    object.guid = guid;
    object.elementName = guid;
    object.name = guid;
    object.categoryGuid = info.guid;
    object.categoryTitle = info.title;
    object.typeTitle = info.typeTitle;

    if (!source_->exists(guid)) {
        return object;
    }
    object.elementFound = true;

    TextNode root;
    if (!parseElementTree(guid, &root)) {
        return object;
    }
    return objectFromRoot(guid, info, root);
}

Object Reader::objectFromRoot(const std::u16string& guid, const CategoryInfo& info,
                              const TextNode& objectRoot) const {
    Object object;
    object.guid = guid;
    object.elementName = guid;
    object.name = guid;
    object.categoryGuid = info.guid;
    object.categoryTitle = info.title;
    object.typeTitle = info.typeTitle;
    object.elementFound = true;

    const TextNode* descriptor = findDescriptorByGuid(objectRoot, guid);
    if (descriptor == nullptr) {
        descriptor = findFirstDescriptor(objectRoot);
    }
    if (descriptor != nullptr) {
        object.descriptorFound = true;
        const std::u16string name = scalarAt(*descriptor, 2);
        if (!name.empty()) {
            object.name = name;
        }
        object.synonym = synonymOf(*descriptor);
        object.comment = scalarAt(*descriptor, 4);
        object.typeIds = collectTypeIds(objectRoot, descriptor);
        object.typeText = typeTextForDescriptor(objectRoot, descriptor);
    }
    return object;
}

void Reader::registerObject(const Object& object) {
    const std::u16string name = object.displayName();
    if (name.empty()) {
        return;
    }
    for (const std::u16string& typeId : object.typeIds) {
        if (typeId.empty() || typeIndex_.find(typeId) != typeIndex_.end()) {
            continue;
        }
        TypeObject entry;
        entry.typeTitle = object.typeTitle;
        entry.name = name;
        typeIndex_.emplace(typeId, std::move(entry));
    }
}

bool Reader::loadSections(Object& object) {
    if (object.sectionsLoaded) {
        return true;
    }
    object.sectionsLoaded = true;

    const std::u16string& elementName =
        object.elementName.empty() ? object.guid : object.elementName;
    TextNode objectRoot;
    if (!parseElementTree(elementName, &objectRoot)) {
        return false;
    }

    object.sections = buildSections(objectRoot, object.categoryGuid);

    // Attribute types are resolved against every object of the configuration,
    // so recompute the object's own type now that the index is complete.
    const TextNode* descriptor = findDescriptorByGuid(objectRoot, object.guid);
    if (descriptor == nullptr) {
        descriptor = findFirstDescriptor(objectRoot);
    }
    if (descriptor != nullptr) {
        object.typeText = typeTextForDescriptor(objectRoot, descriptor);
    }
    return true;
}

std::vector<Section> Reader::buildSections(const TextNode& objectRoot,
                                           std::u16string_view categoryGuid) {
    std::vector<Section> sections = sectionsByTableGuids(objectRoot, kMaxTableScanDepth);

    const std::vector<SectionLayout>* layout = layoutForCategory(categoryGuid);
    if (layout != nullptr) {
        for (const SectionLayout& spec : *layout) {
            if (spec.tableIndex < 0 || hasSection(sections, spec.kind)) {
                continue;
            }

            const TextNode* table = objectRoot.child(static_cast<std::size_t>(spec.tableIndex));
            if (table == nullptr || !table->isList() || table->children.size() < 2) {
                continue;
            }

            const std::u16string tableGuid = scalarAt(*table, 0);
            SectionKind knownKind = spec.kind;
            if (!tableGuid.empty() && sectionKindForTableGuid(tableGuid, &knownKind) &&
                knownKind != spec.kind) {
                continue;
            }

            Section section;
            if (sectionFromTable(*table, spec.kind, &section)) {
                sections.push_back(std::move(section));
            }
        }

        for (const SectionLayout& spec : *layout) {
            if (hasSection(sections, spec.kind)) {
                continue;
            }
            Section empty;
            empty.kind = spec.kind;
            empty.guid = sectionGuid(spec.kind);
            empty.title = sectionTitle(spec.kind);
            sections.push_back(std::move(empty));
        }
    }

    sortSections(sections);
    return sections;
}

std::vector<Section> Reader::sectionsByTableGuids(const TextNode& objectRoot, int maxDepth) {
    std::vector<Section> sections;
    std::function<void(const TextNode&, int)> scan = [&](const TextNode& node, int depth) {
        if (depth > maxDepth) {
            return;
        }
        if (node.isList() && node.children.size() >= 2) {
            const std::u16string tableGuid = guidOfNode(node.children[0]);
            SectionKind kind = SectionKind::Attributes;
            if (!tableGuid.empty() && sectionKindForTableGuid(tableGuid, &kind) &&
                kind != SectionKind::TabularAttributes && !hasSection(sections, kind)) {
                Section section;
                if (sectionFromTable(node, kind, &section)) {
                    sections.push_back(std::move(section));
                }
            }
        }
        for (const TextNode& child : node.children) {
            scan(child, depth + 1);
        }
    };
    scan(objectRoot, 0);

    sortSections(sections);
    return sections;
}

bool Reader::sectionFromTable(const TextNode& table, SectionKind kind, Section* section) {
    if (section == nullptr) {
        return false;
    }

    *section = Section();
    section->kind = kind;
    section->guid = sectionGuid(kind);
    section->title = sectionTitle(kind);

    if (!table.isList() || table.children.size() < 2) {
        return false;
    }

    std::int64_t count = 0;
    const std::int64_t available = static_cast<std::int64_t>(table.children.size()) - 2;
    if (!integerAt(table, 1, &count)) {
        return false;
    }
    if (count < 0 || count > available) {
        count = available;
    }

    const bool referenceSection = kind == SectionKind::Forms || kind == SectionKind::Templates;

    for (std::int64_t i = 0; i < count; ++i) {
        const TextNode& item = table.children[static_cast<std::size_t>(i) + 2];

        Entry entry;
        if (referenceSection) {
            const std::u16string guid =
                isGuidNode(item) ? item.normalizedGuid() : findFirstGuidDeep(item);
            if (guid.empty()) {
                continue;
            }
            entry = referenceEntry(guid, kind);
        } else {
            entry = entryFromItem(item, kind);
        }

        if (entry.name.empty() && entry.guid.empty()) {
            continue;
        }

        if (kind == SectionKind::TabularSections) {
            attachTabularAttributes(item, &entry);
        }

        section->entries.push_back(std::move(entry));
    }

    return true;
}

const TextNode* findCommandDescriptor(const TextNode& node, int depth) {
    if (depth > kMaxSearchDepth || !node.isList()) {
        return nullptr;
    }
    if (node.children.size() >= 4 && node.children[0].scalar() == u"3" &&
        node.children[1].isList() && node.children[1].children.size() >= 3 &&
        node.children[1].children[0].scalar() == u"1" &&
        node.children[1].children[1].scalar() == u"0") {
        return &node;
    }
    for (const TextNode& child : node.children) {
        if (const TextNode* found = findCommandDescriptor(child, depth + 1)) {
            return found;
        }
    }
    return nullptr;
}

Entry Reader::entryFromItem(const TextNode& item, SectionKind kind) {
    Entry entry;
    entry.typeTitle = sectionEntryTitle(kind);

    // Команды плана обмена лежат не в обёртке `{0,{3,…}}`, а прямо в
    // `{3,{1,0,uuid},"Имя",…}`.  Разбираем их отдельно, иначе дерево
    // показывает UUID вместо имени команды.
    if (kind == SectionKind::Commands) {
        if (const TextNode* command = findCommandDescriptor(item, 0)) {
            if (command->children.size() >= 5 && command->children[1].isList() &&
                command->children[1].children.size() >= 3) {
                entry.guid = command->children[1].children[2].scalar();
                entry.name = command->children[2].scalar();
                const TextNode& synonym = command->children[3];
                if (synonym.isList()) {
                    for (const TextNode& part : synonym.children) {
                        if (part.isString() && part.value != u"ru") {
                            entry.synonym = part.value;
                        }
                    }
                }
                entry.comment = command->children[4].scalar();
                return entry;
            }
        }
    }

    const DescriptorInfo descriptor = descriptorFor(item);
    if (descriptor.found) {
        entry.guid = descriptor.guid;
        entry.name = descriptor.name;
        entry.synonym = descriptor.synonym;
        entry.comment = descriptor.comment;
        entry.typeText = typeTextForItem(item);
        // The fill check and «Многострочный» are read only from tables whose
        // record layout has been verified against an XML dump: tabular
        // sections, forms, templates and commands have a different record
        // shape.
        if (hasFillChecking(kind)) {
            entry.fillChecking = fillCheckingFromEntry(item);
            entry.multiLine = multiLineFromEntry(item);
        }
        return entry;
    }

    const std::u16string guid = isGuidNode(item) ? item.normalizedGuid() : findFirstGuidDeep(item);
    if (!guid.empty()) {
        const ReferenceName name = referenceName(guid);
        entry.guid = guid;
        entry.name = name.name;
        entry.synonym = name.synonym;
        entry.comment = name.comment;
    }
    return entry;
}

Entry Reader::referenceEntry(const std::u16string& guid, SectionKind kind) {
    Entry entry;
    entry.guid = guid;
    entry.typeTitle = sectionEntryTitle(kind);
    const ReferenceName name = referenceName(guid);
    entry.name = name.name;
    entry.synonym = name.synonym;
    entry.comment = name.comment;
    return entry;
}

void Reader::attachTabularAttributes(const TextNode& item, Entry* entry) {
    if (entry == nullptr) {
        return;
    }

    const TextNode* table = nullptr;
    std::function<void(const TextNode&, int)> scan = [&](const TextNode& node, int depth) {
        if (table != nullptr || depth > kMaxTableScanDepth) {
            return;
        }
        if (node.isList() && node.children.size() >= 2) {
            const std::u16string tableGuid = guidOfNode(node.children[0]);
            SectionKind kind = SectionKind::Attributes;
            if (!tableGuid.empty() && sectionKindForTableGuid(tableGuid, &kind) &&
                kind == SectionKind::TabularAttributes) {
                table = &node;
            }
        }
        for (const TextNode& child : node.children) {
            scan(child, depth + 1);
        }
    };
    scan(item, 0);

    if (table == nullptr) {
        return;
    }

    Section section;
    if (sectionFromTable(*table, SectionKind::TabularAttributes, &section)) {
        entry->children = std::move(section.entries);
    }
}

std::u16string Reader::typeTextForItem(const TextNode& item) const {
    return typeTextForDescriptor(item, findFirstDescriptor(item));
}

std::u16string Reader::typeTextForDescriptor(const TextNode& root,
                                             const TextNode* descriptor) const {
    if (descriptor == nullptr) {
        return std::u16string();
    }

    const TextNode* holder = nullptr;
    std::size_t descriptorIndex = 0;
    if (!findParentNode(root, descriptor, &holder, &descriptorIndex)) {
        return std::u16string();
    }

    for (std::size_t i = descriptorIndex + 1; i < holder->children.size(); ++i) {
        const TextNode& candidate = holder->children[i];
        if (!candidate.isList() || candidate.children.size() < 2) {
            continue;
        }
        if (!candidate.children[0].isScalar() || candidate.children[0].scalar() != u"Pattern") {
            continue;
        }

        std::vector<std::u16string> parts;
        for (std::size_t k = 1; k < candidate.children.size(); ++k) {
            const std::u16string text = typeTextFromNode(candidate.children[k]);
            if (!text.empty() && std::find(parts.begin(), parts.end(), text) == parts.end()) {
                parts.push_back(text);
            }
        }
        std::u16string joined;
        for (const std::u16string& part : parts) {
            if (!joined.empty()) {
                joined += u", ";
            }
            joined += part;
        }
        return joined;
    }
    return std::u16string();
}

std::u16string Reader::typeTextFromNode(const TextNode& typeNode) const {
    if (!typeNode.isList() || typeNode.children.empty()) {
        return std::u16string();
    }

    const std::u16string code =
        typeNode.children[0].isScalar() ? typeNode.children[0].value : std::u16string();

    if (code == u"S") {
        std::int64_t length = 0;
        if (integerAt(typeNode, 1, &length) && length > 0) {
            return u"Строка(" + u16Number(length) + u")";
        }
        return u"Строка";
    }
    if (code == u"N") {
        std::int64_t precision = 0;
        std::int64_t scale = 0;
        integerAt(typeNode, 1, &precision);
        integerAt(typeNode, 2, &scale);
        if (precision > 0 && scale > 0) {
            return u"Число(" + u16Number(precision) + u"," + u16Number(scale) + u")";
        }
        if (precision > 0) {
            return u"Число(" + u16Number(precision) + u")";
        }
        return u"Число";
    }
    if (code == u"B") {
        return u"Булево";
    }
    if (code == u"D") {
        return u"Дата";
    }
    if (code == u"#") {
        const std::u16string typeGuid =
            typeNode.children.size() > 1 ? guidOfNode(typeNode.children[1]) : std::u16string();
        const std::u16string name = referenceTypeName(typeGuid);
        return name.empty() ? u"Ссылка" : name;
    }
    return std::u16string();
}

std::u16string Reader::referenceTypeName(std::u16string_view typeGuid) const {
    const auto it = typeIndex_.find(std::u16string(typeGuid));
    if (it == typeIndex_.end()) {
        return std::u16string();
    }

    struct Prefix {
        const char16_t* typeTitle;
        const char16_t* prefix;
    };
    static const Prefix prefixes[] = {
        {u"Справочник", u"СправочникСсылка"},
        {u"Документ", u"ДокументСсылка"},
        {u"Перечисление", u"ПеречислениеСсылка"},
        {u"План обмена", u"ПланОбменаСсылка"},
        {u"План счетов", u"ПланСчетовСсылка"},
        {u"План видов характеристик", u"ПланВидовХарактеристикСсылка"},
        {u"План видов расчета", u"ПланВидовРасчетаСсылка"},
        {u"Бизнес-процесс", u"БизнесПроцессСсылка"},
        {u"Задача", u"ЗадачаСсылка"},
        {u"Внешний источник данных", u"ВнешнийИсточникДанныхСсылка"},
        {u"Определяемый тип", u"ОпределяемыйТип"},
    };

    for (const Prefix& entry : prefixes) {
        if (it->second.typeTitle == entry.typeTitle) {
            return std::u16string(entry.prefix) + u"." + it->second.name;
        }
    }
    return it->second.typeTitle + u"." + it->second.name;
}

std::u16string Reader::typeNameForGuid(std::u16string_view typeGuid) const {
    return referenceTypeName(typeGuid);
}

std::vector<std::u16string> Reader::collectTypeIds(const TextNode& objectRoot,
                                                   const TextNode* descriptor) const {
    std::vector<std::u16string> ids;
    if (descriptor == nullptr) {
        return ids;
    }

    const TextNode* current = descriptor;
    const TextNode* parent = nullptr;
    std::size_t index = 0;
    while (findParentNode(objectRoot, current, &parent, &index)) {
        for (std::size_t i = 0; i < index; ++i) {
            const TextNode& child = parent->children[i];
            if (!isGuidNode(child)) {
                continue;
            }
            const std::u16string guid = child.normalizedGuid();
            if (!guid.empty() && std::find(ids.begin(), ids.end(), guid) == ids.end()) {
                ids.push_back(guid);
            }
        }
        current = parent;
        parent = nullptr;
    }
    return ids;
}

Reader::ReferenceName Reader::referenceName(std::u16string_view guid) {
    const std::u16string key(guid);
    const auto cached = referenceNames_.find(key);
    if (cached != referenceNames_.end()) {
        return cached->second;
    }

    ReferenceName result;
    result.name = key;

    TextNode root;
    if (parseElementTree(key, &root)) {
        const TextNode* descriptor = findDescriptorByGuid(root, key);
        if (descriptor == nullptr) {
            descriptor = findFirstDescriptor(root);
        }
        if (descriptor != nullptr) {
            const std::u16string name = scalarAt(*descriptor, 2);
            if (!name.empty()) {
                result.name = name;
            }
            result.synonym = synonymOf(*descriptor);
            result.comment = scalarAt(*descriptor, 4);
        }
    }

    const auto inserted = referenceNames_.emplace(key, result);
    return inserted.first->second;
}

bool Reader::readReferenceName(std::u16string_view guid, std::u16string* name,
                               std::u16string* synonym, std::u16string* comment) {
    if (name != nullptr) {
        name->clear();
    }
    if (synonym != nullptr) {
        synonym->clear();
    }
    if (comment != nullptr) {
        comment->clear();
    }
    if (guid.empty()) {
        return false;
    }

    const ReferenceName result = referenceName(guid);
    if (name != nullptr) {
        *name = result.name;
    }
    if (synonym != nullptr) {
        *synonym = result.synonym;
    }
    if (comment != nullptr) {
        *comment = result.comment;
    }
    return true;
}

void Reader::addWarning(std::u16string message) {
    if (std::find(configuration_.warnings.begin(), configuration_.warnings.end(), message) ==
        configuration_.warnings.end()) {
        configuration_.warnings.push_back(std::move(message));
    }
}

} // namespace v8::metadata::cf
