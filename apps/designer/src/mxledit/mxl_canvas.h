#pragma once

#include <functional>
#include <string>
#include <vector>

#include <QAbstractScrollArea>
#include <QPointF>
#include <QRectF>
#include <QString>

#include "mxledit/mxl_layout.h"
#include "mxledit/mxl_render.h"
#include "v8/mxl/mxl_document.h"
#include "v8/mxl/mxl_edit.h"

class QPlainTextEdit;

namespace v8::mxledit {

/// Прямоугольник выделения включительно, 0-based, как модель.
struct MxlSelection {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    /// Выделены строки/колонки целиком (заголовок), а не отдельные ячейки.
    bool rowsOnly = false;
    bool columnsOnly = false;
    /// Выделен весь лист (Ctrl+A).
    bool all = false;

    bool single() const {
        return left == right && top == bottom;
    }
    int rows() const {
        return bottom - top + 1;
    }
    int columns() const {
        return right - left + 1;
    }
};

/// Имя колонки в стиле 1С: 1 → A, 27 → AA.
QString columnName(int column);
/// Имя ячейки: (0, 0) → A1.
QString cellName(int row, int column);
/// Разбор «A1» или «A1:C3»; false — строка не адрес.
bool parseCellName(const QString& text, int* row, int* column, int* right, int* bottom);

/// Что холст просит у вкладки редактора.  Правка модели идёт только через
/// вкладку: она владеет сессией правки и undo-стеком, холст — выделением,
/// клавишами и буфером обмена.
class MxlEditHost {
public:
    virtual ~MxlEditHost() = default;

    virtual const v8::mxl::Document& editDocument() const = 0;
    /// Тело одной правки модели.  Возвращает false и текст ошибки, если
    /// операция невозможна; вкладка тогда не ставит команду в undo.
    using EditBody = std::function<bool(v8::mxl::EditSession&, std::u16string*)>;
    /// Применяет правку как одну команду отмены.  Строки [firstRow, lastRow]
    /// копируются в снимок отмены; `lastRow < firstRow` — операция строки не
    /// меняет.  Возвращает false, если операция отклонена; `error` — причина.
    virtual bool runEdit(const QString& title, int firstRow, int lastRow, const EditBody& body,
                         QString* error = nullptr) = 0;
    /// Сообщение в статусную строку редактора.
    virtual void editStatus(const QString& text) = 0;
    /// Правка применена: панели и модель перечитаны.
    virtual void editApplied() = 0;
    virtual void undoRequested() = 0;
    virtual void redoRequested() = 0;
    /// Ctrl+G: переход к ячейке или диапазону — диалог у вкладки.
    virtual void goToRequested() = 0;
};

/// Холст редактора макета: сетка с заголовками строк и колонок, выделение
/// (ячейка, диапазон, строки, колонки, весь лист), ввод в ячейку, буфер обмена,
/// автозаполнение и клавиатура 1С.  Геометрия и отрисовка листа — общие с
/// просмотром (`mxl_layout`, `mxl_render`).
class MxlEditCanvas : public QAbstractScrollArea {
    Q_OBJECT

public:
    explicit MxlEditCanvas(QWidget* parent = nullptr);

    void setHost(MxlEditHost* host);

    /// Перечитать документ у вкладки и перерисовать холст.  Вызывается после
    /// любой правки, отмены и открытия документа.
    void refresh();
    /// Показывать сетку пустых ячеек (по умолчанию да).
    void setShowGrid(bool show);
    bool showGrid() const {
        return showGrid_;
    }
    /// Подсветка именованных областей и активной области из панели.
    void setShowAreas(bool show);
    void setActiveArea(const QString& name);

    double zoom() const {
        return zoom_;
    }
    void setZoom(double zoom);
    void zoomIn() {
        setZoom(zoom_ * 1.25);
    }
    void zoomOut() {
        setZoom(zoom_ / 1.25);
    }
    void resetZoom() {
        setZoom(1.0);
    }

