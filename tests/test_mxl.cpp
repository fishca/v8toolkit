// Ported from qtv8reader (MIT), original: tests/test_mxl.cpp.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/mxl/mxl_document.h"
#include "v8/mxl/mxl_reader.h"

namespace {

std::vector<std::uint8_t> bytesOf(std::string_view text) {
    std::vector<std::uint8_t> bytes;
    bytes.reserve(text.size());
    for (const char ch : text) {
        bytes.push_back(static_cast<std::uint8_t>(ch));
    }
    return bytes;
}

bool contains(const std::u16string& text, std::u16string_view needle) {
    return text.find(needle) != std::u16string::npos;
}

// Заголовок MOXCEL 8.1.x: сигнатура, версия, BOM UTF-8, тело — сразу за ним.
std::vector<std::uint8_t> moxcelHeader(std::uint8_t major, std::uint8_t minor, std::uint8_t sub,
                                       bool bom) {
    std::vector<std::uint8_t> header = {'M', 'O', 'X', 'C', 'E', 'L', 0, major,
                                        0,   minor, 0,   sub,   0};
    if (bom) {
        header.insert(header.end(), {0xEF, 0xBB, 0xBF});
    } else {
        header.insert(header.end(), {0, 0, 0}); // BOM отсутствует
    }
    return header;
}

std::vector<std::uint8_t> withBody(const std::vector<std::uint8_t>& header,
                                   std::u16string_view body) {
    std::vector<std::uint8_t> data = header;
    const std::string utf8 = v8::base::toUtf8(body);
    data.reserve(data.size() + utf8.size());
    for (const char ch : utf8) {
        data.push_back(static_cast<std::uint8_t>(ch));
    }
    return data;
}

// Собирает минимальный корректный MXL8: заголовок + тело со строками,
// форматами, шрифтами, цветами, линиями и объединениями.
std::u16string syntheticBody() {
    return std::u16string(
        u"{8,1,12,"
        u"{0},{0},{0},{0},{0},{0},{0},{0},{0},{0},{0},{0},"
        // блок строк: 2 строки
        u"2,"
        u"0,0,2,"
        u"0,{2,1,{\"S\",\"Привет\"}},"
        u"1,{2,1,{\"S\",\"Мир\"}},"
        u"1,0,1,"
        u"0,{16,2,{1,1,{\"ru\",\"Итого\"}}},"
        // группа колонок: 2 колонки, ширины через форматы 1 и 2
        u"{2,0,00000000-0000-0000-0000-000000000000,2,0,1,1,2},"
        u"2,"          // число строк (дубль)
        u"0,"          // доп. групп колонок
        u"0,"          // карта строка-группа
        u"0,0,"        // графические объекты: нет
        u"{1,{0,0,1,0,0}}," // объединение A1:B1
        // именованные области: 2 области строк
        u"{2,"
        u"\"Шапка\",{\"1\",{\"1\",\"-1\",\"1\",\"-1\",\"5\","
        u"00000000-0000-0000-0000-000000000000},\"0\"},"
        u"\"Строка\",{\"1\",{\"1\",\"-1\",\"7\",\"-1\",\"7\","
        u"00000000-0000-0000-0000-000000000000},\"0\"}},"
        // параметры печати: A4 альбомная, масштаб 80%, поля 10/12 мм
        u"{{\"0\",\"7\",\"0\",{\"S\",\"A4\"},"
        u"\"1\",{\"N\",\"2\"},"
        u"\"2\",{\"N\",\"80\"},"
        u"\"6\",{\"N\",\"1000\"},"
        u"\"7\",{\"N\",\"1200\"},"
        u"\"8\",{\"N\",\"1000\"},"
        u"\"9\",{\"N\",\"1200\"}}},"
        // таблица форматов: 2 записи
        u"2,"
        u"{65,0,120}," // шрифт 0, высота 120 (1/288")
        u"{65,1,0},"
        // таблица шрифтов: 2 записи
        u"2,"
        u"{7,0,575,80,0,0,0,400,0,0,0,204,0,0,0,34,\"Arial\",0,100},"
        u"{7,0,575,140,0,0,0,700,0,0,0,204,0,0,0,34,\"Arial\",0,100},"
        // таблица цветов
        u"2,"
        u"{3,0,{16711680}},"
        u"{3,3,{-3}},"
        // таблица линий: 2 записи
        u"{2,(1,{4,0,{0},1,1,0,00000000-0000-0000-0000-000000000000,0},0),"
        u"(1,{4,0,{0},2,1,0,00000000-0000-0000-0000-000000000000,0},0)}"
        u"}");
}

std::vector<std::uint8_t> syntheticMxl() {
    return withBody(moxcelHeader(8, 1, 12, true), syntheticBody());
}

// Тело, повторяющее формы настоящего макета из УТ 11.5.22 (замер P0):
// ячейки с маркерами 0/16/24, формат с незнакомыми битами 15/16/20/21/24,
// цвет-ссылка на стиль, таблица форматов данных и незнакомые поля по местам.
std::u16string measuredBody() {
    return std::u16string(
        u"{8,1,12,"
        u"{\"ru\",\"ru\",0,1,\"ru\",\"Русский\",\"Русский\",0},"
        u"{128,72},"
        // таблица линий: <число>, затем на запись (1, <запись>, 0)
        u"{2,1,{4,0,{0},1,1,0,00000000-0000-0000-0000-000000000000,0},0,"
        u"1,{4,0,{0},0,0,0,00000000-0000-0000-0000-000000000000,0},0},"
        u"0,"
        u"{0,0},{0,0},{0,0},{0,0},{0,0},{0,0},1,2,"
        // блок строк: 3 строки
        u"3,"
        // маркер 16 с завершающим полем, 24 с доп. строкой, 0 без полей
        u"0,0,3,"
        u"0,{16,2,{1,1,{\"ru\",\"Приложение № 4\"}},0},"
        u"1,{16,2,{1,1,{\"ru\",\"Покупатель: [НазваниеОрганизации]\"}},0},"
        u"2,{24,45,\"ТабОтчета.Док #\",{1,1,{\"\",\"Ном\"}},0},"
        // параметр: язык пуст
        u"1,0,2,"
        u"0,{16,39,{1,1,{\"\",\"СуммаБезНДС18\"}},0},"
        u"1,{0,1},"
        // локализованный текст без текста
        u"2,5,1,"
        u"0,{16,4,{1,0},0},"
        // группа колонок, дубль числа строк, доп. группы, пары
        u"{18,0,00000000-0000-0000-0000-000000000000,3,0,42,1,43,2,44},"
        u"3,"
        u"0,"
        u"0,"
        // графические объекты: маркер 6 и один объект неизвестного вида
        u"6,1,"
        u"{{0,86},1,6,21,201,0,4,21,24,0,5,0},"
        u"0,0,0,0,"
        // объединения и два незнакомых поля перед таблицей форматов
        u"{1,{0,0,2,0,0}},"
        u"{0},{0},"
        // таблица форматов: биты 2,4,8,20 и незнакомые 15,21
        u"4,"
        u"{1048852,0,0,6,1},"
        u"{1098497,3,0,24,3,1,1},"
        u"{32768,1},"
        u"{2097152,1},"
        // таблица шрифтов
        u"2,"
        u"{7,0,575,68,0,0,0,400,0,0,0,0,0,0,0,0,\"Arial\",1,100},"
        u"{7,0,575,120,0,0,0,700,0,0,0,0,0,0,0,0,\"Arial\",1,100},"
        // таблица форматов данных
        u"2,"
        u"{1,1,{\"ru\",\"ЧЦ=15; ЧДЦ=2\"}},"
        u"{1,1,{\"ru\",\"ДФ=dd.MM.yyyy\"}},"
        u"0,0,"
        // цвета: две ссылки на стиль и белый
        u"3,"
        u"{3,3,{-1}},"
        u"{3,3,{-3}},"
        u"{3,0,{16777215}},"
        u"0,"
        // именованные области: в замере стоят перед таблицей форматов
        u"{1,\"Шапка\",{\"1\",{\"1\",\"-1\",\"3\",\"-1\",\"3\","
        u"00000000-0000-0000-0000-000000000000},\"0\"}},"
        // параметры печати и незнакомый хвост
        u"{{\"0\",\"2\",\"0\",{\"S\",\"A4\"},\"1\",{\"N\",\"1\"}}},"
        u"{0},0,0,0,1,0,0,0"
        u"}");
}

std::vector<std::uint8_t> measuredMxl() {
    return withBody(moxcelHeader(8, 1, 12, true), measuredBody());
}

// Документ с графическим объектом-картинкой и таблицей картинок после цветов:
// проверяет разбор drawings и base64-декодирование изображений.
std::u16string pictureBody() {
    return std::u16string(
        u"{8,1,12,"
        u"{0},{0},{0},{0},{0},{0},{0},{0},{0},{0},{0},{0},"
        u"1,"
        u"0,0,1,"
        u"0,{2,1,{\"S\",\"Рисунок\"}},"
        u"{2,0,00000000-0000-0000-0000-000000000000,2,0,1,1,2},"
        u"1,"
        u"0,"
        u"0,"
        u"0,1," // графические объекты: один
        u"{{2,1,{\"S\",\"подпись\"}},5,0,0,0,0,1,1,0,0,0,1},"
        // таблицы форматов, шрифтов, цветов и картинок
        u"1,{0},"
        u"1,{7,0,575,100,0,0,0,400},"
        u"1,{3,0,{255}},"
        u"1,{{#base64:QUJD}}"
        u"}");
}

} // namespace

