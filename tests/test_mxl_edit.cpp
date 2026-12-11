// Правка табличного документа и проверка согласованности (P2).

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "mxl_test_data.h"
#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/mxl/mxl_document.h"
#include "v8/mxl/mxl_edit.h"
#include "v8/mxl/mxl_reader.h"
#include "v8/mxl/mxl_validate.h"

namespace {

using mxl_test::measuredMxl;

v8::mxl::EditSession openMeasured() {
    v8::mxl::EditSession session;
    const std::vector<std::uint8_t> bytes = measuredMxl();
    CHECK(v8::mxl::EditSession::open(bytes, &session, nullptr));
    return session;
}

v8::mxl::EditSession createGrid(int rows, int columns) {
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::createEmpty(rows, columns, &session, nullptr));
    return session;
}

v8::mxl::CellFormat formatWithFont(int font) {
    v8::mxl::CellFormat format;
    format.font = font;
    return format;
}

std::vector<int> rowIndexes(const v8::mxl::Document& document) {
    std::vector<int> indexes;
    indexes.reserve(document.rows.size());
    for (const v8::mxl::Row& row : document.rows) {
        indexes.push_back(row.index);
    }
    return indexes;
}

} // namespace

// ---- открытие и создание -------------------------------------------------

V8_TEST(mxl_edit_open_keeps_bytes_and_is_clean) {
    const std::vector<std::uint8_t> bytes = measuredMxl();
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::open(bytes, &session, nullptr));
    CHECK(!session.dirty());
    CHECK(session.originalBytes().size() == bytes.size());
    CHECK_EQ(session.document().rowCount(), 3);
    CHECK_EQ(session.document().formats.size(), 4u);
}

V8_TEST(mxl_edit_open_reports_parse_error) {
    v8::mxl::EditSession session;
    std::u16string error;
    const std::vector<std::uint8_t> broken = mxl_test::bytesOf("not a table");
    CHECK(!v8::mxl::EditSession::open(broken, &session, &error));
    CHECK(!error.empty());
}

V8_TEST(mxl_edit_create_empty_grid) {
    const v8::mxl::EditSession session = createGrid(3, 4);
    CHECK(session.dirty());
    CHECK_EQ(session.document().rowCount(), 3);
    CHECK_EQ(session.document().rows.at(0).index, 0);
    CHECK_EQ(session.document().rows.at(2).index, 2);
    CHECK_EQ(session.document().defaultGroup.columns.size(), 4u);
    CHECK_EQ(session.document().defaultGroup.columns.at(3).first, 3);
    CHECK(session.originalBytes().empty());
    CHECK(!v8::mxl::hasErrors(v8::mxl::validate(session.document())));
}

V8_TEST(mxl_edit_create_empty_rejects_bad_size) {
    v8::mxl::EditSession session;
    std::u16string error;
    CHECK(!v8::mxl::EditSession::createEmpty(-1, 3, &session, &error));
    CHECK(!error.empty());
    CHECK(!v8::mxl::EditSession::createEmpty(3, -1, &session, &error));
}

// ---- ячейка --------------------------------------------------------------

V8_TEST(mxl_edit_set_text_creates_cell_and_row) {
    v8::mxl::EditSession session = createGrid(1, 1);
    CHECK(session.setText({2, 3}, u"Итог", nullptr));
    CHECK(session.dirty());
    const v8::mxl::Document& document = session.document();
    // Модель разреженная: строка 2 появляется одна, промежуточных нет.
    CHECK_EQ(document.rowCount(), 2);
    CHECK_EQ(document.rows.at(1).index, 2);
    const v8::mxl::Cell* cell = document.cellAt(2, 3);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->text, u"Итог");
    CHECK_EQ(cell->fill, v8::mxl::CellFill::Text);
    CHECK_EQ(cell->language, u"ru");
    CHECK_EQ(cell->rawMarker, 16);
}

V8_TEST(mxl_edit_set_text_detects_template) {
    v8::mxl::EditSession session = createGrid(1, 1);
    CHECK(session.setText({0, 0}, u"Покупатель: [НазваниеОрганизации]", nullptr));
    const v8::mxl::Cell* cell = session.document().cellAt(0, 0);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->fill, v8::mxl::CellFill::Template);
}

V8_TEST(mxl_edit_set_fill_parameter_clears_language) {
    v8::mxl::EditSession session = createGrid(1, 1);
    CHECK(session.setFill({0, 0}, v8::mxl::CellFill::Parameter, u"СуммаНДС", nullptr));
    const v8::mxl::Cell* cell = session.document().cellAt(0, 0);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->fill, v8::mxl::CellFill::Parameter);
    CHECK(cell->language.empty());
    CHECK_EQ(cell->parameter(), u"СуммаНДС");
    CHECK_EQ(cell->rawMarker, 16);

    std::u16string error;
    CHECK(!session.setFill({0, 0}, v8::mxl::CellFill::Parameter, u"", &error));
    CHECK(!error.empty());
}

V8_TEST(mxl_edit_set_text_clears_raw_record) {
    v8::mxl::EditSession session = openMeasured();
    const v8::mxl::Cell* before = session.document().cellAt(0, 0);
    CHECK(before != nullptr);
    CHECK(!before->raw.empty()); // запись из файла

    CHECK(session.setText({0, 0}, u"Новый текст", nullptr));
    const v8::mxl::Cell* after = session.document().cellAt(0, 0);
    CHECK(after != nullptr);
    CHECK(after->raw.empty());
    CHECK_EQ(after->text, u"Новый текст");
    CHECK_EQ(after->rawMarker, 16);
}

