// Ported from qtv8reader (MIT), original: src/core/MxlReader.cpp.

#include "v8/mxl/mxl_reader.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/metadata/cf_text.h"

namespace v8::mxl {
namespace {

using v8::metadata::cf::TextError;
using v8::metadata::cf::TextNode;

constexpr std::size_t kRowsStartIndex = 15;
constexpr int kMaxRows = 1'000'000;
constexpr int kMaxCells = 100'000;

const TextNode* childAt(const TextNode& node, std::size_t index) {
    return node.child(index);
}

// Целое из узла; значение вне диапазона int считается нечисловым.
bool nodeInt(const TextNode* node, int* value) {
    if (node == nullptr) {
        return false;
    }
    bool ok = false;
    const std::int64_t parsed = node->toInteger(&ok);
    if (!ok || parsed < (std::numeric_limits<int>::min)() ||
        parsed > (std::numeric_limits<int>::max)()) {
        return false;
    }
    if (value != nullptr) {
        *value = static_cast<int>(parsed);
    }
    return true;
}

bool intAt(const TextNode& list, std::size_t index, int* value) {
    return nodeInt(childAt(list, index), value);
}

// Маска формата — 32-битное число: у платформы встречается установленный
// старший бит (запись `{2147483807,…}`), а как int это уже отрицательное
// значение.  Поэтому маска читается отдельно, без проверки на int.
bool maskValue(const TextNode* node, std::uint32_t* mask) {
    if (node == nullptr) {
        return false;
    }
    bool ok = false;
    const std::int64_t parsed = node->toInteger(&ok);
    if (!ok || parsed < 0 || parsed > 4294967295LL) {
        return false;
    }
    if (mask != nullptr) {
        *mask = static_cast<std::uint32_t>(parsed);
    }
    return true;
}

int intOr(const TextNode& list, std::size_t index, int fallback = 0) {
    int value = fallback;
    return intAt(list, index, &value) ? value : fallback;
}

std::int64_t parseInt64(std::u16string_view text, bool* ok) {
    TextNode node;
    node.value = std::u16string(text);
    return node.toInteger(ok);
}

bool startsWith(std::u16string_view text, std::u16string_view prefix) {
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool isNumberString(std::u16string_view value) {
    if (value.empty()) {
        return false;
    }
    const std::u16string trimmed = v8::base::trim(value);
    if (trimmed.empty()) {
        return false;
    }
    std::size_t index = 0;
    if (trimmed.front() == u'-' || trimmed.front() == u'+') {
        index = 1;
    }
    if (index >= trimmed.size()) {
        return false;
    }
    for (std::size_t i = index; i < trimmed.size(); ++i) {
        const char16_t ch = trimmed[i];
        if (ch < u'0' || ch > u'9') {
            return false;
        }
    }
    return true;
}

bool isGuidString(std::u16string_view value) {
    return v8::metadata::cf::isGuidText(value);
}

std::u16string compactText(const TextNode& node) {
    v8::metadata::cf::TextWriteOptions options;
    options.multilineFrom = 0;
    options.indentWidth = 0;
    return v8::metadata::cf::serializeText(node, options);
}

Cell cellFromValue(const TextNode& fields, bool keepRaw = false) {
    Cell cell;
    int marker = 0;
    if (!nodeInt(childAt(fields, 0), &marker)) {
        return cell;
    }
    cell.rawMarker = marker;
    if (keepRaw) {
        // Запись целиком: писатель выкладывает её, если маркер модели незнаком.
        cell.raw = compactText(fields);
    }

    int format = 0;
    if (nodeInt(childAt(fields, 1), &format) && format > 0) {
        cell.format = format;
    }

    std::size_t next = 2;
    if ((marker & 2) != 0) {
        const TextNode* typed = childAt(fields, next);
        if (typed != nullptr && typed->isList() && typed->children.size() >= 2) {
            if (typed->child(0) != nullptr && typed->child(0)->scalar() == u"S") {
                cell.text =
                    typed->child(1) != nullptr ? typed->child(1)->scalar() : std::u16string();
            }
        }
        ++next;
    }
    if ((marker & 4) != 0) {
        const TextNode* details = childAt(fields, next);
        if (details != nullptr && details->isString()) {
            cell.details = details->value;
        }
        ++next;
    }
    if ((marker & 8) != 0) {
        const TextNode* extra = childAt(fields, next);
        if (extra != nullptr && extra->isString()) {
            cell.extra = extra->value;
        } else if (extra != nullptr && extra->isScalar()) {
            cell.extra = extra->value;
        }
        ++next;
    }
    if ((marker & 16) != 0) {
        // {1, <есть текст>, {<язык>, "<текст>"}}: у параметра язык пуст.
        const TextNode* localized = childAt(fields, next);
        int hasText = 0;
        if (localized != nullptr && localized->isList() &&
            nodeInt(childAt(*localized, 1), &hasText) && hasText == 1) {
            const TextNode* pair = childAt(*localized, 2);
            if (pair != nullptr && pair->isList() && pair->children.size() >= 2) {
                const TextNode* language = childAt(*pair, 0);
                const TextNode* text = childAt(*pair, 1);
                if (language != nullptr && language->isScalar()) {
                    cell.language = language->value;
                }
                if (text != nullptr && text->isScalar()) {
                    cell.text = text->value;
                }
            }
        }
        ++next;
        // Завершающее поле ячейки с битом 16/24: в замерах всегда 0, назначение
        // не измерено, поэтому хранится как есть.
        int trailing = 0;
        const TextNode* value = childAt(fields, next);
        if (value != nullptr && nodeInt(value, &trailing) && trailing >= 0) {
            cell.dataFormat = trailing;
        }
    }

    if (!cell.text.empty()) {
        if (cell.language.empty()) {
            cell.fill = CellFill::Parameter;
        } else if (looksLikeTemplate(cell.text)) {
            cell.fill = CellFill::Template;
        }
    }
    return cell;
}


struct RowsParseResult {
    bool ok = false;
    std::vector<Row> rows;
    std::size_t startIndex = 0;
    std::size_t endIndex = 0;
};

RowsParseResult parseRows(const TextNode& root, std::size_t start) {
    RowsParseResult result;
    result.startIndex = start;
    int rowCount = 0;
    if (!intAt(root, start, &rowCount) || rowCount < 0 || rowCount > kMaxRows) {
        return result;
    }

    std::size_t index = start + 1;
    int previous = -1;
    result.rows.reserve(static_cast<std::size_t>(rowCount));
    for (int r = 0; r < rowCount; ++r) {
        int rowIndex = 0;
        int rowFormat = 0;
        int cellCount = 0;
        if (!intAt(root, index, &rowIndex) || !intAt(root, index + 1, &rowFormat) ||
            !intAt(root, index + 2, &cellCount)) {
            return result;
        }
        if (rowIndex <= previous || rowIndex < 0) {
            return result;
        }
        if (cellCount < 0 || cellCount > kMaxCells) {
            return result;
        }
        previous = rowIndex;
        index += 3;

        Row row;
        row.index = rowIndex;
        row.format = rowFormat > 0 ? rowFormat : 0;
        row.cells.reserve(static_cast<std::size_t>(cellCount));
        for (int c = 0; c < cellCount; ++c) {
            int column = 0;
            if (!intAt(root, index, &column)) {
                return result;
            }
            const TextNode* cellNode = childAt(root, index + 1);
            if (cellNode == nullptr || !cellNode->isList()) {
                return result;
            }
            row.cells.emplace_back(column, cellFromValue(*cellNode, true));
            index += 2;
        }
        result.rows.push_back(std::move(row));
    }

    result.endIndex = index;
    // Пустой макет — это 0 строк: блок строк найден, если за ним стоит группа
    // колонок (иначе число 0 в преамбуле можно спутать с блоком строк).
    if (result.rows.empty()) {
        const TextNode* next = childAt(root, index);
        int columns = 0;
        result.ok = next != nullptr && next->isList() && next->children.size() >= 4 &&
                    nodeInt(childAt(*next, 3), &columns) && columns >= 0 &&
                    next->children.size() == 4 + 2 * static_cast<std::size_t>(columns);
    } else {
        result.ok = true;
    }
    return result;
}

bool columnGroupFromValue(const TextNode& node, ColumnGroup* group) {
    if (!node.isList() || node.children.size() < 4) {
        return false;
    }
    int count = 0;
    if (!intAt(node, 3, &count) || count < 0) {
        return false;
    }
    const std::size_t expected = 4 + 2 * static_cast<std::size_t>(count);
    if (node.children.size() != expected) {
        return false;
    }

    ColumnGroup parsed;
    // Третий ребёнок — опознаватель группы; у 1С он GUID.
    const TextNode* guid = childAt(node, 2);
    if (guid != nullptr && guid->isScalar()) {
        parsed.guid = guid->value;
    }
    parsed.columns.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        int column = 0;
        int format = 0;
        const std::size_t base = 4 + 2 * static_cast<std::size_t>(i);
        if (!intAt(node, base, &column) || !intAt(node, base + 1, &format)) {
            return false;
        }
        if (column < 0 || format < 0) {
            return false;
        }
        parsed.columns.emplace_back(column, format);
    }
    *group = std::move(parsed);
    return true;
}

CellFormat formatFromValue(const TextNode& node) {
    CellFormat format;
    std::uint32_t flags = 0;
    if (!node.isList() || !maskValue(childAt(node, 0), &flags)) {
        return format;
    }
    format.rawFlags = flags;

    std::size_t valueIndex = 1;
    // У формата платформы бывает установлен и старший бит (31): маска читается
    // как 32-битное число, а не как int.
    for (int bit = 0; bit < 32; ++bit) {
        const std::uint32_t mask = std::uint32_t{1} << static_cast<unsigned>(bit);
        if ((flags & mask) == 0) {
            continue;
        }
        int value = 0;
        const bool hasValue = nodeInt(childAt(node, valueIndex), &value);
        ++valueIndex;
        // Значение на каждый установленный бит: нечисловое запоминается меткой,
        // чтобы позиции в rawValues не съезжали.
        format.rawValues.push_back(hasValue ? value : CellFormat::kUnparsedValue);
        if (!hasValue || value < 0) {
            continue;
        }
        switch (bit) {
        case 0:
            format.font = value;
            break;
        case 1:
            format.borderLeft = value;
            break;
        case 2:
            format.borderTop = value;
            break;
        case 3:
            format.borderRight = value;
            break;
        case 4:
            format.borderBottom = value;
            break;
        case 5:
            format.bordersColor = value;
            break;
        case 6:
            format.height = value;
            break;
        case 7:
            format.width = value;
            break;
        case 8:
            format.hAlign = value;
            break;
        case 9:
            format.vAlign = value;
            break;
        case 10:
            format.textColor = value;
            break;
        case 11:
            format.bgColor = value;
            break;
        case 12:
            format.pattern = value;
            break;
        case 13:
            format.patternColor = value;
            break;
        case 14:
            format.textControl = value;
            break;
        case 18:
            format.orientation = value;
            break;
        case 21:
            // Отметка отрицательных чисел (измерено: бит 21 у форматов с
            // числовым форматом и markNegatives в выгрузке платформы).
            format.markNegatives = value != 0;
            break;
        case 24:
            // Числовой/датовый формат ячейки: значение — 0-базный индекс в
            // таблице форматов данных (измерено правкой бита в макете и
            // выгрузкой платформы).
            format.numberFormat = value;
            break;
        default:
            break;
        }
    }
    return format;
}

FontSpec fontFromValue(const TextNode& node) {
    FontSpec font;
    if (!node.isList() || node.children.size() < 3) {
        return font;
    }
    int tag = 0;
    if (!nodeInt(childAt(node, 0), &tag) || (tag != 6 && tag != 7)) {
        return font;
    }
    // Позиции, которых модель не знает (в замерах 2, 4…6, 8…15, 17, 18),
    // переносятся этой записью.
    font.raw = compactText(node);

    int kind = 0;
    nodeInt(childAt(node, 1), &kind);
    if (kind == 0) {
        const int height = intOr(node, 3, 0);
        if (height > 0) {
            font.sizeTenthPt = height;
        }
        font.bold = intOr(node, 7, 0) >= 600;
        font.italic = intOr(node, 8, 0) != 0;
        font.underline = intOr(node, 9, 0) != 0;
        font.strikeout = intOr(node, 10, 0) != 0;
    } else {
        int flags = 0;
        nodeInt(childAt(node, 2), &flags);
        std::size_t valueIndex = 3;
        const TextNode* firstValue = childAt(node, valueIndex);
        if (firstValue != nullptr && firstValue->isList()) {
            ++valueIndex;
        }
        const auto take = [&](bool present, bool* isString, std::u16string* stringValue) -> bool {
            if (!present) {
                return false;
            }
            const TextNode* value = childAt(node, valueIndex++);
            if (value == nullptr) {
                return false;
            }
            if (isString != nullptr) {
                *isString = value->isString();
            }
            if (stringValue != nullptr && value->isScalar()) {
                *stringValue = value->value;
            }
            return true;
        };
        const auto takeInt = [&](bool present) -> int {
            bool isString = false;
            std::u16string value;
            if (!take(present, &isString, &value) || isString) {
                return 0;
            }
            bool ok = false;
            const std::int64_t parsed = parseInt64(value, &ok);
            return ok ? static_cast<int>(parsed) : 0;
        };

        constexpr int kFamily = 1;
        constexpr int kHeight = 2;
        constexpr int kWeight = 4;
        constexpr int kItalic = 8;
        constexpr int kUnderline = 16;
        constexpr int kStrikeout = 32;

        if ((flags & kFamily) != 0) {
            bool isString = false;
            std::u16string value;
            if (take(true, &isString, &value) && isString) {
                font.family = value;
            }
        }
        if ((flags & kHeight) != 0) {
            const int height = takeInt(true);
            if (height > 0) {
                font.sizeTenthPt = height;
            }
        }
        if ((flags & kWeight) != 0) {
            font.bold = takeInt(true) >= 600;
        }
        if ((flags & kItalic) != 0) {
            font.italic = takeInt(true) != 0;
        }
        if ((flags & kUnderline) != 0) {
            font.underline = takeInt(true) != 0;
        }
        if ((flags & kStrikeout) != 0) {
            font.strikeout = takeInt(true) != 0;
        }
    }

    // Полная запись: имя шрифта ищется среди строковых полей хвоста.
    if (font.family.empty()) {
        for (std::size_t i = 11; i < node.children.size(); ++i) {
            const TextNode& value = node.children[i];
            if (!value.isString()) {
                continue;
            }
            const std::u16string text = v8::base::trim(value.value);
            if (text.empty() || isNumberString(text) || isGuidString(text)) {
                continue;
            }
            if (text == u"ru" || text == u"en") {
                continue;
            }
            font.family = text;
            break;
        }
    }
    if (font.family.empty()) {
        font.family = u"Arial";
    }
    return font;
}

bool colorFromValue(const TextNode& node, Color* color) {
    if (!node.isList() || node.children.size() < 3) {
        return false;
    }
    int tag = 0;
    if (!intAt(node, 0, &tag) || tag != 3) {
        return false;
    }
    int kind = 0;
    if (!intAt(node, 1, &kind)) {
        return false;
    }
    const TextNode* valueNode = childAt(node, 2);
    if (valueNode == nullptr || !valueNode->isList() || valueNode->children.empty()) {
        return false;
    }
    int value = 0;
    if (!nodeInt(childAt(*valueNode, 0), &value)) {
        return false;
    }

    Color parsed;
    parsed.rawKind = kind;
    parsed.rawValue = value;
    if (kind == 0 && value >= 0 && value <= 0xFFFFFF) {
        parsed.kind = Color::Kind::Rgb;
        parsed.rgb = static_cast<std::uint32_t>(value);
    } else if (kind != 0) {
        // Ссылка на стиль конфигурации: в замере kind 3 со значениями -1 и -3.
        // RGB не подставляется — при записи остаётся ссылка.
        parsed.kind = Color::Kind::Style;
    } else {
        parsed.kind = Color::Kind::Auto;
    }
    *color = parsed;
    return true;
}

bool findColorTable(const TextNode& root, std::size_t start, std::vector<Color>* colors,
                    Block* block) {
    for (std::size_t i = start; i + 1 < root.children.size(); ++i) {
        int count = 0;
        if (!intAt(root, i, &count) || count <= 0 || count > 10000) {
            continue;
        }
        const std::size_t countSize = static_cast<std::size_t>(count);
        if (i + countSize >= root.children.size()) {
            continue;
        }

        std::vector<Color> parsed;
        parsed.reserve(countSize);
        bool ok = true;
        for (std::size_t k = 0; k < countSize; ++k) {
            Color color;
            if (!colorFromValue(root.children[i + 1 + k], &color)) {
                ok = false;
                break;
            }
            parsed.push_back(color);
        }
        if (ok) {
            *colors = std::move(parsed);
            if (block != nullptr) {
                block->set(static_cast<int>(i), static_cast<int>(i + 1 + countSize));
            }
            return true;
        }
    }
    return false;
}

bool lineFromRecord(const TextNode& record, LineStyle* line) {
    if (!record.isList() || record.children.size() < 5) {
        return false;
    }
    int tag = 0;
    int zero = 0;
    if (!intAt(record, 0, &tag) || tag != 4 || !intAt(record, 1, &zero) || zero != 0) {
        return false;
    }
    int kind = 0;
    int thickness = 0;
    if (!intAt(record, 3, &kind) || !intAt(record, 4, &thickness)) {
        return false;
    }
    line->kind = std::max(0, kind);
    line->thickness = std::max(0, thickness);
    // Опознаватель линии: в замере один и тот же guid у обеих записей.
    const TextNode* guid = childAt(record, 6);
    if (guid != nullptr && guid->isScalar()) {
        line->guid = guid->value;
    }
    return true;
}

bool findLineTable(const TextNode& root, std::vector<LineStyle>* lines, Block* block) {
    for (std::size_t i = 0; i < root.children.size(); ++i) {
        const TextNode& field = root.children[i];
        if (!field.isList() || field.children.empty()) {
            continue;
        }
        int count = 0;
        if (!nodeInt(childAt(field, 0), &count) || count < 1 || count > 100000) {
            continue;
        }
        const std::size_t countSize = static_cast<std::size_t>(count);
        if (field.children.size() != 1 + 3 * countSize) {
            continue;
        }
        std::vector<LineStyle> parsed;
        parsed.reserve(countSize);
        bool ok = true;
        for (std::size_t k = 0; k < countSize; ++k) {
            const TextNode* record = childAt(field, 2 + 3 * k);
            LineStyle line;
            if (record == nullptr || !lineFromRecord(*record, &line)) {
                ok = false;
                break;
            }
            parsed.push_back(line);
        }
        if (ok && !parsed.empty()) {
            *lines = std::move(parsed);
            if (block != nullptr) {
                block->set(static_cast<int>(i), static_cast<int>(i) + 1);
            }
            return true;
        }
    }
    return false;
}

bool drawingFromValue(const TextNode& node, Drawing* drawing) {
    if (!node.isList() || node.children.size() < 11) {
        return false;
    }
    const TextNode* cellLike = childAt(node, 0);
    if (cellLike == nullptr || !cellLike->isList()) {
        return false;
    }

    int kindNumber = 0;
    if (!intAt(node, 1, &kindNumber)) {
        return false;
    }

    Drawing parsed;
    parsed.kind = drawingKindFromNumber(kindNumber);
    parsed.raw = compactText(node);
    const Cell cell = cellFromValue(*cellLike);
    parsed.format = cell.format;
    parsed.text = cell.text;
    parsed.colStart = std::max(0, intOr(node, 2, 0));
    parsed.rowStart = std::max(0, intOr(node, 3, 0));
    parsed.offsetLeft = std::max(0, intOr(node, 4, 0));
    parsed.offsetTop = std::max(0, intOr(node, 5, 0));
    parsed.colEnd = std::max(0, intOr(node, 6, 0));
    parsed.rowEnd = std::max(0, intOr(node, 7, 0));
    parsed.offsetRight = std::max(0, intOr(node, 8, 0));
    parsed.offsetBottom = std::max(0, intOr(node, 9, 0));
    parsed.id = std::max(0, intOr(node, 10, 0));
    // Хвост записи рисунка.  У линии, прямоугольника и надписи последнее поле —
    // авторасширение (`{…,id,autoSize}`); у картинки между номером и
    // авторасширением стоят индекс картинки и способ вписывания.  Замер
    // платформы 8.3.27 на макетах БП: `{…,5,1,1,0}` — номер 5, картинка 1,
    // растянуть (1), без авторасширения; у штрихкода способ 0 (реальный размер).
    if (parsed.kind == DrawingKind::Picture) {
        parsed.picture = intOr(node, 11, -1);
        parsed.pictureSize = intOr(node, 12, 1);
        parsed.autoSize = intOr(node, 13, 0) != 0;
    } else {
        parsed.autoSize = intOr(node, 11, 0) != 0;
    }
    *drawing = std::move(parsed);
    return true;
}

bool isAsciiSpace(char16_t ch) {
    return ch == u' ' || ch == u'\t' || ch == u'\n' || ch == u'\r' || ch == u'\v' || ch == u'\f';
}

int base64Value(char16_t ch) {
    if (ch >= u'A' && ch <= u'Z') {
        return static_cast<int>(ch - u'A');
    }
    if (ch >= u'a' && ch <= u'z') {
        return static_cast<int>(ch - u'a') + 26;
    }
    if (ch >= u'0' && ch <= u'9') {
        return static_cast<int>(ch - u'0') + 52;
    }
    if (ch == u'+') {
        return 62;
    }
    if (ch == u'/') {
        return 63;
    }
    return -1;
}

// Base64: декодер Qt (fromBase64) по умолчанию пропускает посторонние
// символы, поэтому декодер здесь такой же терпимый: неалфавитные символы
// игнорируются, символ '=' завершает данные.
bool decodeBase64(std::u16string_view payload, std::vector<std::uint8_t>* result) {
    std::uint32_t buffer = 0;
    int bits = 0;
    std::vector<std::uint8_t> bytes;
    bytes.reserve(payload.size() * 3 / 4);
    for (const char16_t ch : payload) {
        if (ch == u'=') {
            break;
        }
        const int value = base64Value(ch);
        if (value < 0) {
            continue;
        }
        buffer = (buffer << 6) | static_cast<std::uint32_t>(value);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<std::uint8_t>((buffer >> bits) & 0xFFu));
        }
    }
    if (bytes.empty()) {
        return false;
    }
    *result = std::move(bytes);
    return true;
}

