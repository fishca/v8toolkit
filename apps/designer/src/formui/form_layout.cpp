#include "form_layout.h"

#include <algorithm>
#include <cmath>

namespace v8::formui::layout {

namespace {

int unitsToPx(int units, int minimum, int maximum) {
    return std::clamp(int(std::lround(units * kUnitPx)), minimum, maximum);
}

/// Есть ли в контейнере таблица, заполняющая высоту.  Вложенная всплывающая
/// группа не считается: её таблица живёт в отдельном окне и не растягивает
/// подвал формы.
bool hasGrowingTable(const v8::form::Item& item) {
    if (item.type == v8::form::ItemType::Table) {
        return stretchesVertically(item);
    }
    if (item.type == v8::form::ItemType::Group && item.hasBehavior &&
        item.behavior == v8::form::GroupBehavior::PopUp) {
        return false;
    }
    for (const v8::form::Item& child : item.children) {
        if (hasGrowingTable(child)) {
            return true;
        }
    }
    return false;
}

} // namespace

bool stretchesHorizontally(const v8::form::Item& item) {
    return item.hasHorizontalStretch && item.horizontalStretch;
}

bool stretchesVertically(const v8::form::Item& item) {
    if (item.hasVerticalStretch) {
        return item.verticalStretch;
    }
    // Таблица без явного тега заполняет высоту страницы — платформенное
    // умолчание (в выгрузках 1С `<VerticalStretch>false</VerticalStretch>` у
    // таблиц почти не встречается, а таблица всегда занимает страницу).
    return item.type == v8::form::ItemType::Table;
}

bool growsVertically(const v8::form::Item& item) {
    // Страницы забирают свободную высоту формы: белая область закладок в 1С
    // всегда тянется до подвала, даже если на странице нет таблицы.
    if (item.type == v8::form::ItemType::Group && item.groupKind == 3) {
        return true;
    }
    // Растяжение считаем по самому элементу.  Иначе VerticalStretch
    // одного поля («Отклонено») растягивал бы весь подвал формы на половину
    // окна: в 1С оно выравнивает поле внутри панели итогов, а не панель.
    if (verticalWeight(item) > 0) {
        return true;
    }
    // Контейнер с таблицей заполняет высоту страницы, как таблица в 1С.
    return hasGrowingTable(item);
}

bool usesMultiLineEditor(const v8::form::Item& item, v8::form::ValueKind kind,
                         bool attributeMultiLine) {
    if (!item.textEdit) {
        return false;
    }
    return attributeMultiLine || kind == v8::form::ValueKind::UnlimitedString;
}

ScrollLayout scrollLayout(v8::form::ScrollPolicy policy) {
    // Замер клиента 8.3.27 (ADR-0199): политика решает две вещи — растягивать
    // ли элементы на свободную высоту и сжимать ли их, когда места не хватает.
    // `auto` и `use` в окнах 800 и 420 px вели себя одинаково.
    ScrollLayout layout;
    if (policy == v8::form::ScrollPolicy::UseWithoutStretch) {
        layout.stretchesVertical = false;
    } else if (policy == v8::form::ScrollPolicy::UseIfNecessary) {
        layout.compresses = true;
    }
    return layout;
}

bool showsPicture(const v8::form::Item& item) {
    return !item.picture.empty() && item.buttonRepresentation != u"Text";
}

bool isCompactButtonGroup(const v8::form::Item& item) {
    // Группа кнопок (`ButtonGroup`) в модели — вид 6; `Compact` платформа
    // пишет только ей, а не отдельной кнопке.  Выгрузка называет его словом
    // (`<Representation>Compact</Representation>`), двоичная запись — номером
    // 2 в блоке `{2,…}` (`buttonGroupRepresentation`, замер ADR-0189); без
    // второго признака у формы из базы группа не опознавалась, и стрелки
    // «Переместить вверх/вниз» выходили подписями 142 и 134 px вместо двух
    // пиктограмм по 30 вплотную (ADR-0210).
    return item.type == v8::form::ItemType::Group && item.groupKind == 6 &&
           (item.buttonRepresentation == u"Compact" ||
            item.buttonGroupRepresentation == 2);
}

bool isAutoIconButton(const v8::form::Item& item) {
    // `Auto` (`<Representation>` в записи нет) у обычной кнопки панели: вид
    // выбирает картинка — есть пиктограмма, нет подписи.  У клиента 8.3.27
    // «Разбить строку» на панели таблицы — значок 30 px, а «Добавить билет»
    // без картинки — подпись 121 px (замер, ADR-0210).  Подменю и кнопку по
    // умолчанию правило не трогает: у подменю та же `Auto` даёт пиктограмму с
    // подписью («ЭДО», «Печать»), а у кнопки по умолчанию подпись важнее.
    return item.type == v8::form::ItemType::Button && !item.popup &&
           !item.defaultButton && item.buttonRepresentation.empty() &&
           showsPicture(item);
}

SearchAdditions commandBarSearchAdditions(const v8::form::Item& bar,
                                          const v8::form::Item* table) {
    SearchAdditions additions;
    additions.searchString = bar.hasSearchString;
    additions.searchControl = bar.hasSearchControl;
    // `<Autofill>` не выключен — платформа достраивает панель, и в неё
    // попадают дополнения таблицы; выключен — состав панели задан формой, и
    // таблицыны дополнения (в том числе лупа) не рисуются вовсе.
    if (table != nullptr && (!bar.hasAutofill || bar.autofill)) {
        additions.searchString = additions.searchString || table->hasSearchString;
        additions.searchControl = additions.searchControl || table->hasSearchControl;
    }
    return additions;
}

bool isHorizontal(const v8::form::Item& item) {
    // «Горизонтально, если помещается» (`Group` в XML не пишется): 1С решает
    // по содержимому, а двоичная форма пишет в поле ориентации 1, поэтому
    // режим главнее — иначе подвал «Итоги / Состояние ЭДО» вставал в строку.
    if (item.groupMode != 2 && item.orientation == 1) {
        return true;
    }
    if (item.orientation == 0) {
        return false;
    }
    // Ориентация не задана: `<Group>` в XML нет.  У группы из полей 1С
    // ставит их в строку (преамбула документа), а группу из вложенных
    // групп — в столбец (подвал «Итоги / Состояние ЭДО»).
    //
    // Служебные записи (расширенная подсказка, контекстное меню) в решении не
    // участвуют: двоичная форма держит их детьми, а выгрузка — нет, и пустая
    // группа «ГруппаПользовательскихНастроек» формы выбора распоряжения
    // считалась строкой из базы (там лежит подсказка-декорация) и столбцом из
    // выгрузки (ADR-0232).
    bool hasField = false;
    for (const v8::form::Item& child : item.children) {
        if (!isLayoutItem(child)) {
            continue;
        }
        if (child.type == v8::form::ItemType::Group ||
            child.type == v8::form::ItemType::Table) {
            return false;
        }
        if (child.type == v8::form::ItemType::Field ||
            child.type == v8::form::ItemType::Decoration ||
            child.type == v8::form::ItemType::Button) {
            hasField = true;
        }
    }
    return hasField;
}

int horizontalWeight(const v8::form::Item& item) {
    if (!stretchesHorizontally(item)) {
        return 0;
    }
    return item.widthUnits > 0 ? std::clamp(item.widthUnits, 1, 200) : 1;
}

int verticalWeight(const v8::form::Item& item) {
    if (!stretchesVertically(item)) {
        return 0;
    }
    return item.heightUnits > 0 ? std::clamp(item.heightUnits, 1, 200) : 1;
}

bool stretchesInRow(const v8::form::Item& item) {
    if (item.hasHorizontalStretch) {
        return item.horizontalStretch;
    }
    // «Авто» у обычной группы — растягиваться: колонки шапки формы документа
    // тега не имеют (`<Group>Vertical</Group>` и больше ничего), а клиент
    // растягивает их на всю ширину страницы.
    return item.type == v8::form::ItemType::Group && item.groupKind != 2;
}

int itemRowCount(const v8::form::Item& item) {
    if (item.type == v8::form::ItemType::Table) {
        return 2;
    }
    if (item.type != v8::form::ItemType::Group) {
        return 1;
    }
    // Группа страниц (`<Pages>`) и полоса контекста занимают больше строки.
    if (item.groupKind == 3 || item.groupKind == 8 || item.groupKind == 9) {
        return 2;
    }
    const bool horizontal = isHorizontal(item);
    int rows = 0;
    for (const v8::form::Item& child : item.children) {
        if (!child.visible) {
            continue;
        }
        const int childRows = itemRowCount(child);
        rows = horizontal ? std::max(rows, childRows) : rows + childRows;
    }
    return rows;
}

std::vector<int> rowSeparators(const std::vector<int>& widths,
                               const std::vector<int>& preferred,
                               const std::vector<int>& rows,
                               const std::vector<bool>& stretch, int spacing,
                               int available) {
    std::vector<int> result;
    if (widths.size() < 2 || preferred.size() != widths.size() ||
        rows.size() != widths.size() || stretch.size() != widths.size()) {
        return result;
    }
    // Линия рисуется в зазоре ряда: у платформы он 6 px, меньше 4 px некуда
    // поставить разделитель.
    if (spacing < 4) {
        return result;
    }
    // Ряд, который помещается в контейнер целиком, раскладка не сжимает:
    // колонки стоят по своей ширине, делить и растягивать нечего.  Условие
    // «ширина меньше максимальной» из справки у группы с «Авто»
    // (неограниченной максимальной шириной) выполняется ровно тогда, когда
    // ряд пришлось ужать.
    int needed = int(widths.size() - 1) * spacing;
    for (const int value : preferred) {
        needed += value;
    }
    bool squeezed = false;
    if (available > 0) {
        squeezed = needed > available;
    } else {
        // Ширина контейнера неизвестна (ряд внутри группы без растяжения):
        // сжимала ли раскладка колонки, видно по выделенным ширинам.
        for (std::size_t index = 0; index < widths.size(); ++index) {
            if (widths[index] < preferred[index]) {
                squeezed = true;
                break;
            }
        }
    }
    if (!squeezed) {
        return result;
    }
    int leftEdge = 0;
    for (std::size_t index = 0; index < widths.size(); ++index) {
        if (index > 0 && stretch[index - 1] && stretch[index] && rows[index - 1] >= 2 &&
            rows[index] >= 2) {
            result.push_back(leftEdge - spacing + kSeparatorOffset);
        }
        leftEdge += widths[index] + spacing;
    }
    return result;
}

bool dropsDownList(const v8::form::Item& item, v8::form::ValueKind kind) {
    if (item.listChoiceMode) {
        return true;
    }
    if (item.dropListButton == 0) {
        return false;
    }
    if (kind == v8::form::ValueKind::Enum || kind == v8::form::ValueKind::Reference) {
        return true;
    }
    return item.dropListButton == 1;
}

int widthUnits(const v8::form::Item& item) {
    if (item.widthUnits > 0) {
        return item.widthUnits;
    }
    // `<MaxWidth>` без выключенной автомаксимальной ширины — не размер, а
    // подсказка для автоподбора: платформа пишет оба тега только парой.
    // У группы `MaxWidth` — ограничение ширины, а не её значение; ширину
    // группы задаёт раскладка (или явный `Width`).
    const bool fieldLike = item.type == v8::form::ItemType::Field ||
                           item.type == v8::form::ItemType::Column;
    if (fieldLike && item.hasMaxWidth && item.hasAutoMaxWidth && !item.autoMaxWidth &&
        item.maxWidthUnits > 0) {
        return item.maxWidthUnits;
    }
    return -1;
}

int fixedWidth(const v8::form::Item& item) {
    if (stretchesHorizontally(item)) {
        return -1;
    }
    const int units = widthUnits(item);
    if (units <= 0) {
        return -1;
    }
    // Нижняя граница — читаемая подпись/поле, верхняя — защита от значений,
    // которыми 1С описывает очень широкие табличные реквизиты.
    return unitsToPx(units, 40, 800);
}

int declaredFieldWidth(const v8::form::Item& item, v8::form::ValueKind kind) {
    const int declared = fixedWidth(item);
    if (declared <= 0) {
        return -1;
    }
    // Флажок и переключатель встроенных полос не имеют; поле даты рисует
    // календарь, поле выпадающего списка — стрелку, и обе полосы платформа
    // прибавляет к объявленной ширине (см. kButtonStripPx).
    if (item.fieldKind == v8::form::FieldKind::CheckBox ||
        item.fieldKind == v8::form::FieldKind::RadioButton) {
        return declared;
    }
    const bool date = item.fieldKind == v8::form::FieldKind::Calendar ||
                      kind == v8::form::ValueKind::Date;
    if (date || dropsDownList(item, kind)) {
        return declared + kButtonStripPx;
    }
    return declared;
}

bool hasZeroWidth(const v8::form::Item& item) {
    // Правило про поле-надпись: у `LabelField` с выключенной
    // автомаксимальной шириной и без `MaxWidth` платформе действительно не из
    // чего считать ширину, и «Основание» преамбулы не выводится (ADR-0155).
    // Для полей ввода это не так: в форме YellowPacker они записаны точно с
    // такими же `AutoMaxWidth=false` без `Width`/`MaxWidth`, но 1С показывает
    // их обычными полями.  Общее правило скрывало там все поля ввода — на
    // экране оставались только переключатель и кнопка.
    if (item.type != v8::form::ItemType::Field ||
        item.fieldKind != v8::form::FieldKind::Label) {
        return false;
    }
    // Растягиваемому полю ширину даёт контейнер, а не автомаксимальная
    // ширина: `Width` в этом случае — вес распределения места.
    if (stretchesHorizontally(item) || item.widthUnits > 0) {
        return false;
    }
    // `<AutoMaxWidth>true</AutoMaxWidth>` — штатный режим: платформа считает
    // ширину по представлению значения.
    if (!item.hasAutoMaxWidth || item.autoMaxWidth) {
        return false;
    }
    return item.maxWidthUnits <= 0;
}

bool isRowNumberColumn(const v8::form::Item& column) {
    if (column.standardColumn == -2) {
        return true;
    }
    const std::size_t dot = column.dataPath.find_last_of(u'.');
    return dot != std::u16string::npos && column.dataPath.substr(dot + 1) == u"LineNumber";
}

bool isValueLabel(const v8::form::Item& item) {
    if (item.type != v8::form::ItemType::Field ||
        item.fieldKind != v8::form::FieldKind::Label) {
        return false;
    }
    // Свой текст надписи (`<Title>`) — это и есть её содержимое: платформа
    // выводит его вместо значения.
    if (!item.title.empty()) {
        return false;
    }
    // Заголовок выключен явно — подписи нет никогда, каким бы ни был синоним.
    if (item.titleLocation == v8::form::TitleLocation::None) {
        return true;
    }
    // Заголовок включён: подпись появится только из синонима, а без него
    // надпись остаётся местом под значение.
    return !(item.showTitle && !item.synonym.empty());
}

bool isInvisibleGroup(const v8::form::Item& item) {
    if (item.type != v8::form::ItemType::Group) {
        return false;
    }
    // Страницы, командные панели и группы кнопок рисуют своё содержимое даже
    // без детей; обычная группа (вид 5) — нет.
    if (item.groupKind == 3 || item.groupKind == 4 || item.groupKind == 6 ||
        item.groupKind == 8 || item.groupKind == 9) {
        return false;
    }
    // Служебные дети (подсказка, контекстное меню) ничего не рисуют: в двоичной
    // записи они лежат в дереве, и без этой проверки пустая «Дополнительные
    // реквизиты» с одной подсказкой внутри занимала строку и зазор в 8 px, а в
    // XML-выгрузке того же вида её нет (ADR-0207).
    for (const v8::form::Item& child : item.children) {
        if (child.visible && !v8::form::isServiceItem(child)) {
            return false;
        }
    }
    const bool titled = item.showTitle && !item.title.empty();
    const bool painted = item.representation != v8::form::GroupRepresentation::None ||
                         !item.backColor.empty();
    return !titled && !painted;
}

bool isLayoutItem(const v8::form::Item& item) {
    return item.visible && !v8::form::isServiceItem(item);
}

int fixedHeight(const v8::form::Item& item) {
    if (stretchesVertically(item) || item.heightUnits <= 0) {
        return -1;
    }
    return unitsToPx(item.heightUnits, 20, 900);
}

int multiLineFieldHeight(const v8::form::Item& item) {
    // Объявленная высота: шаг 10 px на единицу с прежних ревизий.  Замеров
    // объявленной высоты у клиента нет, поэтому правило не пересматривалось —
    // в единицах ширины (9,25 px) та же высота вышла бы другой.
    if (item.heightUnits > 0) {
        return std::clamp(item.heightUnits * 10, 56, 360);
    }
    // Высоты нет — платформа берёт своё умолчание: 85 px, а не 88.
    return kMultiLineHeight;
}

void squeezeRow(std::vector<int>& widths, const std::vector<int>& minimums,
                int available, int spacing) {
    if (widths.empty() || available <= 0) {
        return;
    }
    int total = int(widths.size() - 1) * spacing;
    for (int value : widths) {
        total += value;
    }
    int excess = total - available;
    // Излишек снимается с последней колонки: у клиента шапка ужимается справа,
    // а левая колонка с «Подотчетным лицом» остаётся 259 px.
    for (std::size_t index = widths.size(); index-- > 0 && excess > 0;) {
        const int floor = index < minimums.size() ? minimums[index] : 0;
        const int cut = std::min(excess, std::max(0, widths[index] - floor));
        widths[index] -= cut;
        excess -= cut;
    }
}

} // namespace v8::formui::layout
