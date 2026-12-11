// Ported from qtv8reader (MIT), original: src/core/MxlDocument.h.

#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace v8::mxl {

// Цвет из таблицы цветов документа. В файле хранится COLORREF (R | G<<8 | B<<16)
// либо ссылка на стиль конфигурации: {3, <kind>, {<значение>}}.
struct Color {
    enum class Kind {
        Rgb,   // kind 0: rgb задан
        Style, // kind != 0: ссылка на стиль (в замерах -1, -3)
        Auto   // значение не распознано как цвет и не является ссылкой
    };

    Kind kind = Kind::Auto;
    std::uint32_t rgb = 0;
    int rawKind = 0;           // kind как в файле: 0 — RGB, 3 — стиль
    std::int64_t rawValue = 0; // значение как в файле

    bool isRgb() const {
        return kind == Kind::Rgb;
    }
    bool isStyle() const {
        return kind == Kind::Style;
    }
    // Ссылка на стиль, когда цвет от неё неотличим; 0 — ссылки нет.
    std::int64_t styleRef() const {
        return kind == Kind::Style ? rawValue : 0;
    }
    int red() const {
        return static_cast<int>(rgb & 0xFFu);
    }
    int green() const {
        return static_cast<int>((rgb >> 8) & 0xFFu);
    }
    int blue() const {
        return static_cast<int>((rgb >> 16) & 0xFFu);
    }
    bool operator==(const Color& other) const {
        return kind == other.kind && rgb == other.rgb && rawKind == other.rawKind &&
               rawValue == other.rawValue;
    }
};

// Стиль линии рамки (таблица линий документа).
struct LineStyle {
    // 0 — нет линии/авто, 1 — сплошная, 2 — точечная, 3 — двойная,
    // 4 — редкий пунктир, 5 — частый пунктир, 6 — большой пунктир.
    int kind = 0;
    int thickness = 0;
    std::u16string guid; // опознаватель линии; пусто — писатель выдаст новый

    bool operator==(const LineStyle& other) const {
        return kind == other.kind && thickness == other.thickness && guid == other.guid;
    }
};

// Шрифт из таблицы шрифтов документа.
struct FontSpec {
    std::u16string family;
    int sizeTenthPt = 80; // 80 = 8 pt
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strikeout = false;

    // Запись шрифта целиком, как в файле (текст 1С). Позиции, которых модель не
    // знает (в замерах 2, 4…6, 8…15, 17, 18), писатель берёт отсюда, поэтому
    // правка кегля не теряет остальные свойства. Пусто — запись собрана моделью.
    std::u16string raw;
    // Запись менялась операциями правки: писатель собирает её из полей модели,
    // а не выкладывает `raw`.
    bool edited = false;

    bool operator==(const FontSpec& other) const {
        return family == other.family && sizeTenthPt == other.sizeTenthPt &&
               bold == other.bold && italic == other.italic &&
               underline == other.underline && strikeout == other.strikeout &&
               raw == other.raw;
    }
};

// Формат ячейки/строки/колонки. -1 — свойство не задано.
struct CellFormat {
    int font = -1;          // 0-базный индекс в таблице шрифтов
    int borderLeft = -1;    // 0-базные индексы в таблице линий
    int borderTop = -1;
    int borderRight = -1;
    int borderBottom = -1;
    int bordersColor = -1;  // 0-базный индекс в таблице цветов
    int height = -1;        // 1/288 дюйма; 0 — автоподбор
    int width = -1;         // 1/8 ширины стандартного символа
    int hAlign = -1;        // 0 лево, 2 право, 4 по ширине, 6 центр
    int vAlign = -1;        // 0 верх, 8 низ, 24 центр
    int textColor = -1;     // 0-базный индекс в таблице цветов
    int bgColor = -1;       // 0-базный индекс в таблице цветов
    int pattern = -1;       // 255 нет узора, 0 сплошной, 1..17 штриховки
    int patternColor = -1;  // 0-базный индекс в таблице цветов
    int textControl = -1;   // 0 авто, 1 обрезать, 2 забивать, 3 переносить
    int orientation = -1;   // угол в десятых долях градуса (900 = 90°)
    // Числовой/датовый формат: 0-базный индекс в таблице форматов данных;
    // -1 — формат не задан. В файле это бит 24 маски (значение — индекс),
    // отметка отрицательных — бит 21. Измерено на макете из УТ 11.5.22:
    // правка значения бита 24 меняет формат числа в выгрузке платформы.
    int numberFormat = -1;
    bool markNegatives = false;

