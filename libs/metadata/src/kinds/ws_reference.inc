/// WS-ссылка: коллекция `d26096fb-7a5d-4df9-af63-47d04771fa9b`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0111): в базу загрузили WS-ссылку
/// из XML-выгрузки, платформа записала описатель
/// `{1,{2,{"<адрес описания>",0},{3,{1,0,<uuid>},"<имя>",<синоним>,
/// "<комментарий>",0,0,<нулевой UUID>,0},<TypeId>,<ValueId>},0}`.
///
/// Свойства платформы:
/// - `LocationURL` — адрес WSDL-описания; без него платформа ссылку принимает
///   (описатель с пустой строкой), поэтому свойство необязательное.
///
/// Ссылочного типа у вида нет: `InternalInfo` в выгрузке несёт только
/// `WSReferenceManager`, поэтому описатель хранит пару TypeId/ValueId
/// менеджера.  Описание WSDL в `CONFIG` не сохраняется: платформа берёт его
/// по адресу, файла рядом с описателем нет.
constexpr char16_t kWsReferenceTemplate[] = uR"V8({1,
{2,
{"@LOCATIONURL@",0},
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},@TYPE_ID@,@VALUE_ID@},0})V8";

constexpr detail::ObjectKindPropertyEntry kWsReferenceProperties[] = {
    {u"LOCATIONURL", u"Адрес описания", u"", {}, ObjectPropertyKind::Text, false, u"", u"",
     nullptr},
};

constexpr detail::ObjectKindEntry kWsReferenceKind = {
    u"WSReference",
    u"WS-ссылка",
    u"WS-ссылки",
    u"Добавить WS-ссылку…",
    u"Свойства WS-ссылки…",
    u"Удалить WS-ссылку…",
    u"d26096fb-7a5d-4df9-af63-47d04771fa9b",
    ObjectKindStorage::Applied,
    false,
    kWsReferenceTemplate,
    u"",
    u"TYPE_ID;VALUE_ID",
    kWsReferenceProperties,
    {},
};
