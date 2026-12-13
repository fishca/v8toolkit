#include "mxledit/mxl_canvas.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>

#include <QApplication>
#include <QClipboard>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QStringList>
#include <QWheelEvent>

namespace v8::mxledit {
namespace {

constexpr int kRowHeaderWidth = 44;
constexpr int kColumnHeaderHeight = 22;
constexpr int kFillHandleSize = 5;
constexpr int kMinEditorWidth = 120;
constexpr int kMinEditorHeight = 22;
constexpr int kMaxGridColumns = 16384;
/// Свой буфер обмена: вместе с текстом едет номер ячейки-источника и её
/// формат.  Форматы общие внутри документа, поэтому индексы действуют, пока
/// адрес документа тот же (см. `clipboardDocument`).
constexpr char kCellsMimeType[] = "application/x-v8-mxl-cells";
/// Название вида рисунка для строки состояния.
QString drawingKindText(v8::mxl::DrawingKind kind) {
    switch (kind) {
    case v8::mxl::DrawingKind::Line:
        return QStringLiteral("линия");
    case v8::mxl::DrawingKind::Rectangle:
        return QStringLiteral("прямоугольник");
    case v8::mxl::DrawingKind::Text:
        return QStringLiteral("надпись");
    case v8::mxl::DrawingKind::Picture:
        return QStringLiteral("картинка");
    case v8::mxl::DrawingKind::Other:
        break;
    }
    return QStringLiteral("неизвестный");
}

QColor selectionFill() {
    return QColor(0, 120, 215, 42);
}QColor selectionBorder() {
    return QColor(0, 96, 170);
}
QColor headerFill() {
    return QColor(243, 243, 243);
}
QColor headerActiveFill() {
    return QColor(219, 232, 247);
}
QColor headerStroke() {
    return QColor(200, 200, 200);
}
QColor headerTextColor() {
    return QColor(70, 70, 70);
}

bool parseAddress(const QString& text, int* row, int* column) {
    const QString trimmed = text.trimmed();
    int index = 0;
    int columnValue = 0;
    while (index < trimmed.size() && trimmed.at(index).isLetter()) {
        const QChar letter = trimmed.at(index).toUpper();
        if (letter < QLatin1Char('A') || letter > QLatin1Char('Z')) {
            return false;
        }
        columnValue = columnValue * 26 + (letter.unicode() - 'A' + 1);
        ++index;
    }
    if (index == 0 || index >= trimmed.size()) {
        return false;
    }
    bool ok = false;
    const int rowValue = trimmed.mid(index).toInt(&ok);
    if (!ok || rowValue < 1) {
        return false;
    }
    *row = rowValue - 1;
    *column = columnValue - 1;
    return true;
}

QString cellNameOf(int row, int column) {
    return cellName(row, column);
}

/// Число из текста ячейки: автозаполнение продолжает числовой ряд, а не
/// повторяет одно значение.
std::optional<double> numberFromText(const QString& text) {
    const QString trimmed = text.trimmed();
    if (trimmed.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const double value = trimmed.toDouble(&ok);
    if (!ok) {
        return std::nullopt;
    }
    return value;
}

QString numberToText(double value) {
    const double rounded = std::round(value);
    if (std::abs(value - rounded) < 1e-9) {
        return QString::number(static_cast<qlonglong>(rounded));
    }
    return QString::number(value, 'g', 15);
}

} // namespace

QString columnName(int column) {
    if (column < 0) {
        return QString();
    }
    QString name;
    int value = column + 1;
    while (value > 0) {
        const int remainder = (value - 1) % 26;
        name.prepend(QChar(static_cast<ushort>('A' + remainder)));
        value = (value - 1) / 26;
    }
    return name;
}

QString cellName(int row, int column) {
    if (row < 0 || column < 0) {
        return QString();
    }
    return columnName(column) + QString::number(row + 1);
}

bool parseCellName(const QString& text, int* row, int* column, int* right, int* bottom) {
    if (row == nullptr || column == nullptr) {
        return false;
    }
    const QStringList parts = text.split(QLatin1Char(':'));
    if (parts.size() == 1) {
        if (!parseAddress(parts.at(0), row, column)) {
            return false;
        }
        if (right != nullptr) {
            *right = *column;
        }
        if (bottom != nullptr) {
            *bottom = *row;
        }
        return true;
    }
    if (parts.size() != 2) {
        return false;
    }
    int top = 0;
    int left = 0;
    int low = 0;
    int high = 0;
    if (!parseAddress(parts.at(0), &top, &left) || !parseAddress(parts.at(1), &high, &low)) {
        return false;
    }
    *row = std::min(top, high);
    *column = std::min(left, low);
    if (right != nullptr) {
        *right = std::max(left, low);
    }
    if (bottom != nullptr) {
        *bottom = std::max(top, high);
    }
    return true;
}

MxlEditCanvas::MxlEditCanvas(QWidget* parent) : QAbstractScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setAutoFillBackground(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    renderer_.setLayout(&layout_);
    // Свёрнутые группировки в редакторе скрывают свои строки, как в 1С.
    layout_.setCollapseGroups(true);
}

void MxlEditCanvas::setHost(MxlEditHost* host) {
    host_ = host;
    refresh();
}

void MxlEditCanvas::refresh() {
    if (host_ != nullptr) {
        layout_.setDocument(&host_->editDocument());
    } else {
        layout_.setDocument(nullptr);
    }
    const int lastRow = std::max(0, layout_.rowCount() - 1);
    const int lastColumn = std::max(0, layout_.columnCount() - 1);
    activeRow_ = std::clamp(activeRow_, 0, lastRow);
    activeColumn_ = std::clamp(activeColumn_, 0, lastColumn);
    anchorRow_ = std::clamp(anchorRow_, 0, lastRow);
    anchorColumn_ = std::clamp(anchorColumn_, 0, lastColumn);
    // Рисунок мог исчезнуть: его удалили или отменили добавление.
    if (host_ == nullptr ||
        selectedDrawing_ >= static_cast<int>(host_->editDocument().drawings.size())) {
        selectedDrawing_ = -1;
    }
    if (selection_.all) {
        selection_ = MxlSelection{0, 0, lastColumn, lastRow, false, false, true};
    } else {
        selection_.left = std::clamp(selection_.left, 0, lastColumn);
        selection_.right = std::clamp(selection_.right, selection_.left, lastColumn);
        selection_.top = std::clamp(selection_.top, 0, lastRow);
        selection_.bottom = std::clamp(selection_.bottom, selection_.top, lastRow);
    }
    ensureLayoutSize();
    updateScrollBars();
    viewport()->update();
    emit selectionChanged();
}

void MxlEditCanvas::setShowGrid(bool show) {
    showGrid_ = show;
    viewport()->update();
}

void MxlEditCanvas::setShowAreas(bool show) {
    showAreas_ = show;
    viewport()->update();
}

void MxlEditCanvas::setActiveArea(const QString& name) {
    activeArea_ = name;
    viewport()->update();
}

void MxlEditCanvas::setZoom(double zoom) {
    const double clamped = std::clamp(zoom, 0.25, 4.0);
    if (std::abs(clamped - zoom_) < 0.0001) {
        return;
    }
    zoom_ = clamped;
    updateScrollBars();
    viewport()->update();
    emit zoomChanged(zoom_);
}

// --- координаты -------------------------------------------------------------

QPointF MxlEditCanvas::toWidget(const QPointF& documentPoint) const {
    return QPointF(kRowHeaderWidth + documentPoint.x() * zoom_ - horizontalScrollBar()->value(),
                   kColumnHeaderHeight + documentPoint.y() * zoom_ - verticalScrollBar()->value());
}

QPointF MxlEditCanvas::toDocument(const QPointF& widgetPoint) const {
    return QPointF((widgetPoint.x() - kRowHeaderWidth + horizontalScrollBar()->value()) / zoom_,
                   (widgetPoint.y() - kColumnHeaderHeight + verticalScrollBar()->value()) / zoom_);
}

QRectF MxlEditCanvas::visibleDocumentRect() const {
    const QPointF topLeft = toDocument(QPointF(kRowHeaderWidth, kColumnHeaderHeight));
    const QSizeF size((viewport()->width() - kRowHeaderWidth) / zoom_,
                      (viewport()->height() - kColumnHeaderHeight) / zoom_);
    return QRectF(topLeft, size);
}

void MxlEditCanvas::ensureLayoutSize() {
    if (!layout_.valid()) {
        return;
    }
    const QRectF visible = visibleDocumentRect();
    const double targetX = std::max(visible.right(), layout_.contentWidth());
    const double targetY = std::max(visible.bottom(), layout_.contentHeight());
    int columns = layout_.columnCount();
    const double defaultColumnWidth =
        kDefaultColumnUnits / kColumnUnitsPerChar * layout_.characterWidth();
    double x = layout_.columnLeft(columns);
    while (x < targetX && columns < kMaxGridColumns) {
        x += defaultColumnWidth;
        ++columns;
    }
    int rows = layout_.rowCount();
    double y = rows > 0 ? layout_.rowTop(rows - 1) + layout_.rowHeight(rows - 1) : kMargin;
    while (y < targetY && rows < 100000) {
        y += kDefaultRowHeight;
        ++rows;
    }
    if (columns > layout_.columnCount() || rows > layout_.rowCount()) {
        layout_.ensureSize(rows, columns);
    }
}

void MxlEditCanvas::updateScrollBars() {
    if (!layout_.valid()) {
        horizontalScrollBar()->setRange(0, 0);
        verticalScrollBar()->setRange(0, 0);
        return;
    }
    const int contentWidth = static_cast<int>(std::ceil(layout_.contentWidth() * zoom_));
    const int contentHeight = static_cast<int>(std::ceil(layout_.contentHeight() * zoom_));
    horizontalScrollBar()->setRange(
        0, std::max(0, contentWidth - (viewport()->width() - kRowHeaderWidth)));
    verticalScrollBar()->setRange(
        0, std::max(0, contentHeight - (viewport()->height() - kColumnHeaderHeight)));
    horizontalScrollBar()->setPageStep(std::max(1, viewport()->width() - kRowHeaderWidth));
    verticalScrollBar()->setPageStep(std::max(1, viewport()->height() - kColumnHeaderHeight));
    horizontalScrollBar()->setSingleStep(24);
    verticalScrollBar()->setSingleStep(24);
}

void MxlEditCanvas::ensureVisible(int row, int column) {
    if (!layout_.valid()) {
        return;
    }
    ensureLayoutSize();
    const QRectF rect = layout_.mergedRect(column, row, column, row);
    if (rect.isEmpty()) {
        return;
    }
    const double left = rect.left() * zoom_;
    const double right = rect.right() * zoom_;
    const double top = rect.top() * zoom_;
    const double bottom = rect.bottom() * zoom_;
    const int viewWidth = viewport()->width() - kRowHeaderWidth;
    const int viewHeight = viewport()->height() - kColumnHeaderHeight;
    QScrollBar* horizontal = horizontalScrollBar();
    QScrollBar* vertical = verticalScrollBar();
    if (left < horizontal->value()) {
        horizontal->setValue(static_cast<int>(left));
    } else if (right > horizontal->value() + viewWidth) {
        horizontal->setValue(static_cast<int>(std::ceil(right - viewWidth)));
    }
    if (top < vertical->value()) {
        vertical->setValue(static_cast<int>(top));
    } else if (bottom > vertical->value() + viewHeight) {
        vertical->setValue(static_cast<int>(std::ceil(bottom - viewHeight)));
    }
}

void MxlEditCanvas::scrollContentsBy(int dx, int dy) {
    QAbstractScrollArea::scrollContentsBy(dx, dy);
    viewport()->update();
}

// --- выделение --------------------------------------------------------------

QString MxlEditCanvas::selectionText() const {
    if (selection_.all) {
        return QStringLiteral("Весь лист");
    }
    if (selection_.rowsOnly) {
        return selection_.single() ? QStringLiteral("Строка %1").arg(selection_.top + 1)
                                   : QStringLiteral("Строки %1:%2")
                                         .arg(selection_.top + 1)
                                         .arg(selection_.bottom + 1);
    }
    if (selection_.columnsOnly) {
        return selection_.single()
                   ? QStringLiteral("Колонка %1").arg(columnName(selection_.left))
                   : QStringLiteral("Колонки %1:%2")
                         .arg(columnName(selection_.left), columnName(selection_.right));
    }
    if (selection_.single()) {
        return cellNameOf(activeRow_, activeColumn_);
    }
    return QStringLiteral("%1:%2").arg(cellNameOf(selection_.top, selection_.left),
                                       cellNameOf(selection_.bottom, selection_.right));
}

bool MxlEditCanvas::documentValid() const {
    return layout_.valid();
}

void MxlEditCanvas::selectCell(int row, int column) {
    if (!layout_.valid()) {
        return;
    }
    const int lastRow = std::max(0, layout_.rowCount() - 1);
    const int lastColumn = std::max(0, layout_.columnCount() - 1);
    activeRow_ = std::clamp(row, 0, lastRow);
    activeColumn_ = std::clamp(column, 0, lastColumn);
    anchorRow_ = activeRow_;
    anchorColumn_ = activeColumn_;
    selection_ = MxlSelection{activeColumn_, activeRow_, activeColumn_, activeRow_};
    selectedDrawing_ = -1;
    ensureVisible(activeRow_, activeColumn_);
    viewport()->update();
    emit selectionChanged();
}

void MxlEditCanvas::selectRange(int left, int top, int right, int bottom) {
    if (!layout_.valid()) {
        return;
    }
    const int lastRow = std::max(0, layout_.rowCount() - 1);
    const int lastColumn = std::max(0, layout_.columnCount() - 1);
    selection_ = MxlSelection{std::clamp(std::min(left, right), 0, lastColumn),
                              std::clamp(std::min(top, bottom), 0, lastRow),
                              std::clamp(std::max(left, right), 0, lastColumn),
                              std::clamp(std::max(top, bottom), 0, lastRow)};
    activeRow_ = selection_.top;
    activeColumn_ = selection_.left;
    anchorRow_ = activeRow_;
    anchorColumn_ = activeColumn_;
    selectedDrawing_ = -1;
    ensureVisible(activeRow_, activeColumn_);
    viewport()->update();
    emit selectionChanged();
}

void MxlEditCanvas::selectAll() {
    if (!layout_.valid()) {
        return;
    }
    const int lastRow = std::max(0, layout_.rowCount() - 1);
    const int lastColumn = std::max(0, layout_.columnCount() - 1);
    selection_ = MxlSelection{0, 0, lastColumn, lastRow, false, false, true};
    activeRow_ = 0;
    activeColumn_ = 0;
    anchorRow_ = 0;
    anchorColumn_ = 0;
    selectedDrawing_ = -1;
    viewport()->update();
    emit selectionChanged();
}

void MxlEditCanvas::setSelection(const MxlSelection& selection) {
    selection_ = selection;
    activeRow_ = std::min(selection.top, selection.bottom);
    activeColumn_ = std::min(selection.left, selection.right);
    anchorRow_ = activeRow_;
    anchorColumn_ = activeColumn_;
    selectedDrawing_ = -1;
    ensureVisible(activeRow_, activeColumn_);
    viewport()->update();
    emit selectionChanged();
}

bool MxlEditCanvas::goTo(const QString& address) {
    int row = 0;
    int column = 0;
    int right = 0;
    int bottom = 0;
    if (!parseCellName(address, &row, &column, &right, &bottom)) {
        return false;
    }
    ensureLayoutSize();
    selectRange(column, row, right, bottom);
    return true;
}

void MxlEditCanvas::extendTo(int row, int column) {
    const int lastRow = std::max(0, layout_.rowCount() - 1);
    const int lastColumn = std::max(0, layout_.columnCount() - 1);
    row = std::clamp(row, 0, lastRow);
    column = std::clamp(column, 0, lastColumn);
    activeRow_ = row;
    activeColumn_ = column;
    if (selection_.rowsOnly) {
        selection_.top = std::min(anchorRow_, row);
        selection_.bottom = std::max(anchorRow_, row);
        selection_.left = 0;
        selection_.right = lastColumn;
    } else if (selection_.columnsOnly) {
        selection_.left = std::min(anchorColumn_, column);
        selection_.right = std::max(anchorColumn_, column);
        selection_.top = 0;
        selection_.bottom = lastRow;
    } else if (selection_.all) {
        return;
    } else {
        selection_.left = std::min(anchorColumn_, column);
        selection_.right = std::max(anchorColumn_, column);
        selection_.top = std::min(anchorRow_, row);
        selection_.bottom = std::max(anchorRow_, row);
    }
    ensureVisible(activeRow_, activeColumn_);
    viewport()->update();
    emit selectionChanged();
}

void MxlEditCanvas::moveActive(int deltaRow, int deltaColumn, bool extend) {
    if (!layout_.valid()) {
        return;
    }
    const int lastRow = std::max(0, layout_.rowCount() - 1);
    const int lastColumn = std::max(0, layout_.columnCount() - 1);
    int row = activeRow_ + deltaRow;
    int column = activeColumn_ + deltaColumn;
    if (row > lastRow) {
        layout_.ensureSize(row + 20, 0);
        row = activeRow_ + deltaRow;
    }
    if (column > lastColumn) {
        layout_.ensureSize(0, column + 8);
        column = activeColumn_ + deltaColumn;
    }
    row = std::clamp(row, 0, std::max(0, layout_.rowCount() - 1));
    column = std::clamp(column, 0, std::max(0, layout_.columnCount() - 1));
    if (extend) {
        if (selection_.all) {
            selection_.all = false;
            selection_.left = 0;
            selection_.top = 0;
            selection_.right = std::max(0, layout_.columnCount() - 1);
            selection_.bottom = std::max(0, layout_.rowCount() - 1);
        }
        extendTo(row, column);
        return;
    }
    activeRow_ = row;
    activeColumn_ = column;
    anchorRow_ = row;
    anchorColumn_ = column;
    selection_ = MxlSelection{column, row, column, row};
    ensureVisible(row, column);
    viewport()->update();
    emit selectionChanged();
}

// --- ввод в ячейку ----------------------------------------------------------

void MxlEditCanvas::beginEdit(const QString& initial, bool replace) {
    if (!layout_.valid() || host_ == nullptr) {
        return;
    }
    if (editing_) {
        finishEditing();
    }
    startEditingAt(activeRow_, activeColumn_, initial, replace);
}

void MxlEditCanvas::startEditingAt(int row, int column, const QString& initial, bool replace) {
    if (!layout_.valid() || host_ == nullptr) {
        return;
    }
    const QRectF cellRect = layout_.cellRect(row, column);
    if (cellRect.isEmpty()) {
        return;
    }
    activeRow_ = row;
    activeColumn_ = column;
    ensureVisible(row, column);
    const QPointF topLeft = toWidget(cellRect.topLeft());
    const double width = std::max(cellRect.width() * zoom_, static_cast<double>(kMinEditorWidth));
    const double height =
        std::max(cellRect.height() * zoom_, static_cast<double>(kMinEditorHeight));
    editor_ = new QPlainTextEdit(viewport());
    editor_->setObjectName(QStringLiteral("mxlCellEditor"));
    editor_->setFrameShape(QFrame::NoFrame);
    editor_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    editor_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    editor_->installEventFilter(this);
    editor_->setGeometry(
        QRect(static_cast<int>(std::floor(topLeft.x())), static_cast<int>(std::floor(topLeft.y())),
              static_cast<int>(std::ceil(width)), static_cast<int>(std::ceil(height))));
    const v8::mxl::Cell* cell = host_->editDocument().cellAt(row, column);
    const v8::mxl::CellFormat* format =
        cell != nullptr ? host_->editDocument().formatAt(cell->format) : nullptr;
    if (format != nullptr) {
        editor_->setFont(layout_.fontForFormat(format));
    }
    const QString existing = cell != nullptr ? QString::fromStdU16String(cell->text) : QString();
    editing_ = true;
    replaceOnEdit_ = replace;
    editor_->setPlainText(replace ? initial : existing + initial);
    if (!replace && initial.isEmpty()) {
        editor_->moveCursor(QTextCursor::End);
    }
    editor_->show();
    editor_->setFocus();
    viewport()->update();
}

void MxlEditCanvas::finishEditing() {
    if (editor_ == nullptr) {
        editing_ = false;
        return;
    }
    QPlainTextEdit* editor = editor_;
    editor_ = nullptr;
    editing_ = false;
    editor->hide();
    editor->deleteLater();
    setFocus();
    viewport()->update();
}

void MxlEditCanvas::commitEditing(bool accept, int moveRow, int moveColumn) {
    if (editor_ == nullptr) {
        editing_ = false;
        return;
    }
    const QString text = editor_->toPlainText();
    const int row = activeRow_;
    const int column = activeColumn_;
    QPlainTextEdit* editor = editor_;
    editor_ = nullptr;
    editing_ = false;
    editor->hide();
    editor->deleteLater();
    setFocus();
    if (accept) {
        const std::u16string value = text.toStdU16String();
        const v8::mxl::Cell* cell =
            host_ != nullptr ? host_->editDocument().cellAt(row, column) : nullptr;
        const bool same = cell != nullptr ? cell->text == value : value.empty();
        if (!same && host_ != nullptr) {
            const bool applied = host_->runEdit(
                QStringLiteral("Изменение текста"), row, row,
                [row, column, value](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.setText({row, column}, value, error);
                });
            if (applied) {
                host_->editApplied();
            }
        }
    }
    if (moveRow != 0 || moveColumn != 0) {
        moveActive(moveRow, moveColumn, false);
    } else {
        viewport()->update();
    }
    emit selectionChanged();
}

// --- отрисовка --------------------------------------------------------------

void MxlEditCanvas::paintEvent(QPaintEvent*) {
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), Qt::white);
    if (!layout_.valid()) {
        painter.setPen(QColor(120, 120, 120));
        painter.drawText(viewport()->rect().adjusted(16, 16, -16, -16),
                         Qt::AlignTop | Qt::AlignLeft | Qt::TextWordWrap,
                         QStringLiteral("Табличный документ не открыт."));
        return;
    }
    ensureLayoutSize();
    const QRectF visible = visibleDocumentRect();
    painter.save();
    painter.setClipRect(QRect(kRowHeaderWidth, kColumnHeaderHeight,
                              std::max(0, viewport()->width() - kRowHeaderWidth),
                              std::max(0, viewport()->height() - kColumnHeaderHeight)));
    painter.translate(kRowHeaderWidth, kColumnHeaderHeight);
    painter.scale(zoom_, zoom_);
    painter.translate(-visible.left(), -visible.top());
    painter.setClipRect(visible);
    if (showGrid_) {
        renderer_.drawGrid(painter, visible);
    }
    renderer_.draw(painter, visible, showAreas_, activeArea_);
    paintPageBreaks(painter);
    paintSelection(painter, visible);
    paintDrawingSelection(painter);
    painter.restore();
    paintHeaders(painter);
    paintRowGroupings(painter);
    paintColumnGroupings(painter);

