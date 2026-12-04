// Утилита разработчика: снимает содержимое пустой файловой базы 1С 8.3.8,
// созданной платформой 8.3.27 (`1cv8 CREATEINFOBASE File=…`), и записывает его
// в `libs/storage/src/empty_base_content.cpp` — исходник, из которого
// `v8::storage::createEmptyDatabase` собирает такую же базу без платформы
// (ADR-0084).
//
// Что снимается:
//   * дескрипторы всех таблиц каталога корневого объекта (точный текст, узел
//     `{"Files",…}` заменён на нули: номера страниц выдаст писатель);
//   * текст `DBSCHEMA` (он же `CURRENTSCHEMA` в `SCHEMASTORAGE`) и служебное
//     BLOB-значение генерации схемы;
//   * файлы `PARAMS` постоянного содержания; три файла, которые платформа
//     генерирует для каждой базы заново (`log.inf`, `ibparams.inf`,
//     `DBNamesVersion-DBNames`), сохраняются шаблонами с `@GUID@`/`@U64@`;
//   * значения `IBVERSION` и `SCHEMASTORAGE` снимаются для сверки.
//
// Сборка и запуск (из корня репозитория, MSYS2/MinGW):
//
//   c++ -std=c++20 -O2 -municode \
//       -Ilibs/base/include -Ilibs/storage/include -Ilibs/storage/src \
//       tools/empty-base-content/main.cpp \
//       build/libs/storage/libv8_storage.a build/libs/base/libv8_base.a \
//       -o build/empty-base-content.exe
//
//   build/empty-base-content.exe <пустая-база.1CD> libs/storage/src/empty_base_content.cpp
//
// Базу-эталон платформа создаёт командой (достаточно `CREATEINFOBASE`,
// лицензия не требуется):
//
//   1cv8.exe CREATEINFOBASE File=C:\temp\empty
//
// Сама база в репозиторий не коммитится, коммитится только снятый исходник.

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "descriptor_text.h"
#include "index_key.h"
#include "v8/base/string_utils.h"
#include "v8/storage/database.h"
#include "v8/storage/inflate.h"

namespace {

using v8::storage::Database;
using v8::storage::Field;
using v8::storage::FieldType;
using v8::storage::Record;
using v8::storage::Table;
using v8::storage::Value;

constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";

/// Проверяет байты на BOM и возвращает текст без него.
std::string stripBom(std::string_view bytes) {
    if (bytes.size() >= kUtf8Bom.size() &&
        std::memcmp(bytes.data(), kUtf8Bom.data(), kUtf8Bom.size()) == 0) {
        return std::string(bytes.substr(kUtf8Bom.size()));
    }
    return std::string(bytes);
}

std::string escape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char ch : text) {
        switch (ch) {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\t':
            out += "\\t";
            break;
        case '\r':
            out += "\\r";
            break;
        default:
            out += ch;
            break;
        }
    }
    return out;
}

/// Записывает строковый литерал, разбитый по переводам строк на отдельные
/// литералы, чтобы исходник оставался читаемым.  `eol` — "\n" или "\r\n",
/// ровно как в тексте: байты сохраняются без добавлений.
void writeLiteral(std::ofstream& out, std::string_view text, std::string_view eol,
                  std::string_view indent) {
    const auto put = [&out](std::string_view piece) {
        out.write(piece.data(), static_cast<std::streamsize>(piece.size()));
    };
    if (text.empty()) {
        put(indent);
        put("\"\"");
        return;
    }
    std::size_t start = 0;
    while (true) {
        const std::size_t next = text.find(eol, start);
        const bool last = next == std::string_view::npos;
        const std::string_view line =
            last ? text.substr(start) : text.substr(start, next - start);
        put(indent);
        put("\"");
        put(escape(line));
        if (last) {
            put("\"");
            return;
        }
        put(eol.size() == 2 ? "\\r\\n" : "\\n");
        put("\"\n");
        start = next + eol.size();
    }
}

