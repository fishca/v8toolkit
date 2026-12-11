// Запись табличного документа (P3).

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <string>
#include <vector>

#include "mxl_test_data.h"
#include "test_framework.h"
#include "v8/base/string_utils.h"
#include "v8/mxl/mxl_document.h"
#include "v8/mxl/mxl_edit.h"
#include "v8/mxl/mxl_reader.h"
#include "v8/mxl/mxl_validate.h"
#include "v8/mxl/mxl_writer.h"

namespace {

using mxl_test::measuredMxl;

v8::mxl::EditSession openMeasured() {
    v8::mxl::EditSession session;
    const std::vector<std::uint8_t> bytes = measuredMxl();
    CHECK(v8::mxl::EditSession::open(bytes, &session, nullptr));
    return session;
}

bool parse(const std::vector<std::uint8_t>& bytes, v8::mxl::Document* document) {
    return v8::mxl::parseBytes(bytes, document, nullptr);
}

} // namespace

V8_TEST(mxl_writer_untouched_returns_original_bytes) {
    const std::vector<std::uint8_t> original = measuredMxl();
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::open(original, &session, nullptr));

    std::vector<std::uint8_t> written;
    std::u16string error;
    CHECK(session.toBytes(&written, &error));
    CHECK(error.empty());
    CHECK(written == original); // «открыл и сохранил» не меняет файл
}

V8_TEST(mxl_writer_rebuild_is_idempotent) {
    // Вторая сборка даёт те же байты: раскладка и содержимое устойчивы.
    // Совпадение с байтами самой платформы проверено на двух настоящих макетах
    // (см. docs/mxl-editor-plan.md, P3): 12 908 и 14 350 байт совпадают.
    const std::vector<std::uint8_t> original = measuredMxl();
    v8::mxl::Document document;
    CHECK(parse(original, &document));

    v8::mxl::WriteOptions options;
    options.forceRebuild = true;
    std::vector<std::uint8_t> first;
    std::u16string error;
    CHECK(v8::mxl::writeBytes(document, original, false, options, &first, &error));
    CHECK(error.empty());

    v8::mxl::Document again;
    CHECK(parse(first, &again));
    std::vector<std::uint8_t> second;
    CHECK(v8::mxl::writeBytes(again, first, false, options, &second, &error));
    CHECK(first == second);
}

V8_TEST(mxl_writer_rebuild_uses_1c_layout) {
    // Вложенный список начинается с новой строки без отступа, а закрывающая
    // скобка уходит на новую строку, если последний ребёнок — список.
    const std::vector<std::uint8_t> original = measuredMxl();
    v8::mxl::Document document;
    CHECK(parse(original, &document));

    v8::mxl::WriteOptions options;
    options.forceRebuild = true;
    std::vector<std::uint8_t> written;
    CHECK(v8::mxl::writeBytes(document, original, false, options, &written, nullptr));
    CHECK(written.size() > 16);

    const std::string utf8(reinterpret_cast<const char*>(written.data()) + 16,
                           written.size() - 16);
    const std::u16string body = v8::base::fromUtf8(utf8);
    CHECK(mxl_test::contains(body, u"{2,1,\r\n{4,0,\r\n{0}"));
    CHECK(mxl_test::contains(body, u"\"Приложение № 4\"}\r\n},0},1,"));
}

V8_TEST(mxl_writer_rebuild_keeps_unknown_fields) {
    const std::vector<std::uint8_t> original = measuredMxl();
    v8::mxl::Document document;
    CHECK(parse(original, &document));

    v8::mxl::WriteOptions options;
    options.forceRebuild = true;
    std::vector<std::uint8_t> written;
    CHECK(v8::mxl::writeBytes(document, original, false, options, &written, nullptr));

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK(again == document);
    // Незнакомое поле корня на месте.
    CHECK(mxl_test::contains(again.originalRoot, u"{128,72}"));
}