    // Ручка автозаполнения — в координатах виджета, поверх листа.
    const QRectF handle = fillHandleRect();
    if (handle.isValid() && handle.bottom() <= viewport()->height() &&
        handle.right() <= viewport()->width() && !editing_) {
        painter.setPen(QPen(selectionBorder(), 1.0));
        painter.setBrush(QColor(30, 100, 180));
        painter.drawRect(handle);
        painter.setBrush(Qt::NoBrush);
    }

    if (filling_ && !fillTarget_.all) {
        const QRectF target = [this] {
            const double x0 = layout_.columnLeft(fillTarget_.left);
            const double x1 = layout_.columnLeft(fillTarget_.right + 1);
            const double y0 = layout_.rowTop(fillTarget_.top);
            const double y1 =
                layout_.rowTop(fillTarget_.bottom) + layout_.rowHeight(fillTarget_.bottom);
            return QRectF(toWidget(QPointF(x0, y0)), toWidget(QPointF(x1, y1)));
        }();
        QPen pen(selectionBorder());
        pen.setStyle(Qt::DashLine);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(target);
    }
}

void MxlEditCanvas::paintHeaders(QPainter& painter) {
    painter.save();
    QFont headerFont = layout_.baseFont();
    headerFont.setPixelSize(11);
    painter.setFont(headerFont);
    painter.fillRect(QRect(0, 0, kRowHeaderWidth, kColumnHeaderHeight), headerFill());
    painter.fillRect(QRect(0, 0, viewport()->width(), kColumnHeaderHeight), headerFill());
    painter.fillRect(QRect(0, 0, kRowHeaderWidth, viewport()->height()), headerFill());

    const int lastColumn = layout_.columnCount() - 1;
    const bool wholeColumns = selection_.columnsOnly || selection_.all;
    for (int column = 0; column <= lastColumn; ++column) {
        const double left = layout_.columnLeft(column) * zoom_ - horizontalScrollBar()->value();
        if (left > viewport()->width()) {
            break;
        }
        const double width = layout_.columnWidth(column) * zoom_;
        if (left + width < kRowHeaderWidth) {
            continue;
        }
        const QRectF rect(kRowHeaderWidth + left, 0, width, kColumnHeaderHeight);
        const bool selected =
            wholeColumns && column >= selection_.left && column <= selection_.right;
        if (selected) {
            painter.fillRect(rect, headerActiveFill());
        }
        painter.setPen(headerStroke());
        painter.drawLine(QPointF(rect.right(), 0), QPointF(rect.right(), kColumnHeaderHeight));
        painter.setPen(headerTextColor());
        QFont font = headerFont;
        font.setBold(selected || column == activeColumn_);
        painter.setFont(font);
        painter.drawText(rect, Qt::AlignCenter, columnName(column));
    }

    const int lastRow = layout_.rowCount() - 1;
    const bool wholeRows = selection_.rowsOnly || selection_.all;
    for (int row = 0; row <= lastRow; ++row) {
        const double top = layout_.rowTop(row) * zoom_ - verticalScrollBar()->value();
        if (top > viewport()->height()) {
            break;
        }
        const double height = layout_.rowHeight(row) * zoom_;
        if (top + height < kColumnHeaderHeight) {
            continue;
        }
        if (height <= 0.0) {
            continue; // строка скрыта свёрнутой группировкой
        }
        const QRectF rect(0, kColumnHeaderHeight + top, kRowHeaderWidth, height);
        const bool selected = wholeRows && row >= selection_.top && row <= selection_.bottom;
        if (selected) {
            painter.fillRect(rect, headerActiveFill());
        }
        painter.setPen(headerStroke());
        painter.drawLine(QPointF(0, rect.bottom()), QPointF(kRowHeaderWidth, rect.bottom()));
        painter.setPen(headerTextColor());
        QFont font = headerFont;
        font.setBold(selected || row == activeRow_);
        painter.setFont(font);
        painter.drawText(rect, Qt::AlignCenter, QString::number(row + 1));
    }

    painter.setPen(headerStroke());
    painter.drawLine(QPointF(0, kColumnHeaderHeight),
                     QPointF(viewport()->width(), kColumnHeaderHeight));
    painter.drawLine(QPointF(kRowHeaderWidth, 0), QPointF(kRowHeaderWidth, viewport()->height()));
    painter.restore();
}

