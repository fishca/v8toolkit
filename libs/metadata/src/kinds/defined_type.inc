/// Определяемый тип: коллекция `c045099e-13b9-4fb6-9d50-fca00202971e`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0106):
/// `{1,{0,<TypeId>,<ValueId>,{3,<общие поля>},{"Pattern",<тип>,…}},0}`.
/// Два UUID после нуля — внутренние идентификаторы порождённого типа
/// (`InternalInfo`/`GeneratedType`); платформа генерирует их при создании, а
/// движок подставляет новые UUID на каждое создание (как у хранилища настроек).
///
/// Свойство «Тип» — набор типов определяемого типа.  В описателе он выглядит
/// как `{"Pattern",{"#",<TypeId>},…}`, где `<TypeId>` — идентификатор
/// ссылочного типа объекта (`CatalogRef.Товары`, `DocumentRef.Заказ`,
/// `DefinedType.ТестТип`).  Движок принимает пути объектов и переводит их в
/// TypeId по заголовку описателя цели: у справочника, документа, плана обмена и
/// плана видов характеристик это третье значение заголовка, у перечисления и
/// определяемого типа — первое (замер ADR-0106).  Примитивные типы
/// (`{"S"}` и подобные) и классовые (`{"#",60ea359f,…}`) движок сохраняет, но
/// не редактирует: в свойстве они показываются как есть, правка требует пути.
constexpr char16_t kDefinedTypeTemplate[] = uR"V8({1,
{0,@TYPE_ID@,@VALUE_ID@,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},
@TYPE@
},0})V8";

constexpr detail::ObjectKindPropertyEntry kDefinedTypeProperties[] = {
    {u"TYPE", u"Тип", u"", {}, ObjectPropertyKind::TypeList, true,
     u"Catalog;Document;Enum;ExchangePlan;ChartOfCharacteristicTypes;DefinedType", u""},
};

constexpr detail::ObjectKindEntry kDefinedTypeKind = {
    u"DefinedType",
    u"Определяемый тип",
    u"Определяемые типы",
    u"Добавить определяемый тип…",
    u"Свойства определяемого типа…",
    u"Удалить определяемый тип…",
    u"c045099e-13b9-4fb6-9d50-fca00202971e",
    ObjectKindStorage::Applied,
    false,
    kDefinedTypeTemplate,
    u"",
    u"TYPE_ID;VALUE_ID",
    kDefinedTypeProperties,
    {},
};

