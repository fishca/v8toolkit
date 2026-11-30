#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#endif

#include "v8/base/diagnostic.h"
#include "v8/base/string_utils.h"
#include "v8/base/version.h"
#include "v8/bsl/interpreter.h"
#include "v8/bsl/lexer.h"
#include "v8/bsl/parser.h"
#include "v8/form/form.h"
#include "v8/metadata/cf_catalog.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/mxl/mxl_reader.h"
#include "v8/storage/bytes.h"
#include "v8/storage/container.h"
#include "v8/storage/database.h"
#include "v8/storage/inflate.h"

namespace {

std::u16string u16Number(std::uint32_t value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

void setupConsole() {
#if defined(_WIN32)
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
}

void printLine(std::u16string_view text) {
    std::cout << v8::base::toUtf8(text) << '\n';
}

void printError(std::u16string_view text) {
    std::cerr << v8::base::toUtf8(text) << '\n';
}

#if defined(_WIN32)
std::string toUtf8(const std::wstring& text) {
    if (text.empty()) {
        return {};
    }
    const int size = ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(size), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), result.data(),
                          size, nullptr, nullptr);
    return result;
}
#endif

std::u16string readSource(const std::filesystem::path& path, std::u16string* error) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        *error = u"Не удалось открыть файл: " + path.u16string();
        return {};
    }

    std::string bytes((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
    }
    return v8::base::fromUtf8(bytes);
}

void printDiagnostics(const v8::base::DiagnosticSink& diagnostics) {
    for (const v8::base::Diagnostic& diagnostic : diagnostics.diagnostics()) {
        printError(v8::base::formatDiagnostic(diagnostic));
    }
}

void printUsage() {
    printLine(u"v8toolkit " + v8::base::fromUtf8(std::string(v8::base::kVersion)) +
              u" — инструменты открытого ядра платформы");
    printLine(u"");
    printLine(u"Использование:");
    printLine(u"  v8tool version              версия и сведения о сборке");
    printLine(u"  v8tool check <файл.bsl>     проверить синтаксис модуля");
    printLine(u"  v8tool lex <файл.bsl>       вывести поток токенов");
    printLine(u"  v8tool run <файл.bsl>       выполнить модуль");
    printLine(u"");
    printLine(u"  v8tool 1cd info <файл.1CD>            сведения о базе");
    printLine(u"  v8tool 1cd tables <файл.1CD>          список таблиц");
    printLine(u"  v8tool 1cd fields <файл.1CD> <таблица> описание полей таблицы");
    printLine(u"  v8tool 1cd dump <файл.1CD> <таблица>  строки (--limit, --offset, --json, --all, "
              u"--blobs)");
    printLine(u"  v8tool 1cd config <файл.1CD>          конфигурация (--extract <каталог>, "
              u"--limit, --all)");
    printLine(u"");
    printLine(u"  v8tool cf info <файл.cf|.cfe|.epf|.erf>     сведения о контейнере");
    printLine(u"  v8tool cf list <файл> [--limit N]           элементы контейнера");
    printLine(u"  v8tool cf extract <файл> <каталог>          распаковать элементы "
              u"(--name <элемент>)");
    printLine(u"  v8tool cf config <файл.cf|.1CD>             метаданные конфигурации");
    printLine(u"  v8tool cf modules <файл.cf|.1CD>            корневые модули конфигурации");
    printLine(u"                                                 (--object <имя|GUID> — модули "
              u"объекта, --category <имя> — обзор по категории)");
    printLine(u"  v8tool cf tree <файл.cf|.1CD>               дерево метаданных (--depth 1..3, "
              u"--limit N, --all, --category)");
    printLine(u"  v8tool cf object <файл.cf|.1CD> <имя|GUID>  состав объекта метаданных");
    printLine(u"  v8tool cf form <файл.cf|.1CD> <объект>      формы объекта или разбор одной");
    printLine(u"                                                (--form <имя|GUID>): элементы, "
              u"реквизиты, команды");
    printLine(u"  v8tool cf mxl <файл.cf|.1CD> <объект>       макеты объекта или сводка MXL");
    printLine(u"                                                (--template <имя|GUID>)");
    printLine(u"  v8tool help                 эта справка");
}

int runCheck(const std::filesystem::path& path) {
    std::u16string readError;
    const std::u16string source = readSource(path, &readError);
    if (!readError.empty()) {
        printError(readError);
        return 1;
    }

    v8::base::DiagnosticSink diagnostics;
    const std::unique_ptr<v8::bsl::Module> module = v8::bsl::parseModule(source, diagnostics);
    printDiagnostics(diagnostics);
    if (module == nullptr) {
        return 1;
    }
    printLine(u"Синтаксис корректен.");
    return 0;
}

int runLex(const std::filesystem::path& path) {
    std::u16string readError;
    const std::u16string source = readSource(path, &readError);
    if (!readError.empty()) {
        printError(readError);
        return 1;
    }

    v8::base::DiagnosticSink diagnostics;
    const std::vector<v8::bsl::Token> tokens = v8::bsl::tokenize(source, diagnostics);
    printDiagnostics(diagnostics);

    for (const v8::bsl::Token& token : tokens) {
        if (token.kind == v8::bsl::TokenKind::EndOfFile) {
            continue;
        }
        std::u16string line = u16Number(token.span.begin.line);
        line += u":";
        line += u16Number(token.span.begin.column);
        line += u"  ";
        line += v8::base::fromUtf8(v8::bsl::tokenKindName(token.kind));
        line += u"  ";
        line += token.text;
        printLine(line);
    }
    return diagnostics.hasErrors() ? 1 : 0;
}

int runModule(const std::filesystem::path& path) {
    std::u16string readError;
    const std::u16string source = readSource(path, &readError);
    if (!readError.empty()) {
        printError(readError);
        return 1;
    }

    v8::base::DiagnosticSink diagnostics;
    const std::unique_ptr<v8::bsl::Module> module = v8::bsl::parseModule(source, diagnostics);
    printDiagnostics(diagnostics);
    if (module == nullptr) {
        return 1;
    }

    v8::bsl::Interpreter interpreter;
    interpreter.setOutput([](const std::u16string& message) { printLine(message); });

    const v8::bsl::RunResult result = interpreter.run(*module);
    if (!result.success) {
        printError(u"Ошибка: " + result.error);
        return 1;
    }
    return 0;
}

