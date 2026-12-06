namespace detail {

/// Значение свойства вида: имя платформы, число в описателе и подпись диалога.
struct ObjectKindPropertyValueEntry {
    const char16_t* name;
    const char16_t* number;
    const char16_t* title;
};

/// Свойство описателя, которое умеет править движок.  `defaultValue` — значение,
/// с которым вид создаётся; пустой список `values` — свободное значение (не у
/// группы команд: у неё все свойства именованные).
struct ObjectKindPropertyEntry {
    const char16_t* key;
    const char16_t* title;
    const char16_t* defaultValue;
    std::span<const ObjectKindPropertyValueEntry> values;
};

/// Внутренняя запись реестра видов: публичные поля плюс шаблон описателя и
/// значения заполнителей по умолчанию.  Шаблон снят с платформы 8.3.27
/// (ADR-0104): UUID объекта, имя, синоним и комментарий подставляются при
/// создании, свойства — из `properties`.
struct ObjectKindEntry {
    const char16_t* id;
    const char16_t* title;
    const char16_t* pluralTitle;
    const char16_t* addActionTitle;
    const char16_t* editActionTitle;
    const char16_t* removeActionTitle;
    const char16_t* collectionUuid;
    ObjectKindStorage storage;
    bool createsTables;
    const char16_t* templateText;
    /// `KEY=VALUE;KEY=VALUE` — значения заполнителей, которые не являются
    /// настраиваемыми свойствами (например, служебные поля описателя).
    const char16_t* defaults;
    /// `KEY;KEY` — заполнители, значение которых платформа генерирует при
    /// создании объекта: внутренние идентификаторы вида (TypeId/ValueId
    /// порождённых типов).  При каждом создании подставляется новый UUID.
    const char16_t* generated;
    /// Заполнители шаблона, которые показываются в диалоге и правятся
    /// именованными значениями.
    std::span<const ObjectKindPropertyEntry> properties;
};

} // namespace detail

#include "kinds/command_group.inc"
#include "kinds/settings_storage.inc"

/// Виды, которые умеет писать общий движок.  Порядок — порядок коллекций в
/// корне конфигурации.
constexpr const detail::ObjectKindEntry* kObjectKindEntries[] = {
    &kCommandGroupKind,
    &kSettingsStorageKind,
};
