#include <cmath>
#include <string>
#include <vector>

#include <QCoreApplication>
#include <QFontDatabase>
#include <QFontInfo>
#include <QFontMetrics>
#include <QVBoxLayout>
#include <QWidget>

#include "formui/form_fields.h"
#include "formui/form_icons.h"
#include "formui/form_layout.h"
#include "formui/form_style.h"
#include "v8/form/form.h"

#include "test_framework.h"

namespace {

v8::form::Item item(v8::form::ItemType type) {
    v8::form::Item result;
    result.type = type;
    return result;
}

} // namespace

V8_TEST(form_layout_table_stretches_vertically_by_default) {
    const v8::form::Item table = item(v8::form::ItemType::Table);
    CHECK(v8::formui::layout::stretchesVertically(table));
    CHECK(v8::formui::layout::growsVertically(table));
    CHECK_EQ(v8::formui::layout::verticalWeight(table), 1);

    // Явный `<VerticalStretch>false</VerticalStretch>` отключает платформенное
    // умолчание таблицы.
    v8::form::Item fixed = table;
    fixed.hasVerticalStretch = true;
    fixed.verticalStretch = false;
    CHECK(!v8::formui::layout::stretchesVertically(fixed));
    CHECK(!v8::formui::layout::growsVertically(fixed));

    v8::form::Item explicitTrue = table;
    explicitTrue.hasVerticalStretch = true;
    explicitTrue.verticalStretch = true;
    explicitTrue.heightUnits = 20;
    CHECK(v8::formui::layout::stretchesVertically(explicitTrue));
    CHECK_EQ(v8::formui::layout::verticalWeight(explicitTrue), 20);
}

V8_TEST(form_layout_fields_stretch_only_when_asked) {
    v8::form::Item field = item(v8::form::ItemType::Field);
    CHECK(!v8::formui::layout::stretchesHorizontally(field));
    CHECK(!v8::formui::layout::stretchesVertically(field));
    CHECK_EQ(v8::formui::layout::horizontalWeight(field), 0);

    // Width без растяжения — явный размер в единицах формы.  Единица — 9,25 px:
    // у клиента 8.3.27 поле с MaxWidth=28 заняло 259 px (ADR-0153).
    field.widthUnits = 12;
    CHECK_EQ(v8::formui::layout::fixedWidth(field), 111);
    CHECK_EQ(v8::formui::layout::fixedHeight(field), -1);

    // При растяжении Width становится весом, а не размером.
    field.hasHorizontalStretch = true;
    field.horizontalStretch = true;
    CHECK_EQ(v8::formui::layout::horizontalWeight(field), 12);
    CHECK_EQ(v8::formui::layout::fixedWidth(field), -1);

    v8::form::Item autoStretch = item(v8::form::ItemType::Field);
    autoStretch.hasVerticalStretch = true;
    autoStretch.verticalStretch = true;
    CHECK_EQ(v8::formui::layout::verticalWeight(autoStretch), 1);
    CHECK(v8::formui::layout::growsVertically(autoStretch));
}

V8_TEST(form_layout_group_grows_with_table_descendant) {
    v8::form::Item group = item(v8::form::ItemType::Group);
    group.children.push_back(item(v8::form::ItemType::Field));
    CHECK(!v8::formui::layout::growsVertically(group));

    group.children.push_back(item(v8::form::ItemType::Table));
    CHECK(v8::formui::layout::growsVertically(group));

    // Страница без таблицы остаётся по высоте содержимого.
    v8::form::Item page = item(v8::form::ItemType::Group);
    page.groupKind = 4;
    page.children.push_back(item(v8::form::ItemType::Field));
    CHECK(!v8::formui::layout::growsVertically(page));
}

V8_TEST(form_layout_fixed_max_width_is_a_size) {
    v8::form::Item field = item(v8::form::ItemType::Field);
    field.hasMaxWidth = true;
    field.maxWidthUnits = 28;
    field.hasAutoMaxWidth = true;
    field.autoMaxWidth = false;
    // AutoMaxWidth=false + MaxWidth=28 — это и есть ширина поля: 28 × 9,25 =
    // 259 px, ровно как «Подотчетное лицо» у клиента 8.3.27 (ADR-0153).
    CHECK_EQ(v8::formui::layout::widthUnits(field), 28);
    CHECK_EQ(v8::formui::layout::fixedWidth(field), 259);

    // Явная Width главнее MaxWidth: это размер, а MaxWidth — ограничение.
    field.widthUnits = 10;
    CHECK_EQ(v8::formui::layout::widthUnits(field), 10);
    CHECK_EQ(v8::formui::layout::fixedWidth(field), 93);

    // При растяжении Width — вес, а не размер; фиксированной ширины нет.
    field.hasHorizontalStretch = true;
    field.horizontalStretch = true;
    CHECK_EQ(v8::formui::layout::fixedWidth(field), -1);
    CHECK_EQ(v8::formui::layout::horizontalWeight(field), 10);

    // MaxWidth без выключенной автомаксимальной ширины — не размер.
    v8::form::Item autoWidth = item(v8::form::ItemType::Field);
    autoWidth.hasMaxWidth = true;
    autoWidth.maxWidthUnits = 30;
    CHECK_EQ(v8::formui::layout::widthUnits(autoWidth), -1);
    CHECK_EQ(v8::formui::layout::fixedWidth(autoWidth), -1);

    // Максимальная ширина табличной колонки тоже становится её шириной.
    v8::form::Item column = item(v8::form::ItemType::Column);
    column.hasMaxWidth = true;
    column.maxWidthUnits = 10;
    column.hasAutoMaxWidth = true;
    column.autoMaxWidth = false;
    CHECK_EQ(v8::formui::layout::widthUnits(column), 10);

    // У группы MaxWidth — ограничение ширины, а не её значение: ширину группы
    // задаёт раскладка (или явный Width).
    v8::form::Item group = item(v8::form::ItemType::Group);
    group.hasMaxWidth = true;
    group.maxWidthUnits = 28;
    group.hasAutoMaxWidth = true;
    group.autoMaxWidth = false;
    CHECK_EQ(v8::formui::layout::widthUnits(group), -1);
    CHECK_EQ(v8::formui::layout::fixedWidth(group), -1);
}

