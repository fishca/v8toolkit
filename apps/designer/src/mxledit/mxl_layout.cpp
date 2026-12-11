#include "mxledit/mxl_layout.h"

#include <algorithm>
#include <cmath>

#include <QFontMetricsF>

namespace v8::mxledit {

QString toQString(const std::u16string& text) {
    return QString::fromStdU16String(text);
}

std::u16string fromQString(const QString& text) {
    return text.toStdU16String();
}

int pixelSizeForTenthPt(int sizeTenthPt) {
    return std::max(1, qRound(sizeTenthPt / 10.0 * kDpi / 72.0));
}

void MxlLayout::setDocument(const v8::mxl::Document* document) {
    document_ = document;
    rebuild();
}

void MxlLayout::rebuild() {
    columnLeft_.clear();
    rowTop_.clear();
    rowHeight_.clear();
    contentWidth_ = 0.0;
    contentHeight_ = 0.0;
    columnCount_ = 0;
    rowCount_ = 0;
    documentColumnCount_ = 0;
    documentRowCount_ = 0;
    if (!valid()) {
        return;
    }
    documentColumnCount_ = std::max(0, document_->maxColumn() + 1);
    // У пустого макета `maxRowIndex()` возвращает 0: редактору нужна хотя бы
    // одна строка, иначе некуда ставить курсор.
    documentRowCount_ = std::max(1, document_->maxRowIndex() + 1);

    QFont standardFont(QStringLiteral("Arial"));
    standardFont.setPixelSize(pixelSizeForTenthPt(kStandardFontTenthPt));
    baseFont_ = standardFont;
    if (!document_->fonts.empty()) {
        const v8::mxl::FontSpec& spec = document_->fonts.front();
        if (!spec.family.empty()) {
            baseFont_.setFamily(toQString(spec.family));
        }
        if (spec.sizeTenthPt > 0) {
            baseFont_.setPixelSize(pixelSizeForTenthPt(spec.sizeTenthPt));
        }
        baseFont_.setBold(spec.bold);
        baseFont_.setItalic(spec.italic);
        baseFont_.setUnderline(spec.underline);
        baseFont_.setStrikeOut(spec.strikeout);
    }

    // Ширина колонки в 1С — в 1/8 ширины «стандартного символа» (Arial 10), а не
    // шрифта конкретного макета, поэтому меряем всегда стандартным шрифтом.
    QFontMetricsF standardMetrics(standardFont);
    characterWidth_ = standardMetrics.horizontalAdvance(QLatin1Char('0'));
    if (characterWidth_ <= 0.0) {
        characterWidth_ = standardMetrics.averageCharWidth();
    }
    if (characterWidth_ <= 0.0) {
        characterWidth_ = 7.0;
    }

    // Колонки раньше строк: автовысота строки с переносом текста меряется по
    // ширине ячейки, то есть по уже известным границам колонок.
    ensureSize(0, documentColumnCount_);
    ensureSize(documentRowCount_, 0);
}

void MxlLayout::ensureSize(int rows, int columns) {
    if (!valid()) {
        return;
    }
    const int wantedColumns = std::max(columns, columnCount_);
    if (wantedColumns > columnCount_) {
        // Левая граница первой недостающей колонки — либо поле листа (колонок
        // ещё нет), либо правая граница последней известной.
        double x = columnLeft_.empty() ? kMargin : columnLeft_.back();
        for (int column = columnCount_; column < wantedColumns; ++column) {
            if (column >= static_cast<int>(columnLeft_.size())) {
                columnLeft_.push_back(x);
            }
            const double units =
                column < documentColumnCount_ ? columnUnitsFor(column) : kDefaultColumnUnits;
            double width = units / kColumnUnitsPerChar * characterWidth_;
            if (collapseGroups_ && columnHiddenByGroup(column)) {
                width = 0.0;
            }
            x += width;
        }
        columnLeft_.push_back(x); // правая граница последней колонки
        columnCount_ = wantedColumns;
        contentWidth_ = x + kMargin;
    }

    const int wantedRows = std::max(rows, rowCount_);
    if (wantedRows > rowCount_) {
        double y = rowTop_.empty() ? kMargin : rowTop_.back() + rowHeight_.back();
        for (int row = rowCount_; row < wantedRows; ++row) {
            rowTop_.push_back(y);
            double height = kDefaultRowHeight;
            if (row < documentRowCount_) {
                const double units = rowUnitsFor(row);
                height = units > 0.0 ? units / kInchUnits * kDpi : autoRowHeight(row);
            }
            if (collapseGroups_ && rowHiddenByGroup(row)) {
                height = 0.0;
            }
            rowHeight_.push_back(height);
            y += height;
        }
        rowCount_ = wantedRows;
        contentHeight_ = y + kMargin;
    }
}

void MxlLayout::setCollapseGroups(bool enabled) {
    if (collapseGroups_ == enabled) {
        return;
    }
    collapseGroups_ = enabled;
    rebuild();
}

bool MxlLayout::rowHiddenByGroup(int row) const {
    if (!valid() || row < 0) {
        return false;
    }
    for (const v8::mxl::Grouping& grouping : document_->rowGroupings) {
        if (grouping.expanded) {
            continue;
        }
        if (row > grouping.begin && row <= grouping.end) {
            return true;
        }
    }
    return false;
}

bool MxlLayout::columnHiddenByGroup(int column) const {
    if (!valid() || column < 0) {
        return false;
    }
    for (const v8::mxl::Grouping& grouping : document_->columnGroupings) {
        if (grouping.expanded) {
            continue;
        }
        if (column > grouping.begin && column <= grouping.end) {
            return true;
        }
    }
    return false;
}

double MxlLayout::columnUnitsFor(int column) const {
    if (!valid()) {
        return kDefaultColumnUnits;
    }
    for (const auto& entry : document_->defaultGroup.columns) {
        if (entry.first != column) {
            continue;
        }
        const v8::mxl::CellFormat* format = document_->formatAt(entry.second);
        if (format != nullptr && format->width > 0) {
            return format->width;
        }
        break;
    }
    return kDefaultColumnUnits;
}

double MxlLayout::rowUnitsFor(int row) const {
    if (!valid()) {
        return 0.0;
    }
    for (const v8::mxl::Row& entry : document_->rows) {
        if (entry.index != row) {
            continue;
        }
        const v8::mxl::CellFormat* format = document_->formatAt(entry.format);
        if (format != nullptr && format->height > 0) {
            return format->height;
        }
        break;
    }
    return 0.0;
}

double MxlLayout::autoRowHeight(int row) const {
    if (!valid()) {
        return kDefaultRowHeight;
    }
    const v8::mxl::Row* target = nullptr;
    for (const v8::mxl::Row& entry : document_->rows) {
        if (entry.index == row) {
            target = &entry;
            break;
        }
    }
    double maximum = QFontMetricsF(baseFont_).height();
    if (target != nullptr) {
        if (const v8::mxl::CellFormat* rowFormat = document_->formatAt(target->format);
            rowFormat != nullptr) {
            maximum = std::max(maximum, QFontMetricsF(fontForFormat(rowFormat)).height());
        }
        for (const auto& cell : target->cells) {
            const v8::mxl::CellFormat* format = document_->formatAt(cell.second.format);
            if (format == nullptr) {
                continue;
            }
            const QFont font = fontForFormat(format);
            QFontMetricsF metrics(font);
            maximum = std::max(maximum, metrics.height());
            if (format->textControl != 3 || cell.second.text.empty()) {
                continue;
            }
            const QRectF bounds = cellRect(row, cell.first);
            const double width = bounds.width() - 4.0;
            if (width <= 1.0) {
                continue;
            }
            const QRectF text = metrics.boundingRect(QRectF(0.0, 0.0, width, 100000.0),
                                                     Qt::TextWordWrap, toQString(cell.second.text));
            maximum = std::max(maximum, text.height() + 2.0);
        }
    }
    return std::max(14.0, std::ceil(maximum + 1.0));
}

double MxlLayout::columnLeft(int column) const {
    if (column <= 0) {
        return kMargin;
    }
    if (columnLeft_.empty()) {
        return kMargin;
    }
    if (column < static_cast<int>(columnLeft_.size())) {
        return columnLeft_[static_cast<std::size_t>(column)];
    }
    return columnLeft_.back();
}

double MxlLayout::columnWidth(int column) const {
    if (column < 0 || column >= columnCount_) {
        return 0.0;
    }
    return columnLeft(column + 1) - columnLeft(column);
}

double MxlLayout::rowTop(int row) const {
    if (row < 0) {
        return kMargin;
    }
    if (rowTop_.empty()) {
        return kMargin;
    }
    if (row < static_cast<int>(rowTop_.size())) {
        return rowTop_[static_cast<std::size_t>(row)];
    }
    return rowTop_.back() + rowHeight_.back();
}

double MxlLayout::rowHeight(int row) const {
    if (row < 0 || row >= rowCount_) {
        return 0.0;
    }
    return rowHeight_[static_cast<std::size_t>(row)];
}

QRectF MxlLayout::mergedRect(int left, int top, int right, int bottom) const {
    if (!valid() || left < 0 || top < 0 || right < left || bottom < top) {
        return QRectF();
    }
    if (right >= columnCount_ || bottom >= rowCount_) {
        return QRectF();
    }
    const double x0 = columnLeft(left);
    const double x1 = columnLeft(right + 1);
    const double y0 = rowTop(top);
    const double y1 = rowTop(bottom) + rowHeight(bottom);
    return QRectF(x0, y0, x1 - x0, y1 - y0);
}

QRectF MxlLayout::cellRect(int row, int column) const {
    if (!valid() || row < 0 || column < 0) {
        return QRectF();
    }
    if (const v8::mxl::Merge* merge = document_->mergeAt(row, column); merge != nullptr) {
        return mergedRect(merge->left, merge->top, merge->right, merge->bottom);
    }
    return mergedRect(column, row, column, row);
}

bool MxlLayout::drawingPoints(const v8::mxl::Drawing& drawing, QPointF* begin, QPointF* end) const {
    if (!valid() || begin == nullptr || end == nullptr) {
        return false;
    }
    const int left = std::max(0, drawing.colStart);
    const int top = std::max(0, drawing.rowStart);
    const int right = std::max(0, drawing.colEnd);
    const int bottom = std::max(0, drawing.rowEnd);
    // Конец может стоять на границе за последней колонкой/строкой: у
    // прямоугольника, покрывающего клетки до края листа, это ровно она.
    if (left >= columnCount_ || right > columnCount_ || top >= rowCount_ ||
        bottom > rowCount_) {
        return false;
    }
    // Единица смещений рисунка — 1/288 дюйма, как у высоты строки.  Смещение
    // конца отсчитывается от левой/верхней границы конечной ячейки: замер
    // платформы — горизонтальная линия в одной строке со смещениями 0.
    const double unit = kDpi / kInchUnits;
    *begin = QPointF(columnLeft(left) + drawing.offsetLeft * unit,
                     rowTop(top) + drawing.offsetTop * unit);
    *end = QPointF(columnLeft(right) + drawing.offsetRight * unit,
                   rowTop(bottom) + drawing.offsetBottom * unit);
    return true;
}

QRectF MxlLayout::drawingRect(const v8::mxl::Drawing& drawing) const {
    QPointF begin;
    QPointF end;
    if (!drawingPoints(drawing, &begin, &end)) {
        return QRectF();
    }
    return QRectF(begin, end).normalized();
}

QRectF MxlLayout::namedAreaRect(const v8::mxl::NamedArea& area) const {
    if (!valid() || (!area.hasRows() && !area.hasColumns())) {
        return QRectF();
    }
    double left = kMargin;
    double right = contentWidth_ - kMargin;
    double top = kMargin;
    double bottom = contentHeight_ - kMargin;
    if (area.hasColumns()) {
        left = columnLeft(std::max(0, area.left));
        right = columnLeft(area.right + 1);
    }
    if (area.hasRows()) {
        top = rowTop(std::max(0, area.top));
        bottom = rowTop(area.bottom) + rowHeight(area.bottom);
    }
    return QRectF(left, top, right - left, bottom - top);
}

int MxlLayout::rowAt(double y) const {
    if (rowCount_ == 0 || y < kMargin) {
        return -1;
    }
    // Строки идут подряд: `rowTop_` возрастает, годится двоичный поиск.
    const auto at = std::upper_bound(rowTop_.begin(), rowTop_.end(), y);
    if (at == rowTop_.begin()) {
        return -1;
    }
    const int row = static_cast<int>(at - rowTop_.begin()) - 1;
    return row < rowCount_ ? row : rowCount_ - 1;
}

int MxlLayout::columnAt(double x) const {
    if (columnCount_ == 0 || x < kMargin) {
        return -1;
    }
    // `columnLeft_` содержит и правую границу последней колонки.
    const auto at = std::upper_bound(columnLeft_.begin(), columnLeft_.end(), x);
    if (at == columnLeft_.begin()) {
        return -1;
    }
    int column = static_cast<int>(at - columnLeft_.begin()) - 1;
    if (column < 0) {
        return -1;
    }
    return std::min(column, columnCount_ - 1);
}

bool MxlLayout::hitTest(const QPointF& point, int* row, int* column) const {
    if (!valid() || row == nullptr || column == nullptr) {
        return false;
    }
    int hitRow = rowAt(point.y());
    int hitColumn = columnAt(point.x());
    if (hitRow < 0 || hitColumn < 0) {
        return false;
    }
    // Внутри объединения выделяется его левая верхняя ячейка, как в 1С.
    if (const v8::mxl::Merge* merge = document_->mergeAt(hitRow, hitColumn); merge != nullptr) {
        hitRow = merge->top;
        hitColumn = merge->left;
    }
    *row = hitRow;
    *column = hitColumn;
    return true;
}

QFont MxlLayout::baseFont() const {
    return baseFont_;
}

QFont MxlLayout::fontForFormat(const v8::mxl::CellFormat* format) const {
    QFont font = baseFont_;
    if (format == nullptr || format->font < 0 || document_ == nullptr ||
        format->font >= static_cast<int>(document_->fonts.size())) {
        return font;
    }
    const v8::mxl::FontSpec& spec = document_->fonts[static_cast<std::size_t>(format->font)];
    if (!spec.family.empty()) {
        font.setFamily(toQString(spec.family));
    }
    if (spec.sizeTenthPt > 0) {
        font.setPixelSize(pixelSizeForTenthPt(spec.sizeTenthPt));
    }
    font.setBold(spec.bold);
    font.setItalic(spec.italic);
    font.setUnderline(spec.underline);
    font.setStrikeOut(spec.strikeout);
    return font;
}

bool MxlLayout::colorRgb(int index, std::uint32_t* rgb) const {
    if (!valid() || index < 0 || rgb == nullptr) {
        return false;
    }
    return document_->colorAt(index, rgb);
}

QColor MxlLayout::colorForIndex(int index, const QColor& fallback) const {
    std::uint32_t rgb = 0;
    if (!colorRgb(index, &rgb)) {
        return fallback;
    }
    return QColor(static_cast<int>(rgb & 0xFF), static_cast<int>((rgb >> 8) & 0xFF),
                  static_cast<int>((rgb >> 16) & 0xFF));
}

} // namespace v8::mxledit