    MxlSelection selection() const {
        return selection_;
    }
    int activeRow() const {
        return activeRow_;
    }
    int activeColumn() const {
        return activeColumn_;
    }
    /// Адрес выделения словами: «A1», «A1:C3», «Строки 2:4», «Колонки A:C».
    QString selectionText() const;
    /// Есть ли формат у активной ячейки (для панели формата).
    bool documentValid() const;

    void selectCell(int row, int column);
    void selectRange(int left, int top, int right, int bottom);
    void selectAll();
    void setSelection(const MxlSelection& selection);
    /// Переход по адресу из поля «Перейти» (`A1`, `A1:C3`).
    bool goTo(const QString& address);

    // --- команды панели и меню ---------------------------------------------

    void beginEdit(const QString& initial = QString(), bool replace = true);
    void clearContent();
    void clearFormat();
    void applyFormat(const v8::mxl::FormatPatch& patch, const QString& title);
    /// Формат активной ячейки; пустой, если формат не задан.
    v8::mxl::CellFormat activeFormat() const;
    /// Заполнение активной ячейки (текст/параметр/шаблон) и её строки.
    void setFill(v8::mxl::CellFill fill, const QString& text, const QString& details);
    void mergeCells();
    void unmergeCells();
    void insertRows(bool before);
    void removeRows();
    void insertColumns(bool before);
    void removeColumns();
    void setRowHeight(int height);
    void setColumnWidth(int width);
    /// Высота строки и ширина колонки в единицах 1С (-1 — не задано).
    int activeRowHeight() const;
    int activeColumnWidth() const;

    void copySelection();
    void cutSelection();
    void paste();
    /// Вставка со сдвигом: ячейки целевых строк сдвигаются вправо/вниз.
    void pasteShift(bool down);

    /// Снимок раскладки для тестов и `--mxl-dump`: строки «ячейка, x, y, w, h».
    QString layoutDump() const;

    // --- рисунки ------------------------------------------------------------

    /// Номер выбранного рисунка (-1 — рисунок не выбран).
    int selectedDrawing() const {
        return selectedDrawing_;
    }
    void selectDrawing(int drawing);
    /// Вставить рисунок по границам выделения: смещения нулевые, формат 0.
    /// Текст нужен только надписи.
    void insertDrawing(v8::mxl::DrawingKind kind, const QString& text, bool autoSize);
    /// Вставить готовый рисунок (границы и текст задал диалог «Рисунок»).
    void insertDrawing(const v8::mxl::Drawing& drawing);
    /// Вставить картинку: байты добавляются в таблицу картинок макета, а по
    /// выделению ставится рисунок вида «картинка».  `pictureSize` — 0 реальный
    /// размер, 1 растянуть.  Одно действие отмены на обе правки.
    void insertPicture(const QByteArray& pictureData, int pictureSize,
                       const QString& sourceName);
    /// Удалить выбранный рисунок (Delete при выбранном рисунке).
    void removeSelectedDrawing();

    // --- разрывы страниц и группировки --------------------------------------

    /// Поставить разрыв над первой выделенной строкой или снять уже стоящий.
    void togglePageBreak();
    /// Сгруппировать выделенные строки (диапазон включается целиком).
    void groupSelectedRows();
    /// Снять группировки, пересекающиеся с выделенными строками.
    void ungroupSelectedRows();
    /// Свернуть/развернуть группировку по 0-базному индексу (клик по метке в
    /// заголовке строк).
    void toggleGroupingExpanded(int index);
    /// Прямоугольники меток «+/−» в заголовке строк: для тестов и кликов.
    QRectF groupingToggleRect(int index) const;