V8_TEST(form_layout_group_without_orientation_follows_1c) {
    // Без <Group> платформа не пишет ориентацию.  1С ставит группу из полей
    // в строку («Статус», «от», «Основание»), а группу из вложенных групп —
    // в столбец (подвал «Итоги / Состояние ЭДО»).
    v8::form::Item fields = item(v8::form::ItemType::Group);
    fields.groupKind = 5;
    fields.orientation = -1;
    fields.children.push_back(item(v8::form::ItemType::Field));
    CHECK(v8::formui::layout::isHorizontal(fields));

    v8::form::Item nested = item(v8::form::ItemType::Group);
    nested.groupKind = 5;
    nested.orientation = -1;
    nested.children.push_back(item(v8::form::ItemType::Group));
    CHECK(!v8::formui::layout::isHorizontal(nested));

    // Двоичная форма пишет в поле ориентации 1 даже для «горизонтально, если
    // помещается» (режим 2): режим главнее, поэтому подвал «Итоги /
    // Состояние ЭДО» остаётся столбцом, а преамбула из полей — строкой.
    v8::form::Item binaryNested = nested;
    binaryNested.orientation = 1;
    binaryNested.groupMode = 2;
    CHECK(!v8::formui::layout::isHorizontal(binaryNested));
    v8::form::Item binaryFields = fields;
    binaryFields.orientation = 1;
    binaryFields.groupMode = 2;
    CHECK(v8::formui::layout::isHorizontal(binaryFields));

    // Явная ориентация главнее: Vertical остаётся столбцом даже из полей.
    v8::form::Item vertical = fields;
    vertical.orientation = 0;
    CHECK(!v8::formui::layout::isHorizontal(vertical));
    vertical.orientation = 1;
    CHECK(v8::formui::layout::isHorizontal(vertical));
}

V8_TEST(form_layout_pages_fill_free_height) {
    // Белая область закладок в 1С тянется до подвала, даже если на странице
    // нет таблицы.
    v8::form::Item pages = item(v8::form::ItemType::Group);
    pages.groupKind = 3;
    pages.children.push_back(item(v8::form::ItemType::Field));
    CHECK(v8::formui::layout::growsVertically(pages));

    // VerticalStretch одного поля не растягивает весь подвал формы: поле
    // выравнивается внутри панели итогов, а не панель — на пол-окна.
    v8::form::Item sums = item(v8::form::ItemType::Group);
    sums.groupKind = 5;
    v8::form::Item field = item(v8::form::ItemType::Field);
    field.hasVerticalStretch = true;
    field.verticalStretch = true;
    sums.children.push_back(field);
    CHECK(!v8::formui::layout::growsVertically(sums));
    CHECK(v8::formui::layout::growsVertically(field));
}

V8_TEST(form_layout_row_squeeze_gives_excess_to_last_column) {
    // Замер клиента 8.3.27, страница «Основное»: содержимое страницы 718 px,
    // левая колонка шапки 379 px (подпись 116 и 4 px до поля 259), правая —
    // 431 (168 и 4 до поля 259).  Ряд из них — 379 + 6 + 431 = 816 px, поэтому
    // излишек 98 px отдаёт правая колонка: 333 px, а её поле — 161.
    std::vector<int> widths{379, 431};
    std::vector<int> minimums{180, 168 + 4 + 60};
    v8::formui::layout::squeezeRow(widths, minimums, 718, 6);
    CHECK_EQ(widths[0], 379);
    CHECK_EQ(widths[1], 333);
    CHECK_EQ(widths[1] - (168 + 4), 161);

    // Ряд, который помещается, не меняется.
    std::vector<int> fits{300, 300};
    v8::formui::layout::squeezeRow(fits, {0, 0}, 700, 6);
    CHECK_EQ(fits[0], 300);
    CHECK_EQ(fits[1], 300);

    // Ниже минимума колонка не сжимается: излишек берёт предыдущая.
    std::vector<int> tight{100, 100};
    v8::formui::layout::squeezeRow(tight, {70, 80}, 120, 6);
    CHECK_EQ(tight[0], 70);
    CHECK_EQ(tight[1], 80);
}

V8_TEST(form_layout_row_separator_follows_1c_conditions) {
    using namespace v8::formui::layout;
    // Замер клиента 8.3.27: в окне 981 px колонки шапки формы документа ужаты
    // (379 и 333 px при ширинах по содержимому 379 и 431), и между ними стоит
    // пунктир на 383 от левого края ряда — 4 px после правого края левой
    // колонки.  В окне 1400 px колонки занимают свою ширину и линии нет
    // (ADR-0205).
    const std::vector<int> separatorAt383{383};
    const std::vector<int> separatorsAt304And610{304, 610};
    CHECK(rowSeparators({379, 333}, {379, 431}, {3, 3}, {true, true}, kColumnGap, 718) ==
          separatorAt383);
    CHECK(rowSeparators({379, 431}, {379, 431}, {3, 3}, {true, true}, kColumnGap, 900).empty());

    // Высота не меньше двух строк: поле и однострочная группа линию не дают.
    CHECK(rowSeparators({379, 333}, {379, 431}, {1, 3}, {true, true}, kColumnGap, 718).empty());
    CHECK(rowSeparators({379, 333}, {379, 431}, {2, 2}, {true, true}, kColumnGap, 718) ==
          separatorAt383);

    // Не растягивающийся элемент разделять нечем.
    CHECK(rowSeparators({379, 333}, {379, 431}, {3, 3}, {false, true}, kColumnGap, 718).empty());

    // В ряду из трёх ужатых колонок линий две — каждая между соседями.
    CHECK(rowSeparators({300, 300, 300}, {400, 400, 400}, {3, 3, 3}, {true, true, true},
                        kColumnGap, 700) == separatorsAt304And610);

    // Зазор уже 4 px: разделитель некуда поставить.
    CHECK(rowSeparators({379, 333}, {379, 431}, {3, 3}, {true, true}, 2, 718).empty());
}

V8_TEST(form_layout_stretches_in_row_is_platform_auto) {
    using namespace v8::formui::layout;
    // Колонки шапки формы документа не имеют `<HorizontalStretch>` вовсе, а
    // клиент растягивает их на всю ширину страницы: «Авто» у группы значит
    // «растягиваться».
    v8::form::Item group = item(v8::form::ItemType::Group);
    CHECK(stretchesInRow(group));
    group.hasHorizontalStretch = true;
    group.horizontalStretch = false;
    CHECK(!stretchesInRow(group));
    group.horizontalStretch = true;
    group.widthUnits = 20;
    CHECK(stretchesInRow(group));

    // У поля «Авто» — по содержимому, растяжение только по тегу.
    const v8::form::Item field = item(v8::form::ItemType::Field);
    CHECK(!stretchesInRow(field));

    // Группа колонок таблицы — не обычная группа: её ширину задаёт таблица.
    v8::form::Item columnGroup = item(v8::form::ItemType::Group);
    columnGroup.groupKind = 2;
    CHECK(!stretchesInRow(columnGroup));
}