V8_TEST(mxl_edit_set_details_sets_marker_bit) {
    v8::mxl::EditSession session = createGrid(1, 1);
    CHECK(session.setDetails({0, 0}, u"Расшифровка", nullptr));
    const v8::mxl::Cell* cell = session.document().cellAt(0, 0);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->details, u"Расшифровка");
    CHECK_EQ(cell->rawMarker & 4, 4);
}

V8_TEST(mxl_edit_clear_range_removes_cells) {
    v8::mxl::EditSession session = createGrid(2, 3);
    CHECK(session.setText({0, 0}, u"a", nullptr));
    CHECK(session.setText({0, 1}, u"b", nullptr));
    CHECK(session.setText({1, 1}, u"c", nullptr));
    CHECK(session.clearRange({0, 1}, {0, 2}, nullptr));
    CHECK(session.document().cellAt(0, 0) != nullptr);
    CHECK(session.document().cellAt(0, 1) == nullptr);
    CHECK(session.document().cellAt(1, 1) != nullptr);
}

// ---- интернирование форматов --------------------------------------------

V8_TEST(mxl_edit_intern_same_format_gives_one_index) {
    v8::mxl::EditSession session = createGrid(2, 2);
    const int first = session.internFormat(formatWithFont(1));
    const int second = session.internFormat(formatWithFont(1));
    CHECK_EQ(first, second);
    CHECK_EQ(session.document().formats.size(), 1u);

    const int third = session.internFormat(formatWithFont(2));
    CHECK(third != first);
    CHECK_EQ(session.document().formats.size(), 2u);
}

V8_TEST(mxl_edit_intern_builds_mask_from_fields) {
    v8::mxl::EditSession session = createGrid(1, 1);
    v8::mxl::CellFormat format;
    format.font = 2;
    format.height = 100;
    format.hAlign = 6;
    const int index = session.internFormat(format);
    const v8::mxl::CellFormat* stored = session.document().formatAt(index);
    CHECK(stored != nullptr);
    CHECK_EQ(stored->rawFlags, 1u | (1u << 6) | (1u << 8));
    CHECK_EQ(stored->rawValues.size(), 3u);
    CHECK_EQ(stored->rawValues.at(0), 2);
    CHECK_EQ(stored->rawValues.at(1), 100);
    CHECK_EQ(stored->rawValues.at(2), 6);
}

V8_TEST(mxl_edit_intern_keeps_unknown_bits) {
    v8::mxl::EditSession session = openMeasured();
    const v8::mxl::CellFormat* source = session.document().formatAt(1);
    CHECK(source != nullptr);
    CHECK(source->hasRawBit(20));

    v8::mxl::CellFormat edited = *source;
    edited.font = 1;
    const int index = session.internFormat(edited);
    const v8::mxl::CellFormat* stored = session.document().formatAt(index);
    CHECK(stored != nullptr);
    CHECK_EQ(stored->font, 1);
    CHECK_EQ(stored->hAlign, 6);  // бит 8 остался
    CHECK(stored->hasRawBit(20)); // незнакомый бит 20 пережил правку
    CHECK_EQ(stored->rawBitValue(20), 1);
    CHECK_EQ(stored->rawBitValue(2), 0); // рамка с значением 0 тоже
}

V8_TEST(mxl_edit_set_cell_format_uses_interned_index) {
    v8::mxl::EditSession session = createGrid(2, 2);
    const int index = session.internFormat(formatWithFont(1));
    CHECK(session.setCellFormat({0, 0}, formatWithFont(1), nullptr));
    const v8::mxl::Cell* cell = session.document().cellAt(0, 0);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->format, index);
}

// ---- высоты и ширины -----------------------------------------------------

V8_TEST(mxl_edit_row_height_does_not_touch_other_row) {
    v8::mxl::EditSession session = createGrid(2, 2);
    CHECK(session.setRowHeight(0, 100, nullptr));
    CHECK(session.setRowHeight(1, 100, nullptr));
    // Одинаковая высота — один формат.
    CHECK_EQ(session.document().rows.at(0).format, session.document().rows.at(1).format);

    CHECK(session.setRowHeight(1, 200, nullptr));
    const int first = session.document().rows.at(0).format;
    const int second = session.document().rows.at(1).format;
    CHECK(first != second);
    CHECK_EQ(session.document().formatAt(first)->height, 100);
    CHECK_EQ(session.document().formatAt(second)->height, 200);
}

V8_TEST(mxl_edit_column_width_sets_all_groups) {
    v8::mxl::EditSession session = openMeasured();
    CHECK(!session.document().extraGroups.empty());
    // В замере дополнительная группа покрывает колонки 0…2.
    CHECK(session.setColumnWidth(1, 50, nullptr));
    const v8::mxl::Document& document = session.document();
    bool checkedDefault = false;
    bool checkedExtra = false;
    for (const auto& column : document.defaultGroup.columns) {
        if (column.first != 1) {
            continue;
        }
        checkedDefault = true;
        CHECK_EQ(document.formatAt(column.second)->width, 50);
    }
    for (const v8::mxl::ColumnGroup& group : document.extraGroups) {
        for (const auto& column : group.columns) {
            if (column.first != 1) {
                continue;
            }
            checkedExtra = true;
            CHECK_EQ(document.formatAt(column.second)->width, 50);
        }
    }
    CHECK(checkedDefault);
    CHECK(checkedExtra);
}

V8_TEST(mxl_edit_column_width_creates_missing_entry) {
    v8::mxl::EditSession session = createGrid(1, 2);
    CHECK(session.setColumnWidth(7, 33, nullptr));
    const v8::mxl::Document& document = session.document();
    CHECK_EQ(document.defaultGroup.columns.size(), 3u);
    CHECK_EQ(document.defaultGroup.columns.at(2).first, 7);
    CHECK_EQ(document.formatAt(document.defaultGroup.columns.at(2).second)->width, 33);
}

