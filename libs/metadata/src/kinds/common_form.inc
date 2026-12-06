/// Общая форма: коллекция `07ee8426-87f1-11d5-b99c-0050bae0a95d`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0108): в базу загрузили общую форму
/// с минимальным `Ext/Form.xml` (только командная панель), платформа записала
/// описатель
/// `{1,{4,{13,{3,{1,0,<uuid>},"<имя>",<синоним>,"<комментарий>",0,0,
/// <нулевой UUID>,0},0,1,{2,{"#",1708fdaa-…,1},{"#",1708fdaa-…,2}}},{0},
/// {0},1},0}`.  1708fdaa-… — назначения формы (платформа и мобильная
/// платформа); у общей формы в демонстрационной конфигурации тот же список, а
/// `IncludeHelpInContents`/`UseStandardCommands` — константы `0` и `1`.
///
/// Тело формы — отдельный payload `<uuid>.0`: текст управляемой формы, у
/// пустой — только командная панель (`form_empty_common_template.h`).  Форма
/// без элементов открывается конфигуратором как пустая.
constexpr char16_t kCommonFormTemplate[] = uR"V8({1,
{4,
{13,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},0,1,
{2,
{"#",1708fdaa-cbce-4289-b373-07a5a74bee91,1},
{"#",1708fdaa-cbce-4289-b373-07a5a74bee91,2}
}
},
{0},
{0},1},0})V8";

/// Payload общей формы: тело управляемой формы.  Пустое тело платформа
/// принимает — проверено загрузкой XML и последующим применением.
constexpr detail::ObjectKindPayloadEntry kCommonFormPayloads[] = {
    {u"0", u"Форма", ObjectPayloadKind::Form, detail::kEmptyCommonFormPayload,
     sizeof(detail::kEmptyCommonFormPayload), nullptr, nullptr},
};

constexpr detail::ObjectKindEntry kCommonFormKind = {
    u"CommonForm",
    u"Общая форма",
    u"Общие формы",
    u"Добавить общую форму…",
    u"Свойства общей формы…",
    u"Удалить общую форму…",
    u"07ee8426-87f1-11d5-b99c-0050bae0a95d",
    ObjectKindStorage::Applied,
    false,
    kCommonFormTemplate,
    u"",
    u"",
    {},
    kCommonFormPayloads,
};
