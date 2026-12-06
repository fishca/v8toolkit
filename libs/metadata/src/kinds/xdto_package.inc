/// XDTO-пакет: коллекция `cc9df798-7c94-4616-97d2-7aa0b7bc515e`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0110): в базу загрузили XDTO-пакеты
/// из XML-выгрузки, платформа записала описатель
/// `{1,{1,{3,{1,0,<uuid>},"<имя>",<синоним>,"<комментарий>",0,0,
/// <нулевой UUID>,0},"<пространство имён>"},0}`.  Пространство имён —
/// свойство `Namespace` XML-выгрузки; платформа принимает пакет и без него
/// (описатель с пустой строкой), поэтому свойство необязательное.
///
/// Модель пакета — отдельный payload `<uuid>.0`: текст XML-модели с BOM,
/// который в выгрузке лежит в `Ext/Package.bin`.  Пакет без модели платформа
/// принимает, поэтому при создании payload не пишется; файл кладёт
/// `setpayload`.
constexpr char16_t kXdtoPackageTemplate[] = uR"V8({1,
{1,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},"@NAMESPACE@"},0})V8";

constexpr detail::ObjectKindPropertyEntry kXdtoPackageProperties[] = {
    {u"NAMESPACE", u"Пространство имён", u"", {}, ObjectPropertyKind::Text, false, u"", u"",
     nullptr},
};

/// Модель пакета пишется отдельной командой: без неё описатель остаётся
/// XDTO-пакетом без модели, платформа такой объект принимает.
constexpr detail::ObjectKindPayloadEntry kXdtoPackagePayloads[] = {
    {u"0", u"Модель пакета", ObjectPayloadKind::Raw, nullptr, 0, nullptr, nullptr},
};

constexpr detail::ObjectKindEntry kXdtoPackageKind = {
    u"XDTOPackage",
    u"XDTO-пакет",
    u"XDTO-пакеты",
    u"Добавить XDTO-пакет…",
    u"Свойства XDTO-пакета…",
    u"Удалить XDTO-пакет…",
    u"cc9df798-7c94-4616-97d2-7aa0b7bc515e",
    ObjectKindStorage::Applied,
    false,
    kXdtoPackageTemplate,
    u"",
    u"",
    kXdtoPackageProperties,
    kXdtoPackagePayloads,
};
