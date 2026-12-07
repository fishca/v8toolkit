/// План счетов: коллекция `238e7e88-3c5f-48b2-8a3b-81ebbecb20ed`.
///
#include "../chart_of_accounts_template.h"

/// Описатель снят с платформы 8.3.27 (ADR-0120): план `ТестовыйПлан` загружен
/// в пустую базу через `ibcmd config import` + `config apply`.  Заголовок
/// `{32,<14 UUID>}` — семь пар `TypeId`/`ValueId` (объект, ссылка, выборка,
/// список, менеджер, `ExtDimensionTypes`, строка `ExtDimensionTypes`).
/// Коллекции в корне: реквизиты `0df30176`, макеты `3daea016`, формы
/// `4c7fec95`, команды `5372e285`, табличные части `6e65cbf5`, признаки
/// учёта `78bd1243` и признаки учёта субконто `c70ca527`; при создании они
/// пусты.
///
/// Длины кода и наименования платформенные (8 и 120), реквизиты, признаки
/// учёта и субконто пока не пишутся.
constexpr detail::ObjectKindEntry kChartOfAccountsKind = {
    u"ChartOfAccounts",
    u"План счетов",
    u"Планы счетов",
    u"Добавить план счетов…",
    u"Свойства плана счетов…",
    u"Удалить план счетов…",
    u"238e7e88-3c5f-48b2-8a3b-81ebbecb20ed",
    ObjectKindStorage::Applied,
    // План занимает таблицу `_Acc<номер>`; поля, индексы, `DBSCHEMA` и
    // `DBNames` заводит тот же код создания (ADR-0120).
    true,
    kChartOfAccountsTemplate,
    // Маска кода содержит `@` и вынесена из шаблона в значение по умолчанию
    // (иначе разбор заполнителей принял бы её за заполнитель).
    u"CODEMASK=@@@.@@.@",
    u"OBJECT_TYPEID;OBJECT_VALUEID;REF_TYPEID;REF_VALUEID;SELECTION_TYPEID;"
    u"SELECTION_VALUEID;LIST_TYPEID;LIST_VALUEID;MANAGER_TYPEID;MANAGER_VALUEID;"
    u"EXTDIMENSIONTYPES_TYPEID;EXTDIMENSIONTYPES_VALUEID;"
    u"EXTDIMENSIONTYPESROW_TYPEID;EXTDIMENSIONTYPESROW_VALUEID",
    {},
    {},
};
