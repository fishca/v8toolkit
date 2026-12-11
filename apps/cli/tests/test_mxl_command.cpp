// Команда `v8tool mxl`: сборка и правка макета скриптом (P4).
//
// Тесты идут через тот же `runMxlCommand`, что и CLI: проверяется разбор
// аргументов, правка модели, запись файла, резервные копии, коды возврата и
// машинный вывод.

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "mxl_command.h"
#include "mxl_test_data.h"
#include "test_framework.h"
#include "v8/mxl/mxl_document.h"
#include "v8/mxl/mxl_edit.h"
#include "v8/mxl/mxl_reader.h"
#include "v8/mxl/mxl_validate.h"

namespace {

namespace fs = std::filesystem;
using v8::mxl::CellAddress;
using v8::mxl::CellFill;
using v8::mxl::Document;

// Приёмник вывода: строки и ошибки копятся в векторах.
class Buffer final : public v8::cli::MxlOutput {
public:
    void line(std::u16string_view text) override {
        lines.emplace_back(text);
    }
    void error(std::u16string_view text) override {
        errors.emplace_back(text);
    }
    bool hasLine(std::u16string_view part) const {
        return std::any_of(lines.begin(), lines.end(), [part](const std::u16string& line) {
            return line.find(part) != std::u16string::npos;
        });
    }
    std::vector<std::u16string> lines;
    std::vector<std::u16string> errors;
};

std::string utf8(const fs::path& path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

fs::path fromUtf8(std::string_view text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

class TempDir {
public:
    TempDir() {
        static int counter = 0;
        directory_ = fs::temp_directory_path() /
                     ("v8toolkit-cli-" + std::to_string(++counter) + "-" +
                      std::to_string(
                          std::chrono::steady_clock::now().time_since_epoch().count()));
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
    // Имя первой резервной копии макета; пусто — копий нет.
    std::string backupName(std::string_view name) const {
        std::error_code code;
        for (const fs::directory_entry& entry : fs::directory_iterator(directory_, code)) {
            const std::string candidate = utf8(entry.path().filename());
            if (candidate.rfind(name, 0) == 0 && candidate.find(".bak-") != std::string::npos) {
                return candidate;
            }
        }
        return {};
    }

private:
    fs::path directory_;
};

int run(const std::vector<std::string>& tail, Buffer* output) {
    std::vector<std::string> args = {"v8tool", "mxl"};
    args.insert(args.end(), tail.begin(), tail.end());
    return v8::cli::runMxlCommand(args, output);
}

std::vector<std::uint8_t> readBytes(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(stream)),
                                     std::istreambuf_iterator<char>());
}

bool loadModel(const fs::path& path, Document* document) {
    const std::vector<std::uint8_t> bytes = readBytes(path);
    if (bytes.empty()) {
        return false;
    }
    return v8::mxl::parseBytes(bytes, document, nullptr);
}

int createGrid(const fs::path& path, int rows, int columns, Buffer* output) {
    return run({"new", utf8(path), "--rows", std::to_string(rows), "--cols",
                std::to_string(columns)},
               output);
}

const v8::mxl::Cell* cellAt(const Document& document, int row, int column) {
    return document.cellAt(row, column);
}

const v8::mxl::CellFormat* formatOfCell(const Document& document, int row, int column) {
    const v8::mxl::Cell* cell = document.cellAt(row, column);
    return cell != nullptr ? document.formatAt(cell->format) : nullptr;
}

} // namespace

// ---- new ------------------------------------------------------------------

V8_TEST(cli_mxl_new_builds_platform_empty_template) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("макет.mxl");
    CHECK_EQ(run({"new", utf8(path)}, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.rowCount(), 0);
    CHECK_EQ(document.maxColumn() + 1, 0);
    const std::vector<std::uint8_t> bytes = readBytes(path);

    std::ifstream fixture(V8_CLI_TEST_FIXTURES "/mxl/empty-platform.mxl", std::ios::binary);
    const std::vector<std::uint8_t> platform((std::istreambuf_iterator<char>(fixture)),
                                             std::istreambuf_iterator<char>());
    CHECK(!platform.empty());
    CHECK(bytes == platform);
}

V8_TEST(cli_mxl_new_rows_and_columns) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 3, 4, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.rowCount(), 3);
    CHECK_EQ(document.maxColumn() + 1, 4);
    CHECK_EQ(document.defaultGroup.columns.size(), 4u);
}

V8_TEST(cli_mxl_new_refuses_existing_file_without_force) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    Buffer second;
    CHECK_EQ(createGrid(path, 2, 2, &second), 1);
    CHECK(!second.errors.empty());
    Buffer forced;
    CHECK_EQ(run({"new", utf8(path), "--rows", "2", "--cols", "2", "--force"}, &forced), 0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.rowCount(), 2);
}

