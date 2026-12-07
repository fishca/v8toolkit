#include "mxl_view.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <utility>
#include <vector>

#include <QAbstractScrollArea>
#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QFont>
#include <QFontMetricsF>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include "shell/chrome.h"

namespace {

constexpr double kDpi = 96.0;
constexpr double kInchUnits = 288.0;
constexpr double kColumnUnitsPerChar = 8.0;
constexpr double kDefaultColumnUnits = 72.0;
constexpr int kMargin = 2;

QString toQString(const std::u16string& text) {
    return QString::fromStdU16String(text);
}

int pixelSizeForTenthPt(int sizeTenthPt) {
    return std::max(1, qRound(sizeTenthPt / 10.0 * kDpi / 72.0));
}

/// Раскладка и отрисовка табличного документа в координатах документа
/// (пиксели при 96 dpi).  Порт `MxlRenderer` из qtv8reader (MIT), переведён
/// на модель `v8::mxl::Document`.
class MxlRenderer {
public:
    void setDocument(const v8::mxl::Document& document) {
        document_ = document;
        if (document_.valid) {
            rebuildLayout();
        } else {
            columnLeft_.clear();
            rowTop_.clear();
            rowHeight_.clear();
            contentWidth_ = 0.0;
            contentHeight_ = 0.0;
            maxColumn_ = 0;
            maxRowIndex_ = 0;
        }
    }

    const v8::mxl::Document& document() const {
        return document_;
    }
    bool isValid() const {
        return document_.valid;
    }
    int rowCount() const {
        return document_.valid ? document_.rowCount() : 0;
    }
    int columnCount() const {
        return document_.valid && maxColumn_ > 0 ? maxColumn_ + 1 : 0;
    }
    double contentWidth() const {
        return contentWidth_;
    }
    double contentHeight() const {
        return contentHeight_;
    }
    const std::vector<v8::mxl::NamedArea>& namedAreas() const {
        return document_.namedAreas;
    }

    QFont baseFont() const {
        QFont font(QStringLiteral("Arial"));
        font.setPixelSize(pixelSizeForTenthPt(100));
        if (!document_.fonts.empty()) {
            const v8::mxl::FontSpec& spec = document_.fonts.front();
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
        }
        return font;
    }

    double columnLeft(int column) const {
        if (column < 0) {
            return 0.0;
        }
        if (column < static_cast<int>(columnLeft_.size())) {
            return columnLeft_[static_cast<std::size_t>(column)];
        }
        return columnLeft_.empty() ? 0.0 : columnLeft_.back();
    }

    double rowTop(int rowIndex) const {
        const auto found = rowTop_.find(rowIndex);
        return found == rowTop_.end() ? 0.0 : found->second;
    }

    double rowHeight(int rowIndex) const {
        const auto found = rowHeight_.find(rowIndex);
        return found == rowHeight_.end() ? 20.0 : found->second;
    }

    QRectF namedAreaRect(const v8::mxl::NamedArea& area) const {
        if (!area.hasRows() && !area.hasColumns()) {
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
            top = rowTop(area.top);
            bottom = rowTop(area.bottom) + rowHeight(area.bottom);
        }
        return QRectF(left, top, right - left, bottom - top);
    }

