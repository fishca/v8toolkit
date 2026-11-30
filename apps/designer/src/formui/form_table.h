#pragma once

#include <QHeaderView>
#include <QStyledItemDelegate>
#include <QTableWidget>

class QPainter;

namespace v8::formui {

/// Шапка таблицы 1С: светло-серая, белая подсветка сверху и слева, серая
/// линия снизу и разделители между колонками.
class TableHeader : public QHeaderView {
public:
    explicit TableHeader(Qt::Orientation orientation, QWidget* parent = nullptr);

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override;
};

/// Ячейка таблицы: белый фон, чередующиеся строки, сетка #cccccc, выделение
/// строки светло-синим #d7ebff без инверсии текста.
class TableItemDelegate : public QStyledItemDelegate {
public:
    explicit TableItemDelegate(QObject* parent = nullptr);

    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

/// Таблица формы: тонкая внешняя рамка, шапка 24 px, строки по 20 px.
class Table : public QTableWidget {
public:
    explicit Table(QWidget* parent = nullptr);

    QSize sizeHint() const override;
};

} // namespace v8::formui
