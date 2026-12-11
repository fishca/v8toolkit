#include "mxledit/mxl_render.h"

#include <algorithm>
#include <cmath>

#include <QFontMetricsF>
#include <QPen>

#ifdef V8_WITH_QT_SVG
#include <QSvgRenderer>
#endif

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
        // Строка, скрытая свёрнутой группировкой, не рисуется: у неё нулевая
        // высота, и иначе её текст лёг бы на соседнюю строку.
        if (layout_->rowHeight(row.index) <= 0.0) {
            continue;
        }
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
    // Рисунки лежат поверх ячеек, как в 1С; подсветка областей — ещё выше.
    drawDrawings(painter, visible);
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
        if (layout_->rowHeight(row) <= 0.0) {
            continue; // скрытая строка не занимает места
        }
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
        const QColor background = layout_->colorForIndex(format->bgColor, QColor());
        if (format->pattern >= 0 && format->pattern != 255) {
            // Узор: фон плюс штриховка цветом узора (1С различает их так же).
            const QColor patternColor = layout_->colorForIndex(format->patternColor, QColor());
            paintPattern(painter, rect, format->pattern, patternColor, background);
        } else if (background.isValid()) {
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
    drawBorders(painter, rect, *format);
}

void MxlRenderer::drawBorders(QPainter& painter, const QRectF& rect,
                              const v8::mxl::CellFormat& format) const {
    if (layout_ == nullptr || !layout_->valid()) {
        return;
    }
    const v8::mxl::Document& document = *layout_->document();
    const QColor borderColor = layout_->colorForIndex(format.bordersColor, QColor(Qt::black));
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
    drawSide(format.borderLeft, QLineF(rect.left(), rect.top(), rect.left(), rect.bottom()));
    drawSide(format.borderTop, QLineF(rect.left(), rect.top(), rect.right(), rect.top()));
    drawSide(format.borderRight, QLineF(rect.right(), rect.top(), rect.right(), rect.bottom()));
    drawSide(format.borderBottom, QLineF(rect.left(), rect.bottom(), rect.right(), rect.bottom()));
}

void MxlRenderer::paintPattern(QPainter& painter, const QRectF& rect, int pattern,
                               const QColor& foreground, const QColor& background) {
    if (rect.isEmpty()) {
        return;
    }
    if (background.isValid()) {
        painter.fillRect(rect, background);
    }
    if (pattern < 0 || pattern > 17) {
        return;
    }
    const QColor color = foreground.isValid() ? foreground : QColor(60, 60, 60);
    if (pattern == 0) {
        // «Сплошной» — заливка цветом узора.
        painter.fillRect(rect, color);
        return;
    }

    // Вид штриховки: направление, шаг и толщина.  Точные узоры 1С не измерены
    // (P0), поэтому таблица подобрана так, чтобы семнадцать значений были
    // различимы глазом, а не совпадали: значение узора сохраняется и
    // записывается обратно как есть, отрисовка — приближение.
    struct Hatch {
        int directions; // биты: 1 горизонталь, 2 вертикаль, 4 диагональ вверх, 8 вниз
        int spacing;
        double width;
        bool dots;
    };
    static const Hatch kHatches[17] = {
        {1, 8, 1.0, false},  {1, 4, 1.0, false},  {2, 8, 1.0, false},  {2, 4, 1.0, false},
        {4, 8, 1.0, false},  {4, 4, 1.0, false},  {8, 8, 1.0, false},  {8, 4, 1.0, false},
        {3, 8, 1.0, false},  {3, 4, 1.0, false},  {12, 8, 1.0, false}, {12, 4, 1.0, false},
        {1, 16, 2.4, false}, {2, 16, 2.4, false}, {4, 16, 2.4, false}, {0, 6, 1.6, true},
        {0, 3, 1.4, true},
    };
    const Hatch& hatch = kHatches[pattern - 1];
    painter.save();
    painter.setClipRect(rect);
    QPen pen(color);
    pen.setWidthF(hatch.width);
    painter.setPen(pen);
    if (hatch.dots) {
        painter.setRenderHint(QPainter::Antialiasing, false);
        for (double y = rect.top(); y <= rect.bottom(); y += hatch.spacing) {
            for (double x = rect.left(); x <= rect.right(); x += hatch.spacing) {
                painter.drawPoint(QPointF(x, y));
            }
        }
        painter.restore();
        return;
    }
    const double step = hatch.spacing;
    const double height = rect.height();
    if ((hatch.directions & 1) != 0) {
        for (double y = rect.top(); y <= rect.bottom(); y += step) {
            painter.drawLine(QPointF(rect.left(), y), QPointF(rect.right(), y));
        }
    }
    if ((hatch.directions & 2) != 0) {
        for (double x = rect.left(); x <= rect.right(); x += step) {
            painter.drawLine(QPointF(x, rect.top()), QPointF(x, rect.bottom()));
        }
    }
    if ((hatch.directions & 4) != 0) {
        // Диагональ «/»: линия идёт из левого нижнего угла в правый верхний.
        for (double offset = -height; offset <= rect.width(); offset += step) {
            painter.drawLine(QPointF(rect.left() + offset, rect.bottom()),
                             QPointF(rect.left() + offset + height, rect.top()));
        }
    }
    if ((hatch.directions & 8) != 0) {
        for (double offset = -height; offset <= rect.width(); offset += step) {
            painter.drawLine(QPointF(rect.left() + offset, rect.top()),
                             QPointF(rect.left() + offset + height, rect.bottom()));
        }
    }
    painter.restore();
}