    void draw(QPainter& painter, const QRectF& visible, bool showNamedAreas,
              const QString& activeArea) const {
        if (!document_.valid) {
            return;
        }
        for (const v8::mxl::Row& row : document_.rows) {
            const double top = rowTop(row.index);
            const double bottom = top + rowHeight(row.index);
            if (bottom < visible.top() || top > visible.bottom()) {
                continue;
            }
            const v8::mxl::CellFormat* rowFormat = document_.formatAt(row.format);
            for (const auto& cell : row.cells) {
                const int column = cell.first;
                if (column < 0 || column > maxColumn_) {
                    continue;
                }
                const double left = columnLeft(column);
                const double right = columnLeft(column + 1);
                if (right < visible.left() || left > visible.right()) {
                    continue;
                }
                const v8::mxl::Merge* merge = document_.mergeAt(row.index, column);
                if (merge != nullptr &&
                    (merge->left != column || merge->top != row.index)) {
                    continue;
                }
                const v8::mxl::CellFormat* format = document_.formatAt(cell.second.format);
                if (format == nullptr) {
                    format = rowFormat;
                }
                drawCell(painter, row.index, column, merge, &cell.second, format);
            }
        }

        // Объединения, у верхней-левой ячейки которых нет явной записи.
        for (const v8::mxl::Merge& merge : document_.merges) {
            if (document_.cellAt(merge.top, merge.left) != nullptr) {
                continue;
            }
            const v8::mxl::CellFormat* format = nullptr;
            for (const v8::mxl::Row& row : document_.rows) {
                if (row.index == merge.top) {
                    format = document_.formatAt(row.format);
                    break;
                }
            }
            drawCell(painter, merge.top, merge.left, &merge, nullptr, format);
        }

        if (showNamedAreas) {
            drawNamedAreas(painter, visible, activeArea);
        }
    }