// Значение вида "#base64:<данные>" или "#data:<данные>".
bool decodeBase64Value(std::u16string_view value, std::vector<std::uint8_t>* result) {
    std::u16string payload = v8::base::trim(value);
    if (startsWith(payload, u"#base64:")) {
        payload.erase(0, 8);
    } else if (startsWith(payload, u"#data:")) {
        payload.erase(0, 6);
    } else {
        return false;
    }

    std::u16string compact;
    compact.reserve(payload.size());
    for (const char16_t ch : payload) {
        if (!isAsciiSpace(ch)) {
            compact.push_back(ch);
        }
    }
    if (compact.empty()) {
        return false;
    }
    return decodeBase64(compact, result);
}

bool isGuidText(std::u16string_view value) {
    if (value.size() != 36) {
        return false;
    }
    for (std::size_t i = 0; i < value.size(); ++i) {
        const char16_t ch = value[i];
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash) {
            if (ch != u'-') {
                return false;
            }
            continue;
        }
        const bool hex = (ch >= u'0' && ch <= u'9') || (ch >= u'a' && ch <= u'f') ||
                         (ch >= u'A' && ch <= u'F');
        if (!hex) {
            return false;
        }
    }
    return true;
}

bool pictureFromValue(const TextNode& node, Picture* picture) {
    if (!node.isList()) {
        return false;
    }
    for (const TextNode& field : node.children) {
        if (!field.isList()) {
            continue;
        }
        bool allScalar = true;
        bool hasBase64 = false;
        std::u16string joined;
        for (const TextNode& item : field.children) {
            if (!item.isScalar()) {
                allScalar = false;
                break;
            }
            if (startsWith(item.value, u"#base64:") || startsWith(item.value, u"#data:")) {
                hasBase64 = true;
            }
            joined += item.value;
        }
        if (allScalar && hasBase64) {
            std::vector<std::uint8_t> decoded;
            if (decodeBase64Value(joined, &decoded)) {
                picture->data = std::move(decoded);
                return true;
            }
        }
        std::vector<std::uint8_t> nested;
        if (pictureFromValue(field, picture)) {
            return true;
        }
    }
    // Байтов нет — запись может ссылаться на картинку платформы: в замере это
    // GUID в списке `{0,<guid>}` (ссылка `v8ui:…` разрешена движком в GUID).
    for (const TextNode& field : node.children) {
        if (!field.isList()) {
            continue;
        }
        for (const TextNode& item : field.children) {
            if (!item.isScalar()) {
                continue;
            }
            const std::u16string value = v8::base::trim(item.value);
            if (startsWith(value, u"v8ui:") || isGuidText(value)) {
                picture->ref = value;
                return true;
            }
        }
    }
    return false;
}



