/// Общий макет: коллекция `0c89c792-16c3-11d5-b96b-0050bae0a95d`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0109): в базу загрузили общие макеты
/// всех типов из XML-выгрузки, платформа записала описатель
/// `{1,{4,{3,{1,0,<uuid>},"<имя>",<синоним>,"<комментарий>",0,0,
/// <нулевой UUID>,0},<тип макета>},0}`.  Тип макета — число платформы:
/// табличный документ `0`, двоичные данные `1`, активный документ `2`,
/// HTML-документ `3`, текстовый документ `4`, графическая схема `5`, схема
/// компоновки данных `6`; замер подтвердил `0`, `1`, `3`, `4` и `6` (остальные
/// два числа — порядок перечисления платформы).
///
/// Тело макета — отдельный payload `<uuid>.0`, и раскладка зависит от типа:
/// у двоичных данных это текст `{1,{#base64:…}}`, у табличного документа —
/// байты MXL (сигнатура `MOXCEL`), у текстового документа — байты файла,
/// у схемы компоновки — байты формата схемы.  Поэтому раскладку выбирает
/// свойство `TYPE` (ADR-0109).  При создании тело не пишется: макет без
/// содержимого платформа принимает, а `setpayload` кладёт файл.
constexpr char16_t kCommonTemplateTemplate[] = uR"V8({1,
{4,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},@TYPE@},0})V8";

/// Тип макета: имя платформы, число описателя и подпись конфигуратора.
constexpr detail::ObjectKindPropertyValueEntry kCommonTemplateTypeValues[] = {
    {u"SpreadsheetDocument", u"0", u"Табличный документ"},
    {u"BinaryData", u"1", u"Двоичные данные"},
    {u"ActiveDocument", u"2", u"Активный документ"},
    {u"HTMLDocument", u"3", u"HTML-документ"},
    {u"TextDocument", u"4", u"Текстовый документ"},
    {u"GraphicalSchema", u"5", u"Графическая схема"},
    {u"DataCompositionSchema", u"6", u"Схема компоновки данных"},
};

constexpr detail::ObjectKindPropertyEntry kCommonTemplateProperties[] = {
    {u"TYPE", u"Тип макета", u"0", kCommonTemplateTypeValues,
     ObjectPropertyKind::Named, false, u"", u""},
};

/// Раскладка тела выбирается типом макета: base64 только у двоичных данных
/// (`1`), остальные типы лежат байтами (ADR-0109).
constexpr detail::ObjectKindPayloadEntry kCommonTemplatePayloads[] = {
    {u"0", u"Макет", ObjectPayloadKind::Binary, nullptr, 0, u"TYPE", u"1"},
};

constexpr detail::ObjectKindEntry kCommonTemplateKind = {
    u"CommonTemplate",
    u"Общий макет",
    u"Общие макеты",
    u"Добавить общий макет…",
    u"Свойства общего макета…",
    u"Удалить общий макет…",
    u"0c89c792-16c3-11d5-b96b-0050bae0a95d",
    ObjectKindStorage::Applied,
    false,
    kCommonTemplateTemplate,
    u"",
    u"",
    kCommonTemplateProperties,
    kCommonTemplatePayloads,
};