// ---- set ------------------------------------------------------------------

V8_TEST(cli_mxl_set_text_in_place_with_backup) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 2, &output), 0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--text", "Итого"}, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    const v8::mxl::Cell* cell = cellAt(document, 0, 0);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->text, u"Итого");
    CHECK_EQ(cell->fill, CellFill::Text);
    CHECK(!directory.backupName("grid.mxl").empty());
}

V8_TEST(cli_mxl_set_parameter_and_details) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 2, &output), 0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "B2", "--fill", "parameter", "--parameter",
                  "СуммаБезНДС18", "--details", "Расшифровка"},
                 &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    const v8::mxl::Cell* cell = cellAt(document, 1, 1);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->fill, CellFill::Parameter);
    CHECK_EQ(cell->text, u"СуммаБезНДС18");
    CHECK(cell->language.empty());
    CHECK_EQ(cell->details, u"Расшифровка");
}

V8_TEST(cli_mxl_set_template_requires_brackets) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    Buffer failed;
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--fill", "template", "--text",
                  "без параметра"},
                 &failed),
             2);
    Document document;
    CHECK(loadModel(path, &document));
    const v8::mxl::Cell* cell = cellAt(document, 0, 0);
    CHECK(cell == nullptr || cell->text.empty());
}

V8_TEST(cli_mxl_set_template_fill) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--fill", "template", "--text",
                  "Покупатель: [НазваниеОрганизации]"},
                 &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    const v8::mxl::Cell* cell = cellAt(document, 0, 0);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->fill, CellFill::Template);
    CHECK_EQ(cell->language, u"ru");
}

V8_TEST(cli_mxl_set_out_keeps_original) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    const std::vector<std::uint8_t> before = readBytes(path);
    const fs::path copy = directory.file("copy.mxl");
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--text", "Текст", "--out", utf8(copy)},
                 &output),
             0);
    CHECK_EQ(readBytes(path), before);
    Document document;
    CHECK(loadModel(copy, &document));
    CHECK_EQ(cellAt(document, 0, 0)->text, u"Текст");
}

V8_TEST(cli_mxl_set_dry_run_writes_nothing) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    const std::vector<std::uint8_t> before = readBytes(path);
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--text", "Текст", "--dry-run"},
                 &output),
             0);
    CHECK_EQ(readBytes(path), before);
    CHECK(directory.backupName("grid.mxl").empty());
}

V8_TEST(cli_mxl_set_bad_cell_is_usage_error) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    Buffer failed;
    CHECK_EQ(run({"set", utf8(path), "--cell", "1A", "--text", "Текст"}, &failed), 2);
    CHECK(!failed.errors.empty());
}

// ---- format ---------------------------------------------------------------

V8_TEST(cli_mxl_format_font_size_and_bold) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 2, &output), 0);
    CHECK_EQ(run({"format", utf8(path), "--range", "A1:B2", "--font", "Arial", "--size", "12",
                  "--bold", "--italic"},
                 &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.fonts.size(), 1u);
    const v8::mxl::FontSpec& font = document.fonts.front();
    CHECK_EQ(font.family, u"Arial");
    CHECK_EQ(font.sizeTenthPt, 120);
    CHECK(font.bold);
    CHECK(font.italic);
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            const v8::mxl::CellFormat* format = formatOfCell(document, row, column);
            CHECK(format != nullptr);
            CHECK_EQ(format->font, 0);
        }
    }
}

V8_TEST(cli_mxl_format_colors_alignment_and_wrap) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    CHECK_EQ(run({"format", utf8(path), "--range", "A1", "--text-color", "#FF0000",
                  "--fill-color", "#00FF00", "--align", "center", "--valign", "bottom",
                  "--wrap", "wrap", "--rotate", "90", "--pattern", "3"},
                 &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    const v8::mxl::CellFormat* format = formatOfCell(document, 0, 0);
    CHECK(format != nullptr);
    CHECK(format->textColor >= 0);
    CHECK(format->bgColor >= 0);
    std::uint32_t rgb = 0;
    CHECK(document.colorAt(format->textColor, &rgb));
    CHECK_EQ(rgb & 0xFFFFFFu, 0x0000FFu); // #FF0000 в COLORREF: R в младшем байте
    CHECK_EQ(format->hAlign, 6);
    CHECK_EQ(format->vAlign, 8);
    CHECK_EQ(format->textControl, 3);
    CHECK_EQ(format->orientation, 900);
    CHECK_EQ(format->pattern, 3);
}

V8_TEST(cli_mxl_format_border_all) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 2, &output), 0);
    CHECK_EQ(run({"format", utf8(path), "--range", "A1:B2", "--border", "all",
                  "--border-style", "dot"},
                 &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.lines.size(), 1u);
    CHECK_EQ(document.lines.front().kind, 2);
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 2; ++column) {
            const v8::mxl::CellFormat* format = formatOfCell(document, row, column);
            CHECK(format != nullptr);
            CHECK_EQ(format->borderLeft, 0);
            CHECK_EQ(format->borderTop, 0);
            CHECK_EQ(format->borderRight, 0);
            CHECK_EQ(format->borderBottom, 0);
        }
    }
}

