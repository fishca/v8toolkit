// Правка табличного документа: операции над моделью и её геометрией.

#include "v8/mxl/mxl_edit.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include "v8/base/guid.h"
#include "v8/mxl/mxl_reader.h"

namespace v8::mxl {
namespace {

constexpr int kMaxRows = 1'000'000;
constexpr int kMaxColumns = 16'384;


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

bool validRow(int row) {
    return row >= 0 && row <= kMaxRows;
}

bool validColumn(int column) {
    return column >= 0 && column <= kMaxColumns;
}

bool validAddress(CellAddress at, std::u16string* error) {
    if (!validRow(at.row)) {
        return fail(error, u"Номер строки вне допустимого диапазона: " + numberText(at.row));
    }
    if (!validColumn(at.column)) {
        return fail(error,
                    u"Номер колонки вне допустимого диапазона: " + numberText(at.column));
    }
    return true;
}

// Прямоугольник по двум адресам: границы нормализуются.
struct Rect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

Rect rectOf(CellAddress first, CellAddress second) {
    Rect rect;
    rect.left = std::min(first.column, second.column);
    rect.right = std::max(first.column, second.column);
    rect.top = std::min(first.row, second.row);
    rect.bottom = std::max(first.row, second.row);
    return rect;
}

Rect mergeRect(const Merge& merge) {
    Rect rect;
    rect.left = merge.left;
    rect.top = merge.top;
    rect.right = merge.right;
    rect.bottom = merge.bottom;
    return rect;
}

bool intersects(const Rect& left, const Rect& right) {
    return !(left.right < right.left || right.right < left.left || left.bottom < right.top ||
             right.bottom < left.top);
}

// Объединение из одной ячейки смысла не имеет: после сдвигов такое не сохраняют.
bool isDegenerateMerge(const Merge& merge) {
    if (merge.right < merge.left || merge.bottom < merge.top) {
        return true;
    }
    return merge.left == merge.right && merge.top == merge.bottom;
}

bool sameRect(const Rect& left, const Rect& right) {
    return left.left == right.left && left.top == right.top && left.right == right.right &&
           left.bottom == right.bottom;
}

// Новое положение границы после удаления полосы [first, first + count):
// всё, что выше полосы, остаётся, всё, что ниже, поднимается на count, а
// попавшее внутрь схлопывается к началу полосы.
int mapAfterRemove(int value, int first, int count) {
    if (value < first) {
        return value;
    }
    if (value >= first + count) {
        return value - count;
    }
    return first;
}

int mapEndAfterRemove(int value, int first, int count) {
    if (value < first) {
        return value;
    }
    if (value >= first + count) {
        return value - count;
    }
    return first - 1;
}

} // namespace

bool EditSession::createEmpty(int rows, int columns, EditSession* out, std::u16string* error) {
    if (out == nullptr) {
        return fail(error, u"Не передан результат");
    }
    if (rows < 0 || rows > kMaxRows) {
        return fail(error, u"Число строк вне допустимого диапазона: " + numberText(rows));
    }
    if (columns < 0 || columns > kMaxColumns) {
        return fail(error, u"Число колонок вне допустимого диапазона: " + numberText(columns));
    }

    EditSession session;
    session.document_.valid = true;
    session.document_.versionMajor = 8;
    session.document_.versionMinor = 1;
    session.document_.versionSub = 12;
    session.document_.rows.reserve(static_cast<std::size_t>(rows));
    for (int row = 0; row < rows; ++row) {
        Row fresh;
        fresh.index = row;
        session.document_.rows.push_back(std::move(fresh));
    }
    // Как у платформы в пустом макете: нулевой guid группы и два стилевых цвета.
    session.document_.defaultGroup.guid = v8::base::Guid{}.toString();
    Color darker;
    darker.kind = Color::Kind::Style;
    darker.rawKind = 3;
    darker.rawValue = -1;
    Color plain;
    plain.kind = Color::Kind::Style;
    plain.rawKind = 3;
    plain.rawValue = -3;
    session.document_.colors.push_back(darker);
    session.document_.colors.push_back(plain);
    session.document_.defaultGroup.columns.reserve(static_cast<std::size_t>(columns));
    for (int column = 0; column < columns; ++column) {
        session.document_.defaultGroup.columns.emplace_back(column, 0);
    }
    // Документ создан с нуля: писателю нечего переносить из исходника.
    session.dirty_ = true;
    *out = std::move(session);
    return true;
}

bool EditSession::open(std::span<const std::uint8_t> bytes, EditSession* out,
                       std::u16string* error) {
    if (out == nullptr) {
        return fail(error, u"Не передан результат");
    }
    EditSession session;
    if (!parseBytes(bytes, &session.document_, error)) {
        return false;
    }
    session.originalBytes_.assign(bytes.begin(), bytes.end());
    session.dirty_ = false;
    *out = std::move(session);
    return true;
}

void EditSession::markSaved(std::vector<std::uint8_t> bytes) {
    originalBytes_ = std::move(bytes);
    dirty_ = false;
}

bool EditSession::toBytes(std::vector<std::uint8_t>* out, std::u16string* error,
                          const WriteOptions& options) const {
    // Макет, собранный на эталоне пустого, ещё не имеет заведённых таблиц
    // оформления: в разобранном дереве их места не найти (там одиночные нули,
    // а не таблицы). Такой документ писатель собирает заново — на том же
    // эталоне, поэтому ничего, кроме правки, не теряется. То же правило для
    // любого блока, который модель уже заполнила, а место в дереве не найдено.
    const auto missing = [](bool modelHasContent, const Block& block) {
        return modelHasContent && !block.found();
    };
    bool needSkeleton = false;
    needSkeleton = needSkeleton || missing(!document_.formats.empty(), document_.layout.formats) ||
                   missing(!document_.fonts.empty(), document_.layout.fonts) ||
                   missing(!document_.dataFormats.empty(), document_.layout.dataFormats) ||
                   missing(!document_.colors.empty(), document_.layout.colors) ||
                   missing(!document_.lines.empty(), document_.layout.lines) ||
                   missing(!document_.merges.empty(), document_.layout.merges) ||
                   missing(!document_.namedAreas.empty(), document_.layout.namedAreas) ||
                   missing(!document_.drawings.empty(), document_.layout.drawings) ||
                   missing(document_.printSettings.valid, document_.layout.printSettings);
    // Картинки без места в дереве: писатель вставляет их сразу за цветами,
    // поэтому эталон нужен, только когда и таблицы цветов в дереве нет.
    if (document_.picturesEdited && !document_.pictures.empty() &&
        !document_.layout.pictures.found() && !document_.layout.colors.found()) {
        needSkeleton = true;
    }
    Document prepared = document_;
    if (needSkeleton) {
        prepared.originalRoot.clear();
    }
    return writeBytes(prepared, originalBytes_, dirty_, options, out, error);
}

Row& EditSession::ensureRow(int index) {
    for (std::size_t i = 0; i < document_.rows.size(); ++i) {
        if (document_.rows[i].index == index) {
            return document_.rows[i];
        }
        if (document_.rows[i].index > index) {
            Row fresh;
            fresh.index = index;
            const auto at = document_.rows.begin() + static_cast<std::ptrdiff_t>(i);
            return *document_.rows.insert(at, std::move(fresh));
        }
    }
    Row fresh;
    fresh.index = index;
    document_.rows.push_back(std::move(fresh));
    return document_.rows.back();
}

Cell& EditSession::ensureCell(int row, int column) {
    Row& target = ensureRow(row);
    for (std::size_t i = 0; i < target.cells.size(); ++i) {
        if (target.cells[i].first == column) {
            return target.cells[i].second;
        }
        if (target.cells[i].first > column) {
            const auto at = target.cells.begin() + static_cast<std::ptrdiff_t>(i);
            return target.cells.insert(at, std::make_pair(column, Cell{}))->second;
        }
    }
    target.cells.emplace_back(column, Cell{});
    return target.cells.back().second;
}

bool EditSession::setText(CellAddress at, std::u16string_view text, std::u16string* error) {
    if (!validAddress(at, error)) {
        return false;
    }
    const std::u16string value(text);
    Cell& cell = ensureCell(at.row, at.column);
    cell.text = value;
    cell.raw.clear();
    if (value.empty()) {
        cell.fill = CellFill::Text;
    } else if (looksLikeTemplate(value)) {
        cell.fill = CellFill::Template;
        if (cell.language.empty()) {
            cell.language = u"ru";
        }
    } else {
        cell.fill = CellFill::Text;
        if (cell.language.empty()) {
            cell.language = u"ru";
        }
    }
    cell.rawMarker = cellMarker(cell);
    touch();
    return true;
}

bool EditSession::setFill(CellAddress at, CellFill fill, std::u16string_view text,
                          std::u16string* error) {
    if (!validAddress(at, error)) {
        return false;
    }
    const std::u16string value(text);
    if (fill == CellFill::Parameter && value.empty()) {
        return fail(error, u"Параметру нужно имя");
    }
    Cell& cell = ensureCell(at.row, at.column);
    cell.fill = fill;
    cell.text = value;
    cell.raw.clear();
    switch (fill) {
    case CellFill::Parameter:
        // В файле параметр отличается от текста пустым языком локализации.
        cell.language.clear();
        break;
    case CellFill::Template:
    case CellFill::Text:
        if (cell.language.empty()) {
            cell.language = u"ru";
        }
        break;
    }
    cell.rawMarker = cellMarker(cell);
    touch();
    return true;
}

bool EditSession::setDetails(CellAddress at, std::u16string_view details,
                             std::u16string* error) {
    if (!validAddress(at, error)) {
        return false;
    }
    Cell& cell = ensureCell(at.row, at.column);
    cell.details = details;
    cell.raw.clear();
    cell.rawMarker = cellMarker(cell);
    touch();
    return true;
}

bool EditSession::setCellFormat(CellAddress at, const CellFormat& format,
                                std::u16string* error) {
    if (!validAddress(at, error)) {
        return false;
    }
    const int index = internFormat(format);
    Cell& cell = ensureCell(at.row, at.column);
    cell.format = index;
    // Запись ячейки собирается заново: старый сырой текст хранит прежний формат.
    cell.raw.clear();
    touch();
    return true;
}

bool EditSession::clearRange(CellAddress from, CellAddress to, std::u16string* error) {
    if (!validAddress(from, error) || !validAddress(to, error)) {
        return false;
    }
    const Rect rect = rectOf(from, to);
    bool changed = false;
    for (Row& row : document_.rows) {
        if (row.index < rect.top || row.index > rect.bottom) {
            continue;
        }
        const std::size_t before = row.cells.size();
        row.cells.erase(std::remove_if(row.cells.begin(), row.cells.end(),
                                       [&rect](const std::pair<int, Cell>& cell) {
                                           return cell.first >= rect.left &&
                                                  cell.first <= rect.right;
                                       }),
                        row.cells.end());
        changed = changed || row.cells.size() != before;
    }
    if (changed) {
        touch();
    }
    return true;
}

int EditSession::internFormat(const CellFormat& format) {
    CellFormat prepared = format;
    prepared.syncRaw();
    for (std::size_t i = 0; i < document_.formats.size(); ++i) {
        if (document_.formats[i] == prepared) {
            return static_cast<int>(i) + 1;
        }
    }
    document_.formats.push_back(std::move(prepared));
    touch();
    return static_cast<int>(document_.formats.size());
}

int EditSession::internFont(const FontSpec& font) {
    // Сравниваются поля модели, а не запись целиком: у прочитанного шрифта
    // запись непустая, у собранного правкой — пустая, и одинаковый шрифт иначе
    // задваивался бы при каждой правке.
    const auto same = [](const FontSpec& left, const FontSpec& right) {
        return left.family == right.family && left.sizeTenthPt == right.sizeTenthPt &&
               left.bold == right.bold && left.italic == right.italic &&
               left.underline == right.underline && left.strikeout == right.strikeout;
    };
    for (std::size_t i = 0; i < document_.fonts.size(); ++i) {
        if (same(document_.fonts[i], font)) {
            return static_cast<int>(i);
        }
    }
    document_.fonts.push_back(font);
    touch();
    return static_cast<int>(document_.fonts.size()) - 1;
}

int EditSession::internColor(const Color& color) {
    for (std::size_t i = 0; i < document_.colors.size(); ++i) {
        if (document_.colors[i] == color) {
            return static_cast<int>(i);
        }
    }
    document_.colors.push_back(color);
    touch();
    return static_cast<int>(document_.colors.size()) - 1;
}

int EditSession::internLine(const LineStyle& line) {
    // У линии сравнивается вид и толщина: GUID — опознаватель записи, а не
    // свойство стиля, и вторая сплошная линия того же вида не нужна.
    for (std::size_t i = 0; i < document_.lines.size(); ++i) {
        if (document_.lines[i].kind == line.kind &&
            document_.lines[i].thickness == line.thickness) {
            return static_cast<int>(i);
        }
    }
    document_.lines.push_back(line);
    touch();
    return static_cast<int>(document_.lines.size()) - 1;
}

int EditSession::internDataFormat(const DataFormat& format) {
    for (std::size_t i = 0; i < document_.dataFormats.size(); ++i) {
        if (document_.dataFormats[i].language == format.language &&
            document_.dataFormats[i].pattern == format.pattern) {
            return static_cast<int>(i);
        }
    }
    document_.dataFormats.push_back(format);
    touch();
    return static_cast<int>(document_.dataFormats.size()) - 1;
}

bool EditSession::setCellNumberFormat(CellAddress at, int dataFormat, bool markNegatives,
                                      std::u16string* error) {
    if (!validAddress(at, error)) {
        return false;
    }
    if (dataFormat < -1 || (dataFormat >= 0 &&
                            static_cast<std::size_t>(dataFormat) >= document_.dataFormats.size())) {
        return fail(error, u"Нет формата данных с номером " + numberText(dataFormat));
    }
    CellFormat format;
    if (const Cell* cell = document_.cellAt(at.row, at.column); cell != nullptr) {
        if (const CellFormat* existing = document_.formatAt(cell->format); existing != nullptr) {
            format = *existing;
        }
    }
    format.numberFormat = dataFormat;
    format.markNegatives = markNegatives;
    return setCellFormat(at, format, error);
}

bool EditSession::applyFormat(CellAddress from, CellAddress to, const FormatPatch& patch,
                              std::u16string* error) {
    if (!validAddress(from, error) || !validAddress(to, error)) {
        return false;
    }
    if (patch.empty()) {
        return fail(error, u"Не указано ни одного свойства формата");
    }
    const Rect rect = rectOf(from, to);

    // Линия одна на все стороны диапазона: таблица линий документа общая.
    int lineIndex = -1;
    int borderColor = -1;
    if (patch.borders.setsAnything() && !patch.borders.clear) {
        LineStyle line;
        line.kind = patch.borders.kind;
        line.thickness = patch.borders.thickness;
        lineIndex = internLine(line);
        if (patch.borders.hasColor) {
            Color color;
            color.kind = Color::Kind::Rgb;
            color.rgb = patch.borders.color & 0xFFFFFFu;
            color.rawKind = 0;
            color.rawValue = static_cast<std::int64_t>(color.rgb);
            borderColor = internColor(color);
        }
    }
    const auto internRgb = [this](std::uint32_t rgb) {
        Color color;
        color.kind = Color::Kind::Rgb;
        color.rgb = rgb & 0xFFFFFFu;
        color.rawKind = 0;
        color.rawValue = static_cast<std::int64_t>(color.rgb);
        return internColor(color);
    };

    bool changed = false;
    for (int row = rect.top; row <= rect.bottom; ++row) {
        for (int column = rect.left; column <= rect.right; ++column) {
            // Формат объединения живёт в левой верхней ячейке: остальные его
            // ячейки при отрисовке берут её формат.
            const Merge* merge = document_.mergeAt(row, column);
            if (merge != nullptr && !(merge->top == row && merge->left == column)) {
                continue;
            }
            CellFormat format;
            if (const Cell* cell = document_.cellAt(row, column); cell != nullptr) {
                if (const CellFormat* existing = document_.formatAt(cell->format);
                    existing != nullptr) {
                    format = *existing;
                }
            }

            if (patch.fontFamilySet || patch.fontSizeSet || patch.bold.has_value() ||
                patch.italic.has_value() || patch.underline.has_value() ||
                patch.strikeout.has_value()) {
                FontSpec font;
                if (format.font >= 0 &&
                    static_cast<std::size_t>(format.font) < document_.fonts.size()) {
                    font = document_.fonts[static_cast<std::size_t>(format.font)];
                }
                if (patch.fontFamilySet) {
                    font.family = patch.fontFamily;
                }
                if (patch.fontSizeSet) {
                    font.sizeTenthPt = patch.fontSizeTenthPt;
                }
                if (patch.bold.has_value()) {
                    font.bold = *patch.bold;
                }
                if (patch.italic.has_value()) {
                    font.italic = *patch.italic;
                }
                if (patch.underline.has_value()) {
                    font.underline = *patch.underline;
                }
                if (patch.strikeout.has_value()) {
                    font.strikeout = *patch.strikeout;
                }
                // Шрифт пересобирается из полей: неизмеренные позиции записи
                // теряются, зато известные (кегль, насыщенность, начертание)
                // не теряются никогда.
                font.edited = true;
                format.font = internFont(font);
            }
            if (patch.textColor.has_value()) {
                format.textColor = internRgb(*patch.textColor);
            }
            if (patch.clearTextColor) {
                format.textColor = -1;
            }
            if (patch.fillColor.has_value()) {
                format.bgColor = internRgb(*patch.fillColor);
            }
            if (patch.clearFillColor) {
                format.bgColor = -1;
            }
            if (patch.patternColor.has_value()) {
                format.patternColor = internRgb(*patch.patternColor);
            }
            if (patch.clearPatternColor) {
                format.patternColor = -1;
            }
            if (patch.pattern.has_value()) {
                format.pattern = *patch.pattern;
            }
            if (patch.horizontalAlign.has_value()) {
                format.hAlign = *patch.horizontalAlign;
            }
            if (patch.verticalAlign.has_value()) {
                format.vAlign = *patch.verticalAlign;
            }
            if (patch.textControl.has_value()) {
                format.textControl = *patch.textControl;
            }
            if (patch.orientation.has_value()) {
                format.orientation = *patch.orientation;
            }

            if (patch.borders.setsAnything()) {
                if (patch.borders.clear) {
                    format.borderLeft = -1;
                    format.borderTop = -1;
                    format.borderRight = -1;
                    format.borderBottom = -1;
                } else {
                    const bool outerLeft = rect.left == column;
                    const bool outerRight = rect.right == column;
                    const bool outerTop = rect.top == row;
                    const bool outerBottom = rect.bottom == row;
                    const auto setLeft = patch.borders.all || patch.borders.left ||
                                         (patch.borders.outer && outerLeft) ||
                                         (patch.borders.inner && !outerLeft);
                    const auto setRight = patch.borders.all || patch.borders.right ||
                                          (patch.borders.outer && outerRight) ||
                                          (patch.borders.inner && !outerRight);
                    const auto setTop = patch.borders.all || patch.borders.top ||
                                        (patch.borders.outer && outerTop) ||
                                        (patch.borders.inner && !outerTop);
                    const auto setBottom = patch.borders.all || patch.borders.bottom ||
                                           (patch.borders.outer && outerBottom) ||
                                           (patch.borders.inner && !outerBottom);
                    if (setLeft) {
                        format.borderLeft = lineIndex;
                    }
                    if (setRight) {
                        format.borderRight = lineIndex;
                    }
                    if (setTop) {
                        format.borderTop = lineIndex;
                    }
                    if (setBottom) {
                        format.borderBottom = lineIndex;
                    }
                    if (borderColor >= 0) {
                        format.bordersColor = borderColor;
                    }
                }
            }

            if (patch.clearNumberFormat) {
                format.numberFormat = -1;
            } else if (patch.numberSet) {
                DataFormat dataFormat;
                dataFormat.language = patch.numberLanguage;
                dataFormat.pattern = patch.numberPattern;
                format.numberFormat = internDataFormat(dataFormat);
            }
            if (patch.markNegatives.has_value()) {
                format.markNegatives = *patch.markNegatives;
            }

            const int index = format.isEmpty() ? 0 : internFormat(format);
            Cell& cell = ensureCell(row, column);
            if (cell.format != index) {
                cell.format = index;
                // Запись ячейки хранит прежний номер формата — собираем заново.
                cell.raw.clear();
                touch();
            }
            changed = true;
        }
    }
    if (!changed) {
        return fail(error, u"В диапазоне нет ячеек, к которым применим формат");
    }
    return true;
}

bool EditSession::setRowHeight(int row, int height, std::u16string* error) {
    if (!validRow(row)) {
        return fail(error, u"Номер строки вне допустимого диапазона: " + numberText(row));
    }
    if (height < 0) {
        return fail(error, u"Высота строки не может быть отрицательной");
    }
    Row& target = ensureRow(row);
    CellFormat format;
    if (const CellFormat* existing = document_.formatAt(target.format);
        existing != nullptr) {
        format = *existing;
    }
    format.height = height;
    target.format = format.isEmpty() ? 0 : internFormat(format);
    touch();
    return true;
}

bool EditSession::setColumnWidth(int column, int width, std::u16string* error) {
    if (!validColumn(column)) {
        return fail(error, u"Номер колонки вне допустимого диапазона: " + numberText(column));
    }
    if (width < 0) {
        return fail(error, u"Ширина колонки не может быть отрицательной");
    }
    // Ширина живёт в формате колонки, а колонка описана в каждой группе
    // раскладки: у разных диапазонов строк ширина своя.
    bool found = false;
    const auto applyTo = [&](ColumnGroup& group) {
        for (auto& entry : group.columns) {
            if (entry.first != column) {
                continue;
            }
            CellFormat format;
            if (const CellFormat* existing = document_.formatAt(entry.second);
                existing != nullptr) {
                format = *existing;
            }
            format.width = width;
            entry.second = format.isEmpty() ? 0 : internFormat(format);
            found = true;
        }
    };
    applyTo(document_.defaultGroup);
    for (ColumnGroup& group : document_.extraGroups) {
        applyTo(group);
    }
    if (!found) {
        CellFormat format;
        format.width = width;
        document_.defaultGroup.columns.emplace_back(column, internFormat(format));
        std::sort(document_.defaultGroup.columns.begin(), document_.defaultGroup.columns.end());
    }
    touch();
    return true;
}

bool EditSession::setRowFormat(int row, int format, std::u16string* error) {
    if (!validRow(row)) {
        return fail(error, u"Номер строки вне допустимого диапазона: " + numberText(row));
    }
    if (format < 0 || (format > 0 && document_.formatAt(format) == nullptr)) {
        return fail(error, u"Нет формата с номером " + numberText(format));
    }
    Row& target = ensureRow(row);
    target.format = format;
    touch();
    return true;
}

bool EditSession::insertRows(int before, int count, std::u16string* error) {
    if (!validRow(before)) {
        return fail(error, u"Номер строки вне допустимого диапазона: " + numberText(before));
    }
    if (count <= 0) {
        return fail(error, u"Число вставляемых строк должно быть положительным");
    }
    for (Row& row : document_.rows) {
        if (row.index >= before) {
            row.index += count;
        }
    }
    for (Merge& merge : document_.merges) {
        if (merge.top >= before) {
            merge.top += count;
            merge.bottom += count;
        } else if (merge.bottom >= before) {
            merge.bottom += count;
        }
    }
    for (NamedArea& area : document_.namedAreas) {
        if (area.top >= 0 && area.top >= before) {
            area.top += count;
            if (area.bottom >= 0) {
                area.bottom += count;
            }
        } else if (area.bottom >= 0 && area.bottom >= before) {
            area.bottom += count;
        }
    }
    for (auto& pair : document_.rowGroups) {
        if (pair.first >= before) {
            pair.first += count;
        }
    }
    // Разрывы страниц и группировки адресуют строки так же, как ячейки.
    for (PageBreak& pageBreak : document_.rowBreaks) {
        if (pageBreak.position >= before) {
            pageBreak.position += count;
        }
    }
    for (Grouping& grouping : document_.rowGroupings) {
        if (grouping.begin >= before) {
            grouping.begin += count;
            grouping.end += count;
        } else if (grouping.end >= before) {
            grouping.end += count;
        }
    }
    recomputeGroupingLevels(&document_.rowGroupings);
    for (int offset = 0; offset < count; ++offset) {
        Row fresh;
        fresh.index = before + offset;
        const auto at = std::upper_bound(document_.rows.begin(), document_.rows.end(), fresh.index,
                                         [](int index, const Row& row) {
                                             return index < row.index;
                                         });
        document_.rows.insert(at, std::move(fresh));
    }
    touch();
    return true;
}

bool EditSession::removeRows(int first, int count, std::u16string* error) {
    if (!validRow(first)) {
        return fail(error, u"Номер строки вне допустимого диапазона: " + numberText(first));
    }
    if (count <= 0) {
        return fail(error, u"Число удаляемых строк должно быть положительным");
    }
    document_.rows.erase(std::remove_if(document_.rows.begin(), document_.rows.end(),
                                        [first, count](const Row& row) {
                                            return row.index >= first &&
                                                   row.index < first + count;
                                        }),
                         document_.rows.end());
    for (Row& row : document_.rows) {
        if (row.index >= first + count) {
            row.index -= count;
        }
    }

    std::vector<Merge> merges;
    merges.reserve(document_.merges.size());
    for (const Merge& merge : document_.merges) {
        Merge shifted = merge;
        shifted.top = mapAfterRemove(merge.top, first, count);
        shifted.bottom = mapEndAfterRemove(merge.bottom, first, count);
        if (isDegenerateMerge(shifted)) {
            continue;
        }
        merges.push_back(shifted);
    }
    document_.merges = std::move(merges);

    std::vector<NamedArea> areas;
    areas.reserve(document_.namedAreas.size());
    for (const NamedArea& area : document_.namedAreas) {
        NamedArea shifted = area;
        if (area.top >= 0) {
            shifted.top = mapAfterRemove(area.top, first, count);
            shifted.bottom = mapEndAfterRemove(area.bottom, first, count);
        }
        if (shifted.hasRows() && shifted.bottom < shifted.top) {
            continue; // область целиком попала в удалённые строки
        }
        areas.push_back(std::move(shifted));
    }
    document_.namedAreas = std::move(areas);

    std::vector<std::pair<int, int>> groups;
    groups.reserve(document_.rowGroups.size());
    for (const auto& pair : document_.rowGroups) {
        if (pair.first >= first && pair.first < first + count) {
            continue;
        }
        std::pair<int, int> shifted = pair;
        if (pair.first >= first + count) {
            shifted.first -= count;
        }
        groups.push_back(shifted);
    }
    document_.rowGroups = std::move(groups);

    // Разрывы и группировки: всё, что ниже удалённого участка, поднимается;
    // разрыв (или конец группировки), попавший внутрь, схлопывается к его
    // началу, а группировка, целиком съеденная участком, исчезает.
    {
        std::vector<PageBreak> breaks;
        breaks.reserve(document_.rowBreaks.size());
        for (const PageBreak& pageBreak : document_.rowBreaks) {
            PageBreak shifted = pageBreak;
            shifted.position = mapAfterRemove(pageBreak.position, first, count);
            if (!breaks.empty() && breaks.back().position >= shifted.position) {
                continue; // два разрыва слиплись в один
            }
            breaks.push_back(shifted);
        }
        document_.rowBreaks = std::move(breaks);

        std::vector<Grouping> groupings;
        groupings.reserve(document_.rowGroupings.size());
        for (const Grouping& grouping : document_.rowGroupings) {
            Grouping shifted = grouping;
            shifted.begin = mapAfterRemove(grouping.begin, first, count);
            shifted.end = mapEndAfterRemove(grouping.end, first, count);
            if (shifted.end < shifted.begin) {
                continue;
            }
            groupings.push_back(std::move(shifted));
        }
        document_.rowGroupings = std::move(groupings);
        recomputeGroupingLevels(&document_.rowGroupings);
    }

    touch();
    return true;
}

bool EditSession::insertColumns(int before, int count, std::u16string* error) {
    if (!validColumn(before)) {
        return fail(error, u"Номер колонки вне допустимого диапазона: " + numberText(before));
    }
    if (count <= 0) {
        return fail(error, u"Число вставляемых колонок должно быть положительным");
    }
    for (Row& row : document_.rows) {
        for (auto& cell : row.cells) {
            if (cell.first >= before) {
                cell.first += count;
            }
        }
        // Новые колонки пусты, но место в строке должно быть: правка идёт по
        // разреженной модели, и ячейки появляются при обращении.
        for (int offset = 0; offset < count; ++offset) {
            const int column = before + offset;
            const auto at = std::upper_bound(
                row.cells.begin(), row.cells.end(),
                std::make_pair(column, Cell{}),
                [](const std::pair<int, Cell>& left, const std::pair<int, Cell>& right) {
                    return left.first < right.first;
                });
            row.cells.insert(at, std::make_pair(column, Cell{}));
        }
    }
    for (Merge& merge : document_.merges) {
        if (merge.left >= before) {
            merge.left += count;
            merge.right += count;
        } else if (merge.right >= before) {
            merge.right += count;
        }
    }
    for (NamedArea& area : document_.namedAreas) {
        if (area.left >= 0 && area.left >= before) {
            area.left += count;
            if (area.right >= 0) {
                area.right += count;
            }
        } else if (area.right >= 0 && area.right >= before) {
            area.right += count;
        }
    }
    const auto insertIntoGroup = [&](ColumnGroup& group) {
        for (auto& entry : group.columns) {
            if (entry.first >= before) {
                entry.first += count;
            }
        }
        for (int offset = 0; offset < count; ++offset) {
            group.columns.emplace_back(before + offset, 0);
        }
        std::sort(group.columns.begin(), group.columns.end(),
                  [](const std::pair<int, int>& left, const std::pair<int, int>& right) {
                      return left.first < right.first;
                  });
    };
    insertIntoGroup(document_.defaultGroup);
    for (ColumnGroup& group : document_.extraGroups) {
        insertIntoGroup(group);
    }
    for (PageBreak& pageBreak : document_.columnBreaks) {
        if (pageBreak.position >= before) {
            pageBreak.position += count;
        }
    }
    for (Grouping& grouping : document_.columnGroupings) {
        if (grouping.begin >= before) {
            grouping.begin += count;
            grouping.end += count;
        } else if (grouping.end >= before) {
            grouping.end += count;
        }
    }
    recomputeGroupingLevels(&document_.columnGroupings);
    touch();
    return true;
}

bool EditSession::removeColumns(int first, int count, std::u16string* error) {
    if (!validColumn(first)) {
        return fail(error, u"Номер колонки вне допустимого диапазона: " + numberText(first));
    }
    if (count <= 0) {
        return fail(error, u"Число удаляемых колонок должно быть положительным");
    }
    for (Row& row : document_.rows) {
        row.cells.erase(std::remove_if(row.cells.begin(), row.cells.end(),
                                       [first, count](const std::pair<int, Cell>& cell) {
                                           return cell.first >= first &&
                                                  cell.first < first + count;
                                       }),
                        row.cells.end());
        for (auto& cell : row.cells) {
            if (cell.first >= first + count) {
                cell.first -= count;
            }
        }
    }
    std::vector<Merge> merges;
    merges.reserve(document_.merges.size());
    for (const Merge& merge : document_.merges) {
        Merge shifted = merge;
        shifted.left = mapAfterRemove(merge.left, first, count);
        shifted.right = mapEndAfterRemove(merge.right, first, count);
        if (isDegenerateMerge(shifted)) {
            continue;
        }
        merges.push_back(shifted);
    }
    document_.merges = std::move(merges);

    std::vector<NamedArea> areas;
    areas.reserve(document_.namedAreas.size());
    for (const NamedArea& area : document_.namedAreas) {
        NamedArea shifted = area;
        if (area.left >= 0) {
            shifted.left = mapAfterRemove(area.left, first, count);
            shifted.right = mapEndAfterRemove(area.right, first, count);
        }
        if (shifted.hasColumns() && shifted.right < shifted.left) {
            continue;
        }
        areas.push_back(std::move(shifted));
    }
    document_.namedAreas = std::move(areas);

    const auto removeFromGroup = [&](ColumnGroup& group) {
        group.columns.erase(std::remove_if(group.columns.begin(), group.columns.end(),
                                          [first, count](const std::pair<int, int>& entry) {
                                              return entry.first >= first &&
                                                     entry.first < first + count;
                                          }),
                            group.columns.end());
        for (auto& entry : group.columns) {
            if (entry.first >= first + count) {
                entry.first -= count;
            }
        }
    };
    removeFromGroup(document_.defaultGroup);
    for (ColumnGroup& group : document_.extraGroups) {
        removeFromGroup(group);
    }
    {
        std::vector<PageBreak> breaks;
        breaks.reserve(document_.columnBreaks.size());
        for (const PageBreak& pageBreak : document_.columnBreaks) {
            PageBreak shifted = pageBreak;
            shifted.position = mapAfterRemove(pageBreak.position, first, count);
            if (!breaks.empty() && breaks.back().position >= shifted.position) {
                continue;
            }
            breaks.push_back(shifted);
        }
        document_.columnBreaks = std::move(breaks);

        std::vector<Grouping> groupings;
        groupings.reserve(document_.columnGroupings.size());
        for (const Grouping& grouping : document_.columnGroupings) {
            Grouping shifted = grouping;
            shifted.begin = mapAfterRemove(grouping.begin, first, count);
            shifted.end = mapEndAfterRemove(grouping.end, first, count);
            if (shifted.end < shifted.begin) {
                continue;
            }
            groupings.push_back(std::move(shifted));
        }
        document_.columnGroupings = std::move(groupings);
        recomputeGroupingLevels(&document_.columnGroupings);
    }
    touch();
    return true;
}

bool EditSession::addRowBreak(int row, std::u16string* error) {
    if (!validRow(row)) {
        return fail(error, u"Номер строки вне допустимого диапазона: " + numberText(row));
    }
    const auto at = std::lower_bound(document_.rowBreaks.begin(), document_.rowBreaks.end(), row,
                                     [](const PageBreak& pageBreak, int value) {
                                         return pageBreak.position < value;
                                     });
    if (at != document_.rowBreaks.end() && at->position == row) {
        return true; // разрыв уже стоит
    }
    PageBreak pageBreak;
    pageBreak.position = row;
    document_.rowBreaks.insert(at, pageBreak);
    touch();
    return true;
}

bool EditSession::removeRowBreak(int row, std::u16string* error) {
    const auto at = std::find_if(document_.rowBreaks.begin(), document_.rowBreaks.end(),
                                 [row](const PageBreak& pageBreak) {
                                     return pageBreak.position == row;
                                 });
    if (at == document_.rowBreaks.end()) {
        return fail(error, u"Разрыва страницы по строке " + numberText(row) + u" нет");
    }
    document_.rowBreaks.erase(at);
    touch();
    return true;
}

bool EditSession::addColumnBreak(int column, std::u16string* error) {
    if (!validColumn(column)) {
        return fail(error, u"Номер колонки вне допустимого диапазона: " + numberText(column));
    }
    const auto at = std::lower_bound(document_.columnBreaks.begin(), document_.columnBreaks.end(),
                                     column, [](const PageBreak& pageBreak, int value) {
                                         return pageBreak.position < value;
                                     });
    if (at != document_.columnBreaks.end() && at->position == column) {
        return true;
    }
    PageBreak pageBreak;
    pageBreak.position = column;
    document_.columnBreaks.insert(at, pageBreak);
    touch();
    return true;
}

bool EditSession::removeColumnBreak(int column, std::u16string* error) {
    const auto at = std::find_if(document_.columnBreaks.begin(), document_.columnBreaks.end(),
                                 [column](const PageBreak& pageBreak) {
                                     return pageBreak.position == column;
                                 });
    if (at == document_.columnBreaks.end()) {
        return fail(error, u"Разрыва страницы по колонке " + numberText(column) + u" нет");
    }
    document_.columnBreaks.erase(at);
    touch();
    return true;
}

bool EditSession::clearPageBreaks(std::u16string* error) {
    (void)error;
    if (document_.rowBreaks.empty() && document_.columnBreaks.empty()) {
        return true;
    }
    document_.rowBreaks.clear();
    document_.columnBreaks.clear();
    touch();
    return true;
}

bool EditSession::addRowGrouping(int begin, int end, std::u16string_view title, bool expanded,
                                 std::u16string* error) {
    if (!validRow(begin) || !validRow(end) || end < begin) {
        return fail(error, u"Диапазон группировки строк задан неверно: " + numberText(begin) +
                               u":" + numberText(end));
    }
    Grouping grouping;
    grouping.begin = begin;
    grouping.end = end;
    grouping.expanded = expanded;
    grouping.title = std::u16string(title);
    // Порядок объявления — тот же, что у платформы: по возрастанию начала.
    const auto at = std::upper_bound(document_.rowGroupings.begin(),
                                     document_.rowGroupings.end(), begin,
                                     [](int value, const Grouping& grouping) {
                                         return value < grouping.begin;
                                     });
    document_.rowGroupings.insert(at, std::move(grouping));
    recomputeGroupingLevels(&document_.rowGroupings);
    touch();
    return true;
}

bool EditSession::removeRowGrouping(int index, std::u16string* error) {
    if (index < 0 || index >= static_cast<int>(document_.rowGroupings.size())) {
        return fail(error, u"Номер группировки вне списка: " + numberText(index));
    }
    document_.rowGroupings.erase(document_.rowGroupings.begin() + index);
    recomputeGroupingLevels(&document_.rowGroupings);
    touch();
    return true;
}

bool EditSession::setRowGroupingExpanded(int index, bool expanded, std::u16string* error) {
    if (index < 0 || index >= static_cast<int>(document_.rowGroupings.size())) {
        return fail(error, u"Номер группировки вне списка: " + numberText(index));
    }
    if (document_.rowGroupings[static_cast<std::size_t>(index)].expanded == expanded) {
        return true;
    }
    document_.rowGroupings[static_cast<std::size_t>(index)].expanded = expanded;
    touch();
    return true;
}

bool EditSession::addColumnGrouping(int begin, int end, std::u16string_view title, bool expanded,
                                    std::u16string* error) {
    if (!validColumn(begin) || !validColumn(end) || end < begin) {
        return fail(error, u"Диапазон группировки колонок задан неверно: " + numberText(begin) +
                               u":" + numberText(end));
    }
    Grouping grouping;
    grouping.begin = begin;
    grouping.end = end;
    grouping.expanded = expanded;
    grouping.title = std::u16string(title);
    const auto at = std::upper_bound(document_.columnGroupings.begin(),
                                     document_.columnGroupings.end(), begin,
                                     [](int value, const Grouping& grouping) {
                                         return value < grouping.begin;
                                     });
    document_.columnGroupings.insert(at, std::move(grouping));
    recomputeGroupingLevels(&document_.columnGroupings);
    touch();
    return true;
}

bool EditSession::removeColumnGrouping(int index, std::u16string* error) {
    if (index < 0 || index >= static_cast<int>(document_.columnGroupings.size())) {
        return fail(error, u"Номер группировки колонок вне списка: " + numberText(index));
    }
    document_.columnGroupings.erase(document_.columnGroupings.begin() + index);
    recomputeGroupingLevels(&document_.columnGroupings);
    touch();
    return true;
}

bool EditSession::setColumnGroupingExpanded(int index, bool expanded, std::u16string* error) {
    if (index < 0 || index >= static_cast<int>(document_.columnGroupings.size())) {
        return fail(error, u"Номер группировки колонок вне списка: " + numberText(index));
    }
    if (document_.columnGroupings[static_cast<std::size_t>(index)].expanded == expanded) {
        return true;
    }
    document_.columnGroupings[static_cast<std::size_t>(index)].expanded = expanded;
    touch();
    return true;
}

bool EditSession::merge(CellAddress leftTop, CellAddress rightBottom, std::u16string* error) {
    if (!validAddress(leftTop, error) || !validAddress(rightBottom, error)) {
        return false;
    }
    const Rect wanted = rectOf(leftTop, rightBottom);
    if (wanted.left == wanted.right && wanted.top == wanted.bottom) {
        return fail(error, u"Нечего объединять: указана одна ячейка");
    }
    for (const Merge& merge : document_.merges) {
        const Rect current = mergeRect(merge);
        if (sameRect(current, wanted)) {
            return true; // уже объединено так же
        }
        if (!intersects(current, wanted)) {
            continue;
        }
        const std::u16string bounds =
            u"строки " + numberText(current.top) + u".." + numberText(current.bottom) +
            u", колонки " + numberText(current.left) + u".." + numberText(current.right);
        return fail(error, u"Пересечение с объединением (" + bounds + u")");
    }

    Merge merge;
    merge.left = wanted.left;
    merge.top = wanted.top;
    merge.right = wanted.right;
    merge.bottom = wanted.bottom;
    document_.merges.push_back(merge);
    touch();
    return true;
}

bool EditSession::unmerge(CellAddress at, std::u16string* error) {
    if (!validAddress(at, error)) {
        return false;
    }
    for (std::size_t i = 0; i < document_.merges.size(); ++i) {
        const Merge& merge = document_.merges[i];
        if (at.row >= merge.top && at.row <= merge.bottom && at.column >= merge.left &&
            at.column <= merge.right) {
            document_.merges.erase(document_.merges.begin() + static_cast<std::ptrdiff_t>(i));
            touch();
            return true;
        }
    }
    return fail(error, u"Ячейка не входит в объединение");
}

bool EditSession::addArea(NamedArea area, std::u16string* error) {
    if (area.name.empty()) {
        return fail(error, u"У области должно быть имя");
    }
    for (const NamedArea& existing : document_.namedAreas) {
        if (existing.name == area.name) {
            return fail(error, u"Область уже есть: " + area.name);
        }
    }
    if (!area.hasRows() && !area.hasColumns()) {
        return fail(error, u"У области не заданы границы");
    }
    if (area.hasRows() && area.top > area.bottom) {
        return fail(error, u"Нижняя граница области выше верхней");
    }
    if (area.hasColumns() && area.left > area.right) {
        return fail(error, u"Правая граница области левее левой");
    }
    if (area.guid.empty()) {
        area.guid = v8::base::Guid::generate().toString();
    }
    if (area.hasRows() && area.hasColumns()) {
        area.type = NamedArea::Type::Rectangle;
    } else if (area.hasRows()) {
        area.type = NamedArea::Type::Rows;
    } else {
        area.type = NamedArea::Type::Columns;
    }
    document_.namedAreas.push_back(std::move(area));
    touch();
    return true;
}

bool EditSession::removeArea(std::u16string_view name, std::u16string* error) {
    for (std::size_t i = 0; i < document_.namedAreas.size(); ++i) {
        if (document_.namedAreas[i].name == name) {
            document_.namedAreas.erase(document_.namedAreas.begin() +
                                       static_cast<std::ptrdiff_t>(i));
            touch();
            return true;
        }
    }
    return fail(error, u"Область не найдена: " + std::u16string(name));
}

bool EditSession::setPrintSettings(const PrintSettings& settings, std::u16string* error) {
    if (settings.orientation != 1 && settings.orientation != 2) {
        return fail(error, u"Ориентация страницы должна быть 1 (книжная) или 2 (альбомная)");
    }
    if (settings.scale <= 0 || settings.scale > 1000) {
        return fail(error, u"Масштаб печати должен быть от 1 до 1000 %");
    }
    PrintSettings prepared = settings;
    prepared.valid = true;
    prepared.edited = true;
    document_.printSettings = std::move(prepared);
    touch();
    return true;
}

Drawing drawingForRange(DrawingKind kind, CellAddress from, CellAddress to) {
    Drawing drawing;
    drawing.kind = kind;
    drawing.colStart = std::min(from.column, to.column);
    drawing.rowStart = std::min(from.row, to.row);
    const int lastColumn = std::max(from.column, to.column);
    const int lastRow = std::max(from.row, to.row);
    const bool singleRow = from.row == to.row;
    const bool singleColumn = from.column == to.column;
    if (kind == DrawingKind::Line && singleRow && !singleColumn) {
        // Горизонтальная линия: по верхней границе строки.
        drawing.colEnd = lastColumn + 1;
        drawing.rowEnd = drawing.rowStart;
    } else if (kind == DrawingKind::Line && singleColumn && !singleRow) {
        // Вертикальная линия: по левой границе колонки.
        drawing.colEnd = drawing.colStart;
        drawing.rowEnd = lastRow + 1;
    } else {
        // Прямоугольник, надпись и наклонная линия — от левого верхнего угла
        // диапазона до правой нижней границы.
        drawing.colEnd = lastColumn + 1;
        drawing.rowEnd = lastRow + 1;
    }
    return drawing;
}
bool EditSession::validateDrawing(const Drawing& drawing, std::u16string* error) {
    if (drawing.kind == DrawingKind::Other) {
        return fail(error, u"Вид рисунка не задан");
    }
    if (drawing.colStart < 0 || drawing.rowStart < 0) {
        return fail(error, u"Рисунок начинается до первой ячейки");
    }
    if (drawing.colEnd < drawing.colStart || drawing.rowEnd < drawing.rowStart) {
        return fail(error, u"Конец рисунка раньше его начала");
    }
    if (drawing.offsetLeft < 0 || drawing.offsetTop < 0 || drawing.offsetRight < 0 ||
        drawing.offsetBottom < 0) {
        return fail(error, u"Смещение рисунка внутри ячейки отрицательное");
    }
    if (drawing.kind == DrawingKind::Text && drawing.text.empty()) {
        return fail(error, u"У надписи нет текста");
    }
    if (drawing.kind == DrawingKind::Picture && drawing.picture <= 0) {
        return fail(error, u"У картинки не задан номер в таблице картинок");
    }
    if (drawing.pictureSize < 0) {
        return fail(error, u"Не задан способ вписывания картинки");
    }
    return true;
}

int EditSession::maxDrawingId() const {
    int maxId = 0;
    for (const Drawing& drawing : document_.drawings) {
        maxId = std::max(maxId, drawing.id);
    }
    return maxId;
}

bool EditSession::addDrawing(Drawing drawing, std::u16string* error) {
    if (!validateDrawing(drawing, error)) {
        return false;
    }
    if (drawing.id <= 0) {
        drawing.id = maxDrawingId() + 1;
    }
    // Рисунок без формата не виден: у платформы вид и толщина линий границы
    // хранятся в формате рисунка, а у нового объекта формата нет.  Даём
    // прямоугольнику и линии тонкую чёрную рамку — так же поступает 1С.
    if (drawing.format <= 0 &&
        (drawing.kind == DrawingKind::Rectangle || drawing.kind == DrawingKind::Line)) {
        LineStyle line;
        line.kind = 1; // сплошная
        line.thickness = 1;
        const int lineIndex = internLine(line);
        Color black;
        black.kind = Color::Kind::Rgb;
        black.rgb = 0;
        const int colorIndex = internColor(black);
        CellFormat format;
        format.borderLeft = lineIndex;
        format.borderTop = lineIndex;
        format.borderRight = lineIndex;
        format.borderBottom = lineIndex;
        format.bordersColor = colorIndex;
        drawing.format = internFormat(format);
    }
    drawing.edited = true;
    drawing.raw.clear();
    document_.drawings.push_back(std::move(drawing));
    touch();
    return true;
}

bool EditSession::removeDrawing(int index, std::u16string* error) {
    if (index < 0 || index >= static_cast<int>(document_.drawings.size())) {
        return fail(error, u"Рисунка с таким номером нет");
    }
    document_.drawings.erase(document_.drawings.begin() + static_cast<std::ptrdiff_t>(index));
    touch();
    return true;
}

bool EditSession::setDrawing(int index, const Drawing& drawing, std::u16string* error) {
    if (index < 0 || index >= static_cast<int>(document_.drawings.size())) {
        return fail(error, u"Рисунка с таким номером нет");
    }
    if (!validateDrawing(drawing, error)) {
        return false;
    }
    Drawing prepared = drawing;
    if (prepared.id <= 0) {
        prepared.id = document_.drawings[static_cast<std::size_t>(index)].id;
    }
    prepared.edited = true;
    prepared.raw.clear();
    document_.drawings[static_cast<std::size_t>(index)] = std::move(prepared);
    touch();
    return true;
}

int EditSession::addPicture(std::vector<std::uint8_t> data, std::u16string* error) {
    if (data.empty()) {
        fail(error, u"Картинка пустая: нет данных изображения");
        return -1;
    }
    Picture picture;
    picture.data = std::move(data);
    picture.edited = true;
    document_.pictures.push_back(std::move(picture));
    document_.picturesEdited = true;
    touch();
    return static_cast<int>(document_.pictures.size());
}

bool EditSession::setPicture(int index1based, std::vector<std::uint8_t> data,
                             std::u16string* error) {
    if (index1based <= 0 ||
        static_cast<std::size_t>(index1based) > document_.pictures.size()) {
        return fail(error, u"Картинки с таким номером нет");
    }
    if (data.empty()) {
        return fail(error, u"Картинка пустая: нет данных изображения");
    }
    Picture& picture = document_.pictures[static_cast<std::size_t>(index1based - 1)];
    picture.data = std::move(data);
    picture.ref.clear();
    picture.edited = true;
    picture.raw.clear();
    document_.picturesEdited = true;
    touch();
    return true;
}

bool EditSession::removePicture(int index1based, std::u16string* error) {
    if (index1based <= 0 ||
        static_cast<std::size_t>(index1based) > document_.pictures.size()) {
        return fail(error, u"Картинки с таким номером нет");
    }
    for (const Drawing& drawing : document_.drawings) {
        if (drawing.picture == index1based) {
            return fail(error, u"На картинку ссылается рисунок: сначала удалите его");
        }
    }
    document_.pictures.erase(document_.pictures.begin() + (index1based - 1));
    // Номера картинок у ссылок после удалённой сдвигаются.
    for (Drawing& drawing : document_.drawings) {
        if (drawing.picture > index1based) {
            --drawing.picture;
            if (drawing.edited) {
                drawing.raw.clear();
            }
        }
    }
    document_.picturesEdited = true;
    touch();
    return true;
}

DocumentSnapshot EditSession::snapshot(int firstRow, int lastRow) const {
    DocumentSnapshot snapshot;
    snapshot.firstRow = firstRow;
    snapshot.lastRow = lastRow;
    const bool toEnd = lastRow == kToEndOfDocument;
    for (const Row& row : document_.rows) {
        if (row.index < firstRow) {
            continue;
        }
        if (!toEnd && row.index > lastRow) {
            continue;
        }
        snapshot.rows.push_back(row);
    }
    snapshot.merges = document_.merges;
    snapshot.namedAreas = document_.namedAreas;
    snapshot.printSettings = document_.printSettings;
    snapshot.defaultGroup = document_.defaultGroup;
    snapshot.extraGroups = document_.extraGroups;
    snapshot.rowGroups = document_.rowGroups;
    snapshot.drawings = document_.drawings;
    snapshot.pictures = document_.pictures;
    snapshot.picturesEdited = document_.picturesEdited;
    snapshot.rowBreaks = document_.rowBreaks;
    snapshot.columnBreaks = document_.columnBreaks;
    snapshot.rowGroupings = document_.rowGroupings;
    snapshot.columnGroupings = document_.columnGroupings;
    return snapshot;
}

bool EditSession::restore(const DocumentSnapshot& snapshot, std::u16string* error) {
    if (snapshot.firstRow < 0) {
        return fail(error, u"Снимок участка начинается до первой строки");
    }
    const bool toEnd = snapshot.toEnd();
    document_.rows.erase(
        std::remove_if(document_.rows.begin(), document_.rows.end(),
                       [&snapshot, toEnd](const Row& row) {
                           if (row.index < snapshot.firstRow) {
                               return false;
                           }
                           return toEnd || row.index <= snapshot.lastRow;
                       }),
        document_.rows.end());
    // Строки снимка встают на своё место: после строк, что остались выше
    // участка, и перед строками, что остались ниже (у ограниченного участка).
    std::size_t insertAt = 0;
    while (insertAt < document_.rows.size() &&
           document_.rows[insertAt].index < snapshot.firstRow) {
        ++insertAt;
    }
    for (std::size_t i = 0; i < snapshot.rows.size(); ++i) {
        document_.rows.insert(document_.rows.begin() + static_cast<std::ptrdiff_t>(insertAt + i),
                              snapshot.rows[i]);
    }
    document_.merges = snapshot.merges;
    document_.namedAreas = snapshot.namedAreas;
    document_.printSettings = snapshot.printSettings;
    document_.defaultGroup = snapshot.defaultGroup;
    document_.extraGroups = snapshot.extraGroups;
    document_.rowGroups = snapshot.rowGroups;
    document_.drawings = snapshot.drawings;
    document_.pictures = snapshot.pictures;
    document_.picturesEdited = snapshot.picturesEdited;
    document_.rowBreaks = snapshot.rowBreaks;
    document_.columnBreaks = snapshot.columnBreaks;
    document_.rowGroupings = snapshot.rowGroupings;
    document_.columnGroupings = snapshot.columnGroupings;
    touch();
    return true;
}

} // namespace v8::mxl