V8_TEST(mxl_parses_synthetic_document) {
    const std::vector<std::uint8_t> data = syntheticMxl();
    CHECK(v8::mxl::looksLikeMxl(data));

    v8::mxl::Document document;
    std::u16string error;
    CHECK(v8::mxl::parseBytes(data, &document, &error));
    CHECK(error.empty());
    CHECK(document.valid);
    CHECK_EQ(document.versionMajor, 8);
    CHECK_EQ(document.versionMinor, 1);
    CHECK_EQ(document.versionSub, 12);

    CHECK_EQ(document.rowCount(), 2);
    CHECK_EQ(document.rows.at(0).index, 0);
    CHECK_EQ(document.rows.at(0).cells.size(), 2u);
    CHECK_EQ(document.rows.at(1).cells.size(), 1u);

    const v8::mxl::Cell* first = document.cellAt(0, 0);
    CHECK(first != nullptr);
    CHECK_EQ(first->text, u"Привет");
    CHECK_EQ(first->format, 1);

    const v8::mxl::Cell* localized = document.cellAt(1, 0);
    CHECK(localized != nullptr);
    CHECK_EQ(localized->text, u"Итого");
    CHECK_EQ(localized->format, 2);

    CHECK_EQ(document.cellAt(0, 1)->text, u"Мир");
}