bool findPictureTable(const TextNode& root, std::size_t start, std::vector<Picture>* pictures,
                      Block* block) {
    for (std::size_t i = start; i + 1 < root.children.size(); ++i) {
        int count = 0;
        if (!intAt(root, i, &count) || count <= 0 || count > 1000) {
            continue;
        }
        const std::size_t countSize = static_cast<std::size_t>(count);
        if (i + countSize >= root.children.size()) {
            continue;
        }

        bool anyPicture = false;
        std::vector<Picture> parsed;
        parsed.reserve(countSize);
        for (std::size_t k = 0; k < countSize; ++k) {
            const TextNode& entry = root.children[i + 1 + k];
            Picture picture;
            if (entry.isList()) {
                picture.raw = compactText(entry);
                if (pictureFromValue(entry, &picture)) {
                    anyPicture = true;
                }
            }
            parsed.push_back(std::move(picture));
        }
        if (anyPicture) {
            *pictures = std::move(parsed);
            if (block != nullptr) {
                block->set(static_cast<int>(i), static_cast<int>(i + 1 + countSize));
            }
            return true;
        }
    }
    return false;
}

bool mergesFromValue(const TextNode& node, std::vector<Merge>* merges) {
    if (!node.isList() || node.children.empty()) {
        return false;
    }
    int count = 0;
    if (!nodeInt(childAt(node, 0), &count) || count <= 0) {
        return false;
    }
    const std::size_t countSize = static_cast<std::size_t>(count);
    if (node.children.size() != countSize + 1) {
        return false;
    }

    std::vector<Merge> parsed;
    parsed.reserve(countSize);
    for (std::size_t i = 1; i <= countSize; ++i) {
        const TextNode& item = node.children[i];
        if (!item.isList() || item.children.size() != 5) {
            return false;
        }
        int values[5] = {0, 0, 0, 0, 0};
        for (std::size_t k = 0; k < 5; ++k) {
            if (!nodeInt(childAt(item, k), &values[k])) {
                return false;
            }
        }
        const int left = values[0];
        const int top = values[1];
        const int right = values[2];
        const int bottom = values[3];
        const int flag = values[4];
        if (flag != 0 || left < 0 || top < 0 || right < left || bottom < top) {
            continue;
        }
        Merge merge;
        merge.left = left;
        merge.top = top;
        merge.right = right;
        merge.bottom = bottom;
        parsed.push_back(merge);
    }
    *merges = std::move(parsed);
    return true;
}

