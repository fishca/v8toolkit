#include "v8/metadata/external_object.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "v8/base/guid.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/metadata/cf_text.h"
#include "v8/storage/container.h"
#include "v8/storage/container_writer.h"
#include "v8/storage/inflate.h"

#include "form_empty_template.h"
#include "form_field_template.h"
#include "form_table_template.h"
#include "external_form_layout.h"

#if defined(_WIN32)
#include <windows.h>
#endif

namespace v8::metadata::cf {
namespace {

constexpr char16_t kZeroGuid[] = u"00000000-0000-0000-0000-000000000000";

// Descriptor/collection identifiers of external objects.  They are distinct
// from the configuration objects of the same kind and live in the wrapper
// element named by `root` (ADR-0029, ADR-0235).
constexpr char16_t kProcessingClass[] = u"c3831ec8-d8d5-4f93-8a22-f9bfae07327f";
constexpr char16_t kReportClass[] = u"e41aff26-25cf-4bb6-b6c1-3f478a75f374";
constexpr char16_t kProcessingTemplates[] = u"3daea016-69b7-4ed4-9453-127911372fe6";
constexpr char16_t kProcessingTabular[] = u"2bcef0d1-0981-11d6-b9b8-0050bae0a95d";
constexpr char16_t kProcessingForms[] = u"d5b0e5ed-256d-401c-9c36-f630cafd8a62";
constexpr char16_t kProcessingAttributes[] = u"ec6bb5e5-b7a8-4d75-bec9-658107a699cf";
constexpr char16_t kProcessingTabularAttributes[] = u"5d24a9d1-098e-11d6-b9b8-0050bae0a95d";
constexpr char16_t kReportAttributes[] = u"7e7123e0-29e2-11d6-a3c7-0050bae0a776";
constexpr char16_t kReportForms[] = u"a3b368c0-29e2-11d6-a3c7-0050bae0a776";
constexpr char16_t kReportTabular[] = u"b077d780-29e2-11d6-a3c7-0050bae0a776";
constexpr char16_t kReportTabularAttributes[] = u"c339c860-29e2-11d6-a3c7-0050bae0a776";

constexpr char16_t kVersionsFile[] = u"versions";
constexpr char16_t kRootFile[] = u"root";
constexpr char16_t kModuleInfoElement[] = u"info";
constexpr char16_t kModuleTextElement[] = u"text";
constexpr char16_t kModuleInfoDefault[] = u"{3,1,0,\"\",0}";

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

std::u16string numberText(std::uint64_t value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

TextNode tokenNode(std::u16string_view value) {
    TextNode node;
    node.kind = TextNode::Kind::Value;
    node.value = std::u16string(value);
    return node;
}

TextNode tokenNode(std::uint64_t value) {
    return tokenNode(numberText(value));
}

TextNode stringNode(std::u16string_view value) {
    TextNode node;
    node.kind = TextNode::Kind::String;
    node.value = std::u16string(value);
    return node;
}

TextNode listNode(std::initializer_list<TextNode> items) {
    TextNode node;
    node.kind = TextNode::Kind::List;
    node.children.assign(items);
    return node;
}

TextNode listNode(const std::vector<TextNode>& items) {
    TextNode node;
    node.kind = TextNode::Kind::List;
    node.children = items;
    return node;
}

std::u16string lower(std::u16string_view text) {
    return v8::base::foldCase(text);
}

bool sameText(std::u16string_view left, std::u16string_view right) {
    return v8::base::equalsIgnoreCase(left, right);
}

TextNode synonymNode(std::u16string_view synonym, bool forceNonEmpty = false) {
    if (synonym.empty() && !forceNonEmpty) {
        return listNode({tokenNode(u"0")});
    }
    return listNode({tokenNode(u"1"), stringNode(u"ru"), stringNode(synonym)});
}

std::u16string synonymText(const TextNode& node) {
    if (!node.isList()) {
        return u"";
    }
    for (std::size_t i = 1; i + 1 < node.children.size(); i += 2) {
        if (node.children[i].isString() && sameText(node.children[i].value, u"ru")) {
            return node.children[i + 1].scalar();
        }
    }
    return u"";
}

void setSynonym(TextNode& node, std::u16string_view synonym) {
    if (!node.isList() || node.children.size() < 3 || !node.children[0].isInteger()) {
        node = synonymNode(synonym);
        return;
    }
    std::int64_t count = node.children[0].toInteger();
    if (count < 0 || static_cast<std::size_t>(count) * 2 + 1 != node.children.size()) {
        node = synonymNode(synonym);
        return;
    }
    for (std::size_t i = 1; i + 1 < node.children.size(); i += 2) {
        if (node.children[i].isString() && sameText(node.children[i].value, u"ru")) {
            node.children[i + 1] = stringNode(synonym);
            return;
        }
    }
    if (synonym.empty()) {
        node = synonymNode(synonym);
        return;
    }
    node.children.push_back(stringNode(u"ru"));
    node.children.push_back(stringNode(synonym));
    node.children[0] = tokenNode(static_cast<std::uint64_t>(count + 1));
}

TextNode descriptorNode(std::u16string_view objectUuid, std::u16string_view name,
                        std::u16string_view synonym, std::u16string_view comment) {
    return listNode({
        tokenNode(u"3"),
        listNode({tokenNode(u"1"), tokenNode(u"0"), tokenNode(objectUuid)}),
        stringNode(name),
        synonymNode(synonym),
        stringNode(comment),
        tokenNode(u"0"),
        tokenNode(u"0"),
        tokenNode(kZeroGuid),
        tokenNode(u"0"),
    });
}

TextNode patternNode(ExternalValueKind kind, std::uint32_t length, std::uint32_t digits,
                     std::uint32_t fraction) {
    switch (kind) {
    case ExternalValueKind::Number:
        return listNode(
            {stringNode(u"N"), tokenNode(digits), tokenNode(fraction), tokenNode(u"0")});
    case ExternalValueKind::Date:
        return listNode({stringNode(u"D")});
    case ExternalValueKind::Boolean:
        return listNode({stringNode(u"B")});
    case ExternalValueKind::String:
    default:
        if (length == 0) {
            return listNode({stringNode(u"S")});
        }
        return listNode({stringNode(u"S"), tokenNode(length), tokenNode(u"1")});
    }
}

TextNode referenceTypeNode(std::u16string_view guid) {
    return listNode({stringNode(u"#"), tokenNode(guid)});
}

/// Normalizes explicit reference type GUIDs: each value must be a GUID (with
/// or without braces, any case), the result is lower-case 8-4-4-4-12 and the
/// original order is kept.  The editor has no configuration context, so the
/// GUIDs stay opaque; the platform resolves them when it loads the file.
bool normalizeReferenceTypes(const std::vector<std::u16string>& input,
                             std::vector<std::u16string>* normalized, std::u16string* error) {
    normalized->clear();
    for (const std::u16string& raw : input) {
        const std::u16string trimmed = v8::base::trim(raw);
        const std::optional<v8::base::Guid> guid = v8::base::Guid::parse(trimmed);
        if (!guid.has_value()) {
            setError(error, u"Недопустимый GUID типа ссылки: «" + trimmed + u"»");
            return false;
        }
        const std::u16string text = guid->toString();
        if (std::find(normalized->begin(), normalized->end(), text) != normalized->end()) {
            setError(error, u"Тип ссылки указан дважды: " + text);
            return false;
        }
        normalized->push_back(text);
    }
    return true;
}

/// Тип реквизита объекта/колонки ТЧ: `{"Pattern",{"S",20,1},…}`.  Одиночная
/// ссылка — один узел `{"#",guid}`, составная — по узлу на каждый тип
/// (ADR-0047).  Нессылочный вид с непустым `referenceTypes` даёт составной
/// тип «основной вид + ссылки»: так сохраняются смешанные шаблоны, которые
/// встречаются в формах (`{"Pattern",{"#",…},{"S"},{"#",…}}`).
TextNode objectAttributePattern(ExternalValueKind kind, std::uint32_t length,
                                std::uint32_t digits, std::uint32_t fraction,
                                const std::vector<std::u16string>& referenceTypes) {
    TextNode node;
    node.kind = TextNode::Kind::List;
    node.children.push_back(stringNode(u"Pattern"));
    if (kind != ExternalValueKind::Reference) {
        node.children.push_back(patternNode(kind, length, digits, fraction));
    }
    for (const std::u16string& guid : referenceTypes) {
        node.children.push_back(referenceTypeNode(guid));
    }
    return node;
}

/// The editable subset of an attribute type pattern.
struct AttributePattern {
    ExternalValueKind kind = ExternalValueKind::String;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
    std::vector<std::u16string> referenceTypes;
};

bool readAttributePatternBranch(const TextNode& branch, AttributePattern* out) {
    if (!branch.isList() || branch.children.empty() || !branch.children[0].isString()) {
        return false;
    }
    AttributePattern parsed;
    const std::u16string& tag = branch.children[0].value;
    if (tag == u"S") {
        parsed.kind = ExternalValueKind::String;
        parsed.length = branch.children.size() >= 2
                            ? static_cast<std::uint32_t>(branch.children[1].toInteger())
                            : 0;
    } else if (tag == u"N") {
        parsed.kind = ExternalValueKind::Number;
        parsed.digits = branch.children.size() >= 2
                            ? static_cast<std::uint32_t>(branch.children[1].toInteger())
                            : 0;
        parsed.fraction = branch.children.size() >= 3
                              ? static_cast<std::uint32_t>(branch.children[2].toInteger())
                              : 0;
    } else if (tag == u"D") {
        parsed.kind = ExternalValueKind::Date;
    } else if (tag == u"B") {
        parsed.kind = ExternalValueKind::Boolean;
    } else if (tag == u"#") {
        parsed.kind = ExternalValueKind::Reference;
    } else {
        return false;
    }
    *out = std::move(parsed);
    return true;
}

/// Reads `{"Pattern",<type>,…}`: the first type node selects the kind, every
/// sibling `{"#",guid}` (in pattern order) contributes a reference type.
/// Mixed patterns are read without loss of their reference GUIDs; siblings of
/// other kinds are not represented in the DTO.
bool readAttributePattern(const TextNode& pattern, AttributePattern* out) {
    if (!pattern.isList() || pattern.children.size() < 2 ||
        !pattern.children[0].isString() || pattern.children[0].value != u"Pattern") {
        return false;
    }
    AttributePattern parsed;
    if (!readAttributePatternBranch(pattern.children[1], &parsed)) {
        return false;
    }
    for (std::size_t index = 1; index < pattern.children.size(); ++index) {
        const TextNode& type = pattern.children[index];
        if (type.isList() && type.children.size() >= 2 && type.children[0].isString() &&
            type.children[0].value == u"#" && type.children[1].isGuid()) {
            parsed.referenceTypes.push_back(type.children[1].normalizedGuid());
        }
    }
    *out = std::move(parsed);
    return true;
}

/// The last scalar slot of a property record (`{"S",""}` or `{"U"}`) is the
/// attribute's fill value, not a type marker: both values occur in measured
/// files for references and for non-string primitives (ADR-0047, ADR-0115;
/// PUBID_2039548 has `{"S",""}` on object attributes and tabular string
/// columns but `{"U"}` on tabular number/boolean/date columns, while the
/// StartLink tabular columns mix both, e.g. ФизлицоСсылка `{"U"}` and
/// СотрудникСсылка `{"S",""}`).  It is preserved unchanged on every edit.
/// New attributes get the measured default: object attributes use the empty
/// string (a composite reference uses undefined, ADR-0047), tabular columns
/// use the empty string only for strings and undefined for number, date,
/// boolean and references (ADR-0047 measured `{"S",""}` for a composite
/// tabular reference in a database configuration; both values are accepted).
bool attributeFillValueUndefined(ExternalValueKind kind,
                                 const std::vector<std::u16string>& referenceTypes,
                                 bool tabular) {
    if (tabular) {
        return kind != ExternalValueKind::String;
    }
    return kind == ExternalValueKind::Reference && referenceTypes.size() > 1;
}

TextNode attributeItemNode(const TextNode& descriptor, const TextNode& pattern,
                           bool undefinedFill) {
    // The property record `{27,{2,<descriptor>,{"Pattern",<type>}},…}` is the
    // universal 1.5 layout.  The final fill-value slot is chosen by
    // attributeFillValueUndefined().
    TextNode fields = listNode({
        tokenNode(u"2"),
        descriptor,
        pattern,
    });
    TextNode record = listNode({
        tokenNode(u"27"),
        fields,
        tokenNode(u"0"),
        listNode({tokenNode(u"0")}),
        listNode({tokenNode(u"0")}),
        tokenNode(u"0"),
        stringNode(u""),
        tokenNode(u"0"),
        listNode({stringNode(u"U")}),
        listNode({stringNode(u"U")}),
        tokenNode(u"0"),
        tokenNode(kZeroGuid),
        tokenNode(u"2"),
        tokenNode(u"0"),
        listNode({tokenNode(u"5006"), tokenNode(u"0")}),
        listNode({tokenNode(u"3"), tokenNode(u"0"), tokenNode(u"0")}),
        listNode({tokenNode(u"0"), tokenNode(u"0")}),
        tokenNode(u"0"),
        listNode({tokenNode(u"0")}),
        undefinedFill ? listNode({stringNode(u"U")})
                      : listNode({stringNode(u"S"), stringNode(u"")}),
        tokenNode(u"0"),
        tokenNode(u"0"),
        tokenNode(u"0"),
    });
    return listNode({
        listNode({tokenNode(u"0"), record}),
        tokenNode(u"0"),
    });
}

TextNode tabularSectionNode(std::u16string_view uuid, std::u16string_view name,
                            std::u16string_view synonym, std::u16string_view comment,
                            std::u16string_view tabularAttributesGuid) {
    TextNode traits = listNode({
        tokenNode(u"11"),
        tokenNode(v8::base::Guid::generate().toString()),
        tokenNode(v8::base::Guid::generate().toString()),
        tokenNode(v8::base::Guid::generate().toString()),
        tokenNode(v8::base::Guid::generate().toString()),
        listNode({tokenNode(u"0"), descriptorNode(uuid, name, synonym, comment)}),
        tokenNode(u"0"),
        listNode({tokenNode(u"0")}),
        listNode({tokenNode(u"0")}),
    });
    TextNode columns = listNode({tokenNode(tabularAttributesGuid), tokenNode(u"0")});
    return listNode({
        listNode({tokenNode(u"0"), traits}),
        tokenNode(u"1"),
        columns,
    });
}

TextNode* findDescriptor(TextNode& node, std::u16string_view guid) {
    if (!node.isList()) {
        return nullptr;
    }
    if (node.children.size() >= 5 && node.children[0].isInteger() && node.children[1].isList() &&
        node.children[1].children.size() == 3 && node.children[1].children[2].isGuid() &&
        sameText(node.children[1].children[2].normalizedGuid(), guid)) {
        return &node;
    }
    for (TextNode& child : node.children) {
        if (TextNode* found = findDescriptor(child, guid)) {
            return found;
        }
    }
    return nullptr;
}

TextNode* findCollection(TextNode& node, std::u16string_view guid) {
    if (!node.isList()) {
        return nullptr;
    }
    if (!node.children.empty() && node.children[0].isGuid() &&
        sameText(node.children[0].normalizedGuid(), guid) && node.children.size() >= 2 &&
        node.children[1].isInteger()) {
        return &node;
    }
    for (TextNode& child : node.children) {
        if (TextNode* found = findCollection(child, guid)) {
            return found;
        }
    }
    return nullptr;
}

TextNode* attributeDescriptor(TextNode& item) {
    if (!item.isList() || item.children.size() < 2 || !item.children[0].isList() ||
        item.children[0].children.size() < 2 || !item.children[0].children[1].isList()) {
        return nullptr;
    }
    TextNode& record = item.children[0].children[1];
    if (record.children.size() < 23 || !record.children[1].isList()) {
        return nullptr;
    }
    TextNode& fields = record.children[1];
    if (fields.children.size() < 3 || !fields.children[1].isList() ||
        fields.children[1].children.size() < 5 || !fields.children[2].isList() ||
        fields.children[2].children.size() < 2) {
        return nullptr;
    }
    return &fields.children[1];
}

std::u16string attributeUuid(TextNode& item) {
    TextNode* descriptor = attributeDescriptor(item);
    if (descriptor == nullptr || descriptor->children.size() < 3 ||
        !descriptor->children[1].isList() || descriptor->children[1].children.size() < 3) {
        return {};
    }
    return descriptor->children[1].children[2].scalar();
}

/// The whole `{"Pattern",<type>,…}` node, including all composite siblings.
TextNode* attributePatternWrapper(TextNode& item) {
    if (!item.isList() || item.children.size() < 2 || !item.children[0].isList() ||
        item.children[0].children.size() < 2 || !item.children[0].children[1].isList()) {
        return nullptr;
    }
    TextNode& record = item.children[0].children[1];
    if (record.children.size() < 3 || !record.children[1].isList() ||
        record.children[1].children.size() < 3 || !record.children[1].children[2].isList()) {
        return nullptr;
    }
    return &record.children[1].children[2];
}

std::optional<ExternalAttributeInfo> attributeInfo(TextNode& item) {
    TextNode* descriptor = attributeDescriptor(item);
    TextNode* pattern = attributePatternWrapper(item);
    if (descriptor == nullptr || pattern == nullptr) {
        return std::nullopt;
    }
    AttributePattern parsed;
    if (!readAttributePattern(*pattern, &parsed)) {
        return std::nullopt;
    }
    ExternalAttributeInfo info;
    info.uuid = descriptor->children[1].children[2].scalar();
    info.name = descriptor->children[2].scalar();
    info.synonym = synonymText(descriptor->children[3]);
    info.comment = descriptor->children[4].scalar();
    info.kind = parsed.kind;
    info.length = parsed.length;
    info.digits = parsed.digits;
    info.fraction = parsed.fraction;
    info.referenceTypes = std::move(parsed.referenceTypes);
    info.typeText = externalValueTypeText(info.kind, info.length, info.digits, info.fraction);
    return info;
}

std::u16string attributeName(const TextNode& item) {
    if (!item.isList() || item.children.empty() || !item.children[0].isList() ||
        item.children[0].children.size() < 2 || !item.children[0].children[1].isList()) {
        return {};
    }
    const TextNode& record = item.children[0].children[1];
    if (record.children.size() < 2 || !record.children[1].isList() ||
        record.children[1].children.size() < 2 || !record.children[1].children[1].isList()) {
        return {};
    }
    const TextNode& descriptor = record.children[1].children[1];
    if (descriptor.children.size() < 5) {
        return {};
    }
    return descriptor.children[2].scalar();
}

TextNode* tabularDescriptor(TextNode& item) {
    if (!item.isList() || item.children.size() < 3 || !item.children[0].isList() ||
        item.children[0].children.size() < 2 || !item.children[0].children[1].isList()) {
        return nullptr;
    }
    TextNode& record = item.children[0].children[1];
    if (record.children.size() < 6 || !record.children[5].isList() ||
        record.children[5].children.size() < 2 || !record.children[5].children[1].isList() ||
        record.children[5].children[1].children.size() < 5) {
        return nullptr;
    }
    return &record.children[5].children[1];
}

TextNode* tabularAttributes(TextNode& item) {
    if (!item.isList() || item.children.size() < 3 || !item.children[2].isList()) {
        return nullptr;
    }
    return &item.children[2];
}

std::u16string tabularName(const TextNode& item) {
    TextNode* descriptor = tabularDescriptor(const_cast<TextNode&>(item));
    return descriptor == nullptr ? std::u16string() : descriptor->children[2].scalar();
}

struct Element {
    std::u16string name;
    std::vector<std::uint8_t> payload;
};

struct Document {
    ExternalKind kind = ExternalKind::DataProcessor;
    std::filesystem::path path;
    std::vector<Element> elements;
    std::u16string rootUuid;
    std::u16string objectUuid;
    TextNode wrapper;
    bool format15 = true;
};

bool equalsName(std::u16string_view left, std::u16string_view right) {
    return v8::base::equalsIgnoreCase(left, right);
}

Element* findElement(std::vector<Element>& elements, std::u16string_view name) {
    for (Element& element : elements) {
        if (equalsName(element.name, name)) {
            return &element;
        }
    }
    return nullptr;
}

std::vector<std::uint8_t> textBytes(std::u16string_view text) {
    std::vector<std::uint8_t> out{0xEF, 0xBB, 0xBF};
    const std::string utf8 = v8::base::toUtf8(text);
    out.insert(out.end(), utf8.begin(), utf8.end());
    return out;
}

std::optional<std::u16string> decodeElement(const std::vector<std::uint8_t>& payload,
                                            std::u16string* error) {
    std::u16string decodingError;
    std::optional<std::u16string> text = decodeText(payload, &decodingError);
    if (!text.has_value()) {
        setError(error, u"Не удалось определить кодировку текста 1C" +
                            (decodingError.empty() ? std::u16string() : u": " + decodingError));
    }
    return text;
}

bool parseDocumentText(std::u16string_view text, TextNode* node, std::u16string* error) {
    TextError textError;
    if (!parseText(text, *node, &textError)) {
        setError(error, u"Не удалось разобрать текст 1C: " + textError.toString());
        return false;
    }
    return true;
}

bool loadDocument(const std::filesystem::path& path, Document* document, std::u16string* error) {
    const std::unique_ptr<Reader> reader = Reader::open(path, error);
    if (reader == nullptr) {
        return false;
    }
    const Configuration& configuration = reader->configuration();
    switch (configuration.kind) {
    case ConfigurationKind::ExternalProcessing:
        document->kind = ExternalKind::DataProcessor;
        break;
    case ConfigurationKind::ExternalReport:
        document->kind = ExternalKind::Report;
        break;
    default:
        setError(error, u"Файл не является внешней обработкой или внешним отчётом");
        return false;
    }
    if (configuration.categories.empty() || configuration.categories[0].objects.empty()) {
        setError(error, u"Во внешнем объекте нет корневого описателя");
        return false;
    }
    const Object& object = configuration.categories[0].objects[0];
    document->objectUuid = object.guid;
    document->rootUuid = object.elementName.empty() ? object.guid : object.elementName;
    document->path = path;

    const std::unique_ptr<storage::Container> container = storage::Container::open(path, error);
    if (container == nullptr) {
        return false;
    }
    document->format15 = container->info().format == storage::ContainerFormat::Format15;
    document->elements.clear();
    document->elements.reserve(container->elements().size());
    for (const storage::ContainerElement& element : container->elements()) {
        Element copy;
        copy.name = element.name;
        if (!container->readPayload(element, copy.payload, nullptr, error)) {
            return false;
        }
        document->elements.push_back(std::move(copy));
    }

    const Element* rootElement = findElement(document->elements, kRootFile);
    if (rootElement == nullptr) {
        setError(error, u"В контейнере нет элемента «root»");
        return false;
    }
    const std::optional<std::u16string> rootText = decodeElement(rootElement->payload, error);
    if (!rootText.has_value()) {
        return false;
    }
    TextNode rootNode;
    if (!parseDocumentText(*rootText, &rootNode, error) || rootNode.children.size() < 2) {
        if (error != nullptr && error->empty()) {
            setError(error, u"Файл root не содержит идентификатор корневого объекта");
        }
        return false;
    }
    document->rootUuid = rootNode.children[1].scalar();
    const Element* wrapperElement = findElement(document->elements, document->rootUuid);
    if (wrapperElement == nullptr) {
        setError(error, u"В контейнере нет корневого элемента " + document->rootUuid);
        return false;
    }
    const std::optional<std::u16string> wrapperText = decodeElement(wrapperElement->payload, error);
    if (!wrapperText.has_value()) {
        return false;
    }
    if (!parseDocumentText(*wrapperText, &document->wrapper, error)) {
        return false;
    }
    if (findDescriptor(document->wrapper, document->objectUuid) == nullptr) {
        setError(error, u"В описателе внешнего объекта не найден GUID " + document->objectUuid);
        return false;
    }
    return true;
}

std::u16string buildVersionsText(const std::vector<Element>& elements, std::u16string* error) {
    std::size_t versionsCount = 0;
    for (const Element& element : elements) {
        if (equalsName(element.name, kVersionsFile)) {
            ++versionsCount;
        }
    }
    if (versionsCount == 0) {
        setError(error, u"В контейнере нет файла versions");
        return {};
    }
    std::u16string result = u"{1," + numberText(elements.size() + 1) + u",\"\",";
    for (const Element& element : elements) {
        if (!equalsName(element.name, kVersionsFile) && element.name.empty()) {
            continue;
        }
        std::u16string escaped = element.name;
        std::size_t quote = 0;
        while ((quote = escaped.find(u"\"", quote)) != std::u16string::npos) {
            escaped.replace(quote, 1, u"\"\"");
            quote += 2;
        }
        result += v8::base::Guid::generate().toString();
        result += u",\"" + escaped + u"\",";
    }
    result += v8::base::Guid::generate().toString();
    result += u"}";
    return result;
}

bool saveDocument(Document& document, std::u16string* error) {
    const std::u16string wrapperText = serializeText1C(document.wrapper);
    Element* wrapperElement = findElement(document.elements, document.rootUuid);
    if (wrapperElement == nullptr) {
        setError(error, u"Не найден корневой элемент " + document.rootUuid);
        return false;
    }
    wrapperElement->payload = textBytes(wrapperText);

    Element* versions = findElement(document.elements, kVersionsFile);
    if (versions == nullptr) {
        Element created;
        created.name = kVersionsFile;
        document.elements.push_back(std::move(created));
        versions = &document.elements.back();
    }
    const std::u16string versionsText = buildVersionsText(document.elements, error);
    if (versionsText.empty()) {
        return false;
    }
    versions->payload = textBytes(versionsText);

    std::vector<storage::ContainerWriteElement> elements;
    elements.reserve(document.elements.size());
    for (const Element& element : document.elements) {
        storage::ContainerWriteElement item;
        item.name = element.name;
        item.payload = element.payload;
        item.compress = true;
        elements.push_back(std::move(item));
    }
    std::u16string containerError;
    const storage::ContainerFormat format =
        document.format15 ? storage::ContainerFormat::Format15
                          : storage::ContainerFormat::Format16;
    const std::vector<std::uint8_t> bytes =
        storage::buildContainer(format, elements, &containerError);
    if (bytes.empty()) {
        setError(error, u"Не удалось собрать контейнер: " + containerError);
        return false;
    }

    std::filesystem::path temporary = document.path;
    temporary += ".v8toolkit-tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) {
            setError(error, u"Не удалось открыть временный файл: " + temporary.u16string());
            return false;
        }
        stream.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        if (!stream) {
            setError(error, u"Не удалось записать временный файл: " + temporary.u16string());
            return false;
        }
    }
#if defined(_WIN32)
    if (::MoveFileExW(temporary.c_str(), document.path.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        setError(error, u"Не удалось заменить файл: " + document.path.u16string());
        return false;
    }
#else
    std::error_code code;
    std::filesystem::rename(temporary, document.path, code);
    if (code) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        setError(error, u"Не удалось заменить файл: " + document.path.u16string());
        return false;
    }
#endif
    return true;
}

ExternalTabularSectionInfo tabularSectionInfo(TextNode& item) {
    ExternalTabularSectionInfo info;
    TextNode* descriptor = tabularDescriptor(item);
    if (descriptor != nullptr) {
        info.uuid = descriptor->children[1].children[2].scalar();
        info.name = descriptor->children[2].scalar();
        info.synonym = synonymText(descriptor->children[3]);
        info.comment = descriptor->children[4].scalar();
    }
    TextNode* columns = tabularAttributes(item);
    if (columns != nullptr) {
        for (std::size_t i = 2; i < columns->children.size(); ++i) {
            if (std::optional<ExternalAttributeInfo> column = attributeInfo(columns->children[i])) {
                info.attributes.push_back(std::move(*column));
            }
        }
    }
    return info;
}

TextNode* typeInfoNode(TextNode& wrapper);

void fillObjectInfo(Document& document, TextNode& wrapper, ExternalObjectInfo* result) {
    if (result == nullptr) {
        return;
    }
    *result = ExternalObjectInfo{};
    result->kind = document.kind;
    result->rootUuid = document.rootUuid;
    result->objectUuid = document.objectUuid;
    TextNode* typeInfo = typeInfoNode(wrapper);
    if (typeInfo != nullptr && typeInfo->children.size() > 4) {
        const std::u16string defaultUuid = typeInfo->children[4].scalar();
        if (!defaultUuid.empty() && !sameText(defaultUuid, kZeroGuid)) {
            result->defaultFormUuid = defaultUuid;
        }
    }
    TextNode* descriptor = findDescriptor(wrapper, document.objectUuid);
    if (descriptor != nullptr) {
        result->name = descriptor->children[2].scalar();
        result->synonym = synonymText(descriptor->children[3]);
        result->comment = descriptor->children[4].scalar();
    }
    const std::u16string attributeGuid =
        document.kind == ExternalKind::Report ? kReportAttributes : kProcessingAttributes;
    const std::u16string tabularGuid =
        document.kind == ExternalKind::Report ? kReportTabular : kProcessingTabular;
    if (TextNode* collection = findCollection(wrapper, attributeGuid)) {
        for (std::size_t i = 2; i < collection->children.size(); ++i) {
            if (std::optional<ExternalAttributeInfo> attribute =
                    attributeInfo(collection->children[i])) {
                result->attributes.push_back(std::move(*attribute));
            }
        }
    }
    if (TextNode* collection = findCollection(wrapper, tabularGuid)) {
        for (std::size_t i = 2; i < collection->children.size(); ++i) {
            result->tabularSections.push_back(tabularSectionInfo(collection->children[i]));
        }
    }
}

std::u16string attributeCollectionGuid(ExternalKind kind) {
    return kind == ExternalKind::Report ? std::u16string(kReportAttributes)
                                        : std::u16string(kProcessingAttributes);
}

std::u16string tabularCollectionGuid(ExternalKind kind) {
    return kind == ExternalKind::Report ? std::u16string(kReportTabular)
                                        : std::u16string(kProcessingTabular);
}

std::u16string tabularAttributesGuid(ExternalKind kind) {
    return kind == ExternalKind::Report ? std::u16string(kReportTabularAttributes)
                                        : std::u16string(kProcessingTabularAttributes);
}

bool isValidIdentifier(std::u16string_view name) {
    if (name.empty() || name.size() > 80) {
        return false;
    }
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char16_t ch = name[i];
        if (ch >= 0x80) {
            continue;
        }
        const bool letter = (ch >= u'a' && ch <= u'z') || (ch >= u'A' && ch <= u'Z');
        const bool digit = ch >= u'0' && ch <= u'9';
        if (!letter && !digit && ch != u'_') {
            return false;
        }
        if (i == 0 && digit) {
            return false;
        }
    }
    return true;
}