/// Заменяет первый GUID на `@GUID@`; возвращает false, если GUID не найден.
bool templateGuid(std::string& text) {
    static constexpr std::string_view kHex = "0123456789abcdefABCDEF";
    for (std::size_t i = 0; i + 36 <= text.size(); ++i) {
        bool ok = true;
        for (std::size_t k = 0; k < 36 && ok; ++k) {
            const char ch = text[i + k];
            if (k == 8 || k == 13 || k == 18 || k == 23) {
                ok = ch == '-';
            } else {
                ok = kHex.find(ch) != std::string_view::npos;
            }
        }
        if (ok) {
            text.replace(i, 36, "@GUID@");
            return true;
        }
    }
    return false;
}

/// Заменяет первое длинное число (12+ цифр) на `@U64@`.
bool templateLongNumber(std::string& text) {
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] < '0' || text[i] > '9') {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < text.size() && text[end] >= '0' && text[end] <= '9') {
            ++end;
        }
        if (end - i >= 12) {
            text.replace(i, end - i, "@U64@");
            return true;
        }
        i = end;
    }
    return false;
}

const Value* valueOf(const Table& table, const Record& record, std::u16string_view name) {
    for (std::size_t i = 0; i < table.fields().size() && i < record.values.size(); ++i) {
        if (table.fields()[i].name == name) {
            return &record.values[i];
        }
    }
    return nullptr;
}

/// Читает BLOB-поле и снимает deflate, если платформа его сжала.
bool readBlobValue(const Table& table, const Value& value, std::vector<std::uint8_t>* plain,
                   bool* compressed, std::u16string* error) {
    std::vector<std::uint8_t> stored;
    if (!table.readBlob(value.blob, stored, error)) {
        return false;
    }
    std::optional<std::vector<std::uint8_t>> inflated =
        v8::storage::inflateRaw(stored, v8::storage::kDefaultInflateLimit, nullptr);
    *compressed = inflated.has_value();
    *plain = inflated.has_value() ? std::move(*inflated) : std::move(stored);
    return true;
}

/// Одно BLOB-значение таблицы, прочитанное для сверки (IBVERSION и т. п.).
std::string readTextBlob(const Table& table, const Value& value, std::u16string* error) {
    std::vector<std::uint8_t> plain;
    bool compressed = false;
    if (!readBlobValue(table, value, &plain, &compressed, error)) {
        return {};
    }
    return stripBom(std::string_view(reinterpret_cast<const char*>(plain.data()), plain.size()));
}

struct TableOut {
    std::string name;
    std::string descriptor;
    bool hasBlobFile = false;
    std::vector<std::pair<std::uint32_t, bool>> indexes; // keyLength, unique
};

