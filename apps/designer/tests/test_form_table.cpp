#include <QColor>
#include <QImage>
#include <QPixmap>
#include <QPoint>
#include <QString>
#include <QStringList>

#include <vector>

#include "formui/form_style.h"
#include "formui/form_table.h"

#include "test_framework.h"

namespace {

v8::formui::TableHeader* headerOf(v8::formui::Table& table) {
    return static_cast<v8::formui::TableHeader*>(table.horizontalHeader());
}

} // namespace

V8_TEST(form_table_column_group_adds_header_band) {
    // Группа колонок 1С подписывает полосой над шапкой: без неё колонки
    // «Номер»/«Дата» в таблице выглядели обычными (ADR-0134).
    v8::formui::Table table;
    table.setColumnCount(4);
    table.setHorizontalHeaderLabels({QStringLiteral("Номер"), QStringLiteral("Дата"),
                                     QStringLiteral("Сумма"), QStringLiteral("Итого")});
    CHECK_EQ(headerOf(table)->bandHeight(), 0);
    CHECK_EQ(table.horizontalHeader()->height(), v8::formui::style::kTableHeaderHeight);

    table.setColumnGroups(
        {{QStringLiteral("Документ, подтверждающий расходы"), 0, 2, 0}});
    CHECK_EQ(headerOf(table)->bandHeight(), v8::formui::style::kTableGroupHeaderHeight);
    CHECK_EQ(table.horizontalHeader()->height(),
             v8::formui::style::kTableHeaderHeight +
                 v8::formui::style::kTableGroupHeaderHeight);
}

V8_TEST(form_table_nested_column_groups_take_two_bands) {
    // Вложенная группа встаёт второй полосой выше внешней.
    v8::formui::Table table;
    table.setColumnCount(3);
    table.setColumnGroups({{QStringLiteral("НДС"), 0, 3, 0},
                           {QStringLiteral("Ставка и сумма"), 0, 2, 1}});
    CHECK_EQ(headerOf(table)->bandHeight(),
             2 * v8::formui::style::kTableGroupHeaderHeight);
    CHECK_EQ(table.sizeHint().height(),
             v8::formui::style::kTableHeaderHeight +
                 2 * v8::formui::style::kTableGroupHeaderHeight +
                 3 * v8::formui::style::kTableRowHeight + 2);

    // Пустой список снимает полосы: шапка возвращается к одной строке.
    table.setColumnGroups({});
    CHECK_EQ(headerOf(table)->bandHeight(), 0);
    CHECK_EQ(table.horizontalHeader()->height(), v8::formui::style::kTableHeaderHeight);
}

namespace {

int totalWidth(const v8::formui::Table& table) {
    int total = 0;
    for (int index = 0; index < table.columnCount(); ++index) {
        total += table.columnWidth(index);
    }
    return total;
}

} // namespace

V8_TEST(form_table_columns_fill_width_and_keep_explicit_sizes) {
    // Явная Width колонки — размер, остальные делят свободное место: так
    // таблица из нескольких колонок занимает страницу целиком (ADR-0134).
    v8::formui::Table table;
    table.setColumnCount(3);
    table.setHorizontalHeaderLabels({QStringLiteral("Номер"), QStringLiteral("Контрагент"),
                                     QStringLiteral("Сумма")});
    table.setColumnSizes({{200, false}, {0, true}, {0, true}});
    table.resize(600, 200);

    CHECK_EQ(table.columnWidth(0), 200);
    const int available = table.viewport()->width();
    CHECK(totalWidth(table) >= available - 2);
    CHECK(totalWidth(table) <= available + 2);
}

