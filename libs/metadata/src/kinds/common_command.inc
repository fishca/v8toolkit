/// Общая команда: коллекция `2f1a5187-fb0e-4b05-9489-dc5dd6412348`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0107, замер по пяти командам
/// демонстрационной конфигурации и по командам, которые платформа создала из
/// XML-выгрузки).  Второй UUID в `{2,<объект>,<класс>}` — идентификатор класса
/// команд: он одинаков у всех общих команд и у команд внутри сервисов и
/// отчётов, поэтому записан в шаблон константой.
///
/// Поля описателя по порядку: `{4,0,{0},"",-1,-1,1,0,""}` — картинка
/// (движок её не правит), отображение, подсказка, постоянная `1`, быстрая
/// клавиша, «включать в содержание справки», группа, тип параметра, блок
/// имени, «изменяет данные», «использование параметра», хвост `0`.
///
/// Группа обязательна: платформа отказывается грузить команду без неё
/// («Не указана группа, в которую входит команда по умолчанию»).  В XML это
/// либо путь `CommandGroup.<имя>`, либо особое имя панели (`ActionsPanelTools`);
/// движок пишет путь к группе команд, а особые группы панели пока только
/// читает (ADR-0107).
///
/// Подсказка, быстрая клавиша и тип параметра записаны заполнителями со
/// значением по умолчанию: пустые они не мешают созданию, а описатель,
/// написанный платформой, читается без потери остальных свойств.  Модуль
/// команды платформа хранит отдельной записью `<uuid>.2` (`Ext/CommandModule.bsl`);
/// движок пишет только описатель — модуль это следующий шаг.
constexpr char16_t kCommonCommandTemplate[] = uR"V8({1,
{2,
{1,
{2,@UUID@,078a6af8-d22c-4248-9c33-7e90075a3d2c},
{9,
{4,0,
{0},"",-1,-1,1,0,""},@REPRESENTATION@,
@TOOLTIP@,1,
@SHORTCUT@,@INCLUDE_HELP@,
{1,@GROUP@},
@PARAMETER_TYPE@,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},@MODIFIES_DATA@,@PARAMETER_USE@,0}
}
},0})V8";

/// Отображение команды: число платформы и подпись конфигуратора.
constexpr detail::ObjectKindPropertyValueEntry kCommonCommandRepresentationValues[] = {
    {u"Text", u"0", u"Текст"},
    {u"Picture", u"1", u"Картинка"},
    {u"PictureAndText", u"2", u"Картинка и текст"},
    {u"Auto", u"3", u"Авто"},
};

/// Использование параметра команды: платформа принимает только эти два
/// значения (`Auto` при загрузке XML отклоняется).
constexpr detail::ObjectKindPropertyValueEntry kCommonCommandParameterUseValues[] = {
    {u"Single", u"0", u"Одиночное"},
    {u"Multiple", u"1", u"Множественное"},
};

/// Флаги описателя: «изменяет данные» и «включать в содержание справки».
constexpr detail::ObjectKindPropertyValueEntry kCommonCommandFlagValues[] = {
    {u"false", u"0", u"Нет"},
    {u"true", u"1", u"Да"},
};

constexpr detail::ObjectKindPropertyEntry kCommonCommandProperties[] = {
    {u"GROUP",
     u"Группа команд",
     u"",
     {},
     ObjectPropertyKind::Reference,
     true,
     u"CommandGroup",
     u""},
    {u"REPRESENTATION", u"Отображение", u"3", kCommonCommandRepresentationValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"PARAMETER_USE", u"Использование параметра", u"0", kCommonCommandParameterUseValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"MODIFIES_DATA", u"Изменяет данные", u"0", kCommonCommandFlagValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"INCLUDE_HELP", u"Включать в содержание справки", u"0", kCommonCommandFlagValues,
     ObjectPropertyKind::Named, false, u"", u""},
};

/// Модуль общей команды: платформа хранит его отдельной записью `<uuid>.2` —
/// контейнер 1.5 с `info` и текстом BSL (ADR-0107, ADR-0108).  При создании
/// команды модуль не пишется: его создаёт `setpayload`.
constexpr detail::ObjectKindPayloadEntry kCommonCommandPayloads[] = {
    {u"2", u"Модуль команды", ObjectPayloadKind::Module, nullptr, 0, nullptr, nullptr},
};

constexpr detail::ObjectKindEntry kCommonCommandKind = {
    u"CommonCommand",
    u"Общая команда",
    u"Общие команды",
    u"Добавить общую команду…",
    u"Свойства общей команды…",
    u"Удалить общую команду…",
    u"2f1a5187-fb0e-4b05-9489-dc5dd6412348",
    ObjectKindStorage::Applied,
    false,
    kCommonCommandTemplate,
    u"TOOLTIP={0};SHORTCUT={0,0,0};PARAMETER_TYPE={\"Pattern\"}",
    u"",
    kCommonCommandProperties,
    kCommonCommandPayloads,
};
