#pragma once

#include "v8/form/form.h"

#include <string>
#include <utility>
#include <vector>

namespace v8::metadata::cf {
struct Configuration;
class Reader;
} // namespace v8::metadata::cf

namespace v8::form {

/// Имена элементов стиля конфигурации: GUID → имя.
///
/// Двоичная форма ссылается на стиль GUID-ом (`{3,{0,guid}}`), а XML-выгрузка
/// пишет имя (`style:ИтогиФон`).  Просмотрщик знает только имена, поэтому
/// ссылки нужно перевести в имя до раскраски формы.  Собираются обе коллекции
/// конфигурации — «Стили» и «Элементы стиля»: платформа хранит оба вида в
/// одном пространстве GUID.
std::vector<std::pair<std::u16string, std::u16string>> styleNamesFromConfiguration(
    const v8::metadata::cf::Configuration& configuration);

/// Заменяет в форме и её элементах ссылки `style-guid:<GUID>` на
/// `style:<имя>` по таблице `names`.  Неизвестный GUID остаётся как есть:
/// цвет тогда не рисуется, но сам токен виден в инспекторе.  Ссылка на шрифт
/// (`<Font ref="style:…">` в выгрузке и `style-guid:<GUID>` в записи формы)
/// переводится тем же именем: имя и GUID — две записи одного элемента стиля
/// (ADR-0232).
void applyStyleNames(const std::vector<std::pair<std::u16string, std::u16string>>& names,
                     Form* form);

/// Имена общих картинок конфигурации: GUID → имя (коллекция «Общие картинки»).
/// Двоичная форма ссылается на картинку GUID-ом (`{4,1,{0,guid},…}`), а
/// XML-выгрузка пишет её имя (`CommonPicture.Отчеты`).
std::vector<std::pair<std::u16string, std::u16string>> pictureNamesFromConfiguration(
    const v8::metadata::cf::Configuration& configuration);

/// Заменяет в форме ссылки `CommonPicture.<GUID>` на `CommonPicture.<имя>`:
/// после этого рендерер узнаёт пиктограмму команды и рисует её значок.
void applyPictureNames(const std::vector<std::pair<std::u16string, std::u16string>>& names,
                       Form* form);

/// Имя стандартной пиктограммы платформы по номеру из записи двоичной формы
/// (`StdPicture.InputFieldClear`, `StdPicture.Print`, …).  Пустая строка —
/// номер не опознан: вызывающий оставляет номер в тексте картинки.
std::u16string standardPictureName(int number);

/// Шрифт элемента стиля из XML-выгрузки (`StyleItems/<Имя>.xml`).  `false` —
/// элемент стиля не шрифт (цвет, рамка, …) или XML не разобран; `name` тогда
/// пустое.
bool parseStyleItemFontXml(std::u16string_view xml, std::u16string* name,
                           FontSpec* font);

/// Шрифты элементов стиля конфигурации: имя и GUID → `FontSpec`.
///
/// Двоичная форма ссылается на элемент стиля GUID-ом, а сам элемент лежит в
/// той же конфигурации текстом `{1,{3,1,{…,{7,2,…},0},…}}` — запись шрифта
/// внутри читается тем же правилом, что и `<Font>` элемента формы.  Без этого
/// раскладка формы из базы рисовала надписи темой, а из выгрузки — настоящим
/// шрифтом: у «Поиска документа по QR-коду» надпись занимала 249 px против
/// 20 и уводила кнопку на 289 вместо 60 (ADR-0232).
///
/// Ключи записаны и именем, и GUID-ом, поэтому `resolveStyleFonts` работает
/// до и после `applyStyleNames`.
std::vector<std::pair<std::u16string, FontSpec>> styleFontsFromConfiguration(
    const v8::metadata::cf::Configuration& configuration,
    const v8::metadata::cf::Reader& reader);

/// Подставляет шрифты элементов стиля в элементы формы: `style:Имя`
/// раскрывается по цепочке ссылок до собственных атрибутов (семейство,
/// размер, начертания) или до стандартного шрифта платформы (`NormalTextFont`),
/// у которого остаются только начертания элемента стиля.
void resolveStyleFonts(const std::vector<std::pair<std::u16string, FontSpec>>& fonts,
                       Form* form);

} // namespace v8::form