    // Маска формата и значения, как в файле. Модель владеет битами 0…14, 18,
    // 21 и 24; остальные (в замерах встречаются 15, 16, 20) переносятся как
    // есть, поэтому правка шрифта не снимает незнакомое свойство.
    std::uint32_t rawFlags = 0;
    std::vector<int> rawValues; // по значению на установленный бит, по возрастанию
    bool edited = false;

    // Значение установленного бита, которое не является целым числом.
    // Скобки вокруг min: в Windows <windows.h> объявляет макрос min.
    static constexpr int kUnparsedValue = (std::numeric_limits<int>::min)();

    bool hasRawBit(int bit) const {
        return bit >= 0 && bit < 32 &&
               (rawFlags & (std::uint32_t{1} << static_cast<unsigned>(bit))) != 0;
    }
    // Значение из сырой записи для установленного бита; -1 — бита нет.
    int rawBitValue(int bit) const;

    // Пересобрать маску и значения из полей модели, сохранив незнакомые биты:
    // правка ставит и снимает биты 0…14 и 18, остальные остаются как в файле.
    void syncRaw();

    // Формат задаёт хоть одно свойство.
    bool isEmpty() const;
    bool operator==(const CellFormat& other) const;
    bool operator!=(const CellFormat& other) const {
        return !(*this == other);
    }
};

// Чем заполнена ячейка.
enum class CellFill {
    Text,      // обычный текст
    Parameter, // имя параметра макета: в файле язык пуст, а текст — имя
    Template   // шаблон: текст с именами параметров в квадратных скобках
};

// Текст шаблона: имена параметров макета в квадратных скобках.
bool looksLikeTemplate(std::u16string_view text);

struct Cell {
    int format = 0; // 1-базный индекс в таблице форматов; 0 — формата нет
    CellFill fill = CellFill::Text;
    std::u16string text;       // текст ячейки (для Parameter — имя параметра)
    std::u16string language;   // язык локализованного текста; пусто у параметра
    std::u16string details;    // расшифровка (маркер, бит 4)
    std::u16string extra;      // дополнительная строка (маркер, бит 8)
    int dataFormat = 0;        // поле после локализованного текста; 0 — нет
    int rawMarker = 0;
    // Запись ячейки целиком, как в файле. Писатель выкладывает её, когда модель
    // маркер не понимает; правка текста очищает запись.
    std::u16string raw;

    std::u16string parameter() const {
        return fill == CellFill::Parameter ? text : std::u16string();
    }
    bool operator==(const Cell& other) const;
    bool operator!=(const Cell& other) const {
        return !(*this == other);
    }
};

// Маркер ячейки, который следует из её полей. Правка пересобирает запись из
// полей модели, и маркер получается по этому правилу (замер: текст — 16,
// с доп. строкой — 24, пустая — 0).
int cellMarker(const Cell& cell);

struct Row {
    int index = 0; // номер строки в документе
    int format = 0; // 1-базный индекс формата строки; 0 — нет
    std::vector<std::pair<int, Cell>> cells; // (номер колонки, ячейка)

    const Cell* cellAt(int column) const;
    bool operator==(const Row& other) const;
    bool operator!=(const Row& other) const {
        return !(*this == other);
    }
};

struct Merge {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    bool operator==(const Merge& other) const {
        return left == other.left && top == other.top && right == other.right &&
               bottom == other.bottom;
    }
};

// Группа колонок: у разных диапазонов строк могут быть разные ширины.
struct ColumnGroup {
    std::vector<std::pair<int, int>> columns; // (номер колонки, 1-базный индекс формата)
    std::u16string guid; // опознаватель группы; пусто — писатель выдаст новый

    bool operator==(const ColumnGroup& other) const {
        return columns == other.columns && guid == other.guid;
    }
};

// Именованная область макета (область строк, колонок или прямоугольник).
struct NamedArea {
    enum class Type {
        Rows,
        Columns,
        Rectangle,
        Unknown
    };

    std::u16string name;
    Type type = Type::Unknown;
    int left = -1;   // -1 — граница не задана (область строк/колонок)
    int top = -1;
    int right = -1;
    int bottom = -1;
    std::u16string guid; // опознаватель области; пусто — писатель выдаст новый

