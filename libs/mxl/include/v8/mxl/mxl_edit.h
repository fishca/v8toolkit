// Правка табличного документа 1С поверх разобранной модели.
//
// `Document` — результат разбора: его удобно показывать и сравнивать. Правка
// живёт отдельным объектом, потому что у документа нет понятия «что было»:
// интернированные таблицы (шрифты, форматы, цвета, линии, форматы данных) при
// наивной правке расползаются, а неизвестные поля нужно перенести, а не
// потерять.

#pragma once

#include <cstdint>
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
