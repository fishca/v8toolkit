// Команда `v8tool mxl …`: сборка и правка табличного документа 1С.
//
// Сценарий, ради которого команда сделана (план §P4): собрать макет скриптом —
// `new → set → format → merge → area → save → verify` — и отдать результат
// платформе. Поэтому каждая правка пишет файл сразу (с резервной копией), а
// `--out` уводит результат в другой файл, не трогая исходный.

#include "mxl_command.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <optional>
#include <sstream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#if defined(_WIN32)
// <windows.h> объявляет макросы min/max, они ломают std::min/std::max.
#define NOMINMAX
#include <windows.h>
#endif

#include "v8/base/string_utils.h"
#include "v8/mxl/mxl_edit.h"
#include "v8/mxl/mxl_reader.h"
#include "v8/mxl/mxl_validate.h"
#include "v8/mxl/mxl_writer.h"

namespace v8::cli {
namespace {

constexpr int kOk = 0;
constexpr int kFailure = 1;
constexpr int kUsage = 2;

std::u16string fromUtf8(std::string_view text) {
    return v8::base::fromUtf8(text);
}

std::u16string numberText(std::int64_t value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

std::filesystem::path pathFromUtf8(std::string_view text) {
    if (text.empty()) {
        return {};
    }
#if defined(_WIN32)
    const int size = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                           nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(),
                          size);
    return std::filesystem::path(wide);
#else
    return std::filesystem::path(std::string(text));
#endif
}

// ---- разбор аргументов ----------------------------------------------------

bool isOneOf(std::initializer_list<std::string_view> names, std::string_view name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

struct Parsed {
    std::vector<std::string> positional;
    std::vector<std::pair<std::string, std::string>> options;

    bool has(std::string_view name) const {
        return std::any_of(options.begin(), options.end(),
                           [name](const auto& option) { return option.first == name; });
    }
    std::optional<std::string> get(std::string_view name) const {
        for (const auto& option : options) {
            if (option.first == name) {
                return option.second;
            }
        }
        return std::nullopt;
    }
    std::vector<std::string> all(std::string_view name) const {
        std::vector<std::string> values;
        for (const auto& option : options) {
            if (option.first == name) {
                values.push_back(option.second);
            }
        }
        return values;
    }
};

bool parseArguments(const std::vector<std::string>& tokens,
                    std::initializer_list<std::string_view> flags,
                    std::initializer_list<std::string_view> valued, Parsed* parsed,
                    std::u16string* error) {
    bool onlyPositional = false;
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const std::string& token = tokens[i];
        if (onlyPositional || token.size() < 3 || token[0] != '-' || token[1] != '-') {
            parsed->positional.push_back(token);
            continue;
        }
        if (token == "--") {
            onlyPositional = true;
            continue;
        }
        std::string name = token.substr(2);
        std::string value;
        bool hasValue = false;
        if (const std::size_t equal = name.find('='); equal != std::string::npos) {
            value = name.substr(equal + 1);
            name.resize(equal);
            hasValue = true;
        }
        if (isOneOf(flags, name)) {
            parsed->options.emplace_back(name, std::string());
            continue;
        }
        if (isOneOf(valued, name)) {
            if (!hasValue) {
                if (i + 1 >= tokens.size()) {
                    *error = u"Параметру --" + fromUtf8(name) + u" нужно значение";
                    return false;
                }
                value = tokens[++i];
            }
            parsed->options.emplace_back(name, value);
            continue;
        }
        *error = u"Неизвестный параметр: " + fromUtf8(token);
        return false;
    }
    return true;
}

// ---- координаты, диапазоны, числа, цвета ----------------------------------

bool parseCell(std::string_view text, v8::mxl::CellAddress* at) {
    std::size_t index = 0;
    int letters = 0;
    int digits = 0;
    while (index < text.size()) {
        const char ch = text[index];
        if (ch >= 'a' && ch <= 'z') {
            letters = letters * 26 + (ch - 'a' + 1);
        } else if (ch >= 'A' && ch <= 'Z') {
            letters = letters * 26 + (ch - 'A' + 1);
        } else {
            break;
        }
        if (letters > 16000) {
            return false;
        }
        ++index;
    }
    if (letters == 0) {
        return false;
    }
    const std::size_t digitsBegin = index;
    while (index < text.size()) {
        const char ch = text[index];
        if (ch < '0' || ch > '9') {
            return false;
        }
        digits = digits * 10 + (ch - '0');
        if (digits > 1'000'000) {
            return false;
        }
        ++index;
    }
    if (index == digitsBegin || digits <= 0) {
        return false;
    }
    at->row = digits - 1;
    at->column = letters - 1;
    return true;
}

bool parseRange(std::string_view text, v8::mxl::CellAddress* from, v8::mxl::CellAddress* to) {
    const std::size_t colon = text.find(':');
    if (colon == std::string_view::npos) {
        if (!parseCell(text, from)) {
            return false;
        }
        *to = *from;
        return true;
    }
    return parseCell(text.substr(0, colon), from) && parseCell(text.substr(colon + 1), to);
}

// Номер строки/колонки: «3» (1-based) или «C» (буква колонки).
bool parseRowOrColumn(std::string_view text, int* index) {
    if (text.empty()) {
        return false;
    }
    if (text.front() >= '0' && text.front() <= '9') {
        int value = 0;
        for (const char ch : text) {
            if (ch < '0' || ch > '9') {
                return false;
            }
            value = value * 10 + (ch - '0');
            if (value > 1'000'000) {
                return false;
            }
        }
        if (value <= 0) {
            return false;
        }
        *index = value - 1;
        return true;
    }
    v8::mxl::CellAddress at;
    if (!parseCell(std::string(text) + "1", &at)) {
        return false;
    }
    *index = at.column;
    return true;
}

bool parseInt(std::string_view text, int* value) {
    if (text.empty()) {
        return false;
    }
    bool negative = false;
    std::size_t index = 0;
    if (text[0] == '-') {
        negative = true;
        index = 1;
    }
    if (index >= text.size()) {
        return false;
    }
    long long result = 0;
    for (; index < text.size(); ++index) {
        const char ch = text[index];
        if (ch < '0' || ch > '9') {
            return false;
        }
        result = result * 10 + (ch - '0');
        if (result > 1'000'000'000LL) {
            return false;
        }
    }
    *value = static_cast<int>(negative ? -result : result);
    return true;
}

// Десятичное число в сотых: «10.5» → 1050, «10» → 1000.
bool parseHundredths(std::string_view text, int* value) {
    std::string_view whole = text;
    std::string_view fraction;
    if (const std::size_t dot = text.find('.'); dot != std::string_view::npos) {
        whole = text.substr(0, dot);
        fraction = text.substr(dot + 1);
    }
    if (fraction.size() > 2 || whole.empty() && fraction.empty()) {
        return false;
    }
    int wholeValue = 0;
    if (!whole.empty() && !parseInt(whole, &wholeValue)) {
        return false;
    }
    int fractionValue = 0;
    if (!fraction.empty()) {
        if (fraction.size() == 1) {
            fractionValue = (fraction[0] - '0') * 10;
        } else {
            fractionValue = (fraction[0] - '0') * 10 + (fraction[1] - '0');
        }
    }
    *value = wholeValue * 100 + fractionValue;
    return true;
}

// Кегль в десятых долях пункта: «10» → 100, «9.5» → 95.
bool parseTenths(std::string_view text, int* value) {
    std::string_view whole = text;
    std::string_view fraction;
    if (const std::size_t dot = text.find('.'); dot != std::string_view::npos) {
        whole = text.substr(0, dot);
        fraction = text.substr(dot + 1);
    }
    if (fraction.size() > 1) {
        return false;
    }
    int wholeValue = 0;
    if (!whole.empty() && !parseInt(whole, &wholeValue)) {
        return false;
    }
    const int fractionValue = fraction.empty() ? 0 : (fraction[0] - '0');
    *value = wholeValue * 10 + fractionValue;
    return true;
}

int hexDigit(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

// Цвет «#RRGGBB» → COLORREF (R | G<<8 | B<<16), как в файле.
bool parseColor(std::string_view text, std::uint32_t* rgb) {
    if (!text.empty() && text.front() == '#') {
        text.remove_prefix(1);
    }
    if (text.size() != 6) {
        return false;
    }
    int digits[6];
    for (std::size_t i = 0; i < 6; ++i) {
        digits[i] = hexDigit(text[i]);
        if (digits[i] < 0) {
            return false;
        }
    }
    const std::uint32_t red = static_cast<std::uint32_t>(digits[0] * 16 + digits[1]);
    const std::uint32_t green = static_cast<std::uint32_t>(digits[2] * 16 + digits[3]);
    const std::uint32_t blue = static_cast<std::uint32_t>(digits[4] * 16 + digits[5]);
    *rgb = red | (green << 8) | (blue << 16);
    return true;
}

// ---- JSON -----------------------------------------------------------------

std::string jsonEscape(std::string_view text) {
    std::string result;
    result.reserve(text.size() + 2);
    for (const char ch : text) {
        switch (ch) {
        case '"':
            result += "\\\"";
            break;
        case '\\':
            result += "\\\\";
            break;
        case '\n':
            result += "\\n";
            break;
        case '\r':
            result += "\\r";
            break;
        case '\t':
            result += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(ch) < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned char>(ch));
                result += buffer;
            } else {
                result += ch;
            }
        }
    }
    return result;
}

std::string jsonString(std::u16string_view text) {
    return "\"" + jsonEscape(v8::base::toUtf8(text)) + "\"";
}

// ---- файлы ----------------------------------------------------------------

std::string timestampText() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    std::ostringstream stream;
    stream << std::put_time(&local, "%Y%m%d-%H%M%S");
    return stream.str();
}

bool readFileBytes(const std::filesystem::path& path, std::vector<std::uint8_t>* bytes,
                   std::u16string* error) {
    std::error_code code;
    if (std::filesystem::is_directory(path, code)) {
        *error = u"Это каталог, а не файл макета: " + path.u16string();
        return false;
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        *error = u"Файл не открыт: " + path.u16string();
        return false;
    }
    bytes->assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    if (bytes->empty()) {
        *error = u"Файл пуст: " + path.u16string();
        return false;
    }
    return true;
}

struct WrittenFile {
    std::filesystem::path target;
    std::filesystem::path backup;
    std::size_t bytes = 0;
    bool written = false;
};

// Запись макета: сначала во временный файл рядом, потом замена. Резервная
// копия — с меткой времени, как у остальных пишущих команд (ADR-0126).
bool writeFile(const std::filesystem::path& target, std::span<const std::uint8_t> bytes,
               bool makeBackup, bool dryRun, WrittenFile* result, std::u16string* error) {
    result->target = target;
    result->bytes = bytes.size();
    if (dryRun) {
        return true;
    }
    if (!target.parent_path().empty()) {
        std::error_code code;
        std::filesystem::create_directories(target.parent_path(), code);
        if (code && !std::filesystem::is_directory(target.parent_path())) {
            *error = u"Не удалось создать каталог: " + target.parent_path().u16string();
            return false;
        }
    }
    std::filesystem::path temporary = target;
    temporary += ".v8toolkit-tmp";
    {
        std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
        if (!stream) {
            *error = u"Файл не создан: " + temporary.u16string();
            return false;
        }
        stream.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
        if (!stream) {
            *error = u"Не удалось записать файл: " + temporary.u16string();
            return false;
        }
    }
    std::error_code code;
    if (makeBackup && std::filesystem::exists(target, code)) {
        result->backup = target;
        result->backup += ".bak-" + timestampText();
        std::filesystem::copy_file(target, result->backup,
                                   std::filesystem::copy_options::overwrite_existing, code);
        if (code) {
            std::filesystem::remove(temporary, code);
            *error = u"Не удалось создать резервную копию: " + result->backup.u16string();
            return false;
        }
    }
    std::filesystem::remove(target, code);
    std::filesystem::rename(temporary, target, code);
    if (code) {
        *error = u"Не удалось заменить файл: " + target.u16string();
        return false;
    }
    result->written = true;
    return true;
}

