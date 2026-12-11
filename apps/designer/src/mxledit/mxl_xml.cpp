#include "mxledit/mxl_xml.h"

#include <algorithm>
#include <cstdint>
#include <optional>

#include "v8/base/string_utils.h"
#include "v8/xml/document.h"

namespace v8::mxledit {

namespace {

using v8::xml::Node;

std::u16string trim(std::u16string_view text) {
    return v8::base::trim(text);
}

/// Дети элемента с заданным локальным именем: выгрузка смешивает префиксы
/// (`v8:item`, `v8ui:style`), а `childrenNamed` сравнивает имя целиком.
std::vector<const Node*> childrenLocal(const Node& node, std::u16string_view localName) {
    std::vector<const Node*> found;
    for (const auto& child : node.children()) {
        if (child->isElement() && child->localName() == localName) {
            found.push_back(child.get());
        }
    }
    return found;
}

std::u16string childText(const Node& node, std::u16string_view localName) {
    const Node* child = node.childLocal(localName);
    return child != nullptr ? child->textContent() : std::u16string();
}

bool equalsIgnoreCase(std::u16string_view left, std::u16string_view right) {
    return v8::base::equalsIgnoreCase(left, right);
}

std::optional<std::int64_t> toInteger(std::u16string_view text) {
    const std::u16string value = trim(text);
    if (value.empty()) {
        return std::nullopt;
    }
    std::size_t index = 0;
    if (value[index] == u'-') {
        ++index;
    }
    if (index >= value.size()) {
        return std::nullopt;
    }
    std::int64_t result = 0;
    for (; index < value.size(); ++index) {
        const char16_t ch = value[index];
        if (ch < u'0' || ch > u'9') {
            return std::nullopt;
        }
        result = result * 10 + static_cast<std::int64_t>(ch - u'0');
    }
    return value[0] == u'-' ? -result : result;
}

std::optional<double> toReal(std::u16string_view text) {
    const std::u16string value = trim(text);
    if (value.empty()) {
        return std::nullopt;
    }
    const std::string utf8 = v8::base::toUtf8(value);
    try {
        std::size_t used = 0;
        const double result = std::stod(utf8, &used);
        if (used != utf8.size()) {
            return std::nullopt;
        }
        return result;
    } catch (...) {
        return std::nullopt;
    }
}

bool toBool(std::u16string_view text) {
    const std::u16string value = trim(text);
    return equalsIgnoreCase(value, u"true") || value == u"1";
}

int horizontalAlignment(std::u16string_view name) {
    const std::u16string value = trim(name);
    if (equalsIgnoreCase(value, u"Left")) {
        return 0;
    }
    if (equalsIgnoreCase(value, u"Right")) {
        return 2;
    }
    if (equalsIgnoreCase(value, u"Justify")) {
        return 4;
    }
    if (equalsIgnoreCase(value, u"Center")) {
        return 6;
    }
    return -1;
}

int verticalAlignment(std::u16string_view name) {
    const std::u16string value = trim(name);
    if (equalsIgnoreCase(value, u"Top")) {
        return 0;
    }
    if (equalsIgnoreCase(value, u"Center")) {
        return 24;
    }
    if (equalsIgnoreCase(value, u"Bottom")) {
        return 8;
    }
    return -1;
}

int textPlacement(std::u16string_view name) {
    const std::u16string value = trim(name);
    if (equalsIgnoreCase(value, u"Auto")) {
        return 0;
    }
    if (equalsIgnoreCase(value, u"Cut")) {
        return 1;
    }
    if (equalsIgnoreCase(value, u"Fill")) {
        return 2;
    }
    if (equalsIgnoreCase(value, u"Wrap")) {
        return 3;
    }
    return -1;
}

/// `SpreadsheetDocumentCellLineType` выгрузки → вид линии модели.
int lineKind(std::u16string_view name) {
    const std::u16string value = trim(name);
    if (equalsIgnoreCase(value, u"None")) {
        return 0;
    }
    if (equalsIgnoreCase(value, u"Solid")) {
        return 1;
    }
    if (equalsIgnoreCase(value, u"Dotted")) {
        return 2;
    }
    if (equalsIgnoreCase(value, u"Double")) {
        return 3;
    }
    if (equalsIgnoreCase(value, u"Dashed")) {
        return 4;
    }
    if (equalsIgnoreCase(value, u"ThinDashed")) {
        return 5;
    }
    if (equalsIgnoreCase(value, u"BoldDashed")) {
        return 6;
    }
    return 1;
}

/// Цвет выгрузки: `#RRGGBB` (COLORREF в модели), `style:…` — ссылка на стиль,
/// которую без таблицы стилей не разрешить.  Цвета собираются в таблицу
/// документа, чтобы формат ссылался на индекс, как в MXL.
int colorIndex(v8::mxl::Document* document, std::u16string_view spec) {
    const std::u16string value = trim(spec);
    if (document == nullptr || value.empty()) {
        return -1;
    }
    v8::mxl::Color color;
    if (value.front() == u'#') {
        std::uint32_t rgb = 0;
        bool ok = value.size() == 7 || value.size() == 9;
        const std::size_t first = value.size() == 9 ? 3 : 1;
        for (std::size_t i = first; ok && i < value.size(); ++i) {
            const char16_t ch = value[i];
            int digit = -1;
            if (ch >= u'0' && ch <= u'9') {
                digit = static_cast<int>(ch - u'0');
            } else if (ch >= u'a' && ch <= u'f') {
                digit = static_cast<int>(ch - u'a') + 10;
            } else if (ch >= u'A' && ch <= u'F') {
                digit = static_cast<int>(ch - u'A') + 10;
            } else {
                ok = false;
            }
            rgb = rgb * 16 + static_cast<std::uint32_t>(digit < 0 ? 0 : digit);
        }
        if (!ok) {
            return -1;
        }
        // COLORREF платформы: R | G<<8 | B<<16.
        const std::uint32_t red = (rgb >> 16) & 0xFFu;
        const std::uint32_t green = (rgb >> 8) & 0xFFu;
        const std::uint32_t blue = rgb & 0xFFu;
        color.kind = v8::mxl::Color::Kind::Rgb;
        color.rgb = red | (green << 8) | (blue << 16);
        color.rawKind = 0;
        color.rawValue = static_cast<std::int64_t>(color.rgb);
    } else if (equalsIgnoreCase(value, u"auto")) {
        color.kind = v8::mxl::Color::Kind::Auto;
    } else {
        // `style:` и имена стилей: без конфигурации это ссылка, а не цвет —
        // рендер показывает «Авто».
        color.kind = v8::mxl::Color::Kind::Style;
        color.rawKind = 3;
        color.rawValue = 0;
    }
    document->colors.push_back(color);
    return static_cast<int>(document->colors.size()) - 1;
}

/// Один локализованный текст `{lang, content}` из `<tl>`/`<format>`.
struct LocalizedText {
    std::u16string language;
    std::u16string text;
};

std::vector<LocalizedText> localizedItems(const Node& element) {
    std::vector<LocalizedText> result;
    const std::vector<const Node*> items = childrenLocal(element, u"item");
    if (!items.empty()) {
        for (const Node* item : items) {
            LocalizedText text;
            text.language = childText(*item, u"lang");
            text.text = childText(*item, u"content");
            result.push_back(std::move(text));
        }
        return result;
    }
    // Узел без обёртки `v8:item` (редкая форма) читается как текст.
    LocalizedText text;
    text.text = element.textContent();
    if (!text.text.empty()) {
        result.push_back(std::move(text));
    }
    return result;
}

/// Форматы выгрузки: индекс 1-based, как `Cell::format` и `Row::format`.
struct XmlFormat {
    v8::mxl::CellFormat format;
    int fillType = 0; // 0 Text, 1 Parameter, 2 Template
};

int fillTypeOf(std::u16string_view name) {
    const std::u16string value = trim(name);
    if (equalsIgnoreCase(value, u"Parameter")) {
        return 1;
    }
    if (equalsIgnoreCase(value, u"Template")) {
        return 2;
    }
    return 0;
}

/// Числовой/датовый формат из вложенного `<format><item>…</item></format>`.
int dataFormatIndex(v8::mxl::Document* document, const Node& formatElement) {
    const Node* dataFormat = formatElement.childLocal(u"format");
    if (dataFormat == nullptr) {
        return -1;
    }
    const std::vector<LocalizedText> items = localizedItems(*dataFormat);
    if (items.empty()) {
        return -1;
    }
    v8::mxl::DataFormat format;
    format.language = items.front().language.empty() ? u"ru" : items.front().language;
    format.pattern = items.front().text;
    document->dataFormats.push_back(std::move(format));
    return static_cast<int>(document->dataFormats.size()) - 1;
}

XmlFormat parseFormat(const Node& formatElement, v8::mxl::Document* document) {
    XmlFormat result;
    v8::mxl::CellFormat& format = result.format;

    const Node* font = formatElement.childLocal(u"font");
    if (font != nullptr) {
        const std::optional<std::int64_t> index = toInteger(font->textContent());
        if (index.has_value()) {
            format.font = *index >= 0 ? static_cast<int>(*index) : -1;
        }
    }
    const Node* height = formatElement.childLocal(u"height");
    if (height != nullptr) {
        const std::optional<std::int64_t> value = toInteger(height->textContent());
        if (value.has_value()) {
            format.height = static_cast<int>(*value);
        }
    }
    const Node* width = formatElement.childLocal(u"width");
    if (width != nullptr) {
        const std::optional<std::int64_t> value = toInteger(width->textContent());
        if (value.has_value()) {
            format.width = static_cast<int>(*value);
        }
    }
    const Node* hAlign = formatElement.childLocal(u"horizontalAlignment");
    if (hAlign != nullptr) {
        format.hAlign = horizontalAlignment(hAlign->textContent());
    }
    const Node* vAlign = formatElement.childLocal(u"verticalAlignment");
    if (vAlign != nullptr) {
        format.vAlign = verticalAlignment(vAlign->textContent());
    }
    const Node* placement = formatElement.childLocal(u"textPlacement");
    if (placement != nullptr) {
        format.textControl = textPlacement(placement->textContent());
    }
    const Node* orientation = formatElement.childLocal(u"orientation");
    if (orientation != nullptr) {
        const std::optional<std::int64_t> value = toInteger(orientation->textContent());
        if (value.has_value()) {
            format.orientation = static_cast<int>(*value);
        }
    }
    const Node* pattern = formatElement.childLocal(u"pattern");
    if (pattern != nullptr) {
        const std::optional<std::int64_t> value = toInteger(pattern->textContent());
        if (value.has_value()) {
            format.pattern = static_cast<int>(*value);
        }
    }
    const Node* markNegatives = formatElement.childLocal(u"markNegatives");
    if (markNegatives != nullptr) {
        format.markNegatives = toBool(markNegatives->textContent());
    }
    const Node* fillType = formatElement.childLocal(u"fillType");
    if (fillType != nullptr) {
        result.fillType = fillTypeOf(fillType->textContent());
    }
    const std::pair<const char16_t*, int*> colors[] = {
        {u"textColor", &format.textColor},
        {u"backColor", &format.bgColor},
        {u"patternColor", &format.patternColor},
        {u"borderColor", &format.bordersColor},
    };
    for (const auto& [name, target] : colors) {
        if (const Node* color = formatElement.childLocal(name)) {
            *target = colorIndex(document, color->textContent());
        }
    }
    const Node* border = formatElement.childLocal(u"border");
    if (border != nullptr) {
        const std::optional<std::int64_t> value = toInteger(border->textContent());
        if (value.has_value()) {
            format.borderLeft = static_cast<int>(*value);
            format.borderTop = static_cast<int>(*value);
            format.borderRight = static_cast<int>(*value);
            format.borderBottom = static_cast<int>(*value);
        }
    }
    const std::pair<const char16_t*, int*> borders[] = {
        {u"leftBorder", &format.borderLeft},
        {u"topBorder", &format.borderTop},
        {u"rightBorder", &format.borderRight},
        {u"bottomBorder", &format.borderBottom},
    };
    for (const auto& [name, target] : borders) {
        if (const Node* line = formatElement.childLocal(name)) {
            const std::optional<std::int64_t> value = toInteger(line->textContent());
            if (value.has_value()) {
                *target = static_cast<int>(*value);
            }
        }
    }
    format.numberFormat = dataFormatIndex(document, formatElement);
    return result;
}

/// Одна ячейка выгрузки: `<c><i>5</i><c><f>7</f><tl>…</tl></c></c>`.
v8::mxl::Cell parseCell(const Node& content, const std::vector<XmlFormat>& formats) {
    v8::mxl::Cell cell;
    if (const Node* format = content.childLocal(u"f")) {
        const std::optional<std::int64_t> index = toInteger(format->textContent());
        if (index.has_value()) {
            cell.format = static_cast<int>(*index);
        }
    }
    int fillType = 0;
    if (cell.format > 0 && static_cast<std::size_t>(cell.format) <= formats.size()) {
        fillType = formats[static_cast<std::size_t>(cell.format - 1)].fillType;
    }
    if (const Node* parameter = content.childLocal(u"parameter")) {
        cell.fill = v8::mxl::CellFill::Parameter;
        cell.text = trim(parameter->textContent());
        cell.language.clear();
    } else if (const Node* text = content.childLocal(u"tl")) {
        const std::vector<LocalizedText> items = localizedItems(*text);
        if (!items.empty()) {
            cell.text = items.front().text;
            cell.language = items.front().language;
        }
        cell.fill = fillType == 2 ? v8::mxl::CellFill::Template : v8::mxl::CellFill::Text;
    }
    if (const Node* details = content.childLocal(u"detailParameter")) {
        cell.details = details->textContent();
    }
    return cell;
}

int integerValue(const Node* node, int fallback) {
    if (node == nullptr) {
        return fallback;
    }
    const std::optional<std::int64_t> value = toInteger(node->textContent());
    return value.has_value() ? static_cast<int>(*value) : fallback;
}

// ---- рисунки и картинки ----------------------------------------------------

/// Base64 из выгрузки: строки переносятся по ширине столбца, переводы строк и
/// прочие пробелы внутри не значат ничего.
std::vector<std::uint8_t> decodeBase64(std::u16string_view text) {
    std::vector<std::uint8_t> result;
    int accumulator = 0;
    int bits = 0;
    for (const char16_t ch : text) {
        int value = -1;
        if (ch >= u'A' && ch <= u'Z') {
            value = static_cast<int>(ch - u'A');
        } else if (ch >= u'a' && ch <= u'z') {
            value = static_cast<int>(ch - u'a') + 26;
        } else if (ch >= u'0' && ch <= u'9') {
            value = static_cast<int>(ch - u'0') + 52;
        } else if (ch == u'+') {
            value = 62;
        } else if (ch == u'/') {
            value = 63;
        } else if (ch == u'=') {
            break;
        } else {
            continue; // переводы строк, пробелы, отступы
        }
        accumulator = (accumulator << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            result.push_back(static_cast<std::uint8_t>((accumulator >> bits) & 0xFF));
        }
    }
    return result;
}

/// `<picture><index>0</index><picture t="false">…</picture></picture>`: либо
/// встроенные байты, либо ссылка на картинку платформы.
v8::mxl::Picture parsePicture(const Node& element) {
    v8::mxl::Picture picture;
    const Node* data = element.childLocal(u"picture");
    if (data == nullptr) {
        return picture;
    }
    picture.ref = data->attributeValue(u"ref");
    if (picture.ref.empty()) {
        picture.data = decodeBase64(data->textContent());
    }
    return picture;
}

v8::mxl::DrawingKind drawingKindOf(std::u16string_view name) {
    const std::u16string value = trim(name);
    if (equalsIgnoreCase(value, u"Line")) {
        return v8::mxl::DrawingKind::Line;
    }
    if (equalsIgnoreCase(value, u"Rectangle")) {
        return v8::mxl::DrawingKind::Rectangle;
    }
    if (equalsIgnoreCase(value, u"Text")) {
        return v8::mxl::DrawingKind::Text;
    }
    if (equalsIgnoreCase(value, u"Picture")) {
        return v8::mxl::DrawingKind::Picture;
    }
    return v8::mxl::DrawingKind::Other;
}

/// `<drawing>`: вид, номер, формат, начало и конец в клетках со смещениями
/// (смещения — в 1/288 дюйма), авторасширение, способ вписывания картинки.
v8::mxl::Drawing parseDrawing(const Node& element) {
    v8::mxl::Drawing drawing;
    drawing.kind = drawingKindOf(childText(element, u"drawingType"));
    drawing.id = integerValue(element.childLocal(u"id"), 0);
    drawing.format = integerValue(element.childLocal(u"formatIndex"), 0);
    drawing.colStart = integerValue(element.childLocal(u"beginColumn"), 0);
    drawing.rowStart = integerValue(element.childLocal(u"beginRow"), 0);
    drawing.offsetLeft = integerValue(element.childLocal(u"beginColumnOffset"), 0);
    drawing.offsetTop = integerValue(element.childLocal(u"beginRowOffset"), 0);
    drawing.colEnd = integerValue(element.childLocal(u"endColumn"), 0);
    drawing.rowEnd = integerValue(element.childLocal(u"endRow"), 0);
    drawing.offsetRight = integerValue(element.childLocal(u"endColumnOffset"), 0);
    drawing.offsetBottom = integerValue(element.childLocal(u"endRowOffset"), 0);
    drawing.autoSize = toBool(childText(element, u"autoSize"));
    drawing.pictureSize =
        equalsIgnoreCase(trim(childText(element, u"pictureSize")), u"RealSize") ? 0 : 1;
    drawing.picture = integerValue(element.childLocal(u"pictureIndex"), -1);
    if (drawing.kind == v8::mxl::DrawingKind::Text) {
        if (const Node* text = element.childLocal(u"text")) {
            const std::vector<LocalizedText> items = localizedItems(*text);
            if (!items.empty()) {
                drawing.text = items.front().text;
            }
        }
    }
    return drawing;
}

} // namespace

bool parseTemplateXml(std::u16string_view text, v8::mxl::Document* document,
                      std::vector<std::u16string>* warnings, std::u16string* error) {
    if (document == nullptr) {
        if (error != nullptr) {
            *error = u"Не передан приёмник документа";
        }
        return false;
    }
    *document = v8::mxl::Document();
    if (warnings != nullptr) {
        warnings->clear();
    }
    const std::optional<v8::xml::XmlDocument> xml = v8::xml::XmlDocument::parse(text, nullptr);
    if (!xml.has_value()) {
        if (error != nullptr) {
            *error = u"XML-выгрузка не разобрана: файл не является корректным XML";
        }
        return false;
    }
    const Node* root = xml->documentElement();
    if (root == nullptr || !equalsIgnoreCase(root->localName(), u"document")) {
        if (error != nullptr) {
            *error = u"XML-выгрузка не является табличным документом: корень не <document>";
        }
        return false;
    }

    document->valid = true;
    document->versionMajor = 8;
    document->versionMinor = 1;
    document->versionSub = 12;

    // Таблица линий: `<line width="…" gap="…"><style>Solid|None</style></line>`.
    for (const Node* line : childrenLocal(*root, u"line")) {
        v8::mxl::LineStyle style;
        style.thickness = integerValue(line->childLocal(u"width"), 1);
        if (const Node* kind = line->childLocal(u"style")) {
            style.kind = lineKind(kind->textContent());
        }
        document->lines.push_back(std::move(style));
    }
    // Шрифты: размер выгрузки в пунктах, модель — в десятых долях пункта.
    for (const Node* font : childrenLocal(*root, u"font")) {
        v8::mxl::FontSpec spec;
        spec.family = font->attributeValue(u"faceName");
        if (const std::optional<double> height = toReal(font->attributeValue(u"height"))) {
            spec.sizeTenthPt = static_cast<int>(*height * 10.0 + 0.5);
        }
        spec.bold = toBool(font->attributeValue(u"bold"));
        spec.italic = toBool(font->attributeValue(u"italic"));
        spec.underline = toBool(font->attributeValue(u"underline"));
        spec.strikeout = toBool(font->attributeValue(u"strikeout"));
        document->fonts.push_back(std::move(spec));
    }
    // Таблица форматов: индекс записи — 1-based номер, как в ссылках `<f>`.
    std::vector<XmlFormat> formats;
    for (const Node* format : childrenLocal(*root, u"format")) {
        formats.push_back(parseFormat(*format, document));
    }
    document->formats.reserve(formats.size());
    for (const XmlFormat& format : formats) {
        document->formats.push_back(format.format);
    }

    // Группы колонок: блок без `id` — по умолчанию, с `id` — дополнительная.
    std::vector<std::u16string> groupIds;
    for (const Node* columns : childrenLocal(*root, u"columns")) {
        v8::mxl::ColumnGroup group;
        group.guid = trim(childText(*columns, u"id"));
        for (const Node* item : childrenLocal(*columns, u"columnsItem")) {
            const int column = integerValue(item->childLocal(u"index"), -1);
            int format = 0;
            if (const Node* columnNode = item->childLocal(u"column")) {
                format = integerValue(columnNode->childLocal(u"formatIndex"), 0);
            }
            if (column >= 0) {
                group.columns.emplace_back(column, format);
            }
        }
        if (group.guid.empty()) {
            document->defaultGroup = std::move(group);
        } else {
            document->extraGroups.push_back(std::move(group));
            groupIds.push_back(document->extraGroups.back().guid);
        }
    }

    // Строки: `<rowsItem><index>…</index><indexTo>…</indexTo><row>…</row>`.
    for (const Node* item : childrenLocal(*root, u"rowsItem")) {
        const int firstRow = integerValue(item->childLocal(u"index"), -1);
        if (firstRow < 0) {
            continue;
        }
        const int lastRow = integerValue(item->childLocal(u"indexTo"), firstRow);
        const Node* rowNode = item->childLocal(u"row");
        if (rowNode == nullptr) {
            continue;
        }
        const bool empty = rowNode->childLocal(u"empty") != nullptr &&
                           toBool(rowNode->childLocal(u"empty")->textContent());
        const int rowFormat = integerValue(rowNode->childLocal(u"formatIndex"), 0);
        const std::u16string groupId = trim(childText(*rowNode, u"columnsID"));
        int groupIndex = -1;
        for (std::size_t i = 0; i < groupIds.size(); ++i) {
            if (!groupId.empty() && groupIds[i] == groupId) {
                groupIndex = static_cast<int>(i);
                break;
            }
        }
        for (int rowIndex = firstRow; rowIndex <= lastRow; ++rowIndex) {
            v8::mxl::Row row;
            row.index = rowIndex;
            row.format = rowFormat;
            if (!empty) {
                int column = -1;
                for (const Node* slot : childrenLocal(*rowNode, u"c")) {
                    if (const Node* index = slot->childLocal(u"i")) {
                        column = integerValue(index, column + 1);
                    } else {
                        ++column;
                    }
                    const Node* content = slot->childLocal(u"c");
                    if (content == nullptr || column < 0) {
                        continue;
                    }
                    row.cells.emplace_back(column, parseCell(*content, formats));
                }
            }
            document->rows.push_back(std::move(row));
            if (groupIndex >= 0) {
                document->rowGroups.emplace_back(rowIndex, groupIndex);
            }
        }
    }

    // Объединения: `<merge><r>…</r><c>…</c><w>…</w><h>…</h></merge>`.
    for (const Node* merge : childrenLocal(*root, u"merge")) {
        v8::mxl::Merge value;
        value.left = integerValue(merge->childLocal(u"c"), 0);
        value.top = integerValue(merge->childLocal(u"r"), 0);
        const int width = std::max(1, integerValue(merge->childLocal(u"w"), 1));
        const int height = std::max(1, integerValue(merge->childLocal(u"h"), 1));
        value.right = value.left + width - 1;
        value.bottom = value.top + height - 1;
        document->merges.push_back(value);
    }

    // Именованные области: `<namedItem><name/><area><type/><beginRow/>…</area>`.
    for (const Node* item : childrenLocal(*root, u"namedItem")) {
        const Node* area = item->childLocal(u"area");
        v8::mxl::NamedArea named;
        named.name = trim(childText(*item, u"name"));
        if (named.name.empty()) {
            continue;
        }
        const std::u16string type = area != nullptr ? trim(childText(*area, u"type")) : u"";
        if (equalsIgnoreCase(type, u"Rows")) {
            named.type = v8::mxl::NamedArea::Type::Rows;
        } else if (equalsIgnoreCase(type, u"Columns")) {
            named.type = v8::mxl::NamedArea::Type::Columns;
        } else if (equalsIgnoreCase(type, u"Rectangle")) {
            named.type = v8::mxl::NamedArea::Type::Rectangle;
        } else {
            named.type = v8::mxl::NamedArea::Type::Unknown;
        }
        if (area != nullptr) {
            named.top = integerValue(area->childLocal(u"beginRow"), -1);
            named.bottom = integerValue(area->childLocal(u"endRow"), -1);
            named.left = integerValue(area->childLocal(u"beginColumn"), -1);
            named.right = integerValue(area->childLocal(u"endColumn"), -1);
        }
        document->namedAreas.push_back(std::move(named));
    }

    // Картинки: таблица `<picture><index>…</index><picture>base64</picture>`.
    for (const Node* picture : childrenLocal(*root, u"picture")) {
        document->pictures.push_back(parsePicture(*picture));
    }

    // Рисунки: линия, прямоугольник, надпись и картинка.
    for (const Node* drawing : childrenLocal(*root, u"drawing")) {
        document->drawings.push_back(parseDrawing(*drawing));
    }

    if (warnings != nullptr) {
        if (root->childLocal(u"printSettings") != nullptr) {
            warnings->push_back(u"Параметры печати из выгрузки пока не переносятся.");
        }
    }
    return true;
}

} // namespace v8::mxledit