V8_TEST(cli_mxl_format_border_outer_and_inner) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 2, &output), 0);
    CHECK_EQ(run({"format", utf8(path), "--range", "A1:B2", "--border", "outer"}, &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    const v8::mxl::CellFormat* topLeft = formatOfCell(document, 0, 0);
    const v8::mxl::CellFormat* topRight = formatOfCell(document, 0, 1);
    const v8::mxl::CellFormat* bottomLeft = formatOfCell(document, 1, 0);
    CHECK(topLeft != nullptr && topRight != nullptr && bottomLeft != nullptr);
    CHECK_EQ(topLeft->borderLeft, 0);
    CHECK_EQ(topLeft->borderTop, 0);
    CHECK_EQ(topLeft->borderRight, -1);
    CHECK_EQ(topLeft->borderBottom, -1);
    CHECK_EQ(topRight->borderRight, 0);
    CHECK_EQ(bottomLeft->borderBottom, 0);

    Buffer second;
    CHECK_EQ(run({"format", utf8(path), "--range", "A1:B2", "--border", "inner"}, &second), 0);
    Document inner;
    CHECK(loadModel(path, &inner));
    const v8::mxl::CellFormat* innerTopLeft = formatOfCell(inner, 0, 0);
    CHECK(innerTopLeft != nullptr);
    CHECK_EQ(innerTopLeft->borderLeft, 0);
    CHECK_EQ(innerTopLeft->borderTop, 0);
    CHECK_EQ(innerTopLeft->borderRight, 0);
    CHECK_EQ(innerTopLeft->borderBottom, 0);
}

V8_TEST(cli_mxl_format_number_creates_data_format) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    CHECK_EQ(run({"format", utf8(path), "--range", "A1", "--number", "ЧЦ=15; ЧДЦ=2",
                  "--mark-negatives"},
                 &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.dataFormats.size(), 1u);
    CHECK_EQ(document.dataFormats.front().pattern, u"ЧЦ=15; ЧДЦ=2");
    const v8::mxl::CellFormat* format = formatOfCell(document, 0, 0);
    CHECK(format != nullptr);
    CHECK_EQ(format->numberFormat, 0);
    CHECK(format->markNegatives);
    CHECK(format->hasRawBit(24));
}

V8_TEST(cli_mxl_format_number_none_clears) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    CHECK_EQ(run({"format", utf8(path), "--range", "A1", "--number", "ЧЦ=15"}, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.dataFormats.size(), 1u);
    Buffer second;
    CHECK_EQ(run({"format", utf8(path), "--range", "A1", "--number", "none"}, &second), 0);
    Document cleared;
    CHECK(loadModel(path, &cleared));
    const v8::mxl::Cell* cell = cellAt(cleared, 0, 0);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->format, 0);
}

V8_TEST(cli_mxl_format_preserves_unknown_bits_of_other_formats) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("measured.mxl");
    {
        const std::vector<std::uint8_t> bytes = mxl_test::measuredMxl();
        std::ofstream stream(path, std::ios::binary);
        stream.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<std::streamsize>(bytes.size()));
    }
    Document before;
    CHECK(loadModel(path, &before));
    CHECK(!before.formats.empty());
    std::vector<std::uint32_t> masks;
    for (const v8::mxl::CellFormat& format : before.formats) {
        masks.push_back(format.rawFlags);
    }

    // Правка A2 добавляет формат; таблица форматов только дополняется, поэтому
    // прежние записи обязаны остаться теми же — вместе с незнакомыми битами.
    CHECK_EQ(run({"format", utf8(path), "--range", "A2", "--bold"}, &output), 0);
    Document after;
    CHECK(loadModel(path, &after));
    CHECK(after.formats.size() >= masks.size());
    for (std::size_t i = 0; i < masks.size(); ++i) {
        CHECK_EQ(after.formats[i].rawFlags, masks[i]);
    }
}

// ---- merge/unmerge --------------------------------------------------------