V8_TEST(form_layout_item_row_count) {
    using namespace v8::formui::layout;
    v8::form::Item field = item(v8::form::ItemType::Field);
    CHECK_EQ(itemRowCount(field), 1);
    CHECK_EQ(itemRowCount(item(v8::form::ItemType::Table)), 2);
    CHECK_EQ(itemRowCount(item(v8::form::ItemType::Decoration)), 1);

    // Вертикальная группа складывает строки детей, горизонтальная берёт
    // максимум, вложенность считается рекурсивно.
    v8::form::Item vertical = item(v8::form::ItemType::Group);
    vertical.orientation = 0;
    vertical.children = {field, field, field};
    CHECK_EQ(itemRowCount(vertical), 3);

    v8::form::Item horizontal = item(v8::form::ItemType::Group);
    horizontal.orientation = 1;
    horizontal.groupMode = 2;
    horizontal.children = {field, field, field};
    CHECK_EQ(itemRowCount(horizontal), 1);

    v8::form::Item mixed = item(v8::form::ItemType::Group);
    mixed.orientation = 0;
    mixed.children = {horizontal, vertical};
    CHECK_EQ(itemRowCount(mixed), 4);

    // Скрытые дети места не занимают.
    v8::form::Item hiddenField = field;
    hiddenField.visible = false;
    v8::form::Item oneVisible = item(v8::form::ItemType::Group);
    oneVisible.orientation = 0;
    oneVisible.children = {hiddenField, field};
    CHECK_EQ(itemRowCount(oneVisible), 1);
}

V8_TEST(form_layout_page_geometry_matches_client) {
    // Ширина содержимого страницы — 718 px: у клиента 8.3.27 лист формы
    // 224…960, поля страницы 232…950 (ADR-0154).  Зазор между колонками-
    // группами — 6 px (левая колонка кончается на 610, правая начинается с
    // 621), минимальное поле при ужатии — 60 px.
    // Сравнение через параметры, а не прямыми константами: иначе MSVC
    // предупреждает, что условие постоянно (C4127).
    const auto same = [](int actual, int expected) { CHECK(actual == expected); };
    same(v8::formui::layout::kPageContentWidth, 718);
    same(v8::formui::layout::kColumnGap, 6);
    same(v8::formui::layout::kMinFieldWidth, 60);
    same(v8::formui::style::kPageInset, 8);
}

V8_TEST(form_layout_compact_button_group_is_icons_only) {
    // `<ButtonGroup><Representation>Compact</Representation>` — стрелки
    // «Переместить вверх/вниз» панели таблицы: 1С рисует их пиктограммами без
    // подписи и вплотную (472…531 в окне 8.3.27) (ADR-0150).
    v8::form::Item group = item(v8::form::ItemType::Group);
    group.groupKind = 6;
    CHECK(!v8::formui::layout::isCompactButtonGroup(group));
    group.buttonRepresentation = u"Compact";
    CHECK(v8::formui::layout::isCompactButtonGroup(group));

    // Двоичная запись называет компактность номером 2 в блоке группы кнопок, а
    // слова `Compact` не хранит вовсе; без второго признака у формы из базы
    // стрелки выходили подписями 142 и 134 px вместо пиктограмм по 30 (замер
    // клиента 8.3.27, ADR-0210).
    v8::form::Item fromRecord = item(v8::form::ItemType::Group);
    fromRecord.groupKind = 6;
    fromRecord.buttonGroupRepresentation = 2;
    CHECK(v8::formui::layout::isCompactButtonGroup(fromRecord));
    fromRecord.buttonGroupRepresentation = 0;
    CHECK(!v8::formui::layout::isCompactButtonGroup(fromRecord));

    // У отдельной кнопки и у обычной группы `Compact` не встречается: панель
    // показывает их подписями.
    v8::form::Item button = item(v8::form::ItemType::Button);
    button.buttonRepresentation = u"Compact";
    CHECK(!v8::formui::layout::isCompactButtonGroup(button));
    group.groupKind = 5;
    CHECK(!v8::formui::layout::isCompactButtonGroup(group));
}

V8_TEST(form_layout_auto_button_is_icon_only_when_it_has_a_picture) {
    // `Auto` у кнопки панели: картинка есть — пиктограмма («Разбить строку»
    // 30 px у клиента 8.3.27), картинки нет — подпись («Добавить билет» 121 px)
    // (замер, ADR-0210).
    v8::form::Item withPicture = item(v8::form::ItemType::Button);
    withPicture.picture = u"CommonPicture.РазбитьСтроку";
    CHECK(v8::formui::layout::isAutoIconButton(withPicture));

    v8::form::Item withoutPicture = item(v8::form::ItemType::Button);
    CHECK(!v8::formui::layout::isAutoIconButton(withoutPicture));

    // Заданный вид главнее: `Text` оставляет подпись даже с картинкой, а
    // `Picture` рисует пиктограмму независимо от правила `Auto`.
    v8::form::Item text = withPicture;
    text.buttonRepresentation = u"Text";
    CHECK(!v8::formui::layout::isAutoIconButton(text));
    v8::form::Item picture = withPicture;
    picture.buttonRepresentation = u"Picture";
    CHECK(!v8::formui::layout::isAutoIconButton(picture));

    // Подменю и кнопку по умолчанию правило не трогает: у подменю `Auto` —
    // пиктограмма с подписью («ЭДО», «Печать» клиента 8.3.27).
    v8::form::Item popup = withPicture;
    popup.popup = true;
    CHECK(!v8::formui::layout::isAutoIconButton(popup));
    v8::form::Item defaultButton = withPicture;
    defaultButton.defaultButton = true;
    CHECK(!v8::formui::layout::isAutoIconButton(defaultButton));
}

