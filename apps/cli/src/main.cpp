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