V8_TEST(cli_mxl_merge_and_unmerge) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 3, &output), 0);
    CHECK_EQ(run({"merge", utf8(path), "--range", "A1:C1"}, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.merges.size(), 1u);
    CHECK_EQ(document.merges.front().left, 0);
    CHECK_EQ(document.merges.front().right, 2);
    CHECK_EQ(document.merges.front().top, 0);
    CHECK_EQ(document.merges.front().bottom, 0);
    CHECK_EQ(run({"unmerge", utf8(path), "--cell", "B1"}, &output), 0);
    Document cleared;
    CHECK(loadModel(path, &cleared));
    CHECK(cleared.merges.empty());
}

V8_TEST(cli_mxl_merge_intersection_is_error) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 3, 3, &output), 0);
    CHECK_EQ(run({"merge", utf8(path), "--range", "A1:B2"}, &output), 0);
    Buffer failed;
    CHECK_EQ(run({"merge", utf8(path), "--range", "B2:C3"}, &failed), 1);
    CHECK(!failed.errors.empty());
}

// ---- size -----------------------------------------------------------------

V8_TEST(cli_mxl_size_row_and_column) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 2, &output), 0);
    CHECK_EQ(run({"size", utf8(path), "--row", "2", "--height", "15", "--col", "B",
                  "--width", "20"},
                 &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    const v8::mxl::Row& row = document.rows[1];
    CHECK_EQ(row.format, 1);
    const v8::mxl::CellFormat* rowFormat = document.formatAt(row.format);
    CHECK(rowFormat != nullptr);
    CHECK_EQ(rowFormat->height, 15);
    bool foundWidth = false;
    for (const auto& column : document.defaultGroup.columns) {
        if (column.first != 1) {
            continue;
        }
        const v8::mxl::CellFormat* columnFormat = document.formatAt(column.second);
        if (columnFormat != nullptr && columnFormat->width == 20) {
            foundWidth = true;
        }
    }
    CHECK(foundWidth);
}

V8_TEST(cli_mxl_size_auto_resets) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    CHECK_EQ(run({"size", utf8(path), "--row", "1", "--height", "40"}, &output), 0);
    CHECK_EQ(run({"size", utf8(path), "--row", "1", "--auto"}, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    const v8::mxl::CellFormat* rowFormat = document.formatAt(document.rows[0].format);
    CHECK(rowFormat != nullptr);
    CHECK_EQ(rowFormat->height, 0);
}

// ---- rows / cols ----------------------------------------------------------

V8_TEST(cli_mxl_rows_add_and_remove) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 1, &output), 0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "A2", "--text", "Вторая"}, &output), 0);
    CHECK_EQ(run({"rows", utf8(path), "add", "--before", "2", "--count", "2"}, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.rowCount(), 4);
    const v8::mxl::Cell* moved = cellAt(document, 3, 0);
    CHECK(moved != nullptr);
    CHECK_EQ(moved->text, u"Вторая");
    CHECK_EQ(run({"rows", utf8(path), "remove", "--first", "1", "--count", "2"}, &output), 0);
    Document removed;
    CHECK(loadModel(path, &removed));
    CHECK_EQ(removed.rowCount(), 2);
    CHECK_EQ(cellAt(removed, 1, 0)->text, u"Вторая");
}

V8_TEST(cli_mxl_cols_add_and_remove) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 2, &output), 0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "B1", "--text", "Правая"}, &output), 0);
    CHECK_EQ(run({"cols", utf8(path), "add", "--before", "B"}, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.maxColumn() + 1, 3);
    const v8::mxl::Cell* moved = cellAt(document, 0, 2);
    CHECK(moved != nullptr);
    CHECK_EQ(moved->text, u"Правая");
    CHECK_EQ(run({"cols", utf8(path), "remove", "--first", "A"}, &output), 0);
    Document removed;
    CHECK(loadModel(path, &removed));
    const v8::mxl::Cell* afterRemove = cellAt(removed, 0, 1);
    CHECK(afterRemove != nullptr);
    CHECK_EQ(afterRemove->text, u"Правая");
}

// ---- area -----------------------------------------------------------------

