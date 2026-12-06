/// HTTP-сервис: коллекция `0fffc09c-8f4c-47cc-b41c-8d5c5a221d79`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0110): в базу загрузили HTTP-сервисы
/// из XML-выгрузки, платформа записала описатель
/// `{1,{2,"<корневой URL>",{3,{1,0,<uuid>},"<имя>",<синоним>,"<комментарий>",
/// 0,0,<нулевой UUID>,0},<использование сеансов>,<время жизни сеанса>},1,
/// {<класс шаблонов URL>,0}}`.
///
/// Свойства платформы:
/// - `RootURL` обязателен: без него платформа не грузит сервис;
/// - `ReuseSessions`: `DontUse` 0, `Use` 1, `AutoUse` 2 (замер совпал с
///   web-сервисом); время жизни сеанса по умолчанию 20 секунд.
///
/// Состав сервиса — шаблоны URL с методами — пока только читается: движок
/// пишет пустой список `{<класс>,0}`, платформа такой сервис принимает.
/// Модуль сервиса — payload `<uuid>.0` в контейнере 1.5.
constexpr char16_t kHttpServiceTemplate[] = uR"V8({1,
{2,"@ROOTURL@",
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},@REUSE@,20},1,
{ec6896c2-9b28-42d8-9140-48491146b8ea,0}
})V8";

/// Использование сеансов: числа платформы (ADR-0110).
constexpr detail::ObjectKindPropertyValueEntry kHttpServiceReuseValues[] = {
    {u"DontUse", u"0", u"Не использовать"},
    {u"Use", u"1", u"Использовать"},
    {u"AutoUse", u"2", u"Использовать автоматически"},
};

constexpr detail::ObjectKindPropertyEntry kHttpServiceProperties[] = {
    {u"ROOTURL", u"Корневой URL", u"", {}, ObjectPropertyKind::Text, true, u"", u"", nullptr},
    {u"REUSE", u"Использование сеансов", u"0", kHttpServiceReuseValues,
     ObjectPropertyKind::Named, false, u"", u"", nullptr},
};

/// Модуль сервиса — контейнер 1.5 рядом с описателем (`<uuid>.0`).  Без модуля
/// платформа сервис принимает, поэтому при создании payload не пишется.
constexpr detail::ObjectKindPayloadEntry kHttpServicePayloads[] = {
    {u"0", u"Модуль", ObjectPayloadKind::Module, nullptr, 0, nullptr, nullptr},
};

constexpr detail::ObjectKindEntry kHttpServiceKind = {
    u"HTTPService",
    u"HTTP-сервис",
    u"HTTP-сервисы",
    u"Добавить HTTP-сервис…",
    u"Свойства HTTP-сервиса…",
    u"Удалить HTTP-сервис…",
    u"0fffc09c-8f4c-47cc-b41c-8d5c5a221d79",
    ObjectKindStorage::Applied,
    false,
    kHttpServiceTemplate,
    u"",
    u"",
    kHttpServiceProperties,
    kHttpServicePayloads,
};