V8_TEST(mxl_edit_row_format_validates_index) {
    v8::mxl::EditSession session = createGrid(1, 1);
    std::u16string error;
    CHECK(!session.setRowFormat(0, 5, &error));
    CHECK(!error.empty());
    const int index = session.internFormat(formatWithFont(1));
    CHECK(session.setRowFormat(0, index, nullptr));
    CHECK_EQ(session.document().rows.at(0).format, index);
}

// ---- строки --------------------------------------------------------------

V8_TEST(mxl_edit_insert_rows_shifts_rows_and_areas) {
    v8::mxl::EditSession session = openMeasured();
    CHECK_EQ(session.document().namedAreas.size(), 1u);
    CHECK_EQ(session.document().namedAreas.at(0).top, 3);

    CHECK(session.insertRows(1, 2, nullptr));
    const v8::mxl::Document& document = session.document();
    const std::vector<int> expected = {0, 1, 2, 3, 4};
    CHECK(rowIndexes(document) == expected);
    // Область строк 3..3 сдвинулась на две строки.
    CHECK_EQ(document.namedAreas.at(0).top, 5);
    CHECK_EQ(document.namedAreas.at(0).bottom, 5);
    // Первая строка на месте, содержимое не потеряно.
    CHECK_EQ(document.cellAt(0, 0)->text, u"Приложение № 4");
}

V8_TEST(mxl_edit_insert_rows_before_merge_moves_it) {
    v8::mxl::EditSession session = createGrid(4, 2);
    CHECK(session.merge({1, 0}, {1, 1}, nullptr));
    CHECK(session.insertRows(1, 1, nullptr));
    const v8::mxl::Document& document = session.document();
    CHECK_EQ(document.merges.size(), 1u);
    CHECK_EQ(document.merges.at(0).top, 2);
}

V8_TEST(mxl_edit_insert_rows_straddling_merge_stretches_it) {
    v8::mxl::EditSession session = createGrid(5, 2);
    CHECK(session.merge({1, 0}, {3, 0}, nullptr));
    CHECK(session.insertRows(2, 1, nullptr));
    const v8::mxl::Document& document = session.document();
    CHECK_EQ(document.merges.at(0).top, 1);
    CHECK_EQ(document.merges.at(0).bottom, 4);
}

V8_TEST(mxl_edit_remove_rows_shrinks_merge) {
    v8::mxl::EditSession session = createGrid(5, 2);
    CHECK(session.merge({1, 0}, {3, 0}, nullptr));
    CHECK(session.removeRows(1, 1, nullptr));
    const v8::mxl::Document& document = session.document();
    CHECK_EQ(document.merges.size(), 1u);
    CHECK_EQ(document.merges.at(0).top, 1);
    CHECK_EQ(document.merges.at(0).bottom, 2);
}

V8_TEST(mxl_edit_remove_rows_drops_merge_inside) {
    v8::mxl::EditSession session = createGrid(5, 2);
    CHECK(session.merge({1, 0}, {2, 0}, nullptr));
    CHECK(session.removeRows(1, 2, nullptr));
    CHECK(session.document().merges.empty());
}

V8_TEST(mxl_edit_remove_rows_shifts_content_and_area) {
    v8::mxl::EditSession session = openMeasured();
    CHECK(session.removeRows(0, 1, nullptr));
    const v8::mxl::Document& document = session.document();
    const std::vector<int> expected = {0, 1};
    CHECK(rowIndexes(document) == expected);
    // Бывшая вторая строка стала первой: там параметр.
    CHECK_EQ(document.cellAt(0, 0)->fill, v8::mxl::CellFill::Parameter);
    CHECK_EQ(document.namedAreas.at(0).top, 2);
}

V8_TEST(mxl_edit_insert_rows_rejects_zero) {
    v8::mxl::EditSession session = createGrid(1, 1);
    std::u16string error;
    CHECK(!session.insertRows(0, 0, &error));
    CHECK(!error.empty());
}

// ---- колонки -------------------------------------------------------------

V8_TEST(mxl_edit_insert_columns_shifts_cells) {
    v8::mxl::EditSession session = openMeasured();
    CHECK(session.insertColumns(1, 1, nullptr));
    const v8::mxl::Document& document = session.document();
    // Текст первой колонки остался на месте, шаблон уехал вправо.
    CHECK_EQ(document.cellAt(0, 0)->text, u"Приложение № 4");
    CHECK(document.cellAt(0, 1) != nullptr);
    CHECK(document.cellAt(0, 1)->text.empty());
    CHECK_EQ(document.cellAt(0, 2)->text, u"Покупатель: [НазваниеОрганизации]");
}

V8_TEST(mxl_edit_insert_columns_stretches_merge) {
    v8::mxl::EditSession session = createGrid(1, 4);
    CHECK(session.merge({0, 0}, {0, 2}, nullptr));
    CHECK(session.insertColumns(1, 1, nullptr));
    const v8::mxl::Document& document = session.document();
    CHECK_EQ(document.merges.at(0).left, 0);
    CHECK_EQ(document.merges.at(0).right, 3);
}

V8_TEST(mxl_edit_insert_columns_updates_groups) {
    v8::mxl::EditSession session = openMeasured();
    CHECK(session.insertColumns(1, 2, nullptr));
    const v8::mxl::Document& document = session.document();
    // Колонки по возрастанию, новых стало на две больше в каждой раскладке.
    CHECK_EQ(document.defaultGroup.columns.size(), 5u);
    for (std::size_t i = 1; i < document.defaultGroup.columns.size(); ++i) {
        CHECK(document.defaultGroup.columns[i - 1].first < document.defaultGroup.columns[i].first);
    }
}