V8_TEST(mxl_parses_formats_fonts_colors_lines) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(syntheticMxl(), &document, nullptr));

    CHECK_EQ(document.formats.size(), 2u);
    const v8::mxl::CellFormat* format = document.formatAt(1);
    CHECK(format != nullptr);
    CHECK_EQ(format->font, 0);
    CHECK_EQ(format->height, 120);
    CHECK_EQ(format->width, -1);
    CHECK(document.formatAt(2) != nullptr);
    CHECK_EQ(document.formatAt(2)->font, 1);
    CHECK_EQ(document.formatAt(2)->height, 0);

    CHECK_EQ(document.fonts.size(), 2u);
    CHECK_EQ(document.fonts.at(0).family, u"Arial");
    CHECK_EQ(document.fonts.at(0).sizeTenthPt, 80);
    CHECK(!document.fonts.at(0).bold);
    CHECK_EQ(document.fonts.at(1).family, u"Arial");
    CHECK_EQ(document.fonts.at(1).sizeTenthPt, 140);
    CHECK(document.fonts.at(1).bold);
    CHECK(!document.fonts.at(1).italic);

    CHECK_EQ(document.colors.size(), 2u);
    std::uint32_t rgb = 0;
    CHECK(document.colorAt(0, &rgb));
    CHECK_EQ(rgb, 0x00FF0000u); // COLORREF: B<<16 | G<<8 | R
    CHECK_EQ(document.colors.at(0).red(), 0);
    CHECK_EQ(document.colors.at(0).green(), 0);
    CHECK_EQ(document.colors.at(0).blue(), 255);
    CHECK(!document.colorAt(1, &rgb)); // авто-цвет
    CHECK(!document.colors.at(1).isRgb());

    CHECK_EQ(document.lines.size(), 2u);
    CHECK_EQ(document.lines.at(0).kind, 1);
    CHECK_EQ(document.lines.at(1).kind, 2);
    CHECK_EQ(document.lines.at(1).thickness, 1);
}