V8_TEST(mxl_writer_edited_cell_roundtrip) {
    v8::mxl::EditSession session = openMeasured();
    CHECK(session.setText({0, 0}, u"Приложение № 5", nullptr));

    std::vector<std::uint8_t> written;
    std::u16string error;
    CHECK(session.toBytes(&written, &error));
    CHECK(error.empty());
    CHECK(written != measuredMxl());

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    const v8::mxl::Cell* cell = again.cellAt(0, 0);
    CHECK(cell != nullptr);
    CHECK_EQ(cell->text, u"Приложение № 5");
    // Остальные ячейки и параметры на месте.
    CHECK_EQ(again.cellAt(0, 2)->parameter(), u"Ном");
    CHECK_EQ(again.cellAt(1, 0)->parameter(), u"СуммаБезНДС18");
    CHECK(!v8::mxl::hasErrors(v8::mxl::validate(again)));
}

V8_TEST(mxl_writer_insert_rows_roundtrip) {
    v8::mxl::EditSession session = openMeasured();
    CHECK(session.insertRows(1, 2, nullptr));
    CHECK(session.setText({1, 0}, u"Новая строка", nullptr));

    std::vector<std::uint8_t> written;
    CHECK(session.toBytes(&written, nullptr));

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.rowCount(), 5);
    CHECK(again.layout.rows.found());
    CHECK_EQ(again.cellAt(1, 0)->text, u"Новая строка");
    CHECK_EQ(again.cellAt(0, 0)->text, u"Приложение № 4");
    CHECK(!v8::mxl::hasErrors(v8::mxl::validate(again)));
}

V8_TEST(mxl_writer_merge_and_format_roundtrip) {
    v8::mxl::EditSession session = openMeasured();
    CHECK(session.merge({1, 0}, {1, 1}, nullptr));
    v8::mxl::CellFormat format;
    format.font = 1;
    format.height = 150;
    format.hAlign = 6;
    CHECK(session.setRowHeight(2, 150, nullptr));
    CHECK(session.setCellFormat({2, 0}, format, nullptr));

    std::vector<std::uint8_t> written;
    CHECK(session.toBytes(&written, nullptr));

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.merges.size(), 2u);
    CHECK_EQ(again.rows.at(2).format != 0, true);
    const int formatIndex = again.rows.at(2).format;
    CHECK_EQ(again.formatAt(formatIndex)->height, 150);
    CHECK(!v8::mxl::hasErrors(v8::mxl::validate(again)));
}

V8_TEST(mxl_writer_keeps_unknown_format_bits_after_edit) {
    v8::mxl::EditSession session = openMeasured();
    const v8::mxl::CellFormat* source = session.document().formatAt(1);
    CHECK(source != nullptr);
    CHECK(source->hasRawBit(20));

    v8::mxl::CellFormat edited = *source;
    edited.height = 200;
    CHECK(session.setRowHeight(0, 200, nullptr));
    CHECK(session.setCellFormat({2, 0}, edited, nullptr));

    std::vector<std::uint8_t> written;
    CHECK(session.toBytes(&written, nullptr));

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    const v8::mxl::Cell* cell = again.cellAt(2, 0);
    CHECK(cell != nullptr);
    const v8::mxl::CellFormat* stored = again.formatAt(cell->format);
    CHECK(stored != nullptr);
    CHECK_EQ(stored->height, 200);
    CHECK(stored->hasRawBit(20)); // незнакомый бит пережил запись
    CHECK_EQ(stored->rawBitValue(20), 1);
}

V8_TEST(mxl_writer_print_settings_only_after_edit) {
    v8::mxl::EditSession session = openMeasured();
    // Параметры печати не менялись — блок остаётся как пришёл.
    CHECK(!session.document().printSettings.edited);

    v8::mxl::PrintSettings settings = session.document().printSettings;
    settings.orientation = 2;
    settings.scale = 90;
    CHECK(session.setPrintSettings(settings, nullptr));
    CHECK(session.document().printSettings.edited);

    std::vector<std::uint8_t> written;
    CHECK(session.toBytes(&written, nullptr));

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.printSettings.orientation, 2);
    CHECK_EQ(again.printSettings.scale, 90);
}