QRectF MxlEditCanvas::selectionRect() const {
    if (!layout_.valid()) {
        return QRectF();
    }
    if (selection_.all) {
        return QRectF(layout_.columnLeft(0), layout_.rowTop(0),
                      layout_.contentWidth() - kMargin - layout_.columnLeft(0),
                      layout_.contentHeight() - kMargin - layout_.rowTop(0));
    }
    if (selection_.rowsOnly) {
        return QRectF(layout_.columnLeft(0), layout_.rowTop(selection_.top),
                      layout_.contentWidth() - kMargin - layout_.columnLeft(0),
                      layout_.rowTop(selection_.bottom) + layout_.rowHeight(selection_.bottom) -
                          layout_.rowTop(selection_.top));
    }
    if (selection_.columnsOnly) {
        return QRectF(layout_.columnLeft(selection_.left), layout_.rowTop(0),
                      layout_.columnLeft(selection_.right + 1) -
                          layout_.columnLeft(selection_.left),
                      layout_.contentHeight() - kMargin - layout_.rowTop(0));
    }
    return QRectF(
        QPointF(layout_.columnLeft(selection_.left), layout_.rowTop(selection_.top)),
        QPointF(layout_.columnLeft(selection_.right + 1),
                layout_.rowTop(selection_.bottom) + layout_.rowHeight(selection_.bottom)));
}

QRectF MxlEditCanvas::fillHandleRect() const {
    const QRectF rect = selectionRect();
    if (rect.isEmpty()) {
        return QRectF();
    }
    const QPointF corner = toWidget(rect.bottomRight());
    return QRectF(corner.x() - kFillHandleSize / 2.0, corner.y() - kFillHandleSize / 2.0,
                  kFillHandleSize, kFillHandleSize);
}

void MxlEditCanvas::paintSelection(QPainter& painter, const QRectF& visible) {
    if (!layout_.valid()) {
        return;
    }
    const QColor fill = selectionFill();
    if (selection_.all || selection_.rowsOnly || selection_.columnsOnly) {
        const QRectF rect = selectionRect();
        painter.fillRect(rect, fill);
        QPen pen(selectionBorder());
        pen.setWidthF(1.4 / zoom_);
        pen.setStyle(Qt::DashLine);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(rect);
    } else {
        const int firstRow = std::max(selection_.top, layout_.rowAt(visible.top()));
        const int lastRow = std::min(selection_.bottom, layout_.rowAt(visible.bottom()) < 0
                                                            ? selection_.bottom
                                                            : layout_.rowAt(visible.bottom()));
        const int firstColumn = std::max(selection_.left, layout_.columnAt(visible.left()));
        const int lastColumn = std::min(selection_.right, layout_.columnAt(visible.right()) < 0
                                                              ? selection_.right
                                                              : layout_.columnAt(visible.right()));
        painter.setPen(Qt::NoPen);
        for (int row = firstRow; row <= lastRow; ++row) {
            if (row < 0) {
                continue;
            }
            for (int column = firstColumn; column <= lastColumn; ++column) {
                if (column < 0) {
                    continue;
                }
                if (row == activeRow_ && column == activeColumn_) {
                    continue;
                }
                const QRectF rect = layout_.mergedRect(column, row, column, row);
                if (!rect.isEmpty()) {
                    painter.fillRect(rect, fill);
                }
            }
        }
        const QRectF whole = selectionRect();
        QPen pen(selectionBorder());
        pen.setWidthF(1.2 / zoom_);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(whole);
        if (selection_.single()) {
            const QRectF active = layout_.cellRect(activeRow_, activeColumn_);
            QPen activePen(selectionBorder());
            activePen.setWidthF(2.0 / zoom_);
            painter.setPen(activePen);
            painter.drawRect(active.adjusted(1.0 / zoom_, 1.0 / zoom_, -1.0 / zoom_, -1.0 / zoom_));
        } else {
            const QRectF active = layout_.cellRect(activeRow_, activeColumn_);
            QPen activePen(selectionBorder());
            activePen.setWidthF(1.2 / zoom_);
            activePen.setStyle(Qt::DotLine);
            painter.setPen(activePen);
            painter.drawRect(active);
        }
    }
}

// --- мышь -------------------------------------------------------------------

void MxlEditCanvas::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QAbstractScrollArea::mousePressEvent(event);
        return;
    }
    if (!layout_.valid()) {
        return;
    }
    setFocus();
    ensureLayoutSize();
    const QPoint position = event->pos();
    if (position.y() < kColumnHeaderHeight && position.x() < kRowHeaderWidth) {
        selectAll();
        drag_ = Drag::None;
        return;
    }
    if (position.y() < kColumnHeaderHeight) {
        // Метка «+/−» группировки колонок в заголовке: сворачивает и разворачивает.
        if (const int grouping = columnGroupingAtPoint(position); grouping >= 0) {
            toggleColumnGroupingExpanded(grouping);
            return;
        }
        const int column = layout_.columnAt(toDocument(position).x());
        if (column >= 0) {
            anchorColumn_ = column;
            activeColumn_ = column;
            activeRow_ = 0;
            anchorRow_ = 0;
            selection_ = MxlSelection{column, 0, column, layout_.rowCount() - 1, false, true};
            drag_ = Drag::Columns;
            viewport()->update();
            emit selectionChanged();
        }
        return;
    }
    if (position.x() < kRowHeaderWidth) {
        // Метка «+/−» группировки в заголовке строк: сворачивает и разворачивает.
        if (const int grouping = groupingAtPoint(position); grouping >= 0) {
            toggleGroupingExpanded(grouping);
            return;
        }
        const int row = layout_.rowAt(toDocument(position).y());
        if (row >= 0) {
            anchorRow_ = row;
            activeRow_ = row;
            activeColumn_ = 0;
            anchorColumn_ = 0;
            selection_ = MxlSelection{0, row, layout_.columnCount() - 1, row, true, false};
            drag_ = Drag::Rows;
            viewport()->update();
            emit selectionChanged();
        }
        return;
    }
    if (host_ != nullptr) {
        if (const int drawing = drawingAtPoint(toDocument(position)); drawing >= 0) {
            selectDrawing(drawing);
            const v8::mxl::Document& document = host_->editDocument();
            const QRectF rect = layout_.drawingRect(
                document.drawings[static_cast<std::size_t>(drawing)]);
            drag_ = Drag::Drawing;
            drawingDragged_ = false;
            drawingDragStart_ = toDocument(position);
            drawingStartRect_ = rect;
            drawingDragRect_ = rect;
            return;
        }
    }
    selectedDrawing_ = -1;
    if (fillHandleRect().adjusted(-2, -2, 2, 2).contains(position)) {
        beginFill(position);
        return;
    }
    int row = 0;
    int column = 0;
    if (!layout_.hitTest(toDocument(position), &row, &column)) {
        return;
    }
    if ((event->modifiers() & Qt::ShiftModifier) != 0) {
        extendTo(row, column);
        drag_ = Drag::Cell;
        return;
    }
    selectCell(row, column);
    drag_ = Drag::Cell;
}

