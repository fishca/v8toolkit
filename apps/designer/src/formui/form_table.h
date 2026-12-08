#pragma once

#include <QHeaderView>
#include <QPixmap>
#include <QStyledItemDelegate>
#include <QTableWidget>

#include <string>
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

    /// Картинки шапки в порядке колонок (пустая — колонка подписана текстом).
    /// У поля-картинки (`<HeaderPicture>`) 1С ставит в шапку пиктограмму, а
    /// подписи не выводит вовсе.
    void setHeaderPictures(std::vector<QPixmap> pictures);

    /// Высота полос групп в пикселях: 0, когда групп нет.
    int bandHeight() const;

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logicalIndex) const override;
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<ColumnGroupSpan> groups_;
    std::vector<QPixmap> pictures_;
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

/// Рамка колонки в координатах таблицы: по ней геометрия шапки попадает в
/// таблицу раскладки (`--form-preview-dump`) и сверяется с окном 1С числами.
struct ColumnFrame {
    /// Имя элемента формы (`InputField`/`LabelField` колонки), пусто — нет.
    std::u16string name;
    QString title;
    int x = 0;
    int width = 0;
};

/// Таблица формы: тонкая внешняя рамка, шапка 24 px, строки по 20 px.
class Table : public QTableWidget {
public:
    explicit Table(QWidget* parent = nullptr);

    /// Полосы заголовков групп колонок: шапка становится выше на высоту полос.
    void setColumnGroups(std::vector<ColumnGroupSpan> groups);

    /// Ширины колонок в порядке следования; пустой список — по умолчанию.
    void setColumnSizes(std::vector<ColumnSize> sizes);

    /// Имена элементов формы, из которых построены колонки: заголовок шапки
    /// их не заменяет (у колонки без `<Title>` он берётся из синонима, а у
    /// значковой колонки пуст — сверить такую колонку с выгрузкой нечем).
    void setColumnNames(std::vector<std::u16string> names);

    /// Картинки шапки в порядке колонок: пустая — обычная подпись текстом.
    void setColumnHeaderPictures(std::vector<QPixmap> pictures);

    /// Рамки колонок в координатах таблицы, в порядке шапки.
    std::vector<ColumnFrame> columnFrames() const;

    QSize sizeHint() const override;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void applyColumnSizes();

    std::vector<ColumnSize> sizes_;
    std::vector<std::u16string> names_;
};

} // namespace v8::formui
