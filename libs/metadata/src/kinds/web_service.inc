/// Web-сервис: коллекция `8657032e-7740-4e1d-a3ba-5dd6e8afb78f`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0110): в базу загрузили web-сервисы
/// из XML-выгрузки, платформа записала описатель
/// `{1,{4,"<пространство имён>",{3,{1,0,<uuid>},"<имя>",<синоним>,
/// "<комментарий>",0,0,<нулевой UUID>,0},{0,0},"<файл публикации>",{0},
/// <использование сеансов>,<время жизни сеанса>},1,{<класс операций>,0}}`.
///
/// Свойства платформы:
/// - `Namespace` обязателен: без него платформа не грузит сервис;
/// - `DescriptorFileName` — имя файла публикации (`ws1.1cws` в выгрузке).
///   Платформа требует уникальности этого имени в конфигурации, поэтому
///   движок подставляет `<имя>.1cws`, а свойство можно переписать;
/// - `ReuseSessions`: `DontUse` 0, `Use` 1, `AutoUse` 2; время жизни сеанса
///   по умолчанию 20 секунд.
///
/// Состав сервиса — операции с параметрами — пока только читается: движок
/// пишет пустой список операций `{<класс>,0}`, платформа такой сервис
/// принимает.  Модуль сервиса — payload `<uuid>.0` в контейнере 1.5.
constexpr char16_t kWebServiceTemplate[] = uR"V8({1,
{4,"@NAMESPACE@",
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},
{0,0},"@FILE@",
{0},@REUSE@,20},1,
{36186084-c23a-43bd-876c-a3a8ba1a9622,0}
})V8";

/// Использование сеансов: числа платформы (ADR-0110).
constexpr detail::ObjectKindPropertyValueEntry kWebServiceReuseValues[] = {
    {u"DontUse", u"0", u"Не использовать"},
    {u"Use", u"1", u"Использовать"},
    {u"AutoUse", u"2", u"Использовать автоматически"},
};

constexpr detail::ObjectKindPropertyEntry kWebServiceProperties[] = {
    {u"NAMESPACE", u"Пространство имён", u"", {}, ObjectPropertyKind::Text, true, u"", u"",
     nullptr},
    {u"FILE", u"Файл публикации", u"", {}, ObjectPropertyKind::Text, false, u"", u"",
     u"@RAWNAME@.1cws"},
    {u"REUSE", u"Использование сеансов", u"0", kWebServiceReuseValues,
     ObjectPropertyKind::Named, false, u"", u"", nullptr},
};

/// Модуль сервиса — контейнер 1.5 рядом с описателем (`<uuid>.0`).  Без модуля
/// платформа сервис принимает, поэтому при создании payload не пишется.
constexpr detail::ObjectKindPayloadEntry kWebServicePayloads[] = {
    {u"0", u"Модуль", ObjectPayloadKind::Module, nullptr, 0, nullptr, nullptr},
};

constexpr detail::ObjectKindEntry kWebServiceKind = {
    u"WebService",
    u"Web-сервис",
    u"Web-сервисы",
    u"Добавить Web-сервис…",
    u"Свойства Web-сервиса…",
    u"Удалить Web-сервис…",
    u"8657032e-7740-4e1d-a3ba-5dd6e8afb78f",
    ObjectKindStorage::Applied,
    false,
    kWebServiceTemplate,
    u"",
    u"",
    kWebServiceProperties,
    kWebServicePayloads,
};