V8_TEST(mxl_parses_merges_groups_named_areas) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(syntheticMxl(), &document, nullptr));

    CHECK_EQ(document.merges.size(), 1u);
    CHECK_EQ(document.merges.at(0).left, 0);
    CHECK_EQ(document.merges.at(0).top, 0);
    CHECK_EQ(document.merges.at(0).right, 1);
    CHECK_EQ(document.merges.at(0).bottom, 0);
    CHECK(document.mergeAt(0, 1) != nullptr);
    CHECK(document.mergeAt(1, 0) == nullptr);
    CHECK_EQ(document.maxColumn(), 1);
    CHECK_EQ(document.maxRowIndex(), 1);

    CHECK_EQ(document.defaultGroup.columns.size(), 2u);
    CHECK_EQ(document.defaultGroup.columns.at(1).first, 1);
    CHECK_EQ(document.defaultGroup.columns.at(1).second, 2);
    CHECK_EQ(document.groupForRow(0).columns.size(), 2u);

    CHECK_EQ(document.namedAreas.size(), 2u);
    CHECK_EQ(document.namedAreas.at(0).name, u"Шапка");
    CHECK_EQ(document.namedAreas.at(0).type, v8::mxl::NamedArea::Type::Rows);
    CHECK_EQ(document.namedAreas.at(0).top, 1);
    CHECK_EQ(document.namedAreas.at(0).bottom, 5);
    CHECK(!document.namedAreas.at(0).hasColumns());
    CHECK_EQ(document.namedAreas.at(0).boundsText(), u"строки 1..5");
    CHECK_EQ(document.namedAreas.at(1).name, u"Строка");
    CHECK_EQ(document.namedAreas.at(1).top, 7);
    CHECK_EQ(document.namedAreas.at(1).bottom, 7);

    CHECK_EQ(document.extraGroups.size(), 0u);
    CHECK_EQ(document.rowGroups.size(), 0u);
}

V8_TEST(mxl_parses_print_settings) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(syntheticMxl(), &document, nullptr));

    CHECK(document.printSettings.valid);
    CHECK_EQ(document.printSettings.pageSize, u"A4");
    CHECK_EQ(document.printSettings.orientation, 2);
    CHECK_EQ(document.printSettings.scale, 80);
    CHECK_EQ(document.printSettings.topMarginMm, 10.0);
    CHECK_EQ(document.printSettings.bottomMarginMm, 12.0);
    CHECK_EQ(document.printSettings.leftMarginMm, 10.0);
    CHECK_EQ(document.printSettings.rightMarginMm, 12.0);
    CHECK_EQ(document.printSettings.pageWidthMm, 0);
}

V8_TEST(mxl_named_area_bounds_text) {
    v8::mxl::NamedArea area;
    area.type = v8::mxl::NamedArea::Type::Rectangle;
    area.left = 2;
    area.top = 4;
    area.right = 3;
    area.bottom = 5;
    CHECK(area.hasRows());
    CHECK(area.hasColumns());
    CHECK_EQ(area.boundsText(), u"строки 4..5, колонки 2..3");

    v8::mxl::NamedArea columns;
    columns.type = v8::mxl::NamedArea::Type::Columns;
    columns.left = 0;
    columns.right = 4;
    CHECK(!columns.hasRows());
    CHECK_EQ(columns.boundsText(), u"колонки 0..4");

    const v8::mxl::NamedArea unknown;
    CHECK_EQ(unknown.boundsText(), u"границы не заданы");
}

V8_TEST(mxl_parses_body_without_header) {
    // Тело без заголовка допускается (полезно для тестов и внешних вызовов).
    const std::vector<std::uint8_t> full = syntheticMxl();
    CHECK(full.size() > 16);

    v8::mxl::Document document;
    std::u16string error;
    CHECK(v8::mxl::parseBytes(std::span<const std::uint8_t>(full).subspan(16), &document, &error));
    CHECK(error.empty());
    CHECK_EQ(document.rowCount(), 2);
    CHECK(document.cellAt(0, 0) != nullptr);
    CHECK_EQ(document.cellAt(0, 0)->text, u"Привет");
}