void MxlEditCanvas::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !layout_.valid()) {
        return;
    }
    const QPoint position = event->pos();
    if (position.x() < kRowHeaderWidth || position.y() < kColumnHeaderHeight) {
        return;
    }
    int row = 0;
    int column = 0;
    if (!layout_.hitTest(toDocument(position), &row, &column)) {
        return;
    }
    selectCell(row, column);
    startEditingAt(row, column, QString(), false);
}

void MxlEditCanvas::mouseMoveEvent(QMouseEvent* event) {
    if (!layout_.valid()) {
        return;
    }
    switch (drag_) {
    case Drag::Cell: {
        int row = 0;
        int column = 0;
        if (layout_.hitTest(toDocument(event->pos()), &row, &column)) {
            extendTo(row, column);
        }
        break;
    }
    case Drag::Rows: {
        const int row = layout_.rowAt(toDocument(event->pos()).y());
        if (row >= 0) {
            activeRow_ = row;
            selection_.top = std::min(anchorRow_, row);
            selection_.bottom = std::max(anchorRow_, row);
            selection_.left = 0;
            selection_.right = std::max(0, layout_.columnCount() - 1);
            viewport()->update();
            emit selectionChanged();
        }
        break;
    }
    case Drag::Columns: {
        const int column = layout_.columnAt(toDocument(event->pos()).x());
        if (column >= 0) {
            activeColumn_ = column;
            selection_.left = std::min(anchorColumn_, column);
            selection_.right = std::max(anchorColumn_, column);
            selection_.top = 0;
            selection_.bottom = std::max(0, layout_.rowCount() - 1);
            viewport()->update();
            emit selectionChanged();
        }
        break;
    }
    case Drag::Fill:
        updateFill(event->pos());
        break;
    case Drag::Drawing:
        updateDrawingDrag(toDocument(event->pos()));
        break;
    case Drag::None:
        break;
    }
}

void MxlEditCanvas::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        if (drag_ == Drag::Fill) {
            applyFill();
        }
        if (drag_ == Drag::Drawing) {
            finishDrawingDrag();
        }
        drag_ = Drag::None;
        filling_ = false;
        fillSource_ = MxlSelection();
        fillTarget_ = MxlSelection();
        viewport()->update();
        return;
    }
    QAbstractScrollArea::mouseReleaseEvent(event);
}

// --- рисунки ----------------------------------------------------------------

int MxlEditCanvas::drawingAtPoint(const QPointF& point) const {
    if (host_ == nullptr || !layout_.valid()) {
        return -1;
    }
    const v8::mxl::Document& document = host_->editDocument();
    // Верхний рисунок — последний в списке, он и рисуется последним.
    for (int i = static_cast<int>(document.drawings.size()) - 1; i >= 0; --i) {
        const v8::mxl::Drawing& drawing = document.drawings[static_cast<std::size_t>(i)];
        QPointF begin;
        QPointF end;
        if (!layout_.drawingPoints(drawing, &begin, &end)) {
            continue;
        }
        if (drawing.kind == v8::mxl::DrawingKind::Line) {
            // Прямоугольник у линии пустой, попадание — по расстоянию до отрезка.
            const double dx = end.x() - begin.x();
            const double dy = end.y() - begin.y();
            const double lengthSquared = dx * dx + dy * dy;
            double t = 0.0;
            if (lengthSquared > 0.0) {
                t = std::clamp(((point.x() - begin.x()) * dx + (point.y() - begin.y()) * dy) /
                                   lengthSquared,
                               0.0, 1.0);
            }
            const double nearestX = begin.x() + dx * t;
            const double nearestY = begin.y() + dy * t;
            const double distanceX = point.x() - nearestX;
            const double distanceY = point.y() - nearestY;
            if (distanceX * distanceX + distanceY * distanceY <= 16.0) {
                return i;
            }
            continue;
        }
        if (QRectF(begin, end).normalized().adjusted(-2.0, -2.0, 2.0, 2.0).contains(point)) {
            return i;
        }
    }
    return -1;
}

void MxlEditCanvas::selectDrawing(int drawing) {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const v8::mxl::Document& document = host_->editDocument();
    if (drawing < 0 || drawing >= static_cast<int>(document.drawings.size())) {
        selectedDrawing_ = -1;
        return;
    }
    selectedDrawing_ = drawing;
    viewport()->update();
    host_->editStatus(QStringLiteral("Выбран рисунок %1: %2")
                          .arg(drawing + 1)
                          .arg(drawingKindText(document.drawings[static_cast<std::size_t>(drawing)]
                                                   .kind)));
}

void MxlEditCanvas::insertDrawing(v8::mxl::DrawingKind kind, const QString& text,
                                  bool autoSize) {
    if (!layout_.valid()) {
        return;
    }
    // Границы — по выделению; у линии одиночная строка даёт горизонтальную
    // линию, а не диагональ (см. `drawingForRange`).
    v8::mxl::Drawing drawing = v8::mxl::drawingForRange(
        kind, {selection_.top, selection_.left}, {selection_.bottom, selection_.right});
    drawing.text = fromQString(text);
    drawing.autoSize = autoSize;
    insertDrawing(drawing);
}

void MxlEditCanvas::insertDrawing(const v8::mxl::Drawing& drawing) {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    // Рисунки — не строки: снимок отмены берёт общие списки, а строки не трогает.
    if (!runEditHere(QStringLiteral("Добавить рисунок"), 0, -1,
                     [drawing](v8::mxl::EditSession& session, std::u16string* error) {
                         return session.addDrawing(drawing, error);
                     })) {
        return;
    }
    selectedDrawing_ = static_cast<int>(host_->editDocument().drawings.size()) - 1;
    viewport()->update();
}

void MxlEditCanvas::insertPicture(const QByteArray& pictureData, int pictureSize,
                                  const QString& sourceName) {
    if (host_ == nullptr || !layout_.valid() || pictureData.isEmpty()) {
        return;
    }
    std::vector<std::uint8_t> bytes(pictureData.begin(), pictureData.end());
    const v8::mxl::CellAddress from{selection_.top, selection_.left};
    const v8::mxl::CellAddress to{selection_.bottom, selection_.right};
    if (!runEditHere(
            QStringLiteral("Вставить картинку"), 0, -1,
            [bytes = std::move(bytes), pictureSize, from, to](v8::mxl::EditSession& session,
                                                              std::u16string* error) {
                const int index = session.addPicture(bytes, error);
                if (index <= 0) {
                    return false;
                }
                v8::mxl::Drawing drawing = v8::mxl::drawingForRange(
                    v8::mxl::DrawingKind::Picture, from, to);
                drawing.picture = index;
                drawing.pictureSize = pictureSize;
                return session.addDrawing(drawing, error);
            })) {
        return;
    }
    selectedDrawing_ = static_cast<int>(host_->editDocument().drawings.size()) - 1;
    viewport()->update();
    host_->editStatus(QStringLiteral("Вставлена картинка %1").arg(sourceName));
}

void MxlEditCanvas::removeSelectedDrawing() {
    if (host_ == nullptr || selectedDrawing_ < 0) {
        return;
    }
    const int index = selectedDrawing_;
    if (!runEditHere(QStringLiteral("Удалить рисунок"), 0, -1,
                     [index](v8::mxl::EditSession& session, std::u16string* error) {
                         return session.removeDrawing(index, error);
                     })) {
        return;
    }
    selectedDrawing_ = -1;
    viewport()->update();
}

// --- разрывы страниц и группировки -----------------------------------------

void MxlEditCanvas::togglePageBreak() {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const int row = selection_.top;
    const v8::mxl::Document& document = host_->editDocument();
    const bool present =
        std::any_of(document.rowBreaks.begin(), document.rowBreaks.end(),
                    [row](const v8::mxl::PageBreak& pageBreak) {
                        return pageBreak.position == row;
                    });
    const bool ok = present
                        ? runEditHere(QStringLiteral("Снять разрыв страницы"), row, row,
                                      [row](v8::mxl::EditSession& session, std::u16string* error) {
                                          return session.removeRowBreak(row, error);
                                      })
                        : runEditHere(QStringLiteral("Разрыв страницы"), row, row,
                                      [row](v8::mxl::EditSession& session, std::u16string* error) {
                                          return session.addRowBreak(row, error);
                                      });
    if (ok) {
        host_->editStatus(present ? QStringLiteral("Разрыв страницы снят")
                                  : QStringLiteral("Разрыв страницы поставлен перед строкой %1")
                                        .arg(row + 1));
    }
}

void MxlEditCanvas::groupSelectedRows() {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const int top = selection_.top;
    const int bottom = selection_.bottom;
    if (bottom <= top) {
        host_->editStatus(QStringLiteral("Для группировки нужно выделить больше одной строки"));
        return;
    }
    if (!runEditHere(QStringLiteral("Сгруппировать строки"), top, bottom,
                     [top, bottom](v8::mxl::EditSession& session, std::u16string* error) {
                         return session.addRowGrouping(top, bottom, std::u16string(), true,
                                                       error);
                     })) {
        return;
    }
    host_->editStatus(QStringLiteral("Строки %1:%2 сгруппированы").arg(top + 1).arg(bottom + 1));
}

void MxlEditCanvas::ungroupSelectedRows() {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const int top = selection_.top;
    const int bottom = selection_.bottom;
    const v8::mxl::Document& document = host_->editDocument();
    std::vector<int> indexes;
    for (std::size_t i = 0; i < document.rowGroupings.size(); ++i) {
        const v8::mxl::Grouping& grouping = document.rowGroupings[i];
        if (grouping.begin <= bottom && top <= grouping.end) {
            indexes.push_back(static_cast<int>(i));
        }
    }
    if (indexes.empty()) {
        host_->editStatus(QStringLiteral("На выделенных строках группировок нет"));
        return;
    }
    const bool ok = runEditHere(
        QStringLiteral("Снять группировку строк"), top, v8::mxl::kToEndOfDocument,
        [indexes](v8::mxl::EditSession& session, std::u16string* error) {
            // Удаляем с конца: индексы остаются прежними.
            for (auto it = indexes.rbegin(); it != indexes.rend(); ++it) {
                if (!session.removeRowGrouping(*it, error)) {
                    return false;
                }
            }
            return true;
        });
    if (ok) {
        host_->editStatus(QStringLiteral("Группировки сняты"));
    }
}

void MxlEditCanvas::toggleGroupingExpanded(int index) {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const v8::mxl::Document& document = host_->editDocument();
    if (index < 0 || index >= static_cast<int>(document.rowGroupings.size())) {
        return;
    }
    const bool expanded = document.rowGroupings[static_cast<std::size_t>(index)].expanded;
    const bool ok = runEditHere(
        expanded ? QStringLiteral("Свернуть группировку") : QStringLiteral("Развернуть группировку"),
        document.rowGroupings[static_cast<std::size_t>(index)].begin, v8::mxl::kToEndOfDocument,
        [index, expanded](v8::mxl::EditSession& session, std::u16string* error) {
            return session.setRowGroupingExpanded(index, !expanded, error);
        });
    if (ok) {
        host_->editStatus(expanded ? QStringLiteral("Группировка свёрнута")
                                   : QStringLiteral("Группировка развёрнута"));
    }
}