    void drawGrid(QPainter& painter, const QRectF& visible) const {
        if (!document_.valid) {
            return;
        }
        painter.save();
        QPen pen(QColor(200, 200, 200));
        pen.setWidthF(0.6);
        painter.setPen(pen);
        const double top = kMargin;
        const double bottom = contentHeight_ - kMargin;
        for (int column = 0; column <= maxColumn_; ++column) {
            const double x = columnLeft(column);
            if (x < visible.left() - 1.0 || x > visible.right() + 1.0) {
                continue;
            }
            painter.drawLine(QPointF(x, top), QPointF(x, bottom));
        }
        const double left = kMargin;
        const double right = contentWidth_ - kMargin;
        for (const v8::mxl::Row& row : document_.rows) {
            const double y = rowTop(row.index);
            if (y < visible.top() - 1.0 || y > visible.bottom() + 1.0) {
                continue;
            }
            painter.drawLine(QPointF(left, y), QPointF(right, y));
        }
        if (!document_.rows.empty()) {
            const v8::mxl::Row& last = document_.rows.back();
            const double y = rowTop(last.index) + rowHeight(last.index);
            if (y >= visible.top() - 1.0 && y <= visible.bottom() + 1.0) {
                painter.drawLine(QPointF(left, y), QPointF(right, y));
            }
        }
        painter.restore();
    }

private:
    QFont fontForFormat(const v8::mxl::CellFormat* format) const {
        QFont font = baseFont();
        if (format == nullptr || format->font < 0 ||
            format->font >= static_cast<int>(document_.fonts.size())) {
            return font;
        }
        const v8::mxl::FontSpec& spec = document_.fonts[static_cast<std::size_t>(format->font)];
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

    QColor colorForIndex(int index, const QColor& fallback) const {
        std::uint32_t rgb = 0;
        if (index < 0 || !document_.colorAt(index, &rgb)) {
            return fallback;
        }
        return QColor(static_cast<int>(rgb & 0xFF), static_cast<int>((rgb >> 8) & 0xFF),
                      static_cast<int>((rgb >> 16) & 0xFF));
    }

    double columnUnitsFor(int column) const {
        for (const auto& entry : document_.defaultGroup.columns) {
            if (entry.first != column) {
                continue;
            }
            const v8::mxl::CellFormat* format = document_.formatAt(entry.second);
            if (format != nullptr && format->width > 0) {
                return format->width;
            }
            break;
        }
        return kDefaultColumnUnits;
    }

    double rowUnitsFor(int rowIndex) const {
        for (const v8::mxl::Row& row : document_.rows) {
            if (row.index != rowIndex) {
                continue;
            }
            const v8::mxl::CellFormat* format = document_.formatAt(row.format);
            if (format != nullptr && format->height > 0) {
                return format->height;
            }
            break;
        }
        return 0.0;
    }

    void rebuildLayout() {
        maxColumn_ = document_.maxColumn();
        maxRowIndex_ = document_.maxRowIndex();
        columnLeft_.clear();
        rowTop_.clear();
        rowHeight_.clear();

        // Ширина колонки в 1С — в 1/8 ширины «стандартного символа»
        // (Arial 10), а не шрифта конкретного макета.
        QFont standardFont(QStringLiteral("Arial"));
        standardFont.setPixelSize(pixelSizeForTenthPt(100));
        QFontMetricsF metrics(standardFont);
        double characterWidth = metrics.horizontalAdvance(QLatin1Char('0'));
        if (characterWidth <= 0.0) {
            characterWidth = metrics.averageCharWidth();
        }
        if (characterWidth <= 0.0) {
            characterWidth = 7.0;
        }

        columnLeft_.reserve(static_cast<std::size_t>(maxColumn_ + 2));
        double x = kMargin;
        for (int column = 0; column <= maxColumn_; ++column) {
            columnLeft_.push_back(x);
            const double units = columnUnitsFor(column);
            x += units / kColumnUnitsPerChar * characterWidth;
        }
        columnLeft_.push_back(x);
        contentWidth_ = x + kMargin;

        double y = kMargin;
        for (const v8::mxl::Row& row : document_.rows) {
            rowTop_[row.index] = y;
            const double units = rowUnitsFor(row.index);
            double height = units > 0.0 ? units / kInchUnits * kDpi : 0.0;
            if (height <= 0.0) {
                double maxHeight = QFontMetricsF(baseFont()).height();
                const v8::mxl::CellFormat* rowFormat = document_.formatAt(row.format);
                if (rowFormat != nullptr) {
                    maxHeight = std::max(maxHeight,
                                         QFontMetricsF(fontForFormat(rowFormat)).height());
                }
                for (const auto& cell : row.cells) {
                    const v8::mxl::CellFormat* format = document_.formatAt(cell.second.format);
                    if (format == nullptr) {
                        continue;
                    }
                    const QFont font = fontForFormat(format);
                    QFontMetricsF cellMetrics(font);
                    maxHeight = std::max(maxHeight, cellMetrics.height());
                    if (format->textControl != 3 || cell.second.text.empty()) {
                        continue;
                    }
                    const v8::mxl::Merge* merge = document_.mergeAt(row.index, cell.first);
                    double width = 0.0;
                    if (merge != nullptr) {
                        width = columnLeft(merge->right + 1) - columnLeft(merge->left) - 4.0;
                    } else {
                        width = columnLeft(cell.first + 1) - columnLeft(cell.first) - 4.0;
                    }
                    if (width <= 1.0) {
                        continue;
                    }
                    const QRectF bounds =
                        cellMetrics.boundingRect(QRectF(0.0, 0.0, width, 100000.0),
                                                 Qt::TextWordWrap, toQString(cell.second.text));
                    maxHeight = std::max(maxHeight, bounds.height() + 2.0);
                }
                height = std::max(14.0, std::ceil(maxHeight + 1.0));
            }
            rowHeight_[row.index] = height;
            y += height;
        }
        contentHeight_ = y + kMargin;
    }

    void drawCell(QPainter& painter, int rowIndex, int column, const v8::mxl::Merge* merge,
                  const v8::mxl::Cell* cell, const v8::mxl::CellFormat* format) const {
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
        if (left < 0 || right >= static_cast<int>(columnLeft_.size()) - 1) {
            return;
        }
        if (rowTop_.find(top) == rowTop_.end() || rowTop_.find(bottom) == rowTop_.end()) {
            return;
        }
        const double x0 = columnLeft(left);
        const double x1 = columnLeft(right + 1);
        const double y0 = rowTop(top);
        const double y1 = rowTop(bottom) + rowHeight(bottom);
        const QRectF rect(x0, y0, x1 - x0, y1 - y0);

        if (format != nullptr) {
            QColor background = colorForIndex(format->bgColor, QColor());
            if (format->pattern >= 0 && format->pattern != 255) {
                const QColor patternColor = colorForIndex(format->patternColor, QColor());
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
            const QColor textColor =
                format != nullptr ? colorForIndex(format->textColor, Qt::black)
                                  : QColor(Qt::black);
            painter.setFont(fontForFormat(format));
            painter.setPen(textColor);
            int flags = Qt::AlignLeft;
            if (format != nullptr) {
                if (format->hAlign == 2) {
                    flags = Qt::AlignRight;
                } else if (format->hAlign == 6) {
                    flags = Qt::AlignHCenter;
                } else if (format->hAlign == 4) {
                    flags = Qt::AlignJustify;
                }
                if (format->vAlign == 8) {
                    flags |= Qt::AlignBottom;
                } else if (format->vAlign == 24) {
                    flags |= Qt::AlignVCenter;
                } else {
                    flags |= Qt::AlignTop;
                }
                if (format->textControl == 3) {
                    flags |= Qt::TextWordWrap;
                }
            } else {
                flags |= Qt::AlignTop;
            }

            QRectF textRect = rect.adjusted(1, 1, -1, -1);
            const int textControl = format != nullptr ? format->textControl : -1;
            if (textControl <= 0) {
                // «Авто»: текст выходит за границу ячейки, пока справа пустые
                // ячейки (как в 1С).  Прекращаем на первой непустой.
                double rightLimit = textRect.right();
                for (int c = right + 1; c <= maxColumn_; ++c) {
                    const v8::mxl::Cell* neighbor = document_.cellAt(rowIndex, c);
                    if (neighbor != nullptr && !neighbor->text.empty()) {
                        break;
                    }
                    rightLimit = columnLeft(c + 1);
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
                const QRectF rotatedRect(-rect.height() / 2.0, -rect.width() / 2.0,
                                         rect.height(), rect.width());
                painter.drawText(rotatedRect.adjusted(1, 1, -1, -1), flags, text);
                painter.restore();
            } else {
                painter.drawText(textRect, flags, text);
            }
        }

        if (format == nullptr) {
            return;
        }
        const QColor borderColor = colorForIndex(format->bordersColor, QColor(Qt::black));
        const auto drawSide = [&](int lineIndex, const QLineF& line) {
            if (lineIndex < 0 || lineIndex >= static_cast<int>(document_.lines.size())) {
                return;
            }
            const v8::mxl::LineStyle& style = document_.lines[static_cast<std::size_t>(lineIndex)];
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
        drawSide(format->borderRight,
                 QLineF(rect.right(), rect.top(), rect.right(), rect.bottom()));
        drawSide(format->borderBottom,
                 QLineF(rect.left(), rect.bottom(), rect.right(), rect.bottom()));
    }

    void drawNamedAreas(QPainter& painter, const QRectF& visible,
                        const QString& activeArea) const {
        if (document_.namedAreas.empty()) {
            return;
        }
        painter.save();
        QFont labelFont = baseFont();
        labelFont.setPixelSize(11);
        labelFont.setBold(true);
        for (const v8::mxl::NamedArea& area : document_.namedAreas) {
            const QRectF rect = namedAreaRect(area);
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
                                   std::min(textWidth, std::max(rect.width() - 4.0, 10.0)),
                                   textHeight);
            painter.fillRect(labelRect, QColor(255, 255, 255, 210));
            painter.drawText(labelRect.adjusted(3.0, 0.0, -2.0, 0.0),
                             Qt::AlignLeft | Qt::AlignVCenter, name);
        }
        painter.restore();
    }

    v8::mxl::Document document_;
    std::vector<double> columnLeft_;
    std::map<int, double> rowTop_;
    std::map<int, double> rowHeight_;
    double contentWidth_ = 0.0;
    double contentHeight_ = 0.0;
    int maxColumn_ = 0;
    int maxRowIndex_ = 0;
};

} // namespace

/// Полотно документа: прокрутка, масштаб (Ctrl+колесо), сетка и области.
class MxlCanvas : public QAbstractScrollArea {
public:
    explicit MxlCanvas(QWidget* parent = nullptr) : QAbstractScrollArea(parent) {
        setFrameShape(QFrame::NoFrame);
        viewport()->setAutoFillBackground(true);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    }

    void setDocument(const v8::mxl::Document& document) {
        renderer_.setDocument(document);
        hasDocument_ = document.valid;
        message_.clear();
        activeArea_.clear();
        updateScrollBars();
        viewport()->update();
    }

    void setMessage(const QString& message) {
        message_ = message;
        hasDocument_ = false;
        renderer_.setDocument(v8::mxl::Document());
        updateScrollBars();
        viewport()->update();
    }

    bool hasDocument() const {
        return hasDocument_;
    }
    int rowCount() const {
        return renderer_.rowCount();
    }
    int columnCount() const {
        return renderer_.columnCount();
    }
    const std::vector<v8::mxl::NamedArea>& namedAreas() const {
        return renderer_.namedAreas();
    }

    void setShowGrid(bool show) {
        showGrid_ = show;
        viewport()->update();
    }
    void setShowAreas(bool show) {
        showAreas_ = show;
        viewport()->update();
    }
    void setActiveArea(const QString& name) {
        activeArea_ = name;
        viewport()->update();
    }

    double zoom() const {
        return zoom_;
    }
    void setZoom(double zoom) {
        const double clamped = std::clamp(zoom, 0.2, 5.0);
        if (std::abs(clamped - zoom_) < 0.0001) {
            return;
        }
        zoom_ = clamped;
        updateScrollBars();
        viewport()->update();
    }
    void zoomIn() {
        setZoom(zoom_ * 1.25);
    }
    void zoomOut() {
        setZoom(zoom_ / 1.25);
    }
    void resetZoom() {
        setZoom(1.0);
    }

    /// Вызывается после изменения масштаба: панель обновляет подпись.
    void setZoomChanged(std::function<void(double)> callback) {
        zoomChanged_ = std::move(callback);
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QAbstractScrollArea::resizeEvent(event);
        updateScrollBars();
    }

    void wheelEvent(QWheelEvent* event) override {
        if ((event->modifiers() & Qt::ControlModifier) != 0) {
            const int delta = event->angleDelta().y();
            if (delta > 0) {
                zoomIn();
            } else if (delta < 0) {
                zoomOut();
            }
            event->accept();
            return;
        }
        QAbstractScrollArea::wheelEvent(event);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter painter(viewport());
        painter.fillRect(viewport()->rect(), Qt::white);
        if (!hasDocument_) {
            if (!message_.isEmpty()) {
                painter.setPen(QColor(120, 120, 120));
                painter.drawText(viewport()->rect().adjusted(16, 16, -16, -16),
                                 Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap, message_);
            }
            return;
        }
        const double zoom = zoom_;
        const QPointF offset(horizontalScrollBar()->value() / zoom,
                             verticalScrollBar()->value() / zoom);
        const QRectF visible(offset, QSizeF(viewport()->width() / zoom,
                                            viewport()->height() / zoom));
        painter.save();
        painter.scale(zoom, zoom);
        painter.translate(-offset);
        painter.setClipRect(visible);
        if (showGrid_) {
            renderer_.drawGrid(painter, visible);
        }
        renderer_.draw(painter, visible, showAreas_, activeArea_);
        painter.restore();
    }

private:
    void updateScrollBars() {
        if (!hasDocument_) {
            horizontalScrollBar()->setRange(0, 0);
            verticalScrollBar()->setRange(0, 0);
            return;
        }
        const double width = renderer_.contentWidth();
        const double height = renderer_.contentHeight();
        horizontalScrollBar()->setRange(
            0, std::max(0, static_cast<int>(std::ceil(width * zoom_)) - viewport()->width()));
        verticalScrollBar()->setRange(
            0, std::max(0, static_cast<int>(std::ceil(height * zoom_)) - viewport()->height()));
        horizontalScrollBar()->setPageStep(viewport()->width());
        verticalScrollBar()->setPageStep(viewport()->height());
        horizontalScrollBar()->setSingleStep(20);
        verticalScrollBar()->setSingleStep(20);
        if (zoomChanged_) {
            zoomChanged_(zoom_);
        }
    }

    MxlRenderer renderer_;
    bool hasDocument_ = false;
    QString message_;
    bool showGrid_ = true;
    bool showAreas_ = false;
    QString activeArea_;
    double zoom_ = 1.0;
    std::function<void(double)> zoomChanged_;
};

MxlView::MxlView(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    auto* toolbar = new QHBoxLayout();
    toolbar->setSpacing(6);

    auto* zoomOut = new QToolButton(this);
    zoomOut->setText(QStringLiteral("−"));
    zoomOut->setToolTip(QStringLiteral("Уменьшить масштаб"));
    auto* zoomIn = new QToolButton(this);
    zoomIn->setText(QStringLiteral("+"));
    zoomIn->setToolTip(QStringLiteral("Увеличить масштаб"));
    auto* zoomReset = new QToolButton(this);
    zoomReset->setText(QStringLiteral("Сброс"));
    zoomReset->setToolTip(QStringLiteral("Масштаб 100%"));
    zoomLabel_ = new QLabel(QStringLiteral("100%"), this);
    zoomLabel_->setMinimumWidth(48);

    grid_ = new QCheckBox(QStringLiteral("Сетка"), this);
    grid_->setChecked(true);
    areas_ = new QCheckBox(QStringLiteral("Области"), this);
    areaList_ = new QComboBox(this);
    areaList_->setMinimumWidth(180);
    areaList_->setEnabled(false);

    toolbar->addWidget(zoomOut);
    toolbar->addWidget(zoomIn);
    toolbar->addWidget(zoomReset);
    toolbar->addWidget(zoomLabel_);
    toolbar->addSpacing(12);
    toolbar->addWidget(grid_);
    toolbar->addSpacing(8);
    toolbar->addWidget(areas_);
    toolbar->addWidget(areaList_);
    toolbar->addStretch(1);

    canvas_ = new MxlCanvas(this);
    canvas_->setZoomChanged([this](double zoom) {
        const int percent = static_cast<int>(std::lround(zoom * 100.0));
        zoomLabel_->setText(QStringLiteral("%1%").arg(percent));
    });

    hint_ = v8::shell::label(QString(), v8::shell::LabelRole::Hint, this);
    hint_->setObjectName(QStringLiteral("contentHint"));
    hint_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    hint_->setWordWrap(true);

    layout->addLayout(toolbar);
    layout->addWidget(canvas_, 1);
    layout->addWidget(hint_);

    connect(zoomOut, &QToolButton::clicked, canvas_, [this] { canvas_->zoomOut(); });
    connect(zoomIn, &QToolButton::clicked, canvas_, [this] { canvas_->zoomIn(); });
    connect(zoomReset, &QToolButton::clicked, canvas_, [this] { canvas_->resetZoom(); });
    connect(grid_, &QCheckBox::toggled, canvas_, [this](bool on) { canvas_->setShowGrid(on); });
    connect(areas_, &QCheckBox::toggled, canvas_, [this](bool on) { canvas_->setShowAreas(on); });
    connect(areaList_, &QComboBox::currentTextChanged, canvas_,
            [this](const QString& name) { canvas_->setActiveArea(name); });
}

void MxlView::setDocument(const v8::mxl::Document& document, const QString& elementName) {
    canvas_->setDocument(document);
    updateAreaList();
    QString hint = QStringLiteral("Только чтение · табличный документ MXL из базы");
    if (!elementName.isEmpty()) {
        hint += QStringLiteral(" · элемент ") + elementName;
    }
    hint += QStringLiteral(" · строк: %1, колонок: %2")
                .arg(canvas_->rowCount())
                .arg(canvas_->columnCount());
    hint_->setText(hint);
}

void MxlView::setMessage(const QString& message) {
    canvas_->setMessage(message);
    areaList_->clear();
    areaList_->setEnabled(false);
    areas_->setEnabled(false);
    hint_->clear();
}

int MxlView::rowCount() const {
    return canvas_->rowCount();
}

int MxlView::columnCount() const {
    return canvas_->columnCount();
}

void MxlView::updateAreaList() {
    areaList_->blockSignals(true);
    areaList_->clear();
    const std::vector<v8::mxl::NamedArea>& areas = canvas_->namedAreas();
    for (const v8::mxl::NamedArea& area : areas) {
        areaList_->addItem(toQString(area.name));
    }
    areaList_->blockSignals(false);
    const bool hasAreas = !areas.empty();
    areaList_->setEnabled(hasAreas);
    areas_->setEnabled(hasAreas);
}