V8_TEST(mxl_edit_remove_columns_drops_cells_and_areas) {
    v8::mxl::EditSession session = createGrid(2, 3);
    CHECK(session.setText({0, 2}, u"хвост", nullptr));
    CHECK(session.merge({0, 1}, {0, 2}, nullptr));
    v8::mxl::NamedArea area;
    area.name = u"Колонки";
    area.left = 2;
    area.right = 2;
    CHECK(session.addArea(area, nullptr));

    CHECK(session.removeColumns(2, 1, nullptr));
    const v8::mxl::Document& document = session.document();
    CHECK(document.cellAt(0, 2) == nullptr);
    CHECK(document.merges.empty());
    CHECK(document.namedAreas.empty()); // область колонки 2 исчезла
}

// ---- объединения ---------------------------------------------------------

V8_TEST(mxl_edit_merge_rejects_single_cell) {
    v8::mxl::EditSession session = createGrid(2, 2);
    std::u16string error;
    CHECK(!session.merge({1, 1}, {1, 1}, &error));
    CHECK(!error.empty());
}

V8_TEST(mxl_edit_merge_rejects_intersection) {
    v8::mxl::EditSession session = createGrid(3, 3);
    CHECK(session.merge({0, 0}, {1, 1}, nullptr));
    std::u16string error;
    CHECK(!session.merge({1, 1}, {2, 2}, &error));
    CHECK(mxl_test::contains(error, u"Пересечение"));
    CHECK_EQ(session.document().merges.size(), 1u);
}

V8_TEST(mxl_edit_merge_is_idempotent) {
    v8::mxl::EditSession session = createGrid(3, 3);
    CHECK(session.merge({0, 0}, {1, 1}, nullptr));
    CHECK(session.merge({1, 1}, {0, 0}, nullptr)); // те же границы
    CHECK_EQ(session.document().merges.size(), 1u);
}

V8_TEST(mxl_edit_unmerge_by_any_cell) {
    v8::mxl::EditSession session = createGrid(3, 3);
    CHECK(session.merge({0, 0}, {1, 1}, nullptr));
    std::u16string error;
    CHECK(!session.unmerge({2, 2}, &error));
    CHECK(!error.empty());
    CHECK(session.unmerge({1, 1}, nullptr));
    CHECK(session.document().merges.empty());
}

// ---- области и печать ----------------------------------------------------

V8_TEST(mxl_edit_add_area_sets_type) {
    v8::mxl::EditSession session = createGrid(3, 3);
    v8::mxl::NamedArea area;
    area.name = u"Прямоугольник";
    area.left = 0;
    area.top = 0;
    area.right = 1;
    area.bottom = 1;
    CHECK(session.addArea(area, nullptr));
    CHECK_EQ(session.document().namedAreas.at(0).type, v8::mxl::NamedArea::Type::Rectangle);

    v8::mxl::NamedArea rows;
    rows.name = u"Строки";
    rows.top = 1;
    rows.bottom = 2;
    CHECK(session.addArea(rows, nullptr));
    CHECK_EQ(session.document().namedAreas.at(1).type, v8::mxl::NamedArea::Type::Rows);

    std::u16string error;
    rows.name = u"Строки";
    CHECK(!session.addArea(rows, &error)); // имя занято
    CHECK(!error.empty());
}

V8_TEST(mxl_edit_add_area_rejects_empty_and_broken) {
    v8::mxl::EditSession session = createGrid(3, 3);
    std::u16string error;
    v8::mxl::NamedArea area;
    CHECK(!session.addArea(area, &error)); // ни имени, ни границ
    CHECK(!error.empty());

    area.name = u"Кривая";
    area.top = 2;
    area.bottom = 1;
    CHECK(!session.addArea(area, nullptr));
}

V8_TEST(mxl_edit_remove_area_errors_when_missing) {
    v8::mxl::EditSession session = createGrid(2, 2);
    std::u16string error;
    CHECK(!session.removeArea(u"Нет такой", &error));
    CHECK(!error.empty());
}

V8_TEST(mxl_edit_print_settings_validates) {
    v8::mxl::EditSession session = createGrid(1, 1);
    v8::mxl::PrintSettings settings;
    settings.orientation = 3;
    std::u16string error;
    CHECK(!session.setPrintSettings(settings, &error));
    CHECK(!error.empty());

    settings.orientation = 2;
    settings.scale = 80;
    settings.pageSize = u"A4";
    CHECK(session.setPrintSettings(settings, nullptr));
    CHECK(session.document().printSettings.valid);
    CHECK_EQ(session.document().printSettings.orientation, 2);
    CHECK_EQ(session.document().printSettings.scale, 80);
}

// ---- проверка целостности ------------------------------------------------

V8_TEST(mxl_validate_measured_fixture_is_clean) {
    const std::vector<std::uint8_t> bytes = measuredMxl();
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(bytes, &document, nullptr));
    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);

    CHECK(!v8::mxl::hasErrors(issues));
    CHECK_EQ(v8::mxl::summarize(issues), u"расхождений нет");
}

V8_TEST(mxl_validate_reports_missing_format_reference) {
    v8::mxl::EditSession session = createGrid(1, 1);
    CHECK(session.setCellFormat({0, 0}, formatWithFont(1), nullptr));
    v8::mxl::Document document = session.document();
    document.rows.at(0).cells.at(0).second.format = 99;
    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);
    CHECK(v8::mxl::hasErrors(issues));
    CHECK(v8::mxl::summarize(issues) != u"расхождений нет");
}