V8_TEST(mxl_writer_refuses_broken_document) {
    v8::mxl::EditSession session = openMeasured();
    CHECK(session.setText({0, 0}, u"x", nullptr));
    v8::mxl::Document document = session.document();
    document.rows.at(0).cells.at(0).second.format = 99;

    std::vector<std::uint8_t> written;
    std::u16string error;
    CHECK(!v8::mxl::writeBytes(document, session.originalBytes(), true,
                               v8::mxl::WriteOptions{}, &written, &error));
    CHECK(!error.empty());
    CHECK(mxl_test::contains(error, u"не записан"));
    CHECK(written.empty());
}

V8_TEST(mxl_writer_build_new_template) {
    // Новый макет собирается на теле пустого макета платформы.
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::createEmpty(2, 2, &session, nullptr));
    CHECK(session.setText({0, 0}, u"Текст", nullptr));

    std::vector<std::uint8_t> written;
    std::u16string error;
    CHECK(session.toBytes(&written, &error));
    CHECK(error.empty());

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.rowCount(), 2);
    CHECK_EQ(again.cellAt(0, 0)->text, u"Текст");
    CHECK_EQ(again.maxColumn() + 1, 2);
    CHECK(!v8::mxl::hasErrors(v8::mxl::validate(again)));
}

V8_TEST(mxl_writer_build_matches_platform_empty_template) {
    // Эталон — файл, который написала сама платформа для пустого макета
    // (tests/fixtures/mxl/empty-platform.mxl, 568 байт). Наша сборка пустого
    // документа должна дать те же байты.
    const std::filesystem::path path = std::filesystem::path(V8_TEST_FIXTURES) / "mxl" /
                                       "empty-platform.mxl";
    std::ifstream stream(path, std::ios::binary);
    CHECK(static_cast<bool>(stream));
    const std::vector<std::uint8_t> reference((std::istreambuf_iterator<char>(stream)),
                                              std::istreambuf_iterator<char>());
    CHECK_EQ(reference.size(), 568u);

    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::createEmpty(0, 0, &session, nullptr));
    std::vector<std::uint8_t> written;
    std::u16string error;
    CHECK(session.toBytes(&written, &error));
    CHECK(error.empty());

    CHECK(written == reference);
}

V8_TEST(mxl_writer_clear_range_roundtrip) {
    v8::mxl::EditSession session = openMeasured();
    CHECK(session.clearRange({0, 0}, {0, 2}, nullptr));
    std::vector<std::uint8_t> written;
    CHECK(session.toBytes(&written, nullptr));

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK(again.cellAt(0, 0) == nullptr);
    CHECK(again.cellAt(0, 1) == nullptr);
    CHECK(again.cellAt(1, 0) != nullptr);
    CHECK(!v8::mxl::hasErrors(v8::mxl::validate(again)));
}

V8_TEST(mxl_writer_adds_rectangle_drawing) {
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::createEmpty(3, 3, &session, nullptr));
    v8::mxl::Drawing rectangle;
    rectangle.kind = v8::mxl::DrawingKind::Rectangle;
    rectangle.colStart = 0;
    rectangle.rowStart = 0;
    rectangle.colEnd = 1;
    rectangle.rowEnd = 2;
    rectangle.format = 0;
    CHECK(session.addDrawing(rectangle, nullptr));
    CHECK_EQ(session.document().drawings.size(), 1u);
    // Номер рисунка модель выдаёт сама: счётчик идентификаторов в файле.
    CHECK_EQ(session.document().drawings.at(0).id, 1);

    std::vector<std::uint8_t> written;
    std::u16string error;
    CHECK(session.toBytes(&written, &error));
    CHECK(error.empty());

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.drawings.size(), 1u);
    const v8::mxl::Drawing& stored = again.drawings.at(0);
    CHECK_EQ(stored.kind, v8::mxl::DrawingKind::Rectangle);
    CHECK_EQ(stored.colStart, 0);
    CHECK_EQ(stored.rowStart, 0);
    CHECK_EQ(stored.colEnd, 1);
    CHECK_EQ(stored.rowEnd, 2);
    CHECK_EQ(stored.id, 1);
    CHECK(!v8::mxl::hasErrors(v8::mxl::validate(again)));
}