QRectF MxlEditCanvas::groupingToggleRect(int index) const {
    if (host_ == nullptr || !layout_.valid()) {
        return QRectF();
    }
    const v8::mxl::Document& document = host_->editDocument();
    if (index < 0 || index >= static_cast<int>(document.rowGroupings.size())) {
        return QRectF();
    }
    const v8::mxl::Grouping& grouping = document.rowGroupings[static_cast<std::size_t>(index)];
    const double height = layout_.rowHeight(grouping.begin) * zoom_;
    if (height <= 0.0) {
        return QRectF(); // заголовок скрыт свёрнутой внешней группировкой
    }
    const double top = kColumnHeaderHeight + layout_.rowTop(grouping.begin) * zoom_ -
                       verticalScrollBar()->value();
    const double size = 9.0;
    const double right = kRowHeaderWidth - 4.0 - std::min(grouping.level, 4) * (size + 1.0);
    return QRectF(right - size, top + (height - size) / 2.0, size, size);
}

int MxlEditCanvas::groupingAtPoint(const QPoint& point) const {
    if (host_ == nullptr) {
        return -1;
    }
    const int count = static_cast<int>(host_->editDocument().rowGroupings.size());
    // С конца: вложенные метки лежат левее и рисуются поверх внешних.
    for (int index = count - 1; index >= 0; --index) {
        const QRectF rect = groupingToggleRect(index);
        if (!rect.isEmpty() && rect.adjusted(-1, -1, 1, 1).contains(point)) {
            return index;
        }
    }
    return -1;
}

void MxlEditCanvas::groupSelectedColumns() {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const int left = selection_.left;
    const int right = selection_.right;
    if (right <= left) {
        host_->editStatus(QStringLiteral("Для группировки нужно выделить больше одной колонки"));
        return;
    }
    if (!runEditHere(QStringLiteral("Сгруппировать колонки"), 0, 0,
                     [left, right](v8::mxl::EditSession& session, std::u16string* error) {
                         return session.addColumnGrouping(left, right, std::u16string(), true,
                                                          error);
                     })) {
        return;
    }
    host_->editStatus(
        QStringLiteral("Колонки %1:%2 сгруппированы").arg(left + 1).arg(right + 1));
}

void MxlEditCanvas::ungroupSelectedColumns() {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const int left = selection_.left;
    const int right = selection_.right;
    const v8::mxl::Document& document = host_->editDocument();
    std::vector<int> indexes;
    for (std::size_t i = 0; i < document.columnGroupings.size(); ++i) {
        const v8::mxl::Grouping& grouping = document.columnGroupings[i];
        if (grouping.begin <= right && left <= grouping.end) {
            indexes.push_back(static_cast<int>(i));
        }
    }
    if (indexes.empty()) {
        host_->editStatus(QStringLiteral("На выделенных колонках группировок нет"));
        return;
    }
    const bool ok = runEditHere(
        QStringLiteral("Снять группировку колонок"), 0, 0,
        [indexes](v8::mxl::EditSession& session, std::u16string* error) {
            for (auto it = indexes.rbegin(); it != indexes.rend(); ++it) {
                if (!session.removeColumnGrouping(*it, error)) {
                    return false;
                }
            }
            return true;
        });
    if (ok) {
        host_->editStatus(QStringLiteral("Группировки колонок сняты"));
    }
}

void MxlEditCanvas::toggleColumnGroupingExpanded(int index) {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const v8::mxl::Document& document = host_->editDocument();
    if (index < 0 || index >= static_cast<int>(document.columnGroupings.size())) {
        return;
    }
    const bool expanded = document.columnGroupings[static_cast<std::size_t>(index)].expanded;
    const bool ok = runEditHere(
        expanded ? QStringLiteral("Свернуть группировку колонок")
                 : QStringLiteral("Развернуть группировку колонок"),
        0, 0,
        [index, expanded](v8::mxl::EditSession& session, std::u16string* error) {
            return session.setColumnGroupingExpanded(index, !expanded, error);
        });
    if (ok) {
        host_->editStatus(expanded ? QStringLiteral("Группировка колонок свёрнута")
                                   : QStringLiteral("Группировка колонок развёрнута"));
    }
}

QRectF MxlEditCanvas::columnGroupingToggleRect(int index) const {
    if (host_ == nullptr || !layout_.valid()) {
        return QRectF();
    }
    const v8::mxl::Document& document = host_->editDocument();
    if (index < 0 || index >= static_cast<int>(document.columnGroupings.size())) {
        return QRectF();
    }
    const v8::mxl::Grouping& grouping =
        document.columnGroupings[static_cast<std::size_t>(index)];
    const double width = layout_.columnWidth(grouping.begin) * zoom_;
    if (width <= 0.0) {
        return QRectF(); // колонка скрыта свёрнутой внешней группировкой
    }
    const double left = kRowHeaderWidth + layout_.columnLeft(grouping.begin) * zoom_ -
                        horizontalScrollBar()->value();
    const double size = 9.0;
    const double top = 2.0 + std::min(grouping.level, 2) * (size + 1.0);
    return QRectF(left + 2.0 + std::min(grouping.level, 4) * (size + 1.0), top, size, size);
}

int MxlEditCanvas::columnGroupingAtPoint(const QPoint& point) const {
    if (host_ == nullptr) {
        return -1;
    }
    const int count = static_cast<int>(host_->editDocument().columnGroupings.size());
    for (int index = count - 1; index >= 0; --index) {
        const QRectF rect = columnGroupingToggleRect(index);
        if (!rect.isEmpty() && rect.adjusted(-1, -1, 1, 1).contains(point)) {
            return index;
        }
    }
    return -1;
}

void MxlEditCanvas::paintColumnGroupings(QPainter& painter) {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const v8::mxl::Document& document = host_->editDocument();
    if (document.columnGroupings.empty()) {
        return;
    }
    painter.save();
    QFont font = layout_.baseFont();
    font.setPixelSize(8);
    painter.setFont(font);
    const QColor line(96, 120, 168);
    const double scroll = horizontalScrollBar()->value();
    for (std::size_t i = 0; i < document.columnGroupings.size(); ++i) {
        const v8::mxl::Grouping& grouping = document.columnGroupings[i];
        const QRectF toggle = columnGroupingToggleRect(static_cast<int>(i));
        if (toggle.isEmpty()) {
            continue;
        }
        // Линия под заголовком показывает, какие колонки накрыты группировкой.
        const double x0 = kRowHeaderWidth + layout_.columnLeft(grouping.begin) * zoom_ - scroll;
        const double last = std::min(grouping.end, std::max(0, layout_.columnCount() - 1));
        const double x1 = kRowHeaderWidth +
                          (layout_.columnLeft(last) + layout_.columnWidth(last)) * zoom_ - scroll;
        painter.setPen(QPen(line, 1.0));
        painter.drawLine(QPointF(x0, kColumnHeaderHeight - 3.0),
                         QPointF(x1, kColumnHeaderHeight - 3.0));
        painter.setBrush(QColor(232, 238, 248));
        painter.drawRect(toggle);
        const QPointF center = toggle.center();
        painter.drawLine(QPointF(center.x() - 2.5, center.y()),
                         QPointF(center.x() + 2.5, center.y()));
        if (!grouping.expanded) {
            painter.drawLine(QPointF(center.x(), center.y() - 2.5),
                             QPointF(center.x(), center.y() + 2.5));
        }
    }
    painter.restore();
}

void MxlEditCanvas::paintPageBreaks(QPainter& painter) {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const v8::mxl::Document& document = host_->editDocument();
    if (document.rowBreaks.empty() && document.columnBreaks.empty()) {
        return;
    }
    painter.save();
    QPen pen(QColor(196, 96, 32));
    pen.setStyle(Qt::DashLine);
    pen.setWidthF(1.2 / zoom_);
    painter.setPen(pen);
    const double left = layout_.columnLeft(0);
    const double right = layout_.columnLeft(layout_.columnCount());
    const int lastRow = layout_.rowCount() - 1;
    const double top = layout_.rowTop(0);
    const double bottom =
        lastRow >= 0 ? layout_.rowTop(lastRow) + layout_.rowHeight(lastRow) : layout_.contentHeight();
    for (const v8::mxl::PageBreak& pageBreak : document.rowBreaks) {
        int row = std::clamp(pageBreak.position, 0, std::max(0, lastRow));
        double y = layout_.rowTop(row);
        if (pageBreak.position > lastRow) {
            y = bottom;
        }
        painter.drawLine(QPointF(left, y), QPointF(right, y));
    }
    for (const v8::mxl::PageBreak& pageBreak : document.columnBreaks) {
        int column = std::clamp(pageBreak.position, 0, std::max(0, layout_.columnCount() - 1));
        double x = layout_.columnLeft(column);
        if (pageBreak.position >= layout_.columnCount()) {
            x = layout_.columnLeft(layout_.columnCount());
        }
        painter.drawLine(QPointF(x, top), QPointF(x, bottom));
    }
    painter.restore();
}

void MxlEditCanvas::paintRowGroupings(QPainter& painter) {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const v8::mxl::Document& document = host_->editDocument();
    if (document.rowGroupings.empty()) {
        return;
    }
    painter.save();
    QFont font = layout_.baseFont();
    font.setPixelSize(8);
    painter.setFont(font);
    QColor line(96, 120, 168);
    for (std::size_t i = 0; i < document.rowGroupings.size(); ++i) {
        const v8::mxl::Grouping& grouping = document.rowGroupings[i];
        const QRectF toggle = groupingToggleRect(static_cast<int>(i));
        if (toggle.isEmpty()) {
            continue;
        }
        // Скобка уровня: вертикальная линия от заголовка группы до её конца.
        const double height = layout_.rowHeight(grouping.begin) * zoom_;
        const double top = kColumnHeaderHeight + layout_.rowTop(grouping.begin) * zoom_ -
                           verticalScrollBar()->value();
        double endY = top + height;
        const int lastVisible =
            std::min(grouping.end, std::max(0, layout_.rowCount() - 1));
        if (layout_.rowHeight(lastVisible) > 0.0) {
            endY = kColumnHeaderHeight + layout_.rowTop(lastVisible) * zoom_ +
                   layout_.rowHeight(lastVisible) * zoom_ - verticalScrollBar()->value();
        }
        painter.setPen(QPen(line, 1.0));
        painter.setBrush(QColor(232, 238, 248));
        painter.drawRect(toggle);
        painter.setPen(QPen(line, 1.0));
        const QPointF center = toggle.center();
        painter.drawLine(QPointF(center.x() - 2.5, center.y()),
                         QPointF(center.x() + 2.5, center.y()));
        if (!grouping.expanded) {
            painter.drawLine(QPointF(center.x(), center.y() - 2.5),
                             QPointF(center.x(), center.y() + 2.5));
        }
        painter.drawLine(QPointF(toggle.left() - 2.5, top + height / 2.0),
                         QPointF(toggle.left() - 2.5, endY));
    }
    painter.restore();
}

