/// Группа команд: коллекция `1c57eabe-7349-44b3-b1de-ebfeab67b47d`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0104) и повторяет то, что платформа
/// пишет для группы с категорией «Панель действий» (4) и представлением
/// «Авто» (3); остальные значения задаются свойствами `CATEGORY` и
/// `REPRESENTATION`.
/// Поля описателя: `{3, <служебная запись>, <категория>, <представление>,
/// <подсказка>, <картинка>, {<заголовок>,"Имя",<синоним>,"<комментарий>"}}`.
constexpr char16_t kCommandGroupTemplate[] = uR"V8({1,
{3,
{3,0,
{0},"",-1,-1,1,0},@CATEGORY@,@REPRESENTATION@,
{0},
{0},
{0,
{0,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@}
},0})V8";

/// Категория группы команд: число платформы и подпись конфигуратора.
constexpr detail::ObjectKindPropertyValueEntry kCommandGroupCategoryValues[] = {
    {u"NavigationPanel", u"1", u"Панель навигации"},
    {u"FormNavigationPanel", u"2", u"Панель навигации формы"},
    {u"ActionsPanel", u"4", u"Панель действий"},
    {u"FormCommandBar", u"8", u"Командная панель формы"},
};

constexpr detail::ObjectKindPropertyValueEntry kCommandGroupRepresentationValues[] = {
    {u"Text", u"0", u"Текст"},
    {u"Picture", u"1", u"Картинка"},
    {u"PictureAndText", u"2", u"Картинка и текст"},
    {u"Auto", u"3", u"Авто"},
};

constexpr detail::ObjectKindPropertyEntry kCommandGroupProperties[] = {
    {u"CATEGORY", u"Категория", u"4", kCommandGroupCategoryValues, ObjectPropertyKind::Named,
     false, u"", u""},
    {u"REPRESENTATION", u"Представление", u"3", kCommandGroupRepresentationValues,
     ObjectPropertyKind::Named, false, u"", u""},
};

constexpr detail::ObjectKindEntry kCommandGroupKind = {
    u"CommandGroup",
    u"Группа команд",
    u"Группы команд",
    u"Добавить группу команд…",
    u"Свойства группы команд…",
    u"Удалить группу команд…",
    u"1c57eabe-7349-44b3-b1de-ebfeab67b47d",
    ObjectKindStorage::Applied,
    false,
    kCommandGroupTemplate,
    u"",
    u"",
    kCommandGroupProperties,
    {},
};