V8_TEST(mxl_validate_reports_merge_overlap) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));
    v8::mxl::Merge second;
    second.left = 1;
    second.top = 0;
    second.right = 3;
    second.bottom = 0;
    document.merges.push_back(second);
    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);
    CHECK(v8::mxl::hasErrors(issues));
    bool found = false;
    for (const v8::mxl::Issue& issue : issues) {
        if (mxl_test::contains(issue.text, u"пересекаются")) {
            found = true;
        }
    }
    CHECK(found);
}

V8_TEST(mxl_validate_reports_broken_areas) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));

    v8::mxl::NamedArea nameless;
    document.namedAreas.push_back(nameless);

    v8::mxl::NamedArea duplicate;
    duplicate.name = u"Шапка";
    duplicate.top = 0;
    duplicate.bottom = 0;
    duplicate.type = v8::mxl::NamedArea::Type::Rows;
    document.namedAreas.push_back(duplicate);

    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);
    CHECK(v8::mxl::hasErrors(issues));
    bool namelessFound = false;
    bool duplicateFound = false;
    for (const v8::mxl::Issue& issue : issues) {
        if (mxl_test::contains(issue.text, u"без имени")) {
            namelessFound = true;
        }
        if (mxl_test::contains(issue.text, u"повторяется")) {
            duplicateFound = true;
        }
    }
    CHECK(namelessFound);
    CHECK(duplicateFound);
}

V8_TEST(mxl_validate_reports_row_order) {
    v8::mxl::EditSession session = createGrid(3, 1);
    v8::mxl::Document document = session.document();
    document.rows.at(1).index = 0;
    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);
    CHECK(v8::mxl::hasErrors(issues));
}

V8_TEST(mxl_validate_reports_bad_drawing) {
    v8::mxl::Document document;
    CHECK(v8::mxl::parseBytes(measuredMxl(), &document, nullptr));
    CHECK_EQ(document.drawings.size(), 1u);
    document.drawings.at(0).format = 77;
    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(document);
    CHECK(v8::mxl::hasErrors(issues));
    CHECK_EQ(v8::mxl::summarize(issues), u"ошибок: 1");
}

V8_TEST(mxl_validate_summarize_counts_both) {
    std::vector<v8::mxl::Issue> issues;
    issues.push_back({v8::mxl::Issue::Severity::Error, u"одна"});
    issues.push_back({v8::mxl::Issue::Severity::Warning, u"другая"});
    CHECK(v8::mxl::hasErrors(issues));
    CHECK_EQ(v8::mxl::summarize(issues), u"ошибок: 1, предупреждений: 1");
}

// ---- правка целиком ------------------------------------------------------

V8_TEST(mxl_edit_chain_keeps_document_valid) {
    // Несколько правок подряд: документ остаётся согласованным, текст на месте.
    v8::mxl::EditSession session = openMeasured();
    CHECK(session.setText({0, 0}, u"Приложение № 5", nullptr));
    CHECK(session.insertRows(1, 1, nullptr));
    CHECK(session.insertColumns(2, 1, nullptr));
    CHECK(session.merge({2, 0}, {2, 1}, nullptr));
    CHECK(session.setRowHeight(0, 150, nullptr));
    CHECK(session.setColumnWidth(0, 70, nullptr));
    CHECK(session.setPrintSettings(session.document().printSettings, nullptr));

    const std::vector<v8::mxl::Issue> issues = v8::mxl::validate(session.document());
    CHECK(!v8::mxl::hasErrors(issues));
    CHECK_EQ(session.document().cellAt(0, 0)->text, u"Приложение № 5");
    CHECK(session.dirty());
}

V8_TEST(mxl_edit_mark_saved_clears_dirty) {
    v8::mxl::EditSession session = createGrid(1, 1);
    CHECK(session.setText({0, 0}, u"a", nullptr));
    CHECK(session.dirty());
    session.markSaved(std::vector<std::uint8_t>{1, 2, 3});
    CHECK(!session.dirty());
    CHECK_EQ(session.originalBytes().size(), 3u);
}

V8_TEST(mxl_edit_snapshot_restores_cell_text) {
    // Снимок участка — основа отмены правки в редакторе: правка одной ячейки
    // копирует одну строку, а не документ (§5.9 плана).
    v8::mxl::EditSession session = createGrid(3, 2);
    CHECK(session.setText({1, 0}, u"было", nullptr));
    const v8::mxl::DocumentSnapshot before = session.snapshot(1, 1);
    CHECK(session.setText({1, 0}, u"стало", nullptr));
    const v8::mxl::DocumentSnapshot after = session.snapshot(1, 1);
    CHECK_EQ(before.rows.size(), 1u);

    CHECK(session.restore(before, nullptr));
    CHECK(session.document().cellAt(1, 0) != nullptr);
    CHECK_EQ(session.document().cellAt(1, 0)->text, u"было");
    CHECK(session.restore(after, nullptr));
    CHECK_EQ(session.document().cellAt(1, 0)->text, u"стало");
}

V8_TEST(mxl_edit_snapshot_restores_removed_rows) {
    // Удаление строк меняет номера всех строк ниже: снимок хвоста возвращает и
    // содержимое, и нумерацию — иначе отмена «съехала» бы на строку.
    v8::mxl::EditSession session = createGrid(4, 1);
    CHECK(session.setText({0, 0}, u"первая", nullptr));
    CHECK(session.setText({2, 0}, u"третья", nullptr));
    const v8::mxl::DocumentSnapshot before = session.snapshot(1, v8::mxl::kToEndOfDocument);
    CHECK(session.removeRows(1, 1, nullptr));
    CHECK(session.document().cellAt(1, 0) != nullptr);
    CHECK_EQ(session.document().cellAt(1, 0)->text, u"третья");

    CHECK(session.restore(before, nullptr));
    CHECK(session.document().cellAt(1, 0) == nullptr);
    CHECK(session.document().cellAt(2, 0) != nullptr);
    CHECK_EQ(session.document().cellAt(2, 0)->text, u"третья");
    CHECK_EQ(session.document().rows.size(), 4u);
}