bool parseTypedValue(const TextNode& node, bool* isNumber, std::int64_t* number,
                     std::u16string* text) {
    if (!node.isList() || node.children.size() < 2) {
        return false;
    }
    const TextNode* typeNode = childAt(node, 0);
    const TextNode* valueNode = childAt(node, 1);
    if (typeNode == nullptr || !typeNode->isScalar() || valueNode == nullptr ||
        !valueNode->isScalar()) {
        return false;
    }

    const std::u16string& type = typeNode->value;
    if (type == u"S") {
        if (isNumber != nullptr) {
            *isNumber = false;
        }
        if (text != nullptr) {
            *text = valueNode->value;
        }
        return true;
    }
    if (type == u"N") {
        bool ok = false;
        const std::int64_t parsed = valueNode->toInteger(&ok);
        if (!ok) {
            return false;
        }
        if (isNumber != nullptr) {
            *isNumber = true;
        }
        if (number != nullptr) {
            *number = parsed;
        }
        return true;
    }
    return false;
}

bool namedAreasFromValue(const TextNode& node, std::vector<NamedArea>* areas) {
    if (!node.isList() || node.children.size() < 3) {
        return false;
    }
    int count = 0;
    if (!nodeInt(childAt(node, 0), &count) || count <= 0 || count > 10000) {
        return false;
    }
    const std::size_t countSize = static_cast<std::size_t>(count);
    if (node.children.size() != 1 + 2 * countSize) {
        return false;
    }

    std::vector<NamedArea> parsed;
    parsed.reserve(countSize);
    for (std::size_t i = 0; i < countSize; ++i) {
        const TextNode* nameNode = childAt(node, 1 + 2 * i);
        const TextNode* record = childAt(node, 2 + 2 * i);
        if (nameNode == nullptr || !nameNode->isString() || nameNode->value.empty()) {
            return false;
        }
        if (record == nullptr || !record->isList() || record->children.size() < 2) {
            return false;
        }
        const TextNode* bounds = childAt(*record, 1);
        if (bounds == nullptr || !bounds->isList() || bounds->children.size() < 5) {
            return false;
        }

        int left = -1;
        int top = -1;
        int right = -1;
        int bottom = -1;
        if (!nodeInt(childAt(*bounds, 1), &left) || !nodeInt(childAt(*bounds, 2), &top) ||
            !nodeInt(childAt(*bounds, 3), &right) || !nodeInt(childAt(*bounds, 4), &bottom)) {
            return false;
        }
        if (left < -1 || top < -1 || right < -1 || bottom < -1) {
            return false;
        }
        if (!(left >= 0 || top >= 0 || right >= 0 || bottom >= 0)) {
            return false;
        }

        NamedArea area;
        area.name = nameNode->value;
        area.left = left;
        area.top = top;
        area.right = right;
        area.bottom = bottom;
        // Шестой ребёнок границ — опознаватель области; у 1С он GUID.
        const TextNode* areaGuid = childAt(*bounds, 5);
        if (areaGuid != nullptr && areaGuid->isScalar()) {
            area.guid = areaGuid->value;
        }

        if (area.hasRows() && area.hasColumns()) {
            area.type = NamedArea::Type::Rectangle;
        } else if (area.hasRows()) {
            area.type = NamedArea::Type::Rows;
        } else if (area.hasColumns()) {
            area.type = NamedArea::Type::Columns;
        } else {
            area.type = NamedArea::Type::Unknown;
        }

        parsed.push_back(std::move(area));
    }
    *areas = std::move(parsed);
    return true;
}

