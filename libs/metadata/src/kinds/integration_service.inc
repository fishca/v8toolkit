/// Сервис интеграции: коллекция `bf3420b0-f6f9-41a0-b83a-fe9d4ab0b65d`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0111): в базу загрузили сервис
/// интеграции из XML-выгрузки, платформа записала описатель
/// `{1,{0,{3,{1,0,<uuid>},"<имя>",<синоним>,"<комментарий>",0,0,
/// <нулевой UUID>,0},<TypeId>,<ValueId>,"<адрес>"},1,{<класс каналов>,0}}`.
///
/// Свойства платформы:
/// - `ExternalIntegrationServiceAddress` — адрес внешнего сервиса; без него
///   платформа сервис принимает (описатель с пустой строкой), поэтому
///   свойство необязательное.
///
/// Порождаемый тип у вида один — `IntegrationServiceManager`, поэтому
/// описатель хранит пару TypeId/ValueId менеджера.  Состав каналов
/// (`IntegrationServiceChannel`) пока только читается: движок пишет пустой
/// список каналов `{<класс>,0}`, платформа такой сервис принимает.  Модуль
/// сервиса — payload `<uuid>.0` в контейнере 1.5, как у web-сервиса.
constexpr char16_t kIntegrationServiceTemplate[] = uR"V8({1,
{0,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},@TYPE_ID@,@VALUE_ID@,"@ADDRESS@"},1,
{acb7e81f-0637-4ebd-88ff-954ba075ae51,0}
})V8";

constexpr detail::ObjectKindPropertyEntry kIntegrationServiceProperties[] = {
    {u"ADDRESS", u"Адрес сервиса интеграции", u"", {}, ObjectPropertyKind::Text, false, u"", u"",
     nullptr},
};

/// Модуль сервиса — контейнер 1.5 рядом с описателем (`<uuid>.0`).  Без модуля
/// платформа сервис принимает, поэтому при создании payload не пишется.
constexpr detail::ObjectKindPayloadEntry kIntegrationServicePayloads[] = {
    {u"0", u"Модуль", ObjectPayloadKind::Module, nullptr, 0, nullptr, nullptr},
};

constexpr detail::ObjectKindEntry kIntegrationServiceKind = {
    u"IntegrationService",
    u"Сервис интеграции",
    u"Сервисы интеграции",
    u"Добавить сервис интеграции…",
    u"Свойства сервиса интеграции…",
    u"Удалить сервис интеграции…",
    u"bf3420b0-f6f9-41a0-b83a-fe9d4ab0b65d",
    ObjectKindStorage::Applied,
    false,
    kIntegrationServiceTemplate,
    u"",
    u"TYPE_ID;VALUE_ID",
    kIntegrationServiceProperties,
    kIntegrationServicePayloads,
};