std::u16string u16Number(std::uint64_t value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

std::u16string padRight(std::u16string text, std::size_t width) {
    if (text.size() < width) {
        text.append(width - text.size(), u' ');
    }
    return text;
}

std::u16string humanSize(std::uint64_t bytes) {
    const std::uint64_t tenths = (bytes * 10 + 512 * 1024) / (1024 * 1024);
    return u16Number(tenths / 10) + u"." + u16Number(tenths % 10) + u" МБ";
}

std::u16string jsonEscape(std::u16string_view text) {
    std::u16string escaped;
    escaped.reserve(text.size() + 8);
    for (const char16_t ch : text) {
        switch (ch) {
        case u'"':
            escaped += u"\\\"";
            break;
        case u'\\':
            escaped += u"\\\\";
            break;
        case u'\n':
            escaped += u"\\n";
            break;
        case u'\r':
            escaped += u"\\r";
            break;
        case u'\t':
            escaped += u"\\t";
            break;
        default:
            if (ch < 0x20) {
                static constexpr char16_t kHex[] = u"0123456789abcdef";
                escaped += u"\\u00";
                escaped.push_back(kHex[(ch >> 4) & 0x0F]);
                escaped.push_back(kHex[ch & 0x0F]);
            } else {
                escaped.push_back(ch);
            }
            break;
        }
    }
    return escaped;
}

std::u16string jsonString(std::u16string_view text) {
    return u"\"" + jsonEscape(text) + u"\"";
}

std::u16string blobText(const v8::storage::Table& table, const v8::storage::Value& value,
                        bool withContent) {
    using v8::storage::ValueKind;
    if (!withContent || value.kind == ValueKind::Image) {
        return value.presentation();
    }
    std::vector<std::uint8_t> bytes;
    std::u16string error;
    if (!table.readBlob(value.blob, bytes, &error)) {
        return u"<ошибка: " + error + u">";
    }
    if (value.kind == ValueKind::Memo) {
        std::u16string text = v8::storage::decodeUtf16Le(bytes);
        while (!text.empty() && text.back() == u'\0') {
            text.pop_back();
        }
        return text;
    }
    return v8::base::fromUtf8(std::string(bytes.begin(), bytes.end()));
}

std::u16string jsonValue(const v8::storage::Table& table, const v8::storage::Value& value,
                         bool withBlobs) {
    using v8::storage::ValueKind;
    switch (value.kind) {
    case ValueKind::Null:
        return u"null";
    case ValueKind::Boolean:
        return value.boolean ? u"true" : u"false";
    case ValueKind::Number:
        return value.text;
    case ValueKind::Binary:
        return jsonString(v8::storage::toHexLower(value.bytes));
    case ValueKind::Memo:
    case ValueKind::Text:
    case ValueKind::Image:
        return jsonString(blobText(table, value, withBlobs));
    case ValueKind::DateTime:
    case ValueKind::Version:
    case ValueKind::Guid:
    case ValueKind::String:
        return jsonString(value.text);
    }
    return u"null";
}

struct DumpOptions {
    std::uint64_t limit = 100;
    std::uint64_t offset = 0;
    bool showDeleted = false;
    bool json = false;
    bool blobs = false;
};

bool parseCount(const std::string& text, std::uint64_t& value) {
    if (text.empty()) {
        return false;
    }
    std::uint64_t result = 0;
    for (const char ch : text) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        result = result * 10 + static_cast<std::uint64_t>(ch - '0');
    }
    value = result;
    return true;
}

bool parseDumpOptions(const std::vector<std::string>& args, std::size_t start, DumpOptions& options,
                      std::u16string& error) {
    for (std::size_t i = start; i < args.size(); ++i) {
        const std::string& arg = args[i];
        auto valueOf = [&](const char* name, std::uint64_t& target) -> bool {
            const std::string prefix = std::string(name) + "=";
            if (arg.rfind(prefix, 0) == 0) {
                return parseCount(arg.substr(prefix.size()), target);
            }
            if (arg == name) {
                if (i + 1 >= args.size()) {
                    return false;
                }
                return parseCount(args[++i], target);
            }
            return false;
        };

        if (arg == "--all") {
            options.showDeleted = true;
        } else if (arg == "--json") {
            options.json = true;
        } else if (arg == "--blobs") {
            options.blobs = true;
        } else if (arg.rfind("--limit", 0) == 0) {
            if (!valueOf("--limit", options.limit)) {
                error = u"Неверное значение параметра --limit";
                return false;
            }
        } else if (arg.rfind("--offset", 0) == 0) {
            if (!valueOf("--offset", options.offset)) {
                error = u"Неверное значение параметра --offset";
                return false;
            }
        } else {
            error = u"Неизвестный параметр: " + v8::base::fromUtf8(arg);
            return false;
        }
    }
    return true;
}

int runOneCdInfo(const std::filesystem::path& path) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::DatabaseInfo& info = database->info();
    printLine(u"Файл:      " + path.u16string());
    printLine(u"Версия:    " + info.versionText + u" (формат " +
              v8::storage::databaseFormatName(info.format) + u")");
    printLine(u"Страницы:  " + u16Number(info.pageSize) + u" Б, " + u16Number(info.pageCount) +
              u" шт, " + humanSize(info.fileSize));
    printLine(u"Язык:      " + info.locale);
    printLine(u"Таблиц:    " + u16Number(info.tableCount));
    for (const std::u16string& warning : info.warnings) {
        printError(warning);
    }
    return 0;
}

int runOneCdTables(const std::filesystem::path& path) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    printLine(padRight(u"Имя", 34) + padRight(u"Полей", 7) + padRight(u"Записей", 9) +
              padRight(u"Запись", 8) + u"Тип");
    for (const auto& table : database->tables()) {
        std::u16string line = padRight(table->name(), 34);
        line += padRight(u16Number(table->fields().size()), 7);
        line += padRight(u16Number(table->recordCount()), 9);
        line += padRight(u16Number(table->recordLength()), 8);
        line += table->isSystem() ? u"системная" : u"прикладная";
        printLine(line);
    }
    for (const std::u16string& warning : database->info().warnings) {
        printError(warning);
    }
    return 0;
}

int runOneCdDump(const std::filesystem::path& path, const std::string& tableNameUtf8,
                 const DumpOptions& options) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* table = database->findTable(v8::base::fromUtf8(tableNameUtf8));
    if (table == nullptr) {
        printError(u"Таблица не найдена: " + v8::base::fromUtf8(tableNameUtf8));
        return 1;
    }
    const std::vector<v8::storage::Field>& fields = table->fields();
    const std::uint64_t total = table->recordCount();

    std::vector<std::u16string> rows;
    std::uint64_t matched = 0;
    for (std::uint64_t index = 0; index < total && rows.size() < options.limit; ++index) {
        v8::storage::Record record;
        if (!table->readRecord(static_cast<std::uint32_t>(index), record, &error)) {
            printError(error);
            return 1;
        }
        if (record.deleted && !options.showDeleted) {
            continue;
        }
        if (matched < options.offset) {
            ++matched;
            continue;
        }
        ++matched;
        if (options.json) {
            std::u16string object = u"{";
            for (std::size_t i = 0; i < fields.size(); ++i) {
                if (i != 0) {
                    object += u",";
                }
                object += jsonString(fields[i].name);
                object += u":";
                object += jsonValue(*table, record.values[i], options.blobs);
            }
            object += u"}";
            rows.push_back(std::move(object));
            continue;
        }
        std::u16string line;
        if (options.showDeleted) {
            line += record.deleted ? u"del\t" : u"    \t";
        }
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (i != 0) {
                line += u"\t";
            }
            const v8::storage::Value& value = record.values[i];
            const bool blobField = value.kind == v8::storage::ValueKind::Memo ||
                                   value.kind == v8::storage::ValueKind::Text ||
                                   value.kind == v8::storage::ValueKind::Image;
            line += blobField ? blobText(*table, value, options.blobs) : value.presentation();
        }
        rows.push_back(std::move(line));
    }

    if (options.json) {
        printLine(u"[");
        for (std::size_t i = 0; i < rows.size(); ++i) {
            printLine((i == 0 ? u"  " : u" ,") + rows[i]);
        }
        printLine(u"]");
        return 0;
    }

    std::u16string header;
    if (options.showDeleted) {
        header += u"del\t";
    }
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i != 0) {
            header += u"\t";
        }
        header += fields[i].name;
    }
    printLine(header);
    for (const std::u16string& row : rows) {
        printLine(row);
    }
    return 0;
}