bool printSettingsFromValue(const TextNode& node, PrintSettings* settings) {
    if (!node.isList() || node.children.size() != 1) {
        return false;
    }
    const TextNode* inner = childAt(node, 0);
    if (inner == nullptr || !inner->isList() || inner->children.size() < 4) {
        return false;
    }

    int flags = 0;
    int count = 0;
    int firstKey = 0;
    if (!nodeInt(childAt(*inner, 0), &flags) || !nodeInt(childAt(*inner, 1), &count) ||
        !nodeInt(childAt(*inner, 2), &firstKey)) {
        return false;
    }
    if (count <= 0 || count > 200) {
        return false;
    }

    std::vector<std::pair<int, std::int64_t>> numericPairs;
    std::vector<std::pair<int, std::u16string>> stringPairs;

    const auto addPair = [&](int key, const TextNode& valueNode) -> bool {
        bool isNumber = false;
        std::int64_t number = 0;
        std::u16string text;
        if (!parseTypedValue(valueNode, &isNumber, &number, &text)) {
            return false;
        }
        if (isNumber) {
            numericPairs.emplace_back(key, number);
        } else {
            stringPairs.emplace_back(key, std::move(text));
        }
        return true;
    };

    const TextNode* firstValue = childAt(*inner, 3);
    if (firstValue == nullptr || !addPair(firstKey, *firstValue)) {
        return false;
    }

    std::size_t index = 4;
    int parsedCount = 1;
    while (index + 1 < inner->children.size()) {
        int key = 0;
        if (!nodeInt(childAt(*inner, index), &key)) {
            return false;
        }
        if (!addPair(key, *childAt(*inner, index + 1))) {
            return false;
        }
        index += 2;
        ++parsedCount;
    }
    if (parsedCount != count) {
        return false;
    }

    PrintSettings parsed;
    parsed.valid = true;
    for (const auto& pair : stringPairs) {
        if (pair.first == 0 && !pair.second.empty()) {
            parsed.pageSize = pair.second;
        }
    }
    for (const auto& pair : numericPairs) {
        const int key = pair.first;
        const std::int64_t value = pair.second;
        switch (key) {
        case 0:
            break; // размер страницы задаётся строкой
        case 1:
            parsed.orientation = value == 2 ? 2 : 1;
            break;
        case 2:
            if (value > 0) {
                parsed.scale = static_cast<int>(value);
            }
            break;
        case 6:
            if (value >= 0) {
                parsed.topMarginMm = static_cast<double>(value) / 100.0;
            }
            break;
        case 7:
            if (value >= 0) {
                parsed.bottomMarginMm = static_cast<double>(value) / 100.0;
            }
            break;
        case 8:
            if (value >= 0) {
                parsed.leftMarginMm = static_cast<double>(value) / 100.0;
            }
            break;
        case 9:
            if (value >= 0) {
                parsed.rightMarginMm = static_cast<double>(value) / 100.0;
            }
            break;
        case 10:
            if (value >= 0) {
                parsed.headerMm = static_cast<double>(value) / 100.0;
            }
            break;
        case 11:
            if (value >= 0) {
                parsed.footerMm = static_cast<double>(value) / 100.0;
            }
            break;
        case 16:
            if (value > 0) {
                parsed.pageWidthMm = static_cast<int>(value);
            }
            break;
        case 17:
            if (value > 0) {
                parsed.pageHeightMm = static_cast<int>(value);
            }
            break;
        default:
            parsed.extra.emplace_back(key, static_cast<int>(value));
            break;
        }
    }
    *settings = std::move(parsed);
    return true;
}

bool findFormatAndFontTables(const TextNode& root, std::size_t start,
                             std::vector<CellFormat>* formats, std::vector<FontSpec>* fonts,
                             Block* formatsBlock, Block* fontsBlock) {
    for (std::size_t i = start; i + 2 < root.children.size(); ++i) {
        int count = 0;
        if (!intAt(root, i, &count) || count <= 0 || count > 10000) {
            continue;
        }
        const std::size_t countSize = static_cast<std::size_t>(count);
        if (i + countSize + 1 >= root.children.size()) {
            continue;
        }

        bool formatsOk = true;
        for (std::size_t k = 0; k < countSize; ++k) {
            const TextNode& entry = root.children[i + 1 + k];
            std::uint32_t mask = 0;
            if (!entry.isList() || !maskValue(childAt(entry, 0), &mask)) {
                formatsOk = false;
                break;
            }
        }
        if (!formatsOk) {
            continue;
        }

        const std::size_t fontsIndex = i + countSize + 1;
        int fontCount = 0;
        if (!intAt(root, fontsIndex, &fontCount) || fontCount <= 0 || fontCount > 1000) {
            continue;
        }
        const std::size_t fontCountSize = static_cast<std::size_t>(fontCount);
        if (fontsIndex + fontCountSize >= root.children.size()) {
            continue;
        }

        bool fontsOk = true;
        for (std::size_t k = 0; k < fontCountSize; ++k) {
            const TextNode& entry = root.children[fontsIndex + 1 + k];
            int tag = 0;
            if (!entry.isList() || !nodeInt(childAt(entry, 0), &tag) ||
                (tag != 6 && tag != 7)) {
                fontsOk = false;
                break;
            }
        }
        if (!fontsOk) {
            continue;
        }

        std::vector<CellFormat> parsedFormats;
        parsedFormats.reserve(countSize);
        for (std::size_t k = 0; k < countSize; ++k) {
            parsedFormats.push_back(formatFromValue(root.children[i + 1 + k]));
        }

        std::vector<FontSpec> parsedFonts;
        parsedFonts.reserve(fontCountSize);
        for (std::size_t k = 0; k < fontCountSize; ++k) {
            const TextNode& entry = root.children[fontsIndex + 1 + k];
            parsedFonts.push_back(fontFromValue(entry));
        }

        *formats = std::move(parsedFormats);
        *fonts = std::move(parsedFonts);
        if (formatsBlock != nullptr) {
            formatsBlock->set(static_cast<int>(i), static_cast<int>(i + 1 + countSize));
        }
        if (fontsBlock != nullptr) {
            fontsBlock->set(static_cast<int>(fontsIndex),
                            static_cast<int>(fontsIndex + 1 + fontCountSize));
        }
        return true;
    }
    return false;
}

// Таблица форматов без таблицы шрифтов. Макет с одними рамками, выравниванием
// или цветом пишет форматы, но ни одного шрифта в них нет, и парный признак
// «форматы + шрифты» не срабатывает. Признак одиночной таблицы — маска: у
// формата число значений всегда равно числу установленных битов маски.
bool findFormatTableAlone(const TextNode& root, std::size_t start,
                          std::vector<CellFormat>* formats, Block* formatsBlock) {
    for (std::size_t i = start; i + 1 < root.children.size(); ++i) {
        int count = 0;
        if (!intAt(root, i, &count) || count <= 0 || count > 10000) {
            continue;
        }
        const std::size_t countSize = static_cast<std::size_t>(count);
        if (i + countSize >= root.children.size()) {
            continue;
        }
        std::vector<CellFormat> parsed;
        parsed.reserve(countSize);
        bool ok = true;
        bool anyMask = false;
        for (std::size_t k = 0; k < countSize; ++k) {
            const TextNode& entry = root.children[i + 1 + k];
            std::uint32_t mask = 0;
            if (!entry.isList() || entry.children.empty() ||
                !maskValue(childAt(entry, 0), &mask)) {
                ok = false;
                break;
            }
            int bits = 0;
            for (int bit = 0; bit < 32; ++bit) {
                bits += static_cast<int>((mask >> static_cast<unsigned>(bit)) & 1u);
            }
            if (entry.children.size() != static_cast<std::size_t>(bits) + 1) {
                ok = false;
                break;
            }
            // Значения формата — целые числа. У цвета на месте значения список,
            // и без этой проверки таблица цветов выглядит как таблица форматов.
            for (std::size_t value = 1; value < entry.children.size(); ++value) {
                const TextNode* item = childAt(entry, value);
                bool numeric = false;
                if (item != nullptr) {
                    item->toInteger(&numeric);
                }
                if (!numeric) {
                    ok = false;
                    break;
                }
            }
            if (!ok) {
                break;
            }
            anyMask = anyMask || mask > 0;
            parsed.push_back(formatFromValue(entry));
        }
        if (!ok || !anyMask) {
            continue;
        }
        *formats = std::move(parsed);
        if (formatsBlock != nullptr) {
            formatsBlock->set(static_cast<int>(i), static_cast<int>(i + 1 + countSize));
        }
        return true;
    }
    return false;
}