    bool hasRows() const {
        return top >= 0 && bottom >= 0;
    }
    bool hasColumns() const {
        return left >= 0 && right >= 0;
    }
    std::u16string boundsText() const;
    bool operator==(const NamedArea& other) const {
        return name == other.name && type == other.type && left == other.left &&
               top == other.top && right == other.right && bottom == other.bottom &&
               guid == other.guid;
    }
};

// Разрыв страницы.  В файле две таблицы: `verticalPageBreak` — разрыв по
// вертикали (страницы идут вниз, позиция — номер строки, которая начинает
// новую страницу), `horizontalPageBreak` — разрыв по колонкам (позиция —
// номер колонки).  Замер платформы 8.3.27: разрывы по строкам хранятся
// одиночными числами, по колонкам — парами (позиция, -1).  Второе поле пары
// в замерах всегда -1, поэтому оно сохраняется как есть (`extra`).
struct PageBreak {
    int position = 0;
    int extra = -1; // второе поле записи разрыва по колонкам

    bool operator==(const PageBreak& other) const {
        return position == other.position && extra == other.extra;
    }
};

// Группировка строк (или колонок): диапазон, который сворачивается в 1С.
// Поле `level` — число ранее объявленных группировок, пересекающихся с этой;
// платформа выводит его из порядка объявления (замер 2026-12-11: группы
// (0,9), (1,2) и (1,8), объявленные подряд, получили уровни 0, 1, 2), поэтому
// модель хранит уровень, а писатель пересчитывает его тем же правилом.
// Заголовок группировки (`title`) в записи — локализованная строка; флаг
// `expanded` — то, что 1С пишет как `<o>false</o>` для свёрнутой группы.
struct Grouping {
    int begin = 0;
    int end = 0; // последняя строка (колонка) диапазона, включительно
    int level = 0;
    bool expanded = true;
    std::u16string title;
    // Куда выводится заголовок: 0 — авто, 1 — в начале, 2 — в конце.
    int headerPlacement = 0;
    // Запись целиком: у незнакомых полей модель владеет только понятым.
    std::u16string raw;

    bool operator==(const Grouping& other) const {
        return begin == other.begin && end == other.end && level == other.level &&
               expanded == other.expanded && title == other.title &&
               headerPlacement == other.headerPlacement;
    }
};

// Уровень группировки по замеренному правилу платформы: число уже объявленных
// группировок, которые пересекаются с диапазоном [begin, end].
int groupingLevelFor(const std::vector<Grouping>& earlier, int begin, int end);
// Пересчитать уровни списка этим правилом (порядок объявления сохраняется).
void recomputeGroupingLevels(std::vector<Grouping>* groupings);

// Параметры печати макета (страница, ориентация, масштаб, поля).
struct PrintSettings {
    bool valid = false;
    std::u16string pageSize; // A3/A4/A5/Letter/...; пусто — по умолчанию
    int orientation = 1;     // 1 — книжная, 2 — альбомная
    int scale = 100;         // масштаб печати, %
    double topMarginMm = 10.0;
    double bottomMarginMm = 10.0;
    double leftMarginMm = 10.0;
    double rightMarginMm = 10.0;
    double headerMm = 10.0;
    double footerMm = 10.0;
    int pageWidthMm = 0;  // пользовательский размер страницы (если задан)
    int pageHeightMm = 0;

    // Параметры меняли операциями правки: нетронутый блок писатель оставляет
    // как пришёл, потому что набор записываемых ключей у платформы свой.
    bool edited = false;

    std::vector<std::pair<int, int>> extra; // нераспознанные пары ключ/значение

    bool operator==(const PrintSettings& other) const;
};

// Формат данных (число, дата): в файле отдельная таблица локализованных строк,
// на неё ссылаются форматы ячеек.
struct DataFormat {
    std::u16string language = u"ru";
    std::u16string pattern; // "ЧЦ=15; ЧДЦ=2", "ДФ=dd.MM.yyyy"
    std::u16string raw;     // запись целиком, как в файле
    bool edited = false;

    bool operator==(const DataFormat& other) const {
        return language == other.language && pattern == other.pattern && raw == other.raw;
    }
};