void MxlRenderer::drawDrawings(QPainter& painter, const QRectF& visible) const {
    if (layout_ == nullptr || !layout_->valid()) {
        return;
    }
    const v8::mxl::Document& document = *layout_->document();
    for (const v8::mxl::Drawing& drawing : document.drawings) {
        QPointF begin;
        QPointF end;
        if (!layout_->drawingPoints(drawing, &begin, &end)) {
            continue;
        }
        QRectF rect(begin, end);
        rect = rect.normalized();
        if (!rect.intersects(visible.adjusted(-2.0, -2.0, 2.0, 2.0))) {
            continue;
        }
        const v8::mxl::CellFormat* format = document.formatAt(drawing.format);
        switch (drawing.kind) {
        case v8::mxl::DrawingKind::Line: {
            // Толщина и цвет линии у платформы задаются форматом рисунка; в
            // замере формат линии 86 не задавал ни рамок, ни цвета — линия
            // чёрная толщиной в пиксель.
            QPen pen(Qt::black);
            pen.setWidthF(1.0);
            if (format != nullptr) {
                const int lineIndex = format->borderBottom >= 0 ? format->borderBottom
                                                                : format->borderTop;
                if (lineIndex >= 0 && lineIndex < static_cast<int>(document.lines.size())) {
                    const v8::mxl::LineStyle& style =
                        document.lines[static_cast<std::size_t>(lineIndex)];
                    if (style.thickness > 0) {
                        pen.setWidthF(std::max(1.0, style.thickness * 0.8));
                    }
                }
                const QColor color = layout_->colorForIndex(format->textColor, QColor());
                if (color.isValid()) {
                    pen.setColor(color);
                }
            }
            painter.setPen(pen);
            painter.drawLine(begin, end);
            break;
        }
        case v8::mxl::DrawingKind::Rectangle: {
            if (format != nullptr) {
                const QColor background = layout_->colorForIndex(format->bgColor, QColor());
                if (format->pattern >= 0 && format->pattern != 255) {
                    const QColor patternColor =
                        layout_->colorForIndex(format->patternColor, QColor());
                    paintPattern(painter, rect, format->pattern, patternColor, background);
                } else if (background.isValid()) {
                    painter.fillRect(rect, background);
                }
                drawBorders(painter, rect, *format);
            } else {
                painter.setPen(QPen(Qt::black));
                painter.setBrush(Qt::NoBrush);
                painter.drawRect(rect);
            }
            break;
        }
        case v8::mxl::DrawingKind::Text: {
            if (format != nullptr) {
                const QColor background = layout_->colorForIndex(format->bgColor, QColor());
                const QColor patternColor = layout_->colorForIndex(format->patternColor, QColor());
                if (format->pattern >= 0 && format->pattern != 255) {
                    paintPattern(painter, rect, format->pattern, patternColor, background);
                } else if (background.isValid()) {
                    painter.fillRect(rect, background);
                }
                painter.setFont(layout_->fontForFormat(format));
                const QColor textColor =
                    layout_->colorForIndex(format->textColor, QColor(Qt::black));
                painter.setPen(textColor);
                int flags = horizontalFlags(format->hAlign) | verticalFlags(format->vAlign);
                if (format->textControl == kTextControlWrap) {
                    flags |= Qt::TextWordWrap;
                }
                painter.drawText(rect.adjusted(1, 1, -1, -1), flags, toQString(drawing.text));
                drawBorders(painter, rect, *format);
            } else {
                painter.setPen(Qt::black);
                painter.drawText(rect.adjusted(1, 1, -1, -1), Qt::AlignLeft | Qt::AlignTop,
                                 toQString(drawing.text));
            }
            break;
        }
        case v8::mxl::DrawingKind::Picture: {
            const v8::mxl::Picture* picture = document.pictureAt(drawing.picture);
            const QImage* image = picture != nullptr ? pictureImage(*picture) : nullptr;
            if (image != nullptr && !image->isNull()) {
                painter.save();
                if (drawing.pictureSize == 0) {
                    // «Реальный размер» — картинка не масштабируется и
                    // обрезается рамкой рисунка.
                    painter.setClipRect(rect, Qt::IntersectClip);
                    painter.drawImage(rect.topLeft(), *image);
                } else {
                    painter.drawImage(rect, *image);
                }
                painter.restore();
            } else {
                // Байтов нет (ссылка на картинку платформы) или файл не
                // декодируется: видно, что рисунок есть, но откуда он — нет.
                painter.save();
                painter.setPen(QPen(QColor(150, 150, 150), 1.0, Qt::DashLine));
                painter.setBrush(QColor(245, 245, 245));
                painter.drawRect(rect.adjusted(0.5, 0.5, -0.5, -0.5));
                painter.setPen(QColor(120, 120, 120));
                const QString text =
                    picture != nullptr && !picture->ref.empty()
                        ? QStringLiteral("картинка %1 (ссылка)").arg(drawing.picture)
                        : QStringLiteral("картинка %1").arg(drawing.picture);
                const QRectF inner = rect.adjusted(2, 2, -2, -2);
                if (inner.width() >= 80 && inner.height() >= 18) {
                    painter.drawText(inner, Qt::AlignCenter, text);
                } else {
                    // Маленький рисунок: подпись не влезает — рисуем крестик.
                    painter.drawLine(inner.topLeft(), inner.bottomRight());
                    painter.drawLine(inner.topRight(), inner.bottomLeft());
                }
                painter.restore();
            }
            if (format != nullptr) {
                drawBorders(painter, rect, *format);
            }
            break;
        }
        case v8::mxl::DrawingKind::Other:
            // Незнакомый вид модель не рисует: такие рисунки остаются
            // нетронутыми при записи, но в листе не видны.
            break;
        }
    }
}

