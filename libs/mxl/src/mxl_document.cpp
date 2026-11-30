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
    int maximum = 0;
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

} // namespace v8::mxl