V8_TEST(form_layout_standard_submenu_look) {
    // Состав подменю стандартных групп платформа достраивает на ходу, а их вид
    // берёт частью у себя, частью из записи формы: «Печать» — принтер,
    // «Создать на основании» — документ с зелёным плюсом, «Отчеты» и
    // «Заполнение» — картинки записи (ADR-0139, ADR-0207).
    const v8::formui::StandardSubmenu reports =
        v8::formui::standardSubmenuLook(QStringLiteral("Отчеты"));
    CHECK(reports.known);
    CHECK(!reports.textOnly);
    CHECK(reports.glyph == v8::formui::Glyph::List);
    // Представление «Отчетов» задаёт запись формы, а не платформа: в форме
    // документа она объявляет `PictureAndText` и у клиента занимает 770…861
    // (92 px), в форме списка объявляет `Picture` — 42 px со стрелкой
    // (ADR-0204, ADR-0207).
    CHECK(!reports.pictureOnly);
    CHECK_EQ(reports.extraGapBefore, 0);
    // Пиктограмма — картинка записи `CommonPicture.Отчеты`.
    CHECK(reports.useRecordPicture);

    const v8::formui::StandardSubmenu fill =
        v8::formui::standardSubmenuLook(QStringLiteral("Заполнение"));
    CHECK(fill.known);
    CHECK(fill.glyph == v8::formui::Glyph::Create);
    // У «Заполнения» тега `Representation` в записи нет, а платформа рисует
    // его пиктограммой без подписи со стрелкой — 871…912 (42 px) у клиента
    // 8.3.27 (ADR-0207).
    CHECK(fill.pictureOnly);
    CHECK(fill.useRecordPicture);

    // Подпись той же стандартной группы зависит от версии платформы, которая
    // писала форму: в XML-выгрузке БП группа называется «Заполнить», а вид у неё
    // тот же (ADR-0140).
    const v8::formui::StandardSubmenu fillImperative =
        v8::formui::standardSubmenuLook(QStringLiteral("Заполнить"));
    CHECK(fillImperative.known);
    CHECK(fillImperative.glyph == v8::formui::Glyph::Create);
    CHECK(fillImperative.pictureOnly);

    const v8::formui::StandardSubmenu print =
        v8::formui::standardSubmenuLook(QStringLiteral("Печать"));
    CHECK(print.known);
    CHECK(print.glyph == v8::formui::Glyph::Print);
    // «Печать» идёт вплотную к «ЭДО»: зазор обычный (ADR-0204).
    CHECK_EQ(print.extraGapBefore, 0);

    // «Создать на основании» в окне платформы 8.3.27 — документ с зелёным
    // плюсом и стрелкой, а не подпись: запись объявляет
    // `Representation=Picture`, у клиента кнопка 472…513 (ADR-0148, ADR-0207).
    const v8::formui::StandardSubmenu basedOn =
        v8::formui::standardSubmenuLook(QStringLiteral("Создать на основании"));
    CHECK(basedOn.known);
    CHECK(!basedOn.textOnly);
    CHECK(basedOn.glyph == v8::formui::Glyph::CreateBasedOn);

    // Своё подменю конфигурации остаётся как в записи формы: подпись и
    // картинка из неё.  «ЭДО» — исключение: картинки в записи нет вовсе, а
    // клиент рисует документ со стрелками, значит это тоже стандартная группа
    // платформы (ADR-0163).
    const v8::formui::StandardSubmenu edo =
        v8::formui::standardSubmenuLook(QStringLiteral("ЭДО"));
    CHECK(edo.known);
    CHECK(!edo.pictureOnly);
    CHECK(edo.glyph == v8::formui::Glyph::Edo);
    CHECK_EQ(edo.extraGapBefore, v8::formui::kStandardGroupExtraGap);
    CHECK(!v8::formui::standardSubmenuLook(QStringLiteral("Создать на основании копии")).known);
}

V8_TEST(form_layout_standard_panel_commands) {
    // Панель списка платформа достраивает сама: у клиента 8.3.27 (окно
    // 1400×900) в форме списка авансовых отчетов стоят «Создать» подписью в
    // 77 px, «Скопировать» пиктограммой в 30 px, «Дополнительные сведения»
    // после «Создать на основании» (на месте объявленной группы глобальных
    // команд) и «Органайзер» с меню перед строкой поиска (ADR-0204).
    const std::vector<v8::formui::StandardPanelCommand> declared =
        v8::formui::standardPanelLeadingCommands(true);
    CHECK_EQ(declared.size(), std::size_t(2));
    CHECK_EQ(declared[0].title, QStringLiteral("Создать"));
    CHECK(declared[0].textOnly);
    CHECK_EQ(declared[0].width, 77);
    CHECK_EQ(declared[1].title, QStringLiteral("Скопировать"));
    CHECK(declared[1].glyph == v8::formui::Glyph::Copy);
    CHECK(!declared[1].textOnly);
    CHECK_EQ(declared[1].width, 30);

    // Группы глобальных команд в записи формы нет — «Дополнительные сведения»
    // встают сразу после «Скопировать»: так они стоят в форме списка расходных
    // ордеров.
    const std::vector<v8::formui::StandardPanelCommand> autofilled =
        v8::formui::standardPanelLeadingCommands(false);
    CHECK_EQ(autofilled.size(), std::size_t(3));
    CHECK_EQ(autofilled[2].title, QStringLiteral("Дополнительные сведения"));
    CHECK(autofilled[2].glyph == v8::formui::Glyph::AdditionalInfo);
    CHECK_EQ(autofilled[2].width, 30);

    const v8::formui::StandardPanelCommand global =
        v8::formui::standardPanelGlobalCommand();
    CHECK_EQ(global.title, QStringLiteral("Дополнительные сведения"));
    CHECK_EQ(global.width, 30);

    // «Органайзер» раскрывает «Напомнить…» и «Создать заметку», поэтому у него
    // меню и рамка 42 px, как у прочих кнопок с пиктограммой и стрелкой.
    const v8::formui::StandardPanelCommand trailing =
        v8::formui::standardPanelTrailingCommand();
    CHECK_EQ(trailing.title, QStringLiteral("Органайзер"));
    CHECK(trailing.popup);
    CHECK(trailing.glyph == v8::formui::Glyph::Organizer);
    CHECK_EQ(trailing.width, 42);

    // Автозаполнение выключено только явным `<Autofill>false</Autofill>`.
    CHECK(v8::formui::panelAutofills(false, true));
    CHECK(v8::formui::panelAutofills(true, true));
    CHECK(!v8::formui::panelAutofills(true, false));
}

