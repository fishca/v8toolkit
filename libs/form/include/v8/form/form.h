#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace v8::form {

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

/// One element of a managed form: a group, a field, a button, a table or a
/// decoration.  Only what the viewer needs is kept; colors, fonts, pictures
/// and command bindings are not parsed yet.
struct Item {
    ItemType type = ItemType::Other;
    /// Element class code from the form serialization (22 — group, 37 — field,
    /// 31 — button, 48..55 — table, ...).  Kept for diagnostics.
    int typeCode = 0;
    /// Group kind (5 — usual group, 4 — pages, 6 — button group, 9 — command
    /// bar, ...); -1 when the element is not a group or the code is absent.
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
    std::u16string title;
    std::u16string tooltip;
    /// Text of the data path when the form stores it as text; the binary form
    /// stores GUID references instead, so this is usually empty for now.
    std::u16string dataPath;
    /// Команда кнопки (`Form.StandardCommand.WriteAndClose`) и ссылка на
    /// картинку из XML-выгрузки.
    std::u16string commandName;
    std::u16string picture;
    /// `<Representation>` кнопки: Picture, PictureAndText, Text, …
    std::u16string buttonRepresentation;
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
    /// Страницы с `PagesRepresentation=None` показываются содержимым без
    /// полосы закладок — так 1С прячет служебные страницы совместимости.
    bool pagesAsTabs = true;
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
    /// Captions of a choice list (radio buttons, for example).
    std::vector<std::u16string> choiceItems;
    std::vector<Item> children;
};

/// Form attribute (реквизит формы).  A field's data path points into this
/// list by number; the names and synonyms are enough to label the fields.
struct Attribute {
    std::u16string name;
    std::u16string synonym;
    /// Type hint from the attribute record, e.g. "Строка(40)"; empty when the
    /// record does not carry it.
    std::u16string typeHint;
    /// Для реквизита-таблицы значений — колонки из XML-выгрузки.
    std::vector<Attribute> columns;
};

/// Form command (команда формы).
struct Command {
    std::u16string name;
    std::u16string synonym;
};

/// Вертикальная прокрутка формы (`<VerticalScroll>`).  Значения повторяют
/// перечисление платформы: useIfNecessary, Auto, AlwaysShow, Never.
enum class ScrollPolicy {
    UseIfNecessary,
    Auto,
    AlwaysShow,
    Never,
};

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
    /// 0 None, 1 Auto, 2 Top, 3 Bottom.
    int commandBarLocation = 1;
    /// `<VerticalScroll>` формы; отсутствие тега — useIfNecessary.
    ScrollPolicy verticalScroll = ScrollPolicy::UseIfNecessary;
    std::vector<Item> items;
    std::vector<Attribute> attributes;
    std::vector<Command> commands;
};

/// True when the payload starts with a managed-form root list (`{3,` or
/// `{4,`) and can be parsed.
bool looksLikeForm(std::span<const std::uint8_t> payload);

/// Parses the payload of the form element (`<guid>.0` of the configuration
/// container or of the `CONFIG` table).  Returns false and fills `error` when
/// the data is not a managed form.
bool parseForm(std::span<const std::uint8_t> payload, Form* form,
               std::u16string* error = nullptr);

/// Разбирает XML-выгрузку управляемой формы (`Ext/Form.xml`) в ту же модель,
/// что и двоичная форма.  Так просмотрщик и будущий конструктор работают с
/// одним деревом элементов: XML даёт заголовки, DataPath, страницы, команды и
/// колонки таблиц, которых в двоичном потоке нет.
bool parseFormXml(std::u16string_view xml, Form* form, std::u16string* error = nullptr);

/// Human-readable Russian names for the viewer tree.
std::u16string itemTypeTitle(ItemType type);
std::u16string fieldKindTitle(FieldKind kind);
std::u16string groupKindTitle(int groupKind);

} // namespace v8::form
