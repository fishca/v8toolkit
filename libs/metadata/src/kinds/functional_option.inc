/// Функциональная опция: коллекция `af547940-3268-434f-a3e7-e47d6d2638c3`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0104, второй раунд замера):
/// `{1,{2,{3,<общие поля>},<хранение>,<состав>,<привилегированный режим>},0}`.
/// Два свойства обязательны: «Хранение» — объект, в котором лежит значение
/// опции, и непустой «Состав» у самих опций не обязателен, но без хранения
/// платформа опцию не грузит («Не установлено Хранение функциональной опции»).
///
/// Хранение — ссылка на объект метаданных, записанная в описателе голым UUID:
/// `Constant` движок проверяет сам, а реквизиты справочников и измерения
/// регистров требуют разбора вложенных коллекций описателя — эта часть ещё не
/// сделана (ADR-0105), поэтому путь хранения ограничен константами.
constexpr char16_t kFunctionalOptionTemplate[] = uR"V8({1,
{2,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},@LOCATION@,
@CONTENT@,@PRIVILEGED@},0})V8";

/// Элемент состава: платформа заворачивает ссылку на объект метаданных в свой
/// тип `3ea29ea5-66f6-4e3b-8595-d8940db766a2`, а внутри лежит такая же ссылка
/// `MDObjectRef`, как в списке использования параметра (замер ADR-0104).
constexpr char16_t kFunctionalOptionContentItem[] = uR"V8({"#",3ea29ea5-66f6-4e3b-8595-d8940db766a2,
{0,
{"#",157fa490-4ce9-11d4-9415-008048da11f9,
{1,@REF@}
}
}
})V8";

/// Привилегированный режим при получении значения опции: число платформы и
/// подпись, которую показывает конфигуратор.
constexpr detail::ObjectKindPropertyValueEntry kFunctionalOptionPrivilegedValues[] = {
    {u"false", u"0", u"Обычный"},
    {u"true", u"1", u"Привилегированный"},
};

constexpr detail::ObjectKindPropertyEntry kFunctionalOptionProperties[] = {
    {u"LOCATION", u"Хранение", u"", {}, ObjectPropertyKind::Reference, true, u"Constant", u""},
    {u"CONTENT", u"Состав", u"{0,0}", {}, ObjectPropertyKind::ReferenceList, false, u"",
     kFunctionalOptionContentItem},
    {u"PRIVILEGED", u"Привилегированный режим", u"0", kFunctionalOptionPrivilegedValues,
     ObjectPropertyKind::Named, false, u"", u""},
};

constexpr detail::ObjectKindEntry kFunctionalOptionKind = {
    u"FunctionalOption",
    u"Функциональная опция",
    u"Функциональные опции",
    u"Добавить функциональную опцию…",
    u"Свойства функциональной опции…",
    u"Удалить функциональную опцию…",
    u"af547940-3268-434f-a3e7-e47d6d2638c3",
    ObjectKindStorage::Applied,
    false,
    kFunctionalOptionTemplate,
    u"",
    u"",
    kFunctionalOptionProperties,
    {},
};
