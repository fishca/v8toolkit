/// План видов характеристик: коллекция `82a1b659-b220-4d94-a9bd-14d757b95a48`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0123): план `ТестПВХ` с длиной кода
/// 9 и длиной наименования 25 загружен в пустую файловую базу через
/// `ibcmd config import` + `config apply`; платформа завела таблицу `_Chrc86`.
/// Заголовок описателя — `{34,<12 UUID>}`: шесть пар `TypeId`/`ValueId`
/// (объект, ссылка, выборка, список, характеристика, менеджер), затем общий
/// блок `{0,{3,{1,0,uuid},имя,синоним,комментарий,0,0,000…,0}}`, тип значения
/// (`{"Pattern",…}`), признак иерархии, длины кода и наименования и блок
/// стандартных реквизитов.
///
/// Свойства вида правятся в шаблоне: тип значения (`VALUETYPE`) собирается из
/// путей объектов так же, как у определяемого типа (ADR-0106), длина кода и
/// наименования — числа в заголовке.  Значения характеристик во внешнем
/// справочнике (`CharacteristicExtValues`) не пишутся: заполнитель нулевой.
#include "../chart_of_characteristic_types_template.h"

constexpr detail::ObjectKindPropertyValueEntry kChartOfCharacteristicTypesHierarchicalValues[] = {
    {u"true", u"1", u"Включить"},
    {u"false", u"0", u"Выключить"},
};

constexpr detail::ObjectKindPropertyEntry kChartOfCharacteristicTypesProperties[] = {
    {u"CODELENGTH", u"Длина кода", u"9", {}, ObjectPropertyKind::Text, false, u"", u""},
    {u"DESCRIPTIONLENGTH", u"Длина наименования", u"25", {}, ObjectPropertyKind::Text, false,
     u"", u""},
    {u"HIERARCHICAL", u"Иерархический", u"0", kChartOfCharacteristicTypesHierarchicalValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"TYPE", u"Тип значения", u"{\"Pattern\"}", {}, ObjectPropertyKind::TypeList, false,
     u"Catalog;Document;Enum;ExchangePlan;ChartOfCharacteristicTypes;DefinedType", u""},
};

constexpr detail::ObjectKindEntry kChartOfCharacteristicTypesKind = {
    u"ChartOfCharacteristicTypes",
    u"План видов характеристик",
    u"Планы видов характеристик",
    u"Добавить план видов характеристик…",
    u"Свойства плана видов характеристик…",
    u"Удалить план видов характеристик…",
    u"82a1b659-b220-4d94-a9bd-14d757b95a48",
    ObjectKindStorage::Applied,
    // План занимает таблицу `_Chrc<номер>`; поля, индексы, `DBSCHEMA` и
    // `DBNames` заводит то же создание (ADR-0123).
    true,
    kChartOfCharacteristicTypesTemplate,
    u"CHARACTERISTICEXTVALUES=00000000-0000-0000-0000-000000000000",
    u"OBJECT_TYPEID;OBJECT_VALUEID;REF_TYPEID;REF_VALUEID;SELECTION_TYPEID;"
    u"SELECTION_VALUEID;LIST_TYPEID;LIST_VALUEID;CHARACTERISTIC_TYPEID;"
    u"CHARACTERISTIC_VALUEID;MANAGER_TYPEID;MANAGER_VALUEID",
    kChartOfCharacteristicTypesProperties,
    {},
};
