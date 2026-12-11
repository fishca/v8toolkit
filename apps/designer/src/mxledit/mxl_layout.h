#pragma once

#include <QColor>
#include <QFont>
#include <QPointF>
#include <QRectF>
#include <QString>

#include <string>
#include <vector>

#include "v8/mxl/mxl_document.h"

namespace v8::mxledit {

/// Единицы документа: пиксели при 96 dpi.  Ширина колонки в 1С — в 1/8 ширины
/// «стандартного символа» (Arial 10), высота строки — в 1/288 дюйма, угол —
/// десятые доли градуса.
inline constexpr double kDpi = 96.0;
inline constexpr double kInchUnits = 288.0;
inline constexpr double kColumnUnitsPerChar = 8.0;
inline constexpr double kDefaultColumnUnits = 72.0;
/// Поле вокруг содержимого листа, как у 1С.
inline constexpr double kMargin = 2.0;
/// Высота строки с автоподбором, когда содержимого нет.
inline constexpr double kDefaultRowHeight = 20.0;
/// Кегль «стандартного шрифта» 1С, в десятых долях пункта (Arial 10).
inline constexpr int kStandardFontTenthPt = 100;

QString toQString(const std::u16string& text);
std::u16string fromQString(const QString& text);
/// Кегль в десятых долях пункта → размер шрифта Qt в пикселях.
int pixelSizeForTenthPt(int sizeTenthPt);

/// Раскладка табличного документа.  Просмотр (`mxl_view.cpp`) и редактор
/// (`mxl_canvas.cpp`) считают пиксели здесь: без общей раскладки курсор
/// редактора «уедет» от листа, который рисует просмотр (§5.8 плана).
///
/// Координаты — в координатах документа (пиксели при 96 dpi, начало в левом
/// верхнем углу листа, `kMargin` вокруг содержимого).  Раскладка непрерывна:
/// строки и колонки, которых нет в модели, получают размер по умолчанию, а
/// `ensureSize` добивает сетку дальше содержимого — редактор, как и 1С,
/// показывает лист больше имеющихся ячеек.
class MxlLayout {
public:
    /// Документ и раскладка для него.  Раскладка не хранит копию документа:
    /// вызовы `columnWidth`/`rowHeight` читают форматы модели по ссылке.
    void setDocument(const v8::mxl::Document* document);
    const v8::mxl::Document* document() const {
        return document_;
    }
    bool valid() const {
        return document_ != nullptr && document_->valid;
    }

    /// Добивает раскладку пустыми строками/колонками до `rows` × `columns`.
    /// Нужна редактору: сетка идёт дальше последней ячейки, и каждая клетка
    /// должна иметь геометрию.  Уменьшить раскладку нельзя — только `setDocument`.
    void ensureSize(int rows, int columns);

    /// Учитывать свёрнутые группировки строк: строки внутри свёрнутой группы
    /// получают нулевую высоту, её первая строка остаётся заголовком.  Так 1С
    /// показывает свёрнутую группу в редакторе; печать показывает все строки,
    /// поэтому у просмотра печати флаг выключен.
    void setCollapseGroups(bool enabled);
    bool collapseGroups() const {
        return collapseGroups_;
    }

    /// Сколько строк (колонок) в раскладке; 0 — документа нет.
    int rowCount() const {
        return rowCount_;
    }
    int columnCount() const {
        return columnCount_;
    }
    /// Номера последней строки/колонки с содержимым модели (-1 — пусто).
    int maxRow() const {
        return documentRowCount_ - 1;
    }
    int maxColumn() const {
        return documentColumnCount_ - 1;
    }
    int documentRowCount() const {
        return documentRowCount_;
    }
    int documentColumnCount() const {
        return documentColumnCount_;
    }

    double columnLeft(int column) const;
    /// Ширина колонки; 0 — колонки нет в раскладке.
    double columnWidth(int column) const;
    double rowTop(int row) const;
    /// Высота строки; 0 — строки нет в раскладке.
    double rowHeight(int row) const;
    double contentWidth() const {
        return contentWidth_;
    }
    double contentHeight() const {
        return contentHeight_;
    }

    /// Прямоугольник ячейки с учётом объединения, в которое она входит.
    QRectF cellRect(int row, int column) const;
    QRectF mergedRect(int left, int top, int right, int bottom) const;
    QRectF namedAreaRect(const v8::mxl::NamedArea& area) const;

    /// Начало и конец графического объекта в координатах документа.  Смещение
    /// начала отсчитывается от левой/верхней границы начальной ячейки,
    /// смещение конца — от правой/нижней границы конечной; единица — 1/288
    /// дюйма (1/3 пикселя).  У линии это её концы — она может идти справа
    /// налево, поэтому `begin` не всегда левее `end`.  У прямоугольника и
    /// надписи это противоположные углы.
    bool drawingPoints(const v8::mxl::Drawing& drawing, QPointF* begin, QPointF* end) const;
    /// Прямоугольник, занятый рисунком (нормализованные `drawingPoints`);
    /// пустой, если рисунок вне раскладки.
    QRectF drawingRect(const v8::mxl::Drawing& drawing) const;

    /// Строка и колонка под точкой в координатах документа.  Точка внутри
    /// объединения возвращает его левую верхнюю ячейку — так же ведёт себя
    /// выделение в 1С.
    bool hitTest(const QPointF& point, int* row, int* column) const;
    /// Строка по координате (-1 — мимо документа).
    int rowAt(double y) const;
    int columnAt(double x) const;

    QFont baseFont() const;
    QFont fontForFormat(const v8::mxl::CellFormat* format) const;
    /// Кисть цвета по 0-базному индексу; `fallback` — авто/стиль/нет цвета.
    QColor colorForIndex(int index, const QColor& fallback) const;
    /// Цвет по индексу как есть, без подстановки: нужен редактору, чтобы
    /// показать «Авто» в панели формата.
    bool colorRgb(int index, std::uint32_t* rgb) const;

    /// Ширина «стандартного символа» в пикселях: в её восьмых измеряется
    /// ширина колонки.  Считается один раз на документ.
    double characterWidth() const {
        return characterWidth_;
    }

private:
    void rebuild();
    double columnUnitsFor(int column) const;
    double rowUnitsFor(int row) const;
    /// Строка скрыта свёрнутой группировкой (учитывается при `collapseGroups_`).
    bool rowHiddenByGroup(int row) const;
    /// Колонка скрыта свёрнутой группировкой колонок: получает нулевую ширину.
    bool columnHiddenByGroup(int column) const;
    /// Высота строки с автоподбором по содержимому.
    double autoRowHeight(int row) const;

    const v8::mxl::Document* document_ = nullptr;
    /// Левые границы колонок: размер `columnCount_ + 1`.
    std::vector<double> columnLeft_;
    /// Верх строк и их высоты: размер `rowCount_`.
    std::vector<double> rowTop_;
    std::vector<double> rowHeight_;
    double contentWidth_ = 0.0;
    double contentHeight_ = 0.0;
    int columnCount_ = 0;
    int rowCount_ = 0;
    int documentColumnCount_ = 0;
    int documentRowCount_ = 0;
    double characterWidth_ = 7.0;
    QFont baseFont_;
    bool collapseGroups_ = false;
};

} // namespace v8::mxledit
