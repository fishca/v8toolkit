#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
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
#include "v8/storage/bytes.h"
#include "v8/storage/database.h"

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
    printLine(
        u"  v8tool 1cd dump <файл.1CD> <таблица>  строки (--limit, --offset, --json, --all, --blobs)");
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

int runOneCd(const std::vector<std::string>& args,
             const std::vector<std::filesystem::path>& paths) {
    if (args.size() < 3) {
        printError(u"Укажите подкоманду: info, tables или dump");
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