V8_TEST(form_table_wide_columns_do_not_shrink_below_auto_width) {
    // Десяток колонок не сжимается до трёх букв: колонки остаются
    // читаемыми, а таблица уходит в горизонтальную прокрутку.
    v8::formui::Table table;
    table.setColumnCount(12);
    QStringList headers;
    for (int index = 0; index < 12; ++index) {
        headers << QStringLiteral("Цель выдачи (Статья ДДС)");
    }
    table.setHorizontalHeaderLabels(headers);
    std::vector<v8::formui::ColumnSize> sizes(12, {0, true});
    table.setColumnSizes(sizes);
    table.resize(400, 200);

    for (int index = 0; index < 12; ++index) {
        CHECK(table.columnWidth(index) >= 90);
    }
    CHECK(totalWidth(table) > table.viewport()->width());
}

V8_TEST(form_table_narrow_columns_keep_their_width) {
    // Колонка-значок (поле-картинка без подписи) и объявленная узкая колонка
    // не раздуваются до минимума секции шапки: у стиля он 44 px, а у 1С
    // колонка значка и «Width» в 4 единицы уже этого.
    v8::formui::Table table;
    table.setColumnCount(3);
    table.setHorizontalHeaderLabels(
        {QStringLiteral("N"), QString(), QStringLiteral("Поставщик")});
    table.setColumnSizes({{0, true}, {v8::formui::style::kIconColumnWidth, false},
                          {40, false}});
    table.resize(600, 200);

    CHECK_EQ(table.columnWidth(1), v8::formui::style::kIconColumnWidth);
    CHECK_EQ(table.columnWidth(2), 40);
}

V8_TEST(form_table_header_picture_is_drawn_instead_of_title) {
    // Картинка шапки поля-картинки (`<HeaderPicture>`): 1С ставит пиктограмму
    // по центру ячейки, а подписи у такой колонки нет.  Проверяется цветом
    // пикселя в центре первой ячейки шапки (ADR-0157).
    v8::formui::Table table;
    table.setColumnCount(2);
    table.setHorizontalHeaderLabels({QString(), QStringLiteral("Поставщик")});
    table.setColumnSizes({{v8::formui::style::kIconColumnWidth, false}, {120, false}});
    QPixmap icon(16, 16);
    icon.fill(QColor(Qt::magenta));
    table.setColumnHeaderPictures({icon, QPixmap()});
    table.resize(400, 200);

    const QImage shot = headerOf(table)->grab().toImage();
    CHECK(!shot.isNull());
    if (shot.isNull()) {
        return;
    }
    const QPoint center(table.columnWidth(0) / 2, shot.height() / 2);
    const QColor painted = shot.pixelColor(center);
    CHECK(painted.red() > 200);
    CHECK(painted.green() < 80);
    CHECK(painted.blue() > 200);
}

V8_TEST(form_table_column_frames_follow_header) {
    // Рамки колонок для таблицы раскладки: колонка опознаётся именем элемента
    // формы, а не подписью шапки, и её x/ширина — те же, что нарисованы.
    v8::formui::Table table;
    table.setColumnCount(3);
    table.setHorizontalHeaderLabels({QStringLiteral("Номер"), QString(),
                                     QStringLiteral("Сумма")});
    table.setColumnNames({u"НомерВходящегоДокумента", u"ИнойДокумент",
                          u"Сумма"});
    table.setColumnSizes({{120, false}, {80, false}, {90, false}});
    table.resize(600, 200);

    const std::vector<v8::formui::ColumnFrame> frames = table.columnFrames();
    CHECK_EQ(frames.size(), std::size_t(3));
    CHECK(frames[0].name == u"НомерВходящегоДокумента");
    CHECK_EQ(frames[0].title, QStringLiteral("Номер"));
    // Колонка-значок без `<Title>`: имя есть, подписи нет — сверять её можно
    // только по имени.
    CHECK(frames[1].name == u"ИнойДокумент");
    CHECK_EQ(frames[1].title, QString());
    int x = 0;
    for (std::size_t index = 0; index < frames.size(); ++index) {
        CHECK_EQ(frames[index].x, x);
        CHECK_EQ(frames[index].width, table.columnWidth(int(index)));
        x += frames[index].width;
    }
}
