// Проверка согласованности табличного документа.

#include "v8/mxl/mxl_validate.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace v8::mxl {
namespace {

std::u16string numberText(int value) {
    const std::string text = std::to_string(value);
    return std::u16string(text.begin(), text.end());
}

std::u16string cellText(int row, int column) {
    return u"строка " + numberText(row) + u", колонка " + numberText(column);
}

bool colorIndexValid(const Document& document, int index) {
    return index < 0 || static_cast<std::size_t>(index) < document.colors.size();
}

bool formatIndexValid(const Document& document, int index) {
    return index == 0 || document.formatAt(index) != nullptr;
}

bool lineIndexValid(const Document& document, int index) {
    return index < 0 || static_cast<std::size_t>(index) < document.lines.size();
}

bool overlaps(const Merge& left, const Merge& right) {
    return !(left.right < right.left || right.right < left.left || left.bottom < right.top ||
             right.bottom < left.top);
}

} // namespace

std::vector<Issue> validate(const Document& document) {
    std::vector<Issue> issues;
    const auto error = [&issues](std::u16string text) {
        issues.push_back(Issue{Issue::Severity::Error, std::move(text)});
    };
    const auto warning = [&issues](std::u16string text) {
        issues.push_back(Issue{Issue::Severity::Warning, std::move(text)});
    };

    if (!document.valid) {
        error(u"Документ не разобран");
        return issues;
    }
    if (!(document.versionMajor == 8 && document.versionMinor == 1)) {
        warning(u"Необычная версия формата: " + numberText(document.versionMajor) + u"." +
                numberText(document.versionMinor) + u"." + numberText(document.versionSub));
    }

    // Строки: номера строго возрастают, формат существует, ячейки по порядку.
    int previousRow = -1;
    for (const Row& row : document.rows) {
        if (row.index <= previousRow) {
            error(u"Номера строк не возрастают: " + numberText(row.index) + u" после " +
                  numberText(previousRow));
        }
        previousRow = row.index;
        if (!formatIndexValid(document, row.format)) {
            error(u"Строка " + numberText(row.index) + u" ссылается на формат " +
                  numberText(row.format) + u", которого нет");
        }
        int previousColumn = -1;
        for (const auto& cell : row.cells) {
            if (cell.first <= previousColumn) {
                error(u"Ячейки строки " + numberText(row.index) +
                      u" идут не по возрастанию колонок");
            }
            previousColumn = cell.first;
            if (!formatIndexValid(document, cell.second.format)) {
                error(u"Ячейка " + cellText(row.index, cell.first) + u" ссылается на формат " +
                      numberText(cell.second.format) + u", которого нет");
            }
            if (cell.second.fill == CellFill::Parameter && cell.second.text.empty()) {
                error(u"Ячейка " + cellText(row.index, cell.first) +
                      u" заполнена параметром без имени");
            }
            if (cell.second.dataFormat < 0 ||
                static_cast<std::size_t>(cell.second.dataFormat) >
                    document.dataFormats.size()) {
                error(u"Ячейка " + cellText(row.index, cell.first) + u" ссылается на формат "
                      u"данных " +
                      numberText(cell.second.dataFormat) + u", которого нет");
            }
        }
    }

    // Форматы: ссылки на шрифты, линии и цвета.
    for (std::size_t i = 0; i < document.formats.size(); ++i) {
        const CellFormat& format = document.formats[i];
        const std::u16string index = numberText(static_cast<int>(i) + 1);
        if (format.font >= 0 && static_cast<std::size_t>(format.font) >= document.fonts.size()) {
            error(u"Формат " + index + u" ссылается на шрифт " + numberText(format.font) +
                  u", которого нет");
        }
        const int borders[4] = {format.borderLeft, format.borderTop, format.borderRight,
                                format.borderBottom};
        for (const int border : borders) {
            if (!lineIndexValid(document, border)) {
                error(u"Формат " + index + u" ссылается на линию " + numberText(border) +
                      u", которой нет");
            }
        }
        const int colors[3] = {format.bordersColor, format.textColor, format.bgColor};
        for (const int color : colors) {
            if (!colorIndexValid(document, color)) {
                error(u"Формат " + index + u" ссылается на цвет " + numberText(color) +
                      u", которого нет");
            }
        }
        // Числовой формат (бит 24 маски) — 0-базный индекс таблицы форматов данных.
        if (format.numberFormat >= 0 &&
            static_cast<std::size_t>(format.numberFormat) >= document.dataFormats.size()) {
            error(u"Формат " + index + u" ссылается на формат данных " +
                  numberText(format.numberFormat) + u", которого нет");
        }
    }

    // Группы колонок.
    const auto checkGroup = [&](const ColumnGroup& group, const std::u16string& name) {
        int previousColumn = -1;
        for (const auto& column : group.columns) {
            if (column.first <= previousColumn) {
                error(u"Колонки в " + name + u" идут не по возрастанию");
            }
            previousColumn = column.first;
            if (!formatIndexValid(document, column.second)) {
                error(name + u" ссылается на формат " + numberText(column.second) +
                      u", которого нет");
            }
        }
    };
    checkGroup(document.defaultGroup, u"раскладке колонок");
    for (std::size_t i = 0; i < document.extraGroups.size(); ++i) {
        checkGroup(document.extraGroups[i],
                   u"дополнительной раскладке " + numberText(static_cast<int>(i) + 1));
    }
    int previousPair = -1;
    for (const auto& pair : document.rowGroups) {
        if (pair.first < 0 || pair.first <= previousPair) {
            error(u"Привязки строк к раскладке идут не по возрастанию");
        }
        previousPair = pair.first;
        if (pair.second < 0 || static_cast<std::size_t>(pair.second) >= document.extraGroups.size()) {
            error(u"Строка " + numberText(pair.first) + u" ссылается на раскладку " +
                  numberText(pair.second) + u", которой нет");
        }
    }

    // Объединения: границы и пересечения.
    for (std::size_t i = 0; i < document.merges.size(); ++i) {
        const Merge& merge = document.merges[i];
        const std::u16string index = numberText(static_cast<int>(i) + 1);
        if (merge.left < 0 || merge.top < 0 || merge.right < merge.left ||
            merge.bottom < merge.top) {
            error(u"Объединение " + index + u" задано неверными границами");
            continue;
        }
        for (std::size_t k = i + 1; k < document.merges.size(); ++k) {
            if (overlaps(merge, document.merges[k])) {
                error(u"Объединения " + index + u" и " + numberText(static_cast<int>(k) + 1) +
                      u" пересекаются");
            }
        }
    }

    // Именованные области.
    std::vector<std::u16string> names;
    for (const NamedArea& area : document.namedAreas) {
        if (area.name.empty()) {
            error(u"Именованная область без имени");
            continue;
        }
        if (std::find(names.begin(), names.end(), area.name) != names.end()) {
            error(u"Именованная область повторяется: " + area.name);
        }
        names.push_back(area.name);
        switch (area.type) {
        case NamedArea::Type::Rows:
            if (!area.hasRows()) {
                error(u"Область " + area.name + u" названа областью строк без границ строк");
            }
            break;
        case NamedArea::Type::Columns:
            if (!area.hasColumns()) {
                error(u"Область " + area.name + u" названа областью колонок без границ колонок");
            }
            break;
        case NamedArea::Type::Rectangle:
            if (!area.hasRows() || !area.hasColumns()) {
                error(u"Область " + area.name + u" названа прямоугольником без двух границ");
            }
            break;
        case NamedArea::Type::Unknown:
            error(u"У области " + area.name + u" не заданы границы");
            break;
        }
        if (area.hasRows() && area.top > area.bottom) {
            error(u"Область " + area.name + u": нижняя граница выше верхней");
        }
        if (area.hasColumns() && area.left > area.right) {
            error(u"Область " + area.name + u": правая граница левее левой");
        }
    }

    // Печать.
    if (document.printSettings.valid) {
        const PrintSettings& settings = document.printSettings;
        if (settings.orientation != 1 && settings.orientation != 2) {
            error(u"Ориентация печати должна быть 1 или 2, а не " +
                  numberText(settings.orientation));
        }
        if (settings.scale <= 0 || settings.scale > 1000) {
            error(u"Масштаб печати вне диапазона 1…1000 %: " + numberText(settings.scale));
        }
    }

    // Графические объекты и картинки.
    for (std::size_t i = 0; i < document.drawings.size(); ++i) {
        const Drawing& drawing = document.drawings[i];
        const std::u16string index = numberText(static_cast<int>(i) + 1);
        if (!formatIndexValid(document, drawing.format)) {
            error(u"Графический объект " + index + u" ссылается на формат " +
                  numberText(drawing.format) + u", которого нет");
        }
        if (drawing.kind == DrawingKind::Picture) {
            if (drawing.picture > 0 &&
                static_cast<std::size_t>(drawing.picture) > document.pictures.size()) {
                error(u"Графический объект " + index + u" ссылается на картинку " +
                      numberText(drawing.picture) + u", которой нет");
            } else if (drawing.picture <= 0 && drawing.edited) {
                error(u"У картинки " + index + u" не задан номер в таблице картинок");
            }
            if (drawing.pictureSize < 0) {
                error(u"У картинки " + index + u" не задан способ вписывания");
            }
        }
        // Координаты проверяются только у понятных видов: у остальных порядок
        // полей не измерен, и «конец раньше начала» у них — не ошибка модели.
        const bool knownKind = drawing.kind == DrawingKind::Rectangle ||
                               drawing.kind == DrawingKind::Text ||
                               drawing.kind == DrawingKind::Picture;
        if (knownKind &&
            (drawing.colEnd < drawing.colStart || drawing.rowEnd < drawing.rowStart)) {
            error(u"Графический объект " + index + u" задан неверными координатами");
        }
    }

    // Разрывы страниц и группировки.
    int previousBreak = -1;
    for (const PageBreak& pageBreak : document.rowBreaks) {
        if (pageBreak.position <= previousBreak) {
            error(u"Разрывы страниц по строкам идут не по возрастанию");
        }
        previousBreak = pageBreak.position;
    }
    previousBreak = -1;
    for (const PageBreak& pageBreak : document.columnBreaks) {
        if (pageBreak.position <= previousBreak) {
            error(u"Разрывы страниц по колонкам идут не по возрастанию");
        }
        previousBreak = pageBreak.position;
    }
    const auto checkGroupings = [&](const std::vector<Grouping>& groupings,
                                    const std::u16string& what) {
        for (std::size_t i = 0; i < groupings.size(); ++i) {
            const Grouping& grouping = groupings[i];
            const std::u16string index = numberText(static_cast<int>(i) + 1);
            if (grouping.begin < 0 || grouping.end < grouping.begin) {
                error(what + u" " + index + u" задана неверными границами");
                continue;
            }
            if (grouping.level < 0) {
                error(what + u" " + index + u" задан отрицательный уровень");
            }
            if (grouping.headerPlacement < 0 || grouping.headerPlacement > 2) {
                error(what + u" " + index + u" задано неверное размещение заголовка");
            }
        }
    };
    checkGroupings(document.rowGroupings, u"Группировка строк");
    checkGroupings(document.columnGroupings, u"Группировка колонок");

    return issues;
}

bool hasErrors(const std::vector<Issue>& issues) {
    return std::any_of(issues.begin(), issues.end(),
                       [](const Issue& issue) { return issue.isError(); });
}

std::u16string summarize(const std::vector<Issue>& issues) {
    int errors = 0;
    int warnings = 0;
    for (const Issue& issue : issues) {
        if (issue.isError()) {
            ++errors;
        } else {
            ++warnings;
        }
    }
    if (errors == 0 && warnings == 0) {
        return u"расхождений нет";
    }
    std::u16string text;
    if (errors > 0) {
        text += u"ошибок: " + numberText(errors);
    }
    if (warnings > 0) {
        if (!text.empty()) {
            text += u", ";
        }
        text += u"предупреждений: " + numberText(warnings);
    }
    return text;
}

} // namespace v8::mxl