// ---- загрузка и сохранение правки -----------------------------------------

struct Loaded {
    std::filesystem::path path;
    std::vector<std::uint8_t> bytes;
    v8::mxl::EditSession session;
};

bool loadSession(const std::string& pathText, Loaded* loaded,
                 std::u16string* error) {
    loaded->path = pathFromUtf8(pathText);
    if (loaded->path.empty()) {
        *error = u"Пустой путь к файлу";
        return false;
    }
    if (!readFileBytes(loaded->path, &loaded->bytes, error)) {
        return false;
    }
    std::u16string parseError;
    if (!v8::mxl::EditSession::open(loaded->bytes, &loaded->session, &parseError)) {
        *error = u"Табличный документ не разобран: " + parseError;
        return false;
    }
    return true;
}

struct EditOptions {
    std::filesystem::path outPath;
    bool backup = true;
    bool dryRun = false;
    bool rebuild = false;
    bool json = false;
    bool explicitOut = false;
};

bool readEditOptions(const Parsed& parsed, EditOptions* options, std::u16string* error) {
    options->dryRun = parsed.has("dry-run");
    options->backup = !parsed.has("no-backup");
    options->rebuild = parsed.has("rebuild");
    options->json = parsed.has("json");
    if (const std::optional<std::string> out = parsed.get("out"); out.has_value()) {
        options->outPath = pathFromUtf8(*out);
        options->explicitOut = true;
        if (options->outPath.empty()) {
            *error = u"Пустой путь в --out";
            return false;
        }
    }
    return true;
}

// Записать правку и отчитаться. `action` — что сделали, для текста и JSON.
int finishEdit(MxlOutput* output, Loaded& loaded, const EditOptions& options,
               std::u16string_view action) {
    std::u16string error;
    std::vector<std::uint8_t> written;
    v8::mxl::WriteOptions writeOptions;
    writeOptions.forceRebuild = options.rebuild;
    if (!loaded.session.toBytes(&written, &error, writeOptions)) {
        output->error(u"Макет не записан: " + error);
        return kFailure;
    }
    const std::filesystem::path target = options.outPath.empty() ? loaded.path : options.outPath;
    WrittenFile result;
    if (!writeFile(target, written, options.backup, options.dryRun, &result, &error)) {
        output->error(error);
        return kFailure;
    }
    if (options.json) {
        std::string json = "{\"ok\":true,\"action\":" + jsonString(action) +
                           ",\"file\":" + jsonString(target.u16string()) +
                           ",\"bytes\":" + std::to_string(result.bytes) +
                           ",\"dryRun\":" + (options.dryRun ? "true" : "false") + "}";
        output->line(fromUtf8(json));
        return kOk;
    }
    if (options.dryRun) {
        output->line(std::u16string(u"Пробный прогон (файл не изменён): ") +
                     std::u16string(action) + u" — " + target.u16string());
        return kOk;
    }
    std::u16string line = std::u16string(action) + u": " + target.u16string() + u", байт: " +
                          numberText(static_cast<std::int64_t>(result.bytes));
    if (!result.backup.empty()) {
        line += u"; резервная копия: " + result.backup.u16string();
    }
    output->line(line);
    return kOk;
}

// ---- сводка ---------------------------------------------------------------

struct SummaryCounts {
    std::int64_t cells = 0;
    std::int64_t parameters = 0;
    std::int64_t templates = 0;
    std::int64_t unknownBits = 0;
};

SummaryCounts countDocument(const v8::mxl::Document& document) {
    SummaryCounts counts;
    for (const v8::mxl::Row& row : document.rows) {
        counts.cells += static_cast<std::int64_t>(row.cells.size());
        for (const auto& cell : row.cells) {
            if (cell.second.fill == v8::mxl::CellFill::Parameter) {
                ++counts.parameters;
            } else if (cell.second.fill == v8::mxl::CellFill::Template) {
                ++counts.templates;
            }
        }
    }
    for (const v8::mxl::CellFormat& format : document.formats) {
        for (int bit = 0; bit < 32; ++bit) {
            const bool known = bit <= 14 || bit == 18 || bit == 21 || bit == 24;
            if (!known && format.hasRawBit(bit)) {
                ++counts.unknownBits;
            }
        }
    }
    return counts;
}

std::u16string blockText(const char16_t* name, const v8::mxl::Block& block) {
    if (!block.found()) {
        return std::u16string(name) + u" нет";
    }
    return std::u16string(name) + u" " + numberText(block.begin) + u".." +
           numberText(block.end);
}

const char16_t* areaTypeName(v8::mxl::NamedArea::Type type) {
    switch (type) {
    case v8::mxl::NamedArea::Type::Rows:
        return u"строки";
    case v8::mxl::NamedArea::Type::Columns:
        return u"колонки";
    case v8::mxl::NamedArea::Type::Rectangle:
        return u"прямоугольник";
    default:
        return u"неизвестно";
    }
}

std::string areaTypeJson(v8::mxl::NamedArea::Type type) {
    switch (type) {
    case v8::mxl::NamedArea::Type::Rows:
        return "\"rows\"";
    case v8::mxl::NamedArea::Type::Columns:
        return "\"columns\"";
    case v8::mxl::NamedArea::Type::Rectangle:
        return "\"rectangle\"";
    default:
        return "\"unknown\"";
    }
}

void printSummaryText(const v8::mxl::Document& document, MxlOutput* output) {
    const SummaryCounts counts = countDocument(document);
    output->line(u"Формат:   MXL " + numberText(document.versionMajor) + u"." +
                 numberText(document.versionMinor) + u"." + numberText(document.versionSub));
    output->line(u"Строк:    " + numberText(document.rowCount()) + u", колонок: " +
                 numberText(document.maxColumn() + 1) + u", последняя строка: " +
                 numberText(document.maxRowIndex()));
    output->line(u"Ячеек:    " + numberText(counts.cells) + u", параметров: " +
                 numberText(counts.parameters) + u", шаблонов: " + numberText(counts.templates));
    output->line(u"Форматов: " + numberText(static_cast<std::int64_t>(document.formats.size())) +
                 u", шрифтов: " + numberText(static_cast<std::int64_t>(document.fonts.size())) +
                 u", форматов данных: " +
                 numberText(static_cast<std::int64_t>(document.dataFormats.size())) +
                 u", цветов: " + numberText(static_cast<std::int64_t>(document.colors.size())) +
                 u", объединений: " +
                 numberText(static_cast<std::int64_t>(document.merges.size())) +
                 u", линий: " + numberText(static_cast<std::int64_t>(document.lines.size())) +
                 u", объектов: " +
                 numberText(static_cast<std::int64_t>(document.drawings.size())) +
                 u", картинок: " +
                 numberText(static_cast<std::int64_t>(document.pictures.size())));
    output->line(u"Незнакомых битов формата: " + numberText(counts.unknownBits) +
                 u", мест блоков: " + numberText(document.layout.children));
    output->line(u"Разрывы:  строк " +
                 numberText(static_cast<std::int64_t>(document.rowBreaks.size())) +
                 u", колонок " +
                 numberText(static_cast<std::int64_t>(document.columnBreaks.size())) +
                 u", группировок: строк " +
                 numberText(static_cast<std::int64_t>(document.rowGroupings.size())) +
                 u", колонок " +
                 numberText(static_cast<std::int64_t>(document.columnGroupings.size())));
    output->line(u"Колонок в раскладке: " +
                 numberText(static_cast<std::int64_t>(document.defaultGroup.columns.size())) +
                 u", доп. групп: " +
                 numberText(static_cast<std::int64_t>(document.extraGroups.size())) +
                 u", строк с доп. группой: " +
                 numberText(static_cast<std::int64_t>(document.rowGroups.size())));
    const v8::mxl::RootLayout& layout = document.layout;
    output->line(u"Блоки:    " + blockText(u"строки", layout.rows) + u", " +
                 blockText(u"группа", layout.defaultGroup) + u", " +
                 blockText(u"доп.группы", layout.extraGroups) + u", " +
                 blockText(u"пары", layout.rowGroups) + u", " +
                 blockText(u"объекты", layout.drawings) + u", " +
                 blockText(u"объединения", layout.merges) + u", " +
                 blockText(u"форматы", layout.formats) + u", " +
                 blockText(u"шрифты", layout.fonts) + u", " +
                 blockText(u"ф.данных", layout.dataFormats) + u", " +
                 blockText(u"цвета", layout.colors) + u", " +
                 blockText(u"картинки", layout.pictures) + u", " +
                 blockText(u"линии", layout.lines) + u", " +
                 blockText(u"области", layout.namedAreas) + u", " +
                 blockText(u"группировки", layout.rowGroupings) + u", " +
                 blockText(u"разрывы", layout.rowBreaks) + u", " +
                 blockText(u"печать", layout.printSettings));
    if (!document.dataFormats.empty()) {
        output->line(u"Форматы данных:");
        for (const v8::mxl::DataFormat& format : document.dataFormats) {
            output->line(u"  " + format.pattern);
        }
    }
    if (!document.namedAreas.empty()) {
        output->line(u"Области:");
        for (const v8::mxl::NamedArea& area : document.namedAreas) {
            output->line(u"  " + area.name + u" — " + area.boundsText());
        }
    }
    if (!document.rowBreaks.empty() || !document.columnBreaks.empty()) {
        output->line(u"Разрывы страниц:");
        for (const v8::mxl::PageBreak& pageBreak : document.rowBreaks) {
            output->line(u"  строка " + numberText(pageBreak.position + 1));
        }
        for (const v8::mxl::PageBreak& pageBreak : document.columnBreaks) {
            output->line(u"  колонка " + numberText(pageBreak.position + 1));
        }
    }
    if (!document.rowGroupings.empty() || !document.columnGroupings.empty()) {
        output->line(u"Группировки:");
        for (const v8::mxl::Grouping& grouping : document.rowGroupings) {
            std::u16string line = u"  строки " + numberText(grouping.begin + 1) + u":" +
                                  numberText(grouping.end + 1) + u", уровень " +
                                  numberText(grouping.level);
            line += grouping.expanded ? u", развёрнута" : u", свёрнута";
            if (!grouping.title.empty()) {
                line += u", «" + grouping.title + u"»";
            }
            output->line(line);
        }
        for (const v8::mxl::Grouping& grouping : document.columnGroupings) {
            output->line(u"  колонки " + numberText(grouping.begin + 1) + u":" +
                         numberText(grouping.end + 1) + u", уровень " +
                         numberText(grouping.level));
        }
    }
    if (document.printSettings.valid) {
        const v8::mxl::PrintSettings& settings = document.printSettings;
        std::u16string line = u"Печать:   ";
        line += settings.pageSize.empty() ? std::u16string(u"размер по умолчанию")
                                          : settings.pageSize;
        line += settings.orientation == 2 ? u", альбомная" : u", книжная";
        line += u", масштаб " + numberText(settings.scale) + u"%";
        output->line(line);
    }
}

