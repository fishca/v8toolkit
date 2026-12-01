#include "metadata_tree.h"

#include <QAbstractItemModel>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>

#include "fluent.h"

namespace v8::shell {

namespace {

/// Полуразмеры шеврона: 7 × 10 логических пикселей при строке 32 px — заметно,
/// но не спорит с иконкой объекта.
constexpr qreal kHalfWidth = 3.5;
constexpr qreal kHalfHeight = 5.0;

/// Свёрнутый узел — шеврон вправо, раскрытый — вниз.  Толщина 1,5 и круглые
/// концы: на 96 dpi обычная линия в 1 px выглядит обрывком.
void paintChevron(QPainter* painter, const QRect& cell, bool expanded) {
    const QPointF center = QRectF(cell).center();

    QPainterPath path;
    if (expanded) {
        path.moveTo(center.x() - kHalfWidth, center.y() - kHalfHeight / 2.0);
        path.lineTo(center.x(), center.y() + kHalfHeight / 2.0);
        path.lineTo(center.x() + kHalfWidth, center.y() - kHalfHeight / 2.0);
    } else {
        path.moveTo(center.x() - kHalfWidth / 2.0, center.y() - kHalfHeight);
        path.lineTo(center.x() + kHalfWidth / 2.0, center.y());
        path.lineTo(center.x() - kHalfWidth / 2.0, center.y() + kHalfHeight);
    }

    painter->setPen(QPen(tokens().secondary, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter->drawPath(path);
}

} // namespace

MetadataTree::MetadataTree(QWidget* parent) : QTreeWidget(parent) {}

void MetadataTree::paintEvent(QPaintEvent* event) {
    QTreeWidget::paintEvent(event);

    const QAbstractItemModel* itemModel = model();
    if (itemModel == nullptr || itemModel->rowCount() == 0) {
        return;
    }

    const QRect visibleArea = viewport()->rect();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setBrush(Qt::NoBrush);

    // Обход идёт по строкам, попавшим в видимую часть, а не по всему дереву:
    // индекс строки берётся по точке, дальше шаг — высота самой строки.  Так
    // скрытые фильтром узлы не рвут обход, как это делает indexBelow.
    int y = visibleArea.top();
    while (y <= visibleArea.bottom()) {
        const QModelIndex index = indexAt(QPoint(visibleArea.right() - 1, y));
        if (!index.isValid()) {
            break;
        }
        const QRect row = visualRect(index);
        if (row.height() <= 0) {
            break;
        }
        if (itemModel->rowCount(index) > 0) {
            // Ячейка штатного раскрывателя — полоса отступа слева от иконки.
            // Клик по ней Qt обрабатывает сам: раскладка та же, что у visualRect.
            const QRect cell(row.left() - indentation(), row.top(), indentation(), row.height());
            if (cell.left() >= 0 && cell.width() > 0) {
                paintChevron(&painter, cell, isExpanded(index));
            }
        }
        y = row.bottom() + 1;
    }
}

} // namespace v8::shell
