#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "v8/base/string_utils.h"
#include "v8/form/form.h"
#include "v8/form/form_dump_create.h"
#include "v8/form/form_styles.h"
#include "v8/form/form_types.h"
#include "v8/form/form_xml_writer.h"
#include "v8/metadata/cf_configuration.h"
#include "v8/xml/document.h"

#include <filesystem>
#include <fstream>
#include <iterator>

#include "test_framework.h"

namespace {

// Синтетическая управляемая форма собирается как текст формата 1С и
// превращается в UTF-8 байты: разбор проверяется без файлов базы.
constexpr char16_t kFormGuid[] = u"02023637-7868-4a5f-8576-835a76e0c9ba";
constexpr char16_t kItemGuid[] = u"11111111-1111-1111-1111-111111111111";
constexpr char16_t kZeroGuid[] = u"00000000-0000-0000-0000-000000000000";

std::u16string number(int value) {
    return v8::base::fromUtf8(std::to_string(value));
}

std::u16string quoted(std::u16string_view text) {
    std::u16string result = u"\"";
    for (const char16_t ch : text) {
        if (ch == u'"') {
            result += u'"';
        }
        result += ch;
    }
    result += u'"';
    return result;
}

/// Запись заголовка/подсказки: пустая — {1,0}, с текстом — {1,1,{"ru","…"}}.
std::u16string localized(std::u16string_view text) {
    if (text.empty()) {
        return u"{1,0}";
    }
    return u"{1,1,{\"ru\"," + quoted(text) + u"}}";
}

std::u16string joinSlots(const std::vector<std::u16string>& values) {
    std::u16string result = u"{";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i != 0) {
            result += u',';
        }
        result += values[i];
    }
    result += u'}';
    return result;
}

std::u16string itemRef(int id) {
    return u"{" + number(id) + u"," + kItemGuid + u"}";
}

/// Поле: вид поля — целое перед именем, заголовок/подсказка — через три
/// поля после TitleLocation, видимость — через 37 полей после имени.
/// `extra` — дополнительные записи в конце узла (запись макета {36,…},
/// блок картинки и т.п.): именно среди них двоичная форма хранит размеры,
/// цвета и пределы ширины поля.  `horizontalAlign` — выравнивание значения
/// (`<HorizontalAlign>`): двадцать третье поле узла, -1 — значение по
/// умолчанию (3), которое платформа тегом не пишет.
std::u16string fieldItem(int id, std::u16string_view name, int fieldKind,
                         std::u16string_view title, int titleLocation, bool visible,
                         std::u16string_view choice = {}, std::u16string_view dataPath = {},
                         const std::vector<std::u16string>& extra = {},
                         int horizontalAlign = -1) {
    std::vector<std::u16string> fields(44, u"0");
    fields[0] = u"37";
    fields[1] = itemRef(id);
    fields[5] = number(fieldKind);
    fields[6] = std::u16string(name);
    fields[7] = number(titleLocation);
    fields[9] = localized(title);
    fields[23] = number(horizontalAlign >= 0 ? horizontalAlign : 3);
    fields[43] = visible ? u"1" : u"0";
    if (!choice.empty()) {
        fields[39] = std::u16string(choice);
    }
    if (!dataPath.empty()) {
        // Путь к данным поля — одиннадцатое поле записи (имя — шестое).
        fields[11] = std::u16string(dataPath);
    }
    fields.insert(fields.end(), extra.begin(), extra.end());
    return joinSlots(fields);
}

/// Запись картинки элемента `{4, режим, значение, "", -1, -1, прозрачность,
/// 0, ""}`: режим 0 — картинки нет, режим 1 — общая картинка `{0, GUID}`.
std::u16string pictureSlot(std::u16string_view guid) {
    if (guid.empty()) {
        return u"{4,0,{0},\"\",-1,-1,1,0,\"\"}";
    }
    return u"{4,1,{0," + std::u16string(guid) + u"},\"\",-1,-1,0,0,\"\"}";
}

/// Колонка-картинка таблицы двоичной формы: вид поля (5-е поле) — 4
/// (`PictureField`), пиктограмма шапки и картинка колонки стоят на 29-м и 30-м
/// полях записи, путь к данным — на 11-м (ADR-0215).
std::u16string columnPictureItem(int id, std::u16string_view name,
                                 std::u16string_view dataPath,
                                 std::u16string_view headerPicture,
                                 std::u16string_view picture) {
    std::vector<std::u16string> fields(59, u"0");
    fields[0] = u"37";
    fields[1] = itemRef(id);
    fields[5] = u"4";
    fields[6] = std::u16string(name);
    fields[7] = u"0";
    fields[9] = localized(u"");
    fields[11] = std::u16string(dataPath);
    fields[23] = u"3";
    fields[29] = pictureSlot(headerPicture);
    fields[30] = pictureSlot(picture);
    fields[43] = u"1";
    return joinSlots(fields);
}

/// Запись макета поля `{36,…}`: формат значения (1), ширина (2), высота (3),
/// растяжение (4, 5), многострочность (8), цвета текста и фона (37, 38).
/// Как и в настоящей форме, второй элемент — список формата, поэтому размеры
/// стоят со сдвигом на один.
std::u16string fieldLayoutRecord(int width, int height, int hStretch, int vStretch,
                                 int multiLine, std::u16string_view textColor = u"{3,4,{0}}",
                                 std::u16string_view backColor = u"{3,4,{0}}") {
    std::vector<std::u16string> fields(66, u"0");
    fields[0] = u"36";
    fields[1] = u"{3,0}";
    fields[2] = number(width);
    fields[3] = number(height);
    fields[4] = number(hStretch);
    fields[5] = number(vStretch);
    fields[8] = number(multiLine);
    fields[37] = std::u16string(textColor);
    fields[38] = std::u16string(backColor);
    return joinSlots(fields);
}

/// Таблица с путём к данным: `{1,{16}}` — реквизит-таблица значений,
/// `{2,{1},{0,guid}}` — табличная часть объекта.  У таблицы имя — шестое
/// поле записи, путь — одиннадцатое, поэтому запись длиннее, чем у поля.
std::u16string tableItemWithPath(int id, std::u16string_view name, std::u16string_view dataPath,
                                 const std::vector<std::u16string>& children) {
    std::vector<std::u16string> fields = {
        u"55", itemRef(id), u"0", u"1", u"0", std::u16string(name), u"0", u"0", u"1",
        localized(u""), localized(u""), std::u16string(dataPath)};
    fields.insert(fields.end(), children.begin(), children.end());
    return joinSlots(fields);
}

/// Запись реквизита-таблицы значений: номер реквизита, синоним, счётчик
/// колонок (тринадцатое поле) и сами колонки.
std::u16string valueTableColumn(int id, std::u16string_view name, std::u16string_view title) {
    std::vector<std::u16string> fields(10, u"0");
    fields[0] = u"5";
    fields[1] = number(id);
    fields[3] = quoted(name);
    fields[4] = localized(title);
    fields[5] = u"{\"Pattern\",{\"N\",10,2,0}}";
    return joinSlots(fields);
}

std::u16string valueTableAttributeEntry(int id, std::u16string_view name,
                                        std::u16string_view title,
                                        const std::vector<std::u16string>& columns,
                                        std::u16string_view type = u"{\"Pattern\",{\"#\",\"0\"}}",
                                        std::u16string_view useAlways = u"") {
    std::vector<std::u16string> fields(14, u"0");
    fields[0] = u"9";
    fields[1] = u"{" + number(id) + u"}";
    fields[3] = quoted(name);
    fields[4] = localized(title);
    fields[5] = std::u16string(type);
    fields[13] = number(static_cast<int>(columns.size()));
    if (!useAlways.empty()) {
        fields[8] = std::u16string(useAlways);
    }
    fields.insert(fields.end(), columns.begin(), columns.end());
    fields.emplace_back(u"{0,0}");
    fields.emplace_back(u"{0,0}");
    return joinSlots(fields);
}

/// Узел макета группы {29,…}: ориентация (1), выделение (3), показ заголовка
/// (4), поведение (10–12), режим ориентации (27).
std::u16string layoutRecord(int orientation, int representation, int showTitle,
                            int behaviorFlag, int collapsible, int collapsedSwitch,
                            int groupMode, int behaviorCode = 0) {
    std::vector<std::u16string> fields(29, u"0");
    fields[0] = u"29";
    fields[1] = number(orientation);
    fields[3] = number(representation);
    fields[4] = number(showTitle);
    fields[10] = number(behaviorFlag);
    fields[11] = number(collapsible);
    fields[12] = number(collapsedSwitch);
    fields[27] = number(groupMode);
    // Поведение группы (Behavior): 1 — Collapsible, 2 — PopUp, 3 — Usual.
    fields[28] = number(behaviorCode);
    return joinSlots(fields);
}

/// Блок страницы {18,…}: режим ориентации — семнадцатое поле, показ
/// заголовка — седьмое.
std::u16string pageBlock(int pageMode, bool showTitle) {
    std::vector<std::u16string> fields(18, u"0");
    fields[0] = u"18";
    fields[6] = showTitle ? u"1" : u"0";
    fields[17] = number(pageMode);
    return joinSlots(fields);
}

/// Группа: вид группы — целое перед именем, заголовок и подсказка — сразу
/// после имени, узел макета — двадцатое поле.  Ширина и высота двоичной формы
/// стоят через шесть и семь полей после имени, поэтому `widthUnits` и
/// `heightUnits` занимают двенадцатое и тринадцатое поля.
std::u16string groupItem(int id, std::u16string_view name, int groupKind,
                         std::u16string_view title,
                         const std::vector<std::u16string>& children,
                         std::u16string_view layout = {}, int widthUnits = 0,
                         int heightUnits = 0, int tailHorizontalAlign = -1,
                         int tailVerticalAlign = -1) {
    std::vector<std::u16string> fields(22, u"0");
    fields[0] = u"22";
    fields[1] = itemRef(id);
    fields[5] = number(groupKind);
    fields[6] = std::u16string(name);
    fields[7] = localized(title);
    fields[8] = localized(u"");
    fields[12] = number(widthUnits);
    fields[13] = number(heightUnits);
    if (tailHorizontalAlign >= 0) {
        // «Хвост» записи группы: третье с конца поле — GroupHorizontalAlign,
        // второе — GroupVerticalAlign (считая, что дочерних элементов нет).
        fields[19] = number(tailHorizontalAlign);
    }
    if (tailVerticalAlign >= 0) {
        fields[20] = number(tailVerticalAlign);
    }
    if (!layout.empty()) {
        fields[20] = std::u16string(layout);
    }
    fields.insert(fields.end(), children.begin(), children.end());
    return joinSlots(fields);
}

std::u16string buttonItem(int id, std::u16string_view name, std::u16string_view title) {
    std::vector<std::u16string> fields = {
        u"31", itemRef(id), u"0", u"0", u"0", u"0",
        std::u16string(name), localized(title), localized(u"")};
    return joinSlots(fields);
}

/// Кнопка командной панели двоичной формы: своей подписи она не хранит, а
/// ссылается на команду формы `{номер, GUID}` — четвёртой записью после имени.
/// Отображение (`<Representation>`) выключено значением 3 — так платформа
/// пишет кнопку без явного представления; кнопка по умолчанию и положение в
/// панели не заданы.
std::u16string commandBarButtonItem(int id, std::u16string_view name, int commandId) {
    std::vector<std::u16string> fields(52, u"0");
    fields[0] = u"31";
    fields[1] = itemRef(id);
    fields[5] = std::u16string(name);
    fields[6] = localized(u"");
    fields[7] = u"1";
    fields[8] = u"{" + number(commandId) + u"," + kItemGuid + u"}";
    fields[10] = u"3";
    return joinSlots(fields);
}

/// Кнопка панели таблицы со ссылкой на команду из чужой коллекции: у
/// стандартной команды платформы свой GUID, номер при этом свой у каждой
/// команды (`{3, c0519548-…}` — «Найти»).  Команды формы лежат в коллекции
/// `kItemGuid`, поэтому пара `{номер, GUID}` и различает их (ADR-0217).
std::u16string tableStandardButtonItem(int id, std::u16string_view name, int commandId,
                                       std::u16string_view collectionGuid) {
    std::vector<std::u16string> fields(52, u"0");
    fields[0] = u"31";
    fields[1] = itemRef(id);
    fields[5] = std::u16string(name);
    fields[6] = localized(u"");
    fields[7] = u"1";
    fields[8] = u"{" + number(commandId) + u"," + std::u16string(collectionGuid) + u"}";
    fields[10] = u"3";
    return joinSlots(fields);
}

/// Кнопка панели с заголовком и признаками: запись
/// `{31, {номер, GUID}, 0, 0, 0, "<имя>", <заголовок>, <доступность>,
/// {номер команды, GUID}, …}` — доступность в поле 7, видимость в поле 26
/// (замер 1228 форм, ADR-0224).
std::u16string buttonItemFlags(int id, std::u16string_view name,
                               std::u16string_view title, bool visible, bool enabled,
                               int commandId, std::u16string_view collectionGuid) {
    std::vector<std::u16string> fields(52, u"0");
    fields[0] = u"31";
    fields[1] = itemRef(id);
    fields[5] = std::u16string(name);
    fields[6] = localized(title);
    fields[7] = enabled ? u"1" : u"0";
    fields[8] = u"{" + number(commandId) + u"," + std::u16string(collectionGuid) + u"}";
    fields[10] = u"3";
    fields[26] = visible ? u"1" : u"0";
    return joinSlots(fields);
}

/// Кнопка панели со своим путём к данным: поле 4 записи (`.9`) — тот же путь,
/// что у поля (`.11`): `{2,{1},{-5}}` — `Объект.Ref` у документа, а
/// `{2,{номер элемента,GUID},{номер колонки}}` — поле текущей строки таблицы
/// (ADR-0226).
std::u16string buttonItemWithPath(int id, std::u16string_view name,
                                  std::u16string_view path) {
    std::vector<std::u16string> fields(52, u"0");
    fields[0] = u"31";
    fields[1] = itemRef(id);
    fields[5] = std::u16string(name);
    fields[6] = localized(u"");
    fields[8] = u"{0," + std::u16string(kItemGuid) + u"}";
    fields[9] = std::u16string(path);
    fields[10] = u"3";
    return joinSlots(fields);
}

/// Группа с детьми: после счётчика детей (поле 21) идут пары «GUID коллекции +
/// запись ребёнка», а за ними хвост записи, первое поле которого — видимость.
/// Поэтому видимость стоит на `22 + 2·count`, а не на постоянном месте
/// (замер 1228 форм `Documents` УТ 11.5.22, ADR-0226).
std::u16string groupItemWithChildren(int id, std::u16string_view name, int groupKind,
                                     std::u16string_view title,
                                     const std::vector<std::u16string>& children,
                                     bool visible, std::u16string_view layout = {}) {
    std::vector<std::u16string> fields(22, u"0");
    fields[0] = u"22";
    fields[1] = itemRef(id);
    fields[5] = number(groupKind);
    fields[6] = std::u16string(name);
    fields[7] = localized(title);
    fields[8] = localized(u"");
    if (!layout.empty()) {
        fields[20] = std::u16string(layout);
    }
    fields[21] = number(static_cast<int>(children.size()));
    for (const std::u16string& child : children) {
        fields.push_back(std::u16string(kItemGuid));
        fields.push_back(child);
    }
    // Хвост: видимость, представление подсказки (0 — не задано), блоки стиля.
    fields.push_back(visible ? u"1" : u"0");
    fields.push_back(u"0");
    fields.push_back(u"1");
    fields.push_back(u"0");
    fields.push_back(u"0");
    fields.push_back(u"3");
    fields.push_back(u"3");
    fields.push_back(u"0");
    return joinSlots(fields);
}

/// Группа колонок: её блок расположения начинается с кода 2, показ заголовка —
/// третье поле блока (`<ShowTitle>false</ShowTitle>` даёт 0).  Блоки других
/// видов начинаются с 18/23/28/29, поэтому общий поиск узла макета группу
/// колонок не находил (ADR-0226).
std::u16string columnGroupItem(int id, std::u16string_view name,
                               std::u16string_view title, bool showTitle,
                               const std::vector<std::u16string>& children) {
    const std::u16string layout = u"{2,2," + number(showTitle ? 1 : 0) + u",0,3}";
    return groupItemWithChildren(id, name, 2, title, children, true, layout);
}

/// Декорация-надпись: запись `{12, {номер, GUID}, 0, 0, 0, 0, "<имя>",
/// <заголовок>, <подсказка>, 1, …}`; видимость — поле 21 (ADR-0224).
std::u16string labelDecorationItem(int id, std::u16string_view name,
                                   std::u16string_view title, bool visible) {    std::vector<std::u16string> fields(36, u"0");
    fields[0] = u"12";
    fields[1] = itemRef(id);
    fields[5] = u"0";
    fields[6] = std::u16string(name);
    fields[7] = localized(title);
    fields[8] = localized(u"");
    fields[9] = u"1";
    fields[21] = visible ? u"1" : u"0";
    return joinSlots(fields);
}

/// Декорация-надпись с блоком оформления `{5, 0, <гориз.>, <верт.>, …}`:
/// положение в родителе записано не в «хвосте» записи (там всегда 3 — Auto), а
/// девятнадцатым полем узла (замер ADR-0234).  0 — Left/Top, 1 — Center,
/// 2 — Right/Bottom, 3 — Auto.
std::u16string labelDecorationWithAlign(int id, std::u16string_view name,
                                        std::u16string_view title, int horizontal,
                                        int vertical) {
    std::vector<std::u16string> fields(36, u"0");
    fields[0] = u"12";
    fields[1] = itemRef(id);
    fields[6] = std::u16string(name);
    fields[7] = localized(title);
    fields[8] = localized(u"");
    fields[9] = u"1";
    fields[18] = u"{5,0," + number(horizontal) + u"," + number(vertical) +
                 u",0,{3,0,1,0},{3,3,4,{0}},{3,3,4,{0}},{7,3,0,{1,0},0,1,0," +
                 std::u16string(kZeroGuid) + u"}}";
    fields[21] = u"1";
    return joinSlots(fields);
}

/// Таблица с положением заголовка: `{55, {номер, GUID}, 0, 0, 0, "<имя>",
/// <TitleLocation>, …}` — поле стоит сразу после имени (замер ADR-0227: у
/// «Остатков бонусных баллов» с `<TitleLocation>Top</TitleLocation>` там 3).
std::u16string tableItemWithTitleLocation(int id, std::u16string_view name,
                                          int titleLocation) {
    std::vector<std::u16string> fields = {
        u"55", itemRef(id), u"0", u"0", u"0", std::u16string(name),
        number(titleLocation), localized(u""), localized(u"")};
    return joinSlots(fields);
}

std::u16string tableItem(int id, std::u16string_view name, std::u16string_view title,
                         const std::vector<std::u16string>& children) {
    std::vector<std::u16string> fields = {
        u"55", itemRef(id), u"0", u"0", u"0", u"0",
        std::u16string(name), localized(title), localized(u"")};
    fields.insert(fields.end(), children.begin(), children.end());
    return joinSlots(fields);
}

/// Значение списка выбора — типизированная строка {"S", "…"}, на которую
/// ссылается запись формы.
std::u16string choiceValue(std::u16string_view caption) {
    return u"{\"#\"," + std::u16string(kItemGuid)
        + u",{\"0\",\"1\",{\"S\"," + quoted(caption) + u"},"
        + kZeroGuid + u"," + kZeroGuid + u",{\"1\",\"0\"}}}";
}

/// Блок списка выбора {8,{3, количество, "", значение, …, флаги…}}.
std::u16string choiceBlock(const std::vector<std::u16string>& captions) {
    const int items = static_cast<int>(captions.size());
    std::u16string block = u"{3," + number(items);
    for (const std::u16string& caption : captions) {
        block += u",\"\"," + choiceValue(caption);
    }
    for (int i = 0; i < items; ++i) {
        block += u",0";
    }
    block += u'}';
    return u"{8," + block + u"}";
}

std::u16string attributeEntry(int id, std::u16string_view name,
                              std::u16string_view title) {
    return u"{9,{" + number(id) + u"},0," + quoted(name) + u"," + localized(title)
        + u",{\"Pattern\",{\"S\",\"20\",\"1\"}},{0,0}}";
}

/// Реквизит формы с заданной записью типа: у динамического списка это ссылка на
/// встроенный тип платформы, а не `{"Pattern",{"S","20","1"}}` (ADR-0206).
std::u16string attributeEntryWithType(int id, std::u16string_view name,
                                      std::u16string_view title,
                                      std::u16string_view type) {
    return u"{9,{" + number(id) + u"},0," + quoted(name) + u"," + localized(title) + u","
        + std::u16string(type) + u",{0,0}}";
}

/// Значение настройки-номера: `{"N",3}`.
std::u16string numberValue(int value) {
    return u"{\"N\"," + number(value) + u"}";
}

/// Значение настройки-строки: `{"S","Number"}`.
std::u16string stringValue(std::u16string_view text) {
    return u"{\"S\"," + quoted(text) + u"}";
}

/// Блок настроек реквизита-динамического списка:
/// `{0,<число пар>,<ключ>,<значение>×N}` — он же `<Settings
/// xsi:type="DynamicList">` выгрузки.
std::u16string settingsBlock(
    const std::vector<std::pair<std::u16string, std::u16string>>& pairs) {
    std::u16string result = u"{0," + number(static_cast<int>(pairs.size()));
    for (const auto& pair : pairs) {
        result += u"," + quoted(std::u16string_view(pair.first)) + u"," + pair.second;
    }
    result += u'}';
    return result;
}

/// Реквизит-динамический список: тип — ссылка на встроенный тип платформы,
/// настройки — четырнадцатое поле записи, а в них — таблица полей списка
/// (`FieldsMapItemId<N>`/`FieldsMapItemName<N>`), по которой разбор строит
/// имена колонок (ADR-0220).
std::u16string dynamicListAttributeEntry(
    int id, std::u16string_view name, std::u16string_view title,
    const std::vector<std::pair<std::u16string, std::u16string>>& settings) {
    std::vector<std::u16string> fields(15, u"0");
    fields[0] = u"9";
    fields[1] = u"{" + number(id) + u"}";
    fields[3] = quoted(name);
    fields[4] = localized(title);
    fields[5] = u"{\"Pattern\",{\"#\",65abad24-838b-4987-8b35-ed9e2bd4d9c8}}";
    fields[6] = u"{0,0}";
    fields[14] = settingsBlock(settings);
    return joinSlots(fields);
}

std::u16string commandEntry(int id, std::u16string_view name,
                            std::u16string_view title) {
    return u"{9,{" + number(id) + u"," + kItemGuid + u"}," + quoted(name) + u","
        + localized(title) + u",{\"1\",\"0\"}}";
}

/// Раздел реквизитов/команд: первые два элемента — служебные.
std::u16string listSection(int headerCode, const std::vector<std::u16string>& entries) {
    std::u16string result =
        u"{" + number(headerCode) + u"," + number(static_cast<int>(entries.size()));
    for (const std::u16string& entry : entries) {
        result += u"," + entry;
    }
    result += u'}';
    return result;
}

std::u16string formHeader(std::u16string_view title, bool autoTitle,
                          int commandBarLocation,
                          const std::vector<std::u16string>& items,
                          int verticalScroll = 0) {
    std::vector<std::u16string> fields(22, u"0");
    fields[0] = u"50";
    fields[8] = kFormGuid;
    fields[9] = autoTitle ? u"1" : u"0";
    fields[10] = localized(title);
    fields[17] = number(commandBarLocation);
    fields.insert(fields.end(), items.begin(), items.end());
    // Блок из 24 полей в конце заголовка (замер ADR-0198): код прокрутки стоит
    // в нём дважды — за 19 и за 9 полей до конца, остальные поля повторяют
    // умолчания платформы.  У формы длиной 64 поля это поля 45 и 55, поэтому
    // прежняя запись «поле 55» совпадала с замером только такой длины.
    std::vector<std::u16string> trailer(24, u"0");
    trailer[3] = u"1";
    trailer[5] = number(verticalScroll);
    trailer[11] = u"3";
    trailer[12] = u"3";
    trailer[15] = number(verticalScroll);
    trailer[16] = u"100";
    trailer[17] = u"1";
    trailer[18] = u"1";
    trailer[23] = u"1";
    fields.insert(fields.end(), trailer.begin(), trailer.end());
    return joinSlots(fields);
}

std::u16string formPayload(int version, const std::u16string& header,
                           std::u16string_view module, const std::u16string& attributes,
                           const std::u16string& commands) {
    return u"{" + number(version) + u"," + header + u"," + quoted(module) + u","
        + attributes + u",{0,0}," + commands + u",{0,0},{0,0},0,0}";
}

std::vector<std::uint8_t> utf8Bytes(std::u16string_view text) {
    const std::string utf8 = v8::base::toUtf8(text);
    return std::vector<std::uint8_t>(utf8.begin(), utf8.end());
}

/// Те же байты с BOM — так выглядят файлы `<guid>.0` в контейнере.
std::vector<std::uint8_t> bomBytes(std::u16string_view text) {
    std::vector<std::uint8_t> bytes = {0xEF, 0xBB, 0xBF};
    const std::vector<std::uint8_t> body = utf8Bytes(text);
    bytes.insert(bytes.end(), body.begin(), body.end());
    return bytes;
}

struct SyntheticForm {
    std::u16string module;
    std::vector<std::uint8_t> payload;
};

std::u16string buildVersion4Form(std::u16string* module) {
    const std::vector<std::u16string> usualGroupChildren = {
        fieldItem(2, u"ПолеСтрока", 2, u"Строка", 2, true),
        fieldItem(3, u"ПолеФлажок", 3, u"Флажок", 0, false),
        buttonItem(4, u"КнопкаДействие", u"Действие"),
        fieldItem(5, u"ПереключательВыбор", 5, u"Выбор", 1, true,
                  choiceBlock({u"Первый", u"Второй"})),
    };
    const std::vector<std::u16string> pageChildren = {
        groupItem(7, u"СтраницаПервая", 4, u"Первая", {}, pageBlock(3, false)),
    };
    const std::vector<std::u16string> tableChildren = {
        fieldItem(9, u"КолонкаКод", 2, u"Код", 1, true),
        fieldItem(10, u"КолонкаНаименование", 2, u"Наименование", 1, true),
    };
    const std::vector<std::u16string> items = {
        groupItem(-1, u"ФормаКоманднаяПанель", 9, u"", {}),
        groupItem(1, u"ГруппаПоля", 5, u"Поля", usualGroupChildren,
                  layoutRecord(1, 1, 1, 1, 1, 1, 3)),
        groupItem(6, u"Страницы", 3, u"", pageChildren),
        tableItem(8, u"ТаблицаСписок", u"Список", tableChildren),
    };
    const std::vector<std::u16string> attributes = {
        attributeEntry(1, u"Строка", u"Строка"),
        attributeEntry(2, u"Число", u"Число"),
    };
    const std::vector<std::u16string> commands = {
        commandEntry(1, u"КомандаПервая", u"Первая"),
    };

    *module = u"Процедура Тест()\nКонецПроцедуры";
    return formPayload(4, formHeader(u"Заголовок формы", false, 2, items), *module,
                       listSection(4, attributes), listSection(0, commands));
}

std::u16string buildVersion3Form() {
    const std::vector<std::u16string> items = {
        fieldItem(1, u"ПолеВвода", 2, u"Значение", 1, true),
    };
    return formPayload(3, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                       listSection(0, {}));
}

/// Форма версии 2 (совместимость 8.0–8.3.15) записывает классы элементов
/// старыми кодами: 19 — группа, 22 — кнопка, 47 — таблица, 30 — макет поля
/// ввода.  Раскладка группы лежит на месте двадцать первого поля, а видимые
/// элементы — в хвосте после пар детей.
std::u16string buildVersion2Form() {
    std::vector<std::u16string> groupLayout(15, u"0");
    groupLayout[0] = u"17";
    groupLayout[1] = u"1";
    groupLayout[3] = u"2";
    groupLayout[4] = u"0";
    std::vector<std::u16string> group(24, u"0");
    group[0] = u"19";
    group[1] = itemRef(1);
    group[4] = u"1";
    group[6] = u"5";
    group[7] = u"ГруппаСтарая";
    group[8] = localized(u"Старая группа");
    group[21] = joinSlots(groupLayout);
    group[22] = u"0";
    group[23] = u"0";

    std::vector<std::u16string> button(35, u"0");
    button[0] = u"22";
    button[1] = itemRef(2);
    button[3] = u"1";
    button[4] = u"{2,0}";
    button[6] = u"КнопкаСтарая";
    button[7] = localized(u"Старая кнопка");
    button[8] = u"1";
    button[27] = u"0";

    std::vector<std::u16string> table(28, u"0");
    table[0] = u"47";
    table[1] = itemRef(3);
    table[4] = u"1";
    table[6] = u"ТаблицаСтарая";
    table[9] = u"0";

    std::vector<std::u16string> fieldLayout(49, u"0");
    fieldLayout[0] = u"30";
    fieldLayout[1] = u"{3,0}";
    fieldLayout[2] = u"23";
    fieldLayout[4] = u"0";
    fieldLayout[5] = u"2";
    fieldLayout[41] = u"0";
    std::vector<std::u16string> field(54, u"0");
    field[0] = u"32";
    field[1] = itemRef(4);
    field[4] = u"1";
    field[6] = u"2";
    field[7] = u"ПолеСтарое";
    field[8] = u"1";
    field[10] = localized(u"Старое поле");
    field[40] = joinSlots(fieldLayout);
    field[44] = u"1";

    const std::vector<std::u16string> items = {
        joinSlots(group),
        joinSlots(button),
        joinSlots(table),
        joinSlots(field),
    };
    return formPayload(2, formHeader(u"Старая форма", false, 2, items), u"",
                       listSection(4, {}), listSection(0, {}));
}

} // namespace

V8_TEST(form_parse_version4) {
    std::u16string module;
    const std::u16string text = buildVersion4Form(&module);
    const std::vector<std::uint8_t> payload = bomBytes(text);

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(payload, &form, &error));
    CHECK(error.empty());

    CHECK_EQ(form.formatVersion, 4);
    CHECK_EQ(form.title, u"Заголовок формы");
    CHECK_EQ(form.autoTitle, false);
    CHECK_EQ(form.commandBarLocation, 2);
    CHECK_EQ(form.moduleText, module);
    CHECK_EQ(form.items.size(), std::size_t{4});

    // Собственная командная панель формы: группа вида 9 со ссылкой `{-1,GUID}`.
    // Платформа записывает так `<AutoCommandBar name="ФормаКоманднаяПанель"
    // id="-1">` и рисует её команды строкой листа без рамки самой панели
    // (ADR-0209).
    const v8::form::Item& autoBar = form.items[0];
    CHECK_EQ(autoBar.type, v8::form::ItemType::AutoCommandBar);
    CHECK_EQ(autoBar.typeCode, 22);
    CHECK_EQ(autoBar.groupKind, 9);
    CHECK_EQ(autoBar.name, u"ФормаКоманднаяПанель");
    CHECK(autoBar.title.empty());
    CHECK(autoBar.children.empty());

    // Обычная группа: горизонтальная, с рамкой и заголовком, раскрываемая.
    const v8::form::Item& group = form.items[1];
    CHECK_EQ(group.type, v8::form::ItemType::Group);
    CHECK_EQ(group.groupKind, 5);
    CHECK_EQ(group.name, u"ГруппаПоля");
    CHECK_EQ(group.title, u"Поля");
    CHECK_EQ(group.orientation, 1);
    CHECK_EQ(group.groupMode, 3);
    CHECK_EQ(group.representation, v8::form::GroupRepresentation::Strong);
    CHECK_EQ(group.showTitle, true);
    CHECK_EQ(group.behavior, v8::form::GroupBehavior::Collapsible);
    CHECK_EQ(group.hasBehavior, true);
    CHECK_EQ(group.collapsed, true);
    CHECK_EQ(group.children.size(), std::size_t{4});

    // Поле ввода с подписью слева.
    const v8::form::Item& input = group.children[0];
    CHECK_EQ(input.type, v8::form::ItemType::Field);
    CHECK_EQ(input.name, u"ПолеСтрока");
    CHECK_EQ(input.title, u"Строка");
    CHECK_EQ(input.fieldKindCode, 2);
    CHECK_EQ(input.fieldKind, v8::form::FieldKind::Input);
    CHECK_EQ(input.titleLocation, v8::form::TitleLocation::Left);
    CHECK_EQ(input.showTitle, true);
    CHECK_EQ(input.visible, true);
    CHECK(input.tooltip.empty());

    // Флажок без подписи и скрытый в форме.
    const v8::form::Item& checkBox = group.children[1];
    CHECK_EQ(checkBox.fieldKind, v8::form::FieldKind::CheckBox);
    CHECK_EQ(checkBox.titleLocation, v8::form::TitleLocation::None);
    // ShowTitle у поля не выводится из TitleLocation: выгрузка его не пишет,
    // и умолчание — true; заголовок не выводится из-за `None` (ADR-0218).
    CHECK_EQ(checkBox.showTitle, true);
    CHECK_EQ(checkBox.visible, false);

    // Кнопка: заголовок берётся из второй записи после имени.
    const v8::form::Item& button = group.children[2];
    CHECK_EQ(button.type, v8::form::ItemType::Button);
    CHECK_EQ(button.name, u"КнопкаДействие");
    CHECK_EQ(button.title, u"Действие");

    // Переключатель: подписи списка выбора читаются из самой формы.
    const v8::form::Item& radio = group.children[3];
    CHECK_EQ(radio.fieldKind, v8::form::FieldKind::RadioButton);
    CHECK_EQ(radio.choiceItems.size(), std::size_t{2});
    CHECK_EQ(radio.choiceItems[0], u"Первый");
    CHECK_EQ(radio.choiceItems[1], u"Второй");

    // Страницы: группа-контейнер вида 3 и страница вида 4 с блоком {18,…}.
    const v8::form::Item& pages = form.items[2];
    CHECK_EQ(pages.type, v8::form::ItemType::Group);
    CHECK_EQ(pages.groupKind, 3);
    CHECK_EQ(pages.name, u"Страницы");
    CHECK_EQ(pages.children.size(), std::size_t{1});
    const v8::form::Item& page = pages.children[0];
    CHECK_EQ(page.groupKind, 4);
    CHECK_EQ(page.name, u"СтраницаПервая");
    CHECK_EQ(page.title, u"Первая");
    CHECK_EQ(page.showTitle, false);
    CHECK_EQ(page.pageMode, 3);

    // Таблица с колонками-полями.
    const v8::form::Item& table = form.items[3];
    CHECK_EQ(table.type, v8::form::ItemType::Table);
    CHECK_EQ(table.name, u"ТаблицаСписок");
    CHECK_EQ(table.title, u"Список");
    CHECK_EQ(table.children.size(), std::size_t{2});
    CHECK_EQ(table.children[0].type, v8::form::ItemType::Field);
    CHECK_EQ(table.children[0].name, u"КолонкаКод");
    CHECK_EQ(table.children[0].title, u"Код");
    CHECK_EQ(table.children[1].name, u"КолонкаНаименование");

    // Реквизиты и команды.
    CHECK_EQ(form.attributes.size(), std::size_t{2});
    CHECK_EQ(form.attributes[0].name, u"Строка");
    CHECK_EQ(form.attributes[0].synonym, u"Строка");
    CHECK(form.attributes[0].typeHint.empty());
    CHECK_EQ(form.attributes[1].name, u"Число");
    CHECK_EQ(form.attributes[1].synonym, u"Число");
    CHECK_EQ(form.commands.size(), std::size_t{1});
    CHECK_EQ(form.commands[0].name, u"КомандаПервая");
    CHECK_EQ(form.commands[0].synonym, u"Первая");
}

V8_TEST(form_binary_command_bars_are_auto_command_bars) {
    // Группа вида 9 — командная панель: и панель самой формы (ссылка
    // `{-1,GUID}`, строка листа под заголовком), и панель таблицы
    // (`{22,{номер,GUID},…}`, своя строка у таблицы).  Выгрузка пишет обе
    // одинаково — `<AutoCommandBar>`, поэтому модель двоичной записи даёт тот
    // же вид `AutoCommandBar`, а место панели задаётся её положением в дереве
    // (ADR-0209, ADR-0221).
    const std::vector<std::u16string> items = {
        groupItem(-1, u"ФормаКоманднаяПанель", 9, u"", {}),
        groupItem(1, u"ПанельТаблицы", 9, u"", {}),
    };
    const std::u16string text = formPayload(4, formHeader(u"", true, 1, items), u"",
                                            listSection(0, {}), listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK_EQ(form.items.size(), std::size_t{2});
    CHECK_EQ(form.items[0].type, v8::form::ItemType::AutoCommandBar);
    CHECK_EQ(form.items[0].groupKind, 9);
    CHECK_EQ(form.items[0].name, u"ФормаКоманднаяПанель");
    CHECK_EQ(form.items[1].type, v8::form::ItemType::AutoCommandBar);
    CHECK_EQ(form.items[1].groupKind, 9);
    CHECK_EQ(form.items[1].name, u"ПанельТаблицы");
}

V8_TEST(form_binary_table_additions_and_command_bar_autofill) {
    // Дополнения таблицы — `<SearchStringAddition>`, `<ViewStatusAddition>` и
    // `<SearchControlAddition>` — платформа пишет её детьми со своим кодом вида
    // перед именем (0 — строка поиска, 1 — состояние просмотра, 2 — управление
    // поиском), а выводит в панели таблицы.  В модели это те же признаки, что
    // у разбора XML, иначе у формы из базы в панели не было ни поля
    // «Поиск (Ctrl+F)», ни лупы (ADR-0211).
    auto additionItem = [](int id, std::u16string_view name, int kind) {
        std::vector<std::u16string> fields(24, u"0");
        fields[0] = u"5";
        fields[1] = itemRef(id);
        fields[5] = number(kind);
        fields[6] = std::u16string(name);
        return joinSlots(fields);
    };
    // Панель таблицы с выключенным автозаполнением (`<Autofill>false</Autofill>`
    // в выгрузке): двадцатое поле записи панели — блок `{0,0,0}`, у
    // автозаполняемой панели там `{0,0,1}` (замер по форме документа
    // «АвансовыйОтчет» 8.3.27).
    const std::vector<std::u16string> tableChildren = {
        groupItem(85, u"ПрочиеРасходыКоманднаяПанель", 9, u"", {},
                  u"{0,0,0}"),
        additionItem(264, u"ПрочиеРасходыСтрокаПоиска", 0),
        additionItem(267, u"ПрочиеРасходыСостояниеПросмотра", 1),
        additionItem(270, u"ПрочиеРасходыУправлениеПоиском", 2),
    };
    const std::vector<std::u16string> items = {
        tableItem(83, u"ПрочиеРасходы", u"Прочие расходы", tableChildren),
        groupItem(591, u"ДокументыЗакупкиКоманднаяПанель", 9, u"", {},
                  u"{0,0,1}"),
    };
    const std::u16string text = formPayload(4, formHeader(u"", true, 1, items), u"",
                                            listSection(0, {}), listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK_EQ(form.items.size(), std::size_t{2});
    const v8::form::Item& table = form.items[0];
    CHECK_EQ(table.type, v8::form::ItemType::Table);
    CHECK(table.hasSearchString);
    CHECK(table.hasSearchControl);
    // Сами дополнения остаются детьми: вид у них — «Строка поиска».
    CHECK_EQ(table.children.size(), std::size_t{4});
    CHECK_EQ(table.children[1].type, v8::form::ItemType::Search);
    CHECK_EQ(table.children[1].groupKind, 0);
    CHECK_EQ(table.children[3].groupKind, 2);
    const v8::form::Item& ownBar = table.children[0];
    CHECK(ownBar.type == v8::form::ItemType::AutoCommandBar ||
          ownBar.groupKind == 9);
    CHECK(ownBar.hasAutofill);
    CHECK(!ownBar.autofill);
    // У второй панели автозаполнение включено — дополнения таблицы платформа
    // выводит в неё.
    CHECK(form.items[1].hasAutofill);
    CHECK(form.items[1].autofill);
}

V8_TEST(form_parse_field_horizontal_align) {
    // Выравнивание значения поля (`HorizontalAlign`) — семнадцатое поле после
    // имени (двадцать третье в узле): 0 — Left, 1 — Center, 2 — Right, 3 —
    // значение по умолчанию, тег в XML не пишется.  Сверено с Form.xml: суммы
    // панели итогов «Авансового отчёта» — Right, «Отклонено» — по умолчанию.
    const std::vector<std::u16string> items = {
        fieldItem(1, u"СуммаВправо", 2, u"Сумма", 1, true, {}, {}, {}, 2),
        fieldItem(2, u"ФлажокЦентр", 3, u"Флажок", 0, true, {}, {}, {}, 1),
        fieldItem(3, u"ПолеВлево", 2, u"Поле", 1, true, {}, {}, {}, 0),
        fieldItem(4, u"ПолеАвто", 2, u"Поле", 1, true),
    };
    const std::u16string text = formPayload(4, formHeader(u"", true, 1, items), u"",
                                            listSection(4, {}), listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK_EQ(form.items.size(), std::size_t{4});
    CHECK_EQ(form.items[0].horizontalAlign, 2);
    CHECK_EQ(form.items[1].horizontalAlign, 1);
    CHECK_EQ(form.items[2].horizontalAlign, 0);
    // В форме значение по умолчанию — «не задано», а не «влево»: иначе
    // рендерер выравнивал бы по левому краю всё, что платформа не указала.
    CHECK_EQ(form.items[3].horizontalAlign, -1);
}

V8_TEST(form_parse_version3) {
    const std::vector<std::uint8_t> payload = utf8Bytes(buildVersion3Form());

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(payload, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.formatVersion, 3);
    CHECK(form.title.empty());
    CHECK_EQ(form.autoTitle, true);
    CHECK_EQ(form.items.size(), std::size_t{1});
    CHECK_EQ(form.items[0].name, u"ПолеВвода");
    CHECK_EQ(form.items[0].title, u"Значение");
    CHECK_EQ(form.items[0].fieldKind, v8::form::FieldKind::Input);
}

V8_TEST(form_parse_version2_legacy_record) {
    const std::vector<std::uint8_t> payload = bomBytes(buildVersion2Form());

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(payload, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.formatVersion, 2);
    CHECK_EQ(form.title, u"Старая форма");
    CHECK_EQ(form.items.size(), std::size_t{4});
    if (form.items.size() != 4) {
        return;
    }

    // Группа: старый код 19 остаётся кодом группы, а блок 17 даёт ориентацию,
    // представление и показ заголовка.  Видимость лежит после счётчика детей.
    const v8::form::Item& group = form.items[0];
    CHECK(group.type == v8::form::ItemType::Group);
    CHECK_EQ(group.typeCode, 19);
    CHECK_EQ(group.groupKind, 5);
    CHECK_EQ(group.orientation, 1);
    CHECK(group.representation == v8::form::GroupRepresentation::Weak);
    CHECK(!group.showTitle);
    CHECK(!group.visible);

    // Кнопка: старый код 22 — именно кнопка, а не группа.  Её видимость —
    // двадцать восьмое поле (индекс 27) старой записи.
    const v8::form::Item& button = form.items[1];
    CHECK(button.type == v8::form::ItemType::Button);
    CHECK_EQ(button.typeCode, 22);
    CHECK_EQ(button.groupKind, -1);
    CHECK(!button.visible);
    CHECK_EQ(button.title, u"Старая кнопка");

    // Таблица: код 47 в версии 2 и видимость на девятнадцать полей от конца.
    const v8::form::Item& table = form.items[2];
    CHECK(table.type == v8::form::ItemType::Table);
    CHECK_EQ(table.typeCode, 47);
    CHECK(!table.visible);

    // Поле ввода: запись макета с кодом 30 читается как современная 36 —
    // ширина, растяжение и TextEdit берутся из тех же полей.
    const v8::form::Item& field = form.items[3];
    CHECK(field.type == v8::form::ItemType::Field);
    CHECK(field.fieldKind == v8::form::FieldKind::Input);
    CHECK_EQ(field.title, u"Старое поле");
    CHECK_EQ(field.widthUnits, 23);
    CHECK(field.hasHorizontalStretch);
    CHECK(!field.horizontalStretch);
    CHECK(!field.textEdit);
}

V8_TEST(form_rejects_foreign_data) {
    v8::form::Form form;
    std::u16string error;

    const std::vector<std::uint8_t> notAForm = utf8Bytes(u"совсем не форма");
    CHECK(!v8::form::parseForm(notAForm, &form, &error));
    CHECK(!error.empty());

    error.clear();
    const std::vector<std::uint8_t> brokenBraces = utf8Bytes(u"{4,{1,2");
    CHECK(!v8::form::parseForm(brokenBraces, &form, &error));
    CHECK(!error.empty());

    error.clear();
    const std::vector<std::uint8_t> unknownVersion = utf8Bytes(u"{5,{1},0}");
    CHECK(!v8::form::parseForm(unknownVersion, &form, &error));
    CHECK(error.find(u"формат") != std::u16string::npos);

    error.clear();
    const std::vector<std::uint8_t> empty;
    CHECK(!v8::form::parseForm(empty, &form, &error));
    CHECK(!error.empty());

    // Разбор прошёл, но в форме нет ни элементов, ни модуля.
    error.clear();
    const std::u16string emptyForm = formPayload(
        4, formHeader(u"", true, 1, {}), u"", listSection(4, {}), listSection(0, {}));
    CHECK(!v8::form::parseForm(utf8Bytes(emptyForm), &form, &error));
    CHECK(error.find(u"элементов") != std::u16string::npos);
}

V8_TEST(form_looks_like_form) {
    std::u16string module;
    const std::u16string version4 = buildVersion4Form(&module);
    const std::u16string version3 = buildVersion3Form();
    const std::u16string version2 = buildVersion2Form();

    CHECK(v8::form::looksLikeForm(bomBytes(version4)));
    CHECK(v8::form::looksLikeForm(utf8Bytes(version3)));
    CHECK(v8::form::looksLikeForm(bomBytes(version2)));
    CHECK(!v8::form::looksLikeForm(utf8Bytes(u"совсем не форма")));
    CHECK(!v8::form::looksLikeForm(utf8Bytes(u"{5,{1},0}")));
    CHECK(!v8::form::looksLikeForm(utf8Bytes(u"{4,{1,2")));
    CHECK(!v8::form::looksLikeForm(std::vector<std::uint8_t>{}));
}

V8_TEST(form_marks_command_bar_children_as_buttons) {
    using v8::form::ItemType;

    // Современная платформа пишет кнопку командной панели кодом поля 34 без
    // вида поля: по записи это неотличимо от поля, но место в панели делает
    // её кнопкой.  Отдельное поле с видом ввода остаётся полем.
    std::vector<std::u16string> buttonFields(44, u"0");
    buttonFields[0] = u"34";
    buttonFields[1] = itemRef(2);
    buttonFields[5] = u"0";
    buttonFields[6] = u"ФормаОбщаяКомандаИсторияИзменений";
    buttonFields[7] = u"1";
    const std::vector<std::u16string> barChildren = {
        joinSlots(buttonFields),
        fieldItem(3, u"ПолеСтрока", 2, u"Строка", 1, true),
    };
    const std::vector<std::u16string> items = {
        groupItem(1, u"ФормаКоманднаяПанель", 9, u"", barChildren),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{1});
    if (form.items.empty()) {
        return;
    }
    CHECK(form.items[0].type == ItemType::AutoCommandBar);
    CHECK_EQ(form.items[0].children.size(), std::size_t{2});
    if (form.items[0].children.size() != 2) {
        return;
    }
    CHECK(form.items[0].children[0].type == ItemType::Button);
    CHECK_EQ(form.items[0].children[0].name, u"ФормаОбщаяКомандаИсторияИзменений");
    CHECK(form.items[0].children[1].type == ItemType::Field);
}

V8_TEST(form_group_popup_behavior_from_layout) {
    using v8::form::GroupBehavior;

    // Поведение группы — двадцать девятое поле узла макета: 1 — Collapsible,
    // 2 — PopUp (всплывающая «Итого» подвала), 3 — Usual.  Без разбора кода 2
    // таблица итогов оставалась на полотне формы вместо ссылки.
    const std::vector<std::u16string> items = {
        groupItem(1, u"ГруппаИтого", 5, u"Итого", {},
                  layoutRecord(1, 1, 1, 1, 0, 0, 3, 2)),
        groupItem(2, u"ГруппаОбычная", 5, u"Обычная", {},
                  layoutRecord(1, 1, 1, 1, 0, 0, 3, 3)),
        groupItem(3, u"ГруппаСвёрнутая", 5, u"Свёрнутая", {},
                  layoutRecord(1, 1, 1, 1, 1, 1, 3, 1)),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK_EQ(form.items.size(), std::size_t{3});
    if (form.items.size() != 3) {
        return;
    }
    CHECK(form.items[0].behavior == GroupBehavior::PopUp);
    CHECK_EQ(form.items[0].hasBehavior, true);
    CHECK(form.items[1].behavior == GroupBehavior::Usual);
    CHECK(form.items[2].behavior == GroupBehavior::Collapsible);
}

V8_TEST(form_binary_attributes_fill_captions_and_table_columns) {
    using v8::form::ItemType;
    using v8::form::ValueKind;

    // Двоичная форма не пишет заголовок поля, который 1С выводит по синониму
    // реквизита формы, а колонки таблицы значений адресует номерами:
    // {1,{12}} — поле реквизита, {2,{16},{52}} — колонка 52 таблицы 16.
    const std::vector<std::u16string> items = {
        fieldItem(1, u"Получено", 2, u"", 0, true, {}, u"{1,{12}}"),
        tableItemWithPath(
            2, u"ТаблицаИтогов", u"{1,{16}}",
            {fieldItem(3, u"ТаблицаИтоговВалюта", 2, u"", 1, true, {}, u"{2,{16},{1}}"),
             fieldItem(4, u"ТаблицаИтоговЦельВыдачи", 2, u"", 1, true, {},
                       u"{2,{16},{52}}")}),
    };
    const std::vector<std::u16string> attributes = {
        attributeEntry(12, u"СуммаПолучено", u"Получен аванс"),
        valueTableAttributeEntry(16, u"ТаблицаИтогов", u"Таблица итогов",
                                 {valueTableColumn(1, u"Валюта", u"Валюта"),
                                  valueTableColumn(52, u"ЦельВыдачи", u"Цель выдачи")},
                                 u"{\"Pattern\",{\"#\",\"0\"}}", u"{0,1,{1,{52}}}"),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK_EQ(form.attributes.size(), std::size_t{2});
    CHECK_EQ(form.items.size(), std::size_t{2});
    if (form.items.size() != 2) {
        return;
    }
    if (form.attributes.size() == 2) {
        CHECK_EQ(form.attributes[0].id, 12);
        CHECK_EQ(form.attributes[1].id, 16);
        CHECK_EQ(form.attributes[1].columns.size(), std::size_t{2});
        CHECK_EQ(form.attributes[1].useAlwaysFields.size(), std::size_t{1});
        if (form.attributes[1].useAlwaysFields.size() == 1) {
            CHECK_EQ(form.attributes[1].useAlwaysFields[0], u"ТаблицаИтогов.ЦельВыдачи");
        }
        if (form.attributes[1].columns.size() == 2) {
            CHECK_EQ(form.attributes[1].columns[1].id, 52);
            CHECK_EQ(form.attributes[1].columns[1].synonym, u"Цель выдачи");
            CHECK(form.attributes[1].columns[1].kind == ValueKind::Number);
        }
    }

    // Поле реквизита формы: путь числом, подпись и вид — из реквизита.
    const v8::form::Item& field = form.items[0];
    CHECK_EQ(field.attributeId, 12);
    CHECK_EQ(field.synonym, u"Получен аванс");
    CHECK(field.valueKind == ValueKind::String);

    // Таблица значений: у таблицы — номер реквизита, у колонок — номера
    // колонок и подписи из их синонимов.
    const v8::form::Item& table = form.items[1];
    CHECK(table.type == ItemType::Table);
    CHECK_EQ(table.attributeId, 16);
    CHECK_EQ(table.children.size(), std::size_t{2});
    if (table.children.size() == 2) {
        CHECK_EQ(table.children[0].columnId, 1);
        CHECK_EQ(table.children[0].synonym, u"Валюта");
        CHECK_EQ(table.children[1].columnId, 52);
        CHECK_EQ(table.children[1].synonym, u"Цель выдачи");
        CHECK(table.children[1].valueKind == ValueKind::Number);
    }
}

V8_TEST(form_titles) {
    using v8::form::FieldKind;
    using v8::form::ItemType;

    CHECK_EQ(v8::form::itemTypeTitle(ItemType::Group), u"Группа");
    CHECK_EQ(v8::form::itemTypeTitle(ItemType::Field), u"Поле");
    CHECK_EQ(v8::form::itemTypeTitle(ItemType::Button), u"Кнопка");
    CHECK_EQ(v8::form::itemTypeTitle(ItemType::Table), u"Таблица");
    CHECK_EQ(v8::form::itemTypeTitle(ItemType::Decoration), u"Декорация");
    CHECK_EQ(v8::form::itemTypeTitle(ItemType::Column), u"Колонка");
    CHECK_EQ(v8::form::itemTypeTitle(ItemType::Search), u"Строка поиска");
    CHECK_EQ(v8::form::itemTypeTitle(ItemType::AutoCommandBar), u"Командная панель");
    CHECK_EQ(v8::form::itemTypeTitle(ItemType::Other), u"Прочее");

    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::Label), u"Надпись");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::Input), u"Поле ввода");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::CheckBox), u"Флажок");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::Picture), u"Поле картинки");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::RadioButton), u"Переключатель");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::SpreadSheetDocument),
             u"Табличный документ");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::TextDocument), u"Текстовый документ");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::Calendar), u"Календарь");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::ProgressBar), u"Индикатор");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::TrackBar), u"Полоса прокрутки");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::Chart), u"Диаграмма");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::GraphicalSchema),
             u"Графическая схема");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::HTMLDocument), u"HTML-документ");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::FormattedDocument),
             u"Форматированный документ");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::Planner), u"Планировщик");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::PDFDocument), u"PDF-документ");
    CHECK_EQ(v8::form::fieldKindTitle(FieldKind::Unknown), u"Поле");

    CHECK_EQ(v8::form::groupKindTitle(9), u"Командная панель");
    CHECK_EQ(v8::form::groupKindTitle(6), u"Группа кнопок");
    CHECK_EQ(v8::form::groupKindTitle(8), u"Контекстное меню");
    CHECK_EQ(v8::form::groupKindTitle(5), u"Обычная группа");
    CHECK_EQ(v8::form::groupKindTitle(4), u"Страница");
    CHECK_EQ(v8::form::groupKindTitle(3), u"Страницы");
    CHECK_EQ(v8::form::groupKindTitle(1), u"Подменю");
    CHECK_EQ(v8::form::groupKindTitle(0), u"Группа");

    // Вид элемента для дерева и таблицы раскладки: подменю называется
    // «Подменю» независимо от разбора — группа вида 1 двоичной формы и
    // `<Popup>` выгрузки дают одно название (ADR-0215).
    v8::form::Item popupButton;
    popupButton.type = ItemType::Button;
    popupButton.popup = true;
    CHECK_EQ(v8::form::itemKindTitle(popupButton), u"Подменю");
    v8::form::Item button;
    button.type = ItemType::Button;
    CHECK_EQ(v8::form::itemKindTitle(button), u"Кнопка");
    v8::form::Item submenuGroup;
    submenuGroup.type = ItemType::Group;
    submenuGroup.groupKind = 1;
    CHECK_EQ(v8::form::itemKindTitle(submenuGroup), u"Подменю");
    v8::form::Item inputField;
    inputField.type = ItemType::Field;
    inputField.fieldKind = FieldKind::Input;
    CHECK_EQ(v8::form::itemKindTitle(inputField), u"Поле ввода");
}

V8_TEST(form_xml_parses_titles_data_paths_and_tables) {
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <AutoCommandBar name="ФормаКоманднаяПанель" id="-1">
        <ChildItems>
            <Button name="Записать" id="1">
                <CommandName>Form.StandardCommand.Write</CommandName>
            </Button>
            <Popup name="ПодменюПечать" id="7">
                <Title><v8:item><v8:lang>ru</v8:lang><v8:content>Печать</v8:content></v8:item></Title>
            </Popup>
        </ChildItems>
    </AutoCommandBar>
    <ChildItems>
        <LabelDecoration name="Пояснение" id="2">
            <Title><v8:item><v8:lang>ru</v8:lang><v8:content>Привет</v8:content></v8:item></Title>
        </LabelDecoration>
        <UsualGroup name="Группа" id="3">
            <Group>Horizontal</Group>
            <ChildItems>
                <InputField name="Поле" id="4"><DataPath>Объект.Имя</DataPath><MultiLine>true</MultiLine></InputField>
            </ChildItems>
        </UsualGroup>
        <Table name="Список" id="5">
            <DataPath>Список</DataPath>
            <ChildItems>
                <InputField name="СписокСсылка" id="6">
                    <DataPath>Список.Ссылка</DataPath>
                </InputField>
            </ChildItems>
        </Table>
    </ChildItems>
    <Attributes>
        <Attribute name="Список" id="1">
            <Title><v8:item><v8:lang>ru</v8:lang><v8:content>Список</v8:content></v8:item></Title>
            <Type><v8:Type>v8:ValueTable</v8:Type></Type>
            <Columns>
                <Column name="Ссылка" id="1">
                    <Title><v8:item><v8:lang>ru</v8:lang><v8:content>Ссылка</v8:content></v8:item></Title>
                </Column>
            </Columns>
        </Attribute>
    </Attributes>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.items.size(), 4u);
    CHECK(form.items[0].type == v8::form::ItemType::AutoCommandBar);
    CHECK_EQ(form.items[0].groupKind, 9);
    CHECK_EQ(form.items[0].children.size(), 2u);
    CHECK_EQ(form.items[0].children[0].title, u"Записать");
    // Подменю выгрузки — кнопка с `popup`, но платформа и дерево называют её
    // «Подменю», как и группу вида 1 двоичной формы (ADR-0215).
    CHECK(form.items[0].children[1].type == v8::form::ItemType::Button);
    CHECK(form.items[0].children[1].popup);
    CHECK_EQ(form.items[0].children[1].title, u"Печать");
    CHECK_EQ(v8::form::itemKindTitle(form.items[0].children[1]), u"Подменю");
    CHECK_EQ(form.items[1].title, u"Привет");
    CHECK(form.items[2].orientation == 1);
    CHECK(form.items[2].children[0].multiLine);
    CHECK_EQ(form.items[3].children[0].title, u"Ссылка");
    CHECK_EQ(form.attributes.size(), 1u);
    CHECK_EQ(form.attributes[0].columns.size(), 1u);
}

V8_TEST(form_xml_reads_use_always_fields_of_value_table_columns) {
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core" xmlns:xs="http://www.w3.org/2001/XMLSchema">
    <Attributes>
        <Attribute name="Таблица" id="2">
            <Type><v8:Type>v8:ValueTable</v8:Type></Type>
            <UseAlways>
                <Field>Таблица.Сумма</Field>
                <Field>Таблица.Комментарий</Field>
            </UseAlways>
            <Columns>
                <Column name="Сумма" id="1"><Type><v8:Type>xs:decimal</v8:Type></Type></Column>
                <Column name="Комментарий" id="2"><Type><v8:Type>xs:string</v8:Type></Type></Column>
                <Column name="Код" id="3"><Type><v8:Type>xs:string</v8:Type></Type></Column>
            </Columns>
        </Attribute>
    </Attributes>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.attributes.size(), 1u);
    if (form.attributes.size() != 1) {
        return;
    }
    CHECK_EQ(form.attributes[0].columns.size(), 3u);
    CHECK_EQ(form.attributes[0].useAlwaysFields.size(), 2u);
    if (form.attributes[0].useAlwaysFields.size() == 2) {
        CHECK_EQ(form.attributes[0].useAlwaysFields[0], u"Таблица.Сумма");
        CHECK_EQ(form.attributes[0].useAlwaysFields[1], u"Таблица.Комментарий");
    }
}


V8_TEST(form_xml_parses_table_command_bar_and_search_additions) {
    // Панель таблицы лежит в `<AutoCommandBar>` рядом с `<ChildItems>`, а
    // строка поиска и кнопка управления поиском — в «дополнениях» таблицы.
    // Без разбора этих узлов превью рисовало таблицу без панели команд и без
    // «Поиск (Ctrl+F)» (ADR-0148).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <Table name="Список" id="5">
            <DataPath>Список</DataPath>
            <AutoCommandBar name="СписокКоманднаяПанель" id="-1">
                <ChildItems>
                    <Button name="Добавить" id="7">
                        <Type>CommandBarButton</Type>
                        <CommandName>Form.Item.Список.StandardCommand.Add</CommandName>
                    </Button>
                    <Button name="ПереместитьВверх" id="8">
                        <Type>CommandBarButton</Type>
                        <CommandName>Form.Item.Список.StandardCommand.MoveUp</CommandName>
                    </Button>
                </ChildItems>
            </AutoCommandBar>
            <SearchStringAddition name="СписокСтрокаПоиска" id="9">
                <AdditionalSource><Item>Список</Item></AdditionalSource>
            </SearchStringAddition>
            <SearchControlAddition name="СписокУправлениеПоиском" id="10"/>
            <ChildItems>
                <InputField name="СписокСсылка" id="6">
                    <DataPath>Список.Ссылка</DataPath>
                </InputField>
            </ChildItems>
        </Table>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.items.size(), 1u);
    const v8::form::Item& table = form.items[0];
    CHECK(table.type == v8::form::ItemType::Table);
    CHECK(table.hasSearchString);
    CHECK(table.hasSearchControl);
    // Панель идёт первой — так её и рисует 1С: полосой над шапкой колонок.
    CHECK_EQ(table.children.size(), 2u);
    CHECK(table.children[0].type == v8::form::ItemType::AutoCommandBar);
    CHECK_EQ(table.children[0].children.size(), 2u);
    // Подпись стандартной команды элемента-таблицы берётся из словаря
    // платформы, а не из хвоста имени: «Add» иначе попадал в панель как есть.
    CHECK_EQ(table.children[0].children[0].title, u"Добавить");
    CHECK_EQ(table.children[0].children[1].title, u"Переместить вверх");
    // Представления в выгрузке нет — платформа пишет `<Representation>` только
    // для заданного в Конфигураторе вида, — а «Добавить» на панели табличной
    // части 1С рисует подписью: у клиента 8.3.27 кнопка занимает 84 px (замер,
    // ADR-0210).  Вид остаётся `Auto`.
    CHECK(table.children[0].children[0].buttonRepresentation.empty());
    CHECK(table.children[0].children[1].buttonRepresentation.empty());
    CHECK_EQ(table.children[1].dataPath, u"Список.Ссылка");
}

V8_TEST(form_xml_label_synonym_and_table_standard_command_titles) {
    // Два правила выгрузки, без которых панель и подвал расходились с базой
    // (ADR-0216).  Первое: `<Title>` у поля платформа пишет только там, где
    // заголовок отличается от синонима реквизита формы, — у надписи «Валюта»
    // подписи в XML нет, и без переноса синонима раскладка считала надпись
    // местом под значением (`isValueLabel`) и вовсе не выводила её.
    // Второе: у кнопок панели таблицы подписи в XML нет, её даёт вид
    // стандартной команды из пути `Form.Item.<Таблица>.StandardCommand.<вид>`;
    // без словаря кнопки назывались «Find» и «CancelSearch».
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <UsualGroup name="ГруппаПодвал" id="1">
            <Group>Horizontal</Group>
            <ChildItems>
                <LabelField name="Валюта" id="2">
                    <DataPath>Валюта</DataPath>
                    <TitleLocation>Top</TitleLocation>
                </LabelField>
            </ChildItems>
        </UsualGroup>
        <Table name="Список" id="3">
            <DataPath>Список</DataPath>
            <AutoCommandBar name="СписокКоманднаяПанель" id="-1">
                <ChildItems>
                    <Button name="СписокНайти" id="4">
                        <Type>CommandBarButton</Type>
                        <CommandName>Form.Item.Список.StandardCommand.Find</CommandName>
                    </Button>
                    <Button name="СписокОтменитьПоиск" id="5">
                        <Type>CommandBarButton</Type>
                        <CommandName>Form.Item.Список.StandardCommand.CancelSearch</CommandName>
                    </Button>
                </ChildItems>
            </AutoCommandBar>
        </Table>
    </ChildItems>
    <Attributes>
        <Attribute name="Валюта" id="1">
            <Title><v8:item><v8:lang>ru</v8:lang><v8:content>Валюта</v8:content></v8:item></Title>
        </Attribute>
    </Attributes>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.items.size(), 2u);
    const v8::form::Item& label = form.items[0].children[0];
    CHECK(label.title.empty());
    CHECK_EQ(label.synonym, u"Валюта");
    // Синоним делает надпись подписью: заголовок включён, значит это не место
    // под значение, а подпись 49 px — как у формы из базы.
    CHECK(label.showTitle);
    CHECK(label.titleLocation == v8::form::TitleLocation::Top);
    const v8::form::Item& bar = form.items[1].children[0];
    CHECK_EQ(bar.children.size(), 2u);
    CHECK_EQ(bar.children[0].title, u"Найти");
    CHECK_EQ(bar.children[1].title, u"Отменить поиск");
}

V8_TEST(form_binary_table_standard_command_title_by_reference_guid) {
    // Кнопка панели таблицы хранит ссылку парой `{номер, GUID коллекции}`:
    // команда формы лежит в коллекции `kItemGuid`, стандартная команда
    // платформы — в своей со своим GUID.  Пока GUID не сравнивался, «Найти» с
    // номером 3 находила первую команду формы с тем же номером и подписывалась
    // «Исключить строки»; картинка той команды (значок «минус») рисовала
    // кнопку пиктограммой 30 px вместо подписи (ADR-0217).
    const std::u16string standardGuid = u"c0519548-2a9a-44de-a25e-faf01e089d4d";
    const std::vector<std::u16string> barChildren = {
        tableStandardButtonItem(2, u"ТаблицаИсключитьСтроки", 3, kItemGuid),
        tableStandardButtonItem(3, u"ТаблицаНайти", 3, standardGuid),
    };
    const std::vector<std::u16string> tableChildren = {
        groupItem(-1, u"ТаблицаКоманднаяПанель", 9, u"", barChildren),
    };
    const std::vector<std::u16string> items = {
        tableItemWithPath(1, u"Таблица", u"{1,{1}}", tableChildren),
    };
    const std::vector<std::u16string> commands = {
        commandEntry(3, u"ИсключитьСтроки", u"Исключить строки"),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(5, commands));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{1});
    if (form.items.empty() || form.items[0].children.empty()) {
        return;
    }
    const v8::form::Item& bar = form.items[0].children[0];
    CHECK_EQ(bar.children.size(), std::size_t{2});
    if (bar.children.size() != 2) {
        return;
    }
    // Своя команда формы — по паре номеров и GUID коллекции.
    const v8::form::Item& exclude = bar.children[0];
    CHECK_EQ(exclude.title, u"Исключить строки");
    CHECK_EQ(exclude.commandName, u"Form.Command.ИсключитьСтроки");
    // Стандартная команда: команды формы с таким номером нет, подпись — по
    // виду команды из имени кнопки после имени таблицы.
    const v8::form::Item& find = bar.children[1];
    CHECK_EQ(find.title, u"Найти");
    CHECK_EQ(find.commandName, u"Form.Item.Таблица.StandardCommand.Find");
    CHECK(find.synonym.empty());
    CHECK(find.picture.empty());
    // Представление остаётся `Auto`: «Найти» на панели — подпись, а не значок.
    CHECK(find.buttonRepresentation.empty());
}

V8_TEST(form_binary_form_standard_command_title_from_name_suffix) {
    // Кнопки панели формы ссылаются на стандартные команды платформы тем же
    // способом, что и панель таблицы, но имя элемента склеено с префиксом
    // «Форма»/«Список»: «СписокСправка», «СписокРаспоряженийНайти».  Вид
    // команды ищется по хвосту словаря, иначе подписью становилось имя
    // элемента с префиксом (ADR-0217).
    const std::u16string standardGuid = u"c0519548-2a9a-44de-a25e-faf01e089d4d";
    const std::vector<std::u16string> barChildren = {
        tableStandardButtonItem(1, u"СписокСправка", 3, standardGuid),
        tableStandardButtonItem(2, u"СписокРаспоряженийНайти", 3, standardGuid),
        tableStandardButtonItem(3, u"ФормаУстановитьПометкуУдаления", 3, standardGuid),
    };
    const std::vector<std::u16string> items = {
        groupItem(-1, u"ФормаКоманднаяПанель", 9, u"", barChildren),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(5, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{1});
    if (form.items.empty()) {
        return;
    }
    const v8::form::Item& bar = form.items[0];
    CHECK_EQ(bar.children.size(), std::size_t{3});
    if (bar.children.size() != 3) {
        return;
    }
    CHECK_EQ(bar.children[0].title, u"Справка");
    CHECK_EQ(bar.children[0].commandName, u"Form.StandardCommand.Help");
    CHECK_EQ(bar.children[1].title, u"Найти");
    CHECK_EQ(bar.children[1].commandName, u"Form.StandardCommand.Find");
    // Вид команды подписью не становится: кнопка без `<Title>` подписана
    // словарём платформы, а если вида там нет — именем элемента.  Раньше
    // подписью был ключ «SetDeletionMark» (ADR-0224).
    CHECK_EQ(bar.children[2].title, u"Установить пометку удаления");
}

V8_TEST(form_binary_hidden_button_and_decoration) {
    // Скрытые элементы запись хранит в своих полях: у кнопки это поле 26
    // (`<Visible>false</Visible>`), у декорации — поле 21; доступность кнопки
    // стоит в поле 7.  Пока они не читались, модель двоичной формы считала
    // скрытую кнопку и скрытую надпись видимыми, и превью рисовало то, чего в
    // 1С нет: надпись «Счёт списания» и кнопку подбора документов закупки.
    // Замер 1228 форм `Documents` УТ 11.5.22: 103 скрытые кнопки и 146
    // декораций дали 0, видимые — 1 (ADR-0224).
    const std::u16string standardGuid = u"c0519548-2a9a-44de-a25e-faf01e089d4d";
    const std::vector<std::u16string> barChildren = {
        buttonItemFlags(1, u"ПодобратьДокументы", u"", false, true, 12, kItemGuid),
        buttonItemFlags(2, u"ПроверитьКонтрагента", u"Проверить", true, false, 13, kItemGuid),
    };
    const std::vector<std::u16string> items = {
        groupItem(-1, u"ФормаКоманднаяПанель", 9, u"", barChildren),
        labelDecorationItem(3, u"ЗаголовокСчет", u"Счет списания:", false),
        labelDecorationItem(4, u"ЗаголовокСклад", u"Склад:", true),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(5, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{3});
    if (form.items.size() != 3) {
        return;
    }
    const v8::form::Item& bar = form.items[0];
    CHECK_EQ(bar.children.size(), std::size_t{2});
    if (bar.children.size() != 2) {
        return;
    }
    CHECK(!bar.children[0].visible);
    CHECK(bar.children[0].enabled);
    CHECK(bar.children[1].visible);
    CHECK(!bar.children[1].enabled);
    CHECK(!form.items[1].visible);
    CHECK_EQ(form.items[1].title, u"Счет списания:");
    CHECK(form.items[2].visible);
    CHECK_EQ(form.items[2].title, u"Склад:");
}

V8_TEST(form_binary_button_command_parameter_path) {
    // Параметр выполнения команды — то, что выгрузка пишет у кнопки тегом
    // `<DataPath>`, — лежит в поле 4 записи кнопки (`.9`): у документа
    // `{2,{1},{-5}}` значит «Объект.Ref», `{2,{1},{-8}}` — «Объект.RegisterRecords».
    // Пока поле не читалось, у общей команды конфигурации путь терялся, и
    // модель двоичной формы расходилась с выгрузкой в кнопках 40 форм (ADR-0226).
    const std::vector<std::u16string> barChildren = {
        buttonItemWithPath(1, u"ФормаОбщаяКомандаОбмен", u"{2,{1},{-5}}"),
        buttonItemWithPath(2, u"ФормаЗаписать", u""),
        buttonItemWithPath(3, u"ФормаОбщаяКомандаДвижения", u"{2,{1},{-8}}"),
    };
    const std::vector<std::u16string> items = {
        groupItem(-1, u"ФормаКоманднаяПанель", 9, u"", barChildren),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(5, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error, u"Document"));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{1});
    if (form.items.empty() || form.items[0].children.size() != 3) {
        return;
    }
    const v8::form::Item& bar = form.items[0];
    CHECK_EQ(bar.children[0].dataPath, u"Объект.Ref");
    CHECK_EQ(bar.children[2].dataPath, u"Объект.RegisterRecords");
    // Кнопка без параметра: поле 4 равно нулю, пути нет.
    CHECK(bar.children[1].dataPath.empty());
}

V8_TEST(form_binary_standard_attribute_code_by_object_kind) {
    // Отрицательный код отрезка пути считает позицию стандартного реквизита в
    // списке вида объекта, поэтому одно и то же число у документа и
    // справочника значит разное: `-5` — ссылка у документа и владелец у
    // справочника, `-8` — движения у документа и ссылка у справочника.  Вид
    // передаёт вызывающий (`parseForm`), и без него отрезок остаётся кодом:
    // подставить чужое имя хуже, чем показать код (ADR-0226).
    const std::vector<std::u16string> barChildren = {
        buttonItemWithPath(1, u"Первое", u"{2,{1},{-5}}"),
        buttonItemWithPath(2, u"Второе", u"{2,{1},{-8}}"),
    };
    const std::vector<std::u16string> items = {
        groupItem(-1, u"ФормаКоманднаяПанель", 9, u"", barChildren),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(5, {}));
    const auto paths = [&payload](std::u16string_view kind) {
        v8::form::Form form;
        std::u16string error;
        std::vector<std::u16string> result;
        if (!v8::form::parseForm(utf8Bytes(payload), &form, &error, kind)) {
            return result;
        }
        if (form.items.empty() || form.items[0].children.size() != 2) {
            return result;
        }
        for (const v8::form::Item& button : form.items[0].children) {
            result.push_back(button.dataPath);
        }
        return result;
    };
    // Документ: `-5` — ссылка, `-8` — движения.
    const std::vector<std::u16string> document = paths(u"Document");
    CHECK_EQ(document.size(), std::size_t{2});
    if (document.size() == 2) {
        CHECK_EQ(document[0], u"Объект.Ref");
        CHECK_EQ(document[1], u"Объект.RegisterRecords");
    }
    // Справочник: `-5` — владелец, `-8` — ссылка.
    const std::vector<std::u16string> catalog = paths(u"Catalog");
    CHECK_EQ(catalog.size(), std::size_t{2});
    if (catalog.size() == 2) {
        CHECK_EQ(catalog[0], u"Объект.Owner");
        CHECK_EQ(catalog[1], u"Объект.Ref");
    }
    // Вид не передан — код остаётся кодом.
    const std::vector<std::u16string> unknown = paths({});
    CHECK_EQ(unknown.size(), std::size_t{2});
    if (unknown.size() == 2) {
        CHECK_EQ(unknown[0], u"Объект.-5");
        CHECK_EQ(unknown[1], u"Объект.-8");
    }
}

V8_TEST(form_binary_button_parameter_path_in_table) {
    // Кнопка в панели таблицы адресует поле текущей строки той же записью, что
    // и поле: `{2,{номер элемента,GUID коллекции},{номер колонки}}`.  Путь
    // разрешается в `Items.<таблица>.CurrentData.<колонка>` проходом по
    // элементам формы — так же, как у поля (ADR-0226).
    const std::vector<std::u16string> barChildren = {
        buttonItemWithPath(5, u"ТаблицаОбщаяКомандаОтправить",
                           u"{2,{1," + std::u16string(kItemGuid) + u"},{4}}"),
    };
    const std::vector<std::u16string> tableChildren = {
        groupItem(-1, u"ТаблицаКоманднаяПанель", 9, u"", barChildren),
    };
    const std::vector<std::u16string> columns = {
        valueTableColumn(4, u"Сумма", u"Сумма"),
    };
    const std::vector<std::u16string> items = {
        tableItemWithPath(1, u"Итоги", u"{1,{1}}", tableChildren),
    };
    const std::vector<std::u16string> attributes = {
        valueTableAttributeEntry(1, u"Итоги", u"Итоги по валютам", columns),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(5, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{1});
    if (form.items.empty() || form.items[0].children.empty() ||
        form.items[0].children[0].children.size() != 1) {
        return;
    }
    const v8::form::Item& button = form.items[0].children[0].children[0];
    CHECK_EQ(button.dataPath, u"Items.Итоги.CurrentData.Сумма");
}

V8_TEST(form_binary_group_visibility_after_child_pairs) {
    // Видимость группы стоит перед представлением подсказки, на `22 + 2·count`:
    // после счётчика детей идут пары «GUID коллекции + запись ребёнка», поэтому
    // положение зависит от их числа.  Замер 1228 форм `Documents` УТ 11.5.22:
    // у 343 групп со `<Visible>false</Visible>` поле 0, у видимых 1 — у
    // подменю, группы кнопок, обычной группы, страниц, страницы, группы
    // колонок, командной панели и контекстного меню (ADR-0226).
    const std::vector<std::u16string> children = {
        buttonItem(5, u"Кнопка1", u"Одна"),
        buttonItem(6, u"Кнопка2", u"Две"),
        buttonItem(7, u"Кнопка3", u"Три"),
    };
    const std::vector<std::u16string> items = {
        groupItemWithChildren(-1, u"ФормаКоманднаяПанель", 9, u"", {}, false),
        groupItemWithChildren(2, u"ГруппаСкрытая", 5, u"Скрытая", children, false),
        groupItemWithChildren(3, u"ГруппаВидимая", 5, u"Видимая", children, true),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(5, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{3});
    if (form.items.size() != 3) {
        return;
    }
    // Пустой контейнер: видимость — двадцать третье поле записи.
    CHECK(!form.items[0].visible);
    // Дети: три пары сдвигают хвост на шесть полей.
    CHECK(!form.items[1].visible);
    CHECK(form.items[2].visible);
    CHECK_EQ(form.items[1].children.size(), std::size_t{3});
}

V8_TEST(form_binary_column_group_show_title) {
    // У группы колонок свой блок расположения — `.20` с кодом 2, а показ
    // заголовка в нём третье поле.  Общий поиск узла макета ищет коды
    // 18/23/28/29 и группу колонок не находил, поэтому `<ShowTitle>false</ShowTitle>`
    // не читался и заголовок всегда считался показанным.  Замер 27 групп
    // колонок УТ 11.5.22: 12 без заголовка дали 0, 15 с заголовком — 1
    // (ADR-0226).
    const std::vector<std::u16string> columns = {
        fieldItem(5, u"ТоварыСумма", 2, u"Сумма", 0, true, {}, u"{2,{1},{4}}"),
    };
    const std::vector<std::u16string> items = {
        columnGroupItem(2, u"ТоварыГруппаЕдиница", u"Единица измерения", false, columns),
        columnGroupItem(3, u"ТоварыГруппаСумма", u"Сумма", true, columns),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(5, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{2});
    if (form.items.size() != 2) {
        return;
    }
    CHECK_EQ(form.items[0].groupKind, 2);
    CHECK(!form.items[0].showTitle);
    CHECK(form.items[1].showTitle);
}

V8_TEST(form_binary_value_table_column_paths_through_column_group) {
    // Колонки таблицы значения адресованы номером реквизита формы:
    // `{2,{1},{4}}` — реквизит 1, колонка 4.  Поле лежит в «Группе колонок», а
    // прежний обход применял реквизиты формы только к прямым детям таблицы:
    // поле внутри группы получало синоним самой таблицы («Таблица документов
    // закупки» у колонки «Сумма»), а путь к данным не получал никто — модель
    // двоичной формы расходилась с выгрузкой (ADR-0217).
    const std::vector<std::u16string> columns = {
        valueTableColumn(4, u"Сумма", u"Сумма"),
        valueTableColumn(7, u"Валюта", u"Валюта"),
    };
    const std::vector<std::u16string> groupChildren = {
        fieldItem(3, u"ИтогиСумма", 2, u"", 0, true, {}, u"{2,{1},{4}}"),
    };
    const std::vector<std::u16string> tableChildren = {
        groupItem(2, u"ИтогиГруппаСумма", 6, u"Сумма", groupChildren),
        fieldItem(4, u"ИтогиВалюта", 2, u"", 0, true, {}, u"{2,{1},{7}}"),
    };
    const std::vector<std::u16string> items = {
        tableItemWithPath(1, u"Итоги", u"{1,{1}}", tableChildren),
        fieldItem(5, u"НадписьВалюта", 2, u"", 1, true, {}, u"{1,{12}}"),
    };
    const std::vector<std::u16string> attributes = {
        valueTableAttributeEntry(1, u"Итоги", u"Итоги по валютам", columns),
        attributeEntry(12, u"Валюта", u"Валюта"),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(5, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{2});
    if (form.items.size() != 2) {
        return;
    }
    // Таблица получает путь реквизита формы — его же пишет выгрузка.
    const v8::form::Item& table = form.items[0];
    CHECK_EQ(table.dataPath, u"Итоги");
    CHECK_EQ(table.children.size(), std::size_t{2});
    if (table.children.size() == 2) {
        const v8::form::Item& sum = table.children[0].children[0];
        // Колонка внутри «Группы колонок»: подпись своей колонки, путь
        // `<реквизит>.<колонка>`.
        CHECK_EQ(sum.synonym, u"Сумма");
        CHECK_EQ(sum.dataPath, u"Итоги.Сумма");
        const v8::form::Item& currency = table.children[1];
        CHECK_EQ(currency.synonym, u"Валюта");
        CHECK_EQ(currency.dataPath, u"Итоги.Валюта");
    }
    // Поле самой формы: путь к реквизиту и его синоним.
    const v8::form::Item& label = form.items[1];
    CHECK_EQ(label.dataPath, u"Валюта");
    CHECK_EQ(label.synonym, u"Валюта");
}

V8_TEST(form_xml_value_table_columns_inside_column_group) {
    // Та же беда была у выгрузки: подпись колонки лежит в реквизите-таблице
    // `<Attributes>`, а обход брал только прямых детей `<Table>`.  Поле в
    // «Группе колонок» оставалось без подписи, и шапка показывала имя
    // элемента — «СписокСумма» вместо «Сумма» (ADR-0217).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <Table name="Список" id="3">
            <DataPath>Список</DataPath>
            <ChildItems>
                <ColumnGroup name="СписокГруппаСумма" id="4">
                    <Group>Horizontal</Group>
                    <ChildItems>
                        <InputField name="СписокСумма" id="5">
                            <DataPath>Список.Сумма</DataPath>
                            <Width>10</Width>
                        </InputField>
                    </ChildItems>
                </ColumnGroup>
            </ChildItems>
        </Table>
    </ChildItems>
    <Attributes>
        <Attribute name="Список" id="1">
            <Type><v8:Type>v8:ValueTable</v8:Type></Type>
            <Columns>
                <Column name="Сумма" id="2">
                    <Title><v8:item><v8:lang>ru</v8:lang><v8:content>Сумма</v8:content></v8:item></Title>
                </Column>
                <Column name="Валюта" id="3">
                    <Title><v8:item><v8:lang>ru</v8:lang><v8:content>Валюта</v8:content></v8:item></Title>
                </Column>
            </Columns>
        </Attribute>
    </Attributes>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{1});
    if (form.items.empty() || form.items[0].children.empty()) {
        return;
    }
    const v8::form::Item& table = form.items[0];
    CHECK_EQ(table.dataPath, u"Список");
    const v8::form::Item& group = table.children[0];
    CHECK_EQ(group.groupKind, 2);
    // Поле колонки лежит внутри группы; служебные дети (расширенная подсказка)
    // тоже проходят разбор, поэтому колонка ищется по имени.
    const std::function<const v8::form::Item*(const v8::form::Item&)> find =
        [&find](const v8::form::Item& node) -> const v8::form::Item* {
        if (node.name == u"СписокСумма") {
            return &node;
        }
        for (const v8::form::Item& child : node.children) {
            if (const v8::form::Item* found = find(child)) {
                return found;
            }
        }
        return nullptr;
    };
    const v8::form::Item* column = find(group);
    CHECK(column != nullptr);
    if (column == nullptr) {
        return;
    }
    CHECK_EQ(column->dataPath, u"Список.Сумма");
    CHECK_EQ(column->title, u"Сумма");
    CHECK_EQ(column->synonym, u"Сумма");
}

V8_TEST(form_xml_parses_command_bar_search_string_addition) {    // Строка поиска может быть дополнением самой панели, а не таблицы: у
    // «Прочих расходов» формы документа авансового отчёта она записана
    // `<SearchStringAddition>` внутри `<ChildItems>` панели, и у клиента 8.3.27
    // на странице «Расходы» поле «Поиск (Ctrl+F)» стоит в панели таблицы, а
    // лупы нет — панель объявлена с `<Autofill>false</Autofill>` (замер,
    // ADR-0211).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <Table name="ПрочиеРасходы" id="83">
            <DataPath>ПрочиеРасходы</DataPath>
            <AutoCommandBar name="ПрочиеРасходыКоманднаяПанель" id="85">
                <Autofill>false</Autofill>
                <ChildItems>
                    <SearchStringAddition name="СтрокаПоиска_ПрочиеРасходы" id="870">
                        <AdditionSource>
                            <Item>ПрочиеРасходы</Item>
                            <Type>SearchStringRepresentation</Type>
                        </AdditionSource>
                    </SearchStringAddition>
                </ChildItems>
            </AutoCommandBar>
            <SearchStringAddition name="ПрочиеРасходыСтрокаПоиска" id="264"/>
            <SearchControlAddition name="ПрочиеРасходыУправлениеПоиском" id="270"/>
        </Table>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.items.size(), 1u);
    const v8::form::Item& table = form.items[0];
    CHECK(table.type == v8::form::ItemType::Table);
    CHECK_EQ(table.children.size(), 1u);
    const v8::form::Item& bar = table.children[0];
    CHECK(bar.type == v8::form::ItemType::AutoCommandBar);
    // Автозаполнение выключено — таблицыны дополнения в панель не попадают,
    // но строка поиска самой панели остаётся.
    CHECK(bar.hasAutofill);
    CHECK(!bar.autofill);
    CHECK(bar.hasSearchString);
    CHECK(!bar.hasSearchControl);
    CHECK(table.hasSearchString);
    CHECK(table.hasSearchControl);
}

V8_TEST(form_xml_standard_command_representation_keeps_explicit_and_form_paths) {
    // Тег платформы не перебивается: `<Representation>Text</Representation>`
    // у стандартной команды элемента — заданный вид, а у команды формы
    // (`Form.StandardCommand.Write`) вид, когда он важен, платформа пишет сама
    // (ADR-0210).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <Table name="Список" id="5">
            <DataPath>Список</DataPath>
            <AutoCommandBar name="СписокКоманднаяПанель" id="-1">
                <ChildItems>
                    <Button name="Удалить" id="7">
                        <Type>CommandBarButton</Type>
                        <Representation>Text</Representation>
                        <CommandName>Form.Item.Список.StandardCommand.Delete</CommandName>
                    </Button>
                </ChildItems>
            </AutoCommandBar>
        </Table>
        <Button name="ФормаЗаписать" id="8">
            <Type>CommandBarButton</Type>
            <CommandName>Form.StandardCommand.Write</CommandName>
        </Button>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    const v8::form::Item& table = form.items[0];
    CHECK_EQ(table.children.size(), 1u);
    if (table.children.size() == 1u) {
        CHECK_EQ(table.children[0].children.size(), 1u);
        if (table.children[0].children.size() == 1u) {
            CHECK_EQ(table.children[0].children[0].buttonRepresentation, u"Text");
        }
    }
    CHECK(form.items[1].buttonRepresentation.empty());
}

V8_TEST(form_standard_command_path_from_command_name) {
    // Вид стандартной команды из пути выгрузки: одну и ту же форму записи
    // платформа пишет и командой формы, и командой элемента таблицы (ADR-0210).
    CHECK_EQ(v8::form::standardCommandFromPath(u"Form.StandardCommand.Add"), u"Add");
    CHECK_EQ(v8::form::standardCommandFromPath(
                 u"Form.Item.ПрочиеРасходы.StandardCommand.MoveUp"),
             u"MoveUp");
    CHECK(v8::form::standardCommandFromPath(u"Form.Command.ДобавитьБилет").empty());
}


V8_TEST(form_xml_parses_command_bar_autofill) {
    // `<Autofill>` панели: без тега платформа достраивает панель стандартными
    // командами, `<Autofill>false</Autofill>` это выключает.  По признаку
    // превью решает, добавлять ли «Создать», «Скопировать», «Дополнительные
    // сведения» и «Органайзер» (замер ADR-0204).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <AutoCommandBar name="ФормаКоманднаяПанель" id="-1">
        <Autofill>false</Autofill>
    </AutoCommandBar>
    <ChildItems>
        <Table name="Список" id="5">
            <DataPath>Список</DataPath>
            <AutoCommandBar name="СписокКоманднаяПанель" id="-1"/>
        </Table>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.items.size(), 2u);
    const v8::form::Item& bar = form.items[0];
    CHECK(bar.type == v8::form::ItemType::AutoCommandBar);
    CHECK(bar.hasAutofill);
    CHECK(!bar.autofill);
    // Панель таблицы тега не объявляет: платформа её достраивает.
    const v8::form::Item& table = form.items[1];
    CHECK_EQ(table.children.size(), 1u);
    CHECK(table.children[0].type == v8::form::ItemType::AutoCommandBar);
    CHECK(!table.children[0].hasAutofill);
    CHECK(table.children[0].autofill);
}


V8_TEST(form_xml_parses_stretch_grid_and_scroll) {
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <VerticalScroll>useWithoutStretch</VerticalScroll>
    <AutoCommandBar name="ФормаКоманднаяПанель" id="-1"/>
    <ChildItems>
        <UsualGroup name="Колонки" id="3">
            <Group>Horizontal</Group>
            <ColumnsCount>2</ColumnsCount>
            <ChildItems>
                <InputField name="Первый" id="4">
                    <HorizontalStretch>true</HorizontalStretch>
                    <VerticalStretch>true</VerticalStretch>
                </InputField>
                <InputField name="Второй" id="5">
                    <HorizontalStretch>false</HorizontalStretch>
                </InputField>
            </ChildItems>
        </UsualGroup>
        <Table name="Список" id="6">
            <VerticalStretch>false</VerticalStretch>
            <ChildItems/>
        </Table>
        <InputField name="Авто" id="7"/>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::UseWithoutStretch);
    CHECK_EQ(form.items.size(), 4u);
    if (form.items.size() != 4u) {
        return;
    }
    const v8::form::Item& columns = form.items[1];
    CHECK(columns.type == v8::form::ItemType::Group);
    CHECK(columns.orientation == 1);
    CHECK_EQ(columns.columnsCount, 2);
    CHECK_EQ(columns.children.size(), 2u);
    if (columns.children.size() == 2u) {
        const v8::form::Item& first = columns.children[0];
        CHECK(first.hasHorizontalStretch);
        CHECK(first.horizontalStretch);
        CHECK(first.hasVerticalStretch);
        CHECK(first.verticalStretch);
        const v8::form::Item& second = columns.children[1];
        CHECK(second.hasHorizontalStretch);
        CHECK(!second.horizontalStretch);
        // Тег VerticalStretch у второго поля отсутствует: у полей это значит
        // «не растягивать», у таблиц — «растягивать» (см. form_layout).
        CHECK(!second.hasVerticalStretch);
        CHECK(!second.verticalStretch);
    }
    const v8::form::Item& table = form.items[2];
    CHECK(table.type == v8::form::ItemType::Table);
    CHECK(table.hasVerticalStretch);
    CHECK(!table.verticalStretch);
    const v8::form::Item& autoField = form.items[3];
    CHECK(!autoField.hasHorizontalStretch);
    CHECK(!autoField.hasVerticalStretch);

    // Без `<VerticalScroll>` форма получает платформенное значение по
    // умолчанию — `auto` (замер ADR-0197).
    CHECK(v8::form::parseFormXml(
        u"<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\"><ChildItems>"
        u"<InputField name=\"Поле\" id=\"1\"/></ChildItems></Form>",
        &form, &error));
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::Auto);
}


V8_TEST(form_xml_group_orientation_modes) {
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <UsualGroup name="Верт" id="1"><Group>Vertical</Group></UsualGroup>
        <UsualGroup name="Гор" id="2"><Group>Horizontal</Group></UsualGroup>
        <UsualGroup name="Всегда" id="3"><Group>AlwaysHorizontal</Group></UsualGroup>
        <UsualGroup name="Если" id="4"><Group>HorizontalIfPossible</Group></UsualGroup>
        <UsualGroup name="КакПолучится" id="5"/>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 5u);
    if (form.items.size() != 5u) {
        return;
    }
    // Режим ориентации — то же значение, что в поле 27 узла расположения
    // (ADR-0184, замер ADR-0232): 0 — вертикальная, 1 — горизонтальная,
    // 2 — горизонтальная «если помещается», 3 — всегда горизонтальная.  У
    // группы без `<Group>` режим не задан, а ориентацию решает раскладка по
    // содержимому.
    CHECK_EQ(form.items[0].groupMode, 0);
    CHECK_EQ(form.items[0].orientation, 0);
    CHECK_EQ(form.items[1].groupMode, 1);
    CHECK_EQ(form.items[1].orientation, 1);
    CHECK_EQ(form.items[2].groupMode, 3);
    CHECK_EQ(form.items[2].orientation, 1);
    CHECK_EQ(form.items[3].groupMode, 2);
    CHECK_EQ(form.items[3].orientation, 1);
    CHECK_EQ(form.items[4].groupMode, -1);
    CHECK_EQ(form.items[4].orientation, -1);
}


V8_TEST(form_xml_parses_column_header_picture) {
    // Колонка-значок: `<PictureField>` без подписи с `<HeaderPicture>`.
    // Платформа рисует в шапке пиктограмму общей картинки конфигурации
    // («состояние проверки контрагента» в «Оплате поставщикам»), а подписи не
    // выводит вовсе; без разбора этого узла шапка колонки оставалась пустой
    // (ADR-0157).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core"
      xmlns:xr="http://v8.1c.ru/8.3/xcf/readable">
    <ChildItems>
        <Table name="ОплатаПоставщикам" id="1">
            <DataPath>Объект.ОплатаПоставщикам</DataPath>
            <ChildItems>
                <PictureField name="ЭтоНекорректныйКонтрагент" id="2">
                    <DataPath>Объект.ОплатаПоставщикам.ЭтоНекорректныйКонтрагент</DataPath>
                    <TitleLocation>None</TitleLocation>
                    <HeaderPicture>
                        <xr:Ref>CommonPicture.СостояниеПроверкиКонтрагента</xr:Ref>
                        <xr:LoadTransparent>false</xr:LoadTransparent>
                    </HeaderPicture>
                </PictureField>
                <InputField name="Поставщик" id="3">
                    <DataPath>Объект.ОплатаПоставщикам.Поставщик</DataPath>
                </InputField>
            </ChildItems>
        </Table>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    const v8::form::Item& table = form.items[0];
    CHECK(table.type == v8::form::ItemType::Table);
    CHECK_EQ(table.children.size(), 2u);
    if (table.children.size() != 2u) {
        return;
    }
    CHECK(table.children[0].fieldKind == v8::form::FieldKind::Picture);
    CHECK_EQ(table.children[0].headerPicture, u"CommonPicture.СостояниеПроверкиКонтрагента");
    // У обычной колонки картинки в шапке нет: она подписана текстом.
    CHECK(table.children[1].headerPicture.empty());
}

V8_TEST(form_binary_column_header_picture_from_record) {
    // Двоичная форма хранит у колонки две записи картинки: 29-е поле — шапка
    // (`<HeaderPicture>`), 30-е — картинка самой колонки (`<Picture>`).
    // `readPicture` брала первую запись по форме, и у «Оплаты поставщикам»
    // шапка колонки-значка оставалась пустой (ADR-0157, ADR-0215).
    const std::vector<std::u16string> items = {
        tableItemWithPath(
            1, u"ОплатаПоставщикам", u"{1,{16}}",
            {columnPictureItem(2, u"ЭтоНекорректныйКонтрагент", u"{2,{16},{1}}",
                               u"279424ec-3f55-4518-ae89-9a83fa605dbb", {}),
             columnPictureItem(3, u"Поставщик", u"{2,{16},{2}}", {},
                               u"fba4d196-f561-4c8a-8b55-f1b01723c64e")}),
    };
    const std::vector<std::u16string> attributes = {
        valueTableAttributeEntry(16, u"ОплатаПоставщикам", u"Оплата поставщикам",
                                 {valueTableColumn(1, u"ЭтоНекорректныйКонтрагент",
                                                   u"ЭтоНекорректныйКонтрагент"),
                                  valueTableColumn(2, u"Поставщик", u"Поставщик")}),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u || form.items[0].children.size() != 2u) {
        return;
    }
    const v8::form::Item& header = form.items[0].children[0];
    const v8::form::Item& plain = form.items[0].children[1];
    CHECK_EQ(header.headerPicture,
             u"CommonPicture.279424ec-3f55-4518-ae89-9a83fa605dbb");
    CHECK(header.picture.empty());
    CHECK(plain.headerPicture.empty());
    CHECK_EQ(plain.picture,
             u"CommonPicture.fba4d196-f561-4c8a-8b55-f1b01723c64e");
}


V8_TEST(form_xml_pages_decorations_and_command_picture) {
    // Форма «РеализацияТоваровУслуг» из УТ 11.5 (8.3.27): страницы без
    // закладок (`PagesRepresentation=None`), декорация-картинка с подписью, но
    // без картинки, красная ссылка `LabelDecoration` и кнопка с
    // `Representation=Picture`, картинку которой хранит команда.  Без разбора
    // этих узлов превью рисовало закладки у служебных страниц, подписи вместо
    // значков и широкие текстовые кнопки (ADR-0170).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core"
      xmlns:xr="http://v8.1c.ru/8.3/xcf/readable">
    <Commands>
        <Command name="СчитатьКартуЛояльности" id="22">
            <Title>
                <v8:item>
                    <v8:lang>ru</v8:lang>
                    <v8:content>Считать карту лояльности</v8:content>
                </v8:item>
            </Title>
            <Picture>
                <xr:Ref>CommonPicture.СчитатьКартуЛояльности</xr:Ref>
                <xr:LoadTransparent>false</xr:LoadTransparent>
            </Picture>
        </Command>
    </Commands>
    <ChildItems>
        <Pages name="Страницы" id="1">
            <PagesRepresentation>TabsOnTop</PagesRepresentation>
            <ChildItems>
                <Page name="СтраницаОсновное" id="2">
                    <ChildItems>
                        <Pages name="СтраницыЗаказ" id="3">
                            <PagesRepresentation>None</PagesRepresentation>
                            <ChildItems>
                                <Page name="СтраницаЗаказ" id="4">
                                    <ChildItems>
                                        <Button name="СчитатьКартуЛояльностиКлиент" id="5">
                                            <Representation>Picture</Representation>
                                            <CommandName>Form.Command.СчитатьКартуЛояльности</CommandName>
                                        </Button>
                                        <PictureDecoration name="КартинкаНесколькоСкладов" id="6">
                                            <Title formatted="false">
                                                <v8:item>
                                                    <v8:lang>ru</v8:lang>
                                                    <v8:content>Картинка несколько складов</v8:content>
                                                </v8:item>
                                            </Title>
                                        </PictureDecoration>
                                        <LabelDecoration name="ТекстЗапрет" id="7">
                                            <TextColor>web:FireBrick</TextColor>
                                            <Title formatted="false">
                                                <v8:item>
                                                    <v8:lang>ru</v8:lang>
                                                    <v8:content>Отгрузка клиенту запрещена</v8:content>
                                                </v8:item>
                                            </Title>
                                            <Hyperlink>true</Hyperlink>
                                        </LabelDecoration>
                                    </ChildItems>
                                </Page>
                            </ChildItems>
                        </Pages>
                    </ChildItems>
                </Page>
            </ChildItems>
        </Pages>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.commands.size(), 1u);
    if (form.commands.size() == 1u) {
        CHECK_EQ(form.commands[0].picture, u"CommonPicture.СчитатьКартуЛояльности");
    }
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    const v8::form::Item& pages = form.items[0];
    CHECK(pages.pagesAsTabs);
    CHECK_EQ(pages.children.size(), 1u);
    if (pages.children.size() != 1u) {
        return;
    }
    const v8::form::Item& inner = pages.children[0].children[0];
    CHECK(!inner.pagesAsTabs);
    CHECK_EQ(inner.children.size(), 1u);
    if (inner.children.size() != 1u) {
        return;
    }
    const v8::form::Item& page = inner.children[0];
    CHECK_EQ(page.children.size(), 3u);
    if (page.children.size() != 3u) {
        return;
    }
    const v8::form::Item& button = page.children[0];
    CHECK(button.buttonRepresentation == u"Picture");
    // Картинка кнопки берётся у команды: своей записи у кнопки нет.
    CHECK_EQ(button.picture, u"CommonPicture.СчитатьКартуЛояльности");
    const v8::form::Item& picture = page.children[1];
    CHECK(picture.pictureDecoration);
    CHECK(picture.picture.empty());
    CHECK_EQ(picture.title, u"Картинка несколько складов");
    const v8::form::Item& label = page.children[2];
    CHECK(!label.pictureDecoration);
    CHECK(label.hyperlink);
    CHECK_EQ(label.textColor, u"web:FireBrick");
}

V8_TEST(form_xml_command_shortcut_reaches_button) {
    // Сочетание клавиш выгрузка пишет у команды, а не у кнопки: меню «Еще»
    // показывает его справа от подписи («Провести и закрыть» — Ctrl+Enter,
    // «Записать» — Ctrl+S), поэтому разбор обязан перенести `<Shortcut>` с
    // команды на элементы, которые на неё ссылаются (ADR-0213).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <Commands>
        <Command name="ЗаписатьДокумент" id="3">
            <Title>
                <v8:item>
                    <v8:lang>ru</v8:lang>
                    <v8:content>Записать</v8:content>
                </v8:item>
            </Title>
            <Shortcut>Ctrl+S</Shortcut>
        </Command>
        <Command name="РазбитьСтроку" id="4">
            <Title>
                <v8:item>
                    <v8:lang>ru</v8:lang>
                    <v8:content>Разбить строку</v8:content>
                </v8:item>
            </Title>
            <Shortcut>Ctrl+F9</Shortcut>
        </Command>
    </Commands>
    <ChildItems>
        <AutoCommandBar name="ФормаКоманднаяПанель" id="-1">
            <ChildItems>
                <Button name="ФормаЗаписать" id="5">
                    <Type>CommandBarButton</Type>
                    <CommandName>Form.Command.ЗаписатьДокумент</CommandName>
                </Button>
                <Button name="РазбитьСтроку" id="6">
                    <Type>CommandBarButton</Type>
                    <CommandName>Form.Command.РазбитьСтроку</CommandName>
                </Button>
            </ChildItems>
        </AutoCommandBar>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.commands.size(), 2u);
    if (form.commands.size() != 2u) {
        return;
    }
    CHECK_EQ(form.commands[0].shortcut, u"Ctrl+S");
    CHECK_EQ(form.commands[1].shortcut, u"Ctrl+F9");
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    const v8::form::Item& bar = form.items[0];
    CHECK_EQ(bar.children.size(), 2u);
    if (bar.children.size() != 2u) {
        return;
    }
    CHECK_EQ(bar.children[0].title, u"Записать");
    CHECK_EQ(bar.children[0].shortcut, u"Ctrl+S");
    CHECK_EQ(bar.children[1].shortcut, u"Ctrl+F9");
}

V8_TEST(form_xml_button_caption_rules) {
    // Пять правил подписи (ADR-0224).  Собственный `<Title>` кнопки главнее
    // синонима команды; без заголовка подпись даёт словарь платформы, а
    // неизвестному виду и общей команде конфигурации — имя элемента
    // (у общей команды синонима в форме нет).  Форматированный заголовок
    // приходит текстом, хвостовой пробел и таб снимаются: запись базы их не
    // хранит.
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <Commands>
        <Command name="ЗаписатьДокумент" id="3">
            <Title>
                <v8:item>
                    <v8:lang>ru</v8:lang>
                    <v8:content>Записать</v8:content>
                </v8:item>
            </Title>
        </Command>
    </Commands>
    <ChildItems>
        <AutoCommandBar name="ФормаКоманднаяПанель" id="-1">
            <ChildItems>
                <Button name="ФормаЗаписать" id="5">
                    <Type>CommandBarButton</Type>
                    <CommandName>Form.Command.ЗаписатьДокумент</CommandName>
                    <Title>
                        <v8:item>
                            <v8:lang>ru</v8:lang>
                            <v8:content>Сохранить без отправки</v8:content>
                        </v8:item>
                    </Title>
                </Button>
                <Button name="ФормаПоказатьМножественноеВыделение" id="6">
                    <Type>CommandBarButton</Type>
                    <CommandName>Form.StandardCommand.ShowMultipleSelection</CommandName>
                </Button>
                <Button name="ФормаОбщаяКомандаПротоколОбменаЕГАИС" id="7">
                    <Type>CommandBarButton</Type>
                    <CommandName>CommonCommand.ПротоколОбменаЕГАИС</CommandName>
                </Button>
            </ChildItems>
        </AutoCommandBar>
        <LabelDecoration name="ЗаголовокСсылка" id="8">
            <Title formatted="true">
                <v8:item>
                    <v8:lang>ru</v8:lang>
                    <v8:content>См. &lt;link ОткрытьСписок&gt;список&lt;/&gt;</v8:content>
                </v8:item>
            </Title>
        </LabelDecoration>
        <LabelDecoration name="ЗаголовокСИтогами" id="9">
            <Title>
                <v8:item>
                    <v8:lang>ru</v8:lang>
                    <v8:content>Итоги суммы без НДС&#9;</v8:content>
                </v8:item>
            </Title>
        </LabelDecoration>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.items.size(), 3u);
    if (form.items.size() != 3u) {
        return;
    }
    const v8::form::Item& bar = form.items[0];
    CHECK_EQ(bar.children.size(), 3u);
    if (bar.children.size() != 3u) {
        return;
    }
    CHECK_EQ(bar.children[0].title, u"Сохранить без отправки");
    CHECK_EQ(bar.children[1].title, u"ФормаПоказатьМножественноеВыделение");
    CHECK_EQ(bar.children[2].title, u"ФормаОбщаяКомандаПротоколОбменаЕГАИС");
    CHECK_EQ(form.items[1].title, u"См. список");
    CHECK_EQ(form.items[2].title, u"Итоги суммы без НДС");
}

V8_TEST(form_xml_writer_updates_extended_properties) {
    const auto path = std::filesystem::temp_directory_path() / "v8_form_writer_props_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_props_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <ChildItems>\n"
        "    <UsualGroup name=\"Группа\" id=\"3\"><ChildItems>\n"
        "      <InputField name=\"Поле\" id=\"4\"><DataPath>Объект.Поле</DataPath></InputField>\n"
        "    </ChildItems></UsualGroup>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormItemEdit field;
    field.id = u"4";
    field.title = u"Поле";
    field.tooltip = u"Подсказка";
    field.updateTooltip = true;
    field.visible = false;
    field.enabled = false;
    field.updateEnabled = true;
    field.readOnly = true;
    field.updateReadOnly = true;
    field.multiLine = true;
    field.updateMultiLine = true;
    field.titleLocation = 3;
    field.updateTitleLocation = true;
    field.width = 20;
    field.height = 5;
    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormItemProperties(path, field, &result));
    CHECK(result.ok);

    v8::form::FormItemEdit group;
    group.id = u"3";
    group.title = u"Группа";
    group.tooltip = u"Подсказка группы";
    group.updateTooltip = true;
    group.showTitle = false;
    group.updateShowTitle = true;
    group.orientation = u"Horizontal";
    group.updateOrientation = true;
    group.representation = u"StrongSeparation";
    group.updateRepresentation = true;
    group.behavior = u"Collapsible";
    group.updateBehavior = true;
    group.collapsed = true;
    group.updateCollapsed = true;
    group.updateWidth = false;
    group.updateHeight = false;
    CHECK(v8::form::saveFormItemProperties(path, group, &result));
    CHECK(result.ok);

    std::ifstream input(path, std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    CHECK(saved.find("<ToolTip>") != std::string::npos);
    CHECK(saved.find("<Enabled>false</Enabled>") != std::string::npos);
    CHECK(saved.find("<ReadOnly>true</ReadOnly>") != std::string::npos);
    CHECK(saved.find("<MultiLine>true</MultiLine>") != std::string::npos);
    CHECK(saved.find("<TitleLocation>Top</TitleLocation>") != std::string::npos);
    CHECK(saved.find("<Group>Horizontal</Group>") != std::string::npos);
    CHECK(saved.find("<ShowTitle>false</ShowTitle>") != std::string::npos);
    CHECK(saved.find("<Representation>StrongSeparation</Representation>") != std::string::npos);
    CHECK(saved.find("<Behavior>Collapsible</Behavior>") != std::string::npos);
    CHECK(saved.find("<Collapsed>true</Collapsed>") != std::string::npos);

    v8::form::Form parsed;
    std::u16string error;
    CHECK(v8::form::parseFormXml(v8::base::fromUtf8(saved), &parsed, &error));
    CHECK_EQ(parsed.items.size(), 1u);
    CHECK_EQ(parsed.items[0].children.size(), 1u);
    CHECK(parsed.items[0].orientation == 1);
    CHECK(!parsed.items[0].showTitle);
    CHECK(parsed.items[0].behavior == v8::form::GroupBehavior::Collapsible);
    CHECK(parsed.items[0].collapsed);
    CHECK(parsed.items[0].representation == v8::form::GroupRepresentation::Strong);
    CHECK(!parsed.items[0].children[0].visible);
    CHECK(!parsed.items[0].children[0].enabled);
    CHECK(parsed.items[0].children[0].readOnly);
    CHECK(parsed.items[0].children[0].multiLine);
    CHECK_EQ(parsed.items[0].children[0].widthUnits, 20);
    CHECK_EQ(parsed.items[0].children[0].heightUnits, 5);
    CHECK_EQ(parsed.items[0].children[0].titleLocation, v8::form::TitleLocation::Top);

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_props_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}


V8_TEST(form_xml_writer_updates_item_without_losing_other_xml) {
    const auto directory = std::filesystem::temp_directory_path();
    const auto path = directory / "v8_form_writer_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().filename().string().find("v8_form_writer_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }

    const std::string xml =
        "\xEF\xBB\xBF" +
        std::string("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                    "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
                    "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
                    "  <ChildItems>\n"
                    "    <UsualGroup name=\"Группа\" id=\"3\">\n"
                    "      <Title><v8:item><v8:lang>ru</v8:lang>"
                    "<v8:content>Старый</v8:content></v8:item></Title>\n"
                    "      <Group>Horizontal</Group>\n"
                    "      <ChildItems>\n"
                    "        <InputField name=\"Поле\" id=\"4\">\n"
                    "          <DataPath>Объект.Имя</DataPath>\n"
                    "        </InputField>\n"
                    "      </ChildItems>\n"
                    "    </UsualGroup>\n"
                    "  </ChildItems>\n"
                    "</Form>\n");
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormItemEdit edit;
    edit.id = u"3";
    edit.name = u"Группа";
    edit.title = u"Новый заголовок";
    edit.visible = false;
    edit.width = 25;
    edit.height = 4;
    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    CHECK(result.ok);
    CHECK(!result.backup.empty());

    std::ifstream input(path, std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    // BOM сохраняется, чужие узлы не теряются.
    CHECK(saved.size() > 3);
    CHECK_EQ(static_cast<unsigned char>(saved[0]), 0xEFu);
    CHECK_EQ(static_cast<unsigned char>(saved[3]), static_cast<unsigned char>('<'));
    CHECK(saved.find("<DataPath>Объект.Имя</DataPath>") != std::string::npos);
    CHECK(saved.find("<v8:content>Новый заголовок</v8:content>") != std::string::npos);
    CHECK(saved.find("<Visible>false</Visible>") != std::string::npos);
    CHECK(saved.find("<Width>25</Width>") != std::string::npos);
    CHECK(saved.find("<Height>4</Height>") != std::string::npos);
    CHECK(saved.find("Старый") == std::string::npos);

    auto parsed = v8::xml::XmlDocument::parseUtf8(saved);
    CHECK(parsed.has_value());
    CHECK(std::filesystem::exists(result.backup));

    // «Показывать» обратно в true удаляет узел, как это делает платформа.
    edit.visible = true;
    edit.width = -1;
    edit.height = -1;
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    std::ifstream input2(path, std::ios::binary);
    const std::string saved2((std::istreambuf_iterator<char>(input2)),
                             std::istreambuf_iterator<char>());
    input2.close();
    CHECK(saved2.find("<Visible>") == std::string::npos);
    CHECK(saved2.find("<Width>") == std::string::npos);
    CHECK(saved2.find("<Height>") == std::string::npos);

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().filename().string().find("v8_form_writer_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}


V8_TEST(form_xml_writer_add_and_remove_input_field) {
    const auto path = std::filesystem::temp_directory_path() / "v8_form_writer_add_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_add_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <ChildItems>\n"
        "    <UsualGroup name=\"Группа\" id=\"3\"><ChildItems/></UsualGroup>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormItemCreate create;
    create.parentId = u"3";
    create.name = u"НовоеПоле";
    create.title = u"Новое поле";
    create.dataPath = u"Объект.НовоеПоле";
    v8::form::FormSaveResult result;
    CHECK(v8::form::addInputField(path, create, &result));
    CHECK(result.ok);

    std::ifstream input(path, std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    CHECK(saved.find("<InputField name=\"НовоеПоле\" id=\"4\">") != std::string::npos);
    CHECK(saved.find("<DataPath>Объект.НовоеПоле</DataPath>") != std::string::npos);
    CHECK(saved.find("<v8:content>Новое поле</v8:content>") != std::string::npos);

    CHECK(v8::form::removeFormItem(path, u"4", u"НовоеПоле", &result));
    std::ifstream input2(path, std::ios::binary);
    const std::string removed((std::istreambuf_iterator<char>(input2)),
                              std::istreambuf_iterator<char>());
    input2.close();
    CHECK(removed.find("НовоеПоле") == std::string::npos);
    CHECK(removed.find("Группа") != std::string::npos);

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_add_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}


V8_TEST(form_xml_writer_moves_item_within_group) {
    const auto path = std::filesystem::temp_directory_path() / "v8_form_writer_move_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_move_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <ChildItems>\n"
        "    <UsualGroup name=\"Группа\" id=\"3\">\n"
        "      <ChildItems>\n"
        "        <InputField name=\"Первое\" id=\"1\"><DataPath>Объект.А</DataPath></InputField>\n"
        "        <InputField name=\"Второе\" id=\"2\"><DataPath>Объект.Б</DataPath></InputField>\n"
        "      </ChildItems>\n"
        "    </UsualGroup>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormSaveResult result;
    CHECK(v8::form::moveFormItem(path, u"2", u"Второе", -1, &result));
    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        const std::size_t second = saved.find("<InputField name=\"Второе\"");
        const std::size_t first = saved.find("<InputField name=\"Первое\"");
        CHECK(second != std::string::npos && first != std::string::npos);
        CHECK(second < first);
    }
    CHECK(v8::form::moveFormItem(path, u"1", u"Первое", -1, &result));
    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        const std::size_t second = saved.find("<InputField name=\"Второе\"");
        const std::size_t first = saved.find("<InputField name=\"Первое\"");
        CHECK(first < second);
    }
    CHECK(!v8::form::moveFormItem(path, u"1", u"Первое", -1, &result));
    CHECK(!result.ok);

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_move_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}


V8_TEST(form_dump_create_adds_empty_managed_form) {
    const auto root = std::filesystem::temp_directory_path() / "v8_form_dump_create_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Catalogs");
    const std::string catalogXml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<MetaDataObject xmlns=\"http://v8.1c.ru/8.3/MDClasses\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <Catalog><Properties><Name>Тест</Name></Properties>"
        "<ChildObjects/></Catalog>\n"
        "</MetaDataObject>\n";
    {
        std::ofstream out(root / "Catalogs" / "Тест.xml", std::ios::binary);
        out.write(catalogXml.data(), static_cast<std::streamsize>(catalogXml.size()));
    }

    v8::form::FormDumpCreateResult result;
    CHECK(v8::form::createFormInDump(root, u"Тест", u"НоваяФорма", u"Новая форма",
                                     &result));
    CHECK(result.ok);
    CHECK(!result.formXmlPath.empty());

    std::ifstream catalog(root / "Catalogs" / "Тест.xml", std::ios::binary);
    const std::string catalogSaved((std::istreambuf_iterator<char>(catalog)),
                                   std::istreambuf_iterator<char>());
    catalog.close();
    CHECK(catalogSaved.find("<Form>НоваяФорма</Form>") != std::string::npos);
    const auto reparsed = v8::xml::XmlDocument::parseUtf8(catalogSaved);
    CHECK(reparsed.has_value());
    if (reparsed.has_value()) {
        const v8::xml::Node* parsedRoot = reparsed->documentElement();
        CHECK(parsedRoot != nullptr);
        const v8::xml::Node* catalogNode =
            parsedRoot != nullptr ? parsedRoot->childLocal(u"Catalog") : nullptr;
        CHECK(catalogNode != nullptr);
        const v8::xml::Node* childObjects =
            catalogNode != nullptr ? catalogNode->childLocal(u"ChildObjects") : nullptr;
        CHECK(childObjects != nullptr);
        bool formFound = false;
        if (childObjects != nullptr) {
            for (const auto& child : childObjects->children()) {
                if (child->isElement() && child->localName() == u"Form" &&
                    child->textContent() == u"НоваяФорма") {
                    formFound = true;
                }
            }
        }
        CHECK(formFound);
    }

    std::ifstream meta(root / "Catalogs" / "Тест" / "Forms" / "НоваяФорма.xml",
                       std::ios::binary);
    const std::string metaSaved((std::istreambuf_iterator<char>(meta)),
                                std::istreambuf_iterator<char>());
    meta.close();
    CHECK(metaSaved.find("<Name>НоваяФорма</Name>") != std::string::npos);
    CHECK(metaSaved.find("<v8:content>Новая форма</v8:content>") != std::string::npos);
    CHECK(metaSaved.find("<FormType>Managed</FormType>") != std::string::npos);

    const auto formPath = root / "Catalogs" / "Тест" / "Forms" / "НоваяФорма" /
                          "Ext" / "Form.xml";
    std::ifstream form(formPath, std::ios::binary);
    const std::string formSaved((std::istreambuf_iterator<char>(form)),
                                std::istreambuf_iterator<char>());
    form.close();
    CHECK(formSaved.find("cfg:CatalogObject.Тест") != std::string::npos);
    CHECK(formSaved.find("<UsualGroup name=\"Основная\" id=\"1\">") !=
          std::string::npos);

    v8::form::FormDumpCreateResult duplicate;
    CHECK(!v8::form::createFormInDump(root, u"Тест", u"НоваяФорма", u"", &duplicate));
    CHECK(!duplicate.ok);

    std::filesystem::remove_all(root);
}


V8_TEST(form_dump_create_adds_empty_document_form) {
    const auto root = std::filesystem::temp_directory_path() /
                      "v8_form_dump_create_document_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root / "Documents");
    const std::string documentXml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<MetaDataObject xmlns=\"http://v8.1c.ru/8.3/MDClasses\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <Document><Properties><Name>Заказ</Name></Properties>"
        "<ChildObjects/></Document>\n"
        "</MetaDataObject>\n";
    {
        std::ofstream out(root / "Documents" / "Заказ.xml", std::ios::binary);
        out.write(documentXml.data(), static_cast<std::streamsize>(documentXml.size()));
    }

    v8::form::FormDumpCreateResult result;
    CHECK(v8::form::createFormInDump(root, v8::form::FormOwnerKind::Document, u"Заказ",
                                     u"ФормаДокумента", u"Форма документа", &result));
    CHECK(result.ok);
    CHECK(!result.formXmlPath.empty());

    std::ifstream document(root / "Documents" / "Заказ.xml", std::ios::binary);
    const std::string documentSaved((std::istreambuf_iterator<char>(document)),
                                    std::istreambuf_iterator<char>());
    document.close();
    CHECK(documentSaved.find("<Form>ФормаДокумента</Form>") != std::string::npos);

    std::ifstream meta(root / "Documents" / "Заказ" / "Forms" / "ФормаДокумента.xml",
                       std::ios::binary);
    const std::string metaSaved((std::istreambuf_iterator<char>(meta)),
                                std::istreambuf_iterator<char>());
    meta.close();
    CHECK(metaSaved.find("<Name>ФормаДокумента</Name>") != std::string::npos);
    CHECK(metaSaved.find("<FormType>Managed</FormType>") != std::string::npos);

    const auto formPath = root / "Documents" / "Заказ" / "Forms" / "ФормаДокумента" /
                          "Ext" / "Form.xml";
    std::ifstream form(formPath, std::ios::binary);
    const std::string formSaved((std::istreambuf_iterator<char>(form)),
                                std::istreambuf_iterator<char>());
    form.close();
    // Реквизит «Объект» у формы документа ссылается на документ, а элемента
    // «деление на папки и элементы» у документа нет.
    CHECK(formSaved.find("cfg:DocumentObject.Заказ") != std::string::npos);
    CHECK(formSaved.find("UseForFoldersAndItems") == std::string::npos);
    CHECK(formSaved.find("<Attribute name=\"Объект\" id=\"1\">") != std::string::npos);
    CHECK(formSaved.find("<MainAttribute>true</MainAttribute>") != std::string::npos);

    v8::form::FormDumpCreateResult duplicate;
    CHECK(!v8::form::createFormInDump(root, v8::form::FormOwnerKind::Document, u"Заказ",
                                      u"ФормаДокумента", u"", &duplicate));
    CHECK(!duplicate.ok);

    std::filesystem::remove_all(root);
}


V8_TEST(form_xml_writer_inserts_title_once) {
    const auto path = std::filesystem::temp_directory_path() / "v8_form_writer_title_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_title_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <ChildItems>\n"
        "    <InputField name=\"Поле\" id=\"4\"><DataPath>Объект.Поле</DataPath></InputField>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormItemEdit edit;
    edit.id = u"4";
    edit.title = u"Поле";
    edit.updateVisible = false;
    edit.updateWidth = false;
    edit.updateHeight = false;
    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    CHECK(result.ok);

    std::ifstream input(path, std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    const std::size_t first = saved.find("<Title>");
    CHECK(first != std::string::npos);
    CHECK(saved.find("<Title>", first + 1) == std::string::npos);
    CHECK(saved.find("<v8:content>Поле</v8:content>") != std::string::npos);
    CHECK(saved.find("<Title><Title>") == std::string::npos);

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_title_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}


V8_TEST(form_xml_writer_group_title_font_and_shortcut) {
    // Правка XML-выгрузки свойствами ADR-0186: шрифт заголовка, сочетание
    // клавиш, формат, текущая строка и путь заголовка пишутся словами
    // платформы, а «не задано» удаляет тег.
    const auto path = std::filesystem::temp_directory_path() / "v8_form_writer_group_font_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find(
                "v8_form_writer_group_font_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <ChildItems>\n"
        "    <UsualGroup name=\"Группа\" id=\"5\"><Title><v8:item><v8:lang>ru</v8:lang>"
        "<v8:content>Группа</v8:content></v8:item></Title></UsualGroup>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormItemEdit edit;
    edit.id = u"5";
    edit.updateTitle = false;
    edit.updateVisible = false;
    edit.updateWidth = false;
    edit.updateHeight = false;
    edit.updateTitleFont = true;
    edit.titleFont.defined = true;
    edit.titleFont.styleRef = u"style:NormalTextFont";
    edit.titleFont.bold = true;
    edit.titleFont.hasFlags = true;
    edit.updateShortcut = true;
    edit.shortcut = u"Ctrl+S";
    edit.updateFormat = true;
    edit.format = u"ЧДЦ=2";
    edit.updateCurrentRowUse = true;
    edit.currentRowUse = 1;
    edit.updateTitleDataPath = true;
    edit.titleDataPath = u"Объект.Наименование";
    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    CHECK(result.ok);

    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        CHECK(saved.find("<TitleFont ref=\"style:NormalTextFont\" bold=\"true\"") !=
              std::string::npos);
        CHECK(saved.find("kind=\"StyleItem\"") != std::string::npos);
        CHECK(saved.find("<Shortcut>Ctrl+S</Shortcut>") != std::string::npos);
        CHECK(saved.find("<v8:content>ЧДЦ=2</v8:content>") != std::string::npos);
        CHECK(saved.find("<TitleDataPath>Объект.Наименование</TitleDataPath>") !=
              std::string::npos);
        CHECK(saved.find("<CurrentRowUse>DontUse</CurrentRowUse>") != std::string::npos);
    }

    // Снятие значений удаляет теги — так платформа пишет умолчания.
    v8::form::FormItemEdit clear;
    clear.id = u"5";
    clear.updateTitle = false;
    clear.updateVisible = false;
    clear.updateWidth = false;
    clear.updateHeight = false;
    clear.updateTitleFont = true;
    clear.updateShortcut = true;
    clear.updateFormat = true;
    clear.updateCurrentRowUse = true;
    clear.currentRowUse = 2;
    clear.updateTitleDataPath = true;
    v8::form::FormSaveResult cleared;
    CHECK(v8::form::saveFormItemProperties(path, clear, &cleared));
    CHECK(cleared.ok);
    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        CHECK(saved.find("<TitleFont") == std::string::npos);
        CHECK(saved.find("<Shortcut") == std::string::npos);
        CHECK(saved.find("<Format") == std::string::npos);
        CHECK(saved.find("<TitleDataPath") == std::string::npos);
        CHECK(saved.find("<CurrentRowUse") == std::string::npos);
    }

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find(
                "v8_form_writer_group_font_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}

V8_TEST(form_xml_writer_item_font) {
    // Правка Form.xml свойством `--font` (ADR-0187): тег `<Font>` ставится
    // после `ExtendedEditMultipleValues`, как пишет платформа 8.3.27; у
    // собственного шрифта платформа пишет и масштаб.
    const auto path = std::filesystem::temp_directory_path() / "v8_form_writer_item_font_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find(
                "v8_form_writer_item_font_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <ChildItems>\n"
        "    <InputField name=\"Поле\" id=\"7\"><DataPath>Объект.Поле</DataPath>"
        "<EditMode>EnterOnInput</EditMode>"
        "<ExtendedEditMultipleValues>true</ExtendedEditMultipleValues>"
        "<ContextMenu name=\"ПолеКонтекстноеМеню\" id=\"8\"/></InputField>\n"
        "    <CheckBoxField name=\"Флажок\" id=\"10\"><DataPath>Объект.Флажок</DataPath>"
        "<CheckBoxType>Auto</CheckBoxType>"
        "<ContextMenu name=\"ФлажокКонтекстноеМеню\" id=\"11\"/></CheckBoxField>\n"
        "    <PictureField name=\"Картинка\" id=\"13\"><DataPath>Объект.Картинка</DataPath>"
        "<ContextMenu name=\"КартинкаКонтекстноеМеню\" id=\"14\"/></PictureField>\n"
        "    <CalendarField name=\"Календарь\" id=\"16\"><DataPath>Объект.Календарь</DataPath>"
        "<ContextMenu name=\"КалендарьКонтекстноеМеню\" id=\"17\"/></CalendarField>\n"
        "    <LabelField name=\"Надпись\" id=\"19\"><DataPath>Объект.Надпись</DataPath>"
        "<ContextMenu name=\"НадписьКонтекстноеМеню\" id=\"20\"/></LabelField>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormItemEdit edit;
    edit.id = u"7";
    edit.updateTitle = false;
    edit.updateVisible = false;
    edit.updateWidth = false;
    edit.updateHeight = false;
    edit.updateFont = true;
    edit.font.defined = true;
    edit.font.styleRef = u"style:NormalTextFont";
    edit.font.bold = true;
    edit.font.hasFlags = true;
    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    CHECK(result.ok);
    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        CHECK(saved.find("<Font ref=\"style:NormalTextFont\" bold=\"true\"") !=
              std::string::npos);
        CHECK(saved.find("kind=\"StyleItem\"") != std::string::npos);
        // Позиция тега — после ExtendedEditMultipleValues, до ContextMenu.
        const std::size_t fontPos = saved.find("<Font");
        CHECK(fontPos != std::string::npos);
        CHECK(saved.find("ExtendedEditMultipleValues") < fontPos);
        CHECK(saved.find("ПолеКонтекстноеМеню") > fontPos);
    }

    // Собственный шрифт: faceName, height, начертания и масштаб — так платформа
    // выгружает `<Font kind="Absolute">`.
    v8::form::FormItemEdit own = edit;
    own.font = v8::form::FontSpec();
    own.font.defined = true;
    own.font.faceName = u"Courier New";
    own.font.heightTenths = 130;
    own.fontScale = 100;
    v8::form::FormSaveResult ownResult;
    CHECK(v8::form::saveFormItemProperties(path, own, &ownResult));
    CHECK(ownResult.ok);
    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        CHECK(saved.find("faceName=\"Courier New\"") != std::string::npos);
        // Кегль пишется в пунктах: `FontSpec` хранит десятые (130 — 13 pt),
        // платформа выгружает `height="13"` (ADR-0232).
        CHECK(saved.find("height=\"13\"") != std::string::npos);
        CHECK(saved.find("kind=\"Absolute\"") != std::string::npos);
        CHECK(saved.find("scale=\"100\"") != std::string::npos);
    }

    // Платформенный шрифт с начертаниями: `<Font ref="sys:DefaultGUIFont"
    // bold="true" … kind="WindowsFont"/>` — вид `WindowsFont`, а не
    // `StyleItem`, и все четыре начертания пишутся всегда (ADR-0233).
    v8::form::FormItemEdit platform = edit;
    platform.font = v8::form::FontSpec();
    platform.font.defined = true;
    platform.font.styleRef = u"sys:DefaultGUIFont";
    platform.font.bold = true;
    platform.font.hasFlags = true;
    v8::form::FormSaveResult platformResult;
    CHECK(v8::form::saveFormItemProperties(path, platform, &platformResult));
    CHECK(platformResult.ok);
    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        CHECK(saved.find("<Font ref=\"sys:DefaultGUIFont\" bold=\"true\"") !=
              std::string::npos);
        CHECK(saved.find("kind=\"WindowsFont\"") != std::string::npos);
        CHECK(saved.find("kind=\"StyleItem\"") == std::string::npos);
        // У платформенного шрифта масштаба нет: `<Font ref=… kind="WindowsFont"/>`.
        const std::size_t fontPos = saved.find("<Font ref=\"sys:DefaultGUIFont\"");
        const std::size_t fontEnd = saved.find("/>", fontPos);
        CHECK(fontPos != std::string::npos);
        CHECK(fontEnd != std::string::npos);
        CHECK(saved.substr(fontPos, fontEnd - fontPos).find("scale=") == std::string::npos);
    }

    // Остальные виды полей (ADR-0188): у флажка тег `<Font>` стоит после
    // `CheckBoxType`, у поля-картинки, календаря и надписи — после `DataPath`,
    // во всех случаях до `ContextMenu` — так их пишет платформа 8.3.27.
    struct KindCase {
        const char16_t* id;
        const char* open;
        const char* anchor;
        const char* menu;
    };
    const KindCase cases[] = {
        {u"10", "<CheckBoxField name=\"Флажок\"", "<CheckBoxType>Auto</CheckBoxType>",
         "ФлажокКонтекстноеМеню"},
        {u"13", "<PictureField name=\"Картинка\"", "<DataPath>Объект.Картинка</DataPath>",
         "КартинкаКонтекстноеМеню"},
        {u"16", "<CalendarField name=\"Календарь\"", "<DataPath>Объект.Календарь</DataPath>",
         "КалендарьКонтекстноеМеню"},
        {u"19", "<LabelField name=\"Надпись\"", "<DataPath>Объект.Надпись</DataPath>",
         "НадписьКонтекстноеМеню"},
    };
    for (const KindCase& kindCase : cases) {
        v8::form::FormItemEdit kindEdit = own;
        kindEdit.id = kindCase.id;
        v8::form::FormSaveResult kindResult;
        CHECK(v8::form::saveFormItemProperties(path, kindEdit, &kindResult));
        CHECK(kindResult.ok);
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        const std::size_t open = saved.find(kindCase.open);
        CHECK(open != std::string::npos);
        const std::size_t anchor = saved.find(kindCase.anchor, open);
        const std::size_t fontPos = saved.find("<Font", open);
        const std::size_t menu = saved.find(kindCase.menu, open);
        CHECK(anchor != std::string::npos);
        CHECK(fontPos != std::string::npos);
        CHECK(menu != std::string::npos);
        CHECK(anchor < fontPos);
        CHECK(fontPos < menu);
        CHECK(saved.find("faceName=\"Courier New\"", open) < menu);
    }

    // `--font auto`: тег удаляется у всех пяти видов.
    v8::form::FormItemEdit clear = edit;
    clear.font = v8::form::FontSpec();
    v8::form::FormSaveResult cleared;
    CHECK(v8::form::saveFormItemProperties(path, clear, &cleared));
    CHECK(cleared.ok);
    for (const KindCase& kindCase : cases) {
        v8::form::FormItemEdit kindClear = clear;
        kindClear.id = kindCase.id;
        v8::form::FormSaveResult kindCleared;
        CHECK(v8::form::saveFormItemProperties(path, kindClear, &kindCleared));
        CHECK(kindCleared.ok);
    }
    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        CHECK(saved.find("<Font") == std::string::npos);
    }

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find(
                "v8_form_writer_item_font_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}

V8_TEST(form_xml_writer_adds_usual_group) {
    const auto path = std::filesystem::temp_directory_path() / "v8_form_writer_group_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_group_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <ChildItems>\n"
        "    <UsualGroup name=\"Родитель\" id=\"3\"><ChildItems/></UsualGroup>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormGroupCreate create;
    create.parentId = u"3";
    create.name = u"НоваяГруппа";
    create.title = u"Новая группа";
    create.horizontal = false;
    v8::form::FormSaveResult result;
    CHECK(v8::form::addUsualGroup(path, create, &result));
    CHECK(result.ok);

    std::ifstream input(path, std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    CHECK(saved.find("<UsualGroup name=\"НоваяГруппа\" id=\"4\">") != std::string::npos);
    CHECK(saved.find("<v8:content>Новая группа</v8:content>") != std::string::npos);
    CHECK(saved.find("<Group>Vertical</Group>") != std::string::npos);
    CHECK(saved.find("<ChildItems>") != std::string::npos);

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_group_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}


V8_TEST(form_xml_writer_adds_command_bar_button) {
    const auto path = std::filesystem::temp_directory_path() / "v8_form_writer_bar_button_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_bar_button_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <AutoCommandBar name=\"ФормаКоманднаяПанель\" id=\"-1\"/>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormButtonCreate create;
    create.parentId = u"-1";
    create.name = u"ФормаЗаписатьИЗакрыть";
    create.title = u"Записать и закрыть";
    create.commandName = u"Form.StandardCommand.WriteAndClose";
    create.defaultButton = true;
    v8::form::FormSaveResult result;
    CHECK(v8::form::addUsualButton(path, create, &result));
    CHECK(result.ok);

    std::ifstream input(path, std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    CHECK(saved.find("<AutoCommandBar name=\"ФормаКоманднаяПанель\" id=\"-1\">") !=
          std::string::npos);
    CHECK(saved.find("<Type>CommandBarButton</Type>") != std::string::npos);
    CHECK(saved.find("<DefaultButton>true</DefaultButton>") != std::string::npos);
    CHECK(saved.find("<CommandName>Form.StandardCommand.WriteAndClose</CommandName>") !=
          std::string::npos);
    CHECK(saved.find("<v8:content>Записать и закрыть</v8:content>") != std::string::npos);

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_bar_button_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}


V8_TEST(form_xml_writer_adds_usual_button) {
    const auto path = std::filesystem::temp_directory_path() / "v8_form_writer_button_test.xml";
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_button_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\" "
        "xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <ChildItems>\n"
        "    <UsualGroup name=\"Группа\" id=\"3\"><ChildItems/></UsualGroup>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormButtonCreate create;
    create.parentId = u"3";
    create.name = u"КнопкаЗаписать";
    create.title = u"Записать";
    create.commandName = u"Form.StandardCommand.Write";
    v8::form::FormSaveResult result;
    CHECK(v8::form::addUsualButton(path, create, &result));
    CHECK(result.ok);

    std::ifstream input(path, std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    CHECK(saved.find("<Button name=\"КнопкаЗаписать\" id=\"4\">") != std::string::npos);
    CHECK(saved.find("<Type>UsualButton</Type>") != std::string::npos);
    CHECK(saved.find("<CommandName>Form.StandardCommand.Write</CommandName>") != std::string::npos);
    CHECK(saved.find("<v8:content>Записать</v8:content>") != std::string::npos);

    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find("v8_form_writer_button_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}

V8_TEST(form_xml_parses_max_width) {
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform">
    <ChildItems>
        <InputField name="Номер" id="1">
            <AutoMaxWidth>false</AutoMaxWidth>
            <MaxWidth>9</MaxWidth>
        </InputField>
        <InputField name="Поле" id="2">
            <Width>20</Width>
            <AutoMaxWidth>false</AutoMaxWidth>
            <MaxWidth>28</MaxWidth>
        </InputField>
        <InputField name="Авто" id="3">
            <MaxWidth>30</MaxWidth>
        </InputField>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 3u);
    if (form.items.size() != 3u) {
        return;
    }
    const v8::form::Item& number = form.items[0];
    CHECK(number.hasMaxWidth);
    CHECK_EQ(number.maxWidthUnits, 9);
    CHECK(number.hasAutoMaxWidth);
    CHECK(!number.autoMaxWidth);
    CHECK_EQ(number.widthUnits, -1);

    const v8::form::Item& both = form.items[1];
    CHECK_EQ(both.widthUnits, 20);
    CHECK_EQ(both.maxWidthUnits, 28);
    CHECK(!both.autoMaxWidth);

    // `<MaxWidth>` без `<AutoMaxWidth>` платформа не пишет; в одиночку это
    // не размер, и флаг автоширины остаётся включённым.
    const v8::form::Item& autoWidth = form.items[2];
    CHECK(autoWidth.hasMaxWidth);
    CHECK_EQ(autoWidth.maxWidthUnits, 30);
    CHECK(!autoWidth.hasAutoMaxWidth);
    CHECK(autoWidth.autoMaxWidth);
}

// Кнопка: объявленная ширина — одиннадцатое поле после имени, пределы ширины —
// блок из двух полей через двадцать девять.  Сверено с выгрузкой (ADR-0231):
// «Подписка» формы «Новости» — `<Width>20</Width>` и `<MaxWidth>25</MaxWidth>`
// при выключенной автомаксимальной ширине; у «Записать» ширины нет.
V8_TEST(form_binary_button_declared_width_and_limits) {
    std::vector<std::u16string> fields(52, u"0");
    fields[0] = u"31";
    fields[1] = itemRef(143);
    fields[5] = u"КомандаПодписка";
    fields[6] = localized(u"");
    fields[7] = u"1";
    fields[8] = u"{3," + std::u16string(kItemGuid) + u"}";
    fields[10] = u"3";
    fields[16] = u"20";
    fields[34] = u"0";
    fields[35] = u"25";
    const std::u16string sizedButton = joinSlots(fields);

    std::vector<std::u16string> plainFields = fields;
    plainFields[5] = u"ФормаЗаписать";
    plainFields[8] = u"{13," + std::u16string(kItemGuid) + u"}";
    plainFields[16] = u"0";
    plainFields[34] = u"1";
    plainFields[35] = u"0";
    const std::u16string plainButton = joinSlots(plainFields);

    const std::vector<std::u16string> items = {
        groupItem(1, u"ГруппаКоманд", 9, u"", {sizedButton, plainButton}),
    };
    const std::u16string text = formPayload(4, formHeader(u"", true, 1, items), u"",
                                            listSection(4, {}), listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u || form.items[0].children.size() != 2u) {
        return;
    }
    const v8::form::Item& sized = form.items[0].children[0];
    CHECK_EQ(sized.widthUnits, 20);
    CHECK(sized.hasMaxWidth);
    CHECK_EQ(sized.maxWidthUnits, 25);
    CHECK(sized.hasAutoMaxWidth);
    CHECK(!sized.autoMaxWidth);

    const v8::form::Item& plain = form.items[0].children[1];
    CHECK_EQ(plain.widthUnits, -1);
    CHECK(!plain.hasMaxWidth);
    CHECK(!plain.hasAutoMaxWidth);
}

// Надпись-декорация: пределы ширины — через двадцать одно поле после имени.
// «Отсканируйте QR-код на печатной форме документа» обработки «Бизнес-сеть»
// записан `{12,…}` с 0 и 53 при `<AutoMaxWidth>false</AutoMaxWidth>` и
// `<MaxWidth>53</MaxWidth>` (ADR-0231).
V8_TEST(form_binary_decoration_width_limits) {
    std::vector<std::u16string> fields(36, u"0");
    fields[0] = u"12";
    fields[1] = itemRef(24);
    fields[5] = u"0";
    fields[6] = u"ДекорацияПодсказкаСканирования";
    fields[7] = localized(u"Отсканируйте QR-код");
    fields[8] = localized(u"");
    fields[21] = u"1";
    fields[27] = u"0";
    fields[28] = u"53";
    fields[32] = u"3";
    fields[33] = u"3";
    const std::u16string decoration = joinSlots(fields);
    const std::u16string text = formPayload(4, formHeader(u"", true, 1, {decoration}), u"",
                                            listSection(4, {}), listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    const v8::form::Item& label = form.items[0];
    CHECK_EQ(label.widthUnits, -1);
    CHECK(label.hasMaxWidth);
    CHECK_EQ(label.maxWidthUnits, 53);
    CHECK(label.hasAutoMaxWidth);
    CHECK(!label.autoMaxWidth);
}

V8_TEST(form_binary_decoration_position_from_layout_block) {
    // Положение декорации-надписи в родителе двоичная форма хранит блоком
    // `{5,0,<гориз.>,<верт.>,…}`, а не в «хвосте» записи: у всех декораций
    // корпуса четвёртое и третье с конца поля — 3 (Auto).  Без чтения блока
    // «ДекорацияТире» («Книга покупок») растягивалась на всю строку вместо
    // центрирования, а «ТекстПриКорректныхКонтрагентах» стоял сверху вместо
    // низа (ADR-0234).
    const std::vector<std::u16string> items = {
        labelDecorationWithAlign(1, u"ДекорацияТире", u"–", 1, 1),
        labelDecorationWithAlign(2, u"ТекстПриКорректныхКонтрагентах", u"нет", 0, 2),
        labelDecorationWithAlign(3, u"ТекстДопИнформацияПоПроверке", u"доп", 0, 3),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 3u);
    if (form.items.size() != 3u) {
        return;
    }
    CHECK_EQ(form.items[0].groupHorizontalAlign, 1);
    CHECK_EQ(form.items[0].groupVerticalAlign, 1);
    CHECK_EQ(form.items[0].verticalAlign, 1);
    CHECK_EQ(form.items[1].groupVerticalAlign, 2);
    CHECK_EQ(form.items[1].verticalAlign, 2);
    // Auto (3) — положение не задано, как и отсутствие тега в выгрузке.
    CHECK_EQ(form.items[2].groupVerticalAlign, -1);
    CHECK_EQ(form.items[2].verticalAlign, -1);
}

// У флажка первое поле записи `{11,…}` — `<ThreeState>`, а не ширина: в форме
// «Настройка доступности» справочника «Варианты анализа целевых показателей» у
// колонки с `<ThreeState>true</ThreeState>` стоит 1, у соседних флажков без
// тега — 0, и `<Width>` нет ни у одной.  У надписи то же поле — ширина
// («Ссылка» формы списка «Валют» записана `{11,3,…}` при `<Width>3</Width>`).
V8_TEST(form_binary_checkbox_first_layout_slot_is_three_state) {
    const std::u16string checkboxLayout =
        u"{11,1,{3,4,{0}},{3,4,{0}},0,{1,0},{3,4,{0}},{7,3,0,1,100},0,0,0,2,0}";
    const std::u16string labelLayout =
        u"{11,3,{3,4,{0}},{3,4,{0}},0,{1,0},{3,4,{0}},{7,3,0,1,100},0,0,0,2,0}";
    const std::vector<std::u16string> items = {
        fieldItem(1, u"ДоступностьПоПодразделению", 3, u"", 1, true, {}, u"", {checkboxLayout}),
        fieldItem(2, u"Ссылка", 1, u"", 1, true, {}, u"", {labelLayout}),
    };
    const std::u16string text = formPayload(4, formHeader(u"", true, 1, items), u"",
                                            listSection(4, {}), listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    CHECK_EQ(form.items[0].widthUnits, -1);
    CHECK(form.items[0].fieldKind == v8::form::FieldKind::CheckBox);
    CHECK_EQ(form.items[1].widthUnits, 3);
    CHECK(form.items[1].fieldKind == v8::form::FieldKind::Label);
}

// Поле-картинка: `{10, <ширина>, <высота>, …}` хранит и пределы размера —
// `<AutoMaxWidth>false</AutoMaxWidth>` и `<MaxWidth>10</MaxWidth>` у поля
// «Фото» обработки «Взаимодействие МПЭПД» дают 0 и 10 на 17-м и 18-м полях
// записи (ADR-0231).
V8_TEST(form_binary_picture_field_size_limits) {
    const std::u16string layout =
        u"{10,8,4,0,0,{4,0,{0},\"\",-1,-1,1,0,\"\"},2,0,1,{1,0},{1,0},{3,4,{0}},"
        u"{7,3,0,1,100},{0},0,0,{1,0},0,10,0,0,5}";
    const std::vector<std::u16string> items = {
        fieldItem(1, u"Фото", 4, u"", 0, true, {}, u"АдресФото", {layout}),
    };
    const std::u16string text = formPayload(4, formHeader(u"", true, 1, items), u"",
                                            listSection(4, {}), listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    const v8::form::Item& picture = form.items[0];
    CHECK_EQ(picture.widthUnits, 8);
    CHECK_EQ(picture.heightUnits, 4);
    CHECK(picture.hasMaxWidth);
    CHECK_EQ(picture.maxWidthUnits, 10);
    CHECK(picture.hasAutoMaxWidth);
    CHECK(!picture.autoMaxWidth);
}

V8_TEST(form_xml_parses_choice_list_values) {
    // Форма платформы: подпись варианта лежит в xr:Value/Presentation, а у
    // самого xr:Item стоит пустой xr:Presentation.
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform"
      xmlns:v8="http://v8.1c.ru/8.1/data/core"
      xmlns:xr="http://v8.1c.ru/8.3/xcf/readable"
      xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
    <ChildItems>
        <RadioButtonField name="ОднаВалюта" id="1">
            <TitleLocation>None</TitleLocation>
            <ChoiceList>
                <xr:Item>
                    <xr:Presentation/>
                    <xr:CheckState>0</xr:CheckState>
                    <xr:Value xsi:type="FormChoiceListDesTimeValue">
                        <Presentation>
                            <v8:item>
                                <v8:lang>ru</v8:lang>
                                <v8:content>В одной валюте</v8:content>
                            </v8:item>
                        </Presentation>
                        <Value xsi:type="xs:decimal">0</Value>
                    </xr:Value>
                </xr:Item>
                <xr:Item>
                    <xr:Presentation/>
                    <xr:Value xsi:type="FormChoiceListDesTimeValue">
                        <Presentation>
                            <v8:item>
                                <v8:lang>ru</v8:lang>
                                <v8:content>Мультивалютный</v8:content>
                            </v8:item>
                        </Presentation>
                        <Value xsi:type="xs:decimal">1</Value>
                    </xr:Value>
                </xr:Item>
            </ChoiceList>
        </RadioButtonField>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    CHECK_EQ(form.items[0].choiceItems.size(), std::size_t{2});
    if (form.items[0].choiceItems.size() == 2) {
        CHECK_EQ(form.items[0].choiceItems[0], u"В одной валюте");
        CHECK_EQ(form.items[0].choiceItems[1], u"Мультивалютный");
    }
}

V8_TEST(form_xml_parses_group_and_field_layout_properties) {
    // Свойства раскладки, без которых подвал формы не совпадает с 1С:
    // группа без <Group> (ориентацию выводит просмотрщик), всплывающая
    // группа с ссылкой «Итого», выравнивания и кнопки поля.
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform">
    <ChildItems>
        <UsualGroup name="Преамбула" id="1">
            <Behavior>Usual</Behavior>
            <ChildItems>
                <InputField name="Статус" id="2">
                    <ChoiceButton>true</ChoiceButton>
                    <ChoiceButtonRepresentation>ShowInInputField</ChoiceButtonRepresentation>
                    <DropListButton>false</DropListButton>
                    <OpenButton>false</OpenButton>
                    <HorizontalAlign>Right</HorizontalAlign>
                    <TextColor>style:SpecialTextColor</TextColor>
                </InputField>
            </ChildItems>
        </UsualGroup>
        <UsualGroup name="Итоги" id="3">
            <GroupHorizontalAlign>Right</GroupHorizontalAlign>
            <Width>40</Width>
            <Behavior>PopUp</Behavior>
            <TitleDataPath>МультивалютныеСуммы</TitleDataPath>
            <BackColor>style:ИтогиФон</BackColor>
        </UsualGroup>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    const v8::form::Item& preamble = form.items[0];
    // <Group> нет — платформа ориентацию не пишет, её выводит просмотрщик.
    CHECK_EQ(preamble.orientation, -1);
    CHECK_EQ(preamble.children.size(), 1u);
    if (preamble.children.size() == 1u) {
        const v8::form::Item& status = preamble.children[0];
        CHECK(status.choiceButton);
        CHECK(status.choiceButtonInField);
        CHECK_EQ(static_cast<int>(status.dropListButton), 0);
        CHECK_EQ(static_cast<int>(status.openButton), 0);
        CHECK_EQ(status.horizontalAlign, 2);
        CHECK_EQ(status.textColor, u"style:SpecialTextColor");
    }
    const v8::form::Item& totals = form.items[1];
    CHECK(totals.hasBehavior);
    CHECK(totals.behavior == v8::form::GroupBehavior::PopUp);
    CHECK_EQ(totals.groupHorizontalAlign, 2);
    CHECK_EQ(totals.titleDataPath, u"МультивалютныеСуммы");
    CHECK_EQ(totals.backColor, u"style:ИтогиФон");
    CHECK_EQ(totals.widthUnits, 40);
}

V8_TEST(form_xml_parses_group_title_font_and_shortcut) {
    // Шрифт заголовка, сочетание клавиш, формат и текущая строка группы —
    // замер 8.3.27 (ADR-0186): те же значения, что платформа пишет в записи.
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform">
    <ChildItems>
        <UsualGroup name="Заголовок" id="1">
            <TitleFont ref="style:NormalTextFont" bold="true" italic="false" underline="false" strikeout="false" kind="StyleItem"/>
            <Shortcut>Ctrl+Shift+F5</Shortcut>
            <Format>
                <v8:item>
                    <v8:lang>ru</v8:lang>
                    <v8:content>ЧДЦ=2</v8:content>
                </v8:item>
            </Format>
            <TitleDataPath>Объект.Наименование</TitleDataPath>
            <CurrentRowUse>DontUse</CurrentRowUse>
        </UsualGroup>
        <UsualGroup name="Свой" id="2">
            <TitleFont faceName="Courier New" height="13" bold="false" italic="true" underline="false" strikeout="false" kind="Absolute" scale="150"/>
            <CurrentRowUse>Use</CurrentRowUse>
        </UsualGroup>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    const v8::form::Item& styled = form.items[0];
    CHECK(styled.hasTitleFont);
    CHECK_EQ(styled.titleFont.styleRef, u"style:NormalTextFont");
    CHECK(styled.titleFont.styleItem);
    CHECK(styled.titleFont.bold);
    CHECK(!styled.titleFont.italic);
    CHECK(styled.titleFont.hasFlags);
    CHECK_EQ(styled.shortcut, u"Ctrl+Shift+F5");
    CHECK_EQ(styled.format, u"ЧДЦ=2");
    CHECK_EQ(styled.titleDataPath, u"Объект.Наименование");
    CHECK_EQ(styled.currentRowUse, 1);
    const v8::form::Item& absolute = form.items[1];
    CHECK(absolute.hasTitleFont);
    CHECK(absolute.titleFont.styleRef.empty());
    CHECK_EQ(absolute.titleFont.faceName, u"Courier New");
    CHECK_EQ(absolute.titleFont.heightTenths, 130);
    CHECK(absolute.titleFont.italic);
    CHECK(absolute.shortcut.empty());
    CHECK_EQ(absolute.currentRowUse, 0);
}

V8_TEST(form_xml_group_mode_matches_layout_record) {
    // `<Group>` выгрузки — то же поле 27 узла расположения, что у двоичной
    // записи (ADR-0184): 0 — вертикальная, 1 — горизонтальная,
    // 2 — горизонтальная, если помещается, 3 — всегда горизонтальная.
    // Пара 2 и 3 была перепутана, и `<Group>AlwaysHorizontal</Group>`
    // раскладывалась «по содержимому»: у «Поиска документа по QR-коду» строка
    // со ссылкой вставала в столбец из выгрузки и в строку из базы (ADR-0232).
    // Страница тоже пишет `<Group>`: по умолчанию она вертикальна, но тег
    // переключает её содержимое в строку.
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform">
    <ChildItems>
        <UsualGroup name="ВсегдаГоризонтальная" id="1">
            <Group>AlwaysHorizontal</Group>
        </UsualGroup>
        <UsualGroup name="КакПолучится" id="2"/>
        <UsualGroup name="Вертикальная" id="3">
            <Group>Vertical</Group>
        </UsualGroup>
        <Pages name="Страницы" id="4">
            <ChildItems>
                <Page name="СтраницаГоризонтальная" id="5">
                    <Group>HorizontalIfPossible</Group>
                </Page>
                <Page name="СтраницаВертикальная" id="6"/>
            </ChildItems>
        </Pages>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 4u);
    if (form.items.size() != 4u) {
        return;
    }
    CHECK_EQ(form.items[0].groupMode, 3);
    CHECK_EQ(form.items[0].orientation, 1);
    // `<Group>` не пишется, когда группа оставлена «как получится»: решение
    // принимает раскладка по содержимому.
    CHECK_EQ(form.items[1].groupMode, -1);
    CHECK_EQ(form.items[1].orientation, -1);
    CHECK_EQ(form.items[2].groupMode, 0);
    CHECK_EQ(form.items[2].orientation, 0);
    const v8::form::Item& pages = form.items[3];
    CHECK_EQ(pages.groupKind, 3);
    CHECK_EQ(pages.children.size(), 2u);
    if (pages.children.size() == 2u) {
        CHECK_EQ(pages.children[0].groupMode, 2);
        CHECK_EQ(pages.children[0].orientation, 1);
        // Без тега страница остаётся вертикальной.
        CHECK_EQ(pages.children[1].groupMode, -1);
        CHECK_EQ(pages.children[1].orientation, 0);
    }
}

V8_TEST(form_xml_font_height_is_in_points) {
    // `height` выгрузки платформа пишет в пунктах, а `FontSpec` хранит десятые
    // пункта: `<Font height="12">` — 120, дробное `height="9.8"` — 98.  Прежде
    // значение читалось как десятые, и надпись со шрифтом 11 pt выводилась в
    // 1.1 pt: «Отсканируйте QR-код…» ужималась до 20 px (ADR-0232).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform">
    <ChildItems>
        <UsualGroup name="Заголовок" id="1">
            <TitleFont faceName="Arial" height="9.8" bold="true" italic="false" underline="false" strikeout="false" kind="Absolute"/>
        </UsualGroup>
        <InputField name="Поле" id="2">
            <Font faceName="Arial" height="12" bold="true" italic="false"/>
        </InputField>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    CHECK_EQ(form.items[0].titleFont.heightTenths, 98);
    CHECK_EQ(form.items[1].font.heightTenths, 120);
    CHECK(form.items[1].font.bold);
}

V8_TEST(form_xml_parses_attribute_value_kinds) {
    // Реквизиты формы хранят свой тип: «НачальныйОстатокПерерасход» — это
    // денежная сумма, и поле-итог должно показывать «0», как в 1С.
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform">
    <Attributes>
        <Attribute name="Сумма">
            <Type>
                <TypeSet>cfg:DefinedType.ДенежнаяСуммаЛюбогоЗнака</TypeSet>
            </Type>
        </Attribute>
        <Attribute name="Текст">
            <Type>
                <v8:Type>xs:string</v8:Type>
                <v8:StringQualifiers>
                    <v8:Length>0</v8:Length>
                </v8:StringQualifiers>
            </Type>
            <MultiLine>true</MultiLine>
        </Attribute>
    </Attributes>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.attributes.size(), 2u);
    if (form.attributes.size() != 2u) {
        return;
    }
    CHECK(form.attributes[0].kind == v8::form::ValueKind::Number);
    CHECK(form.attributes[1].kind == v8::form::ValueKind::UnlimitedString);
    CHECK(form.attributes[1].multiLine);
}

V8_TEST(object_xml_applies_synonyms_types_and_tabular_columns) {
    const std::u16string metadata = uR"(<?xml version="1.0" encoding="UTF-8"?>
<MetaDataObject xmlns="http://v8.1c.ru/8.3/MDClasses" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <Document>
        <Properties>
            <Name>АвансовыйОтчет</Name>
            <Synonym>
                <v8:item><v8:lang>ru</v8:lang><v8:content>Авансовый отчет</v8:content></v8:item>
            </Synonym>
        </Properties>
        <ChildObjects>
            <Attribute uuid="11111111-1111-1111-1111-111111111111">
                <Properties>
                    <Name>Комментарий</Name>
                    <Synonym>
                        <v8:item><v8:lang>ru</v8:lang><v8:content>Комментарий</v8:content></v8:item>
                    </Synonym>
                    <Type>
                        <v8:Type>xs:string</v8:Type>
                        <v8:StringQualifiers><v8:Length>0</v8:Length></v8:StringQualifiers>
                    </Type>
                    <MultiLine>true</MultiLine>
                </Properties>
            </Attribute>
            <Attribute>
                <Properties>
                    <Name>СуммаОтклонено</Name>
                    <Synonym>
                        <v8:item><v8:lang>ru</v8:lang><v8:content>Отклонено</v8:content></v8:item>
                    </Synonym>
                    <Type>
                        <v8:TypeSet>cfg:DefinedType.ДенежнаяСуммаЛюбогоЗнака</v8:TypeSet>
                    </Type>
                </Properties>
            </Attribute>
            <TabularSection>
                <Properties><Name>ПрочиеРасходы</Name></Properties>
                <ChildObjects>
                    <Attribute>
                        <Properties>
                            <Name>Сумма</Name>
                            <Synonym>
                                <v8:item><v8:lang>ru</v8:lang><v8:content>Сумма расхода</v8:content></v8:item>
                            </Synonym>
                            <Type><v8:Type>xs:decimal</v8:Type></Type>
                        </Properties>
                    </Attribute>
                </ChildObjects>
            </TabularSection>
        </ChildObjects>
    </Document>
</MetaDataObject>)";
    v8::form::ObjectInfo object;
    std::u16string error;
    CHECK(v8::form::parseObjectInfoXml(metadata, &object, &error));
    CHECK(error.empty());
    CHECK_EQ(object.name, u"АвансовыйОтчет");
    CHECK_EQ(object.attributes.size(), 2u);
    CHECK_EQ(object.attributes[0].guid, u"11111111-1111-1111-1111-111111111111");

    v8::form::Form form;
    v8::form::Item comment;
    comment.type = v8::form::ItemType::Field;
    comment.fieldKind = v8::form::FieldKind::Input;
    comment.dataPath = u"Объект.Комментарий";
    v8::form::Item rejected;
    rejected.type = v8::form::ItemType::Field;
    rejected.fieldKind = v8::form::FieldKind::Input;
    rejected.dataPath = u"Объект.СуммаОтклонено";
    v8::form::Item table;
    table.type = v8::form::ItemType::Table;
    table.dataPath = u"Объект.ПрочиеРасходы";
    v8::form::Item column;
    column.type = v8::form::ItemType::Column;
    column.dataPath = u"Объект.ПрочиеРасходы.Сумма";
    table.children.push_back(column);
    v8::form::Item standardDate;
    standardDate.type = v8::form::ItemType::Field;
    standardDate.fieldKind = v8::form::FieldKind::Input;
    standardDate.dataPath = u"Объект.Date";
    form.items = {comment, rejected, table, standardDate};

    v8::form::applyObjectInfo(object, &form);
    CHECK_EQ(form.items[0].synonym, u"Комментарий");
    CHECK(form.items[0].multiLine);
    CHECK(form.items[0].valueKind == v8::form::ValueKind::UnlimitedString);
    CHECK_EQ(form.items[1].synonym, u"Отклонено");
    CHECK(form.items[1].valueKind == v8::form::ValueKind::Number);
    CHECK_EQ(form.items[2].children[0].synonym, u"Сумма расхода");
    // Стандартный реквизит документа «Объект.Date» рисуется полем даты,
    // хотя в списке реквизитов его нет.
    CHECK(form.items[3].valueKind == v8::form::ValueKind::Date);
}

V8_TEST(object_attribute_type_name_maps_characteristic_reference) {
    // В описании объекта ссылка на план видов характеристик записана коротким
    // `cfg:Characteristic.<имя>` (252 записи в описаниях УТ 11.5.22 против 261
    // `ChartOfCharacteristicTypesRef`).  Без правила «Аналитика
    // расходов/активов» акта премии клиенту оставалась полем неизвестного
    // вида: 210 px вместо 280, как у ссылки (ADR-0234).
    using v8::form::ValueKind;
    CHECK(v8::form::valueKindFromTypeName(u"cfg:Characteristic.СтатьиРасходов") ==
          ValueKind::Reference);
    CHECK(v8::form::valueKindFromTypeName(
              u"cfg:ChartOfCharacteristicTypesRef.ВидыСубконто") == ValueKind::Reference);
    CHECK(v8::form::valueKindFromTypeName(u"cfg:CatalogRef.Контрагенты") ==
          ValueKind::Reference);
    CHECK(v8::form::valueKindFromTypeName(u"cfg:EnumRef.ВидыЦен") == ValueKind::Enum);
    // Определяемый тип без признака суммы платформа раскрывает по значению.
    CHECK(v8::form::valueKindFromTypeName(u"cfg:DefinedType.СтавкаНДС") ==
          ValueKind::Unknown);
}

V8_TEST(object_info_resolves_binary_guid_data_paths) {
    v8::form::ObjectInfo info;
    info.kind = u"Document";
    info.name = u"АвансовыйОтчет";
    v8::form::ObjectAttribute status;
    status.guid = u"fce3fc63-bb19-47dd-9246-49c1012c2ea4";
    status.name = u"Статус";
    status.synonym = u"Статус";
    status.kind = v8::form::ValueKind::Enum;
    info.attributes.push_back(status);

    v8::form::ObjectAttribute table;
    table.guid = u"22222222-2222-2222-2222-222222222222";
    table.name = u"ПрочиеРасходы";
    v8::form::ObjectAttribute column;
    column.guid = u"33333333-3333-3333-3333-333333333333";
    column.name = u"Сумма";
    column.synonym = u"Сумма расхода";
    column.kind = v8::form::ValueKind::Number;
    table.columns.push_back(column);
    info.tabularSections.push_back(table);

    v8::form::Form form;
    v8::form::Item statusItem;
    statusItem.type = v8::form::ItemType::Field;
    statusItem.fieldKind = v8::form::FieldKind::Input;
    statusItem.dataPath = u"Объект.fce3fc63-bb19-47dd-9246-49c1012c2ea4";
    v8::form::Item number;
    number.type = v8::form::ItemType::Field;
    number.fieldKind = v8::form::FieldKind::Input;
    number.dataPath = u"Объект.Code";
    v8::form::Item tableItem;
    tableItem.type = v8::form::ItemType::Table;
    tableItem.dataPath = u"Объект.22222222-2222-2222-2222-222222222222";
    v8::form::Item columnItem;
    columnItem.type = v8::form::ItemType::Column;
    columnItem.dataPath =
        u"Объект.22222222-2222-2222-2222-222222222222."
        u"33333333-3333-3333-3333-333333333333";
    tableItem.children.push_back(columnItem);
    form.items = {statusItem, number, tableItem};

    v8::form::applyObjectInfo(info, &form);
    CHECK_EQ(form.items[0].synonym, u"Статус");
    CHECK(form.items[0].valueKind == v8::form::ValueKind::Enum);
    // Внутренний «Code» документа — это номер, а не код справочника.
    CHECK_EQ(form.items[1].synonym, u"Номер");
    CHECK_EQ(form.items[2].children[0].synonym, u"Сумма расхода");
    CHECK(form.items[2].children[0].valueKind == v8::form::ValueKind::Number);
    // UUID и номера стандартных реквизитов заменяются именами: так путь в
    // модели совпадает с путём выгрузки, а панель свойств показывает имя
    // реквизита, а не GUID (ADR-0218).
    CHECK_EQ(form.items[0].dataPath, u"Объект.Статус");
    CHECK_EQ(form.items[1].dataPath, u"Объект.Number");
    CHECK_EQ(form.items[2].dataPath, u"Объект.ПрочиеРасходы");
    CHECK_EQ(form.items[2].children[0].dataPath, u"Объект.ПрочиеРасходы.Сумма");
}

V8_TEST(object_info_names_standard_records_and_lone_columns) {
    // Стандартные реквизиты и колонки табличных частей двоичная форма
    // адресует номерами: -2 — номер (или код), -3 — дата (или наименование),
    // -2 у колонки табличной части — номер строки.  Выгрузка пишет имена,
    // поэтому после переноса имён путь совпадает с её путём (ADR-0218).
    v8::form::ObjectInfo document;
    document.kind = u"Document";
    document.name = u"АвансовыйОтчет";
    v8::form::ObjectAttribute table;
    table.guid = u"44444444-4444-4444-4444-444444444444";
    table.name = u"ПрочиеРасходы";
    v8::form::ObjectAttribute column;
    column.guid = u"55555555-5555-5555-5555-555555555555";
    column.name = u"Сумма";
    table.columns.push_back(column);
    document.tabularSections.push_back(table);

    v8::form::Form form;
    v8::form::Item date;
    date.type = v8::form::ItemType::Field;
    date.dataPath = u"Объект.Description";
    v8::form::Item lineNumber;
    lineNumber.type = v8::form::ItemType::Column;
    lineNumber.dataPath = u"Объект.44444444-4444-4444-4444-444444444444.-2";
    // Колонка без UUID таблицы: `{0,guid колонки}`.
    v8::form::Item loneColumn;
    loneColumn.type = v8::form::ItemType::Column;
    loneColumn.dataPath = u"Объект.55555555-5555-5555-5555-555555555555";
    form.items = {date, lineNumber, loneColumn};

    v8::form::applyObjectInfo(document, &form);
    CHECK_EQ(form.items[0].dataPath, u"Объект.Date");
    CHECK_EQ(form.items[1].dataPath, u"Объект.ПрочиеРасходы.LineNumber");
    CHECK_EQ(form.items[2].dataPath, u"Объект.ПрочиеРасходы.Сумма");

    // У справочника те же номера значат код и наименование.
    v8::form::ObjectInfo catalog;
    catalog.kind = u"Catalog";
    catalog.name = u"Валюты";
    v8::form::Form other;
    v8::form::Item code;
    code.type = v8::form::ItemType::Field;
    code.dataPath = u"Объект.Code";
    v8::form::Item description;
    description.type = v8::form::ItemType::Field;
    description.dataPath = u"Объект.Description";
    other.items = {code, description};
    v8::form::applyObjectInfo(catalog, &other);
    CHECK_EQ(other.items[0].dataPath, u"Объект.Code");
    CHECK_EQ(other.items[1].dataPath, u"Объект.Description");

    // Путь выгрузки уже с именами — перенос ничего не меняет.
    v8::form::Form exported;
    v8::form::Item exportedDate;
    exportedDate.type = v8::form::ItemType::Field;
    exportedDate.dataPath = u"Объект.Date";
    v8::form::Item exportedColumn;
    exportedColumn.type = v8::form::ItemType::Column;
    exportedColumn.dataPath = u"Объект.ПрочиеРасходы.LineNumber";
    exported.items = {exportedDate, exportedColumn};
    v8::form::applyObjectInfo(document, &exported);
    CHECK_EQ(exported.items[0].dataPath, u"Объект.Date");
    CHECK_EQ(exported.items[1].dataPath, u"Объект.ПрочиеРасходы.LineNumber");
}

V8_TEST(object_info_titles_dynamic_list_columns) {
    // Шапка формы списка (замер клиента 8.3.27, ADR-0203): колонка
    // `Список.СуммаОтклонено` подписана синонимом реквизита «Отклонено», а
    // колонка без DataPath («Перерасход») остаётся без подписи — платформа её
    // в таблицу списка не выводит, и имя элемента не должно становиться
    // заголовком.
    const std::u16string formXml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform"
      xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <Attributes>
        <Attribute name="Список">
            <Type>
                <v8:Type>cfg:DynamicList</v8:Type>
            </Type>
            <MainAttribute>true</MainAttribute>
        </Attribute>
        <Attribute name="ТаблицаИтогов">
            <Type>
                <v8:Type>v8:ValueTable</v8:Type>
            </Type>
        </Attribute>
    </Attributes>
    <ChildItems>
        <Table name="Список" id="1">
            <DataPath>Список</DataPath>
            <ChildItems>
                <ColumnGroup name="ГруппаКолонок" id="6">
                    <ChildItems>
                        <InputField name="СуммаОтклонено" id="2">
                            <DataPath>Список.СуммаОтклонено</DataPath>
                        </InputField>
                    </ChildItems>
                </ColumnGroup>
                <InputField name="Перерасход" id="3">
                    <Width>15</Width>
                </InputField>
            </ChildItems>
        </Table>
        <Table name="ТаблицаИтогов" id="4">
            <DataPath>ТаблицаИтогов</DataPath>
            <ChildItems>
                <InputField name="Сумма" id="5">
                    <DataPath>ТаблицаИтогов.Сумма</DataPath>
                </InputField>
            </ChildItems>
        </Table>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(formXml, &form, &error));
    CHECK_EQ(form.attributes.size(), std::size_t{2});
    CHECK(form.attributes[0].isMain);
    CHECK(!form.attributes[1].isMain);
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    CHECK(v8::form::isDynamicListTable(form, form.items[0]));
    // Реквизит-таблица значений динамическим списком не считается: её колонки
    // объявлены в самой форме.
    CHECK(!v8::form::isDynamicListTable(form, form.items[1]));

    v8::form::ObjectInfo object;
    object.kind = u"Document";
    object.name = u"АвансовыйОтчет";
    v8::form::ObjectAttribute rejected;
    rejected.name = u"СуммаОтклонено";
    rejected.synonym = u"Отклонено";
    rejected.kind = v8::form::ValueKind::Number;
    object.attributes.push_back(rejected);

    v8::form::applyObjectInfo(object, &form);
    // Колонка лежит в группе колонок: подпись из метаданных доходит и туда.
    CHECK_EQ(form.items[0].children.size(), std::size_t{2});
    CHECK_EQ(form.items[0].children[0].children.size(), std::size_t{1});
    CHECK_EQ(form.items[0].children[0].children[0].synonym, u"Отклонено");
    CHECK(form.items[0].children[0].children[0].valueKind == v8::form::ValueKind::Number);
    CHECK(form.items[0].children[1].synonym.empty());
    // Значение таблицы итогов подпись из реквизитов объекта не берёт.
    CHECK(form.items[1].children[0].synonym.empty());
}

V8_TEST(form_binary_dynamic_list_from_type_guid) {
    // Двоичная запись формы не пишет тип реквизита тегом: динамический список
    // записан ссылкой на встроенный тип платформы `{"Pattern",{"#",65abad24-…}}`,
    // и по ней таблица списка должна узнаваться так же, как по
    // `<v8:Type>cfg:DynamicList</v8:Type>` XML-выгрузки.  Замер трёх форм списка
    // УТ 11.5.22 (авансовые отчёты, расходные ордера, валюты) — ADR-0206.
    const std::u16string dynamicListType =
        u"{\"Pattern\",{\"#\",65abad24-838b-4987-8b35-ed9e2bd4d9c8}}";
    const std::vector<std::u16string> attributes = {
        attributeEntryWithType(1, u"Список", u"Список", dynamicListType),
        attributeEntryWithType(2, u"ТаблицаИтогов", u"Итоги",
                               u"{\"Pattern\",{\"#\",89e4b3a4-9c3e-4f0f-9b2b-0f1b2f0f0e01}}"),
    };
    const std::vector<std::u16string> items = {
        tableItemWithPath(
            1, u"Список", u"{1,{1}}",
            {fieldItem(2, u"Номер", 2, u"Номер", 1, true, {},
                       u"{2,{1},{0,ab0b6824-99ba-4b8d-857d-ed8ef017d499}}"),
             // Имя колонки склеено из имени реквизита и поля: в путь идёт
             // только поле, как у выгрузки (ADR-0218).
             fieldItem(3, u"СписокСуммаОтклонено", 2, u"", 1, true, {},
                       u"{2,{1},{16}}"),
             fieldItem(4, u"Перерасход", 2, u"", 0, true)}),
        tableItemWithPath(5, u"ТаблицаИтогов", u"{1,{2}}", {}),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.attributes.size(), std::size_t{2});
    if (form.attributes.size() != 2u || form.items.size() != 2u) {
        return;
    }
    // Разбор приводит ссылку к той же подсказке, что у XML-выгрузки: по ней
    // инспектор и раскладка узнают динамический список.
    CHECK_EQ(form.attributes[0].typeGuid, u"65abad24-838b-4987-8b35-ed9e2bd4d9c8");
    CHECK_EQ(form.attributes[0].typeHint, u"cfg:DynamicList");
    CHECK(form.attributes[1].typeHint.empty());
    // Таблица ссылается на реквизит номером, а не путём; после разбора у неё
    // путь реквизита, как у XML-выгрузки.
    CHECK_EQ(form.items[0].attributeId, 1);
    CHECK_EQ(form.items[0].dataPath, u"Список");
    CHECK_EQ(form.items[1].attributeId, 2);
    CHECK(v8::form::isDynamicListTable(form, form.items[0]));
    CHECK(!v8::form::isDynamicListTable(form, form.items[1]));
    // Колонки списка адресованы номером `{2,{1},{16}}`: путь собирается из
    // реквизита и имени элемента.  У «Перерасхода» пути нет — платформа его
    // колонкой списка не считает (ADR-0203).
    CHECK_EQ(form.items[0].children.size(), std::size_t{3});
    if (form.items[0].children.size() != 3u) {
        return;
    }
    CHECK_EQ(form.items[0].children[0].dataPath,
             u"Объект.ab0b6824-99ba-4b8d-857d-ed8ef017d499");
    CHECK_EQ(form.items[0].children[1].dataPath, u"Список.СуммаОтклонено");
    CHECK(form.items[0].children[2].dataPath.empty());
}

V8_TEST(form_binary_submenu_representation_codes) {
    // У подменю платформа пишет картинку вместе с представлением группы:
    // `{7, <картинка>, {0}, 2, N, …}`, где N — 0 `Text`, 1 `Picture`,
    // 2 `PictureAndText`, 3 — тега `<Representation>` нет.  Сверено с выгрузкой
    // той же формы «АвансовыйОтчет» (`ФормаДокумента`): «Создать на основании» —
    // `Picture`, «Отчеты» — `PictureAndText`, «ЭДО», «Печать» и «Заполнение» —
    // тега нет.  Прежняя таблица сдвигала значения на единицу: «Создать на
    // основании» читалось подписью, и панель рисовала его в 183 px вместо 42
    // (ADR-0207).
    const std::u16string pictureGuid = u"2bce0d8a-0f1c-4a3e-9d5e-45a6c0d1e2f3";
    const auto submenuWithPicture = [&](int representation) {
        // {7, {4, 1, {0,GUID}, "", -1, -1, 0, 0, ""}, {0}, 2, N, 0, 0}
        const std::u16string node =
            u"{7,{4,1,{0," + pictureGuid + u"},\"\",-1,-1,0,0,\"\"},{0},2,"
            + number(representation) + u",0,0}";
        return groupItem(2, u"ПодменюПечать", 1, u"Печать", {node});
    };
    const std::vector<std::u16string> items = {
        submenuWithPicture(0), submenuWithPicture(1), submenuWithPicture(2),
        submenuWithPicture(3),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK_EQ(form.items.size(), std::size_t{4});
    if (form.items.size() != 4u) {
        return;
    }
    CHECK_EQ(form.items[0].buttonRepresentation, u"Text");
    CHECK_EQ(form.items[1].buttonRepresentation, u"Picture");
    CHECK_EQ(form.items[2].buttonRepresentation, u"PictureAndText");
    // Код 3 — представление по умолчанию: тега в выгрузке нет, и строка пуста.
    CHECK(form.items[3].buttonRepresentation.empty());
    // Картинка читается у всех четырёх: она лежит в том же узле, что и
    // представление, и от него не зависит.
    for (const v8::form::Item& item : form.items) {
        CHECK_EQ(item.picture, u"CommonPicture." + pictureGuid);
    }
}

V8_TEST(form_binary_tabular_column_paths_take_titles_from_object) {
    using v8::form::ItemType;
    using v8::form::ValueKind;

    // Поле табличной части адресуется тремя отрезками пути: реквизит формы,
    // UUID табличной части и UUID колонки; у стандартной колонки вместо второго
    // UUID стоит `{-2}` — номер строки.  Метрика снята по форме
    // «АвансовыйОтчет» УТ 11.5, страница «Расходы» (ADR-0134).
    const std::u16string section = u"a6e2d8f7-0f1d-47c8-8396-c51464740b97";
    const std::u16string column = u"1f3195ed-4a13-4c7b-b94d-8037360be86a";
    const std::vector<std::u16string> items = {
        tableItemWithPath(
            2, u"ПрочиеРасходы", u"{2,{1},{0," + section + u"}}",
            {fieldItem(
                 3, u"ПрочиеРасходыСумма", 2, u"", 1, true, {},
                 u"{3,{1},{0," + section + u"},{0," + column + u"}}"),
             fieldItem(4, u"ПрочиеРасходыНомерСтроки", 2, u"", 1, true, {},
                       u"{3,{1},{0," + section + u"},{-2}}")}),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK_EQ(form.items.size(), std::size_t{1});
    if (form.items.size() != 1) {
        return;
    }
    const v8::form::Item& table = form.items[0];
    CHECK(table.type == ItemType::Table);
    CHECK_EQ(table.dataPath, u"Объект." + section);
    CHECK_EQ(table.children.size(), std::size_t{2});
    if (table.children.size() != 2) {
        return;
    }
    CHECK_EQ(table.children[0].dataPath, u"Объект." + section + u"." + column);
    // Номер строки записан отрицательным номером стандартного реквизита.
    CHECK_EQ(table.children[1].dataPath, u"Объект." + section + u".-2");

    // Описание объекта: синоним колонки берётся из табличной части, а у
    // стандартной колонки — платформенный синоним номера строки.
    v8::form::ObjectInfo info;
    info.kind = u"Document";
    info.name = u"АвансовыйОтчет";
    v8::form::ObjectAttribute tabular;
    tabular.guid = section;
    tabular.name = u"ПрочиеРасходы";
    tabular.synonym = u"Расходы";
    v8::form::ObjectAttribute amount;
    amount.guid = column;
    amount.name = u"Сумма";
    amount.synonym = u"Сумма расхода";
    amount.kind = ValueKind::Number;
    tabular.columns.push_back(amount);
    info.tabularSections.push_back(tabular);

    v8::form::applyObjectInfo(info, &form);
    CHECK_EQ(form.items[0].children[0].synonym, u"Сумма расхода");
    CHECK(form.items[0].children[0].valueKind == ValueKind::Number);
    CHECK_EQ(form.items[0].children[1].synonym, u"Номер строки");
    CHECK_EQ(form.items[0].children[1].standardColumn, -2);
}

V8_TEST(form_binary_field_layout_sizes_stretch_and_colors) {
    // Двоичная форма не пишет у поля Width/Height и цвета тегами: они лежат в
    // записи макета {36,…}.  Без этого поля панели итогов выходили шире, чем
    // в 1С, а «Отклонено» теряло красный цвет.
    const std::vector<std::u16string> items = {
        fieldItem(1, u"Отклонено", 2, u"", 0, true, {}, {},
                  {fieldLayoutRecord(10, 0, 2, 2, 2, u"{3,3,{-16}}")}),
    };
    const std::vector<std::u16string> attributes = {
        attributeEntry(1, u"Отклонено", u"Отклонено"),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    const v8::form::Item& field = form.items[0];
    CHECK_EQ(field.widthUnits, 10);
    CHECK_EQ(field.heightUnits, -1);
    // 2 — значение по умолчанию: платформа тег растяжения не пишет.
    CHECK(!field.hasHorizontalStretch);
    CHECK(!field.hasVerticalStretch);
    CHECK(!field.multiLine);
    CHECK_EQ(field.textColor, u"style:SpecialTextColor");
    CHECK(field.backColor.empty());
}

V8_TEST(form_binary_rare_field_default_sizes_are_not_declared) {
    // Диаграмма и текстовый документ записаны в базе действующими размерами
    // 50×10, а не объявленными: платформа эти умолчания в Form.xml не пишет.
    // Без сброса диаграмма «Диаграмма» формы «Настройка демо-данных» получала
    // 50 единиц ширины вместо раскладочной, а текстовый документ «Текст
    // корреспондента» — лишнюю высоту (ADR-0234).
    const std::vector<std::u16string> items = {
        fieldItem(1, u"Диаграмма", 11, u"", 0, true, {}, {},
                  {u"{1,50,10,2,2,0,0,0,0}"}),
        fieldItem(2, u"ТекстКорреспондента", 7, u"", 0, true, {}, {},
                  {u"{5,50,10,2,2,0,0,0,0}"}),
        fieldItem(3, u"ТекстПисьма", 7, u"", 0, true, {}, {},
                  {u"{5,30,12,2,2,0,0,0,0}"}),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 3u);
    if (form.items.size() != 3u) {
        return;
    }
    // Умолчание 50×10 не становится размером поля.
    CHECK_EQ(form.items[0].widthUnits, -1);
    CHECK_EQ(form.items[0].heightUnits, -1);
    CHECK_EQ(form.items[1].widthUnits, -1);
    CHECK_EQ(form.items[1].heightUnits, -1);
    // Объявленные размеры рядом с умолчаниями остаются как есть.
    CHECK_EQ(form.items[2].widthUnits, 30);
    CHECK_EQ(form.items[2].heightUnits, 12);
}

V8_TEST(form_xml_parses_rare_field_kinds) {
    // Редкие виды полей: `<TextDocumentField>`, `<ProgressBarField>`,
    // `<TrackBarField>`, `<ChartField>`, `<GraphicalSchemaField>`,
    // `<PDFDocumentField>`.  Веток разбора у них не было, элемент оставался
    // без вида, и `parseChildItems` выбрасывал его из модели — поле пропадало
    // из раскладки вместе со своим местом: в «Банковских счетах организаций»
    // не было текстового документа «Текст корреспондента», и соседние флажки
    // сжимались со 287 px до 178 (ADR-0234).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core"
      xmlns:xr="http://v8.1c.ru/8.3/xcf/readable">
    <ChildItems>
        <TextDocumentField name="ТекстКорреспондента" id="1">
            <DataPath>Объект.ТекстКорреспондента</DataPath>
        </TextDocumentField>
        <ChartField name="Диаграмма" id="2">
            <DataPath>Диаграмма</DataPath>
        </ChartField>
        <ProgressBarField name="Прогресс" id="3">
            <DataPath>Объект.Прогресс</DataPath>
        </ProgressBarField>
        <TrackBarField name="Ползунок" id="4">
            <DataPath>Объект.Ползунок</DataPath>
        </TrackBarField>
        <GraphicalSchemaField name="Схема" id="5">
            <DataPath>Объект.Схема</DataPath>
        </GraphicalSchemaField>
        <PDFDocumentField name="ПросмотрPDF" id="6">
            <DataPath>Объект.ПросмотрPDF</DataPath>
        </PDFDocumentField>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 6u);
    if (form.items.size() != 6u) {
        return;
    }
    CHECK(form.items[0].type == v8::form::ItemType::Field);
    CHECK(form.items[0].fieldKind == v8::form::FieldKind::TextDocument);
    CHECK_EQ(form.items[0].fieldKindCode, 7);
    CHECK_EQ(form.items[0].dataPath, u"Объект.ТекстКорреспондента");
    CHECK(form.items[1].fieldKind == v8::form::FieldKind::Chart);
    CHECK_EQ(form.items[1].fieldKindCode, 11);
    CHECK(form.items[2].fieldKind == v8::form::FieldKind::ProgressBar);
    CHECK_EQ(form.items[2].fieldKindCode, 9);
    CHECK(form.items[3].fieldKind == v8::form::FieldKind::TrackBar);
    CHECK_EQ(form.items[3].fieldKindCode, 10);
    CHECK(form.items[4].fieldKind == v8::form::FieldKind::GraphicalSchema);
    CHECK_EQ(form.items[4].fieldKindCode, 14);
    CHECK(form.items[5].fieldKind == v8::form::FieldKind::PDFDocument);
    CHECK_EQ(form.items[5].fieldKindCode, 20);
}

V8_TEST(form_binary_group_width_alignment_and_style) {
    // Подвал 1С: «Итого» — всплывающая группа шириной 40 единиц, прижатая
    // вправо, а панель итогов залита элементом стиля (ссылка GUID-ом).
    const std::u16string styleLayout = [] {
        std::vector<std::u16string> fields(29, u"0");
        fields[0] = u"29";
        fields[1] = u"1";
        fields[9] = u"{3,3,{0,028b37cc-5308-4fe2-bdd2-c905bef3e060}}";
        return joinSlots(fields);
    }();
    const std::vector<std::u16string> items = {
        groupItem(1, u"ГруппаСуммы", 5, u"Итого", {}, styleLayout),
        groupItem(2, u"ГруппаИтого", 5, u"Итого", {}, {}, 40, 0, 2),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    CHECK_EQ(form.items[0].backColor,
             u"style-guid:028b37cc-5308-4fe2-bdd2-c905bef3e060");
    CHECK_EQ(form.items[1].widthUnits, 40);
    CHECK_EQ(form.items[1].groupHorizontalAlign, 2);

    // Имя стиля знает конфигурация: после applyStyleNames ссылка становится
    // токеном, который понимает раскраска формы.
    v8::metadata::cf::Configuration configuration;
    v8::metadata::cf::Category category;
    category.guid = u"58848766-36ea-4076-8800-e91eb49590d7";
    v8::metadata::cf::Object style;
    style.guid = u"028b37cc-5308-4fe2-bdd2-c905bef3e060";
    style.name = u"ИтогиФон";
    category.objects.push_back(style);
    configuration.categories.push_back(category);
    v8::form::applyStyleNames(v8::form::styleNamesFromConfiguration(configuration), &form);
    CHECK_EQ(form.items[0].backColor, u"style:ИтогиФон");
}

V8_TEST(form_binary_group_title_font_shortcut_and_layout_extras) {
    // Свойства обычной группы из замера 8.3.27 (ADR-0186): шрифт заголовка —
    // 17-е поле записи `{7, режим, …}`, сочетание клавиш — 18-е
    // `{0, клавиша, модификаторы}`, формат и текущая строка — 6-е и 25-е поля
    // узла расположения `{29,…}`.
    auto layoutWith = [](const std::u16string& format, const std::u16string& rowUse) {
        std::vector<std::u16string> fields(29, u"0");
        fields[0] = u"29";
        fields[1] = u"1";
        fields[6] = format;
        fields[25] = rowUse;
        return joinSlots(fields);
    };
    auto recordWith = [](int id, std::u16string_view name, const std::u16string& font,
                         const std::u16string& shortcut, const std::u16string& layout) {
        std::vector<std::u16string> fields(22, u"0");
        fields[0] = u"22";
        fields[1] = itemRef(id);
        fields[5] = u"5";
        fields[6] = std::u16string(name);
        fields[7] = localized(u"Группа");
        fields[8] = localized(u"");
        fields[14] = u"2";
        fields[15] = u"2";
        fields[16] = u"{3,4,{0}}";
        fields[17] = font;
        fields[18] = shortcut;
        fields[19] = u"1";
        fields[20] = layout;
        fields[21] = u"0";
        return joinSlots(fields);
    };
    // Подменю (`<Popup>`, вид группы 1) тоже носит `<TitleFont>` в
    // семнадцатом поле: «Оформить» формы «АктИнвентаризацииСАТУРН» даёт
    // `{7,2,60,{-31},400,0,1,0,1,100}` — подчёркивание вместо жирности
    // (ADR-0233).  Прежний разбор читал шрифт заголовка только у видов 4–6 и
    // терял ссылку на стиль.
    auto popupRecord = [](int id, std::u16string_view name, const std::u16string& font) {
        std::vector<std::u16string> fields(22, u"0");
        fields[0] = u"22";
        fields[1] = itemRef(id);
        fields[5] = u"1";
        fields[6] = std::u16string(name);
        fields[7] = localized(u"Оформить");
        fields[8] = localized(u"");
        fields[17] = font;
        fields[21] = u"0";
        return joinSlots(fields);
    };
    const std::vector<std::u16string> items = {
        recordWith(1, u"ГруппаШрифт", u"{7,2,62,{-31},150,700,1,1,1,1,100}", u"{0,83,8}",
                   layoutWith(u"{1,1,{\"ru\",\"ЧДЦ=2\"}}", u"1")),
        recordWith(2, u"ГруппаАбсолютный",
                   u"{7,0,3,120,0,0,0,700,0,0,0,0,0,0,0,0,\"Courier New\",1,100}",
                   u"{0,0,0}", layoutWith(u"{1,0}", u"2")),
        recordWith(3, u"ГруппаПоУмолчанию", u"{7,3,0,1,100}", u"{0,0,0}",
                   layoutWith(u"{1,0}", u"2")),
        popupRecord(4, u"КомандыЗаполненияОснованияНовыеДокументы",
                    u"{7,2,60,{-31},400,0,1,0,1,100}"),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 4u);
    if (form.items.size() != 4u) {
        return;
    }
    // Ссылка на элемент стиля: номер -31 раскрывается именем, начертания
    // уточняют элемент стиля, кегль — 150 десятых пункта.
    const v8::form::Item& styled = form.items[0];
    CHECK(styled.hasTitleFont);
    CHECK_EQ(styled.titleFont.styleRef, u"style:NormalTextFont");
    CHECK(styled.titleFont.styleItem);
    CHECK_EQ(styled.titleFont.heightTenths, 150);
    CHECK(styled.titleFont.bold);
    CHECK(styled.titleFont.italic);
    CHECK(styled.titleFont.underline);
    CHECK(styled.titleFont.strikeout);
    CHECK_EQ(styled.shortcut, u"Ctrl+S");
    CHECK_EQ(styled.format, u"ЧДЦ=2");
    CHECK_EQ(styled.currentRowUse, 1);
    // Собственный шрифт: кегль в десятых пункта, семейство — 16-е поле.
    const v8::form::Item& absolute = form.items[1];
    CHECK(absolute.hasTitleFont);
    CHECK(absolute.titleFont.styleRef.empty());
    CHECK_EQ(absolute.titleFont.faceName, u"Courier New");
    CHECK_EQ(absolute.titleFont.heightTenths, 120);
    CHECK(absolute.titleFont.bold);
    CHECK(absolute.shortcut.empty());
    CHECK(absolute.format.empty());
    CHECK_EQ(absolute.currentRowUse, 2);
    // Режим 3 — шрифт не задан; сочетание клавиш {0,0,0} — пустое.
    const v8::form::Item& plain = form.items[2];
    CHECK(!plain.hasTitleFont);
    CHECK(plain.shortcut.empty());
    CHECK_EQ(plain.currentRowUse, 2);
    // Подменю: шрифт заголовка прочитан, ссылка на стиль и подчёркивание видны.
    const v8::form::Item& popup = form.items[3];
    CHECK(popup.hasTitleFont);
    CHECK_EQ(popup.titleFont.styleRef, u"style:NormalTextFont");
    CHECK(popup.titleFont.styleItem);
    CHECK(popup.titleFont.underline);
    CHECK(!popup.titleFont.bold);
}

V8_TEST(form_binary_item_fonts) {
    // `<Font>` элемента из замера 8.3.27 (ADR-0187): у поля ввода — сороковое
    // поле узла расположения `{36,…}`, у кнопки — двадцать второе поле записи,
    // у надписи (вид 12) — пятнадцатое.  Запись `{7,…}` та же, что у шрифта
    // заголовка группы (ADR-0186).
    auto layoutWithFont = [](const std::u16string& font) {
        std::vector<std::u16string> fields(66, u"0");
        fields[0] = u"36";
        fields[1] = u"{3,0}";
        fields[2] = u"10";
        fields[3] = u"2";
        fields[4] = u"2";
        fields[5] = u"2";
        fields[40] = font;
        return joinSlots(fields);
    };
    const std::u16string styleFont = u"{7,2,60,{-31},700,0,0,0,1,100}";
    const std::u16string absoluteFont =
        u"{7,0,3,130,0,0,0,400,0,0,0,0,0,0,0,0,\"Courier New\",1,100}";
    std::vector<std::u16string> buttonFields(23, u"0");
    buttonFields[0] = u"31";
    buttonFields[1] = itemRef(2);
    buttonFields[5] = u"КнопкаШрифт";
    buttonFields[22] = absoluteFont;
    std::vector<std::u16string> decorationFields(16, u"0");
    decorationFields[0] = u"12";
    decorationFields[1] = itemRef(3);
    decorationFields[6] = u"НадписьШрифт";
    decorationFields[15] = styleFont;
    const std::vector<std::u16string> items = {
        fieldItem(1, u"ПолеШрифт", 2, u"", 0, true, {}, {},
                  {layoutWithFont(styleFont)}),
        joinSlots(buttonFields),
        joinSlots(decorationFields),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 3u);
    if (form.items.size() != 3u) {
        return;
    }
    // Поле ввода: ссылка на элемент стиля с уточнением начертаний.
    const v8::form::Item& field = form.items[0];
    CHECK(field.font.defined);
    CHECK(field.font.styleItem);
    CHECK_EQ(field.font.styleRef, u"style:NormalTextFont");
    CHECK(field.font.bold);
    CHECK(field.font.hasFlags);
    // Кнопка: собственный шрифт, кегль в десятых пункта и семейство.
    const v8::form::Item& button = form.items[1];
    CHECK(button.font.defined);
    CHECK(!button.font.styleItem);
    CHECK(button.font.styleRef.empty());
    CHECK_EQ(button.font.faceName, u"Courier New");
    CHECK_EQ(button.font.heightTenths, 130);
    CHECK(!button.font.bold);
    // Надпись: то же место `{7,…}` в пятнадцатом поле записи.
    const v8::form::Item& decoration = form.items[2];
    CHECK(decoration.font.defined);
    CHECK_EQ(decoration.font.styleRef, u"style:NormalTextFont");
    CHECK(decoration.font.bold);
}

V8_TEST(form_binary_style_item_font_reference_is_guid) {
    // Шрифт-элемент стиля конфигурации: `{7,2,0,{0,<GUID>},1,100}` — номер
    // сверху, а сам элемент стиля адресован GUID-ом (замер 8.3.27: так в
    // пятнадцатом поле надписи «Отсканируйте QR-код на печатной форме
    // документа» записан «Увеличенный полужирный шрифт БЭД»).  Имя элемента
    // знает конфигурация, поэтому разбор оставляет ссылку GUID-ом, а
    // раскрывают её `applyStyleNames` и `resolveStyleFonts` (ADR-0232).
    const std::u16string guid = u"e47103bb-bdac-441a-8d0c-97d20066dcee";
    std::vector<std::u16string> fields(16, u"0");
    fields[0] = u"12";
    fields[1] = itemRef(1);
    fields[6] = u"НадписьШрифтБЭД";
    fields[15] = u"{7,2,0,{0," + guid + u"},1,100}";
    const std::vector<std::u16string> items = {joinSlots(fields)};
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    CHECK(form.items[0].font.defined);
    CHECK(form.items[0].font.styleItem);
    CHECK_EQ(form.items[0].font.styleRef, u"style-guid:" + guid);
    CHECK_EQ(form.items[0].font.heightTenths, -1);

    // Шрифт элемента стиля: 11 pt, полужирный.
    v8::form::FontSpec spec;
    spec.defined = true;
    spec.styleItem = true;
    spec.heightTenths = 110;
    spec.bold = true;
    spec.hasFlags = true;

    // Таблица конфигурации хранит и GUID, и имя: ссылка раскрывается до
    // `applyStyleNames` — так шрифт получает форма, открытая из базы.
    v8::form::Form fromDatabase = form;
    v8::form::resolveStyleFonts({{guid, spec}}, &fromDatabase);
    CHECK(fromDatabase.items[0].font.styleRef.empty());
    CHECK_EQ(fromDatabase.items[0].font.heightTenths, 110);
    CHECK(fromDatabase.items[0].font.bold);

    // После `applyStyleNames` в ссылке стоит имя — раскрытие по имени.
    v8::form::applyStyleNames({{guid, u"УвеличенныйПолужирныйШрифтБЭД"}}, &form);
    CHECK_EQ(form.items[0].font.styleRef, u"style:УвеличенныйПолужирныйШрифтБЭД");
    v8::form::resolveStyleFonts({{u"УвеличенныйПолужирныйШрифтБЭД", spec}}, &form);
    CHECK(form.items[0].font.styleRef.empty());
    CHECK_EQ(form.items[0].font.heightTenths, 110);
    CHECK(form.items[0].font.bold);
}

V8_TEST(form_binary_item_fonts_other_kinds) {
    // `<Font>` у остальных видов полей из замера 8.3.27 (ADR-0188).  Код узла
    // расположения вид поля не различает (у надписи и флажка общий код 11),
    // поэтому место шрифта задаётся видом: флажок `{11,…}` — седьмое поле,
    // надпись `{11,…}` — десятое, поле-картинка `{10,…}` — двенадцатое,
    // календарь `{6,…}` — десятое.
    const std::u16string font =
        u"{7,0,3,130,0,0,0,400,0,0,0,0,0,0,0,0,\"Courier New\",1,100}";
    auto layoutWithFont = [&font](std::u16string_view code, std::size_t size,
                                  std::size_t index) {
        std::vector<std::u16string> fields(size, u"0");
        fields[0] = std::u16string(code);
        fields[index] = font;
        return joinSlots(fields);
    };
    const std::vector<std::u16string> items = {
        fieldItem(1, u"ФлажокШрифт", 3, u"", 0, true, {}, {},
                  {layoutWithFont(u"11", 13, 7)}),
        fieldItem(2, u"НадписьШрифт", 1, u"", 0, true, {}, {},
                  {layoutWithFont(u"11", 20, 10)}),
        fieldItem(3, u"КартинкаШрифт", 4, u"", 0, true, {}, {},
                  {layoutWithFont(u"10", 24, 12)}),
        fieldItem(4, u"КалендарьШрифт", 8, u"", 0, true, {}, {},
                  {layoutWithFont(u"6", 24, 10)}),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 4u);
    if (form.items.size() != 4u) {
        return;
    }
    for (const v8::form::Item& item : form.items) {
        CHECK(item.font.defined);
        CHECK(!item.font.styleItem);
        CHECK_EQ(item.font.faceName, u"Courier New");
        CHECK_EQ(item.font.heightTenths, 130);
    }
}

V8_TEST(form_binary_item_font_default_is_not_defined) {
    // Умолчание платформы `{7,3,0,1,100}` — шрифт не задан: элемент
    // наследует шрифт родителя, и признак `defined` не поднимается.
    std::vector<std::u16string> fields(67, u"0");
    fields[0] = u"36";
    fields[1] = u"{3,0}";
    fields[2] = u"10";
    fields[3] = u"2";
    fields[40] = u"{7,3,0,1,100}";
    const std::vector<std::u16string> items = {
        fieldItem(1, u"ПолеБезШрифта", 2, u"", 0, true, {}, {}, {joinSlots(fields)}),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    CHECK(!form.items[0].font.defined);
    CHECK(form.items[0].font.styleRef.empty());
}

V8_TEST(form_binary_defined_type_attribute_becomes_number) {
    // Реквизит формы записан определяемым типом `{"#",guid}`: вида значения в
    // форме нет, его знает конфигурация.  Без уточнения «Получен аванс» и
    // «Остаток / Перерасход» остаются пустыми, а 1С показывает в них «0».
    const std::vector<std::u16string> items = {
        fieldItem(1, u"СуммаПолучено", 2, u"", 0, true, {}, u"{1,{12}}"),
    };
    const std::vector<std::u16string> attributes = {
        u"{9,{12},0," + quoted(u"СуммаПолучено") + u"," + localized(u"Получен аванс")
            + u",{\"Pattern\",{\"#\",48fa9d68-ae46-4d76-988a-88927f7a0ca6}},{0,0}}",
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    CHECK_EQ(form.items[0].attributeId, 12);
    CHECK(form.items[0].valueKind == v8::form::ValueKind::Unknown);
    CHECK_EQ(form.attributes.size(), 1u);
    if (form.attributes.size() != 1u) {
        return;
    }
    CHECK(form.attributes[0].kind == v8::form::ValueKind::Unknown);
    CHECK_EQ(form.attributes[0].typeGuid, u"48fa9d68-ae46-4d76-988a-88927f7a0ca6");

    v8::form::applyAttributeTypeNames(
        [](const std::u16string& guid) {
            return guid == u"48fa9d68-ae46-4d76-988a-88927f7a0ca6"
                       ? std::u16string(u"ОпределяемыйТип.ДенежнаяСуммаЛюбогоЗнака")
                       : std::u16string();
        },
        &form);
    CHECK(form.attributes[0].kind == v8::form::ValueKind::Number);
    CHECK_EQ(form.attributes[0].typeHint,
             u"ОпределяемыйТип.ДенежнаяСуммаЛюбогоЗнака");
    // Поле с тем же номером пути получает вид значения реквизита.
    CHECK(form.items[0].valueKind == v8::form::ValueKind::Number);
}

V8_TEST(form_binary_command_bar_buttons_take_titles_and_pictures_from_commands) {
    // Кнопка командной панели двоичной формы хранит не подпись, а ссылку на
    // команду формы `{12, GUID}`.  Пока ссылка не разрешена, подписи пусты и
    // панель «Провести и закрыть / Записать / Провести» не рисуется вовсе.
    const std::vector<std::u16string> children = {
        commandBarButtonItem(2, u"ФормаПровестиИЗакрыть", 12),
        commandBarButtonItem(3, u"ФормаЗаписать", 13),
        commandBarButtonItem(4, u"ФормаПровести", 14),
        commandBarButtonItem(5, u"Добавить", 83),
    };
    const std::vector<std::u16string> items = {
        groupItem(1, u"ФормаКоманднаяПанель", 9, u"", children),
    };
    const std::vector<std::u16string> commands = {
        commandEntry(12, u"ПровестиИЗакрыть", u"Провести и закрыть"),
        commandEntry(13, u"ЗаписатьДокумент", u"Записать"),
        commandEntry(14, u"ПровестиДокумент", u"Провести"),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, commands));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.commands.size(), 3u);
    CHECK_EQ(form.items.size(), 1u);
    if (form.commands.size() != 3u || form.items.size() != 1u) {
        return;
    }
    CHECK_EQ(form.commands[0].id, 12);
    CHECK_EQ(form.commands[0].standardCommand, u"PostAndClose");
    CHECK_EQ(form.commands[1].standardCommand, u"Write");
    CHECK_EQ(form.commands[2].standardCommand, u"Post");

    const v8::form::Item& bar = form.items[0];
    CHECK_EQ(bar.children.size(), 4u);
    if (bar.children.size() != 4u) {
        return;
    }
    CHECK_EQ(bar.children[0].commandId, 12);
    CHECK_EQ(bar.children[0].title, u"Провести и закрыть");
    CHECK_EQ(bar.children[0].commandName, u"Form.Command.ПровестиИЗакрыть");
    // Представление берётся из записи кнопки, а не из имени команды: у всех
    // кнопок здесь записано 3 (тега `<Representation>` в выгрузке нет), и
    // выгрузка пишет `Picture` только там, где 1С рисует пиктограмму
    // (ADR-0234).  Подпись при этом приходит от команды.
    CHECK(bar.children[0].buttonRepresentation.empty());
    CHECK_EQ(bar.children[1].title, u"Записать");
    CHECK_EQ(bar.children[1].commandName, u"Form.Command.ЗаписатьДокумент");
    CHECK(bar.children[1].buttonRepresentation.empty());
    CHECK(bar.children[2].buttonRepresentation.empty());
    // Стандартная команда таблицы записи в форме не имеет: подпись берётся из
    // имени кнопки, а представление остаётся `Auto` — у клиента 8.3.27
    // «Добавить» на панели табличной части подписана, а не пиктограмма
    // (замер, ADR-0210).
    CHECK_EQ(bar.children[3].title, u"Добавить");
    CHECK(bar.children[3].buttonRepresentation.empty());
}

V8_TEST(form_binary_picture_and_representation) {
    using v8::form::ItemType;

    // Пиктограмма подменю записана узлом
    // `{7,<картинка>,{0},2,<представление>,0,0,<цвет>,<цвет>}`: значение
    // `{-13}` — стандартная пиктограмма платформы, `{0,GUID}` — общая картинка
    // конфигурации, седьмое поле записи картинки — `LoadTransparent`.
    // Представление: 0 — Text, 1 — Picture, 2 — PictureAndText, 3 — тега в
    // выгрузке нет.  Сверено с выгрузкой той же формы авансового отчёта:
    // «Печать» — без тега, «Создать на основании» — `Picture` (ADR-0207).
    const std::u16string printPicture =
        u"{7,{4,1,{-13},\"\",-1,-1,1,0,\"\"},{0},2,3,0,0,{3,4,{0}},{3,4,{0}}}";
    const std::u16string pictureGuid = std::u16string(kItemGuid);
    const std::u16string textPicture =
        u"{7,{4,1,{0," + pictureGuid + u"},\"\",-1,-1,0,0,\"\"},{0},2,1,0,0,"
        u"{3,4,{0}},{3,4,{0}}}";
    const std::vector<std::u16string> items = {
        groupItem(1, u"ПодменюПечать", 1, u"Печать", {printPicture}),
        groupItem(2, u"ПодменюСоздатьНаОсновании", 1, u"Создать на основании",
                  {textPicture}),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK_EQ(form.items.size(), std::size_t{2});
    if (form.items.size() != 2) {
        return;
    }
    CHECK_EQ(form.items[0].picture, u"StdPicture.Print");
    CHECK(form.items[0].buttonRepresentation.empty());
    CHECK(form.items[0].pictureTransparent);

    CHECK_EQ(form.items[1].picture, u"CommonPicture." + pictureGuid);
    CHECK_EQ(form.items[1].buttonRepresentation, u"Picture");
    CHECK(!form.items[1].pictureTransparent);

    // Имя общей картинки знает конфигурация: после подстановки пиктограмма
    // выбирается по имени, а не по GUID.
    v8::form::applyPictureNames({{pictureGuid, u"ЗаполнитьФорму"}}, &form);
    CHECK_EQ(form.items[1].picture, u"CommonPicture.ЗаполнитьФорму");
}

V8_TEST(form_xml_parses_font) {
    // Шрифт поля: ссылка на элемент стиля (`kind="StyleItem"` — начертаний в
    // форме нет, их знает выгрузка элементов стиля) либо собственный шрифт с
    // семейством, кеглем в десятых пункта и начертаниями (ADR-0135).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <InputField name="Описание" id="1">
            <DataPath>Объект.Товары.Описание</DataPath>
            <Font ref="style:СодержаниеУслугиШрифт" kind="StyleItem"/>
        </InputField>
        <InputField name="Курс" id="2">
            <Font faceName="Arial" height="12" bold="true" italic="false"/>
        </InputField>
        <InputField name="Обычное" id="3"/>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK_EQ(form.items.size(), std::size_t{3});
    if (form.items.size() != 3) {
        return;
    }
    CHECK(form.items[0].font.defined);
    CHECK_EQ(form.items[0].font.styleRef, u"style:СодержаниеУслугиШрифт");
    CHECK(form.items[0].font.styleItem);
    CHECK(!form.items[0].font.hasFlags);

    CHECK(form.items[1].font.defined);
    CHECK_EQ(form.items[1].font.faceName, u"Arial");
    CHECK_EQ(form.items[1].font.heightTenths, 120);
    CHECK(form.items[1].font.hasFlags);
    CHECK(form.items[1].font.bold);
    CHECK(!form.items[1].font.italic);

    CHECK(!form.items[2].font.defined);
}

V8_TEST(form_style_item_font_and_resolution) {
    // Элемент стиля «Заголовки строк шрифт» — курсив на основе стандартного
    // шрифта платформы.  Форма хранит только имя элемента стиля, поэтому
    // начертания и кегль приходят из выгрузки `StyleItems/<Имя>.xml`.
    const std::u16string fontXml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<MetaDataObject xmlns="http://v8.1c.ru/8.3/MDClasses"
                xmlns:v8="http://v8.1c.ru/8.1/data/core"
                xmlns:v8ui="http://v8.1c.ru/8.1/data/ui"
                xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
    <StyleItem uuid="07227517-0cc8-4b02-8ce9-2982dee23040">
        <Properties>
            <Name>ЗаголовкиСтрокШрифт</Name>
            <Type>Font</Type>
            <Value xsi:type="v8ui:Font" ref="style:NormalTextFont" bold="false"
                   italic="true" underline="false" strikeout="false" kind="StyleItem"/>
        </Properties>
    </StyleItem>
</MetaDataObject>)";
    std::u16string name;
    v8::form::FontSpec font;
    CHECK(v8::form::parseStyleItemFontXml(fontXml, &name, &font));
    CHECK_EQ(name, u"ЗаголовкиСтрокШрифт");
    CHECK_EQ(font.styleRef, u"style:NormalTextFont");
    CHECK(font.italic);
    CHECK(!font.bold);
    CHECK(font.hasFlags);

    // Цвет — тот же элемент стиля, но не шрифт: шрифтом он не читается.
    const std::u16string colorXml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<MetaDataObject xmlns="http://v8.1c.ru/8.3/MDClasses"
                xmlns:v8ui="http://v8.1c.ru/8.1/data/ui"
                xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
    <StyleItem uuid="dbd881be-7dad-4886-a832-3516f76487e2">
        <Properties>
            <Name>БазовыйЦветФона</Name>
            <Type>Color</Type>
            <Value xsi:type="v8ui:Color">#F5F5F5</Value>
        </Properties>
    </StyleItem>
</MetaDataObject>)";
    std::u16string colorName;
    v8::form::FontSpec ignored;
    CHECK(!v8::form::parseStyleItemFontXml(colorXml, &colorName, &ignored));

    // Ссылка формы раскрывается по цепочке: элемент стиля → стандартный шрифт
    // платформы (в выгрузке его нет) — остаются начертания элемента стиля.
    v8::form::Form form;
    v8::form::Item field;
    field.type = v8::form::ItemType::Field;
    field.name = u"ОплатаПоставщикамНадписьКурс";
    field.font.defined = true;
    field.font.styleRef = u"style:ЗаголовкиСтрокШрифт";
    form.items.push_back(field);
    v8::form::resolveStyleFonts({{u"ЗаголовкиСтрокШрифт", font}}, &form);
    CHECK(form.items[0].font.italic);
    CHECK(!form.items[0].font.bold);
    CHECK(form.items[0].font.styleRef.empty());
    CHECK_EQ(form.items[0].font.heightTenths, -1);
}

V8_TEST(form_style_item_font_height_is_in_points) {
    // Элемент стиля «Увеличенный полужирный шрифт БЭД»: в выгрузке
    // `height="11"` (пункты), в двоичной записи тот же шрифт — 110 десятых.
    // Разбор выгрузки приводил 11 к десятым напрямую, и надпись рисовалась в
    // 1.1 pt (ADR-0232).
    const std::u16string fontXml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<MetaDataObject xmlns="http://v8.1c.ru/8.3/MDClasses"
                xmlns:v8ui="http://v8.1c.ru/8.1/data/ui"
                xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
    <StyleItem uuid="e47103bb-bdac-441a-8d0c-97d20066dcee">
        <Properties>
            <Name>УвеличенныйПолужирныйШрифтБЭД</Name>
            <Type>Font</Type>
            <Value xsi:type="v8ui:Font" ref="style:LargeTextFont" height="11" bold="true"
                   italic="false" underline="false" strikeout="false" kind="StyleItem"/>
        </Properties>
    </StyleItem>
</MetaDataObject>)";
    std::u16string name;
    v8::form::FontSpec font;
    CHECK(v8::form::parseStyleItemFontXml(fontXml, &name, &font));
    CHECK_EQ(name, u"УвеличенныйПолужирныйШрифтБЭД");
    CHECK_EQ(font.styleRef, u"style:LargeTextFont");
    CHECK_EQ(font.heightTenths, 110);
    CHECK(font.bold);
}

V8_TEST(form_binary_button_representation_default_and_location) {
    // Свойства кнопки командной панели лежат сразу после ссылки на команду:
    // `.10` — отображение (0 подпись, 1 пиктограмма, 2 пиктограмма с
    // подписью, 3 не задано), `.11` — кнопка по умолчанию, `.49` — положение
    // в панели (1 — только в «Еще», 3 — и в панели, и в «Еще»).  Сверено с
    // Form.xml формы «АвансовыйОтчет» (ADR-0137).
    std::vector<std::u16string> fields(52, u"0");
    fields[0] = u"31";
    fields[1] = itemRef(305);
    fields[5] = u"ФормаПровестиИЗакрыть";
    fields[6] = localized(u"");
    fields[7] = u"1";
    fields[8] = u"{12," + std::u16string(kItemGuid) + u"}";
    fields[10] = u"0";
    fields[11] = u"1";
    const std::u16string defaultButton = joinSlots(fields);

    std::vector<std::u16string> pictureFields = fields;
    pictureFields[5] = u"ФормаЗаписать";
    pictureFields[8] = u"{13," + std::u16string(kItemGuid) + u"}";
    pictureFields[10] = u"1";
    pictureFields[11] = u"0";
    const std::u16string pictureButton = joinSlots(pictureFields);

    std::vector<std::u16string> hiddenFields = fields;
    hiddenFields[5] = u"ФормаПроверитьКонтрагентов";
    hiddenFields[8] = u"{2," + std::u16string(kItemGuid) + u"}";
    hiddenFields[10] = u"3";
    hiddenFields[11] = u"0";
    hiddenFields[49] = u"1";
    const std::u16string hiddenButton = joinSlots(hiddenFields);

    const std::vector<std::u16string> items = {
        groupItem(1, u"ФормаКоманднаяПанель", 9, u"",
                  {defaultButton, pictureButton, hiddenButton}),
    };
    const std::vector<std::u16string> commands = {
        commandEntry(12, u"ПровестиИЗакрыть", u"Провести и закрыть"),
        commandEntry(13, u"ЗаписатьДокумент", u"Записать"),
        commandEntry(2, u"ПроверитьКонтрагентов", u"Проверить контрагентов"),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, commands));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    const std::vector<v8::form::Item>& buttons = form.items[0].children;
    CHECK_EQ(buttons.size(), 3u);
    if (buttons.size() != 3u) {
        return;
    }
    CHECK_EQ(buttons[0].title, u"Провести и закрыть");
    CHECK_EQ(buttons[0].buttonRepresentation, u"Text");
    CHECK(buttons[0].defaultButton);
    CHECK(buttons[0].locationInCommandBar.empty());
    CHECK_EQ(buttons[1].title, u"Записать");
    CHECK_EQ(buttons[1].buttonRepresentation, u"Picture");
    CHECK(!buttons[1].defaultButton);
    CHECK_EQ(buttons[2].title, u"Проверить контрагентов");
    // Отображение не задано: представление выводится из вида команды.
    CHECK(buttons[2].buttonRepresentation.empty());
    CHECK(!buttons[2].defaultButton);
    CHECK_EQ(buttons[2].locationInCommandBar, u"InAdditionalSubmenu");
}

V8_TEST(form_binary_label_hyperlink_from_layout) {
    // `<Hiperlink>true</Hiperlink>` поля-надписи лежит седьмым полем записи
    // макета {11,…}: «Состояние ЭДО» и «Основание» — ссылки, «Строка
    // исправление» — обычная надпись (ADR-0137).
    const auto labelLayout = [](int hyperlink) {
        std::vector<std::u16string> fields(20, u"0");
        fields[0] = u"11";
        fields[7] = number(hyperlink);
        fields[8] = u"{3,4,{0}}";
        fields[9] = u"{3,4,{0}}";
        return joinSlots(fields);
    };
    const std::vector<std::u16string> items = {
        fieldItem(1, u"ДекорацияСостояниеЭДО", 1, u"Состояние ЭДО", 0, true, {}, u"{1,{12}}",
                  {labelLayout(1)}),
        fieldItem(2, u"СтрокаИсправление", 1, u"", 0, true, {}, u"{1,{13}}",
                  {labelLayout(0)}),
    };
    const std::vector<std::u16string> attributes = {
        attributeEntry(12, u"СостояниеЭДО", u"Состояние ЭДО"),
        attributeEntry(13, u"СтрокаИсправление", u"Строка исправление"),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    CHECK_EQ(v8::form::fieldKindTitle(form.items[0].fieldKind), u"Надпись");
    CHECK(form.items[0].hyperlink);
    CHECK(!form.items[1].hyperlink);
}

V8_TEST(form_binary_decoration_hyperlink_from_events_record) {
    // `<Hyperlink>true</Hyperlink>` декорации — второй элемент записи `{5,…}`
    // в двенадцатом поле после имени (ADR-0233): у «Состояние ЭДО» и
    // «Отгрузка клиенту запрещена» там 1, у обычных надписей — 0.  Прежний
    // разбор брал пятое поле, а это высота: надпись с `<Height>1</Height>` без
    // ссылки («Отступ реквизиты банка») рисовалась синей ссылкой.
    const auto decoration = [](int id, std::u16string_view name, int height,
                               std::u16string_view events) {
        std::vector<std::u16string> fields(36, u"0");
        fields[0] = u"12";
        fields[1] = itemRef(id);
        fields[6] = std::u16string(name);
        fields[7] = localized(u"Надпись");
        fields[8] = localized(u"");
        fields[9] = u"1";
        fields[11] = number(height);
        fields[18] = std::u16string(events);
        fields[21] = u"1";
        return joinSlots(fields);
    };
    const std::u16string links = u"{5,1,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},{7,3,0,1,100}}";
    const std::u16string plain = u"{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},{7,3,0,1,100}}";
    const std::vector<std::u16string> items = {
        decoration(1, u"СсылкаСВысотой", 1, links),
        decoration(2, u"ОбычнаяСВысотой", 1, plain),
        decoration(3, u"ОбычнаяБезВысоты", 0, plain),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{3});
    if (form.items.size() != 3) {
        return;
    }
    CHECK(form.items[0].hyperlink);
    CHECK_EQ(form.items[0].heightUnits, 1);
    CHECK(!form.items[1].hyperlink);
    CHECK_EQ(form.items[1].heightUnits, 1);
    CHECK(!form.items[2].hyperlink);
}

V8_TEST(form_binary_platform_font_with_flags) {
    // Шрифт платформы с начертаниями: `{7,1,60,{-3},700,0,0,0,1,100}` —
    // выгрузка пишет `<Font ref="sys:DefaultGUIFont" bold="true" …
    // kind="WindowsFont"/>` (надпись «Надпись расхождения» формы
    // «АктОРасхожденияхПослеОтгрузки»).  В режиме 1 ссылка стоит там же, где
    // в режиме 2, поэтому начертания читаются с того же места: прежде разбор
    // пропускал режим и жирность из базы терялась (ADR-0233).
    std::vector<std::u16string> fields(36, u"0");
    fields[0] = u"12";
    fields[1] = itemRef(1);
    fields[6] = u"НадписьРасхождения";
    fields[7] = localized(u"Надпись расхождения");
    fields[8] = localized(u"");
    fields[9] = u"1";
    fields[15] = u"{7,1,60,{-3},700,0,0,0,1,100}";
    fields[18] = u"{5,0,0,3,0,{0,1,0},{3,4,{0}},{3,4,{0}},{7,3,0,1,100}}";
    fields[21] = u"1";
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, {joinSlots(fields)}), u"",
                    listSection(4, {}), listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{1});
    if (form.items.empty()) {
        return;
    }
    const v8::form::Item& label = form.items[0];
    CHECK(label.font.defined);
    CHECK_EQ(label.font.styleRef, u"sys:DefaultGUIFont");
    CHECK(!label.font.styleItem);
    CHECK(label.font.hasFlags);
    CHECK(label.font.bold);
    CHECK(!label.font.italic);
}

V8_TEST(form_binary_field_title_font_platform) {
    // `<TitleFont ref="sys:DefaultGUIFont" height="9" bold="true"/>` поля ввода
    // «Сумма оплаты» формы «Оплата бонусными баллами»: тридцать второе поле
    // записи — `{7,1,62,{0},90,700,0,0,0,1,100}` (ADR-0233).  Там же лежит
    // ссылка режима 1 без кода `-3`, поэтому вид `sys:` определяется режимом,
    // а не номером в списке.
    std::vector<std::u16string> fields(44, u"0");
    fields[0] = u"37";
    fields[1] = itemRef(1);
    fields[5] = u"2";
    fields[6] = u"СуммаОплаты";
    fields[7] = u"3";
    fields[9] = localized(u"Сумма оплаты");
    fields[32] = u"{7,1,62,{0},90,700,0,0,0,1,100}";
    std::vector<std::u16string> layout(66, u"0");
    layout[0] = u"36";
    layout[1] = u"{3,0}";
    layout[40] = u"{7,1,62,{0},200,700,0,0,0,1,100}";
    // Запись узла расположения — ребёнок элемента, как в двоичной форме.
    fields.push_back(joinSlots(layout));
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, {joinSlots(fields)}), u"",
                    listSection(4, {}), listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{1});
    if (form.items.empty()) {
        return;
    }
    const v8::form::Item& field = form.items[0];
    CHECK(field.hasTitleFont);
    CHECK_EQ(field.titleFont.styleRef, u"sys:DefaultGUIFont");
    CHECK_EQ(field.titleFont.heightTenths, 90);
    CHECK(field.titleFont.bold);
    CHECK(field.font.defined);
    CHECK_EQ(field.font.styleRef, u"sys:DefaultGUIFont");
    CHECK_EQ(field.font.heightTenths, 200);
}

V8_TEST(form_binary_group_title_data_path) {
    // `<TitleDataPath>` группы — пятое поле узла расположения `{29,…}`:
    // `{1,{59}}`, где 59 — номер реквизита формы.  Заголовок свёрнутой группы
    // «СтраницаБанк» формы «Банковские счета контрагентов» берётся из
    // реквизита «ЗаголовокСтраницаБанк»: без чтения этого поля группа
    // подписывалась именем, и раскладка расходилась на 65 px (ADR-0233).
    const auto layoutWithTitle = [](std::u16string_view titlePath) {
        std::vector<std::u16string> fields(29, u"0");
        fields[0] = u"29";
        fields[1] = u"0";
        fields[5] = std::u16string(titlePath);
        return joinSlots(fields);
    };
    const auto pageLayoutWithTitle = [](std::u16string_view titlePath) {
        std::vector<std::u16string> fields(18, u"0");
        fields[0] = u"18";
        fields[4] = std::u16string(titlePath);
        fields[6] = u"1";
        return joinSlots(fields);
    };
    const std::vector<std::u16string> items = {
        groupItem(1, u"СтраницаБанк", 5, u"", {}, layoutWithTitle(u"{1,{59}}")),
        groupItem(2, u"БезПути", 5, u"", {}, layoutWithTitle(u"{0}")),
        groupItem(3, u"СтраницаЗакупки", 4, u"", {}, pageLayoutWithTitle(u"{1,{60}}")),
    };
    const std::vector<std::u16string> attributes = {
        attributeEntry(59, u"ЗаголовокСтраницаБанк", u"Заголовок страница банк"),
        attributeEntry(60, u"ЧислоДокументовЗакупки", u"Число документов закупки"),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{3});
    if (form.items.size() != 3) {
        return;
    }
    CHECK_EQ(form.items[0].titleDataPath, u"ЗаголовокСтраницаБанк");
    CHECK(form.items[1].titleDataPath.empty());
    // У страницы путь заголовка — четвёртое поле блока {18,…}, а не пятое.
    CHECK_EQ(form.items[2].titleDataPath, u"ЧислоДокументовЗакупки");
}

V8_TEST(form_binary_page_pages_and_button_group_blocks) {
    // Замер 8.3.27 (ADR-0189): свойства контейнеров лежат в одном месте записи
    // (доступность — 10, «только чтение» — 11, размеры — 12 и 13, растяжение —
    // 14 и 15, цвет и шрифт заголовка — 16 и 17, сочетание клавиш — 18), а
    // видимость, представление подсказки и положение в родителе — после детей:
    // видимость — `22 + 2·N`, положение — третье и второе с конца.  Блок поля
    // 20 у каждого вида свой: у страницы `{18,…}`, у группы страниц `{4,…}`,
    // у группы кнопок `{2,…}`.
    auto container = [](int id, std::u16string_view name, int kind, const std::u16string& block,
                        const std::vector<std::u16string>& children, int visible) {
        std::vector<std::u16string> fields(22, u"0");
        fields[0] = u"22";
        fields[1] = itemRef(id);
        fields[5] = number(kind);
        fields[6] = std::u16string(name);
        fields[7] = localized(u"Заголовок");
        fields[8] = localized(u"");
        fields[10] = u"1";            // Enabled
        fields[11] = u"1";            // ReadOnly
        fields[12] = u"17";           // Width
        fields[13] = u"23";           // Height
        fields[14] = u"1";            // HorizontalStretch
        fields[15] = u"1";            // VerticalStretch
        fields[16] = u"{3,2,{44}}";   // TitleTextColor: web:FireBrick
        fields[17] = u"{7,3,0,1,100}";  // шрифт заголовка не задан
        fields[18] = u"{0,0,0}";        // сочетания клавиш нет
        fields[19] = u"1";
        fields[20] = block;
        fields[21] = number(static_cast<int>(children.size()));
        for (const std::u16string& child : children) {
            // Пара «UUID класса, элемент»: у страниц класс cd5394d0, для чтения
            // свойств достаточно любого GUID — берём UUID полей.
            fields.push_back(std::u16string(kItemGuid));
            fields.push_back(child);
        }
        fields.push_back(number(visible));  // видимость: 22 + 2·N
        fields.push_back(u"0");             // представление подсказки
        fields.push_back(u"1");
        fields.push_back(localized(u""));   // подсказка
        fields.push_back(u"0");
        fields.push_back(u"3");             // положение по горизонтали
        fields.push_back(u"3");             // положение по вертикали
        fields.push_back(u"0");
        return joinSlots(fields);
    };
    // Блок страницы `{18,…}` из двадцати полей: ориентация — 2, 16 и 17,
    // показ заголовка — 6, фон — 9.
    auto pageBlock = [](int mode) {
        std::vector<std::u16string> fields(20, u"0");
        fields[0] = u"18";
        fields[2] = mode == 0 ? u"0" : u"1";
        fields[6] = u"0";                      // ShowTitle=false
        fields[9] = u"{3,2,{44}}";             // BackColor: web:FireBrick
        fields[16] = number(mode);
        fields[17] = number(mode);
        return joinSlots(fields);
    };
    const std::u16string titleFont = u"{7,0,3,120,0,0,0,700,0,0,0,0,0,0,0,0,\"Courier New\",1,100}";
    // Соберём страницу и группу страниц: у страницы собственный шрифт заголовка
    // (17) и сочетание клавиш (18).
    std::vector<std::u16string> page = {
        u"22", itemRef(1), u"0", u"0", u"0", u"4", u"Страница1", localized(u"Страница 1"),
        localized(u""), u"0", u"1", u"1", u"17", u"23", u"1", u"1", u"{3,2,{44}}",
        titleFont, u"{0,83,8}", u"1", pageBlock(1), u"0",
        u"1", u"0", u"1", localized(u""), u"0", u"3", u"3", u"0"};
    // Группа страниц: блок `{4, 2, {0,1,0}, 2, 0, 2}` — закладки снизу.
    const std::u16string pagesBlock = u"{4,2,{0,1,0},2,0,2}";
    const std::vector<std::u16string> items = {
        (container(2, u"Страницы1", 3, pagesBlock, {joinSlots(page)}, 0)),
        (container(3, u"ГруппаКнопок", 6, u"{2,{0},2,2}", {}, 1)),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    // Группа страниц: представление из блока {4,…} и видимость после детей.
    const v8::form::Item& pages = form.items[0];
    CHECK_EQ(pages.groupKind, 3);
    CHECK_EQ(pages.pagesRepresentation, 2);
    CHECK(pages.pagesAsTabs);
    CHECK(!pages.visible);
    CHECK(pages.enabled);
    CHECK_EQ(form.items[0].children.size(), 1u);
    if (form.items[0].children.size() != 1u) {
        return;
    }
    // Страница: ориентация из трёх полей блока, показ заголовка и фон.
    const v8::form::Item& pageItem = form.items[0].children[0];
    CHECK_EQ(pageItem.groupKind, 4);
    CHECK_EQ(pageItem.orientation, 1);
    CHECK_EQ(pageItem.pageMode, 1);
    CHECK(!pageItem.showTitle);
    CHECK_EQ(pageItem.backColor, u"web:FireBrick");
    CHECK_EQ(pageItem.textColor, u"web:FireBrick");
    CHECK(pageItem.readOnly);
    CHECK_EQ(pageItem.widthUnits, 17);
    CHECK_EQ(pageItem.heightUnits, 23);
    CHECK(pageItem.horizontalStretch);
    CHECK(pageItem.verticalStretch);
    CHECK(pageItem.visible);
    CHECK(pageItem.hasTitleFont);
    CHECK_EQ(pageItem.titleFont.faceName, u"Courier New");
    CHECK_EQ(pageItem.titleFont.heightTenths, 120);
    CHECK(pageItem.titleFont.bold);
    CHECK_EQ(pageItem.shortcut, u"Ctrl+S");
    // Группа кнопок: отображение из блока {2,…}.
    const v8::form::Item& buttons = form.items[1];
    CHECK_EQ(buttons.groupKind, 6);
    CHECK_EQ(buttons.buttonGroupRepresentation, 2);
}

V8_TEST(form_binary_button_group_command_source) {
    // Замер 8.3.27 (ADR-0190): первое поле блока `{2,…}` группы кнопок —
    // ссылка «источник команд»: `{0}` — свойство не задано,
    // `{0, <GUID коллекции элементов>}` — команды формы,
    // `{0, <GUID глобальных команд>}` — глобальные команды командной панели,
    // `{<номер>, <GUID коллекции элементов>}` — команды элемента формы с этим
    // номером.  Номер заменяется именем по записи формы.
    const std::u16string globalGuid = u"2ef6d6fa-847a-485e-8684-d37a3ab5efb8";
    auto container = [](int id, std::u16string_view name, int kind,
                        const std::u16string& block) {
        std::vector<std::u16string> fields(22, u"0");
        fields[0] = u"22";
        fields[1] = itemRef(id);
        fields[5] = number(kind);
        fields[6] = std::u16string(name);
        fields[7] = localized(u"Заголовок");
        fields[8] = localized(u"");
        fields[10] = u"1";
        fields[20] = block;
        fields[21] = u"0";
        fields.push_back(u"1");   // видимость
        fields.push_back(u"0");   // представление подсказки
        fields.push_back(u"1");
        fields.push_back(localized(u""));
        fields.push_back(u"0");
        fields.push_back(u"3");
        fields.push_back(u"3");
        fields.push_back(u"0");
        return joinSlots(fields);
    };
    const std::vector<std::u16string> items = {
        container(1, u"Таблица1", 5, u"{0,0,0}"),
        container(2, u"БезИсточника", 6, u"{2,{0},2,0}"),
        container(3, u"ИсточникФорма", 6,
                  u"{2,{0," + std::u16string(kFormGuid) + u"},2,0}"),
        container(4, u"ИсточникГлобальные", 6, u"{2,{0," + globalGuid + u"},2,0}"),
        container(5, u"ИсточникЭлемента", 6,
                  u"{2,{1," + std::u16string(kFormGuid) + u"},2,0}"),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 5u);
    if (form.items.size() != 5u) {
        return;
    }
    // Номер элемента из ссылки `{номер, GUID}`: он же ключ источника команд.
    CHECK_EQ(form.items[0].binaryId, 1);
    CHECK_EQ(form.items[1].binaryId, 2);
    // Свойство не задано: `{0}`.
    CHECK(form.items[1].commandSource.empty());
    CHECK_EQ(form.items[1].commandSourceItemId, -1);
    // Команды формы.
    CHECK_EQ(form.items[2].commandSource, u"Form");
    CHECK_EQ(form.items[2].commandSourceItemId, -1);
    // Глобальные команды командной панели.
    CHECK_EQ(form.items[3].commandSource, u"FormCommandPanelGlobalCommands");
    // Команды элемента: номер 1 — «Таблица1».
    CHECK_EQ(form.items[4].commandSource, u"Item.Таблица1");
    CHECK_EQ(form.items[4].commandSourceItemId, 1);
}

V8_TEST(form_xml_button_group_command_source) {
    // `<CommandSource>` Form.xml: те же три слова, что у двоичной записи
    // (замер ADR-0190); у командной панели формы — `Form`.
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform">
    <AutoCommandBar name="ФормаКоманднаяПанель" id="-1">
        <ChildItems>
            <ButtonGroup name="Панель" id="7">
                <CommandSource>Form</CommandSource>
            </ButtonGroup>
            <ButtonGroup name="Глобальные" id="8">
                <CommandSource>FormCommandPanelGlobalCommands</CommandSource>
            </ButtonGroup>
            <ButtonGroup name="Элемент" id="9">
                <CommandSource>Item.Список</CommandSource>
            </ButtonGroup>
            <ButtonGroup name="БезИсточника" id="10"/>
        </ChildItems>
    </AutoCommandBar>
    <ChildItems/>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    const v8::form::Item& bar = form.items[0];
    // У самой командной панели источника команд нет — он у вложенных групп.
    CHECK(bar.commandSource.empty());
    CHECK_EQ(bar.children.size(), 4u);
    if (bar.children.size() != 4u) {
        return;
    }
    CHECK_EQ(bar.children[0].commandSource, u"Form");
    CHECK_EQ(bar.children[1].commandSource, u"FormCommandPanelGlobalCommands");
    CHECK_EQ(bar.children[2].commandSource, u"Item.Список");
    CHECK(bar.children[3].commandSource.empty());
}

V8_TEST(form_xml_writes_button_group_command_source) {
    // Обратная запись `<CommandSource>` в выгрузке: тег ставится после
    // заголовка/показа заголовка, пустое значение снимает тег (ADR-0190).
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "v8_form_writer_command_source_test.xml";
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\"\n"
        "      xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <AutoCommandBar name=\"ФормаКоманднаяПанель\" id=\"-1\">\n"
        "    <ChildItems>\n"
        "      <ButtonGroup name=\"Группа1\" id=\"5\">\n"
        "        <Title><v8:item><v8:lang>ru</v8:lang><v8:content>Группа</v8:content>"
        "</v8:item></Title>\n"
        "      </ButtonGroup>\n"
        "    </ChildItems>\n"
        "  </AutoCommandBar>\n"
        "  <ChildItems/>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }
    v8::form::FormItemEdit edit;
    edit.id = u"5";
    edit.updateCommandSource = true;
    edit.commandSource = u"FormCommandPanelGlobalCommands";
    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    CHECK(result.ok);
    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        CHECK(saved.find("<CommandSource>FormCommandPanelGlobalCommands</CommandSource>") !=
              std::string::npos);
    }
    // Пустое значение снимает тег.
    edit.commandSource.clear();
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        CHECK(saved.find("<CommandSource>") == std::string::npos);
    }
    std::filesystem::remove(path);
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path())) {
        if (entry.path().filename().string().find(
                "v8_form_writer_command_source_test.xml.bak-") == 0) {
            std::filesystem::remove(entry.path());
        }
    }
}


/// Запись набора обработчиков двоичной формы (замер ADR-0191):
/// `{n,(GUID,"процедура")×n,1,0,(GUID,0,1)×n}`.
std::u16string eventRecord(
    const std::vector<std::pair<std::u16string, std::u16string>>& events) {
    std::u16string head = u"{";
    head += number(static_cast<int>(events.size()));
    for (const auto& entry : events) {
        head += u",";
        head += entry.first;
        head += u",";
        head += ::quoted(entry.second);
    }
    head += u",1,0";
    for (const auto& entry : events) {
        head += u",";
        head += entry.first;
        head += u",0,1";
    }
    head += u"}";
    return head;
}

V8_TEST(form_binary_item_events) {
    // Обработчики событий двоичной формы: у поля ввода набор `OnChange` лежит
    // в узле элемента, а выбор и очистка — в узле расположения.  Разбор ищет
    // записи по форме, а не по номеру поля, поэтому обе находятся (ADR-0191).
    const std::u16string changeRecord = eventRecord({
        {u"fe115cc8-9e33-4684-a166-bd5136fe7a9f", u"СтатусПриИзменении"},
    });
    const std::u16string layoutRecord = [&changeRecord] {
        std::vector<std::u16string> slots(66, u"0");
        slots[0] = u"36";
        slots[1] = u"{3,0}";
        slots[36] = eventRecord({
            {u"1960479b-4d89-4eba-8b39-0aa802020558", u"ОрганизацияНачалоВыбора"},
            {u"b50dc41b-c15a-4ebe-a17f-d01e51c47de6", u"ОрганизацияОчистка"},
        });
        return joinSlots(slots);
    }();
    const std::vector<std::u16string> items = {
        fieldItem(1, u"Статус", 2, u"Статус", 1, true, {}, {},
                  {layoutRecord, changeRecord}),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    const v8::form::Item& field = form.items[0];
    CHECK_EQ(field.events.size(), 3u);
    if (field.events.size() != 3u) {
        return;
    }
    CHECK_EQ(field.events[0].name, u"OnChange");
    CHECK_EQ(field.events[0].handler, u"СтатусПриИзменении");
    CHECK_EQ(field.events[1].name, u"StartChoice");
    CHECK_EQ(field.events[1].handler, u"ОрганизацияНачалоВыбора");
    CHECK_EQ(field.events[2].name, u"Clearing");
    CHECK_EQ(field.events[2].handler, u"ОрганизацияОчистка");
}

V8_TEST(form_binary_item_events_unknown_guid_is_kept) {
    // Неизмеренный GUID не теряется: имя события остаётся `Event.<guid>`,
    // иначе обработчик исчез бы из просмотра молча.
    const std::string guid = "11111111-2222-3333-4444-555555555555";
    const std::u16string record = eventRecord({
        {v8::base::fromUtf8(guid), u"НеизвестныйОбработчик"},
    });
    const std::vector<std::u16string> items = {
        fieldItem(1, u"Поле", 2, u"", 1, true, {}, {}, {record}),
    };
    const std::u16string text =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK_EQ(form.items.size(), 1u);
    if (form.items.size() != 1u) {
        return;
    }
    CHECK_EQ(form.items[0].events.size(), 1u);
    if (form.items[0].events.size() != 1u) {
        return;
    }
    CHECK_EQ(form.items[0].events[0].name, v8::base::fromUtf8("Event." + guid));
    CHECK_EQ(form.items[0].events[0].handler, u"НеизвестныйОбработчик");
}

V8_TEST(form_binary_form_events_and_write_aliases) {
    // События самой формы лежат в записи заголовка; у форм документов
    // `BeforeWriteAtServer` пишется GUID-ом 8f42e083…, у остальных — bf0ac0e1…
    // Оба варианта обязаны читаться одним именем (замер ADR-0191).
    const std::u16string formEvents = eventRecord({
        {u"9f2e5ddb-3492-4f5d-8f0d-416b8d1d5c5b", u"ПриСозданииНаСервере"},
        {u"8f42e083-be92-4102-b1f0-fa58452c1a63", u"ПередЗаписьюНаСервере"},
        {u"9cc34712-da5f-4faa-a653-343d2085fbe8", u"ПередЗаписью"},
    });
    std::u16string header = formHeader(u"", true, 1,
                                      {fieldItem(1, u"Поле", 2, u"", 1, true)});
    // Запись набора — последнее поле заголовка.
    header.pop_back();
    header += u"," + formEvents + u"}";
    const std::u16string text =
        formPayload(4, header, u"", listSection(4, {}), listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(bomBytes(text), &form, &error));
    CHECK_EQ(form.events.size(), 3u);
    if (form.events.size() != 3u) {
        return;
    }
    CHECK_EQ(form.events[0].name, u"OnCreateAtServer");
    CHECK_EQ(form.events[1].name, u"BeforeWriteAtServer");
    CHECK_EQ(form.events[2].name, u"BeforeWrite");
}

V8_TEST(form_event_guid_table) {
    // Таблица замера: имя события узнаётся по GUID-у, GUID — по виду элемента
    // и имени.  События записи объекта у форм документов отличаются.
    CHECK_EQ(v8::metadata::formEventName(u"fe115cc8-9e33-4684-a166-bd5136fe7a9f"),
             u"OnChange");
    CHECK_EQ(v8::metadata::formEventName(u"509eca20-d6e4-4fef-a0f8-3a6b44c64178"),
             u"URLProcessing");
    CHECK_EQ(v8::metadata::formEventName(u"8f42e083-be92-4102-b1f0-fa58452c1a63"),
             u"BeforeWriteAtServer");
    CHECK_EQ(v8::metadata::formEventName(u"bf0ac0e1-bcbb-4dfe-8fc4-0b1923b461a6"),
             u"BeforeWriteAtServer");
    CHECK_EQ(v8::metadata::formEventName(u"e6e68c5f-dc83-43c1-b6ca-438be00b77c1"),
             u"MultipleValueOpening");
    CHECK(v8::metadata::formEventName(u"00000000-0000-0000-0000-000000000000").empty());
    CHECK_EQ(v8::metadata::formEventGuid(u"InputField", u"OnChange"),
             u"fe115cc8-9e33-4684-a166-bd5136fe7a9f");
    CHECK_EQ(v8::metadata::formEventGuid(u"Table", u"ValueChoice"),
             u"0d8cf5b0-55eb-4d1e-960a-22c160210945");
    // `Click` у разных видов элементов — разные GUID-ы.
    CHECK_EQ(v8::metadata::formEventGuid(u"PictureDecoration", u"Click"),
             u"9874537f-454c-40ae-83e9-3b9cefbc6d08");
    CHECK_EQ(v8::metadata::formEventGuid(u"LabelDecoration", u"Click"),
             u"11707a99-4eb9-4373-bc8c-84891483a034");
    // Событие чужого элемента не подставляется.
    CHECK(v8::metadata::formEventGuid(u"Pages", u"OnChange").empty());
    CHECK_EQ(v8::metadata::formEventGuid(u"Form", u"BeforeWrite", false),
             u"9cc34712-da5f-4faa-a653-343d2085fbe8");
    CHECK_EQ(v8::metadata::formEventGuid(u"Form", u"BeforeWrite", true),
             u"8a5894c9-d2ff-4c1d-b433-89cc352bbfbc");
    CHECK_EQ(v8::metadata::formEventGuid(u"Form", u"BeforeWriteAtServer", false),
             u"bf0ac0e1-bcbb-4dfe-8fc4-0b1923b461a6");
    CHECK_EQ(v8::metadata::formEventGuid(u"Form", u"BeforeWriteAtServer", true),
             u"8f42e083-be92-4102-b1f0-fa58452c1a63");
}

V8_TEST(form_event_names_for_tag) {
    // Панель свойств показывает, какие события у вида элемента бывают: список
    // берётся из той же таблицы замера, что и GUID-ы (ADR-0195).
    const std::vector<std::u16string> input =
        v8::metadata::formEventNamesForTag(u"InputField");
    CHECK_EQ(input.size(), 12u);
    // Порядок — порядок таблицы замера: `AutoComplete` первый, а событие,
    // измеренное позже остальных, стоит последним, как и в таблице.
    CHECK_EQ(input.front(), u"AutoComplete");
    CHECK_EQ(input.back(), u"MultipleValueOpening");
    bool hasOnChange = false;
    for (const std::u16string& name : input) {
        hasOnChange = hasOnChange || name == u"OnChange";
    }
    CHECK(hasOnChange);
    // У `BeforeWrite`/`BeforeWriteAtServer` в таблице два GUID-а (форма
    // документа и остальные формы), а имя события одно.
    const std::vector<std::u16string> form = v8::metadata::formEventNamesForTag(u"Form");
    CHECK_EQ(form.size(), 32u);
    std::size_t beforeWrite = 0;
    for (const std::u16string& name : form) {
        if (name == u"BeforeWrite") {
            ++beforeWrite;
        }
    }
    CHECK_EQ(beforeWrite, 1u);
    // У кнопки, обычной группы и страницы события не измерены вовсе.
    CHECK(v8::metadata::formEventNamesForTag(u"Button").empty());
    CHECK(v8::metadata::formEventNamesForTag(u"UsualGroup").empty());
    CHECK(v8::metadata::formEventNamesForTag(u"Page").empty());
    CHECK_EQ(v8::metadata::formEventNamesForTag(u"Pages").size(), 1u);
    CHECK_EQ(v8::metadata::formEventNamesForTag(u"Table").size(), 27u);
}

V8_TEST(form_item_event_tag_from_model) {
    // Модель прочитанной формы знает вид элемента: по нему панель свойств
    // выбирает список событий (ADR-0195).
    v8::form::Item field;
    field.type = v8::form::ItemType::Field;
    field.fieldKind = v8::form::FieldKind::Input;
    CHECK_EQ(v8::form::itemEventTag(field), u"InputField");
    field.fieldKind = v8::form::FieldKind::Label;
    CHECK_EQ(v8::form::itemEventTag(field), u"LabelField");
    field.fieldKind = v8::form::FieldKind::HTMLDocument;
    CHECK_EQ(v8::form::itemEventTag(field), u"HTMLDocumentField");
    // Тег вида есть и у полей, события которых в корпусе не встречались: тег
    // повторяет вид записи, а пустой список событий вида — отдельный вопрос.
    field.fieldKind = v8::form::FieldKind::ProgressBar;
    CHECK_EQ(v8::form::itemEventTag(field), u"ProgressBarField");
    CHECK(v8::metadata::formEventNamesForTag(u"ProgressBarField").empty());

    v8::form::Item decoration;
    decoration.type = v8::form::ItemType::Decoration;
    CHECK_EQ(v8::form::itemEventTag(decoration), u"LabelDecoration");
    decoration.pictureDecoration = true;
    CHECK_EQ(v8::form::itemEventTag(decoration), u"PictureDecoration");

    v8::form::Item group;
    group.type = v8::form::ItemType::Group;
    group.groupKind = 5;
    CHECK(v8::form::itemEventTag(group).empty());
    group.groupKind = 3;
    CHECK_EQ(v8::form::itemEventTag(group), u"Pages");

    v8::form::Item table;
    table.type = v8::form::ItemType::Table;
    CHECK_EQ(v8::form::itemEventTag(table), u"Table");
    // Кнопка вызывает команду, событий у неё нет.
    v8::form::Item button;
    button.type = v8::form::ItemType::Button;
    CHECK(v8::form::itemEventTag(button).empty());

    // Записываемость набора: только измеренные GUID-ы.
    CHECK(v8::form::itemEventsMeasured(field));
    CHECK(v8::form::itemEventsMeasured(button));
    table.events = {{u"OnChange", u"ТаблицаПриИзменении"}};
    CHECK(v8::form::itemEventsMeasured(table));
    table.events = {{u"НетТакого", u"Процедура"}};
    CHECK(!v8::form::itemEventsMeasured(table));
    table.events = {{u"OnChange", u"ТаблицаПриИзменении"}};
    button.events = table.events;
    CHECK(!v8::form::itemEventsMeasured(button));
}

V8_TEST(form_events_for_panel) {
    // Панель свойств для строки «Форма» показывает назначенные обработчики,
    // затем свободные измеренные события формы (ADR-0196).
    v8::form::Form form;
    form.events = {{u"OnCreateAtServer", u"ПриСозданииНаСервере"}};
    const std::vector<v8::form::EventBinding> rows = v8::form::formEventsForPanel(form);
    // Назначенное событие есть в таблице замеров, поэтому в списке ровно 32
    // строки: оно стоит первым и среди свободных не повторяется.
    CHECK_EQ(rows.size(), 32u);
    if (!rows.empty()) {
        CHECK_EQ(rows[0].name, u"OnCreateAtServer");
        CHECK_EQ(rows[0].handler, u"ПриСозданииНаСервере");
    }
    std::size_t onOpen = 0;
    for (const v8::form::EventBinding& row : rows) {
        if (row.name == u"OnOpen") {
            ++onOpen;
        }
    }
    CHECK_EQ(onOpen, 1u);
    // Всё, что показывает панель, должно записываться: у каждого измеренного
    // события формы GUID есть, иначе строка была бы обманчивой (ADR-0191).
    for (const std::u16string& name : v8::metadata::formEventNamesForTag(u"Form")) {
        CHECK(!v8::metadata::formEventGuid(u"Form", name, false).empty());
    }
    // Свободные строки приходят с пустым обработчиком: панель рисует по нему
    // «(не назначен)».
    for (std::size_t i = 1; i < rows.size(); ++i) {
        CHECK(rows[i].handler.empty());
    }
    // Событие вне таблицы замеров тоже видно (обработчик не теряется), но набор
    // с ним не записать — сохранение проверяет это заранее.
    form.events.push_back({u"СвоёСобытие", u"СвояПроцедура"});
    const std::vector<v8::form::EventBinding> withUnknown =
        v8::form::formEventsForPanel(form);
    CHECK_EQ(withUnknown.size(), 33u);
    CHECK_EQ(withUnknown[1].name, u"СвоёСобытие");
    CHECK_EQ(withUnknown[1].handler, u"СвояПроцедура");
    CHECK(!v8::form::formEventsMeasured(form));
    form.events.pop_back();
    CHECK(v8::form::formEventsMeasured(form));
    // Пустой набор формы: панель показывает все 32 свободных события.
    v8::form::Form empty;
    CHECK_EQ(v8::form::formEventsForPanel(empty).size(), 32u);
    CHECK(v8::form::formEventsMeasured(empty));
}

V8_TEST(form_events_record_shape) {
    // Запись набора узнаётся по форме: `{n,(GUID,"процедура")×n,1,0,…}`.
    v8::metadata::cf::TextNode root;
    v8::metadata::cf::TextError error;
    const std::u16string text = eventRecord({
        {u"fe115cc8-9e33-4684-a166-bd5136fe7a9f", u"Обработчик"},
    });
    CHECK(v8::metadata::cf::parseText(text, root, &error));
    CHECK(v8::metadata::isFormEventRecord(root));
    std::vector<v8::metadata::FormEventBinding> events;
    v8::metadata::appendFormEventRecord(root, &events);
    CHECK_EQ(events.size(), 1u);
    if (events.size() == 1u) {
        CHECK_EQ(events[0].name, u"OnChange");
        CHECK_EQ(events[0].handler, u"Обработчик");
    }
    // Пустая запись платформы `{0,1,0}` — тоже набор, но без обработчиков.
    v8::metadata::cf::TextNode empty;
    CHECK(v8::metadata::cf::parseText(u"{0,1,0}", empty, &error));
    CHECK(v8::metadata::isFormEventRecord(empty));
    events.clear();
    v8::metadata::appendFormEventRecord(empty, &events);
    CHECK(events.empty());
    // Запись другой формы — не набор.
    v8::metadata::cf::TextNode other;
    CHECK(v8::metadata::cf::parseText(u"{2,1,0}", other, &error));
    CHECK(!v8::metadata::isFormEventRecord(other));

    // Сборка записи: GUID берётся по виду элемента и имени события, хвост
    // повторяет GUID-ы в том же порядке, а неизмеренное событие пропускается.
    int skipped = 0;
    const v8::metadata::cf::TextNode built = v8::metadata::makeFormEventRecord(
        {{u"OnChange", u"СтатусПриИзменении"},
         {u"StartChoice", u"СтатусНачалоВыбора"},
         {u"НетТакого", u"Неизвестный"}},
        u"InputField", false, &skipped);
    CHECK_EQ(skipped, 1);
    CHECK(v8::metadata::isFormEventRecord(built));
    CHECK_EQ(built.children.size(), 13u);
    std::vector<v8::metadata::FormEventBinding> builtEvents;
    v8::metadata::appendFormEventRecord(built, &builtEvents);
    CHECK_EQ(builtEvents.size(), 2u);
    if (builtEvents.size() == 2u) {
        CHECK_EQ(builtEvents[0].name, u"OnChange");
        CHECK_EQ(builtEvents[0].handler, u"СтатусПриИзменении");
        CHECK_EQ(builtEvents[1].name, u"StartChoice");
        CHECK_EQ(builtEvents[1].handler, u"СтатусНачалоВыбора");
    }
    CHECK_EQ(built.children[1].normalizedGuid(),
             u"fe115cc8-9e33-4684-a166-bd5136fe7a9f");
}

V8_TEST(form_event_slots_split_item_and_layout) {
    // Места записей набора у поля ввода (замер ADR-0192): `OnChange` — прямой
    // потомок узла элемента (поле 40), выбор и очистка — в узле расположения
    // `.39.36`.  Писатель находит оба места по форме записи, а не по номеру
    // поля, поэтому вид поля ему знать не нужно.
    const std::u16string changeRecord = eventRecord({
        {u"fe115cc8-9e33-4684-a166-bd5136fe7a9f", u"СтатусПриИзменении"},
    });
    const std::u16string layoutRecord = [&] {
        std::vector<std::u16string> slots(66, u"0");
        slots[0] = u"36";
        slots[1] = u"{3,0}";
        slots[36] = eventRecord({
            {u"1960479b-4d89-4eba-8b39-0aa802020558", u"ОрганизацияНачалоВыбора"},
        });
        return joinSlots(slots);
    }();
    const std::u16string field =
        fieldItem(1, u"Статус", 2, u"Статус", 1, true, {}, {},
                  {layoutRecord, changeRecord});
    v8::metadata::cf::TextNode item;
    v8::metadata::cf::TextError parseError;
    CHECK(v8::metadata::cf::parseText(field, item, &parseError));
    const std::vector<v8::metadata::FormEventSlot> slots =
        v8::metadata::formEventSlots(item);
    CHECK_EQ(slots.size(), 2u);
    if (slots.size() != 2u) {
        return;
    }
    CHECK(slots[0].container == v8::metadata::FormEventSlot::npos);
    CHECK_EQ(slots[0].record, 45u);
    // В этой сборке узла расположения `{36,…}` записан сразу за полями
    // элемента (сорок пятое поле), у платформенной формы он стоит на 39-м.
    CHECK_EQ(slots[1].container, 44u);
    CHECK_EQ(slots[1].record, 36u);
}

V8_TEST(form_event_slots_skip_nested_elements) {
    // У контекстного меню и расширенной подсказки свои наборы того же вида,
    // но обработчики принадлежат им, а не родителю (правило чтения ADR-0191).
    const std::u16string menuRecord = eventRecord({
        {u"eba5f295-c611-4dd9-84b5-22911ad60c53", u"МенюНажатие"},
    });
    const std::u16string menu = u"{22," + itemRef(2) +
                                u",0,0,0,8,\"СтатусКонтекстноеМеню\",{1,0},{1,0},0,1,0,0,"
                                u"0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1," +
                                menuRecord + u"}";
    const std::u16string field = fieldItem(1, u"Статус", 2, u"Статус", 1, true, {}, {},
                                           {menu});
    v8::metadata::cf::TextNode item;
    v8::metadata::cf::TextError parseError;
    CHECK(v8::metadata::cf::parseText(field, item, &parseError));
    // Вложенный элемент — не место набора родителя: своих записей у поля нет.
    CHECK(v8::metadata::formEventSlots(item).empty());
    std::vector<v8::metadata::FormEventBinding> events;
    v8::metadata::readFormEvents(item, &events);
    CHECK(events.empty());
}

V8_TEST(form_event_slots_table) {
    // У таблицы запись набора одна и лежит прямым потомком узла — сразу за
    // маркером `{"U"}`, четырнадцатым полем до конца заголовка (замер
    // ADR-0201: «Итоги по валютам» — пустая `{0,1,0}`, «Оплата поставщикам» —
    // с двумя обработчиками).  Вложенное контекстное меню со своим набором
    // местом набора таблицы не считается.
    std::vector<std::u16string> fields(60, u"0");
    fields[0] = u"55";
    fields[1] = itemRef(1);
    fields[5] = u"Список";
    fields[11] = u"{1,{16}}";
    // Похожие тройки рядом: нули и одиночная строка — не записи набора.
    fields[51] = u"{0,0,0}";
    fields[56] = u"{\"U\"}";
    fields[57] = eventRecord({});
    fields[58] = u"{0}";
    fields[59] = u"1";
    const std::u16string menu = u"{22," + itemRef(2) +
                                u",0,0,0,8,\"СписокКонтекстноеМеню\",{1,0},{1,0},0,1,0,0,"
                                u"0,2,2,{3,4,{0}},{7,3,0,1,100},{0,0,0},1," +
                                eventRecord({{u"eba5f295-c611-4dd9-84b5-22911ad60c53",
                                              u"МенюНажатие"}}) +
                                u"}";
    fields.push_back(menu);
    v8::metadata::cf::TextNode item;
    v8::metadata::cf::TextError parseError;
    CHECK(v8::metadata::cf::parseText(joinSlots(fields), item, &parseError));
    // Место набора у таблицы — прямой потомок узла, а не запись расположения.
    const std::vector<v8::metadata::FormEventSlot> slots =
        v8::metadata::formEventSlots(item);
    CHECK_EQ(slots.size(), 1u);
    if (slots.size() != 1u) {
        return;
    }
    CHECK(slots[0].container == v8::metadata::FormEventSlot::npos);
    CHECK_EQ(slots[0].record, 57u);
    // Пустая запись — это набор без обработчиков, а не «нет места набора»:
    // писатель находит её и заполняет на месте.
    CHECK(v8::metadata::isFormEventRecord(item.children[57]));
    CHECK_EQ(item.children[58].children.size(), 1u);
    std::vector<v8::metadata::FormEventBinding> empty;
    v8::metadata::readFormEvents(item, &empty);
    CHECK(empty.empty());
    // Заполненная запись — обработчики в порядке платформы.
    fields[57] = eventRecord({{u"01d80ddd-dce5-4db3-beb5-f63c97cb05b9",
                               u"СписокПриОкончанииРедактирования"},
                              {u"de65638d-a806-4a76-bc10-f62bbc86e0e7", u"СписокПослеУдаления"}});
    v8::metadata::cf::TextNode filled;
    CHECK(v8::metadata::cf::parseText(joinSlots(fields), filled, &parseError));
    CHECK_EQ(v8::metadata::formEventSlots(filled).size(), 1u);
    std::vector<v8::metadata::FormEventBinding> events;
    v8::metadata::readFormEvents(filled, &events);
    CHECK_EQ(events.size(), 2u);
    if (events.size() == 2u) {
        CHECK_EQ(events[0].name, u"OnEditEnd");
        CHECK_EQ(events[0].handler, u"СписокПриОкончанииРедактирования");
        CHECK_EQ(events[1].name, u"AfterDeleteRow");
        CHECK_EQ(events[1].handler, u"СписокПослеУдаления");
    }
}

V8_TEST(form_event_edit_set_remove_clear) {
    // Правка набора: `set` заменяет по имени события или дописывает в конец,
    // `remove` снимает перечисленные, `clear` снимает все; порядок платформы
    // сохраняется (ADR-0192).
    const std::vector<v8::metadata::FormEventBinding> current = {
        {u"OnChange", u"СтароеПриИзменении"},
        {u"StartChoice", u"СтарыйВыбор"},
    };
    v8::metadata::FormEventEdit edit;
    edit.set.push_back({u"StartChoice", u"НовыйВыбор"});
    edit.set.push_back({u"Clearing", u"Очистка"});
    std::vector<v8::metadata::FormEventBinding> updated =
        v8::metadata::applyFormEventEdit(current, edit);
    CHECK_EQ(updated.size(), 3u);
    if (updated.size() == 3u) {
        CHECK_EQ(updated[0].name, u"OnChange");
        CHECK_EQ(updated[0].handler, u"СтароеПриИзменении");
        CHECK_EQ(updated[1].name, u"StartChoice");
        CHECK_EQ(updated[1].handler, u"НовыйВыбор");
        CHECK_EQ(updated[2].name, u"Clearing");
        CHECK_EQ(updated[2].handler, u"Очистка");
    }
    edit.remove.push_back(u"OnChange");
    updated = v8::metadata::applyFormEventEdit(current, edit);
    CHECK_EQ(updated.size(), 2u);
    if (updated.size() == 2u) {
        CHECK_EQ(updated[0].name, u"StartChoice");
        CHECK_EQ(updated[1].name, u"Clearing");
    }
    edit.clear = true;
    updated = v8::metadata::applyFormEventEdit(current, edit);
    CHECK_EQ(updated.size(), 2u);
    if (updated.size() == 2u) {
        CHECK_EQ(updated[0].name, u"StartChoice");
        CHECK_EQ(updated[1].name, u"Clearing");
    }
    // Пустой набор даёт запись платформы `{0,1,0}`.
    const v8::metadata::cf::TextNode empty =
        v8::metadata::makeFormEventRecord({}, u"InputField", false, nullptr);
    CHECK(v8::metadata::isFormEventRecord(empty));
    CHECK_EQ(empty.children.size(), 3u);
}

V8_TEST(form_xml_reads_events) {
    // `<Events>` XML-выгрузки: имя события платформы и процедура модуля — у
    // элемента и у самой формы (замер ADR-0191).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform">
    <Events>
        <Event name="OnCreateAtServer">ПриСозданииНаСервере</Event>
        <Event name="BeforeWrite">ПередЗаписью</Event>
    </Events>
    <ChildItems>
        <InputField name="Статус" id="5">
            <Events>
                <Event name="OnChange">СтатусПриИзменении</Event>
                <Event name="Clearing">СтатусОчистка</Event>
            </Events>
        </InputField>
        <InputField name="БезСобытий" id="6"/>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.events.size(), 2u);
    if (form.events.size() == 2u) {
        CHECK_EQ(form.events[0].name, u"OnCreateAtServer");
        CHECK_EQ(form.events[0].handler, u"ПриСозданииНаСервере");
        CHECK_EQ(form.events[1].name, u"BeforeWrite");
    }
    CHECK_EQ(form.items.size(), 2u);
    if (form.items.size() != 2u) {
        return;
    }
    CHECK_EQ(form.items[0].events.size(), 2u);
    if (form.items[0].events.size() == 2u) {
        CHECK_EQ(form.items[0].events[0].name, u"OnChange");
        CHECK_EQ(form.items[0].events[0].handler, u"СтатусПриИзменении");
        CHECK_EQ(form.items[0].events[1].name, u"Clearing");
        CHECK_EQ(form.items[0].events[1].handler, u"СтатусОчистка");
    }
    CHECK(form.items[1].events.empty());
}

V8_TEST(form_xml_writes_events) {
    // Запись `<Events>` в выгрузке: `--event` добавляет или заменяет
    // обработчик, `--remove-event` снимает его, пустой список удаляет блок;
    // тег встаёт перед `<ChildItems>` с отступами строки (ADR-0191).
    // Заготовки процедур пишутся в `Form/Module.bsl` рядом с Form.xml
    // (ADR-0193), поэтому у теста своя папка: модуль — общий файл формы.
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "v8_form_writer_events_test";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    const std::filesystem::path path = directory / "Form.xml";
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\"\n"
        "      xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <ChildItems>\n"
        "    <InputField name=\"Статус\" id=\"5\">\n"
        "      <DataPath>Объект.Статус</DataPath>\n"
        "    </InputField>\n"
        "    <UsualGroup name=\"Группа\" id=\"6\">\n"
        "      <ChildItems>\n"
        "      </ChildItems>\n"
        "    </UsualGroup>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }
    auto readBack = [&path] {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        return saved;
    };

    v8::form::FormItemEdit edit;
    edit.id = u"5";
    edit.updateEvents = true;
    edit.events = {{u"OnChange", u"СтатусПриИзменении"}};
    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    CHECK(result.ok);
    std::string saved = readBack();
    CHECK(saved.find("\n      <Events>\n        <Event name=\"OnChange\">"
                     "СтатусПриИзменении</Event>\n      </Events>")
          != std::string::npos);
    // Тег стоит перед закрывающим тегом элемента.
    CHECK(saved.find("<Events>") < saved.find("</InputField>"));
    // Заготовка процедуры дописана в `Form/Module.bsl` — как в Конфигураторе
    // (ADR-0193): директива и параметры из замера корпуса, тело — табулятор.
    const std::filesystem::path modulePath = path.parent_path() / "Form" / "Module.bsl";
    CHECK(std::filesystem::exists(modulePath));
    CHECK_EQ(result.handlersCreated.size(), 1u);
    {
        std::ifstream input(modulePath, std::ios::binary);
        const std::string module((std::istreambuf_iterator<char>(input)),
                                 std::istreambuf_iterator<char>());
        input.close();
        CHECK(module.find("&НаКлиенте\r\nПроцедура СтатусПриИзменении(Элемент)\r\n"
                          "\t\r\nКонецПроцедуры\r\n") != std::string::npos);
    }

    // Второе событие добавляется, а не затирает первое: у новой процедуры своя
    // заготовка, прежняя остаётся в модуле — так же поступает и Конфигуратор.
    edit.events = {{u"Clearing", u"СтатусОчистка"}};
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    saved = readBack();
    CHECK(saved.find("<Event name=\"OnChange\">СтатусПриИзменении</Event>")
          != std::string::npos);
    CHECK(saved.find("<Event name=\"Clearing\">СтатусОчистка</Event>")
          != std::string::npos);
    CHECK_EQ(result.handlersCreated.size(), 1u);
    // Повторная установка того же обработчика второй заготовки не добавляет.
    edit.events = {{u"Clearing", u"СтатусОчистка"}};
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    CHECK_EQ(result.handlersCreated.size(), 0u);

    // Замена обработчика по имени события: у нового имени своя заготовка,
    // прежняя процедура в модуле остаётся (Конфигуратор её не удаляет).
    edit.events = {{u"OnChange", u"ДругойОбработчик"}};
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    saved = readBack();
    CHECK(saved.find("<Event name=\"OnChange\">ДругойОбработчик</Event>")
          != std::string::npos);
    CHECK(saved.find("СтатусПриИзменении") == std::string::npos);
    CHECK_EQ(result.handlersCreated.size(), 1u);

    // Снятие одного события.
    edit.events.clear();
    edit.removeEvents = {u"Clearing"};
    CHECK(v8::form::saveFormItemProperties(path, edit, &result));
    saved = readBack();
    CHECK(saved.find("Clearing") == std::string::npos);
    CHECK(saved.find("<Event name=\"OnChange\">ДругойОбработчик</Event>")
          != std::string::npos);

    // Группа получает блок перед своим `<ChildItems>`.  Заготовку обработчика
    // для обычной группы не создать: сочетание «UsualGroup + OnCurrentPageChange»
    // в корпусе не измерено — проверяется только место блока.
    v8::form::FormItemEdit groupEdit;
    groupEdit.id = u"6";
    groupEdit.updateEvents = true;
    groupEdit.createHandlers = false;
    groupEdit.events = {{u"OnCurrentPageChange", u"СтраницыПриСмене"}};
    CHECK(v8::form::saveFormItemProperties(path, groupEdit, &result));
    saved = readBack();
    CHECK(saved.find("<Events>\n        <Event name=\"OnCurrentPageChange\">"
                     "СтраницыПриСмене</Event>\n      </Events>\n      <ChildItems>")
          != std::string::npos);

    // Пустой итоговый список удаляет блок; отступ удалённого блока не остаётся.
    for (const std::u16string id : {std::u16string(u"5"), std::u16string(u"6")}) {
        v8::form::FormItemEdit clearEdit;
        clearEdit.id = id;
        clearEdit.updateEvents = true;
        clearEdit.clearEvents = true;
        CHECK(v8::form::saveFormItemProperties(path, clearEdit, &result));
    }
    saved = readBack();
    CHECK(saved.find("<Events>") == std::string::npos);
    CHECK(saved.find("\n\n") == std::string::npos);

    std::filesystem::remove_all(directory);
}

V8_TEST(form_xml_writes_form_events) {
    // `<Events>` самой формы (`form set-form --event`): блок встаёт между
    // `<AutoCommandBar>` и `<ChildItems>` — на месте платформы (ADR-0191),
    // обработчики добавляются и снимаются, пустой список удаляет блок.
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "v8_form_writer_form_events_test";
    std::filesystem::remove_all(directory);
    std::filesystem::create_directories(directory);
    const std::filesystem::path path = directory / "Form.xml";
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\"\n"
        "      xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <AutoCommandBar name=\"ФормаКоманднаяПанель\" id=\"-1\">\n"
        "    <Autofill>false</Autofill>\n"
        "  </AutoCommandBar>\n"
        "  <ChildItems>\n"
        "    <InputField name=\"Статус\" id=\"5\"/>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }
    auto readBack = [&path] {
        std::ifstream input(path, std::ios::binary);
        const std::string saved((std::istreambuf_iterator<char>(input)),
                                std::istreambuf_iterator<char>());
        input.close();
        return saved;
    };

    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormEvents(path, {{u"OnCreateAtServer", u"ПриСозданииНаСервере"}},
                                   {}, false, &result));
    CHECK(result.ok);
    std::string saved = readBack();
    CHECK(saved.find("<Event name=\"OnCreateAtServer\">ПриСозданииНаСервере</Event>")
          != std::string::npos);
    // Блок — после командной панели и до элементов.
    CHECK(saved.find("</AutoCommandBar>") < saved.find("<Events>"));
    CHECK(saved.find("<Events>") < saved.find("<ChildItems>"));
    // Заготовка обработчика дописана в `Form/Module.bsl` рядом с Form.xml:
    // у серверного события — директива `&НаСервере` (ADR-0193).
    CHECK_EQ(result.handlersCreated.size(), 1u);
    {
        const std::filesystem::path modulePath = directory / "Form" / "Module.bsl";
        CHECK(std::filesystem::exists(modulePath));
        std::ifstream input(modulePath, std::ios::binary);
        const std::string module((std::istreambuf_iterator<char>(input)),
                                 std::istreambuf_iterator<char>());
        input.close();
        CHECK(module.find("&НаСервере\r\n"
                          "Процедура ПриСозданииНаСервере(Отказ, СтандартнаяОбработка)\r\n"
                          "\t\r\nКонецПроцедуры\r\n") != std::string::npos);
    }

    // Второй обработчик дописывается, замена идёт по имени события.
    CHECK(v8::form::saveFormEvents(path, {{u"BeforeWrite", u"ПередЗаписью"}}, {}, false,
                                   &result));
    saved = readBack();
    CHECK(saved.find("<Event name=\"BeforeWrite\">ПередЗаписью</Event>")
          != std::string::npos);
    CHECK(saved.find("<Event name=\"OnCreateAtServer\">ПриСозданииНаСервере</Event>")
          != std::string::npos);
    CHECK(v8::form::saveFormEvents(path, {{u"BeforeWrite", u"ДругойОбработчик"}}, {},
                                   false, &result));
    saved = readBack();
    CHECK(saved.find("<Event name=\"BeforeWrite\">ДругойОбработчик</Event>")
          != std::string::npos);
    CHECK(saved.find("ПередЗаписью") == std::string::npos);

    // Снятие одного обработчика и всего блока.
    CHECK(v8::form::saveFormEvents(path, {}, {u"BeforeWrite"}, false, &result));
    saved = readBack();
    CHECK(saved.find("BeforeWrite") == std::string::npos);
    CHECK(saved.find("OnCreateAtServer") != std::string::npos);
    CHECK(v8::form::saveFormEvents(path, {}, {}, true, &result));
    saved = readBack();
    CHECK(saved.find("<Events>") == std::string::npos);
    CHECK(saved.find("\n\n") == std::string::npos);
    // `createHandlers = false` (ключ `--no-handlers`): события пишутся, модуль
    // не меняется — размер файла тот же.
    const std::filesystem::path modulePath = directory / "Form" / "Module.bsl";
    const auto moduleSize = std::filesystem::file_size(modulePath);
    CHECK(v8::form::saveFormEvents(path, {{u"BeforeClose", u"ПередЗакрытием"}}, {}, false,
                                   &result, false));
    CHECK_EQ(std::filesystem::file_size(modulePath), moduleSize);
    CHECK(result.handlersCreated.empty());

    std::filesystem::remove_all(directory);
}








/// Прокрутка формы в двоичной записи — два поля блока из 24 полей в конце
/// заголовка, за 19 и за 9 полей до конца (замер ADR-0198): 0 auto, 1 use,
/// 2 useIfNecessary, 3 useWithoutStretch.  Читается второе; отсутствие поля —
/// «авто».  У формы длиной 64 поля это поля 45 и 55, поэтому прежнее «поле 55»
/// совпадало с замером только такой длины.
V8_TEST(form_parses_vertical_scroll_field) {
    const std::vector<std::u16string> items = {
        fieldItem(1, u"ПолеВвода", 2, u"Значение", 1, true),
    };
    const auto parseScroll = [&items](int code, v8::form::Form* form, std::u16string* error) {
        const std::u16string payload =
            formPayload(4, formHeader(u"", true, 1, items, code), u"", listSection(4, {}),
                        listSection(0, {}));
        return v8::form::parseForm(utf8Bytes(payload), form, error);
    };
    v8::form::Form form;
    std::u16string error;
    CHECK(parseScroll(0, &form, &error));
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::Auto);
    CHECK(parseScroll(3, &form, &error));
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::UseWithoutStretch);
    CHECK(parseScroll(1, &form, &error));
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::Use);
    CHECK(parseScroll(2, &form, &error));
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::UseIfNecessary);
    // Слова выгрузки и номера поля — одно и то же перечисление.
    CHECK_EQ(v8::form::scrollPolicyWord(v8::form::ScrollPolicy::UseWithoutStretch),
             u"useWithoutStretch");
    CHECK_EQ(v8::form::scrollPolicyCode(v8::form::ScrollPolicy::UseIfNecessary), 2);
    CHECK(v8::form::scrollPolicyFromCode(1) == v8::form::ScrollPolicy::Use);

    // Заголовок из 56 полей: прокрутка — поле 47 (за 9 до конца), а поле 55 —
    // последнее поле блока, у платформы всегда 1.  Прежний разбор читал его и
    // показывал «Использовать» у формы с прокруткой «авто» (форма
    // «КорректировкаПриобретения.ФормаСписка» УТ 11.5.22).
    std::vector<std::u16string> fields(22, u"0");
    fields[0] = u"50";
    fields[9] = u"1";
    fields[10] = localized(u"");
    fields[17] = u"1";
    fields.push_back(fieldItem(1, u"ПолеВвода", 2, u"Значение", 1, true));
    // Девять полей между элементом и блоком прокрутки — просто заполнитель:
    // разбор читает блок с конца заголовка.
    fields.resize(32, u"0");
    std::vector<std::u16string> trailer(24, u"0");
    trailer[3] = u"1";
    trailer[11] = u"3";
    trailer[12] = u"3";
    trailer[15] = u"2";
    trailer[16] = u"100";
    trailer[17] = u"1";
    trailer[18] = u"1";
    trailer[23] = u"1";
    fields.insert(fields.end(), trailer.begin(), trailer.end());
    const std::u16string payload =
        formPayload(4, joinSlots(fields), u"", listSection(4, {}), listSection(0, {}));
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::UseIfNecessary);
}

/// Свойства заголовка управляемой формы в выгрузке (замер ADR-0197):
/// заголовок, автозаголовок, командная панель и вертикальная прокрутка.
V8_TEST(form_xml_reads_header_properties) {
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <Title>
        <v8:item>
            <v8:lang>ru</v8:lang>
            <v8:content>Выбор должности</v8:content>
        </v8:item>
    </Title>
    <WindowOpeningMode>LockOwnerWindow</WindowOpeningMode>
    <AutoTitle>false</AutoTitle>
    <CommandBarLocation>Bottom</CommandBarLocation>
    <VerticalScroll>useWithoutStretch</VerticalScroll>
    <AutoCommandBar name="ФормаКоманднаяПанель" id="-1"/>
    <ChildItems>
        <InputField name="Поле" id="1"/>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.title, u"Выбор должности");
    CHECK(!form.autoTitle);
    CHECK_EQ(form.commandBarLocation, 3);
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::UseWithoutStretch);

    // Умолчания платформы: автозаголовок включён, командная панель «Авто»,
    // прокрутка «Авто» — тегов в выгрузке нет.
    CHECK(v8::form::parseFormXml(
        u"<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\"><ChildItems>"
        u"<InputField name=\"Поле\" id=\"1\"/></ChildItems></Form>",
        &form, &error));
    CHECK(form.autoTitle);
    CHECK_EQ(form.commandBarLocation, 1);
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::Auto);
}

/// `<VerticalAlign>` группы — выравнивание её содержимого, а не положение в
/// родителе: у «ГруппаСуммы5» дампа «Авансового отчёта» тег ставит «Отклонено»
/// во вторую строку панели итогов, а растягивает группу на две строки
/// `<VerticalStretch>true</VerticalStretch>`.  Положение в родителе задаёт
/// `<GroupVerticalAlign>`, и только у поля 1С пишет его вместо `<VerticalAlign>`
/// (замер ADR-0214).
V8_TEST(form_xml_group_vertical_align_is_content_alignment) {
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform">
    <ChildItems>
        <UsualGroup name="Группа" id="1">
            <VerticalStretch>true</VerticalStretch>
            <Group>Vertical</Group>
            <VerticalAlign>Bottom</VerticalAlign>
            <ChildItems>
                <InputField name="Поле" id="2"/>
            </ChildItems>
        </UsualGroup>
        <InputField name="ПолеВнизу" id="3">
            <GroupVerticalAlign>Bottom</GroupVerticalAlign>
        </InputField>
        <InputField name="ПолеПоВертикали" id="4">
            <VerticalAlign>Bottom</VerticalAlign>
        </InputField>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t(3));

    const v8::form::Item& group = form.items[0];
    CHECK(group.type == v8::form::ItemType::Group);
    CHECK_EQ(group.verticalAlign, 2);
    CHECK_EQ(group.contentVerticalAlign, 2);
    CHECK_EQ(group.groupVerticalAlign, -1);
    CHECK(group.hasVerticalStretch && group.verticalStretch);

    // Поле: `<GroupVerticalAlign>` — положение в родителе, `<VerticalAlign>` у
    // поля — запасной источник того же положения.
    CHECK_EQ(form.items[1].groupVerticalAlign, 2);
    CHECK_EQ(form.items[2].groupVerticalAlign, 2);
}

/// Запись свойств заголовка в Form.xml: теги встают в порядке платформы
/// (Title, Width, WindowOpeningMode, AutoTitle, CommandBarLocation,
/// VerticalScroll), а значение по умолчанию тега не пишет — так же поступает
/// платформа (замер ADR-0197).
V8_TEST(form_xml_writes_header_properties) {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "v8_form_writer_header_test";
    std::error_code cleanupError;
    std::filesystem::remove_all(directory, cleanupError);
    std::filesystem::create_directories(directory);
    const std::filesystem::path path = directory / "Form.xml";
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\"\n"
        "      xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <WindowOpeningMode>LockOwnerWindow</WindowOpeningMode>\n"
        "  <AutoCommandBar name=\"ФормаКоманднаяПанель\" id=\"-1\"/>\n"
        "  <ChildItems>\n"
        "    <InputField name=\"Поле\" id=\"1\"/>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    const auto write = [&xml, &path] {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    };
    const auto readBack = [&path] {
        std::ifstream input(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(input)),
                           std::istreambuf_iterator<char>());
    };
    write();

    v8::form::FormHeaderEdit edit;
    edit.updateTitle = true;
    edit.title = u"Выбор должности";
    edit.updateAutoTitle = true;
    edit.autoTitle = false;
    edit.updateCommandBarLocation = true;
    edit.commandBarLocation = 3;
    edit.updateVerticalScroll = true;
    edit.verticalScroll = v8::form::ScrollPolicy::UseWithoutStretch;
    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormHeaderProperties(path, edit, &result));
    CHECK(result.ok);

    std::string saved = readBack();
    CHECK(saved.find("<Title>") != std::string::npos);
    CHECK(saved.find("<v8:content>Выбор должности</v8:content>") != std::string::npos);
    CHECK(saved.find("<AutoTitle>false</AutoTitle>") != std::string::npos);
    CHECK(saved.find("<CommandBarLocation>Bottom</CommandBarLocation>") != std::string::npos);
    CHECK(saved.find("<VerticalScroll>useWithoutStretch</VerticalScroll>") !=
          std::string::npos);
    // Порядок тегов — как у платформы: заголовок первым, затем
    // WindowOpeningMode, AutoTitle, CommandBarLocation, VerticalScroll.
    const std::size_t titleAt = saved.find("<Title>");
    const std::size_t windowAt = saved.find("<WindowOpeningMode>");
    const std::size_t autoTitleAt = saved.find("<AutoTitle>");
    const std::size_t commandBarAt = saved.find("<CommandBarLocation>");
    const std::size_t scrollAt = saved.find("<VerticalScroll>");
    CHECK(titleAt < windowAt);
    CHECK(windowAt < autoTitleAt);
    CHECK(autoTitleAt < commandBarAt);
    CHECK(commandBarAt < scrollAt);
    // Остальной XML не менялся.
    CHECK(saved.find("<AutoCommandBar name=\"ФормаКоманднаяПанель\" id=\"-1\"/>") !=
          std::string::npos);
    CHECK(saved.find("<InputField name=\"Поле\" id=\"1\"/>") != std::string::npos);

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(v8::base::fromUtf8(saved), &form, &error));
    CHECK_EQ(form.title, u"Выбор должности");
    CHECK(!form.autoTitle);
    CHECK_EQ(form.commandBarLocation, 3);
    CHECK(form.verticalScroll == v8::form::ScrollPolicy::UseWithoutStretch);

    // Значения по умолчанию тегов не пишут: платформа их снимает.
    v8::form::FormHeaderEdit defaults;
    defaults.updateTitle = true;
    defaults.updateAutoTitle = true;
    defaults.autoTitle = true;
    defaults.updateCommandBarLocation = true;
    defaults.commandBarLocation = 1;
    defaults.updateVerticalScroll = true;
    defaults.verticalScroll = v8::form::ScrollPolicy::Auto;
    CHECK(v8::form::saveFormHeaderProperties(path, defaults, &result));
    saved = readBack();
    CHECK(saved.find("<Title>") == std::string::npos);
    CHECK(saved.find("<AutoTitle>") == std::string::npos);
    CHECK(saved.find("<CommandBarLocation>") == std::string::npos);
    CHECK(saved.find("<VerticalScroll>") == std::string::npos);
    // Снятие тега не оставляет пустой строки и не трогает соседей.
    CHECK(saved.find("\n\n") == std::string::npos);
    CHECK(saved.find("<WindowOpeningMode>LockOwnerWindow</WindowOpeningMode>") !=
          std::string::npos);

    std::filesystem::remove_all(directory);
}

/// Заголовок и события формы пишутся одним проходом: одна резервная копия и
/// одна запись Form.xml (ADR-0197), а заготовка процедуры появляется в модуле
/// формы — так же, как у записи только событий (ADR-0193).
V8_TEST(form_xml_writes_header_and_events_together) {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "v8_form_writer_header_events_test";
    std::error_code cleanupError;
    std::filesystem::remove_all(directory, cleanupError);
    std::filesystem::create_directories(directory);
    const std::filesystem::path path = directory / "Form.xml";
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<Form xmlns=\"http://v8.1c.ru/8.3/xcf/logform\"\n"
        "      xmlns:v8=\"http://v8.1c.ru/8.1/data/core\">\n"
        "  <AutoCommandBar name=\"ФормаКоманднаяПанель\" id=\"-1\"/>\n"
        "  <ChildItems>\n"
        "    <InputField name=\"Поле\" id=\"1\"/>\n"
        "  </ChildItems>\n"
        "</Form>\n";
    {
        std::ofstream out(path, std::ios::binary);
        out.write(xml.data(), static_cast<std::streamsize>(xml.size()));
    }

    v8::form::FormHeaderEdit header;
    header.updateTitle = true;
    header.title = u"Тестовая форма";
    header.updateCommandBarLocation = true;
    header.commandBarLocation = 2;
    v8::form::FormSaveResult result;
    CHECK(v8::form::saveFormSettings(path, header, {{u"OnOpen", u"ПриОткрытии"}}, {},
                                     false, &result));
    CHECK_EQ(result.handlersCreated.size(), 1u);

    std::ifstream input(path, std::ios::binary);
    const std::string saved((std::istreambuf_iterator<char>(input)),
                            std::istreambuf_iterator<char>());
    input.close();
    CHECK(saved.find("<Title>") != std::string::npos);
    CHECK(saved.find("<CommandBarLocation>Top</CommandBarLocation>") != std::string::npos);
    CHECK(saved.find("<Events>") != std::string::npos);
    CHECK(saved.find("<Event name=\"OnOpen\">ПриОткрытии</Event>") != std::string::npos);
    // Один проход — одна резервная копия: второй `.bak-…` не появился.
    std::size_t backups = 0;
    for (const auto& entry : std::filesystem::directory_iterator(directory)) {
        if (entry.path().filename().string().find("Form.xml.bak-") == 0) {
            ++backups;
        }
    }
    CHECK_EQ(backups, std::size_t{1});
    // Заготовка процедуры дописана в модуль формы; поток закрывается до
    // уборки каталога — Windows не даёт удалить открытый файл.
    {
        std::ifstream module(directory / "Form" / "Module.bsl", std::ios::binary);
        CHECK(static_cast<bool>(module));
        const std::string moduleText((std::istreambuf_iterator<char>(module)),
                                     std::istreambuf_iterator<char>());
        CHECK(moduleText.find("Процедура ПриОткрытии") != std::string::npos);
    }

    std::error_code removeError;
    std::filesystem::remove_all(directory, removeError);
}


V8_TEST(form_binary_path_markers_additional_columns_totals_and_current_data) {
    // Пути, которые двоичная форма адресует не метаданными, а самой формой:
    // дополнительная колонка таблицы (`<AdditionalColumns>`), итог колонки
    // (`Total<Имя>`) и поле, привязанное к текущей строке таблицы.  Выгрузка
    // пишет их именами, двоичная запись — номером колонки, номером поля-итога
    // и ссылкой на элемент: без подстановки имён модель расходилась в 94
    // строках на 40 формах `Documents` УТ 11.5.22 (ADR-0219).
    constexpr char16_t kObjectGuid[] = u"22222222-2222-2222-2222-222222222222";
    constexpr char16_t kColumnGuid[] = u"33333333-3333-3333-3333-333333333333";
    constexpr char16_t kNomGuid[] = u"44444444-4444-4444-4444-444444444444";
    constexpr char16_t kCommentGuid[] = u"55555555-5555-5555-5555-555555555555";
    constexpr char16_t kAdditionalColumnsGuid[] =
        u"5bdad865-f2c5-434b-8041-ba4aad3b6687";

    const std::u16string sectionPath =
        u"{2,{1},{0," + std::u16string(kObjectGuid) + u"}}";
    const std::u16string additionalEntry =
        u"{0,{2,{1},{0," + std::u16string(kObjectGuid) + u"}},1,"
        u"{5,1,0,\"Способ\",{1,0}}}";
    const std::vector<std::u16string> tableChildren = {
        // Дополнительная колонка: `{номер колонки, GUID коллекции}`.
        fieldItem(11, u"ТоварыСпособ", 2, u"", 1, true, {},
                  u"{3,{1},{0," + std::u16string(kObjectGuid) + u"},{" +
                      u"1," + std::u16string(kAdditionalColumnsGuid) + u"}}"),
        // Итог колонки: `{101000000, GUID колонки}`.
        fieldItem(12, u"ТоварыСуммаИтог", 2, u"", 1, true, {},
                  u"{3,{1},{0," + std::u16string(kObjectGuid) + u"},{101000000," +
                      std::u16string(kColumnGuid) + u"}}"),
        // Вложенный реквизит ссылочного поля: третий отрезок `{-2}` — `Code`.
        fieldItem(13, u"ТоварыНоменклатураКод", 2, u"", 1, true, {},
                  u"{4,{1},{0," + std::u16string(kObjectGuid) + u"},{0," +
                      std::u16string(kNomGuid) + u"},{-2}}"),
    };
    const std::vector<std::u16string> items = {
        tableItemWithPath(8, u"Товары", sectionPath, tableChildren),
        tableItemWithPath(9, u"ТаблицаУслуг", u"{1,{4}}", {}),
        // Поле вне таблицы, привязанное к текущей строке: ссылка на элемент 8
        // и GUID колонки.
        fieldItem(14, u"ТоварыКомментарийПодвал", 2, u"", 1, true, {},
                  u"{2,{8," + std::u16string(kItemGuid) + u"},{0," +
                      std::u16string(kCommentGuid) + u"}}"),
        // То же у реквизита-таблицы значений: номер колонки 24 реквизита 4.
        fieldItem(15, u"ТекущаяСуммаСНДС", 2, u"", 1, true, {},
                  u"{2,{9," + std::u16string(kItemGuid) + u"},{24}}"),
    };
    const std::vector<std::u16string> attributes = {
        valueTableAttributeEntry(4, u"ТаблицаУслуг", u"Таблица услуг",
                                 {valueTableColumn(24, u"СуммаСНДС", u"Сумма с НДС")}),
        additionalEntry,
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(5, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{4});
    if (form.items.size() != 4 || form.items[0].children.size() != 3) {
        return;
    }
    // До загрузки описания объекта имя дополнительной колонки уже подставлено
    // разбором формы, номер итога помечен, реквизит элемента — именем.
    CHECK_EQ(form.items[0].children[0].dataPath,
             u"Объект." + std::u16string(kObjectGuid) + u".Способ");
    CHECK_EQ(form.items[0].children[1].dataPath,
             u"Объект." + std::u16string(kObjectGuid) + u".@33333333-3333-3333-3333-333333333333");
    CHECK_EQ(form.items[0].children[2].dataPath,
             u"Объект." + std::u16string(kObjectGuid) + u".44444444-4444-4444-4444-444444444444.-2");
    CHECK_EQ(form.items[2].dataPath,
             u"Items.Товары.CurrentData.55555555-5555-5555-5555-555555555555");
    CHECK_EQ(form.items[3].dataPath, u"Items.ТаблицаУслуг.CurrentData.СуммаСНДС");

    // Описание объекта разрешает GUID-ы: табличная часть, колонки, итог.
    v8::form::ObjectInfo info;
    info.kind = u"Document";
    info.name = u"АвансовыйОтчет";
    v8::form::ObjectAttribute goods;
    goods.name = u"Товары";
    goods.guid = kObjectGuid;
    v8::form::ObjectAttribute sum;
    sum.name = u"Сумма";
    sum.guid = kColumnGuid;
    v8::form::ObjectAttribute nomenclature;
    nomenclature.name = u"Номенклатура";
    nomenclature.guid = kNomGuid;
    v8::form::ObjectAttribute comment;
    comment.name = u"Комментарий";
    comment.guid = kCommentGuid;
    goods.columns = {sum, nomenclature, comment};
    info.tabularSections = {goods};
    v8::form::applyObjectInfo(info, &form);

    CHECK_EQ(form.items[0].children[0].dataPath, u"Объект.Товары.Способ");
    CHECK_EQ(form.items[0].children[1].dataPath, u"Объект.Товары.TotalСумма");
    CHECK_EQ(form.items[0].children[2].dataPath, u"Объект.Товары.Номенклатура.Code");
    CHECK_EQ(form.items[2].dataPath, u"Items.Товары.CurrentData.Комментарий");
    CHECK_EQ(form.items[3].dataPath, u"Items.ТаблицаУслуг.CurrentData.СуммаСНДС");
}

V8_TEST(form_binary_dynamic_list_field_names) {
    // Поле динамического списка адресуется номером (`{2,{1},{53}}`), а имя
    // поля лежит в таблице настроек реквизита: `FieldsMapItemId<N>` →
    // `FieldsMapItemName<N>`.  Без неё путь колонки собирался из имени
    // элемента, и модель расходилась с выгрузкой: «ИтогоИзрасходовано»
    // вместо «СуммаИзрасходовано», «Номер» вместо «Number», «Дата» вместо
    // «Date», «Ссылка» вместо «Ref» — 58 строк на 40 формах `Documents`
    // УТ 11.5.22 (ADR-0220).
    const std::vector<std::pair<std::u16string, std::u16string>> settings = {
        {u"QueryText", stringValue(u"")},
        {u"MainTable", u"{\"#\",fc01b5df-97fe-449b-83d4-218a090e681e,"
                       u"9de71b46-e9bf-4b0b-8f3c-4abcd6a385dd}"},
        {u"FieldsMapItemId0", numberValue(3)},
        {u"FieldsMapItemName0", stringValue(u"Number")},
        {u"FieldsMapItemSecondaryName0", stringValue(u"Номер")},
        // У платформы второй комплект ключей написан с опечаткой; значения
        // у него те же.
        {u"FiledsMapItemId0", numberValue(3)},
        {u"FiledsMapItemName0", stringValue(u"Number")},
        {u"FieldsMapItemId1", numberValue(53)},
        {u"FieldsMapItemName1", stringValue(u"СуммаИзрасходовано")},
        {u"FieldsMapItemId2", numberValue(400)},
        {u"FieldsMapItemName2",
         stringValue(u"СпособОтраженияРасхожденийПредставление")},
        {u"FieldsMapItemId3", numberValue(558)},
        {u"FieldsMapItemName3", stringValue(u"СпособОтраженияРасхождений")},
    };
    const std::vector<std::u16string> attributes = {
        dynamicListAttributeEntry(1, u"Список", u"Список", settings),
    };
    const std::vector<std::u16string> items = {
        tableItemWithPath(
            1, u"Список", u"{1,{1}}",
            {// Стандартное поле списка: имя элемента — «Номер», поле — «Number».
             fieldItem(2, u"Номер", 2, u"Номер", 1, true, {}, u"{2,{1},{3}}"),
             // Имя элемента — имя отображения, поле списка — другое.
             fieldItem(3, u"ИтогоИзрасходовано", 2, u"", 1, true, {},
                       u"{2,{1},{53}}"),
             // Имя элемента совпадает с другой колонкой списка: путь берётся
             // по номеру поля, а не по имени.
             fieldItem(4, u"СпособОтраженияРасхожденийПредставление", 2, u"", 1,
                       true, {}, u"{2,{1},{558}}"),
             // Номера нет в таблице — имя элемента остаётся, как до ADR-0220.
             fieldItem(5, u"НеизвестноеПоле", 2, u"", 1, true, {},
                       u"{2,{1},{999}}")}),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.attributes.size(), std::size_t{1});
    if (form.attributes.size() != 1u || form.items.size() != 1u ||
        form.items[0].children.size() != 4u) {
        return;
    }
    // Таблица полей прочитана из настроек: номер поля, затем имя.
    CHECK_EQ(form.attributes[0].columns.size(), std::size_t{4});
    if (form.attributes[0].columns.size() == 4u) {
        CHECK_EQ(form.attributes[0].columns[0].id, 3);
        CHECK_EQ(form.attributes[0].columns[0].name, u"Number");
        CHECK_EQ(form.attributes[0].columns[1].id, 53);
        CHECK_EQ(form.attributes[0].columns[1].name, u"СуммаИзрасходовано");
        CHECK_EQ(form.attributes[0].columns[3].id, 558);
        CHECK_EQ(form.attributes[0].columns[3].name, u"СпособОтраженияРасхождений");
    }
    CHECK_EQ(form.items[0].children[0].dataPath, u"Список.Number");
    CHECK_EQ(form.items[0].children[1].dataPath, u"Список.СуммаИзрасходовано");
    CHECK_EQ(form.items[0].children[2].dataPath, u"Список.СпособОтраженияРасхождений");
    CHECK_EQ(form.items[0].children[3].dataPath, u"Список.НеизвестноеПоле");

    // Подпись колонки, как и у выгрузки, берётся из реквизита объекта по
    // имени поля списка: «СуммаИзрасходовано» → «Израсходовано», а у
    // стандартного «Number» реквизита в списке нет — подписи нет.
    v8::form::ObjectInfo info;
    info.kind = u"Document";
    info.name = u"АвансовыйОтчет";
    v8::form::ObjectAttribute spent;
    spent.name = u"СуммаИзрасходовано";
    spent.synonym = u"Израсходовано";
    spent.kind = v8::form::ValueKind::Number;
    info.attributes.push_back(spent);
    v8::form::applyObjectInfo(info, &form);
    CHECK(form.items[0].children[0].synonym.empty());
    CHECK_EQ(form.items[0].children[1].synonym, u"Израсходовано");
    CHECK(form.items[0].children[1].valueKind == v8::form::ValueKind::Number);
}


V8_TEST(form_binary_standard_period_field_paths) {
    // Поле стандартного периода (`v8:StandardPeriod`) адресует часть периода
    // номером: `{2,{2},{1}}` — `StartDate`, `{2,{2},{2}}` — `EndDate`,
    // `{2,{2},{0}}` — `Variant`.  Записи колонок у такого реквизита нет —
    // состав полей задаёт платформа, поэтому разбор формы ставит их сам, а
    // путь получается как у выгрузки: `Период.StartDate` вместо `Период`
    // (три строки модели на 40 формах `Documents` УТ 11.5.22, ADR-0220).
    const std::vector<std::u16string> attributes = {
        attributeEntryWithType(2, u"Период", u"Период",
                               u"{\"Pattern\",{\"#\",2fdc88ec-7c9b-43cd-8ba5-873f043bdd88}}"),
    };
    const std::vector<std::u16string> items = {
        fieldItem(1, u"ПериодДатаНачала", 2, u"с", 1, true, {}, u"{2,{2},{1}}"),
        fieldItem(2, u"ПериодДатаОкончания", 2, u"по", 1, true, {}, u"{2,{2},{2}}"),
        fieldItem(3, u"ПериодВариант", 2, u"Период", 1, true, {}, u"{2,{2},{0}}"),
        // Поле самого реквизита: пути колонки нет, подпись — синоним.
        fieldItem(4, u"ПериодЗаголовок", 1, u"", 1, true, {}, u"{1,{2}}"),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.attributes.size(), std::size_t{1});
    if (form.attributes.size() != 1u || form.items.size() != 4u) {
        return;
    }
    CHECK_EQ(form.attributes[0].typeHint, u"v8:StandardPeriod");
    CHECK_EQ(form.attributes[0].columns.size(), std::size_t{3});
    CHECK_EQ(form.items[0].dataPath, u"Период.StartDate");
    CHECK_EQ(form.items[1].dataPath, u"Период.EndDate");
    CHECK_EQ(form.items[2].dataPath, u"Период.Variant");
    CHECK_EQ(form.items[3].dataPath, u"Период");
    // Поле части периода подписи реквизита не берёт — у него своя подпись.
    CHECK(form.items[0].synonym.empty());
    CHECK(form.items[1].synonym.empty());
    CHECK_EQ(form.items[3].synonym, u"Период");
}

V8_TEST(form_binary_group_kinds_match_dump_model) {
    // Двоичная запись хранит командные панели и подменю теми же кодами вида
    // группы, а модель выгрузки их различает по виду элемента: `<Popup>` —
    // кнопка с `popup`, `<AutoCommandBar>` — `AutoCommandBar`, `<CommandBar>` —
    // группа вида 9.  Выравнивание кодов делает модель одной у обоих разборов:
    // 180 строк из 203 расходившихся на 40 формах `Documents` УТ 11.5.22
    // приходились ровно на эти три вида (124 подменю, 46 автопанелей,
    // 10 командных панелей; ADR-0221).
    const std::vector<std::u16string> items = {
        // Панель таблицы: вид группы 9 — автокомандная панель.
        groupItem(1, u"СписокКоманднаяПанель", 9, u"", {}),
        // Командная панель, объявленная в форме: в записи вид 0.
        groupItem(2, u"КомандыЗаполнения", 0, u"Команды заполнения",
                  {buttonItem(3, u"Оформить", u"Оформить")}),
        // Подменю: вид 1, дети — кнопки.
        groupItem(4, u"ПодменюПечать", 1, u"Печать",
                  {buttonItem(5, u"КнопкаПечати", u"Печать")}),
        // Обычная группа вида 5 остаётся группой.
        groupItem(6, u"ГруппаШапки", 5, u"Шапка", {}),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, {}),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{4});
    if (form.items.size() != 4u) {
        return;
    }
    CHECK(form.items[0].type == v8::form::ItemType::AutoCommandBar);
    CHECK_EQ(form.items[0].groupKind, 9);
    // Командная панель становится группой вида 9 — как у выгрузки.
    CHECK(form.items[1].type == v8::form::ItemType::Group);
    CHECK_EQ(form.items[1].groupKind, 9);
    CHECK_EQ(form.items[1].children.size(), std::size_t{1});
    // Подменю — кнопка с выпадающим списком, без вида группы.
    CHECK(form.items[2].type == v8::form::ItemType::Button);
    CHECK(form.items[2].popup);
    CHECK_EQ(form.items[2].groupKind, -1);
    CHECK_EQ(v8::form::itemKindTitle(form.items[2]), u"Подменю");
    CHECK(form.items[3].type == v8::form::ItemType::Group);
    CHECK_EQ(form.items[3].groupKind, 5);
    CHECK_EQ(v8::form::itemKindTitle(form.items[3]), u"Обычная группа");
}

V8_TEST(object_info_standard_attribute_synonyms) {
    // Подписи стандартных реквизитов: у документа номер подписан «Номер», у
    // колонки номера строки табличной части — «Номер строки».  В описании
    // объекта этих реквизитов нет, а пути приходят по-разному: из базы — кодом
    // `-2`, из выгрузки — именем `Number`/`LineNumber`.  Правило в
    // `applyItem` теперь одно для обоих разборов: до него у базы синоним был,
    // а у выгрузки оставалось имя элемента (23 строки модели на 40 формах
    // `Documents` УТ 11.5.22, ADR-0222).
    v8::form::Form form;
    v8::form::Item number;
    number.type = v8::form::ItemType::Field;
    number.dataPath = u"Объект.Number";
    v8::form::Item rowNumber;
    rowNumber.type = v8::form::ItemType::Field;
    rowNumber.dataPath = u"Объект.Товары.LineNumber";
    rowNumber.name = u"ТоварыНомерСтроки";
    v8::form::Item date;
    date.type = v8::form::ItemType::Field;
    date.dataPath = u"Объект.Date";
    form.items = {number, rowNumber, date};

    v8::form::ObjectInfo info;
    info.kind = u"Document";
    info.name = u"АктВыполненныхРабот";
    v8::form::ObjectAttribute goods;
    goods.name = u"Товары";
    info.tabularSections = {goods};
    v8::form::applyObjectInfo(info, &form);

    CHECK_EQ(form.items[0].synonym, u"Номер");
    CHECK(form.items[0].valueKind == v8::form::ValueKind::String);
    CHECK_EQ(form.items[1].synonym, u"Номер строки");
    CHECK_EQ(form.items[1].standardColumn, -2);
    // Дата синонима не получает: платформа подписывает её заголовком поля.
    CHECK(form.items[2].synonym.empty());
    CHECK(form.items[2].valueKind == v8::form::ValueKind::Date);

    // Справочник: код — «Код», номером он не подписывается.
    v8::form::Form catalog;
    v8::form::Item code;
    code.type = v8::form::ItemType::Field;
    code.dataPath = u"Объект.Code";
    catalog.items = {code};
    v8::form::ObjectInfo catalogInfo;
    catalogInfo.kind = u"Catalog";
    catalogInfo.name = u"Номенклатура";
    v8::form::applyObjectInfo(catalogInfo, &catalog);
    CHECK(catalog.items[0].synonym.empty());
}

V8_TEST(form_xml_group_representation_default_is_weak) {
    // Вид группы в выгрузке: тега `<Representation>` нет — «слабое» (Weak),
    // явный `<Representation>None</Representation>` — «нет», `Normal` —
    // «обычное».  Замер 40 форм `Documents` УТ 11.5.22: 624 группы с явным
    // `None` пришли из записи с кодом 0, 14 без тега — с кодом 2, 10 с
    // `Normal` — с кодом 3; группы без тега ни разу не пришли с кодом 0, значит
    // умолчание платформы — «слабое», и прежнее «нет» давало 14 строк модели
    // (ADR-0223).
    const std::u16string formXml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform"
      xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <UsualGroup name="ГруппаПоУмолчанию" id="1"/>
        <UsualGroup name="ГруппаБезРамки" id="2">
            <Representation>None</Representation>
        </UsualGroup>
        <UsualGroup name="ГруппаОбычная" id="3">
            <Representation>Normal</Representation>
        </UsualGroup>
        <UsualGroup name="ГруппаСильная" id="4">
            <Representation>Strong</Representation>
        </UsualGroup>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(formXml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{4});
    if (form.items.size() != 4u) {
        return;
    }
    CHECK(form.items[0].representation == v8::form::GroupRepresentation::Weak);
    CHECK(form.items[1].representation == v8::form::GroupRepresentation::None);
    CHECK(form.items[2].representation == v8::form::GroupRepresentation::Normal);
    CHECK(form.items[3].representation == v8::form::GroupRepresentation::Strong);
}

V8_TEST(object_info_nested_reference_attribute_paths) {
    // Вложенный реквизит поля ссылочного типа: двоичная запись адресует его
    // GUID-ом реквизита чужого объекта (`Объект.<guid Банка>.<guid Города>`), и
    // имя есть только в метаданных объекта-цели.  Замер 40 форм `Catalogs` УТ
    // 11.5.22: 60 таких путей, до правки все оставались GUID-ами (ADR-0227).
    v8::form::ObjectInfo info;
    info.kind = u"Catalog";
    info.name = u"БанковскиеСчетаОрганизаций";
    v8::form::ObjectAttribute bank;
    bank.guid = u"dfe34051-239d-4487-9094-f4621e4b1a0c";
    bank.name = u"Банк";
    bank.typeName = u"СправочникСсылка.Банки";
    bank.kind = v8::form::ValueKind::Reference;
    info.attributes.push_back(bank);
    // Табличная часть нужна, чтобы проверить: код `-2` у реквизита ссылочного
    // типа — не номер строки, и синоним «Номер строки» такому полю не ставится.
    v8::form::ObjectAttribute goods;
    goods.guid = u"aaaaaaaa-1111-1111-1111-111111111111";
    goods.name = u"Товары";
    info.tabularSections.push_back(goods);

    v8::form::ObjectReference reference;
    reference.typeName = u"СправочникСсылка.Банки";
    reference.kind = u"Catalog";
    v8::form::ObjectAttribute city;
    city.guid = u"40bed47b-7754-4a70-b51a-47385fd46e83";
    city.name = u"Город";
    reference.attributes.push_back(city);
    info.references.push_back(reference);

    const std::u16string prefix = u"Объект.dfe34051-239d-4487-9094-f4621e4b1a0c.";
    v8::form::Item path;
    path.type = v8::form::ItemType::Field;
    path.fieldKind = v8::form::FieldKind::Input;
    path.dataPath = prefix + u"40bed47b-7754-4a70-b51a-47385fd46e83";
    v8::form::Item code;
    code.type = v8::form::ItemType::Field;
    code.fieldKind = v8::form::FieldKind::Input;
    code.dataPath = prefix + u"-2";
    v8::form::Item description;
    description.type = v8::form::ItemType::Field;
    description.fieldKind = v8::form::FieldKind::Input;
    description.dataPath = prefix + u"-3";
    v8::form::Form form;
    form.items = {path, code, description};

    v8::form::applyObjectInfo(info, &form);
    CHECK_EQ(form.items[0].dataPath, u"Объект.Банк.Город");
    CHECK_EQ(form.items[1].dataPath, u"Объект.Банк.Code");
    CHECK_EQ(form.items[2].dataPath, u"Объект.Банк.Description");
    // Подпись вложенного реквизита платформа не выводит: у выгрузки путь
    // `Объект.Банк.Code` тоже без синонима.
    CHECK(form.items[1].synonym.empty());
    CHECK_EQ(form.items[1].standardColumn, 0);

    // У документа те же коды значат другое: `-2` — номер, `-3` — дата.
    v8::form::ObjectInfo document;
    document.kind = u"Document";
    document.name = u"РеализацияТоваровУслуг";
    v8::form::ObjectAttribute contractor;
    contractor.guid = u"bbbbbbbb-2222-2222-2222-222222222222";
    contractor.name = u"Контрагент";
    contractor.typeName = u"СправочникСсылка.Контрагенты";
    contractor.kind = v8::form::ValueKind::Reference;
    document.attributes.push_back(contractor);
    v8::form::ObjectReference counterparties;
    counterparties.typeName = u"СправочникСсылка.Контрагенты";
    counterparties.kind = u"Document";
    document.references.push_back(counterparties);
    const std::u16string documentPrefix =
        u"Объект.bbbbbbbb-2222-2222-2222-222222222222.";
    v8::form::Item number;
    number.type = v8::form::ItemType::Field;
    number.fieldKind = v8::form::FieldKind::Input;
    number.dataPath = documentPrefix + u"-2";
    v8::form::Item date;
    date.type = v8::form::ItemType::Field;
    date.fieldKind = v8::form::FieldKind::Input;
    date.dataPath = documentPrefix + u"-3";
    v8::form::Form documentForm;
    documentForm.items = {number, date};
    v8::form::applyObjectInfo(document, &documentForm);
    CHECK_EQ(documentForm.items[0].dataPath, u"Объект.Контрагент.Number");
    CHECK_EQ(documentForm.items[1].dataPath, u"Объект.Контрагент.Date");
}

V8_TEST(object_info_nested_reference_without_metadata_keeps_path) {
    // Описания объекта-цели нет (форма открыта из одного `Form.xml`) — путь
    // остаётся как пришёл: выдуманное имя хуже видимого GUID-а.
    v8::form::ObjectInfo info;
    info.kind = u"Catalog";
    info.name = u"БанковскиеСчетаОрганизаций";
    v8::form::ObjectAttribute bank;
    bank.guid = u"dfe34051-239d-4487-9094-f4621e4b1a0c";
    bank.name = u"Банк";
    bank.typeName = u"СправочникСсылка.Банки";
    info.attributes.push_back(bank);

    v8::form::Item path;
    path.type = v8::form::ItemType::Field;
    path.fieldKind = v8::form::FieldKind::Input;
    path.dataPath =
        u"Объект.dfe34051-239d-4487-9094-f4621e4b1a0c.40bed47b-7754-4a70-b51a-47385fd46e83";
    v8::form::Form form;
    form.items = {path};
    v8::form::applyObjectInfo(info, &form);
    CHECK_EQ(form.items[0].dataPath,
             u"Объект.dfe34051-239d-4487-9094-f4621e4b1a0c.40bed47b-7754-4a70-b51a-47385fd46e83");
}

V8_TEST(form_binary_standard_command_caption_ignores_number_suffix) {
    // Имя элемента формы уникально, и вторая кнопка поиска получает номер:
    // «ФормаНайти1» в «Настройке отчетов для расшифровки»
    // (`ВариантыАнализаЦелевыхПоказателей`, УТ 11.5.22).  Вид команды у обеих
    // кнопок `Find`, поэтому подпись — «Найти», а не имя элемента (ADR-0227).
    const std::vector<std::u16string> items = {
        buttonItemFlags(1, u"ФормаНайти", u"", true, true, 3, kZeroGuid),
        buttonItemFlags(2, u"ФормаНайти1", u"", true, true, 3, kZeroGuid),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(0, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{2});
    if (form.items.size() != 2u) {
        return;
    }
    CHECK_EQ(form.items[0].title, u"Найти");
    CHECK_EQ(form.items[1].title, u"Найти");
    CHECK_EQ(form.items[1].commandName, u"Form.StandardCommand.Find");
}

V8_TEST(form_binary_table_title_location) {
    // Положение заголовка таблицы — поле сразу после имени: у «Остатков
    // бонусных баллов» с `<TitleLocation>Top</TitleLocation>` там 3, у таблицы
    // без тега — 0 (`None`).  Умолчание у таблицы не `Auto`, как у поля: из 910
    // таблиц справочников УТ 11.5.22 явное `None` не встречается ни разу
    // (ADR-0227).
    const std::vector<std::u16string> items = {
        tableItemWithTitleLocation(1, u"ОстаткиБаллов", 3),
        tableItemWithTitleLocation(2, u"ЦеновыеГруппы", 0),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(0, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{2});
    if (form.items.size() != 2u) {
        return;
    }
    CHECK(form.items[0].titleLocation == v8::form::TitleLocation::Top);
    CHECK(form.items[1].titleLocation == v8::form::TitleLocation::None);
}

V8_TEST(form_xml_table_title_location_default_is_none) {
    // Тег `<TitleLocation>` в выгрузке не пишется, когда значение равно
    // умолчанию: у таблицы это `None`, у поля — `Auto`.  Замер 910 таблиц
    // справочников УТ 11.5.22: явное `None` не встречается ни разу, `Auto` (7)
    // и `Top` (27) записаны; двоичная запись у таблиц без тега хранит 0
    // (ADR-0227).
    const std::u16string formXml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform"
      xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <Table name="ТаблицаСЗаголовком" id="1">
            <TitleLocation>Top</TitleLocation>
        </Table>
        <Table name="Список" id="2"/>
        <InputField name="Поле" id="3"/>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(formXml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{3});
    if (form.items.size() != 3u) {
        return;
    }
    CHECK(form.items[0].titleLocation == v8::form::TitleLocation::Top);
    CHECK(form.items[1].titleLocation == v8::form::TitleLocation::None);
    CHECK(form.items[2].titleLocation == v8::form::TitleLocation::Auto);
}

V8_TEST(form_binary_report_main_attribute_root) {
    // Главный реквизит формы отчёта называется `Отчет`, а не `Объект`: в 25
    // формах `Reports` УТ 11.5.22 корень `Отчет` встречается 40 раз, `Объект` —
    // ни разу.  Двоичная запись адресует главный реквизит без имени, поэтому
    // разбор собирает путь от `Объект.` и переименовывает корень после всех
    // проходов (ADR-0228).
    const std::vector<std::u16string> items = {
        fieldItem(1, u"НачалоПериода", 2, u"", 1, true, {},
                  u"{2,{1},{0,11111111-2222-3333-4444-555555555555}}"),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(0, {}),
                    listSection(0, {}));
    v8::form::Form report;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &report, &error, u"Report"));
    CHECK(error.empty());
    CHECK_EQ(report.items.size(), std::size_t{1});
    if (report.items.size() != 1u) {
        return;
    }
    // Без описания объекта путь остаётся GUID-ом, но корень уже отчёта.
    CHECK_EQ(report.items[0].dataPath, u"Отчет.11111111-2222-3333-4444-555555555555");

    // С описанием объекта имя подставляется, и корень сохраняется.
    v8::form::ObjectInfo info;
    info.kind = u"Отчет";
    info.name = u"НаличиеСчетовФактур";
    v8::form::ObjectAttribute period;
    period.guid = u"11111111-2222-3333-4444-555555555555";
    period.name = u"НачалоПериода";
    period.synonym = u"Начало периода";
    info.attributes.push_back(period);
    v8::form::applyObjectInfo(info, &report);
    CHECK_EQ(report.items[0].dataPath, u"Отчет.НачалоПериода");
    CHECK_EQ(report.items[0].synonym, u"Начало периода");

    // У документа корень тот же, что и раньше.
    v8::form::Form document;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &document, &error, u"Document"));
    CHECK_EQ(document.items[0].dataPath, u"Объект.11111111-2222-3333-4444-555555555555");
}

V8_TEST(form_xml_report_paths_resolve_like_binary) {
    // Выгрузка отчёта пишет тот же путь с корнем `Отчет`, и описание объекта
    // подставляется так же, как у двоичной формы: иначе поле отчёта теряло
    // синоним («Начало периода») и подпись (ADR-0228).
    const std::u16string formXml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform"
      xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <InputField name="НачалоПериода" id="1">
            <DataPath>Отчет.11111111-2222-3333-4444-555555555555</DataPath>
        </InputField>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(formXml, &form, &error));
    CHECK(error.empty());
    v8::form::ObjectInfo info;
    info.kind = u"Отчет";
    info.name = u"НаличиеСчетовФактур";
    v8::form::ObjectAttribute period;
    period.guid = u"11111111-2222-3333-4444-555555555555";
    period.name = u"НачалоПериода";
    period.synonym = u"Начало периода";
    info.attributes.push_back(period);
    v8::form::applyObjectInfo(info, &form);
    CHECK_EQ(form.items[0].dataPath, u"Отчет.НачалоПериода");
    CHECK_EQ(form.items[0].synonym, u"Начало периода");
}

V8_TEST(form_binary_value_list_columns) {
    // Список значений (`v8:ValueListType`): состав колонок задаёт платформа,
    // поле адресует колонку номером — 0 «Значение», 1 «Представление»,
    // 2 «Пометка».  Замер двух форм УТ 11.5.22: «Выбор видов документов»
    // обработки «Взаимодействие МП ЭПД» (`{2,{1},{2}}` — пометка,
    // `{2,{1},{0}}` — значение) и «Настройка полей» отчёта «Поиск
    // контрагентов» (`{2,{2},{2}}` — пометка, `{2,{2},{1}}` — представление);
    // без таблицы колонок путь оставался пустым (ADR-0229).
    const std::vector<std::u16string> attributes = {
        attributeEntryWithType(1, u"СписокВидовДокументов", u"Список видов документов",
                               u"{\"Pattern\",{\"#\",4772b3b4-f4a3-49c0-a1a5-8cb5961511a3}}"),
        attributeEntryWithType(2, u"Поля", u"Поля",
                               u"{\"Pattern\",{\"#\",4772b3b4-f4a3-49c0-a1a5-8cb5961511a3}}"),
    };
    const std::vector<std::u16string> items = {
        fieldItem(1, u"СписокВидовДокументовПометка", 1, u"", 1, true, {}, u"{2,{1},{2}}"),
        fieldItem(2, u"СписокВидовДокументовЗначение", 1, u"", 1, true, {}, u"{2,{1},{0}}"),
        fieldItem(3, u"ПоляПредставление", 1, u"", 1, true, {}, u"{2,{2},{1}}"),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.attributes.size(), std::size_t{2});
    if (form.attributes.size() != 2u || form.items.size() != 3u) {
        return;
    }
    CHECK_EQ(form.attributes[0].typeHint, u"v8:ValueListType");
    CHECK_EQ(form.attributes[0].columns.size(), std::size_t{3});
    CHECK_EQ(form.attributes[0].columns[0].name, u"Value");
    CHECK_EQ(form.attributes[0].columns[1].name, u"Presentation");
    CHECK_EQ(form.attributes[0].columns[2].name, u"Check");
    CHECK(form.attributes[0].columns[2].kind == v8::form::ValueKind::Boolean);
    CHECK_EQ(form.items[0].dataPath, u"СписокВидовДокументов.Check");
    CHECK_EQ(form.items[1].dataPath, u"СписокВидовДокументов.Value");
    CHECK_EQ(form.items[2].dataPath, u"Поля.Presentation");
}

V8_TEST(form_binary_settings_composer_paths) {
    // Компоновщик настроек отчёта: двоичный путь
    // `{4,{1},{0,b9754f01-…},{0},{1}}` соответствует выгрузке
    // `Отчет.SettingsComposer.Settings.Filter`, а пятый отрезок — поле
    // элемента отбора, порядка или условного оформления (10000 «Use» и
    // далее).  Номера сняты с форм «Форма отчёта» отчёта «Наличие счетов
    // фактур» и «Форма настроек» отчёта «Контактная информация» УТ 11.5.22
    // (ADR-0229).
    const std::u16string composer = u"{0,b9754f01-29e9-11d6-a3c7-0050bae0a776}";
    const std::vector<std::u16string> items = {
        tableItemWithPath(1, u"Отборы", u"{4,{1}," + composer + u",{0},{1}}", {}),
        fieldItem(2, u"ОтборыЛевоеЗначение", 1, u"", 1, true, {},
                  u"{5,{1}," + composer + u",{0},{1},{10002}}"),
        fieldItem(3, u"Сортировка", 1, u"", 1, true, {},
                  u"{4,{1}," + composer + u",{0},{3}}"),
        fieldItem(4, u"УсловноеОформлениеОформление", 1, u"", 1, true, {},
                  u"{5,{1}," + composer + u",{0},{4},{10001}}"),
        // Неизмеренный номер обрывает путь: выдуманного имени не появляется.
        fieldItem(5, u"ОтборыНеизвестное", 1, u"", 1, true, {},
                  u"{5,{1}," + composer + u",{0},{1},{99999}}"),
        // Доступные поля отбора — нулевой номер у элемента отбора.
        fieldItem(6, u"КомпоновщикНастроекНастройкиОтборДоступныеПоляОтбора", 1, u"", 1,
                  true, {}, u"{5,{1}," + composer + u",{0},{1},{0}}"),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(0, {}),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error, u"Report"));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{6});
    if (form.items.size() != 6u) {
        return;
    }
    CHECK_EQ(form.items[0].dataPath, u"Отчет.SettingsComposer.Settings.Filter");
    CHECK_EQ(form.items[1].dataPath, u"Отчет.SettingsComposer.Settings.Filter.LeftValue");
    CHECK_EQ(form.items[2].dataPath, u"Отчет.SettingsComposer.Settings.Order");
    CHECK_EQ(form.items[3].dataPath,
             u"Отчет.SettingsComposer.Settings.ConditionalAppearance.Appearance");
    CHECK(form.items[4].dataPath.empty());
    CHECK_EQ(form.items[5].dataPath,
             u"Отчет.SettingsComposer.Settings.Filter.FilterAvailableFields");
}

V8_TEST(form_binary_settings_composer_of_form_attribute) {
    // Компоновщик настроек, объявленный реквизитом формы (обработка
    // «Выгрузка базы товаров ВТСД» УТ 11.5.22): путь `{3,{3},{0},{1}}` —
    // номер реквизита (`<Attribute name="КомпоновщикНастроек" id="3">`), затем
    // «Настройки» (0) и «Отбор» (1); выгрузка пишет
    // `КомпоновщикНастроек.Settings.Filter`.  Имя реквизита подставляется,
    // когда раздел реквизитов прочитан (ADR-0229).
    const std::vector<std::u16string> attributes = {
        attributeEntryWithType(3, u"КомпоновщикНастроек", u"Компоновщик настроек",
                               u"{\"Pattern\",{\"#\",cab0d12b-3c88-4993-8edc-8c3827cadc7d}}"),
    };
    const std::vector<std::u16string> items = {
        fieldItem(1, u"Отбор", 1, u"", 1, true, {}, u"{3,{3},{0},{1}}"),
        // Реквизита с таким номером в форме нет — путь очищается.
        fieldItem(2, u"Отбор2", 1, u"", 1, true, {}, u"{3,{9},{0},{1}}"),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.attributes.size(), std::size_t{1});
    CHECK_EQ(form.items.size(), std::size_t{2});
    if (form.items.size() != 2u) {
        return;
    }
    CHECK_EQ(form.items[0].dataPath, u"КомпоновщикНастроек.Settings.Filter");
    CHECK(form.items[1].dataPath.empty());
}

V8_TEST(form_binary_standard_command_by_reference_guid) {
    // Кнопка со стандартной командой записана ссылкой `{0,GUID}`, и имя
    // элемента о команде не говорит: «Отмена» в форме «Отправка приглашения»
    // и «КомандаЗакрытьОдиночная» в «Регистрации организаций» (обработка
    // «Бизнес-сеть» УТ 11.5.22) — это `Form.StandardCommand.Close`.  По
    // хвосту имени вид не находился, и подписью становилось имя элемента;
    // GUID снят замером 34 форм, у каждой пары вид один и тот же (ADR-0229).
    const std::vector<std::u16string> items = {
        buttonItemFlags(1, u"Отмена", u"", true, true, 0,
                        u"3772996b-41f4-4c47-a5a8-ea397db424ae"),
        buttonItemFlags(2, u"КомандаЗакрытьОдиночная", u"", true, true, 0,
                        u"3772996b-41f4-4c47-a5a8-ea397db424ae"),
        buttonItemFlags(3, u"ФормаСправка", u"", true, true, 0,
                        u"39bb0fe9-771d-4dd5-8a6e-2d16984523af"),
        // Незнакомый GUID: вид ищется по имени, как раньше.
        buttonItemFlags(4, u"ФормаНайти", u"", true, true, 0, kZeroGuid),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(0, {}),
                    listSection(0, {}));
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{4});
    if (form.items.size() != 4u) {
        return;
    }
    CHECK_EQ(form.items[0].title, u"Закрыть");
    CHECK_EQ(form.items[1].title, u"Закрыть");
    CHECK_EQ(form.items[0].commandName, u"Form.StandardCommand.Close");
    CHECK_EQ(form.items[2].title, u"Справка");
    CHECK_EQ(form.items[3].title, u"Найти");
}

V8_TEST(form_binary_unlimited_string_form_attribute) {
    // Запись типа реквизита формы отличает строку неограниченной длины от
    // строки с длиной: `{"Pattern",{"S"}}` — без квалификатора (выгрузка:
    // `xs:string` с `<v8:Length>0</v8:Length>`), `{"S",12,1}` — с длиной.
    // Поле «Вариант заполнения» обработки «Выгрузка базы товаров ВТСД»
    // записано ровно `{"S"}`; разбор из базы считал его обычной строкой и
    // рисовал однострочное поле 25 px там, где выгрузка давала многострочное
    // 85 px (ADR-0230).
    const std::vector<std::u16string> attributes = {
        attributeEntryWithType(1, u"ВариантЗаполнения", u"Вариант заполнения",
                               u"{\"Pattern\",{\"S\"}}"),
        attributeEntryWithType(2, u"Код", u"Код", u"{\"Pattern\",{\"S\",12,1}}"),
    };
    const std::vector<std::u16string> items = {
        fieldItem(1, u"ВариантЗаполнения", 2, u"", 1, true, {}, u"{1,{1}}"),
        fieldItem(2, u"Код", 2, u"", 1, true, {}, u"{1,{2}}"),
    };
    const std::u16string payload =
        formPayload(4, formHeader(u"", true, 1, items), u"", listSection(4, attributes),
                    listSection(0, {}));

    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseForm(utf8Bytes(payload), &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.attributes.size(), std::size_t{2});
    if (form.attributes.size() != 2u || form.items.size() != 2u) {
        return;
    }
    CHECK(form.attributes[0].kind == v8::form::ValueKind::UnlimitedString);
    CHECK(form.attributes[1].kind == v8::form::ValueKind::String);
    // Вид значения переносится в поле, многострочность — нет: её отрисовка
    // спрашивает у реквизита, как и при разборе выгрузки.
    CHECK(form.items[0].valueKind == v8::form::ValueKind::UnlimitedString);
    CHECK(form.items[1].valueKind == v8::form::ValueKind::String);
    CHECK(!form.items[0].multiLine);
    CHECK_EQ(form.items[0].dataPath, u"ВариантЗаполнения");
}

V8_TEST(form_xml_formatted_title_unescapes_angle_brackets) {
    // Форматированный заголовок пишет скобку самого текста дважды:
    // `<b><<ДатаСервиса>></>` — это полужирное `<ДатаСервиса>`.  Так записана
    // надпись «Срок действия 1СПАРК Риски заканчивается <ДатаСервиса> года.»
    // формы списка «Справки СПАРК Риски», и двоичная запись той же формы
    // хранит ровно этот текст.  Прежний разбор снимал всё от `<` до `>` и
    // оставлял «… заканчивается > года.», из-за чего отличались и модель, и
    // раскладка формы (ADR-0230).
    const std::u16string xml = uR"(<?xml version="1.0" encoding="UTF-8"?>
<Form xmlns="http://v8.1c.ru/8.3/xcf/logform" xmlns:v8="http://v8.1c.ru/8.1/data/core">
    <ChildItems>
        <LabelDecoration name="ДекорацияТекстУведомления" id="96">
            <Title formatted="true">
                <v8:item>
                    <v8:lang>ru</v8:lang>
                    <v8:content>Срок действия 1СПАРК Риски заканчивается &lt;b&gt;&lt;&lt;ДатаСервиса&gt;&gt;&lt;/&gt; года.</v8:content>
                </v8:item>
            </Title>
        </LabelDecoration>
        <LabelDecoration name="ДекорацияСсылка" id="97">
            <Title formatted="true">
                <v8:item>
                    <v8:lang>ru</v8:lang>
                    <v8:content>&lt;link ОтсканироватьОтгружаемуюПродукцию&gt;Отсканировать алкогольную продукцию&lt;/&gt;</v8:content>
                </v8:item>
            </Title>
        </LabelDecoration>
    </ChildItems>
</Form>)";
    v8::form::Form form;
    std::u16string error;
    CHECK(v8::form::parseFormXml(xml, &form, &error));
    CHECK(error.empty());
    CHECK_EQ(form.items.size(), std::size_t{2});
    if (form.items.size() != 2u) {
        return;
    }
    CHECK_EQ(form.items[0].title,
             u"Срок действия 1СПАРК Риски заканчивается <ДатаСервиса> года.");
    CHECK_EQ(form.items[1].title, u"Отсканировать алкогольную продукцию");
}
