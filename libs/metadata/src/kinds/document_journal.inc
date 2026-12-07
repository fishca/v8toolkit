/// Журнал документов: коллекция `4612bd75-71b7-4a5c-8cc5-2b0b65f9fa0d`.
///
/// Описатель снят с платформы 8.3.27 (ADR-0114): в XML-выгрузку демонстрационной
/// конфигурации добавили минимальный журнал с двумя документами и загрузили её
/// (`/LoadConfigFromFiles` + `/UpdateDBCfg`, коды 0).  Платформа записала
/// `{1,{26,<List TypeId/ValueId>,{0,{3,<общие поля>}},<форму по умолчанию>,<стандартные
/// команды>,<регистрируемые документы>,<справка в содержании>,<Manager TypeId/ValueId>,
/// <Selection TypeId/ValueId>,{0},<нулевой UUID>,<список>,<расширенный список>,
/// <пояснение>},4,<четыре коллекции>}`.  Первое число заголовка — число его
/// элементов; заголовок журнала (`26`) отличается от заголовков других видов.
///
/// Пары TypeId/ValueId у журнала три — выборки, списка и менеджера: объекта и
/// ссылки у него нет, поэтому в `InternalInfo` выгрузки три порождаемых типа, а
/// не пять (как у документа).  Шесть UUID платформа генерирует, из свойств их не
/// вывести.
///
/// Платформа не принимает журнал без `ChildObjects` («читаемое свойство не
/// соответствует ожидаемому: ожидаемое ChildObjects») и без регистрируемых
/// документов («Для журнала не заданы регистрируемые документы»), поэтому
/// `<ChildObjects/>` в выгрузке обязателен, а свойство «Документы» — обязательное.
constexpr char16_t kDocumentJournalTemplate[] = uR"V8({1,
{26,@LIST_TYPEID@,@LIST_VALUEID@,
{0,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0}
},00000000-0000-0000-0000-000000000000,@STANDARDCOMMANDS@,
@DOCUMENTS@,0,@MANAGER_TYPEID@,@MANAGER_VALUEID@,@SELECTION_TYPEID@,@SELECTION_VALUEID@,
{0},00000000-0000-0000-0000-000000000000,
{0},
{0},
{0}
},4,
{3daea016-69b7-4ed4-9453-127911372fe6,0},
{5aee69df-0513-4c6c-9815-103102471712,0},
{a49a35ce-120a-4c80-8eea-b0618479cd70,0},
{ec81ad10-ca07-11d5-b9a5-0050bae0a95d,0}
})V8";

/// Элемент списка регистрируемых документов: платформа пишет ссылку на объект
/// метаданных типом `MDObjectRef` (`{"#",157fa490-…,{1,<UUID документа>}}`) —
/// та же раскладка, что у состава параметра функциональной опции, но без
/// обёртки типа состава (замер ADR-0114).
constexpr char16_t kDocumentJournalDocumentItem[] = uR"V8({"#",157fa490-4ce9-11d4-9415-008048da11f9,
{1,@REF@}
})V8";

/// Стандартные команды журнала: число платформы и подпись диалога.
constexpr detail::ObjectKindPropertyValueEntry kDocumentJournalStandardValues[] = {
    {u"true", u"1", u"Включить"},
    {u"false", u"0", u"Выключить"},
};

constexpr detail::ObjectKindPropertyEntry kDocumentJournalProperties[] = {
    {u"STANDARDCOMMANDS", u"Стандартные команды", u"1", kDocumentJournalStandardValues,
     ObjectPropertyKind::Named, false, u"", u""},
    {u"DOCUMENTS", u"Документы", u"{0,0}", {}, ObjectPropertyKind::ReferenceList, true, u"",
     kDocumentJournalDocumentItem},
};

constexpr detail::ObjectKindEntry kDocumentJournalKind = {
    u"DocumentJournal",
    u"Журнал документов",
    u"Журналы документов",
    u"Добавить журнал документов…",
    u"Свойства журнала документов…",
    u"Удалить журнал документов…",
    u"4612bd75-71b7-4a5c-8cc5-2b0b65f9fa0d",
    ObjectKindStorage::Applied,
    // Журнал занимает физическую таблицу `_DocumentJournal<номер>`: платформа
    // заводит её при применении, а движок — тем же применением, что и описатель
    // (createDocumentJournalTable, ADR-0114).
    true,
    kDocumentJournalTemplate,
    u"",
    u"LIST_TYPEID;LIST_VALUEID;MANAGER_TYPEID;MANAGER_VALUEID;SELECTION_TYPEID;"
    u"SELECTION_VALUEID",
    kDocumentJournalProperties,
    {},
};