V8_TEST(cli_mxl_area_add_list_remove) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 3, 3, &output), 0);
    CHECK_EQ(run({"area", utf8(path), "add", "--name", "Шапка", "--rows", "1:2"}, &output),
             0);
    CHECK_EQ(run({"area", utf8(path), "add", "--name", "Итоги", "--range", "A3:C3"}, &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.namedAreas.size(), 2u);
    CHECK_EQ(document.namedAreas[0].name, u"Шапка");
    CHECK_EQ(document.namedAreas[0].type, v8::mxl::NamedArea::Type::Rows);
    CHECK_EQ(document.namedAreas[1].name, u"Итоги");
    CHECK_EQ(document.namedAreas[1].left, 0);
    CHECK_EQ(document.namedAreas[1].right, 2);
    CHECK(!document.namedAreas[0].guid.empty());

    Buffer list;
    CHECK_EQ(run({"area", utf8(path), "list"}, &list), 0);
    CHECK(list.hasLine(u"Шапка"));
    CHECK_EQ(run({"area", utf8(path), "remove", "--name", "Шапка"}, &output), 0);
    Document removed;
    CHECK(loadModel(path, &removed));
    CHECK_EQ(removed.namedAreas.size(), 1u);
}

V8_TEST(cli_mxl_area_duplicate_is_error) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    CHECK_EQ(run({"area", utf8(path), "add", "--name", "Область", "--rows", "1:1"}, &output),
             0);
    Buffer failed;
    CHECK_EQ(run({"area", utf8(path), "add", "--name", "Область", "--rows", "1:1"}, &failed),
             1);
    CHECK(!failed.errors.empty());
}

// ---- print ----------------------------------------------------------------

V8_TEST(cli_mxl_print_settings) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    CHECK_EQ(run({"print", utf8(path), "--page", "a4", "--landscape", "--scale", "80",
                  "--margins", "10,20,10.5,20", "--header", "5", "--footer", "6"},
                 &output),
             0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK(document.printSettings.valid);
    CHECK_EQ(document.printSettings.pageSize, u"A4");
    CHECK_EQ(document.printSettings.orientation, 2);
    CHECK_EQ(document.printSettings.scale, 80);
    CHECK(document.printSettings.topMarginMm == 20.0);
    CHECK(document.printSettings.rightMarginMm == 10.5);
    CHECK(document.printSettings.headerMm == 5.0);
    CHECK_EQ(document.printSettings.footerMm, 6.0);
}

V8_TEST(cli_mxl_print_bad_scale_is_usage_error) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    Buffer failed;
    CHECK_EQ(run({"print", utf8(path), "--scale", "0"}, &failed), 2);
}

// ---- verify / diff --------------------------------------------------------

V8_TEST(cli_mxl_verify_clean_and_original) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 3, 3, &output), 0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--text", "Итого"}, &output), 0);
    CHECK_EQ(run({"merge", utf8(path), "--range", "A1:C1"}, &output), 0);
    Buffer verify;
    CHECK_EQ(run({"verify", utf8(path)}, &verify), 0);
    CHECK(verify.hasLine(u"Проверка пройдена"));

    const fs::path copy = directory.file("copy.mxl");
    std::filesystem::copy_file(path, copy);
    Buffer withOriginal;
    CHECK_EQ(run({"verify", utf8(path), "--original", utf8(copy)}, &withOriginal), 0);
    CHECK(withOriginal.hasLine(u"модели совпадают"));
    CHECK(withOriginal.hasLine(u"байты совпадают"));
}

V8_TEST(cli_mxl_verify_detects_modified_original) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 2, &output), 0);
    const fs::path copy = directory.file("copy.mxl");
    std::filesystem::copy_file(path, copy);
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--text", "Правка"}, &output), 0);
    Buffer verify;
    CHECK_EQ(run({"verify", utf8(path), "--original", utf8(copy)}, &verify), 1);
    CHECK(verify.hasLine(u"модели различаются"));
}

V8_TEST(cli_mxl_diff_equal_and_different) {
    TempDir directory;
    Buffer output;
    const fs::path left = directory.file("left.mxl");
    const fs::path right = directory.file("right.mxl");
    CHECK_EQ(createGrid(left, 2, 2, &output), 0);
    std::filesystem::copy_file(left, right);
    Buffer equal;
    CHECK_EQ(run({"diff", utf8(left), utf8(right)}, &equal), 0);
    CHECK(equal.hasLine(u"Различий нет"));

    CHECK_EQ(run({"set", utf8(right), "--cell", "B2", "--text", "Другое"}, &output), 0);
    Buffer different;
    CHECK_EQ(run({"diff", utf8(left), utf8(right), "--json"}, &different), 1);
    CHECK(!different.lines.empty());
    CHECK(different.lines.front().find(u"\"equal\":false") != std::u16string::npos);
}

// ---- summary / json -------------------------------------------------------