bool MxlEditCanvas::placementFromRect(const QRectF& rect, int* colStart, int* rowStart,
                                      int* offsetLeft, int* offsetTop, int* colEnd, int* rowEnd,
                                      int* offsetRight, int* offsetBottom) const {
    if (!layout_.valid() || rect.isEmpty() || layout_.columnCount() == 0 ||
        layout_.rowCount() == 0) {
        return false;
    }
    const int lastColumn = layout_.columnCount() - 1;
    const int lastRow = layout_.rowCount() - 1;
    // Пикселей в единице смещения рисунка (1/288 дюйма при 96 dpi).
    const double pixelsPerUnit = kInchUnits / kDpi;
    const int columnBegin = std::clamp(layout_.columnAt(rect.left()), 0, lastColumn);
    const int rowBegin = std::clamp(layout_.rowAt(rect.top()), 0, lastRow);
    *colStart = columnBegin;
    *rowStart = rowBegin;
    *offsetLeft = std::max(
        0, qRound((rect.left() - layout_.columnLeft(columnBegin)) * pixelsPerUnit));
    *offsetTop = std::max(0, qRound((rect.top() - layout_.rowTop(rowBegin)) * pixelsPerUnit));

    // Конец — точка в правом нижнем углу: клетка, в которой она лежит, и
    // смещение от её левой/верхней границы.  Точка ровно на границе значит
    // «конец в начале следующей клетки»: так покрытие целых клеток остаётся
    // целым, без смещения на полную ширину.
    int columnEnd = std::clamp(layout_.columnAt(rect.right()), 0, lastColumn);
    int endOffsetRight =
        std::max(0, qRound((rect.right() - layout_.columnLeft(columnEnd)) * pixelsPerUnit));
    if (endOffsetRight >= qRound(layout_.columnWidth(columnEnd) * pixelsPerUnit)) {
        if (columnEnd < layout_.columnCount()) {
            ++columnEnd;
        }
        endOffsetRight = 0;
    }
    int rowEndIndex = std::clamp(layout_.rowAt(rect.bottom()), 0, lastRow);
    int endOffsetBottom =
        std::max(0, qRound((rect.bottom() - layout_.rowTop(rowEndIndex)) * pixelsPerUnit));
    if (endOffsetBottom >= qRound(layout_.rowHeight(rowEndIndex) * pixelsPerUnit)) {
        if (rowEndIndex < layout_.rowCount()) {
            ++rowEndIndex;
        }
        endOffsetBottom = 0;
    }
    *colEnd = std::max(columnBegin, columnEnd);
    *rowEnd = std::max(rowBegin, rowEndIndex);
    *offsetRight = endOffsetRight;
    *offsetBottom = endOffsetBottom;
    return true;
}

void MxlEditCanvas::updateDrawingDrag(const QPointF& point) {
    if (host_ == nullptr || selectedDrawing_ < 0) {
        return;
    }
    const QPointF delta(point.x() - drawingDragStart_.x(), point.y() - drawingDragStart_.y());
    if (std::fabs(delta.x()) >= 2.0 || std::fabs(delta.y()) >= 2.0) {
        drawingDragged_ = true;
    }
    drawingDragRect_ = drawingStartRect_.translated(delta);
    viewport()->update();
}

void MxlEditCanvas::finishDrawingDrag() {
    if (host_ == nullptr || selectedDrawing_ < 0 || !drawingDragged_) {
        drawingDragged_ = false;
        return;
    }
    drawingDragged_ = false;
    const v8::mxl::Document& document = host_->editDocument();
    const int index = selectedDrawing_;
    if (index < 0 || index >= static_cast<int>(document.drawings.size())) {
        return;
    }
    const v8::mxl::Drawing& original = document.drawings[static_cast<std::size_t>(index)];
    v8::mxl::Drawing moved = original;
    const QPointF delta = drawingDragRect_.topLeft() - drawingStartRect_.topLeft();
    const double pixelsPerUnit = kInchUnits / kDpi;
    if (original.kind == v8::mxl::DrawingKind::Line) {
        // У линии двигаются оба конца: прямоугольник пересобрал бы её направление.
        QPointF begin;
        QPointF end;
        if (!layout_.drawingPoints(original, &begin, &end)) {
            return;
        }
        begin += delta;
        end += delta;
        moved.colStart = std::clamp(layout_.columnAt(begin.x()), 0, layout_.columnCount() - 1);
        moved.rowStart = std::clamp(layout_.rowAt(begin.y()), 0, layout_.rowCount() - 1);
        moved.colEnd = std::clamp(layout_.columnAt(end.x()), 0, layout_.columnCount() - 1);
        moved.rowEnd = std::clamp(layout_.rowAt(end.y()), 0, layout_.rowCount() - 1);
        moved.offsetLeft = std::max(
            0, qRound((begin.x() - layout_.columnLeft(moved.colStart)) * pixelsPerUnit));
        moved.offsetTop = std::max(
            0, qRound((begin.y() - layout_.rowTop(moved.rowStart)) * pixelsPerUnit));
        moved.offsetRight = std::max(
            0, qRound((end.x() - layout_.columnLeft(moved.colEnd)) * pixelsPerUnit));
        moved.offsetBottom = std::max(
            0, qRound((end.y() - layout_.rowTop(moved.rowEnd)) * pixelsPerUnit));
    } else {
        int colStart = 0;
        int rowStart = 0;
        int offsetLeft = 0;
        int offsetTop = 0;
        int colEnd = 0;
        int rowEnd = 0;
        int offsetRight = 0;
        int offsetBottom = 0;
        if (!placementFromRect(drawingDragRect_, &colStart, &rowStart, &offsetLeft, &offsetTop,
                               &colEnd, &rowEnd, &offsetRight, &offsetBottom)) {
            return;
        }
        moved.colStart = colStart;
        moved.rowStart = rowStart;
        moved.offsetLeft = offsetLeft;
        moved.offsetTop = offsetTop;
        moved.colEnd = colEnd;
        moved.rowEnd = rowEnd;
        moved.offsetRight = offsetRight;
        moved.offsetBottom = offsetBottom;
    }
    drawingDragRect_ = drawingStartRect_;
    runEditHere(QStringLiteral("Переместить рисунок"), 0, -1,
                [index, moved](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.setDrawing(index, moved, error);
                });
    viewport()->update();
}

void MxlEditCanvas::paintDrawingSelection(QPainter& painter) const {
    if (selectedDrawing_ < 0 || host_ == nullptr || !layout_.valid()) {
        return;
    }
    const v8::mxl::Document& document = host_->editDocument();
    if (selectedDrawing_ >= static_cast<int>(document.drawings.size())) {
        return;
    }
    const v8::mxl::Drawing& drawing = document.drawings[static_cast<std::size_t>(selectedDrawing_)];
    QRectF rect = drag_ == Drag::Drawing ? drawingDragRect_ : layout_.drawingRect(drawing);
    if (rect.isEmpty()) {
        return;
    }
    rect = rect.adjusted(-1.0, -1.0, 1.0, 1.0);
    painter.save();
    QPen pen(selectionBorder());
    pen.setWidthF(1.4);
    pen.setStyle(Qt::DashLine);
    painter.setPen(pen);
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(rect);
    // Уголки: видно, что объект выбран, даже если он тонкий (линия).
    const double size = 4.0;
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 255, 255));
    const QPointF corners[4] = {rect.topLeft(), rect.topRight(), rect.bottomLeft(),
                                rect.bottomRight()};
    for (const QPointF& corner : corners) {
        painter.drawRect(QRectF(corner.x() - size / 2.0, corner.y() - size / 2.0, size, size));
    }
    painter.restore();
}

// --- клавиатура -------------------------------------------------------------