bool checkIdentifier(std::u16string_view name, std::u16string_view kind, std::u16string* error) {
    if (!isValidIdentifier(name)) {
        setError(error, u"Недопустимое имя " + std::u16string(kind) + u": «" +
                            std::u16string(name) +
                            u"» (разрешены буквы, цифры и _, первым символом не цифра)");
        return false;
    }
    return true;
}

bool checkWritableValueKind(ExternalValueKind kind, std::u16string* error) {
    if (kind == ExternalValueKind::Unknown) {
        setError(error, u"Неизвестный тип реквизита нельзя создать или задать явно");
        return false;
    }
    return true;
}

bool noUpdate(const ExternalAttributeUpdate& update) {
    return !update.newName.has_value() && !update.synonym.has_value() &&
           !update.comment.has_value() && !update.kind.has_value() && !update.length.has_value() &&
           !update.digits.has_value() && !update.fraction.has_value() &&
           !update.referenceTypes.has_value();
}

bool applyAttributeUpdate(TextNode& item, const ExternalAttributeUpdate& update,
                          std::u16string* error, ExternalAttributeInfo* result) {
    std::optional<ExternalAttributeInfo> before = attributeInfo(item);
    if (!before.has_value()) {
        setError(error, u"Реквизит имеет неподдерживаемый тип");
        return false;
    }
    TextNode* descriptor = attributeDescriptor(item);
    TextNode* pattern = attributePatternWrapper(item);
    if (descriptor == nullptr || pattern == nullptr) {
        setError(error, u"Не удалось разобрать реквизит");
        return false;
    }
    ExternalAttributeInfo next = *before;
    bool patternChanged = false;
    if (update.newName.has_value()) {
        const std::u16string name = v8::base::trim(*update.newName);
        if (!isValidIdentifier(name)) {
            setError(error, u"Недопустимое имя реквизита: «" + name + u"»");
            return false;
        }
        next.name = name;
    }
    if (update.synonym.has_value()) {
        next.synonym = *update.synonym;
    }
    if (update.comment.has_value()) {
        next.comment = *update.comment;
    }
    if (update.kind.has_value()) {
        next.kind = *update.kind;
        patternChanged = true;
    }
    if (update.length.has_value()) {
        next.length = *update.length;
        patternChanged = true;
    }
    if (update.digits.has_value()) {
        next.digits = *update.digits;
        patternChanged = true;
    }
    if (update.fraction.has_value()) {
        next.fraction = *update.fraction;
        patternChanged = true;
    }
    if (update.referenceTypes.has_value()) {
        std::vector<std::u16string> normalized;
        if (!normalizeReferenceTypes(*update.referenceTypes, &normalized, error)) {
            return false;
        }
        next.referenceTypes = std::move(normalized);
        patternChanged = true;
    } else if (update.kind.has_value() && next.kind != ExternalValueKind::Reference &&
               before->kind == ExternalValueKind::Reference) {
        // Converting a reference attribute to a scalar drops the old targets;
        // a mixed pattern that was already non-reference keeps its references.
        next.referenceTypes.clear();
    }
    if (next.kind == ExternalValueKind::Reference && next.referenceTypes.empty()) {
        setError(error, u"Для ссылочного реквизита укажите GUID хотя бы одного типа ссылки");
        return false;
    }
    if (next.kind == ExternalValueKind::Number &&
        (next.digits == 0 || next.fraction > next.digits)) {
        setError(error, u"Недопустимая разрядность числа");
        return false;
    }
    descriptor->children[2] = stringNode(next.name);
    if (update.synonym.has_value()) {
        setSynonym(descriptor->children[3], next.synonym);
    }
    if (update.comment.has_value()) {
        descriptor->children[4] = stringNode(next.comment);
    }
    if (patternChanged) {
        *pattern = objectAttributePattern(next.kind, next.length, next.digits, next.fraction,
                                          next.referenceTypes);
    }
    next.typeText = externalValueTypeText(next.kind, next.length, next.digits, next.fraction);
    if (result != nullptr) {
        *result = std::move(next);
    }
    return true;
}

/// Collects managed-form links to the given object-attribute/tabular GUIDs.
/// With `clear` it rewrites direct DataPath nodes to `{0}` and removes the
/// matching `copyinfo` bookkeeping.  With `clear == false` the document is
/// never modified: a non-empty result is reported through `error`.
bool reconcileExternalGuidReferences(Document& document,
                                     const std::vector<std::u16string>& guids,
                                     std::u16string_view subject, bool clear,
                                     std::vector<ExternalReferenceInfo>* references,
                                     std::u16string* error);

} // namespace

std::u16string_view externalKindTitle(ExternalKind kind) {
    return kind == ExternalKind::Report ? u"Внешний отчет" : u"Внешняя обработка";
}

std::u16string externalValueTypeText(ExternalValueKind kind, std::uint32_t length,
                                     std::uint32_t digits, std::uint32_t fraction) {
    switch (kind) {
    case ExternalValueKind::Number:
        return u"Число(" + numberText(digits) + u"," + numberText(fraction) + u")";
    case ExternalValueKind::Date:
        return u"Дата";
    case ExternalValueKind::Boolean:
        return u"Булево";
    case ExternalValueKind::Reference:
        return u"Ссылка";
    case ExternalValueKind::Unknown:
        return u"Неизвестный тип";
    case ExternalValueKind::String:
    default:
        return u"Строка(" + numberText(length) + u")";
    }
}

bool readExternalObject(const std::filesystem::path& path, ExternalObjectInfo* result,
                        std::u16string* error) {
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    fillObjectInfo(document, document.wrapper, result);
    return true;
}

bool createExternalObject(const std::filesystem::path& path, ExternalKind kind,
                          std::u16string_view nameIn, std::u16string_view synonym,
                          std::u16string_view comment, ExternalObjectInfo* result,
                          std::u16string* error) {
    std::error_code existsError;
    if (std::filesystem::exists(path, existsError)) {
        setError(error, u"Файл уже существует: " + path.u16string());
        return false;
    }
    const std::u16string name = v8::base::trim(nameIn);
    if (!checkIdentifier(name, u"внешнего объекта", error)) {
        return false;
    }
    const std::u16string extension = lower(path.extension().u16string());
    if ((kind == ExternalKind::DataProcessor && extension != u".epf") ||
        (kind == ExternalKind::Report && extension != u".erf")) {
        setError(error, kind == ExternalKind::DataProcessor
                            ? u"Для внешней обработки нужен файл с расширением .epf"
                            : u"Для внешнего отчёта нужен файл с расширением .erf");
        return false;
    }

    const std::u16string wrapperUuid = v8::base::Guid::generate().toString();
    const std::u16string objectUuid = v8::base::Guid::generate().toString();
    const std::u16string typeId = v8::base::Guid::generate().toString();
    const std::u16string valueId = v8::base::Guid::generate().toString();
    const bool report = kind == ExternalKind::Report;

    const std::u16string classGuid = report ? kReportClass : kProcessingClass;
    const std::u16string attributesGuid = report ? kReportAttributes : kProcessingAttributes;
    const std::u16string tabularGuid = report ? kReportTabular : kProcessingTabular;
    const std::u16string formsGuid = report ? kReportForms : kProcessingForms;

    TextNode descriptor = descriptorNode(objectUuid, name, synonym, comment);
    TextNode descriptorHolder = listNode({tokenNode(u"0"), descriptor});
    std::vector<TextNode> typeChildren = {
        tokenNode(u"4"),
        tokenNode(typeId),
        tokenNode(valueId),
        descriptorHolder,
    };
    if (report) {
        for (int i = 0; i < 6; ++i) {
            typeChildren.push_back(tokenNode(kZeroGuid));
        }
        typeChildren.push_back(stringNode(u""));
        for (int i = 0; i < 2; ++i) {
            typeChildren.push_back(tokenNode(kZeroGuid));
        }
    } else {
        typeChildren.push_back(tokenNode(kZeroGuid));
        typeChildren.push_back(stringNode(u""));
        typeChildren.push_back(tokenNode(kZeroGuid));
    }
    TextNode typeInfo = listNode(typeChildren);

    TextNode body = listNode({
        tokenNode(u"1"),
        typeInfo,
        tokenNode(u"4"),
        listNode({tokenNode(kProcessingTemplates), tokenNode(u"0")}),
        listNode({tokenNode(attributesGuid), tokenNode(u"0")}),
        listNode({tokenNode(formsGuid), tokenNode(u"0")}),
        listNode({tokenNode(tabularGuid), tokenNode(u"0")}),
    });
    TextNode wrapper = listNode({
        tokenNode(u"1"),
        listNode({tokenNode(wrapperUuid)}),
        tokenNode(u"1"),
        listNode({tokenNode(classGuid), body}),
    });

    Document document;
    document.kind = kind;
    document.path = path;
    document.rootUuid = wrapperUuid;
    document.objectUuid = objectUuid;
    document.wrapper = std::move(wrapper);
    document.elements.push_back(Element{wrapperUuid, textBytes(serializeText1C(document.wrapper))});
    document.elements.push_back(Element{kRootFile, textBytes(u"{2," + wrapperUuid + u",}")});
    document.elements.push_back(
        Element{u"copyinfo", textBytes(u"{4,\r\n{0},\r\n{0},\r\n{0},\r\n{0,0},\r\n{0}\r\n}")});
    document.elements.push_back(
        Element{u"version", textBytes(u"{\r\n{216,0,\r\n{80327,0}\r\n}\r\n}")});
    document.elements.push_back(Element{kVersionsFile, {}});
    if (!saveDocument(document, error)) {
        return false;
    }
    return readExternalObject(path, result, error);
}

bool updateExternalObject(const std::filesystem::path& path, const ExternalObjectUpdate& update,
                          ExternalObjectInfo* result, std::u16string* error) {
    if (!update.name.has_value() && !update.synonym.has_value() && !update.comment.has_value()) {
        setError(error, u"Не указано, что менять: имя, синоним или комментарий");
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    TextNode* descriptor = findDescriptor(document.wrapper, document.objectUuid);
    if (descriptor == nullptr) {
        setError(error, u"Внешний объект не найден в описателе");
        return false;
    }
    if (update.name.has_value()) {
        const std::u16string name = v8::base::trim(*update.name);
        if (!checkIdentifier(name, u"внешнего объекта", error)) {
            return false;
        }
        descriptor->children[2] = stringNode(name);
    }
    if (update.synonym.has_value()) {
        setSynonym(descriptor->children[3], *update.synonym);
    }
    if (update.comment.has_value()) {
        descriptor->children[4] = stringNode(*update.comment);
    }
    if (!saveDocument(document, error)) {
        return false;
    }
    return readExternalObject(path, result, error);
}

bool addExternalAttribute(const std::filesystem::path& path, const ExternalAttributeDraft& draft,
                          ExternalAttributeInfo* result, std::u16string* error) {
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::u16string name = v8::base::trim(draft.name);
    if (!checkIdentifier(name, u"реквизита", error)) {
        return false;
    }
    if (!checkWritableValueKind(draft.kind, error)) {
        return false;
    }
    if (draft.kind == ExternalValueKind::Number &&
        (draft.digits == 0 || draft.fraction > draft.digits)) {
        setError(error, u"Недопустимая разрядность числа");
        return false;
    }
    std::vector<std::u16string> referenceTypes;
    if (!normalizeReferenceTypes(draft.referenceTypes, &referenceTypes, error)) {
        return false;
    }
    if (draft.kind == ExternalValueKind::Reference && referenceTypes.empty()) {
        setError(error, u"Для ссылочного реквизита укажите GUID хотя бы одного типа ссылки");
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, attributeCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции реквизитов");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        if (sameText(attributeName(collection->children[i]), name)) {
            setError(error, u"Реквизит «" + name + u"» уже есть");
            return false;
        }
    }
    ExternalAttributeInfo info;
    info.uuid = v8::base::Guid::generate().toString();
    info.name = name;
    info.synonym = draft.synonym;
    info.comment = draft.comment;
    info.kind = draft.kind;
    info.length = draft.length;
    info.digits = draft.digits;
    info.fraction = draft.fraction;
    info.referenceTypes = referenceTypes;
    info.typeText = externalValueTypeText(info.kind, info.length, info.digits, info.fraction);
    collection->children.push_back(
        attributeItemNode(descriptorNode(info.uuid, info.name, info.synonym, info.comment),
                          objectAttributePattern(info.kind, info.length, info.digits,
                                                 info.fraction, info.referenceTypes),
                          attributeFillValueUndefined(info.kind, info.referenceTypes, false)));
    collection->children[1] = tokenNode(collection->children.size() - 2);
    if (!saveDocument(document, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(info);
    }
    return true;
}

bool updateExternalAttribute(const std::filesystem::path& path,
                             const ExternalAttributeUpdate& update, ExternalAttributeInfo* result,
                             std::u16string* error) {
    const std::u16string name = v8::base::trim(update.name);
    if (name.empty()) {
        setError(error, u"Не указано имя реквизита");
        return false;
    }
    if (noUpdate(update)) {
        setError(error, u"Не указано, что менять у реквизита");
        return false;
    }
    if (update.kind.has_value() && !checkWritableValueKind(*update.kind, error)) {
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, attributeCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции реквизитов");
        return false;
    }
    TextNode* found = nullptr;
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        if (sameText(attributeName(collection->children[i]), name)) {
            found = &collection->children[i];
            break;
        }
    }
    if (found == nullptr) {
        setError(error, u"Реквизит «" + name + u"» не найден");
        return false;
    }
    if (update.newName.has_value()) {
        const std::u16string newName = v8::base::trim(*update.newName);
        if (!checkIdentifier(newName, u"реквизита", error)) {
            return false;
        }
        for (std::size_t i = 2; i < collection->children.size(); ++i) {
            if (&collection->children[i] != found &&
                sameText(attributeName(collection->children[i]), newName)) {
                setError(error, u"Реквизит «" + newName + u"» уже есть");
                return false;
            }
        }
    }
    if (!applyAttributeUpdate(*found, update, error, result)) {
        return false;
    }
    return saveDocument(document, error);
}

