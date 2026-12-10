#include "mxledit/mxl_render.h"

#include <algorithm>
#include <cmath>

#include <QFontMetricsF>
#include <QPen>

namespace v8::mxledit {
namespace {

constexpr int kTextControlAuto = 0;
constexpr int kTextControlWrap = 3;

int horizontalFlags(int hAlign) {
    if (hAlign == 2) {
        return Qt::AlignRight;
    }
    if (hAlign == 6) {
        return Qt::AlignHCenter;
    }
    if (hAlign == 4) {
        return Qt::AlignJustify;
    }
    return Qt::AlignLeft;
}

int verticalFlags(int vAlign) {
    if (vAlign == 8) {
        return Qt::AlignBottom;
    }
    if (vAlign == 24) {
        return Qt::AlignVCenter;
    }
    return Qt::AlignTop;
}

} // namespace

void MxlRenderer::draw(QPainter& painter, const QRectF& visible, bool showNamedAreas,
                       const QString& activeArea) const {
    if (layout_ == nullptr || !layout_->valid()) {
        return;
    }
    const v8::mxl::Document& document = *layout_->document();
    const int lastColumn = layout_->columnCount() - 1;
    for (const v8::mxl::Row& row : document.rows) {
        const double top = layout_->rowTop(row.index);
        const double bottom = top + layout_->rowHeight(row.index);
        if (bottom < visible.top() || top > visible.bottom()) {
            continue;
        }
        const v8::mxl::CellFormat* rowFormat = document.formatAt(row.format);
        for (const auto& cell : row.cells) {
            const int column = cell.first;
            if (column < 0 || column > lastColumn) {
                continue;
            }
            const double left = layout_->columnLeft(column);
            const double right = layout_->columnLeft(column + 1);
            if (right < visible.left() || left > visible.right()) {
                continue;
            }
            const v8::mxl::Merge* merge = document.mergeAt(row.index, column);
            if (merge != nullptr && (merge->left != column || merge->top != row.index)) {
                continue;
            }
            const v8::mxl::CellFormat* format = document.formatAt(cell.second.format);
            if (format == nullptr) {
                format = rowFormat;
            }
            drawCell(painter, row.index, column, merge, &cell.second, format);
        }
    }

    // Объединения, у верхней-левой ячейки которых нет явной записи.
    for (const v8::mxl::Merge& merge : document.merges) {
        if (document.cellAt(merge.top, merge.left) != nullptr) {
            continue;
        }
        const v8::mxl::CellFormat* format = nullptr;
        for (const v8::mxl::Row& row : document.rows) {
            if (row.index == merge.top) {
                format = document.formatAt(row.format);
                break;
            }
        }
        drawCell(painter, merge.top, merge.left, &merge, nullptr, format);
    }

    if (showNamedAreas) {
        drawNamedAreas(painter, visible, activeArea);
    }
}

void MxlRenderer::drawGrid(QPainter& painter, const QRectF& visible) const {
    if (layout_ == nullptr || !layout_->valid()) {
        return;
    }
    painter.save();
    QPen pen(QColor(200, 200, 200));
    pen.setWidthF(0.6);
    painter.setPen(pen);
    const int lastColumn = layout_->columnCount() - 1;
    const int lastRow = layout_->rowCount() - 1;
    const double top = layout_->rowTop(0);
    const double bottom = layout_->rowTop(lastRow) + layout_->rowHeight(lastRow);
    for (int column = 0; column <= lastColumn; ++column) {
        const double x = layout_->columnLeft(column);
        if (x < visible.left() - 1.0 || x > visible.right() + 1.0) {
            continue;
        }
        painter.drawLine(QPointF(x, top), QPointF(x, bottom));
    }
    if (lastColumn >= 0) {
        const double x = layout_->columnLeft(lastColumn + 1);
        if (x >= visible.left() - 1.0 && x <= visible.right() + 1.0) {
            painter.drawLine(QPointF(x, top), QPointF(x, bottom));
        }
    }
    const double left = layout_->columnLeft(0);
    const double right = layout_->columnLeft(lastColumn + 1);
    for (int row = 0; row <= lastRow; ++row) {
        const double y = layout_->rowTop(row);
        if (y < visible.top() - 1.0 || y > visible.bottom() + 1.0) {
            continue;
        }
        painter.drawLine(QPointF(left, y), QPointF(right, y));
    }
    if (lastRow >= 0) {
        const double y = layout_->rowTop(lastRow) + layout_->rowHeight(lastRow);
        if (y >= visible.top() - 1.0 && y <= visible.bottom() + 1.0) {
            painter.drawLine(QPointF(left, y), QPointF(right, y));
        }
    }
    painter.restore();
}

void MxlRenderer::drawCell(QPainter& painter, int rowIndex, int column, const v8::mxl::Merge* merge,
                           const v8::mxl::Cell* cell, const v8::mxl::CellFormat* format) const {
    if (layout_ == nullptr || !layout_->valid()) {
        return;
    }
    const v8::mxl::Document& document = *layout_->document();
    int left = column;
    int top = rowIndex;
    int right = column;
    int bottom = rowIndex;
    if (merge != nullptr) {
        left = merge->left;
        top = merge->top;
        right = merge->right;
        bottom = merge->bottom;
    }
    const QRectF rect = layout_->mergedRect(left, top, right, bottom);
    if (rect.isEmpty()) {
        return;
    }

    if (format != nullptr) {
        QColor background = layout_->colorForIndex(format->bgColor, QColor());
        if (format->pattern >= 0 && format->pattern != 255) {
            // Узор 1…17 пока подменяется цветом узора: штриховка — P7 (§6).
            const QColor patternColor = layout_->colorForIndex(format->patternColor, QColor());
            if (patternColor.isValid()) {
                background = patternColor;
            }
        }
        if (background.isValid()) {
            painter.fillRect(rect, background);
        }
    }

    const QString text = cell != nullptr ? toQString(cell->text) : QString();
    if (!text.isEmpty()) {
        const QColor textColor = format != nullptr
                                     ? layout_->colorForIndex(format->textColor, Qt::black)
                                     : QColor(Qt::black);
        painter.setFont(layout_->fontForFormat(format));
        painter.setPen(textColor);
        int flags = Qt::AlignLeft;
        const int textControl = format != nullptr ? format->textControl : -1;
        if (format != nullptr) {
            flags = horizontalFlags(format->hAlign) | verticalFlags(format->vAlign);
            if (textControl == kTextControlWrap) {
                flags |= Qt::TextWordWrap;
            } else {
                // Без переноса текст стоит строкой: в 1С вертикальное
                // выравнивание многострочного текста так не работает.
                flags = (flags & ~Qt::AlignVertical_Mask) | Qt::AlignTop;
            }
        } else {
            flags |= Qt::AlignTop;
        }

        QRectF textRect = rect.adjusted(1, 1, -1, -1);
        if (textControl <= kTextControlAuto) {
            // «Авто»: текст выходит за границу ячейки, пока справа пустые
            // ячейки (как в 1С).  Прекращаем на первой непустой.
            double rightLimit = textRect.right();
            for (int next = right + 1; next <= layout_->columnCount() - 1; ++next) {
                const v8::mxl::Cell* neighbor = document.cellAt(top, next);
                if (neighbor != nullptr && !neighbor->text.empty()) {
                    break;
                }
                const v8::mxl::Merge* neighborMerge = document.mergeAt(top, next);
                if (neighborMerge != nullptr && neighborMerge->left != next) {
                    break;
                }
                rightLimit = layout_->columnLeft(next + 1);
            }
            if (rightLimit > textRect.right()) {
                textRect.setRight(rightLimit - 1.0);
            }
        }

        const bool rotated = format != nullptr && format->orientation > 0 &&
                             (format->orientation % 450 == 0 || format->orientation == 900);
        if (rotated) {
            painter.save();
            painter.translate(rect.center());
            painter.rotate(format->orientation / 10.0);
            const QRectF rotatedRect(-rect.height() / 2.0, -rect.width() / 2.0, rect.height(),
                                     rect.width());
            painter.drawText(rotatedRect.adjusted(1, 1, -1, -1), flags, text);
            painter.restore();
        } else {
            painter.drawText(textRect, flags, text);
        }
    }

    if (format == nullptr) {
        return;
    }
    const QColor borderColor = layout_->colorForIndex(format->bordersColor, QColor(Qt::black));
    const auto drawSide = [&](int lineIndex, const QLineF& line) {
        if (lineIndex < 0 || lineIndex >= static_cast<int>(document.lines.size())) {
            return;
        }
        const v8::mxl::LineStyle& style = document.lines[static_cast<std::size_t>(lineIndex)];
        if (style.kind == 0 || style.thickness <= 0) {
            return;
        }
        QPen pen(borderColor);
        pen.setWidthF(std::max(1.0, style.thickness * 0.8));
        switch (style.kind) {
        case 2:
            pen.setStyle(Qt::DotLine);
            break;
        case 3:
            pen.setStyle(Qt::SolidLine);
            pen.setWidthF(2.2);
            break;
        case 4:
            pen.setStyle(Qt::DashLine);
            break;
        case 5:
            pen.setStyle(Qt::DashLine);
            pen.setWidthF(2.0);
            break;
        case 6:
            pen.setStyle(Qt::CustomDashLine);
            pen.setWidthF(2.0);
            pen.setDashPattern({6.0, 3.0});
            break;
        default:
            pen.setStyle(Qt::SolidLine);
            break;
        }
        painter.setPen(pen);
        painter.drawLine(line);
    };
    drawSide(format->borderLeft, QLineF(rect.left(), rect.top(), rect.left(), rect.bottom()));
    drawSide(format->borderTop, QLineF(rect.left(), rect.top(), rect.right(), rect.top()));
    drawSide(format->borderRight, QLineF(rect.right(), rect.top(), rect.right(), rect.bottom()));
    drawSide(format->borderBottom, QLineF(rect.left(), rect.bottom(), rect.right(), rect.bottom()));
}

void MxlRenderer::drawNamedAreas(QPainter& painter, const QRectF& visible,
                                 const QString& activeArea) const {
    if (layout_ == nullptr || !layout_->valid()) {
        return;
    }
    const v8::mxl::Document& document = *layout_->document();
    if (document.namedAreas.empty()) {
        return;
    }
    painter.save();
    QFont labelFont = layout_->baseFont();
    labelFont.setPixelSize(11);
    labelFont.setBold(true);
    for (const v8::mxl::NamedArea& area : document.namedAreas) {
        const QRectF rect = layout_->namedAreaRect(area);
        if (!rect.isValid() || rect.isEmpty() || !rect.intersects(visible)) {
            continue;
        }
        const QString name = toQString(area.name);
        const bool active =
            !activeArea.isEmpty() && name.compare(activeArea, Qt::CaseInsensitive) == 0;
        const QColor fill = active ? QColor(255, 193, 7, 70) : QColor(33, 150, 243, 35);
        const QColor border = active ? QColor(230, 150, 0) : QColor(33, 150, 243, 180);
        painter.fillRect(rect, fill);
        QPen pen(border);
        pen.setWidthF(active ? 1.8 : 1.2);
        pen.setStyle(Qt::DashLine);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect);

        painter.setFont(labelFont);
        painter.setPen(active ? QColor(120, 70, 0) : QColor(20, 90, 160));
        const QFontMetricsF metrics(labelFont);
        const double textWidth = metrics.horizontalAdvance(name) + 8.0;
        const double textHeight = metrics.height() + 2.0;
        const QRectF labelRect(rect.left() + 2.0, rect.top() + 1.0,
                               std::min(textWidth, std::max(rect.width() - 4.0, 10.0)), textHeight);
        painter.fillRect(labelRect, QColor(255, 255, 255, 210));
        painter.drawText(labelRect.adjusted(3.0, 0.0, -2.0, 0.0), Qt::AlignLeft | Qt::AlignVCenter,
                         name);
    }
    painter.restore();
}

} // namespace v8::mxledit