bool dataFormatFromValue(const TextNode& entry, DataFormat* format) {
    // {1, <есть шаблон>, {<язык>, "<шаблон>"}}
    if (!entry.isList() || entry.children.size() < 2) {
        return false;
    }
    int tag = 0;
    if (!nodeInt(childAt(entry, 0), &tag) || tag != 1) {
        return false;
    }
    int hasPattern = 0;
    if (!nodeInt(childAt(entry, 1), &hasPattern)) {
        return false;
    }

    DataFormat parsed;
    if (hasPattern == 1) {
        const TextNode* pair = childAt(entry, 2);
        if (pair == nullptr || !pair->isList() || pair->children.size() < 2) {
            return false;
        }
        const TextNode* language = childAt(*pair, 0);
        const TextNode* pattern = childAt(*pair, 1);
        if (language == nullptr || !language->isScalar() || pattern == nullptr ||
            !pattern->isScalar()) {
            return false;
        }
        parsed.language = language->value;
        parsed.pattern = pattern->value;
    }
    parsed.raw = compactText(entry);
    *format = std::move(parsed);
    return true;
}

bool findDataFormatTable(const TextNode& root, std::size_t start,
                         std::vector<DataFormat>* formats, Block* block) {
    for (std::size_t i = start; i + 1 < root.children.size(); ++i) {
        int count = 0;
        if (!intAt(root, i, &count) || count <= 0 || count > 10000) {
            continue;
        }
        const std::size_t countSize = static_cast<std::size_t>(count);
        if (i + countSize >= root.children.size()) {
            continue;
        }
        std::vector<DataFormat> parsed;
        parsed.reserve(countSize);
        bool ok = true;
        bool anyPattern = false;
        for (std::size_t k = 0; k < countSize; ++k) {
            DataFormat format;
            if (!dataFormatFromValue(root.children[i + 1 + k], &format)) {
                ok = false;
                break;
            }
            anyPattern = anyPattern || !format.pattern.empty();
            parsed.push_back(std::move(format));
        }
        // Без единого шаблона это не таблица форматов, а похожий по форме список.
        if (ok && anyPattern) {
            *formats = std::move(parsed);
            if (block != nullptr) {
                block->set(static_cast<int>(i), static_cast<int>(i + 1 + countSize));
            }
            return true;
        }
    }
    return false;
}

// Группировка: {начало, конец, уровень, заголовок, свёрнута, выравнивание}.
// Заголовок — локализованная строка `{1, есть, {язык, текст}}`; «свёрнута» —
// 1 у свёрнутой группы (у развёрнутой платформа пишет 0), «выравнивание» —
// 0 авто, 1 в начале, 2 в конце (замер 2026-12-11, docs/internal/1c-mxl-format.md).
bool groupingFromValue(const TextNode& fields, Grouping* grouping) {
    if (!fields.isList() || fields.children.size() < 6) {
        return false;
    }
    Grouping parsed;
    if (!intAt(fields, 0, &parsed.begin) || !intAt(fields, 1, &parsed.end) ||
        !intAt(fields, 2, &parsed.level)) {
        return false;
    }
    if (parsed.begin < 0 || parsed.end < parsed.begin || parsed.level < 0 ||
        parsed.level > 1000) {
        return false;
    }
    int collapsed = 0;
    if (!intAt(fields, 4, &collapsed) || !intAt(fields, 5, &parsed.headerPlacement)) {
        return false;
    }
    if (collapsed < 0 || parsed.headerPlacement < 0 || parsed.headerPlacement > 2) {
        return false;
    }
    parsed.expanded = collapsed == 0;

    const TextNode* localized = childAt(fields, 3);
    int hasText = 0;
    if (localized != nullptr && localized->isList() &&
        nodeInt(childAt(*localized, 1), &hasText) && hasText == 1) {
        const TextNode* pair = childAt(*localized, 2);
        if (pair != nullptr && pair->isList() && pair->children.size() >= 2) {
            const TextNode* text = childAt(*pair, 1);
            if (text != nullptr && text->isScalar()) {
                parsed.title = text->value;
            }
        }
    }
    parsed.raw = compactText(fields);
    *grouping = std::move(parsed);
    return true;
}

// Таблица группировок: <N> и N записей, каждая со своим завершающим -1.
bool groupingsFromRoot(const TextNode& root, std::size_t* index,
                       std::vector<Grouping>* groups, Block* block) {
    const std::size_t begin = *index;
    int count = 0;
    if (!intAt(root, begin, &count) || count < 0 || count > 100'000) {
        return false;
    }
    std::vector<Grouping> parsed;
    std::size_t at = begin + 1;
    for (int k = 0; k < count; ++k) {
        const TextNode* node = childAt(root, at);
        Grouping grouping;
        int sentinel = 0;
        if (node == nullptr || !groupingFromValue(*node, &grouping) ||
            !intAt(root, at + 1, &sentinel)) {
            return false;
        }
        parsed.push_back(std::move(grouping));
        at += 2;
    }
    *index = at;
    *groups = std::move(parsed);
    if (block != nullptr) {
        block->set(static_cast<int>(begin), static_cast<int>(at));
    }
    return true;
}

// Разрывы страниц по строкам: <N> и N позиций.  Позиции бывают отрицательными
// (в макетах «Книги учёта» БП — -126, -66, -70), поэтому знак не проверяется.
bool rowBreaksFromRoot(const TextNode& root, std::size_t* index,
                       std::vector<PageBreak>* breaks, Block* block) {
    const std::size_t begin = *index;
    int count = 0;
    if (!intAt(root, begin, &count) || count < 0 || count > 1'000'000) {
        return false;
    }
    std::vector<PageBreak> parsed;
    for (int k = 0; k < count; ++k) {
        PageBreak pageBreak;
        if (!intAt(root, begin + 1 + static_cast<std::size_t>(k), &pageBreak.position)) {
            return false;
        }
        parsed.push_back(pageBreak);
    }
    const std::size_t end = begin + 1 + static_cast<std::size_t>(count);
    *index = end;
    *breaks = std::move(parsed);
    if (block != nullptr) {
        block->set(static_cast<int>(begin), static_cast<int>(end));
    }
    return true;
}

// Разрывы страниц по колонкам: <N> и N пар (позиция, -1).
bool columnBreaksFromRoot(const TextNode& root, std::size_t* index,
                          std::vector<PageBreak>* breaks, Block* block) {
    const std::size_t begin = *index;
    int count = 0;
    if (!intAt(root, begin, &count) || count < 0 || count > 1'000'000) {
        return false;
    }
    std::vector<PageBreak> parsed;
    for (int k = 0; k < count; ++k) {
        PageBreak pageBreak;
        const std::size_t at = begin + 1 + 2 * static_cast<std::size_t>(k);
        if (!intAt(root, at, &pageBreak.position) || !intAt(root, at + 1, &pageBreak.extra)) {
            return false;
        }
        parsed.push_back(pageBreak);
    }
    const std::size_t end = begin + 1 + 2 * static_cast<std::size_t>(count);
    *index = end;
    *breaks = std::move(parsed);
    if (block != nullptr) {
        block->set(static_cast<int>(begin), static_cast<int>(end));
    }
    return true;
}

