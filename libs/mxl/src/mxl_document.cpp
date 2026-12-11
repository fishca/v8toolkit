// Ported from qtv8reader (MIT), original: src/core/MxlDocument.cpp.

#include "v8/mxl/mxl_document.h"

#include <cstddef>
#include <string>

namespace v8::mxl {
namespace {

std::u16string numberText(int value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

std::u16string rangeText(int from, int to) {
    return numberText(from) + u".." + numberText(to);
}

} // namespace

std::u16string NamedArea::boundsText() const {
    switch (type) {
    case Type::Rows:
        return u"строки " + rangeText(top, bottom);
    case Type::Columns:
        return u"колонки " + rangeText(left, right);
    case Type::Rectangle:
        return u"строки " + rangeText(top, bottom) + u", колонки " + rangeText(left, right);
    case Type::Unknown:
        break;
    }
    return u"границы не заданы";
}

int Document::maxColumn() const {
    // -1 — колонок нет: пустой макет так и должен считаться пустым.
    int maximum = -1;
    for (const Row& row : rows) {
        for (const auto& cell : row.cells) {
            if (cell.first > maximum) {
                maximum = cell.first;
            }
        }
    }
    for (const Merge& merge : merges) {
        if (merge.right > maximum) {
            maximum = merge.right;
        }
    }
    for (const auto& column : defaultGroup.columns) {
        if (column.first > maximum) {
            maximum = column.first;
        }
    }
    for (const ColumnGroup& group : extraGroups) {
        for (const auto& column : group.columns) {
            if (column.first > maximum) {
                maximum = column.first;
            }
        }
    }
    return maximum;
}

int Document::maxRowIndex() const {
    int maximum = 0;
    for (const Row& row : rows) {
        if (row.index > maximum) {
            maximum = row.index;
        }
    }
    for (const Merge& merge : merges) {
        if (merge.bottom > maximum) {
            maximum = merge.bottom;
        }
    }
    return maximum;
}

const CellFormat* Document::formatAt(int index1based) const {
    if (index1based <= 0 || static_cast<std::size_t>(index1based) > formats.size()) {
        return nullptr;
    }
    return &formats[static_cast<std::size_t>(index1based - 1)];
}

bool Document::colorAt(int index, std::uint32_t* rgb) const {
    if (index < 0 || static_cast<std::size_t>(index) >= colors.size()) {
        return false;
    }
    const Color& color = colors[static_cast<std::size_t>(index)];
    if (!color.isRgb()) {
        return false;
    }
    if (rgb != nullptr) {
        *rgb = color.rgb;
    }
    return true;
}

const ColumnGroup& Document::groupForRow(int rowIndex) const {
    for (const auto& pair : rowGroups) {
        if (pair.first != rowIndex) {
            continue;
        }
        if (pair.second >= 0 && static_cast<std::size_t>(pair.second) < extraGroups.size()) {
            return extraGroups[static_cast<std::size_t>(pair.second)];
        }
        break;
    }
    return defaultGroup;
}

const Cell* Document::cellAt(int rowIndex, int column) const {
    for (const Row& row : rows) {
        if (row.index != rowIndex) {
            continue;
        }
        for (const auto& cell : row.cells) {
            if (cell.first == column) {
                return &cell.second;
            }
        }
        return nullptr;
    }
    return nullptr;
}

const Merge* Document::mergeAt(int rowIndex, int column) const {
    for (const Merge& merge : merges) {
        if (rowIndex >= merge.top && rowIndex <= merge.bottom && column >= merge.left &&
            column <= merge.right) {
            return &merge;
        }
    }
    return nullptr;
}

const DataFormat* Document::dataFormatAt(int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= dataFormats.size()) {
        return nullptr;
    }
    return &dataFormats[static_cast<std::size_t>(index)];
}

const Picture* Document::pictureAt(int index1based) const {
    if (index1based <= 0 || static_cast<std::size_t>(index1based) > pictures.size()) {
        return nullptr;
    }
    return &pictures[static_cast<std::size_t>(index1based - 1)];
}

int CellFormat::rawBitValue(int bit) const {
    if (!hasRawBit(bit)) {
        return -1;
    }
    // Значения идут по одному на установленный бит, в порядке возрастания бита.
    std::size_t position = 0;
    for (int current = 0; current < bit; ++current) {
        if (hasRawBit(current)) {
            ++position;
        }
    }
    if (position >= rawValues.size()) {
        return -1;
    }
    return rawValues[position];
}

void CellFormat::syncRaw() {
    // Значение известного бита берётся из поля модели, незнакомого — из сырой
    // записи. Порядок битов сохраняет правило файла: значения идут по
    // возрастанию бита.
    const auto fieldOf = [this](int bit) -> int {
        switch (bit) {
        case 0:
            return font;
        case 1:
            return borderLeft;
        case 2:
            return borderTop;
        case 3:
            return borderRight;
        case 4:
            return borderBottom;
        case 5:
            return bordersColor;
        case 6:
            return height;
        case 7:
            return width;
        case 8:
            return hAlign;
        case 9:
            return vAlign;
        case 10:
            return textColor;
        case 11:
            return bgColor;
        case 12:
            return pattern;
        case 13:
            return patternColor;
        case 14:
            return textControl;
        case 18:
            return orientation;
        case 21:
            return markNegatives ? 1 : -1;
        case 24:
            return numberFormat;
        default:
            return -1;
        }
    };

    std::uint32_t flags = 0;
    std::vector<int> values;
    // 32 бита: у форматов платформы встречается и старший бит маски.
    for (int bit = 0; bit < 32; ++bit) {
        const bool known = bit <= 14 || bit == 18 || bit == 21 || bit == 24;
        const int value = known ? fieldOf(bit) : (hasRawBit(bit) ? rawBitValue(bit) : -1);
        if (value < 0) {
            continue;
        }
        flags |= std::uint32_t{1} << static_cast<unsigned>(bit);
        values.push_back(value);
    }
    rawFlags = flags;
    rawValues = std::move(values);
}

bool looksLikeTemplate(std::u16string_view text) {
    const std::size_t open = text.find(u'[');
    return open != std::u16string_view::npos &&
           text.find(u']', open + 1) != std::u16string_view::npos;
}

int cellMarker(const Cell& cell) {
    int marker = 0;
    if (!cell.details.empty()) {
        marker |= 4;
    }
    if (!cell.extra.empty()) {
        marker |= 8;
    }
    if (!cell.text.empty() || !cell.language.empty()) {
        marker |= 16;
    }
    return marker;
}

bool CellFormat::isEmpty() const {
    // Незнакомые биты сюда не входят: формат может не задавать ни одного
    // известного свойства и всё же быть непустым для платформы.
    return font < 0 && borderLeft < 0 && borderTop < 0 && borderRight < 0 &&
           borderBottom < 0 && bordersColor < 0 && height < 0 && width < 0 && hAlign < 0 &&
           vAlign < 0 && textColor < 0 && bgColor < 0 && pattern < 0 && patternColor < 0 &&
           textControl < 0 && orientation < 0 && numberFormat < 0 && !markNegatives;
}

bool CellFormat::operator==(const CellFormat& other) const {
    return font == other.font && borderLeft == other.borderLeft &&
           borderTop == other.borderTop && borderRight == other.borderRight &&
           borderBottom == other.borderBottom && bordersColor == other.bordersColor &&
           height == other.height && width == other.width && hAlign == other.hAlign &&
           vAlign == other.vAlign && textColor == other.textColor &&
           bgColor == other.bgColor && pattern == other.pattern &&
           patternColor == other.patternColor && textControl == other.textControl &&
           orientation == other.orientation && numberFormat == other.numberFormat &&
           markNegatives == other.markNegatives && rawFlags == other.rawFlags &&
           rawValues == other.rawValues;
}

bool Cell::operator==(const Cell& other) const {
    return format == other.format && fill == other.fill && text == other.text &&
           language == other.language && details == other.details && extra == other.extra &&
           dataFormat == other.dataFormat && rawMarker == other.rawMarker && raw == other.raw;
}

const Cell* Row::cellAt(int column) const {
    for (const auto& cell : cells) {
        if (cell.first == column) {
            return &cell.second;
        }
    }
    return nullptr;
}

bool Row::operator==(const Row& other) const {
    return index == other.index && format == other.format && cells == other.cells;
}

bool PrintSettings::operator==(const PrintSettings& other) const {
    return valid == other.valid && pageSize == other.pageSize &&
           orientation == other.orientation && scale == other.scale &&
           topMarginMm == other.topMarginMm && bottomMarginMm == other.bottomMarginMm &&
           leftMarginMm == other.leftMarginMm && rightMarginMm == other.rightMarginMm &&
           headerMm == other.headerMm && footerMm == other.footerMm &&
           pageWidthMm == other.pageWidthMm && pageHeightMm == other.pageHeightMm &&
           extra == other.extra;
}

int drawingTypeNumber(DrawingKind kind) {
    switch (kind) {
    case DrawingKind::Line:
        return 1;
    case DrawingKind::Rectangle:
        return 2;
    case DrawingKind::Text:
        return 3;
    case DrawingKind::Picture:
        return 5;
    case DrawingKind::Other:
        break;
    }
    return 0;
}

DrawingKind drawingKindFromNumber(int number) {
    switch (number) {
    case 1:
        return DrawingKind::Line;
    case 2:
        return DrawingKind::Rectangle;
    case 3:
        return DrawingKind::Text;
    case 5:
        return DrawingKind::Picture;
    default:
        return DrawingKind::Other;
    }
}

bool Drawing::operator==(const Drawing& other) const {
    return kind == other.kind && colStart == other.colStart && rowStart == other.rowStart &&
           colEnd == other.colEnd && rowEnd == other.rowEnd &&
           offsetLeft == other.offsetLeft && offsetTop == other.offsetTop &&
           offsetRight == other.offsetRight && offsetBottom == other.offsetBottom &&
           format == other.format && text == other.text && picture == other.picture &&
           pictureSize == other.pictureSize && id == other.id && autoSize == other.autoSize &&
           raw == other.raw;
}

void Block::set(int beginIndex, int endIndex) {
    begin = beginIndex;
    end = endIndex;
}

int groupingLevelFor(const std::vector<Grouping>& earlier, int begin, int end) {
    int level = 0;
    for (const Grouping& grouping : earlier) {
        if (grouping.begin <= end && begin <= grouping.end) {
            ++level;
        }
    }
    return level;
}

void recomputeGroupingLevels(std::vector<Grouping>* groupings) {
    if (groupings == nullptr) {
        return;
    }
    std::vector<Grouping> earlier;
    earlier.reserve(groupings->size());
    for (Grouping& grouping : *groupings) {
        grouping.level = groupingLevelFor(earlier, grouping.begin, grouping.end);
        earlier.push_back(grouping);
    }
}

bool RootLayout::operator==(const RootLayout& other) const {
    return version == other.version && rows == other.rows &&
           defaultGroup == other.defaultGroup && rowsCountAgain == other.rowsCountAgain &&
           extraGroups == other.extraGroups && rowGroups == other.rowGroups &&
           drawings == other.drawings && merges == other.merges &&
           formats == other.formats && fonts == other.fonts &&
           dataFormats == other.dataFormats && colors == other.colors && lines == other.lines &&
           pictures == other.pictures && namedAreas == other.namedAreas &&
           printSettings == other.printSettings && rowGroupings == other.rowGroupings &&
           columnGroupings == other.columnGroupings && rowBreaks == other.rowBreaks &&
           columnBreaks == other.columnBreaks && children == other.children;
}

bool Document::operator==(const Document& other) const {
    return valid == other.valid && versionMajor == other.versionMajor &&
           versionMinor == other.versionMinor && versionSub == other.versionSub &&
           rows == other.rows && formats == other.formats && fonts == other.fonts &&
           lines == other.lines && colors == other.colors && dataFormats == other.dataFormats &&
           merges == other.merges && defaultGroup == other.defaultGroup &&
           extraGroups == other.extraGroups && rowGroups == other.rowGroups &&
           namedAreas == other.namedAreas && printSettings == other.printSettings &&
           rowBreaks == other.rowBreaks && columnBreaks == other.columnBreaks &&
           rowGroupings == other.rowGroupings && columnGroupings == other.columnGroupings &&
           drawings == other.drawings && pictures == other.pictures;
}

} // namespace v8::mxl
