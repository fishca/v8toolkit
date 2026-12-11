#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "v8/metadata/object_kinds.h"

namespace v8::storage {
class DatabaseEditor;
} // namespace v8::storage

namespace v8::metadata {

/// Макеты объекта (`Справочник.Макет`, `Документ.Макет`, `Отчёт.Макет`,
/// `Обработка.Макет`, `ПланОбмена.Макет`, `ПланСчетов.Макет`,
/// `ПланВидовХарактеристик.Макет`).
///
/// Платформа хранит макет так же, как общий: файл-описатель `<uuid>` в
/// `CONFIG` и тело `<uuid>.0`.  Отличие — в описателе родителя: UUID макета
/// лежит не в списке класса корня конфигурации, а в коллекции
/// `Templates` (`3daea016-69b7-4ed4-9453-127911372fe6`) описателя объекта.
/// Замер 8.3.27 на документе с двумя макетами и на справочнике УТ 11.5.22
/// (`Справочник.Номенклатура`, три макета: `ПФ_MXL_КарточкаНоменклатуры` …):
///
/// ```
/// описатель макета:       {1,{2,<тип>,\n{3,\n{1,0,<uuid>},"<имя>",
///                                <синоним>,"<комментарий>",0,0,
///                                <нулевой UUID>,0}\n},0}
/// коллекция у документа:  {3daea016-69b7-4ed4-9453-127911372fe6,2,<uuid1>,<uuid2>}
/// коллекция у справочника:{3daea016-69b7-4ed4-9453-127911372fe6,0}   — до первого макета
/// ```
///
/// Номера типа макета — те же, что у общего (`common_template.inc`):
/// `SpreadsheetDocument` 0, `BinaryData` 1, `ActiveDocument` 2,
/// `HTMLDocument` 3, `TextDocument` 4, `GraphicalSchema` 5,
/// `DataCompositionSchema` 6.
///
/// Тело макета: табличный документ (MXL), текстовый документ и схема компоновки
/// лежат байтами как есть, двоичные данные — в обёртке `{1,{#base64:…}}`.

/// Владелец макета: вид объекта и имя.
struct TemplateOwner {
    /// `Catalog`, `Document`, `Report`, `DataProcessor`, `ExchangePlan`,
    /// `ChartOfAccounts`, `ChartOfCharacteristicTypes` (или русское название
    /// вида).
    std::u16string kind;
    std::u16string name;
};

/// Макет объекта в конфигурации.
struct ObjectTemplateInfo {
    std::u16string uuid;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    /// Имя типа платформы: `SpreadsheetDocument`, `TextDocument`, …
    std::u16string type;
};

/// Заготовка нового макета объекта.  Пустой `uuid` — сгенерировать;
/// пустой `type` — `SpreadsheetDocument`.
struct ObjectTemplateDraft {
    TemplateOwner owner;
    std::u16string name;
    std::u16string synonym;
    std::u16string comment;
    std::u16string type;
    std::u16string uuid;
};

/// Есть ли у вида коллекция макетов, которую пишет движок.
bool isTemplateOwnerKind(std::u16string_view kindOrTitle);

/// Макеты объекта из текущей конфигурации (`CONFIGSAVE`, если он есть, иначе
/// `CONFIG`) в порядке описателя.  Ошибка, если владелец не найден или его вид
/// не держит макетов.
bool listObjectTemplates(const std::filesystem::path& databasePath, std::u16string_view ownerKind,
                         std::u16string_view ownerName, std::vector<ObjectTemplateInfo>* templates,
                         std::u16string* error);

/// Создаёт макет объекта в применённой конфигурации: описатель `<uuid>`,
/// UUID в коллекции `Templates` описателя владельца и версии обоих файлов.
/// Имя проверяется теми же правилами, что имена объектов; занятые имена
/// отклоняются.  Тело не пишется — его кладёт `writeObjectTemplatePayload`.
bool addObjectTemplate(v8::storage::DatabaseEditor& editor, const ObjectTemplateDraft& draft,
                       ObjectResult* result, std::u16string* error);

/// Удаляет макет объекта: UUID убирается из коллекции `Templates` описателя
/// владельца, файлы `<uuid>` и `<uuid>.<n>` удаляются, записи в `versions`
/// снимаются, версия владельца поднимается.  Макет, которого нет, — ошибка.
bool removeObjectTemplate(v8::storage::DatabaseEditor& editor, std::u16string_view ownerKind,
                          std::u16string_view ownerName, std::u16string_view templateName,
                          ObjectResult* result, std::u16string* error);

/// Читает тело макета `<uuid>.0` байтами.  Отсутствующее тело — не ошибка:
/// `bytes` остаётся пустым.
bool readObjectTemplatePayload(const std::filesystem::path& databasePath,
                               std::u16string_view ownerKind, std::u16string_view ownerName,
                               std::u16string_view templateName, std::vector<std::uint8_t>* bytes,
                               std::u16string* error);

/// Пишет тело макета `<uuid>.0`; раскладка выбирается типом макета из его
/// описателя (двоичные данные — обёртка base64, остальные типы — байты как
/// есть).  Файла ещё не было — он создаётся; версия файла обновляется.
bool writeObjectTemplatePayload(v8::storage::DatabaseEditor& editor, std::u16string_view ownerKind,
                                std::u16string_view ownerName, std::u16string_view templateName,
                                const std::vector<std::uint8_t>& bytes, ObjectResult* result,
                                std::u16string* error);

} // namespace v8::metadata
