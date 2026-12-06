namespace detail {

/// Внутренняя запись реестра видов: публичные поля плюс шаблон описателя и
/// значения заполнителей по умолчанию.  Шаблон снят с платформы 8.3.27
/// (ADR-0104): UUID объекта, имя, синоним и комментарий подставляются при
/// создании, остальное — идентификаторы и значения свойств по умолчанию.
struct ObjectKindEntry {
    const char16_t* id;
    const char16_t* title;
    const char16_t* pluralTitle;
    const char16_t* addActionTitle;
    const char16_t* collectionUuid;
    ObjectKindStorage storage;
    bool createsTables;
    const char16_t* templateText;
    /// `KEY=VALUE;KEY=VALUE` — значения заполнителей, которые не зависят от
    /// объекта (например, вид группы команд).
    const char16_t* defaults;
    /// Допустимые именованные значения свойств:
    /// `KEY=1:Имя,2:Имя;KEY2=…`; при записи имя заменяется числом платформы.
    const char16_t* valueMappings;
};

} // namespace detail

#include "kinds/command_group.inc"

/// Виды, которые умеет писать общий движок.  Порядок — порядок коллекций в
/// корне конфигурации.
constexpr const detail::ObjectKindEntry* kObjectKindEntries[] = {
    &kCommandGroupKind,
};
