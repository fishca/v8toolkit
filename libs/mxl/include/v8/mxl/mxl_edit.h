// Правка табличного документа 1С поверх разобранной модели.
//
// `Document` — результат разбора: его удобно показывать и сравнивать. Правка
// живёт отдельным объектом, потому что у документа нет понятия «что было»:
// интернированные таблицы (шрифты, форматы, цвета, линии, форматы данных) при
// наивной правке расползаются, а неизвестные поля нужно перенести, а не
// потерять.

#pragma once

#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "v8/mxl/mxl_document.h"
#include "v8/mxl/mxl_writer.h"

namespace v8::mxl {

// Адрес ячейки: 0-based внутри модели, 1-based в интерфейсе и CLI.
struct CellAddress {
    int row = 0;
    int column = 0;

    bool operator==(const CellAddress& other) const {
        return row == other.row && column == other.column;
    }
    bool operator!=(const CellAddress& other) const {
        return !(*this == other);
    }
};

// Рисунок по диапазону клеток (границы включительно, 0-based): начало и
// конец записи — граница за диапазоном со смещением 0, поэтому прямоугольник
// и надпись накрывают диапазон целиком.  У линии так же идёт диагональ, а
// диапазон в одну строку или колонку даёт горизонтальную или вертикальную
// линию по ведущей границе — иначе горизонтальная линия стала бы наклонной.
v8::mxl::Drawing drawingForRange(DrawingKind kind, CellAddress from, CellAddress to);

// «До конца документа» для `EditSession::snapshot`: операция сдвигает номера
// строк, и отменить её, не вернув хвост, нельзя.
inline constexpr int kToEndOfDocument = (std::numeric_limits<int>::max)();

// Снимок участка документа для отмены правки (§5.9 плана).  Хранит только
// затронутые строки и общие списки — это то, что меняет любая операция, —
// поэтому правка одной ячейки копирует одну строку, а не документ.
struct DocumentSnapshot {
    int firstRow = 0;
    // Последняя строка участка включительно; `kToEndOfDocument` — весь хвост.
    int lastRow = -1;
    std::vector<Row> rows;
    std::vector<Merge> merges;
    std::vector<NamedArea> namedAreas;
    PrintSettings printSettings;
    ColumnGroup defaultGroup;
    std::vector<ColumnGroup> extraGroups;
    std::vector<std::pair<int, int>> rowGroups;
    std::vector<Drawing> drawings;
    std::vector<Picture> pictures;
    bool picturesEdited = false;
    std::vector<PageBreak> rowBreaks;
    std::vector<PageBreak> columnBreaks;
    std::vector<Grouping> rowGroupings;
    std::vector<Grouping> columnGroupings;

    bool toEnd() const {
        return lastRow == kToEndOfDocument;
    }
};

// Рамки диапазона: какие стороны задавать и какой линией. «Внешние» и
// «внутренние» считаются от краёв диапазона, конкретные стороны ставятся у
// каждой ячейки.
struct BorderPatch {
    bool all = false;
    bool outer = false;
    bool inner = false;
    bool left = false;
    bool top = false;
    bool right = false;
    bool bottom = false;
    bool clear = false; // снять линии
    int kind = 1;       // 1 сплошная, 2 точечная, 3 двойная, 4 редкий пунктир
    int thickness = 0;
    bool hasColor = false;
    std::uint32_t color = 0; // RGB (R | G<<8 | B<<16)

    bool setsAnything() const {
        return all || outer || inner || left || top || right || bottom || clear;
    }
};

// Изменение формата: заданы только те поля, которые правка меняет. Так
// `format --bold` не снимает выравнивание и рамки соседних свойств.
struct FormatPatch {
    bool fontFamilySet = false;
    std::u16string fontFamily;
    bool fontSizeSet = false;
    int fontSizeTenthPt = 0;
    std::optional<bool> bold;
    std::optional<bool> italic;
    std::optional<bool> underline;
    std::optional<bool> strikeout;
    std::optional<std::uint32_t> textColor;
    std::optional<std::uint32_t> fillColor;
    std::optional<std::uint32_t> patternColor;
    // Вернуть цвет в «Авто»: у ячейки цвет снимается, а не заменяется другим
    // (диалог формата должен уметь и это).
    bool clearTextColor = false;
    bool clearFillColor = false;
    bool clearPatternColor = false;
    std::optional<int> pattern; // 0…17; 255 — узора нет
    std::optional<int> horizontalAlign;
    std::optional<int> verticalAlign;
    std::optional<int> textControl;
    std::optional<int> orientation;
    BorderPatch borders;
    // Числовой/датовый формат строкой 1С: «ЧЦ=15; ЧДЦ=2», «ДФ=dd.MM.yyyy».
    bool numberSet = false;
    bool clearNumberFormat = false;
    std::u16string numberPattern;
    std::u16string numberLanguage = u"ru";
    std::optional<bool> markNegatives;