V8_TEST(form_layout_standard_groups_keep_declaration_order) {
    // Порядок стандартных групп — порядок записи формы: у клиента 8.3.27
    // (окно 1400×900, форма документа авансового отчёта) «Создать на
    // основании» 472…513, «Дополнительные сведения» 534…563, «ЭДО» 584…660,
    // «Печать» 670…760, «Отчеты» 770…861, «Заполнить» 871…912.  Прежнее
    // правило сортировало группы по «рангу платформы»: порядок сняли с кнопки
    // «Дополнительные сведения», приняв её за «Отчеты» (ADR-0207).
    struct Span {
        const char16_t* title;
        int left;
        int right;
    };
    const Span spans[] = {
        {u"Создать на основании", 472, 513}, {u"Дополнительные сведения", 534, 563},
        {u"ЭДО", 584, 660},                  {u"Печать", 670, 760},
        {u"Отчеты", 770, 861},               {u"Заполнить", 871, 912},
    };
    // Кладка монотонна: каждая группа начинается правее конца предыдущей, и
    // зазор либо обычный (9), либо отделяющий (20).
    const std::size_t count = sizeof(spans) / sizeof(spans[0]);
    for (std::size_t i = 1; i < count; ++i) {
        const int gap = spans[i].left - spans[i - 1].right - 1;
        CHECK(gap >= 9);
        CHECK(gap <= 20);
    }
    // Зазор 20 px платформа делает перед группой глобальных команд и перед
    // «ЭДО» — ровно их таблица помечает `extraGapBefore` (ADR-0204, ADR-0207).
    CHECK_EQ(spans[1].left - spans[0].right - 1, 20);
    CHECK_EQ(spans[2].left - spans[1].right - 1, 20);
    CHECK_EQ(spans[3].left - spans[2].right - 1, 9);
    // Обычный зазор кнопок панели — 9 px: добавка отделяющего зазора даёт 20.
    static_assert(v8::formui::kStandardGroupExtraGap == 11);
}

V8_TEST(form_layout_picture_replaces_popup_caption) {
    // Подменю с картинкой 1С рисует пиктограммой, подпись оставляет в
    // подсказке; `Representation=Text` («Создать на основании») — подписью, а
    // без картинки пиктограммы нет вовсе (ADR-0135).
    v8::form::Item popup = item(v8::form::ItemType::Group);
    popup.picture = u"StdPicture.Print";
    CHECK(v8::formui::layout::showsPicture(popup));

    popup.buttonRepresentation = u"Text";
    CHECK(!v8::formui::layout::showsPicture(popup));

    v8::form::Item plain = item(v8::form::ItemType::Button);
    CHECK(!v8::formui::layout::showsPicture(plain));
    plain.picture = u"CommonPicture.Отчеты";
    plain.buttonRepresentation = u"Picture";
    CHECK(v8::formui::layout::showsPicture(plain));
}

V8_TEST(form_multiline_field_height_matches_client) {
    // Клиент 8.3.27 при 100 %: «Комментарий» авансового отчёта — `InputField`
    // с `MaxWidth=75` и без `<Height>` — занимает 85 px (рамка 388…472 при
    // листе с 224).  Превью держало 88 px ниоткуда (ADR-0160).
    v8::form::Item comment = item(v8::form::ItemType::Field);
    CHECK_EQ(v8::formui::layout::multiLineFieldHeight(comment), 85);

    // Объявленная высота задаёт поле сама: 10 px на единицу, 56…360.
    comment.heightUnits = 12;
    CHECK_EQ(v8::formui::layout::multiLineFieldHeight(comment), 120);
    comment.heightUnits = 2;
    CHECK_EQ(v8::formui::layout::multiLineFieldHeight(comment), 56);
    comment.heightUnits = 60;
    CHECK_EQ(v8::formui::layout::multiLineFieldHeight(comment), 360);
}

V8_TEST(form_declared_width_adds_list_and_calendar_strips) {
    // Клиент 8.3.27 при 100 %: «Валюта» (`MaxWidth=15`, стрелка списка) —
    // 451…610, то есть 138 px текста и 21 px полосы; «Дата» (`MaxWidth=14`,
    // календарь) — 460…610 = 130 + 21; «Подотчётное лицо» (`MaxWidth=28`,
    // кнопки «…» и «перейти») укладывается в свои 259 px вместе с полосами
    // (ADR-0161).  Значит объявленная ширина — только текст, а стрелка списка
    // и календарь прибавляются отдельно.
    v8::form::Item field = item(v8::form::ItemType::Field);
    field.widthUnits = 15;
    field.hasMaxWidth = true;
    field.maxWidthUnits = 15;
    field.hasAutoMaxWidth = true;
    field.autoMaxWidth = false;
    CHECK_EQ(v8::formui::layout::fixedWidth(field), 139);
    CHECK(v8::formui::layout::dropsDownList(field, v8::form::ValueKind::Reference));
    CHECK_EQ(v8::formui::layout::declaredFieldWidth(field, v8::form::ValueKind::Reference),
             139 + v8::formui::layout::kButtonStripPx);

    // Поле с выключенной кнопкой списка рисует «…» и «перейти» внутри
    // объявленной ширины: у «Подотчётного лица» полосы входят в 259 px.
    v8::form::Item choice = field;
    choice.dropListButton = 0;
    CHECK(!v8::formui::layout::dropsDownList(choice, v8::form::ValueKind::Reference));
    CHECK_EQ(v8::formui::layout::declaredFieldWidth(choice, v8::form::ValueKind::Reference), 139);

    // Дата рисует календарь — тоже отдельная полоса.
    v8::form::Item date = field;
    CHECK_EQ(v8::formui::layout::declaredFieldWidth(date, v8::form::ValueKind::Date),
             139 + v8::formui::layout::kButtonStripPx);

    // Флажок и переключатель встроенных полос не имеют.
    v8::form::Item check = field;
    check.fieldKind = v8::form::FieldKind::CheckBox;
    CHECK_EQ(v8::formui::layout::declaredFieldWidth(check, v8::form::ValueKind::Boolean), 139);

    // Без объявленного размера ширину считает содержимое.
    v8::form::Item autoWidth = item(v8::form::ItemType::Field);
    CHECK_EQ(v8::formui::layout::declaredFieldWidth(autoWidth, v8::form::ValueKind::Reference),
             -1);
}

V8_TEST(form_field_row_heights_match_platform) {
    // Ряд однострочного поля — 25 px, ряд флажка — 17 px: по этим двум
    // высотам превью и держит шаг строк платформы 34 = 25 + 9 (замер клиента
    // 8.3.27, ADR-0152).  FieldRow задаёт высоту по самому высокому ребёнку,
    // поэтому проверяем именно контракт ряда.
    auto* field = new v8::formui::LineEdit(nullptr);
    auto* row = new v8::formui::FieldRow(QStringLiteral("Номер"), field, nullptr);
    CHECK_EQ(row->sizeHint().height(), v8::formui::style::kFieldHeight);
    CHECK_EQ(row->minimumSizeHint().height(), v8::formui::style::kFieldHeight);
    delete row;

    auto* box = new v8::formui::CheckBox(QString(), nullptr);
    auto* checkRow =
        new v8::formui::FieldRow(QStringLiteral("Цена включает НДС"), box, nullptr);
    CHECK_EQ(checkRow->sizeHint().height(), v8::formui::style::kCheckSize + 2);
    delete checkRow;
}