int runOneCdFields(const std::filesystem::path& path, const std::string& tableNameUtf8) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* table = database->findTable(v8::base::fromUtf8(tableNameUtf8));
    if (table == nullptr) {
        printError(u"Таблица не найдена: " + v8::base::fromUtf8(tableNameUtf8));
        return 1;
    }
    printLine(u"Таблица: " + table->name() + u", записей " + u16Number(table->recordCount()) +
              u", длина записи " + u16Number(table->recordLength()));
    printLine(padRight(u"Имя", 24) + padRight(u"Тип", 5) + padRight(u"Длина", 7) +
              padRight(u"Точность", 9) + padRight(u"Смещение", 9) + padRight(u"Размер", 7) +
              padRight(u"NULL", 6) + u"GUID");
    for (const v8::storage::Field& field : table->fields()) {
        printLine(padRight(field.name, 24) + padRight(v8::storage::fieldTypeCode(field.type), 5) +
                  padRight(u16Number(field.length), 7) + padRight(u16Number(field.precision), 9) +
                  padRight(u16Number(field.offset), 9) + padRight(u16Number(field.size), 7) +
                  padRight(field.nullable ? u"да" : u"нет", 6) + (field.guid ? u"да" : u"нет"));
    }
    return 0;
}

std::filesystem::path pathFromU16(std::u16string_view text) {
#if defined(_WIN32)
    return std::filesystem::path(std::wstring(text.begin(), text.end()));
#else
    return std::filesystem::path(v8::base::toUtf8(text));
#endif
}

/// Keeps extracted file names inside the target directory and valid on
/// Windows: element names are normally GUIDs, but a damaged file may contain
/// anything.
std::u16string sanitizeFileName(std::u16string_view name) {
    std::u16string result;
    result.reserve(name.size());
    for (const char16_t ch : name) {
        const bool invalid = ch < 0x20 || ch == u'<' || ch == u'>' || ch == u':' || ch == u'"' ||
                             ch == u'/' || ch == u'\\' || ch == u'|' || ch == u'?' || ch == u'*';
        result.push_back(invalid ? u'_' : ch);
    }
    while (!result.empty() && (result.back() == u'.' || result.back() == u' ')) {
        result.pop_back();
    }
    if (result.empty() || result == u"." || result == u"..") {
        result = u"_";
    }
    return result;
}

bool writeBytes(const std::filesystem::path& path, std::span<const std::uint8_t> bytes,
                std::u16string* error) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        *error = u"Не удалось создать файл: " + path.u16string();
        return false;
    }
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
    if (!stream) {
        *error = u"Не удалось записать файл: " + path.u16string();
        return false;
    }
    return true;
}

std::filesystem::path uniqueTargetPath(const std::filesystem::path& dir, std::u16string_view name) {
    const std::u16string base = sanitizeFileName(name);
    std::filesystem::path target = dir / pathFromU16(base);
    if (!std::filesystem::exists(target)) {
        return target;
    }
    for (int suffix = 1; suffix < 1000; ++suffix) {
        const std::u16string candidate =
            base + u" (" + u16Number(static_cast<std::uint64_t>(suffix)) + u")";
        target = dir / pathFromU16(candidate);
        if (!std::filesystem::exists(target)) {
            return target;
        }
    }
    return dir / pathFromU16(base);
}

std::u16string payloadKind(std::span<const std::uint8_t> payload) {
    if (payload.empty()) {
        return u"пусто";
    }
    v8::storage::ContainerFormat format = v8::storage::ContainerFormat::Unknown;
    if (v8::storage::Container::looksLikeContainer(payload, &format)) {
        return format == v8::storage::ContainerFormat::Format16 ? u"контейнер 1.6"
                                                                : u"контейнер 1.5";
    }
    if (payload.size() >= 6 && std::equal(payload.begin(), payload.begin() + 6, "MOXCEL")) {
        return u"MOXCEL";
    }
    if (payload.size() >= 3 && payload[0] == 0xEF && payload[1] == 0xBB && payload[2] == 0xBF) {
        return u"текст UTF-8";
    }
    return u"двоичные данные";
}

int runCfInfo(const std::filesystem::path& path) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Container> container =
        v8::storage::Container::open(path, &error);
    if (container == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::ContainerInfo& info = container->info();
    printLine(u"Файл:      " + path.u16string());
    printLine(u"Формат:    " + v8::storage::containerFormatName(info.format));
    printLine(u"База:      " + u16Number(info.base_offset));
    printLine(u"Страница:  " + u16Number(info.page_size) + u" Б");
    printLine(u"Ревизия:   " + u16Number(info.revision));
    printLine(u"Элементов: " + u16Number(static_cast<std::uint64_t>(info.element_count)));
    printLine(u"Размер:    " + humanSize(info.file_size));
    return 0;
}

int runCfList(const std::filesystem::path& path, std::uint64_t limit) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Container> container =
        v8::storage::Container::open(path, &error);
    if (container == nullptr) {
        printError(error);
        return 1;
    }
    printLine(padRight(u"№", 5) + padRight(u"Имя", 40) + padRight(u"Данные", 10) + u"Заголовок");
    std::uint64_t shown = 0;
    for (const v8::storage::ContainerElement& element : container->elements()) {
        if (shown++ >= limit) {
            break;
        }
        const std::u16string size = element.has_data ? u16Number(element.data_size) : u"-";
        printLine(padRight(u16Number(shown - 1), 5) + padRight(element.name, 40) +
                  padRight(size, 10) + u16Number(element.header_size));
    }
    if (static_cast<std::uint64_t>(container->elements().size()) > limit) {
        printLine(u"... всего элементов: " +
                  u16Number(static_cast<std::uint64_t>(container->elements().size())));
    }
    return 0;
}

int runCfExtract(const std::filesystem::path& path, const std::filesystem::path& dir,
                 const std::string& nameUtf8) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Container> container =
        v8::storage::Container::open(path, &error);
    if (container == nullptr) {
        printError(error);
        return 1;
    }

    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec && !std::filesystem::is_directory(dir)) {
        printError(u"Не удалось создать каталог: " + dir.u16string());
        return 1;
    }

    std::vector<const v8::storage::ContainerElement*> selected;
    if (nameUtf8.empty()) {
        for (const v8::storage::ContainerElement& element : container->elements()) {
            if (element.has_data) {
                selected.push_back(&element);
            }
        }
    } else {
        const std::u16string name = v8::base::fromUtf8(nameUtf8);
        const v8::storage::ContainerElement* element = container->find(name);
        if (element == nullptr) {
            printError(u"Элемент не найден: " + name);
            return 1;
        }
        selected.push_back(element);
    }

    std::uint64_t written = 0;
    std::uint64_t total = 0;
    for (const v8::storage::ContainerElement* element : selected) {
        std::vector<std::uint8_t> payload;
        if (!container->readPayload(*element, payload, nullptr, &error)) {
            printError(element->name + u": " + error);
            continue;
        }
        const std::filesystem::path target = uniqueTargetPath(dir, element->name);
        if (!writeBytes(target, payload, &error)) {
            printError(error);
            continue;
        }
        ++written;
        total += payload.size();
        printLine(element->name + u" -> " + target.u16string() + u" (" +
                  u16Number(static_cast<std::uint64_t>(payload.size())) + u" Б)");
    }
    printLine(u"Извлечено: " + u16Number(written) + u", байт: " + u16Number(total));
    return 0;
}