struct FileEntry {
    std::string name;
    std::string text;
    bool compressed = false;
};

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc < 3) {
        std::printf("usage: empty-base-content <пустая-база.1CD> <файл.cpp>\n");
        return 2;
    }
    std::u16string error;
    const std::unique_ptr<Database> database =
        Database::open(std::filesystem::path(argv[1]), &error);
    if (!database) {
        std::printf("не удалось открыть базу: %s\n", v8::base::toUtf8(error).c_str());
        return 1;
    }
    std::ofstream file(argv[2], std::ios::binary | std::ios::trunc);
    if (!file) {
        std::printf("не удалось создать файл\n");
        return 1;
    }

    // ---- Таблицы: дескрипторы и индексы ------------------------------------
    std::vector<TableOut> tables;
    std::size_t indexTotal = 0;
    for (const auto& table : database->tables()) {
        TableOut item;
        item.name = v8::base::toUtf8(table->name());
        item.descriptor = v8::storage::internal::withFilesNode(
            v8::base::toUtf8(table->descriptor()), 0, 0, 0);
        for (const Field& field : table->fields()) {
            if (field.type == FieldType::Memo || field.type == FieldType::Text ||
                field.type == FieldType::Image) {
                item.hasBlobFile = true;
            }
        }
        for (const auto& index : table->indexes()) {
            std::uint32_t keyLength = 0;
            for (const std::u16string& fieldName : index.fields) {
                const Field* field = table->findField(fieldName);
                if (field == nullptr) {
                    std::printf("поле не найдено в таблице %s\n", item.name.c_str());
                    return 1;
                }
                keyLength += v8::storage::fieldKeyWidth(*field);
            }
            item.indexes.emplace_back(keyLength, index.unique);
        }
        indexTotal += item.indexes.size();
        tables.push_back(std::move(item));
    }

    // ---- Содержимое PARAMS --------------------------------------------------
    std::map<std::string, FileEntry> params;
    if (const Table* table = database->findTable(u"PARAMS"); table != nullptr) {
        for (std::uint32_t i = 0; i < table->recordCount(); ++i) {
            Record record;
            if (!table->readRecord(i, record, &error) || record.deleted) {
                continue;
            }
            const Value* name = valueOf(*table, record, u"FILENAME");
            const Value* data = valueOf(*table, record, u"BINARYDATA");
            if (name == nullptr || data == nullptr) {
                continue;
            }
            std::vector<std::uint8_t> plain;
            bool compressed = false;
            if (!readBlobValue(*table, *data, &plain, &compressed, &error)) {
                std::printf("не удалось прочитать PARAMS[%u]: %s\n", i,
                            v8::base::toUtf8(error).c_str());
                return 1;
            }
            FileEntry entry;
            entry.name = v8::base::toUtf8(name->text);
            entry.text = stripBom(std::string_view(
                reinterpret_cast<const char*>(plain.data()), plain.size()));
            entry.compressed = compressed;
            params[entry.name] = std::move(entry);
        }
    }
    if (params.size() != 6) {
        std::printf("ожидалось 6 файлов PARAMS, найдено %zu\n", params.size());
        return 1;
    }

    // ---- DBSCHEMA / SCHEMASTORAGE / IBVERSION -------------------------------
    std::string schemaText;
    std::string schemaGeneration;
    std::string logInfo;
    std::string ibParams;
    std::string dbNamesVersion;
    if (const Table* table = database->findTable(u"DBSCHEMA"); table != nullptr) {
        for (std::uint32_t i = 0; i < table->recordCount(); ++i) {
            Record record;
            if (!table->readRecord(i, record, &error) || record.deleted) {
                continue;
            }
            const Value* data = valueOf(*table, record, u"SERIALIZEDDATA");
            if (data == nullptr || data->blob.empty()) {
                continue;
            }
            schemaText = readTextBlob(*table, *data, &error);
        }
    }
    if (schemaText.empty()) {
        std::printf("в DBSCHEMA нет текста схемы\n");
        return 1;
    }
    if (const Table* table = database->findTable(u"SCHEMASTORAGE"); table != nullptr) {
        for (std::uint32_t i = 0; i < table->recordCount(); ++i) {
            Record record;
            if (!table->readRecord(i, record, &error) || record.deleted) {
                continue;
            }
            for (const std::u16string_view name : {u"CURRENTSCHEMA", u"NEWGENCREATED",
                                                   u"NEWGENDROPPED"}) {
                const Value* data = valueOf(*table, record, name);
                if (data == nullptr || data->blob.empty()) {
                    continue;
                }
                const std::string text = readTextBlob(*table, *data, &error);
                if (name == u"CURRENTSCHEMA") {
                    if (text != schemaText) {
                        std::printf("CURRENTSCHEMA не совпал с DBSCHEMA\n");
                        return 1;
                    }
                } else if (name == u"NEWGENCREATED") {
                    schemaGeneration = text;
                }
            }
        }
    }
    if (schemaGeneration.empty()) {
        std::printf("в SCHEMASTORAGE нет NEWGENCREATED\n");
        return 1;
    }
    // Три файла PARAMS платформа генерирует для каждой базы заново: в них
    // идентификаторы журнала и базы.  Вместо значений остаются шаблоны.
    {
        const auto log = params.find("log.inf");
        const auto ib = params.find("ibparams.inf");
        const auto version = params.find("DBNamesVersion-DBNames");
        if (log == params.end() || ib == params.end() || version == params.end()) {
            std::printf("в PARAMS нет log.inf / ibparams.inf / DBNamesVersion-DBNames\n");
            return 1;
        }
        logInfo = log->second.text;
        ibParams = ib->second.text;
        dbNamesVersion = version->second.text;
        if (!templateGuid(logInfo) || !templateLongNumber(ibParams) ||
            !templateGuid(dbNamesVersion)) {
            std::printf("не удалось построить шаблоны изменяемых файлов PARAMS\n");
            return 1;
        }
        for (const std::string& name : {"log.inf", "ibparams.inf", "DBNamesVersion-DBNames"}) {
            params.erase(name);
        }
    }

    // ---- Вывод --------------------------------------------------------------
    file << "// Содержимое пустой файловой базы 1С 8.3.8 (раскладка 8.3.27).\n"
            "//\n"
            "// СНЯТО СТРУКТУРНО, это не копия базы 1С: дескрипторы таблиц, текст\n"
            "// схемы и служебные значения, которые платформа пишет в базу,\n"
            "// созданную `1cv8 CREATEINFOBASE` версии 8.3.27.2130.  По ним\n"
            "// `v8::storage::createEmptyDatabase` собирает файл заново (ADR-0084).\n"
            "//\n"
            "// Сгенерирован: tools/empty-base-content <база.1CD> <этот-файл>.\n"
            "// Руками не правится: при смене целевой платформы пересоздаётся.\n"
            "\n"
            "#include \"empty_base_content.h\"\n"
            "\n"
            "#include <iterator>\n"
            "\n"
            "namespace v8::storage::detail {\n\n";

    file << "const TableIndexSpec kEmptyBaseIndexes[] = {\n";
    for (const TableOut& item : tables) {
        for (const auto& [keyLength, unique] : item.indexes) {
            file << "    {" << keyLength << ", " << (unique ? "true" : "false") << "},\n";
        }
    }
    file << "};\n\n";

    file << "/// Дескрипторы таблиц каталога корневого объекта (1cd-format.md §6).\n"
            "const TableSpec kEmptyBaseTables[] = {\n";
    std::size_t firstIndex = 0;
    for (const TableOut& item : tables) {
        file << "    {\n";
        file << "        \"" << item.name << "\",\n";
        writeLiteral(file, item.descriptor, "\n", "        ");
        file << ",\n";
        file << "        " << (item.hasBlobFile ? "true" : "false") << ",\n";
        file << "        " << firstIndex << ", " << item.indexes.size() << "\n";
        file << "    },\n";
        firstIndex += item.indexes.size();
    }
    file << "};\n\n";
    file << "const std::size_t kEmptyBaseTableCount = std::size(kEmptyBaseTables);\n\n";

    file << "/// Текст DBSCHEMA (он же CURRENTSCHEMA), BOM и CRLF дописывает писатель.\n"
            "const char kEmptyBaseSchemaText[] =\n";
    writeLiteral(file, schemaText, "\r\n", "    ");
    file << ";\n\nconst std::size_t kEmptyBaseSchemaSize = sizeof(kEmptyBaseSchemaText) - 1;\n\n";

    file << "/// BLOB для NEWGENCREATED/NEWGENDROPPED в SCHEMASTORAGE.\n"
            "const char kEmptyBaseSchemaGenerationText[] =\n";
    writeLiteral(file, schemaGeneration, "\r\n", "    ");
    file << ";\n\nconst std::size_t kEmptyBaseSchemaGenerationSize =\n"
            "    sizeof(kEmptyBaseSchemaGenerationText) - 1;\n\n";

    file << "/// Файлы PARAMS постоянного содержания.\n"
            "const ParamsFileSpec kEmptyBaseParamsFiles[] = {\n";
    for (const auto& [name, entry] : params) {
        file << "    {\n";
        file << "        \"" << entry.name << "\",\n        ";
        writeLiteral(file, entry.text, "\n", "        ");
        file << ",\n";
        file << "        " << (entry.compressed ? "true" : "false") << "\n";
        file << "    },\n";
    }
    file << "};\n\nconst std::size_t kEmptyBaseParamsFileCount = std::size(kEmptyBaseParamsFiles);\n\n";

    file << "/// Шаблоны файлов, которые платформа генерирует для каждой базы.\n"
            "const char kEmptyBaseLogInfoTemplate[] =\n";
    writeLiteral(file, logInfo, "\n", "    ");
    file << ";\n\nconst char kEmptyBaseIbParamsTemplate[] =\n";
    writeLiteral(file, ibParams, "\r\n", "    ");
    file << ";\n\nconst char kEmptyBaseDbNamesVersionTemplate[] =\n";
    writeLiteral(file, dbNamesVersion, "\r\n", "    ");
    file << ";\n\n} // namespace v8::storage::detail\n";
    file.close();

    std::printf("таблиц: %zu, индексов: %zu, PARAMS: %zu, схема: %zu байт\n", tables.size(),
                indexTotal, params.size(), schemaText.size());
    return 0;
}
