#pragma once

#include <string>
#include <string_view>

namespace v8::metadata::detail {

/// Текст файла объекта конфигурации `{2,{<uuid>},…}` — корень метаданных
/// конфигурации: имя, язык по умолчанию и пустые списки классов объектов
/// (ADR-0033).  Текст воспроизводит файл, который пишет платформа 8.3.27 для
/// пустой конфигурации; `objectId` и `languageUuid` — идентификаторы объектов,
/// которые для каждой конфигурации свои.
std::u16string configurationObjectText(std::u16string_view name, std::u16string_view uuid,
                                       std::u16string_view objectId,
                                       std::u16string_view languageUuid);

} // namespace v8::metadata::detail