V8_TEST(mxl_writer_adds_text_drawing) {
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::createEmpty(3, 3, &session, nullptr));
    v8::mxl::Drawing label;
    label.kind = v8::mxl::DrawingKind::Text;
    label.colStart = 1;
    label.rowStart = 1;
    label.colEnd = 2;
    label.rowEnd = 2;
    label.offsetLeft = 60;
    label.offsetTop = 30;
    label.offsetRight = 40;
    label.offsetBottom = 20;
    label.text = u"Надпись";
    label.autoSize = true;
    CHECK(session.addDrawing(label, nullptr));

    std::vector<std::uint8_t> written;
    CHECK(session.toBytes(&written, nullptr));

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.drawings.size(), 1u);
    const v8::mxl::Drawing& stored = again.drawings.at(0);
    CHECK_EQ(stored.kind, v8::mxl::DrawingKind::Text);
    CHECK_EQ(stored.text, u"Надпись");
    CHECK_EQ(stored.colStart, 1);
    CHECK_EQ(stored.offsetLeft, 60);
    CHECK_EQ(stored.offsetBottom, 20);
    CHECK(stored.autoSize);
}

V8_TEST(mxl_writer_adds_drawing_to_macro_without_drawings) {
    // Макет платформы без рисунков: блок рисунков в теле есть (0,0), и первый
    // добавленный рисунок должен лечь именно туда, а не потеряться.
    const std::filesystem::path path = std::filesystem::path(V8_TEST_FIXTURES) / "mxl" /
                                       "empty-platform.mxl";
    std::ifstream stream(path, std::ios::binary);
    CHECK(static_cast<bool>(stream));
    const std::vector<std::uint8_t> empty((std::istreambuf_iterator<char>(stream)),
                                          std::istreambuf_iterator<char>());
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::open(empty, &session, nullptr));
    CHECK(session.document().layout.drawings.found());

    v8::mxl::Drawing line;
    line.kind = v8::mxl::DrawingKind::Line;
    line.colStart = 0;
    line.rowStart = 0;
    line.colEnd = 1;
    line.rowEnd = 0;
    CHECK(session.addDrawing(line, nullptr));

    std::vector<std::uint8_t> written;
    std::u16string error;
    CHECK(session.toBytes(&written, &error));
    CHECK(error.empty());

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.drawings.size(), 1u);
    CHECK_EQ(again.drawings.at(0).kind, v8::mxl::DrawingKind::Line);
    CHECK_EQ(again.drawings.at(0).id, 1);
}

V8_TEST(mxl_writer_rebuild_keeps_drawing_record) {
    // Настоящий макет с линиями: нетронутые рисунки переживают пересборку
    // байт в байт (записи выкладываются как пришли).
    const std::vector<std::uint8_t> original = measuredMxl();
    v8::mxl::Document document;
    CHECK(parse(original, &document));
    CHECK_EQ(document.drawings.size(), 1u);

    v8::mxl::WriteOptions options;
    options.forceRebuild = true;
    std::vector<std::uint8_t> written;
    CHECK(v8::mxl::writeBytes(document, original, false, options, &written, nullptr));

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.drawings.size(), 1u);
    CHECK_EQ(again.drawings.at(0).raw, document.drawings.at(0).raw);
}