bool removeExternalAttribute(const std::filesystem::path& path, std::u16string_view nameIn,
                             std::u16string* error) {
    return removeExternalAttribute(path, nameIn, ExternalRemoveOptions{}, error);
}

bool removeExternalAttribute(const std::filesystem::path& path, std::u16string_view nameIn,
                             const ExternalRemoveOptions& options, std::u16string* error) {
    if (options.references != nullptr) {
        options.references->clear();
    }
    const std::u16string name = v8::base::trim(nameIn);
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, attributeCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции реквизитов");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        if (sameText(attributeName(collection->children[i]), name)) {
            const std::u16string uuid = attributeUuid(collection->children[i]);
            if (uuid.empty()) {
                setError(error, u"Не удалось определить GUID реквизита «" + name + u"»");
                return false;
            }
            if (!reconcileExternalGuidReferences(
                    document, {uuid}, u"Реквизит «" + name + u"»", options.clearReferences,
                    options.references, error)) {
                return false;
            }
            collection->children.erase(collection->children.begin() +
                                       static_cast<std::ptrdiff_t>(i));
            collection->children[1] = tokenNode(collection->children.size() - 2);
            return saveDocument(document, error);
        }
    }
    setError(error, u"Реквизит «" + name + u"» не найден");
    return false;
}

bool addExternalTabularSection(const std::filesystem::path& path,
                               const ExternalTabularSectionDraft& draft,
                               ExternalTabularSectionInfo* result, std::u16string* error) {
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::u16string name = v8::base::trim(draft.name);
    if (!checkIdentifier(name, u"табличной части", error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, tabularCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции табличных частей");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        if (sameText(tabularName(collection->children[i]), name)) {
            setError(error, u"Табличная часть «" + name + u"» уже есть");
            return false;
        }
    }
    ExternalTabularSectionInfo info;
    info.uuid = v8::base::Guid::generate().toString();
    info.name = name;
    info.synonym = draft.synonym;
    info.comment = draft.comment;
    collection->children.push_back(tabularSectionNode(
        info.uuid, info.name, info.synonym, info.comment, tabularAttributesGuid(document.kind)));
    collection->children[1] = tokenNode(collection->children.size() - 2);
    if (!saveDocument(document, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(info);
    }
    return true;
}

bool updateExternalTabularSection(const std::filesystem::path& path,
                                  const ExternalTabularSectionUpdate& update,
                                  ExternalTabularSectionInfo* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(update.name);
    if (name.empty()) {
        setError(error, u"Не указано имя табличной части");
        return false;
    }
    if (!update.newName.has_value() && !update.synonym.has_value() && !update.comment.has_value()) {
        setError(error, u"Не указано, что менять у табличной части");
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, tabularCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции табличных частей");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        TextNode& item = collection->children[i];
        if (!sameText(tabularName(item), name)) {
            continue;
        }
        TextNode* descriptor = tabularDescriptor(item);
        if (descriptor == nullptr) {
            setError(error, u"Не удалось разобрать табличную часть «" + name + u"»");
            return false;
        }
        if (update.newName.has_value()) {
            const std::u16string newName = v8::base::trim(*update.newName);
            if (!checkIdentifier(newName, u"табличной части", error)) {
                return false;
            }
            for (std::size_t j = 2; j < collection->children.size(); ++j) {
                if (j != i && sameText(tabularName(collection->children[j]), newName)) {
                    setError(error, u"Табличная часть «" + newName + u"» уже есть");
                    return false;
                }
            }
            descriptor->children[2] = stringNode(newName);
        }
        if (update.synonym.has_value()) {
            setSynonym(descriptor->children[3], *update.synonym);
        }
        if (update.comment.has_value()) {
            descriptor->children[4] = stringNode(*update.comment);
        }
        if (!saveDocument(document, error)) {
            return false;
        }
        if (result != nullptr) {
            *result = tabularSectionInfo(item);
        }
        return true;
    }
    setError(error, u"Табличная часть «" + name + u"» не найдена");
    return false;
}

bool removeExternalTabularSection(const std::filesystem::path& path, std::u16string_view nameIn,
                                  std::u16string* error) {
    return removeExternalTabularSection(path, nameIn, ExternalRemoveOptions{}, error);
}

bool removeExternalTabularSection(const std::filesystem::path& path, std::u16string_view nameIn,
                                  const ExternalRemoveOptions& options,
                                  std::u16string* error) {
    if (options.references != nullptr) {
        options.references->clear();
    }
    const std::u16string name = v8::base::trim(nameIn);
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, tabularCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции табличных частей");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        if (sameText(tabularName(collection->children[i]), name)) {
            std::vector<std::u16string> guids;
            TextNode* descriptor = tabularDescriptor(collection->children[i]);
            if (descriptor != nullptr && descriptor->children.size() > 1 &&
                descriptor->children[1].isList() &&
                descriptor->children[1].children.size() > 2) {
                guids.push_back(descriptor->children[1].children[2].scalar());
            }
            if (TextNode* columns = tabularAttributes(collection->children[i])) {
                for (std::size_t j = 2; j < columns->children.size(); ++j) {
                    const std::u16string uuid = attributeUuid(columns->children[j]);
                    if (!uuid.empty()) {
                        guids.push_back(uuid);
                    }
                }
            }
            if (guids.empty()) {
                setError(error, u"Не удалось определить GUID табличной части «" + name + u"»");
                return false;
            }
            if (!reconcileExternalGuidReferences(
                    document, guids, u"Табличная часть «" + name + u"»",
                    options.clearReferences, options.references, error)) {
                return false;
            }
            collection->children.erase(collection->children.begin() +
                                       static_cast<std::ptrdiff_t>(i));
            collection->children[1] = tokenNode(collection->children.size() - 2);
            return saveDocument(document, error);
        }
    }
    setError(error, u"Табличная часть «" + name + u"» не найдена");
    return false;
}

bool addExternalTabularAttribute(const std::filesystem::path& path,
                                 const ExternalTabularAttributeDraft& draft,
                                 ExternalAttributeInfo* result, std::u16string* error) {
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::u16string tabularNameWanted = v8::base::trim(draft.tabular);
    const std::u16string name = v8::base::trim(draft.name);
    if (!checkIdentifier(name, u"реквизита табличной части", error)) {
        return false;
    }
    if (!checkWritableValueKind(draft.kind, error)) {
        return false;
    }
    if (draft.kind == ExternalValueKind::Number &&
        (draft.digits == 0 || draft.fraction > draft.digits)) {
        setError(error, u"Недопустимая разрядность числа");
        return false;
    }
    std::vector<std::u16string> referenceTypes;
    if (!normalizeReferenceTypes(draft.referenceTypes, &referenceTypes, error)) {
        return false;
    }
    if (draft.kind == ExternalValueKind::Reference && referenceTypes.empty()) {
        setError(error, u"Для ссылочного реквизита укажите GUID хотя бы одного типа ссылки");
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, tabularCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции табличных частей");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        TextNode& section = collection->children[i];
        if (!sameText(tabularName(section), tabularNameWanted)) {
            continue;
        }
        TextNode* columns = tabularAttributes(section);
        if (columns == nullptr) {
            setError(error, u"У табличной части нет коллекции реквизитов");
            return false;
        }
        for (std::size_t j = 2; j < columns->children.size(); ++j) {
            if (sameText(attributeName(columns->children[j]), name)) {
                setError(error, u"Реквизит «" + name + u"» уже есть в табличной части");
                return false;
            }
        }
        ExternalAttributeInfo info;
        info.uuid = v8::base::Guid::generate().toString();
        info.name = name;
        info.synonym = draft.synonym;
        info.comment = draft.comment;
        info.kind = draft.kind;
        info.length = draft.length;
        info.digits = draft.digits;
        info.fraction = draft.fraction;
        info.referenceTypes = referenceTypes;
        info.typeText = externalValueTypeText(info.kind, info.length, info.digits, info.fraction);
        columns->children.push_back(attributeItemNode(
            descriptorNode(info.uuid, info.name, info.synonym, info.comment),
            objectAttributePattern(info.kind, info.length, info.digits, info.fraction,
                                   info.referenceTypes),
            attributeFillValueUndefined(info.kind, info.referenceTypes, true)));
        columns->children[1] = tokenNode(columns->children.size() - 2);
        if (!saveDocument(document, error)) {
            return false;
        }
        if (result != nullptr) {
            *result = std::move(info);
        }
        return true;
    }
    setError(error, u"Табличная часть «" + tabularNameWanted + u"» не найдена");
    return false;
}

bool updateExternalTabularAttribute(const std::filesystem::path& path,
                                    const ExternalTabularAttributeUpdate& update,
                                    ExternalAttributeInfo* result, std::u16string* error) {
    const std::u16string tabularNameWanted = v8::base::trim(update.tabular);
    const std::u16string name = v8::base::trim(update.name);
    if (name.empty()) {
        setError(error, u"Не указано имя реквизита");
        return false;
    }
    if (noUpdate(update)) {
        setError(error, u"Не указано, что менять у реквизита");
        return false;
    }
    if (update.kind.has_value() && !checkWritableValueKind(*update.kind, error)) {
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, tabularCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции табличных частей");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        TextNode& section = collection->children[i];
        if (!sameText(tabularName(section), tabularNameWanted)) {
            continue;
        }
        TextNode* columns = tabularAttributes(section);
        if (columns == nullptr) {
            setError(error, u"У табличной части нет коллекции реквизитов");
            return false;
        }
        TextNode* found = nullptr;
        for (std::size_t j = 2; j < columns->children.size(); ++j) {
            if (sameText(attributeName(columns->children[j]), name)) {
                found = &columns->children[j];
                break;
            }
        }
        if (found == nullptr) {
            setError(error, u"Реквизит «" + name + u"» не найден в табличной части");
            return false;
        }
        if (update.newName.has_value()) {
            const std::u16string newName = v8::base::trim(*update.newName);
            if (!checkIdentifier(newName, u"реквизита табличной части", error)) {
                return false;
            }
            for (std::size_t j = 2; j < columns->children.size(); ++j) {
                if (&columns->children[j] != found &&
                    sameText(attributeName(columns->children[j]), newName)) {
                    setError(error, u"Реквизит «" + newName + u"» уже есть в табличной части");
                    return false;
                }
            }
        }
        if (!applyAttributeUpdate(*found, update, error, result)) {
            return false;
        }
        return saveDocument(document, error);
    }
    setError(error, u"Табличная часть «" + tabularNameWanted + u"» не найдена");
    return false;
}

bool removeExternalTabularAttribute(const std::filesystem::path& path,
                                    std::u16string_view tabularNameIn, std::u16string_view nameIn,
                                    std::u16string* error) {
    return removeExternalTabularAttribute(path, tabularNameIn, nameIn, ExternalRemoveOptions{},
                                          error);
}

bool removeExternalTabularAttribute(const std::filesystem::path& path,
                                    std::u16string_view tabularNameIn, std::u16string_view nameIn,
                                    const ExternalRemoveOptions& options,
                                    std::u16string* error) {
    if (options.references != nullptr) {
        options.references->clear();
    }
    const std::u16string tabularNameWanted = v8::base::trim(tabularNameIn);
    const std::u16string name = v8::base::trim(nameIn);
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, tabularCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции табличных частей");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        TextNode& section = collection->children[i];
        if (!sameText(tabularName(section), tabularNameWanted)) {
            continue;
        }
        TextNode* columns = tabularAttributes(section);
        if (columns == nullptr) {
            setError(error, u"У табличной части нет коллекции реквизитов");
            return false;
        }
        for (std::size_t j = 2; j < columns->children.size(); ++j) {
            if (sameText(attributeName(columns->children[j]), name)) {
                const std::u16string uuid = attributeUuid(columns->children[j]);
                if (uuid.empty()) {
                    setError(error, u"Не удалось определить GUID реквизита «" + name + u"»");
                    return false;
                }
                if (!reconcileExternalGuidReferences(
                        document, {uuid},
                        u"Реквизит «" + name + u"» табличной части «" +
                            tabularNameWanted + u"»",
                        options.clearReferences, options.references, error)) {
                    return false;
                }
                columns->children.erase(columns->children.begin() + static_cast<std::ptrdiff_t>(j));
                columns->children[1] = tokenNode(columns->children.size() - 2);
                return saveDocument(document, error);
            }
        }
        setError(error, u"Реквизит «" + name + u"» не найден в табличной части");
        return false;
    }
    setError(error, u"Табличная часть «" + tabularNameWanted + u"» не найдена");
    return false;
}

namespace {

std::u16string formCollectionGuid(ExternalKind kind) {
    return kind == ExternalKind::Report ? std::u16string(kReportForms)
                                        : std::u16string(kProcessingForms);
}

TextNode* typeInfoNode(TextNode& wrapper) {
    if (!wrapper.isList() || wrapper.children.size() < 4 || !wrapper.children[3].isList() ||
        wrapper.children[3].children.size() < 2 || !wrapper.children[3].children[1].isList() ||
        wrapper.children[3].children[1].children.size() < 2 ||
        !wrapper.children[3].children[1].children[1].isList()) {
        return nullptr;
    }
    return &wrapper.children[3].children[1].children[1];
}

bool formDescriptorFromElement(const Element& element, std::u16string_view uuid, TextNode* node,
                               std::u16string* error) {
    const std::optional<std::u16string> text = decodeElement(element.payload, error);
    if (!text.has_value()) {
        return false;
    }
    if (!parseDocumentText(*text, node, error)) {
        return false;
    }
    return findDescriptor(*node, uuid) != nullptr;
}

std::optional<std::u16string> formUuidByName(Document& document, std::u16string_view name,
                                             std::u16string* error) {
    TextNode* collection = findCollection(document.wrapper, formCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции форм");
        return std::nullopt;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        const std::u16string uuid = collection->children[i].scalar();
        const Element* element = findElement(document.elements, uuid);
        if (element == nullptr) {
            continue;
        }
        TextNode node;
        if (!formDescriptorFromElement(*element, uuid, &node, nullptr)) {
            continue;
        }
        TextNode* descriptor = findDescriptor(node, uuid);
        if (descriptor != nullptr && sameText(descriptor->children[2].scalar(), name)) {
            return uuid;
        }
    }
    return std::nullopt;
}

TextNode formDescriptorNode(std::u16string_view uuid, std::u16string_view name,
                            std::u16string_view synonym, std::u16string_view comment) {
    const TextNode usage = listNode({
        tokenNode(u"2"),
        listNode({stringNode(u"#"), tokenNode(u"1708fdaa-cbce-4289-b373-07a5a74bee91"),
                  tokenNode(u"1")}),
        listNode({stringNode(u"#"), tokenNode(u"1708fdaa-cbce-4289-b373-07a5a74bee91"),
                  tokenNode(u"2")}),
    });
    const TextNode properties = listNode({
        tokenNode(u"13"),
        descriptorNode(uuid, name, synonym, comment),
        tokenNode(u"0"),
        tokenNode(u"1"),
        usage,
    });
    return listNode({
        tokenNode(u"1"),
        listNode({
            tokenNode(u"1"),
            listNode({
                tokenNode(u"0"),
                properties,
                listNode({tokenNode(u"0")}),
            }),
        }),
        tokenNode(u"0"),
    });
}

std::vector<std::uint8_t> emptyExternalFormPayload(const std::u16string& typeUuid,
                                                   std::u16string* error) {
    std::vector<std::uint8_t> payload(std::begin(detail::kEmptyFormPayload),
                                      std::end(detail::kEmptyFormPayload));
    const std::string placeholder = detail::kCatalogObjectTypePlaceholder;
    const std::string replacement = v8::base::toUtf8(typeUuid);
    if (replacement.size() != placeholder.size()) {
        setError(error, u"UUID типа объекта имеет неверную длину");
        return {};
    }
    const auto found =
        std::search(payload.begin(), payload.end(), placeholder.begin(), placeholder.end());
    if (found == payload.end()) {
        setError(error, u"В шаблоне пустой формы нет UUID типа объекта");
        return {};
    }
    std::copy(replacement.begin(), replacement.end(), found);
    return payload;
}

bool zeroOrEmptyGuid(const TextNode& node) {
    return node.isEmpty() || sameText(node.scalar(), kZeroGuid);
}

} // namespace