    /// Сгруппировать выделенные колонки (блок `hg` корня, ADR-0175).
    void groupSelectedColumns();
    /// Снять группировки колонок, пересекающиеся с выделенными.
    void ungroupSelectedColumns();
    /// Свернуть/развернуть группировку колонок по 0-базному индексу.
    void toggleColumnGroupingExpanded(int index);
    /// Прямоугольники меток «+/−» в заголовке колонок.
    QRectF columnGroupingToggleRect(int index) const;

signals:
    /// Выделение изменилось: панель формата и строка состояния перечитывают
    /// значения из модели.
    void selectionChanged();
    void zoomChanged(double zoom);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void scrollContentsBy(int dx, int dy) override;
    /// Клавиши ввода в ячейке приходят от оверлея: Enter принимает и уводит
    /// вниз, Tab — вправо, Ctrl+Enter — новая строка, Esc — отмена.
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    enum class Drag { None, Cell, Rows, Columns, Fill, Drawing };

    // рисунки
    /// Номер самого верхнего рисунка под точкой в координатах документа.
    int drawingAtPoint(const QPointF& point) const;
    /// Границы рисунка по прямоугольнику: начало — от левого/верхнего края
    /// ячейки, конец — от правого/нижнего (те же единицы, что в модели).
    bool placementFromRect(const QRectF& rect, int* colStart, int* rowStart, int* offsetLeft,
                           int* offsetTop, int* colEnd, int* rowEnd, int* offsetRight,
                           int* offsetBottom) const;
    void updateDrawingDrag(const QPointF& point);
    void finishDrawingDrag();
    void paintDrawingSelection(QPainter& painter) const;

    // координаты
    QPointF toWidget(const QPointF& documentPoint) const;
    QPointF toDocument(const QPointF& widgetPoint) const;
    QRectF visibleDocumentRect() const;
    void ensureLayoutSize();
    void ensureVisible(int row, int column);
    void updateScrollBars();

    // выделение и клавиши
    void moveActive(int deltaRow, int deltaColumn, bool extend);
    void extendTo(int row, int column);
    void startEditingAt(int row, int column, const QString& initial, bool replace);
    void commitEditing(bool accept, int moveRow, int moveColumn);
    void finishEditing();

    // отрисовка
    void paintHeaders(QPainter& painter);
    /// Разрывы страниц: пунктир по границе строки/колонки и метка в заголовке.
    void paintPageBreaks(QPainter& painter);
    /// Группировки строк: скобки уровней и метки «+/−» в заголовке строк.
    void paintRowGroupings(QPainter& painter);
    /// Индекс группировки по точке в заголовке строк (-1 — метки нет).
    int groupingAtPoint(const QPoint& point) const;
    /// Группировки колонок: метки «+/−» в заголовке колонок.
    void paintColumnGroupings(QPainter& painter);
    /// Индекс группировки колонок по точке в заголовке (-1 — метки нет).
    int columnGroupingAtPoint(const QPoint& point) const;
    void paintSelection(QPainter& painter, const QRectF& visible);
    QRectF selectionRect() const;
    QRectF fillHandleRect() const;

    // автозаполнение
    void beginFill(const QPoint& position);
    void updateFill(const QPoint& position);
    void applyFill();

    // правка через вкладку
    bool runEditHere(const QString& title, int firstRow, int lastRow,
                     const MxlEditHost::EditBody& body, bool reportStatus = true);

    MxlEditHost* host_ = nullptr;
    MxlLayout layout_;
    MxlRenderer renderer_;

    int activeRow_ = 0;
    int activeColumn_ = 0;
    int anchorRow_ = 0;
    int anchorColumn_ = 0;
    MxlSelection selection_;

    QPlainTextEdit* editor_ = nullptr;
    bool editing_ = false;
    bool replaceOnEdit_ = true;

    Drag drag_ = Drag::None;
    bool filling_ = false;
    MxlSelection fillSource_;
    MxlSelection fillTarget_;

    // рисунки: выбранный, точка захвата и место под курсором при перетаскивании
    int selectedDrawing_ = -1;
    QPointF drawingDragStart_;
    QRectF drawingDragRect_;
    QRectF drawingStartRect_;
    bool drawingDragged_ = false;

    bool showGrid_ = true;
    bool showAreas_ = false;
    QString activeArea_;
    double zoom_ = 1.0;
};

} // namespace v8::mxledit