V8_TEST(mxl_writer_picture_document_is_stable) {
    // Макет с картинкой, собранный нашим писателем, читается обратно и
    // пересобирается в те же байты: таблица картинок стоит на месте платформы
    // (сразу за цветами), а запись рисунка несёт индекс и способ вписывания.
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::createEmpty(0, 0, &session, nullptr));
    const std::vector<std::uint8_t> image = {0x41, 0x42, 0x43};
    CHECK_EQ(session.addPicture(image, nullptr), 1);
    v8::mxl::Drawing drawing =
        v8::mxl::drawingForRange(v8::mxl::DrawingKind::Picture, {0, 0}, {1, 1});
    drawing.picture = 1;
    CHECK(session.addDrawing(drawing, nullptr));

    std::vector<std::uint8_t> first;
    std::u16string error;
    CHECK(session.toBytes(&first, &error));
    CHECK(error.empty());

    v8::mxl::Document parsed;
    CHECK(parse(first, &parsed));
    v8::mxl::WriteOptions options;
    options.forceRebuild = true;
    std::vector<std::uint8_t> second;
    CHECK(v8::mxl::writeBytes(parsed, first, false, options, &second, &error));
    CHECK(error.empty());
    CHECK(first == second);
}

V8_TEST(mxl_writer_adds_picture_and_drawing) {
    // Новая картинка и рисунок к ней в пустом макете: таблица картинок
    // появляется на своём месте (сразу за цветами), рисунок ссылается на неё.
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::createEmpty(0, 0, &session, nullptr));
    const std::vector<std::uint8_t> image = {0x41, 0x42, 0x43}; // base64 "QUJD"
    const int picture = session.addPicture(image, nullptr);
    CHECK_EQ(picture, 1);

    v8::mxl::Drawing drawing =
        v8::mxl::drawingForRange(v8::mxl::DrawingKind::Picture, {0, 0}, {1, 1});
    drawing.picture = picture;
    CHECK(session.addDrawing(drawing, nullptr));

    std::vector<std::uint8_t> written;
    std::u16string error;
    CHECK(session.toBytes(&written, &error));
    CHECK(error.empty());

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.pictures.size(), 1u);
    CHECK(again.pictures.at(0).data == image);
    CHECK(again.layout.pictures.found());
    CHECK_EQ(again.layout.pictures.begin, again.layout.colors.end);
    CHECK_EQ(again.drawings.size(), 1u);
    CHECK_EQ(again.drawings.at(0).kind, v8::mxl::DrawingKind::Picture);
    CHECK_EQ(again.drawings.at(0).picture, 1);
    CHECK_EQ(again.drawings.at(0).pictureSize, 1);

    const std::string text(written.begin(), written.end());
    CHECK(text.find("{4,3,") != std::string::npos);
    CHECK(text.find("#base64:QUJD") != std::string::npos);
    CHECK(text.find(",1,1,1,0}") != std::string::npos); // номер, картинка, способ, авто
}

V8_TEST(mxl_writer_writes_high_format_mask_as_unsigned) {
    // Маска со старшим битом пишется десятичным числом, а не отрицательным:
    // иначе платформа прочитает мусор.
    v8::mxl::EditSession session;
    CHECK(v8::mxl::EditSession::createEmpty(0, 0, &session, nullptr));
    v8::mxl::CellFormat format;
    format.rawFlags = 2147483648u; // только старший бит
    format.rawValues = {1};
    const int index = session.internFormat(format);
    CHECK_EQ(index, 1);

    std::vector<std::uint8_t> written;
    std::u16string error;
    CHECK(session.toBytes(&written, &error));
    CHECK(error.empty());
    const std::string text(written.begin(), written.end());
    CHECK(text.find("2147483648") != std::string::npos);
    CHECK(text.find("-2147483") == std::string::npos);

    v8::mxl::Document again;
    CHECK(parse(written, &again));
    CHECK_EQ(again.formats.size(), 1u);
    CHECK_EQ(again.formats.at(0).rawFlags, 2147483648u);
    CHECK(again.formats.at(0).hasRawBit(31));
}
