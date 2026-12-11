// Запись табличного документа 1С: подстановка блоков модели в исходное дерево.

#include "v8/mxl/mxl_writer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "v8/base/guid.h"
#include "v8/base/string_utils.h"
#include "v8/metadata/cf_text.h"
#include "v8/mxl/mxl_validate.h"

namespace v8::mxl {
namespace {

using v8::metadata::cf::TextNode;

// Тело пустого макета, которое пишет сама платформа (8.3.27): снято с объекта
// CommonTemplate, созданного из выгрузки конфигурации с пустым Template.xml,
// затем `/UpdateDBCfg` и `1cd payload` — 568 байт с заголовком. Отсюда берутся
// служебные поля корня, назначение которых не измерено, и порядок блоков при
// нулевом содержимом: таблиц форматов, шрифтов и форматов данных нет (одно
// число 0), цветов два — ссылки на стиль, блока рисунков нет (`0,0` и четыре
// нуля), таблица линий — `{0}`.
constexpr const char16_t* kEmptyBody =
    u"{8,1,12,\r\n{\"ru\",\"ru\",1,1,\"ru\",\"Русский\",\"Русский\",0},\r\n{0},\r\n{0},0,"
    u"\r\n{0,0},\r\n{0,0},\r\n{0,0},\r\n{0,0},\r\n{0,0},\r\n{0,0},0,2,0,"
    u"\r\n{1,0,00000000-0000-0000-0000-000000000000,0},0,0,0,0,0,0,0,0,0,"
    u"\r\n{0},\r\n{0},\r\n{0},\r\n{0},\"\","
    u"\r\n{\r\n{0,6,6,\r\n{\"N\",1000},7,\r\n{\"N\",1000},8,\r\n{\"N\",1000},9,"
    u"\r\n{\"N\",1000},10,\r\n{\"N\",1000},11,\r\n{\"N\",1000}\r\n}\r\n},"
    u"\r\n{0,-1,-1,-1,-1,00000000-0000-0000-0000-000000000000},0,0,0,0,0,0,0,1,0,1,"
    u"0,0,0,0,0,2,\r\n{3,3,\r\n{-1}\r\n},\r\n{3,3,\r\n{-3}\r\n},0,0,0,\"\",0,"
    u"\r\n{3,0,0,100,1,1,0,1,1,0,0,0,0,0,0,0,0,0,0,0,0,\"\",0,0,0,0,0,0,0},"
    u"\r\n{0},0,0,0,1,0,0,0}";

// Места блоков в теле пустого макета (индексы детей корня).
RootLayout emptyLayout() {
    RootLayout layout;
    layout.version.set(0, 3);
    layout.rows.set(15, 16);
    layout.defaultGroup.set(16, 17);
    layout.rowsCountAgain.set(17, 18);
    layout.extraGroups.set(18, 19);
    layout.rowGroups.set(19, 20);
    // У рисунков в пустом макете только метка и число: четыре нуля за ними —
    // группировки и разрывы страниц (vg, hg, разрывы по строкам и по колонкам).
    layout.drawings.set(20, 22);
    layout.rowGroupings.set(22, 23);
    layout.columnGroupings.set(23, 24);
    layout.rowBreaks.set(24, 25);
    layout.columnBreaks.set(25, 26);
    layout.merges.set(26, 27);
    layout.lines.set(5, 6);
    layout.namedAreas.set(29, 30);
    layout.printSettings.set(31, 32);
    layout.formats.set(43, 44);
    layout.fonts.set(44, 45);
    layout.dataFormats.set(45, 46);
    layout.colors.set(48, 51);
    // Пустая таблица картинок — одиночный `0` сразу за цветами: у платформы
    // это место блока, и добавленная картинка заменяет этот ноль.
    layout.pictures.set(51, 52);
    layout.children = 65;
    return layout;
}

bool fail(std::u16string* error, std::u16string_view text) {
    if (error != nullptr) {
        *error = std::u16string(text);
    }
    return false;
}

std::u16string numberText(int value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

TextNode number(int value) {
    TextNode node;
    node.kind = TextNode::Kind::Value;
    node.value = numberText(value);
    return node;
}

TextNode text(std::u16string_view value) {
    TextNode node;
    node.kind = TextNode::Kind::String;
    node.value = std::u16string(value);
    return node;
}

// 1С пишет GUID без кавычек — как отдельное значение, а не строку.
TextNode guidText(std::u16string_view value) {
    TextNode node;
    node.kind = TextNode::Kind::Value;
    node.value = std::u16string(value);
    return node;
}

TextNode list(std::vector<TextNode> children) {
    TextNode node;
    node.kind = TextNode::Kind::List;
    node.children = std::move(children);
    return node;
}

// Текст 1С, пришедший из файла, возвращается как узел без пересборки.
bool parseRecord(std::u16string_view payload, TextNode* node) {
    if (payload.empty()) {
        return false;
    }
    v8::metadata::cf::TextError error;
    return v8::metadata::cf::parseText(payload, *node, &error);
}

// ---- блоки ---------------------------------------------------------------

// Ячейка: незнакомая модель запись выкладывается как пришла, иначе собирается
// из полей — порядок полей замерен (маркер, формат, расшифровка, доп. строка,
// локализованный текст, завершающее поле).
TextNode cellNode(const Cell& cell) {
    TextNode raw;
    if (!cell.raw.empty() && parseRecord(cell.raw, &raw)) {
        return raw;
    }

    const int marker = cellMarker(cell);
    std::vector<TextNode> fields;
    fields.push_back(number(marker));
    fields.push_back(number(cell.format));
    if ((marker & 4) != 0) {
        fields.push_back(text(cell.details));
    }
    if ((marker & 8) != 0) {
        fields.push_back(text(cell.extra));
    }
    if ((marker & 16) != 0) {
        fields.push_back(list({number(1), number(1),
                               list({text(cell.language), text(cell.text)})}));
        fields.push_back(number(cell.dataFormat));
    }
    return list(std::move(fields));
}

TextNode formatNode(const CellFormat& format) {
    std::vector<TextNode> fields;
    // Маска — 32-битное число: старший бит в записи платформы — это
    // 2147483648…4294967295, а не отрицательное int.
    const std::string maskText = std::to_string(static_cast<std::uint32_t>(format.rawFlags));
    TextNode mask;
    mask.kind = TextNode::Kind::Value;
    mask.value = std::u16string(maskText.begin(), maskText.end());
    fields.push_back(std::move(mask));
    for (const int value : format.rawValues) {
        if (value == CellFormat::kUnparsedValue) {
            // Нечисловое значение маски модель не воспроизводит; такой формат
            // остаётся как пришёл только через сырую запись выше.
            fields.push_back(number(0));
            continue;
        }
        fields.push_back(number(value));
    }
    return list(std::move(fields));
}

TextNode fontNode(const FontSpec& font) {
    TextNode raw;
    if (!font.edited && !font.raw.empty() && parseRecord(font.raw, &raw)) {
        return raw;
    }
    std::u16string family = font.family.empty() ? std::u16string(u"Arial") : font.family;
    const int weight = font.bold ? 700 : 400;
    // Позиции записи замерены: 3 — кегль, 7 — насыщенность, 8/9/10 — наклон,
    // подчёркивание и зачёркивание (их же читает читатель). Остальные позиции
    // (2, 4…6, 11…15, 17, 18) в замерах постоянны.
    return list({number(7), number(0), number(575), number(font.sizeTenthPt), number(0),
                 number(0), number(0), number(weight), number(font.italic ? 1 : 0),
                 number(font.underline ? 1 : 0), number(font.strikeout ? 1 : 0), number(0),
                 number(0), number(0), number(0), number(0), text(family), number(1),
                 number(100)});
}

TextNode dataFormatNode(const DataFormat& format) {
    TextNode raw;
    if (!format.edited && !format.raw.empty() && parseRecord(format.raw, &raw)) {
        return raw;
    }
    if (format.pattern.empty()) {
        return list({number(1), number(0)});
    }
    return list({number(1), number(1), list({text(format.language), text(format.pattern)})});
}

TextNode colorNode(const Color& color) {
    if (color.kind == Color::Kind::Rgb) {
        return list({number(3), number(0),
                     list({number(static_cast<int>(color.rgb & 0xFFFFFFu))})});
    }
    return list({number(3), number(color.rawKind),
                 list({number(static_cast<int>(color.rawValue))})});
}

// Значащая строка без кавычек: `#base64:…` и GUID платформа пишет как
// значение, а не как строку.
TextNode valueText(std::u16string_view value) {
    TextNode node;
    node.kind = TextNode::Kind::Value;
    node.value = std::u16string(value);
    return node;
}

std::u16string base64Encode(const std::vector<std::uint8_t>& data) {
    static constexpr char16_t kAlphabet[] =
        u"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::u16string out;
    out.reserve((data.size() + 2) / 3 * 4);
    std::size_t i = 0;
    while (i + 3 <= data.size()) {
        const std::uint32_t chunk = (static_cast<std::uint32_t>(data[i]) << 16) |
                                    (static_cast<std::uint32_t>(data[i + 1]) << 8) |
                                    static_cast<std::uint32_t>(data[i + 2]);
        out.push_back(kAlphabet[(chunk >> 18) & 0x3Fu]);
        out.push_back(kAlphabet[(chunk >> 12) & 0x3Fu]);
        out.push_back(kAlphabet[(chunk >> 6) & 0x3Fu]);
        out.push_back(kAlphabet[chunk & 0x3Fu]);
        i += 3;
    }
    const std::size_t rest = data.size() - i;
    if (rest == 1) {
        const std::uint32_t chunk = static_cast<std::uint32_t>(data[i]) << 16;
        out.push_back(kAlphabet[(chunk >> 18) & 0x3Fu]);
        out.push_back(kAlphabet[(chunk >> 12) & 0x3Fu]);
        out.append(u"==");
    } else if (rest == 2) {
        const std::uint32_t chunk = (static_cast<std::uint32_t>(data[i]) << 16) |
                                    (static_cast<std::uint32_t>(data[i + 1]) << 8);
        out.push_back(kAlphabet[(chunk >> 18) & 0x3Fu]);
        out.push_back(kAlphabet[(chunk >> 12) & 0x3Fu]);
        out.push_back(kAlphabet[(chunk >> 6) & 0x3Fu]);
        out.push_back(u'=');
    }
    return out;
}

// Запись таблицы картинок.  Замер платформы 8.3.27 на макетах БП: встроенная
// картинка — `{4,3,{0},"",-1,-1,0,{ {#base64:<данные>} },0,""}` — данные лежат
// двумя уровнями списков, за ними ещё два поля.  Один уровень и отсутствие
// хвоста платформа не принимает («Ошибка формата потока»).  Ссылка на картинку
// платформы — `{4,1,{0,<guid>},,-1,-1,1,0,}`; нетронутая запись выкладывается
// как пришла, собирать её моделью незачем.
TextNode pictureNode(const Picture& picture) {
    TextNode raw;
    if (!picture.edited && !picture.raw.empty() && parseRecord(picture.raw, &raw)) {
        return raw;
    }
    std::vector<TextNode> fields;
    fields.push_back(number(4));
    fields.push_back(number(3));
    fields.push_back(list({number(0)}));
    fields.push_back(text(u""));
    fields.push_back(number(-1));
    fields.push_back(number(-1));
    fields.push_back(number(0));
    fields.push_back(
        list({list({valueText(u"#base64:" + base64Encode(picture.data))})}));
    fields.push_back(number(0));
    fields.push_back(text(u""));
    return list(std::move(fields));
}

TextNode groupNode(const ColumnGroup& group, int tag) {
    std::vector<TextNode> fields;
    fields.push_back(number(tag));
    fields.push_back(number(0));
    fields.push_back(guidText(group.guid.empty() ? v8::base::Guid::generate().toString()
                                                 : group.guid));
    fields.push_back(number(static_cast<int>(group.columns.size())));
    for (const auto& column : group.columns) {
        fields.push_back(number(column.first));
        fields.push_back(number(column.second));
    }
    return list(std::move(fields));
}

// Вид области в записи: 1 — строки, 2 — колонки, 3 — прямоугольник (замер
// платформы 8.3.27 на макете Т-61: «ЛицеваяСторона» — {1,{-1,0,-1,44,…}},
// «Год1» — {1,{3,0,52,1,52,…}}).  Незнакомый вид пишется прямоугольником.
int areaKindNumber(NamedArea::Type type) {
    switch (type) {
    case NamedArea::Type::Rows:
        return 1;
    case NamedArea::Type::Columns:
        return 2;
    case NamedArea::Type::Rectangle:
        return 3;
    case NamedArea::Type::Unknown:
        break;
    }
    return 3;
}

// Запись области — {1, {<вид>, лево, верх, право, низ, guid}, 0}; имя стоит
// рядом отдельным ребёнком списка областей.  Вид нужен платформе: без него
// (или с чужим числом) она область при загрузке выбрасывает.
TextNode areaNode(const NamedArea& area) {
    return list({number(1),
                 list({number(areaKindNumber(area.type)), number(area.left), number(area.top),
                       number(area.right), number(area.bottom),
                       guidText(area.guid.empty() ? v8::base::Guid::generate().toString()
                                                  : area.guid)}),
                 number(0)});
}

// ---- чтение исходных блоков ----------------------------------------------

// Первое число исходного блока: метка группы колонок, маркер рисунков и т.п.
// Модель такие метки не хранит — их берут из исходника. Метка бывает и самим
// ребёнком корня (маркер рисунков), и первым ребёнком списка (метка группы).
int labelNumber(const TextNode& root, const Block& block, int fallback) {
    if (!block.found() || block.begin < 0 ||
        static_cast<std::size_t>(block.begin) >= root.children.size()) {
        return fallback;
    }
    const TextNode& node = root.children[static_cast<std::size_t>(block.begin)];
    const TextNode* value = node.isList() ? node.child(0) : &node;
    if (value == nullptr || !value->isScalar()) {
        return fallback;
    }
    bool ok = false;
    const std::int64_t parsed = value->toInteger(&ok);
    return ok ? static_cast<int>(parsed) : fallback;
}

// ---- сборка блоков -------------------------------------------------------

using Children = std::vector<TextNode>;

Children rowsChildren(const Document& document) {
    Children children;
    children.push_back(number(document.rowCount()));
    for (const Row& row : document.rows) {
        children.push_back(number(row.index));
        children.push_back(number(row.format));
        children.push_back(number(static_cast<int>(row.cells.size())));
        for (const auto& cell : row.cells) {
            children.push_back(number(cell.first));
            children.push_back(cellNode(cell.second));
        }
    }
    return children;
}

Children formatsChildren(const Document& document) {
    Children children;
    children.push_back(number(static_cast<int>(document.formats.size())));
    for (const CellFormat& format : document.formats) {
        children.push_back(formatNode(format));
    }
    return children;
}

Children fontsChildren(const Document& document) {
    Children children;
    children.push_back(number(static_cast<int>(document.fonts.size())));
    for (const FontSpec& font : document.fonts) {
        children.push_back(fontNode(font));
    }
    return children;
}

Children dataFormatsChildren(const Document& document) {
    Children children;
    children.push_back(number(static_cast<int>(document.dataFormats.size())));
    for (const DataFormat& format : document.dataFormats) {
        children.push_back(dataFormatNode(format));
    }
    return children;
}

Children colorsChildren(const Document& document) {
    Children children;
    children.push_back(number(static_cast<int>(document.colors.size())));
    for (const Color& color : document.colors) {
        children.push_back(colorNode(color));
    }
    return children;
}

Children picturesChildren(const Document& document) {
    Children children;
    children.push_back(number(static_cast<int>(document.pictures.size())));
    for (const Picture& picture : document.pictures) {
        children.push_back(pictureNode(picture));
    }
    return children;
}

Children mergesChildren(const Document& document) {
    // Объединения — один ребёнок корня: {<число>, <запись>, …}.
    std::vector<TextNode> record;
    record.push_back(number(static_cast<int>(document.merges.size())));
    for (const Merge& merge : document.merges) {
        record.push_back(list({number(merge.left), number(merge.top), number(merge.right),
                               number(merge.bottom), number(0)}));
    }
    return Children{list(std::move(record))};
}

Children groupsChildren(const Document& document, const RootLayout& layout, const TextNode& root,
                        int defaultTag) {
    Children children;
    // Группа, дубль числа строк, дополнительные группы, пары «строка → группа».
    if (layout.defaultGroup.found()) {
        children.push_back(groupNode(document.defaultGroup,
                                     labelNumber(root, layout.defaultGroup, defaultTag)));
    }
    if (layout.rowsCountAgain.found()) {
        children.push_back(number(document.rowCount()));
    }
    if (layout.extraGroups.found()) {
        children.push_back(number(static_cast<int>(document.extraGroups.size())));
        for (const ColumnGroup& group : document.extraGroups) {
            children.push_back(groupNode(group, labelNumber(root, layout.defaultGroup, defaultTag)));
        }
    }
    if (layout.rowGroups.found()) {
        children.push_back(number(static_cast<int>(document.rowGroups.size())));
        for (const auto& pair : document.rowGroups) {
            children.push_back(number(pair.first));
            children.push_back(number(pair.second));
        }
    }
    return children;
}

// Запись рисунка.  Замер платформы 8.3.27 (объект CommonTemplate с рисунками,
// выгруженным платформой): запись состоит из ячейки, номера вида, начала
// (колонка, строка, смещение колонки, смещение строки), конца (колонка, строка,
// смещение колонки, смещение строки), номера рисунка и признака авторасширения:
//   прямоугольник — {{0,86},2,1,1,0,0,2,3,0,0,101,0}
//   надпись       — {{16,86,{1,1,{"ru","Надпись"}},0},3,1,5,60,30,1,5,160,200,102,1}
// Смещения — в 1/288 дюйма от левой/верхней границы своей клетки.  Нетронутый рисунок
// писатель выкладывает записью `raw`: так незнакомые виду поля (и будущие
// способы вписывания картинки, которых в замерах только `RealSize`/`Stretch`)
// переживают правку соседних объектов.
TextNode drawingNode(const Drawing& drawing, int id) {
    TextNode raw;
    if (!drawing.edited && !drawing.raw.empty() && parseRecord(drawing.raw, &raw)) {
        return raw;
    }
    std::vector<TextNode> cell;
    cell.push_back(number(drawing.kind == DrawingKind::Text ? 16 : 0));
    cell.push_back(number(drawing.format));
    if (drawing.kind == DrawingKind::Text) {
        cell.push_back(list({number(1), number(1),
                             list({text(u"ru"), text(drawing.text)})}));
        cell.push_back(number(0));
    }
    std::vector<TextNode> fields;
    fields.push_back(list(std::move(cell)));
    fields.push_back(number(drawingTypeNumber(drawing.kind)));
    fields.push_back(number(drawing.colStart));
    fields.push_back(number(drawing.rowStart));
    fields.push_back(number(drawing.offsetLeft));
    fields.push_back(number(drawing.offsetTop));
    fields.push_back(number(drawing.colEnd));
    fields.push_back(number(drawing.rowEnd));
    fields.push_back(number(drawing.offsetRight));
    fields.push_back(number(drawing.offsetBottom));
    fields.push_back(number(id));
    if (drawing.kind == DrawingKind::Picture) {
        // У картинки между номером и авторасширением стоят индекс в таблице
        // картинок и способ вписывания (замер платформы 8.3.27):
        // `{{0,71},5,1,31,27,39,32,86,42,0,5,1,1,0}` — номер 5, картинка 1,
        // растянуть (1), без авторасширения.
        fields.push_back(number(drawing.picture > 0 ? drawing.picture : 0));
        fields.push_back(number(drawing.pictureSize));
    }
    fields.push_back(number(drawing.autoSize ? 1 : 0));
    return list(std::move(fields));
}

Children drawingsChildren(const Document& document) {
    // Первое число блока — наибольший номер рисунка в документе: у макета с
    // рисунками 5 и 6 стоит 6, у нашего с 101 и 102 — 102, у пустого — 0.
    // Рисункам без номера он выдаётся здесь, по порядку.
    int maxId = 0;
    for (const Drawing& drawing : document.drawings) {
        maxId = std::max(maxId, drawing.id);
    }
    std::vector<int> ids;
    ids.reserve(document.drawings.size());
    for (const Drawing& drawing : document.drawings) {
        if (drawing.id > 0) {
            ids.push_back(drawing.id);
            continue;
        }
        ids.push_back(++maxId);
    }
    Children children;
    children.push_back(number(maxId));
    children.push_back(number(static_cast<int>(document.drawings.size())));
    for (std::size_t i = 0; i < document.drawings.size(); ++i) {
        children.push_back(drawingNode(document.drawings[i], ids[i]));
    }
    return children;
}

Children linesChildren(const Document& document) {
    Children children;
    children.push_back(number(static_cast<int>(document.lines.size())));
    for (const LineStyle& line : document.lines) {
        children.push_back(number(1));
        children.push_back(
            list({number(4), number(0), list({number(0)}), number(line.kind),
                  number(line.thickness), number(0),
                  guidText(line.guid.empty() ? v8::base::Guid::generate().toString()
                                             : line.guid),
                  number(0)}));
        children.push_back(number(0));
    }
    // В замере таблица линий — один ребёнок корня.
    return Children{list(std::move(children))};
}

Children areasChildren(const Document& document) {
    std::vector<TextNode> record;
    record.push_back(number(static_cast<int>(document.namedAreas.size())));
    for (const NamedArea& area : document.namedAreas) {
        record.push_back(text(area.name));
        record.push_back(areaNode(area));
    }
    return Children{list(std::move(record))};
}

Children printChildren(const Document& document) {
    const PrintSettings& settings = document.printSettings;
    std::vector<TextNode> pairs;
    const auto addString = [&pairs](int key, std::u16string_view value) {
        pairs.push_back(number(key));
        pairs.push_back(list({text(u"S"), text(value)}));
    };
    const auto addNumber = [&pairs](int key, int value) {
        pairs.push_back(number(key));
        pairs.push_back(list({text(u"N"), number(value)}));
    };
    if (!settings.pageSize.empty()) {
        addString(0, settings.pageSize);
    }
    addNumber(1, settings.orientation);
    addNumber(2, settings.scale);
    addNumber(6, static_cast<int>(settings.topMarginMm * 100.0 + 0.5));
    addNumber(7, static_cast<int>(settings.bottomMarginMm * 100.0 + 0.5));
    addNumber(8, static_cast<int>(settings.leftMarginMm * 100.0 + 0.5));
    addNumber(9, static_cast<int>(settings.rightMarginMm * 100.0 + 0.5));
    addNumber(10, static_cast<int>(settings.headerMm * 100.0 + 0.5));
    addNumber(11, static_cast<int>(settings.footerMm * 100.0 + 0.5));
    if (settings.pageWidthMm > 0) {
        addNumber(16, settings.pageWidthMm);
    }
    if (settings.pageHeightMm > 0) {
        addNumber(17, settings.pageHeightMm);
    }

    // Запись: {маска, число пар, ключ, значение, ключ, значение, …} — первый
    // ключ идёт сразу за числом пар, отдельного поля для него нет.
    std::vector<TextNode> record;
    record.push_back(number(0)); // маска
    record.push_back(number(static_cast<int>(pairs.size() / 2)));
    for (TextNode& node : pairs) {
        record.push_back(std::move(node));
    }
    return Children{list({list(std::move(record))})};
}

// Заголовок группировки — локализованная строка в той же форме, что у текста
// ячейки: `{1, есть, {язык, текст}}`; пустой — `{1,0}`.
TextNode localizedText(std::u16string_view value) {
    if (value.empty()) {
        return list({number(1), number(0)});
    }
    return list({number(1), number(1), list({text(u"ru"), text(value)})});
}

// Запись группировки: {начало, конец, уровень, заголовок, свёрнута, выравнивание}.
// Замер платформы 8.3.27 на макете с 826 группировками: ровно шесть полей, а
// уровень пересчитывается из порядка объявления.  Поэтому запись собирается из
// модели целиком — иначе свёрнутость, изменённая правкой, терялась бы в исходной
// записи.
TextNode groupingNode(const Grouping& grouping) {
    return list({number(grouping.begin), number(grouping.end), number(grouping.level),
                 localizedText(grouping.title), number(grouping.expanded ? 0 : 1),
                 number(grouping.headerPlacement)});
}

// Таблица группировок: <N> и N пар «запись, -1» — плоские дети корня.
// Завершающий -1 платформа ставит у каждой группировки (замер 2026-12-11);
// модель его не хранит.
Children groupingsChildren(const std::vector<Grouping>& groupings) {
    Children children;
    children.push_back(number(static_cast<int>(groupings.size())));
    for (const Grouping& grouping : groupings) {
        children.push_back(groupingNode(grouping));
        children.push_back(number(-1));
    }
    return children;
}

// Разрывы по строкам: <N> и N позиций.
Children rowBreaksChildren(const std::vector<PageBreak>& breaks) {
    Children children;
    children.push_back(number(static_cast<int>(breaks.size())));
    for (const PageBreak& pageBreak : breaks) {
        children.push_back(number(pageBreak.position));
    }
    return children;
}

// Разрывы по колонкам: <N> и N пар (позиция, второе поле записи).
Children columnBreaksChildren(const std::vector<PageBreak>& breaks) {
    Children children;
    children.push_back(number(static_cast<int>(breaks.size())));
    for (const PageBreak& pageBreak : breaks) {
        children.push_back(number(pageBreak.position));
        children.push_back(number(pageBreak.extra));
    }
    return children;
}

struct Replacement {
    Block where;
    Children children;
};

void substitute(TextNode* root, const std::vector<Replacement>& replacements) {
    std::vector<Replacement> ordered = replacements;
    // С конца, чтобы номера детей впереди не съезжали.
    std::sort(ordered.begin(), ordered.end(),
              [](const Replacement& left, const Replacement& right) {
                  return left.where.begin > right.where.begin;
              });
    for (const Replacement& replacement : ordered) {
        if (!replacement.where.found()) {
            continue;
        }
        const std::size_t begin = static_cast<std::size_t>(replacement.where.begin);
        const std::size_t end = static_cast<std::size_t>(
            std::max(replacement.where.end, replacement.where.begin));
        if (begin > root->children.size() || end > root->children.size()) {
            continue;
        }
        root->children.erase(root->children.begin() + static_cast<std::ptrdiff_t>(begin),
                             root->children.begin() + static_cast<std::ptrdiff_t>(end));
        root->children.insert(root->children.begin() + static_cast<std::ptrdiff_t>(begin),
                              replacement.children.begin(), replacement.children.end());
    }
}

} // namespace

std::u16string buildBody(const Document& document, std::u16string* error) {
    if (!document.valid) {
        fail(error, u"Документ не разобран");
        return std::u16string();
    }
    // Документ создан с нуля — основой служит тело пустого макета платформы.
    const bool fromScratch = document.originalRoot.empty();
    TextNode root;
    const std::u16string_view source =
        fromScratch ? std::u16string_view(kEmptyBody) : std::u16string_view(document.originalRoot);
    if (!parseRecord(source, &root) || !root.isList()) {
        fail(error, fromScratch ? u"Тело пустого макета не читается"
                                : u"Исходное дерево документа не читается");
        return std::u16string();
    }

    const RootLayout empty = fromScratch ? emptyLayout() : RootLayout{};
    const RootLayout& layout = fromScratch ? empty : document.layout;
    // Рисунки без места в дереве записать некуда: блок у платформы стоит
    // строго между парами «строка → группа» и незнакомыми нулями, и вставить
    // его «куда-нибудь» значит испортить файл.  Читатель запоминает место и
    // при нуле рисунков, поэтому случай возможен только для незнакомой
    // раскладки корня — тогда честнее отказать.
    if (!document.drawings.empty() && !layout.drawings.found()) {
        fail(error, u"В макете не найдено место блока рисунков");
        return std::u16string();
    }
    std::vector<Replacement> replacements;
    replacements.push_back({layout.rows, rowsChildren(document)});
    replacements.push_back({layout.formats, formatsChildren(document)});
    replacements.push_back({layout.fonts, fontsChildren(document)});
    replacements.push_back({layout.dataFormats, dataFormatsChildren(document)});
    replacements.push_back({layout.colors, colorsChildren(document)});
    // Таблица картинок меняется только правкой: нетронутый блок переносится из
    // исходного дерева.  Место — сразу за цветами; в макете без картинок блока
    // нет, и он вставляется на это место.
    if (document.picturesEdited) {
        if (layout.pictures.found()) {
            replacements.push_back({layout.pictures, picturesChildren(document)});
        } else if (!document.pictures.empty()) {
            if (!layout.colors.found()) {
                fail(error, u"В макете не найдено место таблицы картинок");
                return std::u16string();
            }
            Block afterColors;
            afterColors.set(layout.colors.end, layout.colors.end);
            replacements.push_back({afterColors, picturesChildren(document)});
        }
    }
    replacements.push_back({layout.merges, mergesChildren(document)});
    replacements.push_back({layout.drawings, drawingsChildren(document)});
    // Группировки и разрывы страниц: без места в дереве их писать некуда, а
    // вставить «куда-нибудь» — испортить файл (у разрывов это место после
    // рисунков, у группировок — перед ними).
    const bool hasGroupings =
        !document.rowGroupings.empty() || !document.columnGroupings.empty();
    const bool hasRowBreaks = !document.rowBreaks.empty();
    const bool hasColumnBreaks = !document.columnBreaks.empty();
    if (hasGroupings && (!layout.rowGroupings.found() || !layout.columnGroupings.found())) {
        fail(error, u"В макете не найдено место таблицы группировок");
        return std::u16string();
    }
    if ((hasRowBreaks || hasColumnBreaks) &&
        (!layout.rowBreaks.found() || !layout.columnBreaks.found())) {
        fail(error, u"В макете не найдено место таблицы разрывов страниц");
        return std::u16string();
    }
    if (layout.rowGroupings.found() && layout.columnGroupings.found()) {
        replacements.push_back({layout.rowGroupings, groupingsChildren(document.rowGroupings)});
        replacements.push_back(
            {layout.columnGroupings, groupingsChildren(document.columnGroupings)});
    }
    if (layout.rowBreaks.found() && layout.columnBreaks.found()) {
        replacements.push_back({layout.rowBreaks, rowBreaksChildren(document.rowBreaks)});
        replacements.push_back({layout.columnBreaks, columnBreaksChildren(document.columnBreaks)});
    }
    replacements.push_back({layout.lines, linesChildren(document)});
    replacements.push_back({layout.namedAreas, areasChildren(document)});
    // Блок печати заменяется только после правки: набор ключей у платформы
    // свой, и пересборка нетронутого блока меняла бы файл без причины.
    if (document.printSettings.valid && document.printSettings.edited &&
        layout.printSettings.found()) {
        replacements.push_back({layout.printSettings, printChildren(document)});
    }

    // Раскладка колонок и пары «строка → группа» лежат в нескольких соседних
    // блоках: заменяем диапазон от группы по умолчанию до пар включительно.
    if (layout.defaultGroup.found() && layout.rowGroups.found()) {
        Block span;
        span.set(layout.defaultGroup.begin, layout.rowGroups.end);
        replacements.push_back({span, groupsChildren(document, layout, root, 18)});
    }

    // Два блока не описываются моделью целиком (картинки и незнакомые поля):
    // они остаются в исходном дереве как есть.

    substitute(&root, replacements);
    return v8::metadata::cf::serializeText1C(root);
}

bool writeBytes(const Document& document, std::span<const std::uint8_t> original,
                bool changed, const WriteOptions& options, std::vector<std::uint8_t>* out,
                std::u16string* error) {
    if (out == nullptr) {
        return fail(error, u"Не передан результат");
    }
    out->clear();
    if (error != nullptr) {
        error->clear();
    }

    if (!changed && options.preserveUnchangedBytes && !options.forceRebuild && !original.empty()) {
        out->assign(original.begin(), original.end());
        return true;
    }

    const std::vector<Issue> issues = validate(document);
    if (hasErrors(issues)) {
        std::u16string message = u"Документ не записан: " + summarize(issues) + u".";
        for (const Issue& issue : issues) {
            if (!issue.isError()) {
                continue;
            }
            message += u"\n  " + issue.text;
        }
        return fail(error, message);
    }

    std::u16string bodyError;
    const std::u16string body = buildBody(document, &bodyError);
    if (body.empty()) {
        return fail(error, bodyError);
    }

    std::vector<std::uint8_t> bytes;
    bytes.reserve(16 + body.size() * 2);
    for (const char ch : std::string("MOXCEL")) {
        bytes.push_back(static_cast<std::uint8_t>(ch));
    }
    bytes.push_back(0); // байт резерва после сигнатуры
    const auto pushWord = [&bytes](int value) {
        bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
        bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    };
    pushWord(8);
    pushWord(1);
    pushWord(options.versionSub > 0 ? options.versionSub : document.versionSub);
    bytes.push_back(0xEF);
    bytes.push_back(0xBB);
    bytes.push_back(0xBF);

    const std::string utf8 = v8::base::toUtf8(body);
    bytes.insert(bytes.end(), utf8.begin(), utf8.end());
    *out = std::move(bytes);
    return true;
}

} // namespace v8::mxl