void printSummaryJson(const v8::mxl::Document& document, std::u16string_view file,
                      std::int64_t bytes, MxlOutput* output) {
    const SummaryCounts counts = countDocument(document);
    std::string json = "{\"file\":" + jsonString(file) + ",\"bytes\":" + std::to_string(bytes);
    json += ",\"version\":\"" + std::to_string(document.versionMajor) + "." +
            std::to_string(document.versionMinor) + "." + std::to_string(document.versionSub) +
            "\"";
    json += ",\"rows\":" + std::to_string(document.rowCount());
    json += ",\"columns\":" + std::to_string(document.maxColumn() + 1);
    json += ",\"cells\":" + std::to_string(counts.cells);
    json += ",\"parameters\":" + std::to_string(counts.parameters);
    json += ",\"templates\":" + std::to_string(counts.templates);
    json += ",\"formats\":" + std::to_string(document.formats.size());
    json += ",\"fonts\":" + std::to_string(document.fonts.size());
    json += ",\"dataFormats\":" + std::to_string(document.dataFormats.size());
    json += ",\"colors\":" + std::to_string(document.colors.size());
    json += ",\"merges\":" + std::to_string(document.merges.size());
    json += ",\"lines\":" + std::to_string(document.lines.size());
    json += ",\"drawings\":" + std::to_string(document.drawings.size());
    json += ",\"pictures\":" + std::to_string(document.pictures.size());
    json += ",\"rowBreaks\":" + std::to_string(document.rowBreaks.size());
    json += ",\"columnBreaks\":" + std::to_string(document.columnBreaks.size());
    json += ",\"rowGroupings\":" + std::to_string(document.rowGroupings.size());
    json += ",\"columnGroupings\":" + std::to_string(document.columnGroupings.size());
    json += ",\"unknownFormatBits\":" + std::to_string(counts.unknownBits);
    json += ",\"areas\":[";
    for (std::size_t i = 0; i < document.namedAreas.size(); ++i) {
        const v8::mxl::NamedArea& area = document.namedAreas[i];
        if (i != 0) {
            json += ",";
        }
        json += "{\"name\":" + jsonString(area.name) + ",\"type\":" + areaTypeJson(area.type) +
                ",\"left\":" + std::to_string(area.left) + ",\"top\":" +
                std::to_string(area.top) + ",\"right\":" + std::to_string(area.right) +
                ",\"bottom\":" + std::to_string(area.bottom) + "}";
    }
    json += "]}";
    output->line(fromUtf8(json));
}

} // namespace

void printMxlSummary(const v8::mxl::Document& document, MxlOutput* output) {
    if (output == nullptr) {
        return;
    }
    printSummaryText(document, output);
}

namespace {

// ---- summary --------------------------------------------------------------

int runSummary(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"json"}, {}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl summary <файл.mxl> [--json]");
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(parsed.positional[0], &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    const v8::mxl::Document& document = loaded.session.document();
    if (parsed.has("json")) {
        printSummaryJson(document, loaded.path.u16string(),
                         static_cast<std::int64_t>(loaded.bytes.size()), output);
    } else {
        output->line(u"Файл:     " + loaded.path.u16string() + u", байт: " +
                     numberText(static_cast<std::int64_t>(loaded.bytes.size())));
        printSummaryText(document, output);
        const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);
        output->line(u"Проверка: " + v8::mxl::summarize(issues));
        for (const v8::mxl::Issue& issue : issues) {
            output->line(std::u16string(issue.isError() ? u"  ошибка: " : u"  предупреждение: ") +
                         issue.text);
        }
        if (v8::mxl::hasErrors(issues)) {
            return kFailure;
        }
    }
    return kOk;
}

// ---- new ------------------------------------------------------------------

int runNew(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"json", "force"}, {"rows", "cols"}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl new <файл.mxl> [--rows N] [--cols M] [--force]");
        return kUsage;
    }
    int rows = 0;
    int columns = 0;
    if (const auto value = parsed.get("rows"); value.has_value() && !parseInt(*value, &rows)) {
        output->error(u"Число строк не разобрано: " + fromUtf8(*value));
        return kUsage;
    }
    if (rows < 0 || rows > 1'000'000) {
        output->error(u"Число строк вне диапазона: " + numberText(rows));
        return kUsage;
    }
    if (const auto value = parsed.get("cols"); value.has_value() &&
        !parseInt(*value, &columns)) {
        output->error(u"Число колонок не разобрано: " + fromUtf8(*value));
        return kUsage;
    }
    if (columns < 0 || columns > 16'384) {
        output->error(u"Число колонок вне диапазона: " + numberText(columns));
        return kUsage;
    }
    const std::filesystem::path path = pathFromUtf8(parsed.positional[0]);
    std::error_code code;
    if (std::filesystem::exists(path, code) && !parsed.has("force")) {
        output->error(u"Файл уже есть: " + path.u16string() + u" (перезапись — с --force)");
        return kFailure;
    }
    v8::mxl::EditSession session;
    if (!v8::mxl::EditSession::createEmpty(rows, columns, &session, &error)) {
        output->error(error);
        return kFailure;
    }
    std::vector<std::uint8_t> bytes;
    if (!session.toBytes(&bytes, &error)) {
        output->error(u"Макет не записан: " + error);
        return kFailure;
    }
    WrittenFile result;
    // С --force старый файл заменяется: он уходит в резервную копию.
    if (!writeFile(path, bytes, true, false, &result, &error)) {
        output->error(error);
        return kFailure;
    }
    if (parsed.has("json")) {
        const std::string json =
            "{\"ok\":true,\"action\":\"new\",\"file\":" + jsonString(path.u16string()) +
            ",\"rows\":" + std::to_string(rows) + ",\"columns\":" + std::to_string(columns) +
            ",\"bytes\":" + std::to_string(bytes.size()) + "}";
        output->line(fromUtf8(json));
    } else {
        output->line(u"Создан: " + path.u16string() + u", строк: " + numberText(rows) +
                     u", колонок: " + numberText(columns) + u", байт: " +
                     numberText(static_cast<std::int64_t>(bytes.size())));
    }
    return kOk;
}

// ---- set ------------------------------------------------------------------

