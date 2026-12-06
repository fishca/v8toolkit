/// WebSocket-клиент: коллекция `a7641777-7813-45c6-96ef-9d51587a6ac6`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0111): в базу загрузили
/// WebSocket-клиент из XML-выгрузки, платформа записала описатель
/// `{1,{0,{3,{1,0,<uuid>},"<имя>",<синоним>,"<комментарий>",0,0,
/// <нулевой UUID>,0},0,"<адрес сервера>","<пользователь>","<пароль>",
/// {0},0,<аутентификация ОС>,<таймаут>,0},0}`.
///
/// Свойства платформы:
/// - `ServerURL` — адрес сервера (`ws://…`); в описателе строка без кавычек
///   вокруг адреса не хранится — кавычки ставит шаблон;
/// - `User` и `Password` — учётные данные, пустые строки допустимы;
/// - `UseOSAuthentication` — аутентификация средствами ОС: `0` выключена,
///   `1` включена;
/// - `Timeout` — таймаут соединения, по умолчанию 30; движок пишет умолчание,
///   отдельным свойством таймаут пока не настраивается.
///
/// Порождаемых типов у вида нет: в выгрузке у `WebSocketClient` нет
/// `InternalInfo`, поэтому в описателе нет ни TypeId/ValueId, ни payload.

constexpr char16_t kWebSocketClientTemplate[] = uR"V8({1,
{0,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},0,"@URL@","@USER@","@PASSWORD@",
{0},0,@OSAUTH@,30,0},0})V8";

/// Аутентификация средствами ОС: числа платформы (ADR-0111).
constexpr detail::ObjectKindPropertyValueEntry kWebSocketClientOsAuthValues[] = {
    {u"false", u"0", u"Нет"},
    {u"true", u"1", u"Да"},
};

constexpr detail::ObjectKindPropertyEntry kWebSocketClientProperties[] = {
    {u"URL", u"Адрес сервера", u"", {}, ObjectPropertyKind::Text, false, u"", u"", nullptr},
    {u"USER", u"Пользователь", u"", {}, ObjectPropertyKind::Text, false, u"", u"", nullptr},
    {u"PASSWORD", u"Пароль", u"", {}, ObjectPropertyKind::Text, false, u"", u"", nullptr},
    {u"OSAUTH", u"Аутентификация ОС", u"0", kWebSocketClientOsAuthValues,
     ObjectPropertyKind::Named, false, u"", u"", nullptr},
};

constexpr detail::ObjectKindEntry kWebSocketClientKind = {
    u"WebSocketClient",
    u"WebSocket-клиент",
    u"WebSocket-клиенты",
    u"Добавить WebSocket-клиент…",
    u"Свойства WebSocket-клиента…",
    u"Удалить WebSocket-клиент…",
    u"a7641777-7813-45c6-96ef-9d51587a6ac6",
    ObjectKindStorage::Applied,
    false,
    kWebSocketClientTemplate,
    u"",
    u"",
    kWebSocketClientProperties,
    {},
};