    bool empty() const {
        return !fontFamilySet && !fontSizeSet && !bold.has_value() && !italic.has_value() &&
               !underline.has_value() && !strikeout.has_value() && !textColor.has_value() &&
               !fillColor.has_value() && !patternColor.has_value() && !clearTextColor &&
               !clearFillColor && !clearPatternColor && !pattern.has_value() &&
               !horizontalAlign.has_value() && !verticalAlign.has_value() &&
               !textControl.has_value() && !orientation.has_value() &&
               !borders.setsAnything() && !numberSet && !clearNumberFormat &&
               !markNegatives.has_value();
    }
};

// Правка одного документа. Все операции держат модель в согласованном виде:
// номера строк возрастают, объединения не пересекаются, ссылки на таблицы
// существуют.
class EditSession {
public:
    // Пустой документ заданного размера: ячейки без текста и форматов.
    // Точный вид пустого макета, который пишет платформа, ещё не измерен (P0),
    // поэтому операция создаёт модель, а не байты.
    static bool createEmpty(int rows, int columns, EditSession* out, std::u16string* error);

    // Разбор байтов макета; исходные байты запоминаются для `originalBytes`.
    static bool open(std::span<const std::uint8_t> bytes, EditSession* out,
                     std::u16string* error);

    const Document& document() const {
        return document_;
    }

    // Исходные байты (пусто у документа, созданного с нуля).
    std::span<const std::uint8_t> originalBytes() const {
        return originalBytes_;
    }

    // Была ли хоть одна правка после открытия. Неизменённый документ писатель
    // отдаёт исходными байтами (§5.4).
    bool dirty() const {
        return dirty_;
    }

    // Байты макета. Нетронутый документ возвращается как пришёл.
    bool toBytes(std::vector<std::uint8_t>* out, std::u16string* error,
                 const WriteOptions& options = WriteOptions{}) const;

    // Документ записан: исходные байты заменяются записанными, правки сброшены.
    void markSaved(std::vector<std::uint8_t> bytes);

    // --- ячейка -------------------------------------------------------------

    // Текст ячейки. Ячейка и строка создаются, если их не было.
    bool setText(CellAddress at, std::u16string_view text, std::u16string* error);
    // Пустое заполнение по умолчанию: Text с языком "ru".
    bool setFill(CellAddress at, CellFill fill, std::u16string_view text,
                 std::u16string* error);
    // Расшифровка (маркер, бит 4) и дополнительная строка (бит 8).
    bool setDetails(CellAddress at, std::u16string_view details, std::u16string* error);
    // Формат ячейки. Одинаковый формат получает один индекс (интернирование).
    bool setCellFormat(CellAddress at, const CellFormat& format, std::u16string* error);
    // Пустые ячейки заданного прямоугольника; форматы снимаются.
    bool clearRange(CellAddress from, CellAddress to, std::u16string* error);

    // --- формат -------------------------------------------------------------

    // Пересобрать маску формата из полей модели, сохранив незнакомые биты.
    // Возвращает индекс формата (1-based) в таблице документа.
    int internFormat(const CellFormat& format);

    // Формат диапазона: каждая ячейка получает формат, собранный из её текущего
    // формата и `patch`. У объединения формат живёт в левой верхней ячейке,
    // поэтому остальные ячейки объединения пропускаются.
    bool applyFormat(CellAddress from, CellAddress to, const FormatPatch& patch,
                     std::u16string* error);

    // --- таблицы оформления -------------------------------------------------

    // 0-based индексы в таблицах документа; одинаковые записи переиспользуются.
    int internFont(const FontSpec& font);
    int internColor(const Color& color);
    int internLine(const LineStyle& line);
    int internDataFormat(const DataFormat& format);

    // Числовой формат ячейки: индекс в таблице форматов данных (-1 — снять).
    bool setCellNumberFormat(CellAddress at, int dataFormat, bool markNegatives,
                             std::u16string* error);

    // --- геометрия ----------------------------------------------------------

    // Высота строки в 1/288 дюйма; 0 — автоподбор.
    bool setRowHeight(int row, int height, std::u16string* error);
    // Ширина колонки в 1/8 ширины символа; 0 — автоподбор.
    bool setColumnWidth(int column, int width, std::u16string* error);
    // Формат строки целиком (0 — нет формата).
    bool setRowFormat(int row, int format, std::u16string* error);

