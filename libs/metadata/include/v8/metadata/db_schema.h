#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace v8::metadata {

/// Описание нового поля таблицы для перестроения: то, что нужно и описанию
/// таблицы (`DBSCHEMA`), и её физической раскладке (ADR-0043).
struct TableFieldDraft {
    /// Имя поля без префикса: `Fld63` (в таблице — `_FLD63`).
    std::u16string name;
    /// `S` — строка, `N` — число, `D` — дата, `B` — булево, `R` — ссылка.
    char16_t type = u'S';
    /// Для `R`: имя таблицы-цели в схеме, например `Reference53`.
    std::u16string referenceTable;
    /// Составная ссылка: схема платформы — `{2,{"E",0,0,"",0},{"R",0,0,"",4}}`.
    bool compositeReference = false;
    std::uint32_t length = 20;
    std::uint32_t digits = 10;
    std::uint32_t fraction = 2;
};

/// Добавляет поле в описание таблицы `Reference<number>` внутри текста
/// `DBSCHEMA`: считает число полей, дописывает поле перед закрывающей скобкой
/// списка и увеличивает счётчик.  Текст остаётся в формате платформы.
std::optional<std::u16string> addSchemaField(std::u16string_view schema,
                                             std::uint32_t tableNumber,
                                             const TableFieldDraft& field,
                                             std::u16string* error);

/// Сколько полей у таблицы `Reference<number>` по тексту `DBSCHEMA`; пусто,
/// если таблицы в описании нет.
std::optional<std::uint32_t> schemaFieldCount(std::u16string_view schema,
                                              std::uint32_t tableNumber);

/// Убирает поле из описания таблицы `Reference<number>`: удаляет узел и
/// уменьшает счётчик полей.  Запись в `DBNames` платформа при удалении
/// реквизита оставляет на месте — так же поступаем и мы.
/// То же, но таблица задаётся своим именем в схеме: `Reference53`, `VT80`.
std::optional<std::u16string> addSchemaFieldByName(std::u16string_view schema,
                                                   std::u16string_view tableName,
                                                   const TableFieldDraft& field,
                                                   std::u16string* error);
std::optional<std::u16string> removeSchemaFieldByName(std::u16string_view schema,
                                                      std::u16string_view tableName,
                                                      const std::u16string& fieldName,
                                                      std::u16string* error);

std::optional<std::u16string> removeSchemaField(std::u16string_view schema,
                                                std::uint32_t tableNumber,
                                                const std::u16string& fieldName,
                                                std::u16string* error);

/// Добавляет запись поля в `DBNames`: `{<guid>,"Fld",<number>}` и сдвигает
/// счётчики в заголовке.  `fieldNumber` — тот же номер, что у `Fld<number>`.
std::optional<std::u16string> addDbNamesField(std::u16string_view names,
                                              const std::u16string& fieldGuid,
                                              std::uint32_t fieldNumber, std::u16string* error);

/// Максимальный номер поля в `DBNames` (для выбора номера нового поля).
std::optional<std::uint32_t> maxDbNamesField(std::u16string_view names);

} // namespace v8::metadata