std::u16string entryLine(const v8::metadata::cf::Entry& entry) {
    std::u16string line = entry.displayName();
    if (!entry.synonym.empty() && entry.synonym != entry.name) {
        line += u" \"" + entry.synonym + u"\"";
    }
    if (!entry.typeText.empty()) {
        line += u" — " + entry.typeText;
    }
    if (entry.fillChecking == 1) {
        line += u" [проверка заполнения: ошибка]";
    } else if (entry.fillChecking == 2) {
        line += u" [проверка заполнения: предупреждение]";
    }
    return line;
}

void printEntries(const std::vector<v8::metadata::cf::Entry>& entries, std::u16string_view prefix,
                  std::uint64_t limit) {
    std::uint64_t shown = 0;
    for (const v8::metadata::cf::Entry& entry : entries) {
        if (limit != 0 && shown >= limit) {
            printLine(std::u16string(prefix) + u"... всего: " +
                      u16Number(static_cast<std::uint64_t>(entries.size())));
            break;
        }
        ++shown;
        printLine(std::u16string(prefix) + entryLine(entry));
        for (const v8::metadata::cf::Entry& child : entry.children) {
            printLine(std::u16string(prefix) + u"    " + entryLine(child));
        }
    }
}

int runCfConfig(const std::filesystem::path& path) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }

    const v8::metadata::cf::Configuration& configuration = reader->configuration();
    printLine(u"Файл:       " + path.u16string());
    printLine(u"Вид:        " + configuration.kindTitle);
    printLine(u"Формат:     " + configuration.formatLabel);
    printLine(u"Имя:        " + configuration.displayName());
    if (!configuration.synonym.empty()) {
        printLine(u"Синоним:    " + configuration.synonym);
    }
    if (!configuration.comment.empty()) {
        printLine(u"Комментарий: " + configuration.comment);
    }
    if (!configuration.version.empty()) {
        printLine(u"Версия:     " + configuration.version);
    }
    printLine(u"GUID:       " + configuration.configGuid);
    printLine(u"Размер:     " + humanSize(configuration.fileSize));
    printLine(u"Объектов:   " + u16Number(static_cast<std::uint64_t>(configuration.objectCount())));

    if (!configuration.categories.empty()) {
        printLine(u"");
        printLine(u"Категории:");
        for (const v8::metadata::cf::Category& category : configuration.categories) {
            printLine(u"  " + padRight(category.title, 32) +
                      u16Number(static_cast<std::uint64_t>(category.objects.size())));
        }
    }
    for (const std::u16string& warning : configuration.warnings) {
        printError(warning);
    }
    return 0;
}

int runCfTree(const std::filesystem::path& path, std::uint64_t depth, std::uint64_t limit,
              const std::string& categoryFilter) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }

    v8::metadata::cf::Configuration& configuration = reader->configuration();
    const std::u16string filter = v8::base::fromUtf8(categoryFilter);
    std::u16string title = configuration.displayName();
    if (!configuration.version.empty()) {
        title += u" (" + configuration.version + u")";
    }
    printLine(u"Конфигурация: " + title);

    std::uint64_t objectsShown = 0;
    for (v8::metadata::cf::Category& category : configuration.categories) {
        if (!filter.empty() && !v8::base::equalsIgnoreCase(category.title, filter) &&
            !v8::base::equalsIgnoreCase(category.guid, filter)) {
            continue;
        }
        printLine(u"");
        printLine(category.title + u" (" +
                  u16Number(static_cast<std::uint64_t>(category.objects.size())) + u")");

        std::uint64_t shown = 0;
        for (v8::metadata::cf::Object& object : category.objects) {
            if (limit != 0 && shown >= limit) {
                printLine(u"  ... всего: " +
                          u16Number(static_cast<std::uint64_t>(category.objects.size())));
                break;
            }
            ++shown;
            ++objectsShown;

            std::u16string line = u"  " + object.displayName();
            if (!object.synonym.empty() && object.synonym != object.name) {
                line += u" \"" + object.synonym + u"\"";
            }
            if (!object.elementFound) {
                line += u" [нет элемента в контейнере]";
            }
            printLine(line);

            if (depth < 2) {
                continue;
            }
            if (!reader->loadSections(object)) {
                printLine(u"    [не удалось прочитать состав]");
                continue;
            }
            for (const v8::metadata::cf::Section& section : object.sections) {
                if (section.isEmpty()) {
                    continue;
                }
                printLine(u"    " + section.title + u" (" +
                          u16Number(static_cast<std::uint64_t>(section.entries.size())) + u")");
                if (depth >= 3) {
                    printEntries(section.entries, u"      ", limit);
                }
            }
        }
    }
    printLine(u"");
    printLine(u"Показано объектов: " + u16Number(objectsShown));
    for (const std::u16string& warning : configuration.warnings) {
        printError(warning);
    }
    return 0;
}

/// Finds an object by name, synonym, display name or GUID — the same lookup the
/// `cf object` command uses.
v8::metadata::cf::Object* findCfObject(v8::metadata::cf::Configuration& configuration,
                                       const std::string& query) {
    const std::u16string name = v8::base::fromUtf8(query);
    const std::u16string guid = v8::metadata::cf::normalizeGuidText(name);
    if (!guid.empty()) {
        if (v8::metadata::cf::Object* object = configuration.object(guid)) {
            return object;
        }
    }
    for (v8::metadata::cf::Category& category : configuration.categories) {
        for (v8::metadata::cf::Object& candidate : category.objects) {
            if (v8::base::equalsIgnoreCase(candidate.name, name) ||
                v8::base::equalsIgnoreCase(candidate.synonym, name) ||
                v8::base::equalsIgnoreCase(candidate.displayName(), name)) {
                return &candidate;
            }
        }
    }
    return nullptr;
}

int runCfObject(const std::filesystem::path& path, const std::string& query) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }

    v8::metadata::cf::Configuration& configuration = reader->configuration();
    const std::u16string name = v8::base::fromUtf8(query);
    v8::metadata::cf::Object* object = nullptr;
    const std::u16string guid = v8::metadata::cf::normalizeGuidText(name);
    if (!guid.empty()) {
        object = configuration.object(guid);
    }
    if (object == nullptr) {
        for (v8::metadata::cf::Category& category : configuration.categories) {
            for (v8::metadata::cf::Object& candidate : category.objects) {
                if (v8::base::equalsIgnoreCase(candidate.name, name) ||
                    v8::base::equalsIgnoreCase(candidate.synonym, name) ||
                    v8::base::equalsIgnoreCase(candidate.displayName(), name)) {
                    object = &candidate;
                    break;
                }
            }
            if (object != nullptr) {
                break;
            }
        }
    }
    if (object == nullptr) {
        printError(u"Объект не найден: " + name);
        return 1;
    }

    printLine(u"Объект:     " + object->displayName());
    printLine(u"Вид:        " + object->typeTitle);
    printLine(u"Категория:  " + object->categoryTitle);
    printLine(u"GUID:       " + object->guid);
    if (!object->synonym.empty()) {
        printLine(u"Синоним:    " + object->synonym);
    }
    if (!object->comment.empty()) {
        printLine(u"Комментарий: " + object->comment);
    }
    if (!object->typeText.empty()) {
        printLine(u"Тип:        " + object->typeText);
    }
    printLine(u"Элемент:    " +
              (object->elementFound ? object->elementName : std::u16string(u"не найден")));

    if (!reader->loadSections(*object)) {
        printError(u"Не удалось прочитать состав объекта.");
        return 1;
    }
    printLine(u"");
    printLine(u"Состав:");
    for (const v8::metadata::cf::Section& section : object->sections) {
        printLine(u"  " + section.title + u" (" +
                  u16Number(static_cast<std::uint64_t>(section.entries.size())) + u")");
        printEntries(section.entries, u"    ", 0);
    }
    return 0;
}

