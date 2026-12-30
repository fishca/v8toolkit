#include "v8/metadata/config_writer.h"

#include "v8/metadata/object_kinds.h"
#include "v8/metadata/object_templates.h"

#include "v8/metadata/db_schema.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "configuration_template.h"
#include "form_empty_common_template.h"
#include "form_empty_template.h"
#include "form_field_template.h"
#include "v8/base/guid.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/cf_catalog.h"
#include "v8/metadata/cf_text.h"
#include "v8/storage/container.h"
#include "v8/storage/container_writer.h"
#include "v8/storage/database.h"
#include "v8/storage/deflate.h"
#include "v8/storage/inflate.h"

#include <map>

namespace v8::metadata {

namespace {

using v8::storage::BlobRef;
using v8::storage::Database;
using v8::storage::DatabaseEditor;
using v8::storage::Field;
using v8::storage::Table;
using v8::storage::Value;
using v8::storage::ValueKind;

constexpr std::u16string_view kConfigTable = u"CONFIG";
/// Staged configuration of a file infobase: what Designer writes when the
/// configuration is saved without being applied to the database.  The platform
/// applies it at the next `Обновить конфигурацию базы данных` (ADR-0030).
constexpr std::u16string_view kStagedTable = u"CONFIGSAVE";
constexpr std::u16string_view kSchemaTable = u"DBSCHEMA";
constexpr std::u16string_view kSchemaStorageTable = u"SCHEMASTORAGE";
constexpr std::u16string_view kParamsTable = u"PARAMS";
constexpr std::u16string_view kRootFile = u"root";
constexpr std::u16string_view kVersionFile = u"version";
constexpr std::u16string_view kVersionsFile = u"versions";
/// Name, language and code the platform gives a configuration it creates for an
/// empty infobase; used when the draft leaves them empty (ADR-0033).
constexpr std::u16string_view kDefaultConfigurationName = u"Конфигурация";
constexpr std::u16string_view kDefaultLanguageName = u"Русский";
constexpr std::u16string_view kDefaultLanguageCode = u"ru";
/// Metadata class identifier of `Справочник` inside the configuration text.
constexpr std::u16string_view kCatalogClassId = u"cf4abea6-37b2-11d4-940f-008048da11f9";
/// Default `Код` and `Наименование` lengths of a catalog without attributes.
constexpr std::uint32_t kCatalogCodeLength = 9;
constexpr std::uint32_t kCatalogDescriptionLength = 25;
/// Ссылка на элемент коллекции у групп и страниц: UUID в паре различает класс
/// элемента, а не контейнер (замер ADR-0179).
constexpr std::u16string_view kGroupsCollection =
    u"cd5394d0-7dda-4b56-8927-93ccbe967a01";
/// Width of a string field inside an index key: `3 * length + 2`, see
/// 1cd-format.md §9.4.
constexpr std::uint32_t stringKeyWidth(std::uint32_t length) {
    return 3 * length + 2;
}

void setError(std::u16string* error, std::u16string text) {
    if (error != nullptr) {
        *error = std::move(text);
    }
}

/// One live row of a file table (`CONFIG`, `PARAMS`): the file name, its
/// physical row, the raw stored payload and the service fields that the staged
/// copy has to preserve.
struct FileRow {
    std::u16string name;
    std::uint32_t record = 0;
    std::vector<std::uint8_t> stored;
    std::u16string attributes;
    std::u16string dataSize;
    std::u16string partNo;
};

std::optional<std::size_t> fieldIndex(const Table& table, std::u16string_view name) {
    for (std::size_t i = 0; i < table.fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(table.fields()[i].name, name)) {
            return i;
        }
    }
    return std::nullopt;
}

bool readFileRows(const Table& table, std::vector<FileRow>& rows, std::u16string* error) {
    const std::optional<std::size_t> nameIndex = fieldIndex(table, u"FILENAME");
    const std::optional<std::size_t> dataIndex = fieldIndex(table, u"BINARYDATA");
    const std::optional<std::size_t> attributesIndex = fieldIndex(table, u"ATTRIBUTES");
    const std::optional<std::size_t> dataSizeIndex = fieldIndex(table, u"DATASIZE");
    const std::optional<std::size_t> partIndex = fieldIndex(table, u"PARTNO");
    if (!nameIndex.has_value() || !dataIndex.has_value() || !attributesIndex.has_value() ||
        !dataSizeIndex.has_value() || !partIndex.has_value()) {
        setError(error, u"В таблице " + table.name() +
                            u" нет полей FILENAME, ATTRIBUTES, DATASIZE, BINARYDATA или PARTNO");
        return false;
    }
    rows.clear();
    for (std::uint32_t record = 0; record < table.recordCount(); ++record) {
        v8::storage::Record row;
        if (!table.readRecord(record, row, error)) {
            return false;
        }
        if (row.deleted) {
            continue;
        }
        FileRow file;
        file.record = record;
        file.name = row.values[*nameIndex].text;
        file.attributes = row.values[*attributesIndex].text;
        file.dataSize = row.values[*dataSizeIndex].text;
        file.partNo = row.values[*partIndex].text;
        const Value& data = row.values[*dataIndex];
        if (data.kind != ValueKind::Image) {
            setError(error, u"Поле BINARYDATA файла " + file.name + u" не является BLOB");
            return false;
        }
        if (!table.readBlob(data.blob, file.stored, error)) {
            return false;
        }
        rows.push_back(std::move(file));
    }
    return true;
}

const FileRow* findFile(const std::vector<FileRow>& rows, std::u16string_view name) {
    for (const FileRow& row : rows) {
        if (row.name == name) {
            return &row;
        }
    }
    return nullptr;
}

std::optional<std::u16string> decodePayload(const std::vector<std::uint8_t>& stored,
                                            std::u16string* error) {
    const std::optional<std::vector<std::uint8_t>> inflated =
        v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, error);
    if (!inflated.has_value()) {
        return std::nullopt;
    }
    std::optional<std::u16string> text = cf::decodeText(*inflated);
    if (!text.has_value()) {
        setError(error, u"Не удалось определить кодировку текста 1C");
    }
    return text;
}

std::vector<std::uint8_t> encodePayload(std::u16string_view text) {
    const std::string utf8 = v8::base::toUtf8(text);
    std::vector<std::uint8_t> bytes{0xEF, 0xBB, 0xBF};
    bytes.insert(bytes.end(), utf8.begin(), utf8.end());
    return bytes;
}

std::u16string numberText(std::uint64_t value) {
    return v8::base::fromUtf8(std::to_string(value));
}

/// Local time of the platform's `DT` fields, `YYYY-MM-DD HH:MM:SS`.
std::u16string currentTimestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    std::string text;
    text.reserve(19);
    auto append = [&text](int value, int width) {
        std::string part = std::to_string(value);
        if (static_cast<int>(part.size()) < width) {
            part.insert(0, static_cast<std::size_t>(width - static_cast<int>(part.size())), '0');
        }
        text += part;
    };
    append(local.tm_year + 1900, 4);
    text += '-';
    append(local.tm_mon + 1, 2);
    text += '-';
    append(local.tm_mday, 2);
    text += ' ';
    append(local.tm_hour, 2);
    text += ':';
    append(local.tm_min, 2);
    text += ':';
    append(local.tm_sec, 2);
    return v8::base::fromUtf8(text);
}

namespace {

bool reservedNameIn(std::u16string_view name, std::initializer_list<std::u16string_view> names) {
    for (const std::u16string_view reserved : names) {
        if (v8::base::equalsIgnoreCase(name, reserved)) {
            return true;
        }
    }
    return false;
}

}  // namespace

bool isValidObjectName(std::u16string_view name) {
    if (name.empty() || name.size() > 80) {
        return false;
    }
    for (std::size_t i = 0; i < name.size(); ++i) {
        const char16_t ch = name[i];
        if (ch >= 0x80) {
            continue; // Cyrillic and other non-ASCII letters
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

/// Message the writers and `isValidCatalogName` report for a rejected name.
std::u16string invalidNameMessage(std::u16string_view name) {
    return u"Недопустимое имя справочника: «" + std::u16string(name) +
           u"» (разрешены буквы, цифры и _, первым символом не цифра)";
}

/// Name of a catalog from its metadata text, if the text describes a catalog.
std::optional<std::u16string> catalogName(std::u16string_view text) {
    if (text.find(u"{57,") == std::u16string_view::npos) {
        return std::nullopt;
    }
    const std::size_t id = text.find(u"{1,0,", 0);
    if (id == std::u16string_view::npos) {
        return std::nullopt;
    }
    const std::size_t nameStart = text.find(u"},", id);
    if (nameStart == std::u16string_view::npos || nameStart + 2 >= text.size() ||
        text[nameStart + 2] != u'"') {
        return std::nullopt;
    }
    std::u16string name;
    std::size_t i = nameStart + 3;
    while (i < text.size()) {
        if (text[i] == u'"') {
            if (i + 1 < text.size() && text[i + 1] == u'"') {
                name.push_back(u'"');
                i += 2;
                continue;
            }
            return name;
        }
        name.push_back(text[i]);
        ++i;
    }
    return std::nullopt;
}

/// Владелец управляемой формы в базе.  У справочника и документа разные
/// коллекции форм и реквизитов, а в двоичном DataPath поля — разные
/// стандартные реквизиты (у справочника `-2`/`-3` — код и наименование, у
/// документа — номер и дата), поэтому писатель элементов формы обязан знать
/// вид владельца (ADR-0115, ADR-0165).
enum class FormOwnerKind { None, Catalog, Document };

/// Вид владельца по заголовку описателя: `{57,…}` — справочник, `{40,…}` —
/// документ.  У формы, макета и прочих видов заголовок другой, поэтому они
/// владельцами формы здесь не считаются.
FormOwnerKind formOwnerKindOf(std::u16string_view text) {
    v8::metadata::cf::TextNode root;
    if (!v8::metadata::cf::parseText(text, root, nullptr) || root.children.size() < 2) {
        return FormOwnerKind::None;
    }
    const v8::metadata::cf::TextNode& header = root.children[1];
    if (!header.isList() || header.children.empty()) {
        return FormOwnerKind::None;
    }
    const std::u16string kind = header.children[0].scalar();
    if (kind == u"57") {
        return FormOwnerKind::Catalog;
    }
    if (kind == u"40") {
        return FormOwnerKind::Document;
    }
    return FormOwnerKind::None;
}

/// Коллекция форм справочника и документа (`{<guid>,<count>,<uuid>,…}`).
constexpr std::u16string_view kCatalogFormsListMarker =
    u"fdf816d2-1ead-11d5-b975-0050bae0a95d";
constexpr std::u16string_view kDocumentFormsListMarker =
    u"fb880e93-47d7-4127-9357-a20e69c17545";

std::optional<std::u16string> addToClassList(std::u16string_view configText,
                                             std::u16string_view classId,
                                             const std::u16string& uuid, std::u16string* error);

std::optional<std::u16string> addToCatalogList(std::u16string_view configText,
                                               const std::u16string& uuid, std::u16string* error) {
    return addToClassList(configText, kCatalogClassId, uuid, error);
}

bool isHexDigit(char16_t ch) {
    return (ch >= u'0' && ch <= u'9') || (ch >= u'a' && ch <= u'f') || (ch >= u'A' && ch <= u'F');
}

/// Top-level file names are bare UUIDs; module and form files carry a suffix.
bool isBareGuidName(std::u16string_view name) {
    if (name.size() != 36) {
        return false;
    }
    for (std::size_t i = 0; i < name.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (name[i] != u'-') {
                return false;
            }
        } else if (!isHexDigit(name[i])) {
            return false;
        }
    }
    return true;
}

/// Inserts the UUID of the new object into the catalog list of the
/// configuration text and bumps its item count.
std::optional<std::u16string> addToClassList(std::u16string_view configText,
                                             std::u16string_view classId,
                                             const std::u16string& uuid, std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(classId) + u",";
    const std::size_t start = configText.find(marker);
    if (start == std::u16string_view::npos) {
        setError(error, u"В тексте конфигурации нет списка справочников");
        return std::nullopt;
    }
    std::size_t i = start + marker.size();
    std::size_t countStart = i;
    while (i < configText.size() && configText[i] >= u'0' && configText[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        setError(error, u"Не удалось прочитать число справочников в тексте конфигурации");
        return std::nullopt;
    }
    std::uint64_t count = 0;
    for (std::size_t k = countStart; k < i; ++k) {
        count = count * 10 + static_cast<std::uint64_t>(configText[k] - u'0');
    }
    std::vector<std::u16string> entries;
    if (i < configText.size() && configText[i] == u'}') {
        // `{class, 0}` — an empty list has no comma after the counter.
    } else {
        if (i >= configText.size() || configText[i] != u',') {
            setError(error, u"Не удалось прочитать список справочников в тексте конфигурации");
            return std::nullopt;
        }
        ++i;
        while (i < configText.size() && configText[i] != u'}') {
            const std::size_t entryStart = i;
            while (i < configText.size() && configText[i] != u',' && configText[i] != u'}') {
                ++i;
            }
            std::u16string entry(configText.substr(entryStart, i - entryStart));
            while (!entry.empty() &&
                   (entry.back() == u'\r' || entry.back() == u'\n' || entry.back() == u' ')) {
                entry.pop_back();
            }
            if (!entry.empty()) {
                entries.push_back(std::move(entry));
            }
            if (i < configText.size() && configText[i] == u',') {
                ++i;
            }
        }
        if (i >= configText.size() || configText[i] != u'}') {
            setError(error, u"Список справочников в тексте конфигурации не закрыт");
            return std::nullopt;
        }
    }
    const std::size_t end = i + 1;
    if (entries.size() != count) {
        setError(error, u"Число справочников в списке не совпадает с заголовком");
        return std::nullopt;
    }
    entries.push_back(uuid);

    std::u16string list =
        u"{" + std::u16string(classId) + u"," + numberText(entries.size()) + u",";
    for (std::size_t k = 0; k < entries.size(); ++k) {
        if (k != 0) {
            list += u",";
        }
        list += entries[k];
    }
    list += u"}";
    std::u16string result(configText);
    result.replace(start, end - start, list);
    return result;
}

std::optional<std::u16string> removeFromClassList(std::u16string_view configText,
                                                   std::u16string_view classId,
                                                   const std::u16string& uuid,
                                                   std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(classId) + u",";
    const std::size_t start = configText.find(marker);
    if (start == std::u16string_view::npos) {
        setError(error, u"В тексте конфигурации нет списка класса " + std::u16string(classId));
        return std::nullopt;
    }
    std::size_t i = start + marker.size();
    const std::size_t countStart = i;
    while (i < configText.size() && configText[i] >= u'0' && configText[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        setError(error, u"Не удалось прочитать число элементов списка класса");
        return std::nullopt;
    }
    std::uint64_t count = 0;
    for (std::size_t k = countStart; k < i; ++k) {
        count = count * 10 + static_cast<std::uint64_t>(configText[k] - u'0');
    }
    std::vector<std::u16string> entries;
    if (i < configText.size() && configText[i] == u'}') {
        // пустой список
    } else {
        if (i >= configText.size() || configText[i] != u',') {
            setError(error, u"Не удалось прочитать список класса");
            return std::nullopt;
        }
        ++i;
        while (i < configText.size() && configText[i] != u'}') {
            const std::size_t entryStart = i;
            while (i < configText.size() && configText[i] != u',' && configText[i] != u'}') {
                ++i;
            }
            std::u16string entry(configText.substr(entryStart, i - entryStart));
            while (!entry.empty() &&
                   (entry.back() == u'\r' || entry.back() == u'\n' || entry.back() == u' ')) {
                entry.pop_back();
            }
            const std::size_t first = entry.find_first_not_of(u" \r\n");
            if (first != std::u16string::npos) {
                entry.erase(0, first);
            }
            if (!entry.empty()) {
                entries.push_back(std::move(entry));
            }
            if (i < configText.size() && configText[i] == u',') {
                ++i;
            }
        }
        if (i >= configText.size() || configText[i] != u'}') {
            setError(error, u"Список класса не закрыт");
            return std::nullopt;
        }
    }
    const std::size_t end = i + 1;
    if (entries.size() != count) {
        setError(error, u"Число элементов списка класса не совпадает с заголовком");
        return std::nullopt;
    }
    const auto removed = std::remove_if(entries.begin(), entries.end(),
                                        [&](const std::u16string& entry) {
                                            return v8::base::equalsIgnoreCase(entry, uuid);
                                        });
    if (removed == entries.end()) {
        setError(error, u"Объект " + uuid + u" не найден в списке класса");
        return std::nullopt;
    }
    entries.erase(removed, entries.end());
    std::u16string list = u"{" + std::u16string(classId) + u"," +
                          numberText(entries.size());
    for (const std::u16string& entry : entries) {
        list += u",";
        list += entry;
    }
    list += u"}";
    std::u16string result(configText);
    result.replace(start, end - start, list);
    return result;
}

/// Файл `versions` конфигурации: версии файлов конфигурации и версия самой
/// конфигурации.  Платформа пишет его так (1cd-format.md §10.4):
///
///   {1,<элементов>,"",<версия>,"<файл>",…,<версия конфигурации>}
///
/// Число в заголовке на единицу больше числа пар «файл → версия»: последний
/// элемент — версия конфигурации, у него нет имени файла.
struct VersionsFile {
    /// Версия формата файла (`1`).
    std::u16string format;
    /// Пары «имя файла → версия», отсортированные по имени.
    std::vector<std::pair<std::u16string, std::u16string>> files;
    /// Версия конфигурации (последний элемент файла).
    std::u16string configurationVersion;
};

/// Разбирает файл `versions`.  Терпит и файлы без последней версии
/// конфигурации — так писали прежние версии v8toolkit, — и тогда версия
/// появится при первой же записи.
bool readVersions(std::u16string_view text, VersionsFile& file, std::u16string* error) {
    std::size_t i = 0;
    auto skip = [&]() {
        while (i < text.size() && (text[i] == u' ' || text[i] == u'\r' || text[i] == u'\n')) {
            ++i;
        }
    };
    auto accept = [&](char16_t expected) {
        skip();
        if (i < text.size() && text[i] == expected) {
            ++i;
            return true;
        }
        return false;
    };
    /// Число или версия: до `,` или `}`.
    auto plain = [&]() -> std::optional<std::u16string> {
        skip();
        if (i >= text.size() || text[i] == u'"' || text[i] == u',' || text[i] == u'}') {
            return std::nullopt;
        }
        const std::size_t start = i;
        while (i < text.size() && text[i] != u',' && text[i] != u'}') {
            ++i;
        }
        return std::u16string(text.substr(start, i - start));
    };
    /// Имя файла в кавычках (внутри `""` — кавычка, как в текстах 1С).
    auto quoted = [&]() -> std::optional<std::u16string> {
        skip();
        if (i >= text.size() || text[i] != u'"') {
            return std::nullopt;
        }
        ++i;
        std::u16string out;
        while (i < text.size()) {
            if (text[i] == u'"') {
                if (i + 1 < text.size() && text[i + 1] == u'"') {
                    out.push_back(u'"');
                    i += 2;
                    continue;
                }
                ++i;
                return out;
            }
            out.push_back(text[i]);
            ++i;
        }
        return std::nullopt;
    };

    if (!accept(u'{')) {
        setError(error, u"Файл versions не начинается со списка");
        return false;
    }
    const std::optional<std::u16string> format = plain();
    if (!format.has_value() || !accept(u',')) {
        setError(error, u"Не удалось прочитать заголовок файла versions");
        return false;
    }
    const std::optional<std::u16string> countText = plain();
    if (!countText.has_value() || !accept(u',')) {
        setError(error, u"Не удалось прочитать число записей versions");
        return false;
    }
    std::uint64_t count = 0;
    for (const char16_t ch : *countText) {
        if (ch < u'0' || ch > u'9') {
            setError(error, u"Число записей versions не является числом");
            return false;
        }
        count = count * 10 + static_cast<std::uint64_t>(ch - u'0');
    }
    // За головой идёт пустая строка, затем пары «версия, имя файла».
    const std::optional<std::u16string> empty = quoted();
    if (!empty.has_value() || !empty->empty() || !accept(u',')) {
        setError(error, u"Не удалось прочитать файл versions");
        return false;
    }

    file.format = *format;
    file.files.clear();
    file.configurationVersion.clear();
    while (true) {
        skip();
        if (i >= text.size()) {
            setError(error, u"Файл versions не закрыт");
            return false;
        }
        if (text[i] == u'}') {
            ++i;
            break;
        }
        const std::optional<std::u16string> version = plain();
        if (!version.has_value()) {
            setError(error, u"Не удалось прочитать версию файла в versions");
            return false;
        }
        skip();
        if (i < text.size() && text[i] == u'}') {
            file.configurationVersion = *version;
            ++i;
            break;
        }
        if (!accept(u',')) {
            setError(error, u"Не удалось прочитать файл versions");
            return false;
        }
        const std::optional<std::u16string> name = quoted();
        if (!name.has_value()) {
            setError(error, u"Не удалось прочитать имя файла в versions");
            return false;
        }
        file.files.emplace_back(*name, *version);
        accept(u',');
    }
    if (file.files.size() + (file.configurationVersion.empty() ? 0u : 1u) != count) {
        setError(error, u"Число записей versions не совпадает с заголовком");
        return false;
    }
    return true;
}

/// Собирает файл `versions` в том же виде, в каком его пишет платформа.
std::u16string writeVersions(const VersionsFile& file) {
    const std::size_t items =
        file.files.size() + (file.configurationVersion.empty() ? std::size_t{0} : std::size_t{1});
    std::u16string text = u"{" + file.format + u"," + numberText(items) + u",\"\",";
    for (const auto& entry : file.files) {
        text += entry.second + u",\"" + entry.first + u"\",";
    }
    if (!file.configurationVersion.empty()) {
        text += file.configurationVersion;
    } else if (!text.empty() && text.back() == u',') {
        text.pop_back();
    }
    text += u"}";
    return text;
}

/// Добавляет запись в `versions`: пара «имя файла → версия», порядок по имени,
/// счётчик в заголовке и версия конфигурации — новые, как при сохранении
/// конфигурации платформой.
std::optional<std::u16string> addVersionEntry(std::u16string_view versionsText,
                                              const std::u16string& name,
                                              const std::u16string& version,
                                              std::u16string* error) {
    VersionsFile file;
    if (!readVersions(versionsText, file, error)) {
        return std::nullopt;
    }
    for (auto& entry : file.files) {
        if (entry.first == name) {
            setError(error, u"В файле versions уже есть запись «" + name + u"»");
            return std::nullopt;
        }
    }
    file.files.emplace_back(name, version);
    std::sort(file.files.begin(), file.files.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
    file.configurationVersion = v8::base::Guid::generate().toString();
    return writeVersions(file);
}

std::u16string buildCatalogText(const std::u16string& name, const std::u16string& uuid,
                                const std::array<std::u16string, 10>& ids) {
    const std::u16string crlf = u"\r\n";
    const std::u16string zero = u"00000000-0000-0000-0000-000000000000";
    std::u16string text;
    text += u"{1," + crlf;
    text += u"{57,";
    for (std::size_t k = 0; k < 8; ++k) {
        text += ids[k];
        text += u",";
    }
    text += crlf;
    text += u"{0," + crlf;
    text += u"{3," + crlf;
    text += u"{1,0," + uuid + u"},\"" + name + u"\"," + crlf;
    text += u"{0},\"\",0,0," + zero + u",0}" + crlf;
    text += u"},2,1," + crlf;
    text += u"{0,0},1,1,1,0,9,1,25,1,";
    for (int k = 0; k < 10; ++k) {
        text += zero;
        text += u",";
    }
    text += u"1," + crlf;
    text += u"{0,0},0," + ids[8] + u"," + ids[9] + u",0,0,0,0,2,0," + crlf;
    text += u"{1," + crlf;
    text += u"{0,2," + crlf;
    text += u"{\"#\",60ea359f-3a6e-48bb-8e71-d2a457572918," + crlf;
    text += u"{-3}" + crlf;
    text += u"}," + crlf;
    text += u"{\"#\",60ea359f-3a6e-48bb-8e71-d2a457572918," + crlf;
    text += u"{-2}" + crlf;
    text += u"}" + crlf;
    text += u"}" + crlf;
    text += u"},1,1," + crlf;
    for (int k = 0; k < 5; ++k) {
        text += u"{0}," + crlf;
    }
    text += u"{0},1," + crlf;
    text += u"{0," + crlf;
    text += u"{0}" + crlf;
    text += u"},2," + crlf;
    text += u"{1," + crlf;
    text += u"{0,0}" + crlf;
    text += u"},0," + crlf;
    text += u"{1,2,0},0,0,0,0},5," + crlf;
    text += u"{3daea016-69b7-4ed4-9453-127911372fe6,0}," + crlf;
    text += u"{4fe87c89-9ad4-43f6-9fdb-9dc83b3879c6,0}," + crlf;
    text += u"{932159f9-95b2-4e76-a8dd-8849fe5c5ded,0}," + crlf;
    text += u"{cf4abea7-37b2-11d4-940f-008048da11f9,0}," + crlf;
    text += u"{fdf816d2-1ead-11d5-b975-0050bae0a95d,0}" + crlf;
    text += u"}";
    return text;
}

/// Версия платформы, на которой снят шаблон конфигурации: попадает в файл
/// `version` и в свойства объекта конфигурации.  Платформа обновляет их сама
/// при первом сохранении конфигурации (ADR-0033).
constexpr std::uint32_t kTemplatePlatformVersion = 80327;

/// Текст файла `version`: версия формата конфигурации и версия платформы.
std::u16string buildVersionFileText() {
    const std::u16string crlf = u"\r\n";
    std::u16string text;
    text += u"{" + crlf;
    text += u"{216,0," + crlf;
    text += u"{" + numberText(kTemplatePlatformVersion) + u",0}" + crlf;
    text += u"}" + crlf;
    text += u"}";
    return text;
}

/// Текст файла языка: идентификатор, имя и код (`ru`), как у файла, который
/// платформа пишет для языка по умолчанию.
std::u16string buildLanguageText(const std::u16string& name, const std::u16string& code,
                                 const std::u16string& uuid) {
    const std::u16string crlf = u"\r\n";
    const std::u16string zero = u"00000000-0000-0000-0000-000000000000";
    std::u16string text;
    text += u"{1," + crlf;
    text += u"{0," + crlf;
    text += u"{3," + crlf;
    text += u"{1,0," + uuid + u"},\"" + name + u"\"," + crlf;
    text +=
        u"{1,\"" + code + u"\",\"" + name + u"\"},\"\",0,0," + zero + u",0},\"" + code + u"\"},0}";
    return text;
}

/// Appends one row of a file table (`CONFIG`, `CONFIGSAVE`) and stores its
/// already compressed payload.
bool appendFileRow(DatabaseEditor& editor, std::u16string_view tableName,
                   const std::u16string& name, const std::u16string& attributes,
                   const std::u16string& dataSize, const std::u16string& partNo,
                   std::span<const std::uint8_t> stored, std::u16string* error) {
    const std::u16string now = currentTimestamp();
    v8::storage::FieldValues values;
    values.emplace_back(u"FILENAME", name);
    values.emplace_back(u"CREATION", now);
    values.emplace_back(u"MODIFIED", now);
    values.emplace_back(u"ATTRIBUTES", attributes.empty() ? u"0" : attributes);
    values.emplace_back(u"DATASIZE", dataSize);
    values.emplace_back(u"PARTNO", partNo.empty() ? u"0" : partNo);
    std::uint32_t record = 0;
    if (!editor.appendRecord(tableName, values, &record, error)) {
        return false;
    }
    return editor.setBlob(tableName, record, u"BINARYDATA", stored, error);
}

/// Replaces the payload of an existing file row and keeps `DATASIZE` and
/// `MODIFIED` in sync with it.
bool replaceFileRow(DatabaseEditor& editor, std::u16string_view tableName, const FileRow& row,
                    std::span<const std::uint8_t> stored, std::uint64_t payloadSize,
                    std::u16string* error) {
    if (!editor.setBlob(tableName, row.record, u"BINARYDATA", stored, error)) {
        return false;
    }
    if (!editor.setField(tableName, row.record, u"DATASIZE", numberText(payloadSize), error)) {
        return false;
    }
    return editor.setField(tableName, row.record, u"MODIFIED", currentTimestamp(), error);
}

/// UUID of the root object of the configuration, from the `root` file.
std::optional<std::u16string> rootObjectUuid(std::u16string_view rootText) {
    if (rootText.size() < 4 || rootText[0] != u'{' || rootText[1] != u'2') {
        return std::nullopt;
    }
    const std::size_t start = rootText.find(u',');
    if (start == std::u16string_view::npos) {
        return std::nullopt;
    }
    std::size_t i = start + 1;
    while (i < rootText.size() &&
           (rootText[i] == u' ' || rootText[i] == u'\r' || rootText[i] == u'\n')) {
        ++i;
    }
    const std::size_t uuidStart = i;
    while (i < rootText.size() && rootText[i] != u',' && rootText[i] != u'}') {
        ++i;
    }
    if (i == uuidStart) {
        return std::nullopt;
    }
    return std::u16string(rootText.substr(uuidStart, i - uuidStart));
}

/// UUID самого объекта конфигурации (не файла root): в описателе root он
/// записан как `{1,0,<uuid>},"Имя",…`.  От него строятся имена корневых
/// модулей `<uuid>.0/.5/.6/.7`.
std::optional<std::u16string> configurationObjectUuid(std::u16string_view metadataText) {
    const std::size_t marker = metadataText.find(u"{1,0,");
    if (marker == std::u16string_view::npos) {
        return std::nullopt;
    }
    std::size_t i = marker + 5;
    const std::size_t start = i;
    while (i < metadataText.size() && metadataText[i] != u'}' && metadataText[i] != u',') {
        ++i;
    }
    if (i == start || i >= metadataText.size() || metadataText[i] != u'}') {
        return std::nullopt;
    }
    return std::u16string(metadataText.substr(start, i - start));
}

/// What has to change in the configuration when a catalog is added: the new
/// object text plus the refreshed object list and `versions` file.
struct PreparedCatalog {
    std::u16string name;
    std::u16string uuid;
    std::u16string catalogText;
    std::u16string configText;
    std::u16string versionsText;
};

/// Validates the draft against the rows of the current configuration and
/// builds every text the change needs.
bool prepareCatalog(const std::vector<FileRow>& rows, std::u16string_view configUuid,
                    const CatalogDraft& draft, PreparedCatalog& prepared, std::u16string* error) {
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidCatalogName(name, error)) {
        return false;
    }
    const FileRow* configRow = findFile(rows, configUuid);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (configRow == nullptr || versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + std::u16string(configUuid) +
                            u" или файла versions");
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    if (!configText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }

    // A catalog name must be free within the catalogs of this configuration.
    for (const FileRow& row : rows) {
        if (!isBareGuidName(row.name) || row.name == configUuid) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> existing = catalogName(*text);
        if (existing.has_value() && v8::base::equalsIgnoreCase(*existing, name)) {
            setError(error, u"Справочник «" + name + u"» уже есть в конфигурации");
            return false;
        }
    }

    std::u16string uuid = draft.uuid;
    if (uuid.empty()) {
        uuid = v8::base::Guid::generate().toString();
    } else if (!v8::base::Guid::parse(uuid).has_value()) {
        setError(error, u"Идентификатор «" + uuid + u"» не является UUID");
        return false;
    }
    if (findFile(rows, uuid) != nullptr) {
        setError(error, u"Файл с идентификатором " + uuid + u" уже есть в конфигурации");
        return false;
    }

    std::array<std::u16string, 10> ids;
    for (std::u16string& id : ids) {
        id = v8::base::Guid::generate().toString();
    }
    prepared.name = name;
    prepared.uuid = uuid;
    prepared.catalogText = buildCatalogText(name, uuid, ids);
    const std::optional<std::u16string> updatedConfig = addToCatalogList(*configText, uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        addVersionEntry(*versionsText, uuid, v8::base::Guid::generate().toString(), error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    prepared.configText = *updatedConfig;
    prepared.versionsText = *updatedVersions;
    return true;
}

/// Bounds of the two-level list `{outer,{inner,item,item}}` used by `DBSCHEMA`
/// and `DBNames`: the counter spans and the `}` that closes the inner list.
struct ListBounds {
    std::size_t outerStart = 0;
    std::size_t outerEnd = 0;
    std::size_t innerStart = 0;
    std::size_t innerEnd = 0;
    std::size_t innerClose = 0;
};

void skipSpace(std::u16string_view text, std::size_t& i) {
    while (i < text.size() &&
           (text[i] == u' ' || text[i] == u'\r' || text[i] == u'\n' || text[i] == u'\t')) {
        ++i;
    }
}

std::optional<std::uint64_t> readNumber(std::u16string_view text, std::size_t& i) {
    if (i >= text.size() || text[i] < u'0' || text[i] > u'9') {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    while (i < text.size() && text[i] >= u'0' && text[i] <= u'9') {
        value = value * 10 + static_cast<std::uint64_t>(text[i] - u'0');
        ++i;
    }
    return value;
}

bool findTwoLevelList(std::u16string_view text, ListBounds& bounds, std::u16string* error) {
    std::size_t i = 0;
    skipSpace(text, i);
    if (i >= text.size() || text[i] != u'{') {
        setError(error, u"Текст схемы не начинается со списка");
        return false;
    }
    ++i;
    skipSpace(text, i);
    bounds.outerStart = i;
    if (!readNumber(text, i).has_value()) {
        setError(error, u"Не удалось прочитать счётчик текста схемы");
        return false;
    }
    bounds.outerEnd = i;
    skipSpace(text, i);
    if (i >= text.size() || text[i] != u',') {
        setError(error, u"Не удалось прочитать счётчик текста схемы");
        return false;
    }
    ++i;
    skipSpace(text, i);
    if (i >= text.size() || text[i] != u'{') {
        setError(error, u"В тексте схемы нет списка элементов");
        return false;
    }
    const std::size_t innerOpen = i;
    ++i;
    skipSpace(text, i);
    bounds.innerStart = i;
    if (!readNumber(text, i).has_value()) {
        setError(error, u"Не удалось прочитать число элементов схемы");
        return false;
    }
    bounds.innerEnd = i;

    std::size_t depth = 0;
    bool quoted = false;
    for (std::size_t k = innerOpen; k < text.size(); ++k) {
        const char16_t ch = text[k];
        if (quoted) {
            if (ch == u'"') {
                if (k + 1 < text.size() && text[k + 1] == u'"') {
                    ++k;
                    continue;
                }
                quoted = false;
            }
            continue;
        }
        if (ch == u'"') {
            quoted = true;
            continue;
        }
        if (ch == u'{') {
            ++depth;
            continue;
        }
        if (ch == u'}') {
            --depth;
            if (depth == 0) {
                bounds.innerClose = k;
                return true;
            }
        }
    }
    setError(error, u"Список элементов схемы не закрыт");
    return false;
}

/// Appends one item to the inner list of a two-level 1C text and replaces both
/// counters.  The formatting of the platform is preserved: items are separated
/// by a comma and a CRLF.
std::u16string appendListItem(std::u16string_view text, const ListBounds& bounds,
                              std::uint64_t newOuter, std::uint64_t newInner,
                              std::u16string_view item) {
    const std::uint64_t innerCount = [&]() {
        std::size_t i = bounds.innerStart;
        return readNumber(text, i).value_or(0);
    }();
    // The platform keeps a CRLF between the last item and the closing brace:
    // the new item goes right after the last one, before that line break.
    std::size_t last = bounds.innerClose;
    while (last > bounds.innerEnd &&
           (text[last - 1] == u'\r' || text[last - 1] == u'\n' || text[last - 1] == u' ')) {
        --last;
    }
    std::u16string result(text.substr(0, bounds.outerStart));
    result += numberText(newOuter);
    result += text.substr(bounds.outerEnd, bounds.innerStart - bounds.outerEnd);
    result += numberText(newInner);
    result += text.substr(bounds.innerEnd, last - bounds.innerEnd);
    if (innerCount != 0) {
        result += u",";
    }
    result += u"\r\n";
    result += item;
    result += text.substr(last);
    return result;
}

std::uint64_t counterAt(std::u16string_view text, std::size_t start) {
    std::size_t i = start;
    return readNumber(text, i).value_or(0);
}

/// Name of the physical table the platform gives the catalog.
std::u16string catalogTableName(std::uint32_t number) {
    return u"_Reference" + numberText(number);
}

/// Name the platform uses for the same table inside `DBSCHEMA`: without the
/// leading underscore, the table kind is `Reference`.
std::u16string schemaTableName(std::uint32_t number) {
    return u"Reference" + numberText(number);
}

/// Descriptor of a catalog table with the standard `Код`/`Наименование`
/// fields, as the platform writes it (`{"Files",0,0,0}` is patched later).
/// Unlike the configuration texts, table descriptors use plain LF line ends.
std::u16string buildTableDescriptor(std::uint32_t number) {
    const std::u16string table = catalogTableName(number);
    const std::u16string crlf = u"\n";
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += u"{\"_IDRREF\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_VERSION\",\"RV\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_MARKED\",\"L\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_PREDEFINEDID\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_CODE\",\"NVC\",0," + numberText(kCatalogCodeLength) + u",0,\"CI\"}," + crlf;
    text += u"{\"_DESCRIPTION\",\"NVC\",0," + numberText(kCatalogDescriptionLength) +
            u",0,\"CI\"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    text += u"{\"_IDRREFIDX\",1," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"_REFERENCE" + numberText(number) + u"_1\",0," + crlf;
    text += u"{\"_PREDEFINEDID\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"_REFERENCE" + numberText(number) + u"_2\",1," + crlf;
    text += u"{\"_CODE\"," + numberText(kCatalogCodeLength) + u"}," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"_REFERENCE" + numberText(number) + u"_3\",1," + crlf;
    text += u"{\"_DESCRIPTION\"," + numberText(kCatalogDescriptionLength) + u"}," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

std::u16string attributeFieldName(std::uint32_t number, AttributeKind kind);
bool isCompositeReference(const AttributeResult& attribute);
std::vector<std::u16string> attributeFieldLines(std::uint32_t number,
                                                const AttributeResult& attribute);

/// Коллекции описателя табличной части: у справочника и у документа они
/// разные (замеры ADR-0044 и ADR-0116), а реквизиты строки — одна и та же
/// коллекция `888744e1-…`.
constexpr std::u16string_view kTabularSectionsCollection =
    u"932159f9-95b2-4e76-a8dd-8849fe5c5ded";
/// Коллекция табличных частей документа: `{21c53e09,…}` вместо справочной.
constexpr std::u16string_view kDocumentTabularSectionsCollection =
    u"21c53e09-8950-4b5e-a6a0-1054f1bbc274";
constexpr std::u16string_view kTabularAttributesCollection =
    u"888744e1-b616-11d4-9436-004095e12fc7";

/// Владелец табличной части: справочник (`_Reference<NN>_VT<M>`) или
/// документ (`_Document<NN>_VT<M>`).  Различия — коллекция описателя, имя
/// заголовка элемента и суффикс индекса; поля таблицы, дескриптор, запись
/// `DBSCHEMA` и строки `DBNames` строятся одним кодом (ADR-0044, ADR-0116).
struct TabularOwnerProfile {
    /// Вид записи `DBNames`: `Reference` или `Document`.
    const char16_t* dbKind;
    /// Префикс физической таблицы владельца: `_Reference` или `_Document`.
    std::u16string tablePrefix;
    /// Префикс имени владельца в `DBSCHEMA`: `Reference` или `Document`.
    std::u16string schemaPrefix;
    /// «справочника» / «документа» — для сообщений.
    std::u16string title;
    std::u16string_view collection;
    /// Первое число элемента ТЧ: `{1,{11,…}}` у справочника и `{2,{11,…}}`
    /// у документа.
    char16_t itemHead;
    /// Число после блока `{11,…}`: `0` у справочника, `5` у документа.
    char16_t itemTail;
    /// Суффикс служебного индекса таблицы ТЧ: `_SK` / `_INTKEYIND` — так
    /// платформа называет их в своих дескрипторах.
    std::u16string_view indexSuffix;
};

const TabularOwnerProfile kCatalogTabularOwner{u"Reference", u"_Reference", u"Reference",
                                               u"справочника", kTabularSectionsCollection,
                                               u'1', u'0', u"_SK"};
const TabularOwnerProfile kDocumentTabularOwner{u"Document", u"_Document", u"Document",
                                                u"документа",
                                                kDocumentTabularSectionsCollection, u'2', u'5',
                                                u"_INTKEYIND"};

/// Имя поля-владельца в таблице ТЧ: `_REFERENCE63_IDRREF`, `_DOCUMENT75_IDRREF`.
std::u16string tabularOwnerField(const TabularOwnerProfile& profile, std::uint32_t number) {
    std::u16string prefix = profile.tablePrefix;
    for (char16_t& ch : prefix) {
        if (ch >= u'a' && ch <= u'z') {
            ch = static_cast<char16_t>(ch - u'a' + u'A');
        }
    }
    return prefix + numberText(number) + u"_IDRREF";
}

/// Тип поля реквизита ТЧ в `DBSCHEMA`.
std::u16string tabularSchemaType(const AttributeResult& attribute) {
    switch (attribute.kind) {
    case AttributeKind::Number:
        return u"{\"N\"," + numberText(attribute.digits) + u"," +
               numberText(attribute.fraction) + u",\"\",0}";
    case AttributeKind::Date:
        return u"{\"D\",0,0,\"\",0}";
    case AttributeKind::Boolean:
        return u"{\"L\",0,0,\"\",0}";
    case AttributeKind::Reference:
        if (isCompositeReference(attribute)) {
            return u"{2,\r\n{\"E\",0,0,\"\",0},\r\n{\"R\",0,0,\"\",4}\r\n}";
        }
        return u"{\"R\",0,0,\"" + attribute.referenceTable + u"\",3}";
    case AttributeKind::String:
    default:
        return u"{\"S\"," + numberText(0x80000000ull + attribute.length) + u",0,\"\",0}";
    }
}

/// Дескриптор таблицы ТЧ: владелец, ключ строки, номер строки и реквизиты.
/// Индекс — единственный служебный (`<таблица>_SK` у справочника,
/// `<таблица>_INTKEYIND` у документа) по владельцу и `_KEYFIELD`.
std::u16string buildTabularDescriptor(
    const TabularOwnerProfile& profile, std::uint32_t ownerNumber, std::uint32_t tableNumber,
    std::uint32_t lineNumber,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& attributes) {
    const std::u16string crlf = u"\n";
    const std::u16string table = profile.tablePrefix + numberText(ownerNumber) + u"_VT" +
                                 numberText(tableNumber);
    const std::u16string owner = tabularOwnerField(profile, ownerNumber);
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += u"{\"" + owner + u"\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_KEYFIELD\",\"B\",0,4,0,\"CS\"}," + crlf;
    text += u"{\"_LINENO" + numberText(lineNumber) + u"\",\"N\",0,5,0,\"CS\"}";
    for (const auto& [fieldNumber, attribute] : attributes) {
        for (const std::u16string& line : attributeFieldLines(fieldNumber, attribute)) {
            text += u"," + crlf + line;
        }
    }
    text += crlf + u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    std::u16string indexTable = table;
    for (char16_t& ch : indexTable) {
        if (ch >= u'a' && ch <= u'z') {
            ch = static_cast<char16_t>(ch - u'a' + u'A');
        }
    }
    text += u"{\"" + indexTable + std::u16string(profile.indexSuffix) + u"\",1," + crlf;
    text += u"{\"" + owner + u"\",16}," + crlf;
    text += u"{\"_KEYFIELD\",4}" + crlf;
    text += u"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

/// Запись таблицы ТЧ в `DBSCHEMA`: `{"VT80","I",0,"Reference63",{…}}`;
/// владелец — справочник (`Reference63`) или документ (`Document75`).
std::u16string buildTabularSchemaEntry(
    const TabularOwnerProfile& profile, std::uint32_t ownerNumber, std::uint32_t tableNumber,
    std::uint32_t lineNumber,
    const std::vector<std::pair<std::uint32_t, AttributeResult>>& attributes) {
    const std::u16string crlf = u"\r\n";
    std::u16string text;
    text += u"{\"VT" + numberText(tableNumber) + u"\",\"I\",0,\"" + profile.schemaPrefix +
            numberText(ownerNumber) + u"\"," + crlf;
    text += u"{" + numberText(static_cast<std::uint32_t>(attributes.size()) + 1) + u"," + crlf;
    text += u"{\"LineNo" + numberText(lineNumber) + u"\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"N\",5,0,\"\",0}" + crlf;
    text += u"},\"\",0}";
    for (const auto& [fieldNumber, attribute] : attributes) {
        text += u"," + crlf;
        text += u"{\"Fld" + numberText(fieldNumber) + u"\",0," + crlf;
        if (isCompositeReference(attribute)) {
            // У составной ссылки узел типа сразу список `{2,{"E",…},{"R",…}}`.
            text += tabularSchemaType(attribute) + u",\"\",0}";
            continue;
        }
        text += u"{1," + crlf;
        text += tabularSchemaType(attribute) + crlf;
        text += u"},\"\",0}";
    }
    text += crlf + u"}," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},1,\"S\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// Key layout of the four indexes of a catalog table.
std::vector<v8::storage::NewTableIndex> catalogIndexes() {
    return {
        {16, true},
        {16, false},
        {stringKeyWidth(kCatalogCodeLength) + 16, true},
        {stringKeyWidth(kCatalogDescriptionLength) + 16, true},
    };
}

/// One `DBSCHEMA` item for a catalog table.
std::u16string buildSchemaEntry(std::uint32_t number) {
    const std::u16string table = schemaTableName(number);
    const std::u16string crlf = u"\r\n";
    std::u16string text;
    text += u"{\"" + table + u"\",\"N\"," + numberText(number) + u",\"\"," + crlf;
    text += u"{6," + crlf;
    text += u"{\"ID\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"R\",0,0,\"" + table + u"\",2}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Version\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"V\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Marked\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"L\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"PredefinedID\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"B\",16,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Code\",0," + crlf;
    text += u"{1," + crlf;
    // "S" with the high bit set: a variable-length string, 9 characters.
    text += u"{\"S\"," + numberText(0x80000000ull + kCatalogCodeLength) + u",0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Description\",0," + crlf;
    text += u"{1," + crlf;
    text +=
        u"{\"S\"," + numberText(0x80000000ull + kCatalogDescriptionLength) + u",0,\"\",0}" + crlf;
    text += u"},\"\",0}" + crlf;
    text += u"}," + crlf;
    text += u"{0}," + crlf;
    text += u"{3," + crlf;
    text += u"{\"ByPredefinedIDNotUniq\",0," + crlf;
    text += u"{1,\"PredefinedID\"},0,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"Code\",1," + crlf;
    text += u"{2,\"Code\",\"ID\"},0,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"Descr\",1," + crlf;
    text += u"{2,\"Description\",\"ID\"},0,0,0," + crlf;
    text += u"{0},0,0}" + crlf;
    text += u"},1,\"R\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// Length of the standard `Номер` of a document the engine creates: the
/// platform default of a document with `NumberType=String` (ADR-0113).
constexpr std::uint32_t kDocumentNumberLength = 9;

/// Physical table of the document, e.g. `_Document72`.
std::u16string documentTableName(std::uint32_t number) {
    return u"_Document" + numberText(number);
}

/// Name the platform uses for the same table inside `DBSCHEMA`: without the
/// leading underscore, the table kind is `Document`.
std::u16string documentSchemaTableName(std::uint32_t number) {
    return u"Document" + numberText(number);
}

/// Descriptor of a document table with the standard fields of a document and
/// its two indexes, as the platform writes it (`{"Files",0,0,0}` is patched
/// later).  Field types are the platform spellings: `DT` for `Дата`,
/// `NVC` for the variable-length `Номер`, `RV` for the version.
std::u16string buildDocumentTableDescriptor(std::uint32_t number) {
    const std::u16string table = documentTableName(number);
    const std::u16string crlf = u"\n";
    std::u16string indexTable = table;
    for (char16_t& ch : indexTable) {
        if (ch >= u'a' && ch <= u'z') {
            ch = static_cast<char16_t>(ch - u'a' + u'A');
        }
    }
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += u"{\"_IDRREF\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_VERSION\",\"RV\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_MARKED\",\"L\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_DATE_TIME\",\"DT\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_NUMBER\",\"NVC\",0," + numberText(kDocumentNumberLength) + u",0,\"CI\"}," + crlf;
    text += u"{\"_POSTED\",\"L\",0,0,0,\"CS\"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    text += u"{\"_IDRREFIDX\",1," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + indexTable + u"_BYDOCNUM_SR\",0," + crlf;
    text += u"{\"_NUMBER\"," + numberText(kDocumentNumberLength) + u"}," + crlf;
    text += u"{\"_IDRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + indexTable + u"_BYDOCDATE_TRL\",0," + crlf;
    text += u"{\"_DATE_TIME\",0}," + crlf;
    text += u"{\"_IDRREF\",16}," + crlf;
    text += u"{\"_MARKED\",0}" + crlf;
    text += u"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

/// Key layout of the three indexes of a document table: the reference, the
/// number with the reference (`ByDocNum`) and the date, marked flag and
/// reference (`ByDocDate`).
std::vector<v8::storage::NewTableIndex> documentIndexes() {
    return {
        {16, true},
        {stringKeyWidth(kDocumentNumberLength) + 16, false},
        // Дата занимает 7 байт ключа, признак пометки удаления — 1.
        {7 + 16 + 1, false},
    };
}

/// One `DBSCHEMA` item for a document table: the platform calls the table kind
/// `Document` and numbers the indexes `ByDocNum`/`ByDocDate` (ADR-0113).
std::u16string buildDocumentSchemaEntry(std::uint32_t number) {
    const std::u16string table = documentSchemaTableName(number);
    const std::u16string crlf = u"\r\n";
    std::u16string text;
    text += u"{\"" + table + u"\",\"N\"," + numberText(number) + u",\"\"," + crlf;
    text += u"{6," + crlf;
    text += u"{\"ID\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"R\",0,0,\"" + table + u"\",2}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Version\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"V\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Marked\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"L\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Date_Time\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"T\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Number\",0," + crlf;
    text += u"{1," + crlf;
    // "S" with the high bit set: a variable-length string, 9 characters.
    text += u"{\"S\"," + numberText(0x80000000ull + kDocumentNumberLength) + u",0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Posted\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"L\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}" + crlf;
    text += u"}," + crlf;
    text += u"{0}," + crlf;
    text += u"{2," + crlf;
    text += u"{\"ByDocNum\",1," + crlf;
    text += u"{2,\"Number\",\"ID\"},0,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"ByDocDate\",1," + crlf;
    text += u"{3,\"Date_Time\",\"ID\",\"Marked\"},0,0,0," + crlf;
    text += u"{0},0,0}" + crlf;
    text += u"},1,\"R\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// One `DBNames` item: the metadata object, its table kind and table number.
std::u16string buildDbNamesEntry(const std::u16string& objectUuid, std::u16string_view tableKind,
                                 std::uint32_t number) {
    return u"{" + objectUuid + u",\"" + std::u16string(tableKind) + u"\"," +
           numberText(number) + u"}";
}

/// Добавляет произвольную запись в конец `DBNames`, не трогая счётчики.
std::u16string appendDbNamesEntryText(std::u16string_view names, std::u16string_view entry) {
    std::u16string result(names);
    const std::size_t close = result.rfind(u"}\r\n}");
    if (close == std::u16string::npos) {
        return result;
    }
    result.insert(close, u",\r\n" + std::u16string(entry));
    return result;
}

/// Ставит оба счётчика `DBNames`: внешний — максимальный занятый номер,
/// внутренний — число записей.
std::u16string setDbNamesCounters(std::u16string_view names, std::uint32_t outer,
                                  std::uint32_t inner) {
    std::u16string result(names);
    std::size_t i = 1;
    std::size_t start = i;
    while (i < result.size() && result[i] >= u'0' && result[i] <= u'9') {
        ++i;
    }
    result.replace(start, i - start, numberText(outer));
    std::size_t second = result.find(u'{', 1);
    if (second == std::u16string::npos) {
        return result;
    }
    ++second;
    start = second;
    while (second < result.size() && result[second] >= u'0' && result[second] <= u'9') {
        ++second;
    }
    result.replace(start, second - start, numberText(inner));
    return result;
}

/// Reads the blob of the live row that holds 1C text; `inflated` selects
/// between a plain payload (`DBSCHEMA`) and a raw-deflate one (`PARAMS`).
bool readTextRow(const Table& table, std::u16string_view fieldName, bool inflated,
                 std::u16string& text, std::uint32_t& record, std::u16string* error) {
    const std::optional<std::size_t> index = fieldIndex(table, fieldName);
    if (!index.has_value()) {
        setError(error, u"В таблице " + table.name() + u" нет поля " + std::u16string(fieldName));
        return false;
    }
    for (std::uint32_t row = 0; row < table.recordCount(); ++row) {
        v8::storage::Record values;
        if (!table.readRecord(row, values, error)) {
            return false;
        }
        if (values.deleted) {
            continue;
        }
        const Value& value = values.values[*index];
        if (value.kind != ValueKind::Image || value.blob.empty()) {
            continue;
        }
        std::vector<std::uint8_t> stored;
        if (!table.readBlob(value.blob, stored, error)) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        if (inflated) {
            const std::optional<std::vector<std::uint8_t>> unpacked =
                v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, error);
            if (!unpacked.has_value()) {
                continue;
            }
            payload = *unpacked;
        } else {
            payload = std::move(stored);
        }
        std::optional<std::u16string> decoded = cf::decodeText(payload);
        if (!decoded.has_value()) {
            continue;
        }
        text = std::move(*decoded);
        record = row;
        return true;
    }
    setError(error, u"В таблице " + table.name() + u" нет строки с текстом в поле " +
                        std::u16string(fieldName));
    return false;
}

/// Finds the `DBNames` row of `PARAMS` (the only text there that lists the
/// system tables) and returns its text and physical row.
bool readDbNames(DatabaseEditor& editor, std::u16string& text, std::uint32_t& record,
                 std::u16string* error) {
    const Table* params = editor.findTable(kParamsTable);
    if (params == nullptr) {
        setError(error, u"В базе нет таблицы PARAMS");
        return false;
    }
    const std::optional<std::size_t> index = fieldIndex(*params, u"BINARYDATA");
    if (!index.has_value()) {
        setError(error, u"В таблице PARAMS нет поля BINARYDATA");
        return false;
    }
    for (std::uint32_t row = 0; row < params->recordCount(); ++row) {
        v8::storage::Record values;
        if (!params->readRecord(row, values, error)) {
            return false;
        }
        if (values.deleted) {
            continue;
        }
        const Value& value = values.values[*index];
        if (value.kind != ValueKind::Image || value.blob.empty()) {
            continue;
        }
        std::vector<std::uint8_t> stored;
        if (!params->readBlob(value.blob, stored, error)) {
            return false;
        }
        const std::optional<std::vector<std::uint8_t>> unpacked =
            v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, nullptr);
        // Наша запись схемы и DBNames хранит текст без сжатия, и платформа
        // такое читает; поэтому некорректный deflate — это просто «без сжатия».
        const std::vector<std::uint8_t>& payload = unpacked.has_value() ? *unpacked : stored;
        std::optional<std::u16string> decoded = cf::decodeText(payload);
        if (!decoded.has_value() || decoded->find(u"\"STTSettings\"") == std::u16string::npos) {
            continue;
        }
        text = std::move(*decoded);
        record = row;
        return true;
    }
    setError(error, u"В таблице PARAMS не найдена строка DBNames");
    return false;
}

/// Inserts the new table into `DBSCHEMA` and copies the result into the
/// `CURRENTSCHEMA` cache of `SCHEMASTORAGE`: the platform keeps both files
/// byte-identical.
bool addSchemaEntryText(DatabaseEditor& editor, std::u16string_view entry,
                        std::u16string* error) {
    const Table* schema = editor.findTable(kSchemaTable);
    if (schema == nullptr) {
        setError(error, u"В базе нет таблицы DBSCHEMA");
        return false;
    }
    std::u16string schemaText;
    std::uint32_t schemaRecord = 0;
    if (!readTextRow(*schema, u"SERIALIZEDDATA", false, schemaText, schemaRecord, error)) {
        return false;
    }
    ListBounds bounds;
    if (!findTwoLevelList(schemaText, bounds, error)) {
        return false;
    }
    const std::uint64_t count = counterAt(schemaText, bounds.innerStart);
    const std::u16string updated =
        appendListItem(schemaText, bounds, counterAt(schemaText, bounds.outerStart), count + 1,
                       entry);
    const std::vector<std::uint8_t> bytes = encodePayload(updated);
    if (!editor.setBlob(kSchemaTable, schemaRecord, u"SERIALIZEDDATA", bytes, error)) {
        return false;
    }

    const Table* storage = editor.findTable(kSchemaStorageTable);
    if (storage == nullptr) {
        setError(error, u"В базе нет таблицы SCHEMASTORAGE");
        return false;
    }
    std::u16string cached;
    std::uint32_t cacheRecord = 0;
    if (!readTextRow(*storage, u"CURRENTSCHEMA", false, cached, cacheRecord, error)) {
        return false;
    }
    return editor.setBlob(kSchemaStorageTable, cacheRecord, u"CURRENTSCHEMA", bytes, error);
}

bool addTableToSchema(DatabaseEditor& editor, std::uint32_t number, std::u16string* error) {
    return addSchemaEntryText(editor, buildSchemaEntry(number), error);
}

/// Appends the catalog to `DBNames`: the inner counter grows by one, the outer
/// one by two (the platform reserves a number per restructure, measured on
/// 8.3.27) and the new table takes the next free number.
bool addTableToDbNames(DatabaseEditor& editor, const std::u16string& dbNamesText,
                       std::uint32_t dbNamesRecord, const std::u16string& objectUuid,
                       std::u16string_view tableKind, std::uint32_t number,
                       std::uint64_t outerStep, std::u16string* error) {
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    const std::uint64_t inner = counterAt(dbNamesText, bounds.innerStart);
    const std::uint64_t outer = counterAt(dbNamesText, bounds.outerStart);
    const std::u16string updated = appendListItem(dbNamesText, bounds, outer + outerStep,
                                                  inner + 1,
                                                  buildDbNamesEntry(objectUuid, tableKind, number));
    const std::vector<std::uint8_t> bytes = encodePayload(updated);
    const std::vector<std::uint8_t> stored = v8::storage::deflateStored(bytes);
    return editor.setBlob(kParamsTable, dbNamesRecord, u"BINARYDATA", stored, error);
}

/// Создаёт физическую таблицу документа вместе с записями `DBSCHEMA` и
/// `DBNames` (ADR-0113).  Номер таблицы — следующий после счётчика `DBNames`;
/// счётчик растёт на единицу: замер 8.3.27 показал, что платформа при
/// добавлении документа в применённую конфигурацию занимает ровно один номер,
/// в отличие от справочника, который резервирует ещё один.
bool createDocumentTable(DatabaseEditor& editor, const std::u16string& objectUuid,
                         std::uint32_t* tableNumber, std::u16string* error) {
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    const std::uint64_t number = counterAt(dbNamesText, bounds.outerStart) + 1;
    const auto table = static_cast<std::uint32_t>(number);
    const std::u16string tableName = documentTableName(table);
    if (editor.findTable(tableName) != nullptr) {
        setError(error, u"Таблица " + tableName + u" уже есть в базе");
        return false;
    }
    v8::storage::NewTableSpec spec;
    spec.descriptor = buildDocumentTableDescriptor(table);
    spec.indexes = documentIndexes();
    v8::storage::TableLocations locations;
    if (!editor.createTable(spec, &locations, error)) {
        return false;
    }
    if (!addSchemaEntryText(editor, buildDocumentSchemaEntry(table), error)) {
        return false;
    }
    if (!addTableToDbNames(editor, dbNamesText, dbNamesRecord, objectUuid, u"Document", table, 1,
                           error)) {
        return false;
    }
    if (tableNumber != nullptr) {
        *tableNumber = table;
    }
    return true;
}

/// Длина стандартного `Номера` журнала: та же настройка нумерации, что у
/// документа с нумерацией по умолчанию (замер ADR-0114).
constexpr std::uint32_t kDocumentJournalNumberLength = 9;

/// Физическая таблица журнала документов, e.g. `_DocumentJournal202`.
std::u16string documentJournalTableName(std::uint32_t number) {
    return u"_DocumentJournal" + numberText(number);
}

/// Имя, которым платформа называет ту же таблицу в `DBSCHEMA`: без
/// подчёркивания, вид таблицы `DocumentJournal` (ADR-0114).
std::u16string documentJournalSchemaTableName(std::uint32_t number) {
    return u"DocumentJournal" + numberText(number);
}

/// Descriptor of a document journal table (ADR-0114): the journal row is a
/// document reference plus the standard document fields, and the platform keys
/// it by the document (`_DOCUMENTTREF`/`_DOCUMENTRREF`) and by the date with
/// the marked flag.  Field types are the platform spellings: `DT` for `Дата`,
/// `NVC` for the variable-length `Номер`.
std::u16string buildDocumentJournalTableDescriptor(std::uint32_t number) {
    const std::u16string table = documentJournalTableName(number);
    // Имена индексов платформа сокращает до `_DOCUMENTJ<номер>`.
    const std::u16string indexPrefix = u"_DOCUMENTJ" + numberText(number);
    const std::u16string crlf = u"\n";
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += u"{\"_DOCUMENTTREF\",\"B\",0,4,0,\"CS\"}," + crlf;
    text += u"{\"_DOCUMENTRREF\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_DATE_TIME\",\"DT\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_MARKED\",\"L\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_POSTED\",\"L\",0,0,0,\"CS\"}," + crlf;
    text +=
        u"{\"_NUMBER\",\"NVC\",0," + numberText(kDocumentJournalNumberLength) + u",0,\"CI\"}" +
        crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    text += u"{\"" + indexPrefix + u"_BYDOC_R\",0," + crlf;
    text += u"{\"_DOCUMENTTREF\",4}," + crlf;
    text += u"{\"_DOCUMENTRREF\",16}" + crlf;
    text += u"}," + crlf;
    text += u"{\"" + indexPrefix + u"_BYDOCDATE_TRL\",0," + crlf;
    text += u"{\"_DATE_TIME\",0}," + crlf;
    text += u"{\"_DOCUMENTTREF\",4}," + crlf;
    text += u"{\"_DOCUMENTRREF\",16}," + crlf;
    text += u"{\"_MARKED\",0}" + crlf;
    text += u"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

/// Key layout of the two indexes of a journal table: the document (a type
/// number of 4 bytes and the reference) and the date, marked flag and
/// document.  Neither index is unique: one document is listed in the journal
/// once per its own row, but a journal row is keyed by the document pair.
std::vector<v8::storage::NewTableIndex> documentJournalIndexes() {
    return {
        {4 + 16, false},
        // Дата занимает 7 байт ключа, признак пометки удаления — 1.
        {7 + 4 + 16 + 1, false},
    };
}

/// One `DBSCHEMA` item for a journal table: the platform calls the table kind
/// `DocumentJournal` and numbers the indexes `ByDoc`/`ByDocDate` (ADR-0114).
/// Поле документа записано как `{"R",0,0,"",4}`: журнал ссылается на таблицы
/// документов по номеру типа, а не на свою, поэтому имени таблицы у поля нет.
std::u16string buildDocumentJournalSchemaEntry(std::uint32_t number) {
    const std::u16string table = documentJournalSchemaTableName(number);
    const std::u16string crlf = u"\r\n";
    std::u16string text;
    text += u"{\"" + table + u"\",\"N\"," + numberText(number) + u",\"\"," + crlf;
    text += u"{5," + crlf;
    text += u"{\"Document\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"R\",0,0,\"\",4}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Date_Time\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"T\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Marked\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"L\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Posted\",0," + crlf;
    text += u"{1," + crlf;
    text += u"{\"L\",0,0,\"\",0}" + crlf;
    text += u"},\"\",0}," + crlf;
    text += u"{\"Number\",0," + crlf;
    text += u"{1," + crlf;
    // "S" with the high bit set: a variable-length string, 9 characters.
    text += u"{\"S\"," + numberText(0x80000000ull + kDocumentJournalNumberLength) +
            u",0,\"\",0}" + crlf;
    text += u"},\"\",0}" + crlf;
    text += u"}," + crlf;
    text += u"{0}," + crlf;
    text += u"{2," + crlf;
    text += u"{\"ByDoc\",1," + crlf;
    text += u"{1,\"Document\"},1,0,0," + crlf;
    text += u"{0},0,0}," + crlf;
    text += u"{\"ByDocDate\",1," + crlf;
    text += u"{3,\"Date_Time\",\"Document\",\"Marked\"},0,0,0," + crlf;
    text += u"{0},0,0}" + crlf;
    text += u"},1,\"R\"," + crlf;
    text += u"{0}," + crlf;
    text += u"{0},\"\",0,0}";
    return text;
}

/// Создаёт физическую таблицу журнала документов вместе с записями `DBSCHEMA`
/// и `DBNames` (ADR-0114).  Номер таблицы — следующий после счётчика
/// `DBNames`, счётчик растёт на единицу: замер 8.3.27 показал, что платформа
/// занимает под журнал ровно один номер, а под каждую его графу — ещё один.
bool createDocumentJournalTable(DatabaseEditor& editor, const std::u16string& objectUuid,
                                std::uint32_t* tableNumber, std::u16string* error) {
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    const std::uint64_t number = counterAt(dbNamesText, bounds.outerStart) + 1;
    const auto table = static_cast<std::uint32_t>(number);
    const std::u16string tableName = documentJournalTableName(table);
    if (editor.findTable(tableName) != nullptr) {
        setError(error, u"Таблица " + tableName + u" уже есть в базе");
        return false;
    }
    v8::storage::NewTableSpec spec;
    spec.descriptor = buildDocumentJournalTableDescriptor(table);
    spec.indexes = documentJournalIndexes();
    v8::storage::TableLocations locations;
    if (!editor.createTable(spec, &locations, error)) {
        return false;
    }
    if (!addSchemaEntryText(editor, buildDocumentJournalSchemaEntry(table), error)) {
        return false;
    }
    if (!addTableToDbNames(editor, dbNamesText, dbNamesRecord, objectUuid, u"DocumentJournal",
                           table, 1, error)) {
        return false;
    }
    if (tableNumber != nullptr) {
        *tableNumber = table;
    }
    return true;
}

/// Derived metadata caches of `PARAMS`.  The platform rebuilds them from the
/// configuration and `DBNames` whenever the database structure changes, and
/// only then: a cache that still describes the old structure makes the next
/// `UpdateDBCfg` crash (measured on 8.3.27, ADR-0031).  They are dropped
/// instead of being reproduced, so the platform rebuilds them in full on its
/// next structure change; until then the database reads fine (configuration
/// dump, table scans, `DumpIB`).
bool isDerivedCacheText(std::u16string_view text) {
    // Class registry and object registry: the roots of the two metadata class
    // trees.  Dropping the class registry alone already makes the platform
    // rebuild every cache below, but a cache-free state is more honest than a
    // half-stale one.
    if (text.find(u"cf4abeab-37b2-11d4-940f-008048da11f9") != std::u16string_view::npos ||
        text.find(u"cf4abea6-37b2-11d4-940f-008048da11f9") != std::u16string_view::npos) {
        return true;
    }
    // Object type patterns.
    if (text.find(u"{\"Pattern\",") != std::u16string_view::npos) {
        return true;
    }
    // Per-table field map.
    if (text.find(u"fc01b5df-97fe-449b-83d4-218a090e681e") != std::u16string_view::npos) {
        return true;
    }
    // Type model of the database schema.
    if (text.find(u"{#base64:") != std::u16string_view::npos) {
        return true;
    }
    // Metadata object -> table map: the object list of the database.
    if (text.starts_with(u"{0,") && (text.find(u"\"Catalog.") != std::u16string_view::npos ||
                                     text.find(u"\"Constant.") != std::u16string_view::npos ||
                                     text.find(u"\"Document.") != std::u16string_view::npos ||
                                     text.find(u"\"Enum.") != std::u16string_view::npos ||
                                     text.find(u"\"ExchangePlan.") != std::u16string_view::npos)) {
        return true;
    }
    // Table -> object map: three lists, the first two always empty.  Older
    // caches of the same name list more empty sections, so the number of
    // braces has to match exactly.
    if (text.starts_with(u"{0,\r\n{0},\r\n{0},") &&
        std::count(text.begin(), text.end(), u'{') == 4) {
        return true;
    }
    return false;
}

/// Drops the derived caches of `PARAMS` whose structure the platform rebuilt
/// for its own database but this write did not (see isDerivedCacheText).
bool resetDerivedCaches(DatabaseEditor& editor, std::size_t* removed, std::u16string* error) {
    const Table* params = editor.findTable(kParamsTable);
    if (params == nullptr) {
        return true;
    }
    const std::optional<std::size_t> index = fieldIndex(*params, u"BINARYDATA");
    if (!index.has_value()) {
        return true;
    }
    std::vector<std::uint32_t> doomed;
    for (std::uint32_t row = 0; row < params->recordCount(); ++row) {
        v8::storage::Record values;
        if (!params->readRecord(row, values, error)) {
            return false;
        }
        if (values.deleted) {
            continue;
        }
        const Value& value = values.values[*index];
        if (value.kind != ValueKind::Image || value.blob.empty()) {
            continue;
        }
        std::vector<std::uint8_t> stored;
        if (!params->readBlob(value.blob, stored, error)) {
            return false;
        }
        std::vector<std::uint8_t> payload;
        const std::optional<std::vector<std::uint8_t>> unpacked =
            v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, nullptr);
        if (!unpacked.has_value()) {
            payload = std::move(stored);
        } else {
            payload = std::move(*unpacked);
        }
        const std::optional<std::u16string> text = cf::decodeText(payload);
        if (text.has_value() && isDerivedCacheText(*text)) {
            doomed.push_back(row);
        }
    }
    for (const std::uint32_t row : doomed) {
        if (!editor.deleteRecord(kParamsTable, row, error)) {
            return false;
        }
    }
    if (removed != nullptr) {
        *removed = doomed.size();
    }
    return true;
}

/// Кэши состава (`siVersions`, `*.si`, `*.ui`) описывают классы и версии
/// объектов.  После правки списка классов платформа на них падает, поэтому
/// структурные изменения (общие реквизиты, классы) сбрасывают их вместе с
/// производными кэшами.  Платформа сама пересоберёт кэш при следующем
/// открытии; до этого конфигурация читается.
bool resetStructuralCaches(DatabaseEditor& editor, std::size_t* removed, std::u16string* error) {
    std::size_t count = 0;
    if (!resetDerivedCaches(editor, &count, error)) {
        return false;
    }
    const Table* params = editor.findTable(kParamsTable);
    if (params == nullptr) {
        if (removed != nullptr) {
            *removed = count;
        }
        return true;
    }
    std::size_t nameIndex = params->fields().size();
    for (std::size_t i = 0; i < params->fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(params->fields()[i].name, u"FILENAME")) {
            nameIndex = i;
        }
    }
    if (nameIndex == params->fields().size()) {
        if (removed != nullptr) {
            *removed = count;
        }
        return true;
    }
    std::vector<std::uint32_t> doomed;
    for (std::uint32_t row = 0; row < params->recordCount(); ++row) {
        v8::storage::Record values;
        if (!params->readRecord(row, values, error)) {
            return false;
        }
        if (values.deleted) {
            continue;
        }
        const std::u16string& name = values.values[nameIndex].text;
        const bool si = name.size() > 3 && name.compare(name.size() - 3, 3, u".si") == 0;
        const bool ui = name.size() > 3 && name.compare(name.size() - 3, 3, u".ui") == 0;
        if (si || ui || name == u"siVersions") {
            doomed.push_back(row);
        }
    }
    for (const std::uint32_t row : doomed) {
        if (!editor.deleteRecord(kParamsTable, row, error)) {
            return false;
        }
    }
    if (removed != nullptr) {
        *removed = count + doomed.size();
    }
    return true;
}

/// Создаёт первую конфигурацию, если её в базе ещё нет: пустую базу без
/// конфигурации некуда писать, а привлекать для её создания платформу теперь
/// не нужно (ADR-0033).  `created` сообщает, пришлось ли что-то записывать.
bool ensureConfiguration(DatabaseEditor& editor, bool* created, std::size_t* cachesReset,
                         std::u16string* error) {
    if (created != nullptr) {
        *created = false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        return true; // об отсутствии CONFIG сообщает вызывающая сторона
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    if (findFile(rows, kRootFile) != nullptr) {
        return true;
    }
    ConfigurationWriteResult written;
    if (!createInitialConfiguration(editor, ConfigurationDraft{}, &written, error)) {
        return false;
    }
    if (created != nullptr) {
        *created = true;
    }
    if (cachesReset != nullptr) {
        *cachesReset += written.cachesReset;
    }
    return true;
}
} // namespace

bool isReservedCatalogAttributeName(std::u16string_view name) {
    // Стандартные реквизиты справочника: платформа отвергает их переопределение
    // (замер: «Недопустимое имя реквизита - Владелец»).  Список — стандартные
    // поля таблицы справочника; регистр не важен.
    return reservedNameIn(name, {u"Ссылка", u"ВерсияДанных", u"ПометкаУдаления",
                                 u"Предопределенный", u"ИмяПредопределенныхДанных",
                                 u"Код", u"Наименование", u"Родитель", u"Владелец",
                                 u"ЭтоГруппа"});
}

bool isReservedTabularAttributeName(std::u16string_view name) {
    // У строки табличной части свои стандартные поля; остальные имена
    // совпадают со справочником, но проверять их строже не нужно.
    if (reservedNameIn(name, {u"Ссылка", u"НомерСтроки"})) {
        return true;
    }
    return isReservedCatalogAttributeName(name);
}

bool isReservedDocumentAttributeName(std::u16string_view name) {
    // Стандартные реквизиты документа — поля его таблицы (ADR-0115).
    // Платформа проверяет уникальность имён по описателю: «Дата» и «Номер»
    // она отвергает так же, как «Ссылка» (замер 8.3.27).
    return reservedNameIn(name, {u"Ссылка", u"ВерсияДанных", u"ПометкаУдаления",
                                 u"Дата", u"Номер", u"Проведен"});
}

bool isValidCatalogName(std::u16string_view name, std::u16string* error) {
    const std::u16string trimmed = v8::base::trim(name);
    if (isValidObjectName(trimmed)) {
        if (error != nullptr) {
            error->clear();
        }
        return true;
    }
    setError(error, invalidNameMessage(trimmed));
    return false;
}

/// Строка в тексте 1С: внутри кавычки удваиваются.  `pos` стоит на открывающей
/// кавычке; в `end` — позиция сразу за закрывающей.
bool readQuotedString(std::u16string_view text, std::size_t pos, std::size_t* end,
                      std::u16string* value) {
    if (pos >= text.size() || text[pos] != u'"') {
        return false;
    }
    std::u16string out;
    std::size_t i = pos + 1;
    while (i < text.size()) {
        if (text[i] == u'"') {
            if (i + 1 < text.size() && text[i + 1] == u'"') {
                out.push_back(u'"');
                i += 2;
                continue;
            }
            ++i;
            *end = i;
            *value = std::move(out);
            return true;
        }
        out.push_back(text[i]);
        ++i;
    }
    return false;
}

/// Границы элемента текста 1С: список `{...}` (с учётом вложенности и строк)
/// или скаляр до запятой.  `pos` — начало после пробелов, `end` — за элементом.
bool skipElement(std::u16string_view text, std::size_t pos, std::size_t* end,
                 std::u16string* error) {
    if (pos >= text.size()) {
        setError(error, u"Неожиданный конец текста объекта");
        return false;
    }
    if (text[pos] != u'{') {
        std::size_t i = pos;
        while (i < text.size() && text[i] != u',' && text[i] != u'}') {
            ++i;
        }
        *end = i;
        return true;
    }

    std::size_t depth = 0;
    bool quoted = false;
    for (std::size_t i = pos; i < text.size(); ++i) {
        const char16_t ch = text[i];
        if (quoted) {
            if (ch == u'"') {
                if (i + 1 < text.size() && text[i + 1] == u'"') {
                    ++i;
                    continue;
                }
                quoted = false;
            }
            continue;
        }
        if (ch == u'"') {
            quoted = true;
            continue;
        }
        if (ch == u'{') {
            ++depth;
            continue;
        }
        if (ch == u'}') {
            --depth;
            if (depth == 0) {
                *end = i + 1;
                return true;
            }
        }
    }
    setError(error, u"Список в тексте объекта не закрыт");
    return false;
}

/// Границы и значения полей описателя объекта: имя, синоним, комментарий.
struct DescriptorSpans {
    std::size_t nameStart = 0;
    std::size_t nameEnd = 0;
    std::size_t synonymStart = 0;
    std::size_t synonymEnd = 0;
    std::size_t commentStart = 0;
    std::size_t commentEnd = 0;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
};

/// Пять свойств-представлений страницы «Основные» идут подряд после блока
/// свойств объекта (ADR-0039): `{0}` — пусто, `{1,"ru","Текст"}` — задано.
/// Служебный слот перед ними не трогается.
struct PresentationSpans {
    static constexpr std::size_t kCount = 5;
    std::size_t start[kCount] = {};
    std::size_t end[kCount] = {};
    std::u16string value[kCount];
};

/// Значение `ru` из локализованного списка `{N,"ru","Текст",…}` в границах
/// `[start, end)`; пустая строка, если список пуст.
std::u16string localizedValue(std::u16string_view text, std::size_t start, std::size_t end) {
    std::vector<std::u16string> quoted;
    std::size_t i = start;
    while (i < end) {
        if (text[i] == u'"') {
            std::u16string value;
            std::size_t after = 0;
            if (!readQuotedString(text, i, &after, &value)) {
                break;
            }
            quoted.push_back(std::move(value));
            i = after;
            continue;
        }
        ++i;
    }
    for (std::size_t k = 0; k + 1 < quoted.size(); k += 2) {
        if (v8::base::equalsIgnoreCase(quoted[k], u"ru")) {
            return quoted[k + 1];
        }
    }
    if (quoted.size() >= 2) {
        return quoted[1];
    }
    return {};
}

/// Находит шесть слотов: служебный `{0}` и пять представлений.  Якорь —
/// первый `},1,1,` с последующим списком, после которого подряд идут ровно
/// шесть элементов.  Если структура не опознана, представления не правятся.
bool locatePresentations(std::u16string_view text, PresentationSpans& spans,
                         std::u16string* error) {
    const std::u16string_view anchor = u"},1,1,";
    std::size_t search = 0;
    while (true) {
        const std::size_t found = text.find(anchor, search);
        if (found == std::u16string_view::npos) {
            setError(error, u"В тексте объекта не найден блок свойств");
            return false;
        }
        std::size_t pos = found + anchor.size();
        skipSpace(text, pos);
        if (pos >= text.size() || text[pos] != u'{') {
            search = found + 1;
            continue;
        }

        std::array<std::pair<std::size_t, std::size_t>, 6> slots;
        bool ok = true;
        for (std::size_t k = 0; k < slots.size() && ok; ++k) {
            skipSpace(text, pos);
            if (pos >= text.size() || text[pos] != u'{') {
                ok = false;
                break;
            }
            const std::size_t begin = pos;
            std::size_t end = pos;
            if (!skipElement(text, pos, &end, nullptr)) {
                ok = false;
                break;
            }
            slots[k] = {begin, end};
            pos = end;
            skipSpace(text, pos);
            if (k + 1 < slots.size()) {
                if (pos >= text.size() || text[pos] != u',') {
                    ok = false;
                    break;
                }
                ++pos;
            }
        }
        if (!ok) {
            search = found + 1;
            continue;
        }
        for (std::size_t k = 0; k < PresentationSpans::kCount; ++k) {
            spans.start[k] = slots[k + 1].first;
            spans.end[k] = slots[k + 1].second;
            spans.value[k] = localizedValue(text, slots[k + 1].first, slots[k + 1].second);
        }
        return true;
    }
}

/// Ищет описатель `{1,0,<uuid>}` и читает три поля, которые правятся:
/// «Имя», список синонимов и строку комментария.
bool locateDescriptor(std::u16string_view text, std::u16string_view uuid, DescriptorSpans& spans,
                      std::u16string* error) {
    const std::u16string marker = u"{1,0," + std::u16string(uuid) + u"},";
    std::size_t pos = text.find(marker);
    if (pos == std::u16string_view::npos) {
        setError(error, u"В тексте объекта нет описателя " + std::u16string(uuid));
        return false;
    }
    pos += marker.size();
    skipSpace(text, pos);

    spans.nameStart = pos;
    if (!readQuotedString(text, pos, &spans.nameEnd, &spans.name)) {
        setError(error, u"Описатель объекта не содержит имени");
        return false;
    }
    pos = spans.nameEnd;
    skipSpace(text, pos);
    if (pos >= text.size() || text[pos] != u',') {
        setError(error, u"После имени объекта нет запятой");
        return false;
    }
    ++pos;
    skipSpace(text, pos);

    spans.synonymStart = pos;
    if (!skipElement(text, pos, &spans.synonymEnd, error)) {
        return false;
    }
    const std::u16string_view synonymText =
        text.substr(spans.synonymStart, spans.synonymEnd - spans.synonymStart);
    // `{0}` — синонима нет, иначе пары «язык, текст»: берём `ru`, как читатель.
    if (synonymText.size() > 2) {
        std::vector<std::u16string> quoted;
        std::size_t i = spans.synonymStart + 1;
        while (i < spans.synonymEnd) {
            if (text[i] == u'"') {
                std::u16string value;
                std::size_t end = 0;
                if (!readQuotedString(text, i, &end, &value)) {
                    break;
                }
                quoted.push_back(std::move(value));
                i = end;
                continue;
            }
            // Счётчик пар и запятые пропускаются посимвольно: цикл обязан
            // двигаться, даже если наткнулся на неожиданный символ.
            ++i;
        }
        for (std::size_t k = 0; k + 1 < quoted.size(); k += 2) {
            if (v8::base::equalsIgnoreCase(quoted[k], u"ru")) {
                spans.synonym = quoted[k + 1];
                break;
            }
        }
        if (spans.synonym.empty()) {
            if (quoted.size() >= 2) {
                spans.synonym = quoted[1];
            } else if (quoted.size() == 1) {
                spans.synonym = quoted[0];
            }
        }
    }

    pos = spans.synonymEnd;
    skipSpace(text, pos);
    if (pos >= text.size() || text[pos] != u',') {
        setError(error, u"После синонима объекта нет запятой");
        return false;
    }
    ++pos;
    skipSpace(text, pos);

    spans.commentStart = pos;
    if (!readQuotedString(text, pos, &spans.commentEnd, &spans.comment)) {
        setError(error, u"Описатель объекта не содержит комментария");
        return false;
    }
    return true;
}

std::u16string quoteString(std::u16string_view value) {
    std::u16string out;
    out.reserve(value.size() + 2);
    out += u'"';
    for (const char16_t ch : value) {
        if (ch == u'"') {
            out += u"\"\"";
        } else {
            out += ch;
        }
    }
    out += u'"';
    return out;
}

/// Локализованная строка для одного языка: платформа пишет `{1,"ru","Текст"}`,
/// пустое значение — `{0}`.  Так же устроены синоним, представления и пояснение.
std::u16string localizedList(std::u16string_view value) {
    if (value.empty()) {
        return u"{0}";
    }
    return u"{1,\"ru\"," + quoteString(value) + u"}";
}

/// UUID справочников из корневого текста конфигурации: `{class,N,uuid,...}`.
bool readCatalogUuids(std::u16string_view configText, std::vector<std::u16string>& uuids,
                      std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(kCatalogClassId) + u",";
    const std::size_t start = configText.find(marker);
    if (start == std::u16string_view::npos) {
        setError(error, u"В тексте конфигурации нет списка справочников");
        return false;
    }
    std::size_t i = start + marker.size();
    std::uint64_t count = 0;
    const std::size_t countStart = i;
    while (i < configText.size() && configText[i] >= u'0' && configText[i] <= u'9') {
        count = count * 10 + static_cast<std::uint64_t>(configText[i] - u'0');
        ++i;
    }
    if (i == countStart) {
        setError(error, u"Не удалось прочитать число справочников в тексте конфигурации");
        return false;
    }

    uuids.clear();
    if (i < configText.size() && configText[i] == u'}') {
        if (count != 0) {
            setError(error, u"Число справочников в списке не совпадает с заголовком");
            return false;
        }
        return true;
    }
    if (i >= configText.size() || configText[i] != u',') {
        setError(error, u"Не удалось прочитать список справочников в тексте конфигурации");
        return false;
    }
    ++i;
    while (i < configText.size() && configText[i] != u'}') {
        const std::size_t entryStart = i;
        while (i < configText.size() && configText[i] != u',' && configText[i] != u'}') {
            ++i;
        }
        std::u16string entry(configText.substr(entryStart, i - entryStart));
        while (!entry.empty() &&
               (entry.back() == u'\r' || entry.back() == u'\n' || entry.back() == u' ')) {
            entry.pop_back();
        }
        if (!entry.empty()) {
            uuids.push_back(std::move(entry));
        }
        if (i < configText.size() && configText[i] == u',') {
            ++i;
        }
    }
    if (i >= configText.size()) {
        setError(error, u"Список справочников в тексте конфигурации не закрыт");
        return false;
    }
    if (uuids.size() != count) {
        setError(error, u"Число справочников в списке не совпадает с заголовком");
        return false;
    }
    return true;
}

/// Новая версия файла в `versions`: версия меняется только у изменённого
/// файла, версия конфигурации — всегда, как при сохранении платформой.
std::optional<std::u16string> bumpVersionEntry(std::u16string_view versionsText,
                                               const std::u16string& name,
                                               std::u16string* error) {
    VersionsFile file;
    if (!readVersions(versionsText, file, error)) {
        return std::nullopt;
    }
    bool found = false;
    for (auto& entry : file.files) {
        if (entry.first != name) {
            continue;
        }
        entry.second = v8::base::Guid::generate().toString();
        found = true;
        break;
    }
    if (!found) {
        setError(error, u"В файле versions нет записи «" + name + u"»");
        return std::nullopt;
    }
    file.configurationVersion = v8::base::Guid::generate().toString();
    return writeVersions(file);
}

/// UUID of the catalog object type from the `{57,<uuid>,...}` header of the
/// catalog text; the binary form payload embeds it in the `Объект` attribute.
std::optional<std::u16string> catalogObjectTypeUuid(std::u16string_view catalogText) {
    const std::size_t start = catalogText.find(u"{57,");
    if (start == std::u16string_view::npos) {
        return std::nullopt;
    }
    std::size_t i = start + 4;
    const std::size_t uuidStart = i;
    while (i < catalogText.size() && catalogText[i] != u',' && catalogText[i] != u'}') {
        ++i;
    }
    if (i == uuidStart || i >= catalogText.size() || catalogText[i] != u',') {
        return std::nullopt;
    }
    return std::u16string(catalogText.substr(uuidStart, i - uuidStart));
}

/// Name of a form from its descriptor (`{1,{0,{13,{3,{1,0,<uuid>},"Имя",…`).
std::optional<std::u16string> formDescriptorName(std::u16string_view text) {
    if (text.find(u"{13,") == std::u16string_view::npos) {
        return std::nullopt;
    }
    const std::size_t id = text.find(u"{1,0,", 0);
    if (id == std::u16string_view::npos) {
        return std::nullopt;
    }
    const std::size_t quote = text.find(u"},\"", id);
    if (quote == std::u16string_view::npos) {
        return std::nullopt;
    }
    std::u16string name;
    std::size_t i = quote + 3;
    while (i < text.size()) {
        if (text[i] == u'"') {
            if (i + 1 < text.size() && text[i + 1] == u'"') {
                name.push_back(u'"');
                i += 2;
                continue;
            }
            return name;
        }
        name.push_back(text[i]);
        ++i;
    }
    return std::nullopt;
}

/// Adds a form UUID to the form list of a catalog:
/// `{fdf816d2-…,<count>,<uuid>,…}`.  The list is the last line of the
/// catalog text and is what the platform uses to enumerate forms.
std::optional<std::u16string> addFormToList(std::u16string_view catalogText,
                                             const std::u16string& formUuid,
                                             std::u16string* error) {
    constexpr std::u16string_view marker = u"fdf816d2-1ead-11d5-b975-0050bae0a95d";
    const std::size_t markerPos = catalogText.find(marker);
    if (markerPos == std::u16string_view::npos) {
        setError(error, u"В тексте справочника нет списка форм");
        return std::nullopt;
    }
    std::size_t i = markerPos + marker.size();
    if (i >= catalogText.size() || catalogText[i] != u',') {
        setError(error, u"Список форм справочника имеет неизвестный формат");
        return std::nullopt;
    }
    ++i;
    const std::size_t countStart = i;
    while (i < catalogText.size() && catalogText[i] >= u'0' && catalogText[i] <= u'9') {
        ++i;
    }
    if (i == countStart) {
        setError(error, u"В списке форм справочника нет счётчика");
        return std::nullopt;
    }
    const std::uint64_t count = std::stoull(v8::base::toUtf8(
        catalogText.substr(countStart, i - countStart)));
    const std::size_t listStart = i;
    const std::size_t listEnd = catalogText.find(u'}', listStart);
    if (listEnd == std::u16string_view::npos) {
        setError(error, u"Список форм справочника не закрыт");
        return std::nullopt;
    }
    std::u16string result(catalogText);
    result.replace(countStart, i - countStart, numberText(count + 1));
    // Вставка перед закрывающей скобкой списка: запятая нужна и для пустого
    // списка (`{…,0}` → `{…,1,<uuid>}`), и для непустого.
    result.insert(listEnd, u"," + formUuid);
    return result;
}

/// UUIDs listed in the form collection of an object (without the marker and
/// count).  The source form of a copy must belong to the same owner: its
/// binary payload embeds the object type.
std::vector<std::u16string> formUuidsWithCollection(std::u16string_view text,
                                                    std::u16string_view marker) {
    const std::size_t markerPos = text.find(marker);
    if (markerPos == std::u16string_view::npos) {
        return {};
    }
    std::size_t i = markerPos + marker.size();
    if (i >= text.size() || text[i] != u',') {
        return {};
    }
    ++i;
    while (i < text.size() && text[i] >= u'0' && text[i] <= u'9') {
        ++i;
    }
    const std::size_t end = text.find(u'}', i);
    if (end == std::u16string_view::npos) {
        return {};
    }
    std::vector<std::u16string> result;
    while (i < end) {
        if (text[i] == u',') {
            ++i;
        }
        const std::size_t start = i;
        while (i < end && text[i] != u',') {
            ++i;
        }
        if (i > start) {
            result.emplace_back(text.substr(start, i - start));
        }
    }
    return result;
}

std::vector<std::u16string> formUuidsOf(std::u16string_view catalogText) {
    return formUuidsWithCollection(catalogText, kCatalogFormsListMarker);
}

/// Формы владельца любого поддерживаемого вида: у справочника коллекция
/// `fdf816d2-…`, у документа — `fb880e93-…` (ADR-0165).
std::vector<std::u16string> formUuidsOfKind(std::u16string_view text,
                                            FormOwnerKind kind) {
    if (kind == FormOwnerKind::Document) {
        return formUuidsWithCollection(text, kDocumentFormsListMarker);
    }
    if (kind == FormOwnerKind::Catalog) {
        return formUuidsOf(text);
    }
    return {};
}

/// Sets a file version in `versions`, adding a new entry when needed.
std::optional<std::u16string> upsertVersion(std::u16string_view versionsText,
                                            const std::u16string& name,
                                            std::u16string* error) {
    VersionsFile file;
    if (!readVersions(versionsText, file, error)) {
        return std::nullopt;
    }
    bool found = false;
    for (auto& entry : file.files) {
        if (entry.first == name) {
            entry.second = v8::base::Guid::generate().toString();
            found = true;
            break;
        }
    }
    if (!found) {
        file.files.emplace_back(name, v8::base::Guid::generate().toString());
    }
    std::sort(file.files.begin(), file.files.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
    file.configurationVersion = v8::base::Guid::generate().toString();
    return writeVersions(file);
}

std::u16string escapeQuoted(std::u16string_view value) {
    std::u16string result;
    for (char16_t ch : value) {
        if (ch == u'"') {
            result += u"\"\"";
        } else {
            result.push_back(ch);
        }
    }
    return result;
}

std::u16string buildFormDescriptor(const std::u16string& uuid, const std::u16string& name,
                                   const std::u16string& synonym) {
    const std::u16string crlf = u"\r\n";
    const std::u16string zero = u"00000000-0000-0000-0000-000000000000";
    std::u16string text;
    text += u"{1," + crlf;
    text += u"{0," + crlf;
    text += u"{13," + crlf;
    text += u"{3," + crlf;
    text += u"{1,0," + uuid + u"},\"" + escapeQuoted(name) + u"\","+crlf;
    text += u"{1,\"ru\",\"" + escapeQuoted(synonym) + u"\"},\"\",0,0," + zero + u",0},0,1,"+crlf;
    text += u"{2," + crlf;
    text += u"{\"#\",1708fdaa-cbce-4289-b373-07a5a74bee91,1},"+crlf;
    text += u"{\"#\",1708fdaa-cbce-4289-b373-07a5a74bee91,2}"+crlf;
    text += u"}"+crlf;
    text += u"}"+crlf;
    text += u"},0}";
    return text;
}

bool addEmptyCatalog(DatabaseEditor& editor, const CatalogDraft& draft, CatalogWriteResult* result,
                     std::u16string* error) {
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }

    std::vector<FileRow> appliedRows;
    if (!readFileRows(*table, appliedRows, error)) {
        return false;
    }
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (stagedTable == nullptr) {
        setError(error, u"В базе нет таблицы CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    // Без применённой конфигурации писать некуда: пустая база получает первую
    // конфигурацию здесь же, без платформы (ADR-0033).
    bool configurationCreated = false;
    std::size_t bootstrappedCaches = 0;
    if (stagedRows.empty()) {
        if (!ensureConfiguration(editor, &configurationCreated, &bootstrappedCaches, error)) {
            return false;
        }
        // Создание конфигурации пересобирает представление базы: строки
        // применённой конфигурации перечитываются по свежему указателю.
        const Table* updated = editor.findTable(kConfigTable);
        if (updated == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
            return false;
        }
        if (!readFileRows(*updated, appliedRows, error)) {
            return false;
        }
    }
    // While a staged configuration exists it is the current one: it already
    // holds the changes of earlier calls and of Designer.
    const std::vector<FileRow>& rows = stagedRows.empty() ? appliedRows : stagedRows;
    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В конфигурации нет файла root");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }

    PreparedCatalog prepared;
    if (!prepareCatalog(rows, *configUuid, draft, prepared, error)) {
        return false;
    }

    const std::vector<std::uint8_t> configPayload = encodePayload(prepared.configText);
    const std::vector<std::uint8_t> versionsPayload = encodePayload(prepared.versionsText);
    const std::vector<std::uint8_t> catalogPayload = encodePayload(prepared.catalogText);

    // The platform keeps the applied configuration in CONFIG and the staged
    // one in CONFIGSAVE: Designer writes the latter when the configuration is
    // saved without "Обновить конфигурацию базы данных".  Writing the staged
    // copy is what makes the change visible to the platform: a committed
    // CONFIG edit alone is read as the applied configuration and the database
    // is never updated (measured on 8.3.27, ADR-0030).  The staged copy is
    // rewritten from scratch, so repeated calls accumulate in it.
    for (const FileRow& row : stagedRows) {
        if (!editor.deleteRecord(kStagedTable, row.record, error)) {
            return false;
        }
    }

    const std::vector<std::uint8_t> configPacked = v8::storage::deflateStored(configPayload);
    const std::vector<std::uint8_t> versionsPacked = v8::storage::deflateStored(versionsPayload);
    const std::vector<std::uint8_t> catalogPacked = v8::storage::deflateStored(catalogPayload);
    for (const FileRow& row : rows) {
        std::span<const std::uint8_t> stored = row.stored;
        std::u16string dataSize = row.dataSize;
        if (row.name == *configUuid) {
            stored = configPacked;
            dataSize = numberText(configPayload.size());
        } else if (row.name == kVersionsFile) {
            stored = versionsPacked;
            dataSize = numberText(versionsPayload.size());
        }
        if (!appendFileRow(editor, kStagedTable, row.name, row.attributes, dataSize, row.partNo,
                           stored, error)) {
            return false;
        }
    }
    if (!appendFileRow(editor, kStagedTable, prepared.uuid, u"0", numberText(catalogPayload.size()),
                       u"0", catalogPacked, error)) {
        return false;
    }

    if (result != nullptr) {
        result->uuid = prepared.uuid;
        result->cachesReset = bootstrappedCaches;
        result->configurationCreated = configurationCreated;
    }
    return true;
}

/// Replaces one quoted string in a 1C text; `quote` points at the opening
/// quote.  Returns the new text or nullopt when the string is not closed.
std::optional<std::u16string> replaceQuoted(std::u16string_view text, std::size_t quote,
                                            std::u16string_view value) {
    if (quote >= text.size() || text[quote] != u'"') {
        return std::nullopt;
    }
    std::size_t end = quote + 1;
    while (end < text.size()) {
        if (text[end] == u'"') {
            if (end + 1 < text.size() && text[end + 1] == u'"') {
                end += 2;
                continue;
            }
            break;
        }
        ++end;
    }
    if (end >= text.size()) {
        return std::nullopt;
    }
    std::u16string result(text.substr(0, quote + 1));
    result += escapeQuoted(value);
    result += text.substr(end);
    return result;
}

/// Changes the form name and (optionally) the synonym in a descriptor without
/// rebuilding the rest of the descriptor; UUID and extra properties stay.
std::optional<std::u16string> updateFormDescriptor(std::u16string_view descriptor,
                                                   const std::u16string& name,
                                                   const std::u16string* synonym,
                                                   std::u16string* error) {
    const std::size_t id = descriptor.find(u"{1,0,");
    if (id == std::u16string_view::npos) {
        setError(error, u"В дескрипторе формы нет идентификатора");
        return std::nullopt;
    }
    const std::size_t nameMarker = descriptor.find(u"},\"", id);
    if (nameMarker == std::u16string_view::npos) {
        setError(error, u"В дескрипторе формы нет имени");
        return std::nullopt;
    }
    const std::optional<std::u16string> named =
        replaceQuoted(descriptor, nameMarker + 2, name);
    if (!named.has_value()) {
        setError(error, u"В дескрипторе формы не закрыто имя");
        return std::nullopt;
    }
    if (synonym == nullptr) {
        return named;
    }
    const std::u16string_view marker = u"{1,\"ru\",\"";
    const std::size_t synonymMarker = named->find(marker, nameMarker + 2);
    if (synonymMarker == std::u16string::npos) {
        setError(error, u"В дескрипторе формы нет синонима");
        return std::nullopt;
    }
    const std::optional<std::u16string> result =
        replaceQuoted(*named, synonymMarker + marker.size() - 1, *synonym);
    if (!result.has_value()) {
        setError(error, u"В дескрипторе формы не закрыт синоним");
        return std::nullopt;
    }
    return result;
}

/// Removes one UUID from the form collection of a catalog and decrements the
/// count.  The marker and all other UUIDs stay in their original order.
std::optional<std::u16string> removeFormFromCatalogList(std::u16string_view catalogText,
                                                        std::u16string_view formUuid,
                                                        std::u16string* error) {
    constexpr std::u16string_view marker = u"fdf816d2-1ead-11d5-b975-0050bae0a95d";
    const std::size_t markerPos = catalogText.find(marker);
    if (markerPos == std::u16string_view::npos) {
        setError(error, u"В тексте справочника нет списка форм");
        return std::nullopt;
    }
    const std::size_t open = catalogText.rfind(u'{', markerPos);
    if (open == std::u16string_view::npos) {
        setError(error, u"Не найдено начало списка форм");
        return std::nullopt;
    }
    const std::size_t close = catalogText.find(u'}', markerPos);
    if (close == std::u16string_view::npos) {
        setError(error, u"Список форм справочника не закрыт");
        return std::nullopt;
    }
    std::vector<std::u16string> forms = formUuidsOf(catalogText);
    const auto found = std::find(forms.begin(), forms.end(), formUuid);
    if (found == forms.end()) {
        setError(error, u"Форма отсутствует в списке форм справочника");
        return std::nullopt;
    }
    forms.erase(found);
    std::u16string replacement = u"{" + std::u16string(marker) + u"," + numberText(forms.size());
    for (const std::u16string& form : forms) {
        replacement += u"," + form;
    }
    replacement += u"}";
    std::u16string result(catalogText);
    result.replace(open, close - open + 1, replacement);
    return result;
}

/// Drops the listed names from `versions` and rotates the configuration
/// version; missing entries are ignored.
std::optional<std::u16string> removeVersionEntries(std::u16string_view versionsText,
                                                    const std::vector<std::u16string>& names,
                                                    std::u16string* error) {
    VersionsFile file;
    if (!readVersions(versionsText, file, error)) {
        return std::nullopt;
    }
    const auto removed = [&names](const std::u16string& name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    file.files.erase(std::remove_if(file.files.begin(), file.files.end(),
                                     [&](const auto& entry) { return removed(entry.first); }),
                      file.files.end());
    file.configurationVersion = v8::base::Guid::generate().toString();
    return writeVersions(file);
}

bool addEmptyForm(DatabaseEditor& editor, const FormDraft& draft, FormWriteResult* result,
                  std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    if (appliedRows.empty() && stagedRows.empty()) {
        setError(error, u"В базе нет конфигурации: сначала создайте начальную конфигурацию");
        return false;
    }
    // Текущая конфигурация — CONFIGSAVE, если она непуста; иначе CONFIG.
    std::vector<FileRow> sourceRows = stagedRows.empty() ? appliedRows : stagedRows;

    const std::u16string catalogNameWanted = v8::base::trim(draft.catalog);
    const std::u16string formName = v8::base::trim(draft.name);
    if (formName.empty() || !isValidCatalogName(formName, error)) {
        if (error != nullptr && !error->empty()) {
            *error = u"Недопустимое имя формы: «" + formName +
                     u"» (разрешены буквы, цифры и _, первым символом не цифра)";
        }
        return false;
    }

    FileRow* catalogRow = nullptr;
    std::u16string catalogText;
    for (FileRow& row : sourceRows) {
        if (!isBareGuidName(row.name)) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> name = catalogName(*text);
        if (name.has_value() && v8::base::equalsIgnoreCase(*name, catalogNameWanted)) {
            catalogRow = &row;
            catalogText = *text;
            break;
        }
    }
    if (catalogRow == nullptr) {
        setError(error, u"Справочник «" + catalogNameWanted + u"» не найден в конфигурации");
        return false;
    }
    const std::vector<std::u16string> catalogFormUuids = formUuidsOf(catalogText);
    for (const FileRow& row : sourceRows) {
        // Одинаковые имена форм у разных справочников допустимы: проверяем
        // только формы, перечисленные в списке этого справочника.
        if (std::find(catalogFormUuids.begin(), catalogFormUuids.end(), row.name) ==
            catalogFormUuids.end()) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> name = formDescriptorName(*text);
        if (name.has_value() && v8::base::equalsIgnoreCase(*name, formName)) {
            setError(error, u"Форма «" + formName + u"» уже есть у справочника «" +
                                catalogNameWanted + u"»");
            return false;
        }
    }
    const std::optional<std::u16string> typeUuid = catalogObjectTypeUuid(catalogText);
    if (!typeUuid.has_value()) {
        setError(error, u"Не удалось определить UUID типа справочника");
        return false;
    }

    std::optional<std::u16string> sourceUuid;
    if (!draft.sourceForm.empty()) {
        for (const FileRow& row : sourceRows) {
            const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
            if (!text.has_value()) {
                continue;
            }
            const std::optional<std::u16string> name = formDescriptorName(*text);
            if (name.has_value() && v8::base::equalsIgnoreCase(*name, draft.sourceForm)) {
                sourceUuid = row.name;
                break;
            }
        }
        if (!sourceUuid.has_value()) {
            setError(error, u"Форма-образец «" + draft.sourceForm + u"» не найдена в базе");
            return false;
        }
        const std::vector<std::u16string> catalogForms = formUuidsOf(catalogText);
        if (std::find(catalogForms.begin(), catalogForms.end(), *sourceUuid) == catalogForms.end()) {
            setError(error, u"Форма-образец «" + draft.sourceForm +
                                u"» принадлежит другому справочнику");
            return false;
        }
    }

    const std::u16string formUuid = v8::base::Guid::generate().toString();
    if (findFile(sourceRows, formUuid) != nullptr || findFile(sourceRows, formUuid + u".0") != nullptr) {
        setError(error, u"Сгенерированный UUID формы уже занят");
        return false;
    }
    const std::optional<std::u16string> updatedCatalog =
        addFormToList(catalogText, formUuid, error);
    if (!updatedCatalog.has_value()) {
        return false;
    }

    const FileRow* versionsRow = findFile(sourceRows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, catalogRow->name, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    updatedVersions = upsertVersion(*updatedVersions, formUuid, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    updatedVersions = upsertVersion(*updatedVersions, formUuid + u".0", error);
    if (!updatedVersions.has_value()) {
        return false;
    }

    // Без образца берётся платформенный шаблон пустой формы; в нём меняется
    // только UUID типа объекта, от которого зависит реквизит «Объект».
    // С образцом payload копируется целиком: форма-образец принадлежит тому же
    // справочнику, поэтому её ссылки на реквизиты остаются корректными.
    std::vector<std::uint8_t> formPayload;
    if (sourceUuid.has_value()) {
        const FileRow* source = findFile(sourceRows, *sourceUuid + u".0");
        if (source == nullptr) {
            setError(error, u"У формы-образца нет payload");
            return false;
        }
        const std::optional<std::vector<std::uint8_t>> inflated =
            v8::storage::inflateRaw(source->stored, 64 * 1024 * 1024, error);
        if (!inflated.has_value()) {
            return false;
        }
        formPayload = *inflated;
    } else {
        formPayload.assign(std::begin(detail::kEmptyFormPayload),
                           std::end(detail::kEmptyFormPayload));
        const std::string placeholder = detail::kCatalogObjectTypePlaceholder;
        const std::string typeUtf8 = v8::base::toUtf8(*typeUuid);
        const auto found = std::search(formPayload.begin(), formPayload.end(), placeholder.begin(),
                                       placeholder.end());
        if (found == formPayload.end()) {
            setError(error, u"В шаблоне пустой формы нет UUID типа справочника");
            return false;
        }
        std::copy(typeUtf8.begin(), typeUtf8.end(), found);
    }

    const std::u16string descriptorText = buildFormDescriptor(
        formUuid, formName, draft.synonym.empty() ? formName : draft.synonym);
    const std::vector<std::uint8_t> catalogPayload = encodePayload(*updatedCatalog);
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptorText);

    // CONFIGSAVE — это полная копия конфигурации.  Переписываем её из текущих
    // строк, чтобы сохранить и применённую конфигурацию, и уже накопленные
    // неприменённые правки.
    for (const FileRow& row : stagedRows) {
        if (!editor.deleteRecord(kStagedTable, row.record, error)) {
            return false;
        }
    }
    for (const FileRow& row : sourceRows) {
        std::span<const std::uint8_t> stored = row.stored;
        std::u16string dataSize = row.dataSize;
        std::vector<std::uint8_t> replacement;
        if (row.name == catalogRow->name) {
            replacement = v8::storage::deflateStored(catalogPayload);
            stored = replacement;
            dataSize = numberText(catalogPayload.size());
        } else if (row.name == kVersionsFile) {
            replacement = v8::storage::deflateStored(versionsPayload);
            stored = replacement;
            dataSize = numberText(versionsPayload.size());
        }
        if (!appendFileRow(editor, kStagedTable, row.name, row.attributes, dataSize, row.partNo,
                           stored, error)) {
            return false;
        }
    }
    if (!appendFileRow(editor, kStagedTable, formUuid, u"0", numberText(descriptorPayload.size()),
                       u"0", v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
    }
    if (!appendFileRow(editor, kStagedTable, formUuid + u".0",
                       u"0", numberText(formPayload.size()), u"0",
                       v8::storage::deflateStored(formPayload), error)) {
        return false;
    }

    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

/// Rewrites CONFIGSAVE from the given prepared rows: the caller has already
/// replaced catalog/versions/descriptor payloads and removed deleted files.
bool rewriteStagedRows(DatabaseEditor& editor, const std::vector<FileRow>& stagedRows,
                       const std::vector<FileRow>& rows, std::u16string* error) {
    for (const FileRow& row : stagedRows) {
        if (!editor.deleteRecord(kStagedTable, row.record, error)) {
            return false;
        }
    }
    for (const FileRow& row : rows) {
        if (!appendFileRow(editor, kStagedTable, row.name, row.attributes, row.dataSize, row.partNo,
                           row.stored, error)) {
            return false;
        }
    }
    return true;
}

using v8::metadata::cf::TextError;
using v8::metadata::cf::TextNode;

/// Serializes a parsed 1C text compactly.  The platform accepts this form:
/// whitespace is not significant, only list structure and quoting are.
std::u16string serializeTextNode(const TextNode& node) {
    if (node.isList()) {
        std::u16string text = u"{";
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            if (i != 0) {
                text += u",";
            }
            text += serializeTextNode(node.children[i]);
        }
        text += u"}";
        return text;
    }
    if (node.isString()) {
        std::u16string text = u"\"";
        for (char16_t ch : node.value) {
            if (ch == u'"') {
                text += u"\"\"";
            } else {
                text.push_back(ch);
            }
        }
        text += u"\"";
        return text;
    }
    return node.value;
}

bool isItemList(const TextNode& node) {
    if (!node.isList() || node.children.size() < 2) {
        return false;
    }
    const TextNode& code = node.children[0];
    const TextNode& ref = node.children[1];
    return code.isInteger() && ref.isList() && ref.children.size() >= 2 &&
           ref.children[0].isInteger() && ref.children[1].isGuid();
}

const TextNode* findInputField(const TextNode& node) {
    if (isItemList(node) && node.children.size() > 6 &&
        node.children[0].scalar() == u"37" && node.children[5].scalar() == u"2") {
        return &node;
    }
    for (const TextNode& child : node.children) {
        const TextNode* found = findInputField(child);
        if (found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

/// Наибольший номер элемента формы в поддереве заголовка.  Подсказки групп и
/// полей лежат записью `{12,{11},…}`: у них вторая запись — просто номер, без
/// UUID коллекции, поэтому номера элементов надо собирать этой функцией, а не
/// только узлами кода 22/37 (замер ADR-0177): иначе следующий элемент получает
/// номер, уже занятый подсказкой.  Повтор номера платформа переживает (замер
/// ADR-0182), но дерево формы рассчитывает на уникальные.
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

/// Владелец формы и его форма, найденные по имени в текущей конфигурации.
struct ObjectFormSelection {
    std::size_t formIndex = 0;
    /// Текст описателя владельца — из него берутся реквизиты и коллекции.
    std::u16string objectText;
    std::u16string formUuid;
    FormOwnerKind kind = FormOwnerKind::None;
};

std::u16string ownerKindTitle(FormOwnerKind kind) {
    return kind == FormOwnerKind::Document ? u"документа" : u"справочника";
}

/// Находит форму по имени только среди форм объекта заданного вида.
/// У справочника и документа могут быть формы с одинаковыми именами
/// («ФормаЭлемента»), поэтому поиск по всей базе выбрал бы чужую форму.
bool findObjectForm(const std::vector<FileRow>& rows, FormOwnerKind kindFilter,
                    std::u16string_view objectWanted, std::u16string_view formWanted,
                    ObjectFormSelection* selection, std::u16string* error) {
    bool objectFound = false;
    FormOwnerKind foundKind = FormOwnerKind::None;
    for (const FileRow& row : rows) {
        if (row.name == kVersionsFile || row.name == kRootFile) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const FormOwnerKind kind = formOwnerKindOf(*text);
        if (kind == FormOwnerKind::None) {
            continue;
        }
        if (kindFilter != FormOwnerKind::None && kind != kindFilter) {
            continue;
        }
        DescriptorSpans spans;
        if (!locateDescriptor(*text, row.name, spans, nullptr)) {
            continue;
        }
        if (!v8::base::equalsIgnoreCase(spans.name, objectWanted)) {
            continue;
        }
        objectFound = true;
        foundKind = kind;
        const std::vector<std::u16string> forms = formUuidsOfKind(*text, kind);
        for (const std::u16string& uuid : forms) {
            const FileRow* form = findFile(rows, uuid);
            if (form == nullptr) {
                continue;
            }
            const std::optional<std::u16string> formText =
                decodePayload(form->stored, nullptr);
            if (!formText.has_value()) {
                continue;
            }
            const std::optional<std::u16string> name = formDescriptorName(*formText);
            if (!name.has_value() || !v8::base::equalsIgnoreCase(*name, formWanted)) {
                continue;
            }
            for (std::size_t i = 0; i < rows.size(); ++i) {
                if (rows[i].name == uuid) {
                    selection->formIndex = i;
                    break;
                }
            }
            selection->objectText = *text;
            selection->formUuid = uuid;
            selection->kind = kind;
            return true;
        }
    }
    if (!objectFound) {
        if (kindFilter == FormOwnerKind::Document) {
            setError(error, u"Документ «" + std::u16string(objectWanted) + u"» не найден");
        } else if (kindFilter == FormOwnerKind::Catalog) {
            setError(error, u"Справочник «" + std::u16string(objectWanted) + u"» не найден");
        } else {
            setError(error, u"Объект «" + std::u16string(objectWanted) +
                                u"» (справочник или документ) не найден");
        }
        return false;
    }
    setError(error, u"Форма «" + std::u16string(formWanted) + u"» не найдена у " +
                        ownerKindTitle(foundKind) + u" «" + std::u16string(objectWanted) +
                        u"»");
    return false;
}

/// Снимает необязательный префикс вида с запроса владельца:
/// `Документ.<имя>` / `Document.<имя>` / `Справочник.<имя>` /
/// `Catalog.<имя>`.  Пустой вид — вид в запросе не указан.
FormOwnerKind takeOwnerKindPrefix(std::u16string* query) {
    const std::pair<std::u16string_view, FormOwnerKind> prefixes[] = {
        {u"Документ.", FormOwnerKind::Document},
        {u"Document.", FormOwnerKind::Document},
        {u"Справочник.", FormOwnerKind::Catalog},
        {u"Catalog.", FormOwnerKind::Catalog},
    };
    for (const auto& [prefix, kind] : prefixes) {
        if (query->size() >= prefix.size() &&
            v8::base::equalsIgnoreCase(std::u16string_view(*query).substr(0, prefix.size()),
                                       prefix)) {
            query->erase(0, prefix.size());
            return kind;
        }
    }
    return FormOwnerKind::None;
}

/// Находит форму по имени среди форм справочника или документа.  Запрос может
/// начинаться с вида (`Документ.Заказ`), если у справочника и документа
/// совпадает имя: без префикса побеждает тот, у кого форма нашлась, — обычно
/// это и есть открытая в конфигураторе форма.
bool selectObjectForm(const std::vector<FileRow>& rows, const std::u16string& objectQuery,
                      const std::u16string& formWanted, std::size_t* formIndex,
                      std::u16string* formUuid, std::u16string* error,
                      std::u16string* objectText = nullptr,
                      FormOwnerKind* kindOut = nullptr) {
    std::u16string objectWanted = v8::base::trim(objectQuery);
    const FormOwnerKind kindFilter = takeOwnerKindPrefix(&objectWanted);
    ObjectFormSelection selection;
    if (!findObjectForm(rows, kindFilter, objectWanted, v8::base::trim(formWanted),
                        &selection, error)) {
        return false;
    }
    *formIndex = selection.formIndex;
    *formUuid = selection.formUuid;
    if (objectText != nullptr) {
        *objectText = selection.objectText;
    }
    if (kindOut != nullptr) {
        *kindOut = selection.kind;
    }
    return true;
}

/// Переименование и удаление формы справочника: документные формы правятся
/// своими писателями (`updateDocumentForm`/`removeDocumentForm`, ADR-0165).
bool selectCatalogForm(const std::vector<FileRow>& rows, const std::u16string& catalogWanted,
                       const std::u16string& formWanted, std::size_t* formIndex,
                       std::u16string* formUuid, std::u16string* error) {
    ObjectFormSelection selection;
    if (!findObjectForm(rows, FormOwnerKind::Catalog, v8::base::trim(catalogWanted),
                        v8::base::trim(formWanted), &selection, error)) {
        return false;
    }
    *formIndex = selection.formIndex;
    *formUuid = selection.formUuid;
    return true;
}

std::optional<std::size_t> groupIndex(const TextNode& header, std::u16string_view name) {
    for (std::size_t i = 0; i < header.children.size(); ++i) {
        const TextNode& child = header.children[i];
        if (!isItemList(child) || child.children.size() < 7) {
            continue;
        }
        if (child.children[0].scalar() == u"22" && child.children[6].scalar() == name) {
            return i;
        }
    }
    return std::nullopt;
}

/// UUID реквизита объекта по имени внутри его коллекции реквизитов.
/// Справочник и документ хранят реквизиты в разных коллекциях, поэтому маркер
/// передаётся снаружи: искать `{1,0,UUID}` по всему тексту нельзя — в тексте
/// есть и другие записи той же формы (реквизиты формы, табличные части).
std::optional<std::u16string> attributeUuidIn(std::u16string_view text,
                                              std::u16string_view attributesMarker,
                                              std::u16string_view name) {
    const std::size_t attributesPos = text.find(attributesMarker);
    if (attributesPos == std::u16string_view::npos) {
        return std::nullopt;
    }
    const std::u16string marker = u"{1,0,";
    std::size_t pos = attributesPos;
    while ((pos = text.find(marker, pos)) != std::u16string_view::npos) {
        std::size_t i = pos + marker.size();
        const std::size_t uuidStart = i;
        while (i < text.size() && text[i] != u'}') {
            ++i;
        }
        if (i >= text.size() || i + 2 >= text.size() ||
            text[i + 1] != u',' || text[i + 2] != u'"') {
            pos += marker.size();
            continue;
        }
        const std::u16string uuid(text.substr(uuidStart, i - uuidStart));
        std::size_t p = i + 3;
        std::u16string value;
        while (p < text.size()) {
            if (text[p] == u'"') {
                if (p + 1 < text.size() && text[p + 1] == u'"') {
                    value.push_back(u'"');
                    p += 2;
                    continue;
                }
                break;
            }
            value.push_back(text[p]);
            ++p;
        }
        if (p < text.size() && value == name) {
            return uuid;
        }
        pos += marker.size();
    }
    return std::nullopt;
}

/// Коллекция реквизитов справочника (ADR-0041).
constexpr std::u16string_view kCatalogAttributesMarker =
    u"cf4abea7-37b2-11d4-940f-008048da11f9";

std::optional<std::u16string> catalogAttributeUuid(std::u16string_view catalogText,
                                                   std::u16string_view name) {
    return attributeUuidIn(catalogText, kCatalogAttributesMarker, name);
}

std::optional<std::u16string> documentAttributeUuid(std::u16string_view documentText,
                                                    std::u16string_view name) {
    // Коллекция реквизитов документа — 45e46cbc-… (ADR-0115).
    return attributeUuidIn(documentText, u"45e46cbc-3e24-4165-8b7b-cc98a6f80211", name);
}

/// Код стандартного реквизита в двоичном DataPath поля документа.  Коды
/// позиционные — слот в списке стандартных реквизитов вида; замер 8.3.27
/// (УТ 11.5, формы «ПартияМатериаловВЭксплуатации» и «СверкаСДокументами…»):
/// -2 номер, -3 дата, -4 пометка удаления, -5 ссылка, -6 версия данных,
/// -7 проведен, -8 движения (поле ввода для движений не создаётся).  У
/// справочника те же числа означают другое: -2/-3 — код и наименование.
std::optional<std::u16string> documentStandardPathCode(std::u16string_view name) {
    const std::pair<std::u16string_view, std::u16string_view> codes[] = {
        {u"Номер", u"-2"},
        {u"Number", u"-2"},
        {u"Дата", u"-3"},
        {u"Date", u"-3"},
        {u"ПометкаУдаления", u"-4"},
        {u"DeletionMark", u"-4"},
        {u"Ссылка", u"-5"},
        {u"Ref", u"-5"},
        {u"ВерсияДанных", u"-6"},
        {u"DataVersion", u"-6"},
        {u"Проведен", u"-7"},
        {u"Posted", u"-7"},
    };
    for (const auto& [attribute, code] : codes) {
        if (v8::base::equalsIgnoreCase(name, attribute)) {
            return std::u16string(code);
        }
    }
    return std::nullopt;
}

/// Код пути к реквизиту объекта в записи формы.  Путь поля ввода (ADR-0166) и
/// путь заголовка группы (ADR-0186) кодируются одинаково — `{2,{1},{…}}`, —
/// поэтому таблица кодов одна: у справочника стандартные Код (-2) и
/// Наименование (-3), у документа Номер (-2), Дата (-3) и остальные по списку
/// его стандартных реквизитов, пользовательский реквизит — `0,GUID`.  Пустая
/// строка означает «путь не задан»: платформа пишет `{0}`.
bool formObjectPathCode(std::u16string_view path, std::u16string_view ownerText,
                        FormOwnerKind ownerKind, std::u16string* code, std::u16string* error) {
    std::u16string attribute = v8::base::trim(path);
    code->clear();
    if (attribute.empty() || v8::base::equalsIgnoreCase(attribute, u"auto") ||
        v8::base::equalsIgnoreCase(attribute, u"нет")) {
        return true;
    }
    const std::u16string objectPrefix = u"Объект.";
    if (attribute.size() > objectPrefix.size() &&
        attribute.compare(0, objectPrefix.size(), objectPrefix) == 0) {
        attribute = attribute.substr(objectPrefix.size());
    }
    if (attribute.empty()) {
        setError(error, u"Путь к данным заголовка не задан: после «Объект.» нет реквизита");
        return false;
    }
    if (attribute.find(u'.') != std::u16string::npos ||
        attribute.find(u'[') != std::u16string::npos) {
        setError(error, u"Путь «" + std::u16string(path) +
                            u"» не записывается: поддержан только реквизит объекта "
                            u"(«Объект.Наименование»), но не поля и колонки");
        return false;
    }
    if (ownerKind == FormOwnerKind::Document) {
        if (const std::optional<std::u16string> standard =
                documentStandardPathCode(attribute);
            standard.has_value()) {
            *code = *standard;
            return true;
        }
        const std::optional<std::u16string> uuid = documentAttributeUuid(ownerText, attribute);
        if (!uuid.has_value()) {
            setError(error, u"Реквизит «" + attribute + u"» не найден у документа");
            return false;
        }
        *code = u"0," + *uuid;
        return true;
    }
    if (attribute == u"Код" || attribute == u"Code") {
        *code = u"-2";
        return true;
    }
    if (attribute == u"Наименование" || attribute == u"Description") {
        *code = u"-3";
        return true;
    }
    const std::optional<std::u16string> uuid = catalogAttributeUuid(ownerText, attribute);
    if (!uuid.has_value()) {
        setError(error, u"Реквизит «" + attribute + u"» не найден у справочника");
        return false;
    }
    *code = u"0," + *uuid;
    return true;
}

bool decodeStoredText(const FileRow& row, std::u16string* text, std::u16string* error) {
    if (v8::metadata::cf::isGuidText(row.name)) {
        const std::optional<std::u16string> decoded = decodePayload(row.stored, error);
        if (decoded.has_value()) {
            *text = *decoded;
            return true;
        }
        return false;
    }
    const std::optional<std::vector<std::uint8_t>> bytes =
        v8::storage::inflateRaw(row.stored, 64 * 1024 * 1024, error);
    if (!bytes.has_value()) {
        return false;
    }
    const std::optional<std::u16string> decoded = v8::metadata::cf::decodeText(*bytes);
    if (!decoded.has_value()) {
        setError(error, u"Не удалось декодировать текст файла " + row.name);
        return false;
    }
    *text = *decoded;
    return true;
}

bool addFormField(DatabaseEditor& editor, const FormFieldDraft& draft, FormWriteResult* result,
                  std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    const std::u16string catalogWanted = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string fieldName = v8::base::trim(draft.name);
    if (fieldName.empty() || !isValidCatalogName(fieldName, error)) {
        if (error != nullptr && !error->empty()) {
            *error = u"Недопустимое имя поля: «" + fieldName + u"»";
        }
        return false;
    }

    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    std::u16string catalogText;
    FormOwnerKind ownerKind = FormOwnerKind::None;
    if (!selectObjectForm(rows, catalogWanted, formWanted, &formIndex, &formUuid, error,
                          &catalogText, &ownerKind)) {
        return false;
    }
    std::size_t payloadIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == formUuid + u".0") {
            payloadIndex = i;
            break;
        }
    }
    if (payloadIndex == rows.size()) {
        setError(error, u"У формы «" + formWanted + u"» нет payload");
        return false;
    }
    std::u16string targetText;
    if (!decodeStoredText(rows[payloadIndex], &targetText, error)) {
        return false;
    }
    TextNode targetRoot;
    TextError parseError;
    if (!v8::metadata::cf::parseText(targetText, targetRoot, &parseError)) {
        setError(error, u"Форма «" + formWanted + u"» не разобрана: " + parseError.toString());
        return false;
    }
    TextNode* header = targetRoot.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    const std::optional<std::size_t> targetGroup = groupIndex(*header, u"Основная");
    if (!targetGroup.has_value() || *targetGroup < 2) {
        setError(error, u"В форме нет группы «Основная»");
        return false;
    }
    // Образец поля и UUID коллекции: своя форма, если в ней уже есть поле,
    // иначе первая форма базы с полем ввода.
    std::optional<TextNode> sourceField;
    std::u16string sourceCollection;
    for (const FileRow& row : rows) {
        if (!isBareGuidName(row.name) || row.name == formUuid) {
            continue;
        }
        const FileRow* sourcePayload = findFile(rows, row.name + u".0");
        if (sourcePayload == nullptr) {
            continue;
        }
        std::u16string sourceText;
        if (!decodeStoredText(*sourcePayload, &sourceText, nullptr)) {
            continue;
        }
        TextNode sourceRoot;
        if (!v8::metadata::cf::parseText(sourceText, sourceRoot, nullptr)) {
            continue;
        }
        const TextNode* field = findInputField(sourceRoot);
        if (field == nullptr || field->children.size() <= 52) {
            continue;
        }
        const TextNode* sourceHeader = sourceRoot.child(1);
        if (sourceHeader == nullptr) {
            continue;
        }
        // UUID после поля — идентификатор коллекции, к которой платформа
        // относит элементы заголовка.
        for (std::size_t i = 0; i + 1 < sourceHeader->children.size(); ++i) {
            if (&sourceHeader->children[i] == field) {
                const TextNode& next = sourceHeader->children[i + 1];
                if (next.isScalar() && next.isGuid()) {
                    sourceCollection = next.scalar();
                }
                break;
            }
        }
        if (sourceCollection.empty()) {
            continue;
        }
        sourceField = *field;
        break;
    }
    if (!sourceField.has_value()) {
        // В базе ещё нет ни одной формы с полем: берём платформенный шаблон
        // поля, снятый с формы справочника 8.3.27.  Имя, заголовок, id и путь
        // к данным всё равно заменяются, поэтому шаблон подходит любому виду.
        TextNode templateRoot;
        if (!v8::metadata::cf::parseText(
                v8::base::fromUtf8(detail::kInputFieldTemplate), templateRoot, nullptr)) {
            setError(error, u"Не удалось разобрать платформенный шаблон поля ввода");
            return false;
        }
        const TextNode* field = findInputField(templateRoot);
        if (field == nullptr) {
            setError(error, u"В платформенном шаблоне нет поля ввода");
            return false;
        }
        sourceField = *field;
        sourceCollection = v8::base::fromUtf8(detail::kInputFieldCollection);
    }

    TextNode field = *sourceField;  // copy before modifying the target tree
    std::int64_t maximumId = 0;
    collectFormItemIds(targetRoot, &maximumId);
    const std::u16string fieldId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string menuId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 3));
    if (field.children.size() <= 52) {
        setError(error, u"Шаблон поля не содержит контекстного меню и подсказки");
        return false;
    }
    field.children[1].children[0] = TextNode{TextNode::Kind::Value, fieldId, {}};
    field.children[6] = TextNode{TextNode::Kind::String, fieldName, {}};
    const std::u16string fieldTitle =
        draft.title.empty() ? (draft.attribute.empty() ? fieldName : draft.attribute)
                            : draft.title;
    TextNode localizedTitle{TextNode::Kind::List, {}, {}};
    localizedTitle.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
    localizedTitle.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
    TextNode titlePair{TextNode::Kind::List, {}, {}};
    titlePair.children.push_back(TextNode{TextNode::Kind::String, u"ru", {}});
    titlePair.children.push_back(TextNode{TextNode::Kind::String, fieldTitle, {}});
    localizedTitle.children.push_back(std::move(titlePair));
    field.children[9] = std::move(localizedTitle);
    field.children[42].children[1].children[0] =
        TextNode{TextNode::Kind::Value, menuId, {}};
    field.children[42].children[6] =
        TextNode{TextNode::Kind::String, fieldName + u"КонтекстноеМеню", {}};
    field.children[52].children[1].children[0] =
        TextNode{TextNode::Kind::Value, tooltipId, {}};
    field.children[52].children[6] =
        TextNode{TextNode::Kind::String, fieldName + u"РасширеннаяПодсказка", {}};

    const std::u16string attribute = draft.attribute.empty() ? fieldName : draft.attribute;
    std::u16string pathCode;
    if (ownerKind == FormOwnerKind::Document) {
        // У документа стандартные реквизиты другие: номер и дата.  Остальные
        // ищутся в коллекции реквизитов документа, а не справочника.
        if (const std::optional<std::u16string> standard =
                documentStandardPathCode(attribute);
            standard.has_value()) {
            pathCode = *standard;
        } else {
            const std::optional<std::u16string> uuid =
                documentAttributeUuid(catalogText, attribute);
            if (!uuid.has_value()) {
                setError(error, u"Реквизит «" + attribute +
                                    u"» не найден у документа: доступны его реквизиты, "
                                    u"а из стандартных — Номер, Дата, ПометкаУдаления, "
                                    u"Ссылка, ВерсияДанных и Проведен");
                return false;
            }
            pathCode = u"0," + *uuid;
        }
    } else if (attribute == u"Код" || attribute == u"Code") {
        pathCode = u"-2";
    } else if (attribute == u"Наименование" || attribute == u"Description") {
        pathCode = u"-3";
    } else {
        const std::optional<std::u16string> uuid = catalogAttributeUuid(catalogText, attribute);
        if (!uuid.has_value()) {
            setError(error, u"Реквизит «" + attribute + u"» не найден у справочника");
            return false;
        }
        pathCode = u"0," + *uuid;
    }
    TextNode path{TextNode::Kind::List, {}, {}};
    path.children.push_back(TextNode{TextNode::Kind::Value, u"2", {}});
    TextNode sourcePath{TextNode::Kind::List, {}, {}};
    sourcePath.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
    path.children.push_back(sourcePath);
    TextNode leaf{TextNode::Kind::List, {}, {}};
    std::size_t start = 0;
    while (start <= pathCode.size()) {
        const std::size_t comma = pathCode.find(u',', start);
        const std::u16string part =
            pathCode.substr(start, comma == std::u16string::npos ? std::u16string::npos
                                                                 : comma - start);
        leaf.children.push_back(TextNode{TextNode::Kind::Value, part, {}});
        if (comma == std::u16string::npos) {
            break;
        }
        start = comma + 1;
    }
    path.children.push_back(leaf);
    field.children[11] = path;

    // Поле вставляется парой «UUID класса поля, поле» прямо перед парой
    // «Основная»: её UUID не трогается.  Прежний код переписывал UUID первой
    // пары верхнего уровня, и группа, стоящая перед «Основной», доставалась
    // платформе с классом поля — форма не читалась вовсе («Ошибка формата
    // потока», замер ADR-0182).
    if (*targetGroup < 2 || !header->children[*targetGroup - 1].isGuid()) {
        setError(error, u"У группы «Основная» нет идентификатора");
        return false;
    }
    std::size_t scalarIndex = *targetGroup - 2;
    for (std::size_t i = 0; i < *targetGroup; ++i) {
        const TextNode& child = header->children[i];
        if (!isItemList(child) || child.children.size() < 2) {
            continue;
        }
        const bool fieldItem = child.children[0].scalar() == u"37";
        const bool groupItem = child.children[0].scalar() == u"22" &&
                               child.children.size() > 5 &&
                               child.children[5].scalar() != u"9";
        if (fieldItem || groupItem) {
            scalarIndex = i - 2;
            break;
        }
    }
    if (scalarIndex < 1 || scalarIndex >= header->children.size() ||
        !header->children[scalarIndex].isInteger()) {
        setError(error, u"Не найдено место для счётчика полей");
        return false;
    }
    const std::int64_t count = header->children[scalarIndex].toInteger();
    header->children[scalarIndex] =
        TextNode{TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(count + 1)), {}};
    const std::size_t insertAt = *targetGroup - 1;
    header->children.insert(header->children.begin() + static_cast<std::ptrdiff_t>(insertAt),
                            TextNode{TextNode::Kind::Value, std::u16string(sourceCollection),
                                     {}});
    header->children.insert(header->children.begin() +
                                static_cast<std::ptrdiff_t>(insertAt + 1),
                            field);

    const std::vector<std::uint8_t> payload = encodePayload(serializeTextNode(targetRoot));
    FileRow& target = rows[payloadIndex];
    target.stored = v8::storage::deflateStored(payload);
    target.dataSize = numberText(payload.size());
    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, formUuid + u".0", error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());

    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

bool removeFormField(DatabaseEditor& editor, const FormFieldDelete& draft,
                     FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    const std::u16string catalogWanted = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string fieldWanted = v8::base::trim(draft.name);

    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::optional<std::u16string> text = decodePayload(rows[i].stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> value = formDescriptorName(*text);
        if (value.has_value() && v8::base::equalsIgnoreCase(*value, formWanted)) {
            formIndex = i;
            formUuid = rows[i].name;
            break;
        }
    }
    if (!selectObjectForm(rows, catalogWanted, formWanted, &formIndex, &formUuid, error)) {
        return false;
    }
    if (formIndex == rows.size()) {
        setError(error, u"Форма «" + formWanted + u"» не найдена");
        return false;
    }
    std::size_t payloadIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == formUuid + u".0") {
            payloadIndex = i;
            break;
        }
    }
    if (payloadIndex == rows.size()) {
        setError(error, u"У формы «" + formWanted + u"» нет payload");
        return false;
    }
    std::u16string targetText;
    if (!decodeStoredText(rows[payloadIndex], &targetText, error)) {
        return false;
    }
    TextNode targetRoot;
    TextError parseError;
    if (!v8::metadata::cf::parseText(targetText, targetRoot, &parseError)) {
        setError(error, u"Форма «" + formWanted + u"» не разобрана: " + parseError.toString());
        return false;
    }
    TextNode* header = targetRoot.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    const std::optional<std::size_t> group = groupIndex(*header, u"Основная");
    if (!group.has_value() || *group < 2) {
        setError(error, u"В форме нет группы «Основная»");
        return false;
    }
    std::size_t fieldIndex = header->children.size();
    bool nestedRemoved = false;
    for (std::size_t i = 0; i < *group; ++i) {
        const TextNode& child = header->children[i];
        if (isItemList(child) && child.children.size() > 6 &&
            child.children[0].scalar() == u"37" &&
            child.children[6].scalar() == fieldWanted) {
            fieldIndex = i;
            break;
        }
    }
    if (fieldIndex == header->children.size()) {
        // Поле могло быть перенесено в пользовательскую группу.  В группе
        // поля разделены UUID коллекции; у последнего поля UUID нет.
        for (TextNode& outer : header->children) {
            if (!isItemList(outer) || outer.children.size() < 27 ||
                outer.children[0].scalar() != u"22" ||
                (outer.children.size() > 5 && outer.children[5].scalar() == u"9")) {
                continue;
            }
            std::size_t nestedField = outer.children.size();
            std::size_t lastField = outer.children.size();
            for (std::size_t i = 23; i < outer.children.size(); ++i) {
                if (isItemList(outer.children[i]) && outer.children[i].children.size() > 6 &&
                    outer.children[i].children[0].scalar() == u"37") {
                    lastField = i;
                    if (outer.children[i].children[6].scalar() == fieldWanted) {
                        nestedField = i;
                    }
                }
            }
            if (nestedField == outer.children.size()) {
                continue;
            }
            const std::int64_t groupCount = outer.children[21].toInteger();
            if (groupCount == 1) {
                const std::size_t i = nestedField;
                outer.children.erase(outer.children.begin() + static_cast<std::ptrdiff_t>(i));
                outer.children[21] = TextNode{TextNode::Kind::Value, u"0", {}};
                outer.children[22] = TextNode{TextNode::Kind::Value, u"1", {}};
                outer.children[i] = TextNode{TextNode::Kind::Value, u"0", {}};
                outer.children[i + 1] = TextNode{TextNode::Kind::Value, u"1", {}};
                if (i + 2 < outer.children.size()) {
                    outer.children.erase(outer.children.begin() +
                                         static_cast<std::ptrdiff_t>(i + 2));
                }
            } else if (nestedField == lastField) {
                if (nestedField < 24 || !outer.children[nestedField - 1].isGuid()) {
                    setError(error, u"У последнего поля группы нет UUID коллекции");
                    return false;
                }
                outer.children.erase(outer.children.begin() +
                                         static_cast<std::ptrdiff_t>(nestedField - 1),
                                     outer.children.begin() +
                                         static_cast<std::ptrdiff_t>(nestedField + 1));
                outer.children[21] =
                    TextNode{TextNode::Kind::Value,
                             numberText(static_cast<std::uint64_t>(groupCount - 1)), {}};
            } else {
                if (nestedField + 1 >= outer.children.size() ||
                    !outer.children[nestedField + 1].isGuid()) {
                    setError(error, u"У поля группы нет UUID коллекции");
                    return false;
                }
                outer.children.erase(outer.children.begin() +
                                         static_cast<std::ptrdiff_t>(nestedField),
                                     outer.children.begin() +
                                         static_cast<std::ptrdiff_t>(nestedField + 2));
                outer.children[21] =
                    TextNode{TextNode::Kind::Value,
                             numberText(static_cast<std::uint64_t>(groupCount - 1)), {}};
            }
            nestedRemoved = true;
            break;
        }
    }
    if (!nestedRemoved && fieldIndex == header->children.size()) {
        setError(error, u"Поле «" + fieldWanted + u"» не найдено");
        return false;
    }
    if (!nestedRemoved && (fieldIndex + 1 >= header->children.size() ||
                           !header->children[fieldIndex + 1].isGuid())) {
        setError(error, u"У поля нет служебного UUID");
        return false;
    }
    if (!nestedRemoved) {
        // Счётчик и UUID коллекции стоят перед первым полем.
        std::size_t firstField = header->children.size();
        for (std::size_t i = 0; i < *group; ++i) {
            if (isItemList(header->children[i]) &&
                header->children[i].children[0].scalar() == u"37") {
                firstField = i;
                break;
            }
        }
        if (firstField < 2) {
            setError(error, u"Не найдено место счётчика полей");
            return false;
        }
        const std::u16string groupUuid = header->children[*group - 1].scalar();
        std::int64_t count = header->children[firstField - 2].toInteger();
        if (count <= 1) {
            setError(error, u"Счётчик полей уже пуст");
            return false;
        }
        header->children[firstField - 2] =
            TextNode{TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(count - 1)), {}};
        header->children.erase(header->children.begin() + static_cast<std::ptrdiff_t>(fieldIndex),
                               header->children.begin() +
                                   static_cast<std::ptrdiff_t>(fieldIndex + 2));
        const std::size_t newGroup = *group - 2;
        bool remainingFields = false;
        for (std::size_t i = 0; i < newGroup; ++i) {
            if (isItemList(header->children[i]) &&
                header->children[i].children[0].scalar() == u"37") {
                remainingFields = true;
                break;
            }
        }
        if (!remainingFields) {
            // Как у пустой формы: UUID коллекции совпадает с UUID группы.
            header->children[firstField - 1] =
                TextNode{TextNode::Kind::Value, groupUuid, {}};
        } else if (newGroup >= 1) {
            header->children[newGroup - 1] =
                TextNode{TextNode::Kind::Value, groupUuid, {}};
        }
    }

    const std::vector<std::uint8_t> payload = encodePayload(serializeTextNode(targetRoot));
    rows[payloadIndex].stored = v8::storage::deflateStored(payload);
    rows[payloadIndex].dataSize = numberText(payload.size());
    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, formUuid + u".0", error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());

    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

bool moveFormField(DatabaseEditor& editor, const FormFieldMove& draft, FormWriteResult* result,
                   std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    const std::u16string catalogWanted = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string fieldWanted = v8::base::trim(draft.name);
    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::optional<std::u16string> text = decodePayload(rows[i].stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> value = formDescriptorName(*text);
        if (value.has_value() && v8::base::equalsIgnoreCase(*value, formWanted)) {
            formIndex = i;
            formUuid = rows[i].name;
            break;
        }
    }
    if (!selectObjectForm(rows, catalogWanted, formWanted, &formIndex, &formUuid, error)) {
        return false;
    }
    if (formIndex == rows.size()) {
        setError(error, u"Форма «" + formWanted + u"» не найдена");
        return false;
    }
    std::size_t payloadIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == formUuid + u".0") {
            payloadIndex = i;
            break;
        }
    }
    if (payloadIndex == rows.size()) {
        setError(error, u"У формы «" + formWanted + u"» нет payload");
        return false;
    }
    std::u16string targetText;
    if (!decodeStoredText(rows[payloadIndex], &targetText, error)) {
        return false;
    }
    TextNode targetRoot;
    TextError parseError;
    if (!v8::metadata::cf::parseText(targetText, targetRoot, &parseError)) {
        setError(error, u"Форма «" + formWanted + u"» не разобрана: " + parseError.toString());
        return false;
    }
    TextNode* header = targetRoot.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    const std::optional<std::size_t> group = groupIndex(*header, u"Основная");
    if (!group.has_value() || *group < 2) {
        setError(error, u"В форме нет группы «Основная»");
        return false;
    }
    std::vector<std::size_t> fieldIndices;
    for (std::size_t i = 0; i < *group; ++i) {
        const TextNode& child = header->children[i];
        if (isItemList(child) && child.children.size() > 6 &&
            child.children[0].scalar() == u"37") {
            if (i + 1 >= header->children.size() ||
                !header->children[i + 1].isGuid()) {
                setError(error, u"У поля нет служебного UUID");
                return false;
            }
            fieldIndices.push_back(i);
        }
    }
    if (fieldIndices.size() < 2) {
        setError(error, u"В форме меньше двух полей — переставлять нечего");
        return false;
    }
    std::size_t position = fieldIndices.size();
    for (std::size_t i = 0; i < fieldIndices.size(); ++i) {
        if (header->children[fieldIndices[i]].children[6].scalar() == fieldWanted) {
            position = i;
            break;
        }
    }
    if (position == fieldIndices.size()) {
        setError(error, u"Поле «" + fieldWanted + u"» не найдено");
        return false;
    }
    const int target = static_cast<int>(position) + draft.offset;
    if (target < 0 || target >= static_cast<int>(fieldIndices.size())) {
        setError(error, u"Поле уже на краю порядка");
        return false;
    }
    if (target == static_cast<int>(position)) {
        setError(error, u"Смещение равно нулю");
        return false;
    }
    // Собираем пары «поле + служебный UUID» и переставляем их как целое.
    std::vector<TextNode> fields;
    std::vector<TextNode> trailing;
    const std::u16string collectionUuid = header->children[fieldIndices.front() - 1].scalar();
    const std::u16string groupUuid = header->children[*group - 1].scalar();
    for (std::size_t index : fieldIndices) {
        fields.push_back(header->children[index]);
        trailing.push_back(header->children[index + 1]);
    }
    const TextNode movedField = fields[position];
    fields.erase(fields.begin() + static_cast<std::ptrdiff_t>(position));
    fields.insert(fields.begin() + target, movedField);
    const std::size_t firstField = fieldIndices.front();
    // Удаляем все пары с конца, затем вставляем в новом порядке.
    for (auto it = fieldIndices.rbegin(); it != fieldIndices.rend(); ++it) {
        header->children.erase(header->children.begin() + static_cast<std::ptrdiff_t>(*it),
                               header->children.begin() +
                                   static_cast<std::ptrdiff_t>(*it + 2));
    }
    for (std::size_t i = 0; i < fields.size(); ++i) {
        const std::u16string suffix = i + 1 == fields.size() ? groupUuid : collectionUuid;
        header->children.insert(header->children.begin() +
                                    static_cast<std::ptrdiff_t>(firstField + i * 2),
                                fields[i]);
        header->children.insert(header->children.begin() +
                                    static_cast<std::ptrdiff_t>(firstField + i * 2 + 1),
                                TextNode{TextNode::Kind::Value, suffix, {}});
    }

    const std::vector<std::uint8_t> payload = encodePayload(serializeTextNode(targetRoot));
    rows[payloadIndex].stored = v8::storage::deflateStored(payload);
    rows[payloadIndex].dataSize = numberText(payload.size());
    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, formUuid + u".0", error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());

    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

bool updateFormField(DatabaseEditor& editor, const FormFieldUpdate& draft,
                     FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    const std::u16string catalogWanted = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string fieldWanted = v8::base::trim(draft.name);
    const std::u16string newName = v8::base::trim(draft.newName);
    if (draft.rename && (newName.empty() || !isValidCatalogName(newName, error))) {
        if (error != nullptr && !error->empty()) {
            *error = u"Недопустимое имя поля: «" + newName + u"»";
        }
        return false;
    }
    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::optional<std::u16string> text = decodePayload(rows[i].stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> value = formDescriptorName(*text);
        if (value.has_value() && v8::base::equalsIgnoreCase(*value, formWanted)) {
            formIndex = i;
            formUuid = rows[i].name;
            break;
        }
    }
    if (!selectObjectForm(rows, catalogWanted, formWanted, &formIndex, &formUuid, error)) {
        return false;
    }
    if (formIndex == rows.size()) {
        setError(error, u"Форма «" + formWanted + u"» не найдена");
        return false;
    }
    std::size_t payloadIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == formUuid + u".0") {
            payloadIndex = i;
            break;
        }
    }
    if (payloadIndex == rows.size()) {
        setError(error, u"У формы «" + formWanted + u"» нет payload");
        return false;
    }
    std::u16string targetText;
    if (!decodeStoredText(rows[payloadIndex], &targetText, error)) {
        return false;
    }
    TextNode targetRoot;
    TextError parseError;
    if (!v8::metadata::cf::parseText(targetText, targetRoot, &parseError)) {
        setError(error, u"Форма «" + formWanted + u"» не разобрана: " + parseError.toString());
        return false;
    }
    TextNode* header = targetRoot.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    TextNode* field = nullptr;
    for (TextNode& child : header->children) {
        if (isItemList(child) && child.children.size() > 52 &&
            child.children[0].scalar() == u"37" &&
            child.children[6].scalar() == fieldWanted) {
            field = &child;
            break;
        }
    }
    if (field == nullptr) {
        setError(error, u"Поле «" + fieldWanted + u"» не найдено");
        return false;
    }
    if (draft.rename && !v8::base::equalsIgnoreCase(fieldWanted, newName)) {
        for (const TextNode& child : header->children) {
            if (isItemList(child) && child.children.size() > 6 &&
                child.children[0].scalar() == u"37" &&
                v8::base::equalsIgnoreCase(child.children[6].scalar(), newName)) {
                setError(error, u"Поле «" + newName + u"» уже есть в форме");
                return false;
            }
        }
        field->children[6] = TextNode{TextNode::Kind::String, newName, {}};
        field->children[42].children[6] =
            TextNode{TextNode::Kind::String, newName + u"КонтекстноеМеню", {}};
        field->children[52].children[6] =
            TextNode{TextNode::Kind::String, newName + u"РасширеннаяПодсказка", {}};
    }
    if (draft.updateTitle) {
        TextNode localized{TextNode::Kind::List, {}, {}};
        if (draft.title.empty()) {
            localized.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
            localized.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
        } else {
            localized.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
            localized.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
            TextNode pair{TextNode::Kind::List, {}, {}};
            pair.children.push_back(TextNode{TextNode::Kind::String, u"ru", {}});
            pair.children.push_back(TextNode{TextNode::Kind::String, draft.title, {}});
            localized.children.push_back(std::move(pair));
        }
        field->children[9] = std::move(localized);
    }
    if (draft.updateVisible) {
        field->children[43] =
            TextNode{TextNode::Kind::Value, draft.visible ? u"1" : u"0", {}};
    }
    if (!draft.rename && !draft.updateTitle && !draft.updateVisible) {
        setError(error, u"Не указаны изменения поля");
        return false;
    }

    const std::vector<std::uint8_t> payload = encodePayload(serializeTextNode(targetRoot));
    rows[payloadIndex].stored = v8::storage::deflateStored(payload);
    rows[payloadIndex].dataSize = numberText(payload.size());
    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, formUuid + u".0", error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());

    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

namespace {

/// Номера платформенных элементов стиля-шрифта в записи формы — замер 8.3.27
/// (ADR-0186).  Таблица нужна обеим сторонам: писатель по имени находит номер,
/// читатель по номеру — имя.
const std::pair<std::u16string_view, int> kFontStyleCodes[] = {
    {u"NormalTextFont", -31},     {u"SmallTextFont", -30}, {u"LargeTextFont", -32},
    {u"ExtraLargeTextFont", -33}, {u"TextFont", -20},
};

}  // namespace

std::optional<int> standardFontStyleCode(std::u16string_view name) {
    for (const auto& [styleName, code] : kFontStyleCodes) {
        if (v8::base::equalsIgnoreCase(name, styleName)) {
            return code;
        }
    }
    return std::nullopt;
}

std::u16string standardFontStyleName(int code) {
    for (const auto& [styleName, styleCode] : kFontStyleCodes) {
        if (styleCode == code) {
            return std::u16string(styleName);
        }
    }
    return {};
}

namespace {

TextNode* findFormItemNode(TextNode& node, std::u16string_view name) {
    // У кнопок имя стоит пятым полем, у полей, групп и декораций — шестым.
    if (isItemList(node) && node.children.size() > 6 &&
        (node.children[5].isString() ? node.children[5].scalar()
                                     : node.children[6].scalar()) == name) {
        return &node;
    }
    for (TextNode& child : node.children) {
        if (!child.isList()) {
            continue;
        }
        if (TextNode* found = findFormItemNode(child, name)) {
            return found;
        }
    }
    return nullptr;
}

TextNode* findFormLayoutNode(TextNode& item, std::u16string_view code) {
    for (TextNode& child : item.children) {
        if (!child.isList() || child.children.empty()) {
            continue;
        }
        if (child.children[0].scalar() == code) {
            return &child;
        }
    }
    return nullptr;
}

bool isLocalizedRecordNode(const TextNode& node) {
    return node.isList() && node.children.size() >= 2 &&
           node.children[0].isInteger() &&
           (node.children[1].scalar() == u"0" || node.children[1].scalar() == u"1");
}

void setLocalizedText(TextNode& item, std::size_t index, const std::u16string& value) {
    if (index >= item.children.size()) {
        return;
    }
    TextNode localized{TextNode::Kind::List, {}, {}};
    if (value.empty()) {
        localized.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
        localized.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
    } else {
        localized.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
        localized.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
        TextNode pair{TextNode::Kind::List, {}, {}};
        pair.children.push_back(TextNode{TextNode::Kind::String, u"ru", {}});
        pair.children.push_back(TextNode{TextNode::Kind::String, value, {}});
        localized.children.push_back(std::move(pair));
    }
    item.children[index] = std::move(localized);
}

bool setIntegerChild(TextNode& item, std::size_t index, int value) {
    if (index >= item.children.size()) {
        return false;
    }
    item.children[index] = TextNode{TextNode::Kind::Value, numberText(
        static_cast<std::uint64_t>(value < 0 ? 0 : value)), {}};
    return true;
}

/// Свойства обычной группы в узле расположения (поле 20): что писать и чем
/// это измерено — ADR-0184 и ADR-0185.  Значение -1 означает «не трогать».
struct FormGroupLayout {
    int orientation = -1;
    int behavior = -1;
    int representation = -1;
    int showTitle = -1;
    int collapsed = -1;
    /// Отступ по горизонтали (пятнадцатое положение): 0 — не задано (как на
    /// платформе по умолчанию), 1 — нет, 2 — половина, 3 — одинарный,
    /// 4 — полтора, 5 — двойной.
    int horizontalSpacing = -1;
    /// Отступ по вертикали (шестнадцатое положение), нумерация та же.
    int verticalSpacing = -1;
    /// Выравнивание содержимого по горизонтали (семнадцатое положение):
    /// 0 — левое, 1 — центр, 2 — правое, 3 — не задано.
    int horizontalAlign = -1;
    /// Выравнивание содержимого по вертикали (восемнадцатое положение):
    /// 0 — верх, 1 — центр, 2 — низ, 3 — не задано.
    int verticalAlign = -1;
    /// «Через интервал» (девятнадцатое положение): 0 — использовать,
    /// 1 — не использовать, 2 — не задано.
    int throughAlign = -1;
    /// Левое поле группы (тринадцатое положение): 1 — показано (умолчание),
    /// 0 — скрыто.
    int showLeftMargin = -1;
    /// Ширина колонок (второе положение): 0 — не задано, 1 — одинаковая,
    /// 2 — левая широкая, 3 — левая самая широкая, 4 — левая узкая,
    /// 5 — левая самая узкая.
    int childItemsWidth = -1;
    /// Представление управления (одиннадцатое положение): 0 — не задано,
    /// 1 — картинка; XML-загрузчик принимает только `Picture`.
    int controlRepresentation = -1;
    /// Выравнивание детей (двадцатое положение): 1 — нет (умолчание),
    /// 2 — элементы слева, заголовки слева, 3 — элементы справа, заголовки
    /// слева, 5 — элементы справа, заголовки справа, 6 — заголовки слева,
    /// данные автоматически.  Двадцать первое положение у группы остаётся
    /// единицей: это другое свойство, и трогать его нельзя — платформа его
    /// значение проверяет.
    int childrenAlign = -1;
    /// Фон группы (девятое положение): запись цвета.
    bool writeBackColor = false;
    std::u16string backColor;
    /// Заголовок свёрнутой группы (четырнадцатое положение): локализованная
    /// запись.
    bool writeCollapsedTitle = false;
    std::u16string collapsedTitle;
    /// Формат (шестое положение): локализованная запись.  Платформа пишет
    /// `{1,0}`, когда формат не задан, и `{1,1,{"ru","…"}}` с текстом —
    /// ADR-0186; пустая строка при поднятом флаге снимает значение.
    bool writeFormat = false;
    std::u16string format;
    /// Текущая строка (двадцать пятое положение): 0 — использовать,
    /// 1 — не использовать, 2 — авто (умолчание платформы); -1 — не писать.
    int currentRowUse = -1;
    /// Путь к данным заголовка (пятое положение): уже разобранный путь без
    /// `Объект.` — код стандартного реквизита (`-3`) или `0,GUID` для
    /// пользовательского.  Пустая строка при поднятом флаге снимает значение
    /// (платформа пишет `{0}`).
    bool writeTitleDataPath = false;
    std::u16string titleDataPathCode;
};

/// Свойства обычной группы в самой записи элемента, вне узла расположения
/// (ADR-0185): доступность, видимость, размеры, растяжение, цвет текста
/// заголовка, представление подсказки и положение в родителе.  Номера
/// положения в записи отличаются от номера поля 20: у группы имя стоит
/// седьмым полем, а `Enabled` — одиннадцатым.
struct FormGroupRecord {
    int enabled = -1;
    int readOnly = -1;
    /// Ширина в единицах формы: 0 — не задана (десятое и одиннадцатое
    /// положения записи после вида группы).
    int width = -1;
    int height = -1;
    /// Растяжение: 0 — нет, 1 — да, 2 — не задано (платформенное умолчание).
    int horizontalStretch = -1;
    int verticalStretch = -1;
    int visible = -1;
    /// Представление подсказки: 0 — не задано, 1 — нет, 2 — всплывающая,
    /// 3 — кнопкой, 5 — сверху, 6 — слева, 7 — снизу, 8 — справа.
    int toolTipRepresentation = -1;
    /// Положение группы в родителе: 0 — левое/верх, 1 — центр, 2 — правое/низ,
    /// 3 — не задано.
    int groupHorizontalAlign = -1;
    int groupVerticalAlign = -1;
    /// Цвет текста заголовка: запись цвета.
    bool writeTitleTextColor = false;
    std::u16string titleTextColor;
    /// Шрифт заголовка (семнадцатое положение): `{7, режим, …}` — ADR-0186.
    FormFontSpec titleFont;
    /// Сочетание клавиш (восемнадцатое положение): `{0, клавиша, модификаторы}`;
    /// пустая строка при поднятом флаге снимает значение.
    bool writeShortcut = false;
    std::u16string shortcut;
};

/// Цвет в записи формы — `{3, режим, {значение}}`.  Замер 8.3.27 (ADR-0185):
/// режим 4 — цвет не задан (`{3,4,{0}}`), режим 0 — абсолютный цвет, причём
/// `#123456` даёт 5649426, то есть значение упаковано как `R + G*256 +
/// B*65536`.  Чтение знает ещё режимы 2 (`web:`) и 3 (`style:`) — ADR-0132, —
/// но запись этих режимов замером не подтверждена и отклоняется: цвет
/// задаётся `#RRGGBB`, а `auto` снимает значение.
bool formColorNode(const std::u16string& text, TextNode* out, std::u16string* error) {
    const std::u16string value = v8::base::trim(text);
    TextNode node{TextNode::Kind::List, {}, {}};
    node.children.push_back(TextNode{TextNode::Kind::Value, u"3", {}});
    TextNode payload{TextNode::Kind::List, {}, {}};
    if (value.empty() || value == u"auto" || value == u"Auto" || value == u"авто") {
        node.children.push_back(TextNode{TextNode::Kind::Value, u"4", {}});
        payload.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
        node.children.push_back(std::move(payload));
        *out = std::move(node);
        return true;
    }
    if (value.size() == 7 && value[0] == u'#') {
        std::uint32_t packed = 0;
        int shift = 0;
        for (std::size_t i = 1; i < 7; i += 2) {
            int component = 0;
            for (std::size_t k = 0; k < 2; ++k) {
                const char16_t ch = value[i + k];
                int digit = -1;
                if (ch >= u'0' && ch <= u'9') {
                    digit = ch - u'0';
                } else if (ch >= u'a' && ch <= u'f') {
                    digit = ch - u'a' + 10;
                } else if (ch >= u'A' && ch <= u'F') {
                    digit = ch - u'A' + 10;
                }
                if (digit < 0) {
                    setError(error, u"Цвет «" + value + u"» не разобран: ожидается #RRGGBB");
                    return false;
                }
                component = component * 16 + digit;
            }
            packed |= static_cast<std::uint32_t>(component) << shift;
            shift += 8;
        }
        node.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
        payload.children.push_back(
            TextNode{TextNode::Kind::Value, numberText(packed), {}});
        node.children.push_back(std::move(payload));
        *out = std::move(node);
        return true;
    }
    // `web:` и `style:` прочитались бы, но их запись в замере не участвовала:
    // номер web-цвета и номер элемента стиля — это ссылки в таблицы
    // платформы, и путать их с абсолютным цветом нельзя.
    setError(error, u"Цвет «" + value +
                       u"» не записывается: поддержаны только #RRGGBB и auto");
    return false;
}

namespace {

std::u16string signedNumberText(std::int64_t value) {
    if (value < 0) {
        return u"-" + numberText(static_cast<std::uint64_t>(-value));
    }
    return numberText(static_cast<std::uint64_t>(value));
}

TextNode integerNode(std::int64_t value) {
    return TextNode{TextNode::Kind::Value, signedNumberText(value), {}};
}

}  // namespace

/// Шрифт в записи формы — `{7, режим, …}`, замер 8.3.27 (ADR-0186).  Режим 3
/// — шрифт не задан (так платформа пишет умолчание и так снимается значение),
/// 2 — ссылка на элемент стиля, 0 — собственный шрифт.  Биты начертаний:
/// 1 — семейство, 2 — кегль, 4 — жирность, 8 — курсив, 16 — подчёркивание,
/// 32 — зачёркивание, 512 — масштаб; значения идут в порядке возрастания
/// битов.  Собственный шрифт всегда занимает девятнадцать полей: кегль в
/// десятых пункта (120 — 12 pt), жирность 400 или 700, начертания 0/1,
/// семейство — шестнадцатым полем; за ним пара `1, масштаб`.
bool formFontNode(const FormFontSpec& spec, TextNode* out, std::u16string* error) {
    if (spec.scale < 10 || spec.scale > 1000) {
        setError(error, u"Масштаб шрифта: ожидается 10..1000 процентов");
        return false;
    }
    TextNode node{TextNode::Kind::List, {}, {}};
    node.children.push_back(integerNode(7));
    // Начертания считаются заданными и тогда, когда спецификация их называет
    // по отдельности: биты пишутся все четыре, как у платформенной выгрузки.
    const bool flagsSpecified =
        spec.hasFlags || spec.bold || spec.italic || spec.underline || spec.strikeout;
    if (spec.styleRef.empty() && spec.faceName.empty() && spec.heightTenths <= 0 &&
        !flagsSpecified) {
        // Пустая спецификация — шрифт снят: {7,3,0,1,100}.
        node.children.push_back(integerNode(3));
        node.children.push_back(integerNode(0));
        node.children.push_back(integerNode(1));
        node.children.push_back(integerNode(spec.scale));
        *out = std::move(node);
        return true;
    }
    if (spec.heightTenths < 0) {
        setError(error, u"Кегль шрифта не может быть отрицательным");
        return false;
    }
    int flags = 0;
    if (!spec.faceName.empty()) {
        flags |= 1;
    }
    if (spec.heightTenths > 0) {
        flags |= 2;
    }
    if (flagsSpecified) {
        flags |= 4 | 8 | 16 | 32;
    }
    if (spec.scale != 100) {
        flags |= 512;
    }
    if (!spec.styleRef.empty()) {
        std::u16string name = spec.styleRef;
        if (name.size() > 6 && v8::base::equalsIgnoreCase(name.substr(0, 6), u"style:")) {
            name = name.substr(6);
        }
        name = v8::base::trim(name);
        const std::optional<int> code = standardFontStyleCode(name);
        if (!code.has_value()) {
            setError(error, u"Шрифт «" + spec.styleRef +
                                u"» не записывается: номер элемента стиля конфигурации в "
                                u"записи не измерен, поддержаны стандартные NormalTextFont, "
                                u"SmallTextFont, LargeTextFont, ExtraLargeTextFont и TextFont");
            return false;
        }
        node.children.push_back(integerNode(2));
        node.children.push_back(integerNode(flags));
        TextNode codeNode{TextNode::Kind::List, {}, {}};
        codeNode.children.push_back(integerNode(*code));
        node.children.push_back(std::move(codeNode));
        if ((flags & 1) != 0) {
            node.children.push_back(TextNode{TextNode::Kind::String, spec.faceName, {}});
        }
        if ((flags & 2) != 0) {
            node.children.push_back(integerNode(spec.heightTenths));
        }
        if ((flags & 4) != 0) {
            node.children.push_back(integerNode(spec.bold ? 700 : 400));
        }
        if ((flags & 8) != 0) {
            node.children.push_back(integerNode(spec.italic ? 1 : 0));
        }
        if ((flags & 16) != 0) {
            node.children.push_back(integerNode(spec.underline ? 1 : 0));
        }
        if ((flags & 32) != 0) {
            node.children.push_back(integerNode(spec.strikeout ? 1 : 0));
        }
        node.children.push_back(integerNode(1));
        node.children.push_back(integerNode(spec.scale));
        *out = std::move(node);
        return true;
    }
    node.children.push_back(integerNode(0));
    node.children.push_back(integerNode(flags));
    node.children.push_back(integerNode(spec.heightTenths));
    node.children.push_back(integerNode(0));
    node.children.push_back(integerNode(0));
    node.children.push_back(integerNode(0));
    node.children.push_back(integerNode(spec.bold ? 700 : 400));
    node.children.push_back(integerNode(spec.italic ? 1 : 0));
    node.children.push_back(integerNode(spec.underline ? 1 : 0));
    node.children.push_back(integerNode(spec.strikeout ? 1 : 0));
    for (int i = 0; i < 5; ++i) {
        node.children.push_back(integerNode(0));
    }
    node.children.push_back(TextNode{TextNode::Kind::String, spec.faceName, {}});
    node.children.push_back(integerNode(1));
    node.children.push_back(integerNode(spec.scale));
    *out = std::move(node);
    return true;
}

namespace {

/// Код клавиши сочетания — виртуальный код Windows: F1..F24 — 112..135,
/// буквы — коды заглавных латинских (A — 65), цифры — 48..57, Enter — 13,
/// Esc — 27, Tab — 9, Space — 32, Home/End/Left/Up/Right/Down — 36, 35,
/// 37, 38, 39, 40 (замер ADR-0186).  Остальные клавиши платформа в сочетании
/// не принимает: на `Delete`, `Insert`, `Backspace`, `PageUp` и `PageDown`
/// загрузка выгрузки отвечает «Недопустимая комбинация клавиш».
bool shortcutKeyCode(const std::u16string& name, int* out) {
    if (name.size() == 1) {
        const char16_t ch = name[0];
        if (ch >= u'A' && ch <= u'Z') {
            *out = 65 + (ch - u'A');
            return true;
        }
        if (ch >= u'a' && ch <= u'z') {
            *out = 65 + (ch - u'a');
            return true;
        }
        if (ch >= u'0' && ch <= u'9') {
            *out = 48 + (ch - u'0');
            return true;
        }
    }
    if ((name[0] == u'F' || name[0] == u'f') && name.size() > 1) {
        int number = 0;
        bool digitsOnly = true;
        for (std::size_t i = 1; i < name.size(); ++i) {
            if (name[i] < u'0' || name[i] > u'9') {
                digitsOnly = false;
                break;
            }
            number = number * 10 + (name[i] - u'0');
        }
        if (digitsOnly && number >= 1 && number <= 24) {
            *out = 111 + number;
            return true;
        }
    }
    const std::pair<std::u16string_view, int> named[] = {
        {u"Enter", 13}, {u"Return", 13},  {u"Space", 32}, {u"Esc", 27},
        {u"Escape", 27}, {u"Tab", 9},     {u"Home", 36},  {u"End", 35},
        {u"Left", 37},   {u"Up", 38},     {u"Right", 39}, {u"Down", 40},
    };
    for (const auto& [keyName, code] : named) {
        if (v8::base::equalsIgnoreCase(name, keyName)) {
            *out = code;
            return true;
        }
    }
    return false;
}

}  // namespace

/// Сочетание клавиш в записи формы — `{0, клавиша, модификаторы}`, замер
/// 8.3.27 (ADR-0186): бит 8 — Ctrl, 4 — Shift, 16 — Alt; пустое сочетание
/// платформа пишет `{0,0,0}`.  Текст разбирается как в выгрузке — `Ctrl+S`,
/// `Shift+F5`, `Alt+2`, `F5`, `Esc`; `none` и пустая строка снимают значение.
bool formShortcutNode(const std::u16string& text, TextNode* out, std::u16string* error) {
    const std::u16string value = v8::base::trim(text);
    TextNode node{TextNode::Kind::List, {}, {}};
    node.children.push_back(integerNode(0));
    if (value.empty() || v8::base::equalsIgnoreCase(value, u"none") ||
        v8::base::equalsIgnoreCase(value, u"нет")) {
        node.children.push_back(integerNode(0));
        node.children.push_back(integerNode(0));
        *out = std::move(node);
        return true;
    }
    std::vector<std::u16string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t plus = value.find(u'+', start);
        parts.push_back(
            v8::base::trim(value.substr(start, plus == std::u16string::npos
                                                    ? std::u16string::npos
                                                    : plus - start)));
        if (plus == std::u16string::npos) {
            break;
        }
        start = plus + 1;
    }
    if (parts.back().empty()) {
        setError(error, u"Сочетание клавиш «" + value + u"» не разобрано: нет клавиши");
        return false;
    }
    int modifiers = 0;
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        if (v8::base::equalsIgnoreCase(parts[i], u"Ctrl")) {
            modifiers |= 8;
        } else if (v8::base::equalsIgnoreCase(parts[i], u"Shift")) {
            modifiers |= 4;
        } else if (v8::base::equalsIgnoreCase(parts[i], u"Alt")) {
            modifiers |= 16;
        } else {
            setError(error, u"Сочетание клавиш «" + value + u"» не разобрано: модификатор «" +
                                parts[i] + u"» неизвестен (поддержаны Ctrl, Shift и Alt)");
            return false;
        }
    }
    int key = 0;
    if (!shortcutKeyCode(parts.back(), &key)) {
        setError(error, u"Сочетание клавиш «" + value + u"» не разобрано: клавиша «" +
                            parts.back() +
                            u"» неизвестна (буквы, цифры, F1..F24, Enter, Esc, Tab, "
                            u"Space, Home, End, Left, Up, Right, Down)");
        return false;
    }
    node.children.push_back(integerNode(key));
    node.children.push_back(integerNode(modifiers));
    *out = std::move(node);
    return true;
}

/// Путь к данным заголовка в узле расположения (пятое поле).  Платформа пишет
/// `{0}`, когда пути нет, и `{2,{1},{…}}` с путём — так же, как у поля ввода
/// (ADR-0186).  Код пути — код стандартного реквизита (`-3`) или `0,GUID`
/// пользовательского.
void setTitleDataPathChild(TextNode& layout, const std::u16string& code) {
    if (layout.children.size() <= 5) {
        return;
    }
    TextNode path{TextNode::Kind::List, {}, {}};
    if (code.empty()) {
        path.children.push_back(integerNode(0));
        layout.children[5] = std::move(path);
        return;
    }
    path.children.push_back(integerNode(2));
    TextNode source{TextNode::Kind::List, {}, {}};
    source.children.push_back(integerNode(1));
    path.children.push_back(std::move(source));
    TextNode leaf{TextNode::Kind::List, {}, {}};
    std::size_t start = 0;
    while (start <= code.size()) {
        const std::size_t comma = code.find(u',', start);
        leaf.children.push_back(TextNode{
            TextNode::Kind::Value,
            code.substr(start, comma == std::u16string::npos ? std::u16string::npos
                                                            : comma - start),
            {}});
        if (comma == std::u16string::npos) {
            break;
        }
        start = comma + 1;
    }
    path.children.push_back(std::move(leaf));
    layout.children[5] = std::move(path);
}

/// Проверка «значение из таблицы замера»: -1 — не писать, иначе 0..maximum.
bool groupPropertyInRange(int value, int maximum, const char16_t* what,
                          std::u16string* error) {
    if (value < -1 || value > maximum) {
        setError(error, std::u16string(what) + u": недопустимое значение " +
                            numberText(static_cast<std::uint64_t>(value < 0 ? 0 : value)));
        return false;
    }
    return true;
}

/// Пишет свойства группы в узел расположения.  Замер 8.3.27 дал такое
/// соответствие: ориентация — поля 1, 22 и 27 (вертикальная — `0,0,0`,
/// горизонтальная — `1,1,1`, всегда горизонтальная — `1,1,3`, «если
/// помещается» — `1,2,2`); представление — поле 3 (нет — 0, сильное — 1,
/// слабое — 2, обычное — 3); показ заголовка — поле 4 (0 скрыт, 1 показан);
/// поведение — поля 10, 24 и 28 (обычное — `0,0,0`, сворачиваемое — `1,1,1`,
/// всплывающее — `1,2,2`); свёрнутость — поле 12 (0 раскрыта, 1 свёрнута).
/// Остальные свойства — замер ADR-0185: ширина колонок — 2, фон — 9,
/// представление управления — 11, левое поле — 13, заголовок свёрнутой
/// группы — 14, отступы — 15 и 16, выравнивание содержимого — 17 и 18,
/// «через интервал» — 19, выравнивание детей — 20.
bool patchFormGroupLayout(TextNode* item, const FormGroupLayout& props, std::u16string* error) {
    if (props.orientation < 0 && props.behavior < 0 && props.representation < 0 &&
        props.showTitle < 0 && props.collapsed < 0 && props.horizontalSpacing < 0 &&
        props.verticalSpacing < 0 && props.horizontalAlign < 0 &&
        props.verticalAlign < 0 && props.throughAlign < 0 && props.showLeftMargin < 0 &&
        props.childItemsWidth < 0 && props.controlRepresentation < 0 &&
        props.childrenAlign < 0 && !props.writeBackColor && !props.writeCollapsedTitle &&
        !props.writeFormat && props.currentRowUse < 0 && !props.writeTitleDataPath) {
        return true;
    }
    if (!groupPropertyInRange(props.orientation, 3, u"Ориентация группы", error) ||
        !groupPropertyInRange(props.behavior, 2, u"Поведение группы", error) ||
        !groupPropertyInRange(props.representation, 3, u"Представление группы", error) ||
        !groupPropertyInRange(props.horizontalSpacing, 5, u"Отступ по горизонтали", error) ||
        !groupPropertyInRange(props.verticalSpacing, 5, u"Отступ по вертикали", error) ||
        !groupPropertyInRange(props.horizontalAlign, 3, u"Выравнивание по горизонтали", error) ||
        !groupPropertyInRange(props.verticalAlign, 3, u"Выравнивание по вертикали", error) ||
        !groupPropertyInRange(props.throughAlign, 2, u"«Через интервал»", error) ||
        !groupPropertyInRange(props.childItemsWidth, 5, u"Ширина колонок группы", error) ||
        !groupPropertyInRange(props.controlRepresentation, 1, u"Представление управления", error)) {
        return false;
    }
    if (props.childrenAlign >= 0 && props.childrenAlign < 1) {
        setError(error, u"Выравнивание детей: недопустимое значение 0");
        return false;
    }
    if (props.childrenAlign == 4 || props.childrenAlign > 6) {
        setError(error, u"Выравнивание детей: значение " +
                            numberText(static_cast<std::uint64_t>(props.childrenAlign)) +
                            u" не измерено (поддержаны 1, 2, 3, 5 и 6)");
        return false;
    }
    if (!groupPropertyInRange(props.currentRowUse, 2, u"Текущая строка", error)) {
        return false;
    }
    TextNode* layout = item == nullptr ? nullptr : findFormLayoutNode(*item, u"29");
    if (layout == nullptr || layout->children.size() < 29) {
        setError(error, u"У группы нет узла расположения");
        return false;
    }
    TextNode color;
    if (props.writeBackColor && !formColorNode(props.backColor, &color, error)) {
        return false;
    }
    // Ориентация: положение 1 — «горизонтальная», 22 и 27 повторяют её с
    // уточнением вида.  У платформенного умолчания (нет `<Group>` в XML)
    // запись `1,2,2` — это «горизонтальная, если помещается».
    static constexpr int kOrientation[4][3] = {
        {0, 0, 0},  // вертикальная
        {1, 1, 1},  // горизонтальная
        {1, 1, 3},  // всегда горизонтальная
        {1, 2, 2},  // горизонтальная, если помещается
    };
    static constexpr int kBehavior[3][3] = {
        {0, 0, 0},  // обычное
        {1, 1, 1},  // сворачиваемое
        {1, 2, 2},  // всплывающее
    };
    if (props.orientation >= 0) {
        setIntegerChild(*layout, 1, kOrientation[props.orientation][0]);
        setIntegerChild(*layout, 22, kOrientation[props.orientation][1]);
        setIntegerChild(*layout, 27, kOrientation[props.orientation][2]);
    }
    if (props.behavior >= 0) {
        setIntegerChild(*layout, 10, kBehavior[props.behavior][0]);
        setIntegerChild(*layout, 24, kBehavior[props.behavior][1]);
        setIntegerChild(*layout, 28, kBehavior[props.behavior][2]);
    }
    if (props.representation >= 0) {
        setIntegerChild(*layout, 3, props.representation);
    }
    if (props.showTitle >= 0) {
        setIntegerChild(*layout, 4, props.showTitle != 0 ? 1 : 0);
    }
    if (props.collapsed >= 0) {
        setIntegerChild(*layout, 12, props.collapsed != 0 ? 1 : 0);
    }
    if (props.childItemsWidth >= 0) {
        setIntegerChild(*layout, 2, props.childItemsWidth);
    }
    if (props.writeBackColor) {
        if (layout->children.size() > 9) {
            layout->children[9] = std::move(color);
        }
    }
    if (props.controlRepresentation >= 0) {
        setIntegerChild(*layout, 11, props.controlRepresentation);
    }
    if (props.showLeftMargin >= 0) {
        setIntegerChild(*layout, 13, props.showLeftMargin != 0 ? 1 : 0);
    }
    if (props.writeCollapsedTitle) {
        setLocalizedText(*layout, 14, props.collapsedTitle);
    }
    if (props.horizontalSpacing >= 0) {
        setIntegerChild(*layout, 15, props.horizontalSpacing);
    }
    if (props.verticalSpacing >= 0) {
        setIntegerChild(*layout, 16, props.verticalSpacing);
    }
    if (props.horizontalAlign >= 0) {
        setIntegerChild(*layout, 17, props.horizontalAlign);
    }
    if (props.verticalAlign >= 0) {
        setIntegerChild(*layout, 18, props.verticalAlign);
    }
    if (props.throughAlign >= 0) {
        setIntegerChild(*layout, 19, props.throughAlign);
    }
    if (props.childrenAlign >= 0) {
        setIntegerChild(*layout, 20, props.childrenAlign);
    }
    if (props.writeTitleDataPath) {
        setTitleDataPathChild(*layout, props.titleDataPathCode);
    }
    if (props.writeFormat) {
        // Формат — локализованная запись: {1,0} без формата и
        // {1,1,{"ru","…"}} с текстом (ADR-0186).
        setLocalizedText(*layout, 6, props.format);
    }
    if (props.currentRowUse >= 0) {
        setIntegerChild(*layout, 25, props.currentRowUse);
    }
    return true;
}

/// Число детей контейнера — двадцать первое поле записи; у листа его нет.
std::size_t formItemChildCount(const TextNode& item) {
    if (item.children.size() <= 21 || !item.children[21].isInteger()) {
        return 0;
    }
    const std::int64_t count = item.children[21].toInteger();
    if (count < 0 || count > 512) {
        return 0;
    }
    return static_cast<std::size_t>(count);
}

/// Пишет свойства контейнера в саму запись элемента — ADR-0185 и ADR-0189.
/// Положения проверены по разбору payload: доступность — 10 (умолчание 1),
/// «только чтение» — 11, ширина — 12, высота — 13, растяжение — 14 и 15
/// (0 — нет, 1 — да, 2 — не задано), цвет текста заголовка — 16, шрифт
/// заголовка — 17, сочетание клавиш — 18; видимость, представление подсказки и
/// положение в родителе стоят **после детей**, поэтому их номера считаются от
/// их числа: видимость — `22 + 2·N`, представление подсказки — `23 + 2·N`,
/// положение по горизонтали — третье с конца, по вертикали — второе с конца.
///
/// Замер 8.3.27 (ADR-0189) показал, что эти положения общие у страницы (вид 4),
/// группы страниц (вид 3), обычной группы (вид 5) и группы кнопок (вид 6):
/// у всех четырёх `Enabled` стоит десятым полем после кода записи.  Раньше
/// функция писала видимость по постоянному номеру 22 и портила запись
/// непустого контейнера: по этому номеру лежит UUID класса первой пары детей,
/// и платформа переставала читать форму («Ошибка формата потока»).
bool patchFormGroupRecord(TextNode* item, const FormGroupRecord& props, std::u16string* error) {
    if (props.enabled < 0 && props.readOnly < 0 && props.width < 0 && props.height < 0 &&
        props.horizontalStretch < 0 && props.verticalStretch < 0 && props.visible < 0 &&
        props.toolTipRepresentation < 0 && props.groupHorizontalAlign < 0 &&
        props.groupVerticalAlign < 0 && !props.writeTitleTextColor &&
        !props.titleFont.write && !props.writeShortcut) {
        return true;
    }
    if (item == nullptr || item->children.size() < 29) {
        setError(error, u"Запись группы короче измеренной");
        return false;
    }
    if (item->children.size() > 5 && item->children[5].isInteger()) {
        const std::int64_t kind = item->children[5].toInteger();
        if (kind != 3 && kind != 4 && kind != 5 && kind != 6) {
            setError(error, u"Свойства записи поддержаны у страницы, группы "
                            u"страниц, обычной группы и группы кнопок");
            return false;
        }
    }
    const std::size_t childCount = formItemChildCount(*item);
    const std::size_t visibleIndex = 22 + 2 * childCount;
    const std::size_t toolTipIndex = visibleIndex + 1;
    if (item->children.size() <= toolTipIndex ||
        !item->children[visibleIndex].isInteger() ||
        !item->children[toolTipIndex].isInteger()) {
        setError(error, u"Запись контейнера не совпала с замером: по номеру "
                        u"видимости нет целого поля");
        return false;
    }
    const std::size_t groupHorizontalIndex = item->children.size() - 3;
    const std::size_t groupVerticalIndex = item->children.size() - 2;
    if (!groupPropertyInRange(props.toolTipRepresentation, 8, u"Представление подсказки",
                              error) ||
        !groupPropertyInRange(props.groupHorizontalAlign, 3, u"Положение по горизонтали",
                              error) ||
        !groupPropertyInRange(props.groupVerticalAlign, 3, u"Положение по вертикали", error)) {
        return false;
    }
    // Промежуточное значение 4 у представления подсказки в замере не
    // встретилось: у платформы это «авто», которое пишется нулём.
    if (props.toolTipRepresentation == 4) {
        setError(error, u"Представление подсказки: значение 4 не измерено "
                        u"(поддержаны 0, 1, 2, 3, 5, 6, 7 и 8)");
        return false;
    }
    if (props.horizontalStretch > 2 || props.verticalStretch > 2) {
        setError(error, u"Растяжение группы: ожидается 0, 1 или 2");
        return false;
    }
    TextNode color;
    if (props.writeTitleTextColor &&
        !formColorNode(props.titleTextColor, &color, error)) {
        return false;
    }
    if (props.enabled >= 0) {
        setIntegerChild(*item, 10, props.enabled != 0 ? 1 : 0);
    }
    if (props.readOnly >= 0) {
        setIntegerChild(*item, 11, props.readOnly != 0 ? 1 : 0);
    }
    if (props.width >= 0) {
        setIntegerChild(*item, 12, props.width);
    }
    if (props.height >= 0) {
        setIntegerChild(*item, 13, props.height);
    }
    if (props.horizontalStretch >= 0) {
        setIntegerChild(*item, 14, props.horizontalStretch);
    }
    if (props.verticalStretch >= 0) {
        setIntegerChild(*item, 15, props.verticalStretch);
    }
    if (props.writeTitleTextColor) {
        item->children[16] = std::move(color);
    }
    if (props.visible >= 0) {
        setIntegerChild(*item, visibleIndex, props.visible != 0 ? 1 : 0);
    }
    if (props.toolTipRepresentation >= 0) {
        setIntegerChild(*item, toolTipIndex, props.toolTipRepresentation);
    }
    if (props.groupHorizontalAlign >= 0) {
        setIntegerChild(*item, groupHorizontalIndex, props.groupHorizontalAlign);
    }
    if (props.groupVerticalAlign >= 0) {
        setIntegerChild(*item, groupVerticalIndex, props.groupVerticalAlign);
    }
    // Шрифт заголовка и сочетание клавиш — положения 17 и 18 записи: замер
    // 8.3.27 (ADR-0186).  У шаблона группы там умолчания платформы
    // `{7,3,0,1,100}` и `{0,0,0}`, поэтому снятие значения возвращает их.
    if (props.titleFont.write) {
        TextNode font;
        if (!formFontNode(props.titleFont, &font, error)) {
            return false;
        }
        if (item->children.size() > 17) {
            item->children[17] = std::move(font);
        }
    }
    if (props.writeShortcut) {
        TextNode shortcut;
        if (!formShortcutNode(props.shortcut, &shortcut, error)) {
            return false;
        }
        if (item->children.size() > 18) {
            item->children[18] = std::move(shortcut);
        }
    }
    return true;
}

/// Блок поля 20 у страницы — `{18,…}` из двадцати полей (замер ADR-0189).
/// Показ заголовка — шестое поле, фон — девятое, ориентация (`Group`) — второе,
/// шестнадцатое и семнадцатое: вертикальная — `0,0,0` (так же, как отсутствие
/// `<Group>`), горизонтальная — `1,1,1`, всегда горизонтальная — `1,1,3`,
/// «если помещается» — `1,2,2`.
struct FormPageLayout {
    int showTitle = -1;
    int orientation = -1;
    bool writeBackColor = false;
    std::u16string backColor;
};

bool patchFormPageLayout(TextNode* item, const FormPageLayout& props, std::u16string* error) {
    if (props.showTitle < 0 && props.orientation < 0 && !props.writeBackColor) {
        return true;
    }
    TextNode* block = item == nullptr ? nullptr : findFormLayoutNode(*item, u"18");
    if (block == nullptr || block->children.size() < 20) {
        setError(error, u"У страницы нет блока расположения {18,…}");
        return false;
    }
    if (!groupPropertyInRange(props.orientation, 3, u"Ориентация страницы", error)) {
        return false;
    }
    if (props.showTitle >= 0) {
        setIntegerChild(*block, 6, props.showTitle != 0 ? 1 : 0);
    }
    if (props.orientation >= 0) {
        static constexpr int kOrientation[4][3] = {
            {0, 0, 0},  // вертикальная (и отсутствие <Group>)
            {1, 1, 1},  // горизонтальная
            {1, 1, 3},  // всегда горизонтальная
            {1, 2, 2},  // горизонтальная, если помещается
        };
        setIntegerChild(*block, 2, kOrientation[props.orientation][0]);
        setIntegerChild(*block, 16, kOrientation[props.orientation][1]);
        setIntegerChild(*block, 17, kOrientation[props.orientation][2]);
    }
    if (props.writeBackColor) {
        TextNode color;
        if (!formColorNode(props.backColor, &color, error)) {
            return false;
        }
        block->children[9] = std::move(color);
    }
    return true;
}

/// Блок поля 20 у группы страниц — `{4, представление, {0,1,0}, 2, 0, признак}`
/// (замер ADR-0189).  Представление пишется и первым полем блока, и шестым:
/// у закладок сверху это `1,1`, снизу — `2,2`, «без закладок» — `0,0`; если
/// `<PagesRepresentation>` в XML не задан, платформа пишет `1` и `6`.
struct FormPagesLayout {
    int representation = -1;
};

bool patchFormPagesLayout(TextNode* item, const FormPagesLayout& props, std::u16string* error) {
    if (props.representation < 0) {
        return true;
    }
    TextNode* block = item == nullptr ? nullptr : findFormLayoutNode(*item, u"4");
    if (block == nullptr || block->children.size() < 6) {
        setError(error, u"У группы страниц нет блока расположения {4,…}");
        return false;
    }
    if (!groupPropertyInRange(props.representation, 2, u"Представление закладок", error)) {
        return false;
    }
    setIntegerChild(*block, 1, props.representation);
    setIntegerChild(*block, 5, props.representation);
    return true;
}

/// Блок поля 20 у группы кнопок — `{2, {0}, 2, отображение}` (замер ADR-0189):
/// `0` — авто (кнопки подписями), `2` — компактно (пиктограммы вплотную).
/// Первое поле блока — ссылка «источник команд» (замер ADR-0190).
struct FormButtonGroupLayout {
    int representation = -1;
    /// Готовый узел ссылки источника команд: `{0}` — свойство снимается,
    /// `{номер, GUID коллекции}` — команды формы, элемента или глобальные.
    bool writeCommandSource = false;
    TextNode commandSource;
};

/// GUID коллекций из ссылки «источник команд» группы кнопок (замер 8.3.27,
/// ADR-0190): коллекция элементов формы — команды самой формы и команды
/// элемента, отдельная коллекция — глобальные команды командной панели.
constexpr std::u16string_view kFormItemsCollectionGuid =
    u"02023637-7868-4a5f-8576-835a76e0c9ba";
constexpr std::u16string_view kGlobalCommandsCollectionGuid =
    u"2ef6d6fa-847a-485e-8684-d37a3ab5efb8";

/// Ссылка источника команд группы кнопок (замер ADR-0190): `{0}` — свойство
/// не задано, `{0, <GUID элементов>}` — команды формы, `{0, <GUID глобальных
/// команд>}` — глобальные команды командной панели, `{<номер>, <GUID
/// элементов>}` — команды элемента формы с этим номером.  Имя элемента
/// (`Item.Список`) ищется в записи формы: платформа хранит номер, который
/// стоит вторым полем записи элемента.
bool formCommandSourceNode(TextNode& root, const std::u16string& value,
                           TextNode* out, std::u16string* error) {
    if (out == nullptr) {
        setError(error, u"Источник команд: некуда писать");
        return false;
    }
    TextNode node{TextNode::Kind::List, {}, {}};
    const std::u16string trimmed = v8::base::trim(value);
    if (trimmed.empty()) {
        node.children.push_back(integerNode(0));
        *out = std::move(node);
        return true;
    }
    std::int64_t itemId = 0;
    std::u16string collection(kFormItemsCollectionGuid);
    if (v8::base::equalsIgnoreCase(trimmed, u"Form")) {
        // Команды формы: номер 0 и коллекция её элементов.
    } else if (v8::base::equalsIgnoreCase(trimmed, u"FormCommandPanelGlobalCommands")) {
        collection.assign(kGlobalCommandsCollectionGuid);
    } else if (trimmed.size() > 5 &&
               v8::base::equalsIgnoreCase(trimmed.substr(0, 5), u"Item.")) {
        const std::u16string name = trimmed.substr(5);
        TextNode* target = findFormItemNode(root, name);
        if (target == nullptr || target->children.size() < 2 ||
            !target->children[1].isList() || target->children[1].children.empty() ||
            !target->children[1].children[0].isInteger()) {
            setError(error, u"Источник команд: элемент формы «" + name + u"» не найден");
            return false;
        }
        itemId = target->children[1].children[0].toInteger();
    } else {
        setError(error, u"Источник команд «" + trimmed +
                            u"» не поддержан (пишутся Form, "
                            u"FormCommandPanelGlobalCommands и Item.<имя>)");
        return false;
    }
    node.children.push_back(integerNode(static_cast<int>(itemId)));
    node.children.push_back(TextNode{TextNode::Kind::Value, collection, {}});
    *out = std::move(node);
    return true;
}

bool patchFormButtonGroupLayout(TextNode* item, const FormButtonGroupLayout& props,
                                std::u16string* error) {
    if (props.representation < 0 && !props.writeCommandSource) {
        return true;
    }
    TextNode* block = item == nullptr ? nullptr : findFormLayoutNode(*item, u"2");
    if (block == nullptr || block->children.size() < 4) {
        setError(error, u"У группы кнопок нет блока расположения {2,…}");
        return false;
    }
    if (props.representation >= 0) {
        if (props.representation != 0 && props.representation != 2) {
            setError(error, u"Отображение группы кнопок: недопустимое значение " +
                                numberText(static_cast<std::uint64_t>(props.representation)) +
                                u" (поддержаны 0 — авто и 2 — компактно)");
            return false;
        }
        setIntegerChild(*block, 3, props.representation);
    }
    if (props.writeCommandSource) {
        block->children[1] = props.commandSource;
    }
    return true;
}

/// Шрифт элемента `<Font>` — замер 8.3.27 (ADR-0187, ADR-0188): у поля он
/// лежит в узле расположения, а место зависит от вида поля — поле ввода
/// (узел `{36,…}`) сороковое, надпись и флажок (общий узел `{11,…}`)
/// десятое и седьмое, поле-картинка (`{10,…}`) двенадцатое, календарь
/// (`{6,…}`) десятое; у кнопки — двадцать второе поле записи, у надписи
/// (вид 12) — пятнадцатое.  У группы, страницы, таблицы и остальных видов
/// полей место не измерено, поэтому писатель отказывает, а не пишет шрифт
/// наугад.
bool patchItemFont(TextNode* item, const FormFontSpec& spec, std::u16string* error) {
    if (item == nullptr || item->children.empty() || !item->children[0].isInteger()) {
        setError(error, u"Элемент формы не записан: шрифт писать некуда");
        return false;
    }
    const std::int64_t typeCode = item->children[0].toInteger();
    TextNode* slot = nullptr;
    if (typeCode == 37) {
        // Вид поля — шестое поле записи: 1 — надпись, 2 — ввод, 3 — флажок,
        // 4 — картинка, 8 — календарь.
        const int fieldKind = item->children.size() > 5 && item->children[5].isInteger()
                                  ? static_cast<int>(item->children[5].toInteger())
                                  : -1;
        std::u16string_view layoutCode;
        std::size_t fontIndex = 0;
        switch (fieldKind) {
        case 2:
            layoutCode = u"36";
            fontIndex = 40;
            break;
        case 1:
            layoutCode = u"11";
            fontIndex = 10;
            break;
        case 3:
            layoutCode = u"11";
            fontIndex = 7;
            break;
        case 4:
            layoutCode = u"10";
            fontIndex = 12;
            break;
        case 8:
            layoutCode = u"6";
            fontIndex = 10;
            break;
        default:
            setError(error, u"У поля этого вида место шрифта не измерено: шрифт не пишется");
            return false;
        }
        TextNode* layout = findFormLayoutNode(*item, layoutCode);
        if (layout == nullptr) {
            setError(error, u"У поля нет узла расположения {" + std::u16string(layoutCode) +
                                u",…}: шрифт не пишется");
            return false;
        }
        if (layout->children.size() > fontIndex) {
            slot = &layout->children[fontIndex];
        }
    } else if (typeCode == 31) {
        if (item->children.size() > 22) {
            slot = &item->children[22];
        }
    } else if (typeCode == 12) {
        if (item->children.size() > 15) {
            slot = &item->children[15];
        }
    } else {
        setError(error, u"Шрифт пишется только у поля, кнопки и надписи");
        return false;
    }
    if (slot == nullptr) {
        setError(error, u"Запись элемента короче измеренной: шрифт не пишется");
        return false;
    }
    TextNode font;
    if (!formFontNode(spec, &font, error)) {
        return false;
    }
    *slot = std::move(font);
    return true;
}

/// Индексы двух локализованных записей после имени элемента у групп,
/// кнопок, декораций и таблиц: {1,0} — пустой заголовок/подсказка,
/// {1,1,{"ru","…"}} — заполненный.
std::vector<std::size_t> localizedSlotsAfterName(const TextNode& item) {
    std::vector<std::size_t> slots;
    if (item.children.size() <= 6) {
        return slots;
    }
    for (std::size_t i = 7; i < item.children.size() && slots.size() < 2; ++i) {
        if (isItemList(item.children[i])) {
            break;
        }
        if (isLocalizedRecordNode(item.children[i])) {
            slots.push_back(i);
        }
    }
    return slots;
}

/// Вид элемента в таблице GUID-ов событий (`InputField`, `LabelDecoration`,
/// `Pages`, `Table`) — тот же тег, что в `Form.xml`.  Пусто — у вида события
/// не измерены: кнопки вызывают команды, а у обычной группы, страницы и
/// группы кнопок событий в корпусе УТ 11.5.22 нет (замер ADR-0191).
std::u16string formItemEventTag(const TextNode& item) {
    if (item.children.empty() || !item.children[0].isInteger()) {
        return {};
    }
    const std::int64_t code = item.children[0].toInteger();
    if (code == 37) {
        // Вид поля — шестое поле записи (то же, по которому ищется место шрифта).
        if (item.children.size() <= 5 || !item.children[5].isInteger()) {
            return {};
        }
        switch (static_cast<int>(item.children[5].toInteger())) {
        case 1:
            return u"LabelField";
        case 2:
            return u"InputField";
        case 3:
            return u"CheckBoxField";
        case 4:
            return u"PictureField";
        case 5:
            return u"RadioButtonField";
        case 6:
            return u"SpreadSheetDocumentField";
        case 7:
            return u"TextDocumentField";
        case 8:
            return u"CalendarField";
        case 9:
            return u"ProgressBarField";
        case 10:
            return u"TrackBarField";
        case 11:
            return u"ChartField";
        case 14:
            return u"GraphicalSchemaField";
        case 15:
            return u"HTMLDocumentField";
        case 17:
            return u"FormattedDocumentField";
        case 19:
            return u"PlannerField";
        case 20:
            return u"PDFDocumentField";
        default:
            return {};
        }
    }
    if (code == 12) {
        // Подвид декорации — поле перед именем: 1 — картинка, иначе надпись.
        const bool picture = item.children.size() > 5 && item.children[5].isInteger() &&
                             item.children[5].toInteger() == 1;
        return picture ? u"PictureDecoration" : u"LabelDecoration";
    }
    if (code == 22) {
        // Вид группы: события есть только у группы страниц (`OnCurrentPageChange`).
        const bool pages = item.children.size() > 5 && item.children[5].isInteger() &&
                           item.children[5].toInteger() == 3;
        return pages ? u"Pages" : std::u16string();
    }
    if (code >= 48 && code <= 55) {
        return u"Table";
    }
    return {};
}

/// Заменяет запись набора обработчиков по месту: `{n,(GUID,"обработчик")×n,
/// 1,0,(GUID,0,1)×n}`.  Пустой набор даёт `{0,1,0}` — так платформа пишет
/// элемент без событий.
void storeFormEventRecord(TextNode& node, const v8::metadata::FormEventSlot& slot,
                          const std::vector<v8::metadata::FormEventBinding>& events,
                          const std::u16string& tag, bool documentForm) {
    TextNode record =
        v8::metadata::makeFormEventRecord(events, tag, documentForm, nullptr);
    TextNode& container = slot.container == v8::metadata::FormEventSlot::npos
                              ? node
                              : node.children[slot.container];
    container.children[slot.record] = std::move(record);
}

/// Правка набора обработчиков элемента или самой формы (замер ADR-0192).
/// Набор раскладывается по записям так же, как у платформы: `OnChange` — в
/// прямой записи узла (у поля ввода поле 40), остальные события — в записи
/// узла расположения.  Если запись одна (надпись, таблица, страница, события
/// самой формы), в неё идёт весь набор.  Прочие найденные записи очищаются,
/// иначе чтение увидело бы обработчик дважды.
bool patchFormEvents(TextNode& node, const v8::metadata::FormEventEdit& edit,
                     const std::u16string& tag, bool documentForm,
                     std::u16string* error) {
    std::vector<v8::metadata::FormEventBinding> current;
    v8::metadata::readFormEvents(node, &current);
    const std::vector<v8::metadata::FormEventBinding> updated =
        v8::metadata::applyFormEventEdit(current, edit);
    // Обработчик без GUID-а не пишется вовсе: 1С отбросила бы его при загрузке
    // молча, а пользователь считал бы событие привязанным.
    for (const v8::metadata::FormEventBinding& binding : updated) {
        if (v8::metadata::formEventGuid(tag, binding.name, documentForm).empty()) {
            setError(error, u"Событие «" + binding.name + u"» у вида " + tag +
                                u" не измерено: правка не записана");
            return false;
        }
    }
    const std::vector<v8::metadata::FormEventSlot> slots =
        v8::metadata::formEventSlots(node);
    // Из найденных записей предпочитаем заполненную: пустая `{0,1,0}` могла бы
    // оказаться записью другого блока того же вида, а набор с обработчиками —
    // только у настоящей записи события.
    const auto recordCount = [&node](const v8::metadata::FormEventSlot& slot) {
        const TextNode& container = slot.container == v8::metadata::FormEventSlot::npos
                                        ? node
                                        : node.children[slot.container];
        if (slot.record >= container.children.size()) {
            return std::int64_t{0};
        }
        const TextNode& record = container.children[slot.record];
        if (record.children.empty() || !record.children[0].isInteger()) {
            return std::int64_t{0};
        }
        return record.children[0].toInteger();
    };
    std::ptrdiff_t direct = -1;
    std::ptrdiff_t nested = -1;
    std::ptrdiff_t directEmpty = -1;
    std::ptrdiff_t nestedEmpty = -1;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const bool isDirect = slots[i].container == v8::metadata::FormEventSlot::npos;
        const bool filled = recordCount(slots[i]) > 0;
        std::ptrdiff_t& pick = isDirect ? direct : nested;
        std::ptrdiff_t& empty = isDirect ? directEmpty : nestedEmpty;
        if (filled && pick < 0) {
            pick = static_cast<std::ptrdiff_t>(i);
        } else if (!filled && empty < 0) {
            empty = static_cast<std::ptrdiff_t>(i);
        }
    }
    if (direct < 0) {
        direct = directEmpty;
    }
    if (nested < 0) {
        nested = nestedEmpty;
    }
    if (direct < 0 && nested < 0) {
        setError(error, u"У элемента нет записи набора обработчиков: место событий "
                        u"этого вида не измерено");
        return false;
    }
    std::vector<v8::metadata::FormEventBinding> inDirect;
    std::vector<v8::metadata::FormEventBinding> inNested;
    if (direct >= 0 && nested >= 0) {
        for (const v8::metadata::FormEventBinding& binding : updated) {
            if (binding.name == u"OnChange") {
                inDirect.push_back(binding);
            } else {
                inNested.push_back(binding);
            }
        }
    } else if (direct >= 0) {
        inDirect = updated;
    } else {
        inNested = updated;
    }
    if (direct >= 0) {
        storeFormEventRecord(node, slots[static_cast<std::size_t>(direct)], inDirect,
                             tag, documentForm);
    }
    if (nested >= 0) {
        storeFormEventRecord(node, slots[static_cast<std::size_t>(nested)], inNested,
                             tag, documentForm);
    }
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (static_cast<std::ptrdiff_t>(i) == direct ||
            static_cast<std::ptrdiff_t>(i) == nested) {
            continue;
        }
        storeFormEventRecord(node, slots[i], {}, tag, documentForm);
    }
    return true;
}

} // namespace

/// Название первого свойства из набора обычной группы, которое у этого вида
/// контейнера не измерено; пусто — все запрошенные свойства поддержаны.
/// Замер 8.3.27 (ADR-0185, ADR-0189): у страницы из блока `{18,…}` измерены
/// показ заголовка, ориентация и фон, у группы страниц и группы кнопок —
/// только представление, остальные свойства остаются у обычной группы.
std::u16string firstUnsupportedContainerProperty(const FormItemUpdate& draft, int kind) {
    const bool page = kind == 4;
    if (draft.updateOrientation && !page) {
        return u"Ориентация";
    }
    if (draft.updateShowTitle && !page) {
        return u"Показ заголовка";
    }
    if (draft.updateBackColor && !page) {
        return u"Цвет фона";
    }
    if (draft.updateRepresentation) {
        return u"Представление группы";
    }
    if (draft.updateBehavior) {
        return u"Поведение группы";
    }
    if (draft.updateCollapsed) {
        return u"Свёрнутость";
    }
    if (draft.updateHorizontalSpacing) {
        return u"Отступ по горизонтали";
    }
    if (draft.updateVerticalSpacing) {
        return u"Отступ по вертикали";
    }
    if (draft.updateHorizontalAlign) {
        return u"Выравнивание по горизонтали";
    }
    if (draft.updateVerticalAlign) {
        return u"Выравнивание по вертикали";
    }
    if (draft.updateThroughAlign) {
        return u"«Через интервал»";
    }
    if (draft.updateShowLeftMargin) {
        return u"Левое поле";
    }
    if (draft.updateChildItemsWidth) {
        return u"Ширина колонок";
    }
    if (draft.updateChildrenAlign) {
        return u"Выравнивание детей";
    }
    if (draft.updateControlRepresentation) {
        return u"Представление управления";
    }
    if (draft.updateCollapsedTitle) {
        return u"Заголовок свёрнутой группы";
    }
    if (draft.updateFormat) {
        return u"Формат";
    }
    if (draft.updateCurrentRowUse) {
        return u"Текущая строка";
    }
    if (draft.updateTitleDataPath) {
        return u"Путь к данным заголовка";
    }
    return {};
}

namespace {

/// Третий элемент корня формы — текст модуля (замер ADR-0193): у формы без
/// кода это пустая строка, сам элемент есть всегда.
TextNode* formModuleNode(TextNode& root) {
    constexpr std::size_t kModuleIndex = 2;
    while (root.children.size() <= kModuleIndex) {
        TextNode empty;
        empty.kind = TextNode::Kind::String;
        root.children.push_back(std::move(empty));
    }
    return &root.children[kModuleIndex];
}

/// Дописывает в модуль формы заготовки процедур для поставленных обработчиков
/// (ADR-0193) — как Конфигуратор при выборе события.  Модуль, где процедура уже
/// объявлена, не меняется; сочетание вида элемента и события без замера —
/// ошибка: заготовка с чужой директивой не скомпилируется.
bool ensureFormHandlersInRoot(TextNode& root, const std::u16string& tag,
                              const v8::metadata::FormEventEdit& edit,
                              FormWriteResult* result, std::u16string* error) {
    if (edit.set.empty()) {
        return true;
    }
    TextNode* module = formModuleNode(root);
    std::u16string text = module->isList() ? std::u16string() : module->value;
    std::vector<std::u16string> created;
    if (!v8::metadata::ensureFormHandlers(text, tag, edit.set, &created, error)) {
        return false;
    }
    if (created.empty()) {
        return true;
    }
    module->kind = TextNode::Kind::String;
    module->value = std::move(text);
    if (result != nullptr) {
        for (std::u16string& handler : created) {
            result->handlersCreated.push_back(std::move(handler));
        }
    }
    return true;
}

} // namespace

bool updateFormItem(DatabaseEditor& editor, const FormItemUpdate& draft,
                    FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    const std::u16string catalogWanted = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string itemWanted = v8::base::trim(draft.name);
    if (itemWanted.empty()) {
        setError(error, u"Не задано имя элемента формы");
        return false;
    }
    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    std::u16string ownerText;
    FormOwnerKind ownerKind = FormOwnerKind::None;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::optional<std::u16string> text = decodePayload(rows[i].stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> value = formDescriptorName(*text);
        if (value.has_value() && v8::base::equalsIgnoreCase(*value, formWanted)) {
            formIndex = i;
            formUuid = rows[i].name;
            break;
        }
    }
    if (!selectObjectForm(rows, catalogWanted, formWanted, &formIndex, &formUuid, error,
                          &ownerText, &ownerKind)) {
        return false;
    }
    if (formIndex == rows.size()) {
        setError(error, u"Форма «" + formWanted + u"» не найдена");
        return false;
    }
    std::size_t payloadIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == formUuid + u".0") {
            payloadIndex = i;
            break;
        }
    }
    if (payloadIndex == rows.size()) {
        setError(error, u"У формы «" + formWanted + u"» нет payload");
        return false;
    }
    std::u16string targetText;
    if (!decodeStoredText(rows[payloadIndex], &targetText, error)) {
        return false;
    }
    TextNode targetRoot;
    TextError parseError;
    if (!v8::metadata::cf::parseText(targetText, targetRoot, &parseError)) {
        setError(error, u"Форма «" + formWanted + u"» не разобрана: " + parseError.toString());
        return false;
    }
    TextNode* item = findFormItemNode(targetRoot, itemWanted);
    if (item == nullptr) {
        setError(error, u"Элемент формы «" + itemWanted + u"» не найден");
        return false;
    }
    if (item->children.size() < 7) {
        setError(error, u"Элемент формы «" + itemWanted + u"» повреждён");
        return false;
    }
    const std::u16string typeCode = item->children[0].scalar();
    const bool field = typeCode == u"37";
    const bool group = typeCode == u"19" || typeCode == u"21" || typeCode == u"22";
    // Вид контейнера: 3 — группа страниц, 4 — страница, 5 — обычная группа,
    // 6 — группа кнопок.  Свойства записи у всех четырёх общие (ADR-0189),
    // а блок поля 20 у каждого вида свой.
    const int containerKind =
        group && item->children.size() > 5 && item->children[5].isInteger()
            ? static_cast<int>(item->children[5].toInteger())
            : -1;
    // Заголовок и подсказка есть у всех элементов формы; остальные свойства
    // ниже применяются только к полям и группам.

    if (draft.updateTitle || draft.updateTooltip) {
        if (field) {
            if (draft.updateTitle) {
                setLocalizedText(*item, 9, draft.title);
            }
            if (draft.updateTooltip) {
                setLocalizedText(*item, 10, draft.tooltip);
            }
        } else {
            const std::vector<std::size_t> slots = localizedSlotsAfterName(*item);
            if (draft.updateTitle && !slots.empty()) {
                setLocalizedText(*item, slots[0], draft.title);
            }
            if (draft.updateTooltip && slots.size() > 1) {
                setLocalizedText(*item, slots[1], draft.tooltip);
            }
        }
    }
    if (draft.updateTitleLocation && field) {
        setIntegerChild(*item, 7, draft.titleLocation);
    }
    if (draft.updateVisible && field) {
        setIntegerChild(*item, 43, draft.visible ? 1 : 0);
    }
    if (draft.updateEnabled && field) {
        setIntegerChild(*item, 13, draft.enabled ? 1 : 0);
    }
    if (draft.updateReadOnly && field) {
        setIntegerChild(*item, 14, draft.readOnly ? 1 : 0);
    }

    TextNode* layout = findFormLayoutNode(*item, field ? u"36" : u"29");
    if ((draft.updateWidth || draft.updateHeight || draft.updateMultiLine) && field) {
        if (layout == nullptr) {
            setError(error, u"У поля «" + itemWanted + u"» нет узла макета");
            return false;
        }
        if (draft.updateWidth) {
            setIntegerChild(*layout, 2, draft.width > 0 ? draft.width : 0);
        }
        if (draft.updateHeight) {
            setIntegerChild(*layout, 3, draft.height > 0 ? draft.height : 0);
        }
        if (draft.updateMultiLine) {
            setIntegerChild(*layout, 8, draft.multiLine ? 1 : 2);
        }
    }
    if (group) {
        // У группы ширина и высота, доступность, видимость и «только чтение»
        // лежат в самой записи элемента, а не в узле расположения (ADR-0185).
        FormGroupRecord record;
        if (draft.updateEnabled) {
            record.enabled = draft.enabled ? 1 : 0;
        }
        if (draft.updateVisible) {
            record.visible = draft.visible ? 1 : 0;
        }
        if (draft.updateReadOnly) {
            record.readOnly = draft.readOnly ? 1 : 0;
        }
        if (draft.updateWidth) {
            record.width = draft.width > 0 ? draft.width : 0;
        }
        if (draft.updateHeight) {
            record.height = draft.height > 0 ? draft.height : 0;
        }
        if (draft.updateStretch) {
            record.horizontalStretch = draft.horizontalStretch;
            record.verticalStretch = draft.verticalStretch;
        }
        if (draft.updateToolTipRepresentation) {
            record.toolTipRepresentation = draft.toolTipRepresentation;
        }
        if (draft.updateGroupHorizontalAlign) {
            record.groupHorizontalAlign = draft.groupHorizontalAlign;
        }
        if (draft.updateGroupVerticalAlign) {
            record.groupVerticalAlign = draft.groupVerticalAlign;
        }
        if (draft.updateTitleTextColor) {
            record.writeTitleTextColor = true;
            record.titleTextColor = draft.titleTextColor;
        }
        if (draft.titleFont.write) {
            record.titleFont = draft.titleFont;
        }
        if (draft.updateShortcut) {
            record.writeShortcut = true;
            record.shortcut = draft.shortcut;
        }
        if (!patchFormGroupRecord(item, record, error)) {
            return false;
        }
    }
    // Шрифт элемента `<Font>` — замер 8.3.27 (ADR-0187, ADR-0188): поле любого
    // из пяти измеренных видов, кнопка и надпись; у групп, страниц и таблиц
    // место не измерено.
    if (draft.font.write) {
        if (!patchItemFont(item, draft.font, error)) {
            return false;
        }
    }
    const bool usualGroupLayoutRequested =
        draft.updateOrientation || draft.updateRepresentation ||
        draft.updateShowTitle || draft.updateBehavior || draft.updateCollapsed ||
        draft.updateHorizontalSpacing || draft.updateVerticalSpacing ||
        draft.updateHorizontalAlign || draft.updateVerticalAlign ||
        draft.updateThroughAlign || draft.updateShowLeftMargin ||
        draft.updateChildItemsWidth || draft.updateChildrenAlign ||
        draft.updateControlRepresentation || draft.updateBackColor ||
        draft.updateCollapsedTitle || draft.updateFormat || draft.updateCurrentRowUse ||
        draft.updateTitleDataPath;
    if (usualGroupLayoutRequested || draft.updatePagesRepresentation ||
        draft.updateButtonGroupRepresentation || draft.updateCommandSource) {
        if (!group) {
            setError(error, u"«" + itemWanted + u"» — не группа: свойство группы не пишется");
            return false;
        }
        if (containerKind == 4) {
            // Страница: у блока {18,…} измерены показ заголовка, ориентация и
            // фон (ADR-0189), остальные свойства блока — только у обычной
            // группы.
            const std::u16string unsupported =
                firstUnsupportedContainerProperty(draft, containerKind);
            if (!unsupported.empty()) {
                setError(error, u"У страницы свойство «" + unsupported +
                                    u"» не измерено (поддержаны показ заголовка, "
                                    u"ориентация и фон)");
                return false;
            }
            if (draft.updatePagesRepresentation || draft.updateButtonGroupRepresentation) {
                setError(error, u"«" + itemWanted +
                                    u"» — страница: это свойство пишется у группы "
                                    u"страниц или группы кнопок");
                return false;
            }
            if (draft.updateCommandSource) {
                setError(error, u"«" + itemWanted +
                                    u"» — страница: источник команд пишется у группы "
                                    u"кнопок");
                return false;
            }
            FormPageLayout props;
            if (draft.updateShowTitle) {
                props.showTitle = draft.showTitle ? 1 : 0;
            }
            if (draft.updateOrientation) {
                props.orientation = draft.orientation;
            }
            if (draft.updateBackColor) {
                props.writeBackColor = true;
                props.backColor = draft.backColor;
            }
            if (!patchFormPageLayout(item, props, error)) {
                return false;
            }
        } else if (containerKind == 3 || containerKind == 6) {
            // Группа страниц и группа кнопок: из блока поля 20 измерено только
            // представление (ADR-0189).
            const std::u16string unsupported =
                firstUnsupportedContainerProperty(draft, containerKind);
            if (!unsupported.empty()) {
                setError(error, u"У " +
                                    std::u16string(containerKind == 3 ? u"группы страниц"
                                                                      : u"группы кнопок") +
                                    u" свойство «" + unsupported +
                                    u"» не измерено (поддержано только представление)");
                return false;
            }
            if (draft.updatePagesRepresentation) {
                if (containerKind != 3) {
                    setError(error, u"«" + itemWanted +
                                        u"» — группа кнопок: представление закладок "
                                        u"пишется у группы страниц");
                    return false;
                }
                FormPagesLayout props;
                props.representation = draft.pagesRepresentation;
                if (!patchFormPagesLayout(item, props, error)) {
                    return false;
                }
            }
            if (draft.updateButtonGroupRepresentation) {
                if (containerKind != 6) {
                    setError(error, u"«" + itemWanted +
                                        u"» — не группа кнопок: отображение кнопок "
                                        u"пишется только у неё");
                    return false;
                }
                FormButtonGroupLayout props;
                props.representation = draft.buttonGroupRepresentation;
                if (!patchFormButtonGroupLayout(item, props, error)) {
                    return false;
                }
            }
            if (draft.updateCommandSource) {
                if (containerKind != 6) {
                    setError(error, u"«" + itemWanted +
                                        u"» — не группа кнопок: источник команд "
                                        u"пишется только у неё");
                    return false;
                }
                FormButtonGroupLayout props;
                if (!formCommandSourceNode(targetRoot, draft.commandSource,
                                           &props.commandSource, error)) {
                    return false;
                }
                props.writeCommandSource = true;
                if (!patchFormButtonGroupLayout(item, props, error)) {
                    return false;
                }
            }
        } else {
            if (layout == nullptr) {
                setError(error, u"У группы «" + itemWanted + u"» нет узла макета");
                return false;
            }
            FormGroupLayout props;
            if (draft.updateOrientation) {
                props.orientation = draft.orientation;
            }
            if (draft.updateRepresentation) {
                props.representation = draft.representation;
            }
            if (draft.updateShowTitle) {
                props.showTitle = draft.showTitle ? 1 : 0;
            }
            if (draft.updateBehavior) {
                props.behavior = draft.behavior;
            }
            if (draft.updateCollapsed) {
                props.collapsed = draft.collapsed ? 1 : 0;
            }
            if (draft.updateHorizontalSpacing) {
                props.horizontalSpacing = draft.horizontalSpacing;
            }
            if (draft.updateVerticalSpacing) {
                props.verticalSpacing = draft.verticalSpacing;
            }
            if (draft.updateHorizontalAlign) {
                props.horizontalAlign = draft.horizontalAlign;
            }
            if (draft.updateVerticalAlign) {
                props.verticalAlign = draft.verticalAlign;
            }
            if (draft.updateThroughAlign) {
                props.throughAlign = draft.throughAlign;
            }
            if (draft.updateShowLeftMargin) {
                props.showLeftMargin = draft.showLeftMargin ? 1 : 0;
            }
            if (draft.updateChildItemsWidth) {
                props.childItemsWidth = draft.childItemsWidth;
            }
            if (draft.updateChildrenAlign) {
                props.childrenAlign = draft.childrenAlign;
            }
            if (draft.updateControlRepresentation) {
                props.controlRepresentation = draft.controlRepresentation;
            }
            if (draft.updateBackColor) {
                props.writeBackColor = true;
                props.backColor = draft.backColor;
            }
            if (draft.updateCollapsedTitle) {
                props.writeCollapsedTitle = true;
                props.collapsedTitle = draft.collapsedTitle;
            }
            if (draft.updateFormat) {
                props.writeFormat = true;
                props.format = draft.format;
            }
            if (draft.updateCurrentRowUse) {
                props.currentRowUse = draft.currentRowUse;
            }
            if (draft.updateTitleDataPath) {
                std::u16string code;
                if (!formObjectPathCode(draft.titleDataPath, ownerText, ownerKind, &code, error)) {
                    return false;
                }
                props.writeTitleDataPath = true;
                props.titleDataPathCode = code;
            }
            if (!patchFormGroupLayout(item, props, error)) {
                return false;
            }
            if (draft.updateBehavior) {
                // Поле 11 — старый признак «свёрнутая группа» у форм прежних
                // версий платформы; вместе с поведением оно сбрасывается.
                setIntegerChild(*layout, 11, 0);
            }
            if (draft.updatePagesRepresentation || draft.updateButtonGroupRepresentation) {
                setError(error, u"«" + itemWanted +
                                    u"» — обычная группа: представление закладок и "
                                    u"отображение кнопок пишутся у своих видов");
                return false;
            }
            if (draft.updateCommandSource) {
                setError(error, u"«" + itemWanted +
                                    u"» — обычная группа: источник команд пишется только у "
                                    u"группы кнопок");
                return false;
            }
        }
    }
    if (!draft.updateTitle && !draft.updateTooltip && !draft.updateTitleLocation &&
        !draft.updateVisible && !draft.updateEnabled && !draft.updateReadOnly &&
        !draft.updateMultiLine && !draft.updateWidth && !draft.updateHeight &&
        !draft.updateOrientation && !draft.updateRepresentation &&
        !draft.updateShowTitle && !draft.updateBehavior && !draft.updateCollapsed &&
        !draft.updateColumnsCount && !draft.updateHorizontalSpacing &&
        !draft.updateVerticalSpacing && !draft.updateHorizontalAlign &&
        !draft.updateVerticalAlign && !draft.updateGroupHorizontalAlign &&
        !draft.updateGroupVerticalAlign && !draft.updateThroughAlign &&
        !draft.updateShowLeftMargin && !draft.updateChildItemsWidth &&
        !draft.updateChildrenAlign && !draft.updateControlRepresentation &&
        !draft.updateStretch &&
        !draft.updateToolTipRepresentation && !draft.updateBackColor &&
        !draft.updateTitleTextColor && !draft.updateCollapsedTitle &&
        !draft.titleFont.write && !draft.font.write && !draft.updateShortcut && !draft.updateFormat &&
        !draft.updateCurrentRowUse && !draft.updateTitleDataPath &&
        !draft.updatePagesRepresentation && !draft.updateButtonGroupRepresentation &&
        !draft.updateCommandSource && draft.events.empty()) {
        setError(error, u"Не указаны изменения элемента формы");
        return false;
    }

    if (!draft.events.empty()) {
        const std::u16string tag = formItemEventTag(*item);
        if (tag.empty()) {
            setError(error, u"У элемента «" + itemWanted +
                                u"» события не измерены: вид записи не поддержан "
                                u"(кнопки, обычные группы и страницы событий не имеют)");
            return false;
        }
        if (!patchFormEvents(*item, draft.events, tag,
                             ownerKind == FormOwnerKind::Document, error)) {
            return false;
        }
        if (draft.createHandlers &&
            !ensureFormHandlersInRoot(targetRoot, tag, draft.events, result, error)) {
            return false;
        }
    }

    const std::vector<std::uint8_t> payload = encodePayload(serializeTextNode(targetRoot));
    rows[payloadIndex].stored = v8::storage::deflateStored(payload);
    rows[payloadIndex].dataSize = numberText(payload.size());
    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, formUuid + u".0", error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());

    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

bool updateFormGroup(DatabaseEditor& editor, const FormGroupUpdate& draft,
                     FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    const std::u16string catalogWanted = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string groupWanted = v8::base::trim(draft.name);
    const std::u16string newName = v8::base::trim(draft.newName);
    if (groupWanted.empty() || newName.empty() || !isValidCatalogName(newName, error)) {
        setError(error, u"Недопустимое новое имя группы: «" + newName + u"»");
        return false;
    }
    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::optional<std::u16string> text = decodePayload(rows[i].stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> value = formDescriptorName(*text);
        if (value.has_value() && v8::base::equalsIgnoreCase(*value, formWanted)) {
            formIndex = i;
            formUuid = rows[i].name;
            break;
        }
    }
    if (!selectObjectForm(rows, catalogWanted, formWanted, &formIndex, &formUuid, error)) {
        return false;
    }
    if (formIndex == rows.size()) {
        setError(error, u"Форма «" + formWanted + u"» не найдена");
        return false;
    }
    std::size_t payloadIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == formUuid + u".0") {
            payloadIndex = i;
            break;
        }
    }
    if (payloadIndex == rows.size()) {
        setError(error, u"У формы «" + formWanted + u"» нет payload");
        return false;
    }
    std::u16string targetText;
    if (!decodeStoredText(rows[payloadIndex], &targetText, error)) {
        return false;
    }
    TextNode targetRoot;
    TextError parseError;
    if (!v8::metadata::cf::parseText(targetText, targetRoot, &parseError)) {
        setError(error, u"Форма «" + formWanted + u"» не разобрана: " + parseError.toString());
        return false;
    }
    TextNode* header = targetRoot.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    const std::optional<std::size_t> groupIndexValue = groupIndex(*header, groupWanted);
    if (!groupIndexValue.has_value() || *groupIndexValue < 2) {
        setError(error, u"Группа «" + groupWanted + u"» не найдена");
        return false;
    }
    if (v8::base::equalsIgnoreCase(groupWanted, u"Основная")) {
        setError(error, u"Группу «Основная» переименовывать нельзя");
        return false;
    }
    const std::optional<std::size_t> clash = groupIndex(*header, newName);
    if (clash.has_value() && *clash != *groupIndexValue) {
        setError(error, u"Группа «" + newName + u"» уже существует");
        return false;
    }
    TextNode& group = header->children[*groupIndexValue];
    if (group.children.size() < 26) {
        setError(error, u"Повреждён узел группы «" + groupWanted + u"»");
        return false;
    }
    group.children[6] = TextNode{TextNode::Kind::String, newName, {}};
    for (TextNode& child : group.children) {
        if (child.isList() && child.children.size() > 6 &&
            child.children[0].scalar() == u"12") {
            child.children[6] =
                TextNode{TextNode::Kind::String, newName + u"РасширеннаяПодсказка", {}};
            break;
        }
    }
    if (!draft.title.empty()) {
        TextNode title{TextNode::Kind::List, {}, {}};
        title.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
        title.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
        TextNode pair{TextNode::Kind::List, {}, {}};
        pair.children.push_back(TextNode{TextNode::Kind::String, u"ru", {}});
        pair.children.push_back(TextNode{TextNode::Kind::String, draft.title, {}});
        title.children.push_back(std::move(pair));
        group.children[7] = std::move(title);
    }

    const std::vector<std::uint8_t> payload = encodePayload(serializeTextNode(targetRoot));
    rows[payloadIndex].stored = v8::storage::deflateStored(payload);
    rows[payloadIndex].dataSize = numberText(payload.size());
    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, formUuid + u".0", error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());

    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

bool removeFormGroup(DatabaseEditor& editor, const FormGroupDelete& draft,
                     FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    const std::u16string catalogWanted = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string groupWanted = v8::base::trim(draft.name);
    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::optional<std::u16string> text = decodePayload(rows[i].stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> value = formDescriptorName(*text);
        if (value.has_value() && v8::base::equalsIgnoreCase(*value, formWanted)) {
            formIndex = i;
            formUuid = rows[i].name;
            break;
        }
    }
    if (!selectObjectForm(rows, catalogWanted, formWanted, &formIndex, &formUuid, error)) {
        return false;
    }
    if (formIndex == rows.size()) {
        setError(error, u"Форма «" + formWanted + u"» не найдена");
        return false;
    }
    std::size_t payloadIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == formUuid + u".0") {
            payloadIndex = i;
            break;
        }
    }
    if (payloadIndex == rows.size()) {
        setError(error, u"У формы «" + formWanted + u"» нет payload");
        return false;
    }
    std::u16string targetText;
    if (!decodeStoredText(rows[payloadIndex], &targetText, error)) {
        return false;
    }
    TextNode targetRoot;
    TextError parseError;
    if (!v8::metadata::cf::parseText(targetText, targetRoot, &parseError)) {
        setError(error, u"Форма «" + formWanted + u"» не разобрана: " + parseError.toString());
        return false;
    }
    TextNode* header = targetRoot.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    const std::optional<std::size_t> groupIndexValue = groupIndex(*header, groupWanted);
    if (!groupIndexValue.has_value() || *groupIndexValue < 2) {
        setError(error, u"Группа «" + groupWanted + u"» не найдена");
        return false;
    }
    if (v8::base::equalsIgnoreCase(groupWanted, u"Основная")) {
        setError(error, u"Группу «Основная» удалять нельзя");
        return false;
    }
    if (header->children[*groupIndexValue].children.size() < 23) {
        setError(error, u"Повреждён узел группы «" + groupWanted + u"»");
        return false;
    }
    const std::int64_t count = header->children[*groupIndexValue - 2].toInteger();
    if (count <= 1) {
        setError(error, u"Счётчик групп уже пуст");
        return false;
    }
    header->children[*groupIndexValue - 2] =
        TextNode{TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(count - 1)), {}};
    header->children.erase(header->children.begin() +
                               static_cast<std::ptrdiff_t>(*groupIndexValue),
                           header->children.begin() +
                               static_cast<std::ptrdiff_t>(*groupIndexValue + 2));

    const std::vector<std::uint8_t> payload = encodePayload(serializeTextNode(targetRoot));
    rows[payloadIndex].stored = v8::storage::deflateStored(payload);
    rows[payloadIndex].dataSize = numberText(payload.size());
    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, formUuid + u".0", error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());

    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

namespace {

/// Коллекция команд формы: GUID один и тот же у всех исследованных форм
/// 8.3.27 (замер ADR-0177).
constexpr std::u16string_view kFormCommandCollection =
    u"409b9a53-7f7e-4178-86c1-33176c7c7a7a";

/// Коллекция дочерних элементов командной панели: платформа пишет один и тот
/// же GUID в записи кнопок всех форм (замер ADR-0177).
constexpr std::u16string_view kCommandBarChildCollection =
    u"a9f3b1ac-f51b-431e-b102-55a69acdecad";

/// Узел кнопки командной панели, снятый с формы 8.3.27: тридцать первое
/// поле — ссылка на команду формы, подсказка — вложенный узел декорации.
constexpr std::u16string_view kFormButtonTemplate =
    u"{31,{12,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,\"BTN\",{1,0},1,{1,409b9a53-7f7e-4178-86c1-3" 
    u"3176c7c7a7a},{0},3,0,0,0,2,2,0,0,0,{3,4,{0}},{3,4,{0}},{3,4,{0}},{7,3,0,1,100},{0,0,0},0,{4,0,{0" 
    u"},\"\",-1,-1,1,0,\"\"},1,{\"Pattern\"},\"\",2,0,1,{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba}," 
    u"0,0,0,0,\"BTN_TOOLTIP\",{1,0},{1,0},1,0,0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1," 
    u"0},{3,4,{0}},{3,4,{0}},{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},0" 
    u",0,1,0,0,1,0,3,3,0,0},{\"U\"},1,0,0,1,0,0,0,3,3,3,0,0,0,0,0,0,1,0}";

/// Узел команды формы, снятый с формы 8.3.27: имя, локализованный заголовок
/// и имя обработчика.
constexpr std::u16string_view kFormCommandTemplate =
    u"{9,{1,409b9a53-7f7e-4178-86c1-33176c7c7a7a},\"CMD\",{1,1,{\"ru\",\"TITLE\"}},{1,0},{0,{0,{\"B\"," 
    u"1},0}},{0,0,0},{4,0,{0},\"\",-1,-1,1,0,\"\"},\"ACTION\",3,0,0,{0,0},1,0,1,0,0,2}";

/// Ссылка на элемент коллекции у декораций: платформа пишет её у каждой
/// надписи.  UUID различает не контейнер, а класс элемента — группы и
/// страницы идут с cd5394d0, поля с 77ffcc29, кнопки с a9f3b1ac (замер
/// ADR-0179).  Поле 22 контейнера при этом не переписывается: у группы с
/// полями и надписью там остаётся класс полей, и платформа такую смешанную
/// коллекцию читает.
constexpr std::u16string_view kDecorationCollection =
    u"3d3cb80c-508b-41fa-8a18-680cdf5f1712";

/// Узел надписи, снятый с формы 8.3.27: седьмое поле — имя, восьмое —
/// заголовок, двадцать первое — служебное контекстное меню (запись вида 22 с
/// пустым номером), двадцать седьмое — подсказка, вложенная декорация.
constexpr std::u16string_view kFormDecorationTemplate =
    u"{12,{12,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,\"DEC\",{1,1,{\"ru\",\"TITLE\"}},"
    u"{1,0},1,0,0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},"
    u"{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},1,{22,{0},0,0,0,8,\"DECCTX\",{1,0},"
    u"{1,0},0,1,0,0,0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{1,1},0,1,0,0,0,3,3,0},1,2,"
    u"{1,{1,1,{\"ru\",\"TITLE\"}},0},0,1,{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,"
    u"\"DECTIP\",{1,0},{1,0},1,0,0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},"
    u"{3,4,{0}},{3,4,{0}},{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},"
    u"0,0,1,0,0,1,0,3,3,0,0},1,0,0,1,0,3,3,0,0}";

/// Группа страниц, снятая с формы 8.3.27: код 22, вид группы 3, поле 20 —
/// блок закладок `{4,1,{0,1,0},2,0,1}` (TabsOnTop).  По форме запись совпадает
/// с обычной группой и страницей: поля 0–19 общие, дальше идут счётчик
/// элементов (поле 21) и пары «UUID класса, элемент», затем хвост
/// `1,0,1,<подсказка>,0,3,3,0` (замер ADR-0180).
constexpr std::u16string_view kFormPagesTemplate =
    u"{22,{12,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,3,\"PG\",{1,0},{1,0},0,1,0,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{4,1,{0,1,0},2,0,1},0,1,0,1,"
    u"{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,\"PGTIP\",{1,0},{1,0},1,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},"
    u"{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},0,0,1,0,0,1,0,3,3,0,0},"
    u"0,3,3,0}";

/// Страница внутри группы страниц: тот же код 22 и вид группы 4, но поле 20
/// занято не закладками, а узлом макета `{18,…}` (замер ADR-0180).
constexpr std::u16string_view kFormPageTemplate =
    u"{22,{14,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,4,\"PG\",{1,0},{1,0},0,1,0,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{18,{4,0,{0},\"\",-1,-1,1,0,\"\"},0,0,{0},{1,0},1,"
    u"{\"Pattern\"},\"\",{3,4,{0}},0,0,3,3,0,0,0,0,{3,4,{0}},{7,3,0,1,100}},0,1,0,1,"
    u"{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,\"PGTIP\",{1,0},{1,0},1,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},"
    u"{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},0,0,1,0,0,1,0,3,3,0,0},"
    u"0,3,3,0}";

/// Обычная группа, снятая с формы 8.3.27 при загрузке выгрузки с
/// `<UsualGroup name="…"/>`: код 22, вид 5, поле 20 — узел расположения
/// `{29,…}`; у контейнера «Основная» в тех же полях `0,0,0`, поэтому клон
/// контейнера давал группе чужие значения.  Дальше счётчик элементов (поле
/// 21), пары «UUID класса, элемент», хвост `1,0,1`, подсказка и `0,3,3,0`
/// (замер ADR-0183).  Имя элемента подставляется вместо `GRP`, имя подсказки —
/// вместо `GRPTIP`, номера — `patchGroupLikeNumbers`.
constexpr std::u16string_view kFormGroupTemplate =
    u"{22,{12,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,5,\"GRP\",{1,0},{1,0},0,1,0,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,"
    u"{29,1,0,2,1,{0},{1,0},{\"Pattern\"},\"\",{3,4,{0}},1,0,0,1,{1,0},0,0,3,3,2,0,1,2,"
    u"{3,4,{0}},0,2,0,2,3},"
    u"0,1,0,1,"
    u"{12,{13,02023637-7868-4a5f-8576-835a76e0c9ba},0,0,0,0,\"GRPTIP\",{1,0},{1,0},1,0,0,2,2,"
    u"{3,4,{0}},{7,3,0,1,100},{0,0,0},1,{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},"
    u"{3,0,{0},0,1,0,48312c09-257f-4b29-b280-284dd89efc1e}},0,1,2,{1,{1,0},0},0,0,1,0,0,1,0,3,3,0,0},"
    u"0,3,3,0}";

/// Место элемента в бинарном payload формы: список-контейнер, индекс узла,
/// индекс счётчика элементов и начало пар «UUID коллекции, элемент».
struct FormItemLocation {
    TextNode* list = nullptr;
    std::size_t itemIndex = 0;
    std::size_t countIndex = 0;
    std::size_t pairStart = 0;
};

/// Индекс автономной командной панели в заголовке формы: у неё вид группы 9.
std::size_t commandBarItemIndex(const TextNode& header) {
    for (std::size_t i = 0; i < header.children.size(); ++i) {
        const TextNode& child = header.children[i];
        if (!isItemList(child) || child.children.size() < 7) {
            continue;
        }
        if (child.children[0].scalar() == u"22" && child.children[5].scalar() == u"9") {
            return i;
        }
    }
    return header.children.size();
}

/// Имя элемента формы: у полей, групп и декораций шестое поле, у кнопок —
/// пятое (там у остальных видов вид поля или вид группы).
std::u16string formItemName(const TextNode& item) {
    if (item.children.size() > 6 && item.children[5].isString()) {
        return item.children[5].scalar();
    }
    if (item.children.size() > 6) {
        return item.children[6].scalar();
    }
    return {};
}

/// Ищет элемент по имени в контейнере: счётчик по countIndex, пары идут с
/// pairStart, в каждой паре сначала UUID коллекции, затем узел элемента.
/// Дочерние элементы группы и командной панели лежат так же, только счётчик
/// у них двадцать первый.
bool locateFormItemInList(TextNode& list, std::size_t countIndex, std::size_t pairStart,
                          std::u16string_view name, FormItemLocation* out) {
    if (countIndex >= list.children.size() || !list.children[countIndex].isInteger()) {
        return false;
    }
    const std::int64_t count = list.children[countIndex].toInteger();
    for (std::int64_t i = 0; i < count; ++i) {
        const std::size_t uuidIndex = pairStart + static_cast<std::size_t>(i) * 2;
        const std::size_t itemIndex = uuidIndex + 1;
        if (itemIndex >= list.children.size()) {
            break;
        }
        TextNode& item = list.children[itemIndex];
        if (isItemList(item) && item.children.size() > 6 &&
            formItemName(item) == name) {
            out->list = &list;
            out->itemIndex = itemIndex;
            out->countIndex = countIndex;
            out->pairStart = pairStart;
            return true;
        }
        if (item.isList() && item.children.size() > 23 &&
            item.children[21].isInteger() && item.children[22].isGuid()) {
            if (locateFormItemInList(item, 21, 22, name, out)) {
                return true;
            }
        }
    }
    return false;
}

bool locateFormItem(TextNode& header, std::u16string_view name, FormItemLocation* out) {
    const std::size_t bar = commandBarItemIndex(header);
    if (bar == header.children.size()) {
        return false;
    }
    if (locateFormItemInList(header, bar + 1, bar + 2, name, out)) {
        return true;
    }
    // Элементы командной панели лежат не в списке элементов заголовка, а в
    // самой панели — у неё счётчик двадцать первый, пары идут с двадцать
    // второго поля.
    return locateFormItemInList(header.children[bar], 21, 22, name, out);
}

/// Место контейнера дочерних элементов: счётчик элементов и начало пар
/// «UUID класса, элемент».  У верхнего уровня формы пары идут сразу за
/// командной панелью, у групп, страниц и панелей — с двадцать второго поля.
struct FormItemContainer {
    TextNode* list = nullptr;
    std::size_t countIndex = 0;
    std::size_t pairStart = 0;
};

/// Вид группы или страницы (поле 6 записи кода 22): 3 — страницы, 4 —
/// страница, 5 — обычная группа, 6 — группа кнопок, 9 — командная панель.
int groupViewOf(const TextNode& item) {
    if (!isItemList(item) || item.children.size() <= 5 ||
        item.children[0].scalar() != u"22" || !item.children[5].isInteger()) {
        return -1;
    }
    return static_cast<int>(item.children[5].toInteger());
}

/// Контейнер элемента по индексу узла внутри заголовка формы.
FormItemContainer containerOfList(TextNode& list, std::size_t countIndex,
                                  std::size_t pairStart) {
    FormItemContainer container;
    container.list = &list;
    container.countIndex = countIndex;
    container.pairStart = pairStart;
    return container;
}

/// Верхний уровень формы: счётчик элементов стоит за командной панелью.
bool topLevelContainer(TextNode& header, FormItemContainer* out) {
    const std::size_t bar = commandBarItemIndex(header);
    if (bar + 1 >= header.children.size() || !header.children[bar + 1].isInteger()) {
        return false;
    }
    *out = containerOfList(header, bar + 1, bar + 2);
    return true;
}

/// Контейнер именованного элемента: `views` — допустимые виды группы, пустой
/// набор — любой элемент с детьми.  Узел без счётчика детей не контейнер.
bool namedContainer(TextNode& header, std::u16string_view name,
                    const std::vector<int>& views, FormItemContainer* out) {
    FormItemLocation location;
    if (!locateFormItem(header, name, &location)) {
        return false;
    }
    TextNode& node = location.list->children[location.itemIndex];
    if (node.children.size() <= 22 || !node.children[21].isInteger()) {
        return false;
    }
    if (!views.empty()) {
        const int view = groupViewOf(node);
        bool allowed = false;
        for (const int candidate : views) {
            if (candidate == view) {
                allowed = true;
                break;
            }
        }
        if (!allowed) {
            return false;
        }
    }
    *out = containerOfList(node, 21, 22);
    return true;
}

/// Дописывает пару «UUID класса, элемент» в конец контейнера.
bool appendToContainer(FormItemContainer& container, std::u16string_view classUuid,
                       const TextNode& item, std::u16string* error) {
    const std::int64_t count = container.list->children[container.countIndex].toInteger();
    const std::size_t insertAt =
        container.pairStart + static_cast<std::size_t>(count) * 2;
    if (insertAt > container.list->children.size()) {
        setError(error, u"Повреждён контейнер элементов формы");
        return false;
    }
    container.list->children.insert(container.list->children.begin() +
                                        static_cast<std::ptrdiff_t>(insertAt),
                                    TextNode{TextNode::Kind::Value,
                                             std::u16string(classUuid), {}});
    container.list->children.insert(container.list->children.begin() +
                                        static_cast<std::ptrdiff_t>(insertAt + 1),
                                    item);
    container.list->children[container.countIndex] = TextNode{
        TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(count + 1)), {}};
    return true;
}

/// Отсоединяет элемент вместе с UUID его класса: из контейнера уходит пара
/// «UUID класса, элемент» со сдвигом счётчика.  Это то же правило, по которому
/// удаляет `removeFormItem`: элемент и его класс уходят вместе, счётчик
/// уменьшается, соседи остаются на месте (замер ADR-0179).
bool detachFormItem(const FormItemLocation& location, TextNode* item, std::u16string* classUuid,
                    std::u16string* error) {
    if (item == nullptr || location.list == nullptr || location.itemIndex == 0 ||
        location.itemIndex >= location.list->children.size() ||
        location.countIndex >= location.list->children.size() ||
        !location.list->children[location.countIndex].isInteger() ||
        !location.list->children[location.itemIndex - 1].isGuid()) {
        setError(error, u"Повреждён контейнер элемента формы");
        return false;
    }
    const std::int64_t count = location.list->children[location.countIndex].toInteger();
    if (count <= 0) {
        setError(error, u"Повреждён счётчик элементов формы");
        return false;
    }
    *classUuid = location.list->children[location.itemIndex - 1].scalar();
    *item = location.list->children[location.itemIndex];
    location.list->children.erase(
        location.list->children.begin() + static_cast<std::ptrdiff_t>(location.itemIndex - 1),
        location.list->children.begin() + static_cast<std::ptrdiff_t>(location.itemIndex + 1));
    location.list->children[location.countIndex] = TextNode{
        TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(count - 1)), {}};
    return true;
}

/// Заголовок элемента формы: локализованная строка `{1,1,{"ru","текст"}}` или
/// пустая `{1,0}`.  У групп, страниц и декораций заголовок стоит седьмым полем.
TextNode formItemTitle(const std::u16string& title) {
    TextNode node{TextNode::Kind::List, {}, {}};
    node.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
    if (title.empty()) {
        node.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
        return node;
    }
    node.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
    TextNode pair{TextNode::Kind::List, {}, {}};
    pair.children.push_back(TextNode{TextNode::Kind::String, u"ru", {}});
    pair.children.push_back(TextNode{TextNode::Kind::String, title, {}});
    node.children.push_back(std::move(pair));
    return node;
}

/// Номер и UUID подсказки в только что разобранном шаблоне: подсказка лежит
/// хвостом контейнера, её номер — «+1» от номера элемента.  Индекс подсказки
/// свой у каждого вида: у надписи это двадцать седьмое поле, у группы и
/// страницы — двадцать шестое (замеры ADR-0179, ADR-0180).
bool patchGroupLikeNumbers(TextNode* node, const std::u16string& id,
                           const std::u16string& tooltipId, std::size_t tooltipIndex,
                           std::u16string* error) {
    if (node == nullptr || node->children.size() <= tooltipIndex ||
        !node->children[1].isList() || node->children[1].children.empty() ||
        !node->children[tooltipIndex].isList() ||
        node->children[tooltipIndex].children.size() <= 1 ||
        !node->children[tooltipIndex].children[1].isList()) {
        setError(error, u"Шаблон элемента формы не соответствует замеру");
        return false;
    }
    node->children[1].children[0] = TextNode{TextNode::Kind::Value, id, {}};
    node->children[tooltipIndex].children[1].children[0] =
        TextNode{TextNode::Kind::Value, tooltipId, {}};
    return true;
}

bool hasFormButtons(const TextNode& node) {
    if (isItemList(node) && !node.children.empty() && node.children[0].scalar() == u"31") {
        return true;
    }
    for (const TextNode& child : node.children) {
        if (hasFormButtons(child)) {
            return true;
        }
    }
    return false;
}

/// Первая кнопка в форме: платформа дописывает в заголовок четыре записи
/// интерфейса и вставляет три записи «кнопка на панели / в «Еще»» перед
/// счётчиком элементов.  Значения сняты с формы без кнопок после загрузки
/// платформой формы с кнопкой (ADR-0177).
bool patchHeaderForFirstButton(TextNode* header) {
    if (header == nullptr || header->children.size() <= 21) {
        return false;
    }
    if (!header->children[18].isInteger() || header->children[18].toInteger() != 1) {
        return false;
    }
    TextNode barFlag{TextNode::Kind::List, {}, {}};
    barFlag.children.push_back(TextNode{TextNode::Kind::String, u"B", {}});
    barFlag.children.push_back(TextNode{TextNode::Kind::Value, u"0", {}});
    TextNode usage{TextNode::Kind::List, {}, {}};
    usage.children.push_back(TextNode{TextNode::Kind::String, u"U", {}});
    TextNode defaultFlag{TextNode::Kind::List, {}, {}};
    defaultFlag.children.push_back(TextNode{TextNode::Kind::String, u"B", {}});
    defaultFlag.children.push_back(TextNode{TextNode::Kind::Value, u"1", {}});
    std::vector<TextNode> inserted;
    inserted.push_back(TextNode{TextNode::Kind::Value, u"24", {}});
    inserted.push_back(std::move(barFlag));
    inserted.push_back(TextNode{TextNode::Kind::Value, u"25", {}});
    inserted.push_back(std::move(usage));
    inserted.push_back(TextNode{TextNode::Kind::Value, u"26", {}});
    inserted.push_back(std::move(defaultFlag));
    header->children.insert(header->children.begin() + 21, inserted.begin(), inserted.end());
    header->children[18] = TextNode{TextNode::Kind::Value, u"4", {}};
    return true;
}

/// Обратная операция: последняя кнопка удалена — заголовок возвращается к
/// виду формы без кнопок.
bool unpatchHeaderAfterLastButton(TextNode* header) {
    if (header == nullptr || header->children.size() <= 26) {
        return false;
    }
    if (!header->children[18].isInteger() || header->children[18].toInteger() != 4) {
        return false;
    }
    for (std::size_t i = 21; i < 27; i += 2) {
        if (!header->children[i].isInteger()) {
            return false;
        }
    }
    if (header->children[22].isList()) {
        if (header->children[22].children.size() != 2 ||
            header->children[22].children[0].scalar() != u"B" ||
            header->children[22].children[1].scalar() != u"0") {
            return false;
        }
    }
    header->children.erase(header->children.begin() + 21,
                           header->children.begin() + 27);
    header->children[18] = TextNode{TextNode::Kind::Value, u"1", {}};
    return true;
}

std::int64_t maximumCommandId(const TextNode& commands) {
    std::int64_t maximum = 0;
    for (std::size_t i = 2; i < commands.children.size(); ++i) {
        const TextNode& entry = commands.children[i];
        if (!entry.isList() || entry.children.size() < 2 || !entry.children[1].isList() ||
            entry.children[1].children.empty()) {
            continue;
        }
        if (entry.children[1].children[0].isInteger()) {
            const std::int64_t id = entry.children[1].children[0].toInteger();
            if (id > maximum) {
                maximum = id;
            }
        }
    }
    return maximum;
}

bool replaceTemplateToken(std::u16string* text, std::u16string_view token,
                          std::u16string_view value) {
    const std::size_t position = text->find(token);
    if (position == std::u16string::npos) {
        return false;
    }
    text->replace(position, token.size(), value);
    return true;
}

bool readFormPayloadForWrite(DatabaseEditor& editor, const std::u16string& owner,
                             const std::u16string& form,
                             std::vector<FileRow>* stagedRowsOut,
                             std::vector<FileRow>* rowsOut, std::size_t* payloadIndexOut,
                             std::u16string* formUuidOut, TextNode* root,
                             std::u16string* error,
                             std::u16string* ownerTextOut = nullptr,
                             FormOwnerKind* ownerKindOut = nullptr) {
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    if (!selectObjectForm(rows, owner, form, &formIndex, &formUuid, error, ownerTextOut,
                          ownerKindOut)) {
        return false;
    }
    std::size_t payloadIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == formUuid + u".0") {
            payloadIndex = i;
            break;
        }
    }
    if (payloadIndex == rows.size()) {
        setError(error, u"У формы «" + v8::base::trim(form) + u"» нет payload");
        return false;
    }
    std::u16string targetText;
    if (!decodeStoredText(rows[payloadIndex], &targetText, error)) {
        return false;
    }
    v8::metadata::cf::TextError parseError;
    if (!v8::metadata::cf::parseText(targetText, *root, &parseError)) {
        setError(error, u"Форма «" + v8::base::trim(form) +
                            u"» не разобрана: " + parseError.toString());
        return false;
    }
    *stagedRowsOut = std::move(stagedRows);
    *rowsOut = std::move(rows);
    *payloadIndexOut = payloadIndex;
    *formUuidOut = formUuid;
    return true;
}

bool writeFormPayload(DatabaseEditor& editor, const std::vector<FileRow>& stagedRows,
                      std::vector<FileRow>& rows, std::size_t payloadIndex, TextNode& root,
                      const std::u16string& formUuid, FormWriteResult* result,
                      std::u16string* error) {
    const std::vector<std::uint8_t> payload = encodePayload(serializeTextNode(root));
    rows[payloadIndex].stored = v8::storage::deflateStored(payload);
    rows[payloadIndex].dataSize = numberText(payload.size());
    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText =
        decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, formUuid + u".0", error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());
    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

} // namespace

bool updateFormEvents(DatabaseEditor& editor, const FormEventsUpdate& draft,
                      FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (draft.events.empty()) {
        setError(error, u"Не указаны изменения событий формы: нужен --event, "
                        u"--remove-event или --clear-events");
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    std::u16string ownerText;
    FormOwnerKind ownerKind = FormOwnerKind::None;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows,
                                 &payloadIndex, &formUuid, &root, error, &ownerText,
                                 &ownerKind)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме «" + formWanted + u"» нет заголовка");
        return false;
    }
    // События самой формы лежат в записи набора среди полей заголовка; у форм
    // документов `BeforeWrite` и `BeforeWriteAtServer` платформа пишет
    // GUID-ами варианта документа (замер ADR-0191).
    if (!patchFormEvents(*header, draft.events, u"Form",
                         ownerKind == FormOwnerKind::Document, error)) {
        return false;
    }
    if (draft.createHandlers &&
        !ensureFormHandlersInRoot(root, u"Form", draft.events, result, error)) {
        return false;
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid,
                            result, error);
}

bool updateFormHeader(DatabaseEditor& editor, const FormHeaderUpdate& draft,
                      FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    if (!draft.updateTitle && !draft.updateAutoTitle &&
        !draft.updateCommandBarLocation && !draft.updateVerticalScroll) {
        setError(error, u"Не указаны свойства заголовка формы: нужны --title, "
                        u"--auto-title, --command-bar или --vertical-scroll");
        return false;
    }
    if (draft.updateCommandBarLocation &&
        (draft.commandBarLocation < 0 || draft.commandBarLocation > 3)) {
        setError(error, u"Положение командной панели: ожидалось 0…3 "
                        u"(нет, авто, сверху, снизу)");
        return false;
    }
    if (draft.updateVerticalScroll &&
        (draft.verticalScroll < 0 || draft.verticalScroll > 3)) {
        setError(error, u"Вертикальная прокрутка: ожидалось 0…3 (авто, "
                        u"использовать, при необходимости, без растягивания)");
        return false;
    }

    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    std::u16string ownerText;
    FormOwnerKind ownerKind = FormOwnerKind::None;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows,
                                 &payloadIndex, &formUuid, &root, error, &ownerText,
                                 &ownerKind)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме «" + formWanted + u"» нет заголовка");
        return false;
    }
    // Прокрутка формы не лежит в фиксированном поле: заголовок заканчивается
    // блоком из 24 полей, и код прокрутки стоит в нём дважды — за 19 и за 9
    // полей до конца (замер ADR-0198 на 24 формах УТ 11.5.22 длиной 52…76 и
    // на сериализации платформой формы из одной `<VerticalScroll>`).
    // Платформа пишет оба поля; если блок короче, правка отклоняется, а не
    // дописывается угаданными полями.  «Авто» (0) у заголовка без блока писать
    // нечего: отсутствие поля и так означает «авто».
    const std::size_t headerFields = header->children.size();
    const TextNode* formatMarker = root.child(0);
    const bool measuredFormat =
        formatMarker != nullptr && formatMarker->isInteger() &&
        formatMarker->toInteger() == 4;
    const bool scrollFieldsPresent =
        measuredFormat && headerFields > 23 &&
        header->children[headerFields - 19].isInteger() &&
        header->children[headerFields - 9].isInteger();
    if (draft.updateVerticalScroll && !scrollFieldsPresent && draft.verticalScroll != 0) {
        setError(error, u"В заголовке формы «" + formWanted +
                            u"» нет полей прокрутки: полей " +
                            numberText(static_cast<std::uint64_t>(headerFields)) +
                            u", нужно хотя бы 24");
        return false;
    }
    std::size_t required = 0;
    if (draft.updateTitle) {
        required = std::max<std::size_t>(required, 11);
    }
    if (draft.updateAutoTitle) {
        required = std::max<std::size_t>(required, 10);
    }
    if (draft.updateCommandBarLocation) {
        required = std::max<std::size_t>(required, 18);
    }
    if (header->children.size() < required) {
        setError(error, u"Заголовок формы «" + formWanted + u"» короче измеренной "
                        u"записи: полей " +
                            numberText(static_cast<std::uint64_t>(header->children.size())) +
                        u", нужно " +
                            numberText(static_cast<std::uint64_t>(required)));
        return false;
    }
    // Заголовок — десятое поле: локализованная строка `{1,1,{"ru",…}}`,
    // снятый заголовок — `{1,0}` (замер ADR-0197).
    if (draft.updateTitle) {
        setLocalizedText(*header, 10, draft.title);
    }
    // Автозаголовок — девятое поле, 0/1.
    if (draft.updateAutoTitle) {
        setIntegerChild(*header, 9, draft.autoTitle ? 1 : 0);
    }
    // Положение командной панели — семнадцатое поле, 0…3 (замер ADR-0191).
    if (draft.updateCommandBarLocation) {
        setIntegerChild(*header, 17, draft.commandBarLocation);
    }
    // Вертикальная прокрутка — два поля блока из 24 полей в конце заголовка,
    // 0…3 (замер ADR-0198); оба пишутся, как у платформы.
    if (draft.updateVerticalScroll && scrollFieldsPresent) {
        setIntegerChild(*header, headerFields - 19, draft.verticalScroll);
        setIntegerChild(*header, headerFields - 9, draft.verticalScroll);
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid,
                            result, error);
}

namespace {

/// Строки конфигурации и UUID выбранной в них формы: общий шаг чтения любого
/// файла формы из базы — `CONFIGSAVE`, если неприменённая конфигурация есть,
/// иначе `CONFIG` (ADR-0193).
bool loadFormFileRows(const std::filesystem::path& databasePath, std::u16string_view owner,
                      std::u16string_view form, std::vector<FileRow>* rows,
                      std::u16string* formUuid, std::u16string* error) {
    const std::u16string formWanted = v8::base::trim(form);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* appliedTable = database->findTable(kConfigTable);
    const Table* stagedTable = database->findTable(kStagedTable);
    if (appliedTable == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error)) {
        return false;
    }
    if (stagedTable != nullptr && !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    *rows = stagedRows.empty() ? std::move(appliedRows) : std::move(stagedRows);
    std::size_t formIndex = rows->size();
    if (!selectObjectForm(*rows, v8::base::trim(owner), formWanted, &formIndex, formUuid,
                          error)) {
        return false;
    }
    return true;
}

} // namespace

bool readFormPayloadText(const std::filesystem::path& databasePath, std::u16string_view owner,
                         std::u16string_view form, std::u16string* text,
                         std::u16string* uuid, std::u16string* error) {
    if (text != nullptr) {
        text->clear();
    }
    if (uuid != nullptr) {
        uuid->clear();
    }
    const std::u16string formWanted = v8::base::trim(form);
    std::vector<FileRow> rows;
    std::u16string formUuid;
    if (!loadFormFileRows(databasePath, owner, form, &rows, &formUuid, error)) {
        return false;
    }
    const FileRow* payload = findFile(rows, formUuid + u".0");
    if (payload == nullptr) {
        setError(error, u"У формы «" + formWanted + u"» нет payload");
        return false;
    }
    std::u16string payloadText;
    if (!decodeStoredText(*payload, &payloadText, error)) {
        return false;
    }
    if (text != nullptr) {
        *text = std::move(payloadText);
    }
    if (uuid != nullptr) {
        *uuid = std::move(formUuid);
    }
    return true;
}

bool replaceFormPayloadText(v8::storage::DatabaseEditor& editor, std::u16string_view owner,
                            std::u16string_view form, std::u16string_view text,
                            FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string ownerText = v8::base::trim(owner);
    const std::u16string formWanted = v8::base::trim(form);
    if (ownerText.empty() || formWanted.empty()) {
        setError(error, u"Не заданы владелец или форма");
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode current;
    if (!readFormPayloadForWrite(editor, ownerText, formWanted, &stagedRows, &rows,
                                 &payloadIndex, &formUuid, &current, error)) {
        return false;
    }
    TextNode snapshot;
    v8::metadata::cf::TextError parseError;
    if (!v8::metadata::cf::parseText(text, snapshot, &parseError)) {
        setError(error, u"Снимок формы «" + formWanted +
                            u"» не разобран: " + parseError.toString());
        return false;
    }
    if (!snapshot.isList() || snapshot.children.size() < 2) {
        setError(error, u"Снимок формы «" + formWanted + u"» не является записью формы");
        return false;
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, snapshot, formUuid,
                            result, error);
}

bool readFormModule(const std::filesystem::path& databasePath, std::u16string_view owner,
                    std::u16string_view form, FormModuleInfo* info, std::u16string* error) {
    if (info != nullptr) {
        *info = FormModuleInfo{};
    }
    const std::u16string formWanted = v8::base::trim(form);
    std::u16string payloadText;
    std::u16string formUuid;
    if (!readFormPayloadText(databasePath, owner, form, &payloadText, &formUuid, error)) {
        return false;
    }
    TextNode root;
    v8::metadata::cf::TextError parseError;
    if (!v8::metadata::cf::parseText(payloadText, root, &parseError)) {
        setError(error, u"Форма «" + formWanted + u"» не разобрана: " + parseError.toString());
        return false;
    }
    if (info != nullptr) {
        info->uuid = formUuid;
        const TextNode* module = root.child(2);
        if (module != nullptr && !module->isList()) {
            info->present = true;
            info->text = module->value;
        }
    }
    return true;
}

bool updateFormModule(DatabaseEditor& editor, std::u16string_view owner,
                      std::u16string_view form, std::u16string_view text,
                      FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string formWanted = v8::base::trim(form);
    if (formWanted.empty()) {
        setError(error, u"Не задано имя формы");
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, v8::base::trim(owner), formWanted, &stagedRows,
                                 &rows, &payloadIndex, &formUuid, &root, error)) {
        return false;
    }
    TextNode* module = formModuleNode(root);
    module->kind = TextNode::Kind::String;
    // В базе модуль лежит с CRLF, а выгрузка платформы пишет его так же:
    // текст от вызывающей стороны приводится к этому виду (замер ADR-0193).
    module->value = v8::metadata::normalizeFormModule(text);
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result,
                            error);
}

bool addFormButton(DatabaseEditor& editor, const FormButtonDraft& draft, FormWriteResult* result,
                   std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    if (name.empty() || !isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя кнопки: «" + name + u"»";
        }
        return false;
    }
    const std::u16string commandName = v8::base::trim(draft.command).empty()
                                           ? name + u"Команда"
                                           : v8::base::trim(draft.command);
    if (!isValidCatalogName(commandName, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя команды: «" + commandName + u"»";
        }
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    FormItemLocation existing;
    if (locateFormItem(*header, name, &existing)) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    TextNode* commands = root.child(5);
    if (commands == nullptr || !commands->isList() || commands->children.size() < 2) {
        setError(error, u"В форме нет раздела команд");
        return false;
    }
    for (std::size_t i = 2; i < commands->children.size(); ++i) {
        const TextNode& entry = commands->children[i];
        if (entry.isList() && entry.children.size() > 2 && entry.children[2].isString() &&
            v8::base::equalsIgnoreCase(entry.children[2].scalar(), commandName)) {
            setError(error, u"Команда «" + commandName + u"» уже есть в форме");
            return false;
        }
    }
    if (!hasFormButtons(*header)) {
        patchHeaderForFirstButton(header);
    }
    // Контейнер кнопки: командная панель формы или названная группа, страница
    // или группа кнопок (замер ADR-0180 — запись кнопки от контейнера не
    // зависит, пара получает класс кнопок).
    FormItemContainer container;
    const std::u16string containerWanted = v8::base::trim(draft.group);
    if (containerWanted.empty()) {
        const std::size_t barIndex = commandBarItemIndex(*header);
        if (barIndex == header->children.size()) {
            setError(error, u"В форме нет командной панели");
            return false;
        }
        TextNode& bar = header->children[barIndex];
        if (bar.children.size() <= 23 || !bar.children[21].isInteger()) {
            setError(error, u"Повреждён узел командной панели формы");
            return false;
        }
        container = containerOfList(bar, 21, 22);
    } else if (!namedContainer(*header, containerWanted, {4, 5, 6}, &container)) {
        setError(error, u"«" + containerWanted + u"» не группа, страница или группа кнопок: "
                        u"кнопка в неё не кладётся");
        return false;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string buttonId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    const std::u16string title = v8::base::trim(draft.title).empty()
                                     ? name
                                     : v8::base::trim(draft.title);
    const std::u16string action =
        v8::base::trim(draft.action).empty() ? commandName : v8::base::trim(draft.action);
    const std::int64_t commandId = maximumCommandId(*commands) + 1;
    std::u16string commandText(kFormCommandTemplate);
    replaceTemplateToken(&commandText, u"CMD", commandName);
    replaceTemplateToken(&commandText, u"TITLE", title);
    replaceTemplateToken(&commandText, u"ACTION", action);
    TextNode commandNode;
    v8::metadata::cf::TextError commandError;
    if (!v8::metadata::cf::parseText(commandText, commandNode, &commandError)) {
        setError(error, u"Не разобран шаблон команды формы: " + commandError.toString());
        return false;
    }
    commandNode.children[1].children[0] =
        TextNode{TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(commandId)), {}};
    const std::int64_t commandCount = commands->children[1].toInteger();
    commands->children.insert(commands->children.begin() +
                                  static_cast<std::ptrdiff_t>(2 + commandCount),
                              commandNode);
    commands->children[1] = TextNode{TextNode::Kind::Value,
                                     numberText(static_cast<std::uint64_t>(commandCount + 1)), {}};

    std::u16string buttonText(kFormButtonTemplate);
    replaceTemplateToken(&buttonText, u"BTN_TOOLTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&buttonText, u"BTN", name);
    TextNode buttonNode;
    v8::metadata::cf::TextError buttonError;
    if (!v8::metadata::cf::parseText(buttonText, buttonNode, &buttonError)) {
        setError(error, u"Не разобран шаблон кнопки формы: " + buttonError.toString());
        return false;
    }
    buttonNode.children[1].children[0] = TextNode{TextNode::Kind::Value, buttonId, {}};
    buttonNode.children[8].children[0] =
        TextNode{TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(commandId)), {}};
    buttonNode.children[32].children[1].children[0] =
        TextNode{TextNode::Kind::Value, tooltipId, {}};

    if (!appendToContainer(container, kCommandBarChildCollection, buttonNode, error)) {
        return false;
    }
    // Действие команды — процедура модуля формы: 1С создаёт заготовку
    // `&НаКлиенте Процедура <действие>(Команда)` (замер ADR-0193).  Если такая
    // процедура уже есть, модуль не меняется.
    if (draft.createHandlers) {
        v8::metadata::FormEventEdit actionEdit;
        actionEdit.set.push_back(v8::metadata::FormEventBinding{u"Action", action});
        if (!ensureFormHandlersInRoot(root, u"Command", actionEdit, result, error)) {
            return false;
        }
    }

    if (!writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error)) {
        return false;
    }
    return true;
}

bool addFormDecoration(DatabaseEditor& editor, const FormDecorationDraft& draft,
                       FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    if (name.empty() || !isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя надписи: «" + name + u"»";
        }
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    FormItemLocation existing;
    if (locateFormItem(*header, name, &existing)) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    TextNode* container = nullptr;
    std::size_t countIndex = 0;
    std::size_t pairStart = 0;
    if (!groupWanted.empty()) {
        FormItemContainer found;
        if (!namedContainer(*header, groupWanted, {4, 5}, &found)) {
            setError(error, u"«" + groupWanted + u"» не группа и не страница: надпись в неё "
                            u"не кладётся");
            return false;
        }
        container = found.list;
        countIndex = found.countIndex;
        pairStart = found.pairStart;
    } else {
        FormItemContainer found;
        if (!topLevelContainer(*header, &found)) {
            setError(error, u"В форме нет контейнера элементов");
            return false;
        }
        container = found.list;
        countIndex = found.countIndex;
        pairStart = found.pairStart;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string decorationId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    const std::u16string title = v8::base::trim(draft.title).empty()
                                     ? name
                                     : v8::base::trim(draft.title);
    std::u16string decorationText(kFormDecorationTemplate);
    replaceTemplateToken(&decorationText, u"DECCTX", name + u"КонтекстноеМеню");
    replaceTemplateToken(&decorationText, u"DECTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&decorationText, u"DEC", name);
    // Заголовок надписи стоит в узле дважды: в собственном заголовке и в
    // заголовке ссылки на данные.
    if (!replaceTemplateToken(&decorationText, u"TITLE", title) ||
        !replaceTemplateToken(&decorationText, u"TITLE", title)) {
        setError(error, u"Не разобран шаблон надписи формы");
        return false;
    }
    TextNode decorationNode;
    v8::metadata::cf::TextError parseError;
    if (!v8::metadata::cf::parseText(decorationText, decorationNode, &parseError)) {
        setError(error, u"Не разобран шаблон надписи формы: " + parseError.toString());
        return false;
    }
    if (!patchGroupLikeNumbers(&decorationNode, decorationId, tooltipId, 26, error)) {
        return false;
    }
    FormItemContainer target{container, countIndex, pairStart};
    if (!appendToContainer(target, kDecorationCollection, decorationNode, error)) {
        return false;
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error);
}

bool addFormPages(DatabaseEditor& editor, const FormPagesDraft& draft, FormWriteResult* result,
                  std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    if (name.empty() || !isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя группы страниц: «" + name + u"»";
        }
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    FormItemLocation existing;
    if (locateFormItem(*header, name, &existing)) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    FormItemContainer container;
    if (!groupWanted.empty()) {
        if (!namedContainer(*header, groupWanted, {4, 5}, &container)) {
            setError(error, u"«" + groupWanted + u"» не группа и не страница: страницы в неё "
                            u"не кладутся");
            return false;
        }
    } else if (!topLevelContainer(*header, &container)) {
        setError(error, u"В форме нет контейнера элементов");
        return false;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string pagesId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    std::u16string pagesText(kFormPagesTemplate);
    replaceTemplateToken(&pagesText, u"PGTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&pagesText, u"PG", name);
    TextNode pagesNode;
    v8::metadata::cf::TextError parseError;
    if (!v8::metadata::cf::parseText(pagesText, pagesNode, &parseError)) {
        setError(error, u"Не разобран шаблон группы страниц: " + parseError.toString());
        return false;
    }
    if (!patchGroupLikeNumbers(&pagesNode, pagesId, tooltipId, 25, error)) {
        return false;
    }
    pagesNode.children[7] = formItemTitle(v8::base::trim(draft.title));
    if (!appendToContainer(container, kGroupsCollection, pagesNode, error)) {
        return false;
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error);
}

bool addFormPage(DatabaseEditor& editor, const FormPageDraft& draft, FormWriteResult* result,
                 std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string pagesWanted = v8::base::trim(draft.pages);
    const std::u16string name = v8::base::trim(draft.name);
    if (name.empty() || !isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя страницы: «" + name + u"»";
        }
        return false;
    }
    if (pagesWanted.empty()) {
        setError(error, u"Не указана группа страниц");
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    FormItemLocation existing;
    if (locateFormItem(*header, name, &existing)) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    FormItemContainer container;
    if (!namedContainer(*header, pagesWanted, {3}, &container)) {
        setError(error, u"«" + pagesWanted + u"» не группа страниц: страница в неё не кладётся");
        return false;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string pageId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    std::u16string pageText(kFormPageTemplate);
    replaceTemplateToken(&pageText, u"PGTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&pageText, u"PG", name);
    TextNode pageNode;
    v8::metadata::cf::TextError parseError;
    if (!v8::metadata::cf::parseText(pageText, pageNode, &parseError)) {
        setError(error, u"Не разобран шаблон страницы: " + parseError.toString());
        return false;
    }
    if (!patchGroupLikeNumbers(&pageNode, pageId, tooltipId, 25, error)) {
        return false;
    }
    pageNode.children[7] = formItemTitle(v8::base::trim(draft.title));
    if (!appendToContainer(container, kGroupsCollection, pageNode, error)) {
        return false;
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error);
}

/// Новая обычная группа пишется шаблоном записи, снятым с платформы (замер
/// ADR-0183), а не клоном «Основной»: клон приносит значения контейнера в
/// поле 20 и требует, чтобы «Основная» была в форме определённой формы.
bool addFormGroup(DatabaseEditor& editor, const FormGroupDraft& draft, FormWriteResult* result,
                  std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    if (name.empty() || !isValidCatalogName(name, error)) {
        if (error != nullptr && error->empty()) {
            *error = u"Недопустимое имя группы: «" + name + u"»";
        }
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    std::u16string ownerText;
    FormOwnerKind ownerKind = FormOwnerKind::None;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error, &ownerText, &ownerKind)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    FormItemLocation existing;
    if (locateFormItem(*header, name, &existing)) {
        setError(error, u"Элемент «" + name + u"» уже есть в форме");
        return false;
    }
    FormItemContainer container;
    if (!topLevelContainer(*header, &container)) {
        setError(error, u"В форме нет контейнера элементов");
        return false;
    }
    std::int64_t maximumId = 0;
    collectFormItemIds(*header, &maximumId);
    const std::u16string groupId = numberText(static_cast<std::uint64_t>(maximumId + 1));
    const std::u16string tooltipId = numberText(static_cast<std::uint64_t>(maximumId + 2));
    std::u16string groupText(kFormGroupTemplate);
    replaceTemplateToken(&groupText, u"GRPTIP", name + u"РасширеннаяПодсказка");
    replaceTemplateToken(&groupText, u"GRP", name);
    TextNode groupNode;
    v8::metadata::cf::TextError parseError;
    if (!v8::metadata::cf::parseText(groupText, groupNode, &parseError)) {
        setError(error, u"Не разобран шаблон группы: " + parseError.toString());
        return false;
    }
    if (!patchGroupLikeNumbers(&groupNode, groupId, tooltipId, 25, error)) {
        return false;
    }
    groupNode.children[7] = formItemTitle(v8::base::trim(draft.title));
    if (draft.collapsed >= 0 && draft.behavior != 1) {
        setError(error, u"Свернуть при открытии можно только сворачиваемую группу");
        return false;
    }
    FormGroupLayout props;
    props.orientation = draft.orientation;
    props.behavior = draft.behavior;
    props.representation = draft.representation;
    props.showTitle = draft.showTitle;
    props.collapsed = draft.collapsed;
    props.horizontalSpacing = draft.horizontalSpacing;
    props.verticalSpacing = draft.verticalSpacing;
    props.horizontalAlign = draft.horizontalAlign;
    props.verticalAlign = draft.verticalAlign;
    props.throughAlign = draft.throughAlign;
    props.showLeftMargin = draft.showLeftMargin;
    props.childItemsWidth = draft.childItemsWidth;
    props.childrenAlign = draft.childrenAlign;
    props.controlRepresentation = draft.controlRepresentation;
    props.writeBackColor = draft.writeBackColor;
    props.backColor = draft.backColor;
    props.writeCollapsedTitle = draft.writeCollapsedTitle;
    props.collapsedTitle = draft.collapsedTitle;
    props.writeFormat = draft.writeFormat;
    props.format = draft.format;
    props.currentRowUse = draft.currentRowUse;
    if (draft.writeTitleDataPath) {
        std::u16string code;
        if (!formObjectPathCode(draft.titleDataPath, ownerText, ownerKind, &code, error)) {
            return false;
        }
        props.writeTitleDataPath = true;
        props.titleDataPathCode = code;
    }
    if (!patchFormGroupLayout(&groupNode, props, error)) {
        return false;
    }
    FormGroupRecord record;
    record.enabled = draft.enabled;
    record.readOnly = draft.readOnly;
    record.width = draft.width;
    record.height = draft.height;
    record.horizontalStretch = draft.horizontalStretch;
    record.verticalStretch = draft.verticalStretch;
    record.toolTipRepresentation = draft.toolTipRepresentation;
    record.groupHorizontalAlign = draft.groupHorizontalAlign;
    record.groupVerticalAlign = draft.groupVerticalAlign;
    record.writeTitleTextColor = draft.writeTitleTextColor;
    record.titleTextColor = draft.titleTextColor;
    record.titleFont = draft.titleFont;
    record.writeShortcut = draft.writeShortcut;
    record.shortcut = draft.shortcut;
    if (!patchFormGroupRecord(&groupNode, record, error)) {
        return false;
    }
    if (!appendToContainer(container, kGroupsCollection, groupNode, error)) {
        return false;
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error);
}

bool removeFormItem(DatabaseEditor& editor, const FormItemDelete& draft, FormWriteResult* result,
                    std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    if (name == u"ФормаКоманднаяПанель") {
        setError(error, u"Командную панель формы удалить нельзя");
        return false;
    }
    FormItemLocation location;
    if (!locateFormItem(*header, name, &location)) {
        setError(error, u"Элемент «" + name + u"» не найден");
        return false;
    }
    if (!location.list->children[location.countIndex].isInteger()) {
        setError(error, u"Повреждён счётчик элементов формы");
        return false;
    }
    const std::int64_t count = location.list->children[location.countIndex].toInteger();
    if (count <= 0 || location.itemIndex == 0) {
        setError(error, u"Повреждён контейнер элемента «" + name + u"»");
        return false;
    }
    location.list->children.erase(location.list->children.begin() +
                                      static_cast<std::ptrdiff_t>(location.itemIndex - 1),
                                  location.list->children.begin() +
                                      static_cast<std::ptrdiff_t>(location.itemIndex + 1));
    location.list->children[location.countIndex] = TextNode{
        TextNode::Kind::Value, numberText(static_cast<std::uint64_t>(count - 1)), {}};
    if (!hasFormButtons(*header)) {
        unpatchHeaderAfterLastButton(header);
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error);
}

bool moveFormItem(DatabaseEditor& editor, const FormItemMove& draft, FormWriteResult* result,
                  std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string name = v8::base::trim(draft.name);
    if (draft.offset == 0) {
        setError(error, u"Смещение равно нулю");
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    FormItemLocation location;
    if (!locateFormItem(*header, name, &location)) {
        setError(error, u"Элемент «" + name + u"» не найден");
        return false;
    }
    if (!location.list->children[location.countIndex].isInteger()) {
        setError(error, u"Повреждён счётчик элементов формы");
        return false;
    }
    const std::int64_t count = location.list->children[location.countIndex].toInteger();
    if (location.itemIndex == 0) {
        setError(error, u"Повреждён контейнер элемента «" + name + u"»");
        return false;
    }
    const std::int64_t position = static_cast<std::int64_t>(
        (location.itemIndex - 1 - location.pairStart) / 2);
    const std::int64_t target = position + draft.offset;
    if (position < 0 || position >= count) {
        setError(error, u"Повреждён контейнер элемента «" + name + u"»");
        return false;
    }
    if (target < 0 || target >= count) {
        setError(error, u"Элемент «" + name + u"» уже на краю порядка");
        return false;
    }
    const std::size_t first = location.pairStart + static_cast<std::size_t>(position) * 2;
    const std::size_t second = location.pairStart + static_cast<std::size_t>(target) * 2;
    for (std::size_t i = 0; i < 2; ++i) {
        std::swap(location.list->children[first + i], location.list->children[second + i]);
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error);
}

namespace {

/// Объясняет, почему элемент «name» не может быть приёмником поля: имени нет,
/// это группа страниц, панель или вообще не группа.
void describeWrongContainer(TextNode& header, const std::u16string& name,
                            std::u16string* error) {
    // Командная панель не лежит в парах элементов заголовка: её имя видно
    // только в самом узле панели.
    const std::size_t bar = commandBarItemIndex(header);
    if (bar < header.children.size() && formItemName(header.children[bar]) == name) {
        setError(error, u"«" + name + u"» — командная панель, а не группа формы");
        return;
    }
    FormItemLocation found;
    if (!locateFormItem(header, name, &found)) {
        setError(error, u"Группа «" + name + u"» не найдена");
        return;
    }
    switch (groupViewOf(found.list->children[found.itemIndex])) {
        case 3:
            setError(error, u"«" + name +
                                u"» — группа страниц: поле кладут на страницу, а не в группу "
                                u"страниц");
            return;
        case 6:
            setError(error, u"«" + name + u"» — группа кнопок: поле в неё не кладётся");
            return;
        default:
            setError(error, u"«" + name +
                                u"» — не группа и не страница: приёмником поля может быть "
                                u"только группа или страница");
            return;
    }
}

} // namespace

bool moveFormFieldToGroup(DatabaseEditor& editor, const FormFieldGroupMove& draft,
                          FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string fieldWanted = v8::base::trim(draft.field);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    // Источник и приёмник ищутся по всему дереву: поля обычно лежат в
    // «Основной», а страницы — внутри группы страниц, поэтому поиск только по
    // верхнему уровню (как в ADR-0068) ни поля, ни страницу не находит.
    FormItemLocation source;
    if (!locateFormItem(*header, fieldWanted, &source)) {
        setError(error, u"Поле «" + fieldWanted + u"» не найдено");
        return false;
    }
    const TextNode& found = source.list->children[source.itemIndex];
    if (!isItemList(found) || found.children.size() <= 6 ||
        found.children[0].scalar() != u"37") {
        setError(error, u"«" + fieldWanted + u"» — не поле ввода");
        return false;
    }
    FormItemContainer destination;
    if (!namedContainer(*header, groupWanted, {4, 5}, &destination)) {
        describeWrongContainer(*header, groupWanted, error);
        return false;
    }
    if (destination.list == source.list) {
        setError(error, u"Поле «" + fieldWanted + u"» уже в «" + groupWanted + u"»");
        return false;
    }
    if (source.itemIndex == 0 || !source.list->children[source.countIndex].isInteger() ||
        source.list->children[source.countIndex].toInteger() <= 0 ||
        !source.list->children[source.itemIndex - 1].isGuid()) {
        setError(error, u"Повреждён контейнер поля «" + fieldWanted + u"»");
        return false;
    }
    // Перенос — это отсоединение и присоединение теми же правилами, что у
    // `removeFormItem` и `addFormDecoration`: пара «UUID класса, элемент»
    // уходит из источника со сдвигом счётчика, а в приёмник дописывается
    // последней.  Класс поля — UUID его собственной пары.
    TextNode detached;
    std::u16string classUuid;
    if (!detachFormItem(source, &detached, &classUuid, error)) {
        return false;
    }
    // Узлы заголовка после удаления сдвинулись: приёмник находится заново.
    FormItemContainer target;
    if (!namedContainer(*header, groupWanted, {4, 5}, &target)) {
        setError(error, u"«" + groupWanted + u"» исчезла после переноса поля");
        return false;
    }
    if (!appendToContainer(target, classUuid, detached, error)) {
        return false;
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error);
}

bool moveFormFieldOutOfGroup(DatabaseEditor& editor, const FormFieldGroupOut& draft,
                             FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string fieldWanted = v8::base::trim(draft.field);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    // Источник ищется по всему дереву: поле могло быть положено и в группу, и
    // на страницу, которая лежит внутри группы страниц (ADR-0181).
    FormItemLocation source;
    if (!locateFormItem(*header, fieldWanted, &source)) {
        setError(error, u"Поле «" + fieldWanted + u"» не найдено");
        return false;
    }
    const TextNode& found = source.list->children[source.itemIndex];
    if (!isItemList(found) || found.children.size() <= 6 || found.children[0].scalar() != u"37") {
        setError(error, u"«" + fieldWanted + u"» — не поле ввода");
        return false;
    }
    FormItemContainer top;
    if (!topLevelContainer(*header, &top)) {
        setError(error, u"В форме не найдено место для элементов верхнего уровня");
        return false;
    }
    if (top.list == source.list) {
        setError(error, u"Поле «" + fieldWanted + u"» уже на верхнем уровне формы");
        return false;
    }
    if (!groupWanted.empty()) {
        FormItemContainer named;
        if (!namedContainer(*header, groupWanted, {4, 5}, &named)) {
            describeWrongContainer(*header, groupWanted, error);
            return false;
        }
        if (named.list != source.list) {
            setError(error, u"Поле «" + fieldWanted + u"» не в «" + groupWanted + u"»");
            return false;
        }
    }
    TextNode detached;
    std::u16string classUuid;
    if (!detachFormItem(source, &detached, &classUuid, error)) {
        return false;
    }
    // Узлы заголовка после удаления сдвинулись: приёмник находится заново.
    FormItemContainer target;
    if (!topLevelContainer(*header, &target)) {
        setError(error, u"В форме не найдено место для элементов верхнего уровня");
        return false;
    }
    if (!appendToContainer(target, classUuid, detached, error)) {
        return false;
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error);
}

bool moveFormFieldInGroup(DatabaseEditor& editor, const FormFieldGroupReorder& draft,
                          FormWriteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const std::u16string owner = v8::base::trim(draft.catalog);
    const std::u16string formWanted = v8::base::trim(draft.form);
    const std::u16string groupWanted = v8::base::trim(draft.group);
    const std::u16string fieldWanted = v8::base::trim(draft.field);
    if (draft.offset == 0) {
        setError(error, u"Смещение равно нулю");
        return false;
    }
    std::vector<FileRow> stagedRows;
    std::vector<FileRow> rows;
    std::size_t payloadIndex = 0;
    std::u16string formUuid;
    TextNode root;
    if (!readFormPayloadForWrite(editor, owner, formWanted, &stagedRows, &rows, &payloadIndex,
                                 &formUuid, &root, error)) {
        return false;
    }
    TextNode* header = root.child(1);
    if (header == nullptr || !header->isList()) {
        setError(error, u"В форме нет заголовка");
        return false;
    }
    // Приёмник порядка — группа или страница в любом месте дерева: страница
    // лежит внутри группы страниц, а не на верхнем уровне.
    FormItemContainer container;
    if (!namedContainer(*header, groupWanted, {4, 5}, &container)) {
        describeWrongContainer(*header, groupWanted, error);
        return false;
    }
    if (!container.list->children[container.countIndex].isInteger()) {
        setError(error, u"Повреждён счётчик элементов «" + groupWanted + u"»");
        return false;
    }
    const std::int64_t count = container.list->children[container.countIndex].toInteger();
    // Переставляются только прямые поля в порядке пар; надписи и прочие
    // соседи остаются на своих местах, в отличие от прежнего переноса региона.
    std::vector<std::size_t> fields;
    for (std::int64_t i = 0; i < count; ++i) {
        const std::size_t itemIndex = container.pairStart + static_cast<std::size_t>(i) * 2 + 1;
        if (itemIndex >= container.list->children.size()) {
            break;
        }
        const TextNode& item = container.list->children[itemIndex];
        if (isItemList(item) && item.children.size() > 6 && item.children[0].scalar() == u"37") {
            fields.push_back(itemIndex);
        }
    }
    if (fields.empty()) {
        setError(error, u"В «" + groupWanted + u"» нет полей");
        return false;
    }
    std::size_t target = fields.size();
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (formItemName(container.list->children[fields[i]]) == fieldWanted) {
            target = i;
            break;
        }
    }
    if (target == fields.size()) {
        setError(error, u"Поле «" + fieldWanted + u"» не найдено в «" + groupWanted + u"»");
        return false;
    }
    const int destination = static_cast<int>(target) + draft.offset;
    if (destination < 0 || destination >= static_cast<int>(fields.size())) {
        setError(error, u"Поле «" + fieldWanted + u"» уже " +
                            (draft.offset < 0 ? u"первое" : u"последнее") + u" в «" +
                            groupWanted + u"»");
        return false;
    }
    // Местами меняются пары целиком: элемент переезжает вместе со своим UUID
    // класса, счётчик не меняется (правило `moveFormItem`).
    const std::size_t first = fields[target] - 1;
    const std::size_t second = fields[static_cast<std::size_t>(destination)] - 1;
    for (std::size_t i = 0; i < 2; ++i) {
        std::swap(container.list->children[first + i], container.list->children[second + i]);
    }
    return writeFormPayload(editor, stagedRows, rows, payloadIndex, root, formUuid, result, error);
}

bool updateForm(DatabaseEditor& editor, const FormUpdate& update, FormWriteResult* result,
                std::u16string* error) {
    if (result != nullptr) {
        *result = FormWriteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    const std::u16string catalogWanted = v8::base::trim(update.catalog);
    const std::u16string oldName = v8::base::trim(update.name);
    const std::u16string newName = v8::base::trim(update.newName);
    if (oldName.empty() || newName.empty() || !isValidCatalogName(newName, error)) {
        if (error != nullptr && !error->empty()) {
            *error = u"Недопустимое имя формы: «" + newName + u"»";
        }
        return false;
    }

    std::size_t catalogIndex = rows.size();
    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    std::u16string catalogText;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::optional<std::u16string> text = decodePayload(rows[i].stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> catalogNameValue = catalogName(*text);
        if (catalogIndex == rows.size() && catalogNameValue.has_value() &&
            v8::base::equalsIgnoreCase(*catalogNameValue, catalogWanted)) {
            catalogIndex = i;
            catalogText = *text;
        }
        const std::optional<std::u16string> formName = formDescriptorName(*text);
        if (formIndex == rows.size() && formName.has_value() &&
            v8::base::equalsIgnoreCase(*formName, oldName)) {
            formIndex = i;
            formUuid = rows[i].name;
        }
    }
    if (catalogIndex == rows.size()) {
        setError(error, u"Справочник «" + catalogWanted + u"» не найден");
        return false;
    }
    if (!selectCatalogForm(rows, catalogWanted, oldName, &formIndex, &formUuid, error)) {
        return false;
    }
    if (formIndex == rows.size()) {
        setError(error, u"Форма «" + oldName + u"» не найдена");
        return false;
    }
    const std::vector<std::u16string> catalogForms = formUuidsOf(catalogText);
    if (std::find(catalogForms.begin(), catalogForms.end(), formUuid) == catalogForms.end()) {
        setError(error, u"Форма «" + oldName + u"» не принадлежит справочнику «" +
                            catalogWanted + u"»");
        return false;
    }
    if (!v8::base::equalsIgnoreCase(oldName, newName)) {
        for (const FileRow& row : rows) {
            if (std::find(catalogForms.begin(), catalogForms.end(), row.name) ==
                catalogForms.end()) {
                continue;
            }
            const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
            if (!text.has_value()) {
                continue;
            }
            const std::optional<std::u16string> value = formDescriptorName(*text);
            if (value.has_value() && v8::base::equalsIgnoreCase(*value, newName)) {
                setError(error, u"Форма «" + newName + u"» уже есть у справочника «" +
                                    catalogWanted + u"»");
                return false;
            }
        }
    }
    const std::optional<std::u16string> descriptorText = decodePayload(rows[formIndex].stored, error);
    if (!descriptorText.has_value()) {
        return false;
    }
    const std::u16string synonym =
        update.updateSynonym ? update.synonym : std::u16string();
    const std::optional<std::u16string> renamed = updateFormDescriptor(
        *descriptorText, newName, update.updateSynonym ? &synonym : nullptr, error);
    if (!renamed.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(*renamed);
    rows[formIndex].stored = v8::storage::deflateStored(descriptorPayload);
    rows[formIndex].dataSize = numberText(descriptorPayload.size());

    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        upsertVersion(*versionsText, formUuid, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());

    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

bool removeForm(DatabaseEditor& editor, std::u16string_view catalog, std::u16string_view name,
                FormDeleteResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = FormDeleteResult{};
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (appliedTable == nullptr || stagedTable == nullptr) {
        setError(error, u"В базе нет таблиц CONFIG/CONFIGSAVE — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*appliedTable, appliedRows, error) ||
        !readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    std::vector<FileRow> rows = stagedRows.empty() ? appliedRows : stagedRows;
    const std::u16string catalogWanted = v8::base::trim(catalog);
    const std::u16string formWanted = v8::base::trim(name);

    std::size_t catalogIndex = rows.size();
    std::size_t formIndex = rows.size();
    std::u16string formUuid;
    std::u16string catalogText;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::optional<std::u16string> text = decodePayload(rows[i].stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> value = catalogName(*text);
        if (catalogIndex == rows.size() && value.has_value() &&
            v8::base::equalsIgnoreCase(*value, catalogWanted)) {
            catalogIndex = i;
            catalogText = *text;
        }
        const std::optional<std::u16string> formName = formDescriptorName(*text);
        if (formIndex == rows.size() && formName.has_value() &&
            v8::base::equalsIgnoreCase(*formName, formWanted)) {
            formIndex = i;
            formUuid = rows[i].name;
        }
    }
    if (catalogIndex == rows.size()) {
        setError(error, u"Справочник «" + catalogWanted + u"» не найден");
        return false;
    }
    if (!selectCatalogForm(rows, catalogWanted, formWanted, &formIndex, &formUuid, error)) {
        return false;
    }
    if (formIndex == rows.size()) {
        setError(error, u"Форма «" + formWanted + u"» не найдена");
        return false;
    }
    const std::vector<std::u16string> catalogForms = formUuidsOf(catalogText);
    if (std::find(catalogForms.begin(), catalogForms.end(), formUuid) == catalogForms.end()) {
        setError(error, u"Форма «" + formWanted + u"» не принадлежит справочнику «" +
                            catalogWanted + u"»");
        return false;
    }
    const std::optional<std::u16string> newCatalog =
        removeFormFromCatalogList(catalogText, formUuid, error);
    if (!newCatalog.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> catalogPayload = encodePayload(*newCatalog);
    rows[catalogIndex].stored = v8::storage::deflateStored(catalogPayload);
    rows[catalogIndex].dataSize = numberText(catalogPayload.size());

    std::size_t versionsIndex = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].name == kVersionsFile) {
            versionsIndex = i;
            break;
        }
    }
    if (versionsIndex == rows.size()) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(rows[versionsIndex].stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions = removeVersionEntries(
        *versionsText, {rows[catalogIndex].name, formUuid, formUuid + u".0"}, error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    rows[versionsIndex].stored = v8::storage::deflateStored(versionsPayload);
    rows[versionsIndex].dataSize = numberText(versionsPayload.size());

    rows.erase(std::remove_if(rows.begin(), rows.end(),
                               [&](const FileRow& row) {
                                   return row.name == formUuid || row.name == formUuid + u".0";
                               }),
               rows.end());
    if (!rewriteStagedRows(editor, stagedRows, rows, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = formUuid;
    }
    return true;
}

bool applyEmptyCatalog(DatabaseEditor& editor, const CatalogDraft& draft,
                       CatalogWriteResult* result, std::u16string* error) {
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    if (!readFileRows(*table, appliedRows, error)) {
        return false;
    }
    if (const Table* staged = editor.findTable(kStagedTable)) {
        std::vector<FileRow> stagedRows;
        if (!readFileRows(*staged, stagedRows, error)) {
            return false;
        }
        if (!stagedRows.empty()) {
            setError(error,
                     u"В базе есть неприменённая конфигурация (CONFIGSAVE): примените её "
                     u"платформой (1cv8 DESIGNER /UpdateDBCfg) или уберите, затем повторите");
            return false;
        }
    }

    // Пустая база не содержит применённой конфигурации: первую конфигурацию
    // пишем сами, без платформы (ADR-0033).
    bool configurationCreated = false;
    std::size_t bootstrappedCaches = 0;
    if (!ensureConfiguration(editor, &configurationCreated, &bootstrappedCaches, error)) {
        return false;
    }
    // Создание конфигурации пересобирает представление базы: строки
    // применённой конфигурации перечитываются по свежему указателю.
    const Table* appliedTable = editor.findTable(kConfigTable);
    if (appliedTable == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    if (!readFileRows(*appliedTable, appliedRows, error)) {
        return false;
    }

    const FileRow* rootRow = findFile(appliedRows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В базе нет применённой конфигурации (в CONFIG нет файла root): "
                        u"создайте конфигурацию платформой и повторите");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }

    PreparedCatalog prepared;
    if (!prepareCatalog(appliedRows, *configUuid, draft, prepared, error)) {
        return false;
    }

    // The platform allocates the next table number from the `DBNames` counter
    // and advances it by two: one number per new table plus one reserved.
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    ListBounds dbNamesBounds;
    if (!findTwoLevelList(dbNamesText, dbNamesBounds, error)) {
        return false;
    }
    const std::uint64_t tableNumber = counterAt(dbNamesText, dbNamesBounds.outerStart) + 1;
    const std::u16string tableName = catalogTableName(static_cast<std::uint32_t>(tableNumber));
    if (editor.findTable(tableName) != nullptr) {
        setError(error, u"Таблица " + tableName + u" уже есть в базе");
        return false;
    }

    v8::storage::NewTableSpec spec;
    spec.descriptor = buildTableDescriptor(static_cast<std::uint32_t>(tableNumber));
    spec.indexes = catalogIndexes();
    v8::storage::TableLocations locations;
    if (!editor.createTable(spec, &locations, error)) {
        return false;
    }

    if (!addTableToSchema(editor, static_cast<std::uint32_t>(tableNumber), error)) {
        return false;
    }
    if (!addTableToDbNames(editor, dbNamesText, dbNamesRecord, prepared.uuid, u"Reference",
                           static_cast<std::uint32_t>(tableNumber), 2, error)) {
        return false;
    }
    std::size_t removedCaches = bootstrappedCaches;
    if (!resetDerivedCaches(editor, &removedCaches, error)) {
        return false;
    }

    const std::vector<std::uint8_t> configPayload = encodePayload(prepared.configText);
    const std::vector<std::uint8_t> versionsPayload = encodePayload(prepared.versionsText);
    const std::vector<std::uint8_t> catalogPayload = encodePayload(prepared.catalogText);
    const std::vector<std::uint8_t> configPacked = v8::storage::deflateStored(configPayload);
    const std::vector<std::uint8_t> versionsPacked = v8::storage::deflateStored(versionsPayload);
    const std::vector<std::uint8_t> catalogPacked = v8::storage::deflateStored(catalogPayload);
    for (const FileRow& row : appliedRows) {
        if (row.name == *configUuid) {
            if (!replaceFileRow(editor, kConfigTable, row, configPacked, configPayload.size(),
                                error)) {
                return false;
            }
        } else if (row.name == kVersionsFile) {
            if (!replaceFileRow(editor, kConfigTable, row, versionsPacked, versionsPayload.size(),
                                error)) {
                return false;
            }
        }
    }
    if (!appendFileRow(editor, kConfigTable, prepared.uuid, u"0", numberText(catalogPayload.size()),
                       u"0", catalogPacked, error)) {
        return false;
    }

    if (result != nullptr) {
        result->uuid = prepared.uuid;
        result->tableName = tableName;
        result->tableNumber = static_cast<std::uint32_t>(tableNumber);
        result->cachesReset = removedCaches;
        result->configurationCreated = configurationCreated;
    }
    return true;
}

bool readCatalogProperties(const std::filesystem::path& databasePath, std::u16string_view name,
                           CatalogUpdateResult* result, std::u16string* error) {
    const std::u16string objectName = v8::base::trim(name);
    if (objectName.empty()) {
        setError(error, u"Не указано имя справочника");
        return false;
    }
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В базе нет применённой конфигурации (в CONFIG нет файла root)");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    if (configRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid);
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    if (!configText.has_value()) {
        return false;
    }
    std::vector<std::u16string> catalogUuids;
    if (!readCatalogUuids(*configText, catalogUuids, error)) {
        return false;
    }

    for (const std::u16string& uuid : catalogUuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        DescriptorSpans descriptor;
        if (!locateDescriptor(*text, uuid, descriptor, nullptr)) {
            continue;
        }
        if (!v8::base::equalsIgnoreCase(descriptor.name, objectName)) {
            continue;
        }
        PresentationSpans presentations;
        const bool havePresentations = locatePresentations(*text, presentations, nullptr);
        if (result != nullptr) {
            result->uuid = row->name;
            result->oldName = descriptor.name;
            result->name = descriptor.name;
            result->synonym = descriptor.synonym;
            result->comment = descriptor.comment;
            if (havePresentations) {
                result->objectPresentation = presentations.value[0];
                result->extendedObjectPresentation = presentations.value[1];
                result->listPresentation = presentations.value[2];
                result->extendedListPresentation = presentations.value[3];
                result->explanation = presentations.value[4];
            }
        }
        return true;
    }
    setError(error, u"Справочник «" + objectName + u"» не найден в применённой конфигурации");
    return false;
}

bool updateCatalog(DatabaseEditor& editor, const CatalogUpdate& update,
                   CatalogUpdateResult* result, std::u16string* error) {
    const bool presentationsChanged =
        update.objectPresentation.has_value() || update.extendedObjectPresentation.has_value() ||
        update.listPresentation.has_value() || update.extendedListPresentation.has_value() ||
        update.explanation.has_value();
    if (!update.name.has_value() && !update.synonym.has_value() && !update.comment.has_value() &&
        !presentationsChanged) {
        setError(error, u"Не указано, что менять: имя, синоним, комментарий или свойства объекта");
        return false;
    }
    const std::u16string objectName = v8::base::trim(update.object);
    if (objectName.empty()) {
        setError(error, u"Не указано имя справочника");
        return false;
    }

    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    if (const Table* staged = editor.findTable(kStagedTable)) {
        std::vector<FileRow> stagedRows;
        if (!readFileRows(*staged, stagedRows, error)) {
            return false;
        }
        if (!stagedRows.empty()) {
            setError(error,
                     u"В базе есть неприменённая конфигурация (CONFIGSAVE): примените её "
                     u"платформой (1cv8 DESIGNER /UpdateDBCfg) или уберите, затем повторите");
            return false;
        }
    }

    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В базе нет применённой конфигурации (в CONFIG нет файла root): "
                        u"создайте конфигурацию платформой и повторите");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    if (configRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid);
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    if (!configText.has_value()) {
        return false;
    }
    std::vector<std::u16string> catalogUuids;
    if (!readCatalogUuids(*configText, catalogUuids, error)) {
        return false;
    }

    // Имя справочника ищется по списку справочников конфигурации: он и есть
    // источник истины о том, какие файлы описывают справочники.
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    for (const std::u16string& uuid : catalogUuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        DescriptorSpans candidate;
        if (!locateDescriptor(*text, uuid, candidate, nullptr)) {
            continue;
        }
        if (v8::base::equalsIgnoreCase(candidate.name, objectName)) {
            objectRow = row;
            objectText = *text;
            spans = std::move(candidate);
            break;
        }
    }
    if (objectRow == nullptr) {
        setError(error, u"Справочник «" + objectName + u"» не найден в применённой конфигурации");
        return false;
    }
    const auto sameRows = std::count_if(rows.begin(), rows.end(), [&](const FileRow& row) {
        return row.name == objectRow->name;
    });
    if (sameRows != 1) {
        setError(error, u"Файл " + objectRow->name + u" встречается в CONFIG несколько раз");
        return false;
    }

    std::u16string newName = spans.name;
    if (update.name.has_value()) {
        newName = v8::base::trim(*update.name);
        if (!isValidCatalogName(newName, error)) {
            return false;
        }
        if (!v8::base::equalsIgnoreCase(newName, spans.name)) {
            for (const std::u16string& uuid : catalogUuids) {
                if (uuid == objectRow->name) {
                    continue;
                }
                const FileRow* row = findFile(rows, uuid);
                if (row == nullptr) {
                    continue;
                }
                const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
                if (!text.has_value()) {
                    continue;
                }
                DescriptorSpans other;
                if (!locateDescriptor(*text, uuid, other, nullptr)) {
                    continue;
                }
                if (v8::base::equalsIgnoreCase(other.name, newName)) {
                    setError(error, u"Справочник «" + newName + u"» уже есть в конфигурации");
                    return false;
                }
            }
        }
    }
    const std::u16string newSynonym =
        update.synonym.has_value() ? v8::base::trim(*update.synonym) : spans.synonym;
    const std::u16string newComment = update.comment.has_value() ? *update.comment : spans.comment;

    // Представления и пояснение лежат в блоке свойств, после описателя;
    // правятся тем же приёмом — заменой своего слота (ADR-0039).
    PresentationSpans presentations;
    const bool havePresentations = locatePresentations(objectText, presentations, nullptr);
    if (presentationsChanged && !havePresentations) {
        setError(error, u"Структура свойств объекта не опознана: представления и пояснение "
                        u"этого объекта не поддерживаются");
        return false;
    }
    const std::optional<std::u16string>* requestedPresentations[PresentationSpans::kCount] = {
        &update.objectPresentation,       &update.extendedObjectPresentation,
        &update.listPresentation,         &update.extendedListPresentation,
        &update.explanation};
    std::array<std::u16string, PresentationSpans::kCount> newPresentations;
    for (std::size_t k = 0; k < newPresentations.size(); ++k) {
        newPresentations[k] = requestedPresentations[k]->has_value() ? **requestedPresentations[k]
                                                                    : presentations.value[k];
    }

    std::u16string updated = objectText;
    // Справа налево: замены не сдвигают границы ещё не тронутых полей.
    if (havePresentations) {
        for (std::size_t k = PresentationSpans::kCount; k-- > 0;) {
            if (!requestedPresentations[k]->has_value()) {
                continue;
            }
            updated.replace(presentations.start[k], presentations.end[k] - presentations.start[k],
                            localizedList(**requestedPresentations[k]));
        }
    }
    if (update.comment.has_value()) {
        updated.replace(spans.commentStart, spans.commentEnd - spans.commentStart,
                        quoteString(newComment));
    }
    if (update.synonym.has_value()) {
        updated.replace(spans.synonymStart, spans.synonymEnd - spans.synonymStart,
                        localizedList(newSynonym));
    }
    if (update.name.has_value()) {
        updated.replace(spans.nameStart, spans.nameEnd - spans.nameStart, quoteString(newName));
    }

    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        bumpVersionEntry(*versionsText, objectRow->name, error);
    if (!updatedVersions.has_value()) {
        return false;
    }

    const std::vector<std::uint8_t> objectPayload = encodePayload(updated);
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *objectRow, v8::storage::deflateStored(objectPayload),
                        objectPayload.size(), error)) {
        return false;
    }
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }

    if (result != nullptr) {
        result->uuid = objectRow->name;
        result->oldName = spans.name;
        result->name = newName;
        result->synonym = newSynonym;
        result->comment = newComment;
        result->objectPresentation = newPresentations[0];
        result->extendedObjectPresentation = newPresentations[1];
        result->listPresentation = newPresentations[2];
        result->extendedListPresentation = newPresentations[3];
        result->explanation = newPresentations[4];
    }
    return true;
}

namespace {

/// Модуль 1С хранит не текстом, а вложенным контейнером с двумя элементами:
/// `info` — флаги модуля (15 байт с BOM), `text` — исходник в UTF-8 с BOM
/// (ADR-0040).  Обе функции ниже умеют и контейнер, и голый текст: старые базы
/// встречаются в обоих видах.
constexpr std::u16string_view kModuleInfoElement = u"info";
constexpr std::u16string_view kModuleTextElement = u"text";
/// `info` пустого модуля: ровно это платформа пишет для впервые сохранённого
/// модуля любого вида (замер 8.3.27).
constexpr std::u16string_view kModuleInfoDefault = u"{3,1,0,\"\",0}";

std::vector<std::uint8_t> textWithBom(std::u16string_view text) {
    std::vector<std::uint8_t> out{0xEF, 0xBB, 0xBF};
    const std::string utf8 = v8::base::toUtf8(text);
    out.insert(out.end(), utf8.begin(), utf8.end());
    return out;
}

std::optional<std::u16string> decodeModulePayload(std::span<const std::uint8_t> payload) {
    if (payload.empty()) {
        return std::u16string();
    }
    if (v8::storage::Container::looksLikeContainer(payload)) {
        std::vector<std::uint8_t> bytes(payload.begin(), payload.end());
        const std::unique_ptr<v8::storage::Container> nested =
            v8::storage::Container::fromBytes(std::move(bytes), nullptr);
        if (nested != nullptr) {
            for (const std::u16string_view name : {kModuleTextElement, std::u16string_view(u"module")}) {
                const v8::storage::ContainerElement* child = nested->find(name);
                if (child == nullptr) {
                    continue;
                }
                std::vector<std::uint8_t> childPayload;
                if (!nested->readPayload(*child, childPayload, nullptr, nullptr)) {
                    continue;
                }
                if (std::optional<std::u16string> text = cf::decodeText(childPayload)) {
                    return text;
                }
            }
        }
        return std::nullopt;
    }
    return cf::decodeText(payload);
}

/// `info` существующего модуля сохраняется байт в байт: в нём лежат флаги
/// (компиляция, привилегированный режим), которые проект пока не понимает.
std::vector<std::uint8_t> moduleInfoBytes(std::span<const std::uint8_t> payload) {
    if (!payload.empty() && v8::storage::Container::looksLikeContainer(payload)) {
        std::vector<std::uint8_t> bytes(payload.begin(), payload.end());
        const std::unique_ptr<v8::storage::Container> nested =
            v8::storage::Container::fromBytes(std::move(bytes), nullptr);
        if (nested != nullptr) {
            if (const v8::storage::ContainerElement* child = nested->find(kModuleInfoElement)) {
                std::vector<std::uint8_t> info;
                if (nested->readPayload(*child, info, nullptr, nullptr) && !info.empty()) {
                    return info;
                }
            }
        }
    }
    return textWithBom(kModuleInfoDefault);
}

/// Находит файл справочника по имени и возвращает его строку и описатель.
bool findCatalogFile(const std::vector<FileRow>& rows, std::u16string_view name,
                     const FileRow** objectRow, std::u16string* objectText, DescriptorSpans* spans,
                     std::u16string* error) {
    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В базе нет применённой конфигурации (в CONFIG нет файла root): "
                        u"создайте конфигурацию платформой и повторите");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    if (configRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid);
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    if (!configText.has_value()) {
        return false;
    }
    std::vector<std::u16string> catalogUuids;
    if (!readCatalogUuids(*configText, catalogUuids, error)) {
        return false;
    }
    for (const std::u16string& uuid : catalogUuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        DescriptorSpans candidate;
        if (!locateDescriptor(*text, uuid, candidate, nullptr)) {
            continue;
        }
        if (!v8::base::equalsIgnoreCase(candidate.name, name)) {
            continue;
        }
        *objectRow = row;
        *objectText = *text;
        *spans = std::move(candidate);
        return true;
    }
    setError(error, u"Справочник «" + std::u16string(name) + u"» не найден в применённой конфигурации");
    return false;
}

} // namespace

std::u16string_view catalogModuleTitle(CatalogModuleKind kind) {
    return kind == CatalogModuleKind::Manager ? std::u16string_view(u"Модуль менеджера")
                                              : std::u16string_view(u"Модуль объекта");
}

std::u16string_view catalogModuleSuffix(CatalogModuleKind kind) {
    return kind == CatalogModuleKind::Manager ? std::u16string_view(u".3")
                                              : std::u16string_view(u".0");
}

namespace {

/// Коллекция «Реквизиты» в тексте справочника: `{cf4abea7-…,N,{…},{…}}`.
constexpr std::u16string_view kAttributesCollection = u"cf4abea7-37b2-11d4-940f-008048da11f9";

struct ValueSpan {
    std::size_t start = 0;
    std::size_t end = 0;
};

bool skipSpaces(std::u16string_view text, std::size_t& i) {
    while (i < text.size() &&
           (text[i] == u' ' || text[i] == u'\r' || text[i] == u'\n' || text[i] == u'\t')) {
        ++i;
    }
    return i < text.size();
}

/// Пропускает одно значение формата 1С: строку с удвоением кавычек, список
/// любой вложенности или голый токен до запятой/закрывающей скобки.
bool skipValue(std::u16string_view text, std::size_t& i) {
    if (!skipSpaces(text, i)) {
        return false;
    }
    if (text[i] == u'"') {
        ++i;
        while (i < text.size()) {
            if (text[i] == u'"') {
                if (i + 1 < text.size() && text[i + 1] == u'"') {
                    i += 2;
                    continue;
                }
                ++i;
                return true;
            }
            ++i;
        }
        return false;
    }
    if (text[i] == u'{') {
        int depth = 0;
        while (i < text.size()) {
            const char16_t ch = text[i];
            if (ch == u'"') {
                if (!skipValue(text, i)) {
                    return false;
                }
                continue;
            }
            if (ch == u'{') {
                ++depth;
                ++i;
                continue;
            }
            if (ch == u'}') {
                --depth;
                ++i;
                if (depth == 0) {
                    return true;
                }
                continue;
            }
            ++i;
        }
        return false;
    }
    while (i < text.size() && text[i] != u',' && text[i] != u'}') {
        ++i;
    }
    return true;
}

std::optional<ValueSpan> nextValueSpan(std::u16string_view text, std::size_t& i) {
    if (!skipSpaces(text, i)) {
        return std::nullopt;
    }
    const std::size_t start = i;
    if (!skipValue(text, i)) {
        return std::nullopt;
    }
    ValueSpan span;
    span.start = start;
    span.end = i;
    return span;
}

/// Пропускает запятую между значениями списка.
bool skipComma(std::u16string_view text, std::size_t& i) {
    if (!skipSpaces(text, i) || text[i] != u',') {
        return false;
    }
    ++i;
    return true;
}

/// `{guid,N,...}`: границы списка, число элементов и границы самого числа.
bool findAttributeCollectionWith(std::u16string_view text, std::u16string_view collection,
                                 ValueSpan* list, std::uint32_t* count,
                                 ValueSpan* countSpan) {
    const std::u16string needle = u"{" + std::u16string(collection);
    const std::size_t open = text.find(needle);
    if (open == std::u16string_view::npos) {
        return false;
    }
    std::size_t i = open + 1;
    if (!skipValue(text, i)) {
        return false;
    }
    if (!skipSpaces(text, i) || text[i] != u',') {
        return false;
    }
    ++i;
    const std::optional<ValueSpan> number = nextValueSpan(text, i);
    if (!number.has_value()) {
        return false;
    }
    std::uint32_t parsed = 0;
    for (std::size_t k = number->start; k < number->end; ++k) {
        if (text[k] < u'0' || text[k] > u'9') {
            return false;
        }
        parsed = parsed * 10 + static_cast<std::uint32_t>(text[k] - u'0');
    }
    std::size_t end = open;
    if (!skipValue(text, end)) {
        return false;
    }
    list->start = open;
    list->end = end;
    *count = parsed;
    *countSpan = *number;
    return true;
}

bool findAttributeCollection(std::u16string_view text, ValueSpan* list, std::uint32_t* count,
                             ValueSpan* countSpan) {
    return findAttributeCollectionWith(text, kAttributesCollection, list, count, countSpan);
}

/// Тип реквизита в тексте: `{"S",20,1}`, `{"N",10,2,0}`, `{"D"}`, `{"B"}`.
std::u16string attributePattern(AttributeKind kind, std::uint32_t length, std::uint32_t digits,
                                std::uint32_t fraction,
                                const std::vector<std::u16string>& referenceTypeUuids = {}) {
    switch (kind) {
    case AttributeKind::Reference: {
        // Одиночная ссылка — `{"#",uuid}`; составная — список таких узлов.
        std::u16string text;
        for (const std::u16string& typeUuid : referenceTypeUuids) {
            if (!text.empty()) {
                text += u",\r\n";
            }
            text += u"{\"#\"," + typeUuid + u"}";
        }
        return text;
    }
    case AttributeKind::Number:
        return u"{\"N\"," + numberText(digits) + u"," + numberText(fraction) + u",0}";
    case AttributeKind::Date:
        return u"{\"D\"}";
    case AttributeKind::Boolean:
        return u"{\"B\"}";
    case AttributeKind::String:
    default:
        return u"{\"S\"," + numberText(length) + u",1}";
    }
}

/// Элемент коллекции реквизитов: ровно та раскладка, которую пишет платформа
/// 8.3.27 для реквизита с типом «строка» (замер ADR-0041).  Меняются только
/// идентификатор, имя, синоним, комментарий и шаблон типа.
std::vector<std::u16string> attributeTypeUuids(const AttributeResult& attribute) {
    if (!attribute.referenceTypeUuids.empty()) {
        return attribute.referenceTypeUuids;
    }
    if (!attribute.referenceTypeUuid.empty()) {
        return {attribute.referenceTypeUuid};
    }
    return {};
}

std::u16string buildAttributeItem(const AttributeResult& attribute) {
    const std::u16string pattern = attributePattern(attribute.kind, attribute.length,
                                                    attribute.digits, attribute.fraction,
                                                    attributeTypeUuids(attribute));
    std::u16string item;
    item += u"{\r\n{6,\r\n{27,\r\n{2,\r\n{3,\r\n{1,0,";
    item += attribute.uuid;
    item += u"},";
    item += quoteString(attribute.name);
    item += u",\r\n";
    item += localizedList(attribute.synonym);
    item += u",";
    item += quoteString(attribute.comment);
    item += u",0,0,00000000-0000-0000-0000-000000000000,0},\r\n{\"Pattern\",\r\n";
    item += pattern;
    item += u"\r\n}\r\n},0,\r\n{0},\r\n{0},0,\"\",0,\r\n{\"U\"},\r\n{\"U\"},0,";
    item += u"00000000-0000-0000-0000-000000000000,2,0,\r\n{5006,0},\r\n{3,0,0},\r\n";
    const bool composite = attribute.kind == AttributeKind::Reference &&
                           attributeTypeUuids(attribute).size() > 1;
    item += u"{0,0},0,\r\n{0},\r\n";
    item += composite ? u"{\"U\"}" : u"{\"S\",\"\"}";
    item += u",0,0,0},0,0,1,1,0,\r\n";
    item += u"{1,00000000-0000-0000-0000-000000000000}\r\n},0}";
    return item;
}

/// Разбирает элемент коллекции и достаёт значения.
bool parseAttributeItem(std::u16string_view item, AttributeResult* out) {
    cf::TextNode root;
    if (!cf::parseText(item, root, nullptr) || !root.isList() || root.children.empty()) {
        return false;
    }
    const cf::TextNode* properties = nullptr;
    if (!root.children.empty() && root.children[0].isList()) {
        properties = &root.children[0];
    } else if (root.children.size() > 1 && root.children[1].isList()) {
        // У плана обмена обёртка элемента — `{4,{27,…},0,1,1,0,{1,…}}`,
        // свойства лежат во втором узле, а не в первом (в отличие от
        // реквизита справочника `{3,{27,…},0,1,0,…}`).
        properties = &root.children[1];
    }
    if (properties == nullptr || properties->children.size() < 2) {
        return false;
    }
    const cf::TextNode* block = &properties->children[1];
    if (!block->isList() || block->children.size() < 3) {
        return false;
    }
    const cf::TextNode* inner = &block->children[1];
    if (!inner->isList() || inner->children.size() < 3) {
        return false;
    }
    const cf::TextNode* fields = &inner->children[1];
    if (!fields->isList() || fields->children.size() < 5) {
        return false;
    }
    const cf::TextNode* idList = &fields->children[1];
    if (!idList->isList() || idList->children.size() < 3) {
        return false;
    }
    AttributeResult attribute;
    attribute.uuid = idList->children[2].scalar();
    attribute.name = fields->children[2].scalar();
    const cf::TextNode& synonym = fields->children[3];
    if (synonym.isList()) {
        for (const cf::TextNode& part : synonym.children) {
            if (part.isString() && part.value != u"ru") {
                attribute.synonym = part.value;
            }
        }
    }
    attribute.comment = fields->children[4].scalar();
    const cf::TextNode* pattern = &inner->children[2];
    if (pattern->isList() && pattern->children.size() >= 2) {
        const cf::TextNode& type = pattern->children[1];
        const std::u16string kind = type.isList() && !type.children.empty()
                                        ? type.children[0].scalar()
                                        : std::u16string();
        if (kind == u"N" && type.children.size() >= 3) {
            attribute.kind = AttributeKind::Number;
            attribute.digits = static_cast<std::uint32_t>(type.children[1].toInteger());
            attribute.fraction = static_cast<std::uint32_t>(type.children[2].toInteger());
        } else if (kind == u"D") {
            attribute.kind = AttributeKind::Date;
        } else if (kind == u"B") {
            attribute.kind = AttributeKind::Boolean;
        } else if (kind == u"#") {
            attribute.kind = AttributeKind::Reference;
            for (std::size_t t = 1; t < pattern->children.size(); ++t) {
                const cf::TextNode& typeNode = pattern->children[t];
                if (typeNode.isList() && typeNode.children.size() >= 2 &&
                    typeNode.children[0].scalar() == u"#") {
                    attribute.referenceTypeUuids.push_back(typeNode.children[1].scalar());
                }
            }
            if (!attribute.referenceTypeUuids.empty()) {
                attribute.referenceTypeUuid = attribute.referenceTypeUuids.front();
            }
            attribute.typeText = u"СправочникСсылка";
        } else {
            attribute.kind = AttributeKind::String;
            attribute.length = type.children.size() >= 2
                                   ? static_cast<std::uint32_t>(type.children[1].toInteger())
                                   : 0;
        }
    }
    attribute.typeText = attributeTypeText(attribute.kind, attribute.length, attribute.digits,
                                           attribute.fraction);
    *out = attribute;
    return true;
}

/// Имена всех реквизитов справочника — для проверки занятости имени.
bool collectAttributeItemsWith(std::u16string_view text, std::u16string_view collection,
                              std::vector<ValueSpan>* items) {
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findAttributeCollectionWith(text, collection, &list, &count, &countSpan)) {
        return false;
    }
    // За идентификатором коллекции идёт число элементов, потом сами элементы.
    std::size_t i = list.start + 1;
    if (!skipValue(text, i)) {
        return false;
    }
    if (!skipSpaces(text, i) || text[i] != u',') {
        return false;
    }
    ++i;
    if (!skipValue(text, i)) {
        return false;
    }
    for (std::uint32_t k = 0; k < count; ++k) {
        if (!skipSpaces(text, i) || text[i] != u',') {
            return false;
        }
        ++i;
        const std::optional<ValueSpan> span = nextValueSpan(text, i);
        if (!span.has_value()) {
            return false;
        }
        items->push_back(*span);
    }
    return true;
}

bool collectAttributeItems(std::u16string_view text, std::vector<ValueSpan>* items) {
    return collectAttributeItemsWith(text, kAttributesCollection, items);
}

/// Коллекция реквизитов документа: `45e46cbc-…` (замер ADR-0115).  У
/// справочника коллекция другая — `cf4abea7-…`, поэтому и разборщик свой.
constexpr std::u16string_view kDocumentAttributesMarker =
    u"45e46cbc-3e24-4165-8b7b-cc98a6f80211";

bool collectDocumentAttributeItems(std::u16string_view text,
                                   std::vector<ValueSpan>* items) {
    return collectAttributeItemsWith(text, kDocumentAttributesMarker, items);
}

/// Таблица текущей конфигурации: неприменённая `CONFIGSAVE`, если в ней есть
/// строки, иначе применённая `CONFIG` (ADR-0030).
const Table* currentFileTable(const Database& database, std::vector<FileRow>* rows,
                              std::u16string* error) {
    if (const Table* staged = database.findTable(kStagedTable)) {
        std::vector<FileRow> stagedRows;
        if (readFileRows(*staged, stagedRows, error) && !stagedRows.empty()) {
            *rows = std::move(stagedRows);
            return staged;
        }
    }
    const Table* applied = database.findTable(kConfigTable);
    if (applied == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return nullptr;
    }
    if (!readFileRows(*applied, *rows, error)) {
        return nullptr;
    }
    return applied;
}

/// Новая версия файла в неприменённой конфигурации: без записи в versions
/// список версий перестаёт отражать историю правок.
bool bumpStagedVersions(DatabaseEditor& editor, const std::vector<FileRow>& rows,
                        const std::u16string& name, std::u16string* error) {
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updated = bumpVersionEntry(*versionsText, name, error);
    if (!updated.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> payload = encodePayload(*updated);
    return replaceFileRow(editor, kStagedTable, *versionsRow, v8::storage::deflateStored(payload),
                          payload.size(), error);
}

/// Готовит неприменённую конфигурацию: если `CONFIGSAVE` пуста, копирует в неё
/// все файлы применённой — так же поступает конфигуратор при сохранении.
bool ensureStagedRows(DatabaseEditor& editor, std::vector<FileRow>* rows, std::u16string* error) {
    const Table* staged = editor.findTable(kStagedTable);
    if (staged == nullptr) {
        setError(error, u"В базе нет таблицы CONFIGSAVE: правка реквизитов требует "
                        u"конфигуратора 1С формата 8.3.8");
        return false;
    }
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*staged, stagedRows, error)) {
        return false;
    }
    if (stagedRows.empty()) {
        const Table* applied = editor.findTable(kConfigTable);
        if (applied == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
            return false;
        }
        std::vector<FileRow> appliedRows;
        if (!readFileRows(*applied, appliedRows, error)) {
            return false;
        }
        for (const FileRow& row : appliedRows) {
            if (!appendFileRow(editor, kStagedTable, row.name, row.attributes, row.dataSize,
                               row.partNo, row.stored, error)) {
                return false;
            }
        }
        // appendRecord перечитывает рабочую копию: прежний указатель на таблицу
        // больше не действителен, его надо взять заново.
        staged = editor.findTable(kStagedTable);
        if (staged == nullptr || !readFileRows(*staged, stagedRows, error)) {
            return false;
        }
    }
    *rows = std::move(stagedRows);
    return true;
}

} // namespace

std::u16string attributeTypeText(AttributeKind kind, std::uint32_t length, std::uint32_t digits,
                                 std::uint32_t fraction) {
    switch (kind) {
    case AttributeKind::Number:
        return u"Число(" + numberText(digits) + u"," + numberText(fraction) + u")";
    case AttributeKind::Date:
        return u"Дата";
    case AttributeKind::Boolean:
        return u"Булево";
    case AttributeKind::Reference:
        return u"СправочникСсылка";
    case AttributeKind::String:
    default:
        return u"Строка(" + numberText(length) + u")";
    }
}

namespace {

/// Запись `DBNames`: GUID, вид (`Reference`, `Fld`, `Consts`) и номер.
struct DbNameEntry {
    std::u16string guid;
    std::u16string kind;
    std::uint32_t number = 0;
};

std::vector<DbNameEntry> parseDbNameEntries(const std::u16string& text) {
    std::vector<DbNameEntry> entries;
    std::size_t pos = 0;
    while ((pos = text.find(u'{', pos)) != std::u16string::npos) {
        const std::size_t guidStart = pos + 1;
        const std::size_t guidEnd = text.find(u',', guidStart);
        if (guidEnd == std::u16string::npos) {
            break;
        }
        std::u16string guid = text.substr(guidStart, guidEnd - guidStart);
        while (!guid.empty() && (guid.back() == u' ' || guid.back() == u'\r' || guid.back() == u'\n')) {
            guid.pop_back();
        }
        const std::size_t quoteOpen = text.find(u'"', guidEnd);
        if (quoteOpen == std::u16string::npos) {
            break;
        }
        const std::size_t quoteClose = text.find(u'"', quoteOpen + 1);
        if (quoteClose == std::u16string::npos) {
            break;
        }
        const std::size_t numberStart = text.find_first_of(u"0123456789", quoteClose);
        if (numberStart == std::u16string::npos) {
            break;
        }
        std::size_t numberEnd = numberStart;
        while (numberEnd < text.size() && text[numberEnd] >= u'0' && text[numberEnd] <= u'9') {
            ++numberEnd;
        }
        DbNameEntry entry;
        entry.guid = std::move(guid);
        entry.kind = text.substr(quoteOpen + 1, quoteClose - quoteOpen - 1);
        entry.number = static_cast<std::uint32_t>(std::strtoul(
            v8::base::toUtf8(text.substr(numberStart, numberEnd - numberStart)).c_str(), nullptr,
            10));
        entries.push_back(std::move(entry));
        pos = numberEnd;
    }
    return entries;
}

/// Текст BLOB-файла служебной таблицы (`DBSCHEMA`, `PARAMS/DBNames`).
bool readServiceText(DatabaseEditor& editor, std::u16string_view tableName, std::uint32_t record,
                     std::u16string_view field, std::u16string* text, std::u16string* error) {
    const Table* table = editor.findTable(tableName);
    if (table == nullptr) {
        setError(error, u"Нет таблицы " + std::u16string(tableName));
        return false;
    }
    const std::optional<std::size_t> index = fieldIndex(*table, field);
    if (!index) {
        setError(error, u"В таблице " + std::u16string(tableName) + u" нет поля " +
                            std::u16string(field));
        return false;
    }
    if (record >= table->recordCount()) {
        setError(error, u"Нет записи " + numberText(record));
        return false;
    }
    v8::storage::Record row;
    if (!table->readRecord(record, row, error)) {
        return false;
    }
    std::vector<std::uint8_t> stored;
    if (!table->readBlob(row.values[*index].blob, stored, error)) {
        return false;
    }
    const std::optional<std::vector<std::uint8_t>> inflated =
        v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, error);
    const std::vector<std::uint8_t>& payload = inflated ? *inflated : stored;
    std::string utf8(payload.begin(), payload.end());
    if (utf8.size() >= 3 && static_cast<unsigned char>(utf8[0]) == 0xEF) {
        utf8.erase(0, 3);
    }
    *text = v8::base::fromUtf8(utf8);
    return true;
}

/// Байты файла конфигурации: UTF-8 с BOM, как пишет платформа.
std::vector<std::uint8_t> encodeFileText(const std::u16string& text) {
    const std::string utf8 = v8::base::toUtf8(text);
    std::vector<std::uint8_t> bytes{0xEF, 0xBB, 0xBF};
    bytes.insert(bytes.end(), utf8.begin(), utf8.end());
    return bytes;
}

/// Черновик поля `DBSCHEMA` для реквизита с заданным номером.
TableFieldDraft attributeTableDraft(const std::u16string& fieldName,
                                    const AttributeResult& attribute) {
    TableFieldDraft draft;
    draft.name = fieldName;
    switch (attribute.kind) {
    case AttributeKind::Number:
        draft.type = u'N';
        draft.digits = attribute.digits;
        draft.fraction = attribute.fraction;
        break;
    case AttributeKind::Date:
        draft.type = u'D';
        break;
    case AttributeKind::Boolean:
        draft.type = u'B';
        break;
    case AttributeKind::Reference:
        draft.type = u'R';
        draft.referenceTable = attribute.referenceTable;
        draft.compositeReference = isCompositeReference(attribute);
        break;
    case AttributeKind::String:
    default:
        draft.type = u'S';
        draft.length = attribute.length;
        break;
    }
    return draft;
}

/// Имя поля реквизита: у ссылки платформа добавляет суффикс `RREF`.
std::u16string attributeFieldName(std::uint32_t number, AttributeKind kind) {
    return u"_FLD" + numberText(number) + (kind == AttributeKind::Reference ? u"RREF" : u"");
}

std::u16string attributeFieldLine(const std::u16string& fieldName,
                                  const AttributeResult& attribute);

bool isCompositeReference(const AttributeResult& attribute) {
    return attribute.kind == AttributeKind::Reference &&
           attribute.referenceTypeUuids.size() > 1;
}

/// Поля составной ссылки: `_FLD<n>_TYPE` B1, `_FLD<n>_RTREF` B4,
/// `_FLD<n>_RRREF` B16 (замер: платформа хранит тип, номер таблицы и uuid).
std::vector<std::u16string> compositeReferenceFieldLines(std::uint32_t number) {
    const std::u16string base = u"_FLD" + numberText(number);
    return {u"{\"" + base + u"_TYPE\",\"B\",0,1,0,\"CS\"}",
            u"{\"" + base + u"_RTREF\",\"B\",0,4,0,\"CS\"}",
            u"{\"" + base + u"_RRREF\",\"B\",0,16,0,\"CS\"}"};
}

std::vector<std::u16string> attributeFieldLines(std::uint32_t number,
                                                const AttributeResult& attribute) {
    if (isCompositeReference(attribute)) {
        return compositeReferenceFieldLines(number);
    }
    return {attributeFieldLine(attributeFieldName(number, attribute.kind), attribute)};
}

/// Строка описания поля физической таблицы для реквизита.
std::u16string attributeFieldLine(const std::u16string& fieldName, const AttributeResult& attribute) {
    switch (attribute.kind) {
    case AttributeKind::Number:
        return u"{\"" + fieldName + u"\",\"N\",0," + numberText(attribute.digits) + u"," +
               numberText(attribute.fraction) + u",\"CI\"}";
    case AttributeKind::Date:
        return u"{\"" + fieldName + u"\",\"D\",0,0,0,\"CI\"}";
    case AttributeKind::Boolean:
        return u"{\"" + fieldName + u"\",\"L\",0,0,0,\"CI\"}";
    case AttributeKind::Reference:
        return u"{\"" + fieldName + u"\",\"B\",0,16,0,\"CS\"}";
    case AttributeKind::String:
    default:
        return u"{\"" + fieldName + u"\",\"NVC\",0," + numberText(attribute.length) +
               u",0,\"CI\"}";
    }
}

} // namespace

/// Переводит значение реквизита из одного типа в другой так, как это делает
/// пользователь в конфигураторе: строки разбираются в числа и даты, числа и
/// булево печатаются словами.  Нераспознанное значение становится пустым —
/// как и у платформы, которая не придумывает данные.
/// Что нужно сделать для реквизита со сменой типа: пересоздать поле и
/// перенести в него значения, снятые до перестройки.
struct RetypePlan {
    std::u16string field;
    AttributeResult from;
    AttributeResult to;
    std::vector<std::pair<bool, std::u16string>> values;  // deleted, текст
};

std::u16string convertAttributeValue(AttributeKind from, const AttributeResult& to,
                                     const std::u16string& text) {
    const std::u16string value = v8::base::trim(text);
    if (value.empty()) {
        return u"";
    }
    switch (to.kind) {
    case AttributeKind::Reference:
        return std::u16string();  // ссылки не конвертируются
    case AttributeKind::String: {
        std::u16string result = value;
        if (from == AttributeKind::Boolean) {
            result = value == u"true" ? u"Да" : u"Нет";
        }
        if (result.size() > to.length) {
            result.resize(to.length);
        }
        return result;
    }
    case AttributeKind::Number: {
        if (from == AttributeKind::Boolean) {
            return value == u"true" ? u"1" : u"0";
        }
        if (from == AttributeKind::Date) {
            return u"";
        }
        std::u16string digits;
        bool seenDot = false;
        std::uint32_t fraction = 0;
        for (const char16_t ch : value) {
            if (ch == u' ' || ch == u'\t') {
                continue;
            }
            if (ch == u',') {
                if (seenDot) {
                    return u"";
                }
                seenDot = true;
                digits += u'.';
                continue;
            }
            if (ch == u'.') {
                if (seenDot) {
                    return u"";
                }
                seenDot = true;
                digits += ch;
                continue;
            }
            if ((ch == u'-' || ch == u'+') && digits.empty()) {
                if (ch == u'-') {
                    digits += ch;
                }
                continue;
            }
            if (ch < u'0' || ch > u'9') {
                return u"";
            }
            if (seenDot) {
                if (fraction >= to.fraction) {
                    continue;  // лишние знаки после точки отбрасываются
                }
                ++fraction;
            }
            digits += ch;
        }
        if (digits.empty() || digits == u"-" || digits == u".") {
            return u"";
        }
        std::uint32_t integral = 0;
        for (const char16_t ch : digits) {
            if (ch == u'.') {
                break;
            }
            if (ch >= u'0' && ch <= u'9') {
                ++integral;
            }
        }
        if (integral > to.digits) {
            return u"";
        }
        return digits;
    }
    case AttributeKind::Boolean: {
        if (from == AttributeKind::Number) {
            return value == u"0" ? u"false" : u"true";
        }
        if (from == AttributeKind::String) {
            std::u16string lower;
            lower.reserve(value.size());
            for (const char16_t ch : value) {
                lower += (ch >= u'A' && ch <= u'Z') ? static_cast<char16_t>(ch - u'A' + u'a') : ch;
            }
            if (lower == u"true" || lower == u"да" || lower == u"1" || lower == u"yes") {
                return u"true";
            }
            if (lower == u"false" || lower == u"нет" || lower == u"0" || lower == u"no") {
                return u"false";
            }
        }
        return u"";
    }
    case AttributeKind::Date: {
        if (from != AttributeKind::String) {
            return u"";
        }
        // Формат базы: ДД.ММ.ГГГГ[ ЧЧ:ММ:СС].  Проверяем структуру, а точную
        // проверку календаря делает кодек поля.
        std::u16string datePart = value;
        const std::size_t space = value.find(u' ');
        if (space != std::u16string::npos) {
            datePart = value.substr(0, space);
        }
        const std::size_t first = datePart.find(u'.');
        const std::size_t second = first == std::u16string::npos
                                       ? std::u16string::npos
                                       : datePart.find(u'.', first + 1);
        if (first == std::u16string::npos || second == std::u16string::npos) {
            return u"";
        }
        return value;
    }
    }
    return u"";
}

/// Вставляет строку поля в текст дескриптора таблицы перед узлом `Indexes`.
std::u16string insertDescriptorField(std::u16string_view descriptor,
                                     const std::u16string& fieldLine) {
    const std::u16string marker = u"\n},\n{\"Indexes\"";
    const std::size_t pos = descriptor.find(marker);
    if (pos == std::u16string_view::npos) {
        return std::u16string(descriptor);
    }
    std::u16string result(descriptor);
    result.insert(pos, u",\n" + fieldLine);
    return result;
}

/// Дописывает физические поля для реквизитов применённой конфигурации, у
/// которых нет записи в `DBNames`: так база выглядит после того, как правку
/// конфигурации записали, а структуру не перестроили.  Обратная операция —
/// `applyStagedConfiguration`; здесь источник — сам `CONFIG`.
bool syncConfigurationSchema(DatabaseEditor& editor, ApplyResult* result,
                             std::u16string* error) {
    if (result != nullptr) {
        *result = ApplyResult{};
    }
    const Table* config = editor.findTable(kConfigTable);
    if (config == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*config, rows, error)) {
        return false;
    }
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    std::vector<DbNameEntry> names = parseDbNameEntries(dbNamesText);
    std::uint32_t maxNumber = 0;
    for (const DbNameEntry& entry : names) {
        if (entry.number > maxNumber) {
            maxNumber = entry.number;
        }
    }
    std::u16string schemaText;
    std::uint32_t schemaRecord = 0;
    {
        const Table* schemaTable = editor.findTable(u"DBSCHEMA");
        if (schemaTable == nullptr) {
            setError(error, u"В базе нет таблицы DBSCHEMA");
            return false;
        }
        bool found = false;
        for (std::uint32_t record = 0; record < schemaTable->recordCount() && !found; ++record) {
            std::u16string text;
            if (!readServiceText(editor, u"DBSCHEMA", record, u"SERIALIZEDDATA", &text, error)) {
                return false;
            }
            if (text.find(u'{') != std::u16string::npos) {
                schemaText = std::move(text);
                schemaRecord = record;
                found = true;
            }
        }
        if (!found) {
            setError(error, u"В DBSCHEMA нет текста схемы");
            return false;
        }
    }

    std::size_t attributesAdded = 0;
    for (const FileRow& row : rows) {
        const DbNameEntry* tableEntry = nullptr;
        for (const DbNameEntry& entry : names) {
            if (entry.guid == row.name && entry.kind == u"Reference") {
                tableEntry = &entry;
                break;
            }
        }
        if (tableEntry == nullptr) {
            continue;
        }
        const std::uint32_t tableNumber = tableEntry->number;
        const std::optional<std::u16string> text = decodePayload(row.stored, error);
        if (!text.has_value()) {
            return false;
        }
        std::vector<ValueSpan> items;
        if (!collectAttributeItems(*text, &items)) {
            continue;
        }
        // Сопоставление реквизитов с полями: порядок реквизитов совпадает с
        // порядком созданных полей `_FLDnn`, а номер поля виден в его имени.
        const std::u16string tableName = u"_Reference" + numberText(tableNumber);
        std::vector<std::uint32_t> fieldNumbers;
        if (const Table* table = editor.findTable(tableName)) {
            for (const Field& field : table->fields()) {
                if (field.name.rfind(u"_FLD", 0) != 0) {
                    continue;
                }
                std::uint32_t number = 0;
                for (const char16_t ch : field.name.substr(4)) {
                    if (ch >= u'0' && ch <= u'9') {
                        number = number * 10 + static_cast<std::uint32_t>(ch - u'0');
                    }
                }
                fieldNumbers.push_back(number);
            }
        }
        std::vector<std::u16string> fieldLines;
        for (std::size_t index = 0; index < items.size(); ++index) {
            AttributeResult attribute;
            if (!parseAttributeItem(
                    std::u16string_view(*text).substr(items[index].start,
                                                     items[index].end - items[index].start),
                    &attribute)) {
                continue;
            }
            const bool hasField = index < fieldNumbers.size();
            const std::uint32_t fieldNumber =
                hasField ? fieldNumbers[index] : ++maxNumber;
            bool known = false;
            for (const DbNameEntry& entry : names) {
                if (entry.kind == u"Fld" && entry.guid == attribute.uuid) {
                    known = true;
                    break;
                }
            }
            if (!known) {
                const std::optional<std::u16string> updatedNames =
                    addDbNamesField(dbNamesText, attribute.uuid, fieldNumber, error);
                if (!updatedNames.has_value()) {
                    return false;
                }
                dbNamesText = *updatedNames;
                names = parseDbNameEntries(dbNamesText);
            }
            if (hasField) {
                continue;  // поле уже есть в таблице
            }
            for (const std::u16string& line : attributeFieldLines(fieldNumber, attribute)) {
                fieldLines.push_back(line);
            }
            TableFieldDraft draft;
            draft.name = u"Fld" + numberText(fieldNumber);
            draft.compositeReference = isCompositeReference(attribute);
            switch (attribute.kind) {
            case AttributeKind::Number:
                draft.type = u'N';
                draft.digits = attribute.digits;
                draft.fraction = attribute.fraction;
                break;
            case AttributeKind::Date:
                draft.type = u'D';
                break;
            case AttributeKind::Boolean:
                draft.type = u'B';
                break;
            case AttributeKind::Reference:
                draft.type = u'R';
                draft.referenceTable = attribute.referenceTable;
                break;
            case AttributeKind::String:
            default:
                draft.type = u'S';
                draft.length = attribute.length;
                break;
            }
            const std::optional<std::u16string> updatedSchema =
                addSchemaField(schemaText, tableNumber, draft, error);
            if (!updatedSchema.has_value()) {
                return false;
            }
            schemaText = *updatedSchema;
        }
        if (!fieldLines.empty()) {
            const std::u16string tableToRebuild = u"_Reference" + numberText(tableNumber);
            if (!editor.addTableFields(tableToRebuild, fieldLines, error)) {
                return false;
            }
            attributesAdded += fieldLines.size();
        }
    }
    if (attributesAdded == 0) {
        return true;
    }
    std::size_t reset = 0;
    if (!resetDerivedCaches(editor, &reset, error)) {
        return false;
    }
    if (!editor.setBlob(u"DBSCHEMA", schemaRecord, u"SERIALIZEDDATA", encodeFileText(schemaText),
                        error) ||
        !editor.setBlob(u"PARAMS", dbNamesRecord, u"BINARYDATA",
                        v8::storage::deflateStored(encodeFileText(dbNamesText)), error)) {
        return false;
    }
    if (result != nullptr) {
        result->attributesAdded = attributesAdded;
    }
    return true;
}

namespace {

bool referenceTypeUuidOf(const std::u16string& catalogText, std::u16string* typeUuid);
bool catalogByReferenceType(const std::vector<FileRow>& rows, std::u16string_view typeUuid,
                            std::u16string* name, std::u16string* objectUuid);
bool resolveCatalogReference(const std::vector<FileRow>& rows, std::u16string_view target,
                             std::u16string* objectUuid, std::u16string* typeUuid,
                             std::u16string* canonicalName, std::u16string* error);
/// Описатель плана обмена: объявлен здесь, потому что применение реквизитов
/// плана отличает его файлы от остальных (ADR-0122).
bool parseExchangePlanText(std::u16string_view text, ExchangePlanInfo* info,
                           std::u16string* error);

}  // namespace

namespace {

bool collectExchangePlanAttributeItems(std::u16string_view text,
                                       std::vector<ValueSpan>* items);

/// Вид, у которого реквизит — поле его физической таблицы, а схему, `DBNames`
/// и саму таблицу перестраивает наше применение конфигурации: узел плана
/// обмена (`Node`, `_Node<NN>`) и документ (`Document`, `_Document<NN>`)
/// (ADR-0043, ADR-0115).  Элементы коллекции реквизитов у видов разные,
/// поэтому разборщик передаётся профилем.
struct AppliedAttributesProfile {
    const char16_t* dbKind;
    std::u16string tablePrefix;
    std::u16string schemaPrefix;
    /// «плана обмена» или «документа» — для сообщений об ошибке.
    std::u16string title;
    bool (*collect)(std::u16string_view text, std::vector<ValueSpan>* items);
};

/// Физическая таблица узлов плана обмена, объявлена ниже: применение
/// реквизитов плана создаёт её, если в базе её ещё нет (ADR-0122).
bool createExchangePlanNodeTable(DatabaseEditor& editor, const std::vector<FileRow>& rows,
                                 const std::u16string& planUuid, std::u16string_view planText,
                                 const std::map<std::u16string, std::u16string>& referenceTables,
                                 std::uint32_t* tableNumber, std::u16string* error);

/// Применение реквизитов вида без платформы: поля таблицы и `DBSCHEMA`
/// перестраиваются тем же способом, что у справочников (ADR-0043).
bool applyNodeAttributeChanges(DatabaseEditor& editor, const std::vector<FileRow>& stagedRows,
                               const std::vector<FileRow>& appliedRows,
                               const std::map<std::u16string, std::u16string>& referenceTables,
                               const AppliedAttributesProfile& profile,
                               std::vector<DbNameEntry>& names, std::u16string& dbNamesText,
                               std::uint32_t dbNamesRecord, std::u16string& schemaText,
                               std::uint32_t schemaRecord, std::uint32_t* maxField,
                               std::size_t* attributesAdded, std::size_t* attributesRemoved,
                               std::u16string* error) {
    const auto withReference = [&](AttributeResult attribute) {
        if (attribute.kind == AttributeKind::Reference && !isCompositeReference(attribute) &&
            attribute.referenceTable.empty()) {
            const auto found = referenceTables.find(attribute.referenceTypeUuid);
            if (found != referenceTables.end()) {
                attribute.referenceTable = found->second;
            }
        }
        return attribute;
    };
    const auto tableDraft = [](const AttributeResult& attribute, const std::u16string& name) {
        TableFieldDraft draft;
        draft.name = name;
        draft.compositeReference = isCompositeReference(attribute);
        switch (attribute.kind) {
        case AttributeKind::Number:
            draft.type = u'N';
            draft.digits = attribute.digits;
            draft.fraction = attribute.fraction;
            break;
        case AttributeKind::Date:
            draft.type = u'D';
            break;
        case AttributeKind::Boolean:
            draft.type = u'B';
            break;
        case AttributeKind::Reference:
            draft.type = u'R';
            draft.referenceTable = attribute.referenceTable;
            break;
        case AttributeKind::String:
        default:
            draft.type = u'S';
            draft.length = attribute.length;
            break;
        }
        return draft;
    };
    for (const FileRow& staged : stagedRows) {
        const DbNameEntry* nodeEntry = nullptr;
        for (const DbNameEntry& entry : names) {
            if (entry.guid == staged.name && entry.kind == profile.dbKind) {
                nodeEntry = &entry;
                break;
            }
        }
        if (nodeEntry == nullptr && profile.tablePrefix != u"_Node") {
            continue;
        }
        const FileRow* applied = findFile(appliedRows, staged.name);
        if (applied == nullptr || applied->stored == staged.stored) {
            continue;
        }
        const std::optional<std::u16string> stagedText = decodePayload(staged.stored, nullptr);
        const std::optional<std::u16string> appliedText = decodePayload(applied->stored, nullptr);
        if (!stagedText.has_value() || !appliedText.has_value()) {
            // Не текст — значит двоичный файл конфигурации: у обычной формы
            // `Form.bin` (8.3.27) полезная нагрузка начинается с `FF FF FF 7F`.
            // Описателем вида такой файл быть не может, и применение его не
            // трогает (ADR-0202): с `error` здесь падало применение всей
            // конфигурации, загруженной Конфигуратором из файлов.
            continue;
        }
        // План обмена без физической таблицы узлов отличаем от прочих файлов
        // конфигурации по описателю: у них коллекция реквизитов другая.
        const bool legacyPlan = nodeEntry == nullptr;
        if (legacyPlan) {
            ExchangePlanInfo planInfo;
            if (!parseExchangePlanText(*stagedText, &planInfo, nullptr)) {
                continue;
            }
        }
        std::vector<ValueSpan> stagedItems;
        std::vector<ValueSpan> appliedItems;
        if (!profile.collect(*stagedText, &stagedItems) ||
            !profile.collect(*appliedText, &appliedItems)) {
            setError(error, u"Коллекция реквизитов " + profile.title + u" не опознана");
            return false;
        }
        std::vector<AttributeResult> stagedAttributes;
        std::vector<AttributeResult> appliedAttributes;
        for (const ValueSpan& item : stagedItems) {
            AttributeResult attribute;
            if (parseAttributeItem(
                    std::u16string_view(*stagedText).substr(item.start, item.end - item.start),
                    &attribute)) {
                stagedAttributes.push_back(std::move(attribute));
            }
        }
        for (const ValueSpan& item : appliedItems) {
            AttributeResult attribute;
            if (parseAttributeItem(
                    std::u16string_view(*appliedText).substr(item.start, item.end - item.start),
                    &attribute)) {
                appliedAttributes.push_back(std::move(attribute));
            }
        }
        if (legacyPlan) {
            // Физической таблицы узлов ещё нет: так выглядят базы, созданные
            // до ADR-0122.  Заводим её со всеми реквизитами применённого
            // описателя — новые поля уже в новой таблице, и разбирать разницу
            // с `applied` больше не нужно.
            std::uint32_t createdTable = 0;
            if (!createExchangePlanNodeTable(editor, stagedRows, staged.name, *stagedText,
                                             referenceTables, &createdTable, error)) {
                return false;
            }
            if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
                return false;
            }
            names = parseDbNameEntries(dbNamesText);
            *maxField = 0;
            for (const DbNameEntry& entry : names) {
                *maxField = std::max(*maxField, entry.number);
            }
            // Схему записало создание таблицы: перечитываем, иначе итоговая
            // запись `DBSCHEMA` вернула бы текст без новой таблицы.
            if (!readServiceText(editor, u"DBSCHEMA", schemaRecord, u"SERIALIZEDDATA", &schemaText,
                                 error)) {
                return false;
            }
            continue;
        }
        const std::u16string tableName = profile.tablePrefix + numberText(nodeEntry->number);
        const std::u16string schemaTableName = profile.schemaPrefix + numberText(nodeEntry->number);
        std::vector<std::u16string> fieldLines;
        std::vector<std::u16string> removedFields;
        std::vector<RetypePlan> retypePlans;
        /// Поле реквизита: физическая колонка, поле схемы и запись `DBNames`.
        const auto appendField = [&](const AttributeResult& attribute) {
            if (attribute.kind == AttributeKind::Reference && !isCompositeReference(attribute) &&
                attribute.referenceTable.empty()) {
                setError(error, u"Не найден справочник для ссылочного реквизита " + profile.title +
                                    u" «" + attribute.name + u"»");
                return false;
            }
            const std::uint32_t fieldNumber = ++*maxField;
            for (const std::u16string& line : attributeFieldLines(fieldNumber, attribute)) {
                fieldLines.push_back(line);
            }
            const std::optional<std::u16string> updatedSchema = addSchemaFieldByName(
                schemaText, schemaTableName,
                tableDraft(attribute, u"Fld" + numberText(fieldNumber)), error);
            if (!updatedSchema.has_value()) {
                return false;
            }
            schemaText = *updatedSchema;
            const std::optional<std::u16string> updatedNames =
                addDbNamesField(dbNamesText, attribute.uuid, fieldNumber, error);
            if (!updatedNames.has_value()) {
                return false;
            }
            dbNamesText = *updatedNames;
            names = parseDbNameEntries(dbNamesText);
            return true;
        };
        for (const AttributeResult& rawAttribute : stagedAttributes) {
            const AttributeResult attribute = withReference(rawAttribute);
            const auto old = std::find_if(appliedAttributes.begin(), appliedAttributes.end(),
                                          [&](const AttributeResult& candidate) {
                                              return candidate.uuid == attribute.uuid;
                                          });
            const DbNameEntry* fieldEntry = nullptr;
            for (const DbNameEntry& entry : names) {
                if (entry.kind == u"Fld" && entry.guid == attribute.uuid) {
                    fieldEntry = &entry;
                    break;
                }
            }
            const bool sameType =
                old != appliedAttributes.end() && old->kind == attribute.kind &&
                old->length == attribute.length && old->digits == attribute.digits &&
                old->fraction == attribute.fraction &&
                old->referenceTypeUuids == attribute.referenceTypeUuids;
            // Новый реквизит или реквизит без поля в таблице: второе — след
            // баз, где таблица узлов заводилась без уже применённых реквизитов
            // (ревью v0.36.1).  Поле добавляется в обоих случаях.
            if (old == appliedAttributes.end() || (sameType && fieldEntry == nullptr)) {
                if (!appendField(attribute)) {
                    return false;
                }
                continue;
            }
            if (sameType) {
                continue;
            }
            if (old->kind == AttributeKind::Reference ||
                attribute.kind == AttributeKind::Reference) {
                setError(error, u"Смену типа реквизита " + profile.title + u" «" + attribute.name +
                                    u"» на ссылку, обратно или на другую таблицу выполняет "
                                    u"платформа: поле и схема не перестраиваются");
                return false;
            }
            if (fieldEntry == nullptr) {
                setError(error, u"У реквизита " + profile.title + u" «" + attribute.name +
                                    u"» нет записи поля в DBNames");
                return false;
            }
            const std::uint32_t fieldNumber = fieldEntry->number;
            const std::u16string schemaName = u"Fld" + numberText(fieldNumber);
            RetypePlan plan;
            plan.field = attributeFieldName(fieldNumber, old->kind);
            plan.from = *old;
            plan.to = attribute;
            if (const Table* source = editor.findTable(tableName)) {
                const std::optional<std::size_t> index = fieldIndex(*source, plan.field);
                if (index.has_value()) {
                    for (std::uint32_t record = 0; record < source->recordCount(); ++record) {
                        v8::storage::Record row;
                        if (!source->readRecord(record, row, error)) {
                            return false;
                        }
                        plan.values.emplace_back(
                            row.deleted,
                            row.deleted ? std::u16string() : row.values[*index].text);
                    }
                }
            }
            const std::optional<std::u16string> withoutSchema =
                removeSchemaFieldByName(schemaText, schemaTableName, schemaName, error);
            if (!withoutSchema.has_value()) {
                return false;
            }
            schemaText = *withoutSchema;
            const std::optional<std::u16string> withSchema =
                addSchemaFieldByName(schemaText, schemaTableName,
                               tableDraft(attribute, schemaName), error);
            if (!withSchema.has_value()) {
                return false;
            }
            schemaText = *withSchema;
            fieldLines.push_back(attributeFieldLine(attributeFieldName(fieldNumber, attribute.kind),
                                                   attribute));
            removedFields.push_back(attributeFieldName(fieldNumber, old->kind));
            retypePlans.push_back(std::move(plan));
        }
        for (const AttributeResult& attribute : appliedAttributes) {
            const bool present = std::any_of(stagedAttributes.begin(), stagedAttributes.end(),
                                             [&](const AttributeResult& candidate) {
                                                 return candidate.uuid == attribute.uuid;
                                             });
            if (present) {
                continue;
            }
            const DbNameEntry* fieldEntry = nullptr;
            for (const DbNameEntry& entry : names) {
                if (entry.kind == u"Fld" && entry.guid == attribute.uuid) {
                    fieldEntry = &entry;
                    break;
                }
            }
            if (fieldEntry == nullptr) {
                setError(error, u"У реквизита " + profile.title + u" «" + attribute.name +
                                    u"» нет записи поля в DBNames");
                return false;
            }
            const std::u16string schemaName = u"Fld" + numberText(fieldEntry->number);
            const std::optional<std::u16string> withoutSchema =
                removeSchemaFieldByName(schemaText, schemaTableName, schemaName, error);
            if (!withoutSchema.has_value()) {
                return false;
            }
            schemaText = *withoutSchema;
            removedFields.push_back(attributeFieldName(fieldEntry->number, attribute.kind));
        }
        if (!removedFields.empty()) {
            if (!editor.removeTableFields(tableName, removedFields, error)) {
                return false;
            }
            *attributesRemoved += removedFields.size();
        }
        if (!fieldLines.empty()) {
            if (!editor.addTableFields(tableName, fieldLines, error)) {
                return false;
            }
            *attributesAdded += fieldLines.size();
        }
        for (const RetypePlan& plan : retypePlans) {
            for (std::size_t record = 0; record < plan.values.size(); ++record) {
                if (plan.values[record].first || plan.values[record].second.empty()) {
                    continue;
                }
                const std::u16string converted =
                    convertAttributeValue(plan.from.kind, plan.to, plan.values[record].second);
                if (converted.empty()) {
                    continue;
                }
                if (!editor.setField(tableName, static_cast<std::uint32_t>(record), plan.field,
                                     converted, error)) {
                    return false;
                }
            }
        }
    }
    (void)dbNamesRecord;
    (void)schemaRecord;
    return true;
}

}  // namespace

bool parseTabularSectionsWith(std::u16string_view objectText, std::u16string_view objectUuid,
                              std::u16string_view dbNamesText, const TabularOwnerProfile& profile,
                              std::vector<TabularSectionResult>* sections, std::u16string* error);

namespace {

/// Применение табличных частей вида, который уже занимает физическую таблицу:
/// справочника (`_Reference<NN>_VT<M>`, ADR-0044) и документа
/// (`_Document<NN>_VT<M>`, ADR-0116).  Новые части получают таблицу, запись
/// `DBSCHEMA` и строки `VT`/`LineNo`/`Fld`; у существующих правится поле
/// реквизита и запись схемы.  Различия владельцев — в профиле.
bool applyTabularChanges(DatabaseEditor& editor, const std::vector<FileRow>& stagedRows,
                         const std::vector<FileRow>& appliedRows,
                         const std::map<std::u16string, std::u16string>& referenceTables,
                         const TabularOwnerProfile& profile, std::vector<DbNameEntry>& names,
                         std::u16string& dbNamesText, std::uint32_t dbNamesRecord,
                         std::uint32_t* maxField, std::u16string& schemaText,
                         std::uint32_t schemaRecord, std::size_t* sectionsAdded,
                         std::size_t* attributesAdded, std::size_t* attributesRemoved,
                         std::u16string* error) {
    (void)dbNamesRecord;
    const auto withReference = [&](const AttributeResult& attribute) {
        AttributeResult copy = attribute;
        if (copy.kind == AttributeKind::Reference && !isCompositeReference(copy) &&
            copy.referenceTable.empty()) {
            const auto found = referenceTables.find(copy.referenceTypeUuid);
            if (found != referenceTables.end()) {
                copy.referenceTable = found->second;
            }
        }
        return copy;
    };
    ListBounds namesBounds;
    if (!findTwoLevelList(dbNamesText, namesBounds, error)) {
        return false;
    }
    std::uint32_t innerCount =
        static_cast<std::uint32_t>(counterAt(dbNamesText, namesBounds.innerStart));
    for (const FileRow& staged : stagedRows) {
        if (staged.name == kVersionsFile || staged.name == kRootFile) {
            continue;
        }
        const DbNameEntry* ownerEntry = nullptr;
        for (const DbNameEntry& entry : names) {
            if (entry.guid == staged.name && entry.kind == profile.dbKind) {
                ownerEntry = &entry;
                break;
            }
        }
        if (ownerEntry == nullptr) {
            continue;  // не вид с физической таблицей
        }
        const std::uint32_t ownerNumber = ownerEntry->number;
        const std::optional<std::u16string> stagedText = decodePayload(staged.stored, error);
        if (!stagedText.has_value()) {
            return false;
        }
        std::vector<TabularSectionResult> sections;
        if (!parseTabularSectionsWith(*stagedText, staged.name, dbNamesText, profile, &sections,
                                      error)) {
            return false;
        }
        std::vector<TabularSectionResult> appliedSections;
        if (const FileRow* appliedRow = findFile(appliedRows, staged.name)) {
            const std::optional<std::u16string> appliedText =
                decodePayload(appliedRow->stored, error);
            if (!appliedText.has_value()) {
                return false;
            }
            if (!parseTabularSectionsWith(*appliedText, staged.name, dbNamesText, profile,
                                          &appliedSections, error)) {
                return false;
            }
        }
        for (const TabularSectionResult& section : sections) {
            if (section.tableNumber == 0) {
                // Новая ТЧ: таблица, `DBSCHEMA`, `VT`/`LineNo` и поля.
                const std::uint32_t tableNumber = ++*maxField;
                const std::uint32_t lineNumber = ++*maxField;
                std::vector<std::pair<std::uint32_t, AttributeResult>> fields;
                for (const AttributeResult& rawAttribute : section.attributes) {
                    const AttributeResult attribute = withReference(rawAttribute);
                    if (attribute.kind == AttributeKind::Reference &&
                        !isCompositeReference(attribute) && attribute.referenceTable.empty()) {
                        setError(error, u"Не найден справочник для ссылочного реквизита ТЧ «" +
                                            attribute.name + u"»");
                        return false;
                    }
                    fields.emplace_back(++*maxField, attribute);
                }
                v8::storage::NewTableSpec spec;
                spec.descriptor = buildTabularDescriptor(profile, ownerNumber, tableNumber,
                                                         lineNumber, fields);
                spec.indexes = {{20, true}};
                v8::storage::TableLocations locations;
                if (!editor.createTable(spec, &locations, error)) {
                    return false;
                }
                if (!addSchemaEntryText(
                        editor,
                        buildTabularSchemaEntry(profile, ownerNumber, tableNumber, lineNumber,
                                                fields),
                        error)) {
                    return false;
                }
                if (!readServiceText(editor, u"DBSCHEMA", schemaRecord, u"SERIALIZEDDATA",
                                     &schemaText, error)) {
                    return false;
                }
                dbNamesText = appendDbNamesEntryText(
                    dbNamesText,
                    u"{" + section.uuid + u",\"VT\"," + numberText(tableNumber) + u"}");
                dbNamesText = appendDbNamesEntryText(
                    dbNamesText,
                    u"{" + section.uuid + u",\"LineNo\"," + numberText(lineNumber) + u"}");
                innerCount += 2;
                for (const auto& [fieldNumber, attribute] : fields) {
                    dbNamesText = appendDbNamesEntryText(
                        dbNamesText,
                        u"{" + attribute.uuid + u",\"Fld\"," + numberText(fieldNumber) + u"}");
                    ++innerCount;
                }
                dbNamesText = setDbNamesCounters(dbNamesText, *maxField, innerCount);
                names = parseDbNameEntries(dbNamesText);
                ++*sectionsAdded;
                continue;
            }

            // Существующая ТЧ: сравнение реквизитов по uuid.
            const TabularSectionResult* old = nullptr;
            for (const TabularSectionResult& candidate : appliedSections) {
                if (candidate.uuid == section.uuid) {
                    old = &candidate;
                    break;
                }
            }
            if (old == nullptr) {
                continue;
            }
            const std::u16string tableName = profile.tablePrefix + numberText(ownerNumber) +
                                             u"_VT" + numberText(section.tableNumber);
            std::vector<std::u16string> removedFields;
            std::vector<std::u16string> fieldLines;
            std::vector<RetypePlan> plans;
            for (const AttributeResult& previous : old->attributes) {
                const AttributeResult* next = nullptr;
                for (const AttributeResult& candidate : section.attributes) {
                    if (candidate.uuid == previous.uuid) {
                        next = &candidate;
                        break;
                    }
                }
                if (next == nullptr) {
                    const DbNameEntry* fieldEntry = nullptr;
                    for (const DbNameEntry& entry : names) {
                        if (entry.kind == u"Fld" && entry.guid == previous.uuid) {
                            fieldEntry = &entry;
                            break;
                        }
                    }
                    if (fieldEntry == nullptr) {
                        setError(error, u"У реквизита ТЧ «" + previous.name +
                                            u"» нет записи поля в DBNames: удалите "
                                            u"его платформой");
                        return false;
                    }
                    const std::uint32_t fieldNumber = fieldEntry->number;
                    removedFields.push_back(attributeFieldName(fieldNumber, previous.kind));
                    const std::optional<std::u16string> withoutSchema = removeSchemaFieldByName(
                        schemaText, u"VT" + numberText(section.tableNumber),
                        u"Fld" + numberText(fieldNumber), error);
                    if (!withoutSchema.has_value()) {
                        return false;
                    }
                    schemaText = *withoutSchema;
                    continue;
                }
                if (previous.kind == next->kind && previous.length == next->length &&
                    previous.digits == next->digits && previous.fraction == next->fraction) {
                    continue;
                }
                if (previous.kind == AttributeKind::Reference ||
                    next->kind == AttributeKind::Reference) {
                    setError(error, u"Смена типа реквизита ТЧ «" + next->name +
                                        u"» на ссылку и обратно — платформой");
                    return false;
                }
                const DbNameEntry* fieldEntry = nullptr;
                for (const DbNameEntry& entry : names) {
                    if (entry.kind == u"Fld" && entry.guid == previous.uuid) {
                        fieldEntry = &entry;
                        break;
                    }
                }
                if (fieldEntry == nullptr) {
                    setError(error, u"У реквизита ТЧ «" + previous.name +
                                        u"» нет записи поля в DBNames: смените тип "
                                        u"платформой");
                    return false;
                }
                const std::uint32_t fieldNumber = fieldEntry->number;
                RetypePlan plan;
                plan.field = attributeFieldName(fieldNumber, previous.kind);
                plan.from = previous;
                plan.to = *next;
                if (const Table* source = editor.findTable(tableName)) {
                    const std::optional<std::size_t> index = fieldIndex(*source, plan.field);
                    if (index.has_value()) {
                        for (std::uint32_t record = 0; record < source->recordCount(); ++record) {
                            v8::storage::Record row;
                            if (!source->readRecord(record, row, error)) {
                                return false;
                            }
                            plan.values.emplace_back(
                                row.deleted,
                                row.deleted ? std::u16string() : row.values[*index].text);
                        }
                    }
                }
                const std::optional<std::u16string> withoutSchema = removeSchemaFieldByName(
                    schemaText, u"VT" + numberText(section.tableNumber),
                    u"Fld" + numberText(fieldNumber), error);
                if (!withoutSchema.has_value()) {
                    return false;
                }
                schemaText = *withoutSchema;
                const std::optional<std::u16string> withSchema = addSchemaFieldByName(
                    schemaText, u"VT" + numberText(section.tableNumber),
                    attributeTableDraft(u"Fld" + numberText(fieldNumber), *next), error);
                if (!withSchema.has_value()) {
                    return false;
                }
                schemaText = *withSchema;
                for (const std::u16string& line : attributeFieldLines(fieldNumber, *next)) {
                    fieldLines.push_back(line);
                }
                removedFields.push_back(attributeFieldName(fieldNumber, previous.kind));
                plans.push_back(std::move(plan));
            }
            for (const AttributeResult& attribute : section.attributes) {
                const bool existed =
                    std::any_of(old->attributes.begin(), old->attributes.end(),
                                [&](const AttributeResult& candidate) {
                                    return candidate.uuid == attribute.uuid;
                                });
                if (existed) {
                    continue;
                }
                const AttributeResult effective = withReference(attribute);
                if (effective.kind == AttributeKind::Reference &&
                    !isCompositeReference(effective) && effective.referenceTable.empty()) {
                    setError(error, u"Не найден справочник для ссылочного реквизита ТЧ «" +
                                        effective.name + u"»");
                    return false;
                }
                const std::uint32_t fieldNumber = ++*maxField;
                for (const std::u16string& line : attributeFieldLines(fieldNumber, effective)) {
                    fieldLines.push_back(line);
                }
                const std::optional<std::u16string> withSchema = addSchemaFieldByName(
                    schemaText, u"VT" + numberText(section.tableNumber),
                    attributeTableDraft(u"Fld" + numberText(fieldNumber), effective), error);
                if (!withSchema.has_value()) {
                    return false;
                }
                schemaText = *withSchema;
                const std::optional<std::u16string> namesWithField =
                    addDbNamesField(dbNamesText, attribute.uuid, fieldNumber, error);
                if (!namesWithField.has_value()) {
                    return false;
                }
                dbNamesText = *namesWithField;
                names = parseDbNameEntries(dbNamesText);
            }
            if (!removedFields.empty()) {
                if (!editor.removeTableFields(tableName, removedFields, error)) {
                    return false;
                }
                *attributesRemoved += removedFields.size();
            }
            if (!fieldLines.empty()) {
                if (!editor.addTableFields(tableName, fieldLines, error)) {
                    return false;
                }
                *attributesAdded += fieldLines.size();
            }
            for (const RetypePlan& plan : plans) {
                for (std::size_t record = 0; record < plan.values.size(); ++record) {
                    if (plan.values[record].first || plan.values[record].second.empty()) {
                        continue;
                    }
                    const std::u16string converted = convertAttributeValue(
                        plan.from.kind, plan.to, plan.values[record].second);
                    if (converted.empty()) {
                        continue;
                    }
                    if (!editor.setField(tableName, static_cast<std::uint32_t>(record),
                                         plan.field, converted, error)) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

/// Применение граф журнала документов (ADR-0117): объявлено здесь, потому что
/// коллекция граф разбирается рядом с публичными функциями журнала.
bool applyDocumentJournalColumnChanges(
    DatabaseEditor& editor, const std::vector<FileRow>& stagedRows,
    const std::vector<FileRow>& appliedRows,
    const std::map<std::u16string, std::u16string>& referenceTables,
    std::vector<DbNameEntry>& names, std::u16string& dbNamesText, std::uint32_t dbNamesRecord,
    std::u16string& schemaText, std::uint32_t schemaRecord, std::uint32_t* maxField,
    std::size_t* added, std::size_t* removed, std::u16string* error);

/// Физическая таблица узлов плана обмена `_Node<NN>`: стандартные поля, поля
/// реквизитов, запись `DBSCHEMA` и строки `DBNames` (ADR-0122).  Платформа
/// создаёт таблицу при применении конфигурации; наш движок делает это сразу,
/// потому что иначе реквизитам плана некуда писать значения.
bool createExchangePlanNodeTable(DatabaseEditor& editor, const std::vector<FileRow>& rows,
                                 const std::u16string& planUuid, std::u16string_view planText,
                                 const std::map<std::u16string, std::u16string>& referenceTables,
                                 std::uint32_t* tableNumber, std::u16string* error);

/// Соответствие «uuid типа ссылки → имя таблицы-цели» (`Reference53`,
/// `Document55`) по заголовкам справочников и документов: в описателе
/// реквизита ссылка задана uuid типа, а схеме нужно имя таблицы.
std::map<std::u16string, std::u16string> referenceTableMap(const std::vector<FileRow>& rows,
                                                           const std::vector<DbNameEntry>& names) {
    std::map<std::u16string, std::u16string> result;
    for (const FileRow& row : rows) {
        const DbNameEntry* reference = nullptr;
        for (const DbNameEntry& entry : names) {
            if ((entry.kind == u"Reference" || entry.kind == u"Document") &&
                entry.guid == row.name) {
                reference = &entry;
                break;
            }
        }
        if (reference == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        std::u16string typeUuid;
        if (referenceTypeUuidOf(*text, &typeUuid)) {
            result[typeUuid] =
                (reference->kind == u"Document" ? u"Document" : u"Reference") +
                numberText(reference->number);
        }
    }
    return result;
}

}  // namespace

bool applyStagedConfiguration(DatabaseEditor& editor, ApplyResult* result, std::u16string* error) {
    if (result != nullptr) {
        *result = ApplyResult{};
    }
    const Table* stagedTable = editor.findTable(kStagedTable);
    if (stagedTable == nullptr) {
        setError(error, u"В базе нет таблицы CONFIGSAVE");
        return false;
    }
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*stagedTable, stagedRows, error)) {
        return false;
    }
    if (stagedRows.empty()) {
        setError(error, u"Нечего применять: неприменённая конфигурация пуста");
        return false;
    }
    const Table* appliedTable = editor.findTable(kConfigTable);
    if (appliedTable == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    if (!readFileRows(*appliedTable, appliedRows, error)) {
        return false;
    }

    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    std::vector<DbNameEntry> names = parseDbNameEntries(dbNamesText);
    // Номера полей общие для всех видов записей: платформа выдаёт следующий
    // после самого большого, поэтому `Consts` тоже учитывается — иначе номер
    // совпадёт с занятым и платформа переименует наше поле.
    std::uint32_t maxField = 0;
    for (const DbNameEntry& entry : names) {
        if (entry.number > maxField) {
            maxField = entry.number;
        }
    }

    // Текст схемы лежит в записи с непустым BLOB: у платформы это запись 1,
    // но у баз, собранных тестами, раскладка бывает другой.
    std::u16string schemaText;
    std::uint32_t schemaRecord = 0;
    {
        const Table* schemaTable = editor.findTable(u"DBSCHEMA");
        if (schemaTable == nullptr) {
            setError(error, u"В базе нет таблицы DBSCHEMA");
            return false;
        }
        bool found = false;
        for (std::uint32_t record = 0; record < schemaTable->recordCount() && !found; ++record) {
            std::u16string text;
            if (!readServiceText(editor, u"DBSCHEMA", record, u"SERIALIZEDDATA", &text, error)) {
                return false;
            }
            if (text.find(u'{') != std::u16string::npos) {
                schemaText = std::move(text);
                schemaRecord = record;
                found = true;
            }
        }
        if (!found) {
            setError(error, u"В DBSCHEMA нет текста схемы");
            return false;
        }
    }

    std::size_t attributesAdded = 0;
    std::size_t attributesRemoved = 0;
    std::size_t catalogsAdded = 0;
    std::uint32_t maxTableNumber = 0;
    for (const DbNameEntry& entry : names) {
        if (entry.number > maxTableNumber) {
            maxTableNumber = entry.number;
        }
    }
    // Ссылочные реквизиты: тип ссылки в тексте — uuid `CatalogRef` или
    // `DocumentRef`, а схеме нужно имя таблицы-цели.  Соответствие собирается
    // по заголовкам справочников и документов (у документа это `Document<NN>`).
    const std::map<std::u16string, std::u16string> referenceTables =
        referenceTableMap(stagedRows, names);
    const auto withReference = [&](const AttributeResult& attribute) {
        AttributeResult copy = attribute;
        if (copy.kind == AttributeKind::Reference && !isCompositeReference(copy) &&
            copy.referenceTable.empty()) {
            const auto found = referenceTables.find(copy.referenceTypeUuid);
            if (found != referenceTables.end()) {
                copy.referenceTable = found->second;
            }
        }
        return copy;
    };

    // Новые справочники видны по списку объектов конфигурации: в DBNames их
    // ещё нет, искать там нечего.
    std::vector<std::u16string> newCatalogUuids;
    {
        const auto childrenOf = [&](const std::vector<FileRow>& rows,
                                    std::vector<std::u16string>* out) {
            const FileRow* root = findFile(rows, kRootFile);
            if (root == nullptr) {
                return;
            }
            const std::optional<std::u16string> rootText = decodePayload(root->stored, nullptr);
            if (!rootText.has_value()) {
                return;
            }
            const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
            if (!configUuid.has_value()) {
                return;
            }
            const FileRow* config = findFile(rows, *configUuid);
            if (config == nullptr) {
                return;
            }
            const std::optional<std::u16string> configText = decodePayload(config->stored, nullptr);
            if (!configText.has_value()) {
                return;
            }
            readCatalogUuids(*configText, *out, nullptr);
        };
        std::vector<std::u16string> stagedCatalogs;
        std::vector<std::u16string> appliedCatalogs;
        childrenOf(stagedRows, &stagedCatalogs);
        childrenOf(appliedRows, &appliedCatalogs);
        for (const std::u16string& uuid : stagedCatalogs) {
            if (std::find(appliedCatalogs.begin(), appliedCatalogs.end(), uuid) ==
                appliedCatalogs.end()) {
                newCatalogUuids.push_back(uuid);
            }
        }
    }
    for (const FileRow& staged : stagedRows) {
        if (staged.name == kVersionsFile || staged.name == kRootFile) {
            continue;
        }
        const bool isNewCatalog =
            std::find(newCatalogUuids.begin(), newCatalogUuids.end(), staged.name) !=
            newCatalogUuids.end();
        // Справочник — тот файл, чей UUID числится в DBNames видом Reference.
        const DbNameEntry* tableEntry = nullptr;
        for (const DbNameEntry& entry : names) {
            if (entry.guid == staged.name && entry.kind == u"Reference") {
                tableEntry = &entry;
                break;
            }
        }
        if (tableEntry == nullptr && !isNewCatalog) {
            continue;  // остальные объекты структуру базы не меняют
        }
        const FileRow* appliedRow = findFile(appliedRows, staged.name);
        if (appliedRow == nullptr) {
            if (!isNewCatalog) {
                continue;
            }
            // Новый справочник: текст уже в неприменённой конфигурации, нужно
            // создать физическую таблицу и записи DBSCHEMA/DBNames (ADR-0031).
            const std::optional<std::u16string> stagedText = decodePayload(staged.stored, error);
            if (!stagedText.has_value()) {
                return false;
            }
            DescriptorSpans spans;
            if (!locateDescriptor(*stagedText, staged.name, spans, nullptr)) {
                continue;  // не справочник — просто файл
            }
            // Реквизиты нового справочника становятся полями его таблицы;
            // их GUID — те же UUID, что у реквизитов (связь через DBNames).
            std::vector<ValueSpan> newItems;
            std::vector<AttributeResult> newAttributes;
            collectAttributeItems(*stagedText, &newItems);
            for (const ValueSpan& item : newItems) {
                AttributeResult attribute;
                if (parseAttributeItem(
                        std::u16string_view(*stagedText).substr(item.start,
                                                               item.end - item.start),
                        &attribute)) {
                    newAttributes.push_back(std::move(attribute));
                }
            }
            const std::uint32_t newTableNumber = ++maxTableNumber;
            // Сначала поля реквизитов: они нужны и дескриптору таблицы, и
            // описанию схемы.
            std::vector<std::pair<AttributeResult, TableFieldDraft>> newFields;
            std::vector<std::u16string> newFieldLines;
            for (const AttributeResult& rawAttribute : newAttributes) {
                const AttributeResult attribute = withReference(rawAttribute);
                const std::uint32_t fieldNumber = ++maxField;
                for (const std::u16string& line : attributeFieldLines(fieldNumber, attribute)) {
                    newFieldLines.push_back(line);
                }
                TableFieldDraft draft;
                draft.name = u"Fld" + numberText(fieldNumber);
                draft.compositeReference = isCompositeReference(attribute);
                switch (attribute.kind) {
                case AttributeKind::Number:
                    draft.type = u'N';
                    draft.digits = attribute.digits;
                    draft.fraction = attribute.fraction;
                    break;
                case AttributeKind::Date:
                    draft.type = u'D';
                    break;
                case AttributeKind::Boolean:
                    draft.type = u'B';
                    break;
                case AttributeKind::Reference:
                    draft.type = u'R';
                    draft.referenceTable = attribute.referenceTable;
                    break;
                case AttributeKind::String:
                default:
                    draft.type = u'S';
                    draft.length = attribute.length;
                    break;
                }
                newFields.emplace_back(attribute, draft);
            }
            std::u16string newDescriptor = buildTableDescriptor(newTableNumber);
            for (const std::u16string& line : newFieldLines) {
                newDescriptor = insertDescriptorField(newDescriptor, line);
            }
            v8::storage::NewTableSpec spec;
            spec.descriptor = newDescriptor;
            spec.indexes = catalogIndexes();
            v8::storage::TableLocations locations;
            if (!editor.createTable(spec, &locations, error)) {
                return false;
            }
            // Запись таблицы в DBSCHEMA (и её копию в SCHEMASTORAGE) делает
            // тот же код, что при создании справочника платформой.
            if (!addTableToSchema(editor, newTableNumber, error)) {
                return false;
            }
            if (!readServiceText(editor, u"DBSCHEMA", schemaRecord, u"SERIALIZEDDATA",
                                 &schemaText, error)) {
                return false;
            }
            for (const auto& [attribute, draft] : newFields) {
                const std::optional<std::u16string> updatedSchema =
                    addSchemaField(schemaText, newTableNumber, draft, error);
                if (!updatedSchema.has_value()) {
                    return false;
                }
                schemaText = *updatedSchema;
                // Номер поля закодирован в имени `Fld<NN>`.
                std::uint32_t fieldNumber = 0;
                for (const char16_t ch : draft.name) {
                    if (ch >= u'0' && ch <= u'9') {
                        fieldNumber = fieldNumber * 10 + static_cast<std::uint32_t>(ch - u'0');
                    }
                }
                const std::optional<std::u16string> namesWithField =
                    addDbNamesField(dbNamesText, attribute.uuid, fieldNumber, error);
                if (!namesWithField.has_value()) {
                    return false;
                }
                dbNamesText = *namesWithField;
                names = parseDbNameEntries(dbNamesText);
            }
            if (!addTableToDbNames(editor, dbNamesText, dbNamesRecord, staged.name, u"Reference",
                           newTableNumber, 2, error)) {
                return false;
            }
            names = parseDbNameEntries(dbNamesText);
            ++catalogsAdded;
            // Реквизиты нового справочника уже в его тексте; строка файла
            // добавится на этапе переноса.
            continue;
        }
        // Номер копируем сразу: ниже список DBNames перечитывается, и указатель
        // на его элемент становится недействительным.
        const std::uint32_t tableNumber = tableEntry->number;
        if (appliedRow->stored == staged.stored) {
            continue;
        }
        const std::optional<std::u16string> stagedText = decodePayload(staged.stored, error);
        const std::optional<std::u16string> appliedText = decodePayload(appliedRow->stored, error);
        if (!stagedText.has_value() || !appliedText.has_value()) {
            return false;
        }
        std::vector<ValueSpan> stagedItems;
        std::vector<ValueSpan> appliedItems;
        if (!collectAttributeItems(*stagedText, &stagedItems) ||
            !collectAttributeItems(*appliedText, &appliedItems)) {
            setError(error, u"Коллекция реквизитов справочника не опознана");
            return false;
        }
        std::vector<std::u16string> appliedUuids;
        appliedUuids.reserve(appliedItems.size());
        std::vector<AttributeResult> appliedAttributes;
        for (const ValueSpan& item : appliedItems) {
            AttributeResult attribute;
            if (parseAttributeItem(
                    std::u16string_view(*appliedText).substr(item.start, item.end - item.start),
                    &attribute)) {
                appliedUuids.push_back(attribute.uuid);
                appliedAttributes.push_back(std::move(attribute));
            }
        }
        std::vector<std::u16string> fieldLines;
        std::vector<AttributeResult> added;
        std::vector<RetypePlan> retypePlans;
        for (const ValueSpan& item : stagedItems) {
            AttributeResult attribute;
            if (!parseAttributeItem(
                    std::u16string_view(*stagedText).substr(item.start, item.end - item.start),
                    &attribute)) {
                continue;
            }
            if (std::find(appliedUuids.begin(), appliedUuids.end(), attribute.uuid) !=
                appliedUuids.end()) {
                continue;
            }
            attribute = withReference(attribute);
            if (attribute.kind == AttributeKind::Reference && !isCompositeReference(attribute) &&
                attribute.referenceTable.empty()) {
                setError(error, u"Не найден справочник для ссылочного реквизита «" +
                                    attribute.name + u"»");
                return false;
            }
            const std::uint32_t fieldNumber = ++maxField;
            for (const std::u16string& line : attributeFieldLines(fieldNumber, attribute)) {
                fieldLines.push_back(line);
            }
            TableFieldDraft draft;
            draft.name = u"Fld" + numberText(fieldNumber);
            draft.compositeReference = isCompositeReference(attribute);
            switch (attribute.kind) {
            case AttributeKind::Number:
                draft.type = u'N';
                draft.digits = attribute.digits;
                draft.fraction = attribute.fraction;
                break;
            case AttributeKind::Date:
                draft.type = u'D';
                break;
            case AttributeKind::Boolean:
                draft.type = u'B';
                break;
            case AttributeKind::Reference:
                draft.type = u'R';
                draft.referenceTable = attribute.referenceTable;
                break;
            case AttributeKind::String:
            default:
                draft.type = u'S';
                draft.length = attribute.length;
                break;
            }
            const std::optional<std::u16string> updatedSchema =
                addSchemaField(schemaText, tableNumber, draft, error);
            if (!updatedSchema.has_value()) {
                return false;
            }
            schemaText = *updatedSchema;
            // GUID поля — это UUID реквизита: так платформа связывает
            // метаданные с физическим полем (ADR-0043).
            const std::optional<std::u16string> updatedNames =
                addDbNamesField(dbNamesText, attribute.uuid, fieldNumber, error);
            if (!updatedNames.has_value()) {
                return false;
            }
            dbNamesText = *updatedNames;
            names = parseDbNameEntries(dbNamesText);
            added.push_back(std::move(attribute));
        }
        // Реквизиты, которых в неприменённой конфигурации больше нет: поля
        // убираются из таблицы, описание схемы уменьшается, а запись DBNames
        // остаётся — так же поступает платформа.
        std::vector<std::u16string> stagedUuids;
        stagedUuids.reserve(stagedItems.size());
        for (const ValueSpan& item : stagedItems) {
            AttributeResult attribute;
            if (parseAttributeItem(
                    std::u16string_view(*stagedText).substr(item.start, item.end - item.start),
                    &attribute)) {
                stagedUuids.push_back(attribute.uuid);
            }
        }
        std::vector<std::u16string> removedFields;
        for (const ValueSpan& item : appliedItems) {
            AttributeResult attribute;
            if (!parseAttributeItem(
                    std::u16string_view(*appliedText).substr(item.start, item.end - item.start),
                    &attribute)) {
                continue;
            }
            if (std::find(stagedUuids.begin(), stagedUuids.end(), attribute.uuid) !=
                stagedUuids.end()) {
                continue;
            }
            const DbNameEntry* fieldEntry = nullptr;
            for (const DbNameEntry& entry : names) {
                if (entry.kind == u"Fld" && entry.guid == attribute.uuid) {
                    fieldEntry = &entry;
                    break;
                }
            }
            if (fieldEntry == nullptr) {
                setError(error, u"У реквизита «" + attribute.name +
                                    u"» нет записи поля в DBNames: удалите его платформой");
                return false;
            }
            const std::uint32_t fieldNumber = fieldEntry->number;
            removedFields.push_back(attributeFieldName(fieldNumber, attribute.kind));
            const std::optional<std::u16string> updatedSchema = removeSchemaField(
                schemaText, tableNumber, u"Fld" + numberText(fieldNumber), error);
            if (!updatedSchema.has_value()) {
                return false;
            }
            schemaText = *updatedSchema;
        }
        // Смена типа или длины: поле пересоздаётся с новым описанием; данные
        // реквизита при этом теряются — конвертацию значений делает платформа.
        for (const ValueSpan& item : stagedItems) {
            AttributeResult attribute;
            if (!parseAttributeItem(
                    std::u16string_view(*stagedText).substr(item.start, item.end - item.start),
                    &attribute)) {
                continue;
            }
            const auto old = std::find_if(appliedAttributes.begin(), appliedAttributes.end(),
                                          [&](const AttributeResult& candidate) {
                                              return candidate.uuid == attribute.uuid;
                                          });
            if (old == appliedAttributes.end()) {
                continue;  // новый реквизит — обработан выше
            }
            if (old->kind == attribute.kind && old->length == attribute.length &&
                old->digits == attribute.digits && old->fraction == attribute.fraction) {
                continue;
            }
            if (old->kind == AttributeKind::Reference ||
                attribute.kind == AttributeKind::Reference) {
                setError(error, u"Смена типа реквизита «" + attribute.name +
                                    u"» на ссылку и обратно — платформой");
                return false;
            }
            const DbNameEntry* fieldEntry = nullptr;
            for (const DbNameEntry& entry : names) {
                if (entry.kind == u"Fld" && entry.guid == attribute.uuid) {
                    fieldEntry = &entry;
                    break;
                }
            }
            if (fieldEntry == nullptr) {
                setError(error, u"У реквизита «" + attribute.name +
                                    u"» нет записи поля в DBNames: смените тип платформой");
                return false;
            }
            const std::uint32_t fieldNumber = fieldEntry->number;
            const std::u16string schemaName = u"Fld" + numberText(fieldNumber);
            // Значения снимаются до перестройки: после неё поле уже пустое.
            RetypePlan plan;
            plan.field = attributeFieldName(fieldNumber, old->kind);
            plan.from = *old;
            plan.to = attribute;
            const std::u16string planTable = u"_Reference" + numberText(tableNumber);
            if (const Table* source = editor.findTable(planTable)) {
                const std::optional<std::size_t> index = fieldIndex(*source, plan.field);
                if (index.has_value()) {
                    for (std::uint32_t record = 0; record < source->recordCount(); ++record) {
                        v8::storage::Record row;
                        if (!source->readRecord(record, row, error)) {
                            return false;
                        }
                        plan.values.emplace_back(
                            row.deleted,
                            row.deleted ? std::u16string() : row.values[*index].text);
                    }
                }
            }
            const std::optional<std::u16string> withoutSchema =
                removeSchemaField(schemaText, tableNumber, schemaName, error);
            if (!withoutSchema.has_value()) {
                return false;
            }
            schemaText = *withoutSchema;
            TableFieldDraft draft;
            draft.name = schemaName;
            draft.compositeReference = isCompositeReference(attribute);
            switch (attribute.kind) {
            case AttributeKind::Number:
                draft.type = u'N';
                draft.digits = attribute.digits;
                draft.fraction = attribute.fraction;
                break;
            case AttributeKind::Date:
                draft.type = u'D';
                break;
            case AttributeKind::Boolean:
                draft.type = u'B';
                break;
            case AttributeKind::Reference:
                draft.type = u'R';
                draft.referenceTable = attribute.referenceTable;
                break;
            case AttributeKind::String:
            default:
                draft.type = u'S';
                draft.length = attribute.length;
                break;
            }
            const std::optional<std::u16string> withSchema =
                addSchemaField(schemaText, tableNumber, draft, error);
            if (!withSchema.has_value()) {
                return false;
            }
            schemaText = *withSchema;
            fieldLines.push_back(attributeFieldLine(attributeFieldName(fieldNumber, attribute.kind),
                                                   attribute));
            removedFields.push_back(attributeFieldName(fieldNumber, old->kind));
            retypePlans.push_back(std::move(plan));
        }
        // Сначала убираем поля (у смены типа имя совпадает с новым), потом
        // добавляем: порядок важен для addTableFields.
        if (!removedFields.empty()) {
            const std::u16string tableName = u"_Reference" + numberText(tableNumber);
            if (!editor.removeTableFields(tableName, removedFields, error)) {
                return false;
            }
            attributesRemoved += removedFields.size();
        }
        if (!fieldLines.empty()) {
            const std::u16string tableName = u"_Reference" + numberText(tableNumber);
            if (!editor.addTableFields(tableName, fieldLines, error)) {
                return false;
            }
            attributesAdded += fieldLines.size();
        }
        for (const RetypePlan& plan : retypePlans) {
            const std::u16string tableName = u"_Reference" + numberText(tableNumber);
            for (std::size_t record = 0; record < plan.values.size(); ++record) {
                if (plan.values[record].first || plan.values[record].second.empty()) {
                    continue;
                }
                const std::u16string converted =
                    convertAttributeValue(plan.from.kind, plan.to, plan.values[record].second);
                if (converted.empty()) {
                    continue;
                }
                if (!editor.setField(tableName, static_cast<std::uint32_t>(record), plan.field,
                                     converted, error)) {
                    return false;
                }
            }
        }
    }

    std::size_t nodeAttributesAdded = 0;
    std::size_t nodeAttributesRemoved = 0;
    // Узлы планов обмена: элемент коллекции `{4,…}` (ADR-0043).
    const AppliedAttributesProfile nodeProfile{
        u"Node", u"_Node", u"Node", u"плана обмена", collectExchangePlanAttributeItems};
    if (!applyNodeAttributeChanges(editor, stagedRows, appliedRows, referenceTables, nodeProfile,
                                   names, dbNamesText, dbNamesRecord, schemaText, schemaRecord,
                                   &maxField, &nodeAttributesAdded, &nodeAttributesRemoved,
                                   error)) {
        return false;
    }
    attributesAdded += nodeAttributesAdded;
    attributesRemoved += nodeAttributesRemoved;

    // Реквизиты документа: та же коллекция `45e46cbc`, элемент `{6,…}`
    // (ADR-0115).  Поля таблицы `_Document<NN>` и запись `DocumentNN` в
    // `DBSCHEMA` перестраиваются тем же применением.
    std::size_t documentAttributesAdded = 0;
    std::size_t documentAttributesRemoved = 0;
    const AppliedAttributesProfile documentProfile{
        u"Document", u"_Document", u"Document", u"документа", collectDocumentAttributeItems};
    if (!applyNodeAttributeChanges(editor, stagedRows, appliedRows, referenceTables,
                                   documentProfile, names, dbNamesText, dbNamesRecord, schemaText,
                                   schemaRecord, &maxField, &documentAttributesAdded,
                                   &documentAttributesRemoved, error)) {
        return false;
    }
    attributesAdded += documentAttributesAdded;
    attributesRemoved += documentAttributesRemoved;

    // Графы журналов документов (ADR-0117): коллекция `5aee69df-…` ссылается на
    // реквизиты зарегистрированных документов, а поле таблицы журнала
    // `_DocumentJournal<NN>` строится по типу этих реквизитов.
    std::size_t journalColumnsAdded = 0;
    std::size_t journalColumnsRemoved = 0;
    if (!applyDocumentJournalColumnChanges(editor, stagedRows, appliedRows, referenceTables, names,
                                           dbNamesText, dbNamesRecord, schemaText, schemaRecord,
                                           &maxField, &journalColumnsAdded,
                                           &journalColumnsRemoved, error)) {
        return false;
    }
    attributesAdded += journalColumnsAdded;
    attributesRemoved += journalColumnsRemoved;

    // Табличные части (ADR-0044, ADR-0116): новые получают таблицу и записи
    // `VT`/`LineNo`, существующие — правку полей реквизитов.  Таблица ТЧ
    // состоит из владельца, ключа строки, номера строки и реквизитов; у
    // справочника и документа различаются только профили владельца.
    std::size_t tabularSectionsAdded = 0;
    std::size_t tabularAttributesAdded = 0;
    std::size_t tabularAttributesRemoved = 0;
    if (!applyTabularChanges(editor, stagedRows, appliedRows, referenceTables,
                             kCatalogTabularOwner, names, dbNamesText, dbNamesRecord, &maxField,
                             schemaText, schemaRecord, &tabularSectionsAdded,
                             &tabularAttributesAdded, &tabularAttributesRemoved, error)) {
        return false;
    }
    if (!applyTabularChanges(editor, stagedRows, appliedRows, referenceTables,
                             kDocumentTabularOwner, names, dbNamesText, dbNamesRecord, &maxField,
                             schemaText, schemaRecord, &tabularSectionsAdded,
                             &tabularAttributesAdded, &tabularAttributesRemoved, error)) {
        return false;
    }
    // Изменение структуры делает кэши `.si` в PARAMS неверными: платформа их
    // пересобирает, а база со старыми кэшами не открывается.  Удаляем их до
    // записи схемы, как это делает создание справочника (ADR-0031).
    if (attributesAdded > 0 || attributesRemoved > 0 || catalogsAdded > 0 ||
        nodeAttributesAdded > 0 || nodeAttributesRemoved > 0 || tabularSectionsAdded > 0 ||
        tabularAttributesAdded > 0 || tabularAttributesRemoved > 0 ||
        journalColumnsAdded > 0 || journalColumnsRemoved > 0) {
        std::size_t reset = 0;
        if (!resetDerivedCaches(editor, &reset, error)) {
            return false;
        }
    }
    if (!editor.setBlob(u"DBSCHEMA", schemaRecord, u"SERIALIZEDDATA", encodeFileText(schemaText),
                        error) ||
        !editor.setBlob(u"PARAMS", dbNamesRecord, u"BINARYDATA",
                        v8::storage::deflateStored(encodeFileText(dbNamesText)), error)) {
        return false;
    }

    // Перенос файлов: неприменённая конфигурация становится применённой,
    // CONFIGSAVE очищается — так же поступает платформа.
    const Table* stagedAfter = editor.findTable(kStagedTable);
    const Table* appliedAfter = editor.findTable(kConfigTable);
    if (stagedAfter == nullptr || appliedAfter == nullptr) {
        setError(error, u"Таблицы конфигурации пропали во время применения");
        return false;
    }
    std::vector<FileRow> stagedNow;
    std::vector<FileRow> appliedNow;
    if (!readFileRows(*stagedAfter, stagedNow, error) ||
        !readFileRows(*appliedAfter, appliedNow, error)) {
        return false;
    }
    std::size_t filesApplied = 0;
    // Копия обязательна: ниже рабочая копия перечитывается, и итерация по
    // самому `stagedNow` стала бы обращением к освобождённой памяти.
    const std::vector<FileRow> stagedForLoop = stagedNow;
    for (const FileRow& staged : stagedForLoop) {
        const FileRow* existing = findFile(appliedNow, staged.name);
        // `DATASIZE` перенесённого файла — длина deflate-потока, который мы
        // записали: по ней платформа проверяет целостность файла (ADR-0202).
        const std::size_t writeSize = staged.stored.size();
        const std::u16string dataSize = numberText(writeSize);
        if (existing != nullptr && existing->stored == staged.stored &&
            existing->dataSize == staged.dataSize) {
            ++filesApplied;
            continue;  // файл не менялся: трогать строку незачем
        }
        if (existing != nullptr) {
            if (!replaceFileRow(editor, kConfigTable, *existing, staged.stored, writeSize,
                                error)) {
                return false;
            }
            // replaceFileRow обновляет рабочую копию: указатели перечитываем.
            if (!readFileRows(*editor.findTable(kConfigTable), appliedNow, error) ||
                !readFileRows(*editor.findTable(kStagedTable), stagedNow, error)) {
                return false;
            }
        } else {
            if (!appendFileRow(editor, kConfigTable, staged.name, staged.attributes, dataSize,
                               staged.partNo, staged.stored, error)) {
                return false;
            }
            if (!readFileRows(*editor.findTable(kConfigTable), appliedNow, error) ||
                !readFileRows(*editor.findTable(kStagedTable), stagedNow, error)) {
                return false;
            }
        }
        ++filesApplied;
    }
    // CONFIGSAVE очищается: платформа удаляет эти строки.
    std::vector<FileRow> afterMove;
    if (!readFileRows(*editor.findTable(kStagedTable), afterMove, error)) {
        return false;
    }
    for (auto it = afterMove.rbegin(); it != afterMove.rend(); ++it) {
        if (!editor.deleteRecord(kStagedTable, it->record, error)) {
            return false;
        }
    }
    if (result != nullptr) {
        result->filesApplied = filesApplied;
        result->attributesAdded = attributesAdded;
        result->attributesRemoved = attributesRemoved;
        result->catalogsAdded = catalogsAdded;
        result->tabularSectionsAdded = tabularSectionsAdded;
        result->tabularAttributesAdded = tabularAttributesAdded;
        result->tabularAttributesRemoved = tabularAttributesRemoved;
    }
    return true;
}

namespace {

/// uuid типа `CatalogRef.<Имя>` из заголовка текста справочника: список
/// `{57,<ObjectType>,<ObjectValue>,<RefType>,...}`, нужен третий uuid.
bool referenceTypeUuidOf(const std::u16string& catalogText, std::u16string* typeUuid) {
    cf::TextNode root;
    if (!cf::parseText(catalogText, root, nullptr) || root.children.size() < 2) {
        return false;
    }
    const cf::TextNode& header = root.children[1];
    if (!header.isList() || header.children.size() < 4) {
        return false;
    }
    const std::u16string uuid = header.children[3].scalar();
    if (uuid.empty()) {
        return false;
    }
    *typeUuid = uuid;
    return true;
}

/// Имя и uuid справочника по uuid его `CatalogRef`-типа.
bool catalogByReferenceType(const std::vector<FileRow>& rows, std::u16string_view typeUuid,
                            std::u16string* name, std::u16string* objectUuid) {
    for (const FileRow& row : rows) {
        if (row.name == kVersionsFile || row.name == kRootFile) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        std::u16string candidateType;
        if (!referenceTypeUuidOf(*text, &candidateType) || candidateType != typeUuid) {
            continue;
        }
        DescriptorSpans spans;
        if (locateDescriptor(*text, row.name, spans, nullptr)) {
            *name = spans.name;
            *objectUuid = row.name;
            return true;
        }
    }
    return false;
}

/// Разрешает имя справочника-цели в uuid объекта и uuid его `CatalogRef`-типа.
bool resolveCatalogReference(const std::vector<FileRow>& rows, std::u16string_view target,
                            std::u16string* objectUuid, std::u16string* typeUuid,
                            std::u16string* canonicalName, std::u16string* error) {
    const FileRow* row = nullptr;
    std::u16string text;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, v8::base::trim(target), &row, &text, &spans, error)) {
        return false;
    }
    if (!referenceTypeUuidOf(text, typeUuid)) {
        setError(error, u"Не удалось определить тип ссылки справочника «" + spans.name + u"»");
        return false;
    }
    *objectUuid = row->name;
    *canonicalName = spans.name;
    return true;
}

/// Цели ссылки из черновика: список `referenceNames` (составная) или одно
/// `referenceName` (возможно, с запятыми — для CLI).
std::vector<std::u16string> referenceTargetsOf(const CatalogAttributeDraft& draft) {
    if (!draft.referenceNames.empty()) {
        return draft.referenceNames;
    }
    std::vector<std::u16string> targets;
    std::size_t start = 0;
    while (start <= draft.referenceName.size()) {
        const std::size_t comma = draft.referenceName.find(u',', start);
        const std::u16string part = v8::base::trim(std::u16string_view(draft.referenceName)
                                                       .substr(start, comma == std::u16string::npos
                                                                           ? std::u16string::npos
                                                                           : comma - start));
        if (!part.empty()) {
            targets.push_back(part);
        }
        if (comma == std::u16string::npos) {
            break;
        }
        start = comma + 1;
    }
    return targets;
}

/// Разрешает все цели ссылки; у составной заполняет `referenceTypeUuids`,
/// `referenceNames` и текст типа, у одиночной — ещё и `referenceTable` позже.
bool resolveReferenceTargets(const std::vector<FileRow>& rows,
                             const std::vector<std::u16string>& targets,
                             AttributeResult* attribute, std::u16string* error) {
    if (targets.empty()) {
        setError(error, u"Для ссылочного реквизита укажите справочник");
        return false;
    }
    attribute->referenceTypeUuids.clear();
    attribute->referenceNames.clear();
    std::u16string typeText;
    for (const std::u16string& target : targets) {
        std::u16string objectUuid;
        std::u16string typeUuid;
        std::u16string canonical;
        if (!resolveCatalogReference(rows, target, &objectUuid, &typeUuid, &canonical, error)) {
            return false;
        }
        if (attribute->referenceTypeUuids.empty()) {
            attribute->referenceUuid = objectUuid;
            attribute->referenceTypeUuid = typeUuid;
        } else {
            typeText += u", ";
        }
        attribute->referenceTypeUuids.push_back(typeUuid);
        attribute->referenceNames.push_back(canonical);
        typeText += u"СправочникСсылка." + canonical;
    }
    attribute->typeText = typeText;
    return true;
}

}  // namespace

bool readCatalogAttributes(const std::filesystem::path& databasePath, std::u16string_view catalog,
                           std::vector<AttributeResult>* attributes, std::u16string* error) {
    attributes->clear();
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, v8::base::trim(catalog), &objectRow, &objectText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов справочника «" + spans.name + u"» не опознана");
        return false;
    }
    for (const ValueSpan& item : items) {
        AttributeResult attribute;
        if (parseAttributeItem(std::u16string_view(objectText).substr(item.start,
                                                                      item.end - item.start),
                               &attribute)) {
            if (attribute.kind == AttributeKind::Reference &&
                !attribute.referenceTypeUuid.empty()) {
                if (attribute.referenceTypeUuids.empty()) {
                    attribute.referenceTypeUuids.push_back(attribute.referenceTypeUuid);
                }
                std::u16string typeText;
                for (const std::u16string& typeUuid : attribute.referenceTypeUuids) {
                    std::u16string name;
                    std::u16string uuid;
                    if (!catalogByReferenceType(rows, typeUuid, &name, &uuid)) {
                        continue;
                    }
                    if (typeText.empty()) {
                        attribute.referenceUuid = uuid;
                    } else {
                        typeText += u", ";
                    }
                    typeText += u"СправочникСсылка." + name;
                }
                if (!typeText.empty()) {
                    attribute.typeText = typeText;
                }
            }
            attributes->push_back(std::move(attribute));
        }
    }
    return true;
}

namespace {

/// Список коллекции по её GUID: `{<guid>,<count>,<element>...}`.
bool findCollectionByGuid(std::u16string_view text, std::u16string_view guid, ValueSpan* list,
                          std::uint32_t* count, ValueSpan* countSpan = nullptr) {
    const std::u16string needle = u"{" + std::u16string(guid);
    const std::size_t open = text.find(needle);
    if (open == std::u16string_view::npos) {
        return false;
    }
    std::size_t i = open + 1;
    if (!skipValue(text, i)) {
        return false;
    }
    if (!skipSpaces(text, i) || text[i] != u',') {
        return false;
    }
    ++i;
    const std::optional<ValueSpan> number = nextValueSpan(text, i);
    if (!number.has_value()) {
        return false;
    }
    std::uint32_t parsed = 0;
    for (std::size_t k = number->start; k < number->end; ++k) {
        if (text[k] < u'0' || text[k] > u'9') {
            return false;
        }
        parsed = parsed * 10 + static_cast<std::uint32_t>(text[k] - u'0');
    }
    std::size_t end = open;
    if (!skipValue(text, end)) {
        return false;
    }
    list->start = open;
    list->end = end;
    *count = parsed;
    if (countSpan != nullptr) {
        *countSpan = *number;
    }
    return true;
}

bool collectCollectionItems(std::u16string_view text, std::u16string_view guid,
                            std::vector<ValueSpan>* items) {
    ValueSpan list;
    std::uint32_t count = 0;
    if (!findCollectionByGuid(text, guid, &list, &count)) {
        return false;
    }
    std::size_t i = list.start + 1;
    if (!skipValue(text, i) || !skipSpaces(text, i) || text[i] != u',') {
        return false;
    }
    ++i;
    if (!skipValue(text, i)) {  // число элементов
        return false;
    }
    for (std::uint32_t k = 0; k < count; ++k) {
        if (!skipSpaces(text, i) || text[i] != u',') {
            return false;
        }
        ++i;
        const std::optional<ValueSpan> span = nextValueSpan(text, i);
        if (!span.has_value()) {
            return false;
        }
        items->push_back(*span);
    }
    return true;
}

/// Ищет описание элемента: `{1,0,<uuid>},"Имя",{1,"ru","Синоним"},"Комментарий"`.
const cf::TextNode* findNamedDescriptor(const cf::TextNode& node, std::size_t depth) {
    if (depth > 8) {
        return nullptr;
    }
    if (node.isList() && node.children.size() >= 2 && node.children[0].scalar() == u"0") {
        const cf::TextNode& inner = node.children[1];
        if (inner.isList() && inner.children.size() >= 4 &&
            inner.children[0].scalar() == u"3") {
            const cf::TextNode& ids = inner.children[1];
            if (ids.isList() && ids.children.size() >= 3 &&
                ids.children[0].scalar() == u"1" && ids.children[1].scalar() == u"0") {
                return &node;
            }
        }
    }
    for (const cf::TextNode& child : node.children) {
        if (const cf::TextNode* found = findNamedDescriptor(child, depth + 1)) {
            return found;
        }
    }
    return nullptr;
}

void readNameSynonymComment(const cf::TextNode& descriptor, std::u16string* uuid,
                            std::u16string* name, std::u16string* synonym,
                            std::u16string* comment) {
    const cf::TextNode& inner = descriptor.children[1];
    const cf::TextNode& ids = inner.children[1];
    *uuid = ids.children[2].scalar();
    *name = inner.children[2].scalar();
    const cf::TextNode& synonymNode = inner.children[3];
    if (synonymNode.isList()) {
        for (const cf::TextNode& part : synonymNode.children) {
            if (part.isString() && part.value != u"ru") {
                *synonym = part.value;
            }
        }
    }
    if (inner.children.size() > 4) {
        *comment = inner.children[4].scalar();
    }
}

/// Описание реквизита табличной части: `{2,{...},"Pattern"...}` внутри
/// элемента `{8,{27,...}}` (раскладка отличается от реквизитов справочника).
const cf::TextNode* findAttributeDescriptor(const cf::TextNode& node, std::size_t depth) {
    if (depth > 8) {
        return nullptr;
    }
    if (node.isList() && node.children.size() >= 2 && node.children[0].scalar() == u"2") {
        const cf::TextNode& fields = node.children[1];
        if (fields.isList() && fields.children.size() >= 5 &&
            fields.children[1].isList() && fields.children[1].children.size() >= 3 &&
            fields.children[1].children[0].scalar() == u"1" &&
            fields.children[1].children[1].scalar() == u"0") {
            return &node;
        }
    }
    for (const cf::TextNode& child : node.children) {
        if (const cf::TextNode* found = findAttributeDescriptor(child, depth + 1)) {
            return found;
        }
    }
    return nullptr;
}

bool parseTabularAttribute(std::u16string_view item, AttributeResult* out) {
    cf::TextNode root;
    if (!cf::parseText(item, root, nullptr)) {
        return false;
    }
    const cf::TextNode* descriptor = findAttributeDescriptor(root, 0);
    if (descriptor == nullptr) {
        return false;
    }
    AttributeResult attribute;
    readNameSynonymComment(*descriptor, &attribute.uuid, &attribute.name,
                           &attribute.synonym, &attribute.comment);
    const cf::TextNode& pattern = descriptor->children[2];
    if (pattern.isList() && pattern.children.size() >= 2) {
        const cf::TextNode& type = pattern.children[1];
        const std::u16string kind =
            type.isList() && !type.children.empty() ? type.children[0].scalar()
                                                    : std::u16string();
        if (kind == u"N" && type.children.size() >= 3) {
            attribute.kind = AttributeKind::Number;
            attribute.digits = static_cast<std::uint32_t>(type.children[1].toInteger());
            attribute.fraction = static_cast<std::uint32_t>(type.children[2].toInteger());
            attribute.typeText = u"Число(" + numberText(attribute.digits) + u"." +
                                 numberText(attribute.fraction) + u")";
        } else if (kind == u"D") {
            attribute.kind = AttributeKind::Date;
            attribute.typeText = u"Дата";
        } else if (kind == u"B") {
            attribute.kind = AttributeKind::Boolean;
            attribute.typeText = u"Булево";
        } else if (kind == u"#") {
            attribute.kind = AttributeKind::Reference;
            for (std::size_t t = 1; t < pattern.children.size(); ++t) {
                const cf::TextNode& typeNode = pattern.children[t];
                if (typeNode.isList() && typeNode.children.size() >= 2 &&
                    typeNode.children[0].scalar() == u"#") {
                    attribute.referenceTypeUuids.push_back(typeNode.children[1].scalar());
                }
            }
            if (!attribute.referenceTypeUuids.empty()) {
                attribute.referenceTypeUuid = attribute.referenceTypeUuids.front();
            }
            attribute.typeText = u"СправочникСсылка";
        } else if (kind == u"S") {
            attribute.kind = AttributeKind::String;
            attribute.length = type.children.size() >= 2
                                   ? static_cast<std::uint32_t>(type.children[1].toInteger())
                                   : 0;
            attribute.typeText = u"Строка(" + numberText(attribute.length) + u")";
        } else {
            attribute.kind = AttributeKind::String;
            attribute.typeText = u"Ссылка";
        }
    }
    *out = std::move(attribute);
    return true;
}

/// `DBNames` из таблицы `PARAMS` читающей базы: `BINARYDATA` — deflate + UTF-8.
bool readDbNamesFromDatabase(const Database& database, std::u16string& text,
                             std::u16string* error) {
    const Table* table = database.findTable(u"PARAMS");
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы PARAMS");
        return false;
    }
    const std::optional<std::size_t> nameIndex = fieldIndex(*table, u"FILENAME");
    const std::optional<std::size_t> dataIndex = fieldIndex(*table, u"BINARYDATA");
    if (!nameIndex.has_value() || !dataIndex.has_value()) {
        setError(error, u"В PARAMS нет полей FILENAME и BINARYDATA");
        return false;
    }
    for (std::uint32_t record = 0; record < table->recordCount(); ++record) {
        v8::storage::Record row;
        if (!table->readRecord(record, row, error) || row.deleted) {
            continue;
        }
        if (row.values.size() <= *dataIndex || row.values[*nameIndex].text != u"DBNames") {
            continue;
        }
        std::vector<std::uint8_t> stored = row.values[*dataIndex].bytes;
        if (stored.empty() && !row.values[*dataIndex].blob.empty()) {
            if (!table->readBlob(row.values[*dataIndex].blob, stored, error)) {
                return false;
            }
        }
        // `DBNames` пишется платформой сжатым, а нашим применением —
        // без сжатия (ADR-0043): пробуем deflate, затем читаем как текст.
        std::optional<std::u16string> decoded = decodePayload(stored, nullptr);
        if (!decoded.has_value()) {
            decoded = cf::decodeText(stored);
        }
        if (!decoded.has_value()) {
            setError(error, u"Не удалось прочитать текст DBNames");
            return false;
        }
        text = *decoded;
        return true;
    }
    setError(error, u"В PARAMS нет записи DBNames");
    return false;
}

}  // namespace

namespace {

/// Реквизит табличной части: раскладка `{8,{27,{2,…}}}` отличается от
/// реквизита справочника (`{6,…}`) — взята из замера ADR-0044 байт в байт.
std::u16string buildTabularAttributeItem(const AttributeResult& attribute) {
    const std::u16string pattern = attributePattern(attribute.kind, attribute.length,
                                                    attribute.digits, attribute.fraction,
                                                    attributeTypeUuids(attribute));
    std::u16string item;
    item += u"{\r\n{8,\r\n{27,\r\n{2,\r\n{3,\r\n{1,0,";
    item += attribute.uuid;
    item += u"},";
    item += quoteString(attribute.name);
    item += u",\r\n";
    item += localizedList(attribute.synonym);
    item += u",";
    item += quoteString(attribute.comment);
    item += u",0,0,00000000-0000-0000-0000-000000000000,0},\r\n{\"Pattern\",\r\n";
    item += pattern;
    item += u"\r\n}\r\n},0,\r\n{0},\r\n{0},0,\"\",0,\r\n{\"U\"},\r\n{\"U\"},0,";
    item += u"00000000-0000-0000-0000-000000000000,2,0,\r\n{5006,0},\r\n{3,0,0},\r\n";
    item += u"{0,0},0,\r\n{0},\r\n{\"S\",\"\"},0,0,0},0,1,1},0}";
    return item;
}

/// Элемент табличной части. Карта свойств — минимальная (`{0},{0}`), как у
/// простых ТЧ платформы; четыре служебных uuid генерируются заново.
/// Заголовок элемента у видов разный: у справочника `{1,{11,…},0}`, у
/// документа `{2,{11,…},5}` (замеры ADR-0044, ADR-0116).
std::u16string buildTabularSectionItem(const TabularOwnerProfile& profile,
                                       const std::u16string& uuid, const std::u16string& name,
                                       const std::u16string& synonym,
                                       const std::u16string& comment,
                                       const std::vector<std::u16string>& attributes) {
    std::u16string item;
    item += u"{\r\n{";
    item += profile.itemHead;
    item += u",\r\n{11,";
    for (int i = 0; i < 4; ++i) {
        item += v8::base::Guid::generate().toString();
        item += u",";
    }
    item += u"\r\n{0,\r\n{3,\r\n{1,0,";
    item += uuid;
    item += u"},";
    item += quoteString(name);
    item += u",\r\n";
    item += localizedList(synonym);
    item += u",";
    item += quoteString(comment);
    item += u",0,0,00000000-0000-0000-0000-000000000000,0}\r\n},0,\r\n{0},\r\n{0}\r\n},";
    item += profile.itemTail;
    item += u"},1,";
    item += u"\r\n{" + std::u16string(kTabularAttributesCollection) + u"," +
            numberText(static_cast<std::uint32_t>(attributes.size())) + u",\r\n";
    for (std::size_t i = 0; i < attributes.size(); ++i) {
        if (i != 0) {
            item += u",\r\n";
        }
        item += attributes[i];
    }
    item += u"\r\n}\r\n}";
    return item;
}

}  // namespace

bool addTabularSection(DatabaseEditor& editor, const TabularSectionDraft& draft,
                       TabularSectionResult* result, std::u16string* error) {
    const std::u16string catalog = v8::base::trim(draft.catalog);
    const std::u16string name = v8::base::trim(draft.name);
    if (catalog.empty() || name.empty()) {
        setError(error, u"Не указаны справочник и имя табличной части");
        return false;
    }
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя табличной части: «" + name + u"»");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, catalog, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(objectText, kTabularSectionsCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"В тексте справочника «" + spans.name +
                            u"» нет коллекции табличных частей");
        return false;
    }

    // Имя ТЧ и имена реквизитов не должны повторяться.
    std::vector<ValueSpan> sectionItems;
    collectCollectionItems(objectText, kTabularSectionsCollection, &sectionItems);
    for (const ValueSpan& item : sectionItems) {
        TabularSectionResult existing;
        cf::TextNode root;
        if (!cf::parseText(std::u16string_view(objectText).substr(item.start,
                                                                 item.end - item.start),
                           root, nullptr)) {
            continue;
        }
        const cf::TextNode* descriptor = findNamedDescriptor(root, 0);
        if (descriptor == nullptr) {
            continue;
        }
        std::u16string existingUuid;
        std::u16string existingName;
        std::u16string existingSynonym;
        std::u16string existingComment;
        readNameSynonymComment(*descriptor, &existingUuid, &existingName, &existingSynonym,
                               &existingComment);
        if (v8::base::equalsIgnoreCase(existingName, name)) {
            setError(error, u"Табличная часть «" + name + u"» уже есть у справочника «" +
                                spans.name + u"»");
            return false;
        }
    }

    std::vector<std::u16string> attributeItems;
    std::vector<std::u16string> attributeNames;
    std::vector<std::u16string> attributeUuids;
    for (const CatalogAttributeDraft& attributeDraft : draft.attributes) {
        const std::u16string attributeName = v8::base::trim(attributeDraft.name);
        if (!isValidObjectName(attributeName)) {
            setError(error, u"Недопустимое имя реквизита ТЧ: «" + attributeName + u"»");
            return false;
        }
        if (isReservedTabularAttributeName(attributeName)) {
            setError(error, u"Имя «" + attributeName + u"» зарезервировано платформой");
            return false;
        }
        for (const std::u16string& existing : attributeNames) {
            if (v8::base::equalsIgnoreCase(existing, attributeName)) {
                setError(error, u"Реквизит «" + attributeName + u"» указан дважды");
                return false;
            }
        }
        attributeNames.push_back(attributeName);
        AttributeResult attribute;
        attribute.uuid = v8::base::Guid::generate().toString();
        attributeUuids.push_back(attribute.uuid);
        attribute.name = attributeName;
        attribute.synonym = v8::base::trim(attributeDraft.synonym);
        if (attribute.synonym.empty()) {
            attribute.synonym = attributeName;
        }
        attribute.comment = attributeDraft.comment;
        attribute.kind = attributeDraft.kind;
        attribute.length = attributeDraft.length;
        attribute.digits = attributeDraft.digits;
        attribute.fraction = attributeDraft.fraction;
        if (attribute.kind == AttributeKind::Reference) {
            if (!resolveReferenceTargets(rows, referenceTargetsOf(attributeDraft), &attribute,
                                         error)) {
                return false;
            }
        }
        attributeItems.push_back(buildTabularAttributeItem(attribute));
    }

    const std::u16string uuid = v8::base::Guid::generate().toString();
    const std::u16string item = buildTabularSectionItem(kCatalogTabularOwner, uuid, name,
                                                        v8::base::trim(draft.synonym),
                                                        draft.comment, attributeItems);

    std::u16string updated = objectText;
    if (count == 0) {
        const std::u16string replacement = u"{" +
                                           std::u16string(kTabularSectionsCollection) +
                                           u",1,\r\n" + item + u"}";
        updated.replace(list.start, list.end - list.start, replacement);
    } else {
        const std::u16string newCount = numberText(count + 1);
        const std::ptrdiff_t delta =
            static_cast<std::ptrdiff_t>(newCount.size()) -
            static_cast<std::ptrdiff_t>(countSpan.end - countSpan.start);
        updated.replace(countSpan.start, countSpan.end - countSpan.start, newCount);
        const std::size_t close = static_cast<std::size_t>(
            static_cast<std::ptrdiff_t>(list.end - 1) + delta);
        updated.insert(close, u",\r\n" + item);
    }

    const std::vector<std::uint8_t> payload = encodePayload(updated);
    if (!replaceFileRow(editor, kStagedTable, *objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    if (!bumpStagedVersions(editor, rows, objectRow->name, error)) {
        return false;
    }
    if (result != nullptr) {
        TabularSectionResult value;
        value.uuid = uuid;
        value.name = name;
        value.synonym = v8::base::trim(draft.synonym);
        value.comment = draft.comment;
        for (std::size_t i = 0; i < attributeNames.size(); ++i) {
            AttributeResult attribute;
            attribute.uuid = attributeUuids[i];
            attribute.name = attributeNames[i];
            value.attributes.push_back(attribute);
        }
        *result = std::move(value);
    }
    return true;
}

namespace {

/// Находит элемент табличной части по имени: возвращает его span в тексте
/// справочника и uuid.
/// Находит элемент табличной части по имени: возвращает его span в тексте
/// владельца и uuid.  Коллекция задаётся профилем: у справочника и документа
/// они разные (ADR-0044, ADR-0116).
bool findTabularSectionItem(const std::u16string& objectText,
                            const TabularOwnerProfile& profile, std::u16string_view sectionName,
                            ValueSpan* itemSpan, std::u16string* uuid,
                            std::u16string* error) {
    std::vector<ValueSpan> items;
    if (!collectCollectionItems(objectText, profile.collection, &items)) {
        setError(error, u"Коллекция табличных частей не опознана");
        return false;
    }
    for (const ValueSpan& item : items) {
        cf::TextNode root;
        if (!cf::parseText(std::u16string_view(objectText).substr(item.start,
                                                                 item.end - item.start),
                           root, nullptr)) {
            continue;
        }
        const cf::TextNode* descriptor = findNamedDescriptor(root, 0);
        if (descriptor == nullptr) {
            continue;
        }
        std::u16string candidateUuid;
        std::u16string candidateName;
        std::u16string candidateSynonym;
        std::u16string candidateComment;
        readNameSynonymComment(*descriptor, &candidateUuid, &candidateName, &candidateSynonym,
                               &candidateComment);
        if (v8::base::equalsIgnoreCase(candidateName, sectionName)) {
            *itemSpan = item;
            *uuid = candidateUuid;
            return true;
        }
    }
    setError(error, u"Табличная часть «" + std::u16string(sectionName) + u"» не найдена");
    return false;
}

/// Копия правила удаления из коллекции реквизитов справочника: элемент
/// уходит вместе с одной парой «,\r\n».
std::u16string eraseCollectionItem(std::u16string_view text, const ValueSpan& item,
                                   const ValueSpan& countSpan, std::uint32_t itemCount,
                                   std::size_t collectionEnd) {
    std::size_t start = item.start;
    std::size_t end = item.end;
    std::size_t after = end;
    while (after < text.size() &&
           (text[after] == u' ' || text[after] == u'\t' || text[after] == u'\r' ||
            text[after] == u'\n')) {
        ++after;
    }
    if (after < text.size() && text[after] == u',') {
        end = after + 1;
        while (end < text.size() &&
               (text[end] == u' ' || text[end] == u'\r' || text[end] == u'\n')) {
            ++end;
        }
    } else {
        std::size_t before = start;
        while (before > 0 && (text[before - 1] == u' ' || text[before - 1] == u'\t' ||
                              text[before - 1] == u'\r' || text[before - 1] == u'\n')) {
            --before;
        }
        if (before > 0 && text[before - 1] == u',') {
            start = before - 1;
        }
    }
    std::u16string updated(text);
    const std::size_t erased = end - start;
    const std::size_t oldCountLength = countSpan.end - countSpan.start;
    updated.erase(start, end - start);
    const std::u16string newCount = numberText(itemCount > 0 ? itemCount - 1 : 0);
    updated.replace(countSpan.start, oldCountLength, newCount);
    if (itemCount <= 1) {
        const std::size_t close =
            collectionEnd - 1 - erased + (newCount.size() - oldCountLength);
        std::size_t before = close;
        while (before > 0 && (updated[before - 1] == u' ' || updated[before - 1] == u'\r' ||
                              updated[before - 1] == u'\n')) {
            --before;
        }
        if (before > 0 && updated[before - 1] == u',') {
            updated.erase(before - 1, 1);
        }
    }
    return updated;
}

/// Записывает обновлённый текст справочника в неприменённую конфигурацию.
bool replaceCatalogText(DatabaseEditor& editor, const std::vector<FileRow>& rows,
                        const FileRow& objectRow, const std::u16string& text,
                        std::u16string* error) {
    const std::vector<std::uint8_t> payload = encodePayload(text);
    if (!replaceFileRow(editor, kStagedTable, objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    return bumpStagedVersions(editor, rows, objectRow.name, error);
}

}  // namespace

bool removeTabularSection(DatabaseEditor& editor, std::u16string_view catalog,
                          std::u16string_view section, std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, v8::base::trim(catalog), &objectRow, &objectText, &spans,
                         error)) {
        return false;
    }
    ValueSpan sectionSpan;
    std::u16string sectionUuid;
    if (!findTabularSectionItem(objectText, kCatalogTabularOwner, v8::base::trim(section),
                                &sectionSpan, &sectionUuid, error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(objectText, kTabularSectionsCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"Коллекция табличных частей не опознана");
        return false;
    }
    const std::u16string updated =
        eraseCollectionItem(objectText, sectionSpan, countSpan, count, list.end);
    return replaceCatalogText(editor, rows, *objectRow, updated, error);
}

bool addTabularSectionAttribute(DatabaseEditor& editor, std::u16string_view catalog,
                                std::u16string_view section,
                                const CatalogAttributeDraft& draft, AttributeResult* result,
                                std::u16string* error) {
    const std::u16string attributeName = v8::base::trim(draft.name);
    if (!isValidObjectName(attributeName)) {
        setError(error, u"Недопустимое имя реквизита ТЧ: «" + attributeName + u"»");
        return false;
    }
    if (isReservedTabularAttributeName(attributeName)) {
        setError(error, u"Имя «" + attributeName + u"» зарезервировано платформой");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, v8::base::trim(catalog), &objectRow, &objectText, &spans,
                         error)) {
        return false;
    }
    ValueSpan sectionSpan;
    std::u16string sectionUuid;
    if (!findTabularSectionItem(objectText, kCatalogTabularOwner, v8::base::trim(section),
                                &sectionSpan, &sectionUuid, error)) {
        return false;
    }
    const std::u16string sectionText =
        objectText.substr(sectionSpan.start, sectionSpan.end - sectionSpan.start);
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(sectionText, kTabularAttributesCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"В табличной части «" + std::u16string(section) +
                            u"» нет коллекции реквизитов");
        return false;
    }
    std::vector<ValueSpan> items;
    collectCollectionItems(sectionText, kTabularAttributesCollection, &items);
    for (const ValueSpan& item : items) {
        AttributeResult candidate;
        if (parseTabularAttribute(
                std::u16string_view(sectionText).substr(item.start, item.end - item.start),
                &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, attributeName)) {
            setError(error, u"Реквизит «" + attributeName + u"» уже есть в табличной части «" +
                                std::u16string(section) + u"»");
            return false;
        }
    }
    AttributeResult attribute;
    attribute.uuid = v8::base::Guid::generate().toString();
    attribute.name = attributeName;
    attribute.synonym = v8::base::trim(draft.synonym);
    if (attribute.synonym.empty()) {
        attribute.synonym = attributeName;
    }
    attribute.comment = draft.comment;
    attribute.kind = draft.kind;
    attribute.length = draft.length;
    attribute.digits = draft.digits;
    attribute.fraction = draft.fraction;
    attribute.typeText = attributeTypeText(attribute.kind, attribute.length, attribute.digits,
                                           attribute.fraction);
    if (attribute.kind == AttributeKind::Reference) {
        if (!resolveReferenceTargets(rows, referenceTargetsOf(draft), &attribute, error)) {
            return false;
        }
    }
    const std::u16string item = buildTabularAttributeItem(attribute);

    std::u16string updated = sectionText;
    if (count == 0) {
        const std::u16string replacement = u"{" +
                                           std::u16string(kTabularAttributesCollection) +
                                           u",1,\r\n" + item + u"}";
        updated.replace(list.start, list.end - list.start, replacement);
    } else {
        const std::u16string newCount = numberText(count + 1);
        const std::ptrdiff_t delta =
            static_cast<std::ptrdiff_t>(newCount.size()) -
            static_cast<std::ptrdiff_t>(countSpan.end - countSpan.start);
        updated.replace(countSpan.start, countSpan.end - countSpan.start, newCount);
        const std::size_t close = static_cast<std::size_t>(
            static_cast<std::ptrdiff_t>(list.end - 1) + delta);
        updated.insert(close, u",\r\n" + item);
    }
    std::u16string object = objectText;
    object.replace(sectionSpan.start, sectionSpan.end - sectionSpan.start, updated);
    if (!replaceCatalogText(editor, rows, *objectRow, object, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(attribute);
    }
    return true;
}

bool removeTabularSectionAttribute(DatabaseEditor& editor, std::u16string_view catalog,
                                   std::u16string_view section,
                                   std::u16string_view attributeName, std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, v8::base::trim(catalog), &objectRow, &objectText, &spans,
                         error)) {
        return false;
    }
    ValueSpan sectionSpan;
    std::u16string sectionUuid;
    if (!findTabularSectionItem(objectText, kCatalogTabularOwner, v8::base::trim(section),
                                &sectionSpan, &sectionUuid, error)) {
        return false;
    }
    const std::u16string sectionText =
        objectText.substr(sectionSpan.start, sectionSpan.end - sectionSpan.start);
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findCollectionByGuid(sectionText, kTabularAttributesCollection, &list, &count,
                              &countSpan)) {
        setError(error, u"В табличной части «" + std::u16string(section) +
                            u"» нет коллекции реквизитов");
        return false;
    }
    std::vector<ValueSpan> items;
    collectCollectionItems(sectionText, kTabularAttributesCollection, &items);
    std::optional<ValueSpan> found;
    for (const ValueSpan& item : items) {
        AttributeResult candidate;
        if (parseTabularAttribute(
                std::u16string_view(sectionText).substr(item.start, item.end - item.start),
                &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, attributeName)) {
            found = item;
            break;
        }
    }
    if (!found.has_value()) {
        setError(error, u"В табличной части «" + std::u16string(section) + u"» нет реквизита «" +
                            std::u16string(attributeName) + u"»");
        return false;
    }
    std::u16string updated = eraseCollectionItem(sectionText, *found, countSpan, count, list.end);
    std::u16string object = objectText;
    object.replace(sectionSpan.start, sectionSpan.end - sectionSpan.start, updated);
    return replaceCatalogText(editor, rows, *objectRow, object, error);
}

bool updateTabularSectionAttribute(DatabaseEditor& editor, std::u16string_view catalog,
                                   std::u16string_view section,
                                   const CatalogAttributeUpdate& update,
                                   AttributeResult* result, std::u16string* error) {
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, v8::base::trim(catalog), &objectRow, &objectText, &spans,
                         error)) {
        return false;
    }
    ValueSpan sectionSpan;
    std::u16string sectionUuid;
    if (!findTabularSectionItem(objectText, kCatalogTabularOwner, v8::base::trim(section),
                                &sectionSpan, &sectionUuid, error)) {
        return false;
    }
    const std::u16string sectionText =
        objectText.substr(sectionSpan.start, sectionSpan.end - sectionSpan.start);
    std::vector<ValueSpan> items;
    if (!collectCollectionItems(sectionText, kTabularAttributesCollection, &items)) {
        setError(error, u"В табличной части «" + std::u16string(section) +
                            u"» нет коллекции реквизитов");
        return false;
    }
    AttributeResult current;
    ValueSpan itemSpan;
    bool found = false;
    for (const ValueSpan& item : items) {
        AttributeResult candidate;
        if (parseTabularAttribute(
                std::u16string_view(sectionText).substr(item.start, item.end - item.start),
                &candidate) &&
            v8::base::equalsIgnoreCase(candidate.name, update.name)) {
            current = candidate;
            itemSpan = item;
            found = true;
            break;
        }
    }
    if (!found) {
        setError(error, u"В табличной части «" + std::u16string(section) + u"» нет реквизита «" +
                            v8::base::trim(update.name) + u"»");
        return false;
    }
    AttributeResult next = current;
    if (update.newName.has_value()) {
        const std::u16string newName = v8::base::trim(*update.newName);
        if (!isValidObjectName(newName)) {
            setError(error, u"Недопустимое имя реквизита: «" + newName + u"»");
            return false;
        }
        if (isReservedTabularAttributeName(newName)) {
            setError(error, u"Имя «" + newName + u"» зарезервировано платформой");
            return false;
        }
        for (const ValueSpan& other : items) {
            if (other.start == itemSpan.start) {
                continue;
            }
            AttributeResult candidate;
            if (parseTabularAttribute(
                    std::u16string_view(sectionText)
                        .substr(other.start, other.end - other.start),
                    &candidate) &&
                v8::base::equalsIgnoreCase(candidate.name, newName)) {
                setError(error, u"Реквизит «" + newName + u"» уже есть в табличной части «" +
                                    std::u16string(section) + u"»");
                return false;
            }
        }
        next.name = newName;
    }
    if (update.synonym.has_value()) {
        next.synonym = *update.synonym;
    }
    if (update.comment.has_value()) {
        next.comment = *update.comment;
    }
    if (update.kind.has_value()) {
        next.kind = *update.kind;
    }
    if (update.length.has_value()) {
        next.length = *update.length;
    }
    if (update.digits.has_value()) {
        next.digits = *update.digits;
    }
    if (update.fraction.has_value()) {
        next.fraction = *update.fraction;
    }

    const std::u16string_view itemText = std::u16string_view(sectionText).substr(
        itemSpan.start, itemSpan.end - itemSpan.start);
    std::vector<std::pair<std::size_t, std::pair<std::size_t, std::u16string>>> replacements;
    std::size_t i = itemText.find(u"{1,0,");
    if (i != std::u16string_view::npos) {
        if (!skipValue(itemText, i)) {
            setError(error, u"Не удалось разобрать реквизит «" + current.name + u"»");
            return false;
        }
        std::size_t cursor = i;
        if (!skipComma(itemText, cursor)) {
            setError(error, u"Не удалось разобрать имя реквизита «" + current.name + u"»");
            return false;
        }
        const std::optional<ValueSpan> nameSpan = nextValueSpan(itemText, cursor);
        if (!nameSpan.has_value()) {
            setError(error, u"Не удалось разобрать имя реквизита «" + current.name + u"»");
            return false;
        }
        std::size_t afterName = nameSpan->end;
        if (!skipComma(itemText, afterName)) {
            setError(error, u"Не удалось разобрать синоним реквизита «" + current.name + u"»");
            return false;
        }
        const std::optional<ValueSpan> synonymSpan = nextValueSpan(itemText, afterName);
        if (!synonymSpan.has_value()) {
            setError(error, u"Не удалось разобрать синоним реквизита «" + current.name + u"»");
            return false;
        }
        std::size_t afterSynonym = synonymSpan->end;
        if (!skipComma(itemText, afterSynonym)) {
            setError(error, u"Не удалось разобрать комментарий реквизита «" + current.name + u"»");
            return false;
        }
        const std::optional<ValueSpan> commentSpan = nextValueSpan(itemText, afterSynonym);
        if (!commentSpan.has_value()) {
            setError(error, u"Не удалось разобрать комментарий реквизита «" + current.name + u"»");
            return false;
        }
        if (update.newName.has_value()) {
            replacements.push_back({nameSpan->start, {nameSpan->end - nameSpan->start,
                                                      quoteString(next.name)}});
        }
        if (update.synonym.has_value()) {
            replacements.push_back({synonymSpan->start, {synonymSpan->end - synonymSpan->start,
                                                         localizedList(next.synonym)}});
        }
        if (update.comment.has_value()) {
            replacements.push_back({commentSpan->start, {commentSpan->end - commentSpan->start,
                                                         quoteString(next.comment)}});
        }
    }
    if (next.kind == AttributeKind::Reference && next.referenceTypeUuid.empty()) {
        if (!update.referenceName.has_value() || update.referenceName->empty()) {
            setError(error, u"Для ссылочного реквизита укажите справочник");
            return false;
        }
        std::u16string canonical;
        if (!resolveCatalogReference(rows, *update.referenceName, &next.referenceUuid,
                                     &next.referenceTypeUuid, &canonical, error)) {
            return false;
        }
        next.typeText = u"СправочникСсылка." + canonical;
    }
    if (update.kind.has_value() || update.length.has_value() || update.digits.has_value() ||
        update.fraction.has_value()) {
        const std::size_t pattern = itemText.find(u"{\"Pattern\",");
        if (pattern == std::u16string_view::npos) {
            setError(error, u"Не удалось разобрать тип реквизита «" + current.name + u"»");
            return false;
        }
        std::size_t cursor = pattern + 1;
        if (!skipValue(itemText, cursor) || !skipSpaces(itemText, cursor) ||
            itemText[cursor] != u',') {
            setError(error, u"Не удалось разобрать тип реквизита «" + current.name + u"»");
            return false;
        }
        ++cursor;
        const std::optional<ValueSpan> typeSpan = nextValueSpan(itemText, cursor);
        if (!typeSpan.has_value()) {
            setError(error, u"Не удалось разобрать тип реквизита «" + current.name + u"»");
            return false;
        }
        replacements.push_back({typeSpan->start,
                                {typeSpan->end - typeSpan->start,
                                 attributePattern(next.kind, next.length, next.digits,
                                                  next.fraction, attributeTypeUuids(next))}});
    }
    std::sort(replacements.begin(), replacements.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first > rhs.first; });
    std::u16string updatedItem(itemText);
    for (const auto& [offset, change] : replacements) {
        updatedItem.replace(offset, change.first, change.second);
    }
    std::u16string updated = sectionText;
    updated.replace(itemSpan.start, itemSpan.end - itemSpan.start, updatedItem);
    std::u16string object = objectText;
    object.replace(sectionSpan.start, sectionSpan.end - sectionSpan.start, updated);
    if (!replaceCatalogText(editor, rows, *objectRow, object, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(next);
    }
    return true;
}

/// Разбор табличных частей по профилю владельца: одна и та же раскладка
/// элемента у справочника и документа, разные — коллекция и имя таблицы
/// (ADR-0044, ADR-0116).
bool parseTabularSectionsWith(std::u16string_view objectText, std::u16string_view objectUuid,
                              std::u16string_view dbNamesText,
                              const TabularOwnerProfile& profile,
                              std::vector<TabularSectionResult>* sections,
                              std::u16string* error) {
    sections->clear();
    const std::vector<DbNameEntry> names = parseDbNameEntries(std::u16string(dbNamesText));
    std::uint32_t ownerTableNumber = 0;
    for (const DbNameEntry& entry : names) {
        if (entry.kind == profile.dbKind && entry.guid == std::u16string(objectUuid)) {
            ownerTableNumber = entry.number;
            break;
        }
    }
    if (ownerTableNumber == 0) {
        setError(error, u"В DBNames нет таблицы " + profile.title);
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectCollectionItems(objectText, profile.collection, &items)) {
        return true;  // табличных частей нет — это не ошибка
    }
    for (const ValueSpan& item : items) {
        const std::u16string_view itemText = objectText.substr(item.start, item.end - item.start);
        cf::TextNode root;
        if (!cf::parseText(itemText, root, nullptr)) {
            continue;
        }
        const cf::TextNode* descriptor = findNamedDescriptor(root, 0);
        if (descriptor == nullptr) {
            continue;
        }
        TabularSectionResult section;
        readNameSynonymComment(*descriptor, &section.uuid, &section.name, &section.synonym,
                               &section.comment);
        for (const DbNameEntry& entry : names) {
            if (entry.kind == u"VT" && entry.guid == section.uuid) {
                section.tableNumber = entry.number;
                break;
            }
        }
        if (section.tableNumber != 0) {
            section.tableName = profile.tablePrefix + numberText(ownerTableNumber) + u"_VT" +
                                numberText(section.tableNumber);
        }
        std::vector<ValueSpan> attributeItems;
        if (collectCollectionItems(itemText, kTabularAttributesCollection, &attributeItems)) {
            for (const ValueSpan& attributeItem : attributeItems) {
                AttributeResult attribute;
                if (parseTabularAttribute(
                        itemText.substr(attributeItem.start,
                                        attributeItem.end - attributeItem.start),
                        &attribute)) {
                    section.attributes.push_back(std::move(attribute));
                }
            }
        }
        sections->push_back(std::move(section));
    }
    return true;
}

bool parseTabularSectionsText(std::u16string_view catalogText, std::u16string_view catalogUuid,
                             std::u16string_view dbNamesText,
                             std::vector<TabularSectionResult>* sections,
                             std::u16string* error) {
    return parseTabularSectionsWith(catalogText, catalogUuid, dbNamesText, kCatalogTabularOwner,
                                    sections, error);
}

bool readCatalogTabularSections(const std::filesystem::path& databasePath,
                                std::u16string_view catalog,
                                std::vector<TabularSectionResult>* sections,
                                std::u16string* error) {
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, v8::base::trim(catalog), &objectRow, &objectText, &spans, error)) {
        return false;
    }
    std::u16string dbNamesText;
    if (!readDbNamesFromDatabase(*database, dbNamesText, error)) {
        return false;
    }
    if (!parseTabularSectionsText(objectText, objectRow->name, dbNamesText, sections, error)) {
        return false;
    }
    for (TabularSectionResult& section : *sections) {
        for (AttributeResult& attribute : section.attributes) {
            if (attribute.kind != AttributeKind::Reference ||
                attribute.referenceTypeUuid.empty()) {
                continue;
            }
            if (attribute.referenceTypeUuids.empty()) {
                attribute.referenceTypeUuids.push_back(attribute.referenceTypeUuid);
            }
            std::u16string typeText;
            for (const std::u16string& typeUuid : attribute.referenceTypeUuids) {
                std::u16string name;
                std::u16string uuid;
                if (!catalogByReferenceType(rows, typeUuid, &name, &uuid)) {
                    continue;
                }
                if (typeText.empty()) {
                    attribute.referenceUuid = uuid;
                } else {
                    typeText += u", ";
                }
                typeText += u"СправочникСсылка." + name;
            }
            if (!typeText.empty()) {
                attribute.typeText = typeText;
            }
        }
    }
    return true;
}

bool addCatalogAttribute(DatabaseEditor& editor, const CatalogAttributeDraft& draft,
                         AttributeResult* result, std::u16string* error) {
    const std::u16string catalog = v8::base::trim(draft.catalog);
    const std::u16string name = v8::base::trim(draft.name);
    if (catalog.empty()) {
        setError(error, u"Не указано имя справочника");
        return false;
    }
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя реквизита: «" + name + u"»");
        return false;
    }
    if (isReservedCatalogAttributeName(name)) {
        setError(error, u"Имя «" + name + u"» зарезервировано платформой");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, catalog, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    ValueSpan list;
    std::uint32_t count = 0;
    ValueSpan countSpan;
    if (!findAttributeCollection(objectText, &list, &count, &countSpan)) {
        setError(error, u"В тексте справочника «" + spans.name + u"» нет коллекции реквизитов");
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов справочника «" + spans.name + u"» не опознана");
        return false;
    }
    for (const ValueSpan& item : items) {
        AttributeResult existing;
        if (parseAttributeItem(std::u16string_view(objectText).substr(item.start,
                                                                      item.end - item.start),
                               &existing) &&
            v8::base::equalsIgnoreCase(existing.name, name)) {
            setError(error, u"Реквизит «" + name + u"» уже есть у справочника «" + spans.name + u"»");
            return false;
        }
    }

    AttributeResult attribute;
    attribute.uuid = v8::base::Guid::generate().toString();
    attribute.name = name;
    attribute.synonym = v8::base::trim(draft.synonym);
    attribute.comment = draft.comment;
    attribute.kind = draft.kind;
    attribute.length = draft.length;
    attribute.digits = draft.digits;
    attribute.fraction = draft.fraction;
    attribute.typeText = attributeTypeText(attribute.kind, attribute.length, attribute.digits,
                                           attribute.fraction);
    if (attribute.kind == AttributeKind::Reference) {
        if (!resolveReferenceTargets(rows, referenceTargetsOf(draft), &attribute, error)) {
            return false;
        }
    }
    const std::u16string item = buildAttributeItem(attribute);

    std::u16string updated = objectText;
    if (count == 0) {
        const std::u16string replacement =
            u"{" + std::u16string(kAttributesCollection) + u",1,\r\n" + item + u"}";
        updated.replace(list.start, list.end - list.start, replacement);
    } else {
        const std::u16string newCount = numberText(count + 1);
        const std::ptrdiff_t delta =
            static_cast<std::ptrdiff_t>(newCount.size()) -
            static_cast<std::ptrdiff_t>(countSpan.end - countSpan.start);
        updated.replace(countSpan.start, countSpan.end - countSpan.start, newCount);
        // skipValue возвращает позицию за закрывающей скобкой: элемент
        // вставляется перед ней.
        const std::size_t close = static_cast<std::size_t>(
            static_cast<std::ptrdiff_t>(list.end - 1) + delta);
        updated.insert(close, u",\r\n" + item);
    }

    const std::vector<std::uint8_t> payload = encodePayload(updated);
    if (!replaceFileRow(editor, kStagedTable, *objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    if (!bumpStagedVersions(editor, rows, objectRow->name, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(attribute);
    }
    return true;
}

bool updateCatalogAttribute(DatabaseEditor& editor, const CatalogAttributeUpdate& update,
                            AttributeResult* result, std::u16string* error) {
    const std::u16string catalog = v8::base::trim(update.catalog);
    const std::u16string name = v8::base::trim(update.name);
    if (catalog.empty() || name.empty()) {
        setError(error, u"Не указаны справочник и имя реквизита");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, catalog, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов справочника «" + spans.name + u"» не опознана");
        return false;
    }

    AttributeResult current;
    ValueSpan itemSpan;
    bool found = false;
    for (const ValueSpan& item : items) {
        AttributeResult candidate;
        if (!parseAttributeItem(std::u16string_view(objectText).substr(item.start,
                                                                      item.end - item.start),
                                &candidate)) {
            continue;
        }
        if (v8::base::equalsIgnoreCase(candidate.name, name)) {
            current = candidate;
            itemSpan = item;
            found = true;
            break;
        }
    }
    if (!found) {
        setError(error, u"У справочника «" + spans.name + u"» нет реквизита «" + name + u"»");
        return false;
    }

    AttributeResult next = current;
    if (update.newName.has_value()) {
        const std::u16string newName = v8::base::trim(*update.newName);
        if (!isValidObjectName(newName)) {
            setError(error, u"Недопустимое имя реквизита: «" + newName + u"»");
            return false;
        }
        if (isReservedCatalogAttributeName(newName)) {
            setError(error, u"Имя «" + newName + u"» зарезервировано платформой");
            return false;
        }
        for (const ValueSpan& other : items) {
            AttributeResult candidate;
            if (other.start == itemSpan.start) {
                continue;
            }
            if (parseAttributeItem(std::u16string_view(objectText).substr(other.start,
                                                                          other.end - other.start),
                                   &candidate) &&
                v8::base::equalsIgnoreCase(candidate.name, newName)) {
                setError(error, u"Реквизит «" + newName + u"» уже есть у справочника «" +
                                    spans.name + u"»");
                return false;
            }
        }
        next.name = newName;
    }
    if (update.synonym.has_value()) {
        next.synonym = *update.synonym;
    }
    if (update.comment.has_value()) {
        next.comment = *update.comment;
    }
    if (update.kind.has_value()) {
        next.kind = *update.kind;
    }
    if (update.length.has_value()) {
        next.length = *update.length;
    }
    if (update.digits.has_value()) {
        next.digits = *update.digits;
    }
    if (update.fraction.has_value()) {
        next.fraction = *update.fraction;
    }
    next.typeText = attributeTypeText(next.kind, next.length, next.digits, next.fraction);

    // Правки идут по одному элементу коллекции: имя, синоним, комментарий и
    // тип лежат в предсказуемых местах (замер ADR-0041).
    const std::u16string_view itemText = std::u16string_view(objectText).substr(
        itemSpan.start, itemSpan.end - itemSpan.start);
    std::vector<std::pair<std::size_t, std::pair<std::size_t, std::u16string>>> replacements;
    std::size_t i = itemText.find(u"{1,0,");
    if (i != std::u16string_view::npos) {
        if (!skipValue(itemText, i)) {
            setError(error, u"Не удалось разобрать реквизит «" + current.name + u"»");
            return false;
        }
        std::size_t cursor = i;
        if (!skipComma(itemText, cursor)) {
            setError(error, u"Не удалось разобрать имя реквизита «" + current.name + u"»");
            return false;
        }
        const std::optional<ValueSpan> nameSpan = nextValueSpan(itemText, cursor);
        if (!nameSpan.has_value()) {
            setError(error, u"Не удалось разобрать имя реквизита «" + current.name + u"»");
            return false;
        }
        std::size_t afterName = nameSpan->end;
        if (!skipComma(itemText, afterName)) {
            setError(error, u"Не удалось разобрать синоним реквизита «" + current.name + u"»");
            return false;
        }
        const std::optional<ValueSpan> synonymSpan = nextValueSpan(itemText, afterName);
        if (!synonymSpan.has_value()) {
            setError(error, u"Не удалось разобрать синоним реквизита «" + current.name + u"»");
            return false;
        }
        std::size_t afterSynonym = synonymSpan->end;
        if (!skipComma(itemText, afterSynonym)) {
            setError(error, u"Не удалось разобрать комментарий реквизита «" + current.name + u"»");
            return false;
        }
        const std::optional<ValueSpan> commentSpan = nextValueSpan(itemText, afterSynonym);
        if (!commentSpan.has_value()) {
            setError(error, u"Не удалось разобрать комментарий реквизита «" + current.name + u"»");
            return false;
        }
        if (update.newName.has_value()) {
            replacements.push_back({nameSpan->start, {nameSpan->end - nameSpan->start,
                                                      quoteString(next.name)}});
        }
        if (update.synonym.has_value()) {
            replacements.push_back({synonymSpan->start, {synonymSpan->end - synonymSpan->start,
                                                         localizedList(next.synonym)}});
        }
        if (update.comment.has_value()) {
            replacements.push_back({commentSpan->start, {commentSpan->end - commentSpan->start,
                                                         quoteString(next.comment)}});
        }
    }
    if (next.kind == AttributeKind::Reference && next.referenceTypeUuid.empty()) {
        if (!update.referenceName.has_value() || update.referenceName->empty()) {
            setError(error, u"Для ссылочного реквизита укажите справочник");
            return false;
        }
        std::u16string canonical;
        if (!resolveCatalogReference(rows, *update.referenceName, &next.referenceUuid,
                                     &next.referenceTypeUuid, &canonical, error)) {
            return false;
        }
        next.typeText = u"СправочникСсылка." + canonical;
    }
    if (update.kind.has_value() || update.length.has_value() || update.digits.has_value() ||
        update.fraction.has_value()) {
        const std::size_t pattern = itemText.find(u"{\"Pattern\",");
        if (pattern == std::u16string_view::npos) {
            setError(error, u"Не удалось разобрать тип реквизита «" + current.name + u"»");
            return false;
        }
        std::size_t cursor = pattern + 1;
        if (!skipValue(itemText, cursor) || !skipSpaces(itemText, cursor) ||
            itemText[cursor] != u',') {
            setError(error, u"Не удалось разобрать тип реквизита «" + current.name + u"»");
            return false;
        }
        ++cursor;
        const std::optional<ValueSpan> typeSpan = nextValueSpan(itemText, cursor);
        if (!typeSpan.has_value()) {
            setError(error, u"Не удалось разобрать тип реквизита «" + current.name + u"»");
            return false;
        }
        replacements.push_back({typeSpan->start,
                                {typeSpan->end - typeSpan->start,
                                 attributePattern(next.kind, next.length, next.digits,
                                                  next.fraction, attributeTypeUuids(next))}});
    }

    std::sort(replacements.begin(), replacements.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first > rhs.first; });
    std::u16string updated = objectText;
    for (const auto& [offset, change] : replacements) {
        updated.replace(itemSpan.start + offset, change.first, change.second);
    }

    const std::vector<std::uint8_t> payload = encodePayload(updated);
    if (!replaceFileRow(editor, kStagedTable, *objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    if (!bumpStagedVersions(editor, rows, objectRow->name, error)) {
        return false;
    }
    if (result != nullptr) {
        *result = std::move(next);
    }
    return true;
}

bool removeCatalogAttribute(DatabaseEditor& editor, std::u16string_view catalogName,
                            std::u16string_view attributeName, std::u16string* error) {
    const std::u16string catalog = v8::base::trim(catalogName);
    const std::u16string name = v8::base::trim(attributeName);
    if (catalog.empty() || name.empty()) {
        setError(error, u"Не указаны справочник и имя реквизита");
        return false;
    }
    std::vector<FileRow> rows;
    if (!ensureStagedRows(editor, &rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, catalog, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    std::vector<ValueSpan> items;
    if (!collectAttributeItems(objectText, &items)) {
        setError(error, u"Коллекция реквизитов справочника «" + spans.name + u"» не опознана");
        return false;
    }
    ValueSpan collection;
    std::uint32_t itemCount = 0;
    ValueSpan countSpan;
    if (!findAttributeCollection(objectText, &collection, &itemCount, &countSpan)) {
        setError(error, u"Коллекция реквизитов справочника «" + spans.name + u"» не опознана");
        return false;
    }
    std::optional<ValueSpan> found;
    for (const ValueSpan& item : items) {
        AttributeResult candidate;
        if (!parseAttributeItem(std::u16string_view(objectText).substr(item.start,
                                                                      item.end - item.start),
                                &candidate)) {
            continue;
        }
        if (v8::base::equalsIgnoreCase(candidate.name, name)) {
            found = item;
            break;
        }
    }
    if (!found.has_value()) {
        setError(error, u"У справочника «" + spans.name + u"» нет реквизита «" + name + u"»");
        return false;
    }

    // Элемент коллекции удаляется вместе с одним разделителем: платформа
    // оставляет между оставшимися реквизитами ту же пару «,\r\n».
    std::size_t start = found->start;
    std::size_t end = found->end;
    std::size_t after = end;
    while (after < objectText.size() &&
           (objectText[after] == u' ' || objectText[after] == u'\t' || objectText[after] == u'\r' ||
            objectText[after] == u'\n')) {
        ++after;
    }
    if (after < objectText.size() && objectText[after] == u',') {
        end = after + 1;
        while (end < objectText.size() &&
               (objectText[end] == u' ' || objectText[end] == u'\r' || objectText[end] == u'\n')) {
            ++end;
        }
    } else {
        std::size_t before = start;
        while (before > 0 && (objectText[before - 1] == u' ' || objectText[before - 1] == u'\t' ||
                              objectText[before - 1] == u'\r' || objectText[before - 1] == u'\n')) {
            --before;
        }
        if (before > 0 && objectText[before - 1] == u',') {
            start = before - 1;
        }
    }
    std::u16string updated = objectText;
    const std::size_t erased = end - start;
    const std::size_t oldCountLength = countSpan.end - countSpan.start;
    updated.erase(start, end - start);
    // Счётчик коллекции уменьшается, иначе парсер платформы увидит лишний
    // разделитель и не откроет конфигурацию.
    const std::u16string newCount = numberText(itemCount > 0 ? itemCount - 1 : 0);
    updated.replace(countSpan.start, oldCountLength, newCount);
    if (itemCount <= 1) {
        // Последний элемент: между счётчиком и закрывающей скобкой не должно
        // остаться запятой.
        const std::size_t close = collection.end - 1 - erased + (newCount.size() - oldCountLength);
        std::size_t before = close;
        while (before > 0 && (updated[before - 1] == u' ' || updated[before - 1] == u'\r' ||
                              updated[before - 1] == u'\n')) {
            --before;
        }
        if (before > 0 && updated[before - 1] == u',') {
            updated.erase(before - 1, 1);
        }
    }

    const std::vector<std::uint8_t> payload = encodePayload(updated);
    if (!replaceFileRow(editor, kStagedTable, *objectRow, v8::storage::deflateStored(payload),
                        payload.size(), error)) {
        return false;
    }
    if (!bumpStagedVersions(editor, rows, objectRow->name, error)) {
        return false;
    }
    return true;
}

bool readCatalogModule(const std::filesystem::path& databasePath, std::u16string_view catalog,
                       CatalogModuleKind kind, std::u16string* text, bool* present,
                       std::u16string* error) {
    if (text != nullptr) {
        text->clear();
    }
    if (present != nullptr) {
        *present = false;
    }
    const std::u16string objectName = v8::base::trim(catalog);
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, objectName, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    const std::u16string elementName = objectRow->name + std::u16string(catalogModuleSuffix(kind));
    const FileRow* moduleRow = findFile(rows, elementName);
    if (moduleRow == nullptr) {
        return true;
    }
    if (present != nullptr) {
        *present = true;
    }
    const std::optional<std::vector<std::uint8_t>> payload =
        v8::storage::inflateRaw(moduleRow->stored, v8::storage::kDefaultInflateLimit, error);
    if (!payload.has_value()) {
        return false;
    }
    const std::optional<std::u16string> moduleText = decodeModulePayload(*payload);
    if (!moduleText.has_value()) {
        setError(error, u"Не удалось прочитать текст элемента " + elementName);
        return false;
    }
    if (text != nullptr) {
        *text = *moduleText;
    }
    return true;
}

bool updateCatalogModule(DatabaseEditor& editor, std::u16string_view catalog,
                         CatalogModuleKind kind, std::u16string_view text,
                         ModuleUpdateResult* result, std::u16string* error) {
    const std::u16string objectName = v8::base::trim(catalog);
    if (objectName.empty()) {
        setError(error, u"Не указано имя справочника");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    if (const Table* staged = editor.findTable(kStagedTable)) {
        std::vector<FileRow> stagedRows;
        if (!readFileRows(*staged, stagedRows, error)) {
            return false;
        }
        if (!stagedRows.empty()) {
            setError(error,
                     u"В базе есть неприменённая конфигурация (CONFIGSAVE): примените её "
                     u"платформой (1cv8 DESIGNER /UpdateDBCfg) или уберите, затем повторите");
            return false;
        }
    }
    const FileRow* objectRow = nullptr;
    std::u16string objectText;
    DescriptorSpans spans;
    if (!findCatalogFile(rows, objectName, &objectRow, &objectText, &spans, error)) {
        return false;
    }
    const std::u16string elementName = objectRow->name + std::u16string(catalogModuleSuffix(kind));
    const FileRow* moduleRow = findFile(rows, elementName);
    if (moduleRow == nullptr) {
        const auto sameName = std::count_if(rows.begin(), rows.end(), [&](const FileRow& row) {
            return row.name == elementName;
        });
        if (sameName != 0) {
            setError(error, u"Файл " + elementName + u" встречается в CONFIG несколько раз");
            return false;
        }
    }

    std::vector<std::uint8_t> info = textWithBom(kModuleInfoDefault);
    if (moduleRow != nullptr) {
        const std::optional<std::vector<std::uint8_t>> payload =
            v8::storage::inflateRaw(moduleRow->stored, v8::storage::kDefaultInflateLimit, error);
        if (!payload.has_value()) {
            return false;
        }
        info = moduleInfoBytes(*payload);
    }

    std::vector<v8::storage::ContainerWriteElement> elements;
    elements.push_back(v8::storage::ContainerWriteElement{
        std::u16string(kModuleInfoElement), std::move(info), false});
    elements.push_back(v8::storage::ContainerWriteElement{
        std::u16string(kModuleTextElement), textWithBom(text), false});
    std::u16string containerError;
    const std::vector<std::uint8_t> container =
        v8::storage::buildContainer(v8::storage::ContainerFormat::Format15, elements, &containerError);
    if (container.empty()) {
        setError(error, u"Не удалось собрать контейнер модуля: " + containerError);
        return false;
    }

    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    // Платформа заводит версию и на новый элемент модуля, и на правку
    // существующего: без записи в versions база остаётся читаемой, но список
    // версий перестаёт отражать историю (замер 8.3.27).
    VersionsFile versions;
    const bool haveVersion =
        readVersions(*versionsText, versions, nullptr) &&
        std::any_of(versions.files.begin(), versions.files.end(),
                    [&](const auto& entry) { return entry.first == elementName; });
    const std::optional<std::u16string> updatedVersions =
        haveVersion ? bumpVersionEntry(*versionsText, elementName, error)
                    : addVersionEntry(*versionsText, elementName, v8::base::Guid::generate().toString(),
                                      error);
    if (!updatedVersions.has_value()) {
        return false;
    }

    const std::vector<std::uint8_t> stored = v8::storage::deflateStored(container);
    const bool created = moduleRow == nullptr;
    if (created) {
        if (!appendFileRow(editor, kConfigTable, elementName, u"0", numberText(container.size()), u"0",
                           stored, error)) {
            return false;
        }
    } else if (!replaceFileRow(editor, kConfigTable, *moduleRow, stored, container.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }

    if (result != nullptr) {
        result->elementName = elementName;
        result->text = std::u16string(text);
        result->created = created;
        result->cachesReset = 0;
    }
    return true;
}

namespace {

constexpr char16_t kCommonModulesClassId[] = u"0fe48980-252d-11d6-a3c7-0050bae0a776";

/// Имя объекта из дескриптора `{1,{N,{3,{1,0,uuid},"Имя",…`.
std::optional<std::u16string> objectDescriptorName(std::u16string_view text,
                                                   std::u16string_view marker) {
    if (text.find(marker) == std::u16string_view::npos) {
        return std::nullopt;
    }
    const std::size_t id = text.find(u"{1,0,");
    if (id == std::u16string_view::npos) {
        return std::nullopt;
    }
    const std::size_t nameStart = text.find(u"},", id);
    if (nameStart == std::u16string_view::npos || nameStart + 2 >= text.size() ||
        text[nameStart + 2] != u'"') {
        return std::nullopt;
    }
    std::u16string name;
    std::size_t i = nameStart + 3;
    while (i < text.size()) {
        if (text[i] == u'"') {
            if (i + 1 < text.size() && text[i + 1] == u'"') {
                name.push_back(u'"');
                i += 2;
                continue;
            }
            return name;
        }
        name.push_back(text[i]);
        ++i;
    }
    return std::nullopt;
}

std::optional<std::u16string> commonModuleName(std::u16string_view text) {
    return objectDescriptorName(text, u"{12,");
}

const FileRow* findCommonModuleFile(const std::vector<FileRow>& rows, std::u16string_view name,
                                    std::u16string* error) {
    for (const FileRow& row : rows) {
        if (!isBareGuidName(row.name)) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        const std::optional<std::u16string> existing = commonModuleName(*text);
        if (existing.has_value() && v8::base::equalsIgnoreCase(*existing, name)) {
            return &row;
        }
    }
    setError(error, u"Общий модуль «" + std::u16string(name) + u"» не найден");
    return nullptr;
}

/// Текст файла объекта общего модуля: карта свойств `{12,…}` с восемью
/// флагами.  Значения флагов — платформенные по умолчанию для нового модуля
/// (`1,0,0,0,0,0,0,0` из замера awa_empty).
std::u16string buildCommonModuleText(const std::u16string& name, const std::u16string& uuid,
                                     const std::u16string& synonym,
                                     const std::u16string& comment,
                                     const CommonModuleFlags& flags) {
    std::u16string text;
    text += u"{1,\r\n{12,\r\n{3,\r\n{1,0," + uuid + u"}," + quoteString(name) + u",\r\n";
    text += localizedList(synonym);
    text += u"," + quoteString(comment) + u",0,0,00000000-0000-0000-0000-000000000000,0},";
    text += numberText(flags.clientOrdinary ? 1 : 0) + u"," +
            numberText(flags.server ? 1 : 0) + u"," +
            numberText(flags.externalConnection ? 1 : 0) + u"," +
            numberText(flags.privileged ? 1 : 0) + u"," +
            numberText(flags.global ? 1 : 0) + u"," +
            numberText(flags.clientManaged ? 1 : 0) + u"," +
            numberText(flags.returnValuesReuse) + u"," +
            numberText(flags.serverCall ? 1 : 0) + u"},0}";
    return text;
}

/// Разбирает флаги и текстовые поля из дескриптора общего модуля.
bool parseCommonModuleText(std::u16string_view text, std::u16string* name,
                           std::u16string* synonym, std::u16string* comment,
                           CommonModuleFlags* flags) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || !root.isList() || root.children.size() < 2) {
        return false;
    }
    const cf::TextNode& block = root.children[1];
    if (!block.isList() || block.children.size() < 10) {
        return false;
    }
    const cf::TextNode& inner = block.children[1];
    if (!inner.isList() || inner.children.size() < 2) {
        return false;
    }
    // У общего модуля внутренний список `{3,{1,0,uuid},"Имя",{синоним},"комментарий",…}`.
    if (inner.children.size() < 5) {
        return false;
    }
    *name = inner.children[2].scalar();
    synonym->clear();
    const cf::TextNode& synonymNode = inner.children[3];
    if (synonymNode.isList()) {
        for (const cf::TextNode& part : synonymNode.children) {
            if (part.isString() && part.value != u"ru") {
                *synonym = part.value;
            }
        }
    }
    *comment = inner.children[4].scalar();
    const auto flagAt = [&](std::size_t index) -> std::uint32_t {
        return static_cast<std::uint32_t>(block.children[index].toInteger());
    };
    flags->clientOrdinary = flagAt(2) != 0;
    flags->server = flagAt(3) != 0;
    flags->externalConnection = flagAt(4) != 0;
    flags->privileged = flagAt(5) != 0;
    flags->global = flagAt(6) != 0;
    flags->clientManaged = flagAt(7) != 0;
    flags->returnValuesReuse = flagAt(8);
    flags->serverCall = flagAt(9) != 0;
    return true;
}

/// Контейнер модуля 1.5: `info` (сохраняется байт в байт) и `text` с BOM.
std::vector<std::uint8_t> buildModuleContainer(std::span<const std::uint8_t> info,
                                               std::u16string_view text,
                                               std::u16string* error) {
    std::vector<v8::storage::ContainerWriteElement> elements;
    elements.push_back(v8::storage::ContainerWriteElement{
        std::u16string(kModuleInfoElement), std::vector<std::uint8_t>(info.begin(), info.end()),
        false});
    elements.push_back(v8::storage::ContainerWriteElement{
        std::u16string(kModuleTextElement), textWithBom(text), false});
    std::u16string containerError;
    const std::vector<std::uint8_t> container =
        v8::storage::buildContainer(v8::storage::ContainerFormat::Format15, elements,
                                    &containerError);
    if (container.empty()) {
        setError(error, u"Не удалось собрать контейнер модуля: " + containerError);
    }
    return container;
}

}  // namespace

bool removeCommonModule(DatabaseEditor& editor, std::u16string_view name,
                        std::u16string* error) {
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* objectRow = findCommonModuleFile(rows, v8::base::trim(name), error);
    if (objectRow == nullptr) {
        return false;
    }
    const FileRow objectCopy = *objectRow;
    const std::u16string moduleElement = objectCopy.name + u".0";
    const FileRow* moduleRow = findFile(rows, moduleElement);
    std::optional<FileRow> moduleCopy;
    if (moduleRow != nullptr) {
        moduleCopy = *moduleRow;
    }
    const FileRow* rootRow = findFile(rows, kRootFile);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (rootRow == nullptr || versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла root или versions");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!rootText.has_value() || !versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    if (configRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid);
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    if (!configText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedConfig =
        removeFromClassList(*configText, kCommonModulesClassId, objectCopy.name, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    VersionsFile versions;
    if (!readVersions(*versionsText, versions, error)) {
        return false;
    }
    versions.files.erase(
        std::remove_if(versions.files.begin(), versions.files.end(),
                       [&](const std::pair<std::u16string, std::u16string>& entry) {
                           return v8::base::equalsIgnoreCase(entry.first, objectCopy.name) ||
                                  v8::base::equalsIgnoreCase(entry.first, moduleElement);
                       }),
        versions.files.end());
    const std::u16string newVersions = writeVersions(versions);
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(newVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    if (moduleCopy.has_value()) {
        if (!editor.deleteRecord(kConfigTable, moduleCopy->record, error)) {
            return false;
        }
    }
    return editor.deleteRecord(kConfigTable, objectCopy.record, error);
}

namespace {

/// Имя элемента корневого модуля: `<uuid конфигурации>.<слот>`.
std::optional<std::u16string> rootModuleElementName(const std::vector<FileRow>& rows,
                                                    cf::RootModuleKind kind,
                                                    std::u16string* error) {
    const FileRow* rootRow = findFile(rows, kRootFile);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (rootRow == nullptr || versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла root или versions");
        return std::nullopt;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return std::nullopt;
    }
    const std::optional<std::u16string> descriptorName = rootObjectUuid(*rootText);
    if (!descriptorName.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return std::nullopt;
    }
    const FileRow* descriptorRow = findFile(rows, *descriptorName);
    if (descriptorRow == nullptr) {
        setError(error, u"В конфигурации нет описателя " + *descriptorName);
        return std::nullopt;
    }
    const std::optional<std::u16string> descriptorText =
        decodePayload(descriptorRow->stored, error);
    if (!descriptorText.has_value()) {
        return std::nullopt;
    }
    const std::optional<std::u16string> configUuid =
        configurationObjectUuid(*descriptorText);
    if (!configUuid.has_value()) {
        setError(error, u"Описатель конфигурации не содержит идентификатор объекта");
        return std::nullopt;
    }
    const int suffix = cf::rootModuleSuffix(kind);
    if (suffix < 0) {
        setError(error, u"Неизвестный вид корневого модуля");
        return std::nullopt;
    }
    return *configUuid + u"." + numberText(static_cast<std::uint64_t>(suffix));
}

}  // namespace

bool readRootModule(const std::filesystem::path& databasePath, cf::RootModuleKind kind,
                    RootModuleReadResult* result, std::u16string* error) {
    if (result == nullptr) {
        setError(error, u"Не передан результат чтения корневого модуля");
        return false;
    }
    *result = RootModuleReadResult{};
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    // Файловая база без конфигурации: корневых модулей ещё нет, но и ошибки
    // чтения нет — элемент появится вместе с конфигурацией при первой записи
    // (ADR-0033, ADR-0085).
    if (findFile(rows, kRootFile) == nullptr) {
        return true;
    }
    const std::optional<std::u16string> elementName = rootModuleElementName(rows, kind, error);
    if (!elementName.has_value()) {
        return false;
    }
    result->elementName = *elementName;
    const FileRow* moduleRow = findFile(rows, *elementName);
    if (moduleRow == nullptr) {
        return true;
    }
    result->present = true;
    const std::optional<std::vector<std::uint8_t>> payload =
        v8::storage::inflateRaw(moduleRow->stored, v8::storage::kDefaultInflateLimit, error);
    if (!payload.has_value()) {
        return false;
    }
    const std::optional<std::u16string> text = decodeModulePayload(*payload);
    if (!text.has_value()) {
        setError(error, u"Не удалось прочитать текст элемента " + *elementName);
        return false;
    }
    result->text = *text;
    return true;
}

bool updateRootModule(DatabaseEditor& editor, cf::RootModuleKind kind, std::u16string_view text,
                      RootModuleWriteResult* result, std::u16string* error) {
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    if (const Table* staged = editor.findTable(kStagedTable)) {
        std::vector<FileRow> stagedRows;
        if (!readFileRows(*staged, stagedRows, error)) {
            return false;
        }
        if (!stagedRows.empty()) {
            setError(error, u"В базе есть неприменённая конфигурация (CONFIGSAVE): примените её "
                            u"платформой (1cv8 DESIGNER /UpdateDBCfg) или уберите, затем повторите");
            return false;
        }
    }
    // Первая правка пустой базы создаёт конфигурацию (ADR-0033, ADR-0085):
    // корневой модуль — часть объекта конфигурации, поэтому он тоже может быть
    // первой записью; имя элемента считается уже по созданному root.
    bool configurationCreated = false;
    std::size_t bootstrappedCaches = 0;
    if (findFile(rows, kRootFile) == nullptr) {
        if (!ensureConfiguration(editor, &configurationCreated, &bootstrappedCaches, error)) {
            return false;
        }
        const Table* updated = editor.findTable(kConfigTable);
        if (updated == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
            return false;
        }
        rows.clear();
        if (!readFileRows(*updated, rows, error)) {
            return false;
        }
    }
    const std::optional<std::u16string> elementName = rootModuleElementName(rows, kind, error);
    if (!elementName.has_value()) {
        return false;
    }
    const FileRow* moduleRow = findFile(rows, *elementName);
    std::vector<std::uint8_t> info = textWithBom(kModuleInfoDefault);
    if (moduleRow != nullptr) {
        const std::optional<std::vector<std::uint8_t>> payload =
            v8::storage::inflateRaw(moduleRow->stored, v8::storage::kDefaultInflateLimit, error);
        if (!payload.has_value()) {
            return false;
        }
        info = moduleInfoBytes(*payload);
    }
    const std::vector<std::uint8_t> container =
        buildModuleContainer(info, text, nullptr);
    if (container.empty()) {
        setError(error, u"Не удалось собрать контейнер корневого модуля");
        return false;
    }
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    VersionsFile versions;
    const bool haveVersion = readVersions(*versionsText, versions, nullptr) &&
                             std::any_of(versions.files.begin(), versions.files.end(),
                                         [&](const auto& entry) {
                                             return v8::base::equalsIgnoreCase(entry.first,
                                                                               *elementName);
                                         });
    const std::optional<std::u16string> updatedVersions =
        haveVersion ? bumpVersionEntry(*versionsText, *elementName, error)
                    : addVersionEntry(*versionsText, *elementName,
                                      v8::base::Guid::generate().toString(), error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> stored = v8::storage::deflateStored(container);
    const bool created = moduleRow == nullptr;
    if (created) {
        if (!appendFileRow(editor, kConfigTable, *elementName, u"0",
                           numberText(container.size()), u"0", stored, error)) {
            return false;
        }
    } else if (!replaceFileRow(editor, kConfigTable, *moduleRow, stored, container.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    if (result != nullptr) {
        result->elementName = *elementName;
        result->text = std::u16string(text);
        result->created = created;
        result->configurationCreated = configurationCreated;
        result->cachesReset = bootstrappedCaches;
    }
    return true;
}

namespace {

constexpr std::u16string_view kSessionParametersClass =
    u"24c43748-c938-45d0-8d14-01424a72b11e";

/// UUID из списка класса конфигурации `{classId,N,uuid,uuid,…}`.
std::vector<std::u16string> classListUuids(std::u16string_view configText,
                                           std::u16string_view classId,
                                           std::u16string* error) {
    std::vector<std::u16string> uuids;
    const std::u16string marker = u"{" + std::u16string(classId) + u",";
    const std::size_t start = configText.find(marker);
    if (start == std::u16string_view::npos) {
        return uuids;
    }
    std::size_t i = start + marker.size();
    while (i < configText.size() && configText[i] >= u'0' && configText[i] <= u'9') {
        ++i;
    }
    while (i < configText.size() && configText[i] != u'}') {
        if (configText[i] == u',') {
            ++i;
            continue;
        }
        const std::size_t entryStart = i;
        while (i < configText.size() && configText[i] != u',' && configText[i] != u'}') {
            ++i;
        }
        std::u16string entry(configText.substr(entryStart, i - entryStart));
        const std::size_t first = entry.find_first_not_of(u" \r\n");
        const std::size_t last = entry.find_last_not_of(u" \r\n");
        if (first != std::u16string::npos) {
            uuids.push_back(entry.substr(first, last - first + 1));
        }
    }
    if (i >= configText.size()) {
        setError(error, u"Список параметров сеанса не закрыт");
    }
    return uuids;
}

bool loadConfigRowText(const std::vector<FileRow>& rows, std::u16string* configText,
                       const FileRow** configRow, std::u16string* error) {
    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В базе нет применённой конфигурации (в CONFIG нет файла root)");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }
    const FileRow* row = findFile(rows, *configUuid);
    if (row == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid);
        return false;
    }
    const std::optional<std::u16string> text = decodePayload(row->stored, error);
    if (!text.has_value()) {
        return false;
    }
    *configText = *text;
    if (configRow != nullptr) {
        *configRow = row;
    }
    return true;
}

/// Шаблон типа параметра сеанса: строка хранится без предела — `{"S"}`,
/// остальные типы совпадают с реквизитами справочника.
std::optional<std::u16string> sessionParameterPattern(const std::vector<FileRow>& rows,
                                                      AttributeKind kind,
                                                      const std::u16string& referenceName,
                                                      const std::vector<std::u16string>& fallbackRefs,
                                                      std::uint32_t digits, std::uint32_t fraction,
                                                      std::u16string* error) {
    if (kind == AttributeKind::String) {
        return u"{\"S\"}";
    }
    if (kind == AttributeKind::Reference) {
        std::vector<std::u16string> typeUuids = fallbackRefs;
        if (!referenceName.empty()) {
            std::vector<std::u16string> targets;
            std::size_t start = 0;
            while (start <= referenceName.size()) {
                const std::size_t comma = referenceName.find(u',', start);
                const std::u16string part =
                    v8::base::trim(std::u16string_view(referenceName)
                                       .substr(start, comma == std::u16string::npos
                                                          ? std::u16string::npos
                                                          : comma - start));
                if (!part.empty()) {
                    targets.push_back(part);
                }
                if (comma == std::u16string::npos) {
                    break;
                }
                start = comma + 1;
            }
            AttributeResult resolved;
            if (!resolveReferenceTargets(rows, targets, &resolved, error)) {
                return std::nullopt;
            }
            typeUuids = resolved.referenceTypeUuids;
        }
        if (typeUuids.empty()) {
            setError(error, u"Для параметра-ссылки укажите справочник");
            return std::nullopt;
        }
        return attributePattern(AttributeKind::Reference, 0, 0, 0, typeUuids);
    }
    return attributePattern(kind, 0, digits, fraction);
}

std::u16string buildSessionParameterText(const std::u16string& uuid, const std::u16string& name,
                                         const std::u16string& synonym,
                                         const std::u16string& comment,
                                         const std::u16string& pattern) {
    std::u16string text = u"{1,\r\n{1,\r\n{2,\r\n{3,\r\n{1,0,";
    text += uuid;
    text += u"},";
    text += quoteString(name);
    text += u",\r\n";
    text += localizedList(synonym);
    text += u",";
    text += quoteString(comment);
    text += u",0,0,00000000-0000-0000-0000-000000000000,0},\r\n{\"Pattern\",\r\n";
    text += pattern;
    text += u"\r\n}\r\n}\r\n},0}";
    return text;
}

bool parseSessionParameterText(std::u16string_view text, SessionParameterInfo* info,
                               std::u16string* error) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || !root.isList() || root.children.size() < 2) {
        setError(error, u"Не удалось разобрать описатель параметра сеанса");
        return false;
    }
    const cf::TextNode& outer = root.children[1];
    if (!outer.isList() || outer.children.size() < 2) {
        setError(error, u"Неожиданная структура параметра сеанса");
        return false;
    }
    const cf::TextNode& inner = outer.children[1];
    if (!inner.isList() || inner.children.size() < 3) {
        setError(error, u"Неожиданная структура свойств параметра сеанса");
        return false;
    }
    const cf::TextNode& fields = inner.children[1];
    if (!fields.isList() || fields.children.size() < 5) {
        setError(error, u"Неожиданная структура полей параметра сеанса");
        return false;
    }
    info->name = fields.children[2].scalar();
    info->synonym.clear();
    if (fields.children[3].isList()) {
        for (const cf::TextNode& part : fields.children[3].children) {
            if (part.isString() && part.value != u"ru") {
                info->synonym = part.value;
            }
        }
    }
    info->comment = fields.children[4].scalar();
    const cf::TextNode& pattern = inner.children[2];
    if (!pattern.isList() || pattern.children.size() < 2 || !pattern.children[1].isList()) {
        setError(error, u"В параметре сеанса нет шаблона типа");
        return false;
    }
    const cf::TextNode& typeNode = pattern.children[1];
    if (typeNode.children.empty()) {
        setError(error, u"Пустой шаблон типа параметра сеанса");
        return false;
    }
    const std::u16string kind = typeNode.children[0].scalar();
    if (kind == u"S") {
        info->kind = AttributeKind::String;
        info->typeText = u"Строка";
    } else if (kind == u"N") {
        info->kind = AttributeKind::Number;
        info->digits = static_cast<std::uint32_t>(typeNode.children.size() > 1
                                                      ? typeNode.children[1].toInteger()
                                                      : 10);
        info->fraction = static_cast<std::uint32_t>(typeNode.children.size() > 2
                                                        ? typeNode.children[2].toInteger()
                                                        : 0);
        info->typeText = u"Число(" + numberText(info->digits) + u"," +
                         numberText(info->fraction) + u")";
    } else if (kind == u"D") {
        info->kind = AttributeKind::Date;
        info->typeText = u"Дата";
    } else if (kind == u"B") {
        info->kind = AttributeKind::Boolean;
        info->typeText = u"Булево";
    } else if (kind == u"#") {
        info->kind = AttributeKind::Reference;
        for (std::size_t i = 1; i < typeNode.children.size(); ++i) {
            const std::u16string value = typeNode.children[i].scalar();
            if (!value.empty()) {
                info->referenceTypeUuids.push_back(value);
            }
        }
        info->typeText = u"СправочникСсылка";
    } else {
        setError(error, u"Неизвестный шаблон типа параметра сеанса: " + kind);
        return false;
    }
    return true;
}

/// Имена справочников для типов ссылок — для показа и правки.
void fillReferenceNames(const std::vector<FileRow>& rows, SessionParameterInfo* info) {
    if (info->kind != AttributeKind::Reference || info->referenceTypeUuids.empty()) {
        return;
    }
    std::u16string typeText;
    for (const std::u16string& typeUuid : info->referenceTypeUuids) {
        std::u16string name;
        std::u16string objectUuid;
        if (!catalogByReferenceType(rows, typeUuid, &name, &objectUuid)) {
            continue;
        }
        info->referenceNames.push_back(name);
        if (!typeText.empty()) {
            typeText += u", ";
        }
        typeText += u"СправочникСсылка." + name;
    }
    if (!typeText.empty()) {
        info->typeText = typeText;
    }
}

}  // namespace

namespace {

constexpr char16_t kCommonAttributesClass[] = u"15794563-ccec-41f6-a83c-ec5f7b9a5bc1";

/// Тип общего реквизита: для строки длина важна (в отличие от параметра
/// сеанса), для ссылки цели разрешаются по имени справочника.
std::optional<std::u16string> commonAttributePattern(const std::vector<FileRow>& rows,
                                                     const CommonAttributeDraft& draft,
                                                     std::u16string* error) {
    if (draft.kind == AttributeKind::Reference) {
        std::vector<std::u16string> targets;
        std::size_t start = 0;
        while (start <= draft.referenceName.size()) {
            const std::size_t comma = draft.referenceName.find(u',', start);
            const std::u16string part =
                v8::base::trim(std::u16string_view(draft.referenceName)
                                   .substr(start, comma == std::u16string::npos
                                                      ? std::u16string::npos
                                                      : comma - start));
            if (!part.empty()) {
                targets.push_back(part);
            }
            if (comma == std::u16string::npos) {
                break;
            }
            start = comma + 1;
        }
        AttributeResult resolved;
        if (!resolveReferenceTargets(rows, targets, &resolved, error)) {
            return std::nullopt;
        }
        return attributePattern(AttributeKind::Reference, 0, 0, 0,
                                resolved.referenceTypeUuids);
    }
    return attributePattern(draft.kind, draft.length, draft.digits, draft.fraction);
}

std::u16string buildCommonAttributeContent(const std::vector<std::u16string>& uuids) {
    if (uuids.empty()) {
        return u"{3,0}";
    }
    std::u16string text = u"{3," + numberText(uuids.size());
    for (const std::u16string& uuid : uuids) {
        text += u",\r\n";
        text += uuid;
        text += u",\r\n{2,1,00000000-0000-0000-0000-000000000000}\r\n";
    }
    text += u"}";
    return text;
}

bool resolveContentTargets(const std::vector<FileRow>& rows,
                           const std::vector<std::u16string>& names,
                           std::vector<std::u16string>* uuids, std::u16string* error) {
    uuids->clear();
    for (const std::u16string& raw : names) {
        std::u16string name = v8::base::trim(raw);
        if (name.empty()) {
            continue;
        }
        if (name.rfind(u"Catalog.", 0) == 0) {
            name = name.substr(8);
        }
        std::u16string objectUuid;
        std::u16string typeUuid;
        std::u16string canonical;
        if (!resolveCatalogReference(rows, name, &objectUuid, &typeUuid, &canonical, error)) {
            return false;
        }
        uuids->push_back(objectUuid);
    }
    return true;
}

std::optional<std::u16string> catalogNameByObjectUuid(const std::vector<FileRow>& rows,
                                                      std::u16string_view uuid) {
    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        return std::nullopt;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, nullptr);
    if (!rootText.has_value()) {
        return std::nullopt;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        return std::nullopt;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    if (configRow == nullptr) {
        return std::nullopt;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, nullptr);
    if (!configText.has_value()) {
        return std::nullopt;
    }
    std::vector<std::u16string> catalogUuids;
    if (!readCatalogUuids(*configText, catalogUuids, nullptr)) {
        return std::nullopt;
    }
    for (const std::u16string& candidate : catalogUuids) {
        if (!v8::base::equalsIgnoreCase(candidate, uuid)) {
            continue;
        }
        const FileRow* row = findFile(rows, candidate);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        DescriptorSpans spans;
        if (locateDescriptor(*text, candidate, spans, nullptr)) {
            return spans.name;
        }
    }
    return std::nullopt;
}

std::u16string buildCommonAttributeText(const std::u16string& uuid,
                                        const std::u16string& name,
                                        const std::u16string& synonym,
                                        const std::u16string& comment,
                                        const std::u16string& pattern,
                                        const std::u16string& content, bool autoUse) {
    std::u16string text = u"{1,\r\n{5,\r\n{27,\r\n{2,\r\n{3,\r\n{1,0,";
    text += uuid;
    text += u"},";
    text += quoteString(name);
    text += u",\r\n";
    text += localizedList(synonym);
    text += u",";
    text += quoteString(comment);
    text += u",0,0,00000000-0000-0000-0000-000000000000,0},\r\n{\"Pattern\",\r\n";
    text += pattern;
    text += u"\r\n}\r\n},0,\r\n{0},\r\n{0},0,\"\",0,\r\n{\"U\"},\r\n{\"U\"},0,";
    text += u"00000000-0000-0000-0000-000000000000,2,0,\r\n{5006,0},\r\n{3,0,0},\r\n";
    text += u"{0,0},0,\r\n{0},\r\n{\"S\",\"\"},0,0,0},\r\n";
    text += content;
    text += autoUse ? u",0,1,1,0,\r\n{1,00000000-0000-0000-0000-000000000000},\r\n"
                    : u",0,1,1,1,\r\n{1,00000000-0000-0000-0000-000000000000},\r\n";
    text += u"{1,00000000-0000-0000-0000-000000000000},\r\n";
    text += u"{1,00000000-0000-0000-0000-000000000000},0,0,0,0,1},0}";
    return text;
}

bool parseCommonAttributeText(std::u16string_view text, CommonAttributeInfo* info,
                              std::u16string* error) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || !root.isList() || root.children.size() < 2) {
        setError(error, u"Не удалось разобрать описатель общего реквизита");
        return false;
    }
    const cf::TextNode* outer = &root.children[1];
    if (!outer->isList() || outer->children.size() < 2) {
        setError(error, u"Неожиданная структура общего реквизита");
        return false;
    }
    const cf::TextNode* properties = &outer->children[1];
    if (!properties->isList() || properties->children.size() < 2) {
        setError(error, u"Неожиданная структура свойств общего реквизита");
        return false;
    }
    const cf::TextNode* inner = &properties->children[1];
    if (!inner->isList() || inner->children.size() < 3) {
        setError(error, u"Неожиданная структура полей общего реквизита");
        return false;
    }
    const cf::TextNode* fields = &inner->children[1];
    if (!fields->isList() || fields->children.size() < 5) {
        setError(error, u"Неожиданная структура полей общего реквизита");
        return false;
    }
    info->name = fields->children[2].scalar();
    info->synonym.clear();
    if (fields->children[3].isList()) {
        for (const cf::TextNode& part : fields->children[3].children) {
            if (part.isString() && part.value != u"ru") {
                info->synonym = part.value;
            }
        }
    }
    info->comment = fields->children[4].scalar();
    const cf::TextNode* pattern = &inner->children[2];
    if (!pattern->isList() || pattern->children.size() < 2 || !pattern->children[1].isList()) {
        setError(error, u"В общем реквизите нет шаблона типа");
        return false;
    }
    const cf::TextNode& typeNode = pattern->children[1];
    if (typeNode.children.empty()) {
        setError(error, u"Пустой шаблон типа общего реквизита");
        return false;
    }
    const std::u16string kind = typeNode.children[0].scalar();
    if (kind == u"S") {
        info->kind = AttributeKind::String;
        info->length = static_cast<std::uint32_t>(typeNode.children.size() > 1
                                                       ? typeNode.children[1].toInteger()
                                                       : 0);
        info->typeText = attributeTypeText(info->kind, info->length, 0, 0);
    } else if (kind == u"N") {
        info->kind = AttributeKind::Number;
        info->digits = static_cast<std::uint32_t>(typeNode.children.size() > 1
                                                       ? typeNode.children[1].toInteger()
                                                       : 10);
        info->fraction = static_cast<std::uint32_t>(typeNode.children.size() > 2
                                                         ? typeNode.children[2].toInteger()
                                                         : 0);
        info->typeText = attributeTypeText(info->kind, 0, info->digits, info->fraction);
    } else if (kind == u"D") {
        info->kind = AttributeKind::Date;
        info->typeText = u"Дата";
    } else if (kind == u"B") {
        info->kind = AttributeKind::Boolean;
        info->typeText = u"Булево";
    } else if (kind == u"#") {
        info->kind = AttributeKind::Reference;
        for (std::size_t t = 1; t < pattern->children.size(); ++t) {
            const cf::TextNode& typeNodeRef = pattern->children[t];
            if (typeNodeRef.isList() && typeNodeRef.children.size() >= 2 &&
                typeNodeRef.children[0].scalar() == u"#") {
                info->referenceTypeUuids.push_back(typeNodeRef.children[1].scalar());
            }
        }
        info->typeText = u"СправочникСсылка";
    } else {
        setError(error, u"Неизвестный шаблон типа общего реквизита: " + kind);
        return false;
    }
    info->contentUuids.clear();
    if (outer->children.size() > 2 && outer->children[2].isList() &&
        outer->children[2].children.size() >= 2 &&
        outer->children[2].children[0].toInteger() == 3) {
        const std::uint64_t count = outer->children[2].children[1].toInteger();
        for (std::uint64_t i = 0; i < count; ++i) {
            const std::size_t index = 2 + static_cast<std::size_t>(i) * 2;
            if (index < outer->children[2].children.size()) {
                info->contentUuids.push_back(outer->children[2].children[index].scalar());
            }
        }
    }
    info->autoUse = outer->children.size() <= 6 ||
                    outer->children[6].toInteger() == 0;
    return true;
}

}  // namespace

bool addSessionParameter(DatabaseEditor& editor, const SessionParameterDraft& draft,
                         SessionParameterResult* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidCatalogName(name, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    if (const Table* staged = editor.findTable(kStagedTable)) {
        std::vector<FileRow> stagedRows;
        if (!readFileRows(*staged, stagedRows, error)) {
            return false;
        }
        if (!stagedRows.empty()) {
            setError(error, u"В базе есть неприменённая конфигурация (CONFIGSAVE): примените её "
                            u"платформой (1cv8 DESIGNER /UpdateDBCfg) или уберите, затем повторите");
            return false;
        }
    }
    // Первая правка пустой базы создаёт конфигурацию (ADR-0033, ADR-0085):
    // параметр сеанса — такой же объект, как справочник.  После записи строки
    // CONFIG перечитываются по свежему указателю таблицы.
    bool configurationCreated = false;
    std::size_t bootstrappedCaches = 0;
    if (findFile(rows, kRootFile) == nullptr) {
        if (!ensureConfiguration(editor, &configurationCreated, &bootstrappedCaches, error)) {
            return false;
        }
        const Table* updated = editor.findTable(kConfigTable);
        if (updated == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
            return false;
        }
        rows.clear();
        if (!readFileRows(*updated, rows, error)) {
            return false;
        }
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> existing =
        classListUuids(configText, kSessionParametersClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    for (const std::u16string& uuid : existing) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        SessionParameterInfo info;
        if (text.has_value() && parseSessionParameterText(*text, &info, nullptr) &&
            v8::base::equalsIgnoreCase(info.name, name)) {
            setError(error, u"Параметр сеанса «" + name + u"» уже есть в конфигурации");
            return false;
        }
    }
    const std::u16string uuid = v8::base::Guid::generate().toString();
    const std::optional<std::u16string> pattern =
        sessionParameterPattern(rows, draft.kind, draft.referenceName, {}, draft.digits,
                                draft.fraction, error);
    if (!pattern.has_value()) {
        return false;
    }
    const std::u16string descriptor =
        buildSessionParameterText(uuid, name, draft.synonym, draft.comment, *pattern);
    const std::optional<std::u16string> updatedConfig =
        addToClassList(configText, kSessionParametersClass, uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        addVersionEntry(*versionsText, uuid, v8::base::Guid::generate().toString(), error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!appendFileRow(editor, kConfigTable, uuid, u"0", numberText(descriptorPayload.size()),
                       u"0", v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
    }
    std::size_t removedCaches = bootstrappedCaches;
    if (!resetDerivedCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = uuid;
        result->name = name;
        result->configurationCreated = configurationCreated;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool listSessionParameters(const std::filesystem::path& databasePath,
                           std::vector<SessionParameterInfo>* parameters,
                           std::u16string* error) {
    parameters->clear();
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    std::u16string configText;
    if (!loadConfigRowText(rows, &configText, nullptr, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kSessionParametersClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    for (const std::u16string& uuid : uuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, error);
        if (!text.has_value()) {
            return false;
        }
        SessionParameterInfo info;
        info.uuid = uuid;
        if (!parseSessionParameterText(*text, &info, error)) {
            return false;
        }
        fillReferenceNames(rows, &info);
        parameters->push_back(std::move(info));
    }
    return true;
}

bool updateSessionParameter(DatabaseEditor& editor, const SessionParameterUpdate& update,
                            SessionParameterResult* result, std::u16string* error) {
    if (update.uuid.empty()) {
        setError(error, u"Не указан uuid параметра сеанса");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* row = findFile(rows, update.uuid);
    if (row == nullptr) {
        setError(error, u"Параметр сеанса с uuid " + update.uuid + u" не найден");
        return false;
    }
    const std::optional<std::u16string> text = decodePayload(row->stored, error);
    if (!text.has_value()) {
        return false;
    }
    SessionParameterInfo existing;
    existing.uuid = update.uuid;
    if (!parseSessionParameterText(*text, &existing, error)) {
        return false;
    }
    const std::u16string name = update.newName.empty() ? existing.name
                                                      : v8::base::trim(update.newName);
    if (!isValidCatalogName(name, error)) {
        return false;
    }
    const std::optional<std::u16string> pattern =
        sessionParameterPattern(rows, update.kind, update.referenceName,
                                update.referenceTypeUuids, update.digits, update.fraction, error);
    if (!pattern.has_value()) {
        return false;
    }
    const std::u16string descriptor =
        buildSessionParameterText(update.uuid, name, update.synonym, update.comment, *pattern);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    VersionsFile versions;
    const bool haveVersion = readVersions(*versionsText, versions, nullptr) &&
                             std::any_of(versions.files.begin(), versions.files.end(),
                                         [&](const auto& entry) {
                                             return v8::base::equalsIgnoreCase(entry.first,
                                                                               update.uuid);
                                         });
    const std::optional<std::u16string> updatedVersions =
        haveVersion ? bumpVersionEntry(*versionsText, update.uuid, error)
                    : addVersionEntry(*versionsText, update.uuid,
                                      v8::base::Guid::generate().toString(), error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!replaceFileRow(editor, kConfigTable, *row,
                        v8::storage::deflateStored(descriptorPayload), descriptorPayload.size(),
                        error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = update.uuid;
        result->name = name;
    }
    return true;
}

bool addCommonAttribute(DatabaseEditor& editor, const CommonAttributeDraft& draft,
                        CommonAttributeResult* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidCatalogName(name, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    if (const Table* staged = editor.findTable(kStagedTable)) {
        std::vector<FileRow> stagedRows;
        if (!readFileRows(*staged, stagedRows, error)) {
            return false;
        }
        if (!stagedRows.empty()) {
            setError(error, u"В базе есть неприменённая конфигурация (CONFIGSAVE): примените её "
                            u"платформой (1cv8 DESIGNER /UpdateDBCfg) или уберите, затем повторите");
            return false;
        }
    }
    bool configurationCreated = false;
    std::size_t bootstrappedCaches = 0;
    if (findFile(rows, kRootFile) == nullptr) {
        if (!ensureConfiguration(editor, &configurationCreated, &bootstrappedCaches, error)) {
            return false;
        }
        const Table* updated = editor.findTable(kConfigTable);
        if (updated == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
            return false;
        }
        rows.clear();
        if (!readFileRows(*updated, rows, error)) {
            return false;
        }
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> existing =
        classListUuids(configText, kCommonAttributesClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    for (const std::u16string& uuid : existing) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        CommonAttributeInfo info;
        if (text.has_value() && parseCommonAttributeText(*text, &info, nullptr) &&
            v8::base::equalsIgnoreCase(info.name, name)) {
            setError(error, u"Общий реквизит «" + name + u"» уже есть в конфигурации");
            return false;
        }
    }
    const std::optional<std::u16string> pattern =
        commonAttributePattern(rows, draft, error);
    if (!pattern.has_value()) {
        return false;
    }
    std::vector<std::u16string> contentUuids;
    if (!resolveContentTargets(rows, draft.content, &contentUuids, error)) {
        return false;
    }
    const std::u16string uuid = v8::base::Guid::generate().toString();
    const std::u16string descriptor =
        buildCommonAttributeText(uuid, name, draft.synonym, draft.comment, *pattern,
                                 buildCommonAttributeContent(contentUuids), draft.autoUse);
    const std::optional<std::u16string> updatedConfig =
        addToClassList(configText, kCommonAttributesClass, uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        addVersionEntry(*versionsText, uuid, v8::base::Guid::generate().toString(), error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!appendFileRow(editor, kConfigTable, uuid, u"0", numberText(descriptorPayload.size()),
                       u"0", v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
    }
    std::size_t removedCaches = bootstrappedCaches;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = uuid;
        result->name = name;
        result->configurationCreated = configurationCreated;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool listCommonAttributes(const std::filesystem::path& databasePath,
                          std::vector<CommonAttributeInfo>* attributes,
                          std::u16string* error) {
    attributes->clear();
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    std::u16string configText;
    if (!loadConfigRowText(rows, &configText, nullptr, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kCommonAttributesClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    for (const std::u16string& uuid : uuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, error);
        if (!text.has_value()) {
            return false;
        }
        CommonAttributeInfo info;
        info.uuid = uuid;
        if (!parseCommonAttributeText(*text, &info, error)) {
            return false;
        }
        for (const std::u16string& contentUuid : info.contentUuids) {
            const std::optional<std::u16string> contentName =
                catalogNameByObjectUuid(rows, contentUuid);
            info.contentNames.push_back(contentName.value_or(contentUuid));
        }
        attributes->push_back(std::move(info));
    }
    return true;
}

bool updateCommonAttribute(DatabaseEditor& editor, const CommonAttributeUpdate& update,
                           CommonAttributeResult* result, std::u16string* error) {
    if (update.uuid.empty()) {
        setError(error, u"Не указан uuid общего реквизита");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* row = findFile(rows, update.uuid);
    if (row == nullptr) {
        setError(error, u"Общий реквизит с uuid " + update.uuid + u" не найден");
        return false;
    }
    const std::optional<std::u16string> text = decodePayload(row->stored, error);
    if (!text.has_value()) {
        return false;
    }
    CommonAttributeInfo existing;
    existing.uuid = update.uuid;
    if (!parseCommonAttributeText(*text, &existing, error)) {
        return false;
    }
    CommonAttributeDraft next;
    next.name = update.newName.empty() ? existing.name : v8::base::trim(update.newName);
    if (!isValidCatalogName(next.name, error)) {
        return false;
    }
    next.synonym = update.synonym;
    next.comment = update.comment;
    next.kind = update.kind.value_or(existing.kind);
    next.length = update.length.value_or(existing.length);
    next.digits = update.digits.value_or(existing.digits);
    next.fraction = update.fraction.value_or(existing.fraction);
    next.referenceName = update.referenceName;
    next.autoUse = update.autoUse.value_or(existing.autoUse);
    std::optional<std::u16string> pattern;
    if (next.kind == AttributeKind::Reference && next.referenceName.empty()) {
        const std::vector<std::u16string>& refs = update.referenceTypeUuids.empty()
                                                      ? existing.referenceTypeUuids
                                                      : update.referenceTypeUuids;
        if (refs.empty()) {
            setError(error, u"Для ссылочного общего реквизита укажите справочник");
            return false;
        }
        pattern = attributePattern(AttributeKind::Reference, 0, 0, 0, refs);
    } else {
        pattern = commonAttributePattern(rows, next, error);
    }
    if (!pattern.has_value()) {
        return false;
    }
    std::vector<std::u16string> contentUuids = existing.contentUuids;
    if (update.content.has_value()) {
        if (!resolveContentTargets(rows, *update.content, &contentUuids, error)) {
            return false;
        }
    }
    const std::u16string descriptor =
        buildCommonAttributeText(update.uuid, next.name, next.synonym, next.comment, *pattern,
                                 buildCommonAttributeContent(contentUuids), next.autoUse);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    VersionsFile versions;
    const bool haveVersion = readVersions(*versionsText, versions, nullptr) &&
                             std::any_of(versions.files.begin(), versions.files.end(),
                                         [&](const auto& entry) {
                                             return v8::base::equalsIgnoreCase(entry.first,
                                                                               update.uuid);
                                         });
    const std::optional<std::u16string> updatedVersions =
        haveVersion ? bumpVersionEntry(*versionsText, update.uuid, error)
                    : addVersionEntry(*versionsText, update.uuid,
                                      v8::base::Guid::generate().toString(), error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!replaceFileRow(editor, kConfigTable, *row,
                        v8::storage::deflateStored(descriptorPayload), descriptorPayload.size(),
                        error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    std::size_t removedCaches = 0;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = update.uuid;
        result->name = next.name;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool removeCommonAttribute(DatabaseEditor& editor, std::u16string_view uuid,
                           std::u16string* error) {
    const std::u16string objectUuid = v8::base::trim(uuid);
    if (objectUuid.empty()) {
        setError(error, u"Не указан uuid общего реквизита");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* objectRow = findFile(rows, objectUuid);
    if (objectRow == nullptr) {
        setError(error, u"Общий реквизит с uuid " + objectUuid + u" не найден");
        return false;
    }
    const std::optional<std::u16string> descriptor = decodePayload(objectRow->stored, error);
    if (!descriptor.has_value()) {
        return false;
    }
    CommonAttributeInfo info;
    info.uuid = objectUuid;
    if (!parseCommonAttributeText(*descriptor, &info, error)) {
        return false;
    }
    const FileRow* rootRow = findFile(rows, kRootFile);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (rootRow == nullptr || versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла root или versions");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!rootText.has_value() || !versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    if (configRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid);
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    if (!configText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedConfig =
        removeFromClassList(*configText, kCommonAttributesClass, objectUuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    VersionsFile versions;
    if (!readVersions(*versionsText, versions, error)) {
        return false;
    }
    versions.files.erase(
        std::remove_if(versions.files.begin(), versions.files.end(),
                       [&](const std::pair<std::u16string, std::u16string>& entry) {
                           return v8::base::equalsIgnoreCase(entry.first, objectUuid);
                       }),
        versions.files.end());
    const std::u16string newVersions = writeVersions(versions);
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(newVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    if (!editor.deleteRecord(kConfigTable, objectRow->record, error)) {
        return false;
    }
    std::size_t removedCaches = 0;
    return resetStructuralCaches(editor, &removedCaches, error);
}

namespace {

constexpr char16_t kExchangePlansClass[] = u"857c4a91-e5f4-4fac-86ec-787626f1c108";

/// Пустой описатель плана обмена, снятый с платформы 8.3.27.  Внутренние
/// идентификаторы, UUID объекта и свойства подставляются при создании; при
/// правке дерево читается из базы и меняются только нужные узлы.
constexpr char16_t kExchangePlanTemplate[] = uR"V8({1,
{37,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,
{3,
{1,0,00000000-0000-0000-0000-000000000000},"",
{0},"",0,0,00000000-0000-0000-0000-000000000000,0},1,00000000-0000-0000-0000-000000000000,9,0,25,0,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,1,2,0,
{0,0},1,0,
{1,
{0,2,
{"#",60ea359f-3a6e-48bb-8e71-d2a457572918,
{-3}
},
{"#",60ea359f-3a6e-48bb-8e71-d2a457572918,
{-2}
}
}
},1,1,
{0},00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,
{0},
{0},
{0},
{0},
{0},1,
{0,
{0}
},1,
{1,
{0,0}
},
{1,2,0},0,0,0,0,0,0,1},5,
{1a1b4fea-e093-470d-94ff-1d2f16cda2ab,0},
{3daea016-69b7-4ed4-9453-127911372fe6,0},
{52293f4b-f98c-43ea-a80f-41047ae7ab58,0},
{87c509ab-3d38-4d67-b379-aca796298578,0},
{d5207c64-11d5-4d46-bba2-55b7b07ff4eb,0}
})V8";

void renderTextNode(const cf::TextNode& node, std::u16string& out) {
    if (node.isList()) {
        out += u'{';
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            if (i != 0) {
                out += u',';
            }
            renderTextNode(node.children[i], out);
        }
        out += u'}';
        return;
    }
    if (node.isString()) {
        out += quoteString(node.value);
    } else {
        out += node.value;
    }
}

void setScalar(cf::TextNode& node, std::u16string_view value) {
    node.kind = cf::TextNode::Kind::Value;
    node.value = std::u16string(value);
    node.children.clear();
}

void setString(cf::TextNode& node, std::u16string_view value) {
    node.kind = cf::TextNode::Kind::String;
    node.value = std::u16string(value);
    node.children.clear();
}

void setLocalized(cf::TextNode& node, std::u16string_view value) {
    cf::TextNode parsed;
    const bool ok = cf::parseText(localizedList(value), parsed, nullptr);
    if (ok) {
        node = std::move(parsed);
    }
}

/// Индексы полей описателя, проверенные на 8.3.27.  После `{37,` идут
/// одиннадцать внутренних UUID, затем блок свойств `{3,...}`; номер длины
/// кода и описания — 15 и 17, флаги РИБ и расширений — 26 и 45.
constexpr std::size_t kExchangePropertiesIndex = 12;
constexpr std::size_t kExchangeCodeLengthIndex = 15;
constexpr std::size_t kExchangeDescriptionLengthIndex = 17;
constexpr std::size_t kExchangeDistributedIndex = 26;
constexpr std::size_t kExchangeExtensionsIndex = 45;

bool parseExchangePlanText(std::u16string_view text, ExchangePlanInfo* info, std::u16string* error) {
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || !root.isList() || root.children.size() < 2) {
        setError(error, u"Не удалось разобрать описатель плана обмена");
        return false;
    }
    const cf::TextNode* object = &root.children[1];
    if (!object->isList() || object->children.size() <= kExchangeExtensionsIndex) {
        setError(error, u"Неожиданная структура плана обмена");
        return false;
    }
    const cf::TextNode* properties = &object->children[kExchangePropertiesIndex];
    if (!properties->isList() || properties->children.size() < 5) {
        setError(error, u"Неожиданная структура свойств плана обмена");
        return false;
    }
    info->name = properties->children[2].scalar();
    info->synonym.clear();
    if (properties->children[3].isList()) {
        for (const cf::TextNode& part : properties->children[3].children) {
            if (part.isString() && part.value != u"ru") {
                info->synonym = part.value;
            }
        }
    }
    info->comment = properties->children[4].scalar();
    info->codeLength = static_cast<std::uint32_t>(
        std::max<std::int64_t>(0, object->children[kExchangeCodeLengthIndex].toInteger()));
    info->descriptionLength = static_cast<std::uint32_t>(
        std::max<std::int64_t>(0, object->children[kExchangeDescriptionLengthIndex].toInteger()));
    info->distributedInfoBase = object->children[kExchangeDistributedIndex].toInteger() != 0;
    info->includeConfigurationExtensions =
        object->children[kExchangeExtensionsIndex].toInteger() != 0;
    return true;
}

void setExchangePlanProperties(cf::TextNode& root, const ExchangePlanInfo& info) {
    cf::TextNode* object = &root.children[1];
    cf::TextNode* properties = &object->children[kExchangePropertiesIndex];
    setString(properties->children[2], info.name);
    setLocalized(properties->children[3], info.synonym);
    setString(properties->children[4], info.comment);
    setScalar(object->children[kExchangeCodeLengthIndex], numberText(info.codeLength));
    setScalar(object->children[kExchangeDescriptionLengthIndex], numberText(info.descriptionLength));
    setScalar(object->children[kExchangeDistributedIndex], info.distributedInfoBase ? u"1" : u"0");
    setScalar(object->children[kExchangeExtensionsIndex],
              info.includeConfigurationExtensions ? u"1" : u"0");
}

bool validateExchangePlanLengths(const ExchangePlanDraft& draft, std::u16string* error) {
    if (draft.codeLength > 10) {
        setError(error, u"Длина кода плана обмена должна быть от 0 до 10");
        return false;
    }
    if (draft.descriptionLength > 150) {
        setError(error, u"Длина наименования плана обмена должна быть от 0 до 150");
        return false;
    }
    if (draft.includeConfigurationExtensions && !draft.distributedInfoBase) {
        setError(error, u"Регистрация изменений конфигурации доступна только для "
                        u"распределённой информационной базы");
        return false;
    }
    return true;
}

/// Виды объектов, которые можно включить в состав плана обмена.  Ключ —
/// префикс пути XML (`Catalog`), значение — GUID списка класса в `CONFIG`.
struct ExchangeContentClass {
    const char16_t* prefix;
    const char16_t* classId;
};

constexpr ExchangeContentClass kExchangeContentClasses[] = {
    {u"Catalog", u"cf4abea6-37b2-11d4-940f-008048da11f9"},
    {u"Document", u"061d872a-5787-460e-95ac-ed74ea3a3e84"},
    {u"Constant", u"0195e80c-b157-11d4-9435-004095e12fc7"},
    {u"InformationRegister", u"13134201-f60b-11d5-a3c7-0050bae0a776"},
    {u"AccumulationRegister", u"b64d9a40-1642-11d6-a3c7-0050bae0a776"},
    {u"AccountingRegister", u"2deed9b8-0056-4ffe-a473-c20a6c32a0bc"},
    {u"CalculationRegister", u"f2de87a8-64e5-45eb-a22d-b3aedab050e7"},
    {u"ExchangePlan", u"857c4a91-e5f4-4fac-86ec-787626f1c108"},
    {u"BusinessProcess", u"fcd3404e-1523-48ce-9bc0-ecdb822684a1"},
    {u"Task", u"3e63355c-1378-4953-be9b-1deb5fb6bec5"},
    {u"ChartOfAccounts", u"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed"},
    {u"ChartOfCharacteristicTypes", u"82a1b659-b220-4d94-a9bd-14d757b95a48"},
    {u"ChartOfCalculationTypes", u"30b100d6-b29f-47ac-aec7-cb8ca8a54767"},
};

const ExchangeContentClass* contentClassByPrefix(std::u16string_view prefix) {
    for (const ExchangeContentClass& entry : kExchangeContentClasses) {
        if (v8::base::equalsIgnoreCase(prefix, entry.prefix)) {
            return &entry;
        }
    }
    // Русские синонимы видов — удобны для CLI и диалога.
    struct Alias {
        const char16_t* alias;
        const char16_t* prefix;
    };
    constexpr Alias aliases[] = {
        {u"Справочник", u"Catalog"},
        {u"Документ", u"Document"},
        {u"Константа", u"Constant"},
        {u"РегистрСведений", u"InformationRegister"},
        {u"РегистрНакопления", u"AccumulationRegister"},
        {u"РегистрБухгалтерии", u"AccountingRegister"},
        {u"РегистрРасчета", u"CalculationRegister"},
        {u"ПланОбмена", u"ExchangePlan"},
    };
    for (const Alias& alias : aliases) {
        if (v8::base::equalsIgnoreCase(prefix, alias.alias)) {
            return contentClassByPrefix(alias.prefix);
        }
    }
    return nullptr;
}

std::optional<std::u16string> contentObjectNameByUuid(const std::vector<FileRow>& rows,
                                                     const std::u16string& configText,
                                                     std::u16string_view uuid) {
    for (const ExchangeContentClass& entry : kExchangeContentClasses) {
        std::u16string listError;
        const std::vector<std::u16string> uuids =
            classListUuids(configText, entry.classId, &listError);
        if (!listError.empty()) {
            continue;
        }
        for (const std::u16string& candidate : uuids) {
            if (!v8::base::equalsIgnoreCase(candidate, uuid)) {
                continue;
            }
            const FileRow* row = findFile(rows, candidate);
            if (row == nullptr) {
                continue;
            }
            const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
            if (!text.has_value()) {
                continue;
            }
            DescriptorSpans spans;
            if (locateDescriptor(*text, candidate, spans, nullptr)) {
                return std::u16string(entry.prefix) + u"." + spans.name;
            }
        }
    }
    return std::nullopt;
}

std::optional<std::u16string> contentObjectUuidByName(const std::vector<FileRow>& rows,
                                                     const std::u16string& configText,
                                                     std::u16string_view prefix,
                                                     std::u16string_view name) {
    const ExchangeContentClass* entry = contentClassByPrefix(prefix);
    if (entry == nullptr) {
        return std::nullopt;
    }
    std::u16string listError;
    const std::vector<std::u16string> uuids = classListUuids(configText, entry->classId, &listError);
    if (!listError.empty()) {
        return std::nullopt;
    }
    for (const std::u16string& candidate : uuids) {
        const FileRow* row = findFile(rows, candidate);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        if (!text.has_value()) {
            continue;
        }
        DescriptorSpans spans;
        if (locateDescriptor(*text, candidate, spans, nullptr) &&
            v8::base::equalsIgnoreCase(spans.name, name)) {
            return candidate;
        }
    }
    return std::nullopt;
}

/// Разрешает элементы состава в UUID объектов.  Если UUID уже известен
/// (состав прочитан из базы), имя можно не разбирать; это сохраняет состав
/// даже при переименовании объекта в будущем.
bool resolveExchangePlanContent(const std::vector<FileRow>& rows,
                                const std::u16string& configText,
                                const std::vector<ExchangePlanContentItem>& items,
                                std::vector<ExchangePlanContentItem>* resolved,
                                std::u16string* error) {
    resolved->clear();
    for (const ExchangePlanContentItem& item : items) {
        ExchangePlanContentItem result;
        result.autoRecord = item.autoRecord;
        if (!item.uuid.empty()) {
            result.uuid = item.uuid;
            result.metadata = item.metadata;
            resolved->push_back(std::move(result));
            continue;
        }
        std::u16string metadata = v8::base::trim(item.metadata);
        if (metadata.empty()) {
            setError(error, u"Пустой объект в составе плана обмена");
            return false;
        }
        // Необязательный суффикс `:allow`/`:deny` понимается и здесь, чтобы
        // один и тот же текст работал в CLI и в диалоге.
        bool autoRecord = result.autoRecord;
        const std::size_t colon = metadata.rfind(u':');
        if (colon != std::u16string::npos) {
            const std::u16string suffix = v8::base::trim(metadata.substr(colon + 1));
            if (v8::base::equalsIgnoreCase(suffix, u"allow") ||
                v8::base::equalsIgnoreCase(suffix, u"авто") ||
                v8::base::equalsIgnoreCase(suffix, u"да")) {
                autoRecord = true;
                metadata = v8::base::trim(metadata.substr(0, colon));
            } else if (v8::base::equalsIgnoreCase(suffix, u"deny") ||
                       v8::base::equalsIgnoreCase(suffix, u"нет")) {
                autoRecord = false;
                metadata = v8::base::trim(metadata.substr(0, colon));
            }
        }
        const std::size_t dot = metadata.find(u'.');
        if (dot == std::u16string::npos) {
            setError(error, u"В составе плана обмена нужен путь вида Catalog.Имя: " + metadata);
            return false;
        }
        const std::u16string prefix = metadata.substr(0, dot);
        const std::u16string name = metadata.substr(dot + 1);
        const std::optional<std::u16string> uuid =
            contentObjectUuidByName(rows, configText, prefix, name);
        if (!uuid.has_value()) {
            setError(error, u"Объект состава не найден: " + metadata);
            return false;
        }
        result.uuid = *uuid;
        result.metadata = metadata;
        result.autoRecord = autoRecord;
        resolved->push_back(std::move(result));
    }
    return true;
}

std::u16string buildExchangePlanContentText(const std::vector<ExchangePlanContentItem>& items) {
    std::u16string text = u"{2," + numberText(items.size());
    for (const ExchangePlanContentItem& item : items) {
        text += u"," + item.uuid + u"," + (item.autoRecord ? u"1" : u"0");
    }
    text += u",0}";
    return text;
}

bool parseExchangePlanContentText(std::u16string_view text,
                                  const std::vector<FileRow>& rows,
                                  const std::u16string& configText,
                                  std::vector<ExchangePlanContentItem>* items,
                                  std::u16string* error) {
    items->clear();
    cf::TextNode root;
    if (!cf::parseText(text, root, nullptr) || !root.isList() || root.children.size() < 3 ||
        root.children[0].toInteger() != 2) {
        setError(error, u"Не удалось разобрать состав плана обмена");
        return false;
    }
    const std::uint64_t count = root.children[1].toInteger();
    if (root.children.size() < 2 + count * 2 + 1) {
        setError(error, u"Состав плана обмена короче заявленного числа объектов");
        return false;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        const std::size_t index = 2 + static_cast<std::size_t>(i) * 2;
        ExchangePlanContentItem item;
        item.uuid = root.children[index].scalar();
        item.autoRecord = root.children[index + 1].toInteger() != 0;
        const std::optional<std::u16string> metadata =
            contentObjectNameByUuid(rows, configText, item.uuid);
        item.metadata = metadata.value_or(item.uuid);
        items->push_back(std::move(item));
    }
    return true;
}

/// Имена всех планов обмена из списка класса; описатели, которые не удалось
/// разобрать, пропускаются — они не должны блокировать создание нового.
bool exchangePlanNameTaken(const std::vector<FileRow>& rows,
                           const std::vector<std::u16string>& uuids,
                           std::u16string_view name, std::u16string_view exceptUuid) {
    for (const std::u16string& uuid : uuids) {
        if (!exceptUuid.empty() && v8::base::equalsIgnoreCase(uuid, exceptUuid)) {
            continue;
        }
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, nullptr);
        ExchangePlanInfo info;
        if (text.has_value() && parseExchangePlanText(*text, &info, nullptr) &&
            v8::base::equalsIgnoreCase(info.name, name)) {
            return true;
        }
    }
    return false;
}

/// Есть ли у плана обмена физическая таблица узлов: её номер лежит в
/// `DBNames` под видом `Node` (ADR-0122).  После создания таблицы смена длин
/// кода и наименования требует перестройки полей и индексов, которую движок
/// пока не делает, — такую правку выполняет платформа.
bool exchangePlanTableExists(DatabaseEditor& editor, const std::u16string& planUuid,
                             bool* exists, std::u16string* error) {
    *exists = false;
    std::u16string dbNamesText;
    std::uint32_t record = 0;
    if (!readDbNames(editor, dbNamesText, record, error)) {
        return false;
    }
    for (const DbNameEntry& entry : parseDbNameEntries(dbNamesText)) {
        if (entry.kind == u"Node" && entry.guid == planUuid) {
            *exists = true;
            return true;
        }
    }
    return true;
}

/// Формы плана обмена: их uuid перечислены в коллекции `87c509ab-…` его
/// описателя.  Объявлено здесь: удаление плана чистит и формы (ADR-0122).
std::vector<std::u16string> exchangePlanFormUuids(std::u16string_view text);

}  // namespace

/// Применяет CONFIGSAVE нативно, если в ней есть строки: работа с планом
/// обмена не должна требовать платформы 1С.
bool applyPendingConfigurationIfAny(DatabaseEditor& editor, std::u16string* error) {
    const Table* staged = editor.findTable(kStagedTable);
    if (staged == nullptr) {
        return true;
    }
    std::vector<FileRow> stagedRows;
    if (!readFileRows(*staged, stagedRows, error)) {
        return false;
    }
    if (stagedRows.empty()) {
        return true;
    }
    ApplyResult applied;
    return applyStagedConfiguration(editor, &applied, error);
}

namespace {

/// Описатель физической таблицы узлов плана обмена: стандартные поля, затем
/// поля реквизитов (замер 8.3.27, ADR-0122).  Формат тот же, что у таблицы
/// справочника, но с префиксом `_Node`.
std::u16string buildExchangePlanNodeDescriptor(std::uint32_t number,
                                               const ExchangePlanInfo& info,
                                               const std::vector<std::u16string>& fieldLines) {
    const std::u16string table = u"_Node" + numberText(number);
    const std::u16string crlf = u"\n";
    std::u16string text;
    text += u"{\"" + table + u"\",0," + crlf;
    text += u"{\"Fields\"," + crlf;
    text += u"{\"_IDRREF\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_VERSION\",\"RV\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_MARKED\",\"L\",0,0,0,\"CS\"}," + crlf;
    text += u"{\"_CODE\",\"NVC\",0," + numberText(info.codeLength) + u",0,\"CI\"}," + crlf;
    text += u"{\"_DESCRIPTION\",\"NVC\",0," + numberText(info.descriptionLength) + u",0,\"CI\"}," +
            crlf;
    text += u"{\"_SENTNO\",\"N\",0,10,0,\"CS\"}," + crlf;
    text += u"{\"_RECEIVEDNO\",\"N\",0,10,0,\"CS\"}," + crlf;
    text += u"{\"_PREDEFINEDID\",\"B\",0,16,0,\"CS\"}," + crlf;
    text += u"{\"_LASTUPDATE\",\"DT\",0,0,0,\"CS\"}";
    for (const std::u16string& line : fieldLines) {
        text += u"," + crlf + line;
    }
    text += crlf;
    text += u"}," + crlf;
    text += u"{\"Indexes\"," + crlf;
    text += u"{\"_IDRREFIDX\",1," + crlf + u"{\"_IDRREF\",16}" + crlf + u"}," + crlf;
    text += u"{\"_NODE" + numberText(number) + u"_1\",0," + crlf +
            u"{\"_PREDEFINEDID\",16}" + crlf + u"}," + crlf;
    text += u"{\"_NODE" + numberText(number) + u"_2\",1," + crlf +
            u"{\"_CODE\"," + numberText(info.codeLength) + u"}," + crlf +
            u"{\"_IDRREF\",16}" + crlf + u"}," + crlf;
    text += u"{\"_NODE" + numberText(number) + u"_3\",1," + crlf +
            u"{\"_DESCRIPTION\"," + numberText(info.descriptionLength) + u"}," + crlf +
            u"{\"_IDRREF\",16}" + crlf + u"}" + crlf;
    text += u"}," + crlf;
    text += u"{\"Recordlock\",\"0\"}," + crlf;
    text += u"{\"Files\",0,0,0}" + crlf;
    text += u"}";
    return text;
}

/// Строка поля-строки в `DBSCHEMA`: длина лежит в старшем бите числа.
std::u16string planSchemaStringField(const std::u16string& name, std::uint32_t length) {
    return u"{\"" + name + u"\",0,\r\n{1,\r\n{\"S\"," +
           numberText(0x80000000ull + length) + u",0,\"\",0}\r\n},\"\",0}";
}

/// Запись `DBSCHEMA` таблицы узлов плана; поля реквизитов добавляются к
/// готовой записи тем же `addSchemaFieldByName`, что и у справочника.
std::u16string buildExchangePlanNodeSchemaEntry(std::uint32_t number,
                                                const ExchangePlanInfo& info) {
    const std::u16string crlf = u"\r\n";
    std::u16string text;
    text += u"{\"Node" + numberText(number) + u"\",\"N\"," + numberText(number) +
            u",\"\"," + crlf;
    text += u"{9," + crlf;
    text += u"{\"ID\",0," + crlf + u"{1," + crlf + u"{\"R\",0,0,\"Node" +
            numberText(number) + u"\",2}" + crlf + u"},\"\",0}," + crlf;
    text += u"{\"Version\",0," + crlf + u"{1," + crlf + u"{\"V\",0,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += u"{\"Marked\",0," + crlf + u"{1," + crlf + u"{\"L\",0,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += planSchemaStringField(u"Code", info.codeLength) + u"," + crlf;
    text += planSchemaStringField(u"Description", info.descriptionLength) + u"," + crlf;
    text += u"{\"SentNo\",0," + crlf + u"{1," + crlf + u"{\"N\",10,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += u"{\"ReceivedNo\",0," + crlf + u"{1," + crlf + u"{\"N\",10,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += u"{\"PredefinedID\",0," + crlf + u"{1," + crlf + u"{\"B\",16,0,\"\",0}" + crlf +
            u"},\"\",0}," + crlf;
    text += u"{\"LastUpdate\",0," + crlf + u"{1," + crlf + u"{\"T\",0,0,\"\",0}" + crlf +
            u"},\"\",0}" + crlf;
    text += u"},{0}," + crlf;
    text += u"{3," + crlf;
    text += u"{\"PredefinedID\",0," + crlf + u"{1,\"PredefinedID\"},0,0,0," + crlf +
            u"{0},0,0}," + crlf;
    text += u"{\"Code\",1," + crlf + u"{2,\"Code\",\"ID\"},0,0,0," + crlf +
            u"{0},0,0}," + crlf;
    text += u"{\"Descr\",1," + crlf + u"{2,\"Description\",\"ID\"},0,0,0," + crlf +
            u"{0},0,0}" + crlf;
    text += u"},1,\"R\"," + crlf + u"{0}," + crlf + u"{0},\"\",0,0}";
    return text;
}

bool createExchangePlanNodeTable(DatabaseEditor& editor, const std::vector<FileRow>& rows,
                                 const std::u16string& planUuid, std::u16string_view planText,
                                 const std::map<std::u16string, std::u16string>& referenceTables,
                                 std::uint32_t* tableNumber, std::u16string* error) {
    std::u16string dbNamesText;
    std::uint32_t dbNamesRecord = 0;
    if (!readDbNames(editor, dbNamesText, dbNamesRecord, error)) {
        return false;
    }
    ListBounds bounds;
    if (!findTwoLevelList(dbNamesText, bounds, error)) {
        return false;
    }
    {
        const std::vector<DbNameEntry> existing = parseDbNameEntries(dbNamesText);
        for (const DbNameEntry& entry : existing) {
            if (entry.kind == u"Node" && entry.guid == planUuid) {
                if (tableNumber != nullptr) {
                    *tableNumber = entry.number;
                }
                return true;
            }
        }
    }
    ExchangePlanInfo info;
    info.uuid = planUuid;
    if (!parseExchangePlanText(planText, &info, error)) {
        return false;
    }
    std::vector<AttributeResult> attributes;
    std::vector<ValueSpan> items;
    if (collectExchangePlanAttributeItems(planText, &items)) {
        for (const ValueSpan& item : items) {
            AttributeResult attribute;
            if (!parseAttributeItem(
                    std::u16string_view(planText).substr(item.start, item.end - item.start),
                    &attribute)) {
                continue;
            }
            if (attribute.kind == AttributeKind::Reference && !isCompositeReference(attribute) &&
                attribute.referenceTable.empty()) {
                const auto found = referenceTables.find(attribute.referenceTypeUuid);
                if (found != referenceTables.end()) {
                    attribute.referenceTable = found->second;
                }
            }
            if (attribute.kind == AttributeKind::Reference && !isCompositeReference(attribute) &&
                attribute.referenceTable.empty()) {
                setError(error, u"Не найден справочник для ссылочного реквизита плана обмена «" +
                                    attribute.name + u"»");
                return false;
            }
            attributes.push_back(std::move(attribute));
        }
    }
    // Номер таблицы — следующий за счётчиком `DBNames`; поля реквизитов идут
    // подряд за ним (замер 8.3.27: `Node53`, `Fld54`, `Fld55`).
    const auto table = static_cast<std::uint32_t>(counterAt(dbNamesText, bounds.outerStart) + 1);
    const std::u16string tableName = u"_Node" + numberText(table);
    if (editor.findTable(tableName) != nullptr) {
        setError(error, u"Таблица " + tableName + u" уже есть в базе");
        return false;
    }
    std::vector<std::pair<std::uint32_t, const AttributeResult*>> fields;
    std::vector<std::u16string> fieldLines;
    std::uint32_t number = table;
    for (const AttributeResult& attribute : attributes) {
        const std::uint32_t fieldNumber = ++number;
        fields.emplace_back(fieldNumber, &attribute);
        for (const std::u16string& line : attributeFieldLines(fieldNumber, attribute)) {
            fieldLines.push_back(line);
        }
    }
    v8::storage::NewTableSpec spec;
    spec.descriptor = buildExchangePlanNodeDescriptor(table, info, fieldLines);
    spec.indexes = {{16, true},
                    {16, false},
                    {stringKeyWidth(info.codeLength) + 16, true},
                    {stringKeyWidth(info.descriptionLength) + 16, true}};
    v8::storage::TableLocations locations;
    if (!editor.createTable(spec, &locations, error)) {
        return false;
    }
    std::u16string schemaEntry = buildExchangePlanNodeSchemaEntry(table, info);
    const std::u16string schemaTableName = u"Node" + numberText(table);
    for (const auto& [fieldNumber, attribute] : fields) {
        const std::optional<std::u16string> updated = addSchemaFieldByName(
            schemaEntry, schemaTableName,
            attributeTableDraft(u"Fld" + numberText(fieldNumber), *attribute), error);
        if (!updated.has_value()) {
            return false;
        }
        schemaEntry = *updated;
    }
    if (!addSchemaEntryText(editor, schemaEntry, error)) {
        return false;
    }
    // `DBNames`: строка таблицы и строки полей; счётчик — последний занятый
    // номер, внутренний — число записей (как у платформы).
    std::u16string updatedNames = dbNamesText;
    updatedNames = appendDbNamesEntryText(
        updatedNames, u"{" + planUuid + u",\"Node\"," + numberText(table) + u"}");
    std::uint32_t lastNumber = table;
    for (const auto& [fieldNumber, attribute] : fields) {
        updatedNames = appendDbNamesEntryText(
            updatedNames, u"{" + attribute->uuid + u",\"Fld\"," + numberText(fieldNumber) + u"}");
        lastNumber = fieldNumber;
    }
    const std::uint32_t entries =
        static_cast<std::uint32_t>(counterAt(dbNamesText, bounds.innerStart)) + 1 +
        static_cast<std::uint32_t>(fields.size());
    updatedNames = setDbNamesCounters(updatedNames, lastNumber, entries);
    const std::vector<std::uint8_t> payload = encodePayload(updatedNames);
    if (!editor.setBlob(kParamsTable, dbNamesRecord, u"BINARYDATA",
                        v8::storage::deflateStored(payload), error)) {
        return false;
    }
    std::size_t reset = 0;
    if (!resetDerivedCaches(editor, &reset, error)) {
        return false;
    }
    (void)rows;
    if (tableNumber != nullptr) {
        *tableNumber = table;
    }
    return true;
}

}  // namespace

bool addExchangePlan(DatabaseEditor& editor, const ExchangePlanDraft& draft,
                     ExchangePlanResult* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidCatalogName(name, error)) {
        return false;
    }
    if (!validateExchangePlanLengths(draft, error)) {
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    // applyStagedConfiguration мог заменить рабочую копию — перечитываем.
    table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    bool configurationCreated = false;
    std::size_t bootstrappedCaches = 0;
    if (findFile(rows, kRootFile) == nullptr) {
        if (!ensureConfiguration(editor, &configurationCreated, &bootstrappedCaches, error)) {
            return false;
        }
        const Table* updated = editor.findTable(kConfigTable);
        if (updated == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
            return false;
        }
        rows.clear();
        if (!readFileRows(*updated, rows, error)) {
            return false;
        }
    }
    std::u16string configText;
    const FileRow* configRow = nullptr;
    if (!loadConfigRowText(rows, &configText, &configRow, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> existing =
        classListUuids(configText, kExchangePlansClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    if (exchangePlanNameTaken(rows, existing, name, {})) {
        setError(error, u"План обмена «" + name + u"» уже есть в конфигурации");
        return false;
    }

    ExchangePlanInfo info;
    info.name = name;
    info.synonym = draft.synonym;
    info.comment = draft.comment;
    info.codeLength = draft.codeLength;
    info.descriptionLength = draft.descriptionLength;
    info.distributedInfoBase = draft.distributedInfoBase;
    info.includeConfigurationExtensions = draft.includeConfigurationExtensions;
    std::vector<ExchangePlanContentItem> content;
    if (!resolveExchangePlanContent(rows, configText, draft.content, &content, error)) {
        return false;
    }
    info.content = content;

    cf::TextNode root;
    if (!cf::parseText(kExchangePlanTemplate, root, nullptr)) {
        setError(error, u"Не удалось разобрать шаблон плана обмена");
        return false;
    }
    const std::u16string uuid = v8::base::Guid::generate().toString();
    cf::TextNode* object = &root.children[1];
    // Одиннадцать UUID внутренней информации: пять пар типов и узел обмена.
    for (std::size_t i = 1; i <= 11; ++i) {
        setScalar(object->children[i], v8::base::Guid::generate().toString());
    }
    cf::TextNode* header = &object->children[kExchangePropertiesIndex].children[1];
    setScalar(header->children[2], uuid);
    setExchangePlanProperties(root, info);
    std::u16string descriptor;
    renderTextNode(root, descriptor);

    const std::optional<std::u16string> updatedConfig =
        addToClassList(configText, kExchangePlansClass, uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersionsBase =
        addVersionEntry(*versionsText, uuid, v8::base::Guid::generate().toString(), error);
    if (!updatedVersionsBase.has_value()) {
        return false;
    }
    std::optional<std::u16string> updatedVersions = updatedVersionsBase;
    if (!content.empty()) {
        updatedVersions = addVersionEntry(*updatedVersions, uuid + u".1",
                                          v8::base::Guid::generate().toString(), error);
        if (!updatedVersions.has_value()) {
            return false;
        }
    }
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!appendFileRow(editor, kConfigTable, uuid, u"0", numberText(descriptorPayload.size()),
                       u"0", v8::storage::deflateStored(descriptorPayload), error)) {
        return false;
    }
    if (!content.empty()) {
        const std::u16string contentText = buildExchangePlanContentText(content);
        const std::vector<std::uint8_t> contentPayload = encodePayload(contentText);
        if (!appendFileRow(editor, kConfigTable, uuid + u".1", u"0",
                           numberText(contentPayload.size()), u"0",
                           v8::storage::deflateStored(contentPayload), error)) {
            return false;
        }
    }
    // Физическая таблица узлов создаётся сразу: иначе реквизиты плана некуда
    // писать, а платформа уже существующую базу не перестраивает (ADR-0122).
    std::uint32_t nodeTable = 0;
    if (!createExchangePlanNodeTable(editor, rows, uuid, descriptor, {}, &nodeTable, error)) {
        return false;
    }
    std::size_t removedCaches = bootstrappedCaches;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = uuid;
        result->name = name;
        result->tableNumber = nodeTable;
        result->tableName = u"_Node" + numberText(nodeTable);
        result->configurationCreated = configurationCreated;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool listExchangePlans(const std::filesystem::path& databasePath,
                       std::vector<ExchangePlanInfo>* plans, std::u16string* error) {
    plans->clear();
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    const Table* table = database->findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    std::u16string configText;
    if (!loadConfigRowText(rows, &configText, nullptr, error)) {
        return false;
    }
    std::u16string listError;
    const std::vector<std::u16string> uuids =
        classListUuids(configText, kExchangePlansClass, &listError);
    if (!listError.empty()) {
        setError(error, listError);
        return false;
    }
    for (const std::u16string& uuid : uuids) {
        const FileRow* row = findFile(rows, uuid);
        if (row == nullptr) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row->stored, error);
        if (!text.has_value()) {
            return false;
        }
        ExchangePlanInfo info;
        info.uuid = uuid;
        if (!parseExchangePlanText(*text, &info, error)) {
            return false;
        }
        const FileRow* contentRow = findFile(rows, uuid + u".1");
        if (contentRow != nullptr) {
            const std::optional<std::u16string> contentText =
                decodePayload(contentRow->stored, error);
            if (!contentText.has_value()) {
                return false;
            }
            if (!parseExchangePlanContentText(*contentText, rows, configText, &info.content,
                                              error)) {
                return false;
            }
        }
        plans->push_back(std::move(info));
    }
    return true;
}

bool updateExchangePlan(DatabaseEditor& editor, const ExchangePlanUpdate& update,
                        ExchangePlanResult* result, std::u16string* error) {
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    if (update.uuid.empty()) {
        setError(error, u"Не указан uuid плана обмена");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    std::u16string updateConfigText;
    if (!loadConfigRowText(rows, &updateConfigText, nullptr, error)) {
        return false;
    }
    const FileRow* row = findFile(rows, update.uuid);
    if (row == nullptr) {
        setError(error, u"План обмена с uuid " + update.uuid + u" не найден");
        return false;
    }
    const std::optional<std::u16string> text = decodePayload(row->stored, error);
    if (!text.has_value()) {
        return false;
    }
    ExchangePlanInfo existing;
    existing.uuid = update.uuid;
    if (!parseExchangePlanText(*text, &existing, error)) {
        return false;
    }
    const FileRow* existingContentRow = findFile(rows, update.uuid + u".1");
    if (existingContentRow != nullptr) {
        const std::optional<std::u16string> contentText =
            decodePayload(existingContentRow->stored, error);
        if (!contentText.has_value()) {
            return false;
        }
        if (!parseExchangePlanContentText(*contentText, rows, updateConfigText, &existing.content,
                                          error)) {
            return false;
        }
    }
    ExchangePlanInfo next = existing;
    if (update.name.has_value()) {
        next.name = v8::base::trim(*update.name);
        if (!isValidCatalogName(next.name, error)) {
            return false;
        }
        if (!v8::base::equalsIgnoreCase(next.name, existing.name)) {
            std::u16string listError;
            const std::vector<std::u16string> existingUuids =
                classListUuids(updateConfigText, kExchangePlansClass, &listError);
            if (!listError.empty()) {
                setError(error, listError);
                return false;
            }
            if (exchangePlanNameTaken(rows, existingUuids, next.name, update.uuid)) {
                setError(error, u"План обмена «" + next.name + u"» уже есть в конфигурации");
                return false;
            }
        }
    }
    if (update.synonym.has_value()) {
        next.synonym = *update.synonym;
    }
    if (update.comment.has_value()) {
        next.comment = *update.comment;
    }
    if (update.codeLength.has_value()) {
        next.codeLength = *update.codeLength;
    }
    if (update.descriptionLength.has_value()) {
        next.descriptionLength = *update.descriptionLength;
    }
    if (update.distributedInfoBase.has_value()) {
        next.distributedInfoBase = *update.distributedInfoBase;
    }
    if (update.includeConfigurationExtensions.has_value()) {
        next.includeConfigurationExtensions = *update.includeConfigurationExtensions;
    }
    bool contentChanged = false;
    std::vector<ExchangePlanContentItem> content = existing.content;
    if (update.content.has_value()) {
        if (!resolveExchangePlanContent(rows, updateConfigText, *update.content, &content, error)) {
            return false;
        }
        contentChanged = true;
    }
    next.content = content;
    const ExchangePlanDraft draft{next.name, next.synonym, next.comment, next.codeLength,
                                  next.descriptionLength, next.distributedInfoBase,
                                  next.includeConfigurationExtensions, next.content};
    if (!validateExchangePlanLengths(draft, error)) {
        return false;
    }
    // Длины кода и наименования — это ширина полей `_CODE`/`_DESCRIPTION` и
    // ключей двух индексов таблицы узлов.  После её создания движок поля не
    // перестраивает: правку выполняет платформа (ревью v0.36.1).
    const bool codeLengthChanged =
        update.codeLength.has_value() && *update.codeLength != existing.codeLength;
    const bool descriptionLengthChanged =
        update.descriptionLength.has_value() && *update.descriptionLength != existing.descriptionLength;
    if (codeLengthChanged || descriptionLengthChanged) {
        bool tableExists = false;
        if (!exchangePlanTableExists(editor, update.uuid, &tableExists, error)) {
            return false;
        }
        if (tableExists) {
            setError(error,
                     u"Длину кода и наименования плана обмена с уже созданной таблицей узлов "
                     u"меняет платформа: движок поля и индексы не перестраивает");
            return false;
        }
    }
    cf::TextNode root;
    if (!cf::parseText(*text, root, nullptr)) {
        setError(error, u"Не удалось разобрать описатель плана обмена");
        return false;
    }
    setExchangePlanProperties(root, next);
    std::u16string descriptor;
    renderTextNode(root, descriptor);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    VersionsFile versions;
    if (!readVersions(*versionsText, versions, error)) {
        return false;
    }
    const auto touchVersion = [&](const std::u16string& name, bool present) {
        auto existingEntry = std::find_if(versions.files.begin(), versions.files.end(),
                                          [&](const auto& entry) {
                                              return v8::base::equalsIgnoreCase(entry.first,
                                                                                name);
                                          });
        if (!present) {
            if (existingEntry != versions.files.end()) {
                versions.files.erase(existingEntry);
            }
            return;
        }
        const std::u16string value = v8::base::Guid::generate().toString();
        if (existingEntry != versions.files.end()) {
            existingEntry->second = value;
        } else {
            versions.files.emplace_back(name, value);
        }
    };
    touchVersion(update.uuid, true);
    if (contentChanged) {
        touchVersion(update.uuid + u".1", !content.empty());
    }
    std::sort(versions.files.begin(), versions.files.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
    versions.configurationVersion = v8::base::Guid::generate().toString();
    const std::u16string updatedVersions = writeVersions(versions);
    const std::vector<std::uint8_t> descriptorPayload = encodePayload(descriptor);
    if (!replaceFileRow(editor, kConfigTable, *row,
                        v8::storage::deflateStored(descriptorPayload), descriptorPayload.size(),
                        error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    if (contentChanged) {
        const FileRow* contentRow = findFile(rows, update.uuid + u".1");
        if (content.empty()) {
            if (contentRow != nullptr &&
                !editor.deleteRecord(kConfigTable, contentRow->record, error)) {
                return false;
            }
        } else {
            const std::u16string contentText = buildExchangePlanContentText(content);
            const std::vector<std::uint8_t> contentPayload = encodePayload(contentText);
            if (contentRow != nullptr) {
                if (!replaceFileRow(editor, kConfigTable, *contentRow,
                                    v8::storage::deflateStored(contentPayload),
                                    contentPayload.size(), error)) {
                    return false;
                }
            } else if (!appendFileRow(editor, kConfigTable, update.uuid + u".1", u"0",
                                      numberText(contentPayload.size()), u"0",
                                      v8::storage::deflateStored(contentPayload), error)) {
                return false;
            }
        }
    }
    std::size_t removedCaches = 0;
    if (!resetStructuralCaches(editor, &removedCaches, error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = update.uuid;
        result->name = next.name;
        result->cachesReset = removedCaches;
    }
    return true;
}

bool removeExchangePlan(DatabaseEditor& editor, std::u16string_view uuid,
                        std::u16string* error) {
    if (!applyPendingConfigurationIfAny(editor, error)) {
        return false;
    }
    const std::u16string objectUuid = v8::base::trim(uuid);
    if (objectUuid.empty()) {
        setError(error, u"Не указан uuid плана обмена");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* objectRow = findFile(rows, objectUuid);
    if (objectRow == nullptr) {
        setError(error, u"План обмена с uuid " + objectUuid + u" не найден");
        return false;
    }
    const std::optional<std::u16string> descriptor = decodePayload(objectRow->stored, error);
    if (!descriptor.has_value()) {
        return false;
    }
    ExchangePlanInfo info;
    info.uuid = objectUuid;
    if (!parseExchangePlanText(*descriptor, &info, error)) {
        return false;
    }
    const FileRow* contentRow = findFile(rows, objectUuid + u".1");
    const FileRow* rootRow = findFile(rows, kRootFile);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (rootRow == nullptr || versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла root или versions");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!rootText.has_value() || !versionsText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    if (configRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid);
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    if (!configText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedConfig =
        removeFromClassList(*configText, kExchangePlansClass, objectUuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    VersionsFile versions;
    if (!readVersions(*versionsText, versions, error)) {
        return false;
    }
    versions.files.erase(
        std::remove_if(versions.files.begin(), versions.files.end(),
                       [&](const std::pair<std::u16string, std::u16string>& entry) {
                           return v8::base::equalsIgnoreCase(entry.first, objectUuid) ||
                                  v8::base::equalsIgnoreCase(entry.first, objectUuid + u".1");
                       }),
        versions.files.end());
    // Формы плана удаляются вместе с ним: иначе их описатели и записи
    // `versions` остаются сиротами, а поиск формы по имени в других видах
    // может наткнуться на такой описатель (ревью v0.36.1).
    const std::vector<std::u16string> formUuids = exchangePlanFormUuids(*descriptor);
    std::vector<std::u16string> formFiles;
    for (const std::u16string& formUuid : formUuids) {
        formFiles.push_back(formUuid);
        formFiles.push_back(formUuid + u".0");
    }
    versions.files.erase(
        std::remove_if(versions.files.begin(), versions.files.end(),
                       [&](const std::pair<std::u16string, std::u16string>& entry) {
                           for (const std::u16string& formFile : formFiles) {
                               if (v8::base::equalsIgnoreCase(entry.first, formFile)) {
                                   return true;
                               }
                           }
                           return false;
                       }),
        versions.files.end());
    const std::u16string newVersions = writeVersions(versions);
    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(newVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    if (!editor.deleteRecord(kConfigTable, objectRow->record, error)) {
        return false;
    }
    if (contentRow != nullptr && !editor.deleteRecord(kConfigTable, contentRow->record, error)) {
        return false;
    }
    for (const std::u16string& formFile : formFiles) {
        const FileRow* formRow = findFile(rows, formFile);
        if (formRow == nullptr) {
            continue;
        }
        if (!editor.deleteRecord(kConfigTable, formRow->record, error)) {
            return false;
        }
    }
    std::size_t removedCaches = 0;
    return resetStructuralCaches(editor, &removedCaches, error);
}

#include "exchange_plan_attributes.inc"
#include "exchange_plan_forms.inc"
#include "exchange_plan_tabulars.inc"
#include "exchange_plan_commands.inc"

#include "document_attributes.inc"
#include "document_tabulars.inc"
#include "document_forms.inc"
#include "document_journal_columns.inc"
#include "information_registers.inc"
#include "accumulation_registers.inc"
#include "charts_of_accounts.inc"
#include "charts_of_characteristic_types.inc"
#include "accounting_registers.inc"

#include "filter_criteria.inc"
#include "event_subscriptions.inc"
#include "scheduled_jobs.inc"

#include "object_kinds.inc"
#include "object_engine.inc"
#include "object_templates.inc"

bool readCommonModuleProperties(const std::filesystem::path& databasePath,
                                std::u16string_view name, CommonModuleDraft* properties,
                                std::u16string* error) {
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    const FileRow* objectRow = findCommonModuleFile(rows, v8::base::trim(name), error);
    if (objectRow == nullptr) {
        return false;
    }
    const std::optional<std::u16string> text = decodePayload(objectRow->stored, error);
    if (!text.has_value()) {
        return false;
    }
    CommonModuleDraft parsed;
    if (!parseCommonModuleText(*text, &parsed.name, &parsed.synonym, &parsed.comment,
                               &parsed.flags)) {
        setError(error, u"Не удалось разобрать свойства общего модуля");
        return false;
    }
    if (properties != nullptr) {
        *properties = std::move(parsed);
    }
    return true;
}

bool updateCommonModuleProperties(DatabaseEditor& editor, const CommonModuleUpdate& update,
                                  CommonModuleDraft* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(update.name);
    if (name.empty()) {
        setError(error, u"Не указано имя общего модуля");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* objectRow = findCommonModuleFile(rows, name, error);
    if (objectRow == nullptr) {
        return false;
    }
    const std::optional<std::u16string> text = decodePayload(objectRow->stored, error);
    if (!text.has_value()) {
        return false;
    }
    CommonModuleDraft current;
    if (!parseCommonModuleText(*text, &current.name, &current.synonym, &current.comment,
                               &current.flags)) {
        setError(error, u"Не удалось разобрать свойства общего модуля");
        return false;
    }
    CommonModuleDraft next = current;
    if (update.newName.has_value()) {
        const std::u16string newName = v8::base::trim(*update.newName);
        if (!isValidObjectName(newName)) {
            setError(error, u"Недопустимое имя общего модуля: «" + newName + u"»");
            return false;
        }
        if (!v8::base::equalsIgnoreCase(newName, current.name)) {
            for (const FileRow& row : rows) {
                if (!isBareGuidName(row.name)) {
                    continue;
                }
                const std::optional<std::u16string> otherText = decodePayload(row.stored, nullptr);
                if (!otherText.has_value()) {
                    continue;
                }
                const std::optional<std::u16string> otherName = commonModuleName(*otherText);
                if (otherName.has_value() &&
                    v8::base::equalsIgnoreCase(*otherName, newName)) {
                    setError(error, u"Объект с именем «" + newName + u"» уже есть в конфигурации");
                    return false;
                }
            }
        }
        next.name = newName;
    }
    if (update.synonym.has_value()) {
        next.synonym = *update.synonym;
    }
    if (update.comment.has_value()) {
        next.comment = *update.comment;
    }
    if (update.flags.has_value()) {
        next.flags = *update.flags;
    }
    const std::u16string objectText =
        buildCommonModuleText(next.name, objectRow->name,
                              next.synonym.empty() ? next.name : next.synonym, next.comment,
                              next.flags);
    const std::vector<std::uint8_t> payload = encodePayload(objectText);
    if (!replaceFileRow(editor, kConfigTable, *objectRow,
                        v8::storage::deflateStored(payload), payload.size(), error)) {
        return false;
    }
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow != nullptr) {
        const std::optional<std::u16string> versionsText =
            decodePayload(versionsRow->stored, error);
        if (!versionsText.has_value()) {
            return false;
        }
        const std::optional<std::u16string> updatedVersions =
            bumpVersionEntry(*versionsText, objectRow->name, error);
        if (!updatedVersions.has_value()) {
            return false;
        }
        const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
        if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                            v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                            error)) {
            return false;
        }
    }
    if (result != nullptr) {
        *result = next;
    }
    return true;
}

bool addCommonModule(DatabaseEditor& editor, const CommonModuleDraft& draft,
                     CommonModuleResult* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя общего модуля: «" + name +
                            u"» (буквы, цифры и _, первым символом не цифра)");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    if (const Table* staged = editor.findTable(kStagedTable)) {
        std::vector<FileRow> stagedRows;
        if (!readFileRows(*staged, stagedRows, error)) {
            return false;
        }
        if (!stagedRows.empty()) {
            setError(error,
                     u"В базе есть неприменённая конфигурация (CONFIGSAVE): примените её "
                     u"или уберите, затем повторите");
            return false;
        }
    }
    // Пустая база без конфигурации получает её этой же записью: общий модуль —
    // такая же первая правка, как справочник (ADR-0033, ADR-0085).  Строки
    // CONFIG после записи перечитываются: создание конфигурации пересобирает
    // представление таблиц, и указатель, взятый до неё, уже неверен.
    bool configurationCreated = false;
    std::size_t bootstrappedCaches = 0;
    if (findFile(rows, kRootFile) == nullptr) {
        if (!ensureConfiguration(editor, &configurationCreated, &bootstrappedCaches, error)) {
            return false;
        }
        const Table* updated = editor.findTable(kConfigTable);
        if (updated == nullptr) {
            setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
            return false;
        }
        rows.clear();
        if (!readFileRows(*updated, rows, error)) {
            return false;
        }
    }
    for (const FileRow& row : rows) {
        if (!isBareGuidName(row.name)) {
            continue;
        }
        const std::optional<std::u16string> text = decodePayload(row.stored, nullptr);
        if (text.has_value()) {
            const std::optional<std::u16string> existing = commonModuleName(*text);
            if (existing.has_value() && v8::base::equalsIgnoreCase(*existing, name)) {
                setError(error, u"Объект с именем «" + name + u"» уже есть в конфигурации");
                return false;
            }
        }
    }

    const FileRow* rootRow = findFile(rows, kRootFile);
    if (rootRow == nullptr) {
        setError(error, u"В базе нет файла root: создайте конфигурацию платформой");
        return false;
    }
    const std::optional<std::u16string> rootText = decodePayload(rootRow->stored, error);
    if (!rootText.has_value()) {
        return false;
    }
    const std::optional<std::u16string> configUuid = rootObjectUuid(*rootText);
    if (!configUuid.has_value()) {
        setError(error, u"Файл root не содержит идентификатор конфигурации");
        return false;
    }
    const FileRow* configRow = findFile(rows, *configUuid);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (configRow == nullptr || versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid + u" или versions");
        return false;
    }
    const std::optional<std::u16string> configText = decodePayload(configRow->stored, error);
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!configText.has_value() || !versionsText.has_value()) {
        return false;
    }

    const std::u16string uuid = v8::base::Guid::generate().toString();
    const std::u16string moduleElement = uuid + u".0";
    const std::u16string moduleText =
        draft.moduleText.empty() ? std::u16string() : v8::base::trim(draft.moduleText);
    std::u16string containerError;
    const std::vector<std::uint8_t> container =
        buildModuleContainer(textWithBom(kModuleInfoDefault), moduleText, &containerError);
    if (container.empty()) {
        setError(error, containerError);
        return false;
    }

    const std::u16string objectText =
        buildCommonModuleText(name, uuid, draft.synonym.empty() ? name : v8::base::trim(draft.synonym),
                              draft.comment, draft.flags);
    const std::optional<std::u16string> updatedConfig =
        addToClassList(*configText, kCommonModulesClassId, uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    std::optional<std::u16string> updatedVersions =
        addVersionEntry(*versionsText, uuid, v8::base::Guid::generate().toString(), error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    updatedVersions =
        addVersionEntry(*updatedVersions, moduleElement, v8::base::Guid::generate().toString(),
                        error);
    if (!updatedVersions.has_value()) {
        return false;
    }

    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    if (!replaceFileRow(editor, kConfigTable, *configRow,
                        v8::storage::deflateStored(configPayload), configPayload.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> objectPayload = encodePayload(objectText);
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(),
                        error)) {
        return false;
    }
    if (!appendFileRow(editor, kConfigTable, uuid, u"0", numberText(objectPayload.size()), u"0",
                       v8::storage::deflateStored(objectPayload), error)) {
        return false;
    }
    if (!appendFileRow(editor, kConfigTable, moduleElement, u"0", numberText(container.size()),
                       u"0", v8::storage::deflateStored(container), error)) {
        return false;
    }
    if (result != nullptr) {
        result->uuid = uuid;
        result->name = name;
        result->moduleElement = moduleElement;
        result->configurationCreated = configurationCreated;
        result->cachesReset = bootstrappedCaches;
    }
    return true;
}

bool updateCommonModule(DatabaseEditor& editor, std::u16string_view name, std::u16string_view text,
                        ModuleUpdateResult* result, std::u16string* error) {
    const std::u16string objectName = v8::base::trim(name);
    if (objectName.empty()) {
        setError(error, u"Не указано имя общего модуля");
        return false;
    }
    const Table* table = editor.findTable(kConfigTable);
    if (table == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> rows;
    if (!readFileRows(*table, rows, error)) {
        return false;
    }
    const FileRow* objectRow = findCommonModuleFile(rows, objectName, error);
    if (objectRow == nullptr) {
        return false;
    }
    const std::u16string elementName = objectRow->name + u".0";
    const FileRow* moduleRow = findFile(rows, elementName);

    std::vector<std::uint8_t> info = textWithBom(kModuleInfoDefault);
    if (moduleRow != nullptr) {
        const std::optional<std::vector<std::uint8_t>> payload =
            v8::storage::inflateRaw(moduleRow->stored, v8::storage::kDefaultInflateLimit, error);
        if (!payload.has_value()) {
            return false;
        }
        info = moduleInfoBytes(*payload);
    }
    std::u16string containerError;
    const std::vector<std::uint8_t> container = buildModuleContainer(info, text, &containerError);
    if (container.empty()) {
        setError(error, containerError);
        return false;
    }
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла versions");
        return false;
    }
    const std::optional<std::u16string> versionsText = decodePayload(versionsRow->stored, error);
    if (!versionsText.has_value()) {
        return false;
    }
    VersionsFile versions;
    const bool haveVersion =
        readVersions(*versionsText, versions, nullptr) &&
        std::any_of(versions.files.begin(), versions.files.end(),
                    [&](const auto& entry) { return entry.first == elementName; });
    const std::optional<std::u16string> updatedVersions =
        haveVersion ? bumpVersionEntry(*versionsText, elementName, error)
                    : addVersionEntry(*versionsText, elementName,
                                      v8::base::Guid::generate().toString(), error);
    if (!updatedVersions.has_value()) {
        return false;
    }
    const std::vector<std::uint8_t> stored = v8::storage::deflateStored(container);
    const bool created = moduleRow == nullptr;
    if (created) {
        if (!appendFileRow(editor, kConfigTable, elementName, u"0", numberText(container.size()),
                           u"0", stored, error)) {
            return false;
        }
    } else if (!replaceFileRow(editor, kConfigTable, *moduleRow, stored, container.size(), error)) {
        return false;
    }
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    if (!replaceFileRow(editor, kConfigTable, *versionsRow,
                        v8::storage::deflateStored(versionsPayload), versionsPayload.size(), error)) {
        return false;
    }
    if (result != nullptr) {
        result->elementName = elementName;
        result->text = std::u16string(text);
        result->created = created;
    }
    return true;
}

bool readCommonModule(const std::filesystem::path& databasePath, std::u16string_view name,
                      std::u16string* text, std::u16string* error) {
    const std::unique_ptr<Database> database = Database::open(databasePath, error);
    if (database == nullptr) {
        return false;
    }
    std::vector<FileRow> rows;
    if (currentFileTable(*database, &rows, error) == nullptr) {
        return false;
    }
    const FileRow* objectRow = findCommonModuleFile(rows, v8::base::trim(name), error);
    if (objectRow == nullptr) {
        return false;
    }
    const FileRow* moduleRow = findFile(rows, objectRow->name + u".0");
    if (moduleRow == nullptr) {
        if (text != nullptr) {
            text->clear();
        }
        return true;
    }
    const std::optional<std::vector<std::uint8_t>> payload =
        v8::storage::inflateRaw(moduleRow->stored, v8::storage::kDefaultInflateLimit, error);
    if (!payload.has_value()) {
        return false;
    }
    const std::optional<std::u16string> moduleText = decodeModulePayload(*payload);
    if (!moduleText.has_value()) {
        setError(error, u"Не удалось прочитать текст модуля");
        return false;
    }
    if (text != nullptr) {
        *text = *moduleText;
    }
    return true;
}

bool createInitialConfiguration(DatabaseEditor& editor, const ConfigurationDraft& draft,
                                ConfigurationWriteResult* result, std::u16string* error) {
    const Table* configTable = editor.findTable(kConfigTable);
    if (configTable == nullptr) {
        setError(error, u"В базе нет таблицы CONFIG — это не информационная база 1C");
        return false;
    }
    std::vector<FileRow> appliedRows;
    if (!readFileRows(*configTable, appliedRows, error)) {
        return false;
    }
    if (findFile(appliedRows, kRootFile) != nullptr) {
        setError(error, u"Конфигурация уже создана: в файловой базе есть применённая конфигурация");
        return false;
    }
    if (const Table* stagedTable = editor.findTable(kStagedTable)) {
        std::vector<FileRow> stagedRows;
        if (!readFileRows(*stagedTable, stagedRows, error)) {
            return false;
        }
        if (!stagedRows.empty()) {
            setError(error,
                     u"В базе есть неприменённая конфигурация (CONFIGSAVE): примените её "
                     u"платформой (1cv8 DESIGNER /UpdateDBCfg) или уберите, затем повторите");
            return false;
        }
    }

    const std::u16string name =
        draft.name.empty() ? std::u16string(kDefaultConfigurationName) : v8::base::trim(draft.name);
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя конфигурации: «" + name +
                            u"» (разрешены буквы, цифры и _, первым символом не цифра)");
        return false;
    }
    const std::u16string languageName = draft.languageName.empty()
                                            ? std::u16string(kDefaultLanguageName)
                                            : v8::base::trim(draft.languageName);
    if (languageName.empty() || languageName.size() > 80 ||
        languageName.find(u'"') != std::u16string::npos) {
        setError(error, u"Недопустимое имя языка: «" + languageName + u"»");
        return false;
    }
    const std::u16string languageCode = draft.languageCode.empty()
                                            ? std::u16string(kDefaultLanguageCode)
                                            : v8::base::trim(draft.languageCode);
    if (languageCode.empty() || languageCode.size() > 8 ||
        languageCode.find(u'"') != std::u16string::npos) {
        setError(error, u"Недопустимый код языка: «" + languageCode + u"»");
        return false;
    }

    std::u16string uuid = draft.uuid;
    if (uuid.empty()) {
        uuid = v8::base::Guid::generate().toString();
    } else if (!v8::base::Guid::parse(uuid).has_value()) {
        setError(error, u"Идентификатор «" + uuid + u"» не является UUID");
        return false;
    }
    std::u16string languageUuid = draft.languageUuid;
    if (languageUuid.empty()) {
        languageUuid = v8::base::Guid::generate().toString();
    } else if (!v8::base::Guid::parse(languageUuid).has_value()) {
        setError(error, u"Идентификатор языка «" + languageUuid + u"» не является UUID");
        return false;
    }
    if (uuid == languageUuid) {
        setError(error, u"Идентификатор конфигурации и идентификатор языка совпадают");
        return false;
    }

    // Версия конфигурации (последний элемент `versions`) меняется при каждом
    // сохранении конфигурации — и здесь она новая.
    VersionsFile versions;
    versions.format = u"1";
    versions.files = {
        {uuid, v8::base::Guid::generate().toString()},
        {languageUuid, v8::base::Guid::generate().toString()},
        {std::u16string(kRootFile), v8::base::Guid::generate().toString()},
        {std::u16string(kVersionFile), v8::base::Guid::generate().toString()},
        {std::u16string(kVersionsFile), v8::base::Guid::generate().toString()},
    };
    std::sort(versions.files.begin(), versions.files.end(),
              [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });
    versions.configurationVersion = v8::base::Guid::generate().toString();

    const std::u16string rootText = u"{2," + uuid + u",}";
    const std::u16string versionText = buildVersionFileText();
    const std::u16string versionsText = writeVersions(versions);
    const std::u16string configurationText = detail::configurationObjectText(
        name, uuid, v8::base::Guid::generate().toString(), languageUuid);
    const std::u16string languageText = buildLanguageText(languageName, languageCode, languageUuid);

    std::size_t removedCaches = 0;
    if (!resetDerivedCaches(editor, &removedCaches, error)) {
        return false;
    }

    // Один и тот же файл пишется как запись CONFIG: payload сжат stored-блоком
    // DEFLATE, `DATASIZE` — размер payload, `ATTRIBUTES` и `PARTNO` — нули, как
    // у остальных записей конфигурации.
    const auto writeFile = [&](std::u16string_view fileName, std::u16string_view text) {
        const std::vector<std::uint8_t> payload = encodePayload(text);
        const std::vector<std::uint8_t> packed = v8::storage::deflateStored(payload);
        // `DATASIZE` в CONFIG — длина именно сохранённого BLOB (deflate-потока),
        // а не распакованного текста.  Платформа сверяет её с BLOB и на
        // расхождении отвечает «Ошибка формата потока» (см. ADR-0086).
        return appendFileRow(editor, kConfigTable, std::u16string(fileName), u"0",
                             numberText(packed.size()), u"0", packed, error);
    };
    if (!writeFile(uuid, configurationText) || !writeFile(languageUuid, languageText) ||
        !writeFile(kRootFile, rootText) || !writeFile(kVersionFile, versionText) ||
        !writeFile(kVersionsFile, versionsText)) {
        return false;
    }

    if (result != nullptr) {
        result->name = name;
        result->uuid = uuid;
        result->languageUuid = languageUuid;
        result->cachesReset = removedCaches;
    }
    return true;
}

} // namespace v8::metadata