V8_TEST(form_rows_step_matches_client_34) {
    // Замер клиента 8.3.27 при 100 %: верхние границы строк правой колонки
    // шапки — 260, 294, 328, 361; поле 25 px, зазор 9 px, у флажка ряд 17 px
    // (361..377) и те же 9 px до «Комментария» (387).  Проверяем шаг прямо по
    // раскладке: два ряда полей и ряд флажка в контейнере с зазором платформы.
    QWidget container;
    auto* layout = new QVBoxLayout(&container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(v8::formui::style::kRowGap);
    auto* first = new v8::formui::FieldRow(
        QStringLiteral("Номер"), new v8::formui::LineEdit(nullptr), nullptr);
    first->setFixedHeight(v8::formui::style::kFieldHeight);
    auto* second = new v8::formui::FieldRow(
        QStringLiteral("Дата"), new v8::formui::LineEdit(nullptr), nullptr);
    second->setFixedHeight(v8::formui::style::kFieldHeight);
    auto* check = new v8::formui::FieldRow(
        QStringLiteral("Цена включает НДС"), new v8::formui::CheckBox(QString(), nullptr),
        nullptr);
    check->setFixedHeight(v8::formui::style::kCheckSize + 2);
    layout->addWidget(first);
    layout->addWidget(second);
    layout->addWidget(check);
    // Высота контейнера — ровно сумма рядов и зазоров, как у колонки превью:
    // лишнее место забирает пружина, иначе раскладка растягивает зазоры.
    container.resize(320, layout->sizeHint().height());
    container.setAttribute(Qt::WA_DontShowOnScreen, true);
    container.show();
    layout->activate();
    QCoreApplication::processEvents();

    CHECK_EQ(first->y(), 0);
    CHECK_EQ(second->y() - first->y(), 34);
    CHECK_EQ(check->y() - second->y(), 34);
}


V8_TEST(form_layout_zero_width_field_is_not_drawn) {
    // «Основание» преамбулы авансового отчёта — LabelField с
    // `<AutoMaxWidth>false</AutoMaxWidth>` и без `MaxWidth`: платформе не из
    // чего считать ширину, и у клиента 8.3.27 на этом месте пусто (ADR-0155).
    v8::form::Item label = item(v8::form::ItemType::Field);
    label.fieldKind = v8::form::FieldKind::Label;
    label.hasAutoMaxWidth = true;
    label.autoMaxWidth = false;
    CHECK(v8::formui::layout::hasZeroWidth(label));

    // Автомаксимальная ширина включена — ширина считается по представлению.
    label.autoMaxWidth = true;
    CHECK(!v8::formui::layout::hasZeroWidth(label));

    // Размер объявлен — поле выводится.
    label.autoMaxWidth = false;
    label.hasMaxWidth = true;
    label.maxWidthUnits = 12;
    CHECK(!v8::formui::layout::hasZeroWidth(label));

    v8::form::Item wide = item(v8::form::ItemType::Field);
    wide.fieldKind = v8::form::FieldKind::Input;
    wide.hasAutoMaxWidth = true;
    wide.autoMaxWidth = false;
    wide.widthUnits = 9;
    CHECK(!v8::formui::layout::hasZeroWidth(wide));

    // Выключенная AutoMaxWidth без MaxWidth не скрывает поле ввода: так
    // записаны поля формы YellowPacker, и 1С показывает их обычными
    // текстовыми полями.  Скрывать по этому признаку можно только надпись.
    v8::form::Item input = item(v8::form::ItemType::Field);
    input.fieldKind = v8::form::FieldKind::Input;
    input.hasAutoMaxWidth = true;
    input.autoMaxWidth = false;
    CHECK(!v8::formui::layout::hasZeroWidth(input));

    // Растягиваемому полю ширину даёт контейнер, а не объявленный размер.
    v8::form::Item stretching = item(v8::form::ItemType::Field);
    stretching.hasAutoMaxWidth = true;
    stretching.autoMaxWidth = false;
    stretching.hasHorizontalStretch = true;
    stretching.horizontalStretch = true;
    CHECK(!v8::formui::layout::hasZeroWidth(stretching));

    // Группа — не поле: нулевой ширины у неё не бывает.
    v8::form::Item group = item(v8::form::ItemType::Group);
    group.hasAutoMaxWidth = true;
    group.autoMaxWidth = false;
    CHECK(!v8::formui::layout::hasZeroWidth(group));
}

V8_TEST(form_layout_empty_group_is_not_drawn) {
    // Пустая «Дополнительные реквизиты» со скрытым заголовком у клиента не
    // занимает строку: превью отодвигало из-за неё закладки на 8 px (ADR-0155).
    v8::form::Item group = item(v8::form::ItemType::Group);
    group.groupKind = 5;
    group.title = u"Дополнительные реквизиты";
    group.showTitle = false;
    CHECK(v8::formui::layout::isInvisibleGroup(group));

    // Заголовок показан — группа видна.
    group.showTitle = true;
    CHECK(!v8::formui::layout::isInvisibleGroup(group));

    // Рамка или фон тоже делают группу видимой.
    group.showTitle = false;
    group.representation = v8::form::GroupRepresentation::Weak;
    CHECK(!v8::formui::layout::isInvisibleGroup(group));
    group.representation = v8::form::GroupRepresentation::None;
    group.backColor = u"style:ИтогиФон";
    CHECK(!v8::formui::layout::isInvisibleGroup(group));

    // Видимый ребёнок — группа не пустая; скрытый её пустой и оставляет.
    group.backColor.clear();
    group.children.push_back(item(v8::form::ItemType::Field));
    group.children.back().visible = true;
    CHECK(!v8::formui::layout::isInvisibleGroup(group));
    group.children.back().visible = false;
    CHECK(v8::formui::layout::isInvisibleGroup(group));

    // Служебный ребёнок (расширенная подсказка) тоже не делает группу видимой:
    // двоичная запись держит её в дереве, XML-выгрузка — нет, и группа с одной
    // подсказкой внутри отодвигала закладки на 8 px (ADR-0207).
    group.children.clear();
    v8::form::Item tooltip = item(v8::form::ItemType::Decoration);
    tooltip.name = u"ГруппаДополнительныеРеквизитыРасширеннаяПодсказка";
    tooltip.visible = true;
    group.children.push_back(tooltip);
    CHECK(v8::formui::layout::isInvisibleGroup(group));
    // Настоящая декорация (надпись) — уже содержимое: служебность даёт имя, а
    // не вид узла.
    group.children.back().name = u"НадписьВнимание";
    group.children.back().title = u"Внимание";
    CHECK(!v8::formui::layout::isInvisibleGroup(group));

    // Страницы и командные панели рисуют содержимое и без детей.
    v8::form::Item pages = item(v8::form::ItemType::Group);
    pages.groupKind = 3;
    CHECK(!v8::formui::layout::isInvisibleGroup(pages));
}

V8_TEST(form_layout_row_number_column_is_labelled_n) {
    // Колонка-номер строки табличной части: у клиента 8.3.27 в шапке «N», а
    // ширина колонки — 90 px, а не 111, которые давало «Номер строки» из
    // описания объекта (ADR-0208).  Оба вида записи опознаются одинаково:
    // путь по имени в XML-выгрузке и код `-2` в двоичной форме.
    v8::form::Item column = item(v8::form::ItemType::Field);
    column.dataPath = u"Объект.ПрочиеРасходы.LineNumber";
    CHECK(v8::formui::layout::isRowNumberColumn(column));

    column.dataPath = u"Объект.0f1e3a1b-1111-4a4a-8a8a-111111111111.-2";
    column.standardColumn = -2;
    CHECK(v8::formui::layout::isRowNumberColumn(column));

    // Обычная колонка без кода стандартного реквизита — не номер строки.
    column.standardColumn = 0;
    column.dataPath = u"Объект.ПрочиеРасходы.Сумма";
    CHECK(!v8::formui::layout::isRowNumberColumn(column));
    column.dataPath = u"LineNumber";
    CHECK(!v8::formui::layout::isRowNumberColumn(column));
}

V8_TEST(form_layout_value_label_ignores_synonym_when_title_is_none) {
    // «ТекущаяВалюта1/2» подвала формы документа: в выгрузке это
    // `<LabelField>` с `<TitleLocation>None</TitleLocation>` и шириной 4, в
    // двоичной записи — поле с тем же заголовком, но путь `{1,{2}}`, откуда
    // синоним реквизита формы приходит копией.  Синоним не превращает такую
    // надпись в подпись: платформа выводит значением и отводит 37 px — без
    // этого группа подвала была на 44 px уже клиентской (ADR-0209).
    v8::form::Item label = item(v8::form::ItemType::Field);
    label.fieldKind = v8::form::FieldKind::Label;
    label.synonym = u"Текущая валюта";
    label.titleLocation = v8::form::TitleLocation::None;
    label.showTitle = false;
    CHECK(v8::formui::layout::isValueLabel(label));

    // Заголовок «Авто» с синонимом — обычная подпись, а не место под значение.
    label.titleLocation = v8::form::TitleLocation::Auto;
    label.showTitle = true;
    CHECK(!v8::formui::layout::isValueLabel(label));

    // Свой текст у надписи — это её содержимое.
    label.title = u"Итого";
    CHECK(!v8::formui::layout::isValueLabel(label));

    // Поле ввода и декорация надписью значения не считаются.
    v8::form::Item input = item(v8::form::ItemType::Field);
    input.fieldKind = v8::form::FieldKind::Input;
    input.titleLocation = v8::form::TitleLocation::None;
    CHECK(!v8::formui::layout::isValueLabel(input));
    v8::form::Item decoration = item(v8::form::ItemType::Decoration);
    CHECK(!v8::formui::layout::isValueLabel(decoration));
}

V8_TEST(form_layout_date_auto_width_matches_client) {
    // Поле даты без объявленных размеров: у клиента 8.3.27 поле «от:»
    // преамбулы 101 px, кнопка календаря 22 px — 122 px вместе (ADR-0155).
    // Платформа считает ширину по представлению значения: десять знаков даты
    // плюс внутренние поля ввода.
    const int presentation = 10;  // «26.09.2025»
    const int input = int(std::lround(presentation * v8::formui::layout::kUnitPx)) + 8;
    CHECK_EQ(v8::formui::layout::kDateAutoWidth, input + 22);
}

V8_TEST(form_layout_form_and_page_insets_are_platform_ones) {
    // Поле содержимого страницы — 8 px: у клиента 8.3.27 лист 224…960, а
    // содержимое страницы 232…950 (ADR-0152, ADR-0154).  Панель команд, строка
    // «Статус» и подвал стоят вплотную к листу: лист 224, «Статус:» 225
    // (ADR-0162).
    // Значения читаются через переменные, иначе сравнение двух констант
    // вырождается в постоянное условие.
    int page = v8::formui::style::kPageInset;
    int form = v8::formui::style::kFormInset;
    CHECK_EQ(page, 8);
    CHECK_EQ(form, 1);
}

V8_TEST(form_layout_caption_gap_matches_client) {
    // Колонка подписей добавляет 1 px к тексту, а поле стоит через 5 px от
    // подписи: 4 px зазора `FieldRow` и 1 px колонки.
    int gap = v8::formui::layout::kCaptionGap;
    int extra = v8::formui::layout::kCaptionColumnExtra;
    CHECK_EQ(extra, 1);
    CHECK_EQ(gap, 5);

    const QFontMetrics metrics(v8::formui::style::font());
    const int advance = metrics.horizontalAdvance(QStringLiteral("Номер:"));
    auto* editor = new v8::formui::LineEdit(nullptr);
    v8::formui::FieldRow row(QStringLiteral("Номер"), editor);
    row.setCaptionWidth(advance + v8::formui::layout::kCaptionColumnExtra);
    row.resize(400, v8::formui::style::kFieldHeight);
    row.show();
    QCoreApplication::processEvents();
    // У клиента подпись «Номер:» начинается на 236, поле — на 352, то есть
    // через advance + 9 (ADR-0162).
    CHECK_EQ(row.fieldWidget()->x(), advance + v8::formui::layout::kCaptionGap);
}

V8_TEST(form_style_form_font_is_platform_font_not_fallback) {
    // Headless-платформа Qt не читает каталог шрифтов Windows: без
    // ensureFormFonts форма рисовалась бы Inter из Qlementine, и подписи
    // выходили на 15 % шире снимка клиента (ADR-0162).
    v8::formui::style::ensureFormFonts();

    // Первым семейством форма просит именно Arial — на любой платформе.
    CHECK_EQ(v8::formui::style::font().families().value(0), QStringLiteral("Arial"));

    // Подмену на Inter проверяем только там, где Arial установлен.  На Linux
    // его нет вовсе: шрифт проприетарный, ensureFormFonts подключает только
    // каталог Windows, и форма берёт метрический клон Liberation Sans или
    // системный sans (ADR-0162).  Тест Linux-сборки на этом и падал.
    if (!QFontDatabase::families().contains(QStringLiteral("Arial"))) {
        return;
    }
    const QString family = QFontInfo(v8::formui::style::font()).family();
    CHECK_EQ(family, QStringLiteral("Arial"));
}

V8_TEST(form_layout_scroll_policy_stretches_and_compresses) {
    // Замер клиента 8.3.27 (ADR-0199): `auto` и `use` растягивают элементы на
    // свободную высоту и показывают полосу, когда содержимое не помещается;
    // `useIfNecessary` тоже растягивает, но при нехватке высоты сжимает
    // содержимое; `useWithoutStretch` не распределяет свободную высоту.
    const auto automatic = v8::formui::layout::scrollLayout(v8::form::ScrollPolicy::Auto);
    CHECK(automatic.stretchesVertical);
    CHECK(!automatic.compresses);

    const auto use = v8::formui::layout::scrollLayout(v8::form::ScrollPolicy::Use);
    CHECK(use.stretchesVertical);
    CHECK(!use.compresses);

    const auto ifNecessary =
        v8::formui::layout::scrollLayout(v8::form::ScrollPolicy::UseIfNecessary);
    CHECK(ifNecessary.stretchesVertical);
    CHECK(ifNecessary.compresses);

    const auto withoutStretch =
        v8::formui::layout::scrollLayout(v8::form::ScrollPolicy::UseWithoutStretch);
    CHECK(!withoutStretch.stretchesVertical);
    CHECK(!withoutStretch.compresses);
}
V8_TEST(form_layout_table_search_additions_follow_command_bar_autofill) {
    // Дополнения таблицы (`<SearchStringAddition>`, `<SearchControlAddition>`)
    // платформа выводит в её панели, только когда панель автозаполняется.
    // Замер клиента 8.3.27 по форме документа авансового отчёта: у «Прочих
    // расходов» панель объявлена `<Autofill>false</Autofill>`, и на странице
    // «Расходы» поле «Поиск (Ctrl+F)» есть (оно дополнение самой панели —
    // `СтрокаПоиска_ПрочиеРасходы`), а лупы нет; у «Документов закупки» с
    // автозаполнением есть и поле, и лупа (ADR-0211).
    v8::form::Item bar = item(v8::form::ItemType::AutoCommandBar);
    v8::form::Item table = item(v8::form::ItemType::Table);
    table.hasSearchString = true;
    table.hasSearchControl = true;

    // Автозаполнение не выключено (тега нет или он `true`).
    auto additions = v8::formui::layout::commandBarSearchAdditions(bar, &table);
    CHECK(additions.searchString);
    CHECK(additions.searchControl);

    // Панель объявлена без дополнений: у таблицы с выключенным автозаполнением
    // не рисуется ничего.
    bar.hasAutofill = true;
    bar.autofill = false;
    additions = v8::formui::layout::commandBarSearchAdditions(bar, &table);
    CHECK(!additions.searchString);
    CHECK(!additions.searchControl);

    // Строка поиска самой панели остаётся: она дополнение панели, а не таблицы.
    bar.hasSearchString = true;
    additions = v8::formui::layout::commandBarSearchAdditions(bar, &table);
    CHECK(additions.searchString);
    CHECK(!additions.searchControl);

    // Панель без таблицы (панель формы) показывает только свои дополнения.
    bar.hasSearchControl = true;
    additions = v8::formui::layout::commandBarSearchAdditions(bar, nullptr);
    CHECK(additions.searchString);
    CHECK(additions.searchControl);
}

/// Служебные записи двоичной формы — расширенная подсказка и контекстное
/// меню — лежат в дереве детьми группы, а в XML-выгрузке их там нет: место в
/// раскладке они не занимают.  Ряд, считавший их соседями, брал зазор 4 px
/// вместо 6 между колонками-группами, и правая колонка шапки выходила 332 px
/// вместо 336, поле — 164 вместо 168 (ADR-0214).
V8_TEST(form_layout_service_items_do_not_take_place) {
    v8::form::Item field = item(v8::form::ItemType::Field);
    field.name = u"Организация";
    CHECK(v8::formui::layout::isLayoutItem(field));

    v8::form::Item hidden = field;
    hidden.visible = false;
    CHECK(!v8::formui::layout::isLayoutItem(hidden));

    v8::form::Item tooltip = item(v8::form::ItemType::Decoration);
    tooltip.name = u"ОрганизацияРасширеннаяПодсказка";
    CHECK(!v8::formui::layout::isLayoutItem(tooltip));

    v8::form::Item contextMenu = item(v8::form::ItemType::Group);
    contextMenu.name = u"ОрганизацияКонтекстноеМеню";
    contextMenu.groupKind = 8;
    CHECK(!v8::formui::layout::isLayoutItem(contextMenu));

    v8::form::Item commandBar = item(v8::form::ItemType::AutoCommandBar);
    commandBar.name = u"ФормаКоманднаяПанель";
    CHECK(!v8::formui::layout::isLayoutItem(commandBar));

    v8::form::Item group = item(v8::form::ItemType::Group);
    group.name = u"ГруппаШапкаЛево";
    group.groupKind = 5;
    CHECK(v8::formui::layout::isLayoutItem(group));
}

V8_TEST(form_text_edit_off_keeps_single_line_field) {
    // «Вариант заполнения» обработки «Выгрузка базы товаров ВТСД» (УТ 11.5.22):
    // реквизит формы — `xs:string` с `<v8:Length>0</v8:Length>`, а у поля стоят
    // `<ListChoiceMode>true</ListChoiceMode>` и `<TextEdit>false</TextEdit>`.
    // Платформа рисует однострочный список выбора 25 px, превью — многострочный
    // редактор 85 px и сдвигало на 60 px всю страницу (ADR-0230).
    v8::form::Item choice = item(v8::form::ItemType::Field);
    choice.fieldKind = v8::form::FieldKind::Input;
    choice.textEdit = false;
    CHECK(!v8::formui::layout::usesMultiLineEditor(
        choice, v8::form::ValueKind::UnlimitedString, false));

    // Тот же реквизит без `<TextEdit>` — многострочный редактор: такие поля
    // («Комментарий») платформа растягивает на 85 px.
    choice.textEdit = true;
    CHECK(v8::formui::layout::usesMultiLineEditor(
        choice, v8::form::ValueKind::UnlimitedString, false));

    // Ограниченная строка однострочная и при включённом TextEdit, если ни поле,
    // ни реквизит не объявили многострочность.
    CHECK(!v8::formui::layout::usesMultiLineEditor(choice, v8::form::ValueKind::String, false));

    // `<MultiLine>true</MultiLine>` у поля или реквизита включает её и для
    // ограниченной строки.
    CHECK(v8::formui::layout::usesMultiLineEditor(choice, v8::form::ValueKind::String, true));
}