V8_TEST(mxl_looks_like_mxl_signature) {
    const std::vector<std::uint8_t> full = syntheticMxl();
    CHECK(v8::mxl::looksLikeMxl(full));
    CHECK(v8::mxl::looksLikeMxl(std::span<const std::uint8_t>(full).subspan(16)));
    CHECK(v8::mxl::looksLikeMxl(bytesOf("MOXCEL")));
    CHECK(!v8::mxl::looksLikeMxl(bytesOf("not a spreadsheet")));
    CHECK(!v8::mxl::looksLikeMxl(std::vector<std::uint8_t>{}));

    // Ведущие пробелы перед «голым» телом допустимы.
    std::vector<std::uint8_t> padded = bytesOf(" \t\r\n");
    padded.insert(padded.end(), full.begin() + 16, full.end());
    CHECK(v8::mxl::looksLikeMxl(padded));
}

V8_TEST(mxl_rejects_non_mxl) {
    v8::mxl::Document document;
    std::u16string error;
    CHECK(!v8::mxl::parseBytes(bytesOf("not a spreadsheet"), &document, &error));
    CHECK(!document.valid);
    CHECK(!error.empty());
    CHECK(contains(error, u"MOXCEL"));

    CHECK(!v8::mxl::parseBytes(std::vector<std::uint8_t>{}, &document, &error));
    CHECK(!error.empty());
    CHECK(!document.valid);
}

V8_TEST(mxl_rejects_seventh_format) {
    std::vector<std::uint8_t> data = bytesOf("MOXCEL");
    data.insert(data.end(), 5, 0); // байты 6..10 — нули
    data.push_back(7);             // байт 11 — версия 7.7
    data.insert(data.end(), 16, 0);

    v8::mxl::Document document;
    std::u16string error;
    CHECK(!v8::mxl::parseBytes(data, &document, &error));
    CHECK(contains(error, u"7.7"));
    CHECK(!document.valid);
}

V8_TEST(mxl_rejects_wrong_version_and_missing_bom) {
    v8::mxl::Document document;
    std::u16string error;

    const std::vector<std::uint8_t> wrongVersion = withBody(moxcelHeader(8, 2, 0, true), u"{8,2,0}");
    CHECK(!v8::mxl::parseBytes(wrongVersion, &document, &error));
    CHECK(contains(error, u"8.1"));

    const std::vector<std::uint8_t> noBom = withBody(moxcelHeader(8, 1, 0, false), u"{8,1,0}");
    CHECK(!v8::mxl::parseBytes(noBom, &document, &error));
    CHECK(contains(error, u"BOM"));
}

V8_TEST(mxl_rejects_truncated_payload) {
    const std::vector<std::uint8_t> full = syntheticMxl();

    v8::mxl::Document document;
    std::u16string error;
    const std::vector<std::uint8_t> truncated(full.begin(),
                                              full.begin() + static_cast<std::ptrdiff_t>(30));
    CHECK(!v8::mxl::parseBytes(truncated, &document, &error));
    CHECK(!document.valid);
    CHECK(!error.empty());
    CHECK(contains(error, u"Ошибка разбора MXL"));

    // Только заголовок: тело пустое, разбор невозможен.
    const std::vector<std::uint8_t> headerOnly = moxcelHeader(8, 1, 12, true);
    CHECK_EQ(headerOnly.size(), 16u);
    CHECK(!v8::mxl::parseBytes(headerOnly, &document, &error));
    CHECK(!error.empty());
    CHECK(!document.valid);
}

V8_TEST(mxl_rejects_missing_rows_block) {
    const std::vector<std::uint8_t> data = withBody(moxcelHeader(8, 1, 12, true), u"{8,1,12}");
    v8::mxl::Document document;
    std::u16string error;
    CHECK(!v8::mxl::parseBytes(data, &document, &error));
    CHECK(contains(error, u"блок строк"));
    CHECK(!document.valid);
}

V8_TEST(mxl_reports_non_list_root) {
    const std::vector<std::uint8_t> data = withBody(moxcelHeader(8, 1, 12, true), u"12345");
    v8::mxl::Document document;
    std::u16string error;
    CHECK(!v8::mxl::parseBytes(data, &document, &error));
    CHECK(contains(error, u"корневой элемент не является списком"));
}