V8_TEST(cli_mxl_summary_json) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 2, 3, &output), 0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--text", "Шапка"}, &output), 0);
    Buffer summary;
    CHECK_EQ(run({"summary", utf8(path), "--json"}, &summary), 0);
    CHECK_EQ(summary.lines.size(), 1u);
    const std::u16string& json = summary.lines.front();
    CHECK(json.find(u"\"rows\":2") != std::u16string::npos);
    CHECK(json.find(u"\"columns\":3") != std::u16string::npos);
    CHECK(json.find(u"\"cells\":1") != std::u16string::npos);
    CHECK(json.find(u"\"areas\":[]") != std::u16string::npos);
}

V8_TEST(cli_mxl_bare_path_prints_summary) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    Buffer summary;
    CHECK_EQ(run({utf8(path)}, &summary), 0);
    CHECK(summary.hasLine(u"Формат:   MXL"));
    CHECK(summary.hasLine(u"Проверка:"));
}

V8_TEST(cli_mxl_unknown_option_is_usage_error) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("grid.mxl");
    CHECK_EQ(createGrid(path, 1, 1, &output), 0);
    Buffer failed;
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--text", "x", "--nope"}, &failed), 2);
    CHECK(!failed.errors.empty());
}

V8_TEST(cli_mxl_help) {
    Buffer output;
    CHECK_EQ(run({"help"}, &output), 0);
    CHECK(output.hasLine(u"v8tool mxl summary"));
    CHECK(output.hasLine(u"--dry-run"));
}

// ---- сценарий целиком -----------------------------------------------------

V8_TEST(cli_mxl_scenario_new_set_format_merge_area_save_verify) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("печать.mxl");
    // new
    CHECK_EQ(run({"new", utf8(path), "--rows", "4", "--cols", "3"}, &output), 0);
    // set: шапка, параметры, строка итога
    CHECK_EQ(run({"set", utf8(path), "--cell", "A1", "--text", "Счёт на оплату"}, &output),
             0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "A2", "--text", "Дата"}, &output), 0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "B2", "--fill", "parameter", "--parameter",
                  "Дата"},
                 &output),
             0);
    CHECK_EQ(run({"set", utf8(path), "--cell", "C4", "--fill", "template", "--text",
                  "Итого: [Сумма]"},
                 &output),
             0);
    // format: заголовок и рамки
    CHECK_EQ(run({"format", utf8(path), "--range", "A1:C1", "--bold", "--size", "12",
                  "--align", "center", "--border", "outer"},
                 &output),
             0);
    // merge заголовка
    CHECK_EQ(run({"merge", utf8(path), "--range", "A1:C1"}, &output), 0);
    // area
    CHECK_EQ(run({"area", utf8(path), "add", "--name", "Шапка", "--rows", "1:2"}, &output),
             0);
    // save (перезапись с бэкапом)
    CHECK_EQ(run({"save", utf8(path)}, &output), 0);
    // verify
    Buffer verify;
    CHECK_EQ(run({"verify", utf8(path)}, &verify), 0);

    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.rowCount(), 4);
    CHECK_EQ(document.maxColumn() + 1, 3);
    CHECK_EQ(cellAt(document, 0, 0)->text, u"Счёт на оплату");
    CHECK_EQ(cellAt(document, 1, 1)->fill, CellFill::Parameter);
    CHECK_EQ(cellAt(document, 3, 2)->fill, CellFill::Template);
    CHECK_EQ(document.merges.size(), 1u);
    CHECK_EQ(document.namedAreas.size(), 1u);
    CHECK_EQ(document.namedAreas.front().name, u"Шапка");
    const v8::mxl::CellFormat* title = formatOfCell(document, 0, 0);
    CHECK(title != nullptr);
    CHECK_EQ(title->hAlign, 6);
    CHECK(title->borderLeft >= 0);
    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);
    CHECK(!v8::mxl::hasErrors(issues));
}

// ---- drawing --------------------------------------------------------------

