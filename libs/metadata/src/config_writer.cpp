#include "v8/metadata/config_writer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <ctime>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "v8/base/guid.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/cf_text.h"
#include "v8/storage/deflate.h"
#include "v8/storage/inflate.h"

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
constexpr std::u16string_view kRootFile = u"root";
constexpr std::u16string_view kVersionsFile = u"versions";
/// Metadata class identifier of `Справочник` inside the configuration text.
constexpr std::u16string_view kCatalogClassId = u"cf4abea6-37b2-11d4-940f-008048da11f9";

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
std::optional<std::u16string> addToCatalogList(std::u16string_view configText,
                                               const std::u16string& uuid,
                                               std::u16string* error) {
    const std::u16string marker = u"{" + std::u16string(kCatalogClassId) + u",";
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
    std::sort(entries.begin(), entries.end());

    std::u16string list = u"{" + std::u16string(kCatalogClassId) + u"," + numberText(entries.size()) + u",";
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

/// Adds a `versions` entry (file name -> version UUID) keeping the list sorted
/// by name and the header count in sync.
std::optional<std::u16string> addVersionEntry(std::u16string_view versionsText,
                                              const std::u16string& name,
                                              const std::u16string& version,
                                              std::u16string* error) {
    std::u16string_view text = versionsText;
    std::size_t i = 0;
    auto skipSpace = [&]() {
        while (i < text.size() && (text[i] == u' ' || text[i] == u'\r' || text[i] == u'\n')) {
            ++i;
        }
    };
    auto token = [&]() -> std::optional<std::u16string> {
        skipSpace();
        if (i >= text.size()) {
            return std::nullopt;
        }
        if (text[i] == u'"') {
            std::u16string out;
            ++i;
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
        }
        const std::size_t start = i;
        while (i < text.size() && text[i] != u',' && text[i] != u'}') {
            ++i;
        }
        return std::u16string(text.substr(start, i - start));
    };
    auto expect = [&](char16_t expected) {
        skipSpace();
        if (i < text.size() && text[i] == expected) {
            ++i;
            return true;
        }
        return false;
    };

    if (!expect(u'{')) {
        setError(error, u"Файл versions не начинается со списка");
        return std::nullopt;
    }
    const std::optional<std::u16string> format = token();
    if (!format.has_value() || !expect(u',')) {
        setError(error, u"Не удалось прочитать заголовок файла versions");
        return std::nullopt;
    }
    const std::optional<std::u16string> countText = token();
    if (!countText.has_value() || !expect(u',')) {
        setError(error, u"Не удалось прочитать число записей versions");
        return std::nullopt;
    }
    std::uint64_t count = 0;
    for (const char16_t ch : *countText) {
        if (ch < u'0' || ch > u'9') {
            setError(error, u"Число записей versions не является числом");
            return std::nullopt;
        }
        count = count * 10 + static_cast<std::uint64_t>(ch - u'0');
    }

    std::vector<std::pair<std::u16string, std::u16string>> entries;
    while (true) {
        skipSpace();
        if (i >= text.size()) {
            setError(error, u"Файл versions не закрыт");
            return std::nullopt;
        }
        if (text[i] == u'}') {
            ++i;
            break;
        }
        const std::optional<std::u16string> fileName = token();
        if (!fileName.has_value() || !expect(u',')) {
            setError(error, u"Не удалось прочитать имя файла в versions");
            return std::nullopt;
        }
        const std::optional<std::u16string> fileVersion = token();
        if (!fileVersion.has_value()) {
            setError(error, u"Не удалось прочитать версию файла в versions");
            return std::nullopt;
        }
        entries.emplace_back(*fileName, *fileVersion);
        skipSpace();
        if (i < text.size() && text[i] == u',') {
            ++i;
        }
    }
    if (entries.size() != count) {
        setError(error, u"Число записей versions не совпадает с заголовком");
        return std::nullopt;
    }
    entries.emplace_back(name, version);
    std::stable_sort(entries.begin(), entries.end(),
                     [](const auto& lhs, const auto& rhs) { return lhs.first < rhs.first; });

    std::u16string result = u"{" + *format + u"," + numberText(entries.size()) + u",";
    for (std::size_t k = 0; k < entries.size(); ++k) {
        if (k != 0) {
            result += u",";
        }
        result += u"\"" + entries[k].first + u"\"," + entries[k].second;
    }
    result += u"}";
    return result;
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

/// Appends one row of a staged configuration (`CONFIGSAVE`) and stores its
/// already compressed payload.
bool appendStagedFile(DatabaseEditor& editor, std::u16string_view tableName,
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
    while (i < rootText.size() && (rootText[i] == u' ' || rootText[i] == u'\r' ||
                                   rootText[i] == u'\n')) {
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

} // namespace

bool addEmptyCatalog(DatabaseEditor& editor, const CatalogDraft& draft,
                     CatalogWriteResult* result, std::u16string* error) {
    const std::u16string name = v8::base::trim(draft.name);
    if (!isValidObjectName(name)) {
        setError(error, u"Недопустимое имя справочника: «" + name +
                            u"» (разрешены буквы, цифры и _, первым символом не цифра)");
        return false;
    }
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
    const FileRow* configRow = findFile(rows, *configUuid);
    const FileRow* versionsRow = findFile(rows, kVersionsFile);
    if (configRow == nullptr || versionsRow == nullptr) {
        setError(error, u"В конфигурации нет файла " + *configUuid +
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
        if (!isBareGuidName(row.name) || row.name == *configUuid) {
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
    const std::u16string catalogText = buildCatalogText(name, uuid, ids);
    const std::optional<std::u16string> updatedConfig =
        addToCatalogList(*configText, uuid, error);
    if (!updatedConfig.has_value()) {
        return false;
    }
    const std::optional<std::u16string> updatedVersions =
        addVersionEntry(*versionsText, uuid, v8::base::Guid::generate().toString(), error);
    if (!updatedVersions.has_value()) {
        return false;
    }

    const std::vector<std::uint8_t> configPayload = encodePayload(*updatedConfig);
    const std::vector<std::uint8_t> versionsPayload = encodePayload(*updatedVersions);
    const std::vector<std::uint8_t> catalogPayload = encodePayload(catalogText);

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
        if (!appendStagedFile(editor, kStagedTable, row.name, row.attributes, dataSize,
                              row.partNo, stored, error)) {
            return false;
        }
    }
    if (!appendStagedFile(editor, kStagedTable, uuid, u"0",
                          numberText(catalogPayload.size()), u"0", catalogPacked, error)) {
        return false;
    }

    if (result != nullptr) {
        result->uuid = uuid;
    }
    return true;
}

} // namespace v8::metadata
