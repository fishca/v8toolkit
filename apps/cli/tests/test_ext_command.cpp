// CLI-тесты `v8tool ext`: ссылочные реквизиты, реквизиты и модуль управляемой
// формы, правка элементов, команд и заголовка внешней обработки.
//
// Каждый тест сам создаёт временный .epf через `v8tool ext new` и проверяет
// результат теми же командами CLI (`ext info`, `ext form-attr list`,
// `ext form-module get`, `ext form command list`, `cf form`, `cf extract`).
// Файлы 1С не используются.

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "test_framework.h"

namespace {

namespace fs = std::filesystem;

// ---- запуск собранного v8tool -------------------------------------------------

struct Run {
    int exitCode = -1;
    std::string output;
    bool has(std::string_view part) const {
        return output.find(part) != std::string::npos;
    }
};

bool ok(const Run& run, const char* label) {
    if (run.exitCode == 0) {
        return true;
    }
    std::cerr << "  [" << label << "] код возврата " << run.exitCode << "\n"
              << run.output << "\n";
    return false;
}

#define CHECK_RUN_OK(run) CHECK(ok((run), #run))

std::string utf8(const fs::path& path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

std::string readText(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(stream)),
                       std::istreambuf_iterator<char>());
}

void writeText(const fs::path& path, std::string_view text) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(text.data(), static_cast<std::streamsize>(text.size()));
}

void writeBytes(const fs::path& path, const std::vector<std::uint8_t>& bytes) {
    std::ofstream stream(path, std::ios::binary);
    stream.write(reinterpret_cast<const char*>(bytes.data()),
                 static_cast<std::streamsize>(bytes.size()));
}

bool extractedContains(const fs::path& directory, std::string_view text) {
    if (!fs::is_directory(directory)) {
        return false;
    }
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(directory)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        if (readText(entry.path()).find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

fs::path v8toolPath() {
    if (const char* env = std::getenv("V8_CLI_V8TOOL"); env != nullptr && *env != '\0') {
        return fs::path(std::string(env));
    }
#if defined(_WIN32)
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length =
            ::GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size()) {
            buffer.resize(length);
            const fs::path self(buffer);
            const fs::path testsDir = self.parent_path();
            const fs::path buildCliDir = testsDir.parent_path();
            // Одноконфигурационные генераторы (MinGW Makefiles, Ninja, Unix
            // Makefiles): .../build/apps/cli/tests/v8_cli_tests.exe ->
            // .../build/apps/cli/v8tool.exe.  Visual Studio кладёт оба exe в
            // подпапку конфигурации: .../tests/Release/v8_cli_tests.exe ->
            // .../cli/Release/v8tool.exe.
            const fs::path candidates[] = {
                buildCliDir / L"v8tool.exe",
                buildCliDir.parent_path() / testsDir.filename() / L"v8tool.exe",
            };
            std::error_code code;
            for (const fs::path& candidate : candidates) {
                if (fs::exists(candidate, code)) {
                    return candidate;
                }
            }
            return candidates[0];
        }
        buffer.resize(buffer.size() * 2);
    }
#else
    std::error_code code;
    const fs::path self = fs::read_symlink("/proc/self/exe", code);
    if (code) {
        return {};
    }
    return self.parent_path().parent_path() / "v8tool";
#endif
}

