/// Регистр сведений: коллекция `13134201-f60b-11d5-a3c7-0050bae0a776`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0118): регистр `ТестовыйРегистр`
/// создан загрузкой XML-выгрузки в демонстрационную базу
/// (`/LoadConfigFromFiles` + `/UpdateDBCfg`, коды 0).  Платформа записала
/// заголовок из семи пар `TypeId`/`ValueId` (запись, менеджер, выборка, список,
/// набор записей, ключ записи, менеджер записи — в том же порядке, что у
/// `InternalInfo` выгрузки) и отдельные коллекции измерений (`13134203`) и
/// ресурсов (`13134202`).
///
/// Блок свойств `{0}` повторяет платформенный регистр без заполненных
/// служебных значений (`СостояниеВходящихПисем`); числа после нулевых UUID —
/// период, режим записи (0 — независимый), тип редактирования, справка,
/// стандартные команды, основной отбор и режим блокировки (замер ADR-0118).
///
/// Поля вставляются в коллекции при создании: шаблон содержит пустые
/// заготовки `13134202,0` и `13134203,0`, а движок заменяет их элементами
/// измерений и ресурсов (`replaceInformationRegisterFields`).
constexpr char16_t kInformationRegisterTemplate[] = uR"V8({1,
{33,@RECORD_TYPEID@,@RECORD_VALUEID@,@MANAGER_TYPEID@,@MANAGER_VALUEID@,@SELECTION_TYPEID@,@SELECTION_VALUEID@,@LIST_TYPEID@,@LIST_VALUEID@,@RECORDSET_TYPEID@,@RECORDSET_VALUEID@,@RECORDKEY_TYPEID@,@RECORDKEY_VALUEID@,@RECORDMANAGER_TYPEID@,@RECORDMANAGER_VALUEID@,
{0,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0}
},00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,@PERIODICITY@,0,1,@STANDARDCOMMANDS@,@HELP@,@MAINFILTER@,0,0,
{0},00000000-0000-0000-0000-000000000000,00000000-0000-0000-0000-000000000000,
{0},
{0},
{0},
{0},
{0},0,0,0,0,0},6,
{13134202-f60b-11d5-a3c7-0050bae0a776,0},
{13134203-f60b-11d5-a3c7-0050bae0a776,0},
{13134204-f60b-11d5-a3c7-0050bae0a776,0},
{3daea016-69b7-4ed4-9453-127911372fe6,0},
{a2207540-1400-11d6-a3c7-0050bae0a776,0},
{b44ba719-945c-445c-8aab-1088fa4df16e,0}
})V8";

/// Периодичность регистра: имя платформы и число описателя.
constexpr detail::ObjectKindPropertyValueEntry kInformationRegisterPeriodicityValues[] = {
    {u"Nonperiodical", u"0", u"Непериодический"},
    {u"Second", u"1", u"По секунде"},
    {u"Minute", u"2", u"По минуте"},
    {u"Hour", u"3", u"По часу"},
    {u"Day", u"4", u"По дню"},
    {u"Month", u"5", u"По месяцу"},
    {u"Quarter", u"6", u"По кварталу"},
    {u"Year", u"7", u"По году"},
};

constexpr detail::ObjectKindPropertyValueEntry kInformationRegisterFlagValues[] = {
    {u"true", u"1", u"Включить"},
    {u"false", u"0", u"Выключить"},
};

constexpr detail::ObjectKindPropertyEntry kInformationRegisterProperties[] = {
    {u"PERIODICITY", u"Периодичность", u"0", kInformationRegisterPeriodicityValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"HELP", u"Справка в содержании", u"0", kInformationRegisterFlagValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"STANDARDCOMMANDS", u"Стандартные команды", u"1", kInformationRegisterFlagValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"MAINFILTER", u"Основной отбор по периоду", u"0", kInformationRegisterFlagValues,
     ObjectPropertyKind::Named, false, u"", u""},
};

constexpr detail::ObjectKindEntry kInformationRegisterKind = {
    u"InformationRegister",
    u"Регистр сведений",
    u"Регистры сведений",
    u"Добавить регистр сведений…",
    u"Свойства регистра сведений…",
    u"Удалить регистр сведений…",
    u"13134201-f60b-11d5-a3c7-0050bae0a776",
    ObjectKindStorage::Applied,
    // Регистр занимает таблицу `_InfoRg<номер>`; таблицу, поля, индексы,
    // `DBSCHEMA` и `DBNames` заводит то же применение (ADR-0118).
    true,
    kInformationRegisterTemplate,
    // Значения по умолчанию описателя: служебные поля, которые не правятся.
    u"",
    u"RECORD_TYPEID;RECORD_VALUEID;MANAGER_TYPEID;MANAGER_VALUEID;SELECTION_TYPEID;"
    u"SELECTION_VALUEID;LIST_TYPEID;LIST_VALUEID;RECORDSET_TYPEID;RECORDSET_VALUEID;"
    u"RECORDKEY_TYPEID;RECORDKEY_VALUEID;RECORDMANAGER_TYPEID;RECORDMANAGER_VALUEID",
    kInformationRegisterProperties,
    {},
};
