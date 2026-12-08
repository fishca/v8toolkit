#pragma once

#include <QHeaderView>
#include <QStyledItemDelegate>
#include <QTableWidget>

#include <vector>

class QPainter;

namespace v8::formui {

/// Заголовок группы колонок таблицы: 1С рисует его отдельной полосой над
/// шапкой, а вложенные группы — ещё одной полосой выше (`depth` растёт внутрь).
/// `first`/`count` — колонки, которые полоса накрывает.
struct ColumnGroupSpan {
    QString title;
    int first = 0;
    int count = 0;
    /// 0 — внешняя группа, 1 — вложенная в неё и т. д.
    int depth = 0;
};

/// Шапка таблицы 1С: светло-серая, белая подсветка сверху и слева, серая
/// линия снизу и разделители между колонками.  Группы колонок (`ColumnGroup`)
/// подписываются полосами над обычными заголовками.
class TableHeader : public QHeaderView {
public:
    explicit TableHeader(Qt::Orientation orientation, QWidget* parent = nullptr);

    /// Полосы групп колонок; пустой список — обычная шапка в одну строку.
    void setColumnGroups(std::vector<ColumnGroupSpan> groups);

    /// Высота полос групп в пикселях: 0, когда групп нет.
    int bandHeight() const;

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override;
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<ColumnGroupSpan> groups_;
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

/// Ширина колонки таблицы для раскладки.  `width` — ширина в пикселях или 0
/// для автоширины (тогда её считает таблица по тексту заголовка).  Колонки с
/// явной `Width` в форме не растягиваются, остальные делят свободное место —
/// так 1С и показывает таблицу: пока колонки помещаются, они занимают всю
/// ширину, а когда нет — появляется горизонтальная прокрутка.
struct ColumnSize {
    int width = 0;
    bool autoWidth = true;
};

/// Таблица формы: тонкая внешняя рамка, шапка 24 px, строки по 20 px.
class Table : public QTableWidget {
public:
    explicit Table(QWidget* parent = nullptr);

    /// Полосы заголовков групп колонок: шапка становится выше на высоту полос.
    void setColumnGroups(std::vector<ColumnGroupSpan> groups);

    /// Ширины колонок в порядке следования; пустой список — по умолчанию.
    void setColumnSizes(std::vector<ColumnSize> sizes);

    QSize sizeHint() const override;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void applyColumnSizes();

    std::vector<ColumnSize> sizes_;
};

} // namespace v8::formui