V8_TEST(mxl_parses_drawings_and_pictures) {
    const std::vector<std::uint8_t> data = withBody(moxcelHeader(8, 1, 12, true), pictureBody());

    v8::mxl::Document document;
    std::u16string error;
    CHECK(v8::mxl::parseBytes(data, &document, &error));
    CHECK(error.empty());
    CHECK(document.valid);

    CHECK_EQ(document.drawings.size(), 1u);
    const v8::mxl::Drawing& drawing = document.drawings.at(0);
    CHECK_EQ(drawing.kind, v8::mxl::DrawingKind::Picture);
    CHECK_EQ(drawing.text, u"подпись");
    CHECK_EQ(drawing.colStart, 0);
    CHECK_EQ(drawing.rowStart, 0);
    CHECK_EQ(drawing.colEnd, 1);
    CHECK_EQ(drawing.rowEnd, 1);
    CHECK_EQ(drawing.picture, 1);

    CHECK_EQ(document.pictures.size(), 1u);
    const std::vector<std::uint8_t> expected = {0x41, 0x42, 0x43}; // base64 "QUJD" = "ABC"
    CHECK(document.pictures.at(0) == expected);
}

V8_TEST(mxl_lookup_helpers) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(syntheticMxl(), &document, nullptr));

    CHECK(document.formatAt(0) == nullptr);
    CHECK(document.formatAt(3) == nullptr);
    CHECK(document.formatAt(1) != nullptr);
    CHECK_EQ(document.groupForRow(0).columns.size(), 2u);
    CHECK(document.cellAt(5, 5) == nullptr);
    CHECK(document.mergeAt(5, 5) == nullptr);

    const v8::mxl::Document empty;
    CHECK_EQ(empty.rowCount(), 0);
    CHECK_EQ(empty.maxColumn(), 0);
    CHECK_EQ(empty.maxRowIndex(), 0);
    CHECK(empty.formatAt(1) == nullptr);
    std::uint32_t rgb = 0;
    CHECK(!empty.colorAt(0, &rgb));
}

// ---- Незнакомое не теряется (план §5.4) --------------------------------

V8_TEST(mxl_keeps_unknown_format_bits) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));
    CHECK_EQ(document.formats.size(), 4u);

    // {1048852, 0, 0, 6, 1}: биты 2, 4 (рамки), 8 (выравнивание) и 20 (неизвестен).
    const v8::mxl::CellFormat* first = document.formatAt(1);
    CHECK(first != nullptr);
    CHECK_EQ(first->rawFlags, 1048852u);
    CHECK_EQ(first->rawValues.size(), 4u);
    CHECK_EQ(first->borderTop, 0);
    CHECK_EQ(first->borderBottom, 0);
    CHECK_EQ(first->hAlign, 6);
    CHECK(first->hasRawBit(20));
    CHECK_EQ(first->rawBitValue(20), 1);
    CHECK_EQ(first->rawBitValue(2), 0);
    CHECK_EQ(first->rawBitValue(1), -1); // бита нет
    CHECK(!first->hasRawBit(15));

    // {1098497, 3, 0, 24, 3, 1, 1}: биты 0, 8, 9, 14, 15, 20.
    const v8::mxl::CellFormat* second = document.formatAt(2);
    CHECK(second != nullptr);
    CHECK_EQ(second->font, 3);
    CHECK_EQ(second->hAlign, 0);
    CHECK_EQ(second->vAlign, 24);
    CHECK_EQ(second->textControl, 3);
    CHECK(second->hasRawBit(15));
    CHECK_EQ(second->rawBitValue(15), 1);
    CHECK_EQ(second->rawBitValue(20), 1);

    // Только незнакомый бит 15 — модель не владеет им, но помнит.
    const v8::mxl::CellFormat* third = document.formatAt(3);
    CHECK(third != nullptr);
    CHECK(third->isEmpty()); // ни одного известного свойства
    CHECK_EQ(third->rawFlags, 32768u);
    CHECK_EQ(third->rawBitValue(15), 1);

    // Только незнакомый бит 21 со значением 7.
    const v8::mxl::CellFormat* fourth = document.formatAt(4);
    CHECK(fourth != nullptr);
    CHECK_EQ(fourth->rawBitValue(21), 1);
}