V8_TEST(cli_mxl_drawing_add_list_remove) {
    TempDir temp;
    Buffer output;
    const fs::path path = temp.file("d.mxl");
    CHECK_EQ(createGrid(path, 4, 4, &output), 0);

    CHECK_EQ(run({"drawing", utf8(path), "add", "--kind", "rectangle", "--range", "A1:C3"},
                 &output),
             0);
    CHECK_EQ(run({"drawing", utf8(path), "add", "--kind", "text", "--range", "B2:D4",
                  "--text", "Подпись"},
                 &output),
             0);

    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.drawings.size(), 2u);
    CHECK_EQ(document.drawings.at(0).kind, v8::mxl::DrawingKind::Rectangle);
    CHECK_EQ(document.drawings.at(0).colStart, 0);
    CHECK_EQ(document.drawings.at(0).rowStart, 0);
    // Конец — граница за диапазоном: A1:C3 = начало A1, конец D4 со смещением 0.
    CHECK_EQ(document.drawings.at(0).colEnd, 3);
    CHECK_EQ(document.drawings.at(0).rowEnd, 3);
    CHECK(document.drawings.at(0).id > 0);
    // Прямоугольник без формата получает тонкую рамку: иначе он невидим.
    CHECK(document.drawings.at(0).format > 0);
    CHECK_EQ(document.drawings.at(1).kind, v8::mxl::DrawingKind::Text);
    CHECK_EQ(document.drawings.at(1).text, u"Подпись");

    Buffer list;
    CHECK_EQ(run({"drawing", utf8(path), "list"}, &list), 0);
    CHECK(list.hasLine(u"прямоугольник A1:C3"));
    CHECK(list.hasLine(u"надпись B2:D4"));

    Buffer json;
    CHECK_EQ(run({"drawing", utf8(path), "list", "--json"}, &json), 0);
    CHECK(json.hasLine(u"\"kind\":\"rectangle\""));

    CHECK_EQ(run({"drawing", utf8(path), "remove", "--index", "1"}, &output), 0);
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.drawings.size(), 1u);
    CHECK_EQ(document.drawings.at(0).kind, v8::mxl::DrawingKind::Text);
    CHECK(!temp.backupName("d.mxl").empty());
}

V8_TEST(cli_mxl_drawing_add_picture) {
    // Картинка из файла: байты встраиваются в таблицу, рисунок ссылается на
    // неё, способ вписывания задаётся флагом.
    TempDir temp;
    Buffer output;
    const fs::path path = temp.file("picture.mxl");
    CHECK_EQ(createGrid(path, 2, 3, &output), 0);

    const std::vector<std::uint8_t> png = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    const fs::path image = temp.file("image.png");
    {
        std::ofstream stream(image, std::ios::binary);
        CHECK(static_cast<bool>(stream));
        stream.write(reinterpret_cast<const char*>(png.data()),
                     static_cast<std::streamsize>(png.size()));
    }

    CHECK_EQ(run({"drawing", utf8(path), "add", "--picture", utf8(image), "--range", "B2:C3",
                  "--picture-size", "real"},
                 &output),
             0);

    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.pictures.size(), 1u);
    CHECK(document.pictures.at(0).data == png);
    CHECK_EQ(document.drawings.size(), 1u);
    CHECK_EQ(document.drawings.at(0).kind, v8::mxl::DrawingKind::Picture);
    CHECK_EQ(document.drawings.at(0).picture, 1);
    CHECK_EQ(document.drawings.at(0).pictureSize, 0); // реальный размер

    Buffer list;
    CHECK_EQ(run({"drawing", utf8(path), "list"}, &list), 0);
    CHECK(list.hasLine(u"картинка B2:C3"));
    CHECK(list.hasLine(u"картинка 1"));

    // Неизвестный способ вписывания — ошибка аргументов, файл не меняется.
    Buffer bad;
    CHECK_EQ(run({"drawing", utf8(path), "add", "--picture", utf8(image), "--range", "A1",
                  "--picture-size", "tile"},
                 &bad),
             2);
}

V8_TEST(cli_mxl_drawing_move_and_verify) {
    TempDir temp;
    Buffer output;
    const fs::path path = temp.file("m.mxl");
    CHECK_EQ(createGrid(path, 5, 5, &output), 0);
    CHECK_EQ(run({"drawing", utf8(path), "add", "--kind", "line", "--range", "A1:E1"}, &output),
             0);
    CHECK_EQ(run({"drawing", utf8(path), "move", "--index", "1", "--range", "B3:D4"}, &output),
             0);

    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.drawings.size(), 1u);
    CHECK_EQ(document.drawings.at(0).colStart, 1);
    CHECK_EQ(document.drawings.at(0).rowStart, 2);
    CHECK_EQ(document.drawings.at(0).colEnd, 4);
    CHECK_EQ(document.drawings.at(0).rowEnd, 4);

    Buffer verify;
    CHECK_EQ(run({"verify", utf8(path)}, &verify), 0);
    CHECK(verify.hasLine(u"Проверка пройдена"));
}

V8_TEST(cli_mxl_drawing_requires_kind_and_range) {
    TempDir temp;
    Buffer output;
    const fs::path path = temp.file("r.mxl");
    CHECK_EQ(createGrid(path, 3, 3, &output), 0);
    CHECK_EQ(run({"drawing", utf8(path), "add", "--range", "A1:B2"}, &output),
             2);
    CHECK_EQ(run({"drawing", utf8(path), "add", "--kind", "rectangle"}, &output),
             2);
    CHECK_EQ(run({"drawing", utf8(path), "add", "--kind", "oval", "--range", "A1:B2"}, &output),
             2);
    CHECK_EQ(run({"drawing", utf8(path), "remove", "--index", "7"}, &output),
             1);
    // Надписи без текста не бывает.
    CHECK_EQ(run({"drawing", utf8(path), "add", "--kind", "text", "--range", "A1:B2"}, &output),
             1);
}
// ---- разрывы страниц и группировки -----------------------------------------