V8_TEST(mxl_edit_snapshot_restores_merges_and_areas) {
    v8::mxl::EditSession session = createGrid(3, 3);
    v8::mxl::NamedArea area;
    area.name = u"Шапка";
    area.type = v8::mxl::NamedArea::Type::Rows;
    area.top = 0;
    area.bottom = 0;
    CHECK(session.addArea(area, nullptr));
    const v8::mxl::DocumentSnapshot before = session.snapshot(0, -1);
    CHECK(session.merge({0, 0}, {0, 1}, nullptr));
    CHECK(session.removeArea(u"Шапка", nullptr));
    CHECK(session.restore(before, nullptr));
    CHECK(session.document().merges.empty());
    CHECK_EQ(session.document().namedAreas.size(), 1u);
    CHECK_EQ(session.document().namedAreas.front().name, u"Шапка");
}

V8_TEST(mxl_edit_adds_and_removes_drawing) {
    v8::mxl::EditSession session = createGrid(2, 2);
    v8::mxl::Drawing rectangle;
    rectangle.kind = v8::mxl::DrawingKind::Rectangle;
    rectangle.colEnd = 1;
    rectangle.rowEnd = 1;
    CHECK(session.addDrawing(rectangle, nullptr));
    CHECK(session.dirty());
    CHECK_EQ(session.document().drawings.size(), 1u);

    v8::mxl::Drawing second;
    second.kind = v8::mxl::DrawingKind::Line;
    CHECK(session.addDrawing(second, nullptr));
    // Номера идут по порядку: второй рисунок получает следующий.
    CHECK_EQ(session.document().drawings.at(1).id, 2);

    CHECK(session.removeDrawing(0, nullptr));
    CHECK_EQ(session.document().drawings.size(), 1u);
    CHECK_EQ(session.document().drawings.at(0).id, 2);

    std::u16string error;
    CHECK(!session.removeDrawing(5, &error));
    CHECK(!error.empty());
    CHECK_EQ(session.maxDrawingId(), 2);
}

V8_TEST(mxl_edit_rejects_drawing_outside_document) {
    v8::mxl::EditSession session = createGrid(2, 2);
    v8::mxl::Drawing drawing;
    drawing.kind = v8::mxl::DrawingKind::Rectangle;
    drawing.colStart = 2;
    drawing.colEnd = 1; // конец раньше начала
    std::u16string error;
    CHECK(!session.addDrawing(drawing, &error));
    CHECK(!error.empty());
    CHECK(session.document().drawings.empty());

    v8::mxl::Drawing text;
    text.kind = v8::mxl::DrawingKind::Text; // без текста надпись не нужна
    CHECK(!session.addDrawing(text, nullptr));

    v8::mxl::Drawing unknown;
    unknown.kind = v8::mxl::DrawingKind::Other;
    CHECK(!session.addDrawing(unknown, nullptr));
}

V8_TEST(mxl_edit_snapshot_restores_drawings) {
    // Отмена добавления рисунка: снимок участка хранит и рисунки, хотя строки
    // при этом не меняются.
    v8::mxl::EditSession session = createGrid(2, 2);
    const v8::mxl::DocumentSnapshot before = session.snapshot(0, -1);
    v8::mxl::Drawing rectangle;
    rectangle.kind = v8::mxl::DrawingKind::Rectangle;
    CHECK(session.addDrawing(rectangle, nullptr));
    const v8::mxl::DocumentSnapshot after = session.snapshot(0, -1);
    CHECK_EQ(after.drawings.size(), 1u);

    CHECK(session.restore(before, nullptr));
    CHECK(session.document().drawings.empty());
    CHECK(session.restore(after, nullptr));
    CHECK_EQ(session.document().drawings.size(), 1u);
}

V8_TEST(mxl_edit_moves_drawing) {
    v8::mxl::EditSession session = createGrid(3, 3);
    v8::mxl::Drawing rectangle;
    rectangle.kind = v8::mxl::DrawingKind::Rectangle;
    CHECK(session.addDrawing(rectangle, nullptr));

    v8::mxl::Drawing moved = session.document().drawings.at(0);
    moved.colStart = 1;
    moved.rowStart = 1;
    moved.colEnd = 2;
    moved.rowEnd = 2;
    moved.offsetLeft = 30;
    CHECK(session.setDrawing(0, moved, nullptr));
    CHECK_EQ(session.document().drawings.at(0).colStart, 1);
    CHECK_EQ(session.document().drawings.at(0).offsetLeft, 30);
    CHECK_EQ(session.document().drawings.at(0).id, 1); // номер сохранился
}

// ---- картинки --------------------------------------------------------------