    bool insertRows(int before, int count, std::u16string* error);
    bool removeRows(int first, int count, std::u16string* error);
    bool insertColumns(int before, int count, std::u16string* error);
    bool removeColumns(int first, int count, std::u16string* error);

    // --- объединения, области, печать --------------------------------------

    bool merge(CellAddress leftTop, CellAddress rightBottom, std::u16string* error);
    bool unmerge(CellAddress at, std::u16string* error);
    bool addArea(NamedArea area, std::u16string* error);
    bool removeArea(std::u16string_view name, std::u16string* error);
    bool setPrintSettings(const PrintSettings& settings, std::u16string* error);

    // --- разрывы страниц и группировки --------------------------------------

    // Разрыв страницы перед строкой/колонкой.  Позиция — первая строка
    // (колонка) новой страницы; повторный разрыв не дублируется.
    bool addRowBreak(int row, std::u16string* error);
    bool removeRowBreak(int row, std::u16string* error);
    bool addColumnBreak(int column, std::u16string* error);
    bool removeColumnBreak(int column, std::u16string* error);
    bool clearPageBreaks(std::u16string* error);

    // Группировка строк [begin, end]: пересечения разрешены (1С их и строит),
    // уровни пересчитываются замеренным правилом платформы.
    bool addRowGrouping(int begin, int end, std::u16string_view title, bool expanded,
                        std::u16string* error);
    bool removeRowGrouping(int index, std::u16string* error);
    bool setRowGroupingExpanded(int index, bool expanded, std::u16string* error);

    // Группировка колонок: блок `hg` корня.  В макетах БП не встречалась, но
    // читается и пишется так же, как строки (ADR-0175), поэтому правка устроена
    // зеркально: блоки пересекаются, уровень — число пересекающихся ранее.
    bool addColumnGrouping(int begin, int end, std::u16string_view title, bool expanded,
                           std::u16string* error);
    bool removeColumnGrouping(int index, std::u16string* error);
    bool setColumnGroupingExpanded(int index, bool expanded, std::u16string* error);

    // --- графические объекты -----------------------------------------------

    // Добавить рисунок.  Номер рисунка (`Drawing::id`) — наибольший занятый + 1,
    // если он не задан; границы проверяются: конец не раньше начала.
    bool addDrawing(Drawing drawing, std::u16string* error);
    // Удалить рисунок по 0-базному индексу в `document().drawings`.
    bool removeDrawing(int index, std::u16string* error);
    // Заменить рисунок целиком (перемещение, размер, текст надписи).
    bool setDrawing(int index, const Drawing& drawing, std::u16string* error);
    // Наибольший занятый номер рисунка (0 — рисунков нет).
    int maxDrawingId() const;
    // Проверка границ рисунка: пусто — границы годные.
    static bool validateDrawing(const Drawing& drawing, std::u16string* error);

    // --- картинки -----------------------------------------------------------

    // Добавить картинку в таблицу документа; результат — 1-базный индекс, на
    // который ссылается `Drawing::picture`.  Пустые байты отклоняются.
    int addPicture(std::vector<std::uint8_t> data, std::u16string* error);
    // Заменить байты картинки (рисунки, ссылающиеся на неё, остаются).
    bool setPicture(int index1based, std::vector<std::uint8_t> data,
                    std::u16string* error);
    // Удалить картинку; отказ, если на неё ссылается рисунок.
    bool removePicture(int index1based, std::u16string* error);
    int pictureCount() const {
        return static_cast<int>(document_.pictures.size());
    }

    // --- отмена правки ------------------------------------------------------

    // Снимок участка: строки [firstRow, lastRow] и общие списки.  Интервал,
    // который меняет операция, задаёт вызывающий; для операций, сдвигающих
    // номера строк, берётся `kToEndOfDocument`.
    DocumentSnapshot snapshot(int firstRow, int lastRow) const;
    // Вернуть участок: его строки заменяются снимком, общие списки
    // восстанавливаются.  Таблицы оформления не укорачиваются — записи,
    // добавленные отменяемой правкой, остаются неиспользованными.
    bool restore(const DocumentSnapshot& snapshot, std::u16string* error);

    // Правки отменены обратно до исходного состояния: `toBytes` снова отдаёт
    // байты, как пришли (§5.4).
    void markClean() {
        dirty_ = false;
    }

private:
    Row& ensureRow(int index);
    Cell& ensureCell(int row, int column);
    void touch() {
        dirty_ = true;
    }

    Document document_;
    std::vector<std::uint8_t> originalBytes_;
    bool dirty_ = false;
};

} // namespace v8::mxl