V8_TEST(mxl_keeps_cell_records_and_fill) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));
    CHECK_EQ(document.rowCount(), 3);

    const v8::mxl::Cell* text = document.cellAt(0, 0);
    CHECK(text != nullptr);
    CHECK_EQ(text->text, u"Приложение № 4");
    CHECK_EQ(text->fill, v8::mxl::CellFill::Text);
    CHECK_EQ(text->language, u"ru");
    CHECK_EQ(text->rawMarker, 16);
    CHECK_EQ(text->dataFormat, 0);
    CHECK(!text->raw.empty()); // запись целиком сохранена

    const v8::mxl::Cell* templateCell = document.cellAt(0, 1);
    CHECK(templateCell != nullptr);
    CHECK_EQ(templateCell->fill, v8::mxl::CellFill::Template);
    CHECK_EQ(templateCell->text, u"Покупатель: [НазваниеОрганизации]");

    // Маркер 24: дополнительная строка перед локализованным текстом.
    const v8::mxl::Cell* extra = document.cellAt(0, 2);
    CHECK(extra != nullptr);
    CHECK_EQ(extra->rawMarker, 24);
    CHECK_EQ(extra->format, 45);
    CHECK_EQ(extra->extra, u"ТабОтчета.Док #");
    CHECK_EQ(extra->fill, v8::mxl::CellFill::Parameter);
    CHECK_EQ(extra->parameter(), u"Ном");

    const v8::mxl::Cell* parameter = document.cellAt(1, 0);
    CHECK(parameter != nullptr);
    CHECK_EQ(parameter->fill, v8::mxl::CellFill::Parameter);
    CHECK_EQ(parameter->parameter(), u"СуммаБезНДС18");
    CHECK_EQ(parameter->text, u"СуммаБезНДС18");
    CHECK(parameter->language.empty());

    // {0,1} — только формат, без полей.
    const v8::mxl::Cell* plain = document.cellAt(1, 1);
    CHECK(plain != nullptr);
    CHECK_EQ(plain->rawMarker, 0);
    CHECK_EQ(plain->format, 1);
    CHECK(plain->text.empty());

    // {1,0} — локализованный текст без текста.
    const v8::mxl::Cell* empty = document.cellAt(2, 0);
    CHECK(empty != nullptr);
    CHECK(empty->text.empty());
    CHECK(empty->language.empty());
    CHECK_EQ(empty->fill, v8::mxl::CellFill::Text);
}

V8_TEST(mxl_keeps_style_colors) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));
    CHECK_EQ(document.colors.size(), 3u);

    CHECK(document.colors.at(0).isStyle());
    CHECK_EQ(document.colors.at(0).rawKind, 3);
    CHECK_EQ(document.colors.at(0).styleRef(), -1);
    CHECK(!document.colors.at(0).isRgb());

    CHECK(document.colors.at(1).isStyle());
    CHECK_EQ(document.colors.at(1).styleRef(), -3);

    CHECK(document.colors.at(2).isRgb());
    CHECK_EQ(document.colors.at(2).rawKind, 0);

    // RGB-подстановки для ссылки на стиль нет: цвет остаётся ссылкой.
    std::uint32_t rgb = 0;
    CHECK(!document.colorAt(0, &rgb));
}

V8_TEST(mxl_parses_data_format_table) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));
    CHECK_EQ(document.dataFormats.size(), 2u);
    CHECK_EQ(document.dataFormats.at(0).pattern, u"ЧЦ=15; ЧДЦ=2");
    CHECK_EQ(document.dataFormats.at(0).language, u"ru");
    CHECK_EQ(document.dataFormats.at(1).pattern, u"ДФ=dd.MM.yyyy");
    CHECK(!document.dataFormats.at(0).raw.empty());
    CHECK(document.dataFormatAt(0) != nullptr);
    CHECK(document.dataFormatAt(2) == nullptr);
    CHECK(document.dataFormatAt(-1) == nullptr);
}

