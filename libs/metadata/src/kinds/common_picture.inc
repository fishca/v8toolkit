/// Общая картинка: коллекция `7dcd43d9-aca5-4926-b549-1842e6a4e8cf`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0109): в базу загрузили общие
/// картинки из XML-выгрузки, платформа записала описатель
/// `{1,{4,{3,{1,0,<uuid>},"<имя>",<синоним>,"<комментарий>",0,0,
/// <нулевой UUID>,0},<доступность для выбора>,<доступность для оформления>},0}`.
/// Два последних числа — флаги `AvailabilityForChoice`/`AvailabilityForAppearance`
/// XML-выгрузки: у картинки с обоими включёнными флагами `1,1`, с выключенными —
/// `0,0`.
///
/// Сама картинка — отдельный payload `<uuid>.0`: текст
/// `{1,{<прозрачность>,0,-1,-1},{{#base64:…}}}`.  Первое число заголовка —
/// флаг `LoadTransparent` XML-выгрузки: у платформенных картинок с
/// прозрачностью он `1`; `-1,-1` — размер берётся из файла (у картинки,
/// созданной Конфигуратором, платформа иногда пишет сюда размер отображения).
/// Движок пишет `-1,-1`, а при замене файла сохраняет прозрачность прежнего
/// payload.  Формат файла (PNG, BMP, SVG) заголовок не хранит — платформа
/// определяет его по самому файлу.
constexpr char16_t kCommonPictureTemplate[] = uR"V8({1,
{4,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},@CHOICE@,@APPEARANCE@},0})V8";

/// Флаги картинки: доступность для выбора и для оформления (ADR-0109).
constexpr detail::ObjectKindPropertyValueEntry kCommonPictureFlagValues[] = {
    {u"false", u"0", u"Нет"},
    {u"true", u"1", u"Да"},
};

constexpr detail::ObjectKindPropertyEntry kCommonPictureProperties[] = {
    {u"CHOICE", u"Доступность для выбора", u"0", kCommonPictureFlagValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"APPEARANCE", u"Доступность для оформления", u"0", kCommonPictureFlagValues,
     ObjectPropertyKind::Named, false, u"", u""},
};

/// Тело картинки пишется отдельной командой: без файла описатель остаётся
/// картинкой без изображения, платформа такой объект принимает.
constexpr detail::ObjectKindPayloadEntry kCommonPicturePayloads[] = {
    {u"0", u"Картинка", ObjectPayloadKind::Picture, nullptr, 0, nullptr, nullptr},
};

constexpr detail::ObjectKindEntry kCommonPictureKind = {
    u"CommonPicture",
    u"Общая картинка",
    u"Общие картинки",
    u"Добавить общую картинку…",
    u"Свойства общей картинки…",
    u"Удалить общую картинку…",
    u"7dcd43d9-aca5-4926-b549-1842e6a4e8cf",
    ObjectKindStorage::Applied,
    false,
    kCommonPictureTemplate,
    u"",
    u"",
    kCommonPictureProperties,
    kCommonPicturePayloads,
};