void parseTail(const TextNode& root, std::size_t start, Document* document) {
    std::size_t index = start;
    RootLayout& layout = document->layout;

    ColumnGroup defaultGroup;
    const TextNode* groupNode = childAt(root, index);
    if (groupNode != nullptr && columnGroupFromValue(*groupNode, &defaultGroup)) {
        document->defaultGroup = std::move(defaultGroup);
        layout.defaultGroup.set(static_cast<int>(index), static_cast<int>(index) + 1);
        ++index;

        int rowCount = 0;
        if (intAt(root, index, &rowCount)) {
            layout.rowsCountAgain.set(static_cast<int>(index), static_cast<int>(index) + 1);
            ++index;
        }

        int extraCount = 0;
        const std::size_t extraBegin = index;
        if (intAt(root, index, &extraCount) && extraCount >= 0 && extraCount <= 1000) {
            std::vector<ColumnGroup> extraGroups;
            bool groupsOk = true;
            for (int k = 0; k < extraCount; ++k) {
                const TextNode* extraNode = childAt(root, index + 1 + static_cast<std::size_t>(k));
                ColumnGroup group;
                if (extraNode == nullptr || !columnGroupFromValue(*extraNode, &group)) {
                    groupsOk = false;
                    break;
                }
                extraGroups.push_back(std::move(group));
            }
            if (groupsOk) {
                document->extraGroups = std::move(extraGroups);
                index += 1 + static_cast<std::size_t>(extraCount);
                layout.extraGroups.set(static_cast<int>(extraBegin), static_cast<int>(index));

                int pairCount = 0;
                const std::size_t pairsBegin = index;
                if (intAt(root, index, &pairCount) && pairCount >= 0 && pairCount <= kMaxRows) {
                    const std::size_t needed = 2 * static_cast<std::size_t>(pairCount);
                    bool pairsOk = index + needed < root.children.size();
                    std::vector<std::pair<int, int>> rowGroups;
                    for (int k = 0; pairsOk && k < pairCount; ++k) {
                        int row = 0;
                        int group = 0;
                        const std::size_t base = index + 1 + 2 * static_cast<std::size_t>(k);
                        if (!intAt(root, base, &row) || !intAt(root, base + 1, &group)) {
                            pairsOk = false;
                            break;
                        }
                        if (row >= 0 && group >= 0) {
                            rowGroups.emplace_back(row, group);
                        }
                    }
                    if (pairsOk) {
                        document->rowGroups = std::move(rowGroups);
                        index += 1 + needed;
                        layout.rowGroups.set(static_cast<int>(pairsBegin), static_cast<int>(index));
                    }
                }
            }
        }
    }

    // Графические объекты: <наибольший номер>, <N>, N записей.  Блок стоит
    // сразу за парами «строка → группа», поэтому при нуле рисунков он тоже
    // запоминается: иначе первый рисунок, добавленный в макет без рисунков,
    // некуда было бы положить (писатель подставляет блок на это место).
    const std::size_t drawingsBegin = index;
    int drawingsMarker = 0;
    int drawingsCount = 0;
    const bool afterRowGroups = layout.rowGroups.found();
    if (intAt(root, index, &drawingsMarker) && intAt(root, index + 1, &drawingsCount) &&
        drawingsMarker >= 0 && drawingsCount >= 0 && drawingsCount <= 10000 &&
        (drawingsCount >= 1 || afterRowGroups)) {
        std::vector<Drawing> drawings;
        bool ok = true;
        for (int k = 0; k < drawingsCount; ++k) {
            const TextNode* node = childAt(root, index + 2 + static_cast<std::size_t>(k));
            Drawing drawing;
            if (node == nullptr || !drawingFromValue(*node, &drawing)) {
                ok = false;
                break;
            }
            drawings.push_back(std::move(drawing));
        }
        if (ok) {
            document->drawings = std::move(drawings);
            index += 2 + static_cast<std::size_t>(drawingsCount);
            layout.drawings.set(static_cast<int>(drawingsBegin), static_cast<int>(index));
        }
    }

    // Группировки и разрывы страниц: четыре блока подряд за рисунками —
    // `vg` (строки), `hg` (колонки), `verticalPageBreak` (строки) и
    // `horizontalPageBreak` (колонки).  Разбор «всё или ничего»: если форма
    // хвоста незнакома, блоки не запоминаются и писатель перенесёт его как
    // пришёл.  Пустые блоки тоже запоминаются — на нулевую длину: иначе
    // добавленным группировке или разрыву некуда было бы встать.
    if (layout.drawings.found()) {
        std::size_t tail = index;
        std::vector<Grouping> rowGroupings;
        std::vector<Grouping> columnGroupings;
        std::vector<PageBreak> rowBreaks;
        std::vector<PageBreak> columnBreaks;
        Block rowGroupingsBlock;
        Block columnGroupingsBlock;
        Block rowBreaksBlock;
        Block columnBreaksBlock;
        const TextNode* next = nullptr;
        if (groupingsFromRoot(root, &tail, &rowGroupings, &rowGroupingsBlock) &&
            groupingsFromRoot(root, &tail, &columnGroupings, &columnGroupingsBlock) &&
            rowBreaksFromRoot(root, &tail, &rowBreaks, &rowBreaksBlock) &&
            columnBreaksFromRoot(root, &tail, &columnBreaks, &columnBreaksBlock) &&
            (next = childAt(root, tail)) != nullptr && next->isList()) {
            document->rowGroupings = std::move(rowGroupings);
            document->columnGroupings = std::move(columnGroupings);
            document->rowBreaks = std::move(rowBreaks);
            document->columnBreaks = std::move(columnBreaks);
            layout.rowGroupings = rowGroupingsBlock;
            layout.columnGroupings = columnGroupingsBlock;
            layout.rowBreaks = rowBreaksBlock;
            layout.columnBreaks = columnBreaksBlock;
            index = tail;
        }
    }

    // Объединения ячеек: первый объект подходящей формы.
    for (std::size_t i = index; i < root.children.size(); ++i) {
        std::vector<Merge> merges;
        if (mergesFromValue(root.children[i], &merges)) {
            document->merges = std::move(merges);
            layout.merges.set(static_cast<int>(i), static_cast<int>(i) + 1);
            break;
        }
    }

    // Именованные области и параметры печати ищутся по форме, а не по позиции:
    // их наличие/порядок зависит от версии и содержимого макета. Ищем их до
    // таблиц оформления: в замере они стоят между объединениями и форматами, и
    // по ним видно, откуда начинать поиск таблицы форматов.
    for (std::size_t i = 0; i < root.children.size(); ++i) {
        const TextNode& field = root.children[i];
        std::vector<NamedArea> areas;
        if (document->namedAreas.empty() && namedAreasFromValue(field, &areas)) {
            document->namedAreas = std::move(areas);
            layout.namedAreas.set(static_cast<int>(i), static_cast<int>(i) + 1);
            continue;
        }
        PrintSettings settings;
        if (!document->printSettings.valid && printSettingsFromValue(field, &settings)) {
            document->printSettings = std::move(settings);
            layout.printSettings.set(static_cast<int>(i), static_cast<int>(i) + 1);
        }
    }

    // Таблицы форматов, шрифтов, форматов данных и цветов. Пара «форматы +
    // непустые шрифты» — самый надёжный признак, но макет с одними рамками
    // или выравниванием пишет форматы без шрифтов, поэтому таблица форматов
    // ищется и отдельно, а цвета — независимо от обеих: в макете платформы
    // они есть всегда (две ссылки на стиль).
    std::vector<CellFormat> formats;
    std::vector<FontSpec> fonts;
    bool tablesFound =
        findFormatAndFontTables(root, index, &formats, &fonts, &layout.formats, &layout.fonts);
    if (!tablesFound) {
        std::size_t scanFrom = index;
        if (layout.merges.found()) {
            scanFrom = std::max(scanFrom, static_cast<std::size_t>(layout.merges.end));
        }
        if (layout.namedAreas.found()) {
            scanFrom = std::max(scanFrom, static_cast<std::size_t>(layout.namedAreas.end));
        }
        if (layout.printSettings.found()) {
            scanFrom = std::max(scanFrom, static_cast<std::size_t>(layout.printSettings.end));
        }
        tablesFound = findFormatTableAlone(root, scanFrom, &formats, &layout.formats);
        if (tablesFound) {
            // За таблицей форматов стоят шрифты и форматы данных. Пустые они
            // записаны одиночным нулём — место запоминается, чтобы писатель мог
            // положить туда таблицу, когда шрифт или формат появится.
            std::size_t next = static_cast<std::size_t>(layout.formats.end);
            int count = 0;
            if (intAt(root, next, &count) && count == 0) {
                layout.fonts.set(static_cast<int>(next), static_cast<int>(next) + 1);
                ++next;
                if (intAt(root, next, &count) && count == 0) {
                    layout.dataFormats.set(static_cast<int>(next), static_cast<int>(next) + 1);
                }
            }
        }
    }
    if (tablesFound) {
        document->formats = std::move(formats);
        document->fonts = std::move(fonts);
    }

    std::size_t afterTables = index;
    if (layout.dataFormats.found()) {
        afterTables = static_cast<std::size_t>(layout.dataFormats.end);
    } else if (layout.fonts.found()) {
        afterTables = static_cast<std::size_t>(layout.fonts.end);
    } else if (layout.formats.found()) {
        afterTables = static_cast<std::size_t>(layout.formats.end);
    } else if (layout.merges.found()) {
        afterTables = static_cast<std::size_t>(layout.merges.end);
    }
    std::vector<DataFormat> dataFormats;
    if (findDataFormatTable(root, afterTables, &dataFormats, &layout.dataFormats)) {
        document->dataFormats = std::move(dataFormats);
        afterTables = static_cast<std::size_t>(layout.dataFormats.end);
    }

    std::vector<Color> colors;
    if (findColorTable(root, afterTables, &colors, &layout.colors)) {
        document->colors = std::move(colors);
        // Таблица картинок идёт сразу за цветами.  Ищем её и без рисунков вида
        // «картинка»: на картинки ссылаются ещё и примечания к ячейкам, а
        // писателю нужно место блока, чтобы добавить картинку в лист.  Пустая
        // таблица — одиночный `0` на том же месте; его тоже запоминаем, иначе
        // вставка картинки оставит лишний ноль и платформа не прочтёт файл.
        std::vector<Picture> pictures;
        const std::size_t afterColors = static_cast<std::size_t>(layout.colors.end);
        if (afterColors < root.children.size() &&
            findPictureTable(root, afterColors, &pictures, &layout.pictures)) {
            document->pictures = std::move(pictures);
        } else if (afterColors < root.children.size()) {
            int empty = 0;
            if (intAt(root, afterColors, &empty) && empty == 0) {
                layout.pictures.set(static_cast<int>(afterColors),
                                    static_cast<int>(afterColors) + 1);
            }
        }
    }

    std::vector<LineStyle> lines;
    if (findLineTable(root, &lines, &layout.lines)) {
        document->lines = std::move(lines);
    }

    layout.children = static_cast<int>(root.children.size());
}