V8_TEST(mxl_edit_pictures_and_references) {
    v8::mxl::EditSession session = createGrid(3, 3);
    CHECK_EQ(session.pictureCount(), 0);

    const int first = session.addPicture({1, 2, 3}, nullptr);
    CHECK_EQ(first, 1);
    CHECK_EQ(session.addPicture({4, 5}, nullptr), 2);
    CHECK_EQ(session.pictureCount(), 2);
    CHECK(session.document().picturesEdited);

    // Рисунок ссылается на первую картинку: удалить её нельзя, пока есть ссылка.
    v8::mxl::Drawing picture =
        v8::mxl::drawingForRange(v8::mxl::DrawingKind::Picture, {0, 0}, {1, 1});
    picture.picture = first;
    CHECK(session.addDrawing(picture, nullptr));
    std::u16string error;
    CHECK(!session.removePicture(first, &error));
    CHECK(!error.empty());

    // Вторая картинка не занята — удаляется, а пустые байты отклоняются.
    CHECK(session.removePicture(2, nullptr));
    CHECK_EQ(session.pictureCount(), 1);
    CHECK(!session.setPicture(1, {}, &error));
    CHECK(session.addPicture({}, &error) <= 0);

    // Замена байтов картинки, на которую ссылается рисунок.
    CHECK(session.setPicture(1, {9, 8, 7}, nullptr));
    CHECK(session.document().pictures.at(0).data == std::vector<std::uint8_t>({9, 8, 7}));

    // Запись и обратное чтение: картинка и рисунок на месте.
    std::vector<std::uint8_t> bytes;
    CHECK(session.toBytes(&bytes, &error));
    CHECK(error.empty());
    v8::mxl::Document again;
    CHECK(v8::mxl::parseBytes(bytes, &again, &error));
    CHECK_EQ(again.pictures.size(), 1u);
    CHECK(again.pictures.at(0).data == std::vector<std::uint8_t>({9, 8, 7}));
    CHECK_EQ(again.drawings.size(), 1u);
    CHECK_EQ(again.drawings.at(0).picture, 1);
}

V8_TEST(mxl_edit_snapshot_restores_pictures) {
    // Отмена добавления картинки: снимок участка хранит и таблицу картинок,
    // иначе рисунок ссылался бы на несуществующую картинку.
    v8::mxl::EditSession session = createGrid(2, 2);
    CHECK_EQ(session.addPicture({1}, nullptr), 1);
    const v8::mxl::DocumentSnapshot before = session.snapshot(0, v8::mxl::kToEndOfDocument);
    CHECK_EQ(session.addPicture({2}, nullptr), 2);
    CHECK_EQ(session.pictureCount(), 2);

    CHECK(session.restore(before, nullptr));
    CHECK_EQ(session.pictureCount(), 1);
    CHECK(session.document().picturesEdited); // первая картинка уже добавлена правкой
}

// ---- разрывы страниц и группировки -----------------------------------------

V8_TEST(mxl_edit_page_breaks_roundtrip_and_shifts) {
    v8::mxl::EditSession session = createGrid(10, 3);
    CHECK(session.addRowBreak(2, nullptr));
    CHECK(session.addRowBreak(2, nullptr)); // повтор не дублируется
    CHECK(session.addRowBreak(5, nullptr));
    CHECK(session.addColumnBreak(1, nullptr));
    CHECK_EQ(session.document().rowBreaks.size(), 2u);
    CHECK_EQ(session.document().rowBreaks.at(0).position, 2);
    CHECK_EQ(session.document().rowBreaks.at(1).position, 5);
    CHECK_EQ(session.document().rowBreaks.at(0).extra, -1);
    CHECK_EQ(session.document().columnBreaks.size(), 1u);
    CHECK_EQ(session.document().columnBreaks.at(0).position, 1);

    std::u16string error;
    std::vector<std::uint8_t> bytes;
    CHECK(session.toBytes(&bytes, &error));
    CHECK(error.empty());
    v8::mxl::Document again;
    CHECK(v8::mxl::parseBytes(bytes, &again, &error));
    CHECK_EQ(again.rowBreaks.size(), 2u);
    CHECK_EQ(again.columnBreaks.size(), 1u);
    CHECK_EQ(again.rowBreaks.at(1).position, 5);
    CHECK_EQ(again.columnBreaks.at(0).position, 1);

    // Вставка строк выше разрыва сдвигает его, удаление — поднимает.
    CHECK(session.insertRows(0, 2, &error));
    CHECK_EQ(session.document().rowBreaks.at(0).position, 4);
    CHECK_EQ(session.document().rowBreaks.at(1).position, 7);
    CHECK(session.removeRows(0, 2, &error));
    CHECK_EQ(session.document().rowBreaks.at(0).position, 2);

    // Разрыв, попавший в удалённый участок, схлопывается к его началу; два
    // слипшихся разрыва остаются одним.
    CHECK(session.removeRows(2, 3, &error));
    CHECK_EQ(session.document().rowBreaks.size(), 1u);
    CHECK_EQ(session.document().rowBreaks.at(0).position, 2);

    CHECK(!session.removeRowBreak(99, &error));
    CHECK(!error.empty());
    CHECK(session.clearPageBreaks(&error));
    CHECK(session.document().rowBreaks.empty());
    CHECK(session.document().columnBreaks.empty());
}

V8_TEST(mxl_edit_snapshot_restores_breaks_and_groupings) {
    v8::mxl::EditSession session = createGrid(6, 2);
    CHECK(session.addRowBreak(3, nullptr));
    const v8::mxl::DocumentSnapshot before =
        session.snapshot(0, v8::mxl::kToEndOfDocument);
    CHECK(session.addRowBreak(1, nullptr));
    CHECK(session.addRowGrouping(0, 5, u"Всё", true, nullptr));
    CHECK_EQ(session.document().rowBreaks.size(), 2u);
    CHECK_EQ(session.document().rowGroupings.size(), 1u);

    CHECK(session.restore(before, nullptr));
    CHECK_EQ(session.document().rowBreaks.size(), 1u);
    CHECK_EQ(session.document().rowBreaks.at(0).position, 3);
    CHECK(session.document().rowGroupings.empty());
}