int runCfModules(const std::filesystem::path& path, const std::string& objectQuery,
                 const std::string& categoryQuery, std::uint64_t limit) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }

    v8::metadata::cf::Configuration& configuration = reader->configuration();

    // Модули объекта: тот же набор пунктов, что конфигуратор 1С показывает по
    // правой кнопке на объекте.  Номера элементов зависят от вида объекта,
    // поэтому печатаем их явно — так разметку источника видно без GUI.
    if (!objectQuery.empty()) {
        v8::metadata::cf::Object* object = findCfObject(configuration, objectQuery);
        if (object == nullptr) {
            printError(u"Объект не найден: " + v8::base::fromUtf8(objectQuery));
            return 1;
        }
        printLine(u"Объект:     " + object->displayName());
        printLine(u"Вид:        " + object->typeTitle);
        printLine(u"Категория:  " + object->categoryTitle);
        printLine(u"GUID:       " + object->guid);
        const std::vector<v8::metadata::cf::ObjectModule> modules = reader->objectModules(*object);
        if (modules.empty()) {
            printLine(u"");
            printLine(u"У объектов этого вида модулей нет.");
            return 0;
        }
        std::uint64_t present = 0;
        for (const v8::metadata::cf::ObjectModule& module : modules) {
            if (module.present) {
                ++present;
            }
            printLine(u"");
            printLine(u"=== " + module.title + u" ===");
            if (!module.present) {
                printLine(u"  (в файле нет: " + module.elementName + u")");
                continue;
            }
            printLine(u"  Элемент: " + module.elementName + u", символов: " +
                      u16Number(static_cast<std::uint64_t>(module.text.size())));
            if (!module.text.empty()) {
                printLine(module.text);
            }
        }
        printLine(u"");
        printLine(u"Модулей в файле: " + u16Number(present) + u" из " +
                  u16Number(static_cast<std::uint64_t>(modules.size())));
        return 0;
    }

    // Обзор по категории: у каждого объекта перечислены его модули с числом
    // символов, что позволяет проверить разметку на большой базе.
    if (!categoryQuery.empty()) {
        const std::u16string query = v8::base::fromUtf8(categoryQuery);
        const v8::metadata::cf::Category* category = nullptr;
        for (const v8::metadata::cf::Category& candidate : configuration.categories) {
            if (v8::base::equalsIgnoreCase(candidate.title, query) ||
                v8::base::equalsIgnoreCase(candidate.guid, query)) {
                category = &candidate;
                break;
            }
        }
        if (category == nullptr) {
            printError(u"Категория не найдена: " + query);
            return 1;
        }
        printLine(u"Категория: " + category->title + u" (" +
                  u16Number(static_cast<std::uint64_t>(category->objects.size())) + u")");
        std::uint64_t shown = 0;
        std::uint64_t withModules = 0;
        for (const v8::metadata::cf::Object& object : category->objects) {
            const std::vector<v8::metadata::cf::ObjectModule> modules =
                reader->objectModules(object);
            if (modules.empty()) {
                break;
            }
            if (limit != 0 && shown >= limit) {
                printLine(u"  ... всего: " +
                          u16Number(static_cast<std::uint64_t>(category->objects.size())));
                break;
            }
            ++shown;
            std::u16string line = u"  " + object.displayName() + u":";
            bool anyPresent = false;
            for (const v8::metadata::cf::ObjectModule& module : modules) {
                line += u" " + module.title + u" = ";
                if (!module.present) {
                    line += u"нет";
                    continue;
                }
                anyPresent = true;
                line += u16Number(static_cast<std::uint64_t>(module.text.size())) + u" симв.";
            }
            if (anyPresent) {
                ++withModules;
            }
            printLine(line);
        }
        printLine(u"");
        printLine(u"Объектов с модулями в файле: " + u16Number(withModules) + u" из " +
                  u16Number(shown));
        return 0;
    }

    printLine(u"Файл: " + path.u16string());
    printLine(u"Имя:  " + configuration.displayName());

    const std::vector<v8::metadata::cf::RootModule> modules = reader->rootModules();
    std::uint64_t present = 0;
    for (const v8::metadata::cf::RootModule& module : modules) {
        if (module.present) {
            ++present;
        }
        printLine(u"");
        printLine(u"=== " + module.title + u" ===");
        if (!module.present) {
            printLine(u"  (в файле нет)");
            continue;
        }
        printLine(u"  Элемент: " + module.elementName + u", символов: " +
                  u16Number(static_cast<std::uint64_t>(module.text.size())));
        if (!module.text.empty()) {
            printLine(module.text);
        }
    }
    printLine(u"");
    printLine(u"Модулей в файле: " + u16Number(present) + u" из " +
              u16Number(static_cast<std::uint64_t>(modules.size())));
    return 0;
}

const v8::metadata::cf::Entry* findCompositionEntry(const v8::metadata::cf::Object& object,
                                                   v8::metadata::cf::SectionKind kind,
                                                   const std::u16string& query) {
    const v8::metadata::cf::Section* section = object.section(kind);
    if (section == nullptr) {
        return nullptr;
    }
    const std::u16string guid = v8::metadata::cf::normalizeGuidText(query);
    for (const v8::metadata::cf::Entry& entry : section->entries) {
        if (!guid.empty() && entry.guid == guid) {
            return &entry;
        }
        if (v8::base::equalsIgnoreCase(entry.name, query) ||
            v8::base::equalsIgnoreCase(entry.synonym, query) ||
            v8::base::equalsIgnoreCase(entry.displayName(), query)) {
            return &entry;
        }
    }
    return nullptr;
}

std::u16string formItemKindTitle(const v8::form::Item& item) {
    if (item.type == v8::form::ItemType::Group) {
        return v8::form::groupKindTitle(item.groupKind);
    }
    if (item.type == v8::form::ItemType::Field) {
        return v8::form::fieldKindTitle(item.fieldKind);
    }
    return v8::form::itemTypeTitle(item.type);
}

std::uint64_t countFormItems(const std::vector<v8::form::Item>& items) {
    std::uint64_t count = 0;
    for (const v8::form::Item& item : items) {
        count += 1 + countFormItems(item.children);
    }
    return count;
}

void printFormItems(const std::vector<v8::form::Item>& items, int depth) {
    const std::u16string indent(static_cast<std::size_t>(depth * 2), u' ');
    for (const v8::form::Item& item : items) {
        std::u16string line = indent + u"[" + formItemKindTitle(item) + u"] ";
        line += item.name.empty() ? std::u16string(u"(без имени)") : item.name;
        line += u" · код " + u16Number(static_cast<std::uint64_t>(item.typeCode));
        if (item.fieldKindCode > 0) {
            line += u" · вид поля " + u16Number(static_cast<std::uint64_t>(item.fieldKindCode));
        }
        if (!item.title.empty() && item.title != item.name) {
            line += u" \"" + item.title + u"\"";
        }
        if (item.groupKind >= 0) {
            line += u" · вид группы " + u16Number(static_cast<std::uint64_t>(item.groupKind));
        }
        if (!item.visible) {
            line += u" · скрыт";
        }
        printLine(line);
        printFormItems(item.children, depth + 1);
    }
}