bool isSpaceByte(std::uint8_t byte) {
    return byte == static_cast<std::uint8_t>(' ') || byte == static_cast<std::uint8_t>('\t') ||
           byte == static_cast<std::uint8_t>('\r') || byte == static_cast<std::uint8_t>('\n');
}

bool startsWithSignature(std::span<const std::uint8_t> data) {
    constexpr std::string_view kSignature = "MOXCEL";
    if (data.size() < kSignature.size()) {
        return false;
    }
    for (std::size_t i = 0; i < kSignature.size(); ++i) {
        if (data[i] != static_cast<std::uint8_t>(kSignature[i])) {
            return false;
        }
    }
    return true;
}

bool validateHeader(std::span<const std::uint8_t> data, int* major, int* minor, int* sub,
                    std::span<const std::uint8_t>* body, std::u16string* error) {
    const auto fail = [error](std::u16string_view message) {
        if (error != nullptr) {
            *error = std::u16string(message);
        }
        return false;
    };

    if (data.size() >= 16 && startsWithSignature(data)) {
        // 7.7 пишет в те же 6 байт сигнатуры MOXCEL, но версия там 6/7 и
        // формат двоичный, а не текстовый.
        if (data[6] == 0 && data[7] == 0 && data[8] == 0 && data[9] == 0 && data[10] == 0 &&
            (data[11] == 6 || data[11] == 7)) {
            return fail(u"Файл сохранён в формате 1С 7.7 (бинарный MOXCEL). "
                        "Поддерживается только MXL 8.x.");
        }
        const auto word = [&data](std::size_t offset) {
            return static_cast<int>(data[offset]) |
                   (static_cast<int>(data[offset + 1]) << 8);
        };
        const int headerMajor = word(7);
        const int headerMinor = word(9);
        const int headerSub = word(11);
        if (headerMajor != 8 || headerMinor != 1) {
            return fail(u"Неизвестная версия формата MXL (ожидался 8.1.x).");
        }
        if (data[13] != 0xEF || data[14] != 0xBB || data[15] != 0xBF) {
            return fail(u"Повреждённый MXL: после заголовка нет BOM UTF-8.");
        }
        if (major != nullptr) {
            *major = headerMajor;
        }
        if (minor != nullptr) {
            *minor = headerMinor;
        }
        if (sub != nullptr) {
            *sub = headerSub;
        }
        *body = data.subspan(16);
        return true;
    }

    // Допускаем «голое» тело без заголовка (например, если вызывающий код
    // уже отделил заголовок).
    std::size_t begin = 0;
    while (begin < data.size() && isSpaceByte(data[begin])) {
        ++begin;
    }
    if (begin >= data.size() || data[begin] != static_cast<std::uint8_t>('{')) {
        return fail(u"Данные не являются табличным документом 1С (нет сигнатуры MOXCEL).");
    }
    *body = data;
    return true;
}

} // namespace

bool looksLikeMxl(std::span<const std::uint8_t> data) {
    if (startsWithSignature(data)) {
        return true;
    }
    std::size_t begin = 0;
    while (begin < data.size() && isSpaceByte(data[begin])) {
        ++begin;
    }
    return begin < data.size() && data[begin] == static_cast<std::uint8_t>('{');
}

bool parseBytes(std::span<const std::uint8_t> data, Document* document, std::u16string* error) {
    if (document == nullptr) {
        return false;
    }
    *document = Document();
    if (error != nullptr) {
        error->clear();
    }

    std::span<const std::uint8_t> body;
    int major = 8;
    int minor = 1;
    int sub = 0;
    if (!validateHeader(data, &major, &minor, &sub, &body, error)) {
        return false;
    }

    const std::optional<std::u16string> decoded = v8::metadata::cf::decodeText(body);
    if (!decoded.has_value()) {
        if (error != nullptr) {
            *error = u"Не удалось определить кодировку текста";
        }
        return false;
    }

    TextNode root;
    TextError parseError;
    if (!v8::metadata::cf::parseText(*decoded, root, &parseError)) {
        if (error != nullptr) {
            *error = u"Ошибка разбора MXL: " + parseError.toString();
        }
        return false;
    }
    if (!root.isList()) {
        if (error != nullptr) {
            *error = u"Некорректный MXL: корневой элемент не является списком.";
        }
        return false;
    }

    document->versionMajor = major;
    document->versionMinor = minor;
    document->versionSub = sub;

    // Версия продублирована в начале корневого объекта.
    int rootMajor = 0;
    int rootMinor = 0;
    int rootSub = 0;
    if (intAt(root, 0, &rootMajor) && intAt(root, 1, &rootMinor) && intAt(root, 2, &rootSub)) {
        document->versionMajor = rootMajor;
        document->versionMinor = rootMinor;
        document->versionSub = rootSub;
        document->layout.version.set(0, 3);
    }

    RowsParseResult rows = parseRows(root, kRowsStartIndex);
    if (!rows.ok) {
        // На случай другой версии преамбулы ищем блок строк по форме.
        for (std::size_t start = 3; start < 40 && start < root.children.size(); ++start) {
            RowsParseResult candidate = parseRows(root, start);
            if (candidate.ok) {
                rows = std::move(candidate);
                break;
            }
        }
    }
    if (!rows.ok) {
        if (error != nullptr) {
            *error = u"Не удалось найти блок строк табличного документа.";
        }
        return false;
    }

    document->rows = std::move(rows.rows);
    document->layout.rows.set(static_cast<int>(rows.startIndex),
                              static_cast<int>(rows.endIndex));
    // Дерево целиком: писатель подменяет в нём известные блоки, поэтому поля,
    // которых модель не знает, переносятся на свои места.
    document->originalRoot = compactText(root);
    parseTail(root, rows.endIndex, document);
    document->valid = true;
    return true;
}

} // namespace v8::mxl