void MxlEditCanvas::keyPressEvent(QKeyEvent* event) {
    if (!layout_.valid() || host_ == nullptr) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    const bool extend = (modifiers & Qt::ShiftModifier) != 0;
    const bool control = (modifiers & Qt::ControlModifier) != 0;
    switch (event->key()) {
    case Qt::Key_Left:
        moveActive(0, -1, extend);
        return;
    case Qt::Key_Right:
        moveActive(0, 1, extend);
        return;
    case Qt::Key_Up:
        moveActive(-1, 0, extend);
        return;
    case Qt::Key_Down:
        moveActive(1, 0, extend);
        return;
    case Qt::Key_Tab:
        moveActive(0, 1, false);
        return;
    case Qt::Key_Backtab:
        moveActive(0, -1, false);
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        moveActive(1, 0, false);
        return;
    case Qt::Key_F2:
        beginEdit(QString(), false);
        return;
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (selectedDrawing_ >= 0) {
            removeSelectedDrawing();
        } else {
            clearContent();
        }
        return;
    case Qt::Key_Home:
        if (control) {
            selectCell(0, 0);
        } else {
            moveActive(0, -activeColumn_, false);
        }
        return;
    case Qt::Key_End:
        if (control) {
            ensureLayoutSize();
            selectCell(std::max(0, layout_.documentRowCount() - 1),
                       std::max(0, layout_.documentColumnCount() - 1));
        } else {
            moveActive(0, std::max(0, layout_.documentColumnCount() - 1) - activeColumn_, false);
        }
        return;
    case Qt::Key_PageUp:
        moveActive(-std::max(1, viewport()->height() / 40), 0, extend);
        return;
    case Qt::Key_PageDown:
        moveActive(std::max(1, viewport()->height() / 40), 0, extend);
        return;
    case Qt::Key_A:
        if (control) {
            selectAll();
            return;
        }
        break;
    case Qt::Key_C:
        if (control) {
            copySelection();
            return;
        }
        break;
    case Qt::Key_X:
        if (control) {
            cutSelection();
            return;
        }
        break;
    case Qt::Key_V:
        if (control) {
            if ((modifiers & Qt::ShiftModifier) != 0) {
                pasteShift(true);
            } else if ((modifiers & Qt::AltModifier) != 0) {
                pasteShift(false);
            } else {
                paste();
            }
            return;
        }
        break;
    case Qt::Key_Z:
        if (control) {
            host_->undoRequested();
            return;
        }
        break;
    case Qt::Key_Y:
        if (control) {
            host_->redoRequested();
            return;
        }
        break;
    case Qt::Key_G:
        if (control) {
            host_->goToRequested();
            return;
        }
        break;
    case Qt::Key_Escape:
        return;
    default:
        break;
    }
    const QString text = event->text();
    if (!text.isEmpty() && text.at(0).isPrint() && !control && !(modifiers & Qt::AltModifier)) {
        // Печатный символ начинает правку ячейки с заменой содержимого — как в
        // табличном документе 1С.
        startEditingAt(activeRow_, activeColumn_, text, true);
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

bool MxlEditCanvas::eventFilter(QObject* watched, QEvent* event) {
    if (watched == editor_ && event != nullptr) {
        if (event->type() == QEvent::KeyPress) {
            auto* key = static_cast<QKeyEvent*>(event);
            if (key->key() == Qt::Key_Escape) {
                finishEditing();
                return true;
            }
            if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
                // Ctrl+Enter — перевод строки внутри ячейки, как в 1С.
                if ((key->modifiers() & Qt::ControlModifier) != 0) {
                    return false;
                }
                commitEditing(true, 1, 0);
                return true;
            }
            if (key->key() == Qt::Key_Tab || key->key() == Qt::Key_Backtab) {
                const bool backwards =
                    key->key() == Qt::Key_Backtab || (key->modifiers() & Qt::ShiftModifier) != 0;
                commitEditing(true, 0, backwards ? -1 : 1);
                return true;
            }
            return false;
        }
        if (event->type() == QEvent::FocusOut && editing_) {
            // Ушли на другую ячейку мышью или Tab-ом — ввод принимается.
            commitEditing(true, 0, 0);
            return false;
        }
    }
    return QAbstractScrollArea::eventFilter(watched, event);
}

void MxlEditCanvas::resizeEvent(QResizeEvent* event) {
    ensureLayoutSize();
    updateScrollBars();
    QAbstractScrollArea::resizeEvent(event);
}

void MxlEditCanvas::wheelEvent(QWheelEvent* event) {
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

// --- правка через вкладку ---------------------------------------------------

bool MxlEditCanvas::runEditHere(const QString& title, int firstRow, int lastRow,
                                const MxlEditHost::EditBody& body, bool reportStatus) {
    if (host_ == nullptr) {
        return false;
    }
    QString error;
    if (!host_->runEdit(title, firstRow, lastRow, body, &error)) {
        if (reportStatus) {
            host_->editStatus(error.isEmpty() ? QStringLiteral("Правка отклонена: ") + title
                                              : error);
        }
        return false;
    }
    host_->editApplied();
    return true;
}

v8::mxl::CellFormat MxlEditCanvas::activeFormat() const {
    v8::mxl::CellFormat format;
    if (host_ == nullptr) {
        return format;
    }
    const v8::mxl::Document& document = host_->editDocument();
    const v8::mxl::Cell* cell = document.cellAt(activeRow_, activeColumn_);
    const v8::mxl::CellFormat* source = cell != nullptr ? document.formatAt(cell->format) : nullptr;
    if (source == nullptr) {
        // У ячейки без своего формата действует формат строки.
        for (const v8::mxl::Row& row : document.rows) {
            if (row.index == activeRow_) {
                source = document.formatAt(row.format);
                break;
            }
        }
    }
    return source != nullptr ? *source : format;
}

int MxlEditCanvas::activeRowHeight() const {
    if (host_ == nullptr) {
        return -1;
    }
    const v8::mxl::Document& document = host_->editDocument();
    for (const v8::mxl::Row& row : document.rows) {
        if (row.index != activeRow_) {
            continue;
        }
        if (const v8::mxl::CellFormat* format = document.formatAt(row.format); format != nullptr) {
            return format->height;
        }
        return -1;
    }
    return -1;
}

int MxlEditCanvas::activeColumnWidth() const {
    if (host_ == nullptr) {
        return -1;
    }
    const v8::mxl::Document& document = host_->editDocument();
    for (const auto& entry : document.defaultGroup.columns) {
        if (entry.first != activeColumn_) {
            continue;
        }
        if (const v8::mxl::CellFormat* format = document.formatAt(entry.second);
            format != nullptr) {
            return format->width;
        }
        return -1;
    }
    return -1;
}

void MxlEditCanvas::clearContent() {
    const MxlSelection selection = selection_;
    runEditHere(QStringLiteral("Очистить"), selection.top, selection.bottom,
                [selection](v8::mxl::EditSession& session, std::u16string* error) {
                    // Delete очищает содержимое, но не оформление, как в 1С.
                    for (int row = selection.top; row <= selection.bottom; ++row) {
                        for (int column = selection.left; column <= selection.right; ++column) {
                            if (!session.setText({row, column}, u"", error)) {
                                return false;
                            }
                        }
                    }
                    return true;
                });
}

void MxlEditCanvas::clearFormat() {
    const MxlSelection selection = selection_;
    runEditHere(
        QStringLiteral("Очистить формат"), selection.top, selection.bottom,
        [selection](v8::mxl::EditSession& session, std::u16string* error) {
            for (int row = selection.top; row <= selection.bottom; ++row) {
                for (int column = selection.left; column <= selection.right; ++column) {
                    if (!session.setCellFormat({row, column}, v8::mxl::CellFormat{}, error)) {
                        return false;
                    }
                }
            }
            return true;
        });
}

void MxlEditCanvas::applyFormat(const v8::mxl::FormatPatch& patch, const QString& title) {
    if (!layout_.valid() || host_ == nullptr) {
        return;
    }
    const MxlSelection selection = selection_;
    // `applyFormat` создаёт строки и ячейки диапазона сам, поэтому правка
    // заходит и за пределы содержимого; снимок отмены — по строкам выделения.
    runEditHere(title, selection.top, selection.bottom,
                [selection, patch](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.applyFormat({selection.top, selection.left},
                                               {selection.bottom, selection.right}, patch, error);
                });
}

void MxlEditCanvas::setFill(v8::mxl::CellFill fill, const QString& text, const QString& details) {
    const int row = activeRow_;
    const int column = activeColumn_;
    runEditHere(
        QStringLiteral("Заполнение ячейки"), row, row,
        [row, column, fill, text, details](v8::mxl::EditSession& session, std::u16string* error) {
            if (!session.setFill({row, column}, fill, text.toStdU16String(), error)) {
                return false;
            }
            if (!details.isEmpty() &&
                !session.setDetails({row, column}, details.toStdU16String(), error)) {
                return false;
            }
            return true;
        });
}

void MxlEditCanvas::mergeCells() {
    if (selection_.single()) {
        if (host_ != nullptr) {
            host_->editStatus(QStringLiteral("Объединять нечего: выделена одна ячейка"));
        }
        return;
    }
    const MxlSelection selection = selection_;
    runEditHere(QStringLiteral("Объединить"), selection.top, selection.bottom,
                [selection](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.merge({selection.top, selection.left},
                                         {selection.bottom, selection.right}, error);
                });
}

void MxlEditCanvas::unmergeCells() {
    const int row = activeRow_;
    const int column = activeColumn_;
    runEditHere(QStringLiteral("Разъединить"), row, row,
                [row, column](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.unmerge({row, column}, error);
                });
}

void MxlEditCanvas::insertRows(bool before) {
    const int first = before ? selection_.top : selection_.top + 1;
    const int count = selection_.rows();
    runEditHere(before ? QStringLiteral("Вставить строки выше")
                       : QStringLiteral("Вставить строки ниже"),
                first, v8::mxl::kToEndOfDocument,
                [first, count](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.insertRows(first, count, error);
                });
    selectRange(selection_.left, first, selection_.right, first + count - 1);
}

void MxlEditCanvas::removeRows() {
    const int first = selection_.top;
    const int count = selection_.rows();
    runEditHere(QStringLiteral("Удалить строки"), first, v8::mxl::kToEndOfDocument,
                [first, count](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.removeRows(first, count, error);
                });
    selectCell(std::min(first, std::max(0, layout_.rowCount() - 1)), activeColumn_);
}

void MxlEditCanvas::insertColumns(bool before) {
    const int first = before ? selection_.left : selection_.left + 1;
    const int count = selection_.columns();
    runEditHere(before ? QStringLiteral("Вставить колонки левее")
                       : QStringLiteral("Вставить колонки правее"),
                0, v8::mxl::kToEndOfDocument,
                [first, count](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.insertColumns(first, count, error);
                });
    selectRange(first, selection_.top, first + count - 1, selection_.bottom);
}

void MxlEditCanvas::removeColumns() {
    const int first = selection_.left;
    const int count = selection_.columns();
    runEditHere(QStringLiteral("Удалить колонки"), 0, v8::mxl::kToEndOfDocument,
                [first, count](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.removeColumns(first, count, error);
                });
    selectCell(activeRow_, std::min(first, std::max(0, layout_.columnCount() - 1)));
}

void MxlEditCanvas::setRowHeight(int height) {
    const int row = activeRow_;
    runEditHere(QStringLiteral("Высота строки"), row, row,
                [row, height](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.setRowHeight(row, height, error);
                });
}

void MxlEditCanvas::setColumnWidth(int width) {
    const int column = activeColumn_;
    runEditHere(QStringLiteral("Ширина колонки"), 0, -1,
                [column, width](v8::mxl::EditSession& session, std::u16string* error) {
                    return session.setColumnWidth(column, width, error);
                });
}

// --- буфер обмена -----------------------------------------------------------

void MxlEditCanvas::copySelection() {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const v8::mxl::Document& document = host_->editDocument();
    const int firstRow = selection_.top;
    const int lastRow = selection_.bottom;
    const int firstColumn = selection_.left;
    const int lastColumn = selection_.right;
    QStringList lines;
    QStringList formats;
    for (int row = firstRow; row <= lastRow; ++row) {
        QStringList line;
        QStringList formatLine;
        for (int column = firstColumn; column <= lastColumn; ++column) {
            const v8::mxl::Cell* cell = document.cellAt(row, column);
            line << (cell != nullptr ? QString::fromStdU16String(cell->text) : QString());
            formatLine << QString::number(cell != nullptr ? cell->format : 0);
        }
        lines << line.join(QLatin1Char('\t'));
        formats << formatLine.join(QLatin1Char(','));
    }
    QMimeData* mime = new QMimeData();
    mime->setText(lines.join(QLatin1Char('\n')));
    // Внутри одного документа форматы общие, поэтому индексы можно переносить
    // как есть; отпечаток документа не даст применить их к другому макету.
    const QString payload = QString::number(reinterpret_cast<quintptr>(&document)) +
                            QLatin1Char('\n') + formats.join(QLatin1Char('\n')) +
                            QLatin1Char('\n') + lines.join(QLatin1Char('\n'));
    mime->setData(QLatin1String(kCellsMimeType), payload.toUtf8());
    QGuiApplication::clipboard()->setMimeData(mime);
    if (host_ != nullptr) {
        host_->editStatus(QStringLiteral("Скопировано: ") + selectionText());
    }
}

void MxlEditCanvas::cutSelection() {
    copySelection();
    clearContent();
}

void MxlEditCanvas::paste() {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime == nullptr) {
        return;
    }
    QStringList formatLines;
    bool sameDocument = false;
    if (mime->hasFormat(QLatin1String(kCellsMimeType))) {
        const QString payload = QString::fromUtf8(mime->data(QLatin1String(kCellsMimeType)));
        const QStringList blocks = payload.split(QLatin1Char('\n'));
        if (blocks.size() >= 2 &&
            blocks.at(0) == QString::number(reinterpret_cast<quintptr>(&host_->editDocument()))) {
            sameDocument = true;
            const int rows = static_cast<int>(blocks.size()) - 2;
            for (int index = 0; index < rows; ++index) {
                formatLines << blocks.at(1 + index);
            }
        }
    }
    const QString text = mime->hasText() ? mime->text() : QString();
    QStringList lines = text.split(QLatin1Char('\n'));
    while (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast();
    }
    if (lines.isEmpty()) {
        return;
    }
    std::vector<QStringList> cells;
    cells.reserve(static_cast<std::size_t>(lines.size()));
    for (const QString& line : lines) {
        cells.push_back(line.split(QLatin1Char('\t')));
    }
    std::vector<std::vector<int>> formats;
    if (sameDocument) {
        formats.reserve(formatLines.size());
        for (const QString& line : formatLines) {
            std::vector<int> indices;
            for (const QString& item : line.split(QLatin1Char(','))) {
                indices.push_back(item.toInt());
            }
            formats.push_back(std::move(indices));
        }
    }
    const int firstRow = activeRow_;
    const int firstColumn = activeColumn_;
    const int lastRow = firstRow + static_cast<int>(cells.size()) - 1;
    int widest = 0;
    for (const QStringList& line : cells) {
        widest = std::max(widest, static_cast<int>(line.size()));
    }
    const int lastColumn = firstColumn + widest - 1;
    if (lastRow >= 1000000 || lastColumn >= kMaxGridColumns) {
        host_->editStatus(QStringLiteral("Вставка выходит за границы листа"));
        return;
    }
    runEditHere(QStringLiteral("Вставить"), firstRow, lastRow,
                [cells, formats, firstRow, firstColumn](v8::mxl::EditSession& session,
                                                        std::u16string* error) {
                    const v8::mxl::Document& document = session.document();
                    const int rows = static_cast<int>(cells.size());
                    for (int rowIndex = 0; rowIndex < rows; ++rowIndex) {
                        const QStringList& line = cells[static_cast<std::size_t>(rowIndex)];
                        for (int columnIndex = 0; columnIndex < line.size(); ++columnIndex) {
                            const int row = firstRow + rowIndex;
                            const int column = firstColumn + columnIndex;
                            const std::u16string value = line.at(columnIndex).toStdU16String();
                            const bool hasFormat =
                                rowIndex < static_cast<int>(formats.size()) &&
                                columnIndex <
                                    static_cast<int>(
                                        formats[static_cast<std::size_t>(rowIndex)].size());
                            if (!session.setText({row, column}, value, error)) {
                                return false;
                            }
                            if (!hasFormat) {
                                continue;
                            }
                            const int index = formats[static_cast<std::size_t>(rowIndex)]
                                                     [static_cast<std::size_t>(columnIndex)];
                            if (index > 0) {
                                if (const v8::mxl::CellFormat* format = document.formatAt(index);
                                    format != nullptr &&
                                    !session.setCellFormat({row, column}, *format, error)) {
                                    return false;
                                }
                            }
                        }
                    }
                    return true;
                });
    selectRange(firstColumn, firstRow, firstColumn + widest - 1, lastRow);
}

void MxlEditCanvas::pasteShift(bool down) {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const QMimeData* mime = QGuiApplication::clipboard()->mimeData();
    if (mime == nullptr || !mime->hasText()) {
        return;
    }
    QStringList lines = mime->text().split(QLatin1Char('\n'));
    while (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast();
    }
    if (lines.isEmpty()) {
        return;
    }
    std::vector<QStringList> cells;
    int widest = 0;
    for (const QString& line : lines) {
        QStringList parts = line.split(QLatin1Char('\t'));
        widest = std::max(widest, static_cast<int>(parts.size()));
        cells.push_back(std::move(parts));
    }
    const int firstRow = activeRow_;
    const int firstColumn = activeColumn_;
    const int height = static_cast<int>(cells.size());
    const int width = widest;
    if (firstRow + height >= 1000000 || firstColumn + width >= kMaxGridColumns) {
        host_->editStatus(QStringLiteral("Вставка со сдвигом выходит за границы листа"));
        return;
    }
    runEditHere(
        QStringLiteral("Вставить со сдвигом"), firstRow, v8::mxl::kToEndOfDocument,
        [cells, firstRow, firstColumn, height, width, down](v8::mxl::EditSession& session,
                                                            std::u16string* error) {
            const v8::mxl::Document copy = session.document();
            // Сдвиг вправо: ячейки целевых строк правее колонки вставки
            // переезжают на ширину блока.  Сдвиг вниз: ячейки колонок
            // блока в строках ниже — на высоту блока.
            const int lastRow = std::max(copy.maxRowIndex(), firstRow + height);
            const int lastColumn = std::max(copy.maxColumn(), firstColumn + width);
            std::vector<std::pair<v8::mxl::CellAddress, v8::mxl::Cell>> moved;
            for (const v8::mxl::Row& row : copy.rows) {
                for (const auto& cell : row.cells) {
                    if (down) {
                        if (cell.first < firstColumn || cell.first > firstColumn + width - 1) {
                            continue;
                        }
                        if (row.index < firstRow) {
                            continue;
                        }
                        moved.push_back({{row.index + height, cell.first}, cell.second});
                    } else {
                        if (row.index < firstRow || row.index > firstRow + height - 1) {
                            continue;
                        }
                        if (cell.first < firstColumn) {
                            continue;
                        }
                        moved.push_back({{row.index, cell.first + width}, cell.second});
                    }
                }
            }
            if (!session.clearRange({firstRow, firstColumn}, {lastRow, lastColumn}, error)) {
                return false;
            }
            for (const auto& entry : moved) {
                const v8::mxl::Cell& cell = entry.second;
                if (cell.fill == v8::mxl::CellFill::Parameter) {
                    if (!session.setFill(entry.first, cell.fill, cell.text, error)) {
                        return false;
                    }
                } else if (!session.setFill(entry.first, cell.fill, cell.text, error)) {
                    return false;
                }
                if (cell.format > 0) {
                    const v8::mxl::CellFormat* format = copy.formatAt(cell.format);
                    if (format != nullptr && !session.setCellFormat(entry.first, *format, error)) {
                        return false;
                    }
                }
            }
            for (int rowIndex = 0; rowIndex < height; ++rowIndex) {
                const QStringList& line = cells[static_cast<std::size_t>(rowIndex)];
                for (int columnIndex = 0; columnIndex < line.size(); ++columnIndex) {
                    const v8::mxl::CellAddress at{firstRow + rowIndex, firstColumn + columnIndex};
                    if (!session.setText(at, line.at(columnIndex).toStdU16String(), error)) {
                        return false;
                    }
                }
            }
            return true;
        });
    if (down) {
        selectRange(firstColumn, firstRow, firstColumn + width - 1, firstRow + height - 1);
    } else {
        selectRange(firstColumn, firstRow, firstColumn + width - 1, firstRow + height - 1);
    }
}

// --- автозаполнение ---------------------------------------------------------

void MxlEditCanvas::beginFill(const QPoint& position) {
    Q_UNUSED(position);
    filling_ = true;
    drag_ = Drag::Fill;
    fillSource_ = selection_;
    fillTarget_ = selection_;
    viewport()->update();
}

void MxlEditCanvas::updateFill(const QPoint& position) {
    if (host_ == nullptr) {
        return;
    }
    int row = 0;
    int column = 0;
    if (!layout_.hitTest(toDocument(QPointF(position)), &row, &column)) {
        return;
    }
    MxlSelection target = fillSource_;
    if (row > fillSource_.bottom) {
        target.bottom = row;
        target.left = fillSource_.left;
        target.right = fillSource_.right;
        target.top = fillSource_.top;
    } else if (row < fillSource_.top) {
        target.top = row;
        target.left = fillSource_.left;
        target.right = fillSource_.right;
    } else if (column > fillSource_.right) {
        target.right = column;
        target.top = fillSource_.top;
        target.bottom = fillSource_.bottom;
    } else if (column < fillSource_.left) {
        target.left = column;
        target.top = fillSource_.top;
        target.bottom = fillSource_.bottom;
    }
    fillTarget_ = target;
    viewport()->update();
}

void MxlEditCanvas::applyFill() {
    if (host_ == nullptr || !layout_.valid()) {
        return;
    }
    const MxlSelection source = fillSource_;
    const MxlSelection target = fillTarget_;
    if (target.top == source.top && target.bottom == source.bottom && target.left == source.left &&
        target.right == source.right) {
        return;
    }
    runEditHere(
        QStringLiteral("Автозаполнение"), target.top, target.bottom,
        [source, target](v8::mxl::EditSession& session, std::u16string* error) {
            const v8::mxl::Document copy = session.document();
            const int sourceRows = source.rows();
            const int sourceColumns = source.columns();
            const bool vertical = target.bottom > source.bottom || target.top < source.top;
            const bool horizontal = target.right > source.right || target.left < source.left;
            // Числовой ряд: у одиночной колонки (строки) все значения —
            // числа, и продолжение считается арифметической прогрессией.
            std::optional<double> first;
            std::optional<double> step;
            if (vertical && sourceColumns == 1) {
                std::vector<double> values;
                bool numeric = true;
                for (int row = source.top; row <= source.bottom; ++row) {
                    const v8::mxl::Cell* cell = copy.cellAt(row, source.left);
                    const std::optional<double> value = numberFromText(
                        cell != nullptr ? QString::fromStdU16String(cell->text) : QString());
                    if (!value.has_value()) {
                        numeric = false;
                        break;
                    }
                    values.push_back(*value);
                }
                if (numeric && !values.empty()) {
                    first = values.front();
                    step = values.size() > 1 ? (values.back() - values.front()) /
                                                   static_cast<double>(values.size() - 1)
                                             : 1.0;
                }
            }
            if (horizontal && sourceRows == 1 && !first.has_value()) {
                std::vector<double> values;
                bool numeric = true;
                for (int column = source.left; column <= source.right; ++column) {
                    const v8::mxl::Cell* cell = copy.cellAt(source.top, column);
                    const std::optional<double> value = numberFromText(
                        cell != nullptr ? QString::fromStdU16String(cell->text) : QString());
                    if (!value.has_value()) {
                        numeric = false;
                        break;
                    }
                    values.push_back(*value);
                }
                if (numeric && !values.empty()) {
                    first = values.front();
                    step = values.size() > 1 ? (values.back() - values.front()) /
                                                   static_cast<double>(values.size() - 1)
                                             : 1.0;
                }
            }
            for (int row = target.top; row <= target.bottom; ++row) {
                for (int column = target.left; column <= target.right; ++column) {
                    if (row >= source.top && row <= source.bottom && column >= source.left &&
                        column <= source.right) {
                        continue;
                    }
                    const int sourceRow =
                        source.top + ((row - source.top) % sourceRows + sourceRows) % sourceRows;
                    const int sourceColumn =
                        source.left +
                        ((column - source.left) % sourceColumns + sourceColumns) % sourceColumns;
                    const v8::mxl::Cell* cell = copy.cellAt(sourceRow, sourceColumn);
                    QString text =
                        cell != nullptr ? QString::fromStdU16String(cell->text) : QString();
                    if (first.has_value() && step.has_value()) {
                        if (vertical && sourceColumns == 1) {
                            text = numberToText(*first + *step * (row - source.top));
                        } else if (horizontal && sourceRows == 1) {
                            text = numberToText(*first + *step * (column - source.left));
                        }
                    }
                    if (!session.setText({row, column}, text.toStdU16String(), error)) {
                        return false;
                    }
                    if (cell != nullptr && cell->format > 0) {
                        if (const v8::mxl::CellFormat* format = copy.formatAt(cell->format);
                            format != nullptr &&
                            !session.setCellFormat({row, column}, *format, error)) {
                            return false;
                        }
                    }
                }
            }
            return true;
        });
    selectRange(target.left, target.top, target.right, target.bottom);
}

QString MxlEditCanvas::layoutDump() const {
    QStringList lines;
    if (!layout_.valid()) {
        return lines.join(QLatin1Char('\n'));
    }
    lines << QStringLiteral("layout\t%1\t%2\t%3\t%4")
                 .arg(layout_.rowCount())
                 .arg(layout_.columnCount())
                 .arg(layout_.contentWidth(), 0, 'f', 2)
                 .arg(layout_.contentHeight(), 0, 'f', 2);
    const v8::mxl::Document& document = *layout_.document();
    for (const v8::mxl::Row& row : document.rows) {
        for (const auto& cell : row.cells) {
            const QRectF rect = layout_.cellRect(row.index, cell.first);
            lines << QStringLiteral("cell\t%1\t%2\t%3\t%4\t%5")
                         .arg(cellName(row.index, cell.first))
                         .arg(rect.x(), 0, 'f', 2)
                         .arg(rect.y(), 0, 'f', 2)
                         .arg(rect.width(), 0, 'f', 2)
                         .arg(rect.height(), 0, 'f', 2);
        }
    }
    for (const v8::mxl::Merge& merge : document.merges) {
        lines << QStringLiteral("merge\t%1\t%2")
                     .arg(cellName(merge.top, merge.left), cellName(merge.bottom, merge.right));
    }
    return lines.join(QLatin1Char('\n'));
}

} // namespace v8::mxledit
