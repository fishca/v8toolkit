#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "v8/metadata/form_events.h"

namespace v8::form {

/// Обработчик события элемента формы: `<Events><Event name="OnChange">имя
/// процедуры</Event></Events>` в XML-выгрузке и пара `GUID события` + имя
/// процедуры в двоичной записи (замер ADR-0191).  Тип общий с писателем
/// двоичной формы (`FormItemUpdate`), поэтому объявлен в библиотеке метаданных.
using EventBinding = v8::metadata::FormEventBinding;

/// Kind of one managed-form element.  The value is derived from the element
/// class code 1C writes before the element name; the codes are grouped into
/// families that differ between platform builds (see the parser comments and
/// FormReader in qtv8reader).
enum class ItemType {
    Other,
    Group,
    Field,
    Button,
    Table,
    Decoration,
    Column,
    Search,
    AutoCommandBar,
};

/// Kind of the value of an object metadata attribute.  `Form.xml` stores only
/// the layout: whether an input field is a date editor, a drop-down of enum
/// values or a multiline text is decided by the type of the attribute the
/// field points to (see parseObjectInfoXml / applyObjectInfo).
enum class ValueKind {
    Unknown,
    String,
    UnlimitedString,
    Date,
    Boolean,
    Number,
    Reference,
    Enum,
};

/// Kind of a field, from the integer immediately before the element name.
/// The values are the platform class numbers, confirmed against Form.xml on
/// 583 fields of 26 forms in qtv8reader.
enum class FieldKind {
    Unknown = 0,
    Label = 1,
    Input = 2,
    CheckBox = 3,
    Picture = 4,
    RadioButton = 5,
    SpreadSheetDocument = 6,
    TextDocument = 7,
    Calendar = 8,
    ProgressBar = 9,
    TrackBar = 10,
    Chart = 11,
    GraphicalSchema = 14,
    HTMLDocument = 15,
    FormattedDocument = 17,
    Planner = 19,
    PDFDocument = 20,
};

/// Position of the element caption (TitleLocation in Form.xml).  The numbers
/// are the values of the form serialization.
enum class TitleLocation {
    None = 0,
    Auto = 1,
    Left = 2,
    Top = 3,
    Right = 4,
    Bottom = 5,
};

/// Group frame (Representation in Form.xml).
enum class GroupRepresentation {
    None = 0,
    Strong = 1,
    Weak = 2,
    Normal = 3,
};

/// Group behaviour (Behavior in Form.xml).
enum class GroupBehavior {
    Usual = 0,
    Collapsible = 1,
    PopUp = 2,
};

/// Шрифт элемента формы из `<Font>` Form.xml.  Платформа пишет либо ссылку на
/// элемент стиля (`ref="style:ЗаголовкиСтрокШрифт" kind="StyleItem"`) — тогда
/// начертания и размер знает только конфигурация, — либо собственный шрифт с
/// атрибутами `faceName`, `height` и начертаниями.  Ссылка и флаги хранятся
/// вместе: у ссылки на стиль флаги уточняют начертания поверх элемента стиля.
struct FontSpec {
    /// `style:Имя` для шрифта-элемента стиля; пусто у собственного шрифта.
    std::u16string styleRef;
    /// `faceName` собственного шрифта; пусто — семейство берётся из стиля.
    std::u16string faceName;
    /// `height` в десятых пункта (120 — 12 pt); -1 — размер не задан.
    int heightTenths = -1;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strikeout = false;
    /// Записаны ли начертания: у ссылки на элемент стиля их может не быть, и
    /// тогда начертания берутся у стиля, а не сбрасываются в «обычный».
    bool hasFlags = false;
    /// Атрибут `kind="StyleItem"`: шрифт целиком задан элементом стиля.
    bool styleItem = false;
    /// В форме есть `<Font>`: иначе элемент наследует шрифт родителя.
    bool defined = false;
};

/// One element of a managed form: a group, a field, a button, a table or a
/// decoration.  Хранится то, что нужно просмотрщику: заголовки, путь к данным,
/// геометрия, цвета, картинка с представлением, шрифт и привязка к командам.
struct Item {
    ItemType type = ItemType::Other;
    /// Element class code from the form serialization (22 — group, 37 — field,
    /// 31 — button, 48..55 — table, ...).  Kept for diagnostics.
    int typeCode = 0;
    /// Group kind (3 — pages, 4 — page, 5 — usual group, 6 — button group,
    /// 9 — command bar, ...); -1 when the element is not a group or the code
    /// is absent.
    int groupKind = -1;
    int fieldKindCode = 0;
    FieldKind fieldKind = FieldKind::Unknown;
    /// 1 — horizontal, 0 — vertical; -1 — not set (the platform default is
    /// horizontal for a usual group).
    int orientation = -1;
    /// Group orientation mode from the layout record {23|28|29,...}: 0 —
    /// vertical, 1 — horizontal, 2 — horizontal if it fits, 3 — always
    /// horizontal; -1 when the element is not a group or the field is absent.
    int groupMode = -1;
    std::u16string name;
    /// Атрибут `id` из XML-выгрузки — стабильный ключ для правки элемента.
    std::u16string id;
    /// Номер элемента в двоичной записи (`.1` = `{номер, GUID коллекции}`);
    /// -1 у элемента, прочитанного из XML.  На него ссылаются источник команд
    /// группы кнопок и пути к данным (замер ADR-0190).
    int binaryId = -1;
    std::u16string title;
    std::u16string tooltip;
    /// Путь к данным: `Объект.ОплатаПоставщикам`, `Список.СуммаОтклонено`.
    /// Двоичная запись адресует реквизиты объекта UUID (`{2,{1},{0,guid}}`),
    /// стандартные реквизиты — номерами; имена подставляет `applyObjectInfo`,
    /// когда описание объекта загружено, поэтому после него путь совпадает с
    /// путём XML-выгрузки (ADR-0218).
    std::u16string dataPath;
    /// Номера из двоичного DataPath: `{1,{12}}` — поле реквизита формы,
    /// `{2,{16},{52}}` — колонка таблицы значений (реквизит и колонка).
    /// По ним подпись поля и заголовок колонки берутся из реквизитов формы;
    /// -1 — путь записан ссылкой на реквизит объекта метаданных.
    int attributeId = -1;
    int columnId = -1;
    /// Команда кнопки (`Form.StandardCommand.WriteAndClose`) и ссылка на
    /// картинку из XML-выгрузки.
    std::u16string commandName;
    /// Номер команды формы из двоичной записи кнопки: `{12, GUID коллекции}`.
    /// Подписи у кнопки командной панели в форме нет — 1С берёт её из
    /// синонима команды, поэтому без ссылки панель остаётся пустой; -1 —
    /// ссылки нет или команда взята из XML по имени.
    int commandId = -1;
    /// GUID из той же ссылки.  У команды формы он один на всю коллекцию
    /// (`{12, 409b9a53-…}`), у стандартной команды платформы — свой у каждой
    /// (`{3, c0519548-…}` — «Найти»).  Без GUID номер 3 попадал в первую
    /// команду формы с тем же номером, и кнопка «Найти» подписывалась
    /// «Исключить строки» (ADR-0217).
    std::u16string commandRefGuid;
    /// Картинка элемента: `StdPicture.Print` (стандартная пиктограмма
    /// платформы) или `CommonPicture.Отчеты` (общая картинка конфигурации).
    /// Двоичная форма пишет общую картинку GUID-ом, поэтому до
    /// `applyPictureNames` значение выглядит как `CommonPicture.<guid>`.
    std::u16string picture;
    /// `LoadTransparent` картинки: у пиктограмм команд платформа ставит его,
    /// чтобы фон кнопки просвечивал через белые поля значка.
    bool pictureTransparent = false;
    /// `<HeaderPicture>` колонки таблицы: у поля-картинки
    /// (`<TitleLocation>None</TitleLocation>`) платформа рисует в шапке
    /// пиктограмму, а не подпись.  В «Оплате поставщикам» так подписана
    /// колонка-значок «ЭтоНекорректныйКонтрагент».
    std::u16string headerPicture;
    /// `<Representation>` кнопки: Picture, PictureAndText, Text, …
    std::u16string buttonRepresentation;
    /// Декорация-картинка (`PictureDecoration`): подпись у неё платформа не
    /// выводит никогда — только растр, поэтому пустая картинка не занимает
    /// места, а заголовок остаётся подсказкой.
    bool pictureDecoration = false;
    /// Шрифт элемента (`<Font>`); `defined` ложно, если шрифт наследуется.
    FontSpec font;
    /// `<Type>CommandBarButton</Type>` — кнопка командной панели; вложенные
    /// панели 1С рисует пиктограммами, а не текстом.
    bool commandBarButton = false;
    bool showTitle = true;
    bool visible = true;
    TitleLocation titleLocation = TitleLocation::Auto;
    GroupRepresentation representation = GroupRepresentation::None;
    GroupBehavior behavior = GroupBehavior::Usual;
    bool hasBehavior = false;
    bool collapsed = false;
    bool enabled = true;
    bool readOnly = false;
    /// `<MultiLine>true</MultiLine>` — поле ввода рисуется многострочным.
    bool multiLine = false;
    bool defaultButton = false;
    /// Кнопка с подменю (Popup): в командной панели 1С рисуется иконкой.
    bool popup = false;
    /// Число колонок горизонтальной группы (`ColumnsCount` в XML); 0 — не
    /// задано, элементы идут одной строкой.
    int columnsCount = 0;
    /// Горизонтальное выравнивание содержимого группы в родителе
    /// (`GroupHorizontalAlign`): -1 — не задано, 0 — левое, 1 — по центру,
    /// 2 — правое.  Ссылка «Итого» подвала прижата к правому краю.
    int groupHorizontalAlign = -1;
    /// Вертикальное выравнивание элемента в горизонтальном ряду
    /// (`VerticalAlign`): -1 — не задано, 0 — верх, 1 — центр, 2 — низ.
    /// Так «Отклонено» стоит в нижней строке панели итогов.
    int verticalAlign = -1;
    /// Выравнивание группы в родителе по вертикали (`GroupVerticalAlign`):
    /// -1 — не задано, 0 — верх, 1 — центр, 2 — низ.  Двоичная форма пишет
    /// это свойство в «хвосте» записи элемента, XML — тегом; оно главнее
    /// `VerticalAlign` при раскладке ряда.
    int groupVerticalAlign = -1;
    /// Выравнивание содержимого группы по вертикали (`VerticalAlign` в XML,
    /// восемнадцатое поле узла макета): -1 — не задано, 0 — верх, 1 — центр,
    /// 2 — низ.  В столбце панели итогов низ ставит «Отклонено» во вторую
    /// строку, хотя у соседнего столбца две ячейки.
    int contentVerticalAlign = -1;
    /// Выравнивание значения поля (`HorizontalAlign`): -1 — не задано,
    /// 0 — левое, 1 — центр, 2 — правое.  Суммы в 1С выровнены вправо.
    int horizontalAlign = -1;
    /// Свойства обычной группы, которые платформа пишет в запись элемента
    /// (ADR-0185): отступы внутри группы (0 — не задано, 1 — нет, 2 — половина,
    /// 3 — одинарный, 4 — полтора, 5 — двойной), «через интервал» (0 —
    /// использовать, 1 — не использовать, 2 — не задано), левое поле
    /// (1 — показано, 0 — скрыто), ширина колонок (0 — не задано, 1 —
    /// одинаковая, 2 — левая широкая, 3 — левая самая широкая, 4 — левая
    /// узкая, 5 — левая самая узкая), представление управления (1 — картинка)
    /// и выравнивание детей (1 — нет, 2, 3, 5, 6 — см. ADR-0185).
    int horizontalSpacing = -1;
    int verticalSpacing = -1;
    int throughAlign = -1;
    int showLeftMargin = -1;
    int childItemsWidth = -1;
    int controlRepresentation = -1;
    int childrenAlign = -1;
    /// Представление подсказки: -1 — не задано, 1 — нет, 2 — всплывающая,
    /// 3 — кнопкой, 5 — сверху, 6 — слева, 7 — снизу, 8 — справа.
    int toolTipRepresentation = -1;
    /// Заголовок свёрнутой группы (`CollapsedRepresentationTitle`); у
    /// обычной группы лежит четырнадцатым положением узла расположения.
    std::u16string collapsedTitle;
    /// Имена `style:…` из формы: фон панели итогов и цвет отклонённой суммы.
    /// Рендерер переводит их в цвета палитры, а не в конкретные значения 1С.
    std::u16string backColor;
    std::u16string textColor;
    /// `<Hiperlink>true</Hiperlink>`: поле-надпись рисует значение ссылкой.
    bool hyperlink = false;
    /// `<ChoiceButton>`/`<ChoiceButtonRepresentation>`: у поля есть кнопка
    /// «…» выбора; `ShowInInputField` рисует её внутри поля ввода.
    bool choiceButton = false;
    bool choiceButtonInField = false;
    /// `<DropListButton>` и `<OpenButton>`: умолчания платформы зависят от
    /// типа значения, поэтому отсутствие тега остаётся -1, и вид поля решает
    /// `valueKind`.
    std::int8_t dropListButton = -1;
    std::int8_t openButton = -1;
    /// `<ListChoiceMode>true</ListChoiceMode>`/`<TextEdit>false</TextEdit>`:
    /// поле — список без ввода текста.
    bool listChoiceMode = false;
    bool textEdit = true;
    /// `<TitleDataPath>` всплывающей группы: заголовок берётся из реквизита
    /// формы («Итого» панели сумм).
    std::u16string titleDataPath;
    /// `<TitleFont>` группы (ADR-0186): ссылка на элемент стиля или собственный
    /// шрифт; у страницы и группы кнопок тег не встречается.
    FontSpec titleFont;
    bool hasTitleFont = false;
    /// `<Shortcut>`: сочетание клавиш текстом выгрузки (`Ctrl+S`, `F5`).
    std::u16string shortcut;
    /// `<Format>`: локализованный текст формата группы.
    std::u16string format;
    /// `<CurrentRowUse>`: 0 — Use, 1 — DontUse, 2 — Auto (умолчание платформы).
    int currentRowUse = 2;
    /// `<LocationInCommandBar>`: `InAdditionalSubmenu` — команда спрятана в
    /// «Еще», а не стоит на панели.
    std::u16string locationInCommandBar;
    /// Синоним реквизита объекта метаданных: в форме хранятся только
    /// заголовки, а «Отклонено» и «Цена включает НДС» — синонимы реквизитов
    /// документа (см. applyObjectInfo).
    std::u16string synonym;
    /// Стандартный реквизит табличной части, на который указывает путь
    /// `Объект.<guid ТЧ>.-N`: -2 — номер строки (LineNumber).  Такой колонке
    /// 1С подписывает заголовок синонимом стандартного реквизита; 0 — колонка
    /// обычная.
    int standardColumn = 0;
    /// Тип значения, выведенный из метаданных объекта.
    ValueKind valueKind = ValueKind::Unknown;
    /// Страницы с `PagesRepresentation=None` показываются содержимым без
    /// полосы закладок — так 1С прячет служебные страницы совместимости.
    bool pagesAsTabs = true;
    /// Представление закладок группы страниц из блока `{4,…}` (замер
    /// ADR-0189): 0 — None, 1 — TabsOnTop, 2 — TabsOnBottom; -1 — не группа
    /// страниц или блок не прочитан.
    int pagesRepresentation = -1;
    /// Отображение группы кнопок из блока `{2,…}`: 0 — авто, 2 — компактно
    /// (кнопки пиктограммами вплотную); -1 — не группа кнопок (ADR-0189).
    int buttonGroupRepresentation = -1;
    /// Источник команд панели (`<CommandSource>`, замер ADR-0190): пусто —
    /// свойство не задано, `Form` — команды формы,
    /// `FormCommandPanelGlobalCommands` — глобальные команды командной панели,
    /// `Item.<имя>` — команды элемента (таблица, «Создать», «Еще»).  Двоичная
    /// форма хранит ссылку `{<номер элемента>, <GUID коллекции>}`, поэтому
    /// после разбора записи здесь может остаться `Item` без имени: имя
    /// подставляет resolveCommandSourceItems() по номеру
    /// `commandSourceItemId`.
    std::u16string commandSource;
    /// Номер элемента из двоичной ссылки источника: 0 — команды формы
    /// (признак — `<GUID коллекции>`), -1 — источник не задан или прочитан из
    /// XML по имени.  Нужен, чтобы до разрешения имён записать `Item.<номер>`.
    int commandSourceItemId = -1;
    /// `<Autofill>` командной панели: платформа достраивает панель списка
    /// стандартными командами, если тега нет или он `true` (замер ADR-0204:
    /// у формы списка авансовых отчетов автозаполнение включено у панели
    /// таблицы, у панели списка расходных ордеров — у панели формы).
    bool hasAutofill = false;
    bool autofill = true;
    /// Orientation of a page from its {18,...} block; -1 when not a page.
    int pageMode = -1;
    /// Width and height in form units (tenths of a pixel), -1 — auto.
    int widthUnits = -1;
    int heightUnits = -1;
    /// `<HorizontalStretch>`/`<VerticalStretch>`: when stretching is enabled
    /// `Width`/`Height` is the share weight of the free space, not the size.
    bool horizontalStretch = false;
    bool verticalStretch = false;
    /// Whether the stretch tag is present in Form.xml at all.  For a table the
    /// absent tag means stretching by default (the platform fills the page),
    /// while an explicit `<VerticalStretch>false</VerticalStretch>` disables it.
    bool hasHorizontalStretch = false;
    bool hasVerticalStretch = false;
    /// `<MaxWidth>` вместе с `<AutoMaxWidth>false</AutoMaxWidth>`: платформа
    /// фиксирует максимальную ширину элемента в единицах формы.  Теги всегда
    /// идут парой; `<MaxWidth>` без выключенной автомаксимальной ширины —
    /// не размер, поэтому сам по себе не читается как ширина.
    int maxWidthUnits = -1;
    bool hasMaxWidth = false;
    bool autoMaxWidth = true;
    bool hasAutoMaxWidth = false;
    /// `<SearchStringAddition>` таблицы или командной панели: платформа
    /// выводит в панели строку поиска «Поиск (Ctrl+F)» справа.  Это
    /// «дополнение», а не элемент формы: в XML-выгрузке оно стоит соседом
    /// `ChildItems` (у панели — внутри него), в двоичной записи — ребёнком со
    /// своим кодом вида, поэтому в модели это признак (ADR-0148, ADR-0211).
    bool hasSearchString = false;
    /// `<SearchControlAddition>`: кнопка управления поиском (лупа с подменю)
    /// стоит рядом со строкой поиска.
    bool hasSearchControl = false;
    /// Captions of a choice list (radio buttons, for example).
    std::vector<std::u16string> choiceItems;
    /// Обработчики событий элемента (`<Events>`).  В двоичной форме их наборы
    /// разложены по нескольким записям (у поля ввода — событие `OnChange` в узле
    /// элемента и остальные события в узле расположения), здесь они собраны в
    /// один список в порядке платформы (замер ADR-0191).
    std::vector<EventBinding> events;
    std::vector<Item> children;
};

/// Form attribute (реквизит формы).  A field's data path points into this
/// list by number; the names and synonyms are enough to label the fields.
struct Attribute {
    std::u16string name;
    std::u16string synonym;
    /// Номер реквизита в двоичной сериализации формы: элементы ссылаются на
    /// реквизиты числом (`{1,{12}}`), а не именем.  -1 — номер не прочитан.
    int id = -1;
    /// Type hint from the attribute record, e.g. "Строка(40)"; empty when the
    /// record does not carry it.
    std::u16string typeHint;
    /// Вид значения из записи `<Type>` формы: по нему поля-итоги (реквизиты
    /// формы без «Объект.») получают числовой вид и показывают «0».
    ValueKind kind = ValueKind::Unknown;
    /// GUID типа, если реквизит ссылается на определяемый тип (`{"#",guid}`).
    /// Имя типа по GUID знает конфигурация, и по нему вид значения уточняется
    /// (см. applyAttributeTypeNames): «ДенежнаяСумма» становится числом.
    std::u16string typeGuid;
    /// Главный реквизит формы («Объект»/«Отчет»): не удаляется.
    bool isMain = false;
    bool multiLine = false;
    /// Для реквизита-таблицы значений — колонки из XML-выгрузки.
    std::vector<Attribute> columns;
    /// Поля реквизита, которые платформа использует всегда: пути
    /// `Имя.Колонка` из `<UseAlways><Field>…</Field></UseAlways>` (у
    /// динамического списка — поля его настроек).  Двоичная запись хранит
    /// те же ссылки номерами колонок в восьмом поле записи реквизита;
    /// `parseForm` раскрывает их в пути, чтобы UI не зависел от нумерации.
    /// У реквизита без колонок список может быть пуст, хотя `UseAlways`
    /// выгрузки непуст: такие поля адресуются метаданными объекта.
    std::vector<std::u16string> useAlwaysFields;
};

/// Вид значения по записи типа 1С (`xs:dateTime`, `cfg:CatalogRef.…`,
/// `cfg:DefinedType.ДенежнаяСумма…`) и длине строки: 0 — строка
/// неограниченной длины.  Общий для реквизитов формы и объекта.
ValueKind valueKindFromTypeName(std::u16string_view typeName, int stringLength = -1);

/// Form command (команда формы).
struct Command {
    /// Номер команды в коллекции формы: на него ссылаются кнопки
    /// (`{12, GUID}`); -1 — номер не прочитан.
    int id = -1;
    /// GUID коллекции из ссылки `{номер, GUID}` самой команды.  Кнопка
    /// ссылается на команду той же парой; стандартные команды платформы
    /// лежат в другой коллекции со своими GUID (ADR-0217).
    std::u16string collectionGuid;
    std::u16string name;
    std::u16string synonym;
    /// Имя процедуры-обработчика команды: `<Action>` XML-выгрузки и восьмое
    /// поле записи команды двоичной формы (`{"Действие"}` в шаблоне
    /// платформы).  Пусто — обработчик не назначен.
    std::u16string action;
    /// Стандартная команда платформы, которую исполняет команда формы:
    /// `WriteAndClose`, `Write`, `Post`, `Add`, `MoveUp`, …  В двоичной форме
    /// отдельного поля нет — вид выводится из имени, у XML-выгрузки команда
    /// приходит путём `Form.StandardCommand.<вид>`.
    std::u16string standardCommand;
    /// Картинка команды (`<Picture>` в XML): у кнопки с
    /// `Representation=Picture` платформа рисует её, хотя запись кнопки
    /// картинки не хранит — «Считать карту лояльности» в форме реализации УТ.
    std::u16string picture;
    bool pictureTransparent = false;
    /// `<Shortcut>` команды (`Ctrl+S`, `Ctrl+Enter`, `Ctrl+F9`): в выгрузке
    /// сочетание стоит у команды, а кнопка его не хранит.  Меню «Еще»
    /// показывает сочетание справа от подписи (ADR-0213).
    std::u16string shortcut;
};

/// One attribute of the metadata object the form belongs to.  `Form.xml`
/// carries titles and layout only; the type of `Объект.Комментарий` — строка
/// неограниченной длины — lives in `Documents/АвансовыйОтчет.xml`, and that
/// type decides whether the field is a multiline editor, a date picker or a
/// drop-down list (ADR-0127).
struct ObjectAttribute {
    /// UUID реквизита из выгрузки или конфигурации.  Двоичная форма хранит
    /// DataPath ссылкой `Объект.<guid>`, поэтому по нему подпись и находится
    /// (ADR-0127).
    std::u16string guid;
    std::u16string name;
    std::u16string synonym;
    ValueKind kind = ValueKind::Unknown;
    /// First type record as written by the platform, e.g. "xs:dateTime" or
    /// "cfg:CatalogRef.Организации"; kept for the inspector and diagnostics.
    std::u16string typeName;
    bool multiLine = false;
    std::vector<ObjectAttribute> columns;
};

/// Метаданные объекта, на который указывает реквизит ссылочного типа
/// («СправочникСсылка.Банки»).  Двоичная форма адресует вложенный реквизит
/// чужого объекта его GUID-ом (`Объект.<guid Банка>.<guid Города>`), и имя
/// этого реквизита есть только в метаданных объекта-цели — своё описание формы
/// чужих реквизитов не содержит (ADR-0227).
struct ObjectReference {
    /// Строка типа реквизита так, как её пишут метаданные: у составного типа
    /// это несколько записей через запятую («СправочникСсылка.Банки,
    /// ДокументСсылка.…»), поэтому запись заводится на каждый вид.
    std::u16string typeName;
    /// Вид объекта-цели (`Catalog`, `Document`): от него зависят имена
    /// стандартных реквизитов — `-2` это `Code` у справочника и `Number` у
    /// документа.
    std::u16string kind;
    std::vector<ObjectAttribute> attributes;
};

/// Metadata object of a form: a document, catalog, data processor, …
struct ObjectInfo {
    /// Collection element name from the dump, e.g. "Document".
    std::u16string kind;
    std::u16string name;
    std::u16string synonym;
    std::vector<ObjectAttribute> attributes;
    std::vector<ObjectAttribute> tabularSections;
    /// Реквизиты чужих объектов, на которые ссылаются реквизиты формы:
    /// заполняет вызывающий (`parseForm` от метаданных не зависит), а разбор
    /// пути берёт из них имена вложенных реквизитов.
    std::vector<ObjectReference> references;
};

/// Вертикальная прокрутка формы (`<VerticalScroll>`).  Значения и их номера
/// сняты с платформы 8.3.27 (замер ADR-0197): выгрузка пишет `auto`, `use`,
/// `useIfNecessary`, `useWithoutStretch`, поле 55 заголовка двоичной формы —
/// 0, 1, 2, 3 в том же порядке.  Тег отсутствует, когда значение `auto`.
enum class ScrollPolicy {
    Auto,
    Use,
    UseIfNecessary,
    UseWithoutStretch,
};

/// Слово выгрузки для значения `VerticalScroll` (замер ADR-0197).
std::u16string scrollPolicyWord(ScrollPolicy value);
/// Код значения в блоке из 24 полей в конце заголовка двоичной формы
/// (замер ADR-0198; пара полей — за 19 и за 9 до конца).
int scrollPolicyCode(ScrollPolicy value);
/// Значение по коду из этого блока; неизвестный номер — `Auto`.
ScrollPolicy scrollPolicyFromCode(int code);
/// Разбор слова выгрузки; неизвестное слово — ложь.
bool scrollPolicyFromWord(std::u16string_view word, ScrollPolicy* value);
/// Русское название значения для панели и CLI.
std::u16string scrollPolicyTitle(ScrollPolicy value);

/// Слово выгрузки для `<CommandBarLocation>`: `None`, `Top`, `Bottom`;
/// «Авто» (1) платформа не пишет — тег отсутствует (замер ADR-0197).
std::u16string commandBarLocationWord(int code);
/// Разбор слова выгрузки; неизвестное слово — ложь.
bool commandBarLocationFromWord(std::u16string_view word, int* code);
/// Русское название положения командной панели: нет, авто, сверху, снизу.
std::u16string commandBarLocationTitle(int code);

/// Вид стандартной команды платформы по пути кнопки в `Form.xml`:
/// `Form.StandardCommand.Add` и `Form.Item.ПрочиеРасходы.StandardCommand.Add`
/// дают `Add`.  Пусто — путь стандартной командой не является (команда формы).
std::u16string standardCommandFromPath(std::u16string_view commandName);

/// Подпись стандартной команды платформы по её виду (`Find` — «Найти»,
/// `Write` — «Записать»).  Общая для двух разборов: выгрузка берёт вид из
/// пути `Form.StandardCommand.<вид>`, двоичная запись — из имени кнопки
/// панели таблицы (ADR-0217).
std::u16string standardCommandTitle(std::u16string_view standard);

/// Текст локализованного свойства в том виде, в каком его сравнивает и
/// показывает платформа: переводы строк — одним `\n`, хвостовых пробелов строк
/// нет.  Выгрузка `Form.xml` пишет хвостовой пробел заголовка
/// («Отбор по организациям »), а запись базы его не хранит; без общего
/// выравнивания подписи расходятся при сверке моделей (ADR-0224).
std::u16string normalizeFormText(const std::u16string& text);

/// Подпись по имени команды или элемента, если заголовка и синонима нет:
/// «Переместить вверх» из «ПереместитьВверх».  Так подписываются стандартные
/// команды таблиц — у них записи в разделе команд формы нет, — и кнопки, чья
/// команда неизвестна словарю: платформа оставляет им имя элемента
/// («ФормаПоказатьМножественноеВыделение»), а не вид команды (ADR-0224).
std::u16string humanTitleFromName(std::u16string_view name);

/// Parsed managed form.
struct Form {
    /// Serialization version: 3 for forms written by older platforms, 4 for
    /// 8.3 forms.
    int formatVersion = 0;
    /// Own form title from the form header; empty when the form has none.
    std::u16string title;
    /// AutoTitle flag: 1 — the platform uses the default title.
    bool autoTitle = true;
    std::u16string moduleText;
    /// 0 None, 1 Auto, 2 Top, 3 Bottom; семнадцатое поле заголовка (ADR-0191).
    int commandBarLocation = 1;
    /// `<VerticalScroll>` формы и поле 55 заголовка; отсутствие значения —
    /// `auto` (замер ADR-0197).
    ScrollPolicy verticalScroll = ScrollPolicy::Auto;
    /// Обработчики событий самой формы (`<Events>` рядом с `<AutoCommandBar>`):
    /// `OnCreateAtServer`, `BeforeWrite`, `OnOpen` и остальные — по одному на
    /// событие (замер ADR-0191).
    std::vector<EventBinding> events;
    std::vector<Item> items;
    std::vector<Attribute> attributes;
    std::vector<Command> commands;
    /// Описание объекта метаданных, если оно было подставлено
    /// (`applyObjectInfo`); пустое имя — метаданные не загружены.
    ObjectInfo object;
};

/// True when the payload starts with a managed-form root list (`{3,` or
/// `{4,`) and can be parsed.
bool looksLikeForm(std::span<const std::uint8_t> payload);

/// Parses the payload of the form element (`<guid>.0` of the configuration
/// container or of the `CONFIG` table).  Returns false and fills `error` when
/// the data is not a managed form.
///
/// `objectKind` — вид владельца формы (`Document`, `Catalog`, …).  Двоичная
/// запись адресует стандартные реквизиты отрицательными кодами, и имя зависит
/// от вида: у документа `-5` — `Ref`, у справочника — `Owner`.  Без вида
/// отрезок пути остаётся кодом (ADR-0226).
bool parseForm(std::span<const std::uint8_t> payload, Form* form,
               std::u16string* error = nullptr,
               std::u16string_view objectKind = std::u16string_view());

/// Имя главного реквизита формы по виду владельца: путь к реквизитам объекта
/// начинается с него.  У документа, справочника и обработки это `Объект`, у
/// отчёта — `Отчет`: так платформа называет автоматический реквизит формы
/// (замер выгрузки УТ 11.5.22: в формах 25 отчётов корень `Отчет` — 40 путей,
/// `Объект` не встречается ни разу, ADR-0228).
std::u16string mainAttributeName(std::u16string_view objectKind);

/// Разбирает XML-выгрузку управляемой формы (`Ext/Form.xml`) в ту же модель,
/// что и двоичная форма.  Так просмотрщик и будущий конструктор работают с
/// одним деревом элементов: XML даёт заголовки, DataPath, страницы, команды и
/// колонки таблиц, которых в двоичном потоке нет.
bool parseFormXml(std::u16string_view xml, Form* form, std::u16string* error = nullptr);

/// Разбирает XML-описание объекта конфигурации (`Documents/АвансовыйОтчет.xml`
/// выгрузки): синонимы, типы и признак многострочности реквизитов.
bool parseObjectInfoXml(std::u16string_view xml, ObjectInfo* info,
                        std::u16string* error = nullptr);

/// Подставляет в форму синонимы и типы реквизитов объекта: поля получают
/// подпись «Отклонено»/«Цена включает НДС», тип даты и многострочный
/// комментарий.  Заодно переносит имена реквизитов в путь данных: двоичная
/// запись адресует их UUID и номерами, выгрузка — именами, и после загрузки
/// описания объекта путь у обеих дорог одинаков — `Объект.ОплатаПоставщикам`,
/// `Объект.Number`, `Объект.Товары.LineNumber` (ADR-0218).  Повторный вызов с
/// другим объектом не накапливает данные.
/// Колонки таблицы динамического списка (`Список.СуммаОтклонено`) получают
/// синоним из реквизита объекта с тем же именем — так у платформы подписана
/// шапка списка (замер ADR-0203).
void applyObjectInfo(const ObjectInfo& info, Form* form);

/// Таблица формы привязана к динамическому списку: реквизит формы, на который
/// ссылается `DataPath` таблицы (в двоичной записи — номер реквизита в пути
/// `{1,{1}}`), объявлен как динамический список — XML-выгрузкой тегом
/// `<v8:Type>cfg:DynamicList</v8:Type>`, двоичной записью ссылкой на встроенный
/// тип (ADR-0203, ADR-0206).
/// Колонками такой таблицы платформа считает только поля самого списка, поэтому
/// элемент без `DataPath` колонкой не становится и в форме списка не выводится
/// (замер ADR-0203).
bool isDynamicListTable(const Form& form, const Item& table);

/// Служебный узел формы: контекстное меню, расширенная подсказка, автоматическая
/// командная панель и декорация без заголовка и картинки.  Платформа такие узлы
/// в макете не рисует, а в дереве они только мешают.  XML-выгрузка не пишет их
/// отдельными элементами меню и подсказки (`ContextMenu`, `ExtendedTooltip`), а
/// двоичная запись держит их в дереве — поэтому правило общее для обоих
/// разборов: без него пустая группа с одной подсказкой внутри занимает строку и
/// зазор (ADR-0207).
bool isServiceItem(const Item& item);

/// Human-readable Russian names for the viewer tree.
std::u16string itemTypeTitle(ItemType type);
std::u16string fieldKindTitle(FieldKind kind);
std::u16string groupKindTitle(int groupKind);

/// Название вида элемента для дерева формы, панели свойств и таблицы
/// раскладки: группа и поле уточняются своим видом, подменю называется
/// платформенным словом «Подменю».  В XML-выгрузке подменю — это `<Popup>` и в
/// модели `Button` с `popup`, в двоичной записи — группа вида 1; оба разбора
/// получают одно название, и дерево не зависит от источника формы (ADR-0215).
std::u16string itemKindTitle(const Item& item);

/// Вид элемента в таблице измеренных событий (`InputField`, `LabelDecoration`,
/// `Pages`, `Table`, `Form`) — тот же тег, что в `Form.xml`.  Пустая строка —
/// события этого вида не измерены: у кнопки вызывается команда, у обычной
/// группы, страницы и группы кнопок наборов обработчиков в корпусе нет (замер
/// ADR-0191).  По нему панель свойств показывает список событий (ADR-0195).
std::u16string itemEventTag(const Item& item);

/// Все ли обработчики элемента записываются: у каждого события вида измерен
/// GUID (ADR-0191).  Писатель отклоняет набор с неизмеренным событием, поэтому
/// панель свойств и сохранение проверяют это заранее (ADR-0195).
bool itemEventsMeasured(const Item& item);

/// Строки вкладки «События» для самой формы: назначенные обработчики в порядке
/// записи, затем свободные измеренные события формы.  Назначенное событие
/// среди свободных не повторяется, поэтому в списке ровно
/// `form.events.size() + (32 - назначенных из таблицы)` строк (ADR-0196).
std::vector<EventBinding> formEventsForPanel(const Form& form);

/// Все ли обработчики событий самой формы записываются: у каждого события
/// измерен GUID.  Как `itemEventsMeasured`, но для набора формы: писатель
/// отклоняет набор с неизмеренным событием целиком (ADR-0191, ADR-0196).
bool formEventsMeasured(const Form& form);

} // namespace v8::form