int runCfForm(const std::filesystem::path& path, const std::string& objectQuery,
              const std::string& formQuery) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::cf::Configuration& configuration = reader->configuration();
    v8::metadata::cf::Object* object = findCfObject(configuration, objectQuery);
    if (object == nullptr) {
        printError(u"Объект не найден: " + v8::base::fromUtf8(objectQuery));
        return 1;
    }
    if (!reader->loadSections(*object)) {
        printError(u"Не удалось прочитать состав объекта.");
        return 1;
    }
    const v8::metadata::cf::Section* forms =
        object->section(v8::metadata::cf::SectionKind::Forms);
    if (forms == nullptr || forms->isEmpty()) {
        printError(u"У объекта нет форм: " + object->displayName());
        return 1;
    }

    if (formQuery.empty()) {
        printLine(u"Объект: " + object->displayName());
        printLine(u"Формы (" + u16Number(static_cast<std::uint64_t>(forms->entries.size())) +
                  u"):");
        for (const v8::metadata::cf::Entry& entry : forms->entries) {
            std::u16string line = u"  " + entry.displayName();
            if (!entry.guid.empty()) {
                line += u" [" + entry.guid + u"]";
            }
            printLine(line);
        }
        return 0;
    }

    const std::u16string query = v8::base::fromUtf8(formQuery);
    const v8::metadata::cf::Entry* entry =
        findCompositionEntry(*object, v8::metadata::cf::SectionKind::Forms, query);
    if (entry == nullptr) {
        printError(u"Форма не найдена: " + query);
        return 1;
    }
    if (entry->guid.empty()) {
        printError(u"У формы нет GUID: " + entry->displayName());
        return 1;
    }

    const std::u16string elementName = v8::metadata::cf::referencePayloadName(entry->guid);
    std::vector<std::uint8_t> payload;
    if (!reader->readElementPayload(elementName, &payload, &error)) {
        printError(u"Не удалось прочитать " + elementName + u": " + error);
        return 1;
    }
    v8::form::Form form;
    if (!v8::form::parseForm(payload, &form, &error)) {
        printError(u"Форма «" + entry->displayName() + u"» не разобрана: " + error);
        return 1;
    }

    printLine(u"Объект:     " + object->displayName());
    printLine(u"Форма:      " + entry->displayName());
    if (!entry->guid.empty()) {
        printLine(u"GUID:       " + entry->guid);
    }
    printLine(u"Элемент:    " + elementName + u", байт: " +
              u16Number(static_cast<std::uint64_t>(payload.size())));
    printLine(u"Версия:     " + u16Number(static_cast<std::uint64_t>(form.formatVersion)));
    if (!form.title.empty()) {
        printLine(u"Заголовок:  " + form.title);
    }
    printLine(u"Элементов:  " +
              u16Number(countFormItems(form.items)));
    printLine(u"Реквизитов: " + u16Number(static_cast<std::uint64_t>(form.attributes.size())) +
              u", команд: " + u16Number(static_cast<std::uint64_t>(form.commands.size())) +
              u", модуль: " + u16Number(static_cast<std::uint64_t>(form.moduleText.size())) +
              u" симв.");
    printLine(u"");
    printLine(u"Элементы:");
    printFormItems(form.items, 1);
    if (!form.attributes.empty()) {
        printLine(u"");
        printLine(u"Реквизиты формы:");
        for (const v8::form::Attribute& attribute : form.attributes) {
            std::u16string line = u"  " + attribute.name;
            if (!attribute.synonym.empty()) {
                line += u" \"" + attribute.synonym + u"\"";
            }
            if (!attribute.typeHint.empty()) {
                line += u" — " + attribute.typeHint;
            }
            printLine(line);
        }
    }
    if (!form.commands.empty()) {
        printLine(u"");
        printLine(u"Команды формы:");
        for (const v8::form::Command& command : form.commands) {
            std::u16string line = u"  " + command.name;
            if (!command.synonym.empty()) {
                line += u" \"" + command.synonym + u"\"";
            }
            printLine(line);
        }
    }
    return 0;
}

int runCfMxl(const std::filesystem::path& path, const std::string& objectQuery,
             const std::string& templateQuery) {
    std::u16string error;
    const std::unique_ptr<v8::metadata::cf::Reader> reader =
        v8::metadata::cf::Reader::open(path, &error);
    if (reader == nullptr) {
        printError(error);
        return 1;
    }
    v8::metadata::cf::Configuration& configuration = reader->configuration();
    v8::metadata::cf::Object* object = findCfObject(configuration, objectQuery);
    if (object == nullptr) {
        printError(u"Объект не найден: " + v8::base::fromUtf8(objectQuery));
        return 1;
    }
    if (!reader->loadSections(*object)) {
        printError(u"Не удалось прочитать состав объекта.");
        return 1;
    }
    const v8::metadata::cf::Section* templates =
        object->section(v8::metadata::cf::SectionKind::Templates);
    if (templates == nullptr || templates->isEmpty()) {
        printError(u"У объекта нет макетов: " + object->displayName());
        return 1;
    }

    const auto readPayload = [&](const v8::metadata::cf::Entry& entry,
                                 std::vector<std::uint8_t>* payload) {
        if (entry.guid.empty()) {
            return false;
        }
        return reader->readElementPayload(v8::metadata::cf::referencePayloadName(entry.guid),
                                          payload, &error);
    };

    if (templateQuery.empty()) {
        printLine(u"Объект: " + object->displayName());
        printLine(u"Макеты (" + u16Number(static_cast<std::uint64_t>(templates->entries.size())) +
                  u"):");
        for (const v8::metadata::cf::Entry& entry : templates->entries) {
            std::u16string line = u"  " + entry.displayName();
            std::vector<std::uint8_t> payload;
            if (!readPayload(entry, &payload)) {
                line += u" — не прочитан: " + error;
            } else if (payload.empty()) {
                line += u" — пусто";
            } else if (v8::mxl::looksLikeMxl(payload)) {
                v8::mxl::Document document;
                std::u16string mxlError;
                if (v8::mxl::parseBytes(payload, &document, &mxlError)) {
                    line += u" — MXL " +
                            u16Number(static_cast<std::uint64_t>(document.rowCount())) +
                            u"×" + u16Number(static_cast<std::uint64_t>(document.maxColumn() + 1));
                } else {
                    line += u" — MXL с ошибкой: " + mxlError;
                }
            } else {
                line += u" — двоичные данные, " +
                        u16Number(static_cast<std::uint64_t>(payload.size())) + u" байт";
            }
            printLine(line);
        }
        return 0;
    }

    const std::u16string query = v8::base::fromUtf8(templateQuery);
    const v8::metadata::cf::Entry* entry =
        findCompositionEntry(*object, v8::metadata::cf::SectionKind::Templates, query);
    if (entry == nullptr) {
        printError(u"Макет не найден: " + query);
        return 1;
    }
    std::vector<std::uint8_t> payload;
    if (!readPayload(*entry, &payload)) {
        printError(u"Не удалось прочитать макет: " + error);
        return 1;
    }

    printLine(u"Объект:   " + object->displayName());
    printLine(u"Макет:    " + entry->displayName());
    if (!entry->guid.empty()) {
        printLine(u"Элемент:  " + v8::metadata::cf::referencePayloadName(entry->guid) +
                  u", байт: " + u16Number(static_cast<std::uint64_t>(payload.size())));
    }
    if (payload.empty()) {
        printLine(u"Данные макета в файле отсутствуют.");
        return 0;
    }
    if (!v8::mxl::looksLikeMxl(payload)) {
        printLine(u"Формат:   двоичные данные (табличный документ MXL не обнаружен)");
        return 0;
    }
    v8::mxl::Document document;
    if (!v8::mxl::parseBytes(payload, &document, &error)) {
        printError(u"Табличный документ не разобран: " + error);
        return 1;
    }
    printLine(u"Формат:   MXL " + u16Number(static_cast<std::uint64_t>(document.versionMajor)) +
              u"." + u16Number(static_cast<std::uint64_t>(document.versionMinor)) + u"." +
              u16Number(static_cast<std::uint64_t>(document.versionSub)));
    printLine(u"Строк:    " + u16Number(static_cast<std::uint64_t>(document.rowCount())) +
              u", колонок: " + u16Number(static_cast<std::uint64_t>(document.maxColumn() + 1)) +
              u", последняя строка: " +
              u16Number(static_cast<std::uint64_t>(document.maxRowIndex())));
    printLine(u"Форматов: " + u16Number(static_cast<std::uint64_t>(document.formats.size())) +
              u", шрифтов: " + u16Number(static_cast<std::uint64_t>(document.fonts.size())) +
              u", объединений: " + u16Number(static_cast<std::uint64_t>(document.merges.size())));
    printLine(u"Колонок в раскладке: " +
              u16Number(static_cast<std::uint64_t>(document.defaultGroup.columns.size())) +
              u", доп. групп: " +
              u16Number(static_cast<std::uint64_t>(document.extraGroups.size())) + u", строк с "
              u"доп. группой: " +
              u16Number(static_cast<std::uint64_t>(document.rowGroups.size())));
    if (!document.namedAreas.empty()) {
        printLine(u"Области:");
        for (const v8::mxl::NamedArea& area : document.namedAreas) {
            printLine(u"  " + area.name + u" — " + area.boundsText());
        }
    }
    if (document.printSettings.valid) {
        const v8::mxl::PrintSettings& settings = document.printSettings;
        std::u16string line = u"Печать:   ";
        line += settings.pageSize.empty() ? std::u16string(u"размер по умолчанию")
                                          : settings.pageSize;
        line += settings.orientation == 2 ? u", альбомная" : u", книжная";
        line += u", масштаб " + u16Number(static_cast<std::uint64_t>(settings.scale)) + u"%";
        printLine(line);
    }
    return 0;
}

