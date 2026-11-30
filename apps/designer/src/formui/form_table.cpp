#include "form_table.h"

#include "form_style.h"

#include <QAbstractItemView>
#include <QFontMetrics>
#include <QPainter>
#include <QStyle>

#include <algorithm>

namespace v8::formui {

TableHeader::TableHeader(Qt::Orientation orientation, QWidget* parent)
    : QHeaderView(orientation, parent) {
    setFont(style::font(style::kFontPixels, true));
    setSectionsClickable(false);
    setHighlightSections(false);
}

void TableHeader::paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const {
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->fillRect(rect, style::kTableHeader);

    // Плоская шапка: одна нижняя линия вместо светлых 3D-кантов.
    painter->setPen(style::kTableGrid);
    painter->drawLine(rect.left(), rect.bottom(), rect.right(), rect.bottom());
    if (count() > 1 && logicalIndex < count() - 1) {
        painter->drawLine(rect.right(), rect.top(), rect.right(), rect.bottom());
    }

    const QString title =
        model() != nullptr
            ? model()->headerData(logicalIndex, orientation(), Qt::DisplayRole).toString()
            : QString();
    painter->setPen(style::kHeading);
    painter->setFont(font());
    const QString label =
        QFontMetrics(font()).elidedText(title, Qt::ElideRight, std::max(10, rect.width() - 10));
    painter->drawText(rect.adjusted(6, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter, label);
    painter->restore();
}

TableItemDelegate::TableItemDelegate(QObject* parent) : QStyledItemDelegate(parent) {}

void TableItemDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option,
                              const QModelIndex& index) const {
    QStyleOptionViewItem item = option;
    initStyleOption(&item, index);
    if (item.rect.isEmpty()) {
        return;
    }

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    const bool selected = item.state & QStyle::State_Selected;
    QColor background = style::kFieldBackground;
    if (selected) {
        background = style::kSelected;
    } else if (index.row() % 2 == 1) {
        background = style::kTableAlternate;
    }
    painter->fillRect(item.rect, background);
    if (selected && index.column() == 0) {
        // Акцентная полоса выбранной строки — как в списках WinUI.  Только
        // в первой колонке: делегат вызывается на каждую ячейку, иначе
        // полоса повторялась бы между всеми столбцами.
        painter->fillRect(QRect(item.rect.left(), item.rect.top(), 3, item.rect.height()),
                          style::kFocus);
    }

    painter->setPen(style::kTableGrid);
    painter->drawLine(item.rect.bottomLeft(), item.rect.bottomRight());

    painter->setPen(style::kText);
    painter->setFont(item.font);
    const QFontMetrics metrics(item.font);
    const QString text =
        metrics.elidedText(item.text, Qt::ElideRight, std::max(10, item.rect.width() - 8));
    Qt::Alignment alignment = item.displayAlignment;
    if (!alignment) {
        alignment = Qt::AlignLeft | Qt::AlignVCenter;
    }
    painter->drawText(item.rect.adjusted(4, 0, -4, 0), alignment, text);
    painter->restore();
}

QSize TableItemDelegate::sizeHint(const QStyleOptionViewItem& option,
                                  const QModelIndex& index) const {
    QSize size = QStyledItemDelegate::sizeHint(option, index);
    size.setHeight(style::kTableRowHeight);
    return size;
}

Table::Table(QWidget* parent) : QTableWidget(parent) {
    setFont(style::font());

    QPalette colors = palette();
    colors.setColor(QPalette::Base, style::kFieldBackground);
    colors.setColor(QPalette::Text, style::kText);
    colors.setColor(QPalette::Highlight, style::kSelected);
    colors.setColor(QPalette::HighlightedText, style::kText);
    setPalette(colors);

    setFrameShape(QFrame::NoFrame);
    setShowGrid(false);
    setAlternatingRowColors(false);
    setWordWrap(false);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);

    setHorizontalHeader(new TableHeader(Qt::Horizontal, this));
    horizontalHeader()->setFixedHeight(style::kTableHeaderHeight);
    horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    verticalHeader()->hide();
    verticalHeader()->setDefaultSectionSize(style::kTableRowHeight);

    setItemDelegate(new TableItemDelegate(this));
    setStyleSheet(QStringLiteral("QTableWidget { border: 1px solid %1;"
                                 " border-radius: 4px; background: %2; }")
                      .arg(style::kTableBorder.name(), style::kFieldBackground.name()));
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMinimumHeight(style::kTableHeaderHeight + style::kTableRowHeight + 2);
}

QSize Table::sizeHint() const {
    const int rows = rowCount() > 0 ? rowCount() : 3;
    return QSize(420, style::kTableHeaderHeight + rows * style::kTableRowHeight + 2);
}

} // namespace v8::formui
