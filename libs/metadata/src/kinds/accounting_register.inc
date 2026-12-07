/// Регистр бухгалтерии: коллекция `2deed9b8-0056-4ffe-a473-c20a6c32a0bc`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0121): регистр `ТестовыйБух`
/// загружен в пустую базу через `ibcmd config import` + `config apply`.
/// Заголовок описателя — 31 элемент; его сборка (блок стандартных реквизитов
/// по картам типов, версия заголовка по длине корректировки периода) живёт в
/// `accounting_registers.inc`.
///
/// Шаблон содержит пустые заготовки коллекций измерений `35b63b9d-…` и
/// ресурсов `63405499-…`; движок заменяет их полями и заводит таблицы
/// `_AccRg<номер>`, `_AccRgAT0<номер>`, при корреспонденции `_AccRgCT<номер>`
/// и `_AccRgOpt<номер>`.
#include "../accounting_register_template.h"

constexpr detail::ObjectKindPropertyValueEntry kAccountingRegisterCorrespondenceValues[] = {
    {u"true", u"1", u"Включить"},
    {u"false", u"0", u"Выключить"},
};

constexpr detail::ObjectKindPropertyValueEntry kAccountingRegisterLockValues[] = {
    {u"Automatic", u"0", u"Автоматический"},
    {u"Managed", u"1", u"Управляемый"},
};

constexpr detail::ObjectKindPropertyValueEntry kAccountingRegisterFullTextValues[] = {
    {u"Use", u"1", u"Использовать"},
    {u"DontUse", u"0", u"Не использовать"},
};

constexpr detail::ObjectKindPropertyEntry kAccountingRegisterProperties[] = {
    {u"CHARTOFACCOUNTS", u"План счетов", u"", {}, ObjectPropertyKind::Reference, true,
     u"ChartOfAccounts", u"", u""},
    {u"CORRESPONDENCE", u"Корреспонденция", u"0",
     kAccountingRegisterCorrespondenceValues, ObjectPropertyKind::Named, false, u"", u"", u""},
    {u"DATALOCK", u"Режим блокировки данных", u"0", kAccountingRegisterLockValues,
     ObjectPropertyKind::Named, false, u"", u"", u""},
    {u"FULLTEXTSEARCH", u"Полнотекстовый поиск", u"1", kAccountingRegisterFullTextValues,
     ObjectPropertyKind::Named, false, u"", u"", u""},
    {u"TOTALSSPLITTING", u"Разделитель итогов", u"0",
     kAccountingRegisterCorrespondenceValues, ObjectPropertyKind::Named, false, u"", u"", u""},
    {u"PERIODADJUSTMENT", u"Длина корректировки периода", u"1", {},
     ObjectPropertyKind::Text, false, u"", u"", u""},
};

constexpr detail::ObjectKindEntry kAccountingRegisterKind = {
    u"AccountingRegister",
    u"Регистр бухгалтерии",
    u"Регистры бухгалтерии",
    u"Добавить регистр бухгалтерии…",
    u"Свойства регистра бухгалтерии…",
    u"Удалить регистр бухгалтерии…",
    u"2deed9b8-0056-4ffe-a473-c20a6c32a0bc",
    ObjectKindStorage::Applied,
    // Регистр занимает до четырёх таблиц: движения, итоги по счетам, итоги
    // по корреспонденциям и опции; таблицы, поля, индексы, `DBSCHEMA` и
    // `DBNames` заводит то же применение (ADR-0121).
    true,
    kAccountingRegisterTemplate,
    u"",
    u"OBJECT_TYPEID;OBJECT_VALUEID;REF_TYPEID;REF_VALUEID;SELECTION_TYPEID;"
    u"SELECTION_VALUEID;LIST_TYPEID;LIST_VALUEID;MANAGER_TYPEID;MANAGER_VALUEID;"
    u"RECORDSET_TYPEID;RECORDSET_VALUEID;RECORDKEY_TYPEID;RECORDKEY_VALUEID",
    kAccountingRegisterProperties,
    {},
};