int runCf(const std::vector<std::string>& args, const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 3) {
        printError(u"Укажите подкоманду: info, list, extract, config, tree, object или modules");
        return 2;
    }
    const std::string& subcommand = args[2];
    if (subcommand == "info") {
        if (args.size() < 4) {
            printError(u"Не указан файл контейнера.");
            return 2;
        }
        return runCfInfo(paths[3]);
    }
    if (subcommand == "list") {
        if (args.size() < 4) {
            printError(u"Не указан файл контейнера.");
            return 2;
        }
        std::uint64_t limit = 100;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--limit" && i + 1 < args.size()) {
                if (!parseCount(args[++i], limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg.rfind("--limit=", 0) == 0) {
                if (!parseCount(arg.substr(8), limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfList(paths[3], limit);
    }
    if (subcommand == "extract") {
        if (args.size() < 5) {
            printError(u"Не указаны файл контейнера и каталог.");
            return 2;
        }
        std::string name;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--name" && i + 1 < args.size()) {
                name = args[++i];
            } else if (arg.rfind("--name=", 0) == 0) {
                name = arg.substr(7);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfExtract(paths[3], paths[4], name);
    }
    if (subcommand == "config") {
        if (args.size() < 4) {
            printError(u"Не указан файл конфигурации.");
            return 2;
        }
        return runCfConfig(paths[3]);
    }
    if (subcommand == "modules") {
        if (args.size() < 4) {
            printError(u"Не указан файл конфигурации.");
            return 2;
        }
        std::string object;
        std::string category;
        std::uint64_t limit = 100;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--object" && i + 1 < args.size()) {
                object = args[++i];
            } else if (arg.rfind("--object=", 0) == 0) {
                object = arg.substr(9);
            } else if (arg == "--category" && i + 1 < args.size()) {
                category = args[++i];
            } else if (arg.rfind("--category=", 0) == 0) {
                category = arg.substr(11);
            } else if (arg == "--limit" && i + 1 < args.size()) {
                if (!parseCount(args[++i], limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg.rfind("--limit=", 0) == 0) {
                if (!parseCount(arg.substr(8), limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg == "--all") {
                limit = 0;
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfModules(paths[3], object, category, limit);
    }
    if (subcommand == "tree") {
        if (args.size() < 4) {
            printError(u"Не указан файл конфигурации.");
            return 2;
        }
        std::uint64_t depth = 2;
        std::uint64_t limit = 100;
        std::string category;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--depth" && i + 1 < args.size()) {
                if (!parseCount(args[++i], depth)) {
                    printError(u"Неверное значение параметра --depth");
                    return 2;
                }
            } else if (arg.rfind("--depth=", 0) == 0) {
                if (!parseCount(arg.substr(8), depth)) {
                    printError(u"Неверное значение параметра --depth");
                    return 2;
                }
            } else if (arg == "--limit" && i + 1 < args.size()) {
                if (!parseCount(args[++i], limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg.rfind("--limit=", 0) == 0) {
                if (!parseCount(arg.substr(8), limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg == "--all") {
                limit = 0;
            } else if (arg == "--category" && i + 1 < args.size()) {
                category = args[++i];
            } else if (arg.rfind("--category=", 0) == 0) {
                category = arg.substr(11);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfTree(paths[3], depth, limit, category);
    }
    if (subcommand == "object") {
        if (args.size() < 5) {
            printError(u"Укажите файл конфигурации и объект.");
            return 2;
        }
        return runCfObject(paths[3], args[4]);
    }
    if (subcommand == "form") {
        if (args.size() < 5) {
            printError(u"Укажите файл конфигурации и объект.");
            return 2;
        }
        std::string form;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--form" && i + 1 < args.size()) {
                form = args[++i];
            } else if (arg.rfind("--form=", 0) == 0) {
                form = arg.substr(7);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfForm(paths[3], args[4], form);
    }
    if (subcommand == "mxl") {
        if (args.size() < 5) {
            printError(u"Укажите файл конфигурации и объект.");
            return 2;
        }
        std::string templateName;
        for (std::size_t i = 5; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--template" && i + 1 < args.size()) {
                templateName = args[++i];
            } else if (arg.rfind("--template=", 0) == 0) {
                templateName = arg.substr(11);
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runCfMxl(paths[3], args[4], templateName);
    }
    printError(u"Неизвестная подкоманда cf: " + v8::base::fromUtf8(subcommand));
    return 2;
}

int runOneCdConfig(const std::filesystem::path& path, const std::filesystem::path& outDir,
                   std::uint64_t limit, bool showDeleted) {
    std::u16string error;
    const std::unique_ptr<v8::storage::Database> database =
        v8::storage::Database::open(path, &error);
    if (database == nullptr) {
        printError(error);
        return 1;
    }
    const v8::storage::Table* config = database->findTable(u"CONFIG");
    if (config == nullptr) {
        printError(u"В базе нет таблицы CONFIG.");
        return 1;
    }

    int filenameIndex = -1;
    int dataIndex = -1;
    for (std::size_t i = 0; i < config->fields().size(); ++i) {
        if (v8::base::equalsIgnoreCase(config->fields()[i].name, u"FILENAME")) {
            filenameIndex = static_cast<int>(i);
        }
        if (v8::base::equalsIgnoreCase(config->fields()[i].name, u"BINARYDATA")) {
            dataIndex = static_cast<int>(i);
        }
    }
    if (filenameIndex < 0 || dataIndex < 0) {
        printError(u"В таблице CONFIG нет полей FILENAME и BINARYDATA.");
        return 1;
    }

    if (!outDir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(outDir, ec);
        if (ec && !std::filesystem::is_directory(outDir)) {
            printError(u"Не удалось создать каталог: " + outDir.u16string());
            return 1;
        }
    }

    printLine(padRight(u"Имя", 45) + padRight(u"Blob", 10) + padRight(u"Данные", 10) + u"Тип");
    std::uint64_t live = 0;
    std::uint64_t shown = 0;
    std::uint64_t failed = 0;
    std::uint64_t extracted = 0;
    for (std::uint32_t index = 0; index < config->recordCount(); ++index) {
        v8::storage::Record record;
        if (!config->readRecord(index, record, &error)) {
            printError(error);
            return 1;
        }
        if (record.deleted && !showDeleted) {
            continue;
        }
        ++live;
        if (shown >= limit) {
            continue;
        }

        const v8::storage::Value& nameValue =
            record.values[static_cast<std::size_t>(filenameIndex)];
        const v8::storage::Value& dataValue = record.values[static_cast<std::size_t>(dataIndex)];
        std::vector<std::uint8_t> blob;
        if (dataValue.kind == v8::storage::ValueKind::Image ||
            dataValue.kind == v8::storage::ValueKind::Text ||
            dataValue.kind == v8::storage::ValueKind::Memo) {
            if (!config->readBlob(dataValue.blob, blob, &error)) {
                printError(nameValue.text + u": " + error);
                ++failed;
                continue;
            }
        }

        std::vector<std::uint8_t> payload;
        if (!blob.empty()) {
            const std::optional<std::vector<std::uint8_t>> inflated =
                v8::storage::inflateRaw(blob, v8::storage::kDefaultInflateLimit, nullptr);
            if (!inflated.has_value()) {
                printError(nameValue.text + u": не удалось распаковать BINARYDATA");
                ++failed;
                continue;
            }
            payload = *inflated;
        }

        ++shown;
        printLine(padRight(nameValue.text, 45) +
                  padRight(u16Number(static_cast<std::uint64_t>(blob.size())), 10) +
                  padRight(u16Number(static_cast<std::uint64_t>(payload.size())), 10) +
                  payloadKind(payload));

        if (!outDir.empty()) {
            const std::filesystem::path target = uniqueTargetPath(outDir, nameValue.text);
            if (!writeBytes(target, payload, &error)) {
                printError(error);
                ++failed;
            } else {
                ++extracted;
            }
        }
    }

    printLine(u"Живых строк: " + u16Number(live) + u", показано: " + u16Number(shown) +
              u", ошибок: " + u16Number(failed));
    if (!outDir.empty()) {
        printLine(u"Извлечено файлов: " + u16Number(extracted) + u" в " + outDir.u16string());
    }
    return failed == 0 ? 0 : 1;
}

int runOneCd(const std::vector<std::string>& args,
             const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 3) {
        printError(u"Укажите подкоманду: info, tables, fields, dump или config");
        return 2;
    }
    const std::string& subcommand = args[2];
    if (subcommand == "info") {
        if (args.size() < 4) {
            printError(u"Не указан файл базы.");
            return 2;
        }
        return runOneCdInfo(paths[3]);
    }
    if (subcommand == "tables") {
        if (args.size() < 4) {
            printError(u"Не указан файл базы.");
            return 2;
        }
        return runOneCdTables(paths[3]);
    }
    if (subcommand == "dump") {
        if (args.size() < 5) {
            printError(u"Не указаны файл базы и таблица.");
            return 2;
        }
        DumpOptions options;
        std::u16string error;
        if (!parseDumpOptions(args, 5, options, error)) {
            printError(error);
            return 2;
        }
        return runOneCdDump(paths[3], args[4], options);
    }
    if (subcommand == "fields") {
        if (args.size() < 5) {
            printError(u"Не указаны файл базы и таблица.");
            return 2;
        }
        return runOneCdFields(paths[3], args[4]);
    }
    if (subcommand == "config") {
        if (args.size() < 4) {
            printError(u"Не указан файл базы.");
            return 2;
        }
        std::filesystem::path outDir;
        std::uint64_t limit = ~std::uint64_t{0};
        bool showDeleted = false;
        for (std::size_t i = 4; i < args.size(); ++i) {
            const std::string& arg = args[i];
            if (arg == "--all") {
                showDeleted = true;
            } else if (arg == "--extract" && i + 1 < args.size()) {
                outDir = paths[++i];
            } else if (arg.rfind("--extract=", 0) == 0) {
                outDir = pathFromU16(v8::base::fromUtf8(arg.substr(10)));
            } else if (arg == "--limit" && i + 1 < args.size()) {
                if (!parseCount(args[++i], limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else if (arg.rfind("--limit=", 0) == 0) {
                if (!parseCount(arg.substr(8), limit)) {
                    printError(u"Неверное значение параметра --limit");
                    return 2;
                }
            } else {
                printError(u"Неизвестный параметр: " + v8::base::fromUtf8(arg));
                return 2;
            }
        }
        return runOneCdConfig(paths[3], outDir, limit, showDeleted);
    }
    printError(u"Неизвестная подкоманда 1cd: " + v8::base::fromUtf8(subcommand));
    return 2;
}

int runCli(const std::vector<std::string>& args, const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 2) {
        printUsage();
        return 2;
    }

    const std::string& command = args[1];
    if (command == "version" || command == "--version" || command == "-v") {
        printLine(u"v8toolkit " + v8::base::fromUtf8(std::string(v8::base::kVersion)));
        printLine(u"Платформа: " + v8::base::fromUtf8(v8::base::platformInfo()));
        printLine(u"Компилятор: " + v8::base::fromUtf8(v8::base::compilerInfo()));
        return 0;
    }
    if (command == "help" || command == "--help" || command == "-h") {
        printUsage();
        return 0;
    }
    if (command == "1cd") {
        return runOneCd(args, paths);
    }
    if (command == "cf") {
        return runCf(args, paths);
    }

    if (command != "check" && command != "lex" && command != "run") {
        printError(u"Неизвестная команда: " + v8::base::fromUtf8(command));
        printUsage();
        return 2;
    }
    if (args.size() < 3 || paths.size() < 3) {
        printError(u"Не указан файл модуля.");
        printUsage();
        return 2;
    }

    const std::filesystem::path& path = paths[2];
    if (command == "check") {
        return runCheck(path);
    }
    if (command == "lex") {
        return runLex(path);
    }
    return runModule(path);
}

} // namespace

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
    setupConsole();
    std::vector<std::string> args;
    std::vector<std::filesystem::path> paths;
    args.reserve(static_cast<std::size_t>(argc));
    paths.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        args.push_back(toUtf8(argv[i]));
        paths.emplace_back(argv[i]);
    }
    return runCli(args, paths);
}
#else
int main(int argc, char** argv) {
    setupConsole();
    std::vector<std::string> args;
    std::vector<std::filesystem::path> paths;
    args.reserve(static_cast<std::size_t>(argc));
    paths.reserve(static_cast<std::size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        args.emplace_back(argv[i]);
        paths.emplace_back(argv[i]);
    }
    return runCli(args, paths);
}
#endif