// Вид графического объекта.  Номера — как в файле (замер 2026-12-10: запись
// рисунка начинается с его номера: 1 линия, 2 прямоугольник, 3 надпись,
// 5 картинка; 4 в замерах не встречался — остаётся `Other`).
enum class DrawingKind {
    Line,      // 1
    Rectangle, // 2
    Text,      // 3 — надпись
    Picture,   // 5
    Other
};

// Номер вида в файле (0 — вид модели не известен).
int drawingTypeNumber(DrawingKind kind);
DrawingKind drawingKindFromNumber(int number);

// Картинка из таблицы картинок документа.  В файле запись таблицы содержит
// либо встроенные байты (PNG/JPEG/SVG) в виде `{#base64:…}`, либо ссылку на
// картинку платформы — тогда в записи стоит её опознаватель, а байтов нет.
// Замер платформы 8.3.27 на макетах БП: таблица идёт после цветов, запись
// встроенной картинки — `{4,3,{0},"",-1,-1,0,{ {#base64:…} }}`, ссылки —
// `{4,1,{0,<guid>},,-1,-1,1,0,}`.
struct Picture {
    std::vector<std::uint8_t> data; // встроенные байты; пусто у ссылки
    std::u16string ref;             // опознаватель картинки платформы
    std::u16string raw;             // запись таблицы целиком, как в файле
    bool edited = false;

    bool empty() const {
        return data.empty() && ref.empty();
    }
    bool operator==(const Picture& other) const {
        return data == other.data && ref == other.ref && raw == other.raw;
    }
    bool operator!=(const Picture& other) const {
        return !(*this == other);
    }
};

// Графический объект листа (линия, прямоугольник, надпись, картинка).
//
// Геометрия — клетка и смещение внутри неё: начало отсчитывается от
// левой/верхней границы начальной ячейки, конец — от левой/верхней границы
// конечной.  Замер платформы 8.3.27: горизонтальная линия в настоящем макете
// УТ записана как начало и конец в одной строке 21 со смещениями 0 — то есть
// смещение конца отсчитывается от верхней границы, а не от нижней; при
// измерении от нижней линия была бы наклонной.  Поэтому прямоугольник,
// покрывающий клетки A1:B3 целиком, хранится как начало A1 и конец в левом
// верхнем углу C4 (смещения 0): конец — это граница, до которой идёт рисунок.
// Единица смещения — 1/288 дюйма, как у высоты строки (1/3 пикселя при 96 dpi).
struct Drawing {
    DrawingKind kind = DrawingKind::Other;
    int colStart = 0;
    int rowStart = 0;
    int colEnd = 0;
    int rowEnd = 0;
    int offsetLeft = 0;
    int offsetTop = 0;
    int offsetRight = 0;
    int offsetBottom = 0;
    int format = 0;
    std::u16string text; // текст надписи (вид Text)
    int picture = -1;    // 1-базный индекс в таблице картинок
    // Как картинка вписана в рамку рисунка: 0 — реальный размер, 1 — растянуть.
    // Замер платформы 8.3.27 на макетах БП: у «растянуть» 1, у «реальный
    // размер» 0.  Других значений не встретилось; неизменённый рисунок
    // переносится записью `raw`, поэтому незнакомое значение не теряется.
    int pictureSize = 1;
    // Номер рисунка в документе; по нему на рисунок ссылаются именованные
    // элементы.  0 — номер выдаст писатель (наибольший занятый + 1).
    int id = 0;
    // Растягивать по содержимому (поле записи после номера, у надписей 1).
    bool autoSize = false;
    // Запись целиком: у графических объектов неизвестных видов модель владеет
    // только положением и форматом, остальное переносится отсюда.
    std::u16string raw;
    // Поля модели главнее `raw`: рисунок добавлен или изменён операциями
    // правки, и писатель собирает запись из полей.
    bool edited = false;

    // Последняя клетка, которую рисунок накрывает: при нулевом смещении конца
    // соседняя клетка только граница, а не покрытие.
    int coveredColumnEnd() const {
        return offsetRight == 0 ? colEnd - 1 : colEnd;
    }
    int coveredRowEnd() const {
        return offsetBottom == 0 ? rowEnd - 1 : rowEnd;
    }

    bool operator==(const Drawing& other) const;
};

// Место блока в корневом списке: дети [begin, end).
struct Block {
    int begin = -1;
    int end = -1;

    bool found() const {
        return begin >= 0;
    }
    int size() const {
        return found() && end > begin ? end - begin : 0;
    }
    void set(int beginIndex, int endIndex);
    bool operator==(const Block& other) const {
        return begin == other.begin && end == other.end;
    }
};

