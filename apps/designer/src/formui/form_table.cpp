#include "form_table.h"

#include "form_style.h"

#include <QAbstractItemView>
#include <QFontMetrics>
#include <QPainter>
#include <QPaintEvent>
#include <QResizeEvent>
#include <QStyle>

#include <algorithm>

namespace v8::formui {

namespace {

int deepestGroup(const std::vector<ColumnGroupSpan>& groups) {
    int depth = -1;
    for (const ColumnGroupSpan& group : groups) {
        depth = std::max(depth, group.depth);
    }
    return depth;
}

} // namespace

TableHeader::TableHeader(Qt::Orientation orientation, QWidget* parent)
    : QHeaderView(orientation, parent) {
    setFont(style::font(style::kFontPixels, true));
    setSectionsClickable(false);
    setHighlightSections(false);
}

int TableHeader::bandHeight() const {
    if (groups_.empty()) {
        return 0;
    }
    return (deepestGroup(groups_) + 1) * style::kTableGroupHeaderHeight;
}

void TableHeader::setColumnGroups(std::vector<ColumnGroupSpan> groups) {
    groups_ = std::move(groups);
    setFixedHeight(style::kTableHeaderHeight + bandHeight());
    updateGeometry();
    if (viewport() != nullptr) {
        viewport()->update();
    }
}

void TableHeader::paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const {
    // Колонки рисуются под полосами групп: 1С ставит заголовок группы над
    // заголовками колонок, а не вместо них.
    const QRect area = rect.adjusted(0, bandHeight(), 0, 0);
    if (area.height() <= 0) {
        return;
    }
    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, false);
    painter->fillRect(area, style::kTableHeader);

    // Плоская шапка: одна нижняя линия вместо светлых 3D-кантов.
    painter->setPen(style::kTableGrid);
    painter->drawLine(area.left(), area.bottom(), area.right(), area.bottom());
    if (count() > 1 && logicalIndex < count() - 1) {
        painter->drawLine(area.right(), area.top(), area.right(), area.bottom());
    }

    const QString title =
        model() != nullptr
            ? model()->headerData(logicalIndex, orientation(), Qt::DisplayRole).toString()
            : QString();
    painter->setPen(style::kHeading);
    painter->setFont(font());
    const QString label =
        QFontMetrics(font()).elidedText(title, Qt::ElideRight, std::max(10, area.width() - 10));
    painter->drawText(area.adjusted(6, 0, -4, 0), Qt::AlignLeft | Qt::AlignVCenter, label);
    painter->restore();
}

void TableHeader::paintEvent(QPaintEvent* event) {
    QHeaderView::paintEvent(event);
    if (groups_.empty() || orientation() != Qt::Horizontal) {
        return;
    }
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing, false);
    const int rows = deepestGroup(groups_) + 1;
    const int rowHeight = style::kTableGroupHeaderHeight;
    // Пустые места в полосах тоже цвет шапки: иначе справа от последней
    // колонки остаётся белая полоса.
    for (int row = 0; row < rows; ++row) {
        painter.fillRect(QRect(0, row * rowHeight, viewport()->width(), rowHeight),
                         style::kTableHeader);
    }
    painter.setPen(style::kTableGrid);
    painter.drawLine(0, rows * rowHeight, viewport()->width(), rows * rowHeight);

    painter.setFont(font());
    const QFontMetrics metrics(font());
    for (const ColumnGroupSpan& group : groups_) {
        if (group.count <= 0 || group.first < 0 || group.first >= count()) {
            continue;
        }
        int width = 0;
        for (int index = group.first; index < group.first + group.count && index < count();
             ++index) {
            width += sectionSize(index);
        }
        if (width <= 0) {
            continue;
        }
        // Верхняя полоса — внешняя группа: 1С ставит её над вложенными.
        const QRect band(sectionViewportPosition(group.first), group.depth * rowHeight, width,
                         rowHeight);
        if (band.intersects(viewport()->rect())) {
            painter.setPen(style::kTableGrid);
            painter.drawLine(band.left(), band.top(), band.left(), band.bottom());
            painter.drawLine(band.right(), band.top(), band.right(), band.bottom());
            painter.setPen(style::kHeading);
            const QString label = metrics.elidedText(group.title, Qt::ElideRight,
                                                     std::max(10, band.width() - 10));
            painter.drawText(band.adjusted(4, 0, -4, 0), Qt::AlignCenter, label);
        }
    }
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

void Table::setColumnGroups(std::vector<ColumnGroupSpan> groups) {
    auto* header = static_cast<TableHeader*>(horizontalHeader());
    header->setColumnGroups(std::move(groups));
    setMinimumHeight(style::kTableHeaderHeight + header->bandHeight() +
                     style::kTableRowHeight + 2);
    updateGeometry();
}

void Table::setColumnSizes(std::vector<ColumnSize> sizes) {
    sizes_ = std::move(sizes);
    applyColumnSizes();
}

void Table::applyColumnSizes() {
    if (sizes_.empty()) {
        return;
    }
    auto* header = horizontalHeader();
    const QFontMetrics metrics(header->font());
    // Автоширина: текст заголовка плюс отступы, но не уже 90 px — иначе
    // «Наименование» превращается в «Наиме…», как только колонок много.
    // Раскладка считается заново на каждый размер окна, поэтому базовые
    // ширины не запоминаются: иначе столбцы только росли бы.
    std::vector<int> widths(sizes_.size(), 0);
    int total = 0;
    int autoCount = 0;
    for (std::size_t index = 0; index < sizes_.size(); ++index) {
        int width = sizes_[index].width;
        if (width <= 0) {
            const QString title =
                model() != nullptr
                    ? model()
                          ->headerData(static_cast<int>(index), Qt::Horizontal, Qt::DisplayRole)
                          .toString()
                    : QString();
            width = std::clamp(metrics.horizontalAdvance(title) + 28, 90, 240);
        }
        widths[index] = width;
        total += width;
        if (sizes_[index].autoWidth) {
            ++autoCount;
        }
    }
    // Свободное место делят колонки без Width в форме: так таблица с
    // несколькими колонками занимает всю ширину страницы, а с десятком
    // колонок уходит в горизонтальную прокрутку, как в 1С.
    const int available = viewport()->width();
    if (autoCount > 0 && available > total) {
        const int extra = (available - total) / autoCount;
        if (extra > 0) {
            for (std::size_t index = 0; index < widths.size(); ++index) {
                if (sizes_[index].autoWidth) {
                    widths[index] += extra;
                }
            }
            total += extra * autoCount;
        }
        for (std::size_t index = 0; index < widths.size() && available > total; ++index) {
            if (sizes_[index].autoWidth) {
                ++widths[index];
                ++total;
            }
        }
    }
    header->setSectionResizeMode(QHeaderView::Fixed);
    for (std::size_t index = 0; index < widths.size(); ++index) {
        if (static_cast<int>(index) < columnCount()) {
            setColumnWidth(static_cast<int>(index), widths[index]);
        }
    }
}

void Table::resizeEvent(QResizeEvent* event) {
    QTableWidget::resizeEvent(event);
    applyColumnSizes();
}

QSize Table::sizeHint() const {
    const int rows = rowCount() > 0 ? rowCount() : 3;
    const int band = static_cast<TableHeader*>(horizontalHeader())->bandHeight();
    return QSize(420, style::kTableHeaderHeight + band + rows * style::kTableRowHeight + 2);
}

} // namespace v8::formui