V8_TEST(mxl_edit_row_groupings_levels_and_roundtrip) {
    v8::mxl::EditSession session = createGrid(10, 3);
    CHECK(session.addRowGrouping(0, 9, u"Все", true, nullptr));
    CHECK(session.addRowGrouping(1, 3, u"", false, nullptr));
    CHECK(session.addRowGrouping(2, 2, u"Ячейка", true, nullptr));
    const v8::mxl::Document& document = session.document();
    CHECK_EQ(document.rowGroupings.size(), 3u);
    // Уровень — число ранее объявленных группировок, пересекающихся с этой
    // (замер платформы 8.3.27).
    CHECK_EQ(document.rowGroupings.at(0).level, 0);
    CHECK_EQ(document.rowGroupings.at(1).level, 1);
    CHECK_EQ(document.rowGroupings.at(2).level, 2);
    CHECK(!document.rowGroupings.at(1).expanded);
    CHECK(document.rowGroupings.at(2).title == u"Ячейка");

    // Свёрнутость меняется и переносится в файл.
    CHECK(session.setRowGroupingExpanded(1, true, nullptr));
    std::u16string error;
    std::vector<std::uint8_t> bytes;
    CHECK(session.toBytes(&bytes, &error));
    CHECK(error.empty());
    v8::mxl::Document again;
    CHECK(v8::mxl::parseBytes(bytes, &again, &error));
    CHECK_EQ(again.rowGroupings.size(), 3u);
    CHECK(again.rowGroupings.at(1).expanded);
    CHECK_EQ(again.rowGroupings.at(2).level, 2);
    CHECK(again.rowGroupings.at(2).title == u"Ячейка");
    CHECK(again.rowGroupings.at(1).title.empty());

    // Сдвиг строк растягивает диапазоны, удаление — сжимает; уровни остаются
    // прежними, потому что пересечения не изменились.
    CHECK(session.insertRows(0, 1, &error));
    CHECK_EQ(session.document().rowGroupings.at(0).begin, 1);
    CHECK_EQ(session.document().rowGroupings.at(0).end, 10);
    CHECK_EQ(session.document().rowGroupings.at(2).begin, 3);
    CHECK(session.removeRows(0, 1, &error));
    CHECK_EQ(session.document().rowGroupings.at(0).begin, 0);
    CHECK_EQ(session.document().rowGroupings.at(0).end, 9);

    // Удаление внешней группировки понижает уровень вложенных.
    CHECK(session.removeRowGrouping(0, &error));
    CHECK_EQ(session.document().rowGroupings.size(), 2u);
    CHECK_EQ(session.document().rowGroupings.at(0).level, 0);
    CHECK_EQ(session.document().rowGroupings.at(1).level, 1);
    CHECK(!session.removeRowGrouping(5, &error));
}

V8_TEST(mxl_edit_grouping_level_rule) {
    // Уровень выводится только из пересечений ранее объявленных групп: группы
    // (0,9), (1,2), (1,8) получают 0, 1, 2, а непересекающиеся — 0 и 0.
    std::vector<v8::mxl::Grouping> groupings(3);
    groupings[0].begin = 0;
    groupings[0].end = 9;
    groupings[1].begin = 1;
    groupings[1].end = 2;
    groupings[2].begin = 1;
    groupings[2].end = 8;
    v8::mxl::recomputeGroupingLevels(&groupings);
    CHECK_EQ(groupings.at(0).level, 0);
    CHECK_EQ(groupings.at(1).level, 1);
    CHECK_EQ(groupings.at(2).level, 2);

    std::vector<v8::mxl::Grouping> disjoint(2);
    disjoint[0].begin = 0;
    disjoint[0].end = 2;
    disjoint[1].begin = 4;
    disjoint[1].end = 6;
    v8::mxl::recomputeGroupingLevels(&disjoint);
    CHECK_EQ(disjoint.at(1).level, 0);
}

/// Группировки колонок: тот же блок корня (`hg`), что у строк (`vg`), и та же
/// правка — порядок по началу, уровень по пересечениям, свёрнутость в файле
/// (ADR-0175, продолжение).  В макетах БП такие блоки не встречались, поэтому
/// проверка идёт на синтетическом листе.
V8_TEST(mxl_edit_column_groupings_edit_and_roundtrip) {
    v8::mxl::EditSession session = createGrid(3, 8);
    std::u16string error;
    CHECK(session.addColumnGrouping(1, 3, u"Блок", true, &error));
    CHECK(session.addColumnGrouping(0, 4, u"Весь", false, &error));
    CHECK_EQ(session.document().columnGroupings.size(), 2u);
    if (session.document().columnGroupings.size() == 2u) {
        CHECK_EQ(session.document().columnGroupings.at(0).begin, 0);
        CHECK_EQ(session.document().columnGroupings.at(0).level, 0);
        CHECK_EQ(session.document().columnGroupings.at(0).title, u"Весь");
        CHECK(!session.document().columnGroupings.at(0).expanded);
        CHECK_EQ(session.document().columnGroupings.at(1).begin, 1);
        CHECK_EQ(session.document().columnGroupings.at(1).level, 1);
        CHECK_EQ(session.document().columnGroupings.at(1).title, u"Блок");
    }
    CHECK(session.setColumnGroupingExpanded(1, false, &error));
    CHECK(!session.document().columnGroupings.at(1).expanded);

    // Запись и повторное чтение: `hg` переносится вместе с заголовком и
    // свернутостью.
    std::vector<std::uint8_t> bytes;
    CHECK(session.toBytes(&bytes, &error));
    CHECK(error.empty());
    v8::mxl::Document again;
    CHECK(v8::mxl::parseBytes(bytes, &again, &error));
    CHECK(again.columnGroupings == session.document().columnGroupings);

    // Удаление пересчитывает уровни, неверный диапазон отклоняется.
    CHECK(session.removeColumnGrouping(0, &error));
    CHECK_EQ(session.document().columnGroupings.size(), 1u);
    CHECK_EQ(session.document().columnGroupings.at(0).level, 0);
    CHECK(!session.removeColumnGrouping(5, &error));
    CHECK(!session.addColumnGrouping(3, 1, u"", true, &error));
}