V8_TEST(mxl_records_where_blocks_are) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));
    const v8::mxl::RootLayout& layout = document.layout;

    // Замер настоящего макета: строки начинаются с 15-го ребёнка корня.
    CHECK_EQ(layout.rows.begin, 15);
    CHECK(layout.rows.end > layout.rows.begin);
    CHECK_EQ(layout.children, 79);

    CHECK(layout.version.found());
    CHECK_EQ(layout.version.begin, 0);
    CHECK_EQ(layout.version.end, 3);
    CHECK(layout.defaultGroup.found());
    CHECK(layout.rowsCountAgain.found());
    CHECK(layout.drawings.found());
    CHECK(layout.merges.found());
    CHECK(layout.formats.found());
    CHECK(layout.fonts.found());
    CHECK(layout.dataFormats.found());
    CHECK(layout.colors.found());
    CHECK(layout.lines.found());
    CHECK(layout.namedAreas.found());
    CHECK(layout.printSettings.found());
    CHECK(!layout.pictures.found()); // картинок нет

    // Блоки не наезжают друг на друга: в замере таблица линий стоит до строк.
    std::vector<v8::mxl::Block> found;
    const std::vector<v8::mxl::Block> all = {
        layout.version,      layout.rows,       layout.defaultGroup, layout.rowsCountAgain,
        layout.extraGroups,  layout.rowGroups,  layout.drawings,     layout.merges,
        layout.formats,      layout.fonts,      layout.dataFormats,  layout.colors,
        layout.lines,        layout.namedAreas, layout.printSettings};
    for (const v8::mxl::Block& block : all) {
        if (block.found()) {
            found.push_back(block);
        }
    }
    std::sort(found.begin(), found.end(),
              [](const v8::mxl::Block& left, const v8::mxl::Block& right) {
                  return left.begin < right.begin;
              });
    int previousEnd = -1;
    for (const v8::mxl::Block& block : found) {
        CHECK(block.begin >= previousEnd);
        CHECK(block.end > block.begin);
        previousEnd = block.end;
    }
    CHECK(previousEnd <= layout.children);
    CHECK(layout.lines.begin < layout.rows.begin);
}

V8_TEST(mxl_keeps_graphic_object_of_unknown_kind) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));
    CHECK_EQ(document.drawings.size(), 1u);
    const v8::mxl::Drawing& drawing = document.drawings.at(0);
    CHECK_EQ(drawing.kind, v8::mxl::DrawingKind::Other);
    CHECK_EQ(drawing.format, 86);
    CHECK(!drawing.raw.empty());
    CHECK(drawing.raw.find(u"201") != std::u16string::npos);
}

V8_TEST(mxl_keeps_font_and_root_records) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));

    CHECK_EQ(document.fonts.size(), 2u);
    // Сырая запись нужна, чтобы правка кегля не потеряла позиции 2, 4…6, 8…15.
    CHECK_EQ(document.fonts.at(0).raw,
             u"{7,0,575,68,0,0,0,400,0,0,0,0,0,0,0,0,\"Arial\",1,100}");
    CHECK_EQ(document.fonts.at(1).sizeTenthPt, 120);
    CHECK(document.fonts.at(1).bold);

    // Дерево целиком: незнакомые поля корня переживут правку соседних блоков.
    CHECK(!document.originalRoot.empty());
    CHECK(document.originalRoot.find(u"{128,72}") != std::u16string::npos);
    CHECK(document.originalRoot.find(u"{0,-1}") == std::u16string::npos);
}

V8_TEST(mxl_original_root_parses_back_to_same_document) {
    // Запись тела из модели — обратная к разбору: правка блоков (P3) опирается
    // на то, что исходное дерево можно прочитать снова без потерь.
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));
    CHECK(!document.originalRoot.empty());

    std::vector<std::uint8_t> body;
    const std::string utf8 = v8::base::toUtf8(document.originalRoot);
    body.reserve(utf8.size());
    for (const char ch : utf8) {
        body.push_back(static_cast<std::uint8_t>(ch));
    }

    v8::mxl::Document again;
    std::u16string error;
    CHECK(v8::mxl::parseBytes(body, &again, &error));
    CHECK(error.empty());
    CHECK(again == document);
}

V8_TEST(mxl_equality_detects_lost_text) {
    v8::mxl::Document left;
    v8::mxl::Document right;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &left, nullptr));
    CHECK(v8::mxl::parseBytes(measuredMxl(), &right, nullptr));
    CHECK(left == right);

    right.rows.at(0).cells.at(0).second.text = u"";
    CHECK(left != right);

    // Параметры и заполнение сравниваются тоже.
    CHECK(v8::mxl::parseBytes(measuredMxl(), &right, nullptr));
    right.rows.at(1).cells.at(0).second.fill = v8::mxl::CellFill::Text;
    CHECK(left != right);

    // Незнакомый бит формата — часть содержимого.
    CHECK(v8::mxl::parseBytes(measuredMxl(), &right, nullptr));
    right.formats.at(3).rawFlags = 0;
    right.formats.at(3).rawValues.clear();
    CHECK(left != right);
}
