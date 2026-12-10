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
    return writeBytes(document_, originalBytes_, dirty_, options, out, error);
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

} // namespace v8::mxl