// Где в корневом списке стоят блоки документа. Читатель находит блоки по форме,
// писатель обязан выложить их на те же места, поэтому места запоминаются.
struct RootLayout {
    Block version;         // три числа версии в начале тела
    Block rows;            // число строк и записи строк
    Block defaultGroup;
    Block rowsCountAgain;  // число строк, продублированное после группы колонок
    Block extraGroups;     // число дополнительных групп и сами группы
    Block rowGroups;       // число пар «строка → группа» и пары
    Block drawings;
    Block merges;
    Block formats;
    Block fonts;
    Block dataFormats;
    Block colors;
    Block lines;
    Block pictures;
    Block namedAreas;
    Block printSettings;
    // Группировки и разрывы страниц: четыре блока сразу за рисунками —
    // `vg` (строки), `hg` (колонки), `verticalPageBreak` (строки) и
    // `horizontalPageBreak` (колонки) в том же порядке.
    Block rowGroupings;
    Block columnGroupings;
    Block rowBreaks;
    Block columnBreaks;
    int children = 0; // сколько детей у корня в исходном файле

    bool operator==(const RootLayout& other) const;
};

// Разобранный табличный документ MXL8.
struct Document {
    bool valid = false;
    int versionMajor = 0;
    int versionMinor = 0;
    int versionSub = 0;

    std::vector<Row> rows;
    std::vector<CellFormat> formats;
    std::vector<FontSpec> fonts;
    std::vector<LineStyle> lines;
    std::vector<Color> colors;
    std::vector<DataFormat> dataFormats;
    std::vector<Merge> merges;
    ColumnGroup defaultGroup;
    std::vector<ColumnGroup> extraGroups;
    std::vector<std::pair<int, int>> rowGroups; // (номер строки, индекс доп. группы)
    std::vector<NamedArea> namedAreas;
    PrintSettings printSettings;
    // Разрывы страниц: по строкам (страницы идут вниз) и по колонкам.
    std::vector<PageBreak> rowBreaks;
    std::vector<PageBreak> columnBreaks;
    // Группировки строк и колонок, в порядке объявления (он же — порядок
    // записи и порядок, из которого выводится уровень).
    std::vector<Grouping> rowGroupings;
    std::vector<Grouping> columnGroupings;
    std::vector<Drawing> drawings;
    std::vector<Picture> pictures;
    // Таблица картинок менялась операциями правки: писатель собирает её из
    // модели, а не переносит исходный блок байт в байт.
    bool picturesEdited = false;

    // Корневой список текстом, как пришёл из файла. Писатель собирает документ,
    // подменяя известные блоки (см. `layout`) в этом дереве, поэтому поля,
    // которых модель не знает (в замере индексы 4…14, 466…486, 587…606), встают
    // на свои места. Пусто — документ собран моделью из одного содержимого.
    // На содержание не влияет и в сравнении не участвует.
    std::u16string originalRoot;
    RootLayout layout;

    int rowCount() const {
        return static_cast<int>(rows.size());
    }
    int maxColumn() const;
    int maxRowIndex() const;

    // Формат по 1-базному индексу (0 → nullptr).
    const CellFormat* formatAt(int index1based) const;

    // RGB-цвет по 0-базному индексу; false для авто/стиля/отсутствия.
    bool colorAt(int index, std::uint32_t* rgb) const;

    // Действующая группа колонок для строки с данным номером.
    const ColumnGroup& groupForRow(int rowIndex) const;

    // Ячейка по номеру строки/колонки (без учёта объединений).
    const Cell* cellAt(int rowIndex, int column) const;

    // Верхняя-левая ячейка объединения, покрывающего (row, column).
    const Merge* mergeAt(int rowIndex, int column) const;

    // Формат данных по индексу записи (0 — nullptr).
    const DataFormat* dataFormatAt(int index) const;

    // Картинка по 1-базному индексу (0 и вне таблицы — nullptr).
    const Picture* pictureAt(int index1based) const;

    // Сравнение содержимого: текст, заполнение, параметры, размеры, области,
    // форматы, неизвестные поля. Урок §3.3.8: «потеря текста ловится».
    bool operator==(const Document& other) const;
    bool operator!=(const Document& other) const {
        return !(*this == other);
    }
};

} // namespace v8::mxl
