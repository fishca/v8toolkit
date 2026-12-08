#pragma once

#include "v8/form/form.h"

#include <string>
#include <utility>
#include <vector>

namespace v8::metadata::cf {
struct Configuration;
}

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
/// цвет тогда не рисуется, но сам токен виден в инспекторе.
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

/// Подставляет шрифты элементов стиля в элементы формы: `style:Имя`
/// раскрывается по цепочке ссылок до собственных атрибутов (семейство,
/// размер, начертания) или до стандартного шрифта платформы (`NormalTextFont`),
/// у которого остаются только начертания элемента стиля.
void resolveStyleFonts(const std::vector<std::pair<std::u16string, FontSpec>>& fonts,
                       Form* form);

} // namespace v8::form