bool addExternalForm(const std::filesystem::path& path, const ExternalFormDraft& draft,
                     ExternalFormInfo* result, std::u16string* error) {
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::u16string name = v8::base::trim(draft.name);
    if (!checkIdentifier(name, u"формы", error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, formCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции форм");
        return false;
    }
    if (formUuidByName(document, name, nullptr).has_value()) {
        setError(error, u"Форма «" + name + u"» уже есть");
        return false;
    }
    TextNode* typeInfo = typeInfoNode(document.wrapper);
    if (typeInfo == nullptr || typeInfo->children.size() < 4) {
        setError(error, u"Не удалось определить тип внешнего объекта для формы");
        return false;
    }
    const std::u16string typeId = typeInfo->children[1].scalar();
    if (typeId.empty()) {
        setError(error, u"У внешнего объекта нет UUID типа");
        return false;
    }
    ExternalFormInfo info;
    info.uuid = v8::base::Guid::generate().toString();
    info.name = name;
    info.synonym = draft.synonym;
    info.comment = draft.comment;
    const std::vector<std::uint8_t> payload = emptyExternalFormPayload(typeId, error);
    if (payload.empty()) {
        return false;
    }
    const TextNode descriptor =
        formDescriptorNode(info.uuid, info.name, info.synonym, info.comment);
    const std::u16string descriptorText = serializeText1C(descriptor);

    const std::size_t oldCount = collection->children.size() - 2;
    collection->children.push_back(tokenNode(info.uuid));
    collection->children[1] = tokenNode(collection->children.size() - 2);
    if (oldCount == 0 && typeInfo->children.size() > 4 && zeroOrEmptyGuid(typeInfo->children[4])) {
        typeInfo->children[4] = tokenNode(info.uuid);
    }
    document.elements.push_back(Element{info.uuid, textBytes(descriptorText)});
    document.elements.push_back(Element{info.uuid + u".0", payload});
    if (!saveDocument(document, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(info);
    }
    return true;
}

bool readExternalForms(const std::filesystem::path& path,
                       std::vector<ExternalFormInfo>* result, std::u16string* error) {
    if (result != nullptr) {
        result->clear();
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, formCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции форм");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        const std::u16string uuid = collection->children[i].scalar();
        const Element* element = findElement(document.elements, uuid);
        if (element == nullptr) {
            continue;
        }
        TextNode node;
        if (!formDescriptorFromElement(*element, uuid, &node, nullptr)) {
            continue;
        }
        TextNode* descriptor = findDescriptor(node, uuid);
        if (descriptor == nullptr) {
            continue;
        }
        ExternalFormInfo info;
        info.uuid = uuid;
        info.name = descriptor->children[2].scalar();
        info.synonym = synonymText(descriptor->children[3]);
        info.comment = descriptor->children[4].scalar();
        if (result != nullptr) {
            result->push_back(std::move(info));
        }
    }
    return true;
}

bool setExternalFormDefault(const std::filesystem::path& path, std::u16string_view form,
                            std::u16string* error) {
    const std::u16string name = v8::base::trim(form);
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::optional<std::u16string> uuid = formUuidByName(document, name, error);
    if (!uuid.has_value()) {
        setError(error, u"Форма «" + name + u"» не найдена");
        return false;
    }
    TextNode* typeInfo = typeInfoNode(document.wrapper);
    if (typeInfo == nullptr || typeInfo->children.size() < 5) {
        setError(error, u"В описателе внешнего объекта нет поля основной формы");
        return false;
    }
    typeInfo->children[4] = tokenNode(*uuid);
    return saveDocument(document, error);
}

bool updateExternalForm(const std::filesystem::path& path, const ExternalFormUpdate& update,
                        ExternalFormInfo* result, std::u16string* error) {
    const std::u16string oldName = v8::base::trim(update.name);
    if (oldName.empty() || (!update.newName.has_value() && !update.synonym.has_value() &&
                            !update.comment.has_value())) {
        setError(error, u"Не указано, что менять у формы");
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::optional<std::u16string> uuid = formUuidByName(document, oldName, error);
    if (!uuid.has_value()) {
        setError(error, u"Форма «" + oldName + u"» не найдена");
        return false;
    }
    const std::u16string newName =
        update.newName.has_value() ? v8::base::trim(*update.newName) : oldName;
    if (!checkIdentifier(newName, u"формы", error)) {
        return false;
    }
    if (newName != oldName && formUuidByName(document, newName, nullptr).has_value()) {
        setError(error, u"Форма «" + newName + u"» уже есть");
        return false;
    }
    Element* element = findElement(document.elements, *uuid);
    if (element == nullptr) {
        setError(error, u"В контейнере нет описателя формы " + *uuid);
        return false;
    }
    TextNode node;
    if (!formDescriptorFromElement(*element, *uuid, &node, error)) {
        setError(error, u"Не удалось разобрать описатель формы «" + oldName + u"»");
        return false;
    }
    TextNode* descriptor = findDescriptor(node, *uuid);
    if (descriptor == nullptr) {
        setError(error, u"Не удалось найти описатель формы «" + oldName + u"»");
        return false;
    }
    descriptor->children[2] = stringNode(newName);
    if (update.synonym.has_value()) {
        setSynonym(descriptor->children[3], *update.synonym);
    }
    if (update.comment.has_value()) {
        descriptor->children[4] = stringNode(*update.comment);
    }
    element->payload = textBytes(serializeText1C(node));
    if (!saveDocument(document, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = *uuid;
        result->name = newName;
        result->synonym =
            update.synonym.has_value() ? *update.synonym : synonymText(descriptor->children[3]);
        result->comment = descriptor->children[4].scalar();
    }
    return true;
}

bool removeExternalForm(const std::filesystem::path& path, std::u16string_view nameIn,
                        std::u16string* error) {
    const std::u16string name = v8::base::trim(nameIn);
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::optional<std::u16string> uuid = formUuidByName(document, name, error);
    if (!uuid.has_value()) {
        setError(error, u"Форма «" + name + u"» не найдена");
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, formCollectionGuid(document.kind));
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции форм");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        if (sameText(collection->children[i].scalar(), *uuid)) {
            collection->children.erase(collection->children.begin() +
                                       static_cast<std::ptrdiff_t>(i));
            collection->children[1] = tokenNode(collection->children.size() - 2);
            break;
        }
    }
    TextNode* typeInfo = typeInfoNode(document.wrapper);
    if (typeInfo != nullptr && typeInfo->children.size() > 4 &&
        sameText(typeInfo->children[4].scalar(), *uuid)) {
        typeInfo->children[4] = tokenNode(kZeroGuid);
    }
    document.elements.erase(std::remove_if(document.elements.begin(), document.elements.end(),
                                           [&](const Element& element) {
                                               return sameText(element.name, *uuid) ||
                                                      sameText(element.name, *uuid + u".0");
                                           }),
                            document.elements.end());
    return saveDocument(document, error);
}

namespace {

TextNode formAttributePattern(ExternalValueKind kind, std::uint32_t length,
                              std::uint32_t digits, std::uint32_t fraction) {
    switch (kind) {
    case ExternalValueKind::Number:
        // В записи формы, в отличие от реквизита объекта, у числа четыре
        // поля: вид, всего цифр, дробная часть и признак знака.
        return listNode(
            {stringNode(u"N"), tokenNode(digits), tokenNode(fraction), tokenNode(u"0")});
    case ExternalValueKind::Date:
        // Дата тоже записана парой: вид и состав даты.
        return listNode({stringNode(u"D"), stringNode(u"D")});
    case ExternalValueKind::Boolean:
        return listNode({stringNode(u"B")});
    case ExternalValueKind::String:
    default:
        if (length == 0) {
            return listNode({stringNode(u"S")});
        }
        return listNode({stringNode(u"S"), tokenNode(length), tokenNode(u"1")});
    }
}

/// `{"Pattern",<type>,…}` реквизита формы.  Ссылочные типы — по узлу
/// `{"#",guid}` на каждый GUID; у нессылочного вида они дописываются после
/// основного типа, сохраняя смешанные составные шаблоны форм.
TextNode formAttributePatternNode(ExternalValueKind kind, std::uint32_t length,
                                  std::uint32_t digits, std::uint32_t fraction,
                                  const std::vector<std::u16string>& referenceTypes) {
    TextNode node;
    node.kind = TextNode::Kind::List;
    node.children.push_back(stringNode(u"Pattern"));
    if (kind != ExternalValueKind::Reference) {
        node.children.push_back(formAttributePattern(kind, length, digits, fraction));
    }
    for (const std::u16string& guid : referenceTypes) {
        node.children.push_back(referenceTypeNode(guid));
    }
    return node;
}

bool isReferencePatternBranch(const TextNode& node) {
    return node.isList() && node.children.size() >= 2 && node.children[0].isString() &&
           node.children[0].value == u"#" && node.children[1].isGuid();
}

/// The editor models one primary kind and all `{"#",guid}` reference branches.
/// Anything after the primary branch that is not such a reference stays in the
/// template verbatim and is reported by `hasUnknownBranches`.
bool hasUnknownFormAttributeBranches(const TextNode& pattern) {
    if (!pattern.isList()) {
        return true;
    }
    for (std::size_t index = 2; index < pattern.children.size(); ++index) {
        if (!isReferencePatternBranch(pattern.children[index])) {
            return true;
        }
    }
    return false;
}

constexpr std::size_t kNoFormAttributeBranch = static_cast<std::size_t>(-1);

/// When the new primary kind is already present among the unmodelled branches
/// (for example `{"#",guid},{"S",10}`), reuse that branch instead of adding a
/// duplicate type with the same tag.
std::size_t formAttributePromotionalBranch(const TextNode& pattern, ExternalValueKind kind) {
    if (!pattern.isList() || kind == ExternalValueKind::Unknown ||
        kind == ExternalValueKind::Reference) {
        return kNoFormAttributeBranch;
    }
    for (std::size_t index = 2; index < pattern.children.size(); ++index) {
        AttributePattern branch;
        if (readAttributePatternBranch(pattern.children[index], &branch) &&
            branch.kind == kind) {
            return index;
        }
    }
    return kNoFormAttributeBranch;
}

/// Changes the primary kind and the reference branches while retaining every
/// other branch of the original template.  `promotion` is either a branch to
/// move to the primary position or `kNoFormAttributeBranch`.
TextNode formAttributePatternAfterTypeChange(
    const TextNode& pattern, ExternalValueKind kind, std::uint32_t length,
    std::uint32_t digits, std::uint32_t fraction,
    const std::vector<std::u16string>& referenceTypes, std::size_t promotion) {
    TextNode rebuilt = listNode({pattern.children[0]});
    if (kind != ExternalValueKind::Reference) {
        rebuilt.children.push_back(
            formAttributePattern(kind, length, digits, fraction));
    }
    for (std::size_t index = 2; index < pattern.children.size(); ++index) {
        if (index == promotion || isReferencePatternBranch(pattern.children[index])) {
            continue;
        }
        rebuilt.children.push_back(pattern.children[index]);
    }
    for (const std::u16string& guid : referenceTypes) {
        rebuilt.children.push_back(referenceTypeNode(guid));
    }
    return rebuilt;
}

TextNode formAttributeTitle(std::u16string_view synonym) {
    if (synonym.empty()) {
        return listNode({tokenNode(u"1"), tokenNode(u"0")});
    }
    return listNode(
        {tokenNode(u"1"), tokenNode(u"1"), listNode({stringNode(u"ru"), stringNode(synonym)})});
}

/// Changes only the Russian title of a form attribute, keeping other
/// localization entries of an existing record.  An empty synonym clears the
/// title, as declared for ExternalFormAttributeUpdate.
void setFormAttributeTitle(TextNode& title, std::u16string_view synonym) {
    if (synonym.empty()) {
        title = formAttributeTitle(synonym);
        return;
    }
    if (title.isList() && title.children.size() >= 2 && title.children[0].isInteger() &&
        title.children[1].isInteger()) {
        const std::int64_t count = title.children[1].toInteger();
        if (count >= 0 && static_cast<std::size_t>(count) + 2 == title.children.size()) {
            for (std::size_t index = 2; index < title.children.size(); ++index) {
                TextNode& entry = title.children[index];
                if (entry.isList() && entry.children.size() >= 2 &&
                    entry.children[0].isString() && sameText(entry.children[0].value, u"ru")) {
                    entry.children[1] = stringNode(synonym);
                    return;
                }
            }
            title.children.push_back(
                listNode({stringNode(u"ru"), stringNode(synonym)}));
            title.children[1] = tokenNode(static_cast<std::uint64_t>(count + 1));
            return;
        }
    }
    title = formAttributeTitle(synonym);
}

/// Запись реквизита управляемой формы — список `{16}` (замер 8.3.27):
/// `{9,{id},0,"Имя",{1,1,{"ru","Синоним"}},{"Pattern",…},…}`.  Поля 6–15
/// повторяют значения обычного пользовательского реквизита: служебные
/// флаги `MainAttribute`/`SavedData` выключены, колонок нет.
TextNode formAttributeRecord(std::uint64_t id, const ExternalFormAttributeDraft& draft) {
    const TextNode booleanProperty = listNode(
        {tokenNode(u"0"),
         listNode({tokenNode(u"0"), listNode({stringNode(u"B"), tokenNode(u"1")}),
                   tokenNode(u"0")})});
    const TextNode emptyPair = listNode({tokenNode(u"0"), tokenNode(u"0")});
    return listNode({
        tokenNode(u"9"),
        listNode({tokenNode(id)}),
        tokenNode(u"0"),
        stringNode(draft.name),
        formAttributeTitle(draft.synonym),
        formAttributePatternNode(draft.kind, draft.length, draft.digits, draft.fraction,
                                 draft.referenceTypes),
        booleanProperty,
        booleanProperty,
        emptyPair,
        emptyPair,
        tokenNode(u"0"),
        tokenNode(u"0"),
        tokenNode(u"0"),
        tokenNode(u"0"),
        emptyPair,
        emptyPair,
    });
}

std::int64_t formAttributeId(const TextNode& record) {
    const TextNode* reference = record.child(1);
    if (reference == nullptr) {
        return -1;
    }
    if (reference->isList() && !reference->children.empty() &&
        reference->children[0].isInteger()) {
        return reference->children[0].toInteger();
    }
    return reference->isInteger() ? reference->toInteger() : -1;
}

bool formAttributeIsMain(const TextNode& record) {
    const TextNode* flag = record.child(10);
    return flag != nullptr && flag->isInteger() && flag->toInteger() != 0;
}

bool isFormItemNode(const TextNode& node) {
    if (!node.isList() || node.children.size() < 7 || !node.children[0].isInteger() ||
        !node.children[1].isList() || node.children[1].children.size() < 2 ||
        !node.children[1].children[0].isInteger() ||
        !node.children[1].children[1].isGuid()) {
        return false;
    }
    return node.children[6].isString();
}

const TextNode* findFormItemByName(const TextNode& node, std::u16string_view name) {
    if (isFormItemNode(node) && sameText(node.children[6].scalar(), name)) {
        return &node;
    }
    for (const TextNode& child : node.children) {
        const TextNode* found = findFormItemByName(child, name);
        if (found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

/// The same ID sweep as for database forms: tooltips and context menus carry
/// their own numbered reference in `.1`, so looking only at item nodes would
/// reuse an occupied number (ADR-0177).
void collectFormItemIds(const TextNode& node, std::int64_t* maximum) {
    if (node.isList() && node.children.size() > 1 && node.children[0].isInteger() &&
        node.children[1].isList() && !node.children[1].children.empty() &&
        node.children[1].children[0].isInteger()) {
        const std::int64_t id = node.children[1].children[0].toInteger();
        if (id > *maximum) {
            *maximum = id;
        }
    }
    for (const TextNode& child : node.children) {
        collectFormItemIds(child, maximum);
    }
}

/// References `{0}` get a number from the platform when a form is loaded.
/// Count them so newly created elements start after those future numbers.
std::uint64_t countUnnumberedFormItems(const TextNode& node) {
    std::uint64_t count = 0;
    if (node.isList() && node.children.size() > 1 && node.children[0].isInteger() &&
        node.children[1].isList() && node.children[1].children.size() == 1 &&
        node.children[1].children[0].isInteger() &&
        node.children[1].children[0].toInteger() == 0) {
        ++count;
    }
    for (const TextNode& child : node.children) {
        count += countUnnumberedFormItems(child);
    }
    return count;
}

std::u16string formAttributeSynonym(const TextNode& record) {
    if (record.children.size() <= 4 || !record.children[4].isList()) {
        return {};
    }
    const TextNode& title = record.children[4];
    for (const TextNode& entry : title.children) {
        if (entry.isList() && entry.children.size() >= 2 &&
            entry.children[0].isString() &&
            sameText(entry.children[0].scalar(), u"ru")) {
            return entry.children[1].scalar();
        }
    }
    return {};
}

TextNode inputFieldTitle(std::u16string_view title) {
    return listNode(
        {tokenNode(u"1"), tokenNode(u"1"), listNode({stringNode(u"ru"), stringNode(title)})});
}

/// A managed form loaded from `<uuid>.0` for attribute editing.
struct ExternalFormPayload {
    std::u16string uuid;
    Element* element = nullptr;
    TextNode root;
};

bool loadExternalForm(Document& document, std::u16string_view formName,
                      ExternalFormPayload* form, std::u16string* error) {
    const std::optional<std::u16string> uuid = formUuidByName(document, formName, error);
    if (!uuid.has_value()) {
        if (error == nullptr || error->empty()) {
            setError(error, u"Форма «" + std::u16string(formName) + u"» не найдена");
        }
        return false;
    }
    Element* payload = findElement(document.elements, *uuid + u".0");
    if (payload == nullptr) {
        setError(error, u"У формы «" + std::u16string(formName) + u"» нет элемента с описанием");
        return false;
    }
    const std::optional<std::u16string> text = decodeElement(payload->payload, error);
    if (!text.has_value()) {
        return false;
    }
    if (!parseDocumentText(*text, &form->root, error)) {
        return false;
    }
    form->uuid = *uuid;
    form->element = payload;
    return true;
}

/// `root.child(3)` — `[4,<count>,<record>…,<tail>]`.  The count bounds the
/// records; the tail is not fixed and is preserved untouched.
TextNode* formAttributesList(TextNode& root, std::u16string_view formName,
                             std::uint64_t* count, std::u16string* error) {
    TextNode* attributes = root.child(3);
    if (attributes == nullptr || !attributes->isList() || attributes->children.size() < 2 ||
        !attributes->children[1].isInteger()) {
        setError(error, u"В форме «" + std::u16string(formName) + u"» не найден список реквизитов");
        return nullptr;
    }
    const std::int64_t value = attributes->children[1].toInteger();
    if (value < 0 || static_cast<std::size_t>(value) + 2 > attributes->children.size()) {
        setError(error, u"В форме «" + std::u16string(formName) + u"» повреждён список реквизитов");
        return nullptr;
    }
    if (count != nullptr) {
        *count = static_cast<std::uint64_t>(value);
    }
    return attributes;
}

std::optional<ExternalFormAttributeInfo> externalFormAttributeInfo(const TextNode& record,
                                                                   std::u16string_view formUuid) {
    if (!record.isList() || record.children.size() < 6) {
        return std::nullopt;
    }
    const TextNode* name = record.child(3);
    const TextNode* pattern = record.child(5);
    if (name == nullptr || name->scalar().empty() || pattern == nullptr) {
        return std::nullopt;
    }
    ExternalFormAttributeInfo info;
    info.formUuid = std::u16string(formUuid);
    const std::int64_t id = formAttributeId(record);
    info.id = id >= 0 ? static_cast<std::uint32_t>(id) : 0;
    info.name = name->scalar();
    info.synonym = formAttributeSynonym(record);
    AttributePattern parsed;
    const bool knownPattern = readAttributePattern(*pattern, &parsed);
    if (knownPattern) {
        info.kind = parsed.kind;
        info.length = parsed.length;
        info.digits = parsed.digits;
        info.fraction = parsed.fraction;
        info.referenceTypes = std::move(parsed.referenceTypes);
    } else {
        info.kind = ExternalValueKind::Unknown;
    }
    info.typeText = externalValueTypeText(info.kind, info.length, info.digits, info.fraction);
    info.typePattern = serializeText1C(*pattern);
    info.hasUnknownBranches = !knownPattern || hasUnknownFormAttributeBranches(*pattern);
    info.isMain = formAttributeIsMain(record);
    return info;
}

bool formReferenceNameToken(const TextNode& node) {
    if (!node.isScalar()) {
        return false;
    }
    const std::u16string value = node.scalar();
    if (value.empty()) {
        return false;
    }
    const char16_t first = value[0];
    if ((first >= u'0' && first <= u'9') || first == u'-' || node.isGuid()) {
        return false;
    }
    return value != u"Pattern" && value != u"S" && value != u"#" && value != u"B" &&
           value != u"N" && value != u"D" && value != u"U" && value != u"G" &&
           value != u"L" && value != u"T" && value != u"F" && value != u"P";
}

std::u16string formReferenceItemName(const TextNode& node) {
    for (std::size_t i = 2; i < node.children.size(); ++i) {
        if (formReferenceNameToken(node.children[i])) {
            return node.children[i].scalar();
        }
    }
    return {};
}

bool isFormReferenceItemNode(const TextNode& node) {
    return node.isList() && node.children.size() >= 2 && node.children[0].isInteger() &&
           node.children[1].isList() && node.children[1].children.size() == 2 &&
           node.children[1].children[0].isInteger() &&
           node.children[1].children[1].isGuid();
}

void addExternalReference(std::vector<ExternalReferenceInfo>* references,
                          std::u16string form, std::u16string item) {
    if (references == nullptr) {
        return;
    }
    if (item.empty()) {
        item = u"(путь данных)";
    }
    for (const ExternalReferenceInfo& existing : *references) {
        if (sameText(existing.form, form) && sameText(existing.item, item)) {
            return;
        }
    }
    references->push_back(ExternalReferenceInfo{std::move(form), std::move(item)});
}

std::u16string externalReferenceSummary(const std::vector<ExternalReferenceInfo>& references) {
    constexpr std::size_t kLimit = 12;
    std::u16string result;
    const std::size_t shown = references.size() < kLimit ? references.size() : kLimit;
    for (std::size_t i = 0; i < shown; ++i) {
        if (!result.empty()) {
            result += u"; ";
        }
        if (!references[i].form.empty()) {
            result += u"форма «" + references[i].form + u"»: ";
        }
        result += u"«" + references[i].item + u"»";
    }
    if (references.size() > shown) {
        result += u"; и ещё " + numberText(references.size() - shown);
    }
    return result;
}

void setExternalReferenceError(std::u16string* error, std::u16string_view subject,
                               const std::vector<ExternalReferenceInfo>& references) {
    setError(error, std::u16string(subject) + u" используется: " +
                        externalReferenceSummary(references) + u". Удаление отменено.");
}

bool nodeContainsAnyGuid(const TextNode& node, const std::vector<std::u16string>& guids) {
    if (!node.isList()) {
        if (!node.isGuid()) {
            return false;
        }
        const std::u16string guid = node.normalizedGuid();
        for (const std::u16string& target : guids) {
            if (sameText(guid, target)) {
                return true;
            }
        }
        return false;
    }
    for (const TextNode& child : node.children) {
        if (nodeContainsAnyGuid(child, guids)) {
            return true;
        }
    }
    return false;
}

bool pathNodeContainsAnyGuid(const TextNode& node, const std::vector<std::u16string>& guids) {
    if (!node.isList() || node.children.empty() || !node.children[0].isInteger()) {
        return false;
    }
    const std::int64_t kind = node.children[0].toInteger();
    if (kind < 2 || kind > 5) {
        return false;
    }
    for (const TextNode& child : node.children) {
        if (!child.isList() || child.children.size() != 2 ||
            !child.children[0].isInteger() || child.children[0].toInteger() != 0 ||
            !child.children[1].isGuid()) {
            continue;
        }
        const std::u16string guid = child.children[1].normalizedGuid();
        for (const std::u16string& target : guids) {
            if (sameText(guid, target)) {
                return true;
            }
        }
    }
    return false;
}

void clearGuidPathsInForm(TextNode& node, const std::vector<std::u16string>& guids,
                          const std::u16string& parentPath, const std::u16string& formName,
                          bool clear, bool* changed,
                          std::vector<ExternalReferenceInfo>* references) {
    std::u16string path = parentPath;
    if (isFormReferenceItemNode(node)) {
        const std::u16string itemName = formReferenceItemName(node);
        if (!itemName.empty()) {
            path = parentPath.empty() ? itemName : parentPath + u"/" + itemName;
        }
    }
    if (pathNodeContainsAnyGuid(node, guids)) {
        addExternalReference(references, formName, path);
        if (clear) {
            node = listNode({tokenNode(u"0")});
            if (changed != nullptr) {
                *changed = true;
            }
            return;
        }
    }
    for (TextNode& child : node.children) {
        clearGuidPathsInForm(child, guids, path, formName, clear, changed, references);
    }
}

void clearFormAttributePaths(TextNode& node, std::uint64_t attributeId,
                             const std::u16string& parentPath, const std::u16string& formName,
                             bool clear, bool* changed,
                             std::vector<ExternalReferenceInfo>* references) {
    std::u16string path = parentPath;
    if (isFormReferenceItemNode(node)) {
        const std::u16string itemName = formReferenceItemName(node);
        if (!itemName.empty()) {
            path = parentPath.empty() ? itemName : parentPath + u"/" + itemName;
        }
    }
    bool referencesAttribute = false;
    if (node.isList() && node.children.size() == 2 && node.children[0].isInteger() &&
        node.children[0].toInteger() == 1 && node.children[1].isList() &&
        node.children[1].children.size() == 1 &&
        node.children[1].children[0].isInteger()) {
        referencesAttribute = node.children[1].children[0].toInteger() ==
                              static_cast<std::int64_t>(attributeId);
    } else if (node.isList() && node.children.size() == 3 && node.children[0].isInteger() &&
               node.children[0].toInteger() == 2 && node.children[1].isList() &&
               node.children[1].children.size() == 1 &&
               node.children[1].children[0].isInteger()) {
        referencesAttribute = node.children[1].children[0].toInteger() ==
                                  static_cast<std::int64_t>(attributeId) &&
                              node.children[2].isList() &&
                              node.children[2].children.size() == 1 &&
                              node.children[2].children[0].isInteger();
    }
    if (referencesAttribute) {
        addExternalReference(references, formName, path);
        if (clear) {
            node = listNode({tokenNode(u"0")});
            if (changed != nullptr) {
                *changed = true;
            }
            return;
        }
    }
    for (TextNode& child : node.children) {
        clearFormAttributePaths(child, attributeId, path, formName, clear, changed, references);
    }
}

struct ExternalFormReferencePayload {
    std::u16string name;
    Element* element = nullptr;
};

void collectExternalFormReferencePayloads(
    Document& document, std::vector<ExternalFormReferencePayload>* forms) {
    forms->clear();
    TextNode* collection = findCollection(document.wrapper, formCollectionGuid(document.kind));
    if (collection == nullptr) {
        return;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        const std::u16string uuid = collection->children[i].scalar();
        Element* payload = findElement(document.elements, uuid + u".0");
        if (payload == nullptr) {
            continue;
        }
        std::u16string name = uuid;
        if (Element* descriptorElement = findElement(document.elements, uuid)) {
            TextNode descriptorNode;
            if (formDescriptorFromElement(*descriptorElement, uuid, &descriptorNode, nullptr)) {
                TextNode* descriptor = findDescriptor(descriptorNode, uuid);
                if (descriptor != nullptr && descriptor->children.size() > 2) {
                    const std::u16string descriptorName = descriptor->children[2].scalar();
                    if (!descriptorName.empty()) {
                        name = descriptorName;
                    }
                }
            }
        }
        forms->push_back(ExternalFormReferencePayload{std::move(name), payload});
    }
}

bool clearCopyInfoReferences(TextNode& copyRoot, const std::vector<std::u16string>& guids) {
    bool changed = false;
    TextNode& metadata = copyRoot.children[1];
    TextNode& roots = copyRoot.children[2];
    TextNode& paths = copyRoot.children[3];
    const auto prune = [&](TextNode& list, const std::function<bool(const TextNode&)>& remove) {
        if (list.children.empty()) {
            return;
        }
        const std::size_t oldSize = list.children.size();
        list.children.erase(
            std::remove_if(list.children.begin() + 1, list.children.end(), remove),
            list.children.end());
        if (list.children.size() != oldSize) {
            list.children[0] = tokenNode(list.children.size() - 1);
            changed = true;
        }
    };

    std::vector<std::u16string> removedContexts;
    for (std::size_t i = 1; i < roots.children.size(); ++i) {
        const TextNode& entry = roots.children[i];
        if (nodeContainsAnyGuid(entry, guids) && entry.isList() &&
            !entry.children.empty() && entry.children[0].isGuid()) {
            removedContexts.push_back(entry.children[0].normalizedGuid());
        }
    }
    prune(metadata, [&](const TextNode& entry) { return nodeContainsAnyGuid(entry, guids); });
    prune(roots, [&](const TextNode& entry) { return nodeContainsAnyGuid(entry, guids); });
    std::vector<std::u16string> vanishedContexts;
    for (const std::u16string& context : removedContexts) {
        bool stillUsed = false;
        for (std::size_t i = 1; i < roots.children.size(); ++i) {
            const TextNode& entry = roots.children[i];
            if (entry.isList() && !entry.children.empty() && entry.children[0].isGuid() &&
                sameText(entry.children[0].normalizedGuid(), context)) {
                stillUsed = true;
                break;
            }
        }
        if (!stillUsed) {
            vanishedContexts.push_back(context);
        }
    }
    prune(paths, [&](const TextNode& entry) {
        if (nodeContainsAnyGuid(entry, guids)) {
            return true;
        }
        if (!entry.isList() || entry.children.size() < 2 || !entry.children[1].isGuid()) {
            return false;
        }
        const std::u16string context = entry.children[1].normalizedGuid();
        for (const std::u16string& gone : vanishedContexts) {
            if (sameText(context, gone)) {
                return true;
            }
        }
        return false;
    });
    return changed;
}

bool reconcileExternalGuidReferences(Document& document,
                                     const std::vector<std::u16string>& guids,
                                     std::u16string_view subject, bool clear,
                                     std::vector<ExternalReferenceInfo>* references,
                                     std::u16string* error) {
    if (references != nullptr) {
        references->clear();
    }
    if (guids.empty()) {
        return true;
    }
    std::vector<ExternalReferenceInfo> collected;
    std::vector<ExternalReferenceInfo>* found = references != nullptr ? references : &collected;
    bool leftovers = false;
    bool changedAny = false;

    std::vector<ExternalFormReferencePayload> forms;
    collectExternalFormReferencePayloads(document, &forms);
    for (ExternalFormReferencePayload& form : forms) {
        std::u16string ignored;
        const std::optional<std::u16string> text =
            decodeElement(form.element->payload, &ignored);
        if (!text.has_value()) {
            continue;
        }
        TextNode root;
        if (!parseDocumentText(*text, &root, &ignored)) {
            continue;
        }
        bool changed = false;
        clearGuidPathsInForm(root, guids, u"", form.name, clear, &changed, found);
        if (changed) {
            form.element->payload = textBytes(serializeText1C(root));
            changedAny = true;
        }
        if (clear && nodeContainsAnyGuid(root, guids)) {
            addExternalReference(found, form.name, u"(прочие данные формы)");
            leftovers = true;
        }
    }

    Element* copyInfoElement = findElement(document.elements, u"copyinfo");
    if (copyInfoElement != nullptr) {
        std::u16string copyError;
        const std::optional<std::u16string> copyText =
            decodeElement(copyInfoElement->payload, &copyError);
        TextNode copyRoot;
        if (!copyText.has_value() || !parseDocumentText(*copyText, &copyRoot, &copyError)) {
            setError(error, u"Не удалось разобрать copyinfo: " + copyError);
            return false;
        }
        if (!copyRoot.isList() || copyRoot.children.size() < 4 ||
            copyRoot.children[0].scalar() != u"4" || !copyRoot.children[1].isList() ||
            !copyRoot.children[2].isList() || !copyRoot.children[3].isList()) {
            setError(error, u"Элемент copyinfo имеет неожиданный формат");
            return false;
        }
        const bool hadReferences = nodeContainsAnyGuid(copyRoot, guids);
        if (hadReferences) {
            addExternalReference(found, u"", u"copyinfo");
        }
        if (clear && hadReferences) {
            if (clearCopyInfoReferences(copyRoot, guids)) {
                copyInfoElement->payload = textBytes(serializeText1C(copyRoot));
                changedAny = true;
            }
            if (nodeContainsAnyGuid(copyRoot, guids)) {
                leftovers = true;
            }
        }
    }

    if (!clear) {
        if (!found->empty()) {
            setExternalReferenceError(error, subject, *found);
            return false;
        }
        return true;
    }
    if (leftovers) {
        setError(error, u"Не удалось полностью очистить ссылки: " +
                            externalReferenceSummary(*found));
        return false;
    }
    (void)changedAny;
    return true;
}

bool reconcileExternalFormAttributeReferences(
    ExternalFormPayload& form, std::u16string_view formName, std::uint64_t attributeId,
    std::u16string_view subject, bool clear,
    std::vector<ExternalReferenceInfo>* references, std::u16string* error) {
    if (references != nullptr) {
        references->clear();
    }
    std::vector<ExternalReferenceInfo> collected;
    std::vector<ExternalReferenceInfo>* found = references != nullptr ? references : &collected;
    bool changed = false;
    clearFormAttributePaths(form.root, attributeId, u"", std::u16string(formName), clear,
                            &changed, found);
    if (clear && changed) {
        form.element->payload = textBytes(serializeText1C(form.root));
    }
    if (!clear) {
        if (!found->empty()) {
            setExternalReferenceError(error, subject, *found);
            return false;
        }
        return true;
    }
    // Rewriting every matching path to `{0}` must leave none behind.  Detect
    // unexpected path shapes instead of deleting an attribute they still name.
    bool leftovers = false;
    std::vector<ExternalReferenceInfo> ignored;
    clearFormAttributePaths(form.root, attributeId, u"", std::u16string(formName), false,
                            &leftovers, &ignored);
    if (!ignored.empty()) {
        setError(error, u"Не удалось полностью очистить ссылки: " +
                            externalReferenceSummary(ignored));
        return false;
    }
    return true;
}

} // namespace

bool addExternalFormAttribute(const std::filesystem::path& path,
                              const ExternalFormAttributeDraft& draft,
                              ExternalFormAttributeInfo* result, std::u16string* error) {
    if (result != nullptr) {
        *result = ExternalFormAttributeInfo{};
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::u16string formName = v8::base::trim(draft.form);
    if (formName.empty()) {
        setError(error, u"Не указано имя формы");
        return false;
    }
    const std::u16string name = v8::base::trim(draft.name);
    if (!checkIdentifier(name, u"реквизита формы", error)) {
        return false;
    }
    if (!checkWritableValueKind(draft.kind, error)) {
        return false;
    }
    if (draft.kind == ExternalValueKind::Number &&
        (draft.digits == 0 || draft.fraction > draft.digits)) {
        setError(error, u"Недопустимая разрядность числа");
        return false;
    }
    std::vector<std::u16string> referenceTypes;
    if (!normalizeReferenceTypes(draft.referenceTypes, &referenceTypes, error)) {
        return false;
    }
    if (draft.kind == ExternalValueKind::Reference && referenceTypes.empty()) {
        setError(error, u"Для ссылочного реквизита укажите GUID хотя бы одного типа ссылки");
        return false;
    }
    ExternalFormPayload form;
    if (!loadExternalForm(document, formName, &form, error)) {
        return false;
    }
    std::uint64_t count = 0;
    TextNode* attributes = formAttributesList(form.root, formName, &count, error);
    if (attributes == nullptr) {
        return false;
    }
    std::uint64_t nextId = 1;
    for (std::uint64_t i = 0; i < count; ++i) {
        const TextNode& record = attributes->children[static_cast<std::size_t>(i) + 2];
        if (!record.isList()) {
            continue;
        }
        const TextNode* recordName = record.child(3);
        if (recordName != nullptr && sameText(recordName->scalar(), name)) {
            setError(error, u"Реквизит формы «" + name + u"» уже есть");
            return false;
        }
        const std::int64_t id = formAttributeId(record);
        if (id >= 0 && static_cast<std::uint64_t>(id) >= nextId) {
            nextId = static_cast<std::uint64_t>(id) + 1;
        }
    }

    ExternalFormAttributeDraft normalized = draft;
    normalized.name = name;
    normalized.referenceTypes = referenceTypes;
    TextNode newRecord = formAttributeRecord(nextId, normalized);
    const std::u16string newPattern = serializeText1C(*newRecord.child(5));
    attributes->children.insert(
        attributes->children.begin() + static_cast<std::ptrdiff_t>(count + 2),
        std::move(newRecord));
    attributes->children[1] = tokenNode(static_cast<std::uint64_t>(count + 1));
    form.element->payload = textBytes(serializeText1C(form.root));
    if (!saveDocument(document, error)) {
        return false;
    }
    if (result != nullptr) {
        result->formUuid = form.uuid;
        result->id = static_cast<std::uint32_t>(nextId);
        result->name = name;
        result->synonym = draft.synonym;
        result->kind = draft.kind;
        result->length = draft.length;
        result->digits = draft.digits;
        result->fraction = draft.fraction;
        result->referenceTypes = referenceTypes;
        result->typeText =
            externalValueTypeText(draft.kind, draft.length, draft.digits, draft.fraction);
        result->typePattern = newPattern;
    }
    return true;
}

bool updateExternalFormAttribute(const std::filesystem::path& path,
                                 const ExternalFormAttributeUpdate& update,
                                 ExternalFormAttributeInfo* result, std::u16string* error) {
    if (result != nullptr) {
        *result = ExternalFormAttributeInfo{};
    }
    const std::u16string formName = v8::base::trim(update.form);
    const std::u16string name = v8::base::trim(update.name);
    if (formName.empty()) {
        setError(error, u"Не указано имя формы");
        return false;
    }
    if (name.empty()) {
        setError(error, u"Не указано имя реквизита формы");
        return false;
    }
    if (!update.newName.has_value() && !update.synonym.has_value() &&
        !update.kind.has_value() && !update.length.has_value() && !update.digits.has_value() &&
        !update.fraction.has_value() && !update.referenceTypes.has_value()) {
        setError(error, u"Не указано, что менять у реквизита формы");
        return false;
    }
    if (update.kind.has_value() && !checkWritableValueKind(*update.kind, error)) {
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    ExternalFormPayload form;
    if (!loadExternalForm(document, formName, &form, error)) {
        return false;
    }
    std::uint64_t count = 0;
    TextNode* attributes = formAttributesList(form.root, formName, &count, error);
    if (attributes == nullptr) {
        return false;
    }
    TextNode* record = nullptr;
    for (std::uint64_t i = 0; i < count; ++i) {
        TextNode& candidate = attributes->children[static_cast<std::size_t>(i) + 2];
        if (!candidate.isList()) {
            continue;
        }
        const TextNode* candidateName = candidate.child(3);
        if (candidateName != nullptr && sameText(candidateName->scalar(), name)) {
            record = &candidate;
            break;
        }
    }
    if (record == nullptr) {
        setError(error, u"Реквизит формы «" + name + u"» не найден");
        return false;
    }
    const std::optional<ExternalFormAttributeInfo> before =
        externalFormAttributeInfo(*record, form.uuid);
    if (!before.has_value()) {
        setError(error, u"Реквизит формы «" + name + u"» имеет неподдерживаемый тип");
        return false;
    }
    const bool typeFieldsGiven =
        update.kind.has_value() || update.length.has_value() || update.digits.has_value() ||
        update.fraction.has_value() || update.referenceTypes.has_value();
    if (before->kind == ExternalValueKind::Unknown && typeFieldsGiven) {
        setError(error, u"Тип реквизита формы «" + name +
                            u"» не распознан; изменить шаблон типа нельзя, доступны только "
                            u"имя и синоним");
        return false;
    }
    ExternalFormAttributeInfo next = *before;
    if (update.newName.has_value()) {
        const std::u16string newName = v8::base::trim(*update.newName);
        if (!checkIdentifier(newName, u"реквизита формы", error)) {
            return false;
        }
        for (std::uint64_t i = 0; i < count; ++i) {
            TextNode& candidate = attributes->children[static_cast<std::size_t>(i) + 2];
            if (&candidate == record || !candidate.isList()) {
                continue;
            }
            const TextNode* candidateName = candidate.child(3);
            if (candidateName != nullptr && sameText(candidateName->scalar(), newName)) {
                setError(error, u"Реквизит формы «" + newName + u"» уже есть");
                return false;
            }
        }
        next.name = newName;
    }
    if (update.synonym.has_value()) {
        next.synonym = *update.synonym;
    }
    bool patternChanged = false;
    if (update.kind.has_value()) {
        next.kind = *update.kind;
        patternChanged = true;
    }
    if (update.length.has_value()) {
        next.length = *update.length;
        patternChanged = true;
    }
    if (update.digits.has_value()) {
        next.digits = *update.digits;
        patternChanged = true;
    }
    if (update.fraction.has_value()) {
        next.fraction = *update.fraction;
        patternChanged = true;
    }
    if (update.referenceTypes.has_value()) {
        std::vector<std::u16string> normalized;
        if (!normalizeReferenceTypes(*update.referenceTypes, &normalized, error)) {
            return false;
        }
        next.referenceTypes = std::move(normalized);
        patternChanged = true;
    } else if (update.kind.has_value() && next.kind != ExternalValueKind::Reference &&
               before->kind == ExternalValueKind::Reference) {
        next.referenceTypes.clear();
    }
    std::size_t promotion = kNoFormAttributeBranch;
    if (patternChanged && before->kind != next.kind) {
        const TextNode* originalPattern = record->child(5);
        if (originalPattern != nullptr) {
            promotion = formAttributePromotionalBranch(*originalPattern, next.kind);
            AttributePattern branch;
            if (promotion != kNoFormAttributeBranch &&
                readAttributePatternBranch(originalPattern->children[promotion], &branch)) {
                if (!update.length.has_value()) {
                    next.length = branch.length;
                }
                if (!update.digits.has_value()) {
                    next.digits = branch.digits;
                }
                if (!update.fraction.has_value()) {
                    next.fraction = branch.fraction;
                }
            }
        }
    }
    if (next.kind == ExternalValueKind::Reference && next.referenceTypes.empty()) {
        setError(error, u"Для ссылочного реквизита укажите GUID хотя бы одного типа ссылки");
        return false;
    }
    if (next.kind == ExternalValueKind::Number &&
        (next.digits == 0 || next.fraction > next.digits)) {
        setError(error, u"Недопустимая разрядность числа");
        return false;
    }
    record->children[3] = stringNode(next.name);
    if (update.synonym.has_value()) {
        setFormAttributeTitle(record->children[4], next.synonym);
    }
    if (patternChanged) {
        const TextNode* originalPattern = record->child(5);
        if (originalPattern == nullptr) {
            setError(error, u"У реквизита формы «" + name + u"» нет шаблона типа");
            return false;
        }
        TextNode rebuilt =
            formAttributePatternAfterTypeChange(*originalPattern, next.kind, next.length,
                                                next.digits, next.fraction,
                                                next.referenceTypes, promotion);
        record->children[5] = std::move(rebuilt);
    }
    form.element->payload = textBytes(serializeText1C(form.root));
    if (!saveDocument(document, error)) {
        return false;
    }
    if (const std::optional<ExternalFormAttributeInfo> refreshed =
            externalFormAttributeInfo(*record, form.uuid)) {
        next.typePattern = refreshed->typePattern;
        next.hasUnknownBranches = refreshed->hasUnknownBranches;
    }
    next.formUuid = form.uuid;
    next.typeText = externalValueTypeText(next.kind, next.length, next.digits, next.fraction);
    if (result != nullptr) {
        *result = std::move(next);
    }
    return true;
}

bool setExternalFormAttributeUseAlways(const std::filesystem::path& path,
                                       std::u16string_view formNameIn,
                                       std::u16string_view attributeNameIn,
                                       std::u16string_view columnNameIn,
                                       bool useAlways, std::u16string* error) {
    const std::u16string formName = v8::base::trim(formNameIn);
    const std::u16string attributeName = v8::base::trim(attributeNameIn);
    const std::u16string columnName = v8::base::trim(columnNameIn);
    if (formName.empty()) {
        setError(error, u"Не указано имя формы");
        return false;
    }
    if (attributeName.empty()) {
        setError(error, u"Не указано имя реквизита формы");
        return false;
    }
    if (columnName.empty()) {
        setError(error, u"Не указано имя колонки реквизита формы");
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    ExternalFormPayload form;
    if (!loadExternalForm(document, formName, &form, error)) {
        return false;
    }
    std::uint64_t count = 0;
    TextNode* attributes = formAttributesList(form.root, formName, &count, error);
    if (attributes == nullptr) {
        return false;
    }
    TextNode* record = nullptr;
    for (std::uint64_t i = 0; i < count; ++i) {
        TextNode& candidate = attributes->children[static_cast<std::size_t>(i) + 2];
        if (!candidate.isList()) {
            continue;
        }
        const TextNode* name = candidate.child(3);
        if (name != nullptr && sameText(name->scalar(), attributeName)) {
            record = &candidate;
            break;
        }
    }
    if (record == nullptr) {
        setError(error, u"Реквизит формы «" + attributeName + u"» не найден");
        return false;
    }
    const TextNode* columnCountNode = record->child(13);
    if (columnCountNode == nullptr || !columnCountNode->isInteger() ||
        columnCountNode->toInteger() <= 0) {
        setError(error, u"Реквизит формы «" + attributeName + u"» не является таблицей значений");
        return false;
    }
    const std::int64_t columnCount = columnCountNode->toInteger();
    if (columnCount > 4096 ||
        record->children.size() < 14 + static_cast<std::size_t>(columnCount)) {
        setError(error, u"У реквизита формы «" + attributeName + u"» повреждён список колонок");
        return false;
    }
    std::uint64_t columnId = 0;
    bool columnFound = false;
    for (std::int64_t i = 0; i < columnCount; ++i) {
        const TextNode& column =
            record->children[14 + static_cast<std::size_t>(i)];
        const TextNode* name = column.isList() ? column.child(3) : nullptr;
        if (name == nullptr || !sameText(name->scalar(), columnName)) {
            continue;
        }
        const TextNode* id = column.child(1);
        if (!column.isList() || id == nullptr || !id->isInteger() || id->toInteger() < 0) {
            setError(error, u"У колонки «" + columnName + u"» реквизита формы «" +
                                attributeName + u"» не прочитан номер");
            return false;
        }
        columnId = static_cast<std::uint64_t>(id->toInteger());
        columnFound = true;
        break;
    }
    if (!columnFound) {
        setError(error, u"Колонка «" + columnName + u"» реквизита формы «" + attributeName +
                            u"» не найдена");
        return false;
    }
    TextNode* useAlwaysList = record->child(8);
    if (useAlwaysList == nullptr || !useAlwaysList->isList() ||
        useAlwaysList->children.size() < 2 || !useAlwaysList->children[1].isInteger()) {
        setError(error, u"У реквизита формы «" + attributeName +
                            u"» нет списка «Использовать всегда»");
        return false;
    }
    const std::int64_t storedCount = useAlwaysList->children[1].toInteger();
    if (storedCount < 0 || storedCount > 4096 ||
        useAlwaysList->children.size() !=
            2 + static_cast<std::size_t>(storedCount)) {
        setError(error, u"Список «Использовать всегда» реквизита формы «" + attributeName +
                            u"» имеет неизвестный формат");
        return false;
    }
    const auto isColumnReference = [columnId](const TextNode& reference) {
        if (!reference.isList() || reference.children.size() != 2) {
            return false;
        }
        const TextNode* kind = reference.child(0);
        const TextNode* segment = reference.child(1);
        return kind != nullptr && kind->isInteger() && kind->toInteger() == 1 &&
               segment != nullptr && segment->isList() && segment->children.size() == 1 &&
               segment->children[0].isInteger() &&
               static_cast<std::uint64_t>(segment->children[0].toInteger()) == columnId;
    };
    bool matching = false;
    for (std::size_t i = 2; i < useAlwaysList->children.size(); ++i) {
        if (isColumnReference(useAlwaysList->children[i])) {
            matching = true;
            break;
        }
    }
    if (matching == useAlways) {
        return true;
    }
    if (useAlways) {
        useAlwaysList->children.push_back(listNode(
            {tokenNode(1), listNode({tokenNode(columnId)})}));
    } else {
        for (std::size_t i = 2; i < useAlwaysList->children.size();) {
            if (isColumnReference(useAlwaysList->children[i])) {
                useAlwaysList->children.erase(
                    useAlwaysList->children.begin() +
                    static_cast<std::ptrdiff_t>(i));
            } else {
                ++i;
            }
        }
    }
    useAlwaysList->children[1] =
        tokenNode(static_cast<std::uint64_t>(useAlwaysList->children.size() - 2));
    form.element->payload = textBytes(serializeText1C(form.root));
    return saveDocument(document, error);
}

bool removeExternalFormAttribute(const std::filesystem::path& path, std::u16string_view formNameIn,
                                 std::u16string_view nameIn, std::u16string* error) {
    return removeExternalFormAttribute(path, formNameIn, nameIn, ExternalRemoveOptions{}, error);
}

bool removeExternalFormAttribute(const std::filesystem::path& path, std::u16string_view formNameIn,
                                 std::u16string_view nameIn, const ExternalRemoveOptions& options,
                                 std::u16string* error) {
    if (options.references != nullptr) {
        options.references->clear();
    }
    const std::u16string formName = v8::base::trim(formNameIn);
    const std::u16string name = v8::base::trim(nameIn);
    if (formName.empty()) {
        setError(error, u"Не указано имя формы");
        return false;
    }
    if (name.empty()) {
        setError(error, u"Не указано имя реквизита формы");
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    ExternalFormPayload form;
    if (!loadExternalForm(document, formName, &form, error)) {
        return false;
    }
    std::uint64_t count = 0;
    TextNode* attributes = formAttributesList(form.root, formName, &count, error);
    if (attributes == nullptr) {
        return false;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        TextNode& record = attributes->children[static_cast<std::size_t>(i) + 2];
        if (!record.isList()) {
            continue;
        }
        const TextNode* recordName = record.child(3);
        if (recordName != nullptr && sameText(recordName->scalar(), name)) {
            if (formAttributeIsMain(record)) {
                setError(error, u"Главный реквизит формы «" + name + u"» удалить нельзя");
                return false;
            }
            const std::int64_t id = formAttributeId(record);
            if (id < 0) {
                setError(error, u"Не удалось определить номер реквизита формы «" + name + u"»");
                return false;
            }
            if (!reconcileExternalFormAttributeReferences(
                    form, formName, static_cast<std::uint64_t>(id),
                    u"Реквизит формы «" + name + u"»", options.clearReferences,
                    options.references, error)) {
                return false;
            }
            attributes->children.erase(attributes->children.begin() +
                                       static_cast<std::ptrdiff_t>(i + 2));
            attributes->children[1] = tokenNode(count - 1);
            form.element->payload = textBytes(serializeText1C(form.root));
            return saveDocument(document, error);
        }
    }
    setError(error, u"Реквизит формы «" + name + u"» не найден");
    return false;
}

bool readExternalFormAttributes(const std::filesystem::path& path, std::u16string_view formNameIn,
                                std::vector<ExternalFormAttributeInfo>* result,
                                std::u16string* error) {
    if (result != nullptr) {
        result->clear();
    }
    const std::u16string formName = v8::base::trim(formNameIn);
    if (formName.empty()) {
        setError(error, u"Не указано имя формы");
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    ExternalFormPayload form;
    if (!loadExternalForm(document, formName, &form, error)) {
        return false;
    }
    std::uint64_t count = 0;
    TextNode* attributes = formAttributesList(form.root, formName, &count, error);
    if (attributes == nullptr) {
        return false;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        const TextNode& record = attributes->children[static_cast<std::size_t>(i) + 2];
        if (std::optional<ExternalFormAttributeInfo> info =
                externalFormAttributeInfo(record, form.uuid)) {
            if (result != nullptr) {
                result->push_back(std::move(*info));
            }
        }
    }
    return true;
}

namespace {

bool updateExternalFieldCopyInfo(Document& document, const TextNode& root,
                                 const ExternalObjectInfo& objectInfo,
                                 std::u16string_view formUuid,
                                 std::u16string_view formName,
                                 const ExternalAttributeInfo& attribute,
                                 const ExternalTabularSectionInfo* section,
                                 std::u16string* error);

} // namespace

bool addExternalFormField(const std::filesystem::path& path,
                          const ExternalFormFieldDraft& draft,
                          ExternalFormFieldInfo* result, std::u16string* error) {
    if (result != nullptr) {
        *result = ExternalFormFieldInfo{};
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::u16string formName = v8::base::trim(draft.form);
    std::u16string attributeName = v8::base::trim(draft.attribute);
    const std::u16string tabularName = v8::base::trim(draft.tabular);
    if (formName.empty()) {
        setError(error, u"Не указано имя формы");
        return false;
    }
    if (attributeName.empty()) {
        setError(error, u"Не указан реквизит для поля ввода");
        return false;
    }
    if (draft.source == ExternalFormFieldSource::TabularColumn && tabularName.empty()) {
        setError(error, u"Не указана табличная часть для колонки поля ввода");
        return false;
    }
    const std::optional<std::u16string> uuid = formUuidByName(document, formName, error);
    if (!uuid.has_value()) {
        if (error == nullptr || error->empty()) {
            setError(error, u"Форма «" + formName + u"» не найдена");
        }
        return false;
    }
    Element* payload = findElement(document.elements, *uuid + u".0");
    if (payload == nullptr) {
        setError(error, u"У формы «" + formName + u"» нет элемента с описанием");
        return false;
    }
    const std::optional<std::u16string> text = decodeElement(payload->payload, error);
    if (!text.has_value()) {
        return false;
    }
    TextNode root;
    if (!parseDocumentText(*text, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }

    std::int64_t attributeId = -1;
    std::u16string attributeSynonym;
    TextNode valuePath;
    ExternalObjectInfo objectInfo;
    const ExternalAttributeInfo* selectedAttribute = nullptr;
    const ExternalTabularSectionInfo* selectedSection = nullptr;
    if (draft.source == ExternalFormFieldSource::FormAttribute) {
        TextNode* attributes = root.child(3);
        if (attributes == nullptr || !attributes->isList() || attributes->children.size() < 2 ||
            !attributes->children[1].isInteger()) {
            setError(error, u"В форме «" + formName + u"» не найден список реквизитов");
            return false;
        }
        const std::int64_t attributeCount = attributes->children[1].toInteger();
        if (attributeCount < 0 ||
            static_cast<std::size_t>(attributeCount) + 2 > attributes->children.size()) {
            setError(error, u"В форме «" + formName + u"» повреждён список реквизитов");
            return false;
        }
        for (std::int64_t i = 0; i < attributeCount; ++i) {
            const TextNode& record = attributes->children[static_cast<std::size_t>(i) + 2];
            if (!record.isList() || record.children.size() <= 3) {
                continue;
            }
            if (sameText(record.children[3].scalar(), attributeName)) {
                attributeId = formAttributeId(record);
                attributeSynonym = formAttributeSynonym(record);
                break;
            }
        }
        if (attributeId <= 0) {
            setError(error, u"Реквизит формы «" + attributeName + u"» не найден");
            return false;
        }
        valuePath = listNode({tokenNode(u"1"),
                              listNode({tokenNode(static_cast<std::uint64_t>(attributeId))})});
    } else {
        if (!readExternalObject(path, &objectInfo, error)) {
            return false;
        }
        if (draft.source == ExternalFormFieldSource::ObjectAttribute) {
            const ExternalAttributeInfo* attribute = nullptr;
            for (const ExternalAttributeInfo& candidate : objectInfo.attributes) {
                if (sameText(candidate.name, attributeName)) {
                    attribute = &candidate;
                    break;
                }
            }
            if (attribute == nullptr) {
                setError(error, u"Реквизит «" + attributeName + u"» не найден у объекта");
                return false;
            }
            attributeName = attribute->name;
            attributeSynonym = attribute->synonym;
            selectedAttribute = attribute;
            valuePath = listNode({tokenNode(u"2"), listNode({tokenNode(u"1")}),
                                  listNode({tokenNode(u"0"), tokenNode(attribute->uuid)})});
        } else {
            const ExternalTabularSectionInfo* section = nullptr;
            for (const ExternalTabularSectionInfo& candidate : objectInfo.tabularSections) {
                if (sameText(candidate.name, tabularName)) {
                    section = &candidate;
                    break;
                }
            }
            if (section == nullptr) {
                setError(error, u"Табличная часть «" + tabularName + u"» не найдена");
                return false;
            }
            const ExternalAttributeInfo* column = nullptr;
            for (const ExternalAttributeInfo& candidate : section->attributes) {
                if (sameText(candidate.name, attributeName)) {
                    column = &candidate;
                    break;
                }
            }
            if (column == nullptr) {
                setError(error, u"Колонка «" + attributeName + u"» не найдена в табличной части «" +
                                    section->name + u"»");
                return false;
            }
            attributeName = column->name;
            attributeSynonym = column->synonym;
            selectedAttribute = column;
            selectedSection = section;
            valuePath = listNode({tokenNode(u"3"), listNode({tokenNode(u"1")}),
                                  listNode({tokenNode(u"0"), tokenNode(section->uuid)}),
                                  listNode({tokenNode(u"0"), tokenNode(column->uuid)})});
        }
    }

    std::u16string fieldName = v8::base::trim(draft.name);
    if (fieldName.empty()) {
        const std::u16string base = u"Поле" + attributeName;
        fieldName = base;
        std::uint64_t suffix = 2;
        while (findFormItemByName(*header, fieldName) != nullptr) {
            fieldName = base + numberText(suffix++);
        }
    } else if (findFormItemByName(*header, fieldName) != nullptr) {
        setError(error, u"Элемент формы «" + fieldName + u"» уже есть");
        return false;
    }
    if (!checkIdentifier(fieldName, u"поля формы", error)) {
        return false;
    }

    TextNode templateRoot;
    if (!parseDocumentText(v8::base::fromUtf8(detail::kInputFieldTemplate), &templateRoot,
                           error)) {
        return false;
    }
    if (!isFormItemNode(templateRoot) || templateRoot.children.size() <= 52 ||
        templateRoot.children[0].scalar() != u"37" ||
        templateRoot.children[5].scalar() != u"2") {
        setError(error, u"В платформенном шаблоне нет поля ввода");
        return false;
    }
    TextNode field = templateRoot;
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::uint64_t fieldId = static_cast<std::uint64_t>(maximumId + 1);
    const std::uint64_t menuId = static_cast<std::uint64_t>(maximumId + 2);
    const std::uint64_t tooltipId = static_cast<std::uint64_t>(maximumId + 3);
    field.children[1].children[0] = tokenNode(fieldId);
    field.children[6] = stringNode(fieldName);
    const std::u16string requestedTitle = v8::base::trim(draft.title);
    const std::u16string title = !requestedTitle.empty()
                                     ? requestedTitle
                                     : (!attributeSynonym.empty() ? attributeSynonym
                                                                  : attributeName);
    field.children[9] = inputFieldTitle(title);
    field.children[42].children[1].children[0] = tokenNode(menuId);
    field.children[42].children[6] = stringNode(fieldName + u"КонтекстноеМеню");
    field.children[52].children[1].children[0] = tokenNode(tooltipId);
    field.children[52].children[6] = stringNode(fieldName + u"РасширеннаяПодсказка");
    field.children[11] = valuePath;

    const std::optional<std::size_t> group =
        external_form_detail::externalFormGroupIndex(*header, u"Основная");
    std::size_t scalarIndex = 0;
    if (!external_form_detail::externalFormTopLevelCountIndex(*header, &scalarIndex)) {
        setError(error, u"Не найдено место для счётчика полей");
        return false;
    }
    if (scalarIndex < 1 || scalarIndex >= header->children.size() ||
        !header->children[scalarIndex].isInteger()) {
        setError(error, u"Не найдено место для счётчика полей");
        return false;
    }
    const std::int64_t count = header->children[scalarIndex].toInteger();
    header->children[scalarIndex] =
        tokenNode(static_cast<std::uint64_t>(count + 1));
    // A form created by our template has the «Основная» group and the field is
    // placed right before it.  A platform-written form may have no such group
    // (for example «ЭлементыФормы» with pages); then the field goes to the end
    // of the top-level container, which is how the platform displays it too.
    const std::size_t topLevelEnd =
        scalarIndex + 1 + static_cast<std::size_t>(count) * 2;
    std::size_t insertAt = topLevelEnd;
    if (group.has_value() && *group >= 2 && *group - 1 < header->children.size() &&
        header->children[*group - 1].isGuid()) {
        insertAt = *group - 1;
    }
    header->children.insert(
        header->children.begin() + static_cast<std::ptrdiff_t>(insertAt),
        tokenNode(v8::base::fromUtf8(detail::kInputFieldCollection)));
    header->children.insert(header->children.begin() +
                                static_cast<std::ptrdiff_t>(insertAt + 1),
                            field);

    if (draft.source != ExternalFormFieldSource::FormAttribute) {
        if (selectedAttribute == nullptr ||
            !updateExternalFieldCopyInfo(document, root, objectInfo, *uuid, formName,
                                         *selectedAttribute, selectedSection, error)) {
            return false;
        }
    }

    payload->payload = textBytes(serializeText1C(root));
    if (!saveDocument(document, error)) {
        return false;
    }
    if (result != nullptr) {
        result->formUuid = *uuid;
        result->id = static_cast<std::uint32_t>(fieldId);
        result->name = fieldName;
        result->attribute = attributeName;
        result->title = title;
        result->source = draft.source;
        result->tabular = draft.source == ExternalFormFieldSource::TabularColumn ? tabularName
                                                                                   : std::u16string();
    }
    return true;
}

namespace {

bool isFormTableCode(const TextNode& node) {
    if (!node.isInteger()) {
        return false;
    }
    const std::int64_t code = node.toInteger();
    return code == 48 || code == 49 || code == 50 || code == 51 || code == 53 ||
           code == 54 || code == 55;
}

/// The first string after the item reference is the item name for every
/// element kind: index 6 for a field or group, index 5 for a table (which has
/// no field kind).  Item references are always `{id, classGuid}`.
std::optional<std::u16string> formItemName(const TextNode& node) {
    if (!node.isList() || node.children.size() < 7 || !node.children[0].isInteger() ||
        !node.children[1].isList() || node.children[1].children.size() < 2 ||
        !node.children[1].children[0].isInteger() ||
        !node.children[1].children[1].isGuid()) {
        return std::nullopt;
    }
    for (std::size_t i = 2; i < node.children.size() && i < 8; ++i) {
        if (node.children[i].isString()) {
            return node.children[i].scalar();
        }
    }
    return std::nullopt;
}

bool findAnyFormItemByName(const TextNode& node, std::u16string_view name) {
    if (const std::optional<std::u16string> itemName = formItemName(node);
        itemName.has_value() && sameText(*itemName, name)) {
        return true;
    }
    for (const TextNode& child : node.children) {
        if (findAnyFormItemByName(child, name)) {
            return true;
        }
    }
    return false;
}

std::optional<std::u16string> tableSectionGuid(const TextNode& table) {
    if (!table.isList() || table.children.size() <= 11 ||
        !isFormTableCode(table.children[0])) {
        return std::nullopt;
    }
    const TextNode& path = table.children[11];
    if (!path.isList() || path.children.size() < 3) {
        return std::nullopt;
    }
    const TextNode& leaf = path.children[2];
    if (leaf.isList() && leaf.children.size() >= 2 && leaf.children[0].isInteger() &&
        leaf.children[1].isGuid()) {
        return leaf.children[1].normalizedGuid();
    }
    return std::nullopt;
}

const TextNode* findTableForSection(const TextNode& node, std::u16string_view sectionGuid) {
    if (const std::optional<std::u16string> found = tableSectionGuid(node);
        found.has_value() && sameText(*found, sectionGuid)) {
        return &node;
    }
    for (const TextNode& child : node.children) {
        if (const TextNode* found = findTableForSection(child, sectionGuid);
            found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

/// The platform writes every form element with a fresh numeric identifier;
/// context menus and tooltips carry their own.  This sweep replaces the IDs of
/// all item nodes in a template, leaving scalar properties untouched.
void assignFreshFormIds(TextNode& node, std::uint64_t* nextId) {
    if (!node.isList()) {
        return;
    }
    if (node.children.size() > 1 && node.children[0].isInteger() &&
        node.children[1].isList() && node.children[1].children.size() >= 2 &&
        node.children[1].children[0].isInteger() &&
        node.children[1].children[1].isGuid()) {
        node.children[1].children[0] = tokenNode((*nextId)++);
    }
    for (TextNode& child : node.children) {
        assignFreshFormIds(child, nextId);
    }
}

void replaceTemplateItemNames(TextNode& node, std::u16string_view oldName,
                              std::u16string_view newName) {
    if (node.isString()) {
        if (sameText(node.scalar(), oldName)) {
            node = stringNode(newName);
        } else if (node.scalar().starts_with(oldName)) {
            node = stringNode(std::u16string(newName) + node.scalar().substr(oldName.size()));
        }
        return;
    }
    for (TextNode& child : node.children) {
        replaceTemplateItemNames(child, oldName, newName);
    }
}

TextNode tableObjectPath(std::u16string_view sectionGuid) {
    return listNode({tokenNode(u"2"), listNode({tokenNode(u"1")}),
                     listNode({tokenNode(u"0"), tokenNode(sectionGuid)})});
}

TextNode tabularColumnPath(std::u16string_view sectionGuid,
                           std::u16string_view columnGuid) {
    return listNode({tokenNode(u"3"), listNode({tokenNode(u"1")}),
                     listNode({tokenNode(u"0"), tokenNode(sectionGuid)}),
                     listNode({tokenNode(u"0"), tokenNode(columnGuid)})});
}

TextNode rowNumberColumnPath(std::u16string_view sectionGuid) {
    return listNode({tokenNode(u"3"), listNode({tokenNode(u"1")}),
                     listNode({tokenNode(u"0"), tokenNode(sectionGuid)}),
                     listNode({tokenNode(u"-2")})});
}

std::u16string copyPathKey(const TextNode& node) {
    if (!node.isList()) {
        return node.scalar();
    }
    std::u16string key;
    for (std::size_t i = 0; i < node.children.size(); ++i) {
        if (i != 0) {
            key += u'/';
        }
        key += copyPathKey(node.children[i]);
    }
    return key;
}

bool sameCopyPath(const TextNode& left, const TextNode& right) {
    return copyPathKey(left) == copyPathKey(right);
}

/// The main form attribute (`Объект` / `Отчет`) stores the object type as
/// `{"#", guid}`.  The same GUID is the root context in `copyinfo`; an empty
/// `copyinfo` of a freshly created form has no such entry yet.
std::optional<std::u16string> mainObjectTypeGuid(const TextNode& root) {
    const TextNode* attributes = root.child(3);
    if (attributes == nullptr || !attributes->isList() ||
        attributes->children.size() < 2 || !attributes->children[1].isInteger()) {
        return std::nullopt;
    }
    const std::int64_t count = attributes->children[1].toInteger();
    if (count < 0 ||
        static_cast<std::size_t>(count) + 2 > attributes->children.size()) {
        return std::nullopt;
    }
    for (std::int64_t i = 0; i < count; ++i) {
        const TextNode& record = attributes->children[static_cast<std::size_t>(i) + 2];
        if (!record.isList()) {
            continue;
        }
        for (const TextNode& field : record.children) {
            if (!field.isList() || field.children.size() != 2 ||
                !field.children[1].isList()) {
                continue;
            }
            const TextNode& pattern = field.children[1];
            if (pattern.children.size() == 2 && pattern.children[0].isString() &&
                pattern.children[0].scalar() == u"#" && pattern.children[1].isGuid()) {
                return pattern.children[1].normalizedGuid();
            }
        }
    }
    return std::nullopt;
}

/// After adding an input field bound to an object attribute or a tabular
/// column, the form's `copyinfo` must know that path too: otherwise 1C reads
/// the form but drops the field's DataPath on the next dump (measured with
/// 8.3.27, the same behaviour as for a table).  Paths already registered by
/// the table writer are left alone.
bool updateExternalFieldCopyInfo(Document& document, const TextNode& root,
                                 const ExternalObjectInfo& objectInfo,
                                 std::u16string_view formUuid,
                                 std::u16string_view formName,
                                 const ExternalAttributeInfo& attribute,
                                 const ExternalTabularSectionInfo* section,
                                 std::u16string* error) {
    Element* copyInfoElement = findElement(document.elements, u"copyinfo");
    if (copyInfoElement == nullptr) {
        setError(error, u"В файле нет элемента copyinfo — поле не может быть добавлено");
        return false;
    }
    const std::optional<std::u16string> copyText =
        decodeElement(copyInfoElement->payload, error);
    if (!copyText.has_value()) {
        return false;
    }
    TextNode copyRoot;
    if (!parseDocumentText(*copyText, &copyRoot, error)) {
        return false;
    }
    if (!copyRoot.isList() || copyRoot.children.size() < 4 ||
        copyRoot.children[0].scalar() != u"4" || !copyRoot.children[1].isList() ||
        !copyRoot.children[2].isList() || !copyRoot.children[3].isList()) {
        setError(error, u"Элемент copyinfo имеет неожиданный формат");
        return false;
    }
    const auto listCount = [](const TextNode& list) -> std::int64_t {
        return !list.children.empty() && list.children[0].isInteger()
                   ? list.children[0].toInteger()
                   : -1;
    };
    const auto setListCount = [](TextNode& list) {
        if (!list.children.empty()) {
            list.children[0] = tokenNode(list.children.size() - 1);
        }
    };
    TextNode& metadata = copyRoot.children[1];
    TextNode& roots = copyRoot.children[2];
    TextNode& paths = copyRoot.children[3];
    if (listCount(metadata) < 0 || listCount(roots) < 0 || listCount(paths) < 0 ||
        static_cast<std::size_t>(listCount(metadata) + 1) > metadata.children.size() ||
        static_cast<std::size_t>(listCount(roots) + 1) > roots.children.size() ||
        static_cast<std::size_t>(listCount(paths) + 1) > paths.children.size()) {
        setError(error, u"Элемент copyinfo повреждён");
        return false;
    }
    const auto findMetadata = [&metadata](std::u16string_view uuid) {
        for (std::size_t i = 1; i < metadata.children.size(); ++i) {
            const TextNode& entry = metadata.children[i];
            if (entry.isList() && !entry.children.empty() && entry.children[0].isGuid() &&
                sameText(entry.children[0].normalizedGuid(), uuid)) {
                return true;
            }
        }
        return false;
    };
    const auto sortListBy = [](TextNode& list,
                               const std::function<std::u16string(const TextNode&)>& key) {
        if (list.children.size() > 1) {
            std::sort(list.children.begin() + 1, list.children.end(),
                      [&key](const TextNode& left, const TextNode& right) {
                          return key(left) < key(right);
                      });
        }
    };
    const ExternalKind kind =
        objectInfo.kind == ExternalKind::Report ? ExternalKind::Report
                                                : ExternalKind::DataProcessor;
    const std::u16string attributeCollection = attributeCollectionGuid(kind);
    if (!findMetadata(objectInfo.objectUuid)) {
        metadata.children.push_back(listNode(
            {tokenNode(objectInfo.objectUuid), tokenNode(objectInfo.objectUuid), tokenNode(u"1"),
             listNode({tokenNode(kind == ExternalKind::Report ? kReportClass : kProcessingClass),
                       stringNode(objectInfo.name)})}));
    }
    if (!findMetadata(formUuid)) {
        metadata.children.push_back(listNode(
            {tokenNode(formUuid), tokenNode(formUuid), tokenNode(u"1"),
             listNode({tokenNode(formCollectionGuid(kind)), stringNode(formName)})}));
    }
    if (section != nullptr) {
        const std::u16string tabularCollection = tabularCollectionGuid(kind);
        const std::u16string tabularAttributes = tabularAttributesGuid(kind);
        if (!findMetadata(section->uuid)) {
            metadata.children.push_back(listNode(
                {tokenNode(section->uuid), tokenNode(section->uuid), tokenNode(u"1"),
                 listNode({tokenNode(tabularCollection), stringNode(section->name)})}));
        }
        for (const ExternalAttributeInfo& column : section->attributes) {
            if (findMetadata(column.uuid)) {
                continue;
            }
            metadata.children.push_back(listNode(
                {tokenNode(column.uuid), tokenNode(column.uuid), tokenNode(u"2"),
                 listNode({tokenNode(tabularCollection), stringNode(section->name)}),
                 listNode({tokenNode(tabularAttributes), stringNode(column.name)})}));
        }
    } else if (!findMetadata(attribute.uuid)) {
        metadata.children.push_back(listNode(
            {tokenNode(attribute.uuid), tokenNode(attribute.uuid), tokenNode(u"1"),
             listNode({tokenNode(attributeCollection), stringNode(attribute.name)})}));
    }
    sortListBy(metadata, [](const TextNode& node) {
        return node.children.empty() ? std::u16string() : node.children[0].normalizedGuid();
    });
    setListCount(metadata);

    std::u16string rootContext;
    for (std::size_t i = 1; i < roots.children.size(); ++i) {
        const TextNode& entry = roots.children[i];
        if (entry.isList() && entry.children.size() >= 2 && entry.children[0].isGuid() &&
            entry.children[1].isGuid() &&
            sameText(entry.children[1].normalizedGuid(), objectInfo.objectUuid)) {
            rootContext = entry.children[0].normalizedGuid();
            break;
        }
    }
    if (rootContext.empty()) {
        const std::optional<std::u16string> typeGuid = mainObjectTypeGuid(root);
        if (!typeGuid.has_value()) {
            setError(error, u"В форме не найден главный реквизит для copyinfo");
            return false;
        }
        rootContext = *typeGuid;
        roots.children.push_back(listNode(
            {tokenNode(rootContext), tokenNode(objectInfo.objectUuid), tokenNode(u"0")}));
    }
    std::u16string tableContext = u"5c475467-b184-4389-bf26-974ed60fb64f";
    if (section != nullptr) {
        bool hasTableRoot = false;
        for (std::size_t i = 1; i < roots.children.size(); ++i) {
            const TextNode& entry = roots.children[i];
            if (entry.isList() && entry.children.size() >= 2 && entry.children[1].isGuid() &&
                sameText(entry.children[1].normalizedGuid(), section->uuid)) {
                tableContext = entry.children[0].normalizedGuid();
                hasTableRoot = true;
                break;
            }
        }
        if (!hasTableRoot) {
            roots.children.push_back(listNode(
                {tokenNode(tableContext), tokenNode(section->uuid), tokenNode(u"0")}));
        }
        sortListBy(roots, [](const TextNode& node) {
            return node.children.empty() ? std::u16string() : node.children[0].normalizedGuid();
        });
        setListCount(roots);
    }

    const auto ensurePath = [&paths](const TextNode& path, std::u16string_view context,
                                    std::u16string_view tail) {
        for (std::size_t i = 1; i < paths.children.size(); ++i) {
            if (paths.children[i].isList() && !paths.children[i].children.empty() &&
                sameCopyPath(paths.children[i].children[0], path)) {
                return;
            }
        }
        paths.children.push_back(listNode(
            {path, tokenNode(context), listNode({tokenNode(tail)})}));
    };
    if (section != nullptr) {
        ensurePath(listNode({tokenNode(u"0"), tokenNode(section->uuid)}), rootContext, u"-1");
        ensurePath(listNode({tokenNode(u"-2")}), tableContext, u"-2");
        for (const ExternalAttributeInfo& column : section->attributes) {
            ensurePath(listNode({tokenNode(u"0"), tokenNode(column.uuid)}), tableContext, u"-1");
        }
    } else {
        ensurePath(listNode({tokenNode(u"0"), tokenNode(attribute.uuid)}), rootContext, u"-1");
    }
    sortListBy(paths, [](const TextNode& node) {
        return node.children.empty() ? std::u16string() : copyPathKey(node.children[0]);
    });
    setListCount(paths);
    copyInfoElement->payload = textBytes(serializeText1C(copyRoot));
    return true;
}

} // namespace

bool addExternalFormTable(const std::filesystem::path& path,
                          const ExternalFormTableDraft& draft,
                          ExternalFormTableInfo* result, std::u16string* error) {
    if (result != nullptr) {
        *result = ExternalFormTableInfo{};
    }
    const std::u16string formName = v8::base::trim(draft.form);
    const std::u16string sectionName = v8::base::trim(draft.tabularSection);
    if (formName.empty()) {
        setError(error, u"Не указано имя формы");
        return false;
    }
    if (sectionName.empty()) {
        setError(error, u"Не указана табличная часть");
        return false;
    }

    ExternalObjectInfo object;
    if (!readExternalObject(path, &object, error)) {
        return false;
    }
    const v8::metadata::cf::ExternalTabularSectionInfo* section = nullptr;
    for (const v8::metadata::cf::ExternalTabularSectionInfo& candidate :
         object.tabularSections) {
        if (sameText(candidate.name, sectionName)) {
            section = &candidate;
            break;
        }
    }
    if (section == nullptr) {
        setError(error, u"Табличная часть «" + sectionName + u"» не найдена");
        return false;
    }

    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::optional<std::u16string> uuid = formUuidByName(document, formName, error);
    if (!uuid.has_value()) {
        if (error == nullptr || error->empty()) {
            setError(error, u"Форма «" + formName + u"» не найдена");
        }
        return false;
    }
    Element* payload = findElement(document.elements, *uuid + u".0");
    if (payload == nullptr) {
        setError(error, u"У формы «" + formName + u"» нет элемента с описанием");
        return false;
    }
    const std::optional<std::u16string> text = decodeElement(payload->payload, error);
    if (!text.has_value()) {
        return false;
    }
    TextNode root;
    if (!parseDocumentText(*text, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    if (findTableForSection(*header, section->uuid) != nullptr) {
        setError(error, u"Табличная часть «" + sectionName +
                            u"» уже выведена таблицей на форму «" + formName + u"»");
        return false;
    }

    std::u16string tableName = v8::base::trim(draft.name);
    if (tableName.empty()) {
        tableName = section->name;
        std::uint64_t suffix = 2;
        while (findAnyFormItemByName(*header, tableName)) {
            tableName = section->name + numberText(suffix++);
        }
    } else {
        if (!checkIdentifier(tableName, u"элемента формы", error)) {
            return false;
        }
        if (findAnyFormItemByName(*header, tableName)) {
            setError(error, u"Элемент формы «" + tableName + u"» уже есть");
            return false;
        }
    }

    const std::u16string requestedTitle = v8::base::trim(draft.title);
    const std::u16string tableTitle =
        !requestedTitle.empty() ? requestedTitle
                                : (!section->synonym.empty() ? section->synonym
                                                              : section->name);
    std::vector<std::u16string> usedNames;
    usedNames.push_back(tableName);
    const auto uniqueColumnName = [&header, &usedNames](const std::u16string& candidate) {
        std::u16string name = candidate;
        std::uint64_t suffix = 2;
        for (;;) {
            bool used = false;
            for (const std::u16string& taken : usedNames) {
                if (sameText(taken, name)) {
                    used = true;
                    break;
                }
            }
            if (!used && !findAnyFormItemByName(*header, name)) {
                usedNames.push_back(name);
                return name;
            }
            name = candidate + numberText(suffix++);
        }
    };

    TextNode templateRoot;
    if (!parseDocumentText(v8::base::fromUtf8(detail::kFormTableTemplate), &templateRoot,
                           error)) {
        return false;
    }
    if (!templateRoot.isList() || templateRoot.children.size() <= 65 ||
        !isFormTableCode(templateRoot.children[0])) {
        setError(error, u"Платформенный шаблон таблицы формы повреждён");
        return false;
    }
    constexpr std::size_t kColumnCountIndex = 63;
    constexpr std::size_t kFirstColumnPair = 64;
    if (!templateRoot.children[kColumnCountIndex].isInteger()) {
        setError(error, u"В шаблоне таблицы нет счётчика колонок");
        return false;
    }
    const std::int64_t templateColumnCount =
        templateRoot.children[kColumnCountIndex].toInteger();
    if (templateColumnCount <= 0 ||
        templateRoot.children.size() <
            kFirstColumnPair + 2 * static_cast<std::size_t>(templateColumnCount) + 1) {
        setError(error, u"В шаблоне таблицы нет колонки-образца");
        return false;
    }
    const TextNode columnPrototype = templateRoot.children[kFirstColumnPair + 1];
    if (columnPrototype.children.size() <= 52 || columnPrototype.children[0].scalar() != u"37") {
        setError(error, u"В шаблоне таблицы нет поля ввода колонки");
        return false;
    }

    const std::u16string templateName = templateRoot.children[5].scalar();
    const std::u16string tableCollection =
        v8::base::fromUtf8(detail::kFormTableCollection);
    // Колонки таблицы платформа пишет той же коллекцией полей ввода, что и
    // обычные поля; с коллекцией таблицы читается только сам узел таблицы.
    const std::u16string columnCollection =
        v8::base::fromUtf8(detail::kInputFieldCollection);
    replaceTemplateItemNames(templateRoot, templateName, tableName);
    templateRoot.children[5] = stringNode(tableName);
    templateRoot.children[9] = inputFieldTitle(tableTitle);
    templateRoot.children[11] = tableObjectPath(section->uuid);
    templateRoot.children.erase(
        templateRoot.children.begin() +
            static_cast<std::ptrdiff_t>(kFirstColumnPair),
        templateRoot.children.begin() +
            static_cast<std::ptrdiff_t>(kFirstColumnPair +
                                        2 * static_cast<std::size_t>(templateColumnCount)));

    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    // The platform numbers references `{0}` itself when it reads the form, so
    // reserve one number for each of them and start after that range.
    std::uint64_t nextId = static_cast<std::uint64_t>(maximumId + 1) +
                           countUnnumberedFormItems(*header);
    assignFreshFormIds(templateRoot, &nextId);
    const std::uint32_t tableId =
        templateRoot.children[1].children[0].toInteger() > 0
            ? static_cast<std::uint32_t>(templateRoot.children[1].children[0].toInteger())
            : 0;
    // У дополнений панели таблицы (`СтрокаПоиска` и т. п.) источник записан
    // номером элемента: в шаблоне это старый id таблицы.  Новые id выдаются
    // начиная с максимального занятого, поэтому ссылку нужно перевести на
    // новую таблицу, иначе платформа привяжет дополнение к чужому элементу.
    for (TextNode& child : templateRoot.children) {
        if (!child.isList() || child.children.size() <= 19 ||
            !child.children[0].isInteger() || child.children[0].toInteger() != 5) {
            continue;
        }
        TextNode& source = child.children[19];
        if (source.isList() && source.children.size() == 2 &&
            source.children[0].isInteger()) {
            source.children[0] = tokenNode(static_cast<std::uint64_t>(tableId));
        }
    }

    std::vector<TextNode> pairs;
    std::vector<std::u16string> columnNames;
    const auto appendColumn = [&](const std::u16string& name, const TextNode& path) {
        TextNode column = columnPrototype;
        column.children[6] = stringNode(name);
        column.children[9] = listNode({tokenNode(u"1"), tokenNode(u"0")});
        column.children[11] = path;
        column.children[42].children[6] = stringNode(name + u"КонтекстноеМеню");
        column.children[52].children[6] = stringNode(name + u"РасширеннаяПодсказка");
        assignFreshFormIds(column, &nextId);
        pairs.push_back(tokenNode(columnCollection));
        pairs.push_back(std::move(column));
        columnNames.push_back(name);
    };
    if (draft.withLineNumber) {
        appendColumn(uniqueColumnName(tableName + u"НомерСтроки"),
                     rowNumberColumnPath(section->uuid));
    }
    for (const ExternalAttributeInfo& attribute : section->attributes) {
        appendColumn(uniqueColumnName(tableName + attribute.name),
                     tabularColumnPath(section->uuid, attribute.uuid));
    }
    templateRoot.children[kColumnCountIndex] = tokenNode(pairs.size() / 2);
    templateRoot.children.insert(
        templateRoot.children.begin() +
            static_cast<std::ptrdiff_t>(kFirstColumnPair),
        pairs.begin(), pairs.end());

    const std::optional<std::size_t> group =
        external_form_detail::externalFormGroupIndex(*header, u"Основная");
    std::size_t scalarIndex = 0;
    if (!external_form_detail::externalFormTopLevelCountIndex(*header, &scalarIndex)) {
        setError(error, u"Не найдено место для счётчика элементов");
        return false;
    }
    if (scalarIndex < 1 || scalarIndex >= header->children.size() ||
        !header->children[scalarIndex].isInteger()) {
        setError(error, u"Не найдено место для счётчика элементов");
        return false;
    }
    const std::int64_t count = header->children[scalarIndex].toInteger();
    header->children[scalarIndex] = tokenNode(static_cast<std::uint64_t>(count + 1));
    const std::size_t topLevelEnd =
        scalarIndex + 1 + static_cast<std::size_t>(count) * 2;
    std::size_t insertAt = topLevelEnd;
    if (group.has_value() && *group >= 2 && *group - 1 < header->children.size() &&
        header->children[*group - 1].isGuid()) {
        insertAt = *group - 1;
    }
    header->children.insert(
        header->children.begin() + static_cast<std::ptrdiff_t>(insertAt),
        tokenNode(tableCollection));
    header->children.insert(
        header->children.begin() + static_cast<std::ptrdiff_t>(insertAt + 1),
        std::move(templateRoot));

    // Платформа хранит рядом с формой `copyinfo`: справочник путей к данным,
    // без которого прочитанная таблица теряет DataPath при выгрузке
    // (измерено: тот же payload с обновлённым copyinfo выгружается с путями,
    // без него — без них).  Добавляем в справочник табличную часть, её
    // колонки и контекст текущей строки; существующие записи сохраняем.
    Element* copyInfoElement = findElement(document.elements, u"copyinfo");
    if (copyInfoElement == nullptr) {
        setError(error, u"В файле нет элемента copyinfo — таблица не может быть добавлена");
        return false;
    }
    const std::optional<std::u16string> copyText =
        decodeElement(copyInfoElement->payload, error);
    if (!copyText.has_value()) {
        return false;
    }
    TextNode copyRoot;
    if (!parseDocumentText(*copyText, &copyRoot, error)) {
        return false;
    }
    if (!copyRoot.isList() || copyRoot.children.size() < 4 ||
        copyRoot.children[0].scalar() != u"4" || !copyRoot.children[1].isList() ||
        !copyRoot.children[2].isList() || !copyRoot.children[3].isList()) {
        setError(error, u"Элемент copyinfo имеет неожиданный формат");
        return false;
    }

    // {счётчик, записи} — счётчик стоит первым, записи начинаются с индекса 1.
    const auto listCount = [](const TextNode& list) -> std::int64_t {
        return !list.children.empty() && list.children[0].isInteger()
                   ? list.children[0].toInteger()
                   : -1;
    };
    const auto setListCount = [](TextNode& list) {
        if (list.children.empty()) {
            return;
        }
        list.children[0] = tokenNode(list.children.size() - 1);
    };
    TextNode& metadata = copyRoot.children[1];
    TextNode& roots = copyRoot.children[2];
    TextNode& paths = copyRoot.children[3];
    if (listCount(metadata) < 0 || listCount(roots) < 0 || listCount(paths) < 0 ||
        static_cast<std::size_t>(listCount(metadata) + 1) > metadata.children.size() ||
        static_cast<std::size_t>(listCount(roots) + 1) > roots.children.size() ||
        static_cast<std::size_t>(listCount(paths) + 1) > paths.children.size()) {
        setError(error, u"Элемент copyinfo повреждён");
        return false;
    }

    const std::u16string tabularCollection =
        tabularCollectionGuid(object.kind == ExternalKind::Report ? ExternalKind::Report
                                                                  : ExternalKind::DataProcessor);
    const std::u16string tabularAttributes =
        tabularAttributesGuid(object.kind == ExternalKind::Report ? ExternalKind::Report
                                                                  : ExternalKind::DataProcessor);
    const auto findMetadata = [&metadata](std::u16string_view uuid) {
        for (std::size_t i = 1; i < metadata.children.size(); ++i) {
            const TextNode& entry = metadata.children[i];
            if (entry.isList() && !entry.children.empty() && entry.children[0].isGuid() &&
                sameText(entry.children[0].normalizedGuid(), uuid)) {
                return true;
            }
        }
        return false;
    };
    const ExternalKind kind =
        object.kind == ExternalKind::Report ? ExternalKind::Report : ExternalKind::DataProcessor;
    if (!findMetadata(object.objectUuid)) {
        metadata.children.push_back(listNode(
            {tokenNode(object.objectUuid), tokenNode(object.objectUuid), tokenNode(u"1"),
             listNode({tokenNode(kind == ExternalKind::Report ? kReportClass : kProcessingClass),
                       stringNode(object.name)})}));
    }
    if (!findMetadata(*uuid)) {
        metadata.children.push_back(listNode(
            {tokenNode(*uuid), tokenNode(*uuid), tokenNode(u"1"),
             listNode({tokenNode(formCollectionGuid(kind)), stringNode(formName)})}));
    }
    if (!findMetadata(section->uuid)) {
        metadata.children.push_back(listNode(
            {tokenNode(section->uuid), tokenNode(section->uuid), tokenNode(u"1"),
             listNode({tokenNode(tabularCollection), stringNode(section->name)})}));
    }
    for (const ExternalAttributeInfo& attribute : section->attributes) {
        if (!findMetadata(attribute.uuid)) {
            metadata.children.push_back(listNode(
                {tokenNode(attribute.uuid), tokenNode(attribute.uuid), tokenNode(u"2"),
                 listNode({tokenNode(tabularCollection), stringNode(section->name)}),
                 listNode({tokenNode(tabularAttributes), stringNode(attribute.name)})}));
        }
    }
    const auto sortListBy = [](TextNode& list, const std::function<std::u16string(const TextNode&)>& key) {
        const std::ptrdiff_t begin = 1;
        if (static_cast<std::size_t>(begin) > list.children.size()) {
            return;
        }
        std::sort(list.children.begin() + begin, list.children.end(),
                  [&key](const TextNode& left, const TextNode& right) {
                      return key(left) < key(right);
                  });
    };
    sortListBy(metadata, [](const TextNode& node) {
        return node.children.empty() ? std::u16string() : node.children[0].normalizedGuid();
    });
    setListCount(metadata);

    std::u16string rootContext;
    for (std::size_t i = 1; i < roots.children.size(); ++i) {
        const TextNode& entry = roots.children[i];
        if (entry.isList() && entry.children.size() >= 2 && entry.children[0].isGuid() &&
            entry.children[1].isGuid() &&
            sameText(entry.children[1].normalizedGuid(), object.objectUuid)) {
            rootContext = entry.children[0].normalizedGuid();
            break;
        }
    }
    if (rootContext.empty()) {
        const std::optional<std::u16string> typeGuid = mainObjectTypeGuid(root);
        if (!typeGuid.has_value()) {
            setError(error, u"В форме не найден главный реквизит для copyinfo");
            return false;
        }
        rootContext = *typeGuid;
        roots.children.push_back(listNode(
            {tokenNode(rootContext), tokenNode(object.objectUuid), tokenNode(u"0")}));
    }
    // UUID контекста «текущей строки таблицы»: платформа 8.3.27 пишет его
    // одинаково для разных табличных частей и колонок.
    const std::u16string tableContext = u"5c475467-b184-4389-bf26-974ed60fb64f";
    std::u16string effectiveTableContext = tableContext;
    bool hasTableRoot = false;
    for (std::size_t i = 1; i < roots.children.size(); ++i) {
        const TextNode& entry = roots.children[i];
        if (entry.isList() && entry.children.size() >= 2 && entry.children[1].isGuid() &&
            sameText(entry.children[1].normalizedGuid(), section->uuid)) {
            // Контекст уже существует (повторная правка) — новый не нужен.
            effectiveTableContext = entry.children[0].normalizedGuid();
            hasTableRoot = true;
            break;
        }
    }
    if (!hasTableRoot) {
        roots.children.push_back(listNode(
            {tokenNode(tableContext), tokenNode(section->uuid), tokenNode(u"0")}));
    }
    sortListBy(roots, [](const TextNode& node) {
        return node.children.empty() ? std::u16string() : node.children[0].normalizedGuid();
    });
    setListCount(roots);

    const auto ensurePath = [&paths, &tableContext](const TextNode& path,
                                                   std::u16string_view context,
                                                   std::u16string_view tail) {
        for (std::size_t i = 1; i < paths.children.size(); ++i) {
            if (paths.children[i].isList() && !paths.children[i].children.empty() &&
                sameCopyPath(paths.children[i].children[0], path)) {
                return;
            }
        }
        paths.children.push_back(listNode(
            {path, tokenNode(context), listNode({tokenNode(tail)})}));
    };
    ensurePath(listNode({tokenNode(u"0"), tokenNode(section->uuid)}), rootContext, u"-1");
    if (draft.withLineNumber) {
        ensurePath(listNode({tokenNode(u"-2")}), effectiveTableContext, u"-2");
    }
    for (const ExternalAttributeInfo& attribute : section->attributes) {
        ensurePath(listNode({tokenNode(u"0"), tokenNode(attribute.uuid)}),
                   effectiveTableContext, u"-1");
    }
    sortListBy(paths, [](const TextNode& node) {
        return node.children.empty() ? std::u16string() : copyPathKey(node.children[0]);
    });
    setListCount(paths);

    copyInfoElement->payload = textBytes(serializeText1C(copyRoot));

    payload->payload = textBytes(serializeText1C(root));
    if (!saveDocument(document, error)) {
        return false;
    }
    if (result != nullptr) {
        result->formUuid = *uuid;
        result->id = tableId;
        result->name = tableName;
        result->tabularSection = section->name;
        result->title = tableTitle;
        result->columns = std::move(columnNames);
    }
    return true;
}

namespace {

constexpr char16_t kExternalBase64Alphabet[] =
    u"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/// RFC 4648 base64 without line breaks (the platform alphabet, ADR-0109).
std::u16string encodeExternalBase64(const std::vector<std::uint8_t>& bytes) {
    std::u16string result;
    result.reserve((bytes.size() + 2) / 3 * 4);
    std::size_t index = 0;
    while (index + 3 <= bytes.size()) {
        const std::uint32_t block = (static_cast<std::uint32_t>(bytes[index]) << 16) |
                                    (static_cast<std::uint32_t>(bytes[index + 1]) << 8) |
                                    static_cast<std::uint32_t>(bytes[index + 2]);
        result += kExternalBase64Alphabet[(block >> 18) & 0x3F];
        result += kExternalBase64Alphabet[(block >> 12) & 0x3F];
        result += kExternalBase64Alphabet[(block >> 6) & 0x3F];
        result += kExternalBase64Alphabet[block & 0x3F];
        index += 3;
    }
    const std::size_t rest = bytes.size() - index;
    if (rest == 1) {
        const std::uint32_t block = static_cast<std::uint32_t>(bytes[index]) << 16;
        result += kExternalBase64Alphabet[(block >> 18) & 0x3F];
        result += kExternalBase64Alphabet[(block >> 12) & 0x3F];
        result += u"==";
    } else if (rest == 2) {
        const std::uint32_t block = (static_cast<std::uint32_t>(bytes[index]) << 16) |
                                    (static_cast<std::uint32_t>(bytes[index + 1]) << 8);
        result += kExternalBase64Alphabet[(block >> 18) & 0x3F];
        result += kExternalBase64Alphabet[(block >> 12) & 0x3F];
        result += kExternalBase64Alphabet[(block >> 6) & 0x3F];
        result += u'=';
    }
    return result;
}

/// Payload of a binary template (`<uuid>.0`) as the platform writes it in an
/// external object: UTF-8 text `{1,\r\n{#base64:…}\r\n}` with the base64
/// body wrapped at 64 characters and `\r\r\n` between the lines.  Measured on
/// binary templates of UI_Portable.epf and УправляемаяКонсольОтчетов.epf;
/// the same layout is produced by renderBinaryPayload() in object_engine.inc
/// for database templates (ADR-0109).
std::u16string externalBinaryTemplateText(const std::vector<std::uint8_t>& bytes) {
    const std::u16string plain = encodeExternalBase64(bytes);
    std::u16string text = u"{1,\r\n{#base64:";
    for (std::size_t index = 0; index < plain.size(); index += 64) {
        if (index != 0) {
            text += u"\r\r\n";
        }
        text.append(plain, index, std::min<std::size_t>(64, plain.size() - index));
    }
    text += u"}\r\n}";
    return text;
}

int externalBase64Value(char16_t ch) {
    if (ch >= u'A' && ch <= u'Z') {
        return static_cast<int>(ch - u'A');
    }
    if (ch >= u'a' && ch <= u'z') {
        return static_cast<int>(ch - u'a') + 26;
    }
    if (ch >= u'0' && ch <= u'9') {
        return static_cast<int>(ch - u'0') + 52;
    }
    if (ch == u'+') {
        return 62;
    }
    if (ch == u'/') {
        return 63;
    }
    return -1;
}

std::optional<std::u16string_view> externalBinaryBase64Body(std::u16string_view text) {
    const std::size_t open = text.find(u"{#base64:");
    if (open == std::u16string_view::npos) {
        return std::nullopt;
    }
    const std::size_t start = open + 9;
    const std::size_t close = text.find(u'}', start);
    if (close == std::u16string_view::npos) {
        return std::nullopt;
    }
    return text.substr(start, close - start);
}

bool decodeExternalBase64(std::u16string_view text, std::vector<std::uint8_t>* bytes,
                          std::u16string* error) {
    std::vector<std::uint8_t> result;
    result.reserve(text.size() * 3 / 4 + 1);
    std::uint32_t buffer = 0;
    int bits = 0;
    for (const char16_t ch : text) {
        if (ch == u'=') {
            break;
        }
        const int value = externalBase64Value(ch);
        if (value < 0) {
            if (ch == u' ' || ch == u'\t' || ch == u'\r' || ch == u'\n') {
                continue;
            }
            setError(error, u"В base64-теле двоичного макета недопустимый символ");
            return false;
        }
        buffer = (buffer << 6) | static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            result.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xFFu));
        }
    }
    *bytes = std::move(result);
    return true;
}

std::uint64_t templateKindCode(ExternalTemplateKind kind) {
    switch (kind) {
    case ExternalTemplateKind::SpreadsheetDocument:
        return 0;
    case ExternalTemplateKind::BinaryData:
        return 1;
    case ExternalTemplateKind::ActiveDocument:
        return 2;
    case ExternalTemplateKind::HTMLDocument:
        return 3;
    case ExternalTemplateKind::TextDocument:
        return 4;
    case ExternalTemplateKind::GraphicalSchema:
        return 5;
    case ExternalTemplateKind::DataCompositionSchema:
        return 6;
    }
    return 0;
}

std::optional<ExternalTemplateKind> templateKindFromCode(std::int64_t code) {
    switch (code) {
    case 0:
        return ExternalTemplateKind::SpreadsheetDocument;
    case 1:
        return ExternalTemplateKind::BinaryData;
    case 2:
        return ExternalTemplateKind::ActiveDocument;
    case 3:
        return ExternalTemplateKind::HTMLDocument;
    case 4:
        return ExternalTemplateKind::TextDocument;
    case 5:
        return ExternalTemplateKind::GraphicalSchema;
    case 6:
        return ExternalTemplateKind::DataCompositionSchema;
    default:
        return std::nullopt;
    }
}

bool templateDescriptorFromElement(const Element& element, std::u16string_view uuid, TextNode* node,
                                   std::u16string* error) {
    const std::optional<std::u16string> text = decodeElement(element.payload, error);
    if (!text.has_value()) {
        return false;
    }
    if (!parseDocumentText(*text, node, error)) {
        return false;
    }
    return findDescriptor(*node, uuid) != nullptr;
}

std::optional<std::u16string> templateUuidByName(Document& document, std::u16string_view name,
                                                 std::u16string* error) {
    TextNode* collection = findCollection(document.wrapper, kProcessingTemplates);
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции макетов");
        return std::nullopt;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        const std::u16string uuid = collection->children[i].scalar();
        const Element* element = findElement(document.elements, uuid);
        if (element == nullptr) {
            continue;
        }
        TextNode node;
        if (!templateDescriptorFromElement(*element, uuid, &node, nullptr)) {
            continue;
        }
        TextNode* descriptor = findDescriptor(node, uuid);
        if (descriptor != nullptr && sameText(descriptor->children[2].scalar(), name)) {
            return uuid;
        }
    }
    return std::nullopt;
}

TextNode templateDescriptorNode(std::u16string_view uuid, std::u16string_view name,
                                std::u16string_view synonym, std::u16string_view comment,
                                ExternalTemplateKind kind) {
    return listNode({
        tokenNode(u"1"),
        listNode({
            tokenNode(u"2"),
            tokenNode(templateKindCode(kind)),
            descriptorNode(uuid, name, synonym, comment),
        }),
        tokenNode(u"0"),
    });
}

ExternalTemplateInfo templateInfo(const TextNode& node, const std::u16string& uuid) {
    ExternalTemplateInfo info;
    info.uuid = uuid;
    TextNode* descriptor = findDescriptor(const_cast<TextNode&>(node), uuid);
    if (descriptor != nullptr) {
        info.name = descriptor->children[2].scalar();
        info.synonym = synonymText(descriptor->children[3]);
        info.comment = descriptor->children[4].scalar();
    }
    if (node.isList() && node.children.size() > 1 && node.children[1].isList() &&
        node.children[1].children.size() > 1) {
        if (const std::optional<ExternalTemplateKind> kind =
                templateKindFromCode(node.children[1].children[1].toInteger())) {
            info.kind = *kind;
        }
    }
    return info;
}

} // namespace

std::u16string_view externalTemplateKindName(ExternalTemplateKind kind) {
    switch (kind) {
    case ExternalTemplateKind::SpreadsheetDocument:
        return u"SpreadsheetDocument";
    case ExternalTemplateKind::BinaryData:
        return u"BinaryData";
    case ExternalTemplateKind::ActiveDocument:
        return u"ActiveDocument";
    case ExternalTemplateKind::HTMLDocument:
        return u"HTMLDocument";
    case ExternalTemplateKind::TextDocument:
        return u"TextDocument";
    case ExternalTemplateKind::GraphicalSchema:
        return u"GraphicalSchema";
    case ExternalTemplateKind::DataCompositionSchema:
        return u"DataCompositionSchema";
    }
    return u"SpreadsheetDocument";
}

bool addExternalTemplate(const std::filesystem::path& path, const ExternalTemplateDraft& draft,
                         ExternalTemplateInfo* result, std::u16string* error) {
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::u16string name = v8::base::trim(draft.name);
    if (!checkIdentifier(name, u"макета", error)) {
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, kProcessingTemplates);
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции макетов");
        return false;
    }
    if (templateUuidByName(document, name, nullptr).has_value()) {
        setError(error, u"Макет «" + name + u"» уже есть");
        return false;
    }
    ExternalTemplateInfo info;
    info.uuid = v8::base::Guid::generate().toString();
    info.name = name;
    info.synonym = draft.synonym;
    info.comment = draft.comment;
    info.kind = draft.kind;
    collection->children.push_back(tokenNode(info.uuid));
    collection->children[1] = tokenNode(collection->children.size() - 2);
    const TextNode node =
        templateDescriptorNode(info.uuid, info.name, info.synonym, info.comment, info.kind);
    document.elements.push_back(Element{info.uuid, textBytes(serializeText1C(node))});
    if (!draft.body.empty()) {
        std::vector<std::uint8_t> body = draft.body;
        if (info.kind == ExternalTemplateKind::BinaryData) {
            body = textBytes(externalBinaryTemplateText(draft.body));
        }
        document.elements.push_back(Element{info.uuid + u".0", std::move(body)});
    }
    if (!saveDocument(document, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(info);
    }
    return true;
}

bool updateExternalTemplate(const std::filesystem::path& path, const ExternalTemplateUpdate& update,
                            ExternalTemplateInfo* result, std::u16string* error) {
    const std::u16string oldName = v8::base::trim(update.name);
    if (oldName.empty() || (!update.newName.has_value() && !update.synonym.has_value() &&
                            !update.comment.has_value() && !update.body.has_value())) {
        setError(error, u"Не указано, что менять у макета");
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::optional<std::u16string> uuid = templateUuidByName(document, oldName, error);
    if (!uuid.has_value()) {
        setError(error, u"Макет «" + oldName + u"» не найден");
        return false;
    }
    const std::u16string newName =
        update.newName.has_value() ? v8::base::trim(*update.newName) : oldName;
    if (!checkIdentifier(newName, u"макета", error)) {
        return false;
    }
    if (newName != oldName && templateUuidByName(document, newName, nullptr).has_value()) {
        setError(error, u"Макет «" + newName + u"» уже есть");
        return false;
    }
    Element* element = findElement(document.elements, *uuid);
    if (element == nullptr) {
        setError(error, u"В контейнере нет описателя макета " + *uuid);
        return false;
    }
    TextNode node;
    if (!templateDescriptorFromElement(*element, *uuid, &node, error)) {
        setError(error, u"Не удалось разобрать описатель макета «" + oldName + u"»");
        return false;
    }
    TextNode* descriptor = findDescriptor(node, *uuid);
    if (descriptor == nullptr) {
        setError(error, u"Не удалось найти описатель макета «" + oldName + u"»");
        return false;
    }
    const ExternalTemplateKind templateKind = templateInfo(node, *uuid).kind;
    descriptor->children[2] = stringNode(newName);
    if (update.synonym.has_value()) {
        setSynonym(descriptor->children[3], *update.synonym);
    }
    if (update.comment.has_value()) {
        descriptor->children[4] = stringNode(*update.comment);
    }
    element->payload = textBytes(serializeText1C(node));
    if (update.body.has_value()) {
        const std::u16string bodyName = *uuid + u".0";
        if (update.body->empty()) {
            // Макет без тела хранится без элемента `<uuid>.0` — так же, как
            // его создаёт addExternalTemplate с пустым body.
            document.elements.erase(std::remove_if(document.elements.begin(),
                                                   document.elements.end(),
                                                   [&](const Element& element) {
                                                       return sameText(element.name, bodyName);
                                                   }),
                                    document.elements.end());
        } else {
            std::vector<std::uint8_t> stored = *update.body;
            if (templateKind == ExternalTemplateKind::BinaryData) {
                stored = textBytes(externalBinaryTemplateText(*update.body));
            }
            Element* body = findElement(document.elements, bodyName);
            if (body != nullptr) {
                body->payload = std::move(stored);
            } else {
                document.elements.push_back(Element{bodyName, std::move(stored)});
            }
        }
    }
    if (!saveDocument(document, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = templateInfo(node, *uuid);
        result->name = newName;
        result->synonym =
            update.synonym.has_value() ? *update.synonym : synonymText(descriptor->children[3]);
        result->comment = descriptor->children[4].scalar();
    }
    return true;
}

bool readExternalTemplateBody(const std::filesystem::path& path, std::u16string_view nameIn,
                              ExternalTemplateKind* kind, std::vector<std::uint8_t>* raw,
                              std::u16string* error) {
    if (raw != nullptr) {
        raw->clear();
    }
    const std::u16string name = v8::base::trim(nameIn);
    if (name.empty()) {
        setError(error, u"Не указано имя макета");
        return false;
    }
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::optional<std::u16string> uuid = templateUuidByName(document, name, error);
    if (!uuid.has_value()) {
        setError(error, u"Макет «" + name + u"» не найден");
        return false;
    }
    const Element* element = findElement(document.elements, *uuid);
    if (element == nullptr) {
        setError(error, u"В контейнере нет описателя макета " + *uuid);
        return false;
    }
    TextNode node;
    if (!templateDescriptorFromElement(*element, *uuid, &node, error)) {
        setError(error, u"Не удалось разобрать описатель макета «" + name + u"»");
        return false;
    }
    const ExternalTemplateKind templateKind = templateInfo(node, *uuid).kind;
    if (kind != nullptr) {
        *kind = templateKind;
    }
    const Element* body = findElement(document.elements, *uuid + u".0");
    if (body == nullptr || body->payload.empty()) {
        return true;
    }
    if (templateKind != ExternalTemplateKind::BinaryData) {
        if (raw != nullptr) {
            *raw = body->payload;
        }
        return true;
    }
    const std::optional<std::u16string> text = decodeText(body->payload);
    if (!text.has_value()) {
        setError(error, u"Не удалось декодировать текст base64-обёртки двоичного макета");
        return false;
    }
    const std::optional<std::u16string_view> base64 = externalBinaryBase64Body(*text);
    if (!base64.has_value()) {
        setError(error, u"Тело двоичного макета не содержит base64-обёртки");
        return false;
    }
    std::vector<std::uint8_t> decoded;
    if (!decodeExternalBase64(*base64, &decoded, error)) {
        return false;
    }
    if (raw != nullptr) {
        *raw = std::move(decoded);
    }
    return true;
}

bool removeExternalTemplate(const std::filesystem::path& path, std::u16string_view nameIn,
                            std::u16string* error) {
    const std::u16string name = v8::base::trim(nameIn);
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::optional<std::u16string> uuid = templateUuidByName(document, name, error);
    if (!uuid.has_value()) {
        setError(error, u"Макет «" + name + u"» не найден");
        return false;
    }
    TextNode* collection = findCollection(document.wrapper, kProcessingTemplates);
    if (collection == nullptr) {
        setError(error, u"В описателе нет коллекции макетов");
        return false;
    }
    for (std::size_t i = 2; i < collection->children.size(); ++i) {
        if (sameText(collection->children[i].scalar(), *uuid)) {
            collection->children.erase(collection->children.begin() +
                                       static_cast<std::ptrdiff_t>(i));
            collection->children[1] = tokenNode(collection->children.size() - 2);
            break;
        }
    }
    document.elements.erase(std::remove_if(document.elements.begin(), document.elements.end(),
                                           [&](const Element& element) {
                                               return sameText(element.name, *uuid) ||
                                                      sameText(element.name, *uuid + u".0");
                                           }),
                            document.elements.end());
    return saveDocument(document, error);
}

bool readExternalModule(const std::filesystem::path& path, std::u16string* text, bool* present,
                        std::u16string* error) {
    const std::unique_ptr<Reader> reader = Reader::open(path, error);
    if (reader == nullptr) {
        return false;
    }
    const Configuration& configuration = reader->configuration();
    if (configuration.kind != ConfigurationKind::ExternalProcessing &&
        configuration.kind != ConfigurationKind::ExternalReport) {
        setError(error, u"Файл не является внешней обработкой или внешним отчётом");
        return false;
    }
    if (configuration.categories.empty() || configuration.categories[0].objects.empty()) {
        setError(error, u"Во внешнем объекте нет корневого описателя");
        return false;
    }
    const Object& object = configuration.categories[0].objects[0];
    const std::vector<ObjectModule> modules = reader->objectModules(object);
    if (text != nullptr) {
        text->clear();
    }
    if (present != nullptr) {
        *present = false;
    }
    if (modules.empty()) {
        return true;
    }
    if (text != nullptr) {
        *text = modules.front().text;
    }
    if (present != nullptr) {
        *present = modules.front().present;
    }
    return true;
}

bool writeExternalModule(const std::filesystem::path& path, std::u16string_view text,
                         std::u16string* error) {
    Document document;
    if (!loadDocument(path, &document, error)) {
        return false;
    }
    const std::u16string moduleName = document.objectUuid + u".0";
    std::vector<std::uint8_t> info = textBytes(kModuleInfoDefault);
    Element* existing = findElement(document.elements, moduleName);
    if (existing != nullptr && storage::Container::looksLikeContainer(existing->payload)) {
        std::vector<std::uint8_t> bytes = existing->payload;
        const std::unique_ptr<storage::Container> nested =
            storage::Container::fromBytes(std::move(bytes), nullptr);
        if (nested != nullptr) {
            const storage::ContainerElement* infoElement = nested->find(kModuleInfoElement);
            if (infoElement != nullptr) {
                std::vector<std::uint8_t> readInfo;
                if (nested->readPayload(*infoElement, readInfo, nullptr, nullptr) ||
                    nested->readData(*infoElement, readInfo, nullptr)) {
                    if (!readInfo.empty()) {
                        info = std::move(readInfo);
                    }
                }
            }
        }
    }
    std::vector<storage::ContainerWriteElement> nestedElements;
    nestedElements.push_back(
        storage::ContainerWriteElement{std::u16string(kModuleInfoElement), info, false});
    nestedElements.push_back(
        storage::ContainerWriteElement{std::u16string(kModuleTextElement), textBytes(text), false});
    std::u16string moduleError;
    // Модуль всегда лежит во вложенном контейнере 1.5, даже если внешний
    // объект хранится в контейнере 1.6: в измеренных .cf 1.6 вложенные
    // контейнеры модулей и форм имеют заголовок 1.5.  Внешний контейнер
    // сохраняет свой формат в saveDocument().
    const std::vector<std::uint8_t> moduleBytes =
        storage::buildContainer(storage::ContainerFormat::Format15, nestedElements, &moduleError);
    if (moduleBytes.empty()) {
        setError(error, u"Не удалось собрать контейнер модуля: " + moduleError);
        return false;
    }
    if (existing != nullptr) {
        existing->payload = moduleBytes;
    } else {
        document.elements.push_back(Element{moduleName, moduleBytes});
    }
    return saveDocument(document, error);
}

// Form payload editing for external objects lives in its own include so it
// can use the document loader/saver and payload helpers of this translation
// unit while staying separate from metadata editing.
#include "external_form.inc"

} // namespace v8::metadata::cf