V8_TEST(cli_mxl_break_add_list_remove) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("макет.mxl");
    CHECK_EQ(createGrid(path, 8, 3, &output), 0);
    CHECK_EQ(run({"break", utf8(path), "add", "--row", "3"}, &output), 0);
    CHECK_EQ(run({"break", utf8(path), "add", "--col", "B"}, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.rowBreaks.size(), 1u);
    CHECK_EQ(document.rowBreaks.at(0).position, 2);
    CHECK_EQ(document.columnBreaks.size(), 1u);
    CHECK_EQ(document.columnBreaks.at(0).position, 1);

    Buffer list;
    CHECK_EQ(run({"break", utf8(path), "list"}, &list), 0);
    CHECK(list.hasLine(u"строка 3"));
    CHECK(list.hasLine(u"колонка 2"));

    Buffer json;
    CHECK_EQ(run({"break", utf8(path), "list", "--json"}, &json), 0);
    CHECK(!json.lines.empty());
    CHECK(json.lines.at(0).find(u"\"rows\":[3]") != std::u16string::npos);
    CHECK(json.lines.at(0).find(u"\"columns\":[2]") != std::u16string::npos);

    CHECK_EQ(run({"break", utf8(path), "remove", "--row", "3"}, &output), 0);
    CHECK_EQ(run({"break", utf8(path), "clear"}, &output), 0);
    CHECK(loadModel(path, &document));
    CHECK(document.rowBreaks.empty());
    CHECK(document.columnBreaks.empty());

    // Снятие несуществующего разрыва — ошибка, а не молчание.
    Buffer missing;
    CHECK_EQ(run({"break", utf8(path), "remove", "--row", "3"}, &missing), 1);
    CHECK(!missing.errors.empty());
    // Нужно ровно одно из --row/--col.
    Buffer neither;
    CHECK_EQ(run({"break", utf8(path), "add"}, &neither), 2);
}

V8_TEST(cli_mxl_group_add_collapse_remove) {
    TempDir directory;
    Buffer output;
    const fs::path path = directory.file("макет.mxl");
    CHECK_EQ(createGrid(path, 8, 3, &output), 0);
    CHECK_EQ(run({"group", utf8(path), "add", "--rows", "2:4", "--title", "Итоги"}, &output),
             0);
    CHECK_EQ(run({"group", utf8(path), "add", "--rows", "1:8", "--collapsed"}, &output), 0);
    Document document;
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.rowGroupings.size(), 2u);
    // Порядок объявления — по возрастанию начала, как у платформы.
    CHECK_EQ(document.rowGroupings.at(0).begin, 0);
    CHECK_EQ(document.rowGroupings.at(0).end, 7);
    CHECK(!document.rowGroupings.at(0).expanded);
    CHECK_EQ(document.rowGroupings.at(1).begin, 1);
    CHECK_EQ(document.rowGroupings.at(1).end, 3);
    CHECK(document.rowGroupings.at(1).title == u"Итоги");

    Buffer list;
    CHECK_EQ(run({"group", utf8(path), "list"}, &list), 0);
    CHECK(list.hasLine(u"строки 2:4"));
    CHECK(list.hasLine(u"свёрнута"));

    Buffer json;
    CHECK_EQ(run({"group", utf8(path), "list", "--json"}, &json), 0);
    CHECK(!json.lines.empty());

    CHECK_EQ(run({"group", utf8(path), "expand", "--index", "2"}, &output), 0);
    CHECK_EQ(run({"group", utf8(path), "collapse", "--index", "1"}, &output), 0);
    CHECK(loadModel(path, &document));
    CHECK(document.rowGroupings.at(1).expanded);
    CHECK(!document.rowGroupings.at(0).expanded);

    CHECK_EQ(run({"group", utf8(path), "remove", "--index", "1"}, &output), 0);
    CHECK(loadModel(path, &document));
    CHECK_EQ(document.rowGroupings.size(), 1u);

    // Номер вне списка и кривой диапазон — ошибки.
    Buffer badIndex;
    CHECK_EQ(run({"group", utf8(path), "remove", "--index", "9"}, &badIndex), 1);
    Buffer badRange;
    CHECK_EQ(run({"group", utf8(path), "add", "--rows", "0:2"}, &badRange), 2);
}