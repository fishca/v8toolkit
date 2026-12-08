#pragma once

#include <string>
#include <utility>
#include <vector>

namespace v8::metadata::cf {
struct Configuration;
}

namespace v8::form {

struct Form;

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

} // namespace v8::form
