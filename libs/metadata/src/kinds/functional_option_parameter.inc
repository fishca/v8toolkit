/// Параметр функциональной опции: коллекция
/// `30d554db-541e-4f62-8970-a1c6dcfeb2bc`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0104, второй раунд замера):
/// `{1,{0,{3,<общие поля>},<использование>},0}`.  Единственное свойство вида —
/// «Использование»: список объектов метаданных, к которым применяется параметр.
/// Платформа не грузит параметр с пустым списком («Не установлено Использование
/// параметра функциональной опции»), поэтому свойство обязательное и движок
/// отказывает без него, а не пишет описатель, который 1С не примет.
constexpr char16_t kFunctionalOptionsParameterTemplate[] = uR"V8({1,
{0,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0},
@USE@
},0})V8";

/// Элемент списка использования: ссылка на объект метаданных любого вида.
/// `157fa490-4ce9-11d4-9415-008048da11f9` — GUID типа «ссылка на объект
/// метаданных» (`MDObjectRef`), `{1,<uuid>}` — сам объект; так платформа пишет
/// и `Catalog.Организации`, и `Document.ПриходТовара` (замер ADR-0104).
constexpr char16_t kFunctionalOptionsParameterUseItem[] = uR"V8({"#",157fa490-4ce9-11d4-9415-008048da11f9,
{1,@REF@}
})V8";

constexpr detail::ObjectKindPropertyEntry kFunctionalOptionsParameterProperties[] = {
    {u"USE", u"Использование", u"{0,0}", {}, ObjectPropertyKind::ReferenceList, true, u"",
     kFunctionalOptionsParameterUseItem},
};

constexpr detail::ObjectKindEntry kFunctionalOptionsParameterKind = {
    u"FunctionalOptionsParameter",
    u"Параметр функциональной опции",
    u"Параметры функциональных опций",
    u"Добавить параметр функциональной опции…",
    u"Свойства параметра функциональной опции…",
    u"Удалить параметр функциональной опции…",
    u"30d554db-541e-4f62-8970-a1c6dcfeb2bc",
    ObjectKindStorage::Applied,
    false,
    kFunctionalOptionsParameterTemplate,
    u"",
    u"",
    kFunctionalOptionsParameterProperties,
    {},
};