int runSet(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"dry-run", "no-backup", "rebuild", "json"},
                        {"out", "cell", "text", "fill", "parameter", "details"}, &parsed,
                        &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl set <файл.mxl> --cell A1 "
                      u"[--text \"…\"] [--fill parameter --parameter Имя] [--details \"…\"]");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    const std::optional<std::string> cellText = parsed.get("cell");
    v8::mxl::CellAddress at;
    if (!cellText.has_value() || !parseCell(*cellText, &at)) {
        output->error(u"Не указана или не разобрана ячейка (--cell A1)");
        return kUsage;
    }

    enum class Fill {
        Unspecified,
        Text,
        Parameter,
        Template
    };
    Fill fill = Fill::Unspecified;
    if (const auto value = parsed.get("fill"); value.has_value()) {
        if (*value == "text") {
            fill = Fill::Text;
        } else if (*value == "parameter") {
            fill = Fill::Parameter;
        } else if (*value == "template") {
            fill = Fill::Template;
        } else {
            output->error(u"Заполнение должно быть text, parameter или template: " +
                          fromUtf8(*value));
            return kUsage;
        }
    }
    const std::optional<std::string> text = parsed.get("text");
    const std::optional<std::string> parameter = parsed.get("parameter");
    const std::optional<std::string> details = parsed.get("details");
    if (!text.has_value() && !parameter.has_value() && !details.has_value()) {
        output->error(u"Нечего записывать: нужен --text, --parameter или --details");
        return kUsage;
    }
    if (fill == Fill::Parameter && !parameter.has_value() && !text.has_value()) {
        output->error(u"Параметру нужно имя: --parameter Имя");
        return kUsage;
    }
    if (fill == Fill::Template && !text.has_value()) {
        output->error(u"Шаблону нужен текст с параметрами в [квадратных скобках]: --text");
        return kUsage;
    }

    Loaded loaded;
    if (!loadSession(parsed.positional[0], &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    v8::mxl::EditSession& editable = loaded.session;

    bool ok = true;
    if (parameter.has_value() || fill == Fill::Parameter) {
        const std::u16string name =
            fromUtf8(parameter.has_value() ? *parameter : text.value_or(std::string()));
        ok = editable.setFill(at, v8::mxl::CellFill::Parameter, name, &error);
    } else if (fill == Fill::Template) {
        const std::u16string value = fromUtf8(*text);
        if (!v8::mxl::looksLikeTemplate(value)) {
            output->error(u"Текст шаблона должен содержать имя параметра в [квадратных скобках]");
            return kUsage;
        }
        ok = editable.setFill(at, v8::mxl::CellFill::Template, value, &error);
    } else if (text.has_value()) {
        if (fill == Fill::Text) {
            ok = editable.setFill(at, v8::mxl::CellFill::Text, fromUtf8(*text), &error);
        } else {
            ok = editable.setText(at, fromUtf8(*text), &error);
        }
    }
    if (ok && details.has_value()) {
        ok = editable.setDetails(at, fromUtf8(*details), &error);
    }
    if (!ok) {
        output->error(u"Правка не выполнена: " + error);
        return kFailure;
    }
    return finishEdit(output, loaded, options, u"Ячейка записана");
}

// ---- format ---------------------------------------------------------------

bool parseBorderKind(std::string_view text, int* kind) {
    if (text == "solid") {
        *kind = 1;
        return true;
    }
    if (text == "dot") {
        *kind = 2;
        return true;
    }
    if (text == "dash") {
        *kind = 4;
        return true;
    }
    if (text == "double") {
        *kind = 3;
        return true;
    }
    return false;
}

bool parseAlignment(std::string_view text, int* value) {
    if (text == "left") {
        *value = 0;
        return true;
    }
    if (text == "center") {
        *value = 6;
        return true;
    }
    if (text == "right") {
        *value = 2;
        return true;
    }
    if (text == "justify") {
        *value = 4;
        return true;
    }
    return false;
}

bool parseVerticalAlignment(std::string_view text, int* value) {
    if (text == "top") {
        *value = 0;
        return true;
    }
    if (text == "center") {
        *value = 24;
        return true;
    }
    if (text == "bottom") {
        *value = 8;
        return true;
    }
    return false;
}

bool parseTextControl(std::string_view text, int* value) {
    if (text == "auto") {
        *value = 0;
        return true;
    }
    if (text == "clip") {
        *value = 1;
        return true;
    }
    if (text == "fill") {
        *value = 2;
        return true;
    }
    if (text == "wrap") {
        *value = 3;
        return true;
    }
    return false;
}

int runFormat(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens,
                        {"dry-run", "no-backup", "rebuild", "json", "bold", "no-bold",
                         "italic", "no-italic", "underline", "no-underline", "strikeout",
                         "no-strikeout", "mark-negatives", "no-mark-negatives"},
                        {"out", "range", "font", "size", "text-color", "fill-color",
                         "pattern-color", "pattern", "align", "valign", "wrap", "rotate",
                         "border", "border-style", "border-thickness", "border-color",
                         "number"},
                        &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl format <файл.mxl> --range A1:C3 "
                      u"[--font Arial] [--size 10] [--bold] [--text-color #RRGGBB] …");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    const std::optional<std::string> rangeText = parsed.get("range");
    v8::mxl::CellAddress from;
    v8::mxl::CellAddress to;
    if (!rangeText.has_value() || !parseRange(*rangeText, &from, &to)) {
        output->error(u"Не указан или не разобран диапазон (--range A1:C3)");
        return kUsage;
    }

    v8::mxl::FormatPatch patch;
    bool hasOptions = false;
    const auto flag = [&parsed](std::string_view name, bool value) {
        return parsed.has(name) ? std::optional<bool>(value) : std::nullopt;
    };

    if (const auto value = parsed.get("font"); value.has_value()) {
        patch.fontFamilySet = true;
        patch.fontFamily = fromUtf8(*value);
        hasOptions = true;
    }
    if (const auto value = parsed.get("size"); value.has_value()) {
        if (!parseTenths(*value, &patch.fontSizeTenthPt) || patch.fontSizeTenthPt <= 0 ||
            patch.fontSizeTenthPt > 1638) {
            output->error(u"Кегль не разобран или вне диапазона: " + fromUtf8(*value));
            return kUsage;
        }
        patch.fontSizeSet = true;
        hasOptions = true;
    }
    patch.bold = flag("bold", true);
    if (!patch.bold.has_value()) {
        patch.bold = flag("no-bold", false);
    }
    patch.italic = flag("italic", true);
    if (!patch.italic.has_value()) {
        patch.italic = flag("no-italic", false);
    }
    patch.underline = flag("underline", true);
    if (!patch.underline.has_value()) {
        patch.underline = flag("no-underline", false);
    }
    patch.strikeout = flag("strikeout", true);
    if (!patch.strikeout.has_value()) {
        patch.strikeout = flag("no-strikeout", false);
    }
    hasOptions = hasOptions || patch.bold.has_value() || patch.italic.has_value() ||
                 patch.underline.has_value() || patch.strikeout.has_value();

    const auto colorOption = [&](std::string_view name,
                                 std::optional<std::uint32_t>* target) -> bool {
        const std::optional<std::string> value = parsed.get(name);
        if (!value.has_value()) {
            return true;
        }
        std::uint32_t rgb = 0;
        if (!parseColor(*value, &rgb)) {
            output->error(u"Цвет не разобран (нужен #RRGGBB): " + fromUtf8(*value));
            return false;
        }
        *target = rgb;
        hasOptions = true;
        return true;
    };
    if (!colorOption("text-color", &patch.textColor) ||
        !colorOption("fill-color", &patch.fillColor) ||
        !colorOption("pattern-color", &patch.patternColor)) {
        return kUsage;
    }
    if (const auto value = parsed.get("pattern"); value.has_value()) {
        int pattern = 0;
        if (*value == "none") {
            pattern = 255;
        } else if (!parseInt(*value, &pattern) || pattern < 0 || pattern > 17) {
            output->error(u"Узор должен быть 0…17 или none: " + fromUtf8(*value));
            return kUsage;
        }
        patch.pattern = pattern;
        hasOptions = true;
    }
    if (const auto value = parsed.get("align"); value.has_value()) {
        int alignment = 0;
        if (!parseAlignment(*value, &alignment)) {
            output->error(u"Выравнивание должно быть left, center, right или justify: " +
                          fromUtf8(*value));
            return kUsage;
        }
        patch.horizontalAlign = alignment;
        hasOptions = true;
    }
    if (const auto value = parsed.get("valign"); value.has_value()) {
        int alignment = 0;
        if (!parseVerticalAlignment(*value, &alignment)) {
            output->error(u"Выравнивание по вертикали должно быть top, center или bottom: " +
                          fromUtf8(*value));
            return kUsage;
        }
        patch.verticalAlign = alignment;
        hasOptions = true;
    }
    if (const auto value = parsed.get("wrap"); value.has_value()) {
        int control = 0;
        if (!parseTextControl(*value, &control)) {
            output->error(u"Перенос должен быть auto, clip, fill или wrap: " + fromUtf8(*value));
            return kUsage;
        }
        patch.textControl = control;
        hasOptions = true;
    }
    if (const auto value = parsed.get("rotate"); value.has_value()) {
        int degrees = 0;
        if (!parseInt(*value, &degrees) || (degrees != 0 && degrees != 90 && degrees != 180 &&
                                            degrees != 270)) {
            output->error(u"Поворот должен быть 0, 90, 180 или 270: " + fromUtf8(*value));
            return kUsage;
        }
        patch.orientation = degrees * 10;
        hasOptions = true;
    }
    if (const auto values = parsed.all("border"); !values.empty()) {
        for (const std::string& value : values) {
            if (value == "none") {
                patch.borders.clear = true;
            } else if (value == "all") {
                patch.borders.all = true;
            } else if (value == "outer") {
                patch.borders.outer = true;
            } else if (value == "inner") {
                patch.borders.inner = true;
            } else if (value == "left") {
                patch.borders.left = true;
            } else if (value == "top") {
                patch.borders.top = true;
            } else if (value == "right") {
                patch.borders.right = true;
            } else if (value == "bottom") {
                patch.borders.bottom = true;
            } else {
                output->error(u"Рамка должна быть none, all, outer, inner, left, top, right "
                              u"или bottom: " + fromUtf8(value));
                return kUsage;
            }
        }
        hasOptions = true;
    }
    if (const auto value = parsed.get("border-style"); value.has_value()) {
        if (!parseBorderKind(*value, &patch.borders.kind)) {
            output->error(u"Стиль линии должен быть solid, dot, dash или double: " +
                          fromUtf8(*value));
            return kUsage;
        }
        hasOptions = true;
    }
    if (const auto value = parsed.get("border-thickness"); value.has_value()) {
        if (!parseInt(*value, &patch.borders.thickness) || patch.borders.thickness < 0 ||
            patch.borders.thickness > 100) {
            output->error(u"Толщина линии не разобрана: " + fromUtf8(*value));
            return kUsage;
        }
        hasOptions = true;
    }
    if (const auto value = parsed.get("border-color"); value.has_value()) {
        if (!parseColor(*value, &patch.borders.color)) {
            output->error(u"Цвет линии не разобран (нужен #RRGGBB): " + fromUtf8(*value));
            return kUsage;
        }
        patch.borders.hasColor = true;
        hasOptions = true;
    }
    if (const auto value = parsed.get("number"); value.has_value()) {
        if (*value == "none") {
            patch.clearNumberFormat = true;
        } else {
            patch.numberSet = true;
            patch.numberPattern = fromUtf8(*value);
            if (patch.numberPattern.empty()) {
                output->error(u"Пустая строка числового формата");
                return kUsage;
            }
        }
        hasOptions = true;
    }
    patch.markNegatives = flag("mark-negatives", true);
    if (!patch.markNegatives.has_value()) {
        patch.markNegatives = flag("no-mark-negatives", false);
    }
    hasOptions = hasOptions || patch.markNegatives.has_value();

    if (!hasOptions) {
        output->error(u"Не указано ни одного свойства формата");
        return kUsage;
    }

    Loaded loaded;
    if (!loadSession(parsed.positional[0], &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    if (!loaded.session.applyFormat(from, to, patch, &error)) {
        output->error(u"Формат не применён: " + error);
        return kFailure;
    }
    return finishEdit(output, loaded, options, u"Формат применён");
}

// ---- merge/unmerge --------------------------------------------------------

int runMerge(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"dry-run", "no-backup", "rebuild", "json"},
                        {"out", "range"}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl merge <файл.mxl> --range A1:C1");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    v8::mxl::CellAddress from;
    v8::mxl::CellAddress to;
    const std::optional<std::string> rangeText = parsed.get("range");
    if (!rangeText.has_value() || !parseRange(*rangeText, &from, &to)) {
        output->error(u"Не указан или не разобран диапазон (--range A1:C1)");
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(parsed.positional[0], &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    if (!loaded.session.merge(from, to, &error)) {
        output->error(u"Объединение не выполнено: " + error);
        return kFailure;
    }
    return finishEdit(output, loaded, options, u"Ячейки объединены");
}

int runUnmerge(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"dry-run", "no-backup", "rebuild", "json"},
                        {"out", "cell"}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl unmerge <файл.mxl> --cell A1");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    const std::optional<std::string> cellText = parsed.get("cell");
    v8::mxl::CellAddress at;
    if (!cellText.has_value() || !parseCell(*cellText, &at)) {
        output->error(u"Не указана или не разобрана ячейка (--cell A1)");
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(parsed.positional[0], &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    if (!loaded.session.unmerge(at, &error)) {
        output->error(u"Разъединение не выполнено: " + error);
        return kFailure;
    }
    return finishEdit(output, loaded, options, u"Объединение снято");
}

// ---- size -----------------------------------------------------------------

int runSize(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"dry-run", "no-backup", "rebuild", "json", "auto"},
                        {"out", "row", "height", "col", "width"}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl size <файл.mxl> [--row 3 --height 15] "
                      u"[--col 2 --width 20] [--auto]");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    const std::optional<std::string> rowText = parsed.get("row");
    const std::optional<std::string> colText = parsed.get("col");
    if (!rowText.has_value() && !colText.has_value()) {
        output->error(u"Не указано, что менять: --row или --col");
        return kUsage;
    }
    const bool automatic = parsed.has("auto");
    Loaded loaded;
    if (!loadSession(parsed.positional[0], &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    if (rowText.has_value()) {
        int row = 0;
        if (!parseRowOrColumn(*rowText, &row)) {
            output->error(u"Номер строки не разобран: " + fromUtf8(*rowText));
            return kUsage;
        }
        int height = 0;
        if (!automatic) {
            const std::optional<std::string> heightText = parsed.get("height");
            if (!heightText.has_value() || !parseInt(*heightText, &height) || height < 0) {
                output->error(u"Высота строки не указана или не разобрана (--height N)");
                return kUsage;
            }
        }
        if (!loaded.session.setRowHeight(row, height, &error)) {
            output->error(error);
            return kFailure;
        }
    }
    if (colText.has_value()) {
        int column = 0;
        if (!parseRowOrColumn(*colText, &column)) {
            output->error(u"Номер колонки не разобран: " + fromUtf8(*colText));
            return kUsage;
        }
        int width = 0;
        if (!automatic) {
            const std::optional<std::string> widthText = parsed.get("width");
            if (!widthText.has_value() || !parseInt(*widthText, &width) || width < 0) {
                output->error(u"Ширина колонки не указана или не разобрана (--width N)");
                return kUsage;
            }
        }
        if (!loaded.session.setColumnWidth(column, width, &error)) {
            output->error(error);
            return kFailure;
        }
    }
    return finishEdit(output, loaded, options, u"Размер изменён");
}

// ---- rows / cols ----------------------------------------------------------

int runRowsOrColumns(bool rows, const std::vector<std::string>& tokens, MxlOutput* output) {
    const char* name = rows ? "rows" : "cols";
    const std::u16string usage = std::u16string(u"Использование: v8tool mxl ") +
                                 fromUtf8(name) +
                                 u" <файл.mxl> add --before N [--count N] | "
                                 u"remove --first N [--count N]";
    if (tokens.size() < 2) {
        output->error(usage);
        return kUsage;
    }
    // Как и в приложении Г: сначала файл, потом подкоманда.
    const std::string& file = tokens[0];
    const std::string& action = tokens[1];
    const std::vector<std::string> rest(tokens.begin() + 2, tokens.end());
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(rest, {"dry-run", "no-backup", "rebuild", "json"},
                        {"out", "before", "first", "count"}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (!parsed.positional.empty()) {
        output->error(usage);
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    int count = 1;
    if (const auto value = parsed.get("count"); value.has_value()) {
        if (!parseInt(*value, &count) || count <= 0 || count > 10000) {
            output->error(u"Число не разобрано или вне диапазона: " + fromUtf8(*value));
            return kUsage;
        }
    }
    Loaded loaded;
    if (!loadSession(file, &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    if (action == "add") {
        const std::optional<std::string> beforeText = parsed.get("before");
        int before = 0;
        if (!beforeText.has_value() || !parseRowOrColumn(*beforeText, &before)) {
            output->error(u"Не указано место вставки (--before N)");
            return kUsage;
        }
        const bool ok = rows ? loaded.session.insertRows(before, count, &error)
                             : loaded.session.insertColumns(before, count, &error);
        if (!ok) {
            output->error(error);
            return kFailure;
        }
    } else if (action == "remove") {
        const std::optional<std::string> firstText = parsed.get("first");
        int first = 0;
        if (!firstText.has_value() || !parseRowOrColumn(*firstText, &first)) {
            output->error(u"Не указано, что удалять (--first N)");
            return kUsage;
        }
        const bool ok = rows ? loaded.session.removeRows(first, count, &error)
                             : loaded.session.removeColumns(first, count, &error);
        if (!ok) {
            output->error(error);
            return kFailure;
        }
    } else {
        output->error(u"Подкоманда должна быть add или remove: " + fromUtf8(action));
        return kUsage;
    }
    const std::u16string message =
        action == "add" ? (rows ? u"Строки вставлены" : u"Колонки вставлены")
                        : (rows ? u"Строки удалены" : u"Колонки удалены");
    return finishEdit(output, loaded, options, message);
}

// ---- area -----------------------------------------------------------------

bool parseRowsRange(std::string_view text, int* top, int* bottom) {
    const std::size_t colon = text.find(':');
    const std::string_view left = text.substr(0, colon);
    const std::string_view right =
        colon == std::string_view::npos ? left : text.substr(colon + 1);
    int first = 0;
    int last = 0;
    if (!parseInt(left, &first) || !parseInt(right, &last) || first <= 0 || last < first) {
        return false;
    }
    *top = first - 1;
    *bottom = last - 1;
    return true;
}

bool parseColumnsRange(std::string_view text, int* left, int* right) {
    const std::size_t colon = text.find(':');
    const std::string_view leftText = text.substr(0, colon);
    const std::string_view rightText =
        colon == std::string_view::npos ? leftText : text.substr(colon + 1);
    int first = 0;
    int last = 0;
    if (!parseRowOrColumn(leftText, &first) || !parseRowOrColumn(rightText, &last) ||
        last < first) {
        return false;
    }
    *left = first;
    *right = last;
    return true;
}

int runArea(const std::vector<std::string>& tokens, MxlOutput* output) {
    if (tokens.size() < 2) {
        output->error(u"Использование: v8tool mxl area <файл.mxl> list|add|remove …");
        return kUsage;
    }
    // Как и в приложении Г: сначала файл, потом подкоманда.
    const std::string& file = tokens[0];
    const std::string& action = tokens[1];
    const std::vector<std::string> rest(tokens.begin() + 2, tokens.end());
    Parsed parsed;
    std::u16string error;
    if (action == "list") {
        if (!parseArguments(rest, {"json"}, {}, &parsed, &error)) {
            output->error(error);
            return kUsage;
        }
        if (!parsed.positional.empty()) {
            output->error(u"Использование: v8tool mxl area <файл.mxl> list [--json]");
            return kUsage;
        }
        Loaded loaded;
        if (!loadSession(file, &loaded, &error)) {
            output->error(error);
            return kFailure;
        }
        const v8::mxl::Document& document = loaded.session.document();
        if (parsed.has("json")) {
            std::string json = "{\"areas\":[";
            for (std::size_t i = 0; i < document.namedAreas.size(); ++i) {
                const v8::mxl::NamedArea& area = document.namedAreas[i];
                if (i != 0) {
                    json += ",";
                }
                json += "{\"name\":" + jsonString(area.name) +
                        ",\"type\":" + areaTypeJson(area.type) +
                        ",\"left\":" + std::to_string(area.left) +
                        ",\"top\":" + std::to_string(area.top) +
                        ",\"right\":" + std::to_string(area.right) +
                        ",\"bottom\":" + std::to_string(area.bottom) + "}";
            }
            json += "]}";
            output->line(fromUtf8(json));
        } else if (document.namedAreas.empty()) {
            output->line(u"Областей нет");
        } else {
            for (const v8::mxl::NamedArea& area : document.namedAreas) {
                output->line(area.name + u" — " + area.boundsText() + u" (" +
                             areaTypeName(area.type) + u")");
            }
        }
        return kOk;
    }
    if (action != "add" && action != "remove") {
        output->error(u"Подкоманда должна быть list, add или remove: " + fromUtf8(action));
        return kUsage;
    }
    if (!parseArguments(rest, {"dry-run", "no-backup", "rebuild", "json"},
                        {"out", "name", "rows", "cols", "range"}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (!parsed.positional.empty()) {
        output->error(u"Использование: v8tool mxl area <файл.mxl> add --name Имя "
                      u"[--rows 1:3|--cols A:C|--range A1:C3] | remove --name Имя");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    const std::optional<std::string> name = parsed.get("name");
    if (!name.has_value() || name->empty()) {
        output->error(u"У области должно быть имя (--name Имя)");
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(file, &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    if (action == "remove") {
        if (!loaded.session.removeArea(fromUtf8(*name), &error)) {
            output->error(error);
            return kFailure;
        }
        return finishEdit(output, loaded, options, u"Область удалена");
    }
    v8::mxl::NamedArea area;
    area.name = fromUtf8(*name);
    int bounds = 0;
    if (const auto value = parsed.get("rows"); value.has_value()) {
        if (!parseRowsRange(*value, &area.top, &area.bottom)) {
            output->error(u"Диапазон строк не разобран (--rows 1:3): " + fromUtf8(*value));
            return kUsage;
        }
        ++bounds;
    }
    if (const auto value = parsed.get("cols"); value.has_value()) {
        if (!parseColumnsRange(*value, &area.left, &area.right)) {
            output->error(u"Диапазон колонок не разобран (--cols A:C): " + fromUtf8(*value));
            return kUsage;
        }
        ++bounds;
    }
    if (const auto value = parsed.get("range"); value.has_value()) {
        v8::mxl::CellAddress from;
        v8::mxl::CellAddress to;
        if (!parseRange(*value, &from, &to)) {
            output->error(u"Диапазон не разобран (--range A1:C3): " + fromUtf8(*value));
            return kUsage;
        }
        area.left = std::min(from.column, to.column);
        area.right = std::max(from.column, to.column);
        area.top = std::min(from.row, to.row);
        area.bottom = std::max(from.row, to.row);
        ++bounds;
    }
    if (bounds == 0) {
        output->error(u"Не заданы границы области: --rows, --cols или --range");
        return kUsage;
    }
    if (!loaded.session.addArea(std::move(area), &error)) {
        output->error(error);
        return kFailure;
    }
    return finishEdit(output, loaded, options, u"Область добавлена");
}

// ---- разрывы и группировки ------------------------------------------------

int runBreak(const std::vector<std::string>& tokens, MxlOutput* output) {
    if (tokens.size() < 2) {
        output->error(u"Использование: v8tool mxl break <файл.mxl> list|add|remove|clear …");
        return kUsage;
    }
    const std::string& file = tokens[0];
    const std::string& action = tokens[1];
    const std::vector<std::string> rest(tokens.begin() + 2, tokens.end());
    Parsed parsed;
    std::u16string error;
    if (action == "list") {
        if (!parseArguments(rest, {"json"}, {}, &parsed, &error)) {
            output->error(error);
            return kUsage;
        }
        if (!parsed.positional.empty()) {
            output->error(u"Использование: v8tool mxl break <файл.mxl> list [--json]");
            return kUsage;
        }
        Loaded loaded;
        if (!loadSession(file, &loaded, &error)) {
            output->error(error);
            return kFailure;
        }
        const v8::mxl::Document& document = loaded.session.document();
        if (parsed.has("json")) {
            std::string json = "{\"rows\":[";
            for (std::size_t i = 0; i < document.rowBreaks.size(); ++i) {
                if (i != 0) {
                    json += ",";
                }
                json += std::to_string(document.rowBreaks[i].position + 1);
            }
            json += "],\"columns\":[";
            for (std::size_t i = 0; i < document.columnBreaks.size(); ++i) {
                if (i != 0) {
                    json += ",";
                }
                json += std::to_string(document.columnBreaks[i].position + 1);
            }
            json += "]}";
            output->line(fromUtf8(json));
        } else if (document.rowBreaks.empty() && document.columnBreaks.empty()) {
            output->line(u"Разрывов страниц нет");
        } else {
            for (const v8::mxl::PageBreak& pageBreak : document.rowBreaks) {
                output->line(u"строка " + numberText(pageBreak.position + 1));
            }
            for (const v8::mxl::PageBreak& pageBreak : document.columnBreaks) {
                output->line(u"колонка " + numberText(pageBreak.position + 1));
            }
        }
        return kOk;
    }
    if (action != "add" && action != "remove" && action != "clear") {
        output->error(u"Подкоманда должна быть list, add, remove или clear: " + fromUtf8(action));
        return kUsage;
    }
    if (!parseArguments(rest, {"dry-run", "no-backup", "rebuild", "json"},
                        {"out", "row", "col"}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (!parsed.positional.empty()) {
        output->error(u"Использование: v8tool mxl break <файл.mxl> add --row N | --col C | "
                      u"remove --row N | --col C | clear");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(file, &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    if (action == "clear") {
        if (!loaded.session.clearPageBreaks(&error)) {
            output->error(error);
            return kFailure;
        }
        return finishEdit(output, loaded, options, u"Разрывы страниц сняты");
    }
    const auto row = parsed.get("row");
    const auto column = parsed.get("col");
    if (row.has_value() == column.has_value()) {
        output->error(u"Задайте ровно одно из двух: --row N или --col C");
        return kUsage;
    }
    if (row.has_value()) {
        int value = 0;
        if (!parseInt(*row, &value) || value <= 0) {
            output->error(u"Номер строки не разобран (--row 5): " + fromUtf8(*row));
            return kUsage;
        }
        const int index = value - 1;
        const bool ok = action == "add" ? loaded.session.addRowBreak(index, &error)
                                        : loaded.session.removeRowBreak(index, &error);
        if (!ok) {
            output->error(error);
            return kFailure;
        }
        return finishEdit(output, loaded, options,
                          action == "add" ? u"Разрыв страницы добавлен"
                                          : u"Разрыв страницы удалён");
    }
    int value = 0;
    if (!parseRowOrColumn(*column, &value)) {
        output->error(u"Номер колонки не разобран (--col C): " + fromUtf8(*column));
        return kUsage;
    }
    const bool ok = action == "add" ? loaded.session.addColumnBreak(value, &error)
                                    : loaded.session.removeColumnBreak(value, &error);
    if (!ok) {
        output->error(error);
        return kFailure;
    }
    return finishEdit(output, loaded, options,
                      action == "add" ? u"Разрыв страницы добавлен" : u"Разрыв страницы удалён");
}

int runGroup(const std::vector<std::string>& tokens, MxlOutput* output) {
    if (tokens.size() < 2) {
        output->error(u"Использование: v8tool mxl group <файл.mxl> list|add|remove|expand|"
                      u"collapse …");
        return kUsage;
    }
    const std::string& file = tokens[0];
    const std::string& action = tokens[1];
    const std::vector<std::string> rest(tokens.begin() + 2, tokens.end());
    Parsed parsed;
    std::u16string error;
    if (action == "list") {
        if (!parseArguments(rest, {"json"}, {}, &parsed, &error)) {
            output->error(error);
            return kUsage;
        }
        if (!parsed.positional.empty()) {
            output->error(u"Использование: v8tool mxl group <файл.mxl> list [--json]");
            return kUsage;
        }
        Loaded loaded;
        if (!loadSession(file, &loaded, &error)) {
            output->error(error);
            return kFailure;
        }
        const v8::mxl::Document& document = loaded.session.document();
        if (parsed.has("json")) {
            const auto groupsJson = [](const std::vector<v8::mxl::Grouping>& groups) {
                std::string json;
                for (std::size_t i = 0; i < groups.size(); ++i) {
                    const v8::mxl::Grouping& grouping = groups[i];
                    if (i != 0) {
                        json += ",";
                    }
                    json += "{\"begin\":" + std::to_string(grouping.begin + 1) +
                            ",\"end\":" + std::to_string(grouping.end + 1) +
                            ",\"level\":" + std::to_string(grouping.level) +
                            ",\"expanded\":" + (grouping.expanded ? "true" : "false") +
                            ",\"title\":" + jsonString(grouping.title) +
                            ",\"headerPlacement\":" + std::to_string(grouping.headerPlacement) +
                            "}";
                }
                return json;
            };
            output->line(fromUtf8("{\"rows\":[" + groupsJson(document.rowGroupings) +
                                  "],\"columns\":[" + groupsJson(document.columnGroupings) +
                                  "]}"));
        } else if (document.rowGroupings.empty() && document.columnGroupings.empty()) {
            output->line(u"Группировок нет");
        } else {
            for (const v8::mxl::Grouping& grouping : document.rowGroupings) {
                std::u16string line = u"строки " + numberText(grouping.begin + 1) + u":" +
                                      numberText(grouping.end + 1) + u", уровень " +
                                      numberText(grouping.level) +
                                      (grouping.expanded ? u", развёрнута" : u", свёрнута");
                if (!grouping.title.empty()) {
                    line += u", «" + grouping.title + u"»";
                }
                output->line(line);
            }
            for (const v8::mxl::Grouping& grouping : document.columnGroupings) {
                std::u16string line = u"колонки " + numberText(grouping.begin + 1) + u":" +
                                      numberText(grouping.end + 1) + u", уровень " +
                                      numberText(grouping.level) +
                                      (grouping.expanded ? u", развёрнута" : u", свёрнута");
                if (!grouping.title.empty()) {
                    line += u", «" + grouping.title + u"»";
                }
                output->line(line);
            }
        }
        return kOk;
    }
    if (action != "add" && action != "remove" && action != "expand" && action != "collapse") {
        output->error(u"Подкоманда должна быть list, add, remove, expand или collapse: " +
                      fromUtf8(action));
        return kUsage;
    }
    if (!parseArguments(rest, {"dry-run", "no-backup", "rebuild", "json", "collapsed", "columns"},
                        {"out", "rows", "cols", "title", "index"}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (!parsed.positional.empty()) {
        output->error(u"Использование: v8tool mxl group <файл.mxl> add --rows 1:3|--cols A:C "
                      u"[--title «…»] [--collapsed] | remove --index N [--columns] | "
                      u"expand --index N [--columns] | collapse --index N [--columns]");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(file, &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    const auto indexText = parsed.get("index");
    const bool columns = parsed.has("columns");
    if (action != "add") {
        int value = 0;
        if (!indexText.has_value() || !parseInt(*indexText, &value) || value <= 0) {
            output->error(u"Номер группировки не разобран (--index 1)");
            return kUsage;
        }
        const int index = value - 1;
        if (action == "remove") {
            const bool removed = columns ? loaded.session.removeColumnGrouping(index, &error)
                                         : loaded.session.removeRowGrouping(index, &error);
            if (!removed) {
                output->error(error);
                return kFailure;
            }
            return finishEdit(output, loaded, options, u"Группировка удалена");
        }
        const bool expanded = action == "expand";
        const bool changed =
            columns ? loaded.session.setColumnGroupingExpanded(index, expanded, &error)
                    : loaded.session.setRowGroupingExpanded(index, expanded, &error);
        if (!changed) {
            output->error(error);
            return kFailure;
        }
        return finishEdit(output, loaded, options,
                          action == "expand" ? u"Группировка развёрнута"
                                             : u"Группировка свёрнута");
    }
    const std::u16string title =
        parsed.get("title").has_value() ? fromUtf8(*parsed.get("title")) : std::u16string();
    if (const auto colsText = parsed.get("cols"); colsText.has_value()) {
        int left = 0;
        int right = 0;
        if (!parseColumnsRange(*colsText, &left, &right)) {
            output->error(u"Диапазон колонок не разобран (--cols A:C): " +
                          fromUtf8(*colsText));
            return kUsage;
        }
        if (!loaded.session.addColumnGrouping(left, right, title, !parsed.has("collapsed"),
                                              &error)) {
            output->error(error);
            return kFailure;
        }
        return finishEdit(output, loaded, options, u"Группировка колонок добавлена");
    }
    const auto rowsText = parsed.get("rows");
    int top = 0;
    int bottom = 0;
    if (!rowsText.has_value() || !parseRowsRange(*rowsText, &top, &bottom)) {
        output->error(u"Диапазон строк не разобран (--rows 1:3): " +
                      fromUtf8(rowsText.value_or(std::string())));
        return kUsage;
    }
    if (!loaded.session.addRowGrouping(top, bottom, title, !parsed.has("collapsed"), &error)) {
        output->error(error);
        return kFailure;
    }
    return finishEdit(output, loaded, options, u"Группировка добавлена");
}

// ---- print ----------------------------------------------------------------

int runPrint(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"dry-run", "no-backup", "rebuild", "json", "landscape",
                                 "portrait"},
                        {"out", "page", "scale", "margins", "header", "footer"}, &parsed,
                        &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl print <файл.mxl> [--page A4] "
                      u"[--landscape] [--scale 80] [--margins 10,10,10,10]");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(parsed.positional[0], &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    v8::mxl::PrintSettings settings = loaded.session.document().printSettings;
    if (!settings.valid) {
        settings = v8::mxl::PrintSettings{};
    }
    if (const auto value = parsed.get("page"); value.has_value()) {
        if (value->empty()) {
            settings.pageSize.clear();
        } else {
            std::string page = *value;
            std::transform(page.begin(), page.end(), page.begin(), [](unsigned char ch) {
                return static_cast<char>(std::toupper(ch));
            });
            settings.pageSize = fromUtf8(page);
        }
    }
    if (parsed.has("landscape")) {
        settings.orientation = 2;
    }
    if (parsed.has("portrait")) {
        settings.orientation = 1;
    }
    if (const auto value = parsed.get("scale"); value.has_value()) {
        if (!parseInt(*value, &settings.scale) || settings.scale <= 0 ||
            settings.scale > 1000) {
            output->error(u"Масштаб должен быть 1…1000 %: " + fromUtf8(*value));
            return kUsage;
        }
    }
    if (const auto value = parsed.get("margins"); value.has_value()) {
        std::vector<std::string> parts;
        std::string current;
        for (const char ch : *value) {
            if (ch == ',') {
                parts.push_back(current);
                current.clear();
            } else {
                current.push_back(ch);
            }
        }
        parts.push_back(current);
        if (parts.size() != 4) {
            output->error(u"Поля задаются четырьмя числами в мм: --margins 10,10,10,10");
            return kUsage;
        }
        int hundredths[4] = {0, 0, 0, 0};
        for (std::size_t i = 0; i < 4; ++i) {
            if (!parseHundredths(parts[i], &hundredths[i]) || hundredths[i] < 0) {
                output->error(u"Поле не разобрано: " + fromUtf8(parts[i]));
                return kUsage;
            }
        }
        settings.leftMarginMm = hundredths[0] / 100.0;
        settings.topMarginMm = hundredths[1] / 100.0;
        settings.rightMarginMm = hundredths[2] / 100.0;
        settings.bottomMarginMm = hundredths[3] / 100.0;
    }
    const auto millimetres = [&](std::string_view name, double* target) -> bool {
        const std::optional<std::string> value = parsed.get(name);
        if (!value.has_value()) {
            return true;
        }
        int hundredths = 0;
        if (!parseHundredths(*value, &hundredths) || hundredths < 0) {
            output->error(u"Значение не разобрано: " + fromUtf8(*value));
            return false;
        }
        *target = hundredths / 100.0;
        return true;
    };
    if (!millimetres("header", &settings.headerMm) ||
        !millimetres("footer", &settings.footerMm)) {
        return kUsage;
    }
    if (!loaded.session.setPrintSettings(settings, &error)) {
        output->error(error);
        return kFailure;
    }
    return finishEdit(output, loaded, options, u"Параметры печати записаны");
}

// ---- save -----------------------------------------------------------------

int runSave(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"dry-run", "no-backup", "rebuild", "json"}, {"out"},
                        &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl save <файл.mxl> [--out <файл>] [--rebuild]");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(parsed.positional[0], &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    return finishEdit(output, loaded, options, u"Макет записан");
}

// ---- verify ---------------------------------------------------------------

int runVerify(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"json"}, {"original"}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 1) {
        output->error(u"Использование: v8tool mxl verify <файл.mxl> [--original <эталон.mxl>] "
                      u"[--json]");
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(parsed.positional[0], &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    const v8::mxl::Document& document = loaded.session.document();
    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);
    const bool consistent = !v8::mxl::hasErrors(issues);

    // Пересборка: записать заново и разобрать результат. Так проверяется не
    // только модель, но и писатель — тем же кодом, что и сохранение.
    bool roundTrip = false;
    std::u16string roundTripError;
    std::vector<std::uint8_t> rebuilt;
    v8::mxl::WriteOptions writeOptions;
    writeOptions.forceRebuild = true;
    if (consistent && loaded.session.toBytes(&rebuilt, &roundTripError, writeOptions)) {
        v8::mxl::Document reparsed;
        if (v8::mxl::parseBytes(rebuilt, &reparsed, &roundTripError)) {
            roundTrip = reparsed == document;
            if (!roundTrip) {
                roundTripError = u"разбор записанного макета дал другую модель";
            }
        }
    } else if (consistent) {
        roundTrip = false;
    }

    bool originalMatches = true;
    bool byteEqual = false;
    bool haveOriginal = false;
    if (const auto originalText = parsed.get("original"); originalText.has_value()) {
        haveOriginal = true;
        Loaded original;
        if (!loadSession(*originalText, &original, &error)) {
            output->error(error);
            return kFailure;
        }
        originalMatches = original.session.document() == document;
        byteEqual = original.bytes == loaded.bytes;
    }

    const bool ok = consistent && roundTrip && originalMatches;
    if (parsed.has("json")) {
        std::string json = "{\"file\":" + jsonString(loaded.path.u16string()) +
                           ",\"ok\":" + (ok ? "true" : "false") +
                           ",\"errors\":" + std::to_string(
                               static_cast<int>(std::count_if(
                                   issues.begin(), issues.end(),
                                   [](const v8::mxl::Issue& issue) { return issue.isError(); }))) +
                           ",\"warnings\":" + std::to_string(
                               static_cast<int>(std::count_if(
                                   issues.begin(), issues.end(),
                                   [](const v8::mxl::Issue& issue) { return !issue.isError(); }))) +
                           ",\"roundTrip\":" + (roundTrip ? "true" : "false");
        if (haveOriginal) {
            json += ",\"originalMatches\":" + std::string(originalMatches ? "true" : "false") +
                    ",\"byteEqual\":" + std::string(byteEqual ? "true" : "false");
        }
        json += "}";
        output->line(fromUtf8(json));
        return ok ? kOk : kFailure;
    }
    output->line(u"Файл: " + loaded.path.u16string() + u", байт: " +
                 numberText(static_cast<std::int64_t>(loaded.bytes.size())));
    output->line(u"Согласованность: " + v8::mxl::summarize(issues));
    for (const v8::mxl::Issue& issue : issues) {
        output->line(std::u16string(issue.isError() ? u"  ошибка: " : u"  предупреждение: ") +
                     issue.text);
    }
    output->line(std::u16string(u"Пересборка: ") + (roundTrip ? u"модель совпала" : u"расхождение"));
    if (!roundTrip && !roundTripError.empty()) {
        output->line(u"  " + roundTripError);
    }
    if (haveOriginal) {
        output->line(std::u16string(u"Эталон: ") +
                     (originalMatches ? u"модели совпадают" : u"модели различаются") +
                     (byteEqual ? u", байты совпадают" : u""));
    }
    output->line(ok ? u"Проверка пройдена" : u"Проверка не пройдена");
    return ok ? kOk : kFailure;
}

// ---- diff -----------------------------------------------------------------

std::u16string cellLabel(int row, int column) {
    return u"строка " + numberText(row + 1) + u", колонка " + numberText(column + 1);
}

int runDiff(const std::vector<std::string>& tokens, MxlOutput* output) {
    Parsed parsed;
    std::u16string error;
    if (!parseArguments(tokens, {"json"}, {}, &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (parsed.positional.size() != 2) {
        output->error(u"Использование: v8tool mxl diff <наш.mxl> <эталон.mxl> [--json]");
        return kUsage;
    }
    Loaded left;
    Loaded right;
    if (!loadSession(parsed.positional[0], &left, &error) ||
        !loadSession(parsed.positional[1], &right, &error)) {
        output->error(error);
        return kFailure;
    }
    const v8::mxl::Document& a = left.session.document();
    const v8::mxl::Document& b = right.session.document();
    if (a == b) {
        if (parsed.has("json")) {
            output->line(u"{\"equal\":true,\"cells\":0,\"merges\":0,\"areas\":0}");
        } else {
            output->line(u"Различий нет");
        }
        return kOk;
    }

    // Ячейки: адреса, которых нет в одном из документов, тоже различие.
    struct CellDiff {
        int row = 0;
        int column = 0;
        std::u16string leftText;
        std::u16string rightText;
    };
    std::vector<CellDiff> cellDiffs;
    int leftCells = 0;
    int rightCells = 0;
    const int maxRow = std::max(a.maxRowIndex(), b.maxRowIndex());
    const int maxColumn = std::max(a.maxColumn(), b.maxColumn());
    for (int row = 0; row <= maxRow; ++row) {
        for (int column = 0; column <= maxColumn; ++column) {
            const v8::mxl::Cell* leftCell = a.cellAt(row, column);
            const v8::mxl::Cell* rightCell = b.cellAt(row, column);
            if (leftCell != nullptr) {
                ++leftCells;
            }
            if (rightCell != nullptr) {
                ++rightCells;
            }
            const bool same = (leftCell == nullptr && rightCell == nullptr) ||
                              (leftCell != nullptr && rightCell != nullptr &&
                               *leftCell == *rightCell);
            if (same) {
                continue;
            }
            CellDiff diff;
            diff.row = row;
            diff.column = column;
            diff.leftText = leftCell != nullptr ? leftCell->text : std::u16string();
            diff.rightText = rightCell != nullptr ? rightCell->text : std::u16string();
            cellDiffs.push_back(std::move(diff));
        }
    }
    std::vector<v8::mxl::Merge> mergesAdded;
    std::vector<v8::mxl::Merge> mergesRemoved;
    for (const v8::mxl::Merge& merge : a.merges) {
        if (std::find(b.merges.begin(), b.merges.end(), merge) == b.merges.end()) {
            mergesRemoved.push_back(merge);
        }
    }
    for (const v8::mxl::Merge& merge : b.merges) {
        if (std::find(a.merges.begin(), a.merges.end(), merge) == a.merges.end()) {
            mergesAdded.push_back(merge);
        }
    }
    std::vector<v8::mxl::NamedArea> areasAdded;
    std::vector<v8::mxl::NamedArea> areasRemoved;
    std::vector<v8::mxl::NamedArea> areasChanged;
    for (const v8::mxl::NamedArea& area : a.namedAreas) {
        const auto found = std::find_if(b.namedAreas.begin(), b.namedAreas.end(),
                                        [&area](const v8::mxl::NamedArea& other) {
                                            return other.name == area.name;
                                        });
        if (found == b.namedAreas.end()) {
            areasRemoved.push_back(area);
        } else if (!(*found == area)) {
            areasChanged.push_back(area);
        }
    }
    for (const v8::mxl::NamedArea& area : b.namedAreas) {
        const auto found = std::find_if(a.namedAreas.begin(), a.namedAreas.end(),
                                        [&area](const v8::mxl::NamedArea& other) {
                                            return other.name == area.name;
                                        });
        if (found == a.namedAreas.end()) {
            areasAdded.push_back(area);
        }
    }
    const bool formatsEqual = a.formats == b.formats;
    const bool printEqual = a.printSettings == b.printSettings;
    const bool fontsEqual = a.fonts == b.fonts;

    if (parsed.has("json")) {
        std::string json = "{\"equal\":false";
        json += ",\"rows\":[" + std::to_string(a.rowCount()) + "," +
                std::to_string(b.rowCount()) + "]";
        json += ",\"columns\":[" + std::to_string(a.maxColumn() + 1) + "," +
                std::to_string(b.maxColumn() + 1) + "]";
        json += ",\"cells\":" + std::to_string(cellDiffs.size());
        json += ",\"formats\":" + std::string(formatsEqual ? "true" : "false");
        json += ",\"fonts\":" + std::string(fontsEqual ? "true" : "false");
        json += ",\"print\":" + std::string(printEqual ? "true" : "false");
        json += ",\"mergesAdded\":" + std::to_string(mergesAdded.size());
        json += ",\"mergesRemoved\":" + std::to_string(mergesRemoved.size());
        json += ",\"areasAdded\":" + std::to_string(areasAdded.size());
        json += ",\"areasRemoved\":" + std::to_string(areasRemoved.size());
        json += ",\"differences\":[";
        bool first = true;
        for (const CellDiff& diff : cellDiffs) {
            if (!first) {
                json += ",";
            }
            first = false;
            json += "{\"row\":" + std::to_string(diff.row + 1) +
                    ",\"column\":" + std::to_string(diff.column + 1) +
                    ",\"left\":" + jsonString(diff.leftText) +
                    ",\"right\":" + jsonString(diff.rightText) + "}";
        }
        json += "]}";
        output->line(fromUtf8(json));
        return kFailure;
    }

    output->line(u"Различия:");
    if (a.rowCount() != b.rowCount() || a.maxColumn() != b.maxColumn()) {
        output->line(u"  размер: строк " + numberText(a.rowCount()) + u" → " +
                     numberText(b.rowCount()) + u", колонок " +
                     numberText(a.maxColumn() + 1) + u" → " +
                     numberText(b.maxColumn() + 1));
    }
    constexpr std::size_t kShownCells = 20;
    for (std::size_t i = 0; i < cellDiffs.size() && i < kShownCells; ++i) {
        const CellDiff& diff = cellDiffs[i];
        output->line(u"  " + cellLabel(diff.row, diff.column) + u": «" + diff.leftText +
                     u"» → «" + diff.rightText + u"»");
    }
    if (cellDiffs.size() > kShownCells) {
        output->line(u"  … ещё ячеек: " +
                     numberText(static_cast<std::int64_t>(cellDiffs.size() - kShownCells)));
    }
    if (!formatsEqual) {
        output->line(u"  таблица форматов различается (наш: " +
                     numberText(static_cast<std::int64_t>(a.formats.size())) + u", эталон: " +
                     numberText(static_cast<std::int64_t>(b.formats.size())) + u")");
    }
    if (!fontsEqual) {
        output->line(u"  таблица шрифтов различается");
    }
    for (const v8::mxl::Merge& merge : mergesAdded) {
        output->line(u"  объединение добавлено: строки " + numberText(merge.top + 1) + u".." +
                     numberText(merge.bottom + 1) + u", колонки " +
                     numberText(merge.left + 1) + u".." + numberText(merge.right + 1));
    }
    for (const v8::mxl::Merge& merge : mergesRemoved) {
        output->line(u"  объединение снято: строки " + numberText(merge.top + 1) + u".." +
                     numberText(merge.bottom + 1) + u", колонки " +
                     numberText(merge.left + 1) + u".." + numberText(merge.right + 1));
    }
    for (const v8::mxl::NamedArea& area : areasAdded) {
        output->line(u"  область добавлена: " + area.name + u" — " + area.boundsText());
    }
    for (const v8::mxl::NamedArea& area : areasRemoved) {
        output->line(u"  область удалена: " + area.name);
    }
    for (const v8::mxl::NamedArea& area : areasChanged) {
        output->line(u"  область изменена: " + area.name);
    }
    if (!printEqual) {
        output->line(u"  параметры печати различаются");
    }
    output->line(u"Всего различий: " + numberText(static_cast<std::int64_t>(cellDiffs.size()) +
                                                  static_cast<std::int64_t>(mergesAdded.size()) +
                                                  static_cast<std::int64_t>(mergesRemoved.size()) +
                                                  static_cast<std::int64_t>(areasAdded.size()) +
                                                  static_cast<std::int64_t>(areasRemoved.size()) +
                                                  static_cast<std::int64_t>(areasChanged.size())) +
                 u" в ячейках и объединениях");
    return kFailure;
}

// ---- справка --------------------------------------------------------------

// ---- рисунки --------------------------------------------------------------

const char16_t* drawingKindName(v8::mxl::DrawingKind kind) {
    switch (kind) {
    case v8::mxl::DrawingKind::Line:
        return u"линия";
    case v8::mxl::DrawingKind::Rectangle:
        return u"прямоугольник";
    case v8::mxl::DrawingKind::Text:
        return u"надпись";
    case v8::mxl::DrawingKind::Picture:
        return u"картинка";
    case v8::mxl::DrawingKind::Other:
        break;
    }
    return u"неизвестный";
}

std::string drawingKindJson(v8::mxl::DrawingKind kind) {
    switch (kind) {
    case v8::mxl::DrawingKind::Line:
        return "line";
    case v8::mxl::DrawingKind::Rectangle:
        return "rectangle";
    case v8::mxl::DrawingKind::Text:
        return "text";
    case v8::mxl::DrawingKind::Picture:
        return "picture";
    case v8::mxl::DrawingKind::Other:
        break;
    }
    return "other";
}

bool drawingKindFromText(std::string_view text, v8::mxl::DrawingKind* kind) {
    if (text == "line" || text == "линия") {
        *kind = v8::mxl::DrawingKind::Line;
        return true;
    }
    if (text == "rectangle" || text == "rect" || text == "прямоугольник") {
        *kind = v8::mxl::DrawingKind::Rectangle;
        return true;
    }
    if (text == "text" || text == "label" || text == "надпись") {
        *kind = v8::mxl::DrawingKind::Text;
        return true;
    }
    if (text == "picture" || text == "картинка") {
        *kind = v8::mxl::DrawingKind::Picture;
        return true;
    }
    return false;
}

std::u16string columnLetters(int column) {
    std::u16string letters;
    int value = column + 1;
    while (value > 0) {
        const int remainder = (value - 1) % 26;
        letters.insert(letters.begin(), static_cast<char16_t>(u'A' + remainder));
        value = (value - 1) / 26;
    }
    return letters;
}

std::u16string cellText(int row, int column) {
    return columnLetters(column) + numberText(row + 1);
}

std::u16string drawingRangeText(const v8::mxl::Drawing& drawing) {
    // Конец рисунка — граница: при нулевом смещении соседняя клетка только
    // граница, поэтому в отчёт идёт последняя накрытая клетка.
    const std::u16string from = cellText(drawing.rowStart, drawing.colStart);
    const std::u16string to =
        cellText(std::max(drawing.rowStart, drawing.coveredRowEnd()),
                 std::max(drawing.colStart, drawing.coveredColumnEnd()));
    return from == to ? from : from + u":" + to;
}

// Рисунки листа: list, add, remove, move.  Номера в списке — 1-based, как
// координаты: так удобнее человеку и агенту.
int runDrawing(const std::vector<std::string>& tokens, MxlOutput* output) {
    if (tokens.size() < 2) {
        output->error(u"Использование: v8tool mxl drawing <файл.mxl> list|add|remove|move …");
        return kUsage;
    }
    const std::string& file = tokens[0];
    const std::string& action = tokens[1];
    const std::vector<std::string> rest(tokens.begin() + 2, tokens.end());
    Parsed parsed;
    std::u16string error;
    if (action == "list") {
        if (!parseArguments(rest, {"json"}, {}, &parsed, &error)) {
            output->error(error);
            return kUsage;
        }
        if (!parsed.positional.empty()) {
            output->error(u"Использование: v8tool mxl drawing <файл.mxl> list [--json]");
            return kUsage;
        }
        Loaded loaded;
        if (!loadSession(file, &loaded, &error)) {
            output->error(error);
            return kFailure;
        }
        const v8::mxl::Document& document = loaded.session.document();
        if (parsed.has("json")) {
            std::string json = "{\"drawings\":[";
            for (std::size_t i = 0; i < document.drawings.size(); ++i) {
                const v8::mxl::Drawing& drawing = document.drawings[i];
                if (i != 0) {
                    json += ",";
                }
                json += "{\"index\":" + std::to_string(i + 1) +
                        ",\"kind\":" + jsonString(fromUtf8(drawingKindJson(drawing.kind))) +
                        ",\"range\":" + jsonString(drawingRangeText(drawing)) +
                        ",\"left\":" + std::to_string(drawing.colStart) +
                        ",\"top\":" + std::to_string(drawing.rowStart) +
                        ",\"right\":" + std::to_string(drawing.colEnd) +
                        ",\"bottom\":" + std::to_string(drawing.rowEnd) +
                        ",\"format\":" + std::to_string(drawing.format) +
                        ",\"id\":" + std::to_string(drawing.id) + ",\"autoSize\":" +
                        (drawing.autoSize ? "true" : "false") + ",\"text\":" +
                        jsonString(drawing.text) + ",\"picture\":" +
                        std::to_string(drawing.picture) + ",\"pictureSize\":" +
                        std::to_string(drawing.pictureSize) + "}";
            }
            json += "]}";
            output->line(fromUtf8(json));
        } else if (document.drawings.empty()) {
            output->line(u"Рисунков нет");
        } else {
            for (std::size_t i = 0; i < document.drawings.size(); ++i) {
                const v8::mxl::Drawing& drawing = document.drawings[i];
                std::u16string line = numberText(static_cast<std::int64_t>(i + 1)) + u". " +
                                      drawingKindName(drawing.kind) + u" " +
                                      drawingRangeText(drawing) + u", номер " +
                                      numberText(drawing.id);
                if (!drawing.text.empty()) {
                    line += u", текст: " + drawing.text;
                }
                if (drawing.kind == v8::mxl::DrawingKind::Picture) {
                    line += u", картинка " + numberText(drawing.picture);
                    if (const v8::mxl::Picture* picture = document.pictureAt(drawing.picture)) {
                        line += picture->ref.empty() ? u" (встроенная)" : u" (ссылка)";
                    }
                    line += drawing.pictureSize == 0 ? u", реальный размер" : u", растянуть";
                }
                output->line(line);
            }
        }
        return kOk;
    }
    if (action != "add" && action != "remove" && action != "move") {
        output->error(u"Подкоманда должна быть list, add, remove или move: " +
                      fromUtf8(action));
        return kUsage;
    }
    if (!parseArguments(rest, {"dry-run", "no-backup", "rebuild", "json", "auto-size"},
                        {"out", "kind", "range", "text", "index", "format", "picture",
                         "picture-size"},
                        &parsed, &error)) {
        output->error(error);
        return kUsage;
    }
    if (!parsed.positional.empty()) {
        output->error(u"Использование: v8tool mxl drawing <файл.mxl> add --kind "
                      u"rectangle|text|line --range A1:C3 [--text \"…\"] [--format N] | "
                      u"remove --index N | move --index N --range A1:C3");
        return kUsage;
    }
    EditOptions options;
    if (!readEditOptions(parsed, &options, &error)) {
        output->error(error);
        return kUsage;
    }
    // Номер рисунка в командной строке 1-based.
    int index = 0;
    if (const std::optional<std::string> value = parsed.get("index"); value.has_value()) {
        try {
            index = std::stoi(*value);
        } catch (...) {
            output->error(u"Номер рисунка должен быть числом: " + fromUtf8(*value));
            return kUsage;
        }
    }
    if (action != "add" && index <= 0) {
        output->error(u"Не задан номер рисунка (--index N)");
        return kUsage;
    }
    Loaded loaded;
    if (!loadSession(file, &loaded, &error)) {
        output->error(error);
        return kFailure;
    }
    const v8::mxl::Document& document = loaded.session.document();
    if (action == "remove") {
        if (!loaded.session.removeDrawing(index - 1, &error)) {
            output->error(error);
            return kFailure;
        }
        return finishEdit(output, loaded, options, u"Рисунок удалён");
    }

    // add и move: границы из --range.
    const std::optional<std::string> rangeText = parsed.get("range");
    if (!rangeText.has_value()) {
        output->error(u"Не заданы границы рисунка (--range A1:C3)");
        return kUsage;
    }
    v8::mxl::CellAddress from;
    v8::mxl::CellAddress to;
    if (!parseRange(*rangeText, &from, &to)) {
        output->error(u"Диапазон не разобран (--range A1:C3): " + fromUtf8(*rangeText));
        return kUsage;
    }
    v8::mxl::Drawing drawing;
    if (action == "add") {
        if (parsed.has("picture")) {
            drawing.kind = v8::mxl::DrawingKind::Picture;
        } else {
            const std::optional<std::string> kindText = parsed.get("kind");
            if (!kindText.has_value() || !drawingKindFromText(*kindText, &drawing.kind)) {
                output->error(u"Не задан вид рисунка (--kind rectangle|text|line|picture "
                              u"или --picture <файл>)");
                return kUsage;
            }
        }
    } else {
        if (index > static_cast<int>(document.drawings.size())) {
            output->error(u"Рисунка с таким номером нет: " + numberText(index));
            return kFailure;
        }
        drawing = document.drawings[static_cast<std::size_t>(index - 1)];
    }
    // Границы — по диапазону: конец стоит на границе за ним со смещением 0.
    // У линии одиночная строка/колонка даёт горизонтальную/вертикальную линию.
    v8::mxl::Drawing placed = v8::mxl::drawingForRange(drawing.kind, from, to);
    drawing.colStart = placed.colStart;
    drawing.rowStart = placed.rowStart;
    drawing.colEnd = placed.colEnd;
    drawing.rowEnd = placed.rowEnd;
    drawing.offsetLeft = 0;
    drawing.offsetTop = 0;
    drawing.offsetRight = 0;
    drawing.offsetBottom = 0;
    if (const std::optional<std::string> value = parsed.get("text"); value.has_value()) {
        drawing.text = fromUtf8(*value);
        if (drawing.kind == v8::mxl::DrawingKind::Line ||
            drawing.kind == v8::mxl::DrawingKind::Rectangle) {
            drawing.kind = v8::mxl::DrawingKind::Text;
        }
    }
    if (const std::optional<std::string> value = parsed.get("format"); value.has_value()) {
        try {
            drawing.format = std::stoi(*value);
        } catch (...) {
            output->error(u"Формат должен быть числом: " + fromUtf8(*value));
            return kUsage;
        }
    }
    if (parsed.has("auto-size")) {
        drawing.autoSize = true;
    }
    if (action == "add" && parsed.has("picture")) {
        std::vector<std::uint8_t> pictureBytes;
        if (!readFileBytes(pathFromUtf8(*parsed.get("picture")), &pictureBytes, &error)) {
            output->error(error);
            return kFailure;
        }
        const int pictureIndex = loaded.session.addPicture(std::move(pictureBytes), &error);
        if (pictureIndex <= 0) {
            output->error(error);
            return kFailure;
        }
        drawing.kind = v8::mxl::DrawingKind::Picture;
        drawing.picture = pictureIndex;
        drawing.pictureSize = 1; // по умолчанию растянуть по выделению
        if (const std::optional<std::string> size = parsed.get("picture-size");
            size.has_value()) {
            if (*size == "real" || *size == "реальный") {
                drawing.pictureSize = 0;
            } else if (*size == "stretch" || *size == "растянуть") {
                drawing.pictureSize = 1;
            } else {
                output->error(u"Способ вписывания: real|stretch, а не " + fromUtf8(*size));
                return kUsage;
            }
        }
    }
    if (action == "add") {
        if (!loaded.session.addDrawing(drawing, &error)) {
            output->error(error);
            return kFailure;
        }
        return finishEdit(output, loaded, options,
                          std::u16string(u"Рисунок добавлен: ") + drawingKindName(drawing.kind));
    }
    if (!loaded.session.setDrawing(index - 1, drawing, &error)) {
        output->error(error);
        return kFailure;
    }
    return finishEdit(output, loaded, options, u"Рисунок изменён");
}

void printUsage(MxlOutput* output) {
    output->line(u"Использование:");
    output->line(u"  v8tool mxl summary <файл.mxl> [--json]");
    output->line(u"  v8tool mxl new <файл.mxl> [--rows N] [--cols M] [--force]");
    output->line(u"  v8tool mxl set <файл.mxl> --cell A1 [--text \"…\"] "
                 u"[--fill text|parameter|template] [--parameter Имя] [--details \"…\"]");
    output->line(u"  v8tool mxl format <файл.mxl> --range A1:C3 [--font Arial] [--size 10] "
                 u"[--bold] [--italic] [--underline] [--text-color #RRGGBB]");
    output->line(u"                                [--fill-color #RRGGBB] [--pattern 0..17|none] "
                 u"[--align left|center|right|justify] [--valign top|center|bottom]");
    output->line(u"                                [--wrap auto|clip|fill|wrap] "
                 u"[--rotate 0|90|180|270] [--border none|all|outer|inner|left|right|top|bottom]");
    output->line(u"                                [--border-style solid|dot|dash|double] "
                 u"[--border-thickness N] [--border-color #RRGGBB]");
    output->line(u"                                [--number \"ЧЦ=15; ЧДЦ=2\"|none] "
                 u"[--mark-negatives|--no-mark-negatives]");
    output->line(u"  v8tool mxl merge <файл.mxl> --range A1:C1");
    output->line(u"  v8tool mxl unmerge <файл.mxl> --cell A1");
    output->line(u"  v8tool mxl size <файл.mxl> [--row 3 --height 15] [--col 2 --width 20] "
                 u"[--auto]");
    output->line(u"  v8tool mxl rows <файл.mxl> add --before N [--count N] | remove --first N "
                 u"[--count N]");
    output->line(u"  v8tool mxl cols <файл.mxl> add --before C [--count N] | remove --first C "
                 u"[--count N]");
    output->line(u"  v8tool mxl area <файл.mxl> list | add --name Имя "
                 u"[--rows 1:3|--cols A:C|--range A1:C3] | remove --name Имя");
    output->line(u"  v8tool mxl break <файл.mxl> list [--json] | add --row N | --col C | "
                 u"remove --row N | --col C | clear");
    output->line(u"  v8tool mxl group <файл.mxl> list [--json] | add --rows 1:3|--cols A:C "
                 u"[--title «…»] [--collapsed] | remove --index N [--columns] | "
                 u"expand --index N [--columns] | collapse --index N [--columns]");
    output->line(u"  v8tool mxl drawing <файл.mxl> list [--json] | add --kind "
                 u"rectangle|text|line --range A1:C3 [--text \"…\"] [--format N] [--auto-size] | "
                 u"add --picture <картинка.png> --range A1:C3 [--picture-size real|stretch] | "
                 u"remove --index N | move --index N --range A1:C3");
    output->line(u"  v8tool mxl print <файл.mxl> [--page A4] [--landscape|--portrait] "
                 u"[--scale 80] [--margins 10,10,10,10] [--header 10] [--footer 10]");
    output->line(u"  v8tool mxl save <файл.mxl> [--out <файл>] [--rebuild]");
    output->line(u"  v8tool mxl verify <файл.mxl> [--original <эталон.mxl>] [--json]");
    output->line(u"  v8tool mxl diff <наш.mxl> <эталон.mxl> [--json]");
    output->line(u"  v8tool mxl <файл.mxl>               сводка (то же, что summary)");
    output->line(u"Правка пишет файл на место, с копией <файл>.bak-ГГГГММДД-ЧЧММСС; "
                 u"--out <файл> уводит результат, --dry-run ничего не пишет.");
}

} // namespace

int runMxlCommand(const std::vector<std::string>& args, MxlOutput* output) {
    if (output == nullptr) {
        return kUsage;
    }
    if (args.size() < 3) {
        printUsage(output);
        return kUsage;
    }
    const std::string& subcommand = args[2];
    const std::vector<std::string> rest(args.begin() + 3, args.end());
    if (subcommand == "summary") {
        return runSummary(rest, output);
    }
    if (subcommand == "new") {
        return runNew(rest, output);
    }
    if (subcommand == "set") {
        return runSet(rest, output);
    }
    if (subcommand == "format") {
        return runFormat(rest, output);
    }
    if (subcommand == "merge") {
        return runMerge(rest, output);
    }
    if (subcommand == "unmerge") {
        return runUnmerge(rest, output);
    }
    if (subcommand == "size") {
        return runSize(rest, output);
    }
    if (subcommand == "rows") {
        return runRowsOrColumns(true, rest, output);
    }
    if (subcommand == "cols") {
        return runRowsOrColumns(false, rest, output);
    }
    if (subcommand == "area") {
        return runArea(rest, output);
    }
    if (subcommand == "break") {
        return runBreak(rest, output);
    }
    if (subcommand == "group") {
        return runGroup(rest, output);
    }
    if (subcommand == "drawing") {
        return runDrawing(rest, output);
    }
    if (subcommand == "print") {
        return runPrint(rest, output);
    }
    if (subcommand == "save") {
        return runSave(rest, output);
    }
    if (subcommand == "verify") {
        return runVerify(rest, output);
    }
    if (subcommand == "diff") {
        return runDiff(rest, output);
    }
    if (subcommand == "help" || subcommand == "--help" || subcommand == "-h") {
        printUsage(output);
        return kOk;
    }
    // `v8tool mxl <файл.mxl>` — сводка: так команда ведёт себя с P3.
    return runSummary(std::vector<std::string>{subcommand}, output);
}

} // namespace v8::cli
