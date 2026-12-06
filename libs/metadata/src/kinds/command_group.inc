/// Группа команд: коллекция `1c57eabe-7349-44b3-b1de-ebfeab67b47d`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0104) и повторяет то, что платформа
/// пишет для группы с категорией «Панель действий» (4) и представлением
/// «Авто» (3); остальные категории задаются заполнителем `@CATEGORY@`.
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

constexpr detail::ObjectKindEntry kCommandGroupKind = {
    u"CommandGroup",
    u"Группа команд",
    u"Группы команд",
    u"Добавить группу команд…",
    u"1c57eabe-7349-44b3-b1de-ebfeab67b47d",
    ObjectKindStorage::Applied,
    false,
    kCommandGroupTemplate,
    u"CATEGORY=4;REPRESENTATION=3",
    u"CATEGORY=1:NavigationPanel,2:FormNavigationPanel,4:ActionsPanel,8:FormCommandBar;"
    u"REPRESENTATION=0:Text,1:Picture,2:PictureAndText,3:Auto",
};
