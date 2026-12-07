/// Регистр накопления: коллекция `b64d9a40-1642-11d6-a3c7-0050bae0a776`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0119): регистр `ТоварныеЗапасы`
/// загружен в пустую базу через `ibcmd config import` + `config apply`; XML
/// выгрузка платформы содержит шесть порождаемых типов (запись, менеджер,
/// выборка, список, набор записей, ключ записи — двенадцать UUID) и коллекции
/// `b64d9a41` (ресурсы), `b64d9a43` (измерения), `b64d9a42` (реквизиты) и
/// `b64d9a44` (формы).  Блок стандартных реквизитов `{1,{1,<N>,…}}` собирает
/// `accumulationStandardAttributes` (вид регистра — число после основной формы
/// списка: 0 — остатки, 1 — обороты).
///
/// Шаблон содержит заготовки `{b64d9a41-…,0}` и `{b64d9a43-…,0}`, которые
/// движок заменяет измерениями и ресурсами
/// (`replaceAccumulationRegisterFields`).
constexpr char16_t kAccumulationRegisterTemplate[] = uR"V8({1,
{28,@RECORD_TYPEID@,@RECORD_VALUEID@,@MANAGER_TYPEID@,@MANAGER_VALUEID@,@SELECTION_TYPEID@,@SELECTION_VALUEID@,@LIST_TYPEID@,@LIST_VALUEID@,@RECORDSET_TYPEID@,@RECORDSET_VALUEID@,@RECORDKEY_TYPEID@,@RECORDKEY_VALUEID@,
{0,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0}
},00000000-0000-0000-0000-000000000000,@REGISTERTYPE@,@STANDARDCOMMANDS@,@HELP@,0,0,1,
@STANDARDATTRIBUTES@,00000000-0000-0000-0000-000000000000,
{0},
{0},
{0}
},6,
{3daea016-69b7-4ed4-9453-127911372fe6,0},
{99f328af-a77f-4572-a2d8-80ed20c81890,0},
{b64d9a41-1642-11d6-a3c7-0050bae0a776,0},
{b64d9a42-1642-11d6-a3c7-0050bae0a776,0},
{b64d9a43-1642-11d6-a3c7-0050bae0a776,0},
{b64d9a44-1642-11d6-a3c7-0050bae0a776,0}
})V8";

/// Вид регистра: `Balance` (остатки, 0) или `Turnovers` (обороты, 1).
constexpr detail::ObjectKindPropertyValueEntry kAccumulationRegisterKindValues[] = {
    {u"Balance", u"0", u"Остатки"},
    {u"Turnovers", u"1", u"Обороты"},
};

constexpr detail::ObjectKindPropertyValueEntry kAccumulationRegisterFlagValues[] = {
    {u"true", u"1", u"Включить"},
    {u"false", u"0", u"Выключить"},
};

constexpr detail::ObjectKindPropertyEntry kAccumulationRegisterProperties[] = {
    {u"REGISTERTYPE", u"Вид регистра", u"0", kAccumulationRegisterKindValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"STANDARDCOMMANDS", u"Стандартные команды", u"1", kAccumulationRegisterFlagValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"HELP", u"Справка в содержании", u"1", kAccumulationRegisterFlagValues,
     ObjectPropertyKind::Named, false, u"", u""},
};

constexpr detail::ObjectKindEntry kAccumulationRegisterKind = {
    u"AccumulationRegister",
    u"Регистр накопления",
    u"Регистры накопления",
    u"Добавить регистр накопления…",
    u"Свойства регистра накопления…",
    u"Удалить регистр накопления…",
    u"b64d9a40-1642-11d6-a3c7-0050bae0a776",
    ObjectKindStorage::Applied,
    // Регистр занимает две таблицы: `_AccumRg<номер>` и итоги
    // `_AccumRgT<номер>` / `_AccumRgTn<номер>`; таблицы, поля, индексы,
    // `DBSCHEMA` и `DBNames` заводит то же применение (ADR-0119).
    true,
    kAccumulationRegisterTemplate,
    u"",
    u"RECORD_TYPEID;RECORD_VALUEID;MANAGER_TYPEID;MANAGER_VALUEID;SELECTION_TYPEID;"
    u"SELECTION_VALUEID;LIST_TYPEID;LIST_VALUEID;RECORDSET_TYPEID;RECORDSET_VALUEID;"
    u"RECORDKEY_TYPEID;RECORDKEY_VALUEID",
    kAccumulationRegisterProperties,
    {},
};
