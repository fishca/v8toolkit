#pragma once

#include <filesystem>
#include <string>
#include <string_view>

#include "v8/form/form.h"

namespace v8::form {

/// Правка свойств одного элемента управляемой формы в XML-выгрузке.
/// Поля адресуются по `id`, а при его отсутствии — по `name`; меняются только
/// переданные значения, остальной XML сохраняется байт в байт (lossless).
struct FormItemEdit {
    std::u16string id;
    std::u16string name;
    std::u16string title;
    std::u16string tooltip;
    bool visible = true;
    bool enabled = true;
    bool readOnly = false;
    bool multiLine = false;
    bool showTitle = true;
    /// 0 — None, 1 — Auto, 2 — Left, 3 — Top, 4 — Right, 5 — Bottom.
    int titleLocation = 1;
    /// "Vertical" или "Horizontal" для обычной группы.
    std::u16string orientation;
    /// "None", "Normal", "Weak", "Strong" — оформление группы.
    std::u16string representation;
    /// "Usual", "Collapsible", "PopUp".
    std::u16string behavior;
    bool collapsed = false;
    int columnsCount = 0;
    /// Размеры в единицах формы; <= 0 — «Авто» (узел удаляется).
    int width = -1;
    int height = -1;
    /// Свойства обычной группы из замера 8.3.27 (ADR-0185): представление
    /// подсказки (0 — авто, 1 — нет, 2 — всплывающая, 3 — кнопкой, 5 — сверху,
    /// 6 — слева, 7 — снизу, 8 — справа), отступы (0 — не задано, 1 — нет,
    /// 2 — половина, 3 — одинарный, 4 — полтора, 5 — двойной), «через
    /// интервал» (0 — использовать, 1 — не использовать, 2 — авто), левое поле,
    /// ширина колонок (0 — авто, 1 — одинаковая, 2 — левая широкая, 3 — левая
    /// самая широкая, 4 — левая узкая, 5 — левая самая узкая), выравнивание
    /// детей (1 — нет, 2, 3, 5, 6), представление управления (0 — нет,
    /// 1 — картинка), растяжение (-1 — не задано, 0 — false, 1 — true), цвета
    /// (`#RRGGBB` или `style:…`; пусто — авто) и заголовок свёрнутой группы.
    int toolTipRepresentation = 0;
    int horizontalSpacing = 0;
    int verticalSpacing = 0;
    int throughAlign = 2;
    bool showLeftMargin = true;
    int childItemsWidth = 0;
    int childrenAlign = 1;
    int controlRepresentation = 0;
    int horizontalStretch = -1;
    int verticalStretch = -1;
    /// Выравнивание содержимого группы: -1 — не задано, 0 — левое/верх,
    /// 1 — центр, 2 — правое/низ.
    int contentHorizontalAlign = -1;
    int contentVerticalAlign = -1;
    std::u16string groupHorizontalAlign;
    std::u16string groupVerticalAlign;
    std::u16string backColor;
    std::u16string titleTextColor;
    std::u16string collapsedTitle;
    /// Какие свойства менять.  Старые CLI-вызовы включают только четыре
    /// базовых флага; UI включает нужные ему поля явно.
    bool updateTitle = true;
    bool updateTooltip = false;
    bool updateVisible = true;
    bool updateEnabled = false;
    bool updateReadOnly = false;
    bool updateMultiLine = false;
    bool updateShowTitle = false;
    bool updateTitleLocation = false;
    bool updateOrientation = false;
    bool updateRepresentation = false;
    bool updateBehavior = false;
    bool updateCollapsed = false;
    bool updateColumnsCount = false;
    bool updateWidth = true;
    bool updateHeight = true;
    bool updateToolTipRepresentation = false;
    bool updateHorizontalSpacing = false;
    bool updateVerticalSpacing = false;
    bool updateThroughAlign = false;
    bool updateShowLeftMargin = false;
    bool updateChildItemsWidth = false;
    bool updateChildrenAlign = false;
    bool updateControlRepresentation = false;
    bool updateStretch = false;
    bool updateContentHorizontalAlign = false;
    bool updateContentVerticalAlign = false;
    bool updateGroupHorizontalAlign = false;
    bool updateGroupVerticalAlign = false;
    bool updateBackColor = false;
    bool updateTitleTextColor = false;
    bool updateCollapsedTitle = false;
    /// Шрифт заголовка группы (ADR-0186): `<TitleFont>`; ссылка на элемент
    /// стиля — `ref` и `kind="StyleItem"`, иначе собственный шрифт.
    FontSpec titleFont;
    int titleFontScale = 100;
    /// Шрифт элемента `<Font>` (ADR-0187): у поля ввода, кнопки и надписи.
    /// Тег ставится после `ExtendedEditMultipleValues`/`CommandName` — как
    /// пишет платформа 8.3.27; у надписи он первый.
    FontSpec font;
    int fontScale = 100;
    bool updateFont = false;
    /// `<Shortcut>`: сочетание клавиш выгрузки (`Ctrl+S`); пусто — снять.
    std::u16string shortcut;
    /// `<Format>`: локализованный текст; пусто — снять.
    std::u16string format;
    /// `<CurrentRowUse>`: 0 — Use, 1 — DontUse, 2 — Auto.
    int currentRowUse = 2;
    /// `<TitleDataPath>`: путь к данным заголовка; пусто — снять.
    std::u16string titleDataPath;
    /// `<PagesRepresentation>` группы страниц: "None", "TabsOnTop",
    /// "TabsOnBottom" — замер ADR-0189; пусто — снять.
    std::u16string pagesRepresentation;
    /// `<Representation>` группы кнопок: "Auto" или "Compact" — замер
    /// ADR-0189; пусто — снять.
    std::u16string buttonGroupRepresentation;
    /// `<CommandSource>` группы кнопок: "Form", "FormCommandPanelGlobalCommands"
    /// или "Item.<имя>" — замер ADR-0190; пусто — снять тег.
    std::u16string commandSource;
    /// `<Events>` элемента (замер ADR-0191): `events` добавляет или заменяет
    /// обработчик по имени события, `removeEvents` снимает перечисленные,
    /// `clearEvents` снимает все.  Пустой итоговый список удаляет блок; какие
    /// события допустимы у элемента, решает платформа при загрузке выгрузки.
    std::vector<EventBinding> events;
    std::vector<std::u16string> removeEvents;
    bool updateEvents = false;
    bool clearEvents = false;
    /// Дописать в `Ext/Form/Module.bsl` заготовки процедур для поставленных
    /// событий — как Конфигуратор (ADR-0193).  Файл модуля создаётся, если его
    /// не было; уже объявленные процедуры не дублируются.
    bool createHandlers = true;
    bool updateTitleFont = false;
    bool updateShortcut = false;
    bool updateFormat = false;
    bool updateCurrentRowUse = false;
    bool updateTitleDataPath = false;
    bool updatePagesRepresentation = false;
    bool updateButtonGroupRepresentation = false;
    bool updateCommandSource = false;
};

struct FormItemCreate {
    /// `id` родительской группы/страницы; поле добавляется в её `<ChildItems>`.
    std::u16string parentId;
    std::u16string name;
    std::u16string title;
    std::u16string dataPath;
};

struct FormGroupCreate {
    std::u16string parentId;
    std::u16string name;
    std::u16string title;
    /// true — `<Group>Horizontal</Group>`, false — Vertical.
    bool horizontal = true;
};

struct FormButtonCreate {
    std::u16string parentId;
    std::u16string name;
    std::u16string title;
    /// Например, Form.StandardCommand.Write — команда должна существовать.
    std::u16string commandName;
    /// true — команда в AutoCommandBar: тип CommandBarButton, а не UsualButton.
    bool commandBarButton = false;
    /// Для AutoCommandBar: кнопка по умолчанию (жёлтая в 1С).
    bool defaultButton = false;
};

struct FormSaveResult {
    bool ok = false;
    /// Текст ошибки в UTF-8 (для UI и логов).
    std::string error;
    /// Путь резервной копии в UTF-8, если она создана.
    std::string backup;
    /// Путь резервной копии модуля формы в UTF-8, если модуль правился.
    std::string moduleBackup;
    /// Заготовки процедур, дописанные в модуль формы (UTF-8), ADR-0193.
    std::vector<std::string> handlersCreated;
};

/// Правка свойств заголовка формы в XML-выгрузке (замер ADR-0197): заголовок,
/// автозаголовок, положение командной панели и вертикальная прокрутка.  Теги
/// встают в порядке платформы: `<Title>`, `<AutoTitle>`, `<CommandBarLocation>`
/// и `<VerticalScroll>` — после `<Width>`/`<WindowOpeningMode>` и до
/// `<CommandSet>`/`<UseForFoldersAndItems>`; значение «по умолчанию»
/// (`AutoTitle=true`, `CommandBarLocation=Auto`, `VerticalScroll=auto`, пустой
/// заголовок) тег не пишет — платформа его тоже снимает.
struct FormHeaderEdit {
    bool updateTitle = false;
    std::u16string title;
    bool updateAutoTitle = false;
    bool autoTitle = true;
    /// 0 — None, 1 — Auto, 2 — Top, 3 — Bottom (поле 17 заголовка).
    bool updateCommandBarLocation = false;
    int commandBarLocation = 1;
    /// Значение `<VerticalScroll>`; тег отсутствует для `Auto` (поле 55).
    bool updateVerticalScroll = false;
    ScrollPolicy verticalScroll = ScrollPolicy::Auto;
};

/// Записывает свойства заголовка формы в `Form.xml`.  Остальной XML
/// сохраняется байт в байт; перед записью создаётся резервная копия.
bool saveFormHeaderProperties(const std::filesystem::path& path,
                              const FormHeaderEdit& edit,
                              FormSaveResult* result = nullptr);

/// Свойства заголовка и события самой формы одним проходом по документу: одна
/// резервная копия, остальной XML не меняется (ADR-0197).  Так пишет кнопка
/// «Сохранить» панели, когда изменились и заголовок, и набор обработчиков.
bool saveFormSettings(const std::filesystem::path& path,
                      const FormHeaderEdit& header,
                      const std::vector<EventBinding>& events,
                      const std::vector<std::u16string>& removeEvents,
                      bool clearEvents,
                      FormSaveResult* result = nullptr,
                      bool createHandlers = true);

/// Записывает `Title`, `Visible`, `Width`, `Height` выбранного элемента в
/// `Form.xml`.  Перед записью создаётся копия `Form.xml.bak-YYYYmmdd-HHMMSS`.
bool saveFormItemProperties(const std::filesystem::path& path,
                            const FormItemEdit& edit,
                            FormSaveResult* result = nullptr);

/// Записывает `<Events>` самой формы (`form set-form --event/--remove-event/
/// --clear-events`): обработчики ставятся, заменяются по имени события и
/// снимаются, пустой итоговый список удаляет блок.  Блок встаёт между
/// `<AutoCommandBar>` и `<ChildItems>` — на месте платформы (замер ADR-0191).
/// Так события правятся в XML-выгрузке; двоичную форму правит
/// `form set-events-db`.  `createHandlers` дописывает заготовки процедур в
/// `Ext/Form/Module.bsl` (ADR-0193).
bool saveFormEvents(const std::filesystem::path& path,
                    const std::vector<EventBinding>& events,
                    const std::vector<std::u16string>& removeEvents,
                    bool clearEvents,
                    FormSaveResult* result = nullptr,
                    bool createHandlers = true);

/// Добавляет `InputField` в `<ChildItems>` родительской группы/страницы.
/// `id` нового элемента подбирается как максимальный числовой id + 1.
bool addInputField(const std::filesystem::path& path,
                   const FormItemCreate& item,
                   FormSaveResult* result = nullptr);

/// Добавляет пустую `UsualGroup` с `<ChildItems>` в выбранную группу/страницу.
bool addUsualGroup(const std::filesystem::path& path,
                   const FormGroupCreate& group,
                   FormSaveResult* result = nullptr);

/// Добавляет обычную кнопку (`UsualButton`) со стандартной командой.
bool addUsualButton(const std::filesystem::path& path,
                    const FormButtonCreate& button,
                    FormSaveResult* result = nullptr);

/// Удаляет элемент формы по `id` (запасной вариант — `name`).
bool removeFormItem(const std::filesystem::path& path,
                    std::u16string_view id,
                    std::u16string_view name,
                    FormSaveResult* result = nullptr);

/// Переставляет элемент в родительском `<ChildItems>` на `offset` позиций
/// (обычно -1 — вверх, +1 — вниз).
bool moveFormItem(const std::filesystem::path& path,
                  std::u16string_view id,
                  std::u16string_view name,
                  int offset,
                  FormSaveResult* result = nullptr);

} // namespace v8::form