const QImage* MxlRenderer::pictureImage(const v8::mxl::Picture& picture) const {
    if (picture.data.empty()) {
        return nullptr;
    }
    const quint64 key =
        (static_cast<quint64>(reinterpret_cast<quintptr>(picture.data.data())) << 1) ^
        static_cast<quint64>(picture.data.size());
    const auto found = pictures_.constFind(key);
    if (found != pictures_.constEnd()) {
        return found->isNull() ? nullptr : &found.value();
    }
    QImage image;
    if (!image.loadFromData(picture.data.data(), static_cast<int>(picture.data.size()))) {
        image = QImage();
    }
#ifdef V8_WITH_QT_SVG
    if (image.isNull()) {
        // SVG: QImage::fromData читает его только через плагин формата, которого
        // в собранном пакете нет, поэтому рисуем через Qt Svg напрямую.
        const QByteArray bytes(reinterpret_cast<const char*>(picture.data.data()),
                               static_cast<qsizetype>(picture.data.size()));
        QSvgRenderer renderer(bytes);
        if (renderer.isValid()) {
            QSize size = renderer.defaultSize();
            if (!size.isValid() || size.isEmpty()) {
                size = QSize(256, 256);
            }
            constexpr int kMaxSide = 2048;
            if (size.width() > kMaxSide || size.height() > kMaxSide) {
                size.scale(kMaxSide, kMaxSide, Qt::KeepAspectRatio);
            }
            image = QImage(size, QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter painter(&image);
            renderer.render(&painter);
        }
    }
#endif
    const auto inserted = pictures_.insert(key, std::move(image));
    return inserted->isNull() ? nullptr : &inserted.value();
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
