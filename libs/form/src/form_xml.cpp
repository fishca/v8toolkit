#include "v8/form/form.h"

#include "form_fonts.h"
#include "form_platform_columns.h"

#include "v8/base/string_utils.h"
#include "v8/xml/document.h"
#include "v8/xml/node.h"

#include <algorithm>
#include <functional>
#include <optional>

namespace v8::form {

namespace {

using v8::xml::Node;

const Node* elementChild(const Node* parent, std::u16string_view localName) {
    if (parent == nullptr) {
        return nullptr;
    }
    for (const std::unique_ptr<Node>& child : parent->children()) {
        if (child->kind() == xml::NodeKind::Element && child->localName() == localName) {
            return child.get();
        }
    }
    return nullptr;
}

std::u16string elementText(const Node* parent, std::u16string_view localName) {
    const Node* child = elementChild(parent, localName);
    return child != nullptr ? child->textContent() : std::u16string();
}

/// Текст форматированного значения (`<Title formatted="true">`) в том виде,
/// в каком его показывает платформа: разметка (`<link …>`, `<fontsize …>`,
/// `<b>`, `<i>`) снята, остаётся только текст.  Так выгрузка записывает
/// заголовок надписи «Оплата:       <fontsize 6>  </>» и ссылку
/// «<link ОтсканироватьОтгружаемуюПродукцию>Отсканировать алкогольную
/// продукцию</>»: запись базы хранит только текст (ADR-0224).
///
/// Угловая скобка в самом тексте записывается дважды: `<b><<ДатаСервиса>></>`
/// — это полужирное `<ДатаСервиса>`.  Двоичная запись той же надписи (форма
/// списка «Справки СПАРК Риски») хранит `<ДатаСервиса>` без разметки, поэтому
/// разбор выгрузки обязан снимать ровно одну скобку из пары: прежняя проверка
/// «съедала» всё от `<` до ближайшего `>`, и в заголовке оставалось
/// «… заканчивается > года.» (ADR-0230).
std::u16string formattedTextToPlain(std::u16string_view markup) {
    std::u16string plain;
    plain.reserve(markup.size());
    for (std::size_t i = 0; i < markup.size(); ++i) {
        const char16_t ch = markup[i];
        const bool doubled = i + 1 < markup.size() && markup[i + 1] == ch;
        if ((ch == u'<' || ch == u'>') && doubled) {
            plain += ch;
            ++i;
            continue;
        }
        if (ch != u'<') {
            plain += ch;
            continue;
        }
        // Тег начинается с латинской буквы или косой черты; всё остальное —
        // текст (скобка в паре уже обработана выше).
        const std::size_t close = markup.find(u'>', i + 1);
        const bool tag =
            close != std::u16string_view::npos && close > i + 1 &&
            ((markup[i + 1] >= u'a' && markup[i + 1] <= u'z') ||
             (markup[i + 1] >= u'A' && markup[i + 1] <= u'Z') ||
             markup[i + 1] == u'/');
        if (!tag) {
            // Не тег: незакрытая угловая скобка остаётся текстом.
            plain += ch;
            continue;
        }
        i = close;
    }
    return plain;
}

/// Текст первого `<v8:content>` внутри локализованного значения.  Строка
/// выравнивается так же, как её читает двоичная запись: заголовок страницы
/// «Отбор по организациям » в выгрузке приходит с хвостовым пробелом, а база
/// его не хранит (ADR-0224).
std::u16string localized(const Node* node, bool formatted = false) {
    if (node == nullptr) {
        return {};
    }
    if (node->attributeValue(u"formatted") == u"true") {
        formatted = true;
    }
    for (const std::unique_ptr<Node>& child : node->children()) {
        if (child->kind() != xml::NodeKind::Element) {
            continue;
        }
        if (child->localName() == u"content") {
            std::u16string text = child->textContent();
            if (formatted) {
                text = formattedTextToPlain(text);
            }
            return normalizeFormText(text);
        }
        std::u16string nested = localized(child.get(), formatted);
        if (!nested.empty()) {
            return nested;
        }
    }
    return {};
}

std::u16string titleOf(const Node* node) {
    return localized(elementChild(node, u"Title"));
}

bool boolOf(const Node* node, std::u16string_view name, bool fallback) {
    const Node* child = elementChild(node, name);
    if (child == nullptr) {
        return fallback;
    }
    const std::u16string text = child->textContent();
    return text == u"true" || text == u"1";
}

/// Флаг, у которого отсутствие тега значимо: -1 — тега нет, 0 — false,
/// 1 — true.  Так отличаются умолчания платформы (`DropListButton`,
/// `OpenButton`) от явно выключенных.
std::int8_t flagOf(const Node* node, std::u16string_view name) {
    const Node* child = elementChild(node, name);
    if (child == nullptr) {
        return -1;
    }
    const std::u16string text = child->textContent();
    return text == u"true" || text == u"1" ? 1 : 0;
}

/// Выравнивание из Form.xml: -1 — тега нет, 0 — левое, 1 — центр,
/// 2 — правое.  `GroupHorizontalAlign`, `HorizontalAlign` и `VerticalAlign`
/// используют одни и те же имена значений.
int alignmentOf(const Node* node, std::u16string_view name) {
    const std::u16string value = elementText(node, name);
    if (value == u"Left" || value == u"Top") {
        return 0;
    }
    if (value == u"Center") {
        return 1;
    }
    if (value == u"Right" || value == u"Bottom") {
        return 2;
    }
    return -1;
}

/// Отступ внутри группы: номер из записи по слову выгрузки — замер 8.3.27
/// (ADR-0185): `None` — 1, `Half` — 2, `Single` — 3, `OneAndHalf` — 4,
/// `Double` — 5.  -1 — тега нет.
int spacingOf(const Node* node, std::u16string_view name) {
    const std::u16string value = elementText(node, name);
    if (value == u"None") {
        return 1;
    }
    if (value == u"Half") {
        return 2;
    }
    if (value == u"Single") {
        return 3;
    }
    if (value == u"OneAndHalf") {
        return 4;
    }
    if (value == u"Double") {
        return 5;
    }
    return -1;
}

/// «Через интервал»: 0 — использовать, 1 — не использовать (ADR-0185).
int throughAlignOf(const Node* node) {
    const std::u16string value = elementText(node, u"ThroughAlign");
    if (value == u"Use") {
        return 0;
    }
    if (value == u"DontUse") {
        return 1;
    }
    return -1;
}

/// Ширина колонок группы: `Equal` — 1, `LeftWide` — 2, `LeftWidest` — 3,
/// `LeftNarrow` — 4, `LeftNarrowest` — 5 (ADR-0185).
int childItemsWidthOf(const Node* node) {
    const std::u16string value = elementText(node, u"ChildItemsWidth");
    if (value == u"Equal") {
        return 1;
    }
    if (value == u"LeftWide") {
        return 2;
    }
    if (value == u"LeftWidest") {
        return 3;
    }
    if (value == u"LeftNarrow") {
        return 4;
    }
    if (value == u"LeftNarrowest") {
        return 5;
    }
    return -1;
}

/// Выравнивание детей: `None` — 1, `ItemsLeftTitlesLeft` — 2,
/// `ItemsRightTitlesLeft` — 3, `ItemsRightTitlesRight` — 5,
/// `TitlesLeftDataAuto` — 6 (ADR-0185).
int childrenAlignOf(const Node* node) {
    const std::u16string value = elementText(node, u"ChildrenAlign");
    if (value == u"None") {
        return 1;
    }
    if (value == u"ItemsLeftTitlesLeft") {
        return 2;
    }
    if (value == u"ItemsRightTitlesLeft") {
        return 3;
    }
    if (value == u"ItemsRightTitlesRight") {
        return 5;
    }
    if (value == u"TitlesLeftDataAuto") {
        return 6;
    }
    return -1;
}

/// Представление подсказки: `None` — 1, `Balloon` — 2, `Button` — 3,
/// `ShowTop` — 5, `ShowLeft` — 6, `ShowBottom` — 7, `ShowRight` — 8 (ADR-0185).
int toolTipRepresentationOf(const Node* node) {
    const std::u16string value = elementText(node, u"ToolTipRepresentation");
    if (value == u"None") {
        return 1;
    }
    if (value == u"Balloon") {
        return 2;
    }
    if (value == u"Button") {
        return 3;
    }
    if (value == u"ShowTop") {
        return 5;
    }
    if (value == u"ShowLeft") {
        return 6;
    }
    if (value == u"ShowBottom") {
        return 7;
    }
    if (value == u"ShowRight") {
        return 8;
    }
    return -1;
}

int intOf(const Node* node, std::u16string_view name, int fallback) {    const Node* child = elementChild(node, name);
    if (child == nullptr) {
        return fallback;
    }
    const std::u16string text = child->textContent();
    if (text.empty()) {
        return fallback;
    }
    int value = 0;
    bool digits = false;
    for (const char16_t ch : text) {
        if (ch < u'0' || ch > u'9') {
            break;
        }
        value = value * 10 + static_cast<int>(ch - u'0');
        digits = true;
    }
    return digits ? value : fallback;
}

/// Положение заголовка.  У поля и группы тег отсутствует, когда значение
/// равно умолчанию «Авто»; у таблицы умолчание — «Нет»: из 910 таблиц
/// справочников УТ 11.5.22 явное `None` не встречается ни разу, а `Auto` и
/// `Top` записаны, и двоичная запись у таблиц без тега хранит 0 (замер
/// ADR-0227).
TitleLocation titleLocationOf(const Node* node,
                              TitleLocation fallback = TitleLocation::Auto) {
    const std::u16string value = elementText(node, u"TitleLocation");
    if (value == u"None") {
        return TitleLocation::None;
    }
    if (value == u"Top") {
        return TitleLocation::Top;
    }
    if (value == u"Left") {
        return TitleLocation::Left;
    }
    if (value == u"Right") {
        return TitleLocation::Right;
    }
    if (value == u"Bottom") {
        return TitleLocation::Bottom;
    }
    return fallback;
}

GroupRepresentation representationOf(const Node* node) {
    const std::u16string value = elementText(node, u"Representation");
    if (value == u"None") {
        return GroupRepresentation::None;
    }
    if (value == u"Strong" || value == u"StrongSeparation") {
        return GroupRepresentation::Strong;
    }
    if (value == u"Weak" || value == u"WeakSeparation") {
        return GroupRepresentation::Weak;
    }
    if (value == u"Normal" || value == u"NormalSeparation") {
        return GroupRepresentation::Normal;
    }
    // Тега нет — вид по умолчанию, «слабое» (Weak).  Выгрузка пишет
    // `<Representation>None</Representation>` и у обычных групп: замер 40 форм
    // `Documents` УТ 11.5.22 — 624 группы с явным `None` (в двоичной записи 0),
    // 14 без тега (в записи 2 — «слабое») и 10 с `Normal` (в записи 3); ни одна
    // группа без тега не пришла с кодом 0 (ADR-0223).
    return GroupRepresentation::Weak;
}

/// Подпись кнопки: собственный заголовок, затем словарь стандартных команд,
/// затем имя элемента так, как его читает и двоичная запись.  Хвост пути
/// команды подписью не становится: у неизвестной словарю стандартной команды
/// платформа оставляет кнопке имя элемента
/// («ФормаПоказатьМножественноеВыделение», а не `ShowMultipleSelection`), а у
/// общей команды конфигурации синонима в форме нет вовсе (ADR-0224).
std::u16string buttonTitle(const Node* node, const std::u16string& command) {
    std::u16string title = titleOf(node);
    if (!title.empty()) {
        return title;
    }
    // Вид команды — хвост пути после `StandardCommand.`; словарь подписей
    // общий с двоичным разбором (ADR-0217).
    const std::u16string kind = standardCommandFromPath(command);
    if (!kind.empty()) {
        title = v8::form::standardCommandTitle(kind);
        return title.empty() ? humanTitleFromName(node->attributeValue(u"name")) : title;
    }
    constexpr std::u16string_view kFormCommand = u"Form.Command.";
    if (command.compare(0, kFormCommand.size(), kFormCommand) == 0) {
        // Команда формы: подпись даёт синоним команды из раздела `<Commands>`
        // (его ставит проход ниже), а при пустом синониме — имя команды.
        return {};
    }
    return humanTitleFromName(node->attributeValue(u"name"));
}

void parseItems(const Node* container, std::vector<Item>* out);

Item parseItem(const Node* node);

/// `<Events><Event name="OnChange">Процедура</Event>…</Events>`: имя события
/// платформы и процедура модуля формы.  Пустые записи платформы не пишутся,
/// поэтому пропускаются и здесь (замер ADR-0191).
void parseEvents(const Node* node, std::vector<EventBinding>* out) {
    const Node* events = elementChild(node, u"Events");
    if (events == nullptr || out == nullptr) {
        return;
    }
    for (const std::unique_ptr<Node>& child : events->children()) {
        if (child->kind() != xml::NodeKind::Element ||
            child->localName() != u"Event") {
            continue;
        }
        EventBinding binding;
        binding.name = child->attributeValue(u"name");
        binding.handler = v8::base::trim(child->textContent());
        if (binding.name.empty() || binding.handler.empty()) {
            continue;
        }
        out->push_back(std::move(binding));
    }
}

void parseChildItems(const Node* node, std::vector<Item>* out) {
    // Платформа кладёт `<AutoCommandBar>` и `<CommandBar>` рядом с
    // `<ChildItems>`, до него: панель таблицы («Создать», «Подобрать…»,
    // «Удалить») — дочерний узел таблицы, а не элемент страницы.  Без этого
    // обхода панель не попадала в модель, и над шапкой колонок ничего не
    // рисовалось (ADR-0148).
    for (const std::unique_ptr<Node>& child : node->children()) {
        if (child->kind() != xml::NodeKind::Element) {
            continue;
        }
        const std::u16string local = child->localName();
        if (local != u"AutoCommandBar" && local != u"CommandBar") {
            continue;
        }
        Item item = parseItem(child.get());
        if (item.type != ItemType::Other) {
            out->push_back(std::move(item));
        }
    }
    parseItems(elementChild(node, u"ChildItems"), out);
}

void parseItems(const Node* container, std::vector<Item>* out) {
    if (container == nullptr) {
        return;
    }
    for (const std::unique_ptr<Node>& child : container->children()) {
        if (child->kind() != xml::NodeKind::Element) {
            continue;
        }
        const std::u16string local = child->localName();
        if (local == u"ChildItems") {
            parseItems(child.get(), out);
            continue;
        }
        if (local == u"ContextMenu" || local == u"ExtendedTooltip" ||
            local == u"SearchStringAddition" || local == u"ViewStatusAddition" ||
            local == u"SearchControlAddition" || local == u"Events") {
            continue;
        }
        Item item = parseItem(child.get());
        if (item.type != ItemType::Other) {
            out->push_back(std::move(item));
        }
    }
}

/// Дополнения командной панели: `<SearchStringAddition>` и
/// `<SearchControlAddition>` стоят её детьми — прямо или внутри
/// `<ChildItems>`.  Платформа выводит их в самой панели, поэтому в модели это
/// признаки, как у таблицы; у «Прочих расходов» формы документа авансового
/// отчёта строка поиска записана именно так, и у клиента 8.3.27 на странице
/// «Расходы» поле «Поиск (Ctrl+F)» стоит в панели таблицы (ADR-0211).
void readCommandBarAdditions(const Node* node, Item* item) {
    const auto has = [node](std::u16string_view localName) {
        const Node* childItems = elementChild(node, u"ChildItems");
        return elementChild(node, localName) != nullptr ||
               elementChild(childItems, localName) != nullptr;
    };
    item->hasSearchString = has(u"SearchStringAddition");
    item->hasSearchControl = has(u"SearchControlAddition");
}

/// Ориентация группы из `<Group>` — то же значение, что в поле 27 узла
/// расположения (ADR-0184, замер ADR-0232): 0 — вертикальная, 1 —
/// горизонтальная, 2 — горизонтальная, если помещается (`<Group>` не
/// пишется), 3 — всегда горизонтальная.  Пара 2 и 3 была перепутана, и группа
/// `<Group>AlwaysHorizontal</Group>` раскладывалась «по содержимому»: у
/// «Поиска документа по QR-коду» строка со ссылкой вставала в столбец из
/// выгрузки и в строку из базы.  Тег пишут и обычные группы, и страницы.
/// `false` — тега нет: значения остаются теми, что поставил вызывающий
/// (у страницы — вертикальная).
bool readGroupOrientation(const Node* node, Item* item) {
    const std::u16string group = elementText(node, u"Group");
    if (group.empty()) {
        return false;
    }
    if (group == u"Vertical") {
        item->groupMode = 0;
    } else if (group == u"AlwaysHorizontal") {
        item->groupMode = 3;
    } else if (group == u"HorizontalIfPossible") {
        item->groupMode = 2;
    } else {
        item->groupMode = 1;
    }
    item->orientation = item->groupMode == 0 ? 0 : 1;
    return true;
}

Item parseItem(const Node* node) {
    const std::u16string local = node->localName();
    Item item;
    item.name = node->attributeValue(u"name");
    item.id = node->attributeValue(u"id");
    item.title = titleOf(node);
    item.tooltip = localized(elementChild(node, u"ToolTip"));
    item.dataPath = elementText(node, u"DataPath");
    parseEvents(node, &item.events);
    item.commandName = elementText(node, u"CommandName");
    item.buttonRepresentation = elementText(node, u"Representation");
    item.commandBarButton = elementText(node, u"Type") == u"CommandBarButton";
    item.visible = boolOf(node, u"Visible", true);
    item.enabled = boolOf(node, u"Enabled", true);
    item.readOnly = boolOf(node, u"ReadOnly", false);
    item.multiLine = boolOf(node, u"MultiLine", false);
    item.showTitle = boolOf(node, u"ShowTitle", true);
    item.collapsed = boolOf(node, u"Collapsed", false);
    item.titleLocation = local == u"Table" ? titleLocationOf(node, TitleLocation::None)
                                           : titleLocationOf(node);
    item.widthUnits = intOf(node, u"Width", -1);
    item.heightUnits = intOf(node, u"Height", -1);
    // Платформа пишет `AutoMaxWidth=false` только вместе с `MaxWidth`: это
    // фиксированная максимальная ширина поля (у полей без `Width` она и есть
    // отображаемая ширина — так выглядят «Номер» и «Дата» документа 1С).
    if (elementChild(node, u"MaxWidth") != nullptr) {
        item.hasMaxWidth = true;
        item.maxWidthUnits = intOf(node, u"MaxWidth", -1);
    }
    if (const Node* autoMaxWidth = elementChild(node, u"AutoMaxWidth")) {
        item.hasAutoMaxWidth = true;
        item.autoMaxWidth = autoMaxWidth->textContent() == u"true" ||
                            autoMaxWidth->textContent() == u"1";
    }
    if (const Node* stretch = elementChild(node, u"HorizontalStretch")) {
        item.hasHorizontalStretch = true;
        item.horizontalStretch = stretch->textContent() == u"true" ||
                                 stretch->textContent() == u"1";
    }
    if (const Node* stretch = elementChild(node, u"VerticalStretch")) {
        item.hasVerticalStretch = true;
        item.verticalStretch = stretch->textContent() == u"true" ||
                               stretch->textContent() == u"1";
    }
    item.columnsCount = intOf(node, u"ColumnsCount", intOf(node, u"ColumnCount", 0));
    // Свойства раскладки, которые 1С хранит только в выгрузке: без них
    // подвал формы (серая панель итогов, ссылка «Итого») и поля с кнопками
    // выбора выглядят иначе, чем в платформе.
    item.groupHorizontalAlign = alignmentOf(node, u"GroupHorizontalAlign");
    item.verticalAlign = alignmentOf(node, u"VerticalAlign");
    // `GroupVerticalAlign` — положение элемента в родителе по вертикали;
    // у полей панели итогов 1С задаёт его вместо `VerticalAlign`.
    item.groupVerticalAlign = alignmentOf(node, u"GroupVerticalAlign");
    // У группы `VerticalAlign` — выравнивание содержимого, а не положение
    // в родителе: рендерер раскладывает по нему столбец панели итогов.
    // Подстановка `VerticalAlign` в положение допустима только для неё не
    // группы: у «ГруппаСуммы5» дампа «Авансового отчёта» `<VerticalAlign>Bottom`
    // ставит «Отклонено» во вторую строку панели итогов, а положение группы
    // задаёт `VerticalStretch` (ADR-0214).
    const std::u16string localName = node->localName();
    const bool groupElement = localName == u"UsualGroup" || localName == u"Pages" ||
                              localName == u"Page" || localName == u"CommandBar" ||
                              localName == u"ButtonGroup" || localName == u"ColumnGroup";
    if (item.groupVerticalAlign < 0 && !groupElement) {
        item.groupVerticalAlign = item.verticalAlign;
    }
    item.contentVerticalAlign = item.verticalAlign;
    item.horizontalAlign = alignmentOf(node, u"HorizontalAlign");
    item.backColor = elementText(node, u"BackColor");
    item.textColor = elementText(node, u"TextColor");
    // Свойства обычной группы из записи элемента (замер 8.3.27, ADR-0185):
    // представление подсказки, отступы, «через интервал», левое поле, ширина
    // колонок, выравнивание детей и заголовок свёрнутой группы.  Цвет текста
    // заголовка группы — отдельный тег, а не `TextColor` декорации.
    item.toolTipRepresentation = toolTipRepresentationOf(node);
    item.horizontalSpacing = spacingOf(node, u"HorizontalSpacing");
    item.verticalSpacing = spacingOf(node, u"VerticalSpacing");
    item.throughAlign = throughAlignOf(node);
    item.showLeftMargin = flagOf(node, u"ShowLeftMargin");
    item.childItemsWidth = childItemsWidthOf(node);
    item.childrenAlign = childrenAlignOf(node);
    if (elementText(node, u"ControlRepresentation") == u"Picture") {
        item.controlRepresentation = 1;
    }
    item.collapsedTitle = elementText(node, u"CollapsedRepresentationTitle");
    if (!elementText(node, u"TitleTextColor").empty()) {
        item.textColor = elementText(node, u"TitleTextColor");
    }
    item.titleDataPath = elementText(node, u"TitleDataPath");
    // Свойства группы из замера 8.3.27 (ADR-0186): шрифт заголовка, сочетание
    // клавиш, формат и текущая строка.  Шрифт повторяет `<Font>`: ссылка на
    // элемент стиля с уточнением начертаний или собственный шрифт.
    if (const Node* font = elementChild(node, u"TitleFont")) {
        item.hasTitleFont = true;
        item.titleFont.defined = true;
        item.titleFont.styleRef = font->attributeValue(u"ref");
        item.titleFont.styleItem = font->attributeValue(u"kind") == u"StyleItem";
        item.titleFont.faceName = font->attributeValue(u"faceName");
        item.titleFont.bold = font->attributeValue(u"bold") == u"true";
        item.titleFont.italic = font->attributeValue(u"italic") == u"true";
        item.titleFont.underline = font->attributeValue(u"underline") == u"true";
        item.titleFont.strikeout = font->attributeValue(u"strikeout") == u"true";
        item.titleFont.hasFlags = font->hasAttribute(u"bold") ||
                                  font->hasAttribute(u"italic") ||
                                  font->hasAttribute(u"underline") ||
                                  font->hasAttribute(u"strikeout");
        const std::u16string height = font->attributeValue(u"height");
        if (!height.empty()) {
            const int tenths = detail::fontHeightTenths(height);
            if (tenths > 0) {
                item.titleFont.heightTenths = tenths;
            }
        }
        if (item.titleFont.styleRef == u"0") {
            // Платформа пишет `ref="0"`, когда элемент стиля не найден.
            item.titleFont.styleRef.clear();
        }
    }
    item.shortcut = elementText(node, u"Shortcut");
    // `<Format>` — либо локализованный текст (`<v8:item>`), либо строка формата
    // числового поля; в первом случае платформа пишет вложенный элемент.
    if (const Node* format = elementChild(node, u"Format")) {
        item.format = localized(format);
        if (item.format.empty()) {
            item.format = format->textContent();
        }
    }
    const std::u16string currentRowUse = elementText(node, u"CurrentRowUse");
    item.currentRowUse = currentRowUse == u"Use"      ? 0
                         : currentRowUse == u"DontUse" ? 1
                                                       : 2;
    item.locationInCommandBar = elementText(node, u"LocationInCommandBar");
    item.hyperlink = boolOf(node, u"Hiperlink", boolOf(node, u"Hyperlink", false));
    item.choiceButton = boolOf(node, u"ChoiceButton", false);
    item.choiceButtonInField =
        elementText(node, u"ChoiceButtonRepresentation") == u"ShowInInputField";
    item.dropListButton = flagOf(node, u"DropListButton");
    item.openButton = flagOf(node, u"OpenButton");
    item.listChoiceMode = boolOf(node, u"ListChoiceMode", false);
    item.textEdit = boolOf(node, u"TextEdit", true);
    if (const Node* picture = elementChild(node, u"Picture")) {
        item.picture = picture->textContent();
        if (const Node* ref = elementChild(picture, u"Ref")) {
            item.picture = ref->textContent();
        }
        // `<LoadTransparent>` пишется рядом со ссылкой; у подменю он задаёт
        // прозрачность пиктограммы на кнопке командной панели.
        item.pictureTransparent = boolOf(picture, u"LoadTransparent", false);
    }
    // `<HeaderPicture>` — картинка шапки колонки таблицы: 1С не выводит у
    // поля-картинки подпись (`<TitleLocation>None</TitleLocation>`), а ставит
    // на её место пиктограмму («состояние проверки контрагента» в «Оплате
    // поставщикам»).  Без разбора шапка такой колонки оставалась пустой.
    if (const Node* header = elementChild(node, u"HeaderPicture")) {
        item.headerPicture = header->textContent();
        if (const Node* ref = elementChild(header, u"Ref")) {
            item.headerPicture = ref->textContent();
        }
    }
    // Шрифт элемента: либо ссылка на элемент стиля (`ref="style:…"
    // kind="StyleItem"`), либо собственный шрифт с атрибутами.  Ссылка на
    // элемент стиля не несёт начертаний, поэтому их раскрывает
    // `resolveStyleFonts` по выгрузке элементов стиля.  `height` платформа
    // пишет в пунктах (бывает и `9.8`), а `FontSpec` хранит десятые пункта —
    // так же, как двоичная запись (ADR-0232).
    if (const Node* font = elementChild(node, u"Font")) {
        item.font.defined = true;
        item.font.styleRef = font->attributeValue(u"ref");
        item.font.styleItem = font->attributeValue(u"kind") == u"StyleItem";
        item.font.faceName = font->attributeValue(u"faceName");
        item.font.bold = font->attributeValue(u"bold") == u"true";
        item.font.italic = font->attributeValue(u"italic") == u"true";
        item.font.underline = font->attributeValue(u"underline") == u"true";
        item.font.strikeout = font->attributeValue(u"strikeout") == u"true";
        item.font.hasFlags = font->hasAttribute(u"bold") || font->hasAttribute(u"italic") ||
                             font->hasAttribute(u"underline") ||
                             font->hasAttribute(u"strikeout");
        const std::u16string height = font->attributeValue(u"height");
        if (!height.empty()) {
            const int tenths = detail::fontHeightTenths(height);
            if (tenths > 0) {
                item.font.heightTenths = tenths;
            }
        }
    }
    if (local == u"Button") {
        item.type = ItemType::Button;
        item.defaultButton = boolOf(node, u"DefaultButton", false);
        item.title = buttonTitle(node, item.commandName);
        return item;
    }
    if (local == u"UsualGroup") {
        item.type = ItemType::Group;
        item.groupKind = 5;
        // `<Group>` платформа опускает, когда группа оставлена «как
        // получится»: так «ГруппаПреамбула» (только поля) встаёт в строку, а
        // «ГруппаИтогИЭДО» (вложенные группы) — в столбец.  Ориентацию
        // решает formui::layout::isHorizontal().
        item.groupMode = -1;
        if (!readGroupOrientation(node, &item)) {
            item.orientation = -1;
        }
        const std::u16string behavior = elementText(node, u"Behavior");
        item.behavior = behavior == u"Collapsible" ? GroupBehavior::Collapsible
                         : behavior == u"PopUp"     ? GroupBehavior::PopUp
                                                    : GroupBehavior::Usual;
        item.hasBehavior = true;
        item.representation = representationOf(node);
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"Pages") {
        item.type = ItemType::Group;
        item.groupKind = 3;
        const std::u16string representation = elementText(node, u"PagesRepresentation");
        item.pagesAsTabs = representation != u"None";
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"Page") {
        item.type = ItemType::Group;
        item.groupKind = 4;
        // Страница — вертикальный контейнер, но своё `<Group>` она тоже пишет
        // (в корпусе 8.3.27 `<Group>HorizontalIfPossible</Group>` стоит у трёх
        // страниц, например «ГруппаИндикаторНачалаИсправления» справочника
        // «Виды контактной информации»).  Без чтения тега страница «Ожидание
        // поиска документа» обработки «Поиск документа по QR-коду» оставалась
        // вертикальной, а из базы приходила горизонтальной (orientation 0
        // против 1, ADR-0232).
        item.orientation = 0;
        readGroupOrientation(node, &item);
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"AutoCommandBar") {
        // Именно AutoCommandBar, а не просто Group: от этого зависит
        // отрисовка верхней панели текстом, а вложенных CommandBar — иконками.
        item.type = ItemType::AutoCommandBar;
        item.groupKind = 9;
        item.orientation = 1;
        // Автозаполнение панели стандартными командами: тег есть — значение
        // его, тега нет — платформа достраивает панель (ADR-0204).
        const std::int8_t autofill = flagOf(node, u"Autofill");
        item.hasAutofill = autofill >= 0;
        item.autofill = autofill != 0;
        readCommandBarAdditions(node, &item);
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"CommandBar") {
        item.type = ItemType::Group;
        item.groupKind = 9;
        item.orientation = 1;
        item.commandSource = elementText(node, u"CommandSource");
        const std::int8_t autofill = flagOf(node, u"Autofill");
        item.hasAutofill = autofill >= 0;
        item.autofill = autofill != 0;
        readCommandBarAdditions(node, &item);
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"ButtonGroup") {
        item.type = ItemType::Group;
        item.groupKind = 6;
        item.orientation = 1;
        // Источник команд группы кнопок: `Form`, `FormCommandPanelGlobalCommands`
        // или `Item.<имя>` (замер ADR-0190).
        item.commandSource = elementText(node, u"CommandSource");
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"Popup") {
        item.type = ItemType::Button;
        item.popup = true;
        item.commandSource = elementText(node, u"CommandSource");
        item.title = titleOf(node);
        if (item.title.empty()) {
            item.title = item.name;
        }
        // Вложенные команды подменю: в них живёт «Справка» пункта «Еще»,
        // по которой просмотрщик решает, нужна ли отдельная кнопка «?».
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"Table") {
        item.type = ItemType::Table;
        // Дополнения таблицы (`<SearchStringAddition>`,
        // `<SearchControlAddition>`) стоят соседями `<ChildItems>`: платформа
        // выводит их в панели таблицы, поэтому в модели это признак, а не
        // элемент дерева (ADR-0148).
        item.hasSearchString = elementChild(node, u"SearchStringAddition") != nullptr;
        item.hasSearchControl = elementChild(node, u"SearchControlAddition") != nullptr;
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"ColumnGroup") {
        item.type = ItemType::Group;
        // Вид группы колонок тот же, что у двоичной формы (ADR-0134): по нему
        // рендерер рисует полосу заголовка над колонками таблицы.  Раньше
        // здесь стоял код 8 — вид контекстного меню, и колонки группы
        // выглядели вложенными в меню.
        item.groupKind = 2;
        item.orientation = 0;
        parseChildItems(node, &item.children);
        return item;
    }
    if (local == u"InputField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::Input;
        item.fieldKindCode = 2;
        return item;
    }
    if (local == u"LabelField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::Label;
        item.fieldKindCode = 1;
        return item;
    }
    if (local == u"CheckBoxField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::CheckBox;
        item.fieldKindCode = 3;
        return item;
    }
    if (local == u"PictureField") {
        // Поле-картинка: у колонки таблицы оно рисуется значком без подписи
        // (`<TitleLocation>None</TitleLocation>` + `<HeaderPicture>`), и без
        // этой ветки объявленная колонка пропадала из шапки целиком — в
        // «Оплате поставщикам» форма объявляет признак непроверенного
        // контрагента перед группой входящего документа.
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::Picture;
        item.fieldKindCode = 4;
        return item;
    }
    if (local == u"RadioButtonField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::RadioButton;
        item.fieldKindCode = 5;
        const Node* list = elementChild(node, u"ChoiceList");
        if (list != nullptr) {
            for (const std::unique_ptr<Node>& choice : list->children()) {
                if (choice->kind() != xml::NodeKind::Element) {
                    continue;
                }
                // Платформа хранит подпись варианта внутри
                // `xr:Value/FormChoiceListDesTimeValue/Presentation`, а не
                // прямо в `xr:Item`: у элемента списка стоит пустой
                // `<xr:Presentation/>`.  Без этого переключатели показывали
                // синоним реквизита вместо своих вариантов.
                const Node* value = elementChild(choice.get(), u"Value");
                const Node* presentation =
                    value != nullptr ? elementChild(value, u"Presentation") : nullptr;
                if (presentation == nullptr) {
                    presentation = elementChild(choice.get(), u"Presentation");
                }
                std::u16string text = localized(presentation);
                if (text.empty()) {
                    text = choice->attributeValue(u"Presentation");
                }
                if (!text.empty()) {
                    item.choiceItems.push_back(std::move(text));
                }
            }
        }
        return item;
    }
    if (local == u"CalendarField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::Calendar;
        item.fieldKindCode = 8;
        return item;
    }
    if (local == u"SpreadSheetDocumentField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::SpreadSheetDocument;
        item.fieldKindCode = 6;
        return item;
    }
    if (local == u"FormattedDocumentField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::FormattedDocument;
        item.fieldKindCode = 17;
        return item;
    }
    if (local == u"HTMLDocumentField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::HTMLDocument;
        item.fieldKindCode = 15;
        return item;
    }
    // Редкие виды полей: раньше веток не было, элемент не получал вида, и
    // `parseChildItems` выбрасывал его как `Other` — поле пропадало из модели
    // целиком, вместе со своим местом в раскладке.  В «Банковских счетах
    // организаций» из-за этого не было текстового документа «Текст
    // корреспондента»: соседние флажки сжимались со 287 px до 178, а строки
    // ниже сдвигались на 4 и 8 px; в «Настройке демо-данных» — диаграммы
    // «Диаграмма», от которой левая колонка получала 463 px вместо 88
    // (ADR-0234).  Коды видов — те же, что у платформенных записей:
    // `fieldKindFromCode(7, 9, 10, 11, 14, 20)`.
    if (local == u"TextDocumentField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::TextDocument;
        item.fieldKindCode = 7;
        return item;
    }
    if (local == u"ProgressBarField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::ProgressBar;
        item.fieldKindCode = 9;
        return item;
    }
    if (local == u"TrackBarField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::TrackBar;
        item.fieldKindCode = 10;
        return item;
    }
    if (local == u"ChartField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::Chart;
        item.fieldKindCode = 11;
        return item;
    }
    if (local == u"GraphicalSchemaField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::GraphicalSchema;
        item.fieldKindCode = 14;
        return item;
    }
    if (local == u"PDFDocumentField") {
        item.type = ItemType::Field;
        item.fieldKind = FieldKind::PDFDocument;
        item.fieldKindCode = 20;
        return item;
    }
    if (local == u"LabelDecoration" || local == u"PictureDecoration" ||
        local == u"Decoration") {
        item.type = ItemType::Decoration;
        // Подпись `PictureDecoration` платформа не выводит: если картинки нет,
        // декорация остаётся пустой, а не текстом.
        item.pictureDecoration = local == u"PictureDecoration";
        return item;
    }
    return item;
}

/// Колонки платформенных реквизитов формы заполняются так же, как при разборе
/// двоичной записи: состав задаёт платформа, и ни один формат не хранит имён
/// (`v8:ValueListType` — `Value`/`Presentation`/`Check`, `v8:StandardPeriod` —
/// `Variant`/`StartDate`/`EndDate`, `dcsset:SettingsComposer` —
/// `UserSettings`).  Без этого поля выгрузки оставались без вида значения:
/// пометка списка рисовалась бы текстовым полем вместо флажка (ADR-0230).
void fillPlatformColumns(Attribute* attribute) {
    if (attribute->typeHint == u"v8:ValueListType") {
        detail::fillValueListColumns(attribute);
    } else if (attribute->typeHint == u"v8:StandardPeriod") {
        detail::fillStandardPeriodColumns(attribute);
    } else if (attribute->typeHint == u"dcsset:SettingsComposer") {
        detail::fillSettingsComposerColumns(attribute);
    }
}

Attribute parseXmlAttribute(const Node* node) {
    Attribute attribute;
    attribute.name = node->attributeValue(u"name");
    attribute.synonym = titleOf(node);
    attribute.isMain = boolOf(node, u"MainAttribute", false);
    attribute.multiLine = boolOf(node, u"MultiLine", false);
    const Node* type = elementChild(node, u"Type");
    if (type != nullptr) {
        int length = -1;
        if (const Node* qualifiers = elementChild(type, u"StringQualifiers")) {
            if (const Node* lengthNode = elementChild(qualifiers, u"Length")) {
                length = 0;
                for (const char16_t ch : lengthNode->textContent()) {
                    if (ch < u'0' || ch > u'9') {
                        break;
                    }
                    length = length * 10 + static_cast<int>(ch - u'0');
                }
            }
        }
        for (const std::unique_ptr<Node>& typeChild : type->children()) {
            if (typeChild->kind() != xml::NodeKind::Element) {
                continue;
            }
            // Тип реквизита формы: `<Type>` или `<TypeSet>` у определяемого.
            if (typeChild->localName() == u"Type" ||
                typeChild->localName() == u"TypeSet") {
                attribute.typeHint = typeChild->textContent();
                attribute.kind = valueKindFromTypeName(attribute.typeHint, length);
                break;
            }
        }
    }
    if (const Node* columns = elementChild(node, u"Columns")) {
        for (const std::unique_ptr<Node>& child : columns->children()) {
            if (child->kind() == xml::NodeKind::Element &&
                child->localName() == u"Column") {
                attribute.columns.push_back(parseXmlAttribute(child.get()));
            }
        }
    }
    if (const Node* useAlways = elementChild(node, u"UseAlways")) {
        for (const std::unique_ptr<Node>& child : useAlways->children()) {
            if (child->kind() != xml::NodeKind::Element ||
                child->localName() != u"Field") {
                continue;
            }
            const std::u16string field = v8::base::trim(child->textContent());
            if (!field.empty()) {
                attribute.useAlwaysFields.push_back(field);
            }
        }
    }
    // Колонки платформенного реквизита: разбор выгрузки ставит те же имена и
    // виды, что и двоичная запись.
    fillPlatformColumns(&attribute);
    return attribute;
}

std::u16string lastSegment(std::u16string_view text) {
    const std::size_t dot = text.find_last_of(u'.');
    return std::u16string(dot == std::u16string_view::npos ? text
                                                           : text.substr(dot + 1));
}

/// Подпись элемента из реквизита формы.
///
/// В выгрузке `<Title>` пишется только там, где заголовок отличается от
/// синонима реквизита, — у надписи «Валюта» его нет вовсе.  Двоичная форма
/// синоним берёт из записи реквизита своими номерами (`applyFormAttribute`),
/// а выгрузка оставалась без него, и раскладка считала надпись местом под
/// значение (`isValueLabel`): она пропадала из таблицы раскладки, хотя из базы
/// стояла подписью 49 px.  Вид значения и многострочность здесь не ставятся:
/// их форма всегда спрашивает у реквизита при отрисовке (`fieldValueKind`,
/// `fieldMultiLine`), а поле элемента — то, что объявлено у самого поля.
void applyAttributeSynonym(const Attribute& attribute, Item* item) {
    if (item->synonym.empty() && !attribute.synonym.empty()) {
        item->synonym = attribute.synonym;
    }
}

/// Заголовки и синонимы из схемы формы: подпись колонки лежит в
/// реквизите-таблице, подпись кнопки — в описании команды, а подпись поля
/// стоит в реквизите формы, не в самом элементе.
void applySchemaInfo(Form* form) {
    const auto fillTable = [form](Item* table) {
        if (table->dataPath.empty()) {
            return;
        }
        for (const Attribute& attribute : form->attributes) {
            if (!v8::base::equalsIgnoreCase(attribute.name, table->dataPath)) {
                continue;
            }
            // Колонки лежат и в «Группе колонок» (`ColumnGroup`): обход идёт
            // по всему поддереву таблицы, иначе поля внутри группы оставались
            // с именем элемента в шапке — «ТаблицаДокументовЗакупкиСумма»
            // вместо «Сумма» (ADR-0217).
            std::function<void(std::vector<Item>*)> walk;
            walk = [&attribute, &walk](std::vector<Item>* items) {
                for (Item& column : *items) {
                    if (column.type == ItemType::Table) {
                        continue;
                    }
                    if (column.type == ItemType::Field ||
                        column.type == ItemType::Column) {
                        const std::u16string key =
                            lastSegment(column.dataPath.empty() ? column.name
                                                                : column.dataPath);
                        for (const Attribute& schema : attribute.columns) {
                            if (!v8::base::equalsIgnoreCase(schema.name, key)) {
                                continue;
                            }
                            if (column.title.empty() && !schema.synonym.empty()) {
                                column.title = schema.synonym;
                            }
                            applyAttributeSynonym(schema, &column);
                            break;
                        }
                    }
                    walk(&column.children);
                }
            };
            walk(&table->children);
            return;
        }
    };
    const std::function<void(Item&, bool)> visit = [&](Item& item, bool insideTable) {
        if (item.type == ItemType::Table) {
            fillTable(&item);
        }
        // Поля и группы верхнего уровня адресуют реквизит формы путём, а не
        // номером: без этого шага подпись бралась бы только из `<Title>`.
        if (!insideTable && item.type != ItemType::Table && !item.dataPath.empty()) {
            for (const Attribute& schema : form->attributes) {
                if (v8::base::equalsIgnoreCase(schema.name, item.dataPath)) {
                    applyAttributeSynonym(schema, &item);
                    break;
                }
            }
        }
        if (item.type == ItemType::Button) {
            const std::u16string command = lastSegment(item.commandName);
            if (!command.empty()) {
                for (const Command& schema : form->commands) {
                    if (!v8::base::equalsIgnoreCase(schema.name, command)) {
                        continue;
                    }
                    // Собственный заголовок кнопки синоним команды не
                    // перебивает: «Заполнить по основаниям» в выгрузке стоит
                    // тегом `<Title>`, хотя у команды синоним «По основаниям»;
                    // запись базы хранит подпись кнопки (ADR-0224).
                    if (item.title.empty()) {
                        item.title = schema.synonym.empty()
                                         ? humanTitleFromName(schema.name)
                                         : schema.synonym;
                    }
                    // Сочетание клавиш у выгрузки записано у команды: меню
                    // «Еще» показывает его справа от подписи кнопки
                    // («Провести и закрыть» — Ctrl+Enter, ADR-0213).
                    if (item.shortcut.empty() && !schema.shortcut.empty()) {
                        item.shortcut = schema.shortcut;
                    }
                    // Кнопка с `Representation=Picture` рисует картинку
                    // команды: собственной у неё нет.
                    if (item.picture.empty() && !schema.picture.empty() &&
                        item.buttonRepresentation != u"Text") {
                        item.picture = schema.picture;
                        item.pictureTransparent = schema.pictureTransparent;
                    }
                    break;
                }
            }
        }
        for (Item& child : item.children) {
            visit(child, insideTable || item.type == ItemType::Table);
        }
    };
    for (Item& item : form->items) {
        visit(item, false);
    }
}

}  // namespace

bool parseFormXml(std::u16string_view xmlText, Form* form, std::u16string* error) {
    if (form == nullptr) {
        if (error != nullptr) {
            *error = u"Не передан результат разбора формы";
        }
        return false;
    }
    *form = Form{};
    const std::optional<xml::XmlDocument> document = xml::XmlDocument::parse(xmlText);
    if (!document.has_value()) {
        if (error != nullptr) {
            *error = u"XML формы не разобран";
        }
        return false;
    }
    const Node* root = document->documentElement();
    if (root == nullptr || root->localName() != u"Form") {
        if (error != nullptr) {
            *error = u"Корневой элемент не Form";
        }
        return false;
    }
    form->title = titleOf(root);
    // Заголовок окна: `<AutoTitle>false</AutoTitle>`.  Платформа пишет тег
    // только для выключенного автозаголовка (замер ADR-0197).
    form->autoTitle = boolOf(root, u"AutoTitle", true);
    // Положение командной панели: `None`, `Top`, `Bottom`; для «Авто» тега нет.
    const std::u16string commandBar = elementText(root, u"CommandBarLocation");
    if (!commandBar.empty()) {
        int location = 1;
        if (commandBarLocationFromWord(commandBar, &location)) {
            form->commandBarLocation = location;
        }
    }
    // События самой формы стоят отдельным `<Events>` рядом с `<AutoCommandBar>`.
    parseEvents(root, &form->events);

    // `<VerticalScroll>` — свойство самой формы; у групп и страниц своей
    // прокрутки в формате нет (см. docs/internal/1c-form-and-mxl.md).  Слова
    // выгрузки 8.3.27 — `auto`, `use`, `useIfNecessary`, `useWithoutStretch`;
    // тег отсутствует для `auto` (замер ADR-0197).
    const std::u16string scroll = elementText(root, u"VerticalScroll");
    if (!scroll.empty()) {
        ScrollPolicy policy = ScrollPolicy::Auto;
        if (scrollPolicyFromWord(scroll, &policy)) {
            form->verticalScroll = policy;
        }
    }

    // Порядок важен: AutoCommandBar в XML стоит до ChildItems, и в превью он
    // должен остаться первой строкой.
    for (const std::unique_ptr<Node>& child : root->children()) {
        if (child->kind() != xml::NodeKind::Element) {
            continue;
        }
        const std::u16string local = child->localName();
        if (local == u"AutoCommandBar" || local == u"CommandBar") {
            Item item = parseItem(child.get());
            if (item.type != ItemType::Other) {
                form->items.push_back(std::move(item));
            }
        } else if (local == u"ChildItems") {
            parseItems(child.get(), &form->items);
        }
    }

    if (const Node* attributes = elementChild(root, u"Attributes")) {
        for (const std::unique_ptr<Node>& child : attributes->children()) {
            if (child->kind() != xml::NodeKind::Element ||
                child->localName() != u"Attribute") {
                continue;
            }
            form->attributes.push_back(parseXmlAttribute(child.get()));
        }
    }
    if (const Node* commands = elementChild(root, u"Commands")) {
        for (const std::unique_ptr<Node>& child : commands->children()) {
            if (child->kind() != xml::NodeKind::Element ||
                child->localName() != u"Command") {
                continue;
            }
            Command command;
            command.name = child->attributeValue(u"name");
            command.synonym = titleOf(child.get());
            // Имя процедуры-обработчика команды в выгрузке платформы.
            command.action = elementText(child.get(), u"Action");
            // Сочетание клавиш записано у команды, а не у кнопки: меню «Еще»
            // показывает его справа от подписи («Записать» — Ctrl+S,
            // «Провести и закрыть» — Ctrl+Enter, ADR-0213).
            command.shortcut = elementText(child.get(), u"Shortcut");
            // `<Picture>` команды: кнопка с `Representation=Picture` рисует
            // её, хотя собственной картинки не хранит.
            if (const Node* picture = elementChild(child.get(), u"Picture")) {
                command.picture = picture->textContent();
                if (const Node* ref = elementChild(picture, u"Ref")) {
                    command.picture = ref->textContent();
                }
                command.pictureTransparent = boolOf(picture, u"LoadTransparent", false);
            }
            form->commands.push_back(std::move(command));
        }
    }
    applySchemaInfo(form);
    return true;
}

} // namespace v8::form