class TempDir {
public:
    TempDir() {
        static int counter = 0;
        directory_ =
            fs::temp_directory_path() /
            ("v8toolkit-cli-ext-" + std::to_string(++counter) + "-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::error_code code;
        fs::create_directories(directory_, code);
    }
    ~TempDir() {
        std::error_code code;
        fs::remove_all(directory_, code);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    TempDir(TempDir&&) = delete;
    TempDir& operator=(TempDir&&) = delete;

    const fs::path& path() const {
        return directory_;
    }
    fs::path file(std::string_view name) const {
        return directory_ / fs::path(std::string(name));
    }

private:
    fs::path directory_;
};

#if defined(_WIN32)
std::wstring widen(const std::string& text) {
    if (text.empty()) {
        return {};
    }
    const int size = ::MultiByteToWideChar(CP_UTF8, 0, text.data(),
                                           static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                          result.data(), size);
    return result;
}

std::wstring quoteArgument(const std::wstring& argument) {
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        return argument;
    }
    std::wstring result(1, L'"');
    for (auto it = argument.begin();; ++it) {
        std::size_t backslashes = 0;
        while (it != argument.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == argument.end()) {
            result.append(backslashes * 2, L'\\');
            break;
        }
        if (*it == L'"') {
            result.append(backslashes * 2 + 1, L'\\');
            result.push_back(L'"');
        } else {
            result.append(backslashes, L'\\');
            result.push_back(*it);
        }
    }
    result.push_back(L'"');
    return result;
}
#endif

/// Запускает v8tool с аргументами (UTF-8), вывод stdout и stderr собирает в
/// файл во временном каталоге теста и возвращает его текст и код возврата.
Run runTool(const TempDir& dir, const std::vector<std::string>& args) {
    static int counter = 0;
    const fs::path capture = dir.file("run-" + std::to_string(++counter) + ".txt");
    Run run;
    const fs::path exe = v8toolPath();
    if (exe.empty()) {
        run.exitCode = -2;
        run.output = "v8tool не найден рядом с тестом";
        return run;
    }
#if defined(_WIN32)
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    const HANDLE outputHandle =
        ::CreateFileW(capture.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    const HANDLE inputHandle =
        ::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &security,
                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (outputHandle == INVALID_HANDLE_VALUE || inputHandle == INVALID_HANDLE_VALUE) {
        if (outputHandle != INVALID_HANDLE_VALUE) {
            ::CloseHandle(outputHandle);
        }
        if (inputHandle != INVALID_HANDLE_VALUE) {
            ::CloseHandle(inputHandle);
        }
        run.exitCode = -3;
        run.output = "не удалось создать файл вывода";
        return run;
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    startup.hStdInput = inputHandle;
    startup.hStdOutput = outputHandle;
    startup.hStdError = outputHandle;
    PROCESS_INFORMATION process{};
    std::wstring commandLine = quoteArgument(exe.wstring());
    for (const std::string& argument : args) {
        commandLine += L' ';
        commandLine += quoteArgument(widen(argument));
    }
    std::wstring mutableCommand = commandLine;
    const BOOL created = ::CreateProcessW(exe.c_str(), mutableCommand.data(), nullptr,
                                          nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr,
                                          &startup, &process);
    ::CloseHandle(outputHandle);
    ::CloseHandle(inputHandle);
    if (!created) {
        run.exitCode = -3;
        run.output = "не удалось запустить v8tool";
        return run;
    }
    ::WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    ::GetExitCodeProcess(process.hProcess, &code);
    ::CloseHandle(process.hThread);
    ::CloseHandle(process.hProcess);
    run.exitCode = static_cast<int>(code);
    run.output = readText(capture);
    return run;
#else
    std::vector<std::string> storage;
    storage.push_back(exe.string());
    storage.insert(storage.end(), args.begin(), args.end());
    std::vector<char*> argv;
    argv.reserve(storage.size() + 1);
    for (std::string& argument : storage) {
        argv.push_back(argument.data());
    }
    argv.push_back(nullptr);
    const pid_t pid = ::fork();
    if (pid == 0) {
        const int fd = ::open(capture.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd < 0) {
            ::_exit(127);
        }
        ::dup2(fd, STDOUT_FILENO);
        ::dup2(fd, STDERR_FILENO);
        if (fd > STDERR_FILENO) {
            ::close(fd);
        }
        ::execv(storage[0].c_str(), argv.data());
        ::_exit(127);
    }
    if (pid < 0) {
        run.exitCode = -3;
        run.output = "не удалось запустить v8tool";
        return run;
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    run.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -4;
    run.output = readText(capture);
    return run;
#endif
}

// ---- разбор вывода `cf form` --------------------------------------------------

/// Отступ строки элемента формы с данным именем (0 — не найден).  Строка
/// элемента в `cf form` выглядит как «  [Поле ввода] Поле1 …».
std::size_t itemIndent(const std::string& output, const std::string& name) {
    const std::string marker = "] " + name;
    std::size_t pos = 0;
    while ((pos = output.find(marker, pos)) != std::string::npos) {
        std::size_t lineStart = output.rfind('\n', pos);
        lineStart = lineStart == std::string::npos ? 0 : lineStart + 1;
        std::size_t indent = 0;
        while (lineStart + indent < output.size() && output[lineStart + indent] == ' ') {
            ++indent;
        }
        if (lineStart + indent < output.size() && output[lineStart + indent] == '[') {
            return indent;
        }
        pos += marker.size();
    }
    return 0;
}

/// Позиция строки элемента формы с данным именем в выводе `cf form`.
std::size_t itemPosition(const std::string& output, const std::string& name) {
    const std::size_t pos = output.find("] " + name);
    return pos == std::string::npos ? output.size() + 1 : pos;
}

std::string base64Encode(const std::vector<std::uint8_t>& bytes) {
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (std::size_t i = 0; i < bytes.size(); i += 3) {
        const std::uint32_t b0 = bytes[i];
        const std::uint32_t b1 = i + 1 < bytes.size() ? bytes[i + 1] : 0;
        const std::uint32_t b2 = i + 2 < bytes.size() ? bytes[i + 2] : 0;
        const std::uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(alphabet[(triple >> 18) & 0x3F]);
        out.push_back(alphabet[(triple >> 12) & 0x3F]);
        out.push_back(i + 1 < bytes.size() ? alphabet[(triple >> 6) & 0x3F] : '=');
        out.push_back(i + 2 < bytes.size() ? alphabet[triple & 0x3F] : '=');
    }
    return out;
}

/// Запускает команду, ожидая успех; удобно для подготовки состояния теста.
void expectOk(const TempDir& dir, const std::vector<std::string>& args, const char* label) {
    const Run run = runTool(dir, args);
    CHECK(ok(run, label));
}

} // namespace

// ---- Ссылочные реквизиты ------------------------------------------------------

V8_TEST(cli_ext_reference_attributes) {
    TempDir dir;
    const std::string epf = utf8(dir.file("ref.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");

    const std::string g1 = "11111111-1111-1111-1111-111111111111";
    const std::string g2 = "22222222-2222-2222-2222-222222222222";
    const std::string g3 = "33333333-3333-3333-3333-333333333333";
    const std::string g4 = "44444444-4444-4444-4444-444444444444";

    Run add = runTool(dir, {"ext", "attr", "add", epf, "РеквизитСсылка", "--type",
                            "reference", "--ref-guid", g1, "--ref-guid", g2});
    CHECK_RUN_OK(add);
    CHECK(add.has("Ссылка"));

    Run info = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(info);
    CHECK(info.has("РеквизитСсылка — Ссылка (" + g1 + ", " + g2 + ")"));

    // Обновление: список GUID-ов задаётся через запятую и заменяет прежний.
    Run set = runTool(dir, {"ext", "attr", "set", epf, "РеквизитСсылка", "--type",
                            "reference", "--ref-guid", g3 + "," + g4});
    CHECK_RUN_OK(set);
    info = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(info);
    CHECK(info.has("РеквизитСсылка — Ссылка (" + g3 + ", " + g4 + ")"));
    CHECK(!info.has(g1));
    CHECK(!info.has(g2));

    // Колонка табличной части.
    expectOk(dir, {"ext", "tab", "add", epf, "Товары"}, "ext tab add");
    Run column = runTool(dir, {"ext", "tab-attr", "add", epf, "Товары",
                               "КолонкаСсылка", "--type", "reference", "--ref-guid", g1});
    CHECK_RUN_OK(column);
    CHECK(column.has("Ссылка"));
    info = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(info);
    CHECK(info.has("КолонкаСсылка — Ссылка (" + g1 + ")"));

    // Реквизит управляемой формы.
    Run formAttr = runTool(dir, {"ext", "form-attr", "add", epf, "Форма1",
                                 "РеквизитФормыСсылка", "--type", "reference",
                                 "--ref-guid", g2});
    CHECK_RUN_OK(formAttr);
    CHECK(formAttr.has("Ссылка"));
    Run list = runTool(dir, {"ext", "form-attr", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    CHECK(list.has("РеквизитФормыСсылка — Ссылка (" + g2 + ")"));
}

V8_TEST(cli_ext_reference_option_errors) {
    TempDir dir;
    const std::string epf = utf8(dir.file("ref-errors.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    const std::string g1 = "11111111-1111-1111-1111-111111111111";

    // Ссылочный тип без GUID-ов типа.
    Run missing = runTool(dir, {"ext", "attr", "add", epf, "Р", "--type", "reference"});
    CHECK_EQ(missing.exitCode, 2);
    CHECK(missing.has("--ref-guid"));

    // --ref-guid с нессылочным типом.
    Run conflict = runTool(dir, {"ext", "attr", "add", epf, "Р", "--type", "string",
                                 "--ref-guid", g1});
    CHECK_EQ(conflict.exitCode, 2);
    CHECK(conflict.has("--ref-guid"));

    // --ref-guid без --type при добавлении.
    Run noType = runTool(dir, {"ext", "attr", "add", epf, "Р", "--ref-guid", g1});
    CHECK_EQ(noType.exitCode, 2);
    CHECK(noType.has("--type reference"));

    // Не GUID.
    Run badGuid = runTool(dir, {"ext", "attr", "add", epf, "Р", "--type", "reference",
                                "--ref-guid", "not-a-guid"});
    CHECK_EQ(badGuid.exitCode, 2);
    CHECK(badGuid.has("GUID"));

    // Пустое значение --ref-guid.
    Run empty = runTool(dir, {"ext", "attr", "add", epf, "Р", "--type", "reference",
                              "--ref-guid", ""});
    CHECK_EQ(empty.exitCode, 2);

    // Для существующего нессылочного реквизита одного --ref-guid тоже мало:
    // без --type reference получился бы строковый реквизит с GUID-ами ссылок.
    expectOk(dir, {"ext", "attr", "add", epf, "Строка", "--type", "string"},
             "ext attr add string");
    Run setNoType = runTool(dir, {"ext", "attr", "set", epf, "Строка", "--ref-guid",
                                  g1});
    CHECK_EQ(setNoType.exitCode, 2);
    CHECK(setNoType.has("--type reference"));

    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");
    Run formSetNoType = runTool(dir, {"ext", "form-attr", "set", epf, "Форма1",
                                      "Объект", "--ref-guid", g1});
    CHECK_EQ(formSetNoType.exitCode, 2);
    CHECK(formSetNoType.has("--type reference"));

    // Ни один из отклонённых вариантов не создал реквизит.
    Run info = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(info);
    CHECK(!info.has("Р — "));
    CHECK(info.has("Строка — Строка(20)"));
    CHECK(!info.has(g1));

    // После отклонённой правки реквизит формы остался строковым и без ссылок.
    Run list = runTool(dir, {"ext", "form-attr", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    CHECK(!list.has(g1));
}

// ---- Реквизиты формы: list / set / remove -------------------------------------

V8_TEST(cli_ext_form_attribute_crud) {
    TempDir dir;
    const std::string epf = utf8(dir.file("form-attr.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");

    Run add = runTool(dir, {"ext", "form-attr", "add", epf, "Форма1", "Реквизит1",
                            "--type", "number", "--digits", "12", "--fraction", "3",
                            "--synonym", "Число"});
    CHECK_RUN_OK(add);
    CHECK(add.has("Число(12,3)"));

    Run list = runTool(dir, {"ext", "form-attr", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    CHECK(list.has("Реквизит1 — Число(12,3) («Число») [id 2]"));

    // Галочка «Использовать всегда» относится только к колонкам таблицы
    // значений.  Скалярный реквизит и неверное значение флага отклоняются.
    Run notTable = runTool(dir, {"ext", "form-attr", "use-always", epf, "Форма1",
                                 "Реквизит1", "Колонка", "on"});
    CHECK_EQ(notTable.exitCode, 1);
    CHECK(notTable.has("не является таблицей значений"));
    Run badFlag = runTool(dir, {"ext", "form-attr", "use-always", epf, "Форма1",
                                "Реквизит1", "Колонка", "maybe"});
    CHECK_EQ(badFlag.exitCode, 2);

    // set: новое имя, синоним и тип (строка с длиной).
    Run set = runTool(dir, {"ext", "form-attr", "set", epf, "Форма1", "Реквизит1",
                            "--new-name", "Реквизит2", "--synonym", "Строка",
                            "--type", "string", "--length", "40"});
    CHECK_RUN_OK(set);
    list = runTool(dir, {"ext", "form-attr", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    CHECK(list.has("Реквизит2 — Строка(40) («Строка») [id 2]"));
    CHECK(!list.has("Реквизит1"));

    // Комментария у реквизита формы нет — параметр отклоняется.
    Run comment = runTool(dir, {"ext", "form-attr", "set", epf, "Форма1", "Реквизит2",
                                "--comment", "текст"});
    CHECK_EQ(comment.exitCode, 2);
    CHECK(comment.has("нет комментария"));

    // set без изменений.
    Run noChange = runTool(dir, {"ext", "form-attr", "set", epf, "Форма1", "Реквизит2"});
    CHECK_EQ(noChange.exitCode, 2);
    CHECK(noChange.has("Не указано, что менять"));

    Run remove = runTool(dir, {"ext", "form-attr", "remove", epf, "Форма1", "Реквизит2"});
    CHECK_RUN_OK(remove);
    CHECK(remove.has("Реквизит формы удалён: Реквизит2"));
    list = runTool(dir, {"ext", "form-attr", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    // На форме остаётся только автоматический реквизит «Объект».
    CHECK(list.has("Объект"));
    CHECK(!list.has("Реквизит2"));

    // Удаление несуществующего и список у несуществующей формы — ошибка (1).
    Run missing = runTool(dir, {"ext", "form-attr", "remove", epf, "Форма1", "НетТакого"});
    CHECK_EQ(missing.exitCode, 1);
    Run noForm = runTool(dir, {"ext", "form-attr", "list", epf, "НетТакой"});
    CHECK_EQ(noForm.exitCode, 1);
}

// `tests/fixtures/external_form_unknown_attr.epf` is the file produced by the
// metadata test `external_form_attribute_unknown_and_mixed_patterns`: it has
// an empty pattern, an unknown U branch, a mixed number/reference template and
// a string branch that was promoted from a reference-first mixed template.
// The CLI must read such records without dropping them and must not let the
// user silently rewrite a wholly unknown template.
V8_TEST(cli_ext_form_attribute_unknown_and_mixed_patterns) {
    TempDir dir;
    const fs::path epfPath = dir.file("unknown-pattern.epf");
    std::error_code copyError;
    fs::copy_file(fs::path(V8_CLI_TEST_FIXTURES) / "external_form_unknown_attr.epf",
                  epfPath, fs::copy_options::overwrite_existing, copyError);
    CHECK(!copyError);
    const std::string epf = utf8(epfPath);

    Run list = runTool(dir, {"ext", "form-attr", "list", epf, "Форма"});
    CHECK_RUN_OK(list);
    CHECK(list.has("Реквизиты формы «Форма»: 5"));
    CHECK(list.has("ПустойТип — Неизвестный тип: {\"Pattern\"}"));
    CHECK(list.has("НеизвестныйТег — Неизвестный тип"));
    CHECK(list.has("Смешанный — Число(8,3)"));
    CHECK(list.has("(есть неучтённые ветви)"));
    CHECK(list.has("СсылкаСоСтрокой — Строка(10)"));
    CHECK(list.has("11111111-2222-3333-4444-555555555555"));

    // A synonym is editable without touching the unknown template.
    Run synonym = runTool(dir, {"ext", "form-attr", "set", epf, "Форма", "ПустойТип",
                                "--synonym", "Новый синоним"});
    CHECK_RUN_OK(synonym);
    CHECK(synonym.has("Реквизит формы сохранён: ПустойТип — Неизвестный тип"));
    CHECK(synonym.has("{\"Pattern\"}"));
    list = runTool(dir, {"ext", "form-attr", "list", epf, "Форма"});
    CHECK_RUN_OK(list);
    CHECK(list.has("Новый синоним"));
    CHECK(list.has("Неизвестный тип: {\"Pattern\"}"));

    // The type of a fully unknown template cannot be changed: neither its
    // pattern nor its type status changes after the rejected operation.
    Run typeChange = runTool(dir, {"ext", "form-attr", "set", epf, "Форма", "ПустойТип",
                                   "--type", "number"});
    CHECK_EQ(typeChange.exitCode, 1);
    CHECK(typeChange.has("не распознан"));
    list = runTool(dir, {"ext", "form-attr", "list", epf, "Форма"});
    CHECK_RUN_OK(list);
    CHECK(list.has("ПустойТип — Неизвестный тип: {\"Pattern\"}"));
    CHECK(!list.has("ПустойТип — Число"));
}

// ---- Модуль управляемой формы -------------------------------------------------

V8_TEST(cli_ext_form_module_get_set) {
    TempDir dir;
    const std::string epf = utf8(dir.file("form-module.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");

    Run empty = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(empty);
    CHECK(empty.has("Модуль формы не заполнен"));

    const std::string moduleText =
        "&НаКлиенте\r\n"
        "Процедура Привет()\r\n"
        "\tСообщить(\"Привет\");\r\n"
        "КонецПроцедуры\r\n";
    const fs::path moduleFile = dir.file("module.bsl");
    writeText(moduleFile, moduleText);

    Run set = runTool(dir, {"ext", "form-module", "set", epf, "Форма1",
                            utf8(moduleFile)});
    CHECK_RUN_OK(set);
    CHECK(set.has("Модуль формы сохранён"));

    const fs::path outFile = dir.file("out.bsl");
    Run get = runTool(dir, {"ext", "form-module", "get", epf, "Форма1", "--out",
                            utf8(outFile)});
    CHECK_RUN_OK(get);
    CHECK(get.has("Модуль формы выгружен"));
    CHECK_EQ(readText(outFile), moduleText);

    Run getText = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(getText);
    CHECK(getText.has("Процедура Привет()"));
    CHECK(!getText.has("Модуль формы не заполнен"));

    Run badForm = runTool(dir, {"ext", "form-module", "get", epf, "НетТакой"});
    CHECK_EQ(badForm.exitCode, 1);

    Run missingFile = runTool(dir, {"ext", "form-module", "set", epf, "Форма1",
                                    utf8(dir.file("нет-файла.bsl"))});
    CHECK_EQ(missingFile.exitCode, 1);
}

// ---- Свойства элемента, события и заголовок -----------------------------------

V8_TEST(cli_ext_form_item_properties_and_events) {
    TempDir dir;
    const std::string epf = utf8(dir.file("item.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");
    expectOk(dir, {"ext", "form-attr", "add", epf, "Форма1", "Реквизит1", "--type",
                   "string", "--length", "30"},
             "form-attr add");
    expectOk(dir, {"ext", "form-field", "add", epf, "Форма1", "Реквизит1", "--name",
                   "Поле1", "--title", "Поле"},
             "form-field add");

    Run set = runTool(dir, {"ext", "form", "set-item", epf, "Форма1", "Поле1",
                            "--title", "Заголовок поля", "--tooltip", "Подсказка",
                            "--visible", "false"});
    CHECK_RUN_OK(set);
    CHECK(set.has("Элемент формы сохранён: Поле1"));
    CHECK(set.has("UUID формы:"));

    Run cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("Заголовок поля"));
    CHECK(cf.has("скрыт"));

    // Шрифт элемента и шрифт заголовка — те же спеки, что у `form set-item-db`.
    Run font = runTool(dir, {"ext", "form", "set-item", epf, "Форма1", "Поле1",
                             "--font", "face:Arial,size:12", "--title-font",
                             "style:NormalTextFont"});
    CHECK_RUN_OK(font);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("шрифт Arial"));

    // Событие OnChange поля ввода: обработчик ставится и заготовка пишется в модуль.
    Run event = runTool(dir, {"ext", "form", "set-item", epf, "Форма1", "Поле1",
                              "--event", "OnChange=ПолеПриИзменении"});
    CHECK_RUN_OK(event);
    CHECK(event.has("Созданы обработчики:"));
    CHECK(event.has("ПолеПриИзменении"));
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("события OnChange=ПолеПриИзменении"));
    Run module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(module.has("&НаКлиенте"));
    CHECK(module.has("Процедура ПолеПриИзменении(Элемент)"));

    // Снятие события без --no-handlers: процедура в модуле уже была, новых нет.
    Run remove = runTool(dir, {"ext", "form", "set-item", epf, "Форма1", "Поле1",
                               "--remove-event", "OnChange"});
    CHECK_RUN_OK(remove);
    CHECK(!remove.has("Созданы обработчики:"));
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(!cf.has("OnChange=ПолеПриИзменении"));

    // --no-handlers: событие записывается, модуль не меняется.
    Run noHandlers = runTool(dir, {"ext", "form", "set-item", epf, "Форма1", "Поле1",
                                   "--event", "OnChange=БезЗаготовки", "--no-handlers"});
    CHECK_RUN_OK(noHandlers);
    CHECK(!noHandlers.has("Созданы обработчики:"));
    module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(!module.has("БезЗаготовки"));
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("события OnChange=БезЗаготовки"));

    // --clear-events снимает все обработчики элемента.
    Run clear = runTool(dir, {"ext", "form", "set-item", epf, "Форма1", "Поле1",
                              "--clear-events"});
    CHECK_RUN_OK(clear);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(!cf.has("события OnChange=БезЗаготовки"));

    // Внешний файл сохраняется сразу: --apply не нужен и отклоняется.
    Run apply = runTool(dir, {"ext", "form", "set-item", epf, "Форма1", "Поле1",
                              "--title", "Нельзя", "--apply"});
    CHECK_EQ(apply.exitCode, 2);
    CHECK(apply.has("--apply"));

    // Несуществующий элемент — ошибка (1).
    Run missing = runTool(dir, {"ext", "form", "set-item", epf, "Форма1", "НетТакого",
                                "--title", "X"});
    CHECK_EQ(missing.exitCode, 1);
}

V8_TEST(cli_ext_form_header_and_events) {
    TempDir dir;
    const std::string epf = utf8(dir.file("header.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");

    Run header = runTool(dir, {"ext", "form", "set-header", epf, "Форма1", "--title",
                               "Заголовок формы", "--auto-title", "false",
                               "--command-bar", "bottom", "--vertical-scroll", "use"});
    CHECK_RUN_OK(header);
    CHECK(header.has("Заголовок формы"));
    CHECK(header.has("Снизу"));
    CHECK(header.has("Использовать"));
    Run cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("Заголовок:  Заголовок формы"));
    CHECK(cf.has("Автозаголовок: нет"));
    CHECK(cf.has("Командная панель: Снизу"));
    CHECK(cf.has("Прокрутка:  Использовать"));

    // Заголовок без изменений — ошибка разбора.
    Run noChange = runTool(dir, {"ext", "form", "set-header", epf, "Форма1"});
    CHECK_EQ(noChange.exitCode, 2);
    CHECK(noChange.has("Не указаны изменения заголовка"));

    // События самой формы и заготовки процедур с директивой сервера/клиента.
    Run events = runTool(dir, {"ext", "form", "set-events", epf, "Форма1", "--event",
                               "OnCreateAtServer=ПриСозданииНаСервере", "--event",
                               "OnOpen=ПриОткрытии"});
    CHECK_RUN_OK(events);
    CHECK(events.has("Созданы обработчики:"));
    CHECK(events.has("ПриСозданииНаСервере"));
    CHECK(events.has("ПриОткрытии"));
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("OnCreateAtServer=ПриСозданииНаСервере"));
    CHECK(cf.has("OnOpen=ПриОткрытии"));
    Run module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(module.has("&НаСервере"));
    CHECK(module.has("Процедура ПриСозданииНаСервере(Отказ, СтандартнаяОбработка)"));
    CHECK(module.has("&НаКлиенте"));
    CHECK(module.has("Процедура ПриОткрытии(Отказ)"));

    // Без единого изменения событий — ошибка разбора.
    Run emptyEvents = runTool(dir, {"ext", "form", "set-events", epf, "Форма1"});
    CHECK_EQ(emptyEvents.exitCode, 2);
    CHECK(emptyEvents.has("Не указаны события"));

    // --clear-events снимает обработчики формы.
    Run clear = runTool(dir, {"ext", "form", "set-events", epf, "Форма1",
                              "--clear-events"});
    CHECK_RUN_OK(clear);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(!cf.has("OnCreateAtServer=ПриСозданииНаСервере"));
    CHECK(!cf.has("OnOpen=ПриОткрытии"));

    // --apply для внешнего файла отклоняется.
    Run apply = runTool(dir, {"ext", "form", "set-events", epf, "Форма1", "--event",
                              "OnOpen=ПриОткрытии", "--apply"});
    CHECK_EQ(apply.exitCode, 2);
    CHECK(apply.has("--apply"));
}

// ---- Группы, перемещения и удаление -------------------------------------------

V8_TEST(cli_ext_form_groups_and_moves) {
    TempDir dir;
    const std::string epf = utf8(dir.file("groups.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");
    expectOk(dir, {"ext", "form-attr", "add", epf, "Форма1", "Реквизит1"}, "attr 1");
    expectOk(dir, {"ext", "form-attr", "add", epf, "Форма1", "Реквизит2"}, "attr 2");
    expectOk(dir, {"ext", "form-field", "add", epf, "Форма1", "Реквизит1", "--name",
                   "Поле1"},
             "field 1");
    expectOk(dir, {"ext", "form-field", "add", epf, "Форма1", "Реквизит2", "--name",
                   "Поле2"},
             "field 2");

    Run addGroup = runTool(dir, {"ext", "form", "add-group", epf, "Форма1",
                                 "Группа1", "--title", "Группа", "--orientation",
                                 "Horizontal", "--behavior", "Collapsible",
                                 "--show-title", "true", "--collapsed", "true",
                                 "--hspacing", "Single", "--back-color", "#FF0000",
                                 "--title-font", "face:Arial,size:12"});
    CHECK_RUN_OK(addGroup);
    CHECK(addGroup.has("Группа добавлена: Группа1"));
    Run cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("] Группа1"));
    CHECK(cf.has("раскрываемая"));
    CHECK(cf.has("фон #FF0000"));

    // Перенос полей в группу: вложенность видна по отступу в `cf form`.
    Run to1 = runTool(dir, {"ext", "form", "move-field-to-group", epf, "Форма1",
                            "Поле1", "Группа1"});
    CHECK_RUN_OK(to1);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK_EQ(itemIndent(cf.output, "Поле1"), 4u);
    expectOk(dir, {"ext", "form", "move-field-to-group", epf, "Форма1", "Поле2",
                   "--group", "Группа1"},
             "move field 2");

    // Порядок в группе: Поле1, Поле2; --up поднимает Поле2.
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(itemPosition(cf.output, "Поле1") < itemPosition(cf.output, "Поле2"));
    Run reorder = runTool(dir, {"ext", "form", "move-field-in-group", epf, "Форма1",
                                "Группа1", "Поле2", "--up"});
    CHECK_RUN_OK(reorder);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(itemPosition(cf.output, "Поле2") < itemPosition(cf.output, "Поле1"));
    CHECK_EQ(itemIndent(cf.output, "Поле2"), 4u);

    // set-group: новое имя и заголовок.
    Run rename = runTool(dir, {"ext", "form", "set-group", epf, "Форма1", "Группа1",
                               "ГруппаНовая", "--title", "Новый заголовок"});
    CHECK_RUN_OK(rename);
    CHECK(rename.has("Группа формы сохранена: ГруппаНовая"));
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("] ГруппаНовая"));
    CHECK(cf.has("Новый заголовок"));
    CHECK(!cf.has("] Группа1 "));

    // Возврат поля из группы на верхний уровень (с проверкой имени группы).
    Run out = runTool(dir, {"ext", "form", "move-field-out-of-group", epf, "Форма1",
                            "Поле2", "ГруппаНовая"});
    CHECK_RUN_OK(out);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK_EQ(itemIndent(cf.output, "Поле2"), 2u);
    CHECK_EQ(itemIndent(cf.output, "Поле1"), 4u);

    // move-item: перестановка верхнеуровневых надписей.
    expectOk(dir, {"ext", "form", "add-decoration", epf, "Форма1", "Надпись1",
                   "--title", "Первая"},
             "decoration 1");
    expectOk(dir, {"ext", "form", "add-decoration", epf, "Форма1", "Надпись2",
                   "--title", "Вторая"},
             "decoration 2");
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(itemPosition(cf.output, "Надпись1") < itemPosition(cf.output, "Надпись2"));
    Run move = runTool(dir, {"ext", "form", "move-item", epf, "Форма1", "Надпись1",
                             "--down"});
    CHECK_RUN_OK(move);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(itemPosition(cf.output, "Надпись2") < itemPosition(cf.output, "Надпись1"));

    // remove-item удаляет элемент вместе с вложенными: группа с полем снимается
    // целиком, а поле верхнего уровня остаётся.
    Run removed = runTool(dir, {"ext", "form", "remove-item", epf, "Форма1",
                                "ГруппаНовая"});
    CHECK_RUN_OK(removed);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(!cf.has("] ГруппаНовая"));
    CHECK(!cf.has("] Поле1"));
    CHECK(cf.has("] Поле2"));

    // set-group без нового имени: меняется только заголовок.
    expectOk(dir, {"ext", "form", "add-group", epf, "Форма1", "Группа2"}, "group 2");
    Run titleOnly = runTool(dir, {"ext", "form", "set-group", epf, "Форма1",
                                  "Группа2", "--title", "Только заголовок"});
    CHECK_RUN_OK(titleOnly);
    CHECK(titleOnly.has("Группа формы сохранена: Группа2"));
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("] Группа2"));
    CHECK(cf.has("Только заголовок"));
    expectOk(dir, {"ext", "form", "remove-item", epf, "Форма1", "Группа2"},
             "remove group 2");

    // move-item без направления и удаление несуществующего элемента.
    Run noDirection = runTool(dir, {"ext", "form", "move-item", epf, "Форма1",
                                    "Надпись1"});
    CHECK_EQ(noDirection.exitCode, 2);
    CHECK(noDirection.has("Укажите --up или --down"));
    Run missing = runTool(dir, {"ext", "form", "remove-item", epf, "Форма1",
                                "НетТакого"});
    CHECK_EQ(missing.exitCode, 1);
}

// ---- Кнопки, команды, надписи, страницы ----------------------------------------

V8_TEST(cli_ext_form_buttons_and_commands) {
    TempDir dir;
    const std::string epf = utf8(dir.file("buttons.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");

    Run emptyList = runTool(dir, {"ext", "form", "command", "list", epf, "Форма1"});
    CHECK_RUN_OK(emptyList);
    CHECK(emptyList.has("нет команд"));

    Run button = runTool(dir, {"ext", "form", "add-button", epf, "Форма1", "Кнопка1",
                               "--title", "Выполнить", "--command", "Команда1",
                               "--action", "ВыполнитьДействие"});
    CHECK_RUN_OK(button);
    CHECK(button.has("Кнопка добавлена: Кнопка1"));
    CHECK(button.has("Созданы обработчики:"));
    CHECK(button.has("ВыполнитьДействие"));

    Run list = runTool(dir, {"ext", "form", "command", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    CHECK(list.has("Команда1"));
    CHECK(list.has("Выполнить"));
    CHECK(list.has("ВыполнитьДействие"));
    CHECK(list.has("[id "));

    Run cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("] Кнопка1"));
    CHECK(cf.has("Выполнить"));
    Run module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(module.has("Процедура ВыполнитьДействие(Команда)"));

    // set: новое имя, синоним и обработчик; заготовка нового обработчика дописана.
    Run set = runTool(dir, {"ext", "form", "command", "set", epf, "Форма1",
                            "Команда1", "--new-name", "Команда2", "--synonym",
                            "Новая команда", "--action", "ДругоеДействие"});
    CHECK_RUN_OK(set);
    CHECK(set.has("Команда формы сохранена: Команда2"));
    CHECK(set.has("ДругоеДействие"));
    list = runTool(dir, {"ext", "form", "command", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    CHECK(list.has("Команда2"));
    CHECK(list.has("Новая команда"));
    CHECK(list.has("ДругоеДействие"));
    CHECK(!list.has("Команда1"));
    module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(module.has("Процедура ДругоеДействие(Команда)"));

    // Смена действия с --no-handlers не трогает модуль.
    Run silentAction = runTool(dir, {"ext", "form", "command", "set", epf, "Форма1",
                                     "Команда2", "--action", "БезЗаготовки",
                                     "--no-handlers"});
    CHECK_RUN_OK(silentAction);
    module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(!module.has("БезЗаготовки"));
    CHECK(module.has("Процедура ДругоеДействие(Команда)"));

    // Команду, занятую кнопкой, удалить нельзя.
    Run busy = runTool(dir, {"ext", "form", "command", "remove", epf, "Форма1",
                             "Команда2"});
    CHECK_EQ(busy.exitCode, 1);

    // Без --no-handlers кнопка дописывает заготовку и для нестандартного действия.
    Run button2 = runTool(dir, {"ext", "form", "add-button", epf, "Форма1",
                                "Кнопка2", "--command", "КомандаБезОбработчика",
                                "--action", "ТихийОбработчик", "--no-handlers"});
    CHECK_RUN_OK(button2);
    CHECK(!button2.has("Созданы обработчики:"));
    module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(!module.has("ТихийОбработчик"));

    // Снимаем кнопку — команда освобождается и удаляется.
    expectOk(dir, {"ext", "form", "remove-item", epf, "Форма1", "Кнопка1"},
             "remove button");
    Run removed = runTool(dir, {"ext", "form", "command", "remove", epf, "Форма1",
                                "Команда2"});
    CHECK_RUN_OK(removed);
    CHECK(removed.has("Команда формы удалена: Команда2"));
    list = runTool(dir, {"ext", "form", "command", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    CHECK(!list.has("Команда2"));
    CHECK(list.has("КомандаБезОбработчика"));

    Run missing = runTool(dir, {"ext", "form", "command", "remove", epf, "Форма1",
                                "НетТакой"});
    CHECK_EQ(missing.exitCode, 1);
    Run noChange = runTool(dir, {"ext", "form", "command", "set", epf, "Форма1",
                                 "КомандаБезОбработчика"});
    CHECK_EQ(noChange.exitCode, 2);
    CHECK(noChange.has("Не указано, что менять у команды"));
}

V8_TEST(cli_ext_form_command_add) {
    TempDir dir;
    const std::string epf = utf8(dir.file("commands-add.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");

    // A command can be created without a button; an omitted action defaults to
    // the command name and the module receives the handler stub.
    Run added = runTool(dir, {"ext", "form", "command", "add", epf, "Форма1",
                              "Выполнить"});
    CHECK_RUN_OK(added);
    CHECK(added.has("Команда формы добавлена: Выполнить"));
    CHECK(added.has("Обработчик:"));
    Run list = runTool(dir, {"ext", "form", "command", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    CHECK(list.has("Выполнить"));
    CHECK(list.has("действие: Выполнить"));
    Run module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(module.has("Процедура Выполнить(Команда)"));

    Run custom = runTool(dir, {"ext", "form", "command", "add", epf, "Форма1",
                               "Своя", "--synonym", "Своя команда", "--action",
                               "СвойОбработчик"});
    CHECK_RUN_OK(custom);
    CHECK(custom.has("Своя команда"));
    module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(module.has("Процедура СвойОбработчик(Команда)"));

    Run silent = runTool(dir, {"ext", "form", "command", "add", epf, "Форма1",
                               "Тихая", "--action", "БезЗаготовки", "--no-handlers"});
    CHECK_RUN_OK(silent);
    module = runTool(dir, {"ext", "form-module", "get", epf, "Форма1"});
    CHECK_RUN_OK(module);
    CHECK(!module.has("БезЗаготовки"));

    Run duplicate = runTool(dir, {"ext", "form", "command", "add", epf, "Форма1",
                                  "выполнить"});
    CHECK_EQ(duplicate.exitCode, 1);
    CHECK(duplicate.has("уже есть в форме"));
    Run badName = runTool(dir, {"ext", "form", "command", "add", epf, "Форма1",
                                "1Плохая"});
    CHECK_EQ(badName.exitCode, 1);
    CHECK(badName.has("Недопустимое имя команды"));
    Run badAction = runTool(dir, {"ext", "form", "command", "add", epf, "Форма1",
                                  "ПлохаяКоманда", "--action", "Плохое Имя"});
    CHECK_EQ(badAction.exitCode, 1);
    CHECK(badAction.has("Недопустимое имя обработчика"));
    Run missingValue = runTool(dir, {"ext", "form", "command", "add", epf, "Форма1",
                                     "БезЗначения", "--action"});
    CHECK_EQ(missingValue.exitCode, 2);
    CHECK(missingValue.has("Не указано значение --action"));
    Run unknown = runTool(dir, {"ext", "form", "command", "add", epf, "Форма1",
                                "СЛишним", "--title", "Заголовок"});
    CHECK_EQ(unknown.exitCode, 2);
    CHECK(unknown.has("Неизвестный параметр"));
    Run missingName = runTool(dir, {"ext", "form", "command", "add", epf, "Форма1"});
    CHECK_EQ(missingName.exitCode, 2);

    // No button owns the command: it is removed directly.
    Run removed = runTool(dir, {"ext", "form", "command", "remove", epf, "Форма1",
                                "Выполнить"});
    CHECK_RUN_OK(removed);
    list = runTool(dir, {"ext", "form", "command", "list", epf, "Форма1"});
    CHECK_RUN_OK(list);
    CHECK(!list.has("Выполнить"));
    CHECK(list.has("Своя"));
}

V8_TEST(cli_ext_form_default) {
    TempDir dir;
    const std::string epf = utf8(dir.file("form-default.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");
    expectOk(dir, {"ext", "form", "add", epf, "Форма2"}, "ext form add");

    Run info = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(info);
    CHECK(info.has("Основная форма: Форма1"));
    CHECK(info.has("Формы:      2"));

    Run setDefault = runTool(dir, {"ext", "form", "set-default", epf, "Форма2"});
    CHECK_RUN_OK(setDefault);
    CHECK(setDefault.has("Основная форма: Форма2"));
    info = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(info);
    CHECK(info.has("Основная форма: Форма2"));
    CHECK(info.has("Форма2 ["));

    Run missing = runTool(dir, {"ext", "form", "set-default", epf, "НетТакой"});
    CHECK_EQ(missing.exitCode, 1);
    CHECK(missing.has("не найдена"));
    info = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(info);
    CHECK(info.has("Основная форма: Форма2"));

    Run removed = runTool(dir, {"ext", "form", "remove", epf, "Форма2"});
    CHECK_RUN_OK(removed);
    info = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(info);
    CHECK(info.has("Основная форма: не назначена"));
    CHECK(info.has("Формы:      1"));

    Run missingArgs = runTool(dir, {"ext", "form", "set-default", epf});
    CHECK_EQ(missingArgs.exitCode, 2);
    Run extraArgs = runTool(dir, {"ext", "form", "set-default", epf, "Форма1", "лишнее"});
    CHECK_EQ(extraArgs.exitCode, 2);
}

V8_TEST(cli_ext_form_decoration_and_pages) {
    TempDir dir;
    const std::string epf = utf8(dir.file("pages.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");
    expectOk(dir, {"ext", "form", "add", epf, "Форма1"}, "ext form add");
    expectOk(dir, {"ext", "form-attr", "add", epf, "Форма1", "Реквизит1"}, "attr");
    expectOk(dir, {"ext", "form-field", "add", epf, "Форма1", "Реквизит1", "--name",
                   "Поле1"},
             "field");

    Run decoration = runTool(dir, {"ext", "form", "add-decoration", epf, "Форма1",
                                   "Надпись1", "--title", "Пояснение"});
    CHECK_RUN_OK(decoration);
    CHECK(decoration.has("Надпись добавлена: Надпись1"));
    Run cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("] Надпись1"));
    CHECK(cf.has("Пояснение"));

    Run pages = runTool(dir, {"ext", "form", "add-pages", epf, "Форма1", "Страницы1",
                              "--title", "Разделы"});
    CHECK_RUN_OK(pages);
    CHECK(pages.has("Группа страниц добавлена: Страницы1"));
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("] Страницы1"));
    CHECK(cf.has("Разделы"));

    Run page = runTool(dir, {"ext", "form", "add-page", epf, "Форма1", "Страницы1",
                             "Страница1", "--title", "Первый раздел"});
    CHECK_RUN_OK(page);
    CHECK(page.has("Страница добавлена: Страница1"));
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(cf.has("] Страница1"));
    CHECK(cf.has("Первый раздел"));
    const std::size_t pageIndent = itemIndent(cf.output, "Страница1");
    CHECK(pageIndent > 2u);

    // Поле на страницу и обратно.
    Run toPage = runTool(dir, {"ext", "form", "move-field-to-group", epf, "Форма1",
                               "Поле1", "Страница1"});
    CHECK_RUN_OK(toPage);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(itemIndent(cf.output, "Поле1") > pageIndent);
    Run out = runTool(dir, {"ext", "form", "move-field-out-of-group", epf, "Форма1",
                            "Поле1"});
    CHECK_RUN_OK(out);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK_EQ(itemIndent(cf.output, "Поле1"), 2u);

    // Группа страниц — не контейнер для надписи: платформа кладёт надписи в
    // обычную группу или страницу.
    Run notContainer = runTool(dir, {"ext", "form", "add-decoration", epf, "Форма1",
                                     "Надпись2", "--group", "Страницы1"});
    CHECK_EQ(notContainer.exitCode, 1);
    CHECK(notContainer.has("не группа и не страница"));

    // Надпись в страницу.
    Run inPages = runTool(dir, {"ext", "form", "add-decoration", epf, "Форма1",
                                "Надпись2", "--title", "Внутри", "--group",
                                "Страница1"});
    CHECK_RUN_OK(inPages);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(itemIndent(cf.output, "Надпись2") > pageIndent);

    // Удаление страницы: она снимается вместе с вложенной надписью, а группа
    // страниц остаётся.
    Run removePage = runTool(dir, {"ext", "form", "remove-item", epf, "Форма1",
                                   "Страница1"});
    CHECK_RUN_OK(removePage);
    cf = runTool(dir, {"cf", "form", epf, "Проба", "--form", "Форма1"});
    CHECK_RUN_OK(cf);
    CHECK(!cf.has("] Страница1"));
    CHECK(!cf.has("] Надпись2"));
    CHECK(cf.has("] Страницы1"));

    // Страница в несуществующей группе страниц — ошибка (1).
    Run badPages = runTool(dir, {"ext", "form", "add-page", epf, "Форма1",
                                 "НетТакойГруппы", "Страница2"});
    CHECK_EQ(badPages.exitCode, 1);
}

// ---- Макет с двоичными данными -------------------------------------------------

V8_TEST(cli_ext_template_binary_data) {
    TempDir dir;
    const std::string epf = utf8(dir.file("binary.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");

    // Первый набор — не текст, а произвольные байты: тело должно попасть в
    // контейнер через base64, а не как строка.
    const std::vector<std::uint8_t> bytes = {0x00, 0x01, 0x02, 0xFF, 0x80, 0x7F, 0x42};
    const fs::path body = dir.file("body.bin");
    writeBytes(body, bytes);
    Run add = runTool(dir, {"ext", "template", "add", epf, "Данные", "--type",
                            "binary", "--file", utf8(body)});
    CHECK_RUN_OK(add);
    CHECK(add.has("Макет добавлен: Данные"));

    Run object = runTool(dir, {"cf", "object", epf, "Проба"});
    CHECK_RUN_OK(object);
    CHECK(object.has("Макеты (1)"));
    CHECK(object.has("Данные"));

    const fs::path extractDir = dir.file("extract");
    Run extract = runTool(dir, {"cf", "extract", epf, utf8(extractDir)});
    CHECK_RUN_OK(extract);
    const std::string expected = base64Encode(bytes);
    bool found = false;
    // Если запуск `cf extract` не удался, каталога нет: не роняем весь
    // процесс исключением из recursive_directory_iterator, а показываем
    // обычное падение проверки.
    if (fs::is_directory(extractDir)) {
        for (const fs::directory_entry& entry :
             fs::recursive_directory_iterator(extractDir)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            if (readText(entry.path()).find(expected) != std::string::npos) {
                found = true;
                break;
            }
        }
    }
    CHECK(found);

    // set --file заменяет тело, тип макета остаётся двоичными данными.
    const std::vector<std::uint8_t> replacement = {'B', 'I', 'N', '-', '2', 0x00, 0xFF};
    const fs::path body2 = dir.file("body2.bin");
    writeBytes(body2, replacement);
    Run set = runTool(dir, {"ext", "template", "set", epf, "Данные", "--file",
                            utf8(body2)});
    CHECK_RUN_OK(set);
    const fs::path extractDir2 = dir.file("extract2");
    Run extract2 = runTool(dir, {"cf", "extract", epf, utf8(extractDir2)});
    CHECK_RUN_OK(extract2);
    const std::string expected2 = base64Encode(replacement);
    bool found2 = false;
    if (fs::is_directory(extractDir2)) {
        for (const fs::directory_entry& entry :
             fs::recursive_directory_iterator(extractDir2)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            if (readText(entry.path()).find(expected2) != std::string::npos) {
                found2 = true;
                break;
            }
        }
    }
    CHECK(found2);

    // --file с пустым файлом очищает тело; set без --file его не трогает
    // (std::nullopt в ExternalTemplateUpdate::body).
    const fs::path emptyBody = dir.file("empty.bin");
    writeBytes(emptyBody, {});
    Run clear = runTool(dir, {"ext", "template", "set", epf, "Данные", "--file", utf8(emptyBody)});
    CHECK_RUN_OK(clear);
    const fs::path extractDir3 = dir.file("extract3");
    Run extract3 = runTool(dir, {"cf", "extract", epf, utf8(extractDir3)});
    CHECK_RUN_OK(extract3);
    CHECK(!extractedContains(extractDir3, expected2));

    Run restore = runTool(dir, {"ext", "template", "set", epf, "Данные", "--file", utf8(body2)});
    CHECK_RUN_OK(restore);
    Run setSynonym =
        runTool(dir, {"ext", "template", "set", epf, "Данные", "--synonym", "Двоичные данные"});
    CHECK_RUN_OK(setSynonym);
    const fs::path extractDir4 = dir.file("extract4");
    Run extract4 = runTool(dir, {"cf", "extract", epf, utf8(extractDir4)});
    CHECK_RUN_OK(extract4);
    CHECK(extractedContains(extractDir4, expected2));

    // Все семь типов из ExternalTemplateKind; без --file создаётся макет без тела.
    Run addHtml = runTool(dir, {"ext", "template", "add", epf, "Страница", "--type", "html"});
    CHECK_RUN_OK(addHtml);
    CHECK(addHtml.has("HTMLDocument"));
    Run addGraphic =
        runTool(dir, {"ext", "template", "add", epf, "СхемаГраф", "--type", "graphic"});
    CHECK_RUN_OK(addGraphic);
    CHECK(addGraphic.has("GraphicalSchema"));
    Run addActive =
        runTool(dir, {"ext", "template", "add", epf, "Активный", "--type", "active"});
    CHECK_RUN_OK(addActive);
    CHECK(addActive.has("ActiveDocument"));
    Run addText = runTool(dir, {"ext", "template", "add", epf, "Текст", "--type", "text"});
    CHECK_RUN_OK(addText);
    CHECK(addText.has("TextDocument"));
    Run addDcs = runTool(dir, {"ext", "template", "add", epf, "Схема", "--type", "dcs"});
    CHECK_RUN_OK(addDcs);
    CHECK(addDcs.has("DataCompositionSchema"));
    Run objectAll = runTool(dir, {"cf", "object", epf, "Проба"});
    CHECK_RUN_OK(objectAll);
    CHECK(objectAll.has("Макеты (6)"));
    CHECK(objectAll.has("Страница"));
    CHECK(objectAll.has("СхемаГраф"));

    // Неизвестный тип макета отклоняется разбором аргументов.
    Run badType = runTool(dir, {"ext", "template", "add", epf, "Плохой", "--type",
                                "unknown", "--file", utf8(body)});
    CHECK_EQ(badType.exitCode, 2);
    CHECK(badType.has("Неизвестный тип макета"));
}

V8_TEST(cli_ext_template_get_body) {
    TempDir dir;
    const std::string epf = utf8(dir.file("get-template.epf"));
    expectOk(dir, {"ext", "new", epf, "Проба"}, "ext new");

    const std::vector<std::uint8_t> bytes = {0x00, 0xFF, 0x80, 0x41, 0x0A};
    const fs::path body = dir.file("get-template-body.bin");
    writeBytes(body, bytes);
    Run add = runTool(
        dir, {"ext", "template", "add", epf, "Данные", "--type", "binary", "--file", utf8(body)});
    CHECK_RUN_OK(add);

    const fs::path out = dir.file("extracted-template-body.bin");
    Run get = runTool(dir, {"ext", "template", "get", epf, "Данные", "--out", utf8(out)});
    CHECK_RUN_OK(get);
    CHECK(get.has("BinaryData"));
    CHECK(get.has("тело: 5 байт"));
    CHECK(readText(out) == std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()));

    Run addEmpty = runTool(dir, {"ext", "template", "add", epf, "Пустой", "--type", "text"});
    CHECK_RUN_OK(addEmpty);
    Run getEmpty = runTool(dir, {"ext", "template", "get", epf, "Пустой"});
    CHECK_RUN_OK(getEmpty);
    CHECK(getEmpty.has("TextDocument"));
    CHECK(getEmpty.has("тело: 0 байт"));

    Run missing = runTool(dir, {"ext", "template", "get", epf, "НетМакета"});
    CHECK_EQ(missing.exitCode, 1);
    CHECK(missing.has("не найден"));

    Run badOption = runTool(dir, {"ext", "template", "get", epf, "Данные", "--bad"});
    CHECK_EQ(badOption.exitCode, 2);
    CHECK(badOption.has("Неизвестный параметр"));
}

// ---- Удаление ссылочных реквизитов ------------------------------------------------

V8_TEST(cli_ext_remove_referenced_requires_clear_references) {
    TempDir dir;
    const std::string epf = utf8(dir.file("reference-removal.epf"));
    expectOk(dir, {"ext", "new", epf, "CLIСсылки"}, "ext new");
    expectOk(dir, {"ext", "attr", "add", epf, "УдаляемыйРеквизит", "--type", "string",
                   "--length", "20"},
             "ext attr add");
    expectOk(dir, {"ext", "tab", "add", epf, "Строки"}, "ext tab add");
    expectOk(dir, {"ext", "tab-attr", "add", epf, "Строки", "Кол1", "--type", "number",
                   "--digits", "10", "--fraction", "2"},
             "ext tab-attr add");
    expectOk(dir, {"ext", "form", "add", epf, "Форма"}, "ext form add");
    expectOk(dir, {"ext", "form-attr", "add", epf, "Форма", "УдаляемыйЗаголовок", "--type",
                   "string", "--length", "20"},
             "ext form-attr add");
    expectOk(dir, {"ext", "form-field", "add", epf, "Форма", "УдаляемыйРеквизит", "--name",
                   "ПолеРеквизит", "--source", "object"},
             "ext form-field add");
    expectOk(dir, {"ext", "form-table", "add", epf, "Форма", "Строки", "--name",
                   "ТаблицаСтроки"},
             "ext form-table add");
    expectOk(dir, {"ext", "form-field", "add", epf, "Форма", "УдаляемыйЗаголовок", "--name",
                   "ПолеЗаголовок"},
             "ext form-field add");

    Run refusedAttribute =
        runTool(dir, {"ext", "attr", "remove", epf, "УдаляемыйРеквизит"});
    CHECK_EQ(refusedAttribute.exitCode, 1);
    CHECK(refusedAttribute.has("ПолеРеквизит"));
    CHECK(refusedAttribute.has("copyinfo"));
    CHECK(refusedAttribute.has("--clear-references"));
    expectOk(dir, {"ext", "attr", "remove", epf, "УдаляемыйРеквизит",
                   "--clear-references"},
             "ext attr remove --clear-references");
    Run infoAfterAttribute = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(infoAfterAttribute);
    CHECK(!infoAfterAttribute.has("УдаляемыйРеквизит"));

    Run refusedFormAttribute =
        runTool(dir, {"ext", "form-attr", "remove", epf, "Форма", "УдаляемыйЗаголовок"});
    CHECK_EQ(refusedFormAttribute.exitCode, 1);
    CHECK(refusedFormAttribute.has("ПолеЗаголовок"));
    CHECK(refusedFormAttribute.has("--clear-references"));
    Run clearedFormAttribute =
        runTool(dir, {"ext", "form-attr", "remove", epf, "Форма", "УдаляемыйЗаголовок",
                      "--clear-references"});
    CHECK_RUN_OK(clearedFormAttribute);
    CHECK(clearedFormAttribute.has("Ссылки очищены"));
    Run formAttributeList = runTool(dir, {"ext", "form-attr", "list", epf, "Форма"});
    CHECK_RUN_OK(formAttributeList);
    CHECK(formAttributeList.has("Объект"));
    CHECK(formAttributeList.has("(главный)"));
    CHECK(!formAttributeList.has("УдаляемыйЗаголовок"));

    Run mainAttribute = runTool(dir, {"ext", "form-attr", "remove", epf, "Форма", "Объект",
                                      "--clear-references"});
    CHECK_EQ(mainAttribute.exitCode, 1);
    CHECK(mainAttribute.has("Главный реквизит"));

    Run refusedColumn =
        runTool(dir, {"ext", "tab-attr", "remove", epf, "Строки", "Кол1"});
    CHECK_EQ(refusedColumn.exitCode, 1);
    CHECK(refusedColumn.has("ТаблицаСтрокиКол1"));
    CHECK(refusedColumn.has("--clear-references"));
    Run clearedColumn = runTool(dir, {"ext", "tab-attr", "remove", epf, "Строки", "Кол1",
                                      "--clear-references"});
    CHECK_RUN_OK(clearedColumn);
    CHECK(clearedColumn.has("Ссылки очищены"));

    Run refusedSection = runTool(dir, {"ext", "tab", "remove", epf, "Строки"});
    CHECK_EQ(refusedSection.exitCode, 1);
    CHECK(refusedSection.has("ТаблицаСтроки"));
    CHECK(refusedSection.has("--clear-references"));
    Run clearedSection = runTool(dir, {"ext", "tab", "remove", epf, "Строки",
                                       "--clear-references"});
    CHECK_RUN_OK(clearedSection);
    CHECK(clearedSection.has("Ссылки очищены"));

    Run finalInfo = runTool(dir, {"ext", "info", epf});
    CHECK_RUN_OK(finalInfo);
    CHECK(finalInfo.has("Реквизиты:  0"));
    CHECK(finalInfo.has("Табличные части: 0"));
}

// ---- Справка -------------------------------------------------------------------

V8_TEST(cli_ext_help_lists_full_editor) {
    TempDir dir;
    const Run help = runTool(dir, {"help"});
    CHECK_RUN_OK(help);
    CHECK(help.has("ext form set-item"));
    CHECK(help.has("ext form set-group"));
    CHECK(help.has("ext form command list|add|set|remove"));
    CHECK(help.has("ext form set-default"));
    CHECK(help.has("ext form-module get|set"));
    CHECK(help.has("ext form-attr add|set|remove|list|use-always"));
    CHECK(help.has("ext template add|set|remove|get"));
    CHECK(help.has("--ref-guid"));
    CHECK(help.has("binary"));
    CHECK(help.has("--clear-references"));
}